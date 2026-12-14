#include <doctest/doctest.h>

#include <cognoryta/blackboard/Blackboard.hpp>
#include <cognoryta/debug/Trace.hpp>
#include <cognoryta/statemachine/StateMachine.hpp>

using namespace cognoryta;
using namespace cognoryta::literals;

namespace {

struct Env {
    Blackboard bb;
    TraceBuffer trace{256};
    std::vector<Event> inbox;
    TickContext ctx;
    std::shared_ptr<ActionRegistry> reg = std::make_shared<ActionRegistry>();
    Env() {
        ctx.blackboard = &bb;
        ctx.trace = &trace;
    }
    TickContext& at(Duration t) {
        ctx.now = t;
        ctx.inbox = inbox;
        return ctx;
    }
};

} // namespace

TEST_CASE("FSM: event and condition transitions with entry/exit actions") {
    Env e;
    std::vector<std::string> log;
    StateMachineBuilder b("Npc"_n);
    b.state({.id = "Idle"_n, .onEnter = [&](TickContext&) { log.push_back("enter Idle"); },
             .onExit = [&](TickContext&) { log.push_back("exit Idle"); }});
    b.state({.id = "Chase"_n, .onEnter = [&](TickContext&) { log.push_back("enter Chase"); }});
    b.state({.id = "Attack"_n});
    b.initial("Idle"_n);
    b.onEvent("Idle"_n, "Chase"_n, "Spotted"_n);
    b.onCondition("Chase"_n, "Attack"_n, Condition::compare("distance"_n, CompareOp::Less, 2.0));
    b.onCondition("Attack"_n, "Chase"_n, Condition::compare("distance"_n, CompareOp::GreaterEqual, 2.0));
    auto def = b.build();
    REQUIRE(def);
    StateMachine fsm(*def);
    CHECK(fsm.tick(e.at(0s)) == Status::Running);
    CHECK(fsm.currentState() == "Idle"_n);
    e.inbox = {Event{"Spotted"_n}};
    fsm.tick(e.at(1s));
    e.inbox.clear();
    CHECK(fsm.currentState() == "Chase"_n);
    CHECK(log == std::vector<std::string>{"enter Idle", "exit Idle", "enter Chase"});
    REQUIRE(e.bb.set("distance"_n, Value(1.0)));
    fsm.tick(e.at(2s));
    CHECK(fsm.currentState() == "Attack"_n);
    REQUIRE(e.bb.set("distance"_n, Value(5.0)));
    fsm.tick(e.at(3s));
    CHECK(fsm.currentState() == "Chase"_n);
    CHECK(fsm.transitionCount() == 3);
    // dispatchEvent 큐
    CHECK(fsm.dispatchEvent("Nothing"_n));
    CHECK_FALSE(fsm.dispatchEvent(Name{}));
}

TEST_CASE("FSM: activity completion, timeout and final state") {
    Env e;
    int attempts = 0;
    REQUIRE(e.reg->add(ActionDefinition::fromFunction("Init"_n, [&](TickContext&) {
        return ++attempts >= 2 ? ActionStatus::Succeeded : ActionStatus::Running;
    })));
    REQUIRE(e.reg->add(ActionDefinition::fromFunction("Measure"_n,
                                                       [](TickContext&) { return ActionStatus::Running; })));
    StateMachineBuilder b("Device"_n);
    b.state({.id = "Init"_n, .activity = "Init"_n});
    b.state({.id = "Measure"_n, .activity = "Measure"_n});
    b.state({.id = "Error"_n, .final = true, .finalStatus = Status::Failure});
    b.state({.id = "Done"_n, .final = true});
    b.initial("Init"_n);
    b.onSuccess("Init"_n, "Measure"_n);
    b.onFailure("Init"_n, "Error"_n);
    b.onTimeout("Measure"_n, "Error"_n, 5s);
    b.onEvent("Measure"_n, "Done"_n, "Finished"_n);
    auto def = b.build(e.reg.get());
    REQUIRE(def);
    StateMachine fsm(*def, e.reg);
    fsm.tick(e.at(0s)); // Init 활동 1회 (Running)
    CHECK(fsm.currentState() == "Init"_n);
    fsm.tick(e.at(1s)); // 성공 → Measure
    CHECK(fsm.currentState() == "Measure"_n);
    fsm.tick(e.at(3s));
    CHECK(fsm.activityStatus() == ActionStatus::Running);
    CHECK(fsm.tick(e.at(6s)) == Status::Failure); // 5초 시간 초과 → Error (final, Failure)
    CHECK(fsm.currentState() == "Error"_n);
    CHECK(fsm.tick(e.at(7s)) == Status::Failure);

    fsm.reset();
    attempts = 0;
    fsm.tick(e.at(10s));
    fsm.tick(e.at(11s));
    REQUIRE(fsm.dispatchEvent("Finished"_n));
    CHECK(fsm.tick(e.at(12s)) == Status::Success);
}

