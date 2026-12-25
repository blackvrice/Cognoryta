/*
 * Cognoryta C ABI (CAPI 모듈) — C · C# · Rust · Python · Lua · Nova 같은 외부 언어용 안정 인터페이스.
 *
 * 규칙 (ABI_POLICY.md):
 *   - 불투명 핸들. 만든 함수와 짝인 *_destroy 로만 해제한다. NULL 을 destroy 하면 아무 일도 없다.
 *   - Agent · 그룹 · 이름은 uint64_t 값. Agent/그룹 ID 0 은 "없음" (유효한 ID 는 0 이 아니다).
 *   - 함수는 cognoryta_result 를 돌려준다 (값을 얻는 간단한 조회 함수 제외 — 주석에 적는다).
 *     실패하면 출력 인수는 바뀌지 않는다. 자세한 메시지는 cognoryta_last_error() (호출 스레드마다 따로).
 *   - C++ 예외는 경계를 넘지 않는다. 사용자 콜백도 C 로 예외를 던지면 안 된다 (C 에는 예외가 없다).
 *   - 입력 구조체는 첫 칸이 struct_size (sizeof). 라이브러리는 아는 크기까지만 읽고, 모르는 뒷부분은 기본값.
 *     더 작은 (옛) 구조체도 받는다. 0 이면 COGNORYTA_ERROR_INVALID_ARGUMENT.
 *   - 문자열: UTF-8, NUL 로 끝난다. 라이브러리가 돌려주는 const char* 는 그 스레드의 다음 cognoryta_* 호출 전까지 유효하다
 *     (cognoryta_version_string · cognoryta_result_string 은 영구).
 *   - 버퍼 출력: (buffer, capacity, *written) — buffer 가 NULL 이거나 작으면 필요한 크기 (NUL 포함) 를 written 에 쓰고
 *     COGNORYTA_ERROR_BUFFER_TOO_SMALL.
 *   - 시간: int64_t 나노초 (시뮬레이션 시각 · 간격).
 *   - 콜백 수명: user_data 와 함께 release 를 주면, 라이브러리가 그 콜백을 더 쓰지 않게 될 때 (정의를 쓰는 모든 것이
 *     해제될 때) 한 번 부른다. release 가 NULL 이면 user_data 는 호출자가 관리한다 — 콜백을 쓰는 world · 정의보다
 *     오래 살아야 한다.
 *   - 스레드: world · scheduler 는 한 스레드에서 쓴다. 병렬 갱신 (worker_threads > 0) 중 action 콜백은 작업 스레드에서
 *     불릴 수 있다 — COGNORYTA_ACTION_CALLER_THREAD 를 주면 갱신을 부른 스레드에서만 불린다.
 *     cognoryta_context* 는 콜백 안에서만 유효하다 (콜백 밖으로 저장하지 않는다).
 *   - 수명: scheduler 는 world 의 참조를 가진다 — world 를 먼저 destroy 해도 scheduler 가 해제될 때 함께 해제된다.
 *     definition (FSM · BT) 은 그것을 쓰는 Agent 가 참조를 가진다 — definition 핸들을 먼저 해제해도 된다.
 *   - ABI 버전: COGNORYTA_C_ABI_VERSION (헤더) 과 cognoryta_abi_version() (라이브러리) 의 MAJOR 가 같아야 한다.
 *     0.x 동안은 MINOR 도 같아야 한다 (cognoryta_check_abi).
 */
#ifndef COGNORYTA_CAPI_COGNORYTA_H
#define COGNORYTA_CAPI_COGNORYTA_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#  if defined(COGNORYTA_C_BUILD_SHARED)
#    define COGNORYTA_C_API __declspec(dllexport)
#  elif defined(COGNORYTA_C_SHARED)
#    define COGNORYTA_C_API __declspec(dllimport)
#  else
#    define COGNORYTA_C_API
#  endif
#  define COGNORYTA_CALL __cdecl
#elif defined(__GNUC__) || defined(__clang__)
#  define COGNORYTA_C_API __attribute__((visibility("default")))
#  define COGNORYTA_CALL
#else
#  define COGNORYTA_C_API
#  define COGNORYTA_CALL
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* (MAJOR << 16) | MINOR — C 인터페이스 자체의 버전 (SDK 버전과 따로) */
#define COGNORYTA_C_ABI_VERSION_MAJOR 0
#define COGNORYTA_C_ABI_VERSION_MINOR 2
#define COGNORYTA_C_ABI_VERSION ((COGNORYTA_C_ABI_VERSION_MAJOR << 16) | COGNORYTA_C_ABI_VERSION_MINOR)

/* Capability 비트마스크 (cognoryta_capabilities) */
enum {
    COGNORYTA_CAP_HFSM = 1u << 0,
    COGNORYTA_CAP_STATECHART = 1u << 1,
    COGNORYTA_CAP_STACK_FSM = 1u << 2,
    COGNORYTA_CAP_ADVANCED_BT = 1u << 3,
    COGNORYTA_CAP_OBSERVER_ABORT = 1u << 4,
    COGNORYTA_CAP_SUBTREE = 1u << 5,
    COGNORYTA_CAP_HYBRID = 1u << 6,
    COGNORYTA_CAP_SERIALIZATION = 1u << 7,
    COGNORYTA_CAP_HOT_RELOAD = 1u << 8,
    COGNORYTA_CAP_MULTITHREADING = 1u << 9
};

