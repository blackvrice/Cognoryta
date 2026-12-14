#pragma once
// 시험 · 벤치마크 공용 시나리오: 순찰 BT 를 공유하는 경비 Agent 와 장비 FSM Agent 를 섞은 World.
// Behavior 는 자기 로컬 Blackboard · 난수 · 지연 명령만 쓴다 → 병렬 갱신 결과가 직렬과 같아야 한다.

#include <cognoryta/behaviortree/BehaviorTree.hpp>
#include <cognoryta/scheduler/Scheduler.hpp>
#include <cognoryta/statemachine/StateMachine.hpp>

namespace cognoryta_test {

using namespace cognoryta;
using namespace cognoryta::literals;

inline void registerScenarioActions(ActionRegistry& reg) {
    (void)reg.add(ActionDefinition::fromFunction("Patrol"_n, [](TickContext& ctx) {
        Blackboard& bb = *ctx.blackboard;
        const i64 wp = bb.getOr(Key<i64>("waypoint"), 0);
        (void)bb.set(Key<i64>("waypoint"), (wp + 1) % 8);
        // 무작위로 적을 본다 (Agent 마다 시드된 결정론 난수)
        if (ctx.rng != nullptr && ctx.rng->chance(0.05f)) {
            (void)bb.set(Key<bool>("enemy"), true);
        }
        return ActionStatus::Succeeded;
    }));
    (void)reg.add(ActionDefinition::fromFunction("Attack"_n, [](TickContext& ctx) {
        Blackboard& bb = *ctx.blackboard;
        const f64 hp = bb.getOr(Key<f64>("enemyHp"), 3.0) - 1.0;
        (void)bb.set(Key<f64>("enemyHp"), hp);
        if (hp <= 0) {
            (void)bb.set(Key<bool>("enemy"), false);
            (void)bb.set(Key<f64>("enemyHp"), 3.0);
            (void)bb.set(Key<i64>("kills"), bb.getOr(Key<i64>("kills"), 0) + 1);
            return ActionStatus::Succeeded;
        }
        return ActionStatus::Running;
    }));
    (void)reg.add(ActionDefinition::fromFunction("Calibrate"_n, [](TickContext& ctx) {
        Blackboard& bb = *ctx.blackboard;
        const i64 n = bb.getOr(Key<i64>("calib"), 0) + 1;
        (void)bb.set(Key<i64>("calib"), n);
        return n % 3 == 0 ? ActionStatus::Succeeded : ActionStatus::Running;
    }));
    (void)reg.add(ActionDefinition::fromFunction("Measure"_n, [](TickContext& ctx) {
        Blackboard& bb = *ctx.blackboard;
        const f64 v = static_cast<f64>(ctx.rng != nullptr ? ctx.rng->below(100) : 50u);
        (void)bb.set(Key<f64>("reading"), v);
        (void)bb.set(Key<i64>("samples"), bb.getOr(Key<i64>("samples"), 0) + 1);
        return ActionStatus::Succeeded;
    }));
}

inline std::shared_ptr<const BehaviorTreeDefinition> guardTree(const ActionRegistry& reg) {
    BehaviorTreeBuilder b("Guard"_n);
    b.repeat(0)
        .reactiveSelector()
        .sequence().condition(Condition::isTrue("enemy"_n)).action("Attack"_n).end()
        .sequence().action("Patrol"_n).wait(30ms).end()
        .end();
    return b.build(reg).value();
}

inline std::shared_ptr<const StateMachineDefinition> deviceMachine(const ActionRegistry& reg) {
    StateMachineBuilder b("Device"_n);
    b.state({.id = "Calibrate"_n, .activity = "Calibrate"_n});
    b.state({.id = "Measure"_n, .activity = "Measure"_n});
    b.state({.id = "Alarm"_n});
    b.initial("Calibrate"_n);
    b.onSuccess("Calibrate"_n, "Measure"_n);
    b.onCondition("Measure"_n, "Alarm"_n, Condition::compare("reading"_n, CompareOp::Greater, 95.0));
    b.onSuccess("Measure"_n, "Measure"_n); // 측정을 반복
    b.onTimeout("Alarm"_n, "Calibrate"_n, 50ms);
    return b.build(&reg).value();
}

struct Scenario {
    std::shared_ptr<const BehaviorTreeDefinition> tree;
    std::shared_ptr<const StateMachineDefinition> machine;
    std::vector<AgentId> agents;
};

// count 개 Agent (짝수 = 경비 BT, 홀수 = 장비 FSM)
inline Scenario populate(World& world, u32 count, Duration interval = Duration{0}) {
    registerScenarioActions(world.actions());
    Scenario s{guardTree(world.actions()), deviceMachine(world.actions()), {}};
    s.agents.reserve(count);
    for (u32 i = 0; i < count; ++i) {
        std::unique_ptr<Behavior> b;
        if (i % 2 == 0) {
            b = std::make_unique<BehaviorTree>(s.tree);
        } else {
            b = std::make_unique<StateMachine>(s.machine, world.actionsShared());
        }
        s.agents.push_back(
            world.createAgent({.type = i % 2 == 0 ? "Guard"_n : "Device"_n, .updateInterval = interval}, std::move(b))
                .value());
    }
    return s;
}

} // namespace cognoryta_test