TEST_CASE("FSM: priority, any-state transitions and internal transitions") {
    Env e;
    int effects = 0;
    StateMachineBuilder b;
    b.state({.id = "A"_n}).state({.id = "B"_n}).state({.id = "C"_n}).state({.id = "Fault"_n});
    b.initial("A"_n);
    b.onCondition("A"_n, "B"_n, Condition::isTrue("go"_n), 0);
    b.onCondition("A"_n, "C"_n, Condition::isTrue("go"_n), 5); // 높은 우선순위
    b.onEvent(Name{}, "Fault"_n, "Fault"_n);                   // 어느 상태에서나
    b.transition({.from = "C"_n, .to = Name{}, .trigger = TransitionTrigger::Event, .event = "Ping"_n,
                  .kind = TransitionKind::Internal, .effect = [&](TickContext&) { ++effects; }});
    auto def = b.build();
    REQUIRE(def);
    StateMachine fsm(*def);
    REQUIRE(e.bb.set("go"_n, Value(true)));
    fsm.tick(e.at(0s));
    CHECK(fsm.currentState() == "C"_n);
    e.inbox = {Event{"Ping"_n}};
    fsm.tick(e.at(1s));
    CHECK(fsm.currentState() == "C"_n);
    CHECK(effects == 1);
    e.inbox = {Event{"Fault"_n}};
    fsm.tick(e.at(2s));
    CHECK(fsm.currentState() == "Fault"_n);
    const u64 n = fsm.transitionCount();
    fsm.tick(e.at(3s)); // 같은 이벤트가 이미 Fault 에 있으면 자기 전이하지 않는다
    CHECK(fsm.transitionCount() == n);
}

