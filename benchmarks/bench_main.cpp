// Cognoryta 벤치마크 — 외부 라이브러리 없이 직접 잰다 (평균 · P50 · P95 · P99 · 처리량 · 메모리).
//
//   cognoryta_bench                 # 전체 (1M Agent 포함, 수 분 · 수 GB 이하)
//   cognoryta_bench --quick         # 작은 규모 (CI 연기 시험)
//   cognoryta_bench --filter Tree   # 이름에 포함된 것만
//   cognoryta_bench --json out.json # 결과 파일
//
// 결과는 이 실행 환경 (CPU · 컴파일러 · 빌드 설정) 의 실측값일 뿐이다. 다른 기계 · 다른 라이브러리와 직접 비교하지 않는다.

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <new>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  define NOMINMAX
#  include <windows.h>
#  include <psapi.h>
#else
#  include <sys/resource.h>
#endif

#include "support/Scenario.hpp"

#include <cognoryta/core/Version.hpp>
#if defined(COGNORYTA_BENCH_CAPI)
#  include <cognoryta/capi/cognoryta.h>
#endif

using namespace cognoryta_test;
using Clock = std::chrono::steady_clock;

// ---- 할당 계수 (전역 operator new 교체) — 갱신 한 번의 힙 할당 수를 보고한다 ------------------------------------------
namespace {
std::atomic<u64> g_allocs{0};
} // namespace
// GCC 는 교체한 전역 new/delete 의 malloc/free 짝을 인라인 뒤 "어긋난 해제" 로 잘못 본다 (-Wmismatched-new-delete 오탐)
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif
void* operator new(std::size_t n) {
    g_allocs.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(n == 0 ? 1 : n)) {
        return p;
    }
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace {

u64 rssBytes() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc)) {
        return pmc.WorkingSetSize;
    }
    return 0;
#else
    rusage ru{};
    getrusage(RUSAGE_SELF, &ru);
#  if defined(__APPLE__)
    return static_cast<u64>(ru.ru_maxrss); // 최대값 (bytes)
#  else
    return static_cast<u64>(ru.ru_maxrss) * 1024u; // 최대값 (KB)
#  endif
#endif
}

struct Result {
    std::string name;
    std::string unit;     // 한 반복의 의미
    u64 iterations = 0;
    f64 meanNs = 0, p50 = 0, p95 = 0, p99 = 0;
    f64 throughput = 0;   // 단위 / 초
    std::string throughputUnit;
    f64 memoryMB = 0;     // 측정 대상이 쓴 메모리 추정 (RSS 차이; 0 = 재지 않음)
    std::string note;
};

std::vector<Result> g_results;
std::string g_filter;
bool g_quick = false;

bool selected(const std::string& name) {
    return g_filter.empty() || name.find(g_filter) != std::string::npos;
}

f64 pct(std::vector<f64>& v, f64 q) {
    if (v.empty()) {
        return 0;
    }
    std::sort(v.begin(), v.end());
    const usize i = static_cast<usize>(q * static_cast<f64>(v.size() - 1) + 0.5);
    return v[std::min(i, v.size() - 1)];
}

// samples 번 fn 을 재고 (각 표본은 batch 번 반복), 반복 하나당 시간을 낸다
Result measure(const std::string& name, const std::string& unit, u32 samples, u32 batch,
               const std::function<void()>& fn, f64 unitsPerIteration = 1, const std::string& tpUnit = "ops/s") {
    for (u32 i = 0; i < std::max<u32>(1, batch / 4); ++i) {
        fn(); // 예열
    }
    std::vector<f64> t;
    t.reserve(samples);
    f64 total = 0;
    const u64 allocs0 = g_allocs.load();
    for (u32 s = 0; s < samples; ++s) {
        const auto a = Clock::now();
        for (u32 i = 0; i < batch; ++i) {
            fn();
        }
        const f64 ns = static_cast<f64>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - a).count()) /
                       static_cast<f64>(batch);
        t.push_back(ns);
        total += ns;
    }
    Result r;
    r.name = name;
    r.unit = unit;
    r.iterations = static_cast<u64>(samples) * batch;
    r.meanNs = total / samples;
    r.p50 = pct(t, 0.50);
    r.p95 = pct(t, 0.95);
    r.p99 = pct(t, 0.99);
    r.throughput = r.meanNs > 0 ? unitsPerIteration * 1e9 / r.meanNs : 0;
    r.throughputUnit = tpUnit;
    char note[64];
    std::snprintf(note, sizeof note, "%.2f allocs/op",
                  static_cast<f64>(g_allocs.load() - allocs0) / static_cast<f64>(r.iterations));
    r.note = note;
    return r;
}

