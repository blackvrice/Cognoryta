#include <doctest/doctest.h>

#include "support/Scenario.hpp"

#include <atomic>
#include <thread>

using namespace cognoryta_test;

TEST_CASE("Integration: mixed BT and FSM agents run and make progress") {
    World world({.seed = 1, .traceCapacity = 4096});
    auto sc = populate(world, 200);
    Scheduler sched(world);
    for (int i = 0; i < 100; ++i) {
        sched.update(10ms);
    }
    i64 kills = 0, samples = 0;
    for (u32 i = 0; i < sc.agents.size(); ++i) {
        Blackboard* bb = world.blackboard(sc.agents[i]);
        kills += bb->getOr(Key<i64>("kills"), 0);
        samples += bb->getOr(Key<i64>("samples"), 0);
    }
    CHECK(kills > 0);
    CHECK(samples > 0);
    CHECK(sc.tree.use_count() == 101); // 정의를 100 개 인스턴스가 공유
    CHECK(world.trace()->totalRecorded() > 0);
    CHECK(sched.stats().updates == 100);
    CHECK(sched.stats().agentTicks == 200u * 100u);
}

TEST_CASE("Integration: parallel update (Axiontela JobSystem) equals serial update") {
    auto run = [](u32 workers) {
        World world({.seed = 99});
        (void)populate(world, 1000);
        Scheduler sched(world, {.workerThreads = workers, .minAgentsPerJob = 16});
        for (int i = 0; i < 60; ++i) {
            sched.update(10ms);
        }
        return world.stateHash();
    };
    const u64 serial = run(0);
    CHECK(serial == run(0));
    CHECK(run(4) == serial);
    CHECK(run(2) == serial);
}

TEST_CASE("Integration: async action runs on the scheduler's executor and completes") {
    World world;
    Scheduler sched(world, {.asyncWorkerThreads = 2});
    std::atomic<int> work{0};
    REQUIRE(world.actions().add(ActionDefinition::async("Compute"_n, [&](const CancellationToken&) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        ++work;
        return true;
    })));
    BehaviorTreeBuilder b;
    b.sequence().action("Compute"_n).end();
    auto def = b.build(world.actions()).value();
    std::vector<AgentId> ids;
    for (int i = 0; i < 8; ++i) {
        ids.push_back(world.createAgent({}, std::make_unique<BehaviorTree>(def)).value());
    }
    int frames = 0;
    for (; frames < 2000; ++frames) {
        sched.update(1ms);
        bool all = true;
        for (auto id : ids) {
            all = all && world.state(id).value() == AgentState::Completed;
        }
        if (all) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    CHECK(work.load() == 8);
    CHECK(frames < 2000);
    CHECK(frames > 0); // 갱신을 막지 않았다 (첫 갱신에서 바로 끝나지 않음)
}

TEST_CASE("Integration: cancelling an agent cancels its running async action") {
    World world;
    Scheduler sched(world, {.asyncWorkerThreads = 1});
    std::atomic<bool> sawCancel{false};
    REQUIRE(world.actions().add(ActionDefinition::async("Forever"_n, [&](const CancellationToken& t) {
        while (!t.cancelled()) {
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
        sawCancel = true;
        return false;
    })));
    BehaviorTreeBuilder b;
    b.action("Forever"_n);
    auto id = world.createAgent({}, std::make_unique<BehaviorTree>(b.build(world.actions()).value())).value();
    sched.update(1ms);
    REQUIRE(world.cancel(id));
    for (int i = 0; i < 1000 && !sawCancel; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(sawCancel.load());
    CHECK(world.state(id).value() == AgentState::Cancelled);
}

TEST_CASE("Integration: caller-thread actions never run on worker threads") {
    World world;
    const auto mainThread = std::this_thread::get_id();
    std::atomic<int> wrongThread{0};
    REQUIRE(world.actions().add(ActionDefinition::fromFunction("Ui"_n, [&](TickContext&) {
                                     if (std::this_thread::get_id() != mainThread) {
                                         ++wrongThread;
                                     }
                                     return ActionStatus::Running;
                                 }).withAffinity(ThreadAffinity::CallerThread)));
    BehaviorTreeBuilder b;
    b.action("Ui"_n);
    auto def = b.build(world.actions()).value();
    for (int i = 0; i < 300; ++i) {
        REQUIRE(world.createAgent({.affinity = AgentAffinity::CallerThread}, std::make_unique<BehaviorTree>(def)));
    }
    Scheduler sched(world, {.workerThreads = 4, .minAgentsPerJob = 8});
    for (int i = 0; i < 5; ++i) {
        sched.update(10ms);
    }
    CHECK(wrongThread.load() == 0);
}

TEST_CASE("Integration: world event bus targets agents and FSM reacts") {
    World world;
    StateMachineBuilder b;
    b.state({.id = "Off"_n}).state({.id = "On"_n}).initial("Off"_n);
    b.onEvent("Off"_n, "On"_n, "PowerOn"_n);
    auto def = b.build().value();
    auto id = world.createAgent({}, std::make_unique<StateMachine>(def)).value();
    Scheduler sched(world);
    sched.update(10ms);
    REQUIRE(world.events().enqueue(Event{"PowerOn"_n, {}, 0, id.toU64()}, 15ms)); // 10ms + 15ms = 25ms 에 전달
    sched.update(10ms);
    auto* fsm = static_cast<StateMachine*>(world.behavior(id));
    CHECK(fsm->currentState() == "Off"_n);
    sched.update(10ms); // 30ms: 이벤트 전달 → 같은 갱신에서 tick
    CHECK(fsm->currentState() == "On"_n);
}
