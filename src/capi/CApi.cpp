// C ABI 구현 (CAPI 모듈). 규칙은 include/cognoryta/capi/cognoryta.h 머리 주석과 ABI_POLICY.md.
// 모든 진입점은 guarded() 로 C++ 예외를 막는다. 사용자 콜백은 C 함수라 예외를 던지지 않는다고 가정한다
// (던지면 Action · Behavior 층의 catch 가 실패로 바꾼다).

#include <cognoryta/capi/cognoryta.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <new>
#include <string>

#include <cognoryta/behaviortree/BehaviorTree.hpp>
#include <cognoryta/core/Version.hpp>
#include <cognoryta/hybrid/HybridBehavior.hpp>
#include <cognoryta/scheduler/Scheduler.hpp>
#include <cognoryta/serialization/DefinitionSerializer.hpp>
#include <cognoryta/statemachine/StackStateMachine.hpp>
#include <cognoryta/statemachine/StateMachine.hpp>

using namespace cognoryta;

struct cognoryta_world {
    std::shared_ptr<World> world;
};
struct cognoryta_scheduler {
    std::shared_ptr<World> world; // World 를 먼저 destroy 해도 여기서 살아 있다
    std::unique_ptr<Scheduler> scheduler;
};
struct cognoryta_condition {
    Condition condition;
};
struct cognoryta_fsm_builder {
    StateMachineBuilder builder;
};
struct cognoryta_fsm_definition {
    std::shared_ptr<const StateMachineDefinition> definition;
};
struct cognoryta_bt_builder {
    BehaviorTreeBuilder builder;
};
struct cognoryta_bt_definition {
    std::shared_ptr<const BehaviorTreeDefinition> definition;
};

namespace {

thread_local std::string t_lastError;
thread_local std::string t_string; // 돌려주는 문자열 (다음 호출 전까지)

cognoryta_result toResult(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::InvalidArgument: return COGNORYTA_ERROR_INVALID_ARGUMENT;
    case ErrorCode::NotFound: return COGNORYTA_ERROR_NOT_FOUND;
    case ErrorCode::AlreadyExists: return COGNORYTA_ERROR_ALREADY_EXISTS;
    case ErrorCode::ValidationFailed: return COGNORYTA_ERROR_VALIDATION_FAILED;
    case ErrorCode::ParseError: return COGNORYTA_ERROR_VALIDATION_FAILED;
    case ErrorCode::VersionMismatch: return COGNORYTA_ERROR_VERSION_MISMATCH;
    case ErrorCode::Unsupported: return COGNORYTA_ERROR_UNSUPPORTED;
    case ErrorCode::OutOfRange: return COGNORYTA_ERROR_OUT_OF_RANGE;
    case ErrorCode::PermissionDenied: return COGNORYTA_ERROR_PERMISSION_DENIED;
    case ErrorCode::RateLimited: return COGNORYTA_ERROR_RATE_LIMITED;
    case ErrorCode::Timeout: return COGNORYTA_ERROR_TIMEOUT;
    case ErrorCode::Cancelled: return COGNORYTA_ERROR_CANCELLED;
    case ErrorCode::OutOfMemory: return COGNORYTA_ERROR_OUT_OF_MEMORY;
    default: return COGNORYTA_ERROR_INTERNAL;
    }
}

cognoryta_result fail(cognoryta_result r, std::string message) {
    t_lastError = std::move(message);
    return r;
}
cognoryta_result fail(const Error& e) {
    std::string m = e.message;
    if (!e.context.empty()) {
        m += " (" + e.context + ")";
    }
    return fail(toResult(e.code), std::move(m));
}

template <class F>
cognoryta_result guarded(F&& f) noexcept {
    try {
        return f();
    } catch (const std::bad_alloc&) {
        return fail(COGNORYTA_ERROR_OUT_OF_MEMORY, "out of memory");
    } catch (const std::exception& e) {
        return fail(COGNORYTA_ERROR_INTERNAL, e.what());
    } catch (...) {
        return fail(COGNORYTA_ERROR_INTERNAL, "unknown exception");
    }
}
// 값을 돌려주는 함수용: 실패하면 fallback
template <class T, class F>
T guardedValue(T fallback, F&& f) noexcept {
    try {
        return f();
    } catch (const std::bad_alloc&) {
        t_lastError = "out of memory";
    } catch (const std::exception& e) {
        t_lastError = e.what();
    } catch (...) {
        t_lastError = "unknown exception";
    }
    return fallback;
}

// struct_size 규칙: 아는 크기까지만 복사, 나머지는 out 의 기본값
template <class T>
bool readDesc(const T* in, T& out) {
    if (in == nullptr || in->struct_size == 0) {
        return false;
    }
    std::memcpy(&out, in, std::min<usize>(in->struct_size, sizeof(T)));
    out.struct_size = sizeof(T);
    return true;
}
template <class T>
bool writeOut(const T& value, T* out) {
    if (out == nullptr || out->struct_size == 0) {
        return false;
    }
    const u32 size = out->struct_size;
    std::memcpy(out, &value, std::min<usize>(size, sizeof(T)));
    out->struct_size = size;
    return true;
}

cognoryta_result writeString(const std::string& s, char* buffer, size_t capacity, size_t* written) {
    const size_t need = s.size() + 1;
    if (written != nullptr) {
        *written = need;
    }
    if (buffer == nullptr || capacity < need) {
        return fail(COGNORYTA_ERROR_BUFFER_TOO_SMALL, "buffer too small: need " + std::to_string(need) + " bytes");
    }
    std::memcpy(buffer, s.data(), s.size());
    buffer[s.size()] = '\0';
    return COGNORYTA_OK;
}

Duration ns(int64_t v) noexcept {
    return Duration{v};
}

Result<Value> toValue(const cognoryta_value* v) {
    if (v == nullptr) {
        return Value{};
    }
    switch (v->type) {
    case COGNORYTA_VALUE_NONE: return Value{};
    case COGNORYTA_VALUE_BOOL: return Value(v->b != 0);
    case COGNORYTA_VALUE_INT: return Value(static_cast<i64>(v->i));
    case COGNORYTA_VALUE_UINT: return Value(static_cast<u64>(v->u));
    case COGNORYTA_VALUE_FLOAT: return Value(v->f);
    case COGNORYTA_VALUE_STRING: {
        if (v->s == nullptr) {
            return makeError(ErrorCode::InvalidArgument, "string value with null pointer");
        }
        const usize len = v->s_length == SIZE_MAX ? std::strlen(v->s) : v->s_length;
        return Value(std::string(v->s, len));
    }
    case COGNORYTA_VALUE_VECTOR3: return Value(Vector3{v->v[0], v->v[1], v->v[2]});
    case COGNORYTA_VALUE_TIMESTAMP: return Value(Timestamp{ns(v->i)});
    case COGNORYTA_VALUE_DURATION: return Value(ns(v->i));
    case COGNORYTA_VALUE_IDENTIFIER: return Value(Name::fromHash(v->u));
    case COGNORYTA_VALUE_HANDLE: return Value(EntityRef{v->u});
    default: return makeError(ErrorCode::InvalidArgument, "unknown value type " + std::to_string(v->type));
    }
}

bool fromValue(const Value& value, cognoryta_value* out) {
    cognoryta_value r{};
    switch (value.type()) {
    case ValueType::None: r.type = COGNORYTA_VALUE_NONE; break;
    case ValueType::Bool:
        r.type = COGNORYTA_VALUE_BOOL;
        r.b = *value.get<bool>() ? 1 : 0;
        break;
    case ValueType::Int:
        r.type = COGNORYTA_VALUE_INT;
        r.i = *value.get<i64>();
        break;
    case ValueType::UInt:
        r.type = COGNORYTA_VALUE_UINT;
        r.u = *value.get<u64>();
        break;
    case ValueType::Float:
        r.type = COGNORYTA_VALUE_FLOAT;
        r.f = *value.get<f64>();
        break;
    case ValueType::String:
        r.type = COGNORYTA_VALUE_STRING;
        t_string = *value.get<std::string>();
        r.s = t_string.c_str();
        r.s_length = t_string.size();
        break;
    case ValueType::Vector3: {
        const Vector3& v = *value.get<Vector3>();
        r.type = COGNORYTA_VALUE_VECTOR3;
        r.v[0] = v.x;
        r.v[1] = v.y;
        r.v[2] = v.z;
        break;
    }
    case ValueType::Timestamp:
        r.type = COGNORYTA_VALUE_TIMESTAMP;
        r.i = value.get<Timestamp>()->time.count();
        break;
    case ValueType::Duration:
        r.type = COGNORYTA_VALUE_DURATION;
        r.i = value.get<Duration>()->count();
        break;
    case ValueType::Identifier:
        r.type = COGNORYTA_VALUE_IDENTIFIER;
        r.u = value.get<Name>()->hash();
        break;
    case ValueType::Handle:
        r.type = COGNORYTA_VALUE_HANDLE;
        r.u = value.get<EntityRef>()->value;
        break;
    default: return false; // Enum · Array · Map · User
    }
    *out = r;
    return true;
}