void report(Result r) {
    std::printf("%-44s %10.1f ns  p50 %10.1f  p95 %10.1f  p99 %10.1f  %14.0f %-12s %8.1f MB  %s\n", r.name.c_str(),
                r.meanNs, r.p50, r.p95, r.p99, r.throughput, r.throughputUnit.c_str(), r.memoryMB, r.note.c_str());
    std::fflush(stdout);
    g_results.push_back(std::move(r));
}

// ---- Blackboard ---------------------------------------------------------------------------------------------------
void benchBlackboard() {
    if (!selected("Blackboard")) {
        return;
    }
    Blackboard bb;
    std::vector<Name> keys;
    for (int i = 0; i < 32; ++i) {
        keys.push_back(Name("key" + std::to_string(i)));
        (void)bb.set(keys.back(), Value(static_cast<f64>(i)));
    }
    usize k = 0;
    f64 sink = 0;
    report(measure("Blackboard.get (32 keys)", "get", 200, 10000, [&] {
        const Value* v = bb.find(keys[k++ & 31]);
        sink += v != nullptr ? 1.0 : 0.0;
    }));
    f64 x = 0;
    report(measure("Blackboard.set (32 keys, same type)", "set", 200, 10000,
                   [&] { (void)bb.set(keys[k++ & 31], Value(x += 1.0)); }));
    Blackboard child(std::make_shared<Blackboard>());
    for (int i = 0; i < 32; ++i) {
        (void)child.parent()->set(keys[static_cast<usize>(i)], Value(1.0));
    }
    report(measure("Blackboard.get (parent lookup)", "get", 200, 10000, [&] {
        sink += child.get(keys[k++ & 31]).has_value() ? 1.0 : 0.0;
    }));
    report(measure("Blackboard.snapshot (32 keys)", "snapshot", 200, 200, [&] {
        auto s = bb.snapshot();
        sink += static_cast<f64>(s.size());
    }));
    Blackboard sync(nullptr, Blackboard::Concurrency::Synchronized);
    for (auto key : keys) {
        (void)sync.set(key, Value(1.0));
    }
    report(measure("Blackboard.get (synchronized, 1 thread)", "get", 200, 10000,
                   [&] { sink += sync.get(keys[k++ & 31]).has_value() ? 1.0 : 0.0; }));
    if (sink < 0) {
        std::puts("");
    }
}

// ---- Condition ----------------------------------------------------------------------------------------------------
void benchCondition() {
    if (!selected("Condition")) {
        return;
    }
    Blackboard bb;
    (void)bb.set("hp"_n, Value(30.0));
    (void)bb.set("visible"_n, Value(true));
    (void)bb.set("ammo"_n, Value(4));
    TickContext ctx;
    ctx.blackboard = &bb;
    const Condition simple = Condition::compare("hp"_n, CompareOp::Less, 50.0);
    const Condition composite = (Condition::isTrue("visible"_n) && simple) ||
                                (Condition::compare("ammo"_n, CompareOp::Greater, 0) && !Condition::isTrue("fleeing"_n));
    int hits = 0;
    report(measure("Condition.compare", "eval", 200, 20000, [&] { hits += simple.evaluate(ctx) ? 1 : 0; }));
    report(measure("Condition.composite (6 leaves)", "eval", 200, 20000, [&] { hits += composite.evaluate(ctx) ? 1 : 0; }));
    if (hits < 0) {
        std::puts("");
    }
}

// ---- Event --------------------------------------------------------------------------------------------------------
void benchEvents() {
    if (!selected("Event")) {
        return;
    }
    EventBus bus({.maxQueueSize = 1u << 20});
    u64 got = 0;
    bus.subscribe("Hit"_n, [&](const Event&) { ++got; });
    const u32 batch = 1000;
    Duration now{0};
    report(measure("EventBus.enqueue+dispatch (1000/batch)", "event", 100, 1,
                   [&] {
                       for (u32 i = 0; i < batch; ++i) {
                           (void)bus.enqueue(Event{"Hit"_n, Value(static_cast<i64>(i)), static_cast<i32>(i & 3)});
                       }
                       now += 1ms;
                       (void)bus.dispatchPending(now);
                   },
                   batch, "events/s"));
    report(measure("EventBus.publish (1 subscriber)", "event", 200, 10000,
                   [&] { (void)bus.publish(Event{"Hit"_n}); }));
    if (got == 0) {
        std::puts("no events");
    }
}

