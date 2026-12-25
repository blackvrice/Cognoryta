#pragma once
// Blackboard — Agent 와 의사결정 모듈이 상태를 나누는 키-값 저장소 (Core 타깃).
//
//   inline constexpr Key<f64> kHealth{"health"};
//   auto global = std::make_shared<Blackboard>();
//   Blackboard local(global);                        // 계층: 못 찾으면 부모 (Shared · Global) 를 찾는다
//   local.declare(kHealth, 100.0);                   // 스키마: 타입 고정 + 기본값
//   local.set(kHealth, 42.0);                         // 타입이 다르면 ValidationFailed
//   f64 h = local.getOr(kHealth, 0.0);
//   auto id = local.subscribe(kHealth.name, [](const BlackboardChange& c) { ... });
//   Blackboard::Batch b; b.set(kHealth.name, 10.0); b.remove("target"_n);
//   local.apply(std::move(b));                        // 전부 검증 후 한꺼번에 적용 (실패하면 아무것도 안 바뀜)
//   BlackboardSnapshot snap = local.snapshot();      // 불변 사본 — 다른 스레드에서 읽어도 된다
//
// 범위 (Scope): 쓰기는 항상 자기 저장소 (Local) 에 한다. 읽기는 Local → 부모 → 조부모 ... 순.
//   Agent Local → Group (Shared) → World (Global) 계층은 Agent 모듈이 만든다.
// 값 유효기간: set(..., ttl) 로 만료 시각을 준다. setTime(now) 이후 만료된 항목은 보이지 않고 purgeExpired() 가 지운다.
// Revision: 쓰기마다 저장소 revision 이 1 늘고 항목은 그 값을 기억한다 (값 변경 감지 · 캐시 무효화).
// 권한: setReadOnly(key) 후 쓰기는 PermissionDenied.
//
// 스레드 안전
//   - Concurrency::SingleThread (기본): 한 스레드만 쓴다. 쓰는 스레드가 없으면 여러 스레드가 동시에 읽어도 된다.
//   - Concurrency::Synchronized: 모든 연산이 내부 shared_mutex 로 보호된다 (find() 포인터 API 는 쓰지 않는다 — 다른
//     스레드의 쓰기가 포인터를 무효화한다. get() 은 값을 복사해 안전하다).
//   - 병렬 Agent 갱신 중 공유 Blackboard 쓰기는 TickContext::commands (지연 쓰기) 로 한다 — 갱신 뒤 순서대로 적용된다.
//   - 변경 알림 콜백은 잠금 밖에서, 쓰기를 한 스레드에서 호출된다.

#include <functional>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <shared_mutex>
#include <span>
#include <string>
#include <vector>

#include <cognoryta/core/Name.hpp>
#include <cognoryta/core/Types.hpp>
#include <cognoryta/value/Value.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

enum class BlackboardScope : u8 { Local = 0, Subtree, Tree, Agent, Group, Global };
[[nodiscard]] const char* blackboardScopeName(BlackboardScope scope) noexcept;

enum class ChangeKind : u8 { Set = 0, Removed, Expired, Restored };

struct KeySchema {
    Name key;
    ValueType type = ValueType::None;
    Value defaultValue;
    bool readOnly = false;
};

struct BlackboardChange {
    Name key;
    ChangeKind kind = ChangeKind::Set;
    const Value* previous = nullptr; // 없으면 nullptr (콜백 안에서만 유효)
    const Value* current = nullptr;  // Removed · Expired 면 nullptr
    u64 revision = 0;
};

struct BlackboardEntry {
    Name key;
    Value value;
    u64 revision = 0;
    Duration expiresAt = Duration::max(); // max = 만료 없음
    bool readOnly = false;
};

// 불변 스냅샷 (로컬 항목만, 키 순서). 복사가 싸다 (shared_ptr).
class BlackboardSnapshot {
public:
    BlackboardSnapshot() = default;
    [[nodiscard]] std::span<const BlackboardEntry> entries() const noexcept;
    [[nodiscard]] const Value* find(Name key) const noexcept;
    [[nodiscard]] bool has(Name key) const noexcept { return find(key) != nullptr; }
    template <class T>
    [[nodiscard]] std::optional<T> get(const Key<T>& key) const {
        if (const Value* v = find(key.name)) {
            if (const T* p = v->template get<T>()) {
                return *p;
            }
        }
        return std::nullopt;
    }
    [[nodiscard]] u64 revision() const noexcept { return m_revision; }
    [[nodiscard]] usize size() const noexcept { return m_entries ? m_entries->size() : 0; }

private:
    friend class Blackboard;
    std::shared_ptr<const std::vector<BlackboardEntry>> m_entries;
    u64 m_revision = 0;
};

