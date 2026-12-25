// Cognoryta v0.2.0 예제: 정의 직렬화 (Binary · JSON) 및 Hot Reload (Preserve & Rollback)
#include <cstdio>

#include <cognoryta/behaviortree/BehaviorTree.hpp>
#include <cognoryta/serialization/DefinitionSerializer.hpp>
#include <cognoryta/statemachine/StateMachine.hpp>

using namespace cognoryta;
using namespace cognoryta::literals;

int main() {
    ActionRegistry reg;
    int ticks = 0;
    (void)reg.add(ActionDefinition::fromFunction("Work"_n, [&](TickContext&) {
        ++ticks;
        return ActionStatus::Running;
    }));

    // 1) FSM 정의 생성 → Binary / JSON Round-Trip
    auto v1 = StateMachineBuilder("ServiceFSM"_n)
                  .version(1)
                  .revision(1)
                  .state({.id = "Init"_n})
                  .state({.id = "Running"_n, .activity = "Work"_n})
                  .initial("Init"_n)
                  .onEvent("Init"_n, "Running"_n, "Start"_n)
                  .build(&reg)
                  .value();

    auto bin = serializeStateMachineBinary(*v1).value();
    auto json = serializeStateMachineJson(*v1).value();
    DeserializationContext dctx{&reg, nullptr, nullptr};
    auto loadedBin = deserializeStateMachineBinary(bin, dctx).value();
    auto loadedJson = deserializeStateMachineJson(json, dctx).value();
    if (loadedBin->states().size() != 2 || loadedJson->states().size() != 2) {
        return 1;
    }

    // 2) Hot Reload: 실행 중 v2 정의(Maintenance 상태 추가)로 상태 유지 교체
    StateMachine fsm(loadedBin);
    Blackboard bb;
    TickContext ctx;
    ctx.blackboard = &bb;
    (void)fsm.dispatchEvent("Start"_n);
    fsm.tick(ctx);
    if (fsm.currentState() != "Running"_n) {
        return 1;
    }

    auto v2 = StateMachineBuilder("ServiceFSM"_n)
                  .version(1)
                  .revision(2)
                  .state({.id = "Init"_n})
                  .state({.id = "Running"_n, .activity = "Work"_n})
                  .state({.id = "Maintenance"_n})
                  .initial("Init"_n)
                  .onEvent("Running"_n, "Maintenance"_n, "Maintain"_n)
                  .build(&reg)
                  .value();
    if (!fsm.reload(v2, HotReloadPolicy::PreserveCompatibleState, &ctx)) {
        return 1;
    }
    if (fsm.currentState() != "Running"_n || fsm.definition().revision() != 2) {
        return 1;
    }
    (void)fsm.dispatchEvent("Maintain"_n);
    fsm.tick(ctx);
    if (fsm.currentState() != "Maintenance"_n) {
        return 1;
    }

    // 3) 호환되지 않는 v3 정의 → Rollback 확인
    auto v3Bad = StateMachineBuilder("ServiceFSM"_n).revision(3).state({.id = "Init"_n}).initial("Init"_n).build().value();
    if (fsm.reload(v3Bad, HotReloadPolicy::PreserveCompatibleState, &ctx).has_value()) {
        return 1; // 실패해야 정상
    }
    if (fsm.currentState() != "Maintenance"_n || fsm.definition().revision() != 2) {
        return 1;
    }

    std::printf("[serialization_hotreload] OK (bin=%zu B, json=%zu B, reload rev=%u, rollback verified)\n", bin.size(),
                json.size(), fsm.definition().revision());
    return 0;
}
