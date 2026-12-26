// Game AI 예제: 순찰 · 적 발견 · 공격 조건 · 이동 · 위험 회피.
//
// "경비" NPC 는 Behavior Tree, 같은 World 의 "겁쟁이" NPC 는 State Machine — 두 모델이 한 World 에서 공존한다.
// 위치 · 시야는 모의 1D 세계 (정수 좌표) — 실제 게임에서는 Navigation · Physics SDK 의 Adapter 가 채운다.

#include <algorithm>
#include <cstdio>

#include <cognoryta/behaviortree/BehaviorTree.hpp>
#include <cognoryta/scheduler/Scheduler.hpp>
#include <cognoryta/statemachine/StateMachine.hpp>

using namespace cognoryta;
using namespace cognoryta::literals;

namespace {

const Key<f64> kPos{"pos"};
const Key<f64> kEnemyPos{"enemyPos"};
const Key<bool> kEnemyVisible{"enemyVisible"};
const Key<f64> kHealth{"health"};
const Key<i64> kWaypoint{"waypoint"};
const Key<i64> kHits{"hits"};
constexpr f64 kWaypoints[] = {0, 10, 20, 10};

// 이동 Action: target 키 방향으로 한 tick 에 speed 만큼 (모의 이동 — 실제는 Navoryta Adapter)
ActionStatus moveToward(TickContext& ctx, f64 target, f64 speed) {
    Blackboard& bb = *ctx.blackboard;
    const f64 pos = bb.getOr(kPos, 0.0);
    const f64 d = target - pos;
    if (d > -0.5 && d < 0.5) {
        return ActionStatus::Succeeded;
    }
    (void)bb.set(kPos, pos + (d > 0 ? std::min(speed, d) : std::max(-speed, d)));
    return ActionStatus::Running;
}

} // namespace

