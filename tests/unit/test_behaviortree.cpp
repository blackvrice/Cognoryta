#include <doctest/doctest.h>

#include <cognoryta/behaviortree/BehaviorTree.hpp>
#include <cognoryta/blackboard/Blackboard.hpp>
#include <cognoryta/debug/Trace.hpp>

using namespace cognoryta;
using namespace cognoryta::literals;

namespace {

// n tick 동안 Running 뒤 결과. 실행 기록을 남긴다.
struct Counter {
    int starts = 0, ticks = 0, cancels = 0;
};
class Timed final : public Action {
public:
    Timed(Counter* c, int ticks, ActionStatus r) : m_c(c), m_left(ticks), m_r(r) {}
    ActionStatus start(TickContext&) override {
        ++m_c->starts;
        return step();
    }
    ActionStatus update(TickContext&) override { return step(); }
    void cancel(TickContext&) override { ++m_c->cancels; }

private:
    ActionStatus step() {
        ++m_c->ticks;
        return m_left-- <= 0 ? m_r : ActionStatus::Running;
    }
    Counter* m_c;
    int m_left;
    ActionStatus m_r;
};

struct Env {
    ActionRegistry reg;
    Blackboard bb;
    TraceBuffer trace{1024};
    TickContext ctx;
    Counter ok, fail, slow, slow2;
    Env() {
        (void)reg.add(ActionDefinition::make<Timed>("Ok"_n, &ok, 0, ActionStatus::Succeeded));
        (void)reg.add(ActionDefinition::make<Timed>("Fail"_n, &fail, 0, ActionStatus::Failed));
        (void)reg.add(ActionDefinition::make<Timed>("Slow"_n, &slow, 2, ActionStatus::Succeeded));
        (void)reg.add(ActionDefinition::make<Timed>("Slow2"_n, &slow2, 100, ActionStatus::Succeeded));
        (void)reg.add(ActionDefinition::make<Timed>("Locked"_n, &slow2, 3, ActionStatus::Succeeded).uninterruptible());
        ctx.blackboard = &bb;
        ctx.trace = &trace;
    }
    std::shared_ptr<const BehaviorTreeDefinition> build(BehaviorTreeBuilder& b) {
        auto r = b.build(reg);
        if (!r) {
            FAIL(r.error().message);
        }
        return *r;
    }
    TickContext& at(Duration t) {
        ctx.now = t;
        return ctx;
    }
};

} // namespace

TEST_CASE("BT: sequence resumes the running child") {
    Env e;
    BehaviorTreeBuilder b("Seq"_n);
    b.sequence().action("Ok"_n).action("Slow"_n).action("Ok"_n).end();
    BehaviorTree t(e.build(b));
    CHECK(t.tick(e.at(0s)) == Status::Running);
    CHECK(t.tick(e.at(1s)) == Status::Running);
    CHECK(t.tick(e.at(2s)) == Status::Success);
    CHECK(e.ok.starts == 2); // 첫 Ok 는 다시 실행되지 않았다
    CHECK(e.slow.starts == 1);
    CHECK(t.nodeStatus(0) == Status::Success);
    CHECK(t.tick(e.at(3s)) == Status::Success); // 끝난 뒤
    t.reset();
    CHECK(t.status() == Status::Idle);
}

TEST_CASE("BT: selector falls through failures") {
    Env e;
    BehaviorTreeBuilder b;
    b.selector().action("Fail"_n).condition(Condition::constant(false)).action("Ok"_n).end();
    BehaviorTree t(e.build(b));
    CHECK(t.tick(e.at(0s)) == Status::Success);
    BehaviorTreeBuilder c;
    c.selector().action("Fail"_n).action("Fail"_n).end();
    BehaviorTree t2(e.build(c));
    CHECK(t2.tick(e.at(0s)) == Status::Failure);
}

TEST_CASE("BT: reactive selector preempts a running lower-priority branch") {
    Env e;
    BehaviorTreeBuilder b;
    b.reactiveSelector()
        .reactiveSequence().condition(Condition::isTrue("enemy"_n)).action("Slow2"_n, "Attack"_n).end()
        .action("Slow"_n, "Patrol"_n)
        .end();
    BehaviorTree t(e.build(b));
    CHECK(t.tick(e.at(0s)) == Status::Running); // Patrol
    REQUIRE(e.bb.set("enemy"_n, Value(true)));
    CHECK(t.tick(e.at(1s)) == Status::Running); // Attack, Patrol 중단
    CHECK(e.slow.cancels == 1);
    CHECK(t.nodeStatus(4) == Status::Aborted);
    REQUIRE(e.bb.set("enemy"_n, Value(false)));
    t.tick(e.at(2s)); // 다시 Patrol, Attack 중단
    CHECK(e.slow2.cancels == 1);
}