// ---- FSM ----------------------------------------------------------------------------------------------------------
void benchStateMachine() {
    if (!selected("StateMachine")) {
        return;
    }
    StateMachineBuilder b("Bench"_n);
    for (int i = 0; i < 8; ++i) {
        b.state({.id = Name("S" + std::to_string(i))});
    }
    b.initial(Name("S0"));
    for (int i = 0; i < 8; ++i) {
        b.onEvent(Name("S" + std::to_string(i)), Name("S" + std::to_string((i + 1) % 8)), "Next"_n);
        b.onCondition(Name("S" + std::to_string(i)), Name("S0"), Condition::isTrue("reset"_n));
    }
    auto def = b.build().value();
    StateMachine fsm(def);
    Blackboard bb;
    TickContext ctx;
    ctx.blackboard = &bb;
    std::vector<Event> inbox{Event{"Next"_n}};
    report(measure("StateMachine.tick (no transition)", "tick", 200, 10000, [&] { fsm.tick(ctx); }));
    ctx.inbox = inbox;
    report(measure("StateMachine.tick (event transition)", "transition", 200, 10000, [&] { fsm.tick(ctx); }, 1,
                   "transitions/s"));
}

// ---- BT 단독 ------------------------------------------------------------------------------------------------------
void benchTreeTick() {
    if (!selected("BehaviorTree")) {
        return;
    }
    World world({.seed = 1});
    registerScenarioActions(world.actions());
    auto def = guardTree(world.actions());
    BehaviorTree t(def);
    Blackboard bb;
    axiontela::random::CounterRng rng(3);
    TickContext ctx;
    ctx.blackboard = &bb;
    ctx.rng = &rng;
    Duration now{0};
    report(measure("BehaviorTree.tick (guard tree, 9 nodes)", "tick", 200, 10000, [&] {
        now += 1ms;
        ctx.now = now;
        t.tick(ctx);
    }));
    StateMachine device(deviceMachine(world.actions()), world.actionsShared());
    Blackboard dbb;
    ctx.blackboard = &dbb;
    report(measure("StateMachine.tick (device, activities)", "tick", 200, 10000, [&] {
        now += 1ms;
        ctx.now = now;
        device.tick(ctx);
    }));
}

// ---- v0.2.0 시나리오 (HFSM · BT 노드 규모 · Observer Abort · Hot Reload) ------------------------------------------
void benchV020Features() {
    if (!selected("v020") && !selected("HFSM") && !selected("BehaviorTree")) {
        return;
    }
    // 1) HFSM 전이
    StateMachineBuilder hb("BenchHFSM"_n);
    hb.composite("Alive"_n, "Idle"_n)
        .state({.id = "Idle"_n, .parent = "Alive"_n})
        .composite("Combat"_n, "Search"_n, "Alive"_n)
        .state({.id = "Search"_n, .parent = "Combat"_n})
        .state({.id = "Attack"_n, .parent = "Combat"_n})
        .initial("Alive"_n)
        .onEvent("Idle"_n, "Combat"_n, "Engage"_n)
        .onEvent("Search"_n, "Attack"_n, "Lock"_n)
        .onEvent("Combat"_n, "Idle"_n, "Clear"_n);
    auto hdef = hb.build().value();
    StateMachine hfsm(hdef);
    Blackboard hbb;
    TickContext hctx;
    hctx.blackboard = &hbb;
    std::vector<Event> evEngage{Event{"Engage"_n}};
    std::vector<Event> evClear{Event{"Clear"_n}};
    bool toggle = false;
    report(measure("HFSM.tick (nested transition)", "transition", 200, 5000, [&] {
        hctx.inbox = toggle ? evClear : evEngage;
        toggle = !toggle;
        hfsm.tick(hctx);
    }, 1, "transitions/s"));

    // 2) BehaviorTree 노드 규모별 (10 / 50 / 100 / 500 / 1000)
    ActionRegistry reg;
    (void)reg.add(ActionDefinition::fromFunction("Step"_n, [](TickContext&) { return ActionStatus::Succeeded; }));
    const std::vector<u32> nodeCounts = g_quick ? std::vector<u32>{10u, 50u} : std::vector<u32>{10u, 50u, 100u, 500u, 1000u};
    for (u32 targetNodes : nodeCounts) {
        BehaviorTreeBuilder b("ScaleBT"_n);
        b.sequence();
        for (u32 k = 1; k < targetNodes; ++k) {
            b.action("Step"_n);
        }
        b.end();
        auto def = b.build(reg).value();
        BehaviorTree bt(def);
        Blackboard bb;
        TickContext ctx;
        ctx.blackboard = &bb;
        const std::string label = "BehaviorTree.tick (" + std::to_string(targetNodes) + " nodes)";
        report(measure(label, "tick", 100, targetNodes >= 500 ? 200 : 2000, [&] {
            bt.reset();
            bt.tick(ctx);
        }));
    }

    // 3) Observer Abort 반응
    (void)reg.add(ActionDefinition::fromFunction("Hold"_n, [](TickContext&) { return ActionStatus::Running; }));
    auto obsDef = BehaviorTreeBuilder("ObsBench"_n)
                      .memorySelector()
                          .guard(Condition::isTrue("alert"_n), AbortPolicy::LowerPriority)
                              .action("Step"_n)
                          .action("Hold"_n)
                      .end()
                      .build(reg)
                      .value();
    BehaviorTree obsTree(obsDef);
    Blackboard obb;
    (void)obb.set("alert"_n, Value(false));
    TickContext octx;
    octx.blackboard = &obb;
    report(measure("BehaviorTree.observerAbort (trigger)", "abort", 100, 1000, [&] {
        obsTree.reset();
        (void)obb.set("alert"_n, Value(false));
        obsTree.tick(octx);
        (void)obb.set("alert"_n, Value(true));
        obsTree.tick(octx);
    }));

    // 4) Hot Reload (PreserveCompatibleState)
    auto hdef2 = hb.revision(2).build().value();
    report(measure("StateMachine.hotReload (preserve)", "reload", 100, 1000, [&] {
        (void)hfsm.reload(hdef2, HotReloadPolicy::PreserveCompatibleState, &hctx);
        (void)hfsm.reload(hdef, HotReloadPolicy::PreserveCompatibleState, &hctx);
    }, 2, "reloads/s"));
}

