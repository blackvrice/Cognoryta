#include <doctest/doctest.h>

#include <cognoryta/blackboard/Blackboard.hpp>

#include <thread>

using namespace cognoryta;
using namespace cognoryta::literals;

namespace {
const Key<f64> kHealth{"health"};
const Key<bool> kAlert{"alert"};
const Key<std::string> kName{"name"};
} // namespace

TEST_CASE("Blackboard: set, get and typed access") {
    Blackboard bb;
    CHECK(bb.set(kHealth, 50.0));
    CHECK(bb.getOr(kHealth, 0.0) == 50.0);
    CHECK(bb.get(kAlert) == std::nullopt);
    CHECK(bb.getChecked(kAlert).error().code == ErrorCode::NotFound);
    REQUIRE(bb.set("health"_n, Value(3)));            // 스키마 없음: 타입 바꾸기 허용
    CHECK(bb.getChecked(kHealth).error().code == ErrorCode::ValidationFailed);
    CHECK(bb.has("health"_n));
    CHECK(bb.remove("health"_n));
    CHECK_FALSE(bb.remove("health"_n));
    CHECK(bb.size() == 0);
}

TEST_CASE("Blackboard: schema enforces types and provides defaults") {
    Blackboard bb;
    REQUIRE(bb.declare(kHealth, 100.0));
    CHECK(bb.getOr(kHealth, 0.0) == 100.0); // 기본값
    CHECK(bb.set("health"_n, Value(1)).error().code == ErrorCode::ValidationFailed);
    CHECK(bb.set(kHealth, 1.0));
    CHECK(bb.declare(kHealth.name, ValueType::Int).error().code == ErrorCode::AlreadyExists);
    CHECK(bb.declare("x"_n, ValueType::Int, Value(1.0)).error().code == ErrorCode::ValidationFailed);
    CHECK(bb.declaredType(kHealth.name) == ValueType::Float);
}

TEST_CASE("Blackboard: hierarchy reads parent, writes local") {
    auto global = std::make_shared<Blackboard>();
    auto group = std::make_shared<Blackboard>(global);
    Blackboard local(group);
    REQUIRE(global->set(kName, std::string("world")));
    REQUIRE(group->set(kHealth, 10.0));
    CHECK(local.getOr(kName, std::string()) == "world");
    CHECK(local.getOr(kHealth, 0.0) == 10.0);
    REQUIRE(local.set(kHealth, 20.0));
    CHECK(local.getOr(kHealth, 0.0) == 20.0);
    CHECK(group->getOr(kHealth, 0.0) == 10.0);
    CHECK(local.hasLocal(kHealth.name));
    CHECK_FALSE(local.hasLocal(kName.name));
}

TEST_CASE("Blackboard: revision, read-only, compareAndSet") {
    Blackboard bb;
    const u64 r0 = bb.revision();
    REQUIRE(bb.set(kHealth, 1.0));
    CHECK(bb.revision() == r0 + 1);
    CHECK(bb.revisionOf(kHealth.name) == bb.revision());
    REQUIRE(bb.setReadOnly(kHealth.name, true));
    CHECK(bb.set(kHealth, 2.0).error().code == ErrorCode::PermissionDenied);
    CHECK_FALSE(bb.remove(kHealth.name));
    REQUIRE(bb.setReadOnly(kHealth.name, false));
    CHECK(bb.compareAndSet(kHealth.name, Value(1.0), Value(5.0)));
    CHECK(bb.compareAndSet(kHealth.name, Value(1.0), Value(6.0)).error().code == ErrorCode::ValidationFailed);
    CHECK(bb.getOr(kHealth, 0.0) == 5.0);
    CHECK(bb.compareAndSet("new"_n, Value{}, Value(1)));
    CHECK(bb.setReadOnly("missing"_n, true).error().code == ErrorCode::NotFound);
}

