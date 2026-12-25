// Cognoryta v0.2.0 예제: 고급 BehaviorTree · Observer Abort · Dynamic Subtree · Hybrid (HFSM + BT)
#include <cstdio>
#include <memory>

#include <cognoryta/behaviortree/BehaviorTree.hpp>
#include <cognoryta/hybrid/HybridBehavior.hpp>
#include <cognoryta/statemachine/StateMachine.hpp>

using namespace cognoryta;
using namespace cognoryta::literals;

int main() {
    ActionRegistry reg;
    int patrolCancelled = 0;
    int combatHits = 0;
    int gatherTicks = 0;

    class PatrolAction final : public Action {
    public:
        explicit PatrolAction(int* c) : m_c(c) {}
        ActionStatus start(TickContext&) override { return ActionStatus::Running; }
        ActionStatus update(TickContext&) override { return ActionStatus::Running; }
        void cancel(TickContext&) override { ++(*m_c); }
    private:
        int* m_c;
    };

    (void)reg.add(ActionDefinition::make<PatrolAction>("Patrol"_n, &patrolCancelled));
    (void)reg.add(ActionDefinition::fromFunction("Attack"_n, [&](TickContext&) {
        ++combatHits;
        return ActionStatus::Succeeded;
    }));
    (void)reg.add(ActionDefinition::fromFunction("Gather"_n, [&](TickContext&) {
        ++gatherTicks;
        return gatherTicks >= 2 ? ActionStatus::Succeeded : ActionStatus::Running;
    }));

    // 1) Dynamic Subtree + Observer Abort
    auto combatV1 = BehaviorTreeBuilder("CombatSub"_n).action("Attack"_n).build(reg).value();
    auto subtrees = std::make_shared<SubtreeRegistry>();
    (void)subtrees->add("Combat"_n, combatV1);

    auto guardDef = BehaviorTreeBuilder("GuardBT"_n)
                        .memorySelector()
                            .guard(Condition::isTrue("enemySeen"_n), AbortPolicy::LowerPriority)
                                .dynamicSubtree("Combat"_n)
                            .guard(Condition::isTrue("patrolEnabled"_n), AbortPolicy::Self)
                                .action("Patrol"_n)
                        .end()
                        .build(reg)
                        .value();

    BehaviorTree guard(guardDef, subtrees);
    Blackboard bb;
    (void)bb.set("enemySeen"_n, Value(false));
    (void)bb.set("patrolEnabled"_n, Value(true));
    TickContext ctx;
    ctx.blackboard = &bb;

    if (guard.tick(ctx) != Status::Running) {
        return 1;
    }
    // 적 발견 → Observer Abort 로 Patrol 즉시 취소, Dynamic Subtree Combat 실행
    (void)bb.set("enemySeen"_n, Value(true));
    if (guard.tick(ctx) != Status::Success || patrolCancelled != 1 || combatHits != 1) {
        std::fprintf(stderr, "Observer Abort failed (cancelled=%d, hits=%d)\n", patrolCancelled, combatHits);
        return 1;
    }

    // 2) Hybrid: HFSM 상위 상태 + BehaviorTree 세부 행동
    auto gatherBT = BehaviorTreeBuilder("GatherBT"_n).action("Gather"_n).build(reg).value();
    (void)reg.add(makeBehaviorTreeActivity("GatherAct"_n, gatherBT));
    auto workerFsmDef = StateMachineBuilder("Worker"_n)
                            .state({.id = "Idle"_n})
                            .state({.id = "Gathering"_n, .activity = "GatherAct"_n})
                            .state({.id = "Done"_n, .final = true})
                            .initial("Idle"_n)
                            .onEvent("Idle"_n, "Gathering"_n, "Work"_n)
                            .onSuccess("Gathering"_n, "Done"_n)
                            .build(&reg)
                            .value();

    StateMachine worker(workerFsmDef);
    (void)worker.dispatchEvent("Work"_n);
    worker.tick(ctx);
    if (worker.tick(ctx) != Status::Success || gatherTicks != 2) {
        return 1;
    }

    std::printf("[advanced_bt] OK (ObserverAbort cancelled=%d, CombatHits=%d, HybridGather=%d)\n", patrolCancelled,
                combatHits, gatherTicks);
    return 0;
}
