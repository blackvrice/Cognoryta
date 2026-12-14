#include <doctest/doctest.h>

#include <cognoryta/scheduler/Scheduler.hpp>

#include <stdexcept>

using namespace cognoryta;
using namespace cognoryta::literals;

namespace {

// tick 수를 세고 n 번째에 끝나는 Behavior
std::unique_ptr<Behavior> counting(int* ticks, int finishAt = 0, Status end = Status::Success) {
    return makeFunctionBehavior("Count"_n, [ticks, finishAt, end](TickContext&) {
        ++*ticks;
        return finishAt > 0 && *ticks >= finishAt ? end : Status::Running;
    });
}

} // namespace

TEST_CASE("World: create, query and destroy agents with generational handles") {
    World world;
    int ticks = 0;
    auto a = world.createAgent({.type = "Guard"_n}, counting(&ticks));
    REQUIRE(a);
    CHECK(world.alive(*a));
    CHECK(world.agentCount() == 1);
    CHECK(world.state(*a).value() == AgentState::Created);
    CHECK(world.info(*a)->type == "Guard"_n);
    REQUIRE(world.destroyAgent(*a));
    CHECK_FALSE(world.alive(*a));
    CHECK(world.state(*a).error().code == ErrorCode::NotFound);
    CHECK(world.destroyAgent(*a).error().code == ErrorCode::NotFound);
    auto b = world.createAgent({.type = "Guard"_n});
    REQUIRE(b);
    CHECK(b->index == a->index); // 슬롯 재사용
    CHECK(b->generation != a->generation);
    CHECK_FALSE(world.alive(*a));
    CHECK(world.blackboard(*a) == nullptr);
    CHECK(world.setPriority(AgentId{}, 1).error().code == ErrorCode::NotFound);
}

TEST_CASE("World: batch create and destroy") {
    World world;
    auto ids = world.createAgents(100, {.type = "Bot"_n}, [](u32) { return nullptr; });
    REQUIRE(ids);
    CHECK(ids->size() == 100);
    CHECK(world.agentCount() == 100);
    CHECK(world.destroyAgents(std::span(*ids).subspan(0, 40)) == 40);
    CHECK(world.agentCount() == 60);
    CHECK(world.alive((*ids)[99]));
    // 남은 Agent 의 핸들은 조밀 배열이 바뀌어도 유효하다
    for (usize i = 40; i < 100; ++i) {
        CHECK(world.info((*ids)[i])->id == (*ids)[i]);
    }
}

TEST_CASE("Scheduler: ticks agents and tracks completion") {
    World world;
    Scheduler sched(world);
    int t1 = 0, t2 = 0;
    auto a = world.createAgent({.type = "A"_n}, counting(&t1, 2, Status::Success));
    auto b = world.createAgent({.type = "B"_n}, counting(&t2, 1, Status::Failure));
    auto idle = world.createAgent({.type = "NoBehavior"_n});
    REQUIRE(a);
    REQUIRE(b);
    REQUIRE(idle);
    auto s = sched.update(10ms);
    CHECK(s.updatedAgents == 2);
    CHECK(s.failedAgents == 1);
    CHECK(world.state(*a).value() == AgentState::Executing);
    s = sched.update(10ms);
    CHECK(s.completedAgents == 1);
    CHECK(world.state(*a).value() == AgentState::Completed);
    CHECK(world.state(*b).value() == AgentState::Failed);
    s = sched.update(10ms);
    CHECK(s.updatedAgents == 0); // 끝난 Agent 는 tick 하지 않는다
    CHECK(world.now() == 30ms);
    REQUIRE(world.restart(*a));
    sched.update(10ms);
    CHECK(t1 == 3);
}

TEST_CASE("Scheduler: update interval, stagger and wake on event") {
    World world;
    Scheduler sched(world);
    int ticks = 0;
    auto a = world.createAgent({.updateInterval = 100ms, .staggerFirstUpdate = false}, counting(&ticks));
    REQUIRE(a);
    for (int i = 0; i < 10; ++i) {
        sched.update(10ms);
    }
    CHECK(ticks == 1); // 10ms: 첫 tick, 다음은 110ms
    sched.update(10ms);
    CHECK(ticks == 2);
    REQUIRE(world.sendEvent(*a, Event{"Ping"_n}));
    sched.update(10ms);
    CHECK(ticks == 3); // 이벤트로 깨어남

    // 흩뿌리기: 같은 주기의 Agent 들의 첫 갱신 시각이 고르게 퍼진다
    World w2({.seed = 7});
    Scheduler s2(w2);
    std::vector<int> counts(100, 0);
    for (int i = 0; i < 100; ++i) {
        REQUIRE(w2.createAgent({.updateInterval = 100ms}, counting(&counts[static_cast<usize>(i)])));
    }
    const auto st = s2.update(50ms);
    CHECK(st.updatedAgents > 20);
    CHECK(st.updatedAgents < 80);
}

TEST_CASE("Scheduler: max agents per update prefers priority and defers the rest") {
    World world;
    Scheduler sched(world, {.maxAgentsPerUpdate = 2});
    int lo = 0, hi = 0, mid = 0;
    REQUIRE(world.createAgent({.priority = 0}, counting(&lo)));
    REQUIRE(world.createAgent({.priority = 10}, counting(&hi)));
    REQUIRE(world.createAgent({.priority = 5}, counting(&mid)));
    auto s = sched.update(10ms);
    CHECK(s.updatedAgents == 2);
    CHECK(s.deferredAgents == 1);
    CHECK(hi == 1);
    CHECK(mid == 1);
    CHECK(lo == 0);
}

