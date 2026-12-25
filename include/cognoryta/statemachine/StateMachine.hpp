#pragma once
// Finite State Machine · Hierarchical State Machine (HFSM) · Statechart (StateMachine 타깃).
//
// 기존 단일 FSM API 를 100% 유지하면서 다음 기능을 확장한다 (v0.2.0):
//   - HFSM: parent / child / Composite / Initial / Final / Nested State, LCA 기반 Exit→Entry 순서,
//     External · Internal · Local · Global(from=무효) 전이
//   - Statechart: Parallel State · Orthogonal Region (논리적 동시 실행) · Shallow/Deep History ·
//     Choice · Junction · Fork · Join · Completion Event · Deferred Event
//   - Hot Reload: Restart · PreserveCompatibleState · FinishCurrentAction · CancelAndRestart (실패 시 Rollback)
//
// 스레드 안전: 정의는 불변 — 여러 인스턴스가 여러 스레드에서 공유해도 된다. 인스턴스는 한 스레드가 쓴다.

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <cognoryta/action/Action.hpp>
#include <cognoryta/action/Behavior.hpp>
#include <cognoryta/condition/Condition.hpp>
#include <cognoryta/core/Name.hpp>
#include <cognoryta/core/Types.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

using StateCallback = std::function<void(TickContext&)>;

enum class StateKind : u8 {
    Simple = 0,     // 일반 리프 상태
    Composite,      // 자식 상태를 가지는 계층 상태 (initialChild 필수)
    Parallel,       // 여러 Orthogonal Region 을 동시에 활성화하는 병렬 상태
    Region,         // Parallel 상태의 직계 자식 영역 (initialChild 필수)
    ShallowHistory, // 부모 Composite 를 떠날 때 직계 활성 자식을 기억 · 복원
    DeepHistory,    // 부모 Composite 를 떠날 때 리프 활성 경로를 기억 · 복원
    Choice,         // 동적 분기 의사 상태 (진입 시 조건이 참인 첫 나가는 전이로 즉시 분기)
    Junction,       // 정적 분기/합류 의사 상태
    Fork,           // Parallel 상태의 여러 영역으로 동시 분기 (forkTargets)
    Join,           // Parallel 상태의 영역들이 완료/합류했을 때 전이
    Final,          // 완료 상태 (부모가 있으면 Completion 이벤트, 루트이면 FSM 종료)
};

[[nodiscard]] const char* stateKindName(StateKind kind) noexcept;

struct StateDesc {
    Name id;
    Name activity;          // 상태에 있는 동안 실행할 Action (무효 Name = 없음)
    StateCallback onEnter;  // Entry Action
    StateCallback onExit;   // Exit Action
    StateCallback onUpdate; // 매 tick (활동 뒤)
    bool final = false;
    Status finalStatus = Status::Success;

    // --- HFSM · Statechart 확장 (v0.2.0) ---
    Name parent;                         // 부모 상태 ID (무효 Name = 루트 레벨)
    StateKind kind = StateKind::Simple;  // 상태 종류
    Name initialChild;                   // Composite · Region 의 초기 자식 상태
    Name historyDefault;                 // ShallowHistory · DeepHistory 기록이 없을 때 진입할 기본 상태
    std::vector<Name> deferredEvents;    // 이 상태가 활성일 때 미처리 시 보류할 이벤트 목록
    std::vector<Name> forkTargets;       // Fork 의사 상태가 동시 진입할 대상 상태들
};

enum class TransitionTrigger : u8 {
    Condition = 0,     // guard 가 참이면
    Event,             // event 를 받았고 guard 가 참이면
    Timeout,           // 상태에 timeout 이상 머물렀고 guard 가 참이면
    ActivitySucceeded, // 활동 Action 이 성공했고 guard 가 참이면
    ActivityFailed,    // 활동 Action 이 실패 · 취소 · 시간 초과
    ActivityFinished,  // 둘 다
    Completion,        // Composite/Parallel 자식이 Final 에 도달했을 때 (v0.2.0)
};

