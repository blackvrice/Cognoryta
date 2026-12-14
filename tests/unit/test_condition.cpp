#include <doctest/doctest.h>

#include <cognoryta/blackboard/Blackboard.hpp>
#include <cognoryta/condition/Condition.hpp>

using namespace cognoryta;
using namespace cognoryta::literals;

namespace {
struct Fixture {
    Blackboard bb;
    TickContext ctx;
    Fixture() {
        ctx.blackboard = &bb;
        (void)bb.set("health"_n, Value(25.0));
        (void)bb.set("ammo"_n, Value(3));
        (void)bb.set("maxAmmo"_n, Value(10));
        (void)bb.set("visible"_n, Value(true));
        (void)bb.set("mode"_n, Value("attack"));
        (void)bb.set("seenAt"_n, Value(Timestamp{1s}));
    }
};
} // namespace

TEST_CASE("Condition: leaves") {
    Fixture f;
    CHECK(Condition().evaluate(f.ctx));
    CHECK(Condition().empty());
    CHECK(Condition::constant(true).evaluate(f.ctx));
    CHECK_FALSE(Condition::constant(false).evaluate(f.ctx));
    CHECK(Condition::isTrue("visible"_n).evaluate(f.ctx));
    CHECK_FALSE(Condition::isTrue("health"_n).evaluate(f.ctx)); // Bool 이 아님
    CHECK_FALSE(Condition::isTrue("missing"_n).evaluate(f.ctx));
    CHECK(Condition::exists("ammo"_n).evaluate(f.ctx));
    CHECK(Condition::compare("health"_n, CompareOp::Less, 30.0).evaluate(f.ctx));
    CHECK(Condition::compare("ammo"_n, CompareOp::Equal, 3.0).evaluate(f.ctx)); // 수치 비교 (Int vs Float)
    CHECK_FALSE(Condition::compare("missing"_n, CompareOp::NotEqual, 1).evaluate(f.ctx));
    CHECK(Condition::compare("mode"_n, CompareOp::Equal, Value("attack")).evaluate(f.ctx));
    CHECK(Condition::compare("mode"_n, CompareOp::Less, Value("b")).evaluate(f.ctx));
    CHECK(Condition::compareKeys("ammo"_n, CompareOp::Less, "maxAmmo"_n).evaluate(f.ctx));
    CHECK(Condition::inRange("health"_n, 0, 25).evaluate(f.ctx));
    CHECK_FALSE(Condition::inRange("health"_n, 26, 100).evaluate(f.ctx));
    f.ctx.now = 2s;
    CHECK_FALSE(Condition::elapsedSince("seenAt"_n, 2s).evaluate(f.ctx));
    f.ctx.now = 3s;
    CHECK(Condition::elapsedSince("seenAt"_n, 2s).evaluate(f.ctx));
    CHECK(Condition::custom("Odd"_n, [](const TickContext& c) { return c.now == 3s; }).evaluate(f.ctx));
    CHECK_FALSE(Condition::custom("Null"_n, nullptr).valid());
}

TEST_CASE("Condition: events in inbox") {
    Fixture f;
    std::vector<Event> inbox{Event{"Alarm"_n}};
    f.ctx.inbox = inbox;
    CHECK(Condition::eventReceived("Alarm"_n).evaluate(f.ctx));
    CHECK_FALSE(Condition::eventReceived("Other"_n).evaluate(f.ctx));
}

TEST_CASE("Condition: composites and describe") {
    Fixture f;
    const Condition low = Condition::compare("health"_n, CompareOp::Less, 30.0);
    const Condition vis = Condition::isTrue("visible"_n);
    CHECK((low && vis).evaluate(f.ctx));
    CHECK_FALSE((low && !vis).evaluate(f.ctx));
    CHECK((Condition::constant(false) || vis).evaluate(f.ctx));
    CHECK_FALSE(Condition::xorOf(low, vis).evaluate(f.ctx));
    CHECK(Condition::xorOf(low, !vis).evaluate(f.ctx));
    CHECK(Condition::allOf({}).evaluate(f.ctx));
    CHECK_FALSE(Condition::anyOf({}).evaluate(f.ctx));
    const Condition c = vis && !low;
    // _n 리터럴은 컴파일 시간 해시라 이름표에 없다 → describe 는 해시 표기. intern 하면 이름이 보인다
    CHECK(c.describe().find('#') != std::string::npos);
    (void)Name::intern("visible");
    (void)Name::intern("health");
    CHECK(c.describe() == "(visible && !health < 30)");
    CHECK(c.nodeCount() == 4);
    // 사용자 함수가 합성 후에도 올바르게 연결된다
    int calls = 0;
    const Condition a = Condition::custom("A"_n, [&](const TickContext&) { ++calls; return true; });
    const Condition b = Condition::custom("B"_n, [&](const TickContext&) { calls += 10; return false; });
    CHECK_FALSE((a && b).evaluate(f.ctx));
    CHECK(calls == 11);
    CHECK((b || a).evaluate(f.ctx));
}

TEST_CASE("Condition: excessive depth is rejected, not evaluated") {
    Condition c = Condition::constant(true);
    for (int i = 0; i < 70; ++i) {
        c = !c;
    }
    CHECK_FALSE(c.valid());
    TickContext ctx;
    CHECK_FALSE(c.evaluate(ctx));
    CHECK(c.describe().starts_with("<invalid>"));
}
