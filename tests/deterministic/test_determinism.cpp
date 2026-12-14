#include <doctest/doctest.h>

#include "support/Scenario.hpp"

using namespace cognoryta_test;

namespace {

u64 runDeterministic(u64 seed, u32 agents, int frames, bool withChurn) {
    World world({.seed = seed});
    auto sc = populate(world, agents, 20ms);
    Scheduler sched(world, {.deterministic = true, .maxAgentsPerUpdate = agents / 2});
    for (int f = 0; f < frames; ++f) {
        if (withChurn && f % 10 == 5) {
            // 같은 순서의 외부 입력: 제거 · 생성 · 이벤트
            (void)world.destroyAgent(sc.agents[static_cast<usize>(f) % sc.agents.size()]);
            sc.agents[static_cast<usize>(f) % sc.agents.size()] =
                world.createAgent({.type = "Late"_n}, std::make_unique<BehaviorTree>(sc.tree)).value();
            (void)world.events().enqueue(Event{"Tick"_n, Value(f)}, 5ms);
        }
        sched.update(10ms);
    }
    return world.stateHash();
}

} // namespace

TEST_CASE("Determinism: same seed and inputs give the same state hash") {
    const u64 a = runDeterministic(42, 500, 200, true);
    const u64 b = runDeterministic(42, 500, 200, true);
    CHECK(a == b);
    CHECK(runDeterministic(43, 500, 200, true) != a); // 시드가 결과에 반영된다
    CHECK(runDeterministic(42, 500, 200, false) != a);
}

TEST_CASE("Determinism: state hash is stable across a frozen reference") {
    // 같은 빌드 안 회귀 검사용: 값 자체를 고정하지는 않는다 (플랫폼 · 컴파일러 간 보장 안 함 — ARCHITECTURE.md)
    const u64 h = runDeterministic(7, 64, 50, true);
    for (int i = 0; i < 3; ++i) {
        CHECK(runDeterministic(7, 64, 50, true) == h);
    }
}

TEST_CASE("Determinism: snapshot/restore of an FSM reproduces the same future") {
    ActionRegistry reg;
    registerScenarioActions(reg);
    auto def = deviceMachine(reg);
    auto shared = std::make_shared<ActionRegistry>();
    registerScenarioActions(*shared);
    Blackboard bb1, bb2;
    axiontela::random::CounterRng r1(5), r2(5);
    TickContext c1, c2;
    c1.blackboard = &bb1;
    c1.rng = &r1;
    StateMachine m1(def, shared);
    for (int i = 0; i < 20; ++i) {
        c1.now = Duration(std::chrono::milliseconds(i * 10));
        m1.tick(c1);
    }
    // FSM 스냅샷 + Blackboard 스냅샷 + 난수 상태로 복원 (실행 중 Action 은 처음부터 — 문서화된 정책)
    const auto snap = m1.snapshot(c1.now);
    REQUIRE(bb2.restore(bb1.snapshot()));
    r2 = r1;
    StateMachine m2(def, shared);
    REQUIRE(m2.restore(snap, c1.now));
    c2.blackboard = &bb2;
    c2.rng = &r2;
    for (int i = 20; i < 60; ++i) {
        c1.now = c2.now = Duration(std::chrono::milliseconds(i * 10));
        m1.tick(c1);
        m2.tick(c2);
        CHECK(m1.currentState() == m2.currentState());
    }
}