enum class TransitionKind : u8 {
    External = 0, // LCA 기반 Exit → Effect → Enter (자기 전이 시 재진입)
    Internal,     // 상태를 떠나지 않고 Effect 만 실행 (to 무시)
    Local,        // HFSM 로컬 전이: from 이 to 의 조상일 때 from 자신은 Exit/Enter 하지 않음
};

enum class TransitionOrder : u8 { StateFirst = 0, Unified };

struct TransitionDesc {
    Name from;          // 무효 Name = 어느 상태에서나 (Global Transition)
    Name to;
    TransitionTrigger trigger = TransitionTrigger::Condition;
    Name event;
    Condition guard;    // 비어 있으면 참
    Duration timeout{0};
    i32 priority = 0;
    TransitionKind kind = TransitionKind::External;
    StateCallback effect; // 전이 중 (exit 뒤, enter 앞)
};

struct ValidationReport {
    std::vector<std::string> errors;
    std::vector<std::string> warnings;
    [[nodiscard]] bool ok() const noexcept { return errors.empty(); }
    [[nodiscard]] std::string summary() const;
};

class StateMachineDefinition;

class StateMachineBuilder {
public:
    explicit StateMachineBuilder(Name name = Name{});

    StateMachineBuilder& state(StateDesc desc);
    StateMachineBuilder& transition(TransitionDesc desc);
    StateMachineBuilder& initial(Name id);
    StateMachineBuilder& maxTransitionsPerTick(u32 n);
    StateMachineBuilder& transitionOrder(TransitionOrder order);
    StateMachineBuilder& version(u32 v);
    StateMachineBuilder& revision(u32 r);

    // 계층/Statechart 편의 빌더
    StateMachineBuilder& composite(Name id, Name initialChild, Name parent = Name{}, Name activity = Name{});
    StateMachineBuilder& parallel(Name id, Name parent = Name{});
    StateMachineBuilder& region(Name id, Name parent, Name initialChild);
    StateMachineBuilder& history(Name id, Name parent, bool deep = false, Name defaultTarget = Name{});
    StateMachineBuilder& choice(Name id, Name parent = Name{});
    StateMachineBuilder& junction(Name id, Name parent = Name{});
    StateMachineBuilder& fork(Name id, std::vector<Name> targets, Name parent = Name{});
    StateMachineBuilder& join(Name id, Name parent = Name{});

    StateMachineBuilder& onCondition(Name from, Name to, Condition guard, i32 priority = 0);
    StateMachineBuilder& onEvent(Name from, Name to, Name event, Condition guard = {}, i32 priority = 0);
    StateMachineBuilder& onTimeout(Name from, Name to, Duration after, i32 priority = 0);
    StateMachineBuilder& onSuccess(Name from, Name to, i32 priority = 0);
    StateMachineBuilder& onFailure(Name from, Name to, i32 priority = 0);
    StateMachineBuilder& onFinished(Name from, Name to, i32 priority = 0);
    StateMachineBuilder& onCompletion(Name from, Name to, Condition guard = {}, i32 priority = 0);
    StateMachineBuilder& onLocal(Name from, Name to, Name event, Condition guard = {}, i32 priority = 0);

    [[nodiscard]] ValidationReport validate(const ActionRegistry* registry = nullptr) const;
    // 검증 오류가 있으면 ValidationFailed (메시지에 모든 오류). registry 가 있으면 활동 Action 을 미리 찾아 둔다.
    [[nodiscard]] Result<std::shared_ptr<const StateMachineDefinition>> build(const ActionRegistry* registry = nullptr) const;

private:
    Name m_name;
    std::vector<StateDesc> m_states;
    std::vector<TransitionDesc> m_transitions;
    Name m_initial;
    u32 m_maxTransitions = 16;
    TransitionOrder m_order = TransitionOrder::StateFirst;
    u32 m_version = 1;
    u32 m_revision = 1;
};

class StateMachineDefinition {
public:
    static constexpr u32 kAnyState = 0xFFFF'FFFFu;
    static constexpr u32 kNoState = 0xFFFF'FFFFu;