typedef enum cognoryta_result {
    COGNORYTA_OK = 0,
    COGNORYTA_ERROR_INVALID_ARGUMENT = 1,
    COGNORYTA_ERROR_NOT_FOUND = 2,
    COGNORYTA_ERROR_ALREADY_EXISTS = 3,
    COGNORYTA_ERROR_VALIDATION_FAILED = 4,
    COGNORYTA_ERROR_UNSUPPORTED = 5,
    COGNORYTA_ERROR_OUT_OF_RANGE = 6,
    COGNORYTA_ERROR_PERMISSION_DENIED = 7,
    COGNORYTA_ERROR_RATE_LIMITED = 8,
    COGNORYTA_ERROR_TIMEOUT = 9,
    COGNORYTA_ERROR_CANCELLED = 10,
    COGNORYTA_ERROR_BUFFER_TOO_SMALL = 11,
    COGNORYTA_ERROR_TYPE_MISMATCH = 12, /* 예약 (0.1 에서는 쓰지 않는다 — 타입 오류는 VALIDATION_FAILED) */
    COGNORYTA_ERROR_VERSION_MISMATCH = 13,
    COGNORYTA_ERROR_OUT_OF_MEMORY = 14,
    COGNORYTA_ERROR_INTERNAL = 15,
    COGNORYTA_RESULT_FORCE_32 = 0x7FFFFFFF
} cognoryta_result;

typedef int32_t cognoryta_bool;
typedef uint64_t cognoryta_name;     /* 이름 해시 (cognoryta_name_from). 0 = 없음 */
typedef uint64_t cognoryta_agent_id; /* 0 = 없음 */
typedef uint64_t cognoryta_group_id; /* 0 = 없음 */

typedef struct cognoryta_world cognoryta_world;
typedef struct cognoryta_scheduler cognoryta_scheduler;
typedef struct cognoryta_blackboard cognoryta_blackboard; /* 빌린 포인터: world · Agent 가 소유 */
typedef struct cognoryta_context cognoryta_context;       /* 빌린 포인터: 콜백 안에서만 유효 */
typedef struct cognoryta_condition cognoryta_condition;
typedef struct cognoryta_fsm_builder cognoryta_fsm_builder;
typedef struct cognoryta_fsm_definition cognoryta_fsm_definition;
typedef struct cognoryta_bt_builder cognoryta_bt_builder;
typedef struct cognoryta_bt_definition cognoryta_bt_definition;
typedef struct cognoryta_cancel_token cognoryta_cancel_token;

/* 행동 · 트리 노드 · Behavior 결과 */
typedef enum cognoryta_status {
    COGNORYTA_STATUS_IDLE = 0,
    COGNORYTA_STATUS_RUNNING = 1,
    COGNORYTA_STATUS_SUCCESS = 2,
    COGNORYTA_STATUS_FAILURE = 3,
    COGNORYTA_STATUS_SUSPENDED = 4,
    COGNORYTA_STATUS_ABORTED = 5,
    COGNORYTA_STATUS_FORCE_32 = 0x7FFFFFFF
} cognoryta_status;

/* Action 콜백이 돌려주는 값 (Ready · Suspended · TimedOut 은 라이브러리가 정한다) */
typedef enum cognoryta_action_status {
    COGNORYTA_ACTION_RUNNING = 1,
    COGNORYTA_ACTION_SUCCEEDED = 3,
    COGNORYTA_ACTION_FAILED = 4,
    COGNORYTA_ACTION_STATUS_FORCE_32 = 0x7FFFFFFF
} cognoryta_action_status;

typedef enum cognoryta_agent_state {
    COGNORYTA_AGENT_CREATED = 0,
    COGNORYTA_AGENT_IDLE,
    COGNORYTA_AGENT_OBSERVING,
    COGNORYTA_AGENT_EVALUATING,
    COGNORYTA_AGENT_REASONING,
    COGNORYTA_AGENT_PLANNING,
    COGNORYTA_AGENT_EXECUTING,
    COGNORYTA_AGENT_WAITING,
    COGNORYTA_AGENT_SUSPENDED,
    COGNORYTA_AGENT_COMPLETED,
    COGNORYTA_AGENT_FAILED,
    COGNORYTA_AGENT_CANCELLED,
    COGNORYTA_AGENT_TERMINATED,
    COGNORYTA_AGENT_STATE_FORCE_32 = 0x7FFFFFFF
} cognoryta_agent_state;

/* ---- 값 --------------------------------------------------------------------------------------------------------
 * C ABI 0.1 은 스칼라 · 문자열 · 벡터 · 이름 · 핸들 · 시각 · 기간을 다룬다 (Array · Map · Enum · User 값은 C++ 전용 — 0.2 검토).
 */
typedef enum cognoryta_value_type {
    COGNORYTA_VALUE_NONE = 0,
    COGNORYTA_VALUE_BOOL = 1,
    COGNORYTA_VALUE_INT = 2,
    COGNORYTA_VALUE_UINT = 3,
    COGNORYTA_VALUE_FLOAT = 4,
    COGNORYTA_VALUE_STRING = 5,
    COGNORYTA_VALUE_VECTOR3 = 6,
    COGNORYTA_VALUE_TIMESTAMP = 8,  /* 나노초 */
    COGNORYTA_VALUE_DURATION = 9,   /* 나노초 */
    COGNORYTA_VALUE_IDENTIFIER = 10, /* cognoryta_name */
    COGNORYTA_VALUE_HANDLE = 11,     /* 외부 객체 참조 (uint64) */
    COGNORYTA_VALUE_TYPE_FORCE_32 = 0x7FFFFFFF
} cognoryta_value_type;

typedef struct cognoryta_value {
    cognoryta_value_type type;
    cognoryta_bool b;
    int64_t i;          /* INT · TIMESTAMP · DURATION */
    uint64_t u;         /* UINT · IDENTIFIER · HANDLE */
    double f;           /* FLOAT */
    double v[3];        /* VECTOR3 */
    const char* s;      /* STRING (UTF-8). 입력: s_length 바이트 (s_length = SIZE_MAX 이면 NUL 까지). 출력: 수명은 파일 머리 참고 */
    size_t s_length;
} cognoryta_value;