Result<Event> toEvent(const cognoryta_event_desc* in) {
    cognoryta_event_desc d{};
    if (!readDesc(in, d)) {
        return makeError(ErrorCode::InvalidArgument, "event desc is null or struct_size is 0");
    }
    if (d.type == 0) {
        return makeError(ErrorCode::InvalidArgument, "event type is 0");
    }
    auto payload = toValue(&d.payload);
    if (!payload) {
        return std::unexpected(payload.error());
    }
    Event e;
    e.type = Name::fromHash(d.type);
    e.payload = std::move(*payload);
    e.priority = d.priority;
    e.target = d.target;
    e.source = d.source;
    return e;
}

TickContext* ctxOf(cognoryta_context* c) noexcept {
    return reinterpret_cast<TickContext*>(c);
}
const TickContext* ctxOf(const cognoryta_context* c) noexcept {
    return reinterpret_cast<const TickContext*>(c);
}
cognoryta_context* toC(TickContext& c) noexcept {
    return reinterpret_cast<cognoryta_context*>(&c);
}
const cognoryta_context* toC(const TickContext& c) noexcept {
    return reinterpret_cast<const cognoryta_context*>(&c);
}
Blackboard* bbOf(cognoryta_blackboard* b) noexcept {
    return reinterpret_cast<Blackboard*>(b);
}
const Blackboard* bbOf(const cognoryta_blackboard* b) noexcept {
    return reinterpret_cast<const Blackboard*>(b);
}
cognoryta_blackboard* toC(Blackboard* b) noexcept {
    return reinterpret_cast<cognoryta_blackboard*>(b);
}

// 사용자 데이터의 수명: 마지막 참조가 사라질 때 release
struct UserData {
    void* data = nullptr;
    cognoryta_release_fn release = nullptr;
    UserData(void* d, cognoryta_release_fn r) : data(d), release(r) {}
    ~UserData() {
        if (release != nullptr) {
            release(data);
        }
    }
    UserData(const UserData&) = delete;
    UserData& operator=(const UserData&) = delete;
};

struct CActionShared {
    cognoryta_action_desc desc{};
    std::shared_ptr<UserData> user;
};

ActionStatus fromC(cognoryta_action_status s) noexcept {
    switch (s) {
    case COGNORYTA_ACTION_RUNNING: return ActionStatus::Running;
    case COGNORYTA_ACTION_SUCCEEDED: return ActionStatus::Succeeded;
    default: return ActionStatus::Failed;
    }
}

class CAction final : public Action {
public:
    explicit CAction(std::shared_ptr<const CActionShared> s) : m_s(std::move(s)) {}
    ActionStatus start(TickContext& ctx) override { return fromC(m_s->desc.start(toC(ctx), m_s->user->data)); }
    ActionStatus update(TickContext& ctx) override {
        auto fn = m_s->desc.update != nullptr ? m_s->desc.update : m_s->desc.start;
        return fromC(fn(toC(ctx), m_s->user->data));
    }
    void cancel(TickContext& ctx) override {
        if (m_s->desc.cancel != nullptr) {
            m_s->desc.cancel(toC(ctx), m_s->user->data);
        }
    }
    void cleanup(TickContext& ctx) override {
        if (m_s->desc.cleanup != nullptr) {
            m_s->desc.cleanup(toC(ctx), m_s->user->data);
        }
    }
    void compensate(TickContext& ctx) override {
        if (m_s->desc.compensate != nullptr) {
            m_s->desc.compensate(toC(ctx), m_s->user->data);
        }
    }

private:
    std::shared_ptr<const CActionShared> m_s;
};

void applyFlags(ActionDefinition& d, u32 flags) {
    d.interruptible = (flags & COGNORYTA_ACTION_UNINTERRUPTIBLE) == 0;
    d.affinity = (flags & COGNORYTA_ACTION_CALLER_THREAD) != 0 ? ThreadAffinity::CallerThread : ThreadAffinity::Any;
    d.compensateOnFailure = (flags & COGNORYTA_ACTION_COMPENSATE) != 0;
}

cognoryta_result addAction(World& w, ActionDefinition def, bool replace) {
    auto r = replace ? w.actions().replace(std::move(def)) : w.actions().add(std::move(def));
    return r ? COGNORYTA_OK : fail(r.error());
}

AgentId agentOf(cognoryta_agent_id id) noexcept {
    return id == 0 ? AgentId{} : AgentId::fromU64(id);
}
GroupId groupOf(cognoryta_group_id id) noexcept {
    return id == 0 ? GroupId{} : GroupId::fromU64(id);
}

cognoryta_result check(const VoidResult& r) {
    return r ? COGNORYTA_OK : fail(r.error());
}

std::unique_ptr<Behavior> makeBehavior(World& w, const cognoryta_fsm_definition* fsm, const cognoryta_bt_definition* bt) {
    if (fsm != nullptr) {
        return std::make_unique<StateMachine>(fsm->definition, w.actionsShared());
    }
    if (bt != nullptr) {
        return std::make_unique<BehaviorTree>(bt->definition);
    }
    return nullptr;
}

cognoryta_condition* newCondition(Condition c) {
    return guardedValue<cognoryta_condition*>(nullptr, [&] { return new cognoryta_condition{std::move(c)}; });
}

cognoryta_status toC(Status s) noexcept {
    return static_cast<cognoryta_status>(s);
}

} // namespace

extern "C" {

// ---- 버전 · 오류 · 이름 ----------------------------------------------------------------------------------------
uint32_t cognoryta_abi_version(void) {
    return COGNORYTA_C_ABI_VERSION;
}
uint64_t cognoryta_capabilities(void) {
    uint64_t caps = COGNORYTA_CAP_HFSM | COGNORYTA_CAP_STATECHART | COGNORYTA_CAP_STACK_FSM |
                    COGNORYTA_CAP_ADVANCED_BT | COGNORYTA_CAP_OBSERVER_ABORT | COGNORYTA_CAP_SUBTREE |
                    COGNORYTA_CAP_HYBRID | COGNORYTA_CAP_SERIALIZATION | COGNORYTA_CAP_HOT_RELOAD;
#if defined(COGNORYTA_MULTITHREADING_ENABLED) && COGNORYTA_MULTITHREADING_ENABLED
    caps |= COGNORYTA_CAP_MULTITHREADING;
#endif
    return caps;
}
const char* cognoryta_version_string(void) {
    return COGNORYTA_VERSION_STRING;
}
cognoryta_bool cognoryta_check_abi(uint32_t header) {
    // 0.x: MAJOR · MINOR 가 같아야 한다. 1.0 이후: MAJOR 가 같고 헤더 MINOR ≤ 라이브러리 MINOR
    const u32 lib = COGNORYTA_C_ABI_VERSION;
    if ((header >> 16) != (lib >> 16)) {
        return 0;
    }
    if constexpr (COGNORYTA_C_ABI_VERSION_MAJOR == 0) {
        return (header & 0xFFFFu) == (lib & 0xFFFFu) ? 1 : 0;
    } else {
        return (header & 0xFFFFu) <= (lib & 0xFFFFu) ? 1 : 0;
    }
}
const char* cognoryta_result_string(cognoryta_result r) {
    switch (r) {
    case COGNORYTA_OK: return "ok";
    case COGNORYTA_ERROR_INVALID_ARGUMENT: return "invalid argument";
    case COGNORYTA_ERROR_NOT_FOUND: return "not found";
    case COGNORYTA_ERROR_ALREADY_EXISTS: return "already exists";
    case COGNORYTA_ERROR_VALIDATION_FAILED: return "validation failed";
    case COGNORYTA_ERROR_UNSUPPORTED: return "unsupported";
    case COGNORYTA_ERROR_OUT_OF_RANGE: return "out of range";
    case COGNORYTA_ERROR_PERMISSION_DENIED: return "permission denied";
    case COGNORYTA_ERROR_RATE_LIMITED: return "rate limited";
    case COGNORYTA_ERROR_TIMEOUT: return "timeout";
    case COGNORYTA_ERROR_CANCELLED: return "cancelled";
    case COGNORYTA_ERROR_BUFFER_TOO_SMALL: return "buffer too small";
    case COGNORYTA_ERROR_TYPE_MISMATCH: return "type mismatch";
    case COGNORYTA_ERROR_VERSION_MISMATCH: return "version mismatch";
    case COGNORYTA_ERROR_OUT_OF_MEMORY: return "out of memory";
    case COGNORYTA_ERROR_INTERNAL: return "internal error";
    default: return "unknown result";
    }
}
const char* cognoryta_last_error(void) {
    return t_lastError.c_str();
}
cognoryta_name cognoryta_name_from(const char* text) {
    return guardedValue<cognoryta_name>(0, [&]() -> cognoryta_name {
        if (text == nullptr) {
            t_lastError = "name text is null";
            return 0;
        }
        auto n = Name::intern(text);
        if (!n) {
            t_lastError = n.error().message;
            return 0;
        }
        return n->hash();
    });
}
const char* cognoryta_name_string(cognoryta_name name) {
    return guardedValue<const char*>("", [&] {
        t_string = nameString(Name::fromHash(name));
        return t_string.c_str();
    });
}

// ---- World ---------------------------------------------------------------------------------------------------
cognoryta_result cognoryta_world_create(const cognoryta_world_desc* in, cognoryta_world** out) {
    return guarded([&] {
        if (out == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "out_world is null");
        }
        cognoryta_world_desc d{};
        if (in != nullptr && !readDesc(in, d)) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "struct_size is 0");
        }
        WorldConfig cfg;
        cfg.seed = d.seed;
        cfg.traceCapacity = d.trace_capacity;
        if (d.max_event_queue != 0) {
            cfg.events.maxQueueSize = d.max_event_queue;
        }
        if (d.max_publish_depth != 0) {
            cfg.events.maxPublishDepth = d.max_publish_depth;
        }
        auto* w = new cognoryta_world{std::make_shared<World>(cfg)};
        *out = w;
        return COGNORYTA_OK;
    });
}
void cognoryta_world_destroy(cognoryta_world* world) {
    delete world;
}
int64_t cognoryta_world_now(const cognoryta_world* w) {
    return w != nullptr ? w->world->now().count() : 0;
}
uint64_t cognoryta_world_frame(const cognoryta_world* w) {
    return w != nullptr ? w->world->frame() : 0;
}
uint64_t cognoryta_world_agent_count(const cognoryta_world* w) {
    return w != nullptr ? w->world->agentCount() : 0;
}
uint64_t cognoryta_world_state_hash(const cognoryta_world* w) {
    return w != nullptr ? guardedValue<uint64_t>(0, [&] { return w->world->stateHash(); }) : 0;
}
cognoryta_blackboard* cognoryta_world_global_blackboard(cognoryta_world* w) {
    return w != nullptr ? toC(&w->world->globalBlackboard()) : nullptr;
}