    struct State {
        StateDesc desc;
        std::shared_ptr<const ActionDefinition> activity; // build 때 찾은 정의 (없으면 실행 시 registry)
        std::vector<u32> transitions;                       // 이 상태에서 나가는 전이 (우선순위 순)
        u32 parent = kNoState;
        u32 initialChild = kNoState;
        u32 historyDefault = kNoState;
        u32 depth = 0;
        std::vector<u32> children;
        std::vector<u32> forkTargetIndices;
    };
    struct Transition {
        TransitionDesc desc;
        u32 from; // kAnyState = 어느 상태에서나
        u32 to;
    };

    [[nodiscard]] Name name() const noexcept { return m_name; }
    [[nodiscard]] u32 version() const noexcept { return m_version; }
    [[nodiscard]] u32 revision() const noexcept { return m_revision; }
    [[nodiscard]] const std::vector<State>& states() const noexcept { return m_states; }
    [[nodiscard]] const std::vector<Transition>& transitions() const noexcept { return m_transitions; }
    [[nodiscard]] const std::vector<u32>& anyStateTransitions() const noexcept { return m_any; }
    [[nodiscard]] u32 initialState() const noexcept { return m_initial; }
    [[nodiscard]] u32 maxTransitionsPerTick() const noexcept { return m_maxTransitions; }
    [[nodiscard]] TransitionOrder transitionOrder() const noexcept { return m_order; }
    [[nodiscard]] bool hasHierarchy() const noexcept { return m_hasHierarchy; }
    [[nodiscard]] std::optional<u32> findState(Name id) const noexcept;
    [[nodiscard]] bool isAncestor(u32 ancestor, u32 descendant) const noexcept;
    [[nodiscard]] u32 lowestCommonAncestor(u32 a, u32 b) const noexcept;

private:
    friend class StateMachineBuilder;
    Name m_name;
    std::vector<State> m_states;
    std::vector<Transition> m_transitions;
    std::vector<u32> m_any;
    u32 m_initial = 0;
    u32 m_maxTransitions = 16;
    TransitionOrder m_order = TransitionOrder::StateFirst;
    u32 m_version = 1;
    u32 m_revision = 1;
    bool m_hasHierarchy = false;
};

// 저장 · 복원 가능한 실행 상태. 활동 Action 의 진행은 저장하지 않는다 — 복원하면 현재 상태의 활동이 처음부터 다시 시작된다.
struct StateMachineSnapshot {
    Name definition;
    u32 state = 0;
    Duration stateTime{0}; // 상태에 들어간 뒤 지난 시간
    Status status = Status::Idle;
    bool started = false;
    u64 transitions = 0;
    std::vector<u32> activeStates; // 계층/병렬 상태용 (비어 있으면 단일 state 사용)
};

class StateMachine final : public Behavior {
public:
    // registry: build 때 찾지 못한 활동 Action 을 실행 시 찾는다 (nullptr 가능)
    explicit StateMachine(std::shared_ptr<const StateMachineDefinition> definition,
                          std::shared_ptr<const ActionRegistry> registry = nullptr);

    Status tick(TickContext& ctx) override;
    void abort(TickContext& ctx) override;
    void reset() override;
    [[nodiscard]] Status status() const noexcept override { return m_status; }
    [[nodiscard]] Name kind() const noexcept override;
    void hash(axiontela::Fnv1a64& h) const override;

    // 다음 tick 에 처리할 이벤트 (inbox 이벤트 뒤에, 넣은 순서로). 큐 한도 256 — 넘으면 RateLimited.
    VoidResult dispatchEvent(Name event);
    // 바로 다른 상태로 (현재 상태 exit · 활동 취소 → enter). 외부 제어 · 복구용.
    VoidResult forceState(TickContext& ctx, Name state);
    // 실행 중 정의 교체 (Hot Reload). 실패 시 기존 정의와 상태가 그대로 유지된다 (Rollback).
    VoidResult reload(std::shared_ptr<const StateMachineDefinition> newDefinition,
                      HotReloadPolicy policy = HotReloadPolicy::PreserveCompatibleState, TickContext* ctx = nullptr);
    [[nodiscard]] bool hasPendingReload() const noexcept { return m_pendingReload != nullptr; }