// ---- Agent 규모 ---------------------------------------------------------------------------------------------------
void benchScale(u32 agents, u32 workers, bool light, u32 frames) {
    const std::string name = std::string(light ? "World.update light " : "World.update mixed ") +
                             std::to_string(agents) + " agents, " + std::to_string(workers) + " workers";
    if (!selected("World") && !selected(name)) {
        return;
    }
    const u64 before = rssBytes();
    World world({.seed = 9});
    Scenario sc;
    if (light) {
        // 경량 Agent: 공유 Blackboard · 작은 BT (조건 + 대기) — 1M 규모 확장성 확인용
        registerScenarioActions(world.actions());
        BehaviorTreeBuilder b("Light"_n);
        b.repeat(0).sequence().condition(Condition::isTrue("alarm"_n)).wait(10ms).end();
        auto def = b.build(world.actions()).value();
        for (u32 i = 0; i < agents; ++i) {
            (void)world.createAgent({.localBlackboard = false, .inboxCapacity = 4}, std::make_unique<BehaviorTree>(def));
        }
        (void)world.globalBlackboard().set("alarm"_n, Value(true));
    } else {
        sc = populate(world, agents);
    }
    const u64 after = rssBytes();
    Scheduler sched(world, {.workerThreads = workers, .minAgentsPerJob = 256});
    for (int i = 0; i < 3; ++i) {
        sched.update(10ms); // 예열
    }
    sched.resetStats();
    std::vector<f64> t;
    t.reserve(frames);
    u64 ticks = 0;
    const u64 allocs0 = g_allocs.load();
    for (u32 f = 0; f < frames; ++f) {
        const auto s = sched.update(10ms);
        t.push_back(static_cast<f64>(s.elapsedNs));
        ticks += s.updatedAgents;
    }
    const u64 allocs = g_allocs.load() - allocs0;
    f64 total = 0;
    for (f64 v : t) {
        total += v;
    }
    Result r;
    r.name = name;
    r.unit = "update";
    r.iterations = frames;
    r.meanNs = total / frames;
    r.p50 = pct(t, 0.5);
    r.p95 = pct(t, 0.95);
    r.p99 = pct(t, 0.99);
    r.throughput = total > 0 ? static_cast<f64>(ticks) * 1e9 / total : 0;
    r.throughputUnit = "agent-ticks/s";
    r.memoryMB = after > before ? static_cast<f64>(after - before) / (1024.0 * 1024.0) : 0;
    char note[96];
    std::snprintf(note, sizeof note, "%.0f B/agent, %.2f allocs/tick", agents > 0 ? r.memoryMB * 1024 * 1024 / agents : 0.0,
                  ticks > 0 ? static_cast<f64>(allocs) / static_cast<f64>(ticks) : 0.0);
    r.note = note;
    report(std::move(r));
}

