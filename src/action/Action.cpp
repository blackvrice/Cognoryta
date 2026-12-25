#include <cognoryta/action/Action.hpp>
#include <cognoryta/action/Behavior.hpp>
#include <cognoryta/blackboard/Blackboard.hpp>

#include <atomic>

#include "debug/TraceEmit.hpp"

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

const char* actionStatusName(ActionStatus s) noexcept {
    switch (s) {
    case ActionStatus::Ready: return "Ready";
    case ActionStatus::Running: return "Running";
    case ActionStatus::Suspended: return "Suspended";
    case ActionStatus::Succeeded: return "Succeeded";
    case ActionStatus::Failed: return "Failed";
    case ActionStatus::Cancelled: return "Cancelled";
    case ActionStatus::TimedOut: return "TimedOut";
    }
    return "?";
}

const char* actionFailureName(ActionFailure f) noexcept {
    switch (f) {
    case ActionFailure::None: return "None";
    case ActionFailure::PreconditionFailed: return "PreconditionFailed";
    case ActionFailure::ValidationFailed: return "ValidationFailed";
    case ActionFailure::ExecutionFailed: return "ExecutionFailed";
    case ActionFailure::Timeout: return "Timeout";
    case ActionFailure::Cancelled: return "Cancelled";
    case ActionFailure::ThreadAffinity: return "ThreadAffinity";
    case ActionFailure::Exception: return "Exception";
    }
    return "?";
}

// ---- 기본 제공 Action ----------------------------------------------------------------------------------------------

namespace {

class FunctionAction final : public Action {
public:
    explicit FunctionAction(std::shared_ptr<const std::function<ActionStatus(TickContext&)>> fn) : m_fn(std::move(fn)) {}
    ActionStatus start(TickContext& ctx) override { return (*m_fn)(ctx); }
    ActionStatus update(TickContext& ctx) override { return (*m_fn)(ctx); }

private:
    std::shared_ptr<const std::function<ActionStatus(TickContext&)>> m_fn;
};

class AsyncWorkAction final : public Action {
public:
    using Work = std::function<bool(const CancellationToken&)>;
    explicit AsyncWorkAction(std::shared_ptr<const Work> work) : m_work(std::move(work)) {}

    ActionStatus start(TickContext& ctx) override {
        const u64 gen = ++m_generation;
        auto st = std::make_shared<State>();
        st->generation = gen;
        m_state = st;
        auto job = [st, work = m_work] {
            bool ok = false;
            try {
                ok = (*work)(st->cancel.token());
            } catch (...) {
                ok = false;
            }
            if (!st->cancel.cancelled()) {
                st->result.store(ok ? 1 : 2, std::memory_order_release);
            }
        };
        if (ctx.executor != nullptr) {
            ctx.executor->submit(std::move(job));
        } else {
            job();
        }
        return poll();
    }
    ActionStatus update(TickContext&) override { return poll(); }
    void cancel(TickContext&) override {
        ++m_generation; // 이전 비동기 결과 무효화
        if (m_state) {
            m_state->cancel.cancel(); // 작업이 토큰을 확인해 멈춘다. 상태는 작업이 끝날 때까지 공유로 살아 있다.
            m_state.reset();
        }
    }

private:
    struct State {
        std::atomic<int> result{0}; // 0 진행 · 1 성공 · 2 실패
        u64 generation = 0;
        CancellationSource cancel;
    };
    ActionStatus poll() const {
        if (!m_state || m_state->generation != m_generation) {
            return ActionStatus::Cancelled;
        }
        switch (m_state->result.load(std::memory_order_acquire)) {
        case 1: return ActionStatus::Succeeded;
        case 2: return ActionStatus::Failed;
        default: return ActionStatus::Running;
        }
    }
    std::shared_ptr<const Work> m_work;
    std::shared_ptr<State> m_state;
    u64 m_generation = 0;
};

class FunctionBehavior final : public Behavior {
public:
    FunctionBehavior(Name kind, std::function<Status(TickContext&)> fn) : m_kind(kind), m_fn(std::move(fn)) {}
    Status tick(TickContext& ctx) override {
        if (isTerminal(m_status)) {
            return m_status;
        }
        m_status = m_fn(ctx);
        return m_status;
    }
    void abort(TickContext&) override { m_status = Status::Aborted; }
    void reset() override { m_status = Status::Idle; }
    [[nodiscard]] Status status() const noexcept override { return m_status; }
    [[nodiscard]] Name kind() const noexcept override { return m_kind; }

private:
    Name m_kind;
    std::function<Status(TickContext&)> m_fn;
    Status m_status = Status::Idle;
};

} // namespace