    [[nodiscard]] Name currentState() const noexcept;
    [[nodiscard]] u32 currentStateIndex() const noexcept { return m_current; }
    [[nodiscard]] std::vector<Name> activeStates() const;
    [[nodiscard]] bool isStateActive(Name id) const noexcept;
    [[nodiscard]] Duration timeInState(Duration now) const noexcept { return now - m_enterTime; }
    [[nodiscard]] u64 transitionCount() const noexcept { return m_transitionCount; }
    [[nodiscard]] ActionStatus activityStatus() const noexcept { return m_activity.status(); }
    [[nodiscard]] const StateMachineDefinition& definition() const noexcept { return *m_def; }

    [[nodiscard]] StateMachineSnapshot snapshot(Duration now) const;
    VoidResult restore(const StateMachineSnapshot& snapshot, Duration now);

private:
    // 단일 FSM 고속 경로 (v0.1.0 호환)
    void enter(TickContext& ctx, u32 state);
    void exit(TickContext& ctx);
    void fire(TickContext& ctx, u32 transition);
    [[nodiscard]] bool transitionEnabled(const TickContext& ctx, const StateMachineDefinition::Transition& t,
                                         Name event) const;
    [[nodiscard]] std::optional<u32> select(const TickContext& ctx, Name event, bool eventPhase) const;
    [[nodiscard]] bool locked() const noexcept;

    // HFSM · Statechart 경로 (v0.2.0)
    Status tickHierarchy(TickContext& ctx);
    void initHierarchyStorage();
    void enterStateTree(TickContext& ctx, u32 state, u32 stopAncestor);
    void enterSingleState(TickContext& ctx, u32 state);
    void enterDownward(TickContext& ctx, u32 state, u32 pseudoDepth);
    void exitSubtree(TickContext& ctx, u32 state);
    void recordHistory(u32 compositeState);
    void fireHierarchy(TickContext& ctx, u32 transition);
    [[nodiscard]] bool isStateCompleted(u32 state) const noexcept;
    [[nodiscard]] bool hierarchyTransitionEnabled(const TickContext& ctx, const StateMachineDefinition::Transition& t,
                                                  u32 ownerState, Name event) const;
    [[nodiscard]] std::optional<u32> selectFromSubtree(const TickContext& ctx, u32 root, Name event,
                                                       bool eventPhase) const;
    [[nodiscard]] bool isEventDeferred(Name event) const noexcept;
    [[nodiscard]] bool hierarchyLocked(u32 root) const noexcept;
    void applyPendingReload(TickContext& ctx);

    std::shared_ptr<const StateMachineDefinition> m_def;
    std::shared_ptr<const ActionRegistry> m_registry;
    std::vector<Name> m_scratchEvents; // tick 의 이벤트 목록 (용량 재사용)
    std::vector<ActionRunner> m_parked; // 상태별 활동 실행기 (재사용 인스턴스 보관)
    ActionRunner m_activity;
    std::vector<Name> m_queue;
    std::vector<Name> m_deferred;       // Deferred Events (상태 전환 후 재평가)
    u32 m_current = 0;
    Duration m_enterTime{0};
    Status m_status = Status::Idle;
    bool m_started = false;
    u64 m_transitionCount = 0;

    // HFSM · Statechart 상태 저장 (hasHierarchy() 일 때만 할당)
    std::vector<u8> m_active;
    std::vector<Duration> m_enterTimes;
    std::vector<u32> m_shallowHistory;
    std::vector<std::vector<u32>> m_deepHistory;

    // 지연 Hot Reload (FinishCurrentAction)
    std::shared_ptr<const StateMachineDefinition> m_pendingReload;
    HotReloadPolicy m_pendingReloadPolicy = HotReloadPolicy::Restart;
};

} // namespace cognoryta