/* ---- 버전 · 오류 · 이름 -------------------------------------------------------------------------------------- */
COGNORYTA_C_API uint32_t COGNORYTA_CALL cognoryta_abi_version(void);
COGNORYTA_C_API uint64_t COGNORYTA_CALL cognoryta_capabilities(void); /* COGNORYTA_CAP_* 비트마스크 (v0.2) */
COGNORYTA_C_API const char* COGNORYTA_CALL cognoryta_version_string(void); /* SDK 버전 "0.2.0" */
COGNORYTA_C_API cognoryta_bool COGNORYTA_CALL cognoryta_check_abi(uint32_t header_abi_version);
COGNORYTA_C_API const char* COGNORYTA_CALL cognoryta_result_string(cognoryta_result result);
/* 이 스레드의 마지막 오류 메시지 (없으면 "") */
COGNORYTA_C_API const char* COGNORYTA_CALL cognoryta_last_error(void);
/* 이름 해시 + 역조회 등록 (추적 · JSON 에 이름이 보인다). 빈 문자열 · 해시 충돌은 0 과 last_error */
COGNORYTA_C_API cognoryta_name COGNORYTA_CALL cognoryta_name_from(const char* text);
/* 이름 문자열 (등록되지 않았으면 "#16진수"). 반환 문자열 수명: 파일 머리 참고 */
COGNORYTA_C_API const char* COGNORYTA_CALL cognoryta_name_string(cognoryta_name name);

/* ---- World ----------------------------------------------------------------------------------------------------- */
typedef struct cognoryta_world_desc {
    uint32_t struct_size;
    uint32_t trace_capacity;   /* 0 = 추적 끔 */
    uint64_t seed;
    uint32_t max_event_queue;  /* 0 = 기본 (65536) */
    uint32_t max_publish_depth; /* 0 = 기본 (8) */
} cognoryta_world_desc;

COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_world_create(const cognoryta_world_desc* desc,
                                                                       cognoryta_world** out_world);
COGNORYTA_C_API void COGNORYTA_CALL cognoryta_world_destroy(cognoryta_world* world);
COGNORYTA_C_API int64_t COGNORYTA_CALL cognoryta_world_now(const cognoryta_world* world);      /* NULL → 0 */
COGNORYTA_C_API uint64_t COGNORYTA_CALL cognoryta_world_frame(const cognoryta_world* world);   /* NULL → 0 */
COGNORYTA_C_API uint64_t COGNORYTA_CALL cognoryta_world_agent_count(const cognoryta_world* world);
COGNORYTA_C_API uint64_t COGNORYTA_CALL cognoryta_world_state_hash(const cognoryta_world* world);
COGNORYTA_C_API cognoryta_blackboard* COGNORYTA_CALL cognoryta_world_global_blackboard(cognoryta_world* world);

/* ---- Action 등록 ----------------------------------------------------------------------------------------------- */
typedef cognoryta_action_status(COGNORYTA_CALL* cognoryta_action_fn)(cognoryta_context* ctx, void* user_data);
typedef void(COGNORYTA_CALL* cognoryta_action_event_fn)(cognoryta_context* ctx, void* user_data);
typedef void(COGNORYTA_CALL* cognoryta_release_fn)(void* user_data);

enum {
    COGNORYTA_ACTION_UNINTERRUPTIBLE = 1u << 0, /* FSM 전이 · Reactive BT 가 끝날 때까지 기다린다 */
    COGNORYTA_ACTION_CALLER_THREAD = 1u << 1,   /* 갱신을 부른 스레드에서만 실행 (UI · 장비 스레드) */
    COGNORYTA_ACTION_COMPENSATE = 1u << 2       /* 최종 실패 시 compensate 콜백 */
};

typedef struct cognoryta_action_desc {
    uint32_t struct_size;
    uint32_t flags;           /* COGNORYTA_ACTION_* */
    cognoryta_name id;
    cognoryta_action_fn start;   /* 필수. RUNNING 이면 다음 tick 부터 update */
    cognoryta_action_fn update;  /* NULL = start 를 다시 부른다 */
    cognoryta_action_event_fn cancel;     /* 선택: 실행 중 취소 */
    cognoryta_action_event_fn cleanup;    /* 선택: 끝날 때 (성공 · 실패 · 취소) 항상 */
    cognoryta_action_event_fn compensate; /* 선택: COGNORYTA_ACTION_COMPENSATE */
    void* user_data;
    cognoryta_release_fn release; /* 선택 */
    int64_t timeout;      /* 나노초, 0 = 없음 */
    uint32_t max_retries;
    uint32_t reserved0;
    int64_t retry_delay;  /* 나노초 */
    const cognoryta_condition* precondition; /* 선택 (복사된다) */
} cognoryta_action_desc;

/* 같은 id 가 있으면 COGNORYTA_ERROR_ALREADY_EXISTS (replace=1 이면 바꾼다 — 이미 만든 definition 은 옛 것을 계속 쓴다).
 * 실패하면 release 를 부르지 않는다 (user_data 는 호출자 것). */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_world_register_action(cognoryta_world* world,
                                                                                const cognoryta_action_desc* desc,
                                                                                cognoryta_bool replace);

/* 비동기 Action: work 를 scheduler 의 비동기 작업 스레드에서 실행하고 (async_worker_threads = 0 이면 그 자리에서),
 * 끝날 때까지 RUNNING. work 는 cognoryta_cancel_requested 를 확인해 취소에 응해야 한다. */
typedef cognoryta_bool(COGNORYTA_CALL* cognoryta_async_work_fn)(const cognoryta_cancel_token* token, void* user_data);
COGNORYTA_C_API cognoryta_bool COGNORYTA_CALL cognoryta_cancel_requested(const cognoryta_cancel_token* token);

typedef struct cognoryta_async_action_desc {
    uint32_t struct_size;
    uint32_t flags;
    cognoryta_name id;
    cognoryta_async_work_fn work; /* 필수. 작업 스레드에서 불린다 */
    void* user_data;
    cognoryta_release_fn release;
    int64_t timeout;
} cognoryta_async_action_desc;
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_world_register_async_action(
    cognoryta_world* world, const cognoryta_async_action_desc* desc);

