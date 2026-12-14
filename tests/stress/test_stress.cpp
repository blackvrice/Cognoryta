#include <doctest/doctest.h>

#include "support/Scenario.hpp"

#include <thread>

using namespace cognoryta_test;

TEST_CASE("Stress: 20k agents sharing one tree, parallel update") {
    World world({.seed = 3});
    auto sc = populate(world, 20000, 30ms);
    Scheduler sched(world, {.workerThreads = 4});
    u64 ticks = 0;
    for (int i = 0; i < 30; ++i) {
        ticks += sched.update(10ms).updatedAgents;
    }
    CHECK(ticks > 20000u * 5u);
    CHECK(sc.tree.use_count() == 10001);
    MESSAGE("p50 update ns = " << sched.latency().percentile(0.5) << ", p99 = " << sched.latency().percentile(0.99));
}

TEST_CASE("Stress: create/destroy churn keeps handles safe") {
    World world({.seed = 4});
    auto sc = populate(world, 2000);
    Scheduler sched(world, {.workerThreads = 2, .minAgentsPerJob = 32});
    std::vector<AgentId> dead;
    axiontela::random::CounterRng rng(11);
    for (int f = 0; f < 200; ++f) {
        for (int k = 0; k < 50; ++k) {
            const usize i = rng.below(static_cast<u32>(sc.agents.size()));
            if (world.alive(sc.agents[i])) {
                REQUIRE(world.destroyAgent(sc.agents[i]));
                dead.push_back(sc.agents[i]);
            }
            sc.agents[i] = world.createAgent({}, std::make_unique<BehaviorTree>(sc.tree)).value();
        }
        sched.update(5ms);
    }
    CHECK(world.agentCount() == 2000);
    for (const AgentId d : dead) {
        CHECK_FALSE(world.alive(d));
        CHECK(world.info(d).error().code == ErrorCode::NotFound);
    }
}

TEST_CASE("Stress: repeated async cancellation") {
    World world;
    Scheduler sched(world, {.asyncWorkerThreads = 4});
    REQUIRE(world.actions().add(ActionDefinition::async("Wait"_n, [](const CancellationToken& t) {
        for (int i = 0; i < 1000 && !t.cancelled(); ++i) {
            std::this_thread::yield();
        }
        return true;
    })));
    BehaviorTreeBuilder b;
    b.repeat(0).action("Wait"_n);
    auto def = b.build(world.actions()).value();
    std::vector<AgentId> ids;
    for (int i = 0; i < 64; ++i) {
        ids.push_back(world.createAgent({}, std::make_unique<BehaviorTree>(def)).value());
    }
    for (int f = 0; f < 200; ++f) {
        sched.update(1ms);
        const AgentId id = ids[static_cast<usize>(f) % ids.size()];
        (void)world.cancel(id);
        (void)world.restart(id);
    }
    // 소멸 시 남은 작업이 끝날 때까지 기다린다 (Scheduler 소멸자) — 여기까지 오면 교착 · 경쟁 없음
    CHECK(world.agentCount() == 64);
}

TEST_CASE("Stress: event storm is bounded") {
    World world({.events = {.maxQueueSize = 1000}});
    auto sc = populate(world, 100);
    Scheduler sched(world, {.maxEventsPerUpdate = 200});
    u64 rejected = 0;
    for (int i = 0; i < 5000; ++i) {
        if (!world.events().enqueue(Event{"Noise"_n, {}, 0, sc.agents[static_cast<usize>(i) % 100].toU64()})) {
            ++rejected;
        }
    }
    CHECK(rejected == 4000);
    const auto s = sched.update(1ms);
    CHECK(s.eventsDispatched == 200);
    u64 dropped = 0;
    for (auto id : sc.agents) {
        dropped += world.info(id)->droppedEvents;
    }
    CHECK(dropped == 0); // 수신함 64 > 2 이벤트/Agent
}