TEST_CASE("FSM: transition order — StateFirst vs Unified") {
    // 같은 우선순위의 지금 상태 전이와 어느 상태 전이, 그리고 더 낮은 우선순위의 지금 상태 전이.
    // guard 가 불린 순서를 기록해 평가 순서까지 확인한다.
    auto build = [](TransitionOrder order, std::vector<int>& calls) {
        StateMachineBuilder b("Order"_n);
        b.state({.id = "A"_n}).state({.id = "Any"_n}).state({.id = "Own"_n}).state({.id = "Low"_n});
        b.initial("A"_n).transitionOrder(order).maxTransitionsPerTick(1);
        auto g = [&calls](int id) {
            return Condition::custom("g"_n, [&calls, id](const TickContext&) {
                calls.push_back(id);
                return true;
            });
        };
        b.onCondition(Name{}, "Any"_n, g(1), 3); // 선언 #0 — 어느 상태
        b.onCondition("A"_n, "Own"_n, g(2), 3);  // 선언 #1 — 같은 우선순위
        b.onCondition("A"_n, "Low"_n, g(3), 0);
        return b.build();
    };
    Env e;
    {
        std::vector<int> calls;
        auto def = build(TransitionOrder::StateFirst, calls);
        REQUIRE(def);
        CHECK((*def)->transitionOrder() == TransitionOrder::StateFirst);
        StateMachine fsm(*def);
        fsm.tick(e.at(0s));
        CHECK(fsm.currentState() == "Own"_n); // 동점이면 지금 상태의 전이
        CHECK(calls == std::vector<int>{2});
    }
    {
        std::vector<int> calls;
        auto def = build(TransitionOrder::Unified, calls);
        REQUIRE(def);
        StateMachine fsm(*def);
        fsm.tick(e.at(0s));
        CHECK(fsm.currentState() == "Any"_n); // 동점이면 먼저 선언된 것
        CHECK(calls == std::vector<int>{1});
    }
    {
        // Unified: 거짓인 guard 는 (우선순위 내림, 선언 순) 으로 모두 평가된 뒤 다음으로 넘어간다
        std::vector<int> calls;
        StateMachineBuilder b("Order2"_n);
        b.state({.id = "A"_n}).state({.id = "B"_n}).state({.id = "C"_n});
        b.initial("A"_n).transitionOrder(TransitionOrder::Unified);
        auto g = [&calls](int id, bool v) {
            return Condition::custom("g"_n, [&calls, id, v](const TickContext&) {
                calls.push_back(id);
                return v;
            });
        };
        b.onCondition("A"_n, "B"_n, g(1, false), 1);
        b.onCondition(Name{}, "B"_n, g(2, false), 2);
        b.onCondition("A"_n, "C"_n, g(3, true), 0);
        b.onCondition(Name{}, "C"_n, g(4, true), 0);
        auto def = b.build();
        REQUIRE(def);
        StateMachine fsm(*def);
        fsm.tick(e.at(0s));
        CHECK(fsm.currentState() == "C"_n);
        CHECK(calls.size() >= 3);
        CHECK(std::vector<int>(calls.begin(), calls.begin() + 3) == std::vector<int>{2, 1, 3});
    }
}

TEST_CASE("FSM: infinite transition loop is cut per tick") {
    Env e;
    StateMachineBuilder b;
    b.state({.id = "Ping"_n}).state({.id = "Pong"_n});
    b.initial("Ping"_n).maxTransitionsPerTick(5);
    b.onCondition("Ping"_n, "Pong"_n, Condition());
    b.onCondition("Pong"_n, "Ping"_n, Condition());
    auto def = b.build();
    REQUIRE(def);
    StateMachine fsm(*def);
    fsm.tick(e.at(0s));
    CHECK(fsm.transitionCount() == 5);
    bool limited = false;
    for (const auto& r : e.trace.records()) {
        limited = limited || r.kind == TraceKind::TransitionLimit;
    }
    CHECK(limited);
}

TEST_CASE("FSM: execution budget defers work to the next tick") {
    Env e;
    StateMachineBuilder b;
    b.state({.id = "A"_n}).state({.id = "B"_n}).state({.id = "C"_n});
    b.initial("A"_n);
    b.onCondition("A"_n, "B"_n, Condition());
    b.onCondition("B"_n, "C"_n, Condition());
    auto def = b.build();
    REQUIRE(def);
    StateMachine fsm(*def);
    ExecutionBudget budget(1);
    e.ctx.budget = &budget;
    fsm.tick(e.at(0s));
    CHECK(fsm.currentState() == "B"_n);
    budget.resetUsage();
    fsm.tick(e.at(1s));
    CHECK(fsm.currentState() == "C"_n);
}

TEST_CASE("FSM: uninterruptible activity blocks transitions; abort cancels it") {
    Env e;
    int cancels = 0;
    struct Busy final : Action {
        int* c;
        explicit Busy(int* cc) : c(cc) {}
        ActionStatus start(TickContext&) override { return ActionStatus::Running; }
        ActionStatus update(TickContext&) override { return ActionStatus::Running; }
        void cancel(TickContext&) override { ++*c; }
    };
    REQUIRE(e.reg->add(ActionDefinition::make<Busy>("Busy"_n, &cancels).uninterruptible()));
    StateMachineBuilder b;
    b.state({.id = "Work"_n, .activity = "Busy"_n}).state({.id = "Other"_n});
    b.initial("Work"_n);
    b.onEvent("Work"_n, "Other"_n, "Go"_n);
    auto def = b.build(e.reg.get());
    REQUIRE(def);
    StateMachine fsm(*def, e.reg);
    fsm.tick(e.at(0s));
    fsm.tick(e.at(1s));
    e.inbox = {Event{"Go"_n}};
    fsm.tick(e.at(2s));
    CHECK(fsm.currentState() == "Work"_n);
    fsm.abort(e.ctx);
    CHECK(fsm.status() == Status::Aborted);
    CHECK(cancels == 1);
}

