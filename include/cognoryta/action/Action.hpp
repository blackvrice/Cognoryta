#pragma once
// Action — 행동 정의 · 실행 (Action 타깃).
//
// 수명 주기 (ActionRunner 가 관리):
//   Ready → [precondition] → validate → start → update/poll ... → Succeeded | Failed | Cancelled | TimedOut → cleanup
//   실패 시 maxRetries 만큼 retryDelay 뒤 다시 start. 최종 실패면 compensateOnFailure 일 때 compensate 를 부른다.
//
//   class MoveTo final : public Action {
//       ActionStatus start(TickContext& c) override { ...요청...; return ActionStatus::Running; }
//       ActionStatus update(TickContext& c) override { return arrived ? ActionStatus::Succeeded : ActionStatus::Running; }
//       void cancel(TickContext& c) override { ...중단 요청... }
//   };
//   ActionRegistry reg;
//   reg.add(ActionDefinition::make<MoveTo>("MoveTo"_n).withTimeout(10s).withRetries(2));
//   reg.add(ActionDefinition::fromFunction("Log"_n, [](TickContext& c) { ...; return ActionStatus::Succeeded; }));
//   reg.add(ActionDefinition::async("Compute"_n, [](const CancellationToken& t) { ...; return true; }));
//
// 정의 (ActionDefinition) 는 불변 · 공유 (shared_ptr<const>) 하고, 실행 상태 (Action 인스턴스) 는 사용 지점마다 따로 만든다
//   → 많은 Agent 가 한 정의를 나눈다.
// 복구: Rollback 은 자동으로 하지 않는다. 외부에 이미 일어난 변화를 되돌릴 수 있다고 가정하지 않는다 — 되돌릴 수 있는
//   작업만 사용자가 compensate() 로 처리한다.
// 예외: 사용자 Action 이 던진 예외는 ActionRunner 가 잡아 Failed (ActionFailure::Exception) 로 바꾼다.
// 스레드: ThreadAffinity::CallerThread Action 은 갱신을 부른 스레드에서만 실행된다 (병렬 작업 스레드에서 시작하면
//   ActionFailure::ThreadAffinity 로 실패). 그런 Action 을 쓰는 Agent 는 AgentAffinity::CallerThread 로 만든다.

#include <functional>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cognoryta/condition/Condition.hpp>
#include <cognoryta/context/Context.hpp>
#include <cognoryta/core/Budget.hpp>
#include <cognoryta/core/Name.hpp>
#include <cognoryta/core/Types.hpp>
#include <cognoryta/value/Value.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

enum class ActionStatus : u8 { Ready = 0, Running, Suspended, Succeeded, Failed, Cancelled, TimedOut };
enum class ActionFailure : u8 {
    None = 0,
    PreconditionFailed,
    ValidationFailed,
    ExecutionFailed,
    Timeout,
    Cancelled,
    ThreadAffinity,
    Exception,
};
enum class ThreadAffinity : u8 { Any = 0, CallerThread };

[[nodiscard]] const char* actionStatusName(ActionStatus s) noexcept;
[[nodiscard]] const char* actionFailureName(ActionFailure f) noexcept;
[[nodiscard]] constexpr bool isFinished(ActionStatus s) noexcept {
    return s == ActionStatus::Succeeded || s == ActionStatus::Failed || s == ActionStatus::Cancelled ||
           s == ActionStatus::TimedOut;
}

class Action {
public:
    virtual ~Action() = default;
    // 시작 전 검사 (입력 · 자원). 실패하면 start 없이 Failed (ValidationFailed).
    virtual VoidResult validate(TickContext&) { return {}; }
    // Running · Succeeded · Failed 중 하나를 돌려준다
    virtual ActionStatus start(TickContext& ctx) = 0;
    // Running 동안 tick 마다 불린다
    virtual ActionStatus update(TickContext&) { return ActionStatus::Succeeded; }
    // Running 중 중단될 때 (취소 · 제한 시간 · 상위 행동의 중단)
    virtual void cancel(TickContext&) {}
    virtual void onSuspend(TickContext&) {}
    virtual void onResume(TickContext&) {}
    // 끝날 때 항상 (성공 · 실패 · 취소 모두) 한 번
    virtual void cleanup(TickContext&) {}
    // 최종 실패 뒤 사용자 정의 복구 (compensateOnFailure 일 때)
    virtual void compensate(TickContext&) {}
};

struct ActionDefinition {
    using Factory = std::function<std::unique_ptr<Action>()>;

    Name id;
    Factory factory;
    Condition precondition;                         // 비어 있으면 항상 true
    std::vector<std::pair<Name, Value>> effects;    // 성공하면 TickContext::blackboard 에 쓴다
    Duration timeout{0};                            // 0 = 없음 (첫 start 부터 잰다, 재시도 포함)
    u32 maxRetries = 0;
    Duration retryDelay{0};
    bool interruptible = true;                      // false: FSM 전이 · Reactive BT 가 끝날 때까지 기다린다
    bool compensateOnFailure = false;
    ThreadAffinity affinity = ThreadAffinity::Any;
    i32 priority = 0;
    f64 cost = 1.0;
    // true: 끝난 인스턴스를 다음 start 에 다시 쓴다 (매 실행마다 factory 할당을 하지 않는다).
    //   상태가 없거나 start 에서 상태를 모두 다시 정하는 Action 만 켠다. fromFunction 은 true.
    bool reuseInstance = false;

