/* C ABI 예제 (순수 C): 서버 자동화 — 디스크 사용량을 감시하다가 임계값을 넘으면 정리 작업을 돌린다.
 *
 *   Behavior Tree:  Repeat(∞)
 *                     Selector
 *                       Sequence
 *                         Condition  disk > 90
 *                         Action     Cleanup      (C 콜백)
 *                       Wait 1s
 *
 * 외부 언어 (C# · Rust · Python · Nova) 의 FFI 도 같은 함수들을 부른다. 모의 디스크 사용량을 쓴다.
 */
#include <cognoryta/capi/cognoryta.h>

#include <stdio.h>
#include <string.h>

typedef struct server {
    double disk; /* % */
    int cleanups;
} server;

static cognoryta_action_status COGNORYTA_CALL cleanup(cognoryta_context* ctx, void* user) {
    server* s = (server*)user;
    cognoryta_value v;
    s->disk -= 40.0;
    s->cleanups++;
    memset(&v, 0, sizeof v);
    v.type = COGNORYTA_VALUE_FLOAT;
    v.f = s->disk;
    cognoryta_blackboard_set(cognoryta_context_blackboard(ctx), cognoryta_name_from("disk"), &v);
    return COGNORYTA_ACTION_SUCCEEDED;
}

#define CHECK(expr)                                                                                                    \
    do {                                                                                                               \
        cognoryta_result r_ = (expr);                                                                                  \
        if (r_ != COGNORYTA_OK) {                                                                                      \
            printf("%s failed: %s (%s)\n", #expr, cognoryta_result_string(r_), cognoryta_last_error());               \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (0)

int main(void) {
    server srv = {50.0, 0};
    cognoryta_world* world = NULL;
    cognoryta_scheduler* sched = NULL;
    cognoryta_bt_builder* b = NULL;
    cognoryta_bt_definition* def = NULL;
    cognoryta_condition *diskHigh = NULL;
    cognoryta_action_desc ad;
    cognoryta_agent_desc agd;
    cognoryta_agent_id agent = 0;
    cognoryta_blackboard* bb;
    cognoryta_value v, limit;
    int minute;

    printf("Cognoryta %s (C ABI %u.%u)\n", cognoryta_version_string(), cognoryta_abi_version() >> 16,
           cognoryta_abi_version() & 0xFFFFu);
    if (!cognoryta_check_abi(COGNORYTA_C_ABI_VERSION)) {
        printf("ABI mismatch\n");
        return 1;
    }
    CHECK(cognoryta_world_create(NULL, &world));

    memset(&ad, 0, sizeof ad);
    ad.struct_size = sizeof ad;
    ad.id = cognoryta_name_from("Cleanup");
    ad.start = cleanup;
    ad.user_data = &srv;
    CHECK(cognoryta_world_register_action(world, &ad, 0));

    memset(&limit, 0, sizeof limit);
    limit.type = COGNORYTA_VALUE_FLOAT;
    limit.f = 90.0;
    diskHigh = cognoryta_condition_compare(cognoryta_name_from("disk"), COGNORYTA_CMP_GT, &limit);

    CHECK(cognoryta_bt_builder_create(cognoryta_name_from("DiskWatch"), &b));
    CHECK(cognoryta_bt_builder_open(b, COGNORYTA_BT_REPEAT, 0, 0, 0, 0));
    CHECK(cognoryta_bt_builder_open(b, COGNORYTA_BT_SELECTOR, 0, 0, 0, 0));
    CHECK(cognoryta_bt_builder_open(b, COGNORYTA_BT_SEQUENCE, 0, 0, 0, 0));
    CHECK(cognoryta_bt_builder_condition(b, diskHigh, cognoryta_name_from("DiskHigh")));
    CHECK(cognoryta_bt_builder_action(b, cognoryta_name_from("Cleanup"), 0));
    CHECK(cognoryta_bt_builder_end(b));
    CHECK(cognoryta_bt_builder_wait(b, 1000000000LL, 0));
    CHECK(cognoryta_bt_builder_end(b));
    CHECK(cognoryta_bt_builder_build(b, world, &def));
    cognoryta_bt_builder_destroy(b);
    cognoryta_condition_destroy(diskHigh);

    memset(&agd, 0, sizeof agd);
    agd.struct_size = sizeof agd;
    agd.type = cognoryta_name_from("Watchdog");
    CHECK(cognoryta_agent_create(world, &agd, NULL, def, &agent));
    cognoryta_bt_definition_destroy(def);
    CHECK(cognoryta_scheduler_create(world, NULL, &sched));

    bb = cognoryta_agent_blackboard(world, agent);
    memset(&v, 0, sizeof v);
    v.type = COGNORYTA_VALUE_FLOAT;
    for (minute = 0; minute < 30; ++minute) {
        srv.disk += 3.5; /* 모의: 디스크가 분마다 차오른다 — 센서 값을 Blackboard 에 */
        v.f = srv.disk;
        CHECK(cognoryta_blackboard_set(bb, cognoryta_name_from("disk"), &v));
        CHECK(cognoryta_scheduler_update(sched, 1000000000LL, NULL));
    }
    printf("disk %.1f%%, cleanups %d\n", srv.disk, srv.cleanups);

    cognoryta_scheduler_destroy(sched);
    cognoryta_world_destroy(world);
    if (srv.cleanups < 2 || srv.disk > 95.0) {
        printf("FAILED\n");
        return 1;
    }
    printf("OK\n");
    return 0;
}