TEST_CASE("FSM: validation catches structural errors") {
    ActionRegistry reg;
    {
        StateMachineBuilder b;
        CHECK_FALSE(b.build());
    }
    {
        StateMachineBuilder b;
        b.state({.id = "A"_n}).state({.id = "A"_n});
        auto r = b.build();
        REQUIRE_FALSE(r);
        CHECK(r.error().message.find("duplicate") != std::string::npos);
        CHECK(r.error().message.find("no initial") != std::string::npos);
    }
    {
        StateMachineBuilder b;
        b.state({.id = "A"_n, .activity = "Nope"_n}).initial("A"_n);
        b.onCondition("A"_n, "Missing"_n, Condition());
        b.onEvent("A"_n, "A"_n, Name{});
        b.onTimeout("A"_n, "A"_n, 0s);
        auto r = b.build(&reg);
        REQUIRE_FALSE(r);
        const std::string& m = r.error().message;
        CHECK(m.find("not registered") != std::string::npos);
        CHECK(m.find("unknown target") != std::string::npos);
        CHECK(m.find("without event") != std::string::npos);
        CHECK(m.find("timeout must be positive") != std::string::npos);
    }
    {
        StateMachineBuilder b;
        b.state({.id = "A"_n}).state({.id = "B"_n}).state({.id = "C"_n}).initial("A"_n);
        b.onEvent("A"_n, "B"_n, "E"_n).onEvent("A"_n, "C"_n, "E"_n);
        auto r = b.build();
        REQUIRE_FALSE(r);
        CHECK(r.error().message.find("ambiguous") != std::string::npos);
    }
    {
        StateMachineBuilder b;
        b.state({.id = "A"_n}).state({.id = "Island"_n}).initial("A"_n);
        b.onSuccess("A"_n, "Island"_n);
        auto report = b.validate();
        CHECK_FALSE(report.ok()); // A 에 활동이 없다
        StateMachineBuilder c;
        c.state({.id = "A"_n, .final = true}).state({.id = "Island"_n, .final = true}).initial("A"_n);
        auto ok = c.validate();
        CHECK(ok.ok());
        REQUIRE(ok.warnings.size() == 1);
        CHECK(ok.warnings[0].find("unreachable") != std::string::npos);
    }
}

TEST_CASE("FSM: snapshot, restore and forceState") {
    Env e;
    StateMachineBuilder b("S"_n);
    b.state({.id = "A"_n}).state({.id = "B"_n}).initial("A"_n);
    b.onEvent("A"_n, "B"_n, "E"_n).onEvent("B"_n, "A"_n, "E"_n);
    auto def = b.build();
    REQUIRE(def);
    StateMachine fsm(*def);
    fsm.tick(e.at(0s));
    REQUIRE(fsm.forceState(e.ctx, "B"_n));
    CHECK(fsm.currentState() == "B"_n);
    CHECK_FALSE(fsm.forceState(e.ctx, "Z"_n));
    auto snap = fsm.snapshot(5s);
    StateMachine other(*def);
    REQUIRE(other.restore(snap, 10s));
    CHECK(other.currentState() == "B"_n);
    CHECK(other.timeInState(10s) == snap.stateTime);
    axiontela::Fnv1a64 h1, h2;
    snap.state = 99;
    CHECK_FALSE(other.restore(snap, 0s));
    (void)h1;
    (void)h2;
}