std::unique_ptr<Behavior> makeFunctionBehavior(Name kind, std::function<Status(TickContext&)> fn) {
    return std::make_unique<FunctionBehavior>(kind, std::move(fn));
}

ActionDefinition ActionDefinition::fromFunction(Name id, std::function<ActionStatus(TickContext&)> fn) {
    ActionDefinition d;
    d.id = id;
    if (fn) {
        auto shared = std::make_shared<const std::function<ActionStatus(TickContext&)>>(std::move(fn));
        d.factory = [shared]() -> std::unique_ptr<Action> { return std::make_unique<FunctionAction>(shared); };
    }
    d.reuseInstance = true; // FunctionAction 은 상태가 없다
    return d;
}

ActionDefinition ActionDefinition::async(Name id, std::function<bool(const CancellationToken&)> work) {
    ActionDefinition d;
    d.id = id;
    if (work) {
        auto shared = std::make_shared<const AsyncWorkAction::Work>(std::move(work));
        d.factory = [shared]() -> std::unique_ptr<Action> { return std::make_unique<AsyncWorkAction>(shared); };
    }
    return d;
}

// ---- Registry ---------------------------------------------------------------------------------------------------

VoidResult ActionRegistry::add(ActionDefinition definition) {
    if (!definition.id.valid()) {
        return makeError(ErrorCode::InvalidArgument, "action id is invalid");
    }
    if (!definition.factory) {
        return makeError(ErrorCode::InvalidArgument, "action has no factory", nameString(definition.id));
    }
    if (!definition.precondition.valid()) {
        return makeError(ErrorCode::ValidationFailed, "action precondition is invalid (too deep)",
                         nameString(definition.id));
    }
    const Name id = definition.id;
    auto [it, inserted] = m_defs.try_emplace(id, nullptr);
    if (!inserted) {
        return makeError(ErrorCode::AlreadyExists, "action already registered", nameString(id));
    }
    it->second = std::make_shared<const ActionDefinition>(std::move(definition));
    return {};
}

VoidResult ActionRegistry::replace(ActionDefinition definition) {
    if (!definition.id.valid() || !definition.factory) {
        return makeError(ErrorCode::InvalidArgument, "action id or factory is invalid");
    }
    const Name id = definition.id;
    m_defs[id] = std::make_shared<const ActionDefinition>(std::move(definition));
    return {};
}

bool ActionRegistry::remove(Name id) {
    return m_defs.erase(id) > 0;
}

std::shared_ptr<const ActionDefinition> ActionRegistry::find(Name id) const {
    auto it = m_defs.find(id);
    return it != m_defs.end() ? it->second : nullptr;
}

std::vector<Name> ActionRegistry::ids() const {
    std::vector<Name> out;
    out.reserve(m_defs.size());
    for (const auto& [k, v] : m_defs) {
        out.push_back(k);
    }
    return out;
}

// ---- Runner -----------------------------------------------------------------------------------------------------