// ---- 결정론 · C ABI -----------------------------------------------------------------------------------------------
void benchDeterminism() {
    if (!selected("Determinism")) {
        return;
    }
    auto run = [] {
        World world({.seed = 5});
        (void)populate(world, 2000);
        Scheduler sched(world, {.deterministic = true});
        for (int i = 0; i < 50; ++i) {
            sched.update(10ms);
        }
        return world.stateHash();
    };
    const auto a = Clock::now();
    const u64 h1 = run();
    const u64 h2 = run();
    const f64 ns = static_cast<f64>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - a).count()) / 2;
    Result r;
    r.name = "Determinism (2000 agents x 50 updates, 2 runs)";
    r.unit = "run";
    r.iterations = 2;
    r.meanNs = r.p50 = r.p95 = r.p99 = ns;
    r.note = h1 == h2 ? "hash match" : "HASH MISMATCH";
    report(std::move(r));
}

#if defined(COGNORYTA_BENCH_CAPI)
void benchCapi() {
    if (!selected("CAPI")) {
        return;
    }
    cognoryta_world* w = nullptr;
    (void)cognoryta_world_create(nullptr, &w);
    cognoryta_blackboard* bb = cognoryta_world_global_blackboard(w);
    const cognoryta_name key = cognoryta_name_from("speed");
    cognoryta_value v{};
    v.type = COGNORYTA_VALUE_FLOAT;
    report(measure("CAPI.blackboard_set", "call", 200, 10000, [&] {
        v.f += 1;
        (void)cognoryta_blackboard_set(bb, key, &v);
    }));
    cognoryta_value out{};
    report(measure("CAPI.blackboard_get", "call", 200, 10000, [&] { (void)cognoryta_blackboard_get(bb, key, &out); }));
    Blackboard direct;
    f64 x = 0;
    report(measure("C++ Blackboard.set (same op, reference)", "call", 200, 10000,
                   [&] { (void)direct.set(Name::fromHash(key), Value(x += 1)); }));
    cognoryta_world_destroy(w);
}
#endif

void writeJson(const std::string& path) {
    std::ofstream f(path);
    f << "{\n  \"sdk\": \"Cognoryta " << COGNORYTA_VERSION_STRING << "\",\n  \"results\": [\n";
    for (usize i = 0; i < g_results.size(); ++i) {
        const Result& r = g_results[i];
        f << "    {\"name\": \"" << r.name << "\", \"unit\": \"" << r.unit << "\", \"iterations\": " << r.iterations
          << ", \"meanNs\": " << r.meanNs << ", \"p50Ns\": " << r.p50 << ", \"p95Ns\": " << r.p95
          << ", \"p99Ns\": " << r.p99 << ", \"throughput\": " << r.throughput << ", \"throughputUnit\": \""
          << r.throughputUnit << "\", \"memoryMB\": " << r.memoryMB << ", \"note\": \"" << r.note << "\"}"
          << (i + 1 < g_results.size() ? "," : "") << "\n";
    }
    f << "  ]\n}\n";
}

} // namespace

int main(int argc, char** argv) {
    std::string json;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--quick") {
            g_quick = true;
        } else if (a == "--filter" && i + 1 < argc) {
            g_filter = argv[++i];
        } else if (a == "--json" && i + 1 < argc) {
            json = argv[++i];
        }
    }
#if defined(NDEBUG)
    const char* config = "Release";
#else
    const char* config = "Debug (numbers are not meaningful)";
#endif
    std::printf("Cognoryta %s benchmark — %s, hardware threads %u\n\n", COGNORYTA_VERSION_STRING, config,
                std::thread::hardware_concurrency());

    benchBlackboard();
    benchCondition();
    benchEvents();
    benchStateMachine();
    benchTreeTick();
    benchV020Features();
    const u32 hw = std::max(2u, std::min(8u, std::thread::hardware_concurrency()));
    if (g_quick) {
        benchScale(100, 0, false, 5);
        benchScale(1000, 2, false, 5);
        benchScale(1000, 0, true, 5);
    } else {
        for (u32 n : {1u, 100u, 500u, 1000u, 5000u, 10000u, 50000u}) {
            benchScale(n, 0, false, n >= 50000 ? 30 : 100);
            if (n >= 1000) {
                benchScale(n, hw, false, n >= 50000 ? 30 : 100);
            }
        }
        benchScale(50000, 0, true, 30);
    }
    benchDeterminism();
#if defined(COGNORYTA_BENCH_CAPI)
    benchCapi();
#endif
    if (!json.empty()) {
        writeJson(json);
        std::printf("\nwrote %s\n", json.c_str());
    }
    return 0;
}