// ---- Action ---------------------------------------------------------------------------------------------------
cognoryta_result cognoryta_world_register_action(cognoryta_world* w, const cognoryta_action_desc* in,
                                                 cognoryta_bool replace) {
    return guarded([&] {
        auto s = std::make_shared<CActionShared>();
        if (w == nullptr || !readDesc(in, s->desc)) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world or desc is null, or struct_size is 0");
        }
        if (s->desc.id == 0 || s->desc.start == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "action id is 0 or start is null");
        }
        // 실패 경로에서 release 를 부르지 않도록 등록에 성공한 뒤에 release 를 넘긴다
        s->user = std::make_shared<UserData>(s->desc.user_data, nullptr);
        std::shared_ptr<const CActionShared> cs = s;
        ActionDefinition def = ActionDefinition::make<CAction>(Name::fromHash(s->desc.id), cs);
        def.reuseInstance = true; // CAction 은 상태가 없다 (상태는 user_data · Blackboard)
        applyFlags(def, s->desc.flags);
        def.timeout = ns(s->desc.timeout);
        def.maxRetries = s->desc.max_retries;
        def.retryDelay = ns(s->desc.retry_delay);
        if (s->desc.precondition != nullptr) {
            def.precondition = s->desc.precondition->condition;
        }
        const cognoryta_result r = addAction(*w->world, std::move(def), replace != 0);
        if (r == COGNORYTA_OK) {
            s->user->release = s->desc.release;
        }
        return r;
    });
}

cognoryta_bool cognoryta_cancel_requested(const cognoryta_cancel_token* token) {
    return token != nullptr && reinterpret_cast<const CancellationToken*>(token)->cancelled() ? 1 : 0;
}

cognoryta_result cognoryta_world_register_async_action(cognoryta_world* w, const cognoryta_async_action_desc* in) {
    return guarded([&] {
        cognoryta_async_action_desc d{};
        if (w == nullptr || !readDesc(in, d)) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world or desc is null, or struct_size is 0");
        }
        if (d.id == 0 || d.work == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "action id is 0 or work is null");
        }
        auto user = std::make_shared<UserData>(d.user_data, nullptr);
        const cognoryta_async_work_fn work = d.work;
        ActionDefinition def = ActionDefinition::async(Name::fromHash(d.id), [user, work](const CancellationToken& t) {
            return work(reinterpret_cast<const cognoryta_cancel_token*>(&t), user->data) != 0;
        });
        applyFlags(def, d.flags);
        def.timeout = ns(d.timeout);
        const cognoryta_result r = addAction(*w->world, std::move(def), false);
        if (r == COGNORYTA_OK) {
            user->release = d.release;
        }
        return r;
    });
}

// ---- 컨텍스트 --------------------------------------------------------------------------------------------------
cognoryta_agent_id cognoryta_context_agent(const cognoryta_context* c) {
    return c != nullptr ? ctxOf(c)->agent : 0;
}
int64_t cognoryta_context_now(const cognoryta_context* c) {
    return c != nullptr ? ctxOf(c)->now.count() : 0;
}
int64_t cognoryta_context_dt(const cognoryta_context* c) {
    return c != nullptr ? ctxOf(c)->dt.count() : 0;
}
uint64_t cognoryta_context_frame(const cognoryta_context* c) {
    return c != nullptr ? ctxOf(c)->frame : 0;
}
cognoryta_blackboard* cognoryta_context_blackboard(cognoryta_context* c) {
    return c != nullptr ? toC(ctxOf(c)->blackboard) : nullptr;
}
cognoryta_bool cognoryta_context_has_event(const cognoryta_context* c, cognoryta_name type, cognoryta_value* out) {
    return guardedValue<cognoryta_bool>(0, [&]() -> cognoryta_bool {
        if (c == nullptr) {
            return 0;
        }
        const Event* e = ctxOf(c)->findEvent(Name::fromHash(type));
        if (e == nullptr) {
            return 0;
        }
        if (out != nullptr && !fromValue(e->payload, out)) {
            *out = cognoryta_value{};
        }
        return 1;
    });
}
uint64_t cognoryta_context_random(cognoryta_context* c) {
    return c != nullptr && ctxOf(c)->rng != nullptr ? ctxOf(c)->rng->nextU64() : 0;
}
cognoryta_result cognoryta_context_post_event(cognoryta_context* c, cognoryta_name type, const cognoryta_value* payload,
                                              cognoryta_agent_id target, int64_t delay) {
    return guarded([&] {
        if (c == nullptr || type == 0) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "context is null or type is 0");
        }
        TickContext* ctx = ctxOf(c);
        if (ctx->commands == nullptr) {
            return fail(COGNORYTA_ERROR_UNSUPPORTED, "no command buffer in this context");
        }
        auto v = toValue(payload);
        if (!v) {
            return fail(v.error());
        }
        Event e;
        e.type = Name::fromHash(type);
        e.payload = std::move(*v);
        e.target = target;
        e.source = ctx->agent;
        ctx->commands->postEvent(std::move(e), ns(delay));
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_context_defer_set(cognoryta_context* c, cognoryta_blackboard* bb, cognoryta_name key,
                                             const cognoryta_value* value) {
    return guarded([&] {
        if (c == nullptr || bb == nullptr || key == 0) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "context or blackboard is null, or key is 0");
        }
        TickContext* ctx = ctxOf(c);
        if (ctx->commands == nullptr) {
            return fail(COGNORYTA_ERROR_UNSUPPORTED, "no command buffer in this context");
        }
        auto v = toValue(value);
        if (!v) {
            return fail(v.error());
        }
        ctx->commands->setValue(*bbOf(bb), Name::fromHash(key), std::move(*v));
        return COGNORYTA_OK;
    });
}

// ---- Blackboard ------------------------------------------------------------------------------------------------
cognoryta_result cognoryta_blackboard_set(cognoryta_blackboard* bb, cognoryta_name key, const cognoryta_value* value) {
    return guarded([&] {
        if (bb == nullptr || key == 0) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "blackboard is null or key is 0");
        }
        auto v = toValue(value);
        if (!v) {
            return fail(v.error());
        }
        return check(bbOf(bb)->set(Name::fromHash(key), std::move(*v)));
    });
}
cognoryta_result cognoryta_blackboard_get(const cognoryta_blackboard* bb, cognoryta_name key, cognoryta_value* out) {
    return guarded([&] {
        if (bb == nullptr || out == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "blackboard or out_value is null");
        }
        auto v = bbOf(bb)->get(Name::fromHash(key));
        if (!v) {
            return fail(COGNORYTA_ERROR_NOT_FOUND, "key not found: " + nameString(Name::fromHash(key)));
        }
        if (!fromValue(*v, out)) {
            return fail(COGNORYTA_ERROR_UNSUPPORTED,
                        std::string("value type not representable in C ABI: ") + valueTypeName(v->type()));
        }
        return COGNORYTA_OK;
    });
}
cognoryta_bool cognoryta_blackboard_has(const cognoryta_blackboard* bb, cognoryta_name key) {
    return bb != nullptr && guardedValue<bool>(false, [&] { return bbOf(bb)->has(Name::fromHash(key)); }) ? 1 : 0;
}
cognoryta_result cognoryta_blackboard_remove(cognoryta_blackboard* bb, cognoryta_name key) {
    return guarded([&] {
        if (bb == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "blackboard is null");
        }
        if (!bbOf(bb)->remove(Name::fromHash(key))) {
            return fail(COGNORYTA_ERROR_NOT_FOUND, "key not found or read-only: " + nameString(Name::fromHash(key)));
        }
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_blackboard_declare(cognoryta_blackboard* bb, cognoryta_name key, cognoryta_value_type type,
                                              const cognoryta_value* def) {
    return guarded([&] {
        if (bb == nullptr || key == 0) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "blackboard is null or key is 0");
        }
        if (type < COGNORYTA_VALUE_NONE || type > COGNORYTA_VALUE_HANDLE || type == 7) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "unsupported value type");
        }
        Value dv;
        if (def != nullptr) {
            auto v = toValue(def);
            if (!v) {
                return fail(v.error());
            }
            dv = std::move(*v);
        }
        return check(bbOf(bb)->declare(Name::fromHash(key), static_cast<ValueType>(type), std::move(dv)));
    });
}
uint64_t cognoryta_blackboard_revision(const cognoryta_blackboard* bb) {
    return bb != nullptr ? bbOf(bb)->revision() : 0;
}
cognoryta_result cognoryta_blackboard_reset_defaults(cognoryta_blackboard* bb) {
    return guarded([&] {
        if (bb == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "blackboard is null");
        }
        bbOf(bb)->resetToDefaults();
        return COGNORYTA_OK;
    });
}
cognoryta_bool cognoryta_blackboard_is_dirty(const cognoryta_blackboard* bb, cognoryta_name key) {
    return guardedValue<cognoryta_bool>(0, [&]() -> cognoryta_bool {
        return (bb != nullptr && bbOf(bb)->isDirty(Name::fromHash(key))) ? 1 : 0;
    });
}
cognoryta_result cognoryta_blackboard_clear_dirty(cognoryta_blackboard* bb) {
    return guarded([&] {
        if (bb == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "blackboard is null");
        }
        bbOf(bb)->clearDirty();
        return COGNORYTA_OK;
    });
}

