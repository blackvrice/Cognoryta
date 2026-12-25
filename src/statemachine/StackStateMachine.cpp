#include <cognoryta/statemachine/StackStateMachine.hpp>

#include "debug/TraceEmit.hpp"

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {
namespace {
constexpr usize kMaxQueuedEvents = 256;
using namespace cognoryta::literals;
} // namespace

StackStateMachine::StackStateMachine(std::shared_ptr<const StateMachineDefinition> definition,
                                     std::shared_ptr<const ActionRegistry> registry, u32 maxDepth)
    : m_def(std::move(definition)), m_registry(std::move(registry)), m_maxDepth(maxDepth == 0 ? 1 : maxDepth) {}

Name StackStateMachine::kind() const noexcept {
    return "StackStateMachine"_n;
}

void StackStateMachine::enterFrame(TickContext& ctx, Frame& f) {
    f.enterTime = ctx.now;
    f.suspended = false;
    const auto& st = m_def->states()[f.state];
    if (st.desc.activity.valid()) {
        std::shared_ptr<const ActionDefinition> def = st.activity;
        if (!def && m_registry) {
            def = m_registry->find(st.desc.activity);
        }
        f.activity.assign(std::move(def));
    } else {
        f.activity.assign(nullptr);
    }
    COGNORYTA_TRACE(ctx, TraceKind::StateEnter, st.desc.id, 0, f.state);
    if (st.desc.onEnter) {
        st.desc.onEnter(ctx);
    }
    if (st.desc.final) {
        m_status = st.desc.finalStatus;
    }
}

void StackStateMachine::exitFrame(TickContext& ctx, Frame& f) {
    const auto& st = m_def->states()[f.state];
    f.activity.cancel(ctx);
    if (st.desc.onExit) {
        st.desc.onExit(ctx);
    }
    COGNORYTA_TRACE(ctx, TraceKind::StateExit, st.desc.id, 0, f.state);
}

VoidResult StackStateMachine::pushState(TickContext& ctx, Name state) {
    if (!m_def) {
        return makeError(ErrorCode::InvalidArgument, "stack state machine has no definition");
    }
    auto idx = m_def->findState(state);
    if (!idx) {
        return makeError(ErrorCode::NotFound, "unknown state", nameString(state));
    }
    if (m_stack.size() >= m_maxDepth) {
        return makeError(ErrorCode::OutOfRange, "stack state machine max depth exceeded", nameString(state));
    }
    if (!m_stack.empty()) {
        Frame& prev = m_stack.back();
        if (!prev.suspended) {
            prev.suspended = true;
            prev.activity.suspend(ctx);
        }
    }
    m_started = true;
    if (m_status == Status::Idle || m_status == Status::Suspended) {
        m_status = Status::Running;
    }
    Frame f;
    f.state = *idx;
    m_stack.push_back(std::move(f));
    ++m_transitionCount;
    enterFrame(ctx, m_stack.back());
    return {};
}

VoidResult StackStateMachine::popState(TickContext& ctx) {
    if (m_stack.empty()) {
        return makeError(ErrorCode::OutOfRange, "cannot pop from empty stack state machine");
    }
    exitFrame(ctx, m_stack.back());
    m_stack.pop_back();
    ++m_transitionCount;
    if (!m_stack.empty()) {
        Frame& top = m_stack.back();
        if (top.suspended) {
            top.suspended = false;
            top.activity.resume(ctx);
        }
        if (m_status != Status::Suspended) {
            m_status = Status::Running;
        }
    } else {
        m_status = Status::Idle;
    }
    return {};
}

VoidResult StackStateMachine::replaceState(TickContext& ctx, Name state) {
    if (!m_def) {
        return makeError(ErrorCode::InvalidArgument, "stack state machine has no definition");
    }
    auto idx = m_def->findState(state);
    if (!idx) {
        return makeError(ErrorCode::NotFound, "unknown state", nameString(state));
    }
    if (m_stack.empty()) {
        return pushState(ctx, state);
    }
    exitFrame(ctx, m_stack.back());
    m_stack.back() = Frame{};
    m_stack.back().state = *idx;
    ++m_transitionCount;
    m_status = Status::Running;
    enterFrame(ctx, m_stack.back());
    return {};
}

void StackStateMachine::clearStack(TickContext& ctx) {
    while (!m_stack.empty()) {
        exitFrame(ctx, m_stack.back());
        m_stack.pop_back();
    }
    m_status = Status::Idle;
}

void StackStateMachine::suspend(TickContext& ctx) {
    if (m_status != Status::Running) {
        return;
    }
    m_status = Status::Suspended;
    if (!m_stack.empty() && !m_stack.back().suspended) {
        m_stack.back().suspended = true;
        m_stack.back().activity.suspend(ctx);
    }
}

void StackStateMachine::resume(TickContext& ctx) {
    if (m_status != Status::Suspended) {
        return;
    }
    m_status = Status::Running;
    if (!m_stack.empty() && m_stack.back().suspended) {
        m_stack.back().suspended = false;
        m_stack.back().activity.resume(ctx);
    }
}

VoidResult StackStateMachine::dispatchEvent(Name event) {
    if (!event.valid()) {
        return makeError(ErrorCode::InvalidArgument, "invalid event");
    }
    if (m_queue.size() >= kMaxQueuedEvents) {
        return makeError(ErrorCode::RateLimited, "stack state machine event queue full", nameString(event));
    }
    m_queue.push_back(event);
    return {};
}

Name StackStateMachine::peekState() const noexcept {
    if (m_stack.empty() || !m_def) {
        return Name{};
    }
    return m_def->states()[m_stack.back().state].desc.id;
}

std::vector<Name> StackStateMachine::stack() const {
    std::vector<Name> out;
    out.reserve(m_stack.size());
    for (const Frame& f : m_stack) {
        out.push_back(m_def->states()[f.state].desc.id);
    }
    return out;
}

ActionStatus StackStateMachine::topActivityStatus() const noexcept {
    return m_stack.empty() ? ActionStatus::Ready : m_stack.back().activity.status();
}

bool StackStateMachine::transitionEnabled(const TickContext& ctx, const Frame& top,
                                          const StateMachineDefinition::Transition& t, Name event) const {
    if (t.from == StateMachineDefinition::kAnyState && t.to == top.state && t.desc.kind == TransitionKind::External) {
        return false;
    }
    const ActionStatus a = top.activity.status();
    switch (t.desc.trigger) {
    case TransitionTrigger::Event:
        if (!event.valid() || t.desc.event != event) {
            return false;
        }
        break;
    case TransitionTrigger::Condition:
        if (event.valid()) {
            return false;
        }
        break;
    case TransitionTrigger::Timeout:
        if (event.valid() || ctx.now - top.enterTime < t.desc.timeout) {
            return false;
        }
        break;
    case TransitionTrigger::ActivitySucceeded:
        if (event.valid() || a != ActionStatus::Succeeded) {
            return false;
        }
        break;
    case TransitionTrigger::ActivityFailed:
        if (event.valid() ||
            !(a == ActionStatus::Failed || a == ActionStatus::Cancelled || a == ActionStatus::TimedOut)) {
            return false;
        }
        break;
    case TransitionTrigger::ActivityFinished:
        if (event.valid() || !isFinished(a)) {
            return false;
        }
        break;
    case TransitionTrigger::Completion: return false;
    }
    return t.desc.guard.evaluate(ctx);
}

std::optional<u32> StackStateMachine::selectTransition(const TickContext& ctx, const Frame& top, Name event,
                                                       bool eventPhase) const {
    const Name ev = eventPhase ? event : Name{};
    const auto& transitions = m_def->transitions();
    std::optional<u32> best;
    for (u32 i : m_def->states()[top.state].transitions) {
        if (transitionEnabled(ctx, top, transitions[i], ev)) {
            best = i;
            break;
        }
    }
    for (u32 i : m_def->anyStateTransitions()) {
        const auto& t = transitions[i];
        if (best && transitions[*best].desc.priority >= t.desc.priority) {
            break;
        }
        if (transitionEnabled(ctx, top, t, ev)) {
            best = i;
            break;
        }
    }
    return best;
}

Status StackStateMachine::tick(TickContext& ctx) {
    if (isTerminal(m_status) || m_status == Status::Suspended) {
        return m_status;
    }
    if (!m_started && m_stack.empty()) {
        m_started = true;
        m_status = Status::Running;
        (void)pushState(ctx, m_def->states()[m_def->initialState()].desc.id);
        if (isTerminal(m_status)) {
            return m_status;
        }
    }
    if (m_stack.empty()) {
        return m_status;
    }

    const u32 limit = m_def->maxTransitionsPerTick();
    u32 fired = 0;

    auto fireTop = [&](u32 ti) {
        const auto& tr = m_def->transitions()[ti];
        if (tr.desc.kind == TransitionKind::Internal) {
            if (tr.desc.effect) {
                tr.desc.effect(ctx);
            }
            ++m_transitionCount;
            return;
        }
        const Name targetName = m_def->states()[tr.to].desc.id;
        exitFrame(ctx, m_stack.back());
        if (tr.desc.effect) {
            tr.desc.effect(ctx);
        }
        m_stack.back() = Frame{};
        m_stack.back().state = tr.to;
        ++m_transitionCount;
        enterFrame(ctx, m_stack.back());
        (void)targetName;
    };

    // (1) 이벤트
    m_scratchEvents.clear();
    for (const Event& e : ctx.inbox) {
        m_scratchEvents.push_back(e.type);
    }
    m_scratchEvents.insert(m_scratchEvents.end(), m_queue.begin(), m_queue.end());
    m_queue.clear();
    for (usize k = 0; k < m_scratchEvents.size(); ++k) {
        if (!ctx.consumeStep() || m_stack.empty()) {
            break;
        }
        Frame& top = m_stack.back();
        if (top.activity.status() == ActionStatus::Running && !top.activity.interruptible()) {
            continue;
        }
        if (auto t = selectTransition(ctx, top, m_scratchEvents[k], true)) {
            fireTop(*t);
            if (isTerminal(m_status) || ++fired >= limit) {
                return m_status;
            }
        }
    }

    // (2) top 상태 활동 · onUpdate
    if (!m_stack.empty()) {
        Frame& top = m_stack.back();
        const auto& st = m_def->states()[top.state];
        if (st.desc.activity.valid() && !isFinished(top.activity.status())) {
            top.activity.tick(ctx);
        }
        if (st.desc.onUpdate) {
            st.desc.onUpdate(ctx);
        }
    }

    // (3) 조건 · 시간 · 활동 완료 전이
    while (!m_stack.empty() && fired < limit && !isTerminal(m_status)) {
        if (!ctx.consumeStep()) {
            break;
        }
        Frame& top = m_stack.back();
        if (top.activity.status() == ActionStatus::Running && !top.activity.interruptible()) {
            break;
        }
        auto t = selectTransition(ctx, top, Name{}, false);
        if (!t) {
            break;
        }
        fireTop(*t);
        ++fired;
    }
    return m_status;
}

void StackStateMachine::abort(TickContext& ctx) {
    clearStack(ctx);
    m_status = Status::Aborted;
}

void StackStateMachine::reset() {
    m_stack.clear();
    m_queue.clear();
    m_started = false;
    m_status = Status::Idle;
    m_transitionCount = 0;
}

void StackStateMachine::hash(axiontela::Fnv1a64& h) const {
    h.byte(static_cast<u8>(m_status)).u64le(m_stack.size()).u64le(m_transitionCount);
    for (const Frame& f : m_stack) {
        h.u64le(f.state).byte(static_cast<u8>(f.activity.status())).byte(f.suspended ? 1 : 0);
    }
}

} // namespace cognoryta
