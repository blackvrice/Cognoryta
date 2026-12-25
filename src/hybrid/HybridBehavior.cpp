#include <cognoryta/hybrid/HybridBehavior.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

// ---- BehaviorTreeActivity ---------------------------------------------------------------------------------------

BehaviorTreeActivity::BehaviorTreeActivity(std::shared_ptr<const BehaviorTreeDefinition> treeDef,
                                           std::shared_ptr<const SubtreeRegistry> subtrees)
    : m_tree(std::move(treeDef), std::move(subtrees)) {}

ActionStatus BehaviorTreeActivity::mapStatus(Status s) noexcept {
    switch (s) {
    case Status::Success: return ActionStatus::Succeeded;
    case Status::Failure: return ActionStatus::Failed;
    case Status::Aborted: return ActionStatus::Cancelled;
    case Status::Suspended: return ActionStatus::Suspended;
    default: return ActionStatus::Running;
    }
}

ActionStatus BehaviorTreeActivity::start(TickContext& ctx) {
    m_suspended = false;
    m_tree.reset();
    return mapStatus(m_tree.tick(ctx));
}

ActionStatus BehaviorTreeActivity::update(TickContext& ctx) {
    if (m_suspended) {
        return ActionStatus::Suspended;
    }
    return mapStatus(m_tree.tick(ctx));
}

void BehaviorTreeActivity::cancel(TickContext& ctx) {
    m_tree.abort(ctx);
}

void BehaviorTreeActivity::onSuspend(TickContext&) {
    m_suspended = true;
}

void BehaviorTreeActivity::onResume(TickContext&) {
    m_suspended = false;
}

void BehaviorTreeActivity::cleanup(TickContext&) {
    m_suspended = false;
}

ActionDefinition makeBehaviorTreeActivity(Name actionId, std::shared_ptr<const BehaviorTreeDefinition> treeDef,
                                          std::shared_ptr<const SubtreeRegistry> subtrees) {
    ActionDefinition d;
    d.id = actionId;
    d.factory = [treeDef = std::move(treeDef), subtrees = std::move(subtrees)]() -> std::unique_ptr<Action> {
        return std::make_unique<BehaviorTreeActivity>(treeDef, subtrees);
    };
    d.reuseInstance = true;
    return d;
}

// ---- StateMachineActivity ---------------------------------------------------------------------------------------

StateMachineActivity::StateMachineActivity(std::shared_ptr<const StateMachineDefinition> fsmDef,
                                           std::shared_ptr<const ActionRegistry> registry)
    : m_fsm(std::move(fsmDef), std::move(registry)) {}

ActionStatus StateMachineActivity::mapStatus(Status s) noexcept {
    switch (s) {
    case Status::Success: return ActionStatus::Succeeded;
    case Status::Failure: return ActionStatus::Failed;
    case Status::Aborted: return ActionStatus::Cancelled;
    case Status::Suspended: return ActionStatus::Suspended;
    default: return ActionStatus::Running;
    }
}

ActionStatus StateMachineActivity::start(TickContext& ctx) {
    m_suspended = false;
    m_fsm.reset();
    return mapStatus(m_fsm.tick(ctx));
}

ActionStatus StateMachineActivity::update(TickContext& ctx) {
    if (m_suspended) {
        return ActionStatus::Suspended;
    }
    return mapStatus(m_fsm.tick(ctx));
}

void StateMachineActivity::cancel(TickContext& ctx) {
    m_fsm.abort(ctx);
}

void StateMachineActivity::onSuspend(TickContext&) {
    m_suspended = true;
}

void StateMachineActivity::onResume(TickContext&) {
    m_suspended = false;
}

void StateMachineActivity::cleanup(TickContext&) {
    m_suspended = false;
}

ActionDefinition makeStateMachineActivity(Name actionId, std::shared_ptr<const StateMachineDefinition> fsmDef,
                                          std::shared_ptr<const ActionRegistry> registry) {
    ActionDefinition d;
    d.id = actionId;
    d.factory = [fsmDef = std::move(fsmDef), registry = std::move(registry)]() -> std::unique_ptr<Action> {
        return std::make_unique<StateMachineActivity>(fsmDef, registry);
    };
    d.reuseInstance = true;
    return d;
}

} // namespace cognoryta
