#include <doctest/doctest.h>

#include <cognoryta/core/Budget.hpp>
#include <cognoryta/core/Name.hpp>
#include <cognoryta/debug/Trace.hpp>
#include <cognoryta/profiling/Profiling.hpp>
#include <cognoryta/value/Value.hpp>

using namespace cognoryta;
using namespace cognoryta::literals;

TEST_CASE("Name: literal and runtime hash agree") {
    constexpr Name a = "Patrol"_n;
    static_assert(a.valid());
    CHECK(a == Name("Patrol"));
    CHECK_FALSE(Name("").valid());
    auto r = Name::intern("Patrol");
    REQUIRE(r.has_value());
    CHECK(*r == a);
    CHECK(nameString(a) == "Patrol");
    CHECK(nameString(Name::fromHash(0x1234)).starts_with("#"));
    CHECK(nameString(Name{}) == "<none>");
    CHECK_FALSE(Name::intern("").has_value());
}

TEST_CASE("Value: types, accessors and comparison") {
    CHECK(Value().type() == ValueType::None);
    CHECK(Value(true).type() == ValueType::Bool);
    CHECK(Value(3).type() == ValueType::Int);
    CHECK(Value(3u).type() == ValueType::UInt);
    CHECK(Value(2.5).type() == ValueType::Float);
    CHECK(Value(2.5f).type() == ValueType::Float);
    CHECK(Value("x").type() == ValueType::String);
    CHECK(Value(Vector3{1, 2, 3}).type() == ValueType::Vector3);
    CHECK(Value(EnumValue{"Mode"_n, 2}).type() == ValueType::Enum);
    CHECK(Value(Timestamp{5s}).type() == ValueType::Timestamp);
    CHECK(Value(Duration(5s)).type() == ValueType::Duration);
    CHECK(Value("id"_n).type() == ValueType::Identifier);
    CHECK(Value(EntityRef{7}).type() == ValueType::Handle);
    CHECK(Value(ValueArray{Value(1), Value(2)}).array()->size() == 2);
    Value m(ValueMap{{"b"_n, Value(2)}, {"a"_n, Value(1)}, {"b"_n, Value(3)}});
    REQUIRE(m.map() != nullptr);
    CHECK(m.map()->size() == 2);
    CHECK(*m.field("b"_n) == Value(3));
    CHECK(m.field("zz"_n) == nullptr);
    CHECK(*Value(3).get<i64>() == 3);
    CHECK(Value(3).get<f64>() == nullptr);
    CHECK(*Value(true).toNumber() == 1.0);
    CHECK_FALSE(Value("x").toNumber().has_value());
    CHECK(Value(ValueArray{Value(1)}) == Value(ValueArray{Value(1)}));
    CHECK_FALSE(Value(1) == Value(1.0)); // 타입이 다르다
    CHECK(Value(1.5).toString() == "1.5");
    CHECK(Value(UserValue{"T"_n, nullptr}).type() == ValueType::User);
}

TEST_CASE("Value: hash differs by type and content") {
    auto h = [](const Value& v) {
        axiontela::Fnv1a64 f;
        hashValue(f, v);
        return f.value();
    };
    CHECK(h(Value(1)) != h(Value(1.0)));
    CHECK(h(Value(1)) == h(Value(1)));
    CHECK(h(Value("a")) != h(Value("b")));
}

TEST_CASE("Budget: steps, cancellation and deadline") {
    ExecutionBudget b(3);
    CHECK(b.consume());
    CHECK(b.consume());
    CHECK(b.consume());
    CHECK_FALSE(b.consume());
    CHECK(b.reason() == BudgetStop::Steps);
    b.resetUsage();
    CHECK(b.consume());

    CancellationSource src;
    ExecutionBudget c;
    c.setCancellation(src.token());
    CHECK(c.consume());
    src.cancel();
    CHECK_FALSE(c.consume());
    CHECK(c.reason() == BudgetStop::Cancelled);

    ExecutionBudget d;
    d.setDeadline(ExecutionBudget::WallClock::now() - 1s);
    CHECK_FALSE(d.consume());
    CHECK(d.reason() == BudgetStop::Deadline);
}

TEST_CASE("Trace: ring buffer overwrites and exports JSON") {
    TraceBuffer t(2);
    t.record(TraceRecord{1, 0s, 1, TraceKind::Custom, 0, 0, "a"_n, {}, 0});
    t.record(TraceRecord{2, 0s, 1, TraceKind::Custom, 0, 0, "b"_n, {}, 0});
    t.record(TraceRecord{3, 0s, 2, TraceKind::NodeStatus, 1, 4, "c\"q"_n, {}, 0.5});
    CHECK(t.size() == 2);
    CHECK(t.overwritten() == 1);
    auto r = t.records();
    CHECK(r[0].frame == 2);
    CHECK(r[1].frame == 3);
    const std::string json = t.exportJson();
    CHECK(json.front() == '[');
    CHECK(json.find("\"kind\":\"NodeStatus\"") != std::string::npos);
    t.setAgentFilter(1);
    t.record(TraceRecord{4, 0s, 2, TraceKind::Custom, 0, 0, {}, {}, 0});
    CHECK(t.totalRecorded() == 3);
}

TEST_CASE("Profiling: histogram percentiles and timing stat") {
    LatencyHistogram h(100);
    CHECK(h.percentile(0.5) == 0);
    for (u64 i = 1; i <= 100; ++i) {
        h.add(i);
    }
    CHECK(h.percentile(0.0) == 1);
    CHECK(h.percentile(1.0) == 100);
    CHECK(h.percentile(0.5) >= 50);
    CHECK(h.percentile(0.5) <= 51);
    TimingStat s;
    {
        ProfileScope p("test", &s);
    }
    CHECK(s.count == 1);
}
