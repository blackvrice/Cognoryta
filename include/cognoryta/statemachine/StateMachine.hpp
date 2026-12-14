#pragma once
// Finite State Machine (StateMachine 타깃).
//
//   StateMachineBuilder b("Device"_n);
//   b.state({.id = "Idle"_n});
//   b.state({.id = "Init"_n, .activity = "Initialize"_n});               // 상태에 있는 동안 실행할 Action
//   b.state({.id = "Error"_n, .onEnter = [](TickContext& c) { ... }});
//   b.state({.id = "Done"_n, .final = true});
//   b.initial("Idle"_n);
//   b.onEvent("Idle"_n, "Init"_n, "Start"_n);                             // 이벤트 전이
//   b.onSuccess("Init"_n, "Done"_n);                                      // 활동 성공 시
//   b.onFailure("Init"_n, "Error"_n);
//   b.onCondition("Error"_n, "Idle"_n, Condition::isTrue("reset"_n));    // 조건 전이 (Guard)
//   b.onTimeout("Init"_n, "Error"_n, 5s);                                 // 상태에 머문 시간
//   b.onEvent(Name{}, "Error"_n, "Fault"_n);                              // from 이 무효 Name = 어느 상태에서나
//   auto def = b.build(&registry).value();                               // 검증 (아래)
//   StateMachine fsm(def);                                                // 인스턴스 — 정의는 여러 Agent 가 공유
//   fsm.tick(ctx);
//
// 한 tick 의 순서: (1) 이벤트 (inbox + dispatchEvent 큐) 로 전이  (2) 현재 상태 활동 · onUpdate  (3) 조건 · 시간 ·
//   활동 완료 전이를 연쇄 평가 (새 상태에서 바로 참인 전이를 이어서) — 연쇄는 maxTransitionsPerTick 까지
//   (넘으면 TransitionLimit 추적, 이번 tick 을 끝낸다: 무한 전이 방지).
// 전이 선택: priority 가 큰 것 → 선언 순서. 같은 상태에서 어느 상태 전이 (from 무효) 보다 그 상태의 전이가 먼저 (같은 우선순위일 때).
// 전이 종류: External (exit → effect → enter; 자기 자신으로 가면 Self Transition 으로 다시 들어간다) ·
//   Internal (상태를 떠나지 않고 effect 만, to 는 무시).
// interruptible=false 인 활동이 실행 중이면 그 상태의 전이를 평가하지 않는다 (abort 는 항상 취소).
// final 상태에 들어가면 그 상태의 finalStatus (기본 Success) 로 끝난다.
//
// 검증 (build): 상태 ID 중복 · 초기 상태 없음/없는 상태 · 없는 상태로의 전이 · 이벤트 전이에 이벤트 없음 ·
//   같은 출발 · 같은 트리거 · 같은 우선순위의 무조건 전이 둘 (모호) · 등록되지 않은 활동 Action (registry 를 주면) ·
//   너무 깊은 조건. 경고 (validate 의 warnings): 초기 상태에서 도달할 수 없는 상태 · 나가는 전이가 없는 비-final 상태.
// HFSM · Parallel Region · History State 는 0.2.0 (ROADMAP.md).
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

struct StateDesc {
    Name id;
    Name activity;          // 상태에 있는 동안 실행할 Action (무효 Name = 없음)
    StateCallback onEnter;  // Entry Action
    StateCallback onExit;   // Exit Action
    StateCallback onUpdate; // 매 tick (활동 뒤)
    bool final = false;
    Status finalStatus = Status::Success;
};

enum class TransitionTrigger : u8 {
    Condition = 0,     // guard 가 참이면
    Event,             // event 를 받았고 guard 가 참이면
    Timeout,           // 상태에 timeout 이상 머물렀고 guard 가 참이면
    ActivitySucceeded, // 활동 Action 이 성공했고 guard 가 참이면
    ActivityFailed,    // 활동 Action 이 실패 · 취소 · 시간 초과
    ActivityFinished,  // 둘 다
};
enum class TransitionKind : u8 { External = 0, Internal };

// 조건 전이를 고르는 순서
//   StateFirst  지금 상태의 전이 (우선순위 → 선언 순) 를 먼저 보고, 어느 상태 전이는 그보다 우선순위가 높을 때만 이긴다
//               (기본 — 동점이면 지금 상태의 전이)
//   Unified     지금 상태의 전이와 어느 상태 전이를 한 목록으로 (우선순위 내림 → 선언 순) 평가해 처음 참인 것
//               (guard 를 이 순서대로 평가한다 — 부작용 · 난수 소비 순서가 정의 순서를 따른다)
enum class TransitionOrder : u8 { StateFirst = 0, Unified };