/* ---- 콜백 컨텍스트 (콜백 안에서만) ---------------------------------------------------------------------------- */
COGNORYTA_C_API cognoryta_agent_id COGNORYTA_CALL cognoryta_context_agent(const cognoryta_context* ctx);
COGNORYTA_C_API int64_t COGNORYTA_CALL cognoryta_context_now(const cognoryta_context* ctx);
COGNORYTA_C_API int64_t COGNORYTA_CALL cognoryta_context_dt(const cognoryta_context* ctx);
COGNORYTA_C_API uint64_t COGNORYTA_CALL cognoryta_context_frame(const cognoryta_context* ctx);
/* Agent 의 Blackboard (로컬, 부모 계층 포함). 콜백 안에서만 */
COGNORYTA_C_API cognoryta_blackboard* COGNORYTA_CALL cognoryta_context_blackboard(cognoryta_context* ctx);
/* 이번 tick 의 수신함에 이 이벤트가 있으면 1 (payload 는 out_payload 로, NULL 가능) */
COGNORYTA_C_API cognoryta_bool COGNORYTA_CALL cognoryta_context_has_event(const cognoryta_context* ctx,
                                                                          cognoryta_name type,
                                                                          cognoryta_value* out_payload);
/* Agent 의 결정론 난수 (없으면 0) */
COGNORYTA_C_API uint64_t COGNORYTA_CALL cognoryta_context_random(cognoryta_context* ctx);
/* 갱신이 끝난 뒤 적용되는 지연 변경 — 공유 Blackboard (전역 · 그룹) 는 이것으로 쓴다 */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_context_post_event(cognoryta_context* ctx, cognoryta_name type,
                                                                             const cognoryta_value* payload,
                                                                             cognoryta_agent_id target, int64_t delay);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_context_defer_set(cognoryta_context* ctx,
                                                                            cognoryta_blackboard* blackboard,
                                                                            cognoryta_name key,
                                                                            const cognoryta_value* value);

/* ---- Blackboard ------------------------------------------------------------------------------------------------ */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_blackboard_set(cognoryta_blackboard* bb, cognoryta_name key,
                                                                         const cognoryta_value* value);
/* 없으면 COGNORYTA_ERROR_NOT_FOUND. Array · Map 등 C 로 나타낼 수 없는 값은 COGNORYTA_ERROR_UNSUPPORTED */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_blackboard_get(const cognoryta_blackboard* bb,
                                                                         cognoryta_name key, cognoryta_value* out_value);
COGNORYTA_C_API cognoryta_bool COGNORYTA_CALL cognoryta_blackboard_has(const cognoryta_blackboard* bb, cognoryta_name key);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_blackboard_remove(cognoryta_blackboard* bb, cognoryta_name key);
/* 타입 고정 (+ 기본값, NULL 가능) */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_blackboard_declare(cognoryta_blackboard* bb, cognoryta_name key,
                                                                             cognoryta_value_type type,
                                                                             const cognoryta_value* default_value);
COGNORYTA_C_API uint64_t COGNORYTA_CALL cognoryta_blackboard_revision(const cognoryta_blackboard* bb);
/* 스키마 기본값으로 초기 상태 복원 (v0.2) */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_blackboard_reset_defaults(cognoryta_blackboard* bb);
COGNORYTA_C_API cognoryta_bool COGNORYTA_CALL cognoryta_blackboard_is_dirty(const cognoryta_blackboard* bb,
                                                                            cognoryta_name key);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_blackboard_clear_dirty(cognoryta_blackboard* bb);

/* ---- Condition (불변 식; 합성은 새 핸들을 만든다 — 인수 핸들은 그대로) -------------------------------------------- */
typedef enum cognoryta_compare_op {
    COGNORYTA_CMP_EQ = 0,
    COGNORYTA_CMP_NE,
    COGNORYTA_CMP_LT,
    COGNORYTA_CMP_LE,
    COGNORYTA_CMP_GT,
    COGNORYTA_CMP_GE,
    COGNORYTA_CMP_FORCE_32 = 0x7FFFFFFF
} cognoryta_compare_op;
typedef cognoryta_bool(COGNORYTA_CALL* cognoryta_condition_fn)(const cognoryta_context* ctx, void* user_data);

COGNORYTA_C_API cognoryta_condition* COGNORYTA_CALL cognoryta_condition_constant(cognoryta_bool value);
COGNORYTA_C_API cognoryta_condition* COGNORYTA_CALL cognoryta_condition_is_true(cognoryta_name key);
COGNORYTA_C_API cognoryta_condition* COGNORYTA_CALL cognoryta_condition_exists(cognoryta_name key);
COGNORYTA_C_API cognoryta_condition* COGNORYTA_CALL cognoryta_condition_compare(cognoryta_name key, cognoryta_compare_op op,
                                                                               const cognoryta_value* value);
COGNORYTA_C_API cognoryta_condition* COGNORYTA_CALL cognoryta_condition_in_range(cognoryta_name key, double lo, double hi);
COGNORYTA_C_API cognoryta_condition* COGNORYTA_CALL cognoryta_condition_event(cognoryta_name event_type);
COGNORYTA_C_API cognoryta_condition* COGNORYTA_CALL cognoryta_condition_custom(cognoryta_name name, cognoryta_condition_fn fn,
                                                                              void* user_data, cognoryta_release_fn release);
COGNORYTA_C_API cognoryta_condition* COGNORYTA_CALL cognoryta_condition_and(const cognoryta_condition* a,
                                                                           const cognoryta_condition* b);
COGNORYTA_C_API cognoryta_condition* COGNORYTA_CALL cognoryta_condition_or(const cognoryta_condition* a,
                                                                          const cognoryta_condition* b);
COGNORYTA_C_API cognoryta_condition* COGNORYTA_CALL cognoryta_condition_xor(const cognoryta_condition* a,
                                                                           const cognoryta_condition* b);
COGNORYTA_C_API cognoryta_condition* COGNORYTA_CALL cognoryta_condition_not(const cognoryta_condition* a);
/* 위 생성 함수는 실패 (NULL 인수 · 메모리) 하면 NULL 과 last_error */
COGNORYTA_C_API void COGNORYTA_CALL cognoryta_condition_destroy(cognoryta_condition* condition);
/* Blackboard 하나에 대해 평가 (시각 now, 수신함 없음) — 시험 · 도구용 */
COGNORYTA_C_API cognoryta_bool COGNORYTA_CALL cognoryta_condition_evaluate(const cognoryta_condition* condition,
                                                                           cognoryta_blackboard* bb, int64_t now);