    template <class T, class... Args>
    [[nodiscard]] static ActionDefinition make(Name id, Args... args) {
        ActionDefinition d;
        d.id = id;
        d.factory = [args...]() -> std::unique_ptr<Action> { return std::make_unique<T>(args...); };
        return d;
    }
    // 매 tick 불리는 함수 하나 (start 와 update 가 같다). 상태 없는 간단한 행동용.
    [[nodiscard]] static ActionDefinition fromFunction(Name id, std::function<ActionStatus(TickContext&)> fn);
    // Executor 에서 work 를 실행하고 완료를 기다린다 (true = 성공). 취소하면 토큰이 켜진다 — work 가 확인해야 멈춘다.
    [[nodiscard]] static ActionDefinition async(Name id, std::function<bool(const CancellationToken&)> work);

    ActionDefinition&& withTimeout(Duration d) && {
        timeout = d;
        return std::move(*this);
    }
    ActionDefinition&& withRetries(u32 n, Duration delay = Duration{0}) && {
        maxRetries = n;
        retryDelay = delay;
        return std::move(*this);
    }
    ActionDefinition&& withPrecondition(Condition c) && {
        precondition = std::move(c);
        return std::move(*this);
    }
    ActionDefinition&& withEffect(Name key, Value v) && {
        effects.emplace_back(key, std::move(v));
        return std::move(*this);
    }
    ActionDefinition&& withAffinity(ThreadAffinity a) && {
        affinity = a;
        return std::move(*this);
    }
    ActionDefinition&& uninterruptible() && {
        interruptible = false;
        return std::move(*this);
    }
    ActionDefinition&& withCompensation() && {
        compensateOnFailure = true;
        return std::move(*this);
    }
};

// Action ID → 정의. 등록은 설정 단계에서, 조회는 실행 중 여러 스레드에서 (등록과 겹치지 않을 때) 해도 된다.
class ActionRegistry {
public:
    VoidResult add(ActionDefinition definition);   // ID 중복 → AlreadyExists, factory 없음 → InvalidArgument
    VoidResult replace(ActionDefinition definition); // 있으면 바꾼다 (이미 실행 중인 인스턴스는 옛 정의를 계속 쓴다)
    bool remove(Name id);
    [[nodiscard]] std::shared_ptr<const ActionDefinition> find(Name id) const;
    [[nodiscard]] std::vector<Name> ids() const;
    [[nodiscard]] usize size() const noexcept { return m_defs.size(); }

private:
    std::unordered_map<Name, std::shared_ptr<const ActionDefinition>> m_defs;
};

struct ActionResult {
    ActionStatus status = ActionStatus::Ready;
    ActionFailure failure = ActionFailure::None;
    u32 attempts = 0;
    Duration elapsed{0};
};

// Action 하나의 실행 상태. BT Action 노드 · FSM 상태 활동 · 직접 실행에서 쓴다.
class ActionRunner {
public:
    ActionRunner() = default;
    explicit ActionRunner(std::shared_ptr<const ActionDefinition> definition);
    // 정의를 바꾸고 처음 상태로 (같은 정의면 재사용 인스턴스를 유지한다). 실행 중이면 먼저 cancel 해야 한다.
    void assign(std::shared_ptr<const ActionDefinition> definition) noexcept;
    ~ActionRunner();
    ActionRunner(ActionRunner&&) noexcept;
    ActionRunner& operator=(ActionRunner&&) noexcept;
    ActionRunner(const ActionRunner&) = delete;
    ActionRunner& operator=(const ActionRunner&) = delete;

    // 한 단계 진행. 끝난 뒤 다시 부르면 끝난 상태를 그대로 돌려준다 (다시 시작하려면 reset).
    ActionStatus tick(TickContext& ctx);
    // Running · Suspended 면 cancel + cleanup → Cancelled. 그 밖에는 아무 일도 없다.
    void cancel(TickContext& ctx);
    void suspend(TickContext& ctx);
    void resume(TickContext& ctx);
    // Ready 로. 실행 중이던 인스턴스는 cancel 콜백 없이 파괴된다 (먼저 cancel 하는 것이 원칙).
    void reset() noexcept;

    [[nodiscard]] ActionStatus status() const noexcept { return m_result.status; }
    [[nodiscard]] const ActionResult& result() const noexcept { return m_result; }
    [[nodiscard]] const ActionDefinition* definition() const noexcept { return m_def.get(); }
    [[nodiscard]] bool interruptible() const noexcept { return m_def == nullptr || m_def->interruptible; }

private:
    ActionStatus finish(TickContext& ctx, ActionStatus status, ActionFailure failure);
    void releaseInstance() noexcept;
    ActionStatus startAttempt(TickContext& ctx);

    std::shared_ptr<const ActionDefinition> m_def;
    std::unique_ptr<Action> m_action;
    std::unique_ptr<Action> m_spare; // reuseInstance: 끝난 인스턴스 (다음 start 에 다시 쓴다)
    ActionResult m_result;
    Duration m_firstStart{0};
    Duration m_retryAt{0};
    Duration m_suspendedAt{0};
    Duration m_pausedDuration{0};
    bool m_waitingRetry = false;
};

} // namespace cognoryta