TEST_CASE("BT: reactive sequence re-checks conditions every tick") {
    Env e;
    REQUIRE(e.bb.set("ok"_n, Value(true)));
    BehaviorTreeBuilder b;
    b.reactiveSequence().condition(Condition::isTrue("ok"_n)).action("Slow2"_n).end();
    BehaviorTree t(e.build(b));
    CHECK(t.tick(e.at(0s)) == Status::Running);
    REQUIRE(e.bb.set("ok"_n, Value(false)));
    CHECK(t.tick(e.at(1s)) == Status::Failure);
    CHECK(e.slow2.cancels == 1);
}

TEST_CASE("BT: uninterruptible action is not preempted by reactive nodes") {
    Env e;
    BehaviorTreeBuilder b;
    b.reactiveSelector().condition(Condition::isTrue("x"_n)).action("Locked"_n).end();
    BehaviorTree t(e.build(b));
    CHECK(t.tick(e.at(0s)) == Status::Running);
    REQUIRE(e.bb.set("x"_n, Value(true)));
    CHECK(t.tick(e.at(1s)) == Status::Running); // Locked 계속
    CHECK(e.slow2.cancels == 0);
    t.tick(e.at(2s));
    t.tick(e.at(3s)); // Locked 성공 → Success
    CHECK(t.status() == Status::Success);
}

TEST_CASE("BT: parallel thresholds") {
    Env e;
    BehaviorTreeBuilder all;
    all.parallel().action("Ok"_n).action("Slow"_n).end();
    BehaviorTree t(e.build(all));
    CHECK(t.tick(e.at(0s)) == Status::Running);
    CHECK(t.tick(e.at(1s)) == Status::Running);
    CHECK(t.tick(e.at(2s)) == Status::Success);
    CHECK(e.ok.starts == 1); // 이미 성공한 자식은 다시 tick 하지 않는다

    BehaviorTreeBuilder one;
    one.parallel(1).action("Slow2"_n).action("Ok"_n).end();
    BehaviorTree t2(e.build(one));
    CHECK(t2.tick(e.at(0s)) == Status::Success);
    CHECK(e.slow2.cancels == 1); // 남은 자식 중단

    BehaviorTreeBuilder f;
    f.parallel(2, 1).action("Slow2"_n).action("Fail"_n).end();
    BehaviorTree t3(e.build(f));
    CHECK(t3.tick(e.at(0s)) == Status::Failure);
}

TEST_CASE("BT: decorators") {
    Env e;
    BehaviorTreeBuilder inv;
    inv.sequence().inverter().action("Fail"_n).succeeder().action("Fail"_n).end();
    CHECK(BehaviorTree(e.build(inv)).tick(e.at(0s)) == Status::Success);

    BehaviorTreeBuilder failer;
    failer.failer().action("Ok"_n);
    CHECK(BehaviorTree(e.build(failer)).tick(e.at(0s)) == Status::Failure);

    BehaviorTreeBuilder rep;
    rep.repeat(3).action("Ok"_n);
    BehaviorTree r(e.build(rep));
    const int before = e.ok.starts;
    CHECK(r.tick(e.at(0s)) == Status::Running);
    CHECK(r.tick(e.at(1s)) == Status::Running);
    CHECK(r.tick(e.at(2s)) == Status::Success);
    CHECK(e.ok.starts - before == 3);

    BehaviorTreeBuilder retry;
    retry.retry(2).action("Fail"_n);
    BehaviorTree rt(e.build(retry));
    CHECK(rt.tick(e.at(0s)) == Status::Running);
    CHECK(rt.tick(e.at(1s)) == Status::Running);
    CHECK(rt.tick(e.at(2s)) == Status::Failure);

    BehaviorTreeBuilder to;
    to.timeout(2s).action("Slow2"_n);
    BehaviorTree tt(e.build(to));
    CHECK(tt.tick(e.at(0s)) == Status::Running);
    CHECK(tt.tick(e.at(1s)) == Status::Running);
    CHECK(tt.tick(e.at(2s)) == Status::Failure);
    CHECK(e.slow2.cancels == 1);
}

TEST_CASE("BT: wait node and infinite repeat") {
    Env e;
    BehaviorTreeBuilder b;
    b.repeat(0).sequence().action("Ok"_n).wait(2s).end();
    BehaviorTree t(e.build(b));
    for (int s = 0; s < 10; ++s) {
        CHECK(t.tick(e.at(Duration(std::chrono::seconds(s)))) == Status::Running);
    }
    CHECK(e.ok.starts >= 3);
    CHECK(e.ok.starts <= 5);
}