namespace {

// 사용자 코드 호출을 감싼다 — 예외는 경계를 넘지 않는다
template <class Fn>
bool guarded(Fn&& fn) noexcept {
    try {
        fn();
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace

ActionRunner::ActionRunner(std::shared_ptr<const ActionDefinition> definition) : m_def(std::move(definition)) {}
ActionRunner::~ActionRunner() = default;
ActionRunner::ActionRunner(ActionRunner&&) noexcept = default;
ActionRunner& ActionRunner::operator=(ActionRunner&&) noexcept = default;

void ActionRunner::releaseInstance() noexcept {
    if (m_def != nullptr && m_def->reuseInstance) {
        m_spare = std::move(m_action);
    } else {
        m_action.reset();
    }
}

ActionStatus ActionRunner::finish(TickContext& ctx, ActionStatus status, ActionFailure failure) {
    if (m_action) {
        Action* a = m_action.get();
        if ((status == ActionStatus::Failed || status == ActionStatus::TimedOut) && m_def->compensateOnFailure) {
            (void)guarded([&] { a->compensate(ctx); });
        }
        (void)guarded([&] { a->cleanup(ctx); });
        releaseInstance();
    }
    m_waitingRetry = false;
    m_result.status = status;
    m_result.failure = failure;
    m_result.elapsed = ctx.now - m_firstStart;
    COGNORYTA_TRACE(ctx, TraceKind::ActionEnd, m_def ? m_def->id : Name{}, static_cast<u8>(status),
                    static_cast<u32>(failure), Name{}, toSeconds(m_result.elapsed));
    return status;
}

ActionStatus ActionRunner::startAttempt(TickContext& ctx) {
    const ActionDefinition& def = *m_def;
    if (def.affinity == ThreadAffinity::CallerThread && !ctx.callerThread) {
        return finish(ctx, ActionStatus::Failed, ActionFailure::ThreadAffinity);
    }
    if (!def.precondition.empty() && !def.precondition.evaluate(ctx)) {
        return finish(ctx, ActionStatus::Failed, ActionFailure::PreconditionFailed);
    }
    std::unique_ptr<Action> action = std::move(m_spare);
    if (!action && (!guarded([&] { action = def.factory(); }) || !action)) {
        return finish(ctx, ActionStatus::Failed, ActionFailure::Exception);
    }
    VoidResult valid;
    if (!guarded([&] { valid = action->validate(ctx); })) {
        return finish(ctx, ActionStatus::Failed, ActionFailure::Exception);
    }
    if (!valid) {
        return finish(ctx, ActionStatus::Failed, ActionFailure::ValidationFailed);
    }
    m_action = std::move(action);
    ++m_result.attempts;
    m_result.status = ActionStatus::Running;
    m_result.failure = ActionFailure::None;
    COGNORYTA_TRACE(ctx, TraceKind::ActionStart, def.id, 0, m_result.attempts);

    ActionStatus s = ActionStatus::Failed;
    if (!guarded([&] { s = m_action->start(ctx); })) {
        return finish(ctx, ActionStatus::Failed, ActionFailure::Exception);
    }
    switch (s) {
    case ActionStatus::Succeeded:
        if (ctx.blackboard != nullptr) {
            for (const auto& [k, v] : def.effects) {
                (void)ctx.blackboard->set(k, v);
            }
        }
        return finish(ctx, ActionStatus::Succeeded, ActionFailure::None);
    case ActionStatus::Failed:
        if (m_result.attempts <= def.maxRetries) {
            Action* a = m_action.get();
            (void)guarded([&] { a->cleanup(ctx); });
            releaseInstance();
            if (def.retryDelay.count() > 0) {
                m_waitingRetry = true;
                m_retryAt = ctx.now + def.retryDelay;
                return ActionStatus::Running;
            }
            if (!ctx.consumeStep()) {
                // 예산이 없으면 다음 tick 에 재시도
                m_waitingRetry = true;
                m_retryAt = ctx.now;
                return ActionStatus::Running;
            }
            return startAttempt(ctx);
        }
        return finish(ctx, ActionStatus::Failed, ActionFailure::ExecutionFailed);
    case ActionStatus::Cancelled: return finish(ctx, ActionStatus::Cancelled, ActionFailure::Cancelled);
    case ActionStatus::TimedOut: return finish(ctx, ActionStatus::TimedOut, ActionFailure::Timeout);
    default: m_result.status = ActionStatus::Running; return ActionStatus::Running;
    }
}

ActionStatus ActionRunner::tick(TickContext& ctx) {
    if (!m_def) {
        m_result.status = ActionStatus::Failed;
        m_result.failure = ActionFailure::ExecutionFailed;
        return m_result.status;
    }
    switch (m_result.status) {
    case ActionStatus::Ready:
        m_firstStart = ctx.now;
        m_pausedDuration = Duration{0};
        m_suspendedAt = Duration{0};
        m_result.attempts = 0;
        return startAttempt(ctx);
    case ActionStatus::Suspended: return ActionStatus::Suspended;
    case ActionStatus::Running: break;
    default: return m_result.status; // 끝남
    }

    if (m_def->timeout.count() > 0 && (ctx.now - m_firstStart - m_pausedDuration) >= m_def->timeout) {
        if (m_action) {
            Action* a = m_action.get();
            (void)guarded([&] { a->cancel(ctx); });
        }
        return finish(ctx, ActionStatus::TimedOut, ActionFailure::Timeout);
    }
    if (ctx.cancelled()) {
        cancel(ctx);
        return m_result.status;
    }
    if (m_waitingRetry) {
        if (ctx.now < m_retryAt) {
            return ActionStatus::Running;
        }
        m_waitingRetry = false;
        return startAttempt(ctx);
    }

    ActionStatus s = ActionStatus::Failed;
    if (!guarded([&] { s = m_action->update(ctx); })) {
        return finish(ctx, ActionStatus::Failed, ActionFailure::Exception);
    }
    switch (s) {
    case ActionStatus::Succeeded:
        if (ctx.blackboard != nullptr) {
            for (const auto& [k, v] : m_def->effects) {
                (void)ctx.blackboard->set(k, v);
            }
        }
        return finish(ctx, ActionStatus::Succeeded, ActionFailure::None);
    case ActionStatus::Failed:
        if (m_result.attempts <= m_def->maxRetries) {
            Action* a = m_action.get();
            (void)guarded([&] { a->cleanup(ctx); });
            releaseInstance();
            m_waitingRetry = true;
            m_retryAt = ctx.now + m_def->retryDelay;
            return ActionStatus::Running;
        }
        return finish(ctx, ActionStatus::Failed, ActionFailure::ExecutionFailed);
    case ActionStatus::Cancelled: return finish(ctx, ActionStatus::Cancelled, ActionFailure::Cancelled);
    case ActionStatus::TimedOut: return finish(ctx, ActionStatus::TimedOut, ActionFailure::Timeout);
    default: return ActionStatus::Running;
    }
}

void ActionRunner::cancel(TickContext& ctx) {
    if (m_result.status != ActionStatus::Running && m_result.status != ActionStatus::Suspended) {
        return;
    }
    if (m_action) {
        Action* a = m_action.get();
        (void)guarded([&] { a->cancel(ctx); });
    }
    finish(ctx, ActionStatus::Cancelled, ActionFailure::Cancelled);
}

void ActionRunner::suspend(TickContext& ctx) {
    if (m_result.status != ActionStatus::Running) {
        return;
    }
    m_result.status = ActionStatus::Suspended;
    m_suspendedAt = ctx.now;
    if (m_action) {
        Action* a = m_action.get();
        (void)guarded([&] { a->onSuspend(ctx); });
    }
}

void ActionRunner::resume(TickContext& ctx) {
    if (m_result.status != ActionStatus::Suspended) {
        return;
    }
    if (ctx.now > m_suspendedAt) {
        m_pausedDuration += (ctx.now - m_suspendedAt);
    }
    m_result.status = ActionStatus::Running;
    if (m_action) {
        Action* a = m_action.get();
        (void)guarded([&] { a->onResume(ctx); });
    }
}

void ActionRunner::assign(std::shared_ptr<const ActionDefinition> definition) noexcept {
    if (definition != m_def) {
        m_spare.reset();
        m_def = std::move(definition);
    }
    reset();
}

void ActionRunner::reset() noexcept {
    m_action.reset();
    m_result = ActionResult{};
    m_pausedDuration = Duration{0};
    m_suspendedAt = Duration{0};
    m_waitingRetry = false;
}

} // namespace cognoryta
