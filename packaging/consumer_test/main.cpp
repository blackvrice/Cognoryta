// 패키지 소비자 (C++): 설치된 헤더 · 라이브러리만으로 Agent · BT · FSM · Scheduler 를 쓴다.
#include <cstdio>

#include <cognoryta/behaviortree/BehaviorTree.hpp>
#include <cognoryta/core/Version.hpp>
#include <cognoryta/scheduler/Scheduler.hpp>
#include <cognoryta/statemachine/StateMachine.hpp>

using namespace cognoryta;
using namespace cognoryta::literals;

int main() {
    World world({.seed = 1});
    int done = 0;
    (void)world.actions().add(ActionDefinition::fromFunction("Work"_n, [&](TickContext&) {
        ++done;
        return ActionStatus::Succeeded;
    }));
    BehaviorTreeBuilder b;
    b.sequence().action("Work"_n).wait(10ms).action("Work"_n).end();
    auto tree = b.build(world.actions());
    StateMachineBuilder f;
    f.state({.id = "A"_n}).state({.id = "B"_n, .final = true}).initial("A"_n).onEvent("A"_n, "B"_n, "Go"_n);
    auto fsm = f.build();
    if (!tree || !fsm) {
        return 1;
    }
    auto a = world.createAgent({}, std::make_unique<BehaviorTree>(*tree)).value();
    auto c = world.createAgent({}, std::make_unique<StateMachine>(*fsm)).value();
    (void)world.sendEvent(c, Event{"Go"_n});
    Scheduler s(world, {.workerThreads = 2});
    for (int i = 0; i < 5; ++i) {
        s.update(10ms);
    }
    const bool ok = done == 2 && world.state(a).value() == AgentState::Completed &&
                    world.state(c).value() == AgentState::Completed;
    std::printf("Cognoryta %s consumer: %s\n", COGNORYTA_VERSION_STRING, ok ? "OK" : "FAILED");
    return ok ? 0 : 1;
}