// ---- Condition -------------------------------------------------------------------------------------------------
cognoryta_condition* cognoryta_condition_constant(cognoryta_bool value) {
    return newCondition(Condition::constant(value != 0));
}
cognoryta_condition* cognoryta_condition_is_true(cognoryta_name key) {
    return newCondition(Condition::isTrue(Name::fromHash(key)));
}
cognoryta_condition* cognoryta_condition_exists(cognoryta_name key) {
    return newCondition(Condition::exists(Name::fromHash(key)));
}
cognoryta_condition* cognoryta_condition_compare(cognoryta_name key, cognoryta_compare_op op, const cognoryta_value* value) {
    return guardedValue<cognoryta_condition*>(nullptr, [&]() -> cognoryta_condition* {
        if (op < COGNORYTA_CMP_EQ || op > COGNORYTA_CMP_GE) {
            t_lastError = "invalid compare op";
            return nullptr;
        }
        auto v = toValue(value);
        if (!v) {
            t_lastError = v.error().message;
            return nullptr;
        }
        return new cognoryta_condition{Condition::compare(Name::fromHash(key), static_cast<CompareOp>(op), std::move(*v))};
    });
}
cognoryta_condition* cognoryta_condition_in_range(cognoryta_name key, double lo, double hi) {
    return newCondition(Condition::inRange(Name::fromHash(key), lo, hi));
}
cognoryta_condition* cognoryta_condition_event(cognoryta_name event_type) {
    return newCondition(Condition::eventReceived(Name::fromHash(event_type)));
}
cognoryta_condition* cognoryta_condition_custom(cognoryta_name name, cognoryta_condition_fn fn, void* user_data,
                                                cognoryta_release_fn release) {
    return guardedValue<cognoryta_condition*>(nullptr, [&]() -> cognoryta_condition* {
        if (fn == nullptr) {
            t_lastError = "condition fn is null";
            return nullptr;
        }
        auto user = std::make_shared<UserData>(user_data, nullptr);
        auto* c = new cognoryta_condition{Condition::custom(
            Name::fromHash(name), [fn, user](const TickContext& ctx) { return fn(toC(ctx), user->data) != 0; })};
        user->release = release;
        return c;
    });
}
cognoryta_condition* cognoryta_condition_and(const cognoryta_condition* a, const cognoryta_condition* b) {
    if (a == nullptr || b == nullptr) {
        t_lastError = "condition is null";
        return nullptr;
    }
    return newCondition(a->condition && b->condition);
}
cognoryta_condition* cognoryta_condition_or(const cognoryta_condition* a, const cognoryta_condition* b) {
    if (a == nullptr || b == nullptr) {
        t_lastError = "condition is null";
        return nullptr;
    }
    return newCondition(a->condition || b->condition);
}
cognoryta_condition* cognoryta_condition_xor(const cognoryta_condition* a, const cognoryta_condition* b) {
    if (a == nullptr || b == nullptr) {
        t_lastError = "condition is null";
        return nullptr;
    }
    return newCondition(Condition::xorOf(a->condition, b->condition));
}
cognoryta_condition* cognoryta_condition_not(const cognoryta_condition* a) {
    if (a == nullptr) {
        t_lastError = "condition is null";
        return nullptr;
    }
    return newCondition(!a->condition);
}
void cognoryta_condition_destroy(cognoryta_condition* c) {
    delete c;
}
cognoryta_bool cognoryta_condition_evaluate(const cognoryta_condition* c, cognoryta_blackboard* bb, int64_t now) {
    return guardedValue<cognoryta_bool>(0, [&]() -> cognoryta_bool {
        if (c == nullptr) {
            return 0;
        }
        TickContext ctx;
        ctx.blackboard = bbOf(bb);
        ctx.now = ns(now);
        return c->condition.evaluate(ctx) ? 1 : 0;
    });
}

// ---- State Machine ---------------------------------------------------------------------------------------------
cognoryta_result cognoryta_fsm_builder_create(cognoryta_name name, cognoryta_fsm_builder** out) {
    return guarded([&] {
        if (out == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "out_builder is null");
        }
        *out = new cognoryta_fsm_builder{StateMachineBuilder(Name::fromHash(name))};
        return COGNORYTA_OK;
    });
}
void cognoryta_fsm_builder_destroy(cognoryta_fsm_builder* b) {
    delete b;
}
cognoryta_result cognoryta_fsm_builder_add_state(cognoryta_fsm_builder* b, const cognoryta_state_desc* in) {
    return guarded([&] {
        cognoryta_state_desc d{};
        d.final_status = COGNORYTA_STATUS_SUCCESS;
        if (b == nullptr || !readDesc(in, d)) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "builder or desc is null, or struct_size is 0");
        }
        if (d.final_status < COGNORYTA_STATUS_IDLE || d.final_status > COGNORYTA_STATUS_ABORTED) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "invalid final_status");
        }
        StateDesc s;
        s.id = Name::fromHash(d.id);
        s.activity = Name::fromHash(d.activity);
        s.final = d.is_final != 0;
        s.finalStatus = static_cast<Status>(d.final_status);
        if (d.kind >= COGNORYTA_STATE_SIMPLE && d.kind <= COGNORYTA_STATE_FINAL) {
            s.kind = static_cast<StateKind>(d.kind);
        }
        s.parent = Name::fromHash(d.parent);
        s.initialChild = Name::fromHash(d.initial_child);
        s.historyDefault = Name::fromHash(d.history_default);
        void* user = d.user_data;
        auto wrap = [user](cognoryta_state_fn fn) -> StateCallback {
            if (fn == nullptr) {
                return {};
            }
            return [fn, user](TickContext& ctx) { fn(toC(ctx), user); };
        };
        s.onEnter = wrap(d.on_enter);
        s.onExit = wrap(d.on_exit);
        s.onUpdate = wrap(d.on_update);
        b->builder.state(std::move(s));
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_fsm_builder_add_transition(cognoryta_fsm_builder* b, const cognoryta_transition_desc* in) {
    return guarded([&] {
        cognoryta_transition_desc d{};
        if (b == nullptr || !readDesc(in, d)) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "builder or desc is null, or struct_size is 0");
        }
        if (d.trigger < COGNORYTA_TRIGGER_CONDITION || d.trigger > COGNORYTA_TRIGGER_COMPLETION) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "invalid trigger");
        }
        TransitionDesc t;
        t.from = Name::fromHash(d.from);
        t.to = Name::fromHash(d.to);
        t.trigger = static_cast<TransitionTrigger>(d.trigger);
        t.event = Name::fromHash(d.event);
        if (d.guard != nullptr) {
            t.guard = d.guard->condition;
        }
        t.timeout = ns(d.timeout);
        t.priority = d.priority;
        if (d.kind == COGNORYTA_TRANSITION_LOCAL) {
            t.kind = TransitionKind::Local;
        } else if (d.kind == COGNORYTA_TRANSITION_INTERNAL || d.internal != 0) {
            t.kind = TransitionKind::Internal;
        } else {
            t.kind = TransitionKind::External;
        }
        b->builder.transition(std::move(t));
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_fsm_builder_set_initial(cognoryta_fsm_builder* b, cognoryta_name state) {
    if (b == nullptr) {
        return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "builder is null");
    }
    b->builder.initial(Name::fromHash(state));
    return COGNORYTA_OK;
}
cognoryta_result cognoryta_fsm_builder_set_max_transitions(cognoryta_fsm_builder* b, uint32_t per_tick) {
    if (b == nullptr || per_tick == 0) {
        return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "builder is null or per_tick is 0");
    }
    b->builder.maxTransitionsPerTick(per_tick);
    return COGNORYTA_OK;
}
cognoryta_result cognoryta_fsm_builder_build(const cognoryta_fsm_builder* b, cognoryta_world* w,
                                             cognoryta_fsm_definition** out) {
    return guarded([&] {
        if (b == nullptr || out == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "builder or out_definition is null");
        }
        auto r = b->builder.build(w != nullptr ? &w->world->actions() : nullptr);
        if (!r) {
            return fail(r.error());
        }
        *out = new cognoryta_fsm_definition{std::move(*r)};
        return COGNORYTA_OK;
    });
}
void cognoryta_fsm_definition_destroy(cognoryta_fsm_definition* d) {
    delete d;
}