TEST_CASE("BT: budget exhaustion resumes in place") {
    Env e;
    BehaviorTreeBuilder b;
    b.sequence().action("Ok"_n).action("Ok"_n).action("Ok"_n).action("Ok"_n).end();
    BehaviorTree t(e.build(b));
    ExecutionBudget budget(3); // 루트 + 2개
    e.ctx.budget = &budget;
    CHECK(t.tick(e.at(0s)) == Status::Running);
    CHECK(e.ok.starts == 2);
    budget.resetUsage();
    CHECK(t.tick(e.at(1s)) == Status::Success);
    CHECK(e.ok.starts == 4);
}

TEST_CASE("BT: abort cancels running actions and marks nodes aborted") {
    Env e;
    BehaviorTreeBuilder b;
    b.sequence().action("Slow2"_n).end();
    BehaviorTree t(e.build(b));
    t.tick(e.at(0s));
    t.abort(e.ctx);
    CHECK(t.status() == Status::Aborted);
    CHECK(t.nodeStatus(1) == Status::Aborted);
    CHECK(e.slow2.cancels == 1);
    CHECK(t.tick(e.at(1s)) == Status::Aborted);
}

TEST_CASE("BT: one definition, many independent instances") {
    Env e;
    BehaviorTreeBuilder b;
    b.sequence().action("Slow"_n).end();
    auto def = e.build(b);
    BehaviorTree a(def), c(def);
    a.tick(e.at(0s));
    a.tick(e.at(1s));
    CHECK(a.tick(e.at(2s)) == Status::Success);
    CHECK(c.status() == Status::Idle);
    CHECK(c.tick(e.at(3s)) == Status::Running);
    CHECK(def.use_count() == 3);
}

TEST_CASE("BT: validation") {
    Env e;
    BehaviorTreeBuilder empty;
    CHECK_FALSE(empty.build(e.reg));
    BehaviorTreeBuilder unclosed;
    unclosed.sequence().action("Ok"_n);
    CHECK(unclosed.build(e.reg).error().message.find("not closed") != std::string::npos);
    BehaviorTreeBuilder noKids;
    noKids.sequence().end();
    CHECK(noKids.build(e.reg).error().message.find("no children") != std::string::npos);
    BehaviorTreeBuilder twoRoots;
    twoRoots.action("Ok"_n).action("Ok"_n);
    CHECK(twoRoots.build(e.reg).error().message.find("second root") != std::string::npos);
    BehaviorTreeBuilder unknown;
    unknown.action("Nope"_n);
    CHECK(unknown.build(e.reg).error().message.find("not registered") != std::string::npos);
    BehaviorTreeBuilder par;
    par.parallel(3).action("Ok"_n).end();
    CHECK(par.build(e.reg).error().message.find("threshold") != std::string::npos);
    BehaviorTreeBuilder extraEnd;
    extraEnd.action("Ok"_n).end();
    CHECK_FALSE(extraEnd.build(e.reg));
    BehaviorTreeBuilder deep;
    for (int i = 0; i < 130; ++i) {
        deep.sequence();
    }
    deep.action("Ok"_n);
    for (int i = 0; i < 130; ++i) {
        deep.end();
    }
    CHECK(deep.build(e.reg).error().message.find("deeper") != std::string::npos);
}

TEST_CASE("BT: trace and JSON visualization data") {
    Env e;
    BehaviorTreeBuilder b("Viz"_n);
    b.sequence("Root"_n).condition(Condition::isTrue("a"_n), "HasA"_n).action("Ok"_n).wait(1s).end();
    auto def = e.build(b);
    BehaviorTree t(def);
    REQUIRE(e.bb.set("a"_n, Value(true)));
    t.tick(e.at(0s));
    const std::string json = t.toJson();
    CHECK(json.find("\"type\":\"Condition\"") != std::string::npos);
    CHECK(json.find("\"status\":\"Running\"") != std::string::npos);
    (void)Name::intern("Ok");
    CHECK(def->toJson().find("\"action\":\"Ok\"") != std::string::npos);
    bool sawNode = false;
    for (const auto& r : e.trace.records()) {
        sawNode = sawNode || r.kind == TraceKind::NodeStatus;
    }
    CHECK(sawNode);
    CHECK(t.actionRunner(2) != nullptr);
    CHECK(t.actionRunner(0) == nullptr);
}
