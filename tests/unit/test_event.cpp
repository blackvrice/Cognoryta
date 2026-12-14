#include <doctest/doctest.h>

#include <cognoryta/blackboard/Blackboard.hpp>
#include <cognoryta/context/Context.hpp>
#include <cognoryta/event/Event.hpp>

using namespace cognoryta;
using namespace cognoryta::literals;

TEST_CASE("EventBus: publish delivers to matching subscribers in order") {
    EventBus bus;
    std::vector<int> order;
    bus.subscribe("A"_n, [&](const Event&) { order.push_back(1); });
    bus.subscribe(Name{}, [&](const Event&) { order.push_back(2); });
    bus.subscribe("A"_n, [&](const Event&) { order.push_back(3); }, [](const Event& e) { return e.priority > 0; });
    REQUIRE(bus.publish(Event{"A"_n}));
    REQUIRE(bus.publish(Event{"B"_n}));
    REQUIRE(bus.publish(Event{"A"_n, {}, 1}));
    CHECK(order == std::vector<int>{1, 2, 2, 1, 2, 3});
}

TEST_CASE("EventBus: queue order is time, priority, sequence") {
    EventBus bus;
    std::vector<i64> got;
    bus.subscribe(Name{}, [&](const Event& e) { got.push_back(*e.payload.get<i64>()); });
    REQUIRE(bus.enqueue(Event{"E"_n, Value(1), 0}));
    REQUIRE(bus.enqueue(Event{"E"_n, Value(2), 5}));
    REQUIRE(bus.enqueue(Event{"E"_n, Value(3), 0}, 1s));
    REQUIRE(bus.enqueue(Event{"E"_n, Value(4), 0}));
    CHECK(bus.dispatchPending(0s) == 3);
    CHECK(got == std::vector<i64>{2, 1, 4});
    CHECK(bus.dispatchPending(500ms) == 0);
    CHECK(bus.dispatchPending(1s) == 1);
    CHECK(got.back() == 3);
}

TEST_CASE("EventBus: cancellation, limits and storm protection") {
    EventBus bus({.maxQueueSize = 2, .maxPublishDepth = 3, .historyCapacity = 2});
    auto a = bus.enqueue(Event{"A"_n});
    REQUIRE(a);
    REQUIRE(bus.enqueue(Event{"B"_n}));
    CHECK(bus.enqueue(Event{"C"_n}).error().code == ErrorCode::RateLimited);
    CHECK(bus.cancel(*a));
    CHECK_FALSE(bus.cancel(*a));
    CHECK(bus.pendingCount() == 1);
    CHECK(bus.dispatchPending(0s) == 1);
    CHECK(bus.stats().dropped == 1);
    CHECK(bus.stats().cancelled == 1);

    int depth = 0;
    bus.subscribe("R"_n, [&](const Event& e) {
        ++depth;
        (void)bus.publish(e); // 재귀
    });
    REQUIRE(bus.publish(Event{"R"_n}));
    CHECK(depth == 3);
    CHECK(bus.history().size() == 2);
}

TEST_CASE("EventBus: events enqueued during dispatch wait for the next call") {
    EventBus bus;
    int n = 0;
    bus.subscribe("P"_n, [&](const Event&) {
        ++n;
        (void)bus.enqueue(Event{"P"_n});
    });
    REQUIRE(bus.enqueue(Event{"P"_n}));
    CHECK(bus.dispatchPending(0s) == 1);
    CHECK(bus.dispatchPending(0s) == 1);
    CHECK(n == 2);
    bool removed = false;
    SubscriptionId id = 0;
    id = bus.subscribe("Q"_n, [&](const Event&) { removed = bus.unsubscribe(id); });
    REQUIRE(bus.publish(Event{"Q"_n}));
    CHECK(removed);
}

TEST_CASE("CommandBuffer: deferred writes and events are applied in order") {
    Blackboard bb;
    EventBus bus;
    CommandBuffer cmd;
    cmd.setValue(bb, "x"_n, Value(1));
    cmd.setValue(bb, "x"_n, Value(2));
    cmd.postEvent(Event{"E"_n});
    cmd.removeValue(bb, "y"_n);
    int custom = 0;
    cmd.custom([&] { ++custom; });
    std::vector<u64> agents;
    cmd.agentCommand(CommandBuffer::AgentOp::Destroy, 7);
    CHECK(bb.revision() == 0);
    const usize n = applyCommands(cmd, &bus, [&](const CommandBuffer::AgentCommand& c) { agents.push_back(c.agent); });
    CHECK(n == 6);
    CHECK(*bb.get("x"_n)->get<i64>() == 2);
    CHECK(bus.pendingCount() == 1);
    CHECK(custom == 1);
    CHECK(agents == std::vector<u64>{7});

    REQUIRE(bb.setReadOnly("x"_n, true));
    CommandBuffer bad;
    bad.setValue(bb, "x"_n, Value(3));
    std::vector<Error> errors;
    CHECK(applyCommands(bad, nullptr, {}, &errors) == 0);
    CHECK(errors.size() == 1);
}