TEST_CASE("Scheduler: suspend, resume, cancel and groups") {
    World world;
    Scheduler sched(world);
    auto g = world.createGroup("Squad"_n);
    REQUIRE(g);
    int a = 0, b = 0;
    auto x = world.createAgent({.group = *g}, counting(&a));
    auto y = world.createAgent({.group = *g}, counting(&b));
    REQUIRE(x);
    REQUIRE(y);
    CHECK(world.groupMembers(*g).size() == 2);
    sched.update(10ms);
    REQUIRE(world.suspendGroup(*g));
    sched.update(10ms);
    CHECK(a == 1);
    CHECK(world.state(*x).value() == AgentState::Suspended);
    REQUIRE(world.resume(*x));
    sched.update(10ms);
    CHECK(a == 2);
    CHECK(b == 1);
    REQUIRE(world.cancel(*y));
    CHECK(world.state(*y).value() == AgentState::Cancelled);
    CHECK(world.destroyGroup(*g).error().code == ErrorCode::ValidationFailed);
    world.destroyAgent(*x).value();
    world.destroyAgent(*y).value();
    CHECK(world.destroyGroup(*g));
    CHECK(world.groupBlackboard(*g) == nullptr);
}

TEST_CASE("Scheduler: blackboard hierarchy global -> group -> agent") {
    World world;
    REQUIRE(world.globalBlackboard().set("weather"_n, Value("rain")));
    auto g = world.createGroup("Team"_n);
    REQUIRE(g);
    REQUIRE(world.groupBlackboard(*g)->set("target"_n, Value(5)));
    auto a = world.createAgent({.group = *g});
    REQUIRE(a);
    Blackboard* bb = world.blackboard(*a);
    REQUIRE(bb != nullptr);
    CHECK(bb->get("weather"_n) != std::nullopt);
    CHECK(bb->get("target"_n) != std::nullopt);
    auto light = world.createAgent({.group = *g, .localBlackboard = false});
    REQUIRE(light);
    CHECK(world.blackboard(*light) == world.groupBlackboard(*g));
}

TEST_CASE("Scheduler: deferred commands, events between agents and destroy during update") {
    World world;
    Scheduler sched(world);
    int received = 0;
    auto listener = world.createAgent({.type = "Listener"_n}, makeFunctionBehavior("L"_n, [&](TickContext& ctx) {
        if (ctx.findEvent("Hello"_n) != nullptr) {
            ++received;
        }
        return Status::Running;
    }));
    REQUIRE(listener);
    const u64 target = listener->toU64();
    auto speaker = world.createAgent({.type = "Speaker"_n}, makeFunctionBehavior("S"_n, [&, target](TickContext& ctx) {
        ctx.commands->postEvent(Event{"Hello"_n, {}, 0, target});
        ctx.commands->setValue(world.globalBlackboard(), "spoken"_n, Value(true));
        ctx.commands->agentCommand(CommandBuffer::AgentOp::Destroy, ctx.agent); // 자기 제거
        return Status::Running;
    }));
    REQUIRE(speaker);
    auto s = sched.update(10ms);
    CHECK(s.commandsApplied == 3);
    CHECK(s.destroyedAgents == 1);
    CHECK_FALSE(world.alive(*speaker));
    CHECK(world.globalBlackboard().has("spoken"_n));
    sched.update(10ms);
    CHECK(received == 1);
    CHECK(world.agentCount() == 1);
}

TEST_CASE("Scheduler: mutation during tick is rejected, not undefined") {
    World world;
    Scheduler sched(world);
    Result<AgentId> inner = makeError(ErrorCode::Unknown, "");
    VoidResult innerDestroy{};
    AgentId self{};
    auto a = world.createAgent({}, makeFunctionBehavior("M"_n, [&](TickContext&) {
        inner = world.createAgent({});
        innerDestroy = world.destroyAgent(self);
        return Status::Running;
    }));
    REQUIRE(a);
    self = *a;
    sched.update(10ms);
    CHECK_FALSE(inner);
    CHECK(inner.error().code == ErrorCode::Unsupported);
    CHECK(innerDestroy); // 제거는 지연 처리로 허용
    CHECK_FALSE(world.alive(*a));
}

TEST_CASE("Scheduler: inbox capacity drops excess events") {
    World world;
    auto a = world.createAgent({.inboxCapacity = 2});
    REQUIRE(a);
    CHECK(world.sendEvent(*a, Event{"E"_n}));
    CHECK(world.sendEvent(*a, Event{"E"_n}));
    CHECK(world.sendEvent(*a, Event{"E"_n}).error().code == ErrorCode::RateLimited);
    CHECK(world.info(*a)->droppedEvents == 1);
    CHECK(world.broadcast(Event{"B"_n}) == 0);
}

TEST_CASE("Scheduler: behavior exceptions fail the agent, not the process") {
    World world;
    Scheduler sched(world);
    auto a = world.createAgent({}, makeFunctionBehavior("Boom"_n, [](TickContext&) -> Status {
        throw std::runtime_error("boom");
    }));
    REQUIRE(a);
    auto s = sched.update(10ms);
    CHECK(s.failedAgents == 1);
    CHECK(world.state(*a).value() == AgentState::Failed);
}

TEST_CASE("Scheduler: snapshot and capabilities") {
    World world;
    auto a = world.createAgent({.type = "Robot"_n, .userData = 99, .capabilities = {"Lift"_n}});
    REQUIRE(a);
    REQUIRE(world.blackboard(*a)->set("x"_n, Value(1)));
    auto snap = world.snapshot(*a);
    REQUIRE(snap);
    CHECK(snap->info.userData == 99);
    CHECK(snap->blackboard.size() == 1);
    CHECK(world.hasCapability(*a, "Lift"_n));
    CHECK_FALSE(world.hasCapability(*a, "Fly"_n));
    CHECK(std::string(agentStateName(AgentState::Executing)) == "Executing");
}
