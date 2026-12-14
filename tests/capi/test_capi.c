/* 순수 C 로 컴파일되는지 + C 만으로 전체 흐름이 되는지 (test_capi.cpp 가 부른다). */
#include <cognoryta/capi/cognoryta.h>

#include <string.h>

typedef struct device_state {
    int starts;
    int released;
} device_state;

static cognoryta_action_status COGNORYTA_CALL measure_start(cognoryta_context* ctx, void* user) {
    device_state* d = (device_state*)user;
    cognoryta_blackboard* bb = cognoryta_context_blackboard(ctx);
    cognoryta_value v;
    memset(&v, 0, sizeof v);
    v.type = COGNORYTA_VALUE_FLOAT;
    v.f = 42.5;
    d->starts++;
    cognoryta_blackboard_set(bb, cognoryta_name_from("reading"), &v);
    return COGNORYTA_ACTION_SUCCEEDED;
}

static void COGNORYTA_CALL release_device(void* user) {
    ((device_state*)user)->released++;
}

/* 0 = 성공, 그 밖 = 실패한 단계 번호 */
int cognoryta_c_scenario(int* out_released) {
    static device_state dev;
    cognoryta_world* world = NULL;
    cognoryta_scheduler* sched = NULL;
    cognoryta_fsm_builder* fb = NULL;
    cognoryta_fsm_definition* fsm = NULL;
    cognoryta_world_desc wd;
    cognoryta_action_desc ad;
    cognoryta_state_desc sd;
    cognoryta_transition_desc td;
    cognoryta_agent_desc agd;
    cognoryta_scheduler_desc schd;
    cognoryta_update_stats stats;
    cognoryta_agent_id agent = 0;
    cognoryta_name state = 0;
    cognoryta_value out;
    int i;

    memset(&dev, 0, sizeof dev);
    if (!cognoryta_check_abi(COGNORYTA_C_ABI_VERSION)) return 1;

    memset(&wd, 0, sizeof wd);
    wd.struct_size = sizeof wd;
    wd.seed = 7;
    if (cognoryta_world_create(&wd, &world) != COGNORYTA_OK) return 2;

    memset(&ad, 0, sizeof ad);
    ad.struct_size = sizeof ad;
    ad.id = cognoryta_name_from("Measure");
    ad.start = measure_start;
    ad.user_data = &dev;
    ad.release = release_device;
    if (cognoryta_world_register_action(world, &ad, 0) != COGNORYTA_OK) return 3;

    if (cognoryta_fsm_builder_create(cognoryta_name_from("Device"), &fb) != COGNORYTA_OK) return 4;
    memset(&sd, 0, sizeof sd);
    sd.struct_size = sizeof sd;
    sd.id = cognoryta_name_from("Idle");
    cognoryta_fsm_builder_add_state(fb, &sd);
    sd.id = cognoryta_name_from("Measuring");
    sd.activity = cognoryta_name_from("Measure");
    cognoryta_fsm_builder_add_state(fb, &sd);
    sd.id = cognoryta_name_from("Done");
    sd.activity = 0;
    sd.is_final = 1;
    sd.final_status = COGNORYTA_STATUS_SUCCESS;
    cognoryta_fsm_builder_add_state(fb, &sd);
    cognoryta_fsm_builder_set_initial(fb, cognoryta_name_from("Idle"));

    memset(&td, 0, sizeof td);
    td.struct_size = sizeof td;
    td.trigger = COGNORYTA_TRIGGER_EVENT;
    td.from = cognoryta_name_from("Idle");
    td.to = cognoryta_name_from("Measuring");
    td.event = cognoryta_name_from("Start");
    cognoryta_fsm_builder_add_transition(fb, &td);
    td.trigger = COGNORYTA_TRIGGER_ACTIVITY_SUCCEEDED;
    td.from = cognoryta_name_from("Measuring");
    td.to = cognoryta_name_from("Done");
    td.event = 0;
    cognoryta_fsm_builder_add_transition(fb, &td);
    if (cognoryta_fsm_builder_build(fb, world, &fsm) != COGNORYTA_OK) return 5;
    cognoryta_fsm_builder_destroy(fb);

    memset(&agd, 0, sizeof agd);
    agd.struct_size = sizeof agd;
    agd.type = cognoryta_name_from("Instrument");
    if (cognoryta_agent_create(world, &agd, fsm, NULL, &agent) != COGNORYTA_OK || agent == 0) return 6;
    cognoryta_fsm_definition_destroy(fsm); /* Agent 가 참조를 가진다 */

    memset(&schd, 0, sizeof schd);
    schd.struct_size = sizeof schd;
    schd.deterministic = 1;
    if (cognoryta_scheduler_create(world, &schd, &sched) != COGNORYTA_OK) return 7;

    memset(&stats, 0, sizeof stats);
    stats.struct_size = sizeof stats;
    cognoryta_scheduler_update(sched, 10000000, &stats);
    if (stats.updated_agents != 1) return 8;
    cognoryta_agent_fsm_state(world, agent, &state);
    if (state != cognoryta_name_from("Idle")) return 9;

    {
        cognoryta_event_desc ev;
        memset(&ev, 0, sizeof ev);
        ev.struct_size = sizeof ev;
        ev.type = cognoryta_name_from("Start");
        if (cognoryta_agent_send_event(world, agent, &ev) != COGNORYTA_OK) return 10;
    }
    for (i = 0; i < 3; ++i) {
        cognoryta_scheduler_update(sched, 10000000, &stats);
    }
    cognoryta_agent_fsm_state(world, agent, &state);
    if (state != cognoryta_name_from("Done")) return 11;
    if (dev.starts != 1) return 12;
    if (cognoryta_blackboard_get(cognoryta_agent_blackboard(world, agent), cognoryta_name_from("reading"), &out) !=
            COGNORYTA_OK ||
        out.type != COGNORYTA_VALUE_FLOAT || out.f != 42.5)
        return 13;
    {
        cognoryta_agent_state st;
        if (cognoryta_agent_get_state(world, agent, &st) != COGNORYTA_OK || st != COGNORYTA_AGENT_COMPLETED) return 14;
    }

    cognoryta_world_destroy(world); /* scheduler 가 world 를 아직 가진다 */
    cognoryta_scheduler_destroy(sched);
    *out_released = dev.released; /* 모든 정의가 사라졌으니 release 가 한 번 */
    return 0;
}