// ---- Behavior Tree ---------------------------------------------------------------------------------------------
cognoryta_result cognoryta_bt_builder_create(cognoryta_name name, cognoryta_bt_builder** out) {
    return guarded([&] {
        if (out == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "out_builder is null");
        }
        *out = new cognoryta_bt_builder{BehaviorTreeBuilder(Name::fromHash(name))};
        return COGNORYTA_OK;
    });
}
void cognoryta_bt_builder_destroy(cognoryta_bt_builder* b) {
    delete b;
}
cognoryta_result cognoryta_bt_builder_open(cognoryta_bt_builder* b, cognoryta_bt_node type, uint32_t param,
                                           uint32_t param2, int64_t duration, cognoryta_name node_name) {
    return guarded([&] {
        if (b == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "builder is null");
        }
        const Name n = Name::fromHash(node_name);
        BehaviorTreeBuilder& t = b->builder;
        switch (type) {
        case COGNORYTA_BT_SEQUENCE: t.sequence(n); break;
        case COGNORYTA_BT_SELECTOR: t.selector(n); break;
        case COGNORYTA_BT_REACTIVE_SEQUENCE: t.reactiveSequence(n); break;
        case COGNORYTA_BT_REACTIVE_SELECTOR: t.reactiveSelector(n); break;
        case COGNORYTA_BT_PARALLEL: t.parallel(param, param2, n); break;
        case COGNORYTA_BT_INVERTER: t.inverter(n); break;
        case COGNORYTA_BT_SUCCEEDER: t.succeeder(n); break;
        case COGNORYTA_BT_FAILER: t.failer(n); break;
        case COGNORYTA_BT_REPEAT: t.repeat(param, n); break;
        case COGNORYTA_BT_RETRY: t.retry(param, n); break;
        case COGNORYTA_BT_TIMEOUT: t.timeout(ns(duration), n); break;
        case COGNORYTA_BT_MEMORY_SEQUENCE: t.memorySequence(n); break;
        case COGNORYTA_BT_MEMORY_SELECTOR: t.memorySelector(n); break;
        case COGNORYTA_BT_RANDOM_SEQUENCE: t.randomSequence(n); break;
        case COGNORYTA_BT_RANDOM_SELECTOR: t.randomSelector(n); break;
        case COGNORYTA_BT_WEIGHTED_RANDOM_SELECTOR: t.weightedRandomSelector(n); break;
        case COGNORYTA_BT_PRIORITY_SELECTOR: t.prioritySelector(n); break;
        case COGNORYTA_BT_REPEAT_UNTIL_SUCCESS: t.repeatUntilSuccess(param, n); break;
        case COGNORYTA_BT_REPEAT_UNTIL_FAILURE: t.repeatUntilFailure(param, n); break;
        case COGNORYTA_BT_COOLDOWN: t.cooldown(ns(duration), n); break;
        case COGNORYTA_BT_DELAY: t.delay(ns(duration), n); break;
        case COGNORYTA_BT_RATE_LIMITER: t.rateLimiter(param, ns(duration), n); break;
        case COGNORYTA_BT_RUN_ONCE: t.runOnce(n); break;
        default: return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "invalid node type");
        }
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_bt_builder_guard(cognoryta_bt_builder* b, const cognoryta_condition* condition,
                                            cognoryta_abort_policy abort_policy, cognoryta_name node_name) {
    return guarded([&] {
        if (b == nullptr || condition == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "builder or condition is null");
        }
        if (abort_policy < COGNORYTA_ABORT_NONE || abort_policy > COGNORYTA_ABORT_BOTH) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "invalid abort policy");
        }
        b->builder.guard(condition->condition, static_cast<AbortPolicy>(abort_policy), Name::fromHash(node_name));
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_bt_builder_wait_event(cognoryta_bt_builder* b, cognoryta_name event_type, int64_t timeout,
                                                 cognoryta_name node_name) {
    return guarded([&] {
        if (b == nullptr || event_type == 0) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "builder is null or event_type is 0");
        }
        b->builder.waitEvent(Name::fromHash(event_type), ns(timeout), Name::fromHash(node_name));
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_bt_builder_set_bb(cognoryta_bt_builder* b, cognoryta_name key, const cognoryta_value* value,
                                             cognoryta_name node_name) {
    return guarded([&] {
        if (b == nullptr || key == 0 || value == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "builder, key or value is null");
        }
        auto v = toValue(value);
        if (!v) {
            return fail(v.error());
        }
        b->builder.setBlackboard(Name::fromHash(key), std::move(*v), Name::fromHash(node_name));
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_bt_builder_emit_event(cognoryta_bt_builder* b, cognoryta_name event_type,
                                                 const cognoryta_value* payload, cognoryta_name node_name) {
    return guarded([&] {
        if (b == nullptr || event_type == 0) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "builder is null or event_type is 0");
        }
        Value pv;
        if (payload != nullptr) {
            auto v = toValue(payload);
            if (!v) {
                return fail(v.error());
            }
            pv = std::move(*v);
        }
        b->builder.emitEvent(Name::fromHash(event_type), std::move(pv), Name::fromHash(node_name));
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_bt_builder_end(cognoryta_bt_builder* b) {
    return guarded([&] {
        if (b == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "builder is null");
        }
        b->builder.end(); // 짝이 맞지 않으면 build 에서 오류
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_bt_builder_action(cognoryta_bt_builder* b, cognoryta_name action, cognoryta_name node_name) {
    return guarded([&] {
        if (b == nullptr || action == 0) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "builder is null or action is 0");
        }
        b->builder.action(Name::fromHash(action), Name::fromHash(node_name));
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_bt_builder_condition(cognoryta_bt_builder* b, const cognoryta_condition* c,
                                                cognoryta_name node_name) {
    return guarded([&] {
        if (b == nullptr || c == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "builder or condition is null");
        }
        b->builder.condition(c->condition, Name::fromHash(node_name));
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_bt_builder_wait(cognoryta_bt_builder* b, int64_t duration, cognoryta_name node_name) {
    return guarded([&] {
        if (b == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "builder is null");
        }
        b->builder.wait(ns(duration), Name::fromHash(node_name));
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_bt_builder_build(const cognoryta_bt_builder* b, cognoryta_world* w,
                                            cognoryta_bt_definition** out) {
    return guarded([&] {
        if (b == nullptr || w == nullptr || out == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "builder, world or out_definition is null");
        }
        auto r = b->builder.build(w->world->actions());
        if (!r) {
            return fail(r.error());
        }
        *out = new cognoryta_bt_definition{std::move(*r)};
        return COGNORYTA_OK;
    });
}
void cognoryta_bt_definition_destroy(cognoryta_bt_definition* d) {
    delete d;
}
uint32_t cognoryta_bt_definition_node_count(const cognoryta_bt_definition* d) {
    return d != nullptr ? static_cast<uint32_t>(d->definition->nodes().size()) : 0;
}
cognoryta_result cognoryta_bt_definition_json(const cognoryta_bt_definition* d, char* buffer, size_t capacity,
                                              size_t* written) {
    return guarded([&] {
        if (d == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "definition is null");
        }
        return writeString(d->definition->toJson(), buffer, capacity, written);
    });
}

// ---- 그룹 · Agent -----------------------------------------------------------------------------------------------
cognoryta_result cognoryta_group_create(cognoryta_world* w, cognoryta_name name, cognoryta_group_id* out) {
    return guarded([&] {
        if (w == nullptr || out == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world or out_group is null");
        }
        auto g = w->world->createGroup(Name::fromHash(name));
        if (!g) {
            return fail(g.error());
        }
        *out = g->toU64();
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_group_destroy(cognoryta_world* w, cognoryta_group_id g) {
    return guarded([&] {
        if (w == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world is null");
        }
        return check(w->world->destroyGroup(groupOf(g)));
    });
}
cognoryta_blackboard* cognoryta_group_blackboard(cognoryta_world* w, cognoryta_group_id g) {
    return w != nullptr ? toC(w->world->groupBlackboard(groupOf(g))) : nullptr;
}

cognoryta_result cognoryta_agent_create(cognoryta_world* w, const cognoryta_agent_desc* in,
                                        const cognoryta_fsm_definition* fsm, const cognoryta_bt_definition* bt,
                                        cognoryta_agent_id* out) {
    return guarded([&] {
        if (w == nullptr || out == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world or out_agent is null");
        }
        if (fsm != nullptr && bt != nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "give either an FSM or a BT definition, not both");
        }
        cognoryta_agent_desc d{};
        if (in != nullptr && !readDesc(in, d)) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "struct_size is 0");
        }
        AgentDesc a;
        a.type = Name::fromHash(d.type);
        a.group = groupOf(d.group);
        a.priority = d.priority;
        a.updateInterval = ns(d.update_interval);
        if (d.max_steps_per_tick != 0) {
            a.maxStepsPerTick = d.max_steps_per_tick;
        }
        if (d.inbox_capacity != 0) {
            a.inboxCapacity = d.inbox_capacity;
        }
        a.affinity = (d.flags & COGNORYTA_AGENT_CALLER_THREAD) != 0 ? AgentAffinity::CallerThread : AgentAffinity::Any;
        a.localBlackboard = (d.flags & COGNORYTA_AGENT_SHARED_BLACKBOARD) == 0;
        a.restartOnCompletion = (d.flags & COGNORYTA_AGENT_RESTART_ON_COMPLETION) != 0;
        a.staggerFirstUpdate = (d.flags & COGNORYTA_AGENT_NO_STAGGER) == 0;
        a.wakeOnEvent = (d.flags & COGNORYTA_AGENT_NO_WAKE_ON_EVENT) == 0;
        a.userData = d.user_data;
        auto id = w->world->createAgent(a, makeBehavior(*w->world, fsm, bt));
        if (!id) {
            return fail(id.error());
        }
        *out = id->toU64();
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_agent_destroy(cognoryta_world* w, cognoryta_agent_id a) {
    return guarded([&] {
        if (w == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world is null");
        }
        return check(w->world->destroyAgent(agentOf(a)));
    });
}
cognoryta_bool cognoryta_agent_alive(const cognoryta_world* w, cognoryta_agent_id a) {
    return w != nullptr && a != 0 && w->world->alive(agentOf(a)) ? 1 : 0;
}
cognoryta_result cognoryta_agent_set_fsm(cognoryta_world* w, cognoryta_agent_id a, const cognoryta_fsm_definition* fsm) {
    return guarded([&] {
        if (w == nullptr || fsm == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world or definition is null");
        }
        return check(w->world->setBehavior(agentOf(a), makeBehavior(*w->world, fsm, nullptr)));
    });
}
cognoryta_result cognoryta_agent_set_bt(cognoryta_world* w, cognoryta_agent_id a, const cognoryta_bt_definition* bt) {
    return guarded([&] {
        if (w == nullptr || bt == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world or definition is null");
        }
        return check(w->world->setBehavior(agentOf(a), makeBehavior(*w->world, nullptr, bt)));
    });
}

#define COGNORYTA_AGENT_OP(fn, call)                                                                                   \
    cognoryta_result fn(cognoryta_world* w, cognoryta_agent_id a) {                                                    \
        return guarded([&] {                                                                                          \
            if (w == nullptr) {                                                                                       \
                return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world is null");                                       \
            }                                                                                                         \
            return check(w->world->call(agentOf(a)));                                                                 \
        });                                                                                                           \
    }
COGNORYTA_AGENT_OP(cognoryta_agent_suspend, suspend)
COGNORYTA_AGENT_OP(cognoryta_agent_resume, resume)
COGNORYTA_AGENT_OP(cognoryta_agent_cancel, cancel)
COGNORYTA_AGENT_OP(cognoryta_agent_restart, restart)
#undef COGNORYTA_AGENT_OP

cognoryta_result cognoryta_agent_set_priority(cognoryta_world* w, cognoryta_agent_id a, int32_t priority) {
    return guarded([&] {
        if (w == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world is null");
        }
        return check(w->world->setPriority(agentOf(a), priority));
    });
}
cognoryta_result cognoryta_agent_set_update_interval(cognoryta_world* w, cognoryta_agent_id a, int64_t interval) {
    return guarded([&] {
        if (w == nullptr || interval < 0) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world is null or interval < 0");
        }
        return check(w->world->setUpdateInterval(agentOf(a), ns(interval)));
    });
}
cognoryta_result cognoryta_agent_get_info(const cognoryta_world* w, cognoryta_agent_id a, cognoryta_agent_info* out) {
    return guarded([&] {
        if (w == nullptr || out == nullptr || out->struct_size == 0) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world or out_info is null, or struct_size is 0");
        }
        auto i = w->world->info(agentOf(a));
        if (!i) {
            return fail(i.error());
        }
        cognoryta_agent_info r{};
        r.struct_size = sizeof(r);
        r.state = static_cast<cognoryta_agent_state>(i->state);
        r.type = i->type.hash();
        r.group = i->group.valid() ? i->group.toU64() : 0;
        r.last_status = toC(i->lastStatus);
        r.priority = i->priority;
        r.update_interval = i->updateInterval.count();
        r.next_update = i->nextUpdate.count();
        r.last_update = i->lastUpdate.count();
        r.tick_count = i->tickCount;
        r.dropped_events = i->droppedEvents;
        r.last_steps_used = i->lastStepsUsed;
        r.enabled = i->enabled ? 1 : 0;
        r.user_data = i->userData;
        writeOut(r, out);
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_agent_get_state(const cognoryta_world* w, cognoryta_agent_id a, cognoryta_agent_state* out) {
    return guarded([&] {
        if (w == nullptr || out == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world or out_state is null");
        }
        auto s = w->world->state(agentOf(a));
        if (!s) {
            return fail(s.error());
        }
        *out = static_cast<cognoryta_agent_state>(*s);
        return COGNORYTA_OK;
    });
}
cognoryta_blackboard* cognoryta_agent_blackboard(cognoryta_world* w, cognoryta_agent_id a) {
    return w != nullptr ? toC(w->world->blackboard(agentOf(a))) : nullptr;
}
cognoryta_result cognoryta_agent_fsm_state(const cognoryta_world* w, cognoryta_agent_id a, cognoryta_name* out) {
    return guarded([&] {
        if (w == nullptr || out == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world or out_state is null");
        }
        Behavior* b = w->world->behavior(agentOf(a));
        if (b == nullptr) {
            return fail(COGNORYTA_ERROR_NOT_FOUND, "agent not found or has no behavior");
        }
        auto* fsm = dynamic_cast<StateMachine*>(b);
        if (fsm == nullptr) {
            return fail(COGNORYTA_ERROR_UNSUPPORTED, "agent behavior is not a state machine");
        }
        *out = fsm->currentState().hash();
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_agent_bt_node_status(const cognoryta_world* w, cognoryta_agent_id a, uint32_t node,
                                                cognoryta_status* out) {
    return guarded([&] {
        if (w == nullptr || out == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world or out_status is null");
        }
        Behavior* b = w->world->behavior(agentOf(a));
        if (b == nullptr) {
            return fail(COGNORYTA_ERROR_NOT_FOUND, "agent not found or has no behavior");
        }
        auto* bt = dynamic_cast<BehaviorTree*>(b);
        if (bt == nullptr) {
            return fail(COGNORYTA_ERROR_UNSUPPORTED, "agent behavior is not a behavior tree");
        }
        if (node >= bt->definition().nodes().size()) {
            return fail(COGNORYTA_ERROR_OUT_OF_RANGE, "node index out of range");
        }
        *out = toC(bt->nodeStatus(node));
        return COGNORYTA_OK;
    });
}

// ---- 이벤트 -----------------------------------------------------------------------------------------------------
cognoryta_result cognoryta_agent_send_event(cognoryta_world* w, cognoryta_agent_id a, const cognoryta_event_desc* in) {
    return guarded([&] {
        if (w == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world is null");
        }
        auto e = toEvent(in);
        if (!e) {
            return fail(e.error());
        }
        return check(w->world->sendEvent(agentOf(a), std::move(*e)));
    });
}
cognoryta_result cognoryta_world_broadcast(cognoryta_world* w, const cognoryta_event_desc* in, cognoryta_group_id g,
                                           uint64_t* delivered) {
    return guarded([&] {
        if (w == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world is null");
        }
        auto e = toEvent(in);
        if (!e) {
            return fail(e.error());
        }
        const usize n = w->world->broadcast(*e, groupOf(g));
        if (delivered != nullptr) {
            *delivered = n;
        }
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_world_enqueue_event(cognoryta_world* w, const cognoryta_event_desc* in, int64_t delay,
                                               uint64_t* out_sequence) {
    return guarded([&] {
        if (w == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world is null");
        }
        auto e = toEvent(in);
        if (!e) {
            return fail(e.error());
        }
        auto seq = w->world->events().enqueue(std::move(*e), ns(delay));
        if (!seq) {
            return fail(seq.error());
        }
        if (out_sequence != nullptr) {
            *out_sequence = *seq;
        }
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_world_cancel_event(cognoryta_world* w, uint64_t sequence) {
    return guarded([&] {
        if (w == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world is null");
        }
        return w->world->events().cancel(sequence) ? COGNORYTA_OK
                                                   : fail(COGNORYTA_ERROR_NOT_FOUND, "event not pending");
    });
}

// ---- Scheduler -------------------------------------------------------------------------------------------------
cognoryta_result cognoryta_scheduler_create(cognoryta_world* w, const cognoryta_scheduler_desc* in,
                                            cognoryta_scheduler** out) {
    return guarded([&] {
        if (w == nullptr || out == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world or out_scheduler is null");
        }
        cognoryta_scheduler_desc d{};
        if (in != nullptr && !readDesc(in, d)) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "struct_size is 0");
        }
        SchedulerConfig c;
        c.workerThreads = d.worker_threads;
        c.asyncWorkerThreads = d.async_worker_threads;
        if (d.min_agents_per_job != 0) {
            c.minAgentsPerJob = d.min_agents_per_job;
        }
        c.deterministic = d.deterministic != 0;
        c.maxAgentsPerUpdate = d.max_agents_per_update;
        c.frameTimeBudget = ns(std::max<int64_t>(0, d.frame_time_budget));
        if (d.max_events_per_update != 0) {
            c.maxEventsPerUpdate = d.max_events_per_update;
        }
        auto s = std::make_unique<cognoryta_scheduler>();
        s->world = w->world;
        s->scheduler = std::make_unique<Scheduler>(*s->world, c);
        *out = s.release();
        return COGNORYTA_OK;
    });
}
void cognoryta_scheduler_destroy(cognoryta_scheduler* s) {
    if (s != nullptr) {
        s->scheduler.reset(); // World 보다 먼저 (비동기 작업을 기다린다)
        delete s;
    }
}
cognoryta_result cognoryta_scheduler_update(cognoryta_scheduler* s, int64_t dt, cognoryta_update_stats* out) {
    return guarded([&] {
        if (s == nullptr || dt < 0) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "scheduler is null or dt < 0");
        }
        const UpdateStats st = s->scheduler->update(ns(dt));
        if (out != nullptr && out->struct_size != 0) {
            cognoryta_update_stats r{};
            r.struct_size = sizeof(r);
            r.due_agents = st.dueAgents;
            r.updated_agents = st.updatedAgents;
            r.deferred_agents = st.deferredAgents;
            r.completed_agents = st.completedAgents;
            r.failed_agents = st.failedAgents;
            r.budget_exhausted = st.budgetExhausted;
            r.events_dispatched = st.eventsDispatched;
            r.commands_applied = st.commandsApplied;
            r.command_errors = st.commandErrors;
            r.destroyed_agents = st.destroyedAgents;
            r.frame = st.frame;
            r.elapsed_ns = st.elapsedNs;
            writeOut(r, out);
        }
        return COGNORYTA_OK;
    });
}
uint64_t cognoryta_scheduler_latency(const cognoryta_scheduler* s, double q) {
    return s != nullptr ? s->scheduler->latency().percentile(std::clamp(q, 0.0, 1.0)) : 0;
}

// ---- 추적 -------------------------------------------------------------------------------------------------------
cognoryta_result cognoryta_world_enable_trace(cognoryta_world* w, uint32_t capacity) {
    return guarded([&] {
        if (w == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world is null");
        }
        w->world->enableTrace(capacity);
        return COGNORYTA_OK;
    });
}
cognoryta_result cognoryta_world_trace_json(const cognoryta_world* w, char* buffer, size_t capacity, size_t* written) {
    return guarded([&] {
        if (w == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world is null");
        }
        TraceBuffer* t = w->world->trace();
        return writeString(t != nullptr ? t->exportJson() : std::string("[]"), buffer, capacity, written);
    });
}
uint64_t cognoryta_world_trace_count(const cognoryta_world* w) {
    if (w == nullptr || w->world->trace() == nullptr) {
        return 0;
    }
    return w->world->trace()->size();
}
void cognoryta_world_trace_clear(cognoryta_world* w) {
    if (w != nullptr && w->world->trace() != nullptr) {
        w->world->trace()->clear();
    }
}

// ---- v0.2 확장: HFSM · Stack FSM · Hot Reload · Serialization · Event 구독 · Debug Snapshot · Stats -------------

cognoryta_result cognoryta_agent_fsm_active_states(const cognoryta_world* w, cognoryta_agent_id agent,
                                                   cognoryta_name* out_states, size_t capacity, size_t* out_count) {
    return guarded([&] {
        if (w == nullptr || agent == 0) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world is null or agent is 0");
        }
        Behavior* beh = const_cast<World*>(w->world.get())->behavior(AgentId::fromU64(agent));
        if (beh == nullptr) {
            return fail(COGNORYTA_ERROR_NOT_FOUND, "agent or behavior not found");
        }
        auto* fsm = dynamic_cast<StateMachine*>(beh);
        if (fsm == nullptr) {
            return fail(COGNORYTA_ERROR_UNSUPPORTED, "agent behavior is not a StateMachine");
        }
        const std::vector<Name> active = fsm->activeStates();
        if (out_count != nullptr) {
            *out_count = active.size();
        }
        if (out_states == nullptr || capacity < active.size()) {
            return COGNORYTA_ERROR_BUFFER_TOO_SMALL;
        }
        for (usize i = 0; i < active.size(); ++i) {
            out_states[i] = active[i].hash();
        }
        return COGNORYTA_OK;
    });
}

cognoryta_result cognoryta_agent_set_stack_fsm(cognoryta_world* w, cognoryta_agent_id agent,
                                               const cognoryta_fsm_definition* fsm, uint32_t max_depth) {
    return guarded([&] {
        if (w == nullptr || agent == 0 || fsm == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world, agent or fsm is null");
        }
        auto s = std::make_unique<StackStateMachine>(fsm->definition, w->world->actionsShared(),
                                                     max_depth == 0 ? StackStateMachine::kDefaultMaxDepth : max_depth);
        return check(w->world->setBehavior(AgentId::fromU64(agent), std::move(s)));
    });
}

cognoryta_result cognoryta_agent_stack_push(cognoryta_world* w, cognoryta_agent_id agent, cognoryta_name state) {
    return guarded([&] {
        if (w == nullptr || agent == 0) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world is null or agent is 0");
        }
        auto* sm = dynamic_cast<StackStateMachine*>(w->world->behavior(AgentId::fromU64(agent)));
        if (sm == nullptr) {
            return fail(COGNORYTA_ERROR_UNSUPPORTED, "agent behavior is not a StackStateMachine");
        }
        TickContext ctx;
        ctx.agent = agent;
        ctx.blackboard = w->world->blackboard(AgentId::fromU64(agent));
        ctx.now = w->world->now();
        ctx.frame = w->world->frame();
        ctx.trace = w->world->trace();
        return check(sm->pushState(ctx, Name::fromHash(state)));
    });
}

cognoryta_result cognoryta_agent_stack_pop(cognoryta_world* w, cognoryta_agent_id agent) {
    return guarded([&] {
        if (w == nullptr || agent == 0) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world is null or agent is 0");
        }
        auto* sm = dynamic_cast<StackStateMachine*>(w->world->behavior(AgentId::fromU64(agent)));
        if (sm == nullptr) {
            return fail(COGNORYTA_ERROR_UNSUPPORTED, "agent behavior is not a StackStateMachine");
        }
        TickContext ctx;
        ctx.agent = agent;
        ctx.blackboard = w->world->blackboard(AgentId::fromU64(agent));
        ctx.now = w->world->now();
        ctx.frame = w->world->frame();
        ctx.trace = w->world->trace();
        return check(sm->popState(ctx));
    });
}

cognoryta_result cognoryta_agent_stack_replace(cognoryta_world* w, cognoryta_agent_id agent, cognoryta_name state) {
    return guarded([&] {
        if (w == nullptr || agent == 0) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world is null or agent is 0");
        }
        auto* sm = dynamic_cast<StackStateMachine*>(w->world->behavior(AgentId::fromU64(agent)));
        if (sm == nullptr) {
            return fail(COGNORYTA_ERROR_UNSUPPORTED, "agent behavior is not a StackStateMachine");
        }
        TickContext ctx;
        ctx.agent = agent;
        ctx.blackboard = w->world->blackboard(AgentId::fromU64(agent));
        ctx.now = w->world->now();
        ctx.frame = w->world->frame();
        ctx.trace = w->world->trace();
        return check(sm->replaceState(ctx, Name::fromHash(state)));
    });
}

cognoryta_result cognoryta_agent_stack_peek(const cognoryta_world* w, cognoryta_agent_id agent,
                                            cognoryta_name* out_state) {
    return guarded([&] {
        if (w == nullptr || agent == 0 || out_state == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "invalid argument");
        }
        auto* sm = dynamic_cast<StackStateMachine*>(const_cast<World*>(w->world.get())->behavior(AgentId::fromU64(agent)));
        if (sm == nullptr) {
            return fail(COGNORYTA_ERROR_UNSUPPORTED, "agent behavior is not a StackStateMachine");
        }
        *out_state = sm->peekState().hash();
        return COGNORYTA_OK;
    });
}

uint32_t cognoryta_agent_stack_depth(const cognoryta_world* w, cognoryta_agent_id agent) {
    return guardedValue<uint32_t>(0, [&]() -> uint32_t {
        if (w == nullptr || agent == 0) {
            return 0;
        }
        auto* sm = dynamic_cast<StackStateMachine*>(const_cast<World*>(w->world.get())->behavior(AgentId::fromU64(agent)));
        return sm != nullptr ? sm->depth() : 0;
    });
}

cognoryta_result cognoryta_agent_reload_fsm(cognoryta_world* w, cognoryta_agent_id agent,
                                            const cognoryta_fsm_definition* new_def,
                                            cognoryta_hot_reload_policy policy) {
    return guarded([&] {
        if (w == nullptr || agent == 0 || new_def == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "invalid argument");
        }
        if (policy < COGNORYTA_RELOAD_RESTART || policy > COGNORYTA_RELOAD_CANCEL_AND_RESTART) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "invalid hot reload policy");
        }
        auto* fsm = dynamic_cast<StateMachine*>(w->world->behavior(AgentId::fromU64(agent)));
        if (fsm == nullptr) {
            return fail(COGNORYTA_ERROR_UNSUPPORTED, "agent behavior is not a StateMachine");
        }
        TickContext ctx;
        ctx.agent = agent;
        ctx.blackboard = w->world->blackboard(AgentId::fromU64(agent));
        ctx.now = w->world->now();
        ctx.frame = w->world->frame();
        return check(fsm->reload(new_def->definition, static_cast<HotReloadPolicy>(policy), &ctx));
    });
}

cognoryta_result cognoryta_agent_reload_bt(cognoryta_world* w, cognoryta_agent_id agent,
                                           const cognoryta_bt_definition* new_def,
                                           cognoryta_hot_reload_policy policy) {
    return guarded([&] {
        if (w == nullptr || agent == 0 || new_def == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "invalid argument");
        }
        if (policy < COGNORYTA_RELOAD_RESTART || policy > COGNORYTA_RELOAD_CANCEL_AND_RESTART) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "invalid hot reload policy");
        }
        auto* bt = dynamic_cast<BehaviorTree*>(w->world->behavior(AgentId::fromU64(agent)));
        if (bt == nullptr) {
            return fail(COGNORYTA_ERROR_UNSUPPORTED, "agent behavior is not a BehaviorTree");
        }
        TickContext ctx;
        ctx.agent = agent;
        ctx.blackboard = w->world->blackboard(AgentId::fromU64(agent));
        ctx.now = w->world->now();
        ctx.frame = w->world->frame();
        return check(bt->reload(new_def->definition, static_cast<HotReloadPolicy>(policy), &ctx));
    });
}

cognoryta_result cognoryta_fsm_serialize_binary(const cognoryta_fsm_definition* def, uint8_t* buffer, size_t capacity,
                                                size_t* out_written) {
    return guarded([&] {
        if (def == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "definition is null");
        }
        auto r = serializeStateMachineBinary(*def->definition);
        if (!r) {
            return fail(r.error());
        }
        if (out_written != nullptr) {
            *out_written = r->size();
        }
        if (buffer == nullptr || capacity < r->size()) {
            return COGNORYTA_ERROR_BUFFER_TOO_SMALL;
        }
        std::memcpy(buffer, r->data(), r->size());
        return COGNORYTA_OK;
    });
}

cognoryta_result cognoryta_fsm_deserialize_binary(const uint8_t* data, size_t size, cognoryta_world* w,
                                                  cognoryta_fsm_definition** out_def) {
    return guarded([&] {
        if (data == nullptr || size == 0 || out_def == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "invalid argument");
        }
        DeserializationContext dctx;
        dctx.actions = w != nullptr ? &w->world->actions() : nullptr;
        auto r = deserializeStateMachineBinary(std::span<const u8>(data, size), dctx);
        if (!r) {
            return fail(r.error());
        }
        *out_def = new cognoryta_fsm_definition{std::move(*r)};
        return COGNORYTA_OK;
    });
}

cognoryta_result cognoryta_fsm_serialize_json(const cognoryta_fsm_definition* def, char* buffer, size_t capacity,
                                              size_t* out_written) {
    return guarded([&] {
        if (def == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "definition is null");
        }
        auto r = serializeStateMachineJson(*def->definition);
        if (!r) {
            return fail(r.error());
        }
        return writeString(*r, buffer, capacity, out_written);
    });
}

cognoryta_result cognoryta_fsm_deserialize_json(const char* json, size_t length, cognoryta_world* w,
                                                cognoryta_fsm_definition** out_def) {
    return guarded([&] {
        if (json == nullptr || out_def == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "invalid argument");
        }
        const usize len = (length == SIZE_MAX) ? std::strlen(json) : length;
        DeserializationContext dctx;
        dctx.actions = w != nullptr ? &w->world->actions() : nullptr;
        auto r = deserializeStateMachineJson(std::string_view(json, len), dctx);
        if (!r) {
            return fail(r.error());
        }
        *out_def = new cognoryta_fsm_definition{std::move(*r)};
        return COGNORYTA_OK;
    });
}

cognoryta_result cognoryta_bt_serialize_binary(const cognoryta_bt_definition* def, uint8_t* buffer, size_t capacity,
                                               size_t* out_written) {
    return guarded([&] {
        if (def == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "definition is null");
        }
        auto r = serializeBehaviorTreeBinary(*def->definition);
        if (!r) {
            return fail(r.error());
        }
        if (out_written != nullptr) {
            *out_written = r->size();
        }
        if (buffer == nullptr || capacity < r->size()) {
            return COGNORYTA_ERROR_BUFFER_TOO_SMALL;
        }
        std::memcpy(buffer, r->data(), r->size());
        return COGNORYTA_OK;
    });
}

cognoryta_result cognoryta_bt_deserialize_binary(const uint8_t* data, size_t size, cognoryta_world* w,
                                                 cognoryta_bt_definition** out_def) {
    return guarded([&] {
        if (data == nullptr || size == 0 || w == nullptr || out_def == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "invalid argument");
        }
        DeserializationContext dctx;
        dctx.actions = &w->world->actions();
        auto r = deserializeBehaviorTreeBinary(std::span<const u8>(data, size), dctx);
        if (!r) {
            return fail(r.error());
        }
        *out_def = new cognoryta_bt_definition{std::move(*r)};
        return COGNORYTA_OK;
    });
}

cognoryta_result cognoryta_bt_serialize_json(const cognoryta_bt_definition* def, char* buffer, size_t capacity,
                                             size_t* out_written) {
    return guarded([&] {
        if (def == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "definition is null");
        }
        auto r = serializeBehaviorTreeJson(*def->definition);
        if (!r) {
            return fail(r.error());
        }
        return writeString(*r, buffer, capacity, out_written);
    });
}

cognoryta_result cognoryta_bt_deserialize_json(const char* json, size_t length, cognoryta_world* w,
                                               cognoryta_bt_definition** out_def) {
    return guarded([&] {
        if (json == nullptr || w == nullptr || out_def == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "invalid argument");
        }
        const usize len = (length == SIZE_MAX) ? std::strlen(json) : length;
        DeserializationContext dctx;
        dctx.actions = &w->world->actions();
        auto r = deserializeBehaviorTreeJson(std::string_view(json, len), dctx);
        if (!r) {
            return fail(r.error());
        }
        *out_def = new cognoryta_bt_definition{std::move(*r)};
        return COGNORYTA_OK;
    });
}

cognoryta_result cognoryta_world_subscribe_event(cognoryta_world* w, cognoryta_name event_type,
                                                 cognoryta_event_cb callback, void* user_data,
                                                 cognoryta_release_fn release, uint64_t* out_sub_id) {
    return guarded([&] {
        if (w == nullptr || callback == nullptr || out_sub_id == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "invalid argument");
        }
        auto user = std::make_shared<UserData>(user_data, release);
        const SubscriptionId id = w->world->events().subscribe(
            Name::fromHash(event_type), [callback, user](const Event& e) {
                cognoryta_value pv{};
                (void)fromValue(e.payload, &pv);
                callback(e.type.hash(), &pv, e.target, e.source, user->data);
            });
        *out_sub_id = id;
        return COGNORYTA_OK;
    });
}

cognoryta_result cognoryta_world_unsubscribe_event(cognoryta_world* w, uint64_t sub_id) {
    return guarded([&] {
        if (w == nullptr || sub_id == 0) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "invalid argument");
        }
        return w->world->events().unsubscribe(sub_id) ? COGNORYTA_OK
                                                      : fail(COGNORYTA_ERROR_NOT_FOUND, "subscription not found");
    });
}

cognoryta_result cognoryta_world_debug_snapshot_json(const cognoryta_world* w, char* buffer, size_t capacity,
                                                     size_t* out_written) {
    return guarded([&] {
        if (w == nullptr) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "world is null");
        }
        return writeString(w->world->debugSnapshotJson(), buffer, capacity, out_written);
    });
}

cognoryta_result cognoryta_scheduler_get_stats(const cognoryta_scheduler* s, cognoryta_runtime_stats* out_stats) {
    return guarded([&] {
        if (s == nullptr || out_stats == nullptr || out_stats->struct_size == 0) {
            return fail(COGNORYTA_ERROR_INVALID_ARGUMENT, "scheduler or out_stats is null");
        }
        const SchedulerStats& st = s->scheduler->stats();
        cognoryta_runtime_stats r{};
        r.struct_size = sizeof(r);
        r.worker_count = s->scheduler->workerCount();
        r.total_updates = st.updates;
        r.total_agent_ticks = st.agentTicks;
        r.total_budget_exhausted = st.totalBudgetExhausted;
        r.total_deferred_agents = st.totalDeferredAgents;
        r.total_events_dispatched = st.totalEventsDispatched;
        r.update_mean_ns = static_cast<uint64_t>(st.update.meanNs());
        r.update_max_ns = st.update.maxNs;
        writeOut(r, out_stats);
        return COGNORYTA_OK;
    });
}

} // extern "C"
