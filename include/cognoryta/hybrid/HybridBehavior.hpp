#pragma once
// FSM ↔ BehaviorTree 선택적 통합 모듈 (Cognoryta::Hybrid).
//
// StateMachine 과 BehaviorTree 사이에 직접적인 순환 의존성을 만들지 않고,
// 양방향 조합을 제공한다:
//   1) FSM / HFSM State 내부에서 BehaviorTree 실행 (makeBehaviorTreeActivity)
//   2) BehaviorTree Node 내부에서 FSM / HFSM 실행 (makeStateMachineActivity · makeStateMachineNode)
//
// 공유 Blackboard · 공통 Event · Action/Condition 재사용 · 중단/재개 · 실행 결과 전달을 모두 지원한다.

#include <memory>

#include <cognoryta/behaviortree/BehaviorTree.hpp>
#include <cognoryta/statemachine/StateMachine.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

// FSM State 의 activity 로 실행할 BehaviorTree Action.
// 상태에 진입하면 BT 가 reset 되어 실행되고, 상태를 떠나면 BT 가 abort 된다.
// BT Success → ActionStatus::Succeeded, BT Failure → ActionStatus::Failed, BT Running → ActionStatus::Running.
class BehaviorTreeActivity final : public Action {
public:
    explicit BehaviorTreeActivity(std::shared_ptr<const BehaviorTreeDefinition> treeDef,
                                  std::shared_ptr<const SubtreeRegistry> subtrees = nullptr);

    ActionStatus start(TickContext& ctx) override;
    ActionStatus update(TickContext& ctx) override;
    void cancel(TickContext& ctx) override;
    void onSuspend(TickContext& ctx) override;
    void onResume(TickContext& ctx) override;
    void cleanup(TickContext& ctx) override;

    [[nodiscard]] const BehaviorTree& tree() const noexcept { return m_tree; }

private:
    static ActionStatus mapStatus(Status s) noexcept;
    BehaviorTree m_tree;
    bool m_suspended = false;
};

// ActionRegistry 에 등록할 수 있는 BehaviorTree Activity ActionDefinition 생성
[[nodiscard]] ActionDefinition makeBehaviorTreeActivity(Name actionId,
                                                        std::shared_ptr<const BehaviorTreeDefinition> treeDef,
                                                        std::shared_ptr<const SubtreeRegistry> subtrees = nullptr);

// BehaviorTree Action 노드 내부에서 실행할 StateMachine Action.
// 노드가 시작되면 FSM 이 reset 되어 실행되고, 노드가 중단(halt)되면 FSM 이 abort 된다.
// FSM Final Success → Succeeded, Final Failure → Failed, Running → Running.
class StateMachineActivity final : public Action {
public:
    explicit StateMachineActivity(std::shared_ptr<const StateMachineDefinition> fsmDef,
                                  std::shared_ptr<const ActionRegistry> registry = nullptr);

    ActionStatus start(TickContext& ctx) override;
    ActionStatus update(TickContext& ctx) override;
    void cancel(TickContext& ctx) override;
    void onSuspend(TickContext& ctx) override;
    void onResume(TickContext& ctx) override;
    void cleanup(TickContext& ctx) override;

    [[nodiscard]] const StateMachine& stateMachine() const noexcept { return m_fsm; }

private:
    static ActionStatus mapStatus(Status s) noexcept;
    StateMachine m_fsm;
    bool m_suspended = false;
};

// ActionRegistry 에 등록할 수 있는 StateMachine Activity ActionDefinition 생성
[[nodiscard]] ActionDefinition makeStateMachineActivity(Name actionId,
                                                        std::shared_ptr<const StateMachineDefinition> fsmDef,
                                                        std::shared_ptr<const ActionRegistry> registry = nullptr);

} // namespace cognoryta
