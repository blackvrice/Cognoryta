// Cognoryta v0.2.0 예제: Server Automation (헬스 체크 · 작업 분배 · Timeout · Retry · 장애 복구)
#include <cstdio>

#include <cognoryta/behaviortree/BehaviorTree.hpp>
#include <cognoryta/scheduler/Scheduler.hpp>

using namespace cognoryta;
using namespace cognoryta::literals;

int main() {
    World world({.seed = 7});
    int dispatchAttempts = 0;
    int recovered = 0;

    (void)world.actions().add(ActionDefinition::fromFunction("HealthCheck"_n, [](TickContext& ctx) {
        return ctx.blackboard->getOr(Key<bool>("healthy"_n), true) ? ActionStatus::Succeeded : ActionStatus::Failed;
    }));
    (void)world.actions().add(
        ActionDefinition::fromFunction("DispatchJob"_n, [&](TickContext&) {
            ++dispatchAttempts;
            return dispatchAttempts >= 3 ? ActionStatus::Succeeded : ActionStatus::Failed;
        }).withRetries(3, 50ms).withTimeout(1s));
    (void)world.actions().add(ActionDefinition::fromFunction("RecoverNode"_n, [&](TickContext& ctx) {
        ++recovered;
        (void)ctx.blackboard->set("healthy"_n, Value(true));
        return ActionStatus::Succeeded;
    }));

    auto btDef = BehaviorTreeBuilder("ServerController"_n)
                     .reactiveSelector()
                         .sequence("FaultRecovery"_n)
                             .condition(Condition::eventReceived("NodeFault"_n) || !Condition::isTrue("healthy"_n))
                             .action("RecoverNode"_n)
                         .end()
                         .sequence("NormalFlow"_n)
                             .action("HealthCheck"_n)
                             .action("DispatchJob"_n)
                         .end()
                     .end()
                     .build(world.actions())
                     .value();

    auto agent = world.createAgent({.type = "Controller"_n, .restartOnCompletion = true},
                                   std::make_unique<BehaviorTree>(btDef))
                     .value();
    (void)world.blackboard(agent)->set("healthy"_n, Value(true));

    Scheduler sched(world);
    for (int f = 0; f < 10; ++f) {
        if (f == 1) {
            (void)world.sendEvent(agent, Event{"NodeFault"_n});
        }
        sched.update(50ms);
    }

    if (recovered < 1 || dispatchAttempts < 3) {
        std::fprintf(stderr, "Server automation failed (recovered=%d, dispatchAttempts=%d)\n", recovered,
                     dispatchAttempts);
        return 1;
    }
    std::printf("[server_automation] OK (recovered=%d, dispatchAttempts=%d)\n", recovered, dispatchAttempts);
    return 0;
}