using ListenerId = u64;

class Blackboard {
public:
    enum class Concurrency : u8 { SingleThread = 0, Synchronized };

    struct SetOptions {
        Duration ttl{0}; // 0 = 만료 없음
    };
    // SetOptions 를 받는 함수에는 기본 인수 (= {}) 대신 인수 없는 오버로드를 둔다 — 감싸는 클래스 안에서 중첩 집합체의 기본 멤버
    // 초기화를 기본 인수로 쓰면 GCC · Clang 이 거부한다 (CWG 1397). 기본 인수를 지워도 기존 함수의 맹글 이름은 같다.

    // 여러 쓰기를 모아 한 번에 적용 (전부 검증 → 전부 적용 → 알림)
    class Batch {
    public:
        Batch& set(Name key, Value value, SetOptions options);
        Batch& set(Name key, Value value) { return set(key, std::move(value), SetOptions{}); }
        template <class T>
        Batch& set(const Key<T>& key, std::type_identity_t<T> value, SetOptions options) {
            return set(key.name, Value(std::move(value)), options);
        }
        template <class T>
        Batch& set(const Key<T>& key, std::type_identity_t<T> value) {
            return set(key.name, Value(std::move(value)), SetOptions{});
        }
        Batch& remove(Name key);
        [[nodiscard]] usize size() const noexcept { return m_ops.size(); }

    private:
        friend class Blackboard;
        struct Op {
            Name key;
            Value value;
            SetOptions options;
            bool remove = false;
        };
        std::vector<Op> m_ops;
    };

    explicit Blackboard(std::shared_ptr<Blackboard> parent = nullptr, Concurrency concurrency = Concurrency::SingleThread);
    ~Blackboard();
    Blackboard(const Blackboard&) = delete;
    Blackboard& operator=(const Blackboard&) = delete;

    [[nodiscard]] Blackboard* parent() const noexcept { return m_parent.get(); }
    [[nodiscard]] const std::shared_ptr<Blackboard>& parentShared() const noexcept { return m_parent; }
    [[nodiscard]] Concurrency concurrency() const noexcept { return m_concurrency; }
    [[nodiscard]] BlackboardScope scope() const noexcept { return m_scope; }
    void setScope(BlackboardScope scope) noexcept { m_scope = scope; }

    // --- 스키마 ---
    // 키의 타입을 고정하고 기본값을 준다 (기본값이 None 이 아니면 타입이 같아야 한다). 이미 다른 타입으로 선언됐으면 AlreadyExists.
    VoidResult declare(Name key, ValueType type, Value defaultValue = {});
    template <class T>
    VoidResult declare(const Key<T>& key, std::type_identity_t<T> defaultValue) {
        return declare(key.name, Key<T>::type, Value(std::move(defaultValue)));
    }
    template <class T>
    VoidResult declare(const Key<T>& key) {
        return declare(key.name, Key<T>::type, Value{});
    }
    [[nodiscard]] std::optional<ValueType> declaredType(Name key) const;
    [[nodiscard]] std::vector<KeySchema> schema() const;
    // 선언된 기본값으로 초기 상태 복원 (미선언 로컬 키는 제거, 스키마 · 리스너 유지)
    void resetToDefaults();

    // --- Dirty 추적 ---
    [[nodiscard]] std::vector<Name> dirtyKeys() const;
    [[nodiscard]] bool isDirty(Name key) const;
    void clearDirty();

    // --- 쓰기 (로컬) ---
    VoidResult set(Name key, Value value, SetOptions options);
    VoidResult set(Name key, Value value) { return set(key, std::move(value), SetOptions{}); }
    template <class T>
    VoidResult set(const Key<T>& key, std::type_identity_t<T> value, SetOptions options) {
        return set(key.name, Value(std::move(value)), options);
    }
    template <class T>
    VoidResult set(const Key<T>& key, std::type_identity_t<T> value) {
        return set(key.name, Value(std::move(value)), SetOptions{});
    }
    // 현재 값 (로컬) 이 expected 와 같을 때만 쓴다. 다르면 ValidationFailed. 없는 키는 expected 가 None 일 때 같다고 본다.
    VoidResult compareAndSet(Name key, const Value& expected, Value desired, SetOptions options);
    VoidResult compareAndSet(Name key, const Value& expected, Value desired) {
        return compareAndSet(key, expected, std::move(desired), SetOptions{});
    }
    bool remove(Name key);
    void clear();
    VoidResult apply(Batch batch);
    VoidResult setReadOnly(Name key, bool readOnly);