TEST_CASE("Blackboard: expiration by time") {
    Blackboard bb;
    bb.setTime(0s);
    REQUIRE(bb.set(kAlert.name, Value(true), {.ttl = 2s}));
    bb.setTime(1s);
    CHECK(bb.getOr(kAlert, false));
    bb.setTime(2s);
    CHECK_FALSE(bb.has(kAlert.name));
    int expired = 0;
    bb.subscribe(Name{}, [&](const BlackboardChange& c) { expired += c.kind == ChangeKind::Expired ? 1 : 0; });
    CHECK(bb.purgeExpired() == 1);
    CHECK(expired == 1);
}

TEST_CASE("Blackboard: change listeners and unsubscribe") {
    Blackboard bb;
    std::vector<f64> seen;
    const ListenerId id = bb.subscribe(kHealth.name, [&](const BlackboardChange& c) {
        if (c.current) {
            seen.push_back(*c.current->get<f64>());
        }
        if (c.previous) {
            CHECK(c.previous->get<f64>() != nullptr);
        }
    });
    REQUIRE(bb.set(kHealth, 1.0));
    REQUIRE(bb.set(kHealth, 2.0));
    REQUIRE(bb.set(kAlert, true)); // 다른 키
    CHECK(seen == std::vector<f64>{1.0, 2.0});
    CHECK(bb.unsubscribe(id));
    CHECK_FALSE(bb.unsubscribe(id));
    REQUIRE(bb.set(kHealth, 3.0));
    CHECK(seen.size() == 2);
}

TEST_CASE("Blackboard: recursive notification is bounded") {
    Blackboard bb;
    int calls = 0;
    bb.subscribe(kHealth.name, [&](const BlackboardChange& c) {
        ++calls;
        (void)bb.set(kHealth, *c.current->get<f64>() + 1.0); // 자기 자신을 다시 쓴다
    });
    REQUIRE(bb.set(kHealth, 0.0));
    CHECK(calls == 8); // kMaxNotifyDepth
    CHECK(bb.getOr(kHealth, 0.0) == 8.0);
}

TEST_CASE("Blackboard: batch is all-or-nothing") {
    Blackboard bb;
    REQUIRE(bb.declare(kHealth, 1.0));
    Blackboard::Batch bad;
    bad.set(kAlert.name, Value(true)).set(kHealth.name, Value("wrong"));
    CHECK_FALSE(bb.apply(std::move(bad)));
    CHECK_FALSE(bb.has(kAlert.name));
    Blackboard::Batch good;
    good.set(kAlert.name, Value(true)).set(kHealth.name, Value(4.0)).remove("nothing"_n);
    CHECK(bb.apply(std::move(good)));
    CHECK(bb.getOr(kHealth, 0.0) == 4.0);
}

TEST_CASE("Blackboard: snapshot and restore") {
    Blackboard bb;
    REQUIRE(bb.set(kHealth, 1.0));
    BlackboardSnapshot s = bb.snapshot();
    REQUIRE(bb.set(kHealth, 2.0));
    REQUIRE(bb.set(kAlert, true));
    CHECK(*s.find(kHealth.name)->get<f64>() == 1.0);
    CHECK(s.size() == 1);
    REQUIRE(bb.restore(s));
    CHECK(bb.getOr(kHealth, 0.0) == 1.0);
    CHECK_FALSE(bb.has(kAlert.name));
    Blackboard typed;
    REQUIRE(typed.declare(kHealth.name, ValueType::Int));
    CHECK_FALSE(typed.restore(s));
}

TEST_CASE("Blackboard: synchronized mode supports concurrent readers and writers") {
    auto bb = std::make_shared<Blackboard>(nullptr, Blackboard::Concurrency::Synchronized);
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([bb, t] {
            for (int i = 0; i < 1000; ++i) {
                (void)bb->set(Name("k" + std::to_string(t)), Value(i));
                (void)bb->get(Name("k" + std::to_string((t + 1) % 4)));
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    CHECK(bb->size() == 4);
    CHECK(*bb->get(Name("k0"))->get<i64>() == 999);
}