/* ---- State Machine -------------------------------------------------------------------------------------------- */
typedef void(COGNORYTA_CALL* cognoryta_state_fn)(cognoryta_context* ctx, void* user_data);

typedef enum cognoryta_state_kind {
    COGNORYTA_STATE_SIMPLE = 0,
    COGNORYTA_STATE_COMPOSITE = 1,
    COGNORYTA_STATE_PARALLEL = 2,
    COGNORYTA_STATE_REGION = 3,
    COGNORYTA_STATE_SHALLOW_HISTORY = 4,
    COGNORYTA_STATE_DEEP_HISTORY = 5,
    COGNORYTA_STATE_CHOICE = 6,
    COGNORYTA_STATE_JUNCTION = 7,
    COGNORYTA_STATE_FORK = 8,
    COGNORYTA_STATE_JOIN = 9,
    COGNORYTA_STATE_FINAL = 10,
    COGNORYTA_STATE_KIND_FORCE_32 = 0x7FFFFFFF
} cognoryta_state_kind;

typedef enum cognoryta_transition_kind {
    COGNORYTA_TRANSITION_EXTERNAL = 0,
    COGNORYTA_TRANSITION_INTERNAL = 1,
    COGNORYTA_TRANSITION_LOCAL = 2,
    COGNORYTA_TRANSITION_KIND_FORCE_32 = 0x7FFFFFFF
} cognoryta_transition_kind;

typedef enum cognoryta_hot_reload_policy {
    COGNORYTA_RELOAD_RESTART = 0,
    COGNORYTA_RELOAD_PRESERVE_COMPATIBLE = 1,
    COGNORYTA_RELOAD_FINISH_CURRENT_ACTION = 2,
    COGNORYTA_RELOAD_CANCEL_AND_RESTART = 3,
    COGNORYTA_RELOAD_POLICY_FORCE_32 = 0x7FFFFFFF
} cognoryta_hot_reload_policy;

typedef enum cognoryta_abort_policy {
    COGNORYTA_ABORT_NONE = 0,
    COGNORYTA_ABORT_SELF = 1,
    COGNORYTA_ABORT_LOWER_PRIORITY = 2,
    COGNORYTA_ABORT_BOTH = 3,
    COGNORYTA_ABORT_POLICY_FORCE_32 = 0x7FFFFFFF
} cognoryta_abort_policy;

typedef struct cognoryta_state_desc {
    uint32_t struct_size;
    cognoryta_bool is_final;
    cognoryta_name id;
    cognoryta_name activity;      /* 등록된 Action id (0 = 없음) */
    cognoryta_state_fn on_enter;  /* 선택 */
    cognoryta_state_fn on_exit;   /* 선택 */
    cognoryta_state_fn on_update; /* 선택 */
    void* user_data;              /* 세 콜백 공용. 수명: definition 보다 오래 (release 없음) */
    cognoryta_status final_status; /* is_final 일 때 (기본 SUCCESS) */
    /* --- v0.2 확장 (끝에만 추가 — struct_size 호환) --- */
    cognoryta_state_kind kind;
    cognoryta_name parent;          /* 0 = 루트 레벨 */
    cognoryta_name initial_child;   /* Composite · Region */
    cognoryta_name history_default; /* History */
} cognoryta_state_desc;

typedef enum cognoryta_transition_trigger {
    COGNORYTA_TRIGGER_CONDITION = 0,
    COGNORYTA_TRIGGER_EVENT,
    COGNORYTA_TRIGGER_TIMEOUT,
    COGNORYTA_TRIGGER_ACTIVITY_SUCCEEDED,
    COGNORYTA_TRIGGER_ACTIVITY_FAILED,
    COGNORYTA_TRIGGER_ACTIVITY_FINISHED,
    COGNORYTA_TRIGGER_COMPLETION, /* v0.2 */
    COGNORYTA_TRIGGER_FORCE_32 = 0x7FFFFFFF
} cognoryta_transition_trigger;

typedef struct cognoryta_transition_desc {
    uint32_t struct_size;
    cognoryta_transition_trigger trigger;
    cognoryta_name from;   /* 0 = 어느 상태에서나 */
    cognoryta_name to;
    cognoryta_name event;  /* TRIGGER_EVENT */
    const cognoryta_condition* guard; /* 선택 (복사된다) */
    int64_t timeout;       /* TRIGGER_TIMEOUT, 나노초 */
    int32_t priority;
    cognoryta_bool internal; /* 1 = 상태를 떠나지 않는 내부 전이 (to 무시) */
    /* --- v0.2 확장 --- */
    cognoryta_transition_kind kind; /* 0(EXTERNAL) 이고 internal=1 이면 INTERNAL 로 해석 */
} cognoryta_transition_desc;

COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_fsm_builder_create(cognoryta_name name,
                                                                             cognoryta_fsm_builder** out_builder);
COGNORYTA_C_API void COGNORYTA_CALL cognoryta_fsm_builder_destroy(cognoryta_fsm_builder* builder);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_fsm_builder_add_state(cognoryta_fsm_builder* builder,
                                                                                const cognoryta_state_desc* desc);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_fsm_builder_add_transition(
    cognoryta_fsm_builder* builder, const cognoryta_transition_desc* desc);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_fsm_builder_set_initial(cognoryta_fsm_builder* builder,
                                                                                  cognoryta_name state);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_fsm_builder_set_max_transitions(cognoryta_fsm_builder* builder,
                                                                                          uint32_t per_tick);
/* 검증 실패면 COGNORYTA_ERROR_VALIDATION_FAILED (last_error 에 모든 오류). world 의 Action 을 미리 찾는다 */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_fsm_builder_build(const cognoryta_fsm_builder* builder,
                                                                            cognoryta_world* world,
                                                                            cognoryta_fsm_definition** out_definition);