    // --- 읽기 (로컬 → 부모) ---
    // 포인터: 다음 쓰기 전까지 유효. SingleThread 저장소에서만 쓴다.
    [[nodiscard]] const Value* find(Name key) const;
    [[nodiscard]] std::optional<Value> get(Name key) const;
    template <class T>
    [[nodiscard]] std::optional<T> get(const Key<T>& key) const {
        auto v = get(key.name);
        if (!v) {
            return std::nullopt;
        }
        if (const T* p = v->template get<T>()) {
            return *p;
        }
        return std::nullopt;
    }
    template <class T>
    [[nodiscard]] T getOr(const Key<T>& key, std::type_identity_t<T> fallback) const {
        auto v = get(key);
        return v ? std::move(*v) : std::move(fallback);
    }
    // 없음 → NotFound, 타입 다름 → ValidationFailed
    template <class T>
    [[nodiscard]] Result<T> getChecked(const Key<T>& key) const {
        auto v = get(key.name);
        if (!v) {
            return makeError(ErrorCode::NotFound, "blackboard key not found", nameString(key.name));
        }
        if (const T* p = v->template get<T>()) {
            return *p;
        }
        return makeError(ErrorCode::ValidationFailed,
                         std::string("blackboard type mismatch: stored ") + valueTypeName(v->type()) + ", requested " +
                             valueTypeName(Key<T>::type),
                         nameString(key.name));
    }
    [[nodiscard]] bool has(Name key) const { return get(key).has_value(); }
    [[nodiscard]] bool hasLocal(Name key) const;

    // --- 버전 · 시간 ---
    [[nodiscard]] u64 revision() const;
    [[nodiscard]] u64 revisionOf(Name key) const; // 로컬 항목의 revision (없으면 0)
    void setTime(Duration now);                   // 만료 판정 시각 (Agent 모듈의 Scheduler 가 매 갱신 설정)
    [[nodiscard]] Duration time() const;
    usize purgeExpired();                         // 만료 항목 제거 (Expired 알림)

    // --- 알림 ---
    // key 가 무효 Name 이면 모든 키. 콜백 안에서 같은 저장소에 쓰면 그 알림도 재귀로 전달된다 (깊이 8 에서 끊는다).
    ListenerId subscribe(Name key, std::function<void(const BlackboardChange&)> callback);
    bool unsubscribe(ListenerId id);

    // --- 스냅샷 · 순회 ---
    [[nodiscard]] BlackboardSnapshot snapshot() const;
    // 로컬 항목을 스냅샷 내용으로 바꾼다 (스키마 · 리스너는 유지, revision 은 계속 증가). 스키마에 맞지 않으면 실패.
    VoidResult restore(const BlackboardSnapshot& snapshot);
    [[nodiscard]] usize size() const;
    void forEach(const std::function<void(const BlackboardEntry&)>& fn) const; // 로컬, 키 순서
    void hash(axiontela::Fnv1a64& h) const;                                   // 로컬 항목 (키 · 값)

private:
    struct Schema {
        Name key;
        ValueType type;
        Value defaultValue;
        bool readOnly = false;
    };
    struct Listener {
        ListenerId id;
        Name key;
        std::function<void(const BlackboardChange&)> callback;
    };
    struct Pending {
        Name key;
        ChangeKind kind;
        std::optional<Value> previous;
        std::optional<Value> current;
        u64 revision;
    };

    [[nodiscard]] const BlackboardEntry* findLocalLocked(Name key) const noexcept;
    [[nodiscard]] const Value* findLocked(Name key) const noexcept;
    [[nodiscard]] const Schema* schemaLocked(Name key) const noexcept;
    VoidResult validateLocked(Name key, const Value& value) const;
    void setLocked(Name key, Value value, SetOptions options, std::vector<Pending>* out);
    bool removeLocked(Name key, ChangeKind kind, std::vector<Pending>* out);
    void notify(std::vector<Pending>& pending);

    template <class Fn>
    decltype(auto) readLocked(Fn&& fn) const;
    template <class Fn>
    decltype(auto) writeLocked(Fn&& fn);

    std::shared_ptr<Blackboard> m_parent;
    Concurrency m_concurrency;
    BlackboardScope m_scope = BlackboardScope::Local;
    mutable std::shared_mutex m_mutex;
    std::vector<BlackboardEntry> m_entries; // 키 해시 순서
    std::vector<Schema> m_schema;           // 키 해시 순서
    std::vector<Name> m_dirty;              // 변경된 키 (해시 순서, 중복 없음)
    std::vector<Listener> m_listeners;
    ListenerId m_nextListener = 1;
    u64 m_revision = 0;
    Duration m_now{0};
    u32 m_notifyDepth = 0;
};

} // namespace cognoryta