int main() {
    // 이름표 (추적 · JSON 에 사람이 읽는 이름이 나오게)
    for (const char* n : {"Patrol", "Chase", "Attack", "Flee", "Guard", "Coward", "Idle", "Panic"}) {
        (void)Name::intern(n);
    }
    World world({.seed = 2024, .traceCapacity = 2048});
    ActionRegistry& actions = world.actions();

    (void)actions.add(ActionDefinition::fromFunction("Patrol"_n, [](TickContext& ctx) {
        Blackboard& bb = *ctx.blackboard;
        const i64 wp = bb.getOr(kWaypoint, 0);
        const ActionStatus s = moveToward(ctx, kWaypoints[wp % 4], 1.0);
        if (s == ActionStatus::Succeeded) {
            (void)bb.set(kWaypoint, (wp + 1) % 4);
        }
        return s;
    }));
    (void)actions.add(ActionDefinition::fromFunction("Chase"_n, [](TickContext& ctx) {
        return moveToward(ctx, ctx.blackboard->getOr(kEnemyPos, 0.0), 2.0);
    }));
    (void)actions.add(ActionDefinition::fromFunction("Attack"_n, [](TickContext& ctx) {
        Blackboard& bb = *ctx.blackboard;
        (void)bb.set(kHits, bb.getOr(kHits, 0) + 1);
        return ActionStatus::Succeeded;
    }));
    (void)actions.add(ActionDefinition::fromFunction("Flee"_n, [](TickContext& ctx) {
        const f64 away = ctx.blackboard->getOr(kEnemyPos, 0.0) > ctx.blackboard->getOr(kPos, 0.0) ? -100.0 : 100.0;
        (void)moveToward(ctx, away, 3.0);
        return ActionStatus::Running;
    }).withTimeout(2s)); // 2초 도망 뒤 시간 초과 → FSM 이 진정 상태로

    // 경비 BT: 적이 보이면 (가까우면 공격, 아니면 추격), 아니면 순찰. 매 tick 처음부터 다시 판단 (Reactive).
    BehaviorTreeBuilder guardB("Guard"_n);
    guardB.repeat(0)
        .reactiveSelector()
            .reactiveSequence("Combat"_n)
                .condition(Condition::isTrue("enemyVisible"_n), "SeesEnemy"_n)
                .selector()
                    .sequence()
                        .condition(Condition::custom("InRange"_n, [](const TickContext& c) {
                            const f64 d = c.blackboard->getOr(kEnemyPos, 0.0) - c.blackboard->getOr(kPos, 0.0);
                            return d < 1.5 && d > -1.5;
                        }))
                        .action("Attack"_n)
                        .wait(300ms)
                    .end()
                    .action("Chase"_n)
                .end()
            .end()
            .action("Patrol"_n)
        .end();
    auto guardTree = guardB.build(actions);
    if (!guardTree) {
        std::printf("guard tree invalid: %s\n", guardTree.error().message.c_str());
        return 1;
    }

    // 겁쟁이 FSM: Idle → (적 발견) → Panic(Flee) → (시간 초과) → Idle. 체력이 낮으면 어디서나 Panic.
    StateMachineBuilder cowardB("Coward"_n);
    cowardB.state({.id = "Idle"_n})
        .state({.id = "Panic"_n, .activity = "Flee"_n})
        .initial("Idle"_n)
        .onCondition("Idle"_n, "Panic"_n, Condition::isTrue("enemyVisible"_n))
        .onFailure("Panic"_n, "Idle"_n)
        .onCondition(Name{}, "Panic"_n, Condition::compare("health"_n, CompareOp::Less, 20.0), 10);
    auto cowardFsm = cowardB.build(&actions);
    if (!cowardFsm) {
        std::printf("coward fsm invalid: %s\n", cowardFsm.error().message.c_str());
        return 1;
    }

    // 같은 BT 정의를 경비 3명이 공유
    std::vector<AgentId> guards;
    for (int i = 0; i < 3; ++i) {
        auto id = world.createAgent({.type = "Guard"_n, .updateInterval = 100ms},
                                    std::make_unique<BehaviorTree>(*guardTree));
        (void)world.blackboard(*id)->set(kPos, static_cast<f64>(i * 5));
        guards.push_back(*id);
    }
    auto coward = world.createAgent({.type = "Coward"_n, .updateInterval = 100ms},
                                    std::make_unique<StateMachine>(*cowardFsm, world.actionsShared()));
    (void)world.blackboard(*coward)->set(kPos, 15.0);
    (void)world.blackboard(*coward)->set(kHealth, 100.0);

    Scheduler scheduler(world);
    // 모의 지각: 적 (플레이어) 이 3초에 나타나 x=12 에 머문다. 지각 결과를 각 Agent Blackboard 에 넣는 것은
    // 실제로는 Perception Adapter (0.4.0) 의 몫 — 여기서는 루프에서 직접.
    bool sawChase = false, sawPanic = false;
    for (int frame = 0; frame < 100; ++frame) {
        const bool enemy = frame >= 30;
        for (AgentId id : world.agents()) {
            Blackboard* bb = world.blackboard(id);
            (void)bb->set(kEnemyVisible, enemy);
            (void)bb->set(kEnemyPos, 12.0);
        }
        scheduler.update(100ms);
        if (enemy) {
            auto* tree = static_cast<BehaviorTree*>(world.behavior(guards[0]));
            sawChase = sawChase || tree->nodeStatus(2) == Status::Running; // 2 = Combat (전위 순서)
            auto* fsm = static_cast<StateMachine*>(world.behavior(*coward));
            sawPanic = sawPanic || fsm->currentState() == "Panic"_n;
        }
        if (frame % 20 == 19) {
            std::printf("t=%4.1fs  guard0 pos=%5.1f hits=%lld | coward pos=%6.1f state=%s\n",
                        toSeconds(world.now()), world.blackboard(guards[0])->getOr(kPos, 0.0),
                        static_cast<long long>(world.blackboard(guards[0])->getOr(kHits, 0)),
                        world.blackboard(*coward)->getOr(kPos, 0.0),
                        nameString(static_cast<StateMachine*>(world.behavior(*coward))->currentState()).c_str());
        }
    }

    i64 hits = 0;
    for (AgentId g : guards) {
        hits += world.blackboard(g)->getOr(kHits, 0);
    }
    std::printf("total hits by guards: %lld, trace records: %zu\n", static_cast<long long>(hits), world.trace()->size());
    const bool ok = hits > 0 && sawChase && sawPanic;
    std::printf("%s\n", ok ? "OK" : "FAILED");
    return ok ? 0 : 1;
}