COGNORYTA_C_API void COGNORYTA_CALL cognoryta_fsm_definition_destroy(cognoryta_fsm_definition* definition);

/* ---- Behavior Tree --------------------------------------------------------------------------------------------- */
typedef enum cognoryta_bt_node {
    COGNORYTA_BT_SEQUENCE = 0,
    COGNORYTA_BT_SELECTOR,
    COGNORYTA_BT_REACTIVE_SEQUENCE,
    COGNORYTA_BT_REACTIVE_SELECTOR,
    COGNORYTA_BT_PARALLEL,   /* param = successThreshold (0 = 모두), param2 = failureThreshold (0 = 1) */
    COGNORYTA_BT_INVERTER,
    COGNORYTA_BT_SUCCEEDER,
    COGNORYTA_BT_FAILER,
    COGNORYTA_BT_REPEAT,     /* param = 횟수 (0 = 무한) */
    COGNORYTA_BT_RETRY,      /* param = 시도 수 */
    COGNORYTA_BT_TIMEOUT,    /* duration */
    /* --- v0.2 확장 --- */
    COGNORYTA_BT_MEMORY_SEQUENCE = 11,
    COGNORYTA_BT_MEMORY_SELECTOR = 12,
    COGNORYTA_BT_RANDOM_SEQUENCE = 13,
    COGNORYTA_BT_RANDOM_SELECTOR = 14,
    COGNORYTA_BT_WEIGHTED_RANDOM_SELECTOR = 15,
    COGNORYTA_BT_PRIORITY_SELECTOR = 16,
    COGNORYTA_BT_REPEAT_UNTIL_SUCCESS = 17,
    COGNORYTA_BT_REPEAT_UNTIL_FAILURE = 18,
    COGNORYTA_BT_COOLDOWN = 19,
    COGNORYTA_BT_DELAY = 20,
    COGNORYTA_BT_RATE_LIMITER = 21,
    COGNORYTA_BT_RUN_ONCE = 22,
    COGNORYTA_BT_NODE_FORCE_32 = 0x7FFFFFFF
} cognoryta_bt_node;

COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_bt_builder_create(cognoryta_name name,
                                                                            cognoryta_bt_builder** out_builder);
COGNORYTA_C_API void COGNORYTA_CALL cognoryta_bt_builder_destroy(cognoryta_bt_builder* builder);
/* Composite (end 로 닫는다) · Decorator (다음 노드 하나를 감싼다) */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_bt_builder_open(cognoryta_bt_builder* builder,
                                                                          cognoryta_bt_node type, uint32_t param,
                                                                          uint32_t param2, int64_t duration,
                                                                          cognoryta_name node_name);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_bt_builder_end(cognoryta_bt_builder* builder);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_bt_builder_action(cognoryta_bt_builder* builder,
                                                                            cognoryta_name action, cognoryta_name node_name);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_bt_builder_condition(cognoryta_bt_builder* builder,
                                                                               const cognoryta_condition* condition,
                                                                               cognoryta_name node_name);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_bt_builder_wait(cognoryta_bt_builder* builder, int64_t duration,
                                                                          cognoryta_name node_name);
/* v0.2 고급 BT 노드 */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_bt_builder_guard(cognoryta_bt_builder* builder,
                                                                           const cognoryta_condition* condition,
                                                                           cognoryta_abort_policy abort_policy,
                                                                           cognoryta_name node_name);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_bt_builder_wait_event(cognoryta_bt_builder* builder,
                                                                                cognoryta_name event_type,
                                                                                int64_t timeout,
                                                                                cognoryta_name node_name);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_bt_builder_set_bb(cognoryta_bt_builder* builder,
                                                                            cognoryta_name key,
                                                                            const cognoryta_value* value,
                                                                            cognoryta_name node_name);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_bt_builder_emit_event(cognoryta_bt_builder* builder,
                                                                                cognoryta_name event_type,
                                                                                const cognoryta_value* payload,
                                                                                cognoryta_name node_name);
/* 구조 오류 (열린 노드 · 빈 Composite · 미등록 Action …) 는 여기서 COGNORYTA_ERROR_VALIDATION_FAILED */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_bt_builder_build(const cognoryta_bt_builder* builder,
                                                                           cognoryta_world* world,
                                                                           cognoryta_bt_definition** out_definition);
COGNORYTA_C_API void COGNORYTA_CALL cognoryta_bt_definition_destroy(cognoryta_bt_definition* definition);
COGNORYTA_C_API uint32_t COGNORYTA_CALL cognoryta_bt_definition_node_count(const cognoryta_bt_definition* definition);
/* 트리 구조 JSON (편집기 · 시각화) */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_bt_definition_json(const cognoryta_bt_definition* definition,
                                                                             char* buffer, size_t capacity,
                                                                             size_t* out_written);

/* ---- 그룹 · Agent ---------------------------------------------------------------------------------------------- */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_group_create(cognoryta_world* world, cognoryta_name name,
                                                                       cognoryta_group_id* out_group);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_group_destroy(cognoryta_world* world, cognoryta_group_id group);
COGNORYTA_C_API cognoryta_blackboard* COGNORYTA_CALL cognoryta_group_blackboard(cognoryta_world* world,
                                                                               cognoryta_group_id group);

enum {
    COGNORYTA_AGENT_CALLER_THREAD = 1u << 0,      /* 항상 갱신을 부른 스레드에서 tick */
    COGNORYTA_AGENT_SHARED_BLACKBOARD = 1u << 1,  /* 로컬 Blackboard 없이 그룹 · 전역을 직접 (경량, 직렬 tick) */
    COGNORYTA_AGENT_RESTART_ON_COMPLETION = 1u << 2,
    COGNORYTA_AGENT_NO_STAGGER = 1u << 3,         /* 첫 갱신을 흩뿌리지 않는다 */
    COGNORYTA_AGENT_NO_WAKE_ON_EVENT = 1u << 4
};