struct TransitionDesc {
    Name from;          // 무효 Name = 어느 상태에서나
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

    StateMachineBuilder& onCondition(Name from, Name to, Condition guard, i32 priority = 0);
    StateMachineBuilder& onEvent(Name from, Name to, Name event, Condition guard = {}, i32 priority = 0);
    StateMachineBuilder& onTimeout(Name from, Name to, Duration after, i32 priority = 0);
    StateMachineBuilder& onSuccess(Name from, Name to, i32 priority = 0);
    StateMachineBuilder& onFailure(Name from, Name to, i32 priority = 0);
    StateMachineBuilder& onFinished(Name from, Name to, i32 priority = 0);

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
};

class StateMachineDefinition {
public:
    struct State {
        StateDesc desc;
        std::shared_ptr<const ActionDefinition> activity; // build 때 찾은 정의 (없으면 실행 시 registry)
        std::vector<u32> transitions;                       // 이 상태에서 나가는 전이 (우선순위 순)
    };
    struct Transition {
        TransitionDesc desc;
        u32 from; // kAnyState = 어느 상태에서나
        u32 to;
    };
    static constexpr u32 kAnyState = 0xFFFF'FFFFu;

    [[nodiscard]] Name name() const noexcept { return m_name; }
    [[nodiscard]] const std::vector<State>& states() const noexcept { return m_states; }
    [[nodiscard]] const std::vector<Transition>& transitions() const noexcept { return m_transitions; }
    [[nodiscard]] const std::vector<u32>& anyStateTransitions() const noexcept { return m_any; }
    [[nodiscard]] u32 initialState() const noexcept { return m_initial; }
    [[nodiscard]] u32 maxTransitionsPerTick() const noexcept { return m_maxTransitions; }
    [[nodiscard]] TransitionOrder transitionOrder() const noexcept { return m_order; }
    [[nodiscard]] std::optional<u32> findState(Name id) const noexcept;

private:
    friend class StateMachineBuilder;
    Name m_name;
    std::vector<State> m_states;
    std::vector<Transition> m_transitions;
    std::vector<u32> m_any;
    u32 m_initial = 0;
    u32 m_maxTransitions = 16;
    TransitionOrder m_order = TransitionOrder::StateFirst;
};

// 저장 · 복원 가능한 실행 상태. 활동 Action 의 진행은 저장하지 않는다 — 복원하면 현재 상태의 활동이 처음부터 다시 시작된다.
struct StateMachineSnapshot {
    Name definition;
    u32 state = 0;
    Duration stateTime{0}; // 상태에 들어간 뒤 지난 시간
    Status status = Status::Idle;
    bool started = false;
    u64 transitions = 0;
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

    [[nodiscard]] Name currentState() const noexcept;
    [[nodiscard]] u32 currentStateIndex() const noexcept { return m_current; }
    [[nodiscard]] Duration timeInState(Duration now) const noexcept { return now - m_enterTime; }
    [[nodiscard]] u64 transitionCount() const noexcept { return m_transitionCount; }
    [[nodiscard]] ActionStatus activityStatus() const noexcept { return m_activity.status(); }
    [[nodiscard]] const StateMachineDefinition& definition() const noexcept { return *m_def; }

    [[nodiscard]] StateMachineSnapshot snapshot(Duration now) const;
    VoidResult restore(const StateMachineSnapshot& snapshot, Duration now);

private:
    void enter(TickContext& ctx, u32 state);
    void exit(TickContext& ctx);
    void fire(TickContext& ctx, u32 transition);
    [[nodiscard]] bool transitionEnabled(const TickContext& ctx, const StateMachineDefinition::Transition& t,
                                         Name event) const;
    [[nodiscard]] std::optional<u32> select(const TickContext& ctx, Name event, bool eventPhase) const;
    [[nodiscard]] bool locked() const noexcept;

    std::shared_ptr<const StateMachineDefinition> m_def;
    std::shared_ptr<const ActionRegistry> m_registry;
    std::vector<Name> m_scratchEvents; // tick 의 이벤트 목록 (용량 재사용)
    std::vector<ActionRunner> m_parked; // 상태별 활동 실행기 (재사용 인스턴스 보관)
    ActionRunner m_activity;
    std::vector<Name> m_queue;
    u32 m_current = 0;
    Duration m_enterTime{0};
    Status m_status = Status::Idle;
    bool m_started = false;
    u64 m_transitionCount = 0;
};

} // namespace cognoryta
