/* 패키지 소비자 (C): C ABI 공유 라이브러리만으로. */
#include <cognoryta/capi/cognoryta.h>

#include <stdio.h>

int main(void) {
    cognoryta_world* w = NULL;
    cognoryta_agent_id a = 0;
    if (!cognoryta_check_abi(COGNORYTA_C_ABI_VERSION) ||
        (cognoryta_capabilities() & COGNORYTA_CAP_HFSM) == 0 ||
        cognoryta_world_create(NULL, &w) != COGNORYTA_OK) {
        return 1;
    }
    if (cognoryta_agent_create(w, NULL, NULL, NULL, &a) != COGNORYTA_OK || !cognoryta_agent_alive(w, a)) {
        return 1;
    }
    printf("Cognoryta %s C consumer: OK (agents %llu)\n", cognoryta_version_string(),
           (unsigned long long)cognoryta_world_agent_count(w));
    cognoryta_world_destroy(w);
    return 0;
}
