// Cognoryta v0.2.0 예제: HFSM · Parallel Statechart · History · Choice · Stack FSM
#include <cstdio>
#include <string>
#include <vector>

#include <cognoryta/blackboard/Blackboard.hpp>
#include <cognoryta/statemachine/StackStateMachine.hpp>
#include <cognoryta/statemachine/StateMachine.hpp>

using namespace cognoryta;
using namespace cognoryta::literals;

int main() {
    // 1) HFSM: Alive (Idle / Move(Moving, WaitingPath) / Combat(Search, Attack, Retreat)) -> Dead
    std::vector<std::string> order;
    auto log = [&](const char* s) { return [&order, s](TickContext&) { order.emplace_back(s); }; };

    StateMachineBuilder hfsm("UnitHFSM"_n);
    hfsm.state({.id = "Alive"_n, .onEnter = log("+Alive"), .onExit = log("-Alive"), .kind = StateKind::Composite, .initialChild = "Idle"_n})
        .state({.id = "Idle"_n, .onEnter = log("+Idle"), .onExit = log("-Idle"), .parent = "Alive"_n})
        .state({.id = "Move"_n, .onEnter = log("+Move"), .onExit = log("-Move"), .parent = "Alive"_n, .kind = StateKind::Composite, .initialChild = "Moving"_n})
        .state({.id = "Moving"_n, .onEnter = log("+Moving"), .onExit = log("-Moving"), .parent = "Move"_n})
        .state({.id = "WaitingPath"_n, .parent = "Move"_n})
        .state({.id = "Combat"_n, .onEnter = log("+Combat"), .onExit = log("-Combat"), .parent = "Alive"_n, .kind = StateKind::Composite, .initialChild = "Search"_n})
        .state({.id = "Search"_n, .parent = "Combat"_n})
        .state({.id = "Attack"_n, .parent = "Combat"_n})
        .state({.id = "Retreat"_n, .parent = "Combat"_n})
        .state({.id = "Dead"_n, .onEnter = log("+Dead"), .final = true})
        .initial("Alive"_n)
        .onEvent("Idle"_n, "Move"_n, "MoveCmd"_n)
        .onEvent("Move"_n, "Combat"_n, "EnemyFound"_n)
        .onEvent("Search"_n, "Attack"_n, "InRange"_n)
        .onCondition("Attack"_n, "Retreat"_n, Condition::compare("hp"_n, CompareOp::Less, 25.0))
        .onEvent("Alive"_n, "Dead"_n, "Fatal"_n);

    auto hfsmDef = hfsm.build().value();
    StateMachine sm(hfsmDef);
    Blackboard bb;
    (void)bb.set("hp"_n, Value(100.0));
    TickContext ctx;
    ctx.blackboard = &bb;

    sm.tick(ctx);
    (void)sm.dispatchEvent("MoveCmd"_n);
    sm.tick(ctx);
    (void)sm.dispatchEvent("EnemyFound"_n);
    (void)sm.dispatchEvent("InRange"_n);
    sm.tick(ctx);
    (void)bb.set("hp"_n, Value(15.0));
    sm.tick(ctx);
    if (!sm.isStateActive("Retreat"_n)) {
        std::fprintf(stderr, "HFSM expected Retreat\n");
        return 1;
    }
    (void)sm.dispatchEvent("Fatal"_n);
    if (sm.tick(ctx) != Status::Success || !sm.isStateActive("Dead"_n)) {
        std::fprintf(stderr, "HFSM expected Dead\n");
        return 1;
    }

    // 2) Parallel Statechart + Deep History
    StateMachineBuilder sc("ParallelChart"_n);
    sc.parallel("Operate"_n)
        .region("Motion"_n, "Operate"_n, "Cruise"_n)
        .state({.id = "Cruise"_n, .parent = "Motion"_n})
        .state({.id = "Boost"_n, .parent = "Motion"_n})
        .region("Weapon"_n, "Operate"_n, "Standby"_n)
        .state({.id = "Standby"_n, .parent = "Weapon"_n})
        .state({.id = "Engage"_n, .parent = "Weapon"_n})
        .initial("Operate"_n)
        .onEvent("Cruise"_n, "Boost"_n, "Accel"_n)
        .onEvent("Standby"_n, "Engage"_n, "Fire"_n);

    StateMachine chart(sc.build().value());
    chart.tick(ctx);
    (void)chart.dispatchEvent("Accel"_n);
    (void)chart.dispatchEvent("Fire"_n);
    chart.tick(ctx);
    if (!chart.isStateActive("Boost"_n) || !chart.isStateActive("Engage"_n)) {
        std::fprintf(stderr, "Parallel statechart regions not active\n");
        return 1;
    }

    // 3) Stack FSM: 이동 중 긴급 회피 Push → 완료 후 이동 Pop 복귀
    auto stackDef = StateMachineBuilder("Stack"_n)
                        .state({.id = "Patrol"_n})
                        .state({.id = "Evade"_n})
                        .initial("Patrol"_n)
                        .build()
                        .value();
    StackStateMachine stack(stackDef);
    stack.tick(ctx);
    if (!stack.pushState(ctx, "Evade"_n) || stack.peekState() != "Evade"_n) {
        return 1;
    }
    if (!stack.popState(ctx) || stack.peekState() != "Patrol"_n) {
        return 1;
    }

    std::printf("[hfsm_statechart] OK (HFSM transitions=%llu, Parallel active=%zu, Stack restored=%s)\n",
                static_cast<unsigned long long>(sm.transitionCount()), chart.activeStates().size(),
                nameString(stack.peekState()).c_str());
    return 0;
}