typedef struct cognoryta_agent_desc {
    uint32_t struct_size;
    uint32_t flags;            /* COGNORYTA_AGENT_* */
    cognoryta_name type;
    cognoryta_group_id group;  /* 0 = 그룹 없음 */
    int32_t priority;
    uint32_t max_steps_per_tick; /* 0 = 기본 (4096) */
    int64_t update_interval;   /* 나노초, 0 = 매 갱신 */
    uint32_t inbox_capacity;   /* 0 = 기본 (64) */
    uint32_t reserved0;
    uint64_t user_data;
} cognoryta_agent_desc;

/* Behavior 하나를 붙여 만든다: fsm 과 bt 중 하나 (또는 둘 다 NULL = Behavior 없음, 나중에 set_*) */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_create(cognoryta_world* world,
                                                                       const cognoryta_agent_desc* desc,
                                                                       const cognoryta_fsm_definition* fsm,
                                                                       const cognoryta_bt_definition* bt,
                                                                       cognoryta_agent_id* out_agent);
/* 갱신 중이면 갱신이 끝난 뒤 제거된다 (그래도 바로 alive=0) */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_destroy(cognoryta_world* world, cognoryta_agent_id agent);
COGNORYTA_C_API cognoryta_bool COGNORYTA_CALL cognoryta_agent_alive(const cognoryta_world* world, cognoryta_agent_id agent);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_set_fsm(cognoryta_world* world, cognoryta_agent_id agent,
                                                                        const cognoryta_fsm_definition* fsm);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_set_bt(cognoryta_world* world, cognoryta_agent_id agent,
                                                                       const cognoryta_bt_definition* bt);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_suspend(cognoryta_world* world, cognoryta_agent_id agent);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_resume(cognoryta_world* world, cognoryta_agent_id agent);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_cancel(cognoryta_world* world, cognoryta_agent_id agent);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_restart(cognoryta_world* world, cognoryta_agent_id agent);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_set_priority(cognoryta_world* world,
                                                                             cognoryta_agent_id agent, int32_t priority);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_set_update_interval(cognoryta_world* world,
                                                                                    cognoryta_agent_id agent,
                                                                                    int64_t interval);

typedef struct cognoryta_agent_info {
    uint32_t struct_size; /* 호출자가 채운다 — 라이브러리는 이 크기까지만 쓴다 */
    cognoryta_agent_state state;
    cognoryta_name type;
    cognoryta_group_id group;
    cognoryta_status last_status;
    int32_t priority;
    int64_t update_interval;
    int64_t next_update;
    int64_t last_update;
    uint64_t tick_count;
    uint64_t dropped_events;
    uint32_t last_steps_used;
    cognoryta_bool enabled;
    uint64_t user_data;
} cognoryta_agent_info;
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_get_info(const cognoryta_world* world,
                                                                         cognoryta_agent_id agent,
                                                                         cognoryta_agent_info* out_info);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_get_state(const cognoryta_world* world,
                                                                          cognoryta_agent_id agent,
                                                                          cognoryta_agent_state* out_state);
COGNORYTA_C_API cognoryta_blackboard* COGNORYTA_CALL cognoryta_agent_blackboard(cognoryta_world* world,
                                                                               cognoryta_agent_id agent);
/* FSM Agent 의 현재 상태 (FSM 이 아니면 COGNORYTA_ERROR_UNSUPPORTED) */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_fsm_state(const cognoryta_world* world,
                                                                          cognoryta_agent_id agent,
                                                                          cognoryta_name* out_state);
/* BT Agent 의 노드 상태 (node = 전위 순서 번호) */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_bt_node_status(const cognoryta_world* world,
                                                                               cognoryta_agent_id agent, uint32_t node,
                                                                               cognoryta_status* out_status);

/* ---- 이벤트 ---------------------------------------------------------------------------------------------------- */
typedef struct cognoryta_event_desc {
    uint32_t struct_size;
    int32_t priority;
    cognoryta_name type;
    cognoryta_agent_id target; /* 0 = 대상 없음 */
    cognoryta_agent_id source;
    cognoryta_value payload;   /* type NONE 가능 */
} cognoryta_event_desc;

/* Agent 수신함에 바로 (가득 차면 COGNORYTA_ERROR_RATE_LIMITED) */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_send_event(cognoryta_world* world, cognoryta_agent_id agent,
                                                                           const cognoryta_event_desc* event);
/* 모든 Agent (group != 0 이면 그 그룹). out_delivered NULL 가능 */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_world_broadcast(cognoryta_world* world,
                                                                          const cognoryta_event_desc* event,
                                                                          cognoryta_group_id group,
                                                                          uint64_t* out_delivered);
/* World 이벤트 큐에 (delay 뒤, 다음 갱신 때 전달). out_sequence 는 취소 키 (NULL 가능) */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_world_enqueue_event(cognoryta_world* world,
                                                                              const cognoryta_event_desc* event,
                                                                              int64_t delay, uint64_t* out_sequence);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_world_cancel_event(cognoryta_world* world, uint64_t sequence);

/* ---- Scheduler ------------------------------------------------------------------------------------------------- */
typedef struct cognoryta_scheduler_desc {
    uint32_t struct_size;
    uint32_t worker_threads;       /* 0 = 직렬 */
    uint32_t async_worker_threads; /* 0 = 비동기 Action 을 그 자리에서 */
    uint32_t min_agents_per_job;   /* 0 = 기본 (64) */
    cognoryta_bool deterministic;
    uint32_t max_agents_per_update; /* 0 = 무제한 */
    int64_t frame_time_budget;     /* 나노초, 0 = 없음 (결정론 모드에서는 무시) */
    uint32_t max_events_per_update; /* 0 = 기본 (4096) */
} cognoryta_scheduler_desc;

typedef struct cognoryta_update_stats {
    uint32_t struct_size; /* 호출자가 채운다 */
    uint32_t due_agents;
    uint32_t updated_agents;
    uint32_t deferred_agents;
    uint32_t completed_agents;
    uint32_t failed_agents;
    uint32_t budget_exhausted;
    uint32_t events_dispatched;
    uint32_t commands_applied;
    uint32_t command_errors;
    uint32_t destroyed_agents;
    uint32_t reserved0;
    uint64_t frame;
    uint64_t elapsed_ns;
} cognoryta_update_stats;

COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_scheduler_create(cognoryta_world* world,
                                                                           const cognoryta_scheduler_desc* desc,
                                                                           cognoryta_scheduler** out_scheduler);
COGNORYTA_C_API void COGNORYTA_CALL cognoryta_scheduler_destroy(cognoryta_scheduler* scheduler);
/* out_stats NULL 가능 */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_scheduler_update(cognoryta_scheduler* scheduler, int64_t dt,
                                                                           cognoryta_update_stats* out_stats);
/* 최근 갱신 지연 백분위 (나노초; q 는 0..1) */
COGNORYTA_C_API uint64_t COGNORYTA_CALL cognoryta_scheduler_latency(const cognoryta_scheduler* scheduler, double q);

/* ---- 추적 ------------------------------------------------------------------------------------------------------ */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_world_enable_trace(cognoryta_world* world, uint32_t capacity);
/* 추적 기록 JSON 배열 */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_world_trace_json(const cognoryta_world* world, char* buffer,
                                                                           size_t capacity, size_t* out_written);
COGNORYTA_C_API uint64_t COGNORYTA_CALL cognoryta_world_trace_count(const cognoryta_world* world);
COGNORYTA_C_API void COGNORYTA_CALL cognoryta_world_trace_clear(cognoryta_world* world);

/* ---- v0.2 확장: HFSM · Stack FSM · Hot Reload · Serialization · Event 구독 · Debug Snapshot · Stats ----------- */

/* HFSM / Statechart 활성 상태 목록 (buffer 가 NULL 이거나 작으면 필요 개수를 out_count 에 쓰고 BUFFER_TOO_SMALL) */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_fsm_active_states(const cognoryta_world* world,
                                                                                  cognoryta_agent_id agent,
                                                                                  cognoryta_name* out_states,
                                                                                  size_t capacity, size_t* out_count);

/* Stack FSM */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_set_stack_fsm(cognoryta_world* world,
                                                                              cognoryta_agent_id agent,
                                                                              const cognoryta_fsm_definition* fsm,
                                                                              uint32_t max_depth);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_stack_push(cognoryta_world* world,
                                                                           cognoryta_agent_id agent,
                                                                           cognoryta_name state);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_stack_pop(cognoryta_world* world,
                                                                          cognoryta_agent_id agent);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_stack_replace(cognoryta_world* world,
                                                                              cognoryta_agent_id agent,
                                                                              cognoryta_name state);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_stack_peek(const cognoryta_world* world,
                                                                           cognoryta_agent_id agent,
                                                                           cognoryta_name* out_state);
COGNORYTA_C_API uint32_t COGNORYTA_CALL cognoryta_agent_stack_depth(const cognoryta_world* world,
                                                                    cognoryta_agent_id agent);

/* Hot Reload */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_reload_fsm(cognoryta_world* world,
                                                                           cognoryta_agent_id agent,
                                                                           const cognoryta_fsm_definition* new_def,
                                                                           cognoryta_hot_reload_policy policy);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_agent_reload_bt(cognoryta_world* world,
                                                                          cognoryta_agent_id agent,
                                                                          const cognoryta_bt_definition* new_def,
                                                                          cognoryta_hot_reload_policy policy);

/* Definition Serialization (Versioned Binary & JSON) */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_fsm_serialize_binary(const cognoryta_fsm_definition* def,
                                                                               uint8_t* buffer, size_t capacity,
                                                                               size_t* out_written);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_fsm_deserialize_binary(
    const uint8_t* data, size_t size, cognoryta_world* world, cognoryta_fsm_definition** out_def);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_fsm_serialize_json(const cognoryta_fsm_definition* def,
                                                                             char* buffer, size_t capacity,
                                                                             size_t* out_written);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_fsm_deserialize_json(
    const char* json, size_t length, cognoryta_world* world, cognoryta_fsm_definition** out_def);

COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_bt_serialize_binary(const cognoryta_bt_definition* def,
                                                                              uint8_t* buffer, size_t capacity,
                                                                              size_t* out_written);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_bt_deserialize_binary(
    const uint8_t* data, size_t size, cognoryta_world* world, cognoryta_bt_definition** out_def);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_bt_serialize_json(const cognoryta_bt_definition* def,
                                                                            char* buffer, size_t capacity,
                                                                            size_t* out_written);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_bt_deserialize_json(
    const char* json, size_t length, cognoryta_world* world, cognoryta_bt_definition** out_def);

/* Event Subscription */
typedef void(COGNORYTA_CALL* cognoryta_event_cb)(cognoryta_name type, const cognoryta_value* payload,
                                                 cognoryta_agent_id target, cognoryta_agent_id source,
                                                 void* user_data);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_world_subscribe_event(cognoryta_world* world,
                                                                                cognoryta_name event_type,
                                                                                cognoryta_event_cb callback,
                                                                                void* user_data,
                                                                                cognoryta_release_fn release,
                                                                                uint64_t* out_sub_id);
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_world_unsubscribe_event(cognoryta_world* world,
                                                                                  uint64_t sub_id);

/* Debug Snapshot & Runtime Statistics */
COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_world_debug_snapshot_json(const cognoryta_world* world,
                                                                                    char* buffer, size_t capacity,
                                                                                    size_t* out_written);

typedef struct cognoryta_runtime_stats {
    uint32_t struct_size;
    uint32_t worker_count;
    uint64_t total_updates;
    uint64_t total_agent_ticks;
    uint64_t total_budget_exhausted;
    uint64_t total_deferred_agents;
    uint64_t total_events_dispatched;
    uint64_t update_mean_ns;
    uint64_t update_max_ns;
} cognoryta_runtime_stats;

COGNORYTA_C_API cognoryta_result COGNORYTA_CALL cognoryta_scheduler_get_stats(const cognoryta_scheduler* scheduler,
                                                                              cognoryta_runtime_stats* out_stats);

#ifdef __cplusplus
}
#endif

#endif /* COGNORYTA_CAPI_COGNORYTA_H */
