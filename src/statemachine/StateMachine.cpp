#include <cognoryta/statemachine/StateMachine.hpp>

#include <algorithm>
#include <deque>
#include <unordered_map>

#include "debug/TraceEmit.hpp"

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {
namespace {

constexpr usize kMaxQueuedEvents = 256;
using namespace cognoryta::literals;

bool isActivityTrigger(TransitionTrigger t) noexcept {
    return t == TransitionTrigger::ActivitySucceeded || t == TransitionTrigger::ActivityFailed ||
           t == TransitionTrigger::ActivityFinished;
}

const char* triggerName(TransitionTrigger t) noexcept {
    switch (t) {
    case TransitionTrigger::Condition: return "condition";
    case TransitionTrigger::Event: return "event";
    case TransitionTrigger::Timeout: return "timeout";
    case TransitionTrigger::ActivitySucceeded: return "activity-succeeded";
    case TransitionTrigger::ActivityFailed: return "activity-failed";
    case TransitionTrigger::ActivityFinished: return "activity-finished";
    }
    return "?";
}

} // namespace

std::string ValidationReport::summary() const {
    std::string s;
    for (const auto& e : errors) {
        s += (s.empty() ? "" : "; ") + e;
    }
    return s;
}

// ---- Builder ----------------------------------------------------------------------------------------------------

StateMachineBuilder::StateMachineBuilder(Name name) : m_name(name) {}

StateMachineBuilder& StateMachineBuilder::state(StateDesc desc) {
    m_states.push_back(std::move(desc));
    return *this;
}

StateMachineBuilder& StateMachineBuilder::transition(TransitionDesc desc) {
    m_transitions.push_back(std::move(desc));
    return *this;
}

StateMachineBuilder& StateMachineBuilder::initial(Name id) {
    m_initial = id;
    return *this;
}

StateMachineBuilder& StateMachineBuilder::transitionOrder(TransitionOrder order) {
    m_order = order;
    return *this;
}

StateMachineBuilder& StateMachineBuilder::maxTransitionsPerTick(u32 n) {
    m_maxTransitions = n == 0 ? 1 : n;
    return *this;
}

StateMachineBuilder& StateMachineBuilder::onCondition(Name from, Name to, Condition guard, i32 priority) {
    TransitionDesc t;
    t.from = from;
    t.to = to;
    t.trigger = TransitionTrigger::Condition;
    t.guard = std::move(guard);
    t.priority = priority;
    return transition(std::move(t));
}

StateMachineBuilder& StateMachineBuilder::onEvent(Name from, Name to, Name event, Condition guard, i32 priority) {
    TransitionDesc t;
    t.from = from;
    t.to = to;
    t.trigger = TransitionTrigger::Event;
    t.event = event;
    t.guard = std::move(guard);
    t.priority = priority;
    return transition(std::move(t));
}

StateMachineBuilder& StateMachineBuilder::onTimeout(Name from, Name to, Duration after, i32 priority) {
    TransitionDesc t;
    t.from = from;
    t.to = to;
    t.trigger = TransitionTrigger::Timeout;
    t.timeout = after;
    t.priority = priority;
    return transition(std::move(t));
}

StateMachineBuilder& StateMachineBuilder::onSuccess(Name from, Name to, i32 priority) {
    TransitionDesc t;
    t.from = from;
    t.to = to;
    t.trigger = TransitionTrigger::ActivitySucceeded;
    t.priority = priority;
    return transition(std::move(t));
}

StateMachineBuilder& StateMachineBuilder::onFailure(Name from, Name to, i32 priority) {
    TransitionDesc t;
    t.from = from;
    t.to = to;
    t.trigger = TransitionTrigger::ActivityFailed;
    t.priority = priority;
    return transition(std::move(t));
}

StateMachineBuilder& StateMachineBuilder::onFinished(Name from, Name to, i32 priority) {
    TransitionDesc t;
    t.from = from;
    t.to = to;
    t.trigger = TransitionTrigger::ActivityFinished;
    t.priority = priority;
    return transition(std::move(t));
}

ValidationReport StateMachineBuilder::validate(const ActionRegistry* registry) const {
    ValidationReport r;
    std::unordered_map<Name, u32> index;
    if (m_states.empty()) {
        r.errors.push_back("state machine has no states");
        return r;
    }
    for (u32 i = 0; i < m_states.size(); ++i) {
        const StateDesc& s = m_states[i];
        if (!s.id.valid()) {
            r.errors.push_back("state #" + std::to_string(i) + " has no id");
            continue;
        }
        if (!index.try_emplace(s.id, i).second) {
            r.errors.push_back("duplicate state id '" + nameString(s.id) + "'");
        }
        if (s.final && s.finalStatus != Status::Success && s.finalStatus != Status::Failure) {
            r.errors.push_back("final state '" + nameString(s.id) + "' must end with Success or Failure");
        }
        if (registry != nullptr && s.activity.valid() && registry->find(s.activity) == nullptr) {
            r.errors.push_back("state '" + nameString(s.id) + "' activity '" + nameString(s.activity) +
                               "' is not registered");
        }
    }
    if (!m_initial.valid()) {
        r.errors.push_back("no initial state");
    } else if (!index.contains(m_initial)) {
        r.errors.push_back("initial state '" + nameString(m_initial) + "' does not exist");
    }

    for (usize i = 0; i < m_transitions.size(); ++i) {
        const TransitionDesc& t = m_transitions[i];
        const std::string where = "transition #" + std::to_string(i) + " (" + nameString(t.from) + " -> " +
                                  nameString(t.to) + ", " + triggerName(t.trigger) + ")";
        if (t.from.valid() && !index.contains(t.from)) {
            r.errors.push_back(where + ": unknown source state");
        }
        if (t.kind == TransitionKind::External && !index.contains(t.to)) {
            r.errors.push_back(where + ": unknown target state");
        }
        if (t.kind == TransitionKind::Internal && !t.from.valid()) {
            r.errors.push_back(where + ": internal transition needs a source state");
        }
        if (t.trigger == TransitionTrigger::Event && !t.event.valid()) {
            r.errors.push_back(where + ": event transition without event");
        }
        if (t.trigger == TransitionTrigger::Timeout && t.timeout.count() <= 0) {
            r.errors.push_back(where + ": timeout must be positive");
        }
        if (!t.guard.valid()) {
            r.errors.push_back(where + ": guard condition is invalid (too deep)");
        }
        if (isActivityTrigger(t.trigger)) {
            if (!t.from.valid()) {
                r.errors.push_back(where + ": activity transition needs a source state");
            } else if (auto it = index.find(t.from); it != index.end() && !m_states[it->second].activity.valid()) {
                r.errors.push_back(where + ": source state has no activity");
            }
        }
        // 모호한 전이: 같은 출발 · 트리거 · 이벤트 · 우선순위 · 시간의 무조건 External 전이 둘
        for (usize j = 0; j < i; ++j) {
            const TransitionDesc& u = m_transitions[j];
            if (u.from == t.from && u.trigger == t.trigger && u.event == t.event && u.priority == t.priority &&
                u.timeout == t.timeout && u.guard.empty() && t.guard.empty() && u.to != t.to) {
                r.errors.push_back(where + ": ambiguous with transition #" + std::to_string(j) +
                                   " (same trigger and priority, no guards)");
            }
        }
    }
    if (!r.errors.empty()) {
        return r;
    }

    // 도달 가능성 (경고)
    std::vector<bool> reach(m_states.size(), false);
    std::deque<u32> work;
    const u32 init = index.at(m_initial);
    reach[init] = true;
    work.push_back(init);
    while (!work.empty()) {
        const u32 s = work.front();
        work.pop_front();
        for (const TransitionDesc& t : m_transitions) {
            if (t.kind == TransitionKind::Internal) {
                continue;
            }
            if (!t.from.valid() || index.at(t.from) == s) {
                const u32 to = index.at(t.to);
                if (!reach[to]) {
                    reach[to] = true;
                    work.push_back(to);
                }
            }
        }
    }
    bool hasAny = false;
    for (const TransitionDesc& t : m_transitions) {
        hasAny = hasAny || !t.from.valid();
    }
    for (u32 i = 0; i < m_states.size(); ++i) {
        if (!reach[i]) {
            r.warnings.push_back("state '" + nameString(m_states[i].id) + "' is unreachable from the initial state");
        }
        if (!m_states[i].final && !hasAny) {
            const bool out = std::any_of(m_transitions.begin(), m_transitions.end(),
                                         [&](const TransitionDesc& t) { return t.from == m_states[i].id; });
            if (!out) {
                r.warnings.push_back("non-final state '" + nameString(m_states[i].id) + "' has no outgoing transitions");
            }
        }
    }
    return r;
}

Result<std::shared_ptr<const StateMachineDefinition>> StateMachineBuilder::build(const ActionRegistry* registry) const {
    ValidationReport report = validate(registry);
    if (!report.ok()) {
        return makeError(ErrorCode::ValidationFailed, report.summary(), nameString(m_name));
    }
    auto def = std::make_shared<StateMachineDefinition>();
    def->m_name = m_name;
    def->m_maxTransitions = m_maxTransitions;
    def->m_order = m_order;
    std::unordered_map<Name, u32> index;
    for (u32 i = 0; i < m_states.size(); ++i) {
        index.emplace(m_states[i].id, i);
        StateMachineDefinition::State s;
        s.desc = m_states[i];
        if (registry != nullptr && s.desc.activity.valid()) {
            s.activity = registry->find(s.desc.activity);
        }
        def->m_states.push_back(std::move(s));
    }
    def->m_initial = index.at(m_initial);
    for (const TransitionDesc& t : m_transitions) {
        StateMachineDefinition::Transition tr;
        tr.desc = t;
        tr.from = t.from.valid() ? index.at(t.from) : StateMachineDefinition::kAnyState;
        tr.to = t.kind == TransitionKind::External ? index.at(t.to) : tr.from;
        def->m_transitions.push_back(std::move(tr));
    }
    // 상태별 전이 목록: 우선순위 큰 것 → 선언 순서
    std::vector<u32> order(def->m_transitions.size());
    for (u32 i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    std::stable_sort(order.begin(), order.end(), [&](u32 a, u32 b) {
        return def->m_transitions[a].desc.priority > def->m_transitions[b].desc.priority;
    });
    for (u32 i : order) {
        const u32 from = def->m_transitions[i].from;
        if (from == StateMachineDefinition::kAnyState) {
            def->m_any.push_back(i);
        } else {
            def->m_states[from].transitions.push_back(i);
        }
    }
    return std::shared_ptr<const StateMachineDefinition>(std::move(def));
}

std::optional<u32> StateMachineDefinition::findState(Name id) const noexcept {
    for (u32 i = 0; i < m_states.size(); ++i) {
        if (m_states[i].desc.id == id) {
            return i;
        }
    }
    return std::nullopt;
}

// ---- Instance ---------------------------------------------------------------------------------------------------

StateMachine::StateMachine(std::shared_ptr<const StateMachineDefinition> definition,
                           std::shared_ptr<const ActionRegistry> registry)
    : m_def(std::move(definition)), m_registry(std::move(registry)) {}

Name StateMachine::kind() const noexcept {
    return "StateMachine"_n;
}

Name StateMachine::currentState() const noexcept {
    if (!m_started) {
        return Name{};
    }
    return m_def->states()[m_current].desc.id;
}

bool StateMachine::locked() const noexcept {
    const ActionStatus s = m_activity.status();
    return (s == ActionStatus::Running || s == ActionStatus::Suspended) && !m_activity.interruptible();
}

void StateMachine::enter(TickContext& ctx, u32 state) {
    m_current = state;
    m_enterTime = ctx.now;
    const auto& st = m_def->states()[state];
    // 상태마다 활동 실행기를 따로 둔다 → 상태를 오가도 재사용 Action 인스턴스가 유지된다 (전이마다 할당하지 않음)
    if (m_parked.size() != m_def->states().size()) {
        m_parked.resize(m_def->states().size());
    }
    m_activity = std::move(m_parked[state]);
    if (st.desc.activity.valid()) {
        std::shared_ptr<const ActionDefinition> def = st.activity;
        if (!def && m_registry) {
            def = m_registry->find(st.desc.activity);
        }
        if (!def) {
            COGNORYTA_TRACE(ctx, TraceKind::Error, st.desc.activity, 0, state, "UnknownAction"_n);
        }
        m_activity.assign(std::move(def));
    } else {
        m_activity.assign(nullptr);
    }
    COGNORYTA_TRACE(ctx, TraceKind::StateEnter, st.desc.id, 0, state);
    if (st.desc.onEnter) {
        st.desc.onEnter(ctx);
    }
    if (st.desc.final) {
        m_status = st.desc.finalStatus;
    }
}

void StateMachine::exit(TickContext& ctx) {
    const auto& st = m_def->states()[m_current];
    m_activity.cancel(ctx);
    if (m_current < m_parked.size()) {
        m_parked[m_current] = std::move(m_activity);
        m_activity = ActionRunner();
    }
    if (st.desc.onExit) {
        st.desc.onExit(ctx);
    }
    COGNORYTA_TRACE(ctx, TraceKind::StateExit, st.desc.id, 0, m_current);
}

void StateMachine::fire(TickContext& ctx, u32 transition) {
    const auto& t = m_def->transitions()[transition];
    const Name fromId = m_def->states()[m_current].desc.id;
    ++m_transitionCount;
    if (t.desc.kind == TransitionKind::Internal) {
        COGNORYTA_TRACE(ctx, TraceKind::Transition, fromId, 0, transition, fromId);
        if (t.desc.effect) {
            t.desc.effect(ctx);
        }
        return;
    }
    exit(ctx);
    COGNORYTA_TRACE(ctx, TraceKind::Transition, m_def->states()[t.to].desc.id, 0, transition, fromId);
    if (t.desc.effect) {
        t.desc.effect(ctx);
    }
    enter(ctx, t.to);
}

bool StateMachine::transitionEnabled(const TickContext& ctx, const StateMachineDefinition::Transition& t,
                                     Name event) const {
    if (t.from == StateMachineDefinition::kAnyState && t.to == m_current &&
        t.desc.kind == TransitionKind::External) {
        return false; // 어느 상태 전이가 이미 그 상태에 있으면 자기 전이를 반복하지 않는다
    }
    const ActionStatus a = m_activity.status();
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
        if (event.valid() || ctx.now - m_enterTime < t.desc.timeout) {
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
    }
    return t.desc.guard.evaluate(ctx);
}

std::optional<u32> StateMachine::select(const TickContext& ctx, Name event, bool eventPhase) const {
    const Name ev = eventPhase ? event : Name{};
    const auto& transitions = m_def->transitions();
    const std::vector<u32>& own = m_def->states()[m_current].transitions;
    const std::vector<u32>& any = m_def->anyStateTransitions();
    if (m_def->transitionOrder() == TransitionOrder::Unified) {
        // 두 목록 모두 (우선순위 내림, 선언 순) 으로 정렬되어 있다 → 병합하며 처음 참인 것
        usize a = 0;
        usize b = 0;
        while (a < own.size() || b < any.size()) {
            u32 i = 0;
            if (b >= any.size()) {
                i = own[a++];
            } else if (a >= own.size()) {
                i = any[b++];
            } else {
                const i32 pa = transitions[own[a]].desc.priority;
                const i32 pb = transitions[any[b]].desc.priority;
                i = (pa > pb || (pa == pb && own[a] < any[b])) ? own[a++] : any[b++];
            }
            if (transitionEnabled(ctx, transitions[i], ev)) {
                return i;
            }
        }
        return std::nullopt;
    }
    std::optional<u32> best;
    for (u32 i : m_def->states()[m_current].transitions) {
        if (transitionEnabled(ctx, m_def->transitions()[i], ev)) {
            best = i;
            break;
        }
    }
    for (u32 i : m_def->anyStateTransitions()) {
        const auto& t = m_def->transitions()[i];
        if (best && m_def->transitions()[*best].desc.priority >= t.desc.priority) {
            break; // 정렬되어 있으므로 이후는 더 낮다
        }
        if (transitionEnabled(ctx, t, ev)) {
            best = i;
            break;
        }
    }
    return best;
}

Status StateMachine::tick(TickContext& ctx) {
    if (isTerminal(m_status)) {
        return m_status;
    }
    if (!m_started) {
        m_started = true;
        m_status = Status::Running;
        enter(ctx, m_def->initialState());
        if (isTerminal(m_status)) {
            return m_status;
        }
    }
    const u32 limit = m_def->maxTransitionsPerTick();
    u32 fired = 0;
    bool limited = false;

    // (1) 이벤트
    std::vector<Name>& events = m_scratchEvents; // 멤버 재사용: tick 마다 할당하지 않는다
    events.clear();
    for (const Event& e : ctx.inbox) {
        events.push_back(e.type);
    }
    events.insert(events.end(), m_queue.begin(), m_queue.end());
    m_queue.clear();
    for (usize k = 0; k < events.size(); ++k) {
        if (!ctx.consumeStep()) {
            // 예산 소진: 남은 이벤트는 다음 tick 으로
            m_queue.assign(events.begin() + static_cast<std::ptrdiff_t>(k), events.end());
            COGNORYTA_TRACE(ctx, TraceKind::BudgetExhausted, m_def->name(), 0,
                            static_cast<u32>(ctx.budget ? ctx.budget->reason() : BudgetStop::None));
            return m_status;
        }
        if (locked()) {
            continue;
        }
        if (auto t = select(ctx, events[k], true)) {
            fire(ctx, *t);
            if (isTerminal(m_status)) {
                return m_status;
            }
            if (++fired >= limit) {
                limited = true;
                break;
            }
        }
    }

    // (2) 활동 · onUpdate
    if (!limited) {
        const auto& st = m_def->states()[m_current];
        if (st.desc.activity.valid() && !isFinished(m_activity.status())) {
            m_activity.tick(ctx);
        }
        if (st.desc.onUpdate) {
            st.desc.onUpdate(ctx);
        }
    }

    // (3) 조건 · 시간 · 활동 완료 전이 연쇄
    while (!limited && !locked()) {
        if (!ctx.consumeStep()) {
            COGNORYTA_TRACE(ctx, TraceKind::BudgetExhausted, m_def->name(), 0,
                            static_cast<u32>(ctx.budget ? ctx.budget->reason() : BudgetStop::None));
            break;
        }
        auto t = select(ctx, Name{}, false);
        if (!t) {
            break;
        }
        fire(ctx, *t);
        if (isTerminal(m_status)) {
            return m_status;
        }
        if (++fired >= limit) {
            limited = true;
        }
    }
    if (limited) {
        COGNORYTA_TRACE(ctx, TraceKind::TransitionLimit, m_def->states()[m_current].desc.id, 0, fired);
    }
    return m_status;
}

void StateMachine::abort(TickContext& ctx) {
    if (m_started && !isTerminal(m_status)) {
        exit(ctx);
    }
    m_status = Status::Aborted;
}

void StateMachine::reset() {
    m_activity.reset();
    m_queue.clear();
    m_started = false;
    m_status = Status::Idle;
    m_transitionCount = 0;
    m_current = 0;
    m_enterTime = Duration{0};
}

VoidResult StateMachine::dispatchEvent(Name event) {
    if (!event.valid()) {
        return makeError(ErrorCode::InvalidArgument, "invalid event");
    }
    if (m_queue.size() >= kMaxQueuedEvents) {
        return makeError(ErrorCode::RateLimited, "state machine event queue full", nameString(event));
    }
    m_queue.push_back(event);
    return {};
}

VoidResult StateMachine::forceState(TickContext& ctx, Name state) {
    auto idx = m_def->findState(state);
    if (!idx) {
        return makeError(ErrorCode::NotFound, "unknown state", nameString(state));
    }
    if (m_started && !isTerminal(m_status)) {
        exit(ctx);
    }
    m_started = true;
    m_status = Status::Running;
    ++m_transitionCount;
    enter(ctx, *idx);
    return {};
}

void StateMachine::hash(axiontela::Fnv1a64& h) const {
    h.byte(static_cast<u8>(m_status)).u64le(m_current).u64le(m_transitionCount).byte(static_cast<u8>(m_activity.status()));
    h.i64le(m_enterTime.count());
}

StateMachineSnapshot StateMachine::snapshot(Duration now) const {
    return StateMachineSnapshot{m_def->name(), m_current, now - m_enterTime, m_status, m_started, m_transitionCount};
}

VoidResult StateMachine::restore(const StateMachineSnapshot& s, Duration now) {
    if (s.definition != m_def->name()) {
        return makeError(ErrorCode::VersionMismatch, "snapshot belongs to another state machine definition");
    }
    if (s.state >= m_def->states().size()) {
        return makeError(ErrorCode::OutOfRange, "snapshot state index out of range");
    }
    m_activity.reset();
    m_queue.clear();
    m_current = s.state;
    m_enterTime = now - s.stateTime;
    m_status = s.status;
    m_started = s.started;
    m_transitionCount = s.transitions;
    // 활동은 다시 시작한다 (진행 상태는 저장하지 않는다)
    const auto& st = m_def->states()[m_current];
    if (m_started && st.desc.activity.valid()) {
        std::shared_ptr<const ActionDefinition> def = st.activity;
        if (!def && m_registry) {
            def = m_registry->find(st.desc.activity);
        }
        m_activity.assign(std::move(def));
    }
    return {};
}

} // namespace cognoryta
