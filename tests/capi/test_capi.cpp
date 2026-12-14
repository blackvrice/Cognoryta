// C ABI 시험: C 헤더만 쓴다 (C++ 내부 헤더 없음) — 외부 언어가 보는 것과 같은 표면.
#include <doctest/doctest.h>

#include <cognoryta/capi/cognoryta.h>

#include <atomic>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

extern "C" int cognoryta_c_scenario(int* out_released);

namespace {

template <class T>
T desc() {
    T d;
    std::memset(&d, 0, sizeof d);
    d.struct_size = sizeof d;
    return d;
}

struct World {
    cognoryta_world* w = nullptr;
    explicit World(uint64_t seed = 1) {
        auto d = desc<cognoryta_world_desc>();
        d.seed = seed;
        REQUIRE(cognoryta_world_create(&d, &w) == COGNORYTA_OK);
    }
    ~World() { cognoryta_world_destroy(w); }
};

cognoryta_name N(const char* s) {
    return cognoryta_name_from(s);
}

constexpr int64_t kMs = 1'000'000;

} // namespace

TEST_CASE("C ABI: pure C scenario") {
    int released = -1;
    CHECK(cognoryta_c_scenario(&released) == 0);
    CHECK(released == 1);
}

TEST_CASE("C ABI: version, errors and names") {
    CHECK(cognoryta_abi_version() == COGNORYTA_C_ABI_VERSION);
    CHECK(cognoryta_check_abi(COGNORYTA_C_ABI_VERSION));
    CHECK_FALSE(cognoryta_check_abi(COGNORYTA_C_ABI_VERSION + 1));
    CHECK_FALSE(cognoryta_check_abi(COGNORYTA_C_ABI_VERSION + (1u << 16)));
    CHECK(std::string(cognoryta_version_string()) == "0.1.0");
    CHECK(std::string(cognoryta_result_string(COGNORYTA_ERROR_NOT_FOUND)) == "not found");
    CHECK(N("") == 0);
    CHECK(std::string(cognoryta_last_error()).size() > 0);
    CHECK(N(nullptr) == 0);
    const cognoryta_name n = N("Patrol");
    CHECK(n != 0);
    CHECK(std::string(cognoryta_name_string(n)) == "Patrol");
    CHECK(cognoryta_world_create(nullptr, nullptr) == COGNORYTA_ERROR_INVALID_ARGUMENT);
    // NULL 핸들은 안전하다
    cognoryta_world_destroy(nullptr);
    cognoryta_scheduler_destroy(nullptr);
    cognoryta_condition_destroy(nullptr);
    CHECK(cognoryta_world_agent_count(nullptr) == 0);
    CHECK(cognoryta_agent_destroy(nullptr, 1) == COGNORYTA_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("C ABI: struct_size versioning accepts smaller (older) structs") {
    // 옛 구조체: struct_size 가 seed 칸 앞까지 — seed 는 기본값 0 이 된다
    cognoryta_world_desc d = desc<cognoryta_world_desc>();
    d.struct_size = offsetof(cognoryta_world_desc, seed);
    d.seed = 999;
    cognoryta_world* w = nullptr;
    REQUIRE(cognoryta_world_create(&d, &w) == COGNORYTA_OK);
    cognoryta_world_destroy(w);
    d.struct_size = 0;
    CHECK(cognoryta_world_create(&d, &w) == COGNORYTA_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("C ABI: blackboard values round-trip") {
    World W;
    cognoryta_blackboard* bb = cognoryta_world_global_blackboard(W.w);
    REQUIRE(bb != nullptr);
    cognoryta_value v{};
    v.type = COGNORYTA_VALUE_STRING;
    v.s = "hello";
    v.s_length = SIZE_MAX;
    REQUIRE(cognoryta_blackboard_set(bb, N("greeting"), &v) == COGNORYTA_OK);
    v = {};
    v.type = COGNORYTA_VALUE_VECTOR3;
    v.v[0] = 1;
    v.v[1] = 2;
    v.v[2] = 3;
    REQUIRE(cognoryta_blackboard_set(bb, N("pos"), &v) == COGNORYTA_OK);
    cognoryta_value out{};
    REQUIRE(cognoryta_blackboard_get(bb, N("greeting"), &out) == COGNORYTA_OK);
    CHECK(out.type == COGNORYTA_VALUE_STRING);
    CHECK(std::string(out.s, out.s_length) == "hello");
    REQUIRE(cognoryta_blackboard_get(bb, N("pos"), &out) == COGNORYTA_OK);
    CHECK(out.v[2] == 3.0);
    CHECK(cognoryta_blackboard_get(bb, N("missing"), &out) == COGNORYTA_ERROR_NOT_FOUND);
    CHECK(cognoryta_blackboard_has(bb, N("pos")));
    // 타입 고정
    REQUIRE(cognoryta_blackboard_declare(bb, N("hp"), COGNORYTA_VALUE_FLOAT, nullptr) == COGNORYTA_OK);
    v = {};
    v.type = COGNORYTA_VALUE_INT;
    v.i = 3;
    CHECK(cognoryta_blackboard_set(bb, N("hp"), &v) == COGNORYTA_ERROR_VALIDATION_FAILED);
    v.type = static_cast<cognoryta_value_type>(99);
    CHECK(cognoryta_blackboard_set(bb, N("x"), &v) == COGNORYTA_ERROR_INVALID_ARGUMENT);
    CHECK(cognoryta_blackboard_remove(bb, N("pos")) == COGNORYTA_OK);
    CHECK(cognoryta_blackboard_revision(bb) > 0);
}

TEST_CASE("C ABI: conditions compose and evaluate") {
    World W;
    cognoryta_blackboard* bb = cognoryta_world_global_blackboard(W.w);
    cognoryta_value v{};
    v.type = COGNORYTA_VALUE_FLOAT;
    v.f = 20;
    REQUIRE(cognoryta_blackboard_set(bb, N("temp"), &v) == COGNORYTA_OK);
    cognoryta_value lim{};
    lim.type = COGNORYTA_VALUE_FLOAT;
    lim.f = 50;
    cognoryta_condition* cold = cognoryta_condition_compare(N("temp"), COGNORYTA_CMP_LT, &lim);
    cognoryta_condition* range = cognoryta_condition_in_range(N("temp"), 10, 30);
    static int calls = 0;
    cognoryta_condition* custom = cognoryta_condition_custom(
        N("Always"), [](const cognoryta_context*, void*) -> cognoryta_bool { ++calls; return 1; }, nullptr, nullptr);
    cognoryta_condition* both = cognoryta_condition_and(cold, range);
    cognoryta_condition* notBoth = cognoryta_condition_not(both);
    cognoryta_condition* any = cognoryta_condition_or(notBoth, custom);
    REQUIRE(both != nullptr);
    CHECK(cognoryta_condition_evaluate(both, bb, 0));
    CHECK_FALSE(cognoryta_condition_evaluate(notBoth, bb, 0));
    CHECK(cognoryta_condition_evaluate(any, bb, 0));
    CHECK(calls == 1);
    CHECK(cognoryta_condition_and(nullptr, cold) == nullptr);
    CHECK(cognoryta_condition_custom(N("x"), nullptr, nullptr, nullptr) == nullptr);
    for (auto* c : {cold, range, custom, both, notBoth, any}) {
        cognoryta_condition_destroy(c);
    }
}

namespace {
struct Counter {
    std::atomic<int> starts{0};
    std::atomic<int> released{0};
};
} // namespace

TEST_CASE("C ABI: behavior tree with C actions, release on last use") {
    Counter counter;
    {
        World W;
        auto ad = desc<cognoryta_action_desc>();
        ad.id = N("Patrol");
        ad.start = [](cognoryta_context* ctx, void* u) -> cognoryta_action_status {
            static_cast<Counter*>(u)->starts++;
            cognoryta_value one{};
            one.type = COGNORYTA_VALUE_INT;
            one.i = 1;
            // 공유 상태는 지연 변경으로
            cognoryta_context_post_event(ctx, N("Patrolled"), &one, 0, 0);
            return COGNORYTA_ACTION_SUCCEEDED;
        };
        ad.user_data = &counter;
        ad.release = [](void* u) { static_cast<Counter*>(u)->released++; };
        REQUIRE(cognoryta_world_register_action(W.w, &ad, 0) == COGNORYTA_OK);
        CHECK(cognoryta_world_register_action(W.w, &ad, 0) == COGNORYTA_ERROR_ALREADY_EXISTS);
        CHECK(counter.released == 0); // 실패한 등록은 release 를 부르지 않는다

        cognoryta_bt_builder* b = nullptr;
        REQUIRE(cognoryta_bt_builder_create(N("Guard"), &b) == COGNORYTA_OK);
        cognoryta_condition* alert = cognoryta_condition_is_true(N("alert"));
        REQUIRE(cognoryta_bt_builder_open(b, COGNORYTA_BT_REPEAT, 0, 0, 0, 0) == COGNORYTA_OK);
        REQUIRE(cognoryta_bt_builder_open(b, COGNORYTA_BT_SELECTOR, 0, 0, 0, N("Root")) == COGNORYTA_OK);
        REQUIRE(cognoryta_bt_builder_condition(b, alert, 0) == COGNORYTA_OK);
        REQUIRE(cognoryta_bt_builder_open(b, COGNORYTA_BT_SEQUENCE, 0, 0, 0, 0) == COGNORYTA_OK);
        REQUIRE(cognoryta_bt_builder_action(b, N("Patrol"), 0) == COGNORYTA_OK);
        REQUIRE(cognoryta_bt_builder_wait(b, 20 * kMs, 0) == COGNORYTA_OK);
        REQUIRE(cognoryta_bt_builder_end(b) == COGNORYTA_OK);
        REQUIRE(cognoryta_bt_builder_end(b) == COGNORYTA_OK);
        cognoryta_bt_definition* def = nullptr;
        REQUIRE(cognoryta_bt_builder_build(b, W.w, &def) == COGNORYTA_OK);
        cognoryta_condition_destroy(alert); // 정의가 복사본을 가진다
        cognoryta_bt_builder_destroy(b);
        CHECK(cognoryta_bt_definition_node_count(def) == 6);
        size_t need = 0;
        CHECK(cognoryta_bt_definition_json(def, nullptr, 0, &need) == COGNORYTA_ERROR_BUFFER_TOO_SMALL);
        std::string json(need, '\0');
        REQUIRE(cognoryta_bt_definition_json(def, json.data(), json.size(), &need) == COGNORYTA_OK);
        CHECK(json.find("\"Root\"") != std::string::npos);

        std::vector<cognoryta_agent_id> ids(50);
        auto agd = desc<cognoryta_agent_desc>();
        agd.flags = COGNORYTA_AGENT_NO_STAGGER;
        for (auto& id : ids) {
            REQUIRE(cognoryta_agent_create(W.w, &agd, nullptr, def, &id) == COGNORYTA_OK);
        }
        cognoryta_bt_definition_destroy(def);
        auto sd = desc<cognoryta_scheduler_desc>();
        sd.worker_threads = 2;
        sd.min_agents_per_job = 8;
        cognoryta_scheduler* s = nullptr;
        REQUIRE(cognoryta_scheduler_create(W.w, &sd, &s) == COGNORYTA_OK);
        auto st = desc<cognoryta_update_stats>();
        for (int i = 0; i < 10; ++i) {
            REQUIRE(cognoryta_scheduler_update(s, 10 * kMs, &st) == COGNORYTA_OK);
        }
        CHECK(st.updated_agents == 50);
        CHECK(counter.starts >= 50 * 3);
        cognoryta_status ns = COGNORYTA_STATUS_IDLE;
        REQUIRE(cognoryta_agent_bt_node_status(W.w, ids[0], 1, &ns) == COGNORYTA_OK);
        CHECK(ns == COGNORYTA_STATUS_RUNNING);
        CHECK(cognoryta_agent_bt_node_status(W.w, ids[0], 99, &ns) == COGNORYTA_ERROR_OUT_OF_RANGE);
        cognoryta_name fs = 0;
        CHECK(cognoryta_agent_fsm_state(W.w, ids[0], &fs) == COGNORYTA_ERROR_UNSUPPORTED);
        CHECK(cognoryta_scheduler_latency(s, 0.5) > 0);
        cognoryta_scheduler_destroy(s);
        CHECK(counter.released == 0); // Agent 들이 아직 정의를 가진다
    }
    CHECK(counter.released == 1);
}

TEST_CASE("C ABI: agents, groups, handles and lifecycle") {
    World W;
    cognoryta_group_id g = 0;
    REQUIRE(cognoryta_group_create(W.w, N("Squad"), &g) == COGNORYTA_OK);
    CHECK(g != 0);
    auto agd = desc<cognoryta_agent_desc>();
    agd.group = g;
    agd.priority = 3;
    agd.user_data = 77;
    agd.update_interval = 50 * kMs;
    cognoryta_agent_id a = 0;
    REQUIRE(cognoryta_agent_create(W.w, &agd, nullptr, nullptr, &a) == COGNORYTA_OK);
    CHECK(a != 0);
    CHECK(cognoryta_agent_alive(W.w, a));
    auto info = desc<cognoryta_agent_info>();
    REQUIRE(cognoryta_agent_get_info(W.w, a, &info) == COGNORYTA_OK);
    CHECK(info.group == g);
    CHECK(info.priority == 3);
    CHECK(info.user_data == 77);
    CHECK(info.update_interval == 50 * kMs);
    // 옛 (작은) 출력 구조체: 라이브러리는 그 크기까지만 쓴다
    cognoryta_agent_info small{};
    small.struct_size = offsetof(cognoryta_agent_info, type);
    small.type = 12345;
    REQUIRE(cognoryta_agent_get_info(W.w, a, &small) == COGNORYTA_OK);
    CHECK(small.type == 12345);
    CHECK(cognoryta_group_blackboard(W.w, g) != nullptr);
    CHECK(cognoryta_group_destroy(W.w, g) == COGNORYTA_ERROR_VALIDATION_FAILED);
    REQUIRE(cognoryta_agent_destroy(W.w, a) == COGNORYTA_OK);
    CHECK_FALSE(cognoryta_agent_alive(W.w, a));
    CHECK(cognoryta_agent_destroy(W.w, a) == COGNORYTA_ERROR_NOT_FOUND);
    CHECK(cognoryta_agent_get_info(W.w, a, &info) == COGNORYTA_ERROR_NOT_FOUND);
    CHECK(cognoryta_agent_suspend(W.w, 0xDEADBEEFull) == COGNORYTA_ERROR_NOT_FOUND);
    CHECK(cognoryta_agent_create(W.w, &agd, reinterpret_cast<cognoryta_fsm_definition*>(1),
                                 reinterpret_cast<cognoryta_bt_definition*>(1), &a) == COGNORYTA_ERROR_INVALID_ARGUMENT);
    REQUIRE(cognoryta_group_destroy(W.w, g) == COGNORYTA_OK);
}

TEST_CASE("C ABI: FSM validation errors surface through last_error") {
    World W;
    cognoryta_fsm_builder* b = nullptr;
    REQUIRE(cognoryta_fsm_builder_create(N("Broken"), &b) == COGNORYTA_OK);
    auto sd = desc<cognoryta_state_desc>();
    sd.id = N("A");
    sd.activity = N("NotRegistered");
    REQUIRE(cognoryta_fsm_builder_add_state(b, &sd) == COGNORYTA_OK);
    cognoryta_fsm_definition* def = nullptr;
    CHECK(cognoryta_fsm_builder_build(b, W.w, &def) == COGNORYTA_ERROR_VALIDATION_FAILED);
    CHECK(def == nullptr);
    const std::string err = cognoryta_last_error();
    CHECK(err.find("no initial state") != std::string::npos);
    CHECK(err.find("not registered") != std::string::npos);
    cognoryta_fsm_builder_destroy(b);
}

TEST_CASE("C ABI: async action with cancellation") {
    static std::atomic<int> finished{0};
    static std::atomic<int> cancelled{0};
    World W;
    auto ad = desc<cognoryta_async_action_desc>();
    ad.id = N("LongJob");
    ad.work = [](const cognoryta_cancel_token* t, void*) -> cognoryta_bool {
        for (int i = 0; i < 2000; ++i) {
            if (cognoryta_cancel_requested(t)) {
                ++cancelled;
                return 0;
            }
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
        ++finished;
        return 1;
    };
    REQUIRE(cognoryta_world_register_async_action(W.w, &ad) == COGNORYTA_OK);
    cognoryta_bt_builder* b = nullptr;
    REQUIRE(cognoryta_bt_builder_create(0, &b) == COGNORYTA_OK);
    REQUIRE(cognoryta_bt_builder_action(b, N("LongJob"), 0) == COGNORYTA_OK);
    cognoryta_bt_definition* def = nullptr;
    REQUIRE(cognoryta_bt_builder_build(b, W.w, &def) == COGNORYTA_OK);
    cognoryta_bt_builder_destroy(b);
    auto agd = desc<cognoryta_agent_desc>();
    cognoryta_agent_id a = 0;
    REQUIRE(cognoryta_agent_create(W.w, &agd, nullptr, def, &a) == COGNORYTA_OK);
    cognoryta_bt_definition_destroy(def);
    auto sd = desc<cognoryta_scheduler_desc>();
    sd.async_worker_threads = 1;
    cognoryta_scheduler* s = nullptr;
    REQUIRE(cognoryta_scheduler_create(W.w, &sd, &s) == COGNORYTA_OK);
    REQUIRE(cognoryta_scheduler_update(s, kMs, nullptr) == COGNORYTA_OK);
    REQUIRE(cognoryta_agent_cancel(W.w, a) == COGNORYTA_OK);
    cognoryta_scheduler_destroy(s); // 작업이 토큰을 보고 끝날 때까지 기다린다
    CHECK(cancelled.load() == 1);
    CHECK(finished.load() == 0);
    cognoryta_agent_state st{};
    REQUIRE(cognoryta_agent_get_state(W.w, a, &st) == COGNORYTA_OK);
    CHECK(st == COGNORYTA_AGENT_CANCELLED);
}

TEST_CASE("C ABI: events, broadcast, queue cancel and trace export") {
    World W;
    REQUIRE(cognoryta_world_enable_trace(W.w, 256) == COGNORYTA_OK);
    cognoryta_fsm_builder* b = nullptr;
    REQUIRE(cognoryta_fsm_builder_create(N("Switch"), &b) == COGNORYTA_OK);
    auto sd = desc<cognoryta_state_desc>();
    sd.id = N("Off");
    cognoryta_fsm_builder_add_state(b, &sd);
    sd.id = N("On");
    cognoryta_fsm_builder_add_state(b, &sd);
    cognoryta_fsm_builder_set_initial(b, N("Off"));
    auto td = desc<cognoryta_transition_desc>();
    td.trigger = COGNORYTA_TRIGGER_EVENT;
    td.from = N("Off");
    td.to = N("On");
    td.event = N("Toggle");
    cognoryta_fsm_builder_add_transition(b, &td);
    td.from = N("On");
    td.to = N("Off");
    cognoryta_fsm_builder_add_transition(b, &td);
    cognoryta_fsm_definition* def = nullptr;
    REQUIRE(cognoryta_fsm_builder_build(b, W.w, &def) == COGNORYTA_OK);
    cognoryta_fsm_builder_destroy(b);
    auto agd = desc<cognoryta_agent_desc>();
    cognoryta_agent_id a1 = 0, a2 = 0;
    REQUIRE(cognoryta_agent_create(W.w, &agd, def, nullptr, &a1) == COGNORYTA_OK);
    REQUIRE(cognoryta_agent_create(W.w, &agd, def, nullptr, &a2) == COGNORYTA_OK);
    cognoryta_fsm_definition_destroy(def);
    cognoryta_scheduler* s = nullptr;
    REQUIRE(cognoryta_scheduler_create(W.w, nullptr, &s) == COGNORYTA_OK);
    REQUIRE(cognoryta_scheduler_update(s, kMs, nullptr) == COGNORYTA_OK);

    auto ev = desc<cognoryta_event_desc>();
    ev.type = N("Toggle");
    uint64_t delivered = 0;
    REQUIRE(cognoryta_world_broadcast(W.w, &ev, 0, &delivered) == COGNORYTA_OK);
    CHECK(delivered == 2);
    REQUIRE(cognoryta_scheduler_update(s, kMs, nullptr) == COGNORYTA_OK);
    cognoryta_name st = 0;
    REQUIRE(cognoryta_agent_fsm_state(W.w, a1, &st) == COGNORYTA_OK);
    CHECK(st == N("On"));

    ev.target = a2;
    uint64_t seq = 0;
    REQUIRE(cognoryta_world_enqueue_event(W.w, &ev, 5 * kMs, &seq) == COGNORYTA_OK);
    REQUIRE(cognoryta_world_cancel_event(W.w, seq) == COGNORYTA_OK);
    CHECK(cognoryta_world_cancel_event(W.w, seq) == COGNORYTA_ERROR_NOT_FOUND);
    REQUIRE(cognoryta_world_enqueue_event(W.w, &ev, 0, nullptr) == COGNORYTA_OK);
    REQUIRE(cognoryta_scheduler_update(s, kMs, nullptr) == COGNORYTA_OK);
    REQUIRE(cognoryta_agent_fsm_state(W.w, a2, &st) == COGNORYTA_OK);
    CHECK(st == N("Off"));
    REQUIRE(cognoryta_agent_fsm_state(W.w, a1, &st) == COGNORYTA_OK);
    CHECK(st == N("On"));

    ev.type = 0;
    CHECK(cognoryta_world_broadcast(W.w, &ev, 0, nullptr) == COGNORYTA_ERROR_INVALID_ARGUMENT);

    CHECK(cognoryta_world_trace_count(W.w) > 0);
    size_t need = 0;
    CHECK(cognoryta_world_trace_json(W.w, nullptr, 0, &need) == COGNORYTA_ERROR_BUFFER_TOO_SMALL);
    std::string json(need, '\0');
    REQUIRE(cognoryta_world_trace_json(W.w, json.data(), json.size(), &need) == COGNORYTA_OK);
    CHECK(json.find("\"kind\":\"Transition\"") != std::string::npos);
    cognoryta_world_trace_clear(W.w);
    CHECK(cognoryta_world_trace_count(W.w) == 0);
    cognoryta_scheduler_destroy(s);
}

TEST_CASE("C ABI: deterministic state hash is reproducible") {
    auto run = [] {
        World W(5);
        auto ad = desc<cognoryta_action_desc>();
        ad.id = N("Roll");
        ad.start = [](cognoryta_context* ctx, void*) -> cognoryta_action_status {
            cognoryta_value v{};
            v.type = COGNORYTA_VALUE_UINT;
            v.u = cognoryta_context_random(ctx) % 100;
            cognoryta_blackboard_set(cognoryta_context_blackboard(ctx), N("roll"), &v);
            return COGNORYTA_ACTION_SUCCEEDED;
        };
        (void)cognoryta_world_register_action(W.w, &ad, 1);
        cognoryta_bt_builder* b = nullptr;
        (void)cognoryta_bt_builder_create(0, &b);
        (void)cognoryta_bt_builder_open(b, COGNORYTA_BT_REPEAT, 0, 0, 0, 0);
        (void)cognoryta_bt_builder_action(b, N("Roll"), 0);
        cognoryta_bt_definition* def = nullptr;
        REQUIRE(cognoryta_bt_builder_build(b, W.w, &def) == COGNORYTA_OK);
        cognoryta_bt_builder_destroy(b);
        auto agd = desc<cognoryta_agent_desc>();
        for (int i = 0; i < 100; ++i) {
            cognoryta_agent_id id = 0;
            REQUIRE(cognoryta_agent_create(W.w, &agd, nullptr, def, &id) == COGNORYTA_OK);
        }
        cognoryta_bt_definition_destroy(def);
        auto sd = desc<cognoryta_scheduler_desc>();
        sd.deterministic = 1;
        cognoryta_scheduler* s = nullptr;
        REQUIRE(cognoryta_scheduler_create(W.w, &sd, &s) == COGNORYTA_OK);
        for (int i = 0; i < 20; ++i) {
            (void)cognoryta_scheduler_update(s, 10 * kMs, nullptr);
        }
        const uint64_t h = cognoryta_world_state_hash(W.w);
        cognoryta_scheduler_destroy(s);
        return h;
    };
    const uint64_t a = run();
    CHECK(a != 0);
    CHECK(run() == a);
}
