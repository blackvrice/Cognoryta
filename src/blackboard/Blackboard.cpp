#include <cognoryta/blackboard/Blackboard.hpp>

#include <algorithm>
#include <mutex>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {
namespace {

constexpr u32 kMaxNotifyDepth = 8;

template <class Vec>
auto lowerBound(Vec& v, Name key) {
    return std::lower_bound(v.begin(), v.end(), key, [](const auto& e, Name k) { return e.key < k; });
}

void markDirty(std::vector<Name>& dirty, Name key) {
    auto it = std::lower_bound(dirty.begin(), dirty.end(), key);
    if (it == dirty.end() || *it != key) {
        dirty.insert(it, key);
    }
}

} // namespace

const char* blackboardScopeName(BlackboardScope scope) noexcept {
    switch (scope) {
    case BlackboardScope::Local: return "Local";
    case BlackboardScope::Subtree: return "Subtree";
    case BlackboardScope::Tree: return "Tree";
    case BlackboardScope::Agent: return "Agent";
    case BlackboardScope::Group: return "Group";
    case BlackboardScope::Global: return "Global";
    }
    return "?";
}

// ---- Snapshot ---------------------------------------------------------------------------------------------------

std::span<const BlackboardEntry> BlackboardSnapshot::entries() const noexcept {
    if (!m_entries) {
        return {};
    }
    return *m_entries;
}

const Value* BlackboardSnapshot::find(Name key) const noexcept {
    if (!m_entries) {
        return nullptr;
    }
    auto it = lowerBound(*m_entries, key);
    if (it != m_entries->end() && it->key == key) {
        return &it->value;
    }
    return nullptr;
}

// ---- Batch ------------------------------------------------------------------------------------------------------

Blackboard::Batch& Blackboard::Batch::set(Name key, Value value, SetOptions options) {
    m_ops.push_back(Op{key, std::move(value), options, false});
    return *this;
}

Blackboard::Batch& Blackboard::Batch::remove(Name key) {
    m_ops.push_back(Op{key, Value{}, {}, true});
    return *this;
}

// ---- Blackboard -------------------------------------------------------------------------------------------------

Blackboard::Blackboard(std::shared_ptr<Blackboard> parent, Concurrency concurrency)
    : m_parent(std::move(parent)), m_concurrency(concurrency) {}

Blackboard::~Blackboard() = default;

template <class Fn>
decltype(auto) Blackboard::readLocked(Fn&& fn) const {
    if (m_concurrency == Concurrency::Synchronized) {
        std::shared_lock lock(m_mutex);
        return fn();
    }
    return fn();
}

template <class Fn>
decltype(auto) Blackboard::writeLocked(Fn&& fn) {
    if (m_concurrency == Concurrency::Synchronized) {
        std::unique_lock lock(m_mutex);
        return fn();
    }
    return fn();
}

const BlackboardEntry* Blackboard::findLocalLocked(Name key) const noexcept {
    auto it = lowerBound(m_entries, key);
    if (it != m_entries.end() && it->key == key && it->expiresAt > m_now) {
        return &*it;
    }
    return nullptr;
}

const Blackboard::Schema* Blackboard::schemaLocked(Name key) const noexcept {
    auto it = lowerBound(m_schema, key);
    if (it != m_schema.end() && it->key == key) {
        return &*it;
    }
    return nullptr;
}

const Value* Blackboard::findLocked(Name key) const noexcept {
    if (const BlackboardEntry* e = findLocalLocked(key)) {
        return &e->value;
    }
    if (const Schema* s = schemaLocked(key); s != nullptr && !s->defaultValue.isNone()) {
        return &s->defaultValue;
    }
    return nullptr;
}

VoidResult Blackboard::declare(Name key, ValueType type, Value defaultValue) {
    if (!key.valid()) {
        return makeError(ErrorCode::InvalidArgument, "invalid blackboard key");
    }
    if (!defaultValue.isNone() && defaultValue.type() != type) {
        return makeError(ErrorCode::ValidationFailed,
                         std::string("default value type ") + valueTypeName(defaultValue.type()) +
                             " does not match declared " + valueTypeName(type),
                         nameString(key));
    }
    return writeLocked([&]() -> VoidResult {
        auto it = lowerBound(m_schema, key);
        if (it != m_schema.end() && it->key == key) {
            if (it->type != type) {
                return makeError(ErrorCode::AlreadyExists, "blackboard key already declared with another type",
                                 nameString(key));
            }
            it->defaultValue = std::move(defaultValue);
            return {};
        }
        // 이미 저장된 값이 새 스키마에 맞는가
        if (const BlackboardEntry* e = findLocalLocked(key); e != nullptr && e->value.type() != type) {
            return makeError(ErrorCode::ValidationFailed, "existing value does not match declared type",
                             nameString(key));
        }
        m_schema.insert(it, Schema{key, type, std::move(defaultValue), false});
        return {};
    });
}

std::optional<ValueType> Blackboard::declaredType(Name key) const {
    return readLocked([&]() -> std::optional<ValueType> {
        if (const Schema* s = schemaLocked(key)) {
            return s->type;
        }
        return std::nullopt;
    });
}

std::vector<KeySchema> Blackboard::schema() const {
    return readLocked([&] {
        std::vector<KeySchema> out;
        out.reserve(m_schema.size());
        for (const auto& s : m_schema) {
            out.push_back(KeySchema{s.key, s.type, s.defaultValue, s.readOnly});
        }
        return out;
    });
}

void Blackboard::resetToDefaults() {
    std::vector<Pending> pending;
    writeLocked([&] {
        const u64 rev = ++m_revision;
        if (!m_listeners.empty()) {
            for (auto& e : m_entries) {
                pending.push_back(Pending{e.key, ChangeKind::Removed, std::move(e.value), std::nullopt, rev});
            }
        }
        for (const auto& e : m_entries) {
            markDirty(m_dirty, e.key);
        }
        m_entries.clear();
        for (const auto& s : m_schema) {
            if (!s.defaultValue.isNone()) {
                m_entries.push_back(BlackboardEntry{s.key, s.defaultValue, rev, Duration::max(), s.readOnly});
                markDirty(m_dirty, s.key);
                if (!m_listeners.empty()) {
                    pending.push_back(Pending{s.key, ChangeKind::Restored, std::nullopt, s.defaultValue, rev});
                }
            }
        }
    });
    notify(pending);
}

std::vector<Name> Blackboard::dirtyKeys() const {
    return readLocked([&] { return m_dirty; });
}

bool Blackboard::isDirty(Name key) const {
    return readLocked([&] { return std::binary_search(m_dirty.begin(), m_dirty.end(), key); });
}

void Blackboard::clearDirty() {
    writeLocked([&] { m_dirty.clear(); });
}

VoidResult Blackboard::validateLocked(Name key, const Value& value) const {
    if (!key.valid()) {
        return makeError(ErrorCode::InvalidArgument, "invalid blackboard key");
    }
    if (const Schema* s = schemaLocked(key)) {
        if (value.type() != s->type) {
            return makeError(ErrorCode::ValidationFailed,
                             std::string("blackboard type mismatch: declared ") + valueTypeName(s->type) + ", got " +
                                 valueTypeName(value.type()),
                             nameString(key));
        }
        if (s->readOnly) {
            return makeError(ErrorCode::PermissionDenied, "blackboard key is read-only", nameString(key));
        }
    }
    auto it = lowerBound(m_entries, key);
    if (it != m_entries.end() && it->key == key && it->readOnly) {
        return makeError(ErrorCode::PermissionDenied, "blackboard key is read-only", nameString(key));
    }
    return {};
}

void Blackboard::setLocked(Name key, Value value, SetOptions options, std::vector<Pending>* out) {
    const u64 rev = ++m_revision;
    markDirty(m_dirty, key);
    const Duration expires = options.ttl.count() > 0 ? m_now + options.ttl : Duration::max();
    auto it = lowerBound(m_entries, key);
    if (it != m_entries.end() && it->key == key) {
        const bool wasVisible = it->expiresAt > m_now;
        if (out != nullptr && !m_listeners.empty()) {
            out->push_back(Pending{key, ChangeKind::Set, wasVisible ? std::optional<Value>(it->value) : std::nullopt,
                                   value, rev});
        }
        it->value = std::move(value);
        it->revision = rev;
        it->expiresAt = expires;
        return;
    }
    if (out != nullptr && !m_listeners.empty()) {
        out->push_back(Pending{key, ChangeKind::Set, std::nullopt, value, rev});
    }
    m_entries.insert(it, BlackboardEntry{key, std::move(value), rev, expires, false});
}

bool Blackboard::removeLocked(Name key, ChangeKind kind, std::vector<Pending>* out) {
    auto it = lowerBound(m_entries, key);
    if (it == m_entries.end() || it->key != key) {
        return false;
    }
    const u64 rev = ++m_revision;
    markDirty(m_dirty, key);
    if (out != nullptr && !m_listeners.empty()) {
        out->push_back(Pending{key, kind, std::move(it->value), std::nullopt, rev});
    }
    m_entries.erase(it);
    return true;
}

VoidResult Blackboard::set(Name key, Value value, SetOptions options) {
    std::vector<Pending> pending;
    VoidResult r = writeLocked([&]() -> VoidResult {
        if (auto v = validateLocked(key, value); !v) {
            return v;
        }
        setLocked(key, std::move(value), options, &pending);
        return {};
    });
    notify(pending);
    return r;
}

VoidResult Blackboard::compareAndSet(Name key, const Value& expected, Value desired, SetOptions options) {
    std::vector<Pending> pending;
    VoidResult r = writeLocked([&]() -> VoidResult {
        const BlackboardEntry* e = findLocalLocked(key);
        const bool same = e != nullptr ? e->value == expected : expected.isNone();
        if (!same) {
            return makeError(ErrorCode::ValidationFailed, "compareAndSet: current value differs", nameString(key));
        }
        if (auto v = validateLocked(key, desired); !v) {
            return v;
        }
        setLocked(key, std::move(desired), options, &pending);
        return {};
    });
    notify(pending);
    return r;
}

bool Blackboard::remove(Name key) {
    std::vector<Pending> pending;
    const bool removed = writeLocked([&]() -> bool {
        auto it = lowerBound(m_entries, key);
        if (it != m_entries.end() && it->key == key && it->readOnly) {
            return false;
        }
        return removeLocked(key, ChangeKind::Removed, &pending);
    });
    notify(pending);
    return removed;
}

void Blackboard::clear() {
    std::vector<Pending> pending;
    writeLocked([&] {
        if (!m_listeners.empty()) {
            for (auto& e : m_entries) {
                pending.push_back(Pending{e.key, ChangeKind::Removed, std::move(e.value), std::nullopt, m_revision + 1});
            }
        }
        if (!m_entries.empty()) {
            ++m_revision;
        }
        m_entries.clear();
    });
    notify(pending);
}

VoidResult Blackboard::apply(Batch batch) {
    std::vector<Pending> pending;
    VoidResult r = writeLocked([&]() -> VoidResult {
        for (const auto& op : batch.m_ops) {
            if (op.remove) {
                auto it = lowerBound(m_entries, op.key);
                if (it != m_entries.end() && it->key == op.key && it->readOnly) {
                    return makeError(ErrorCode::PermissionDenied, "blackboard key is read-only", nameString(op.key));
                }
            } else if (auto v = validateLocked(op.key, op.value); !v) {
                return v;
            }
        }
        for (auto& op : batch.m_ops) {
            if (op.remove) {
                removeLocked(op.key, ChangeKind::Removed, &pending);
            } else {
                setLocked(op.key, std::move(op.value), op.options, &pending);
            }
        }
        return {};
    });
    notify(pending);
    return r;
}

VoidResult Blackboard::setReadOnly(Name key, bool readOnly) {
    return writeLocked([&]() -> VoidResult {
        bool found = false;
        auto it = lowerBound(m_entries, key);
        if (it != m_entries.end() && it->key == key) {
            it->readOnly = readOnly;
            found = true;
        }
        auto sit = lowerBound(m_schema, key);
        if (sit != m_schema.end() && sit->key == key) {
            sit->readOnly = readOnly;
            found = true;
        }
        if (!found) {
            return makeError(ErrorCode::NotFound, "blackboard key not found", nameString(key));
        }
        return {};
    });
}

const Value* Blackboard::find(Name key) const {
    if (const Value* v = findLocked(key)) {
        return v;
    }
    return m_parent ? m_parent->find(key) : nullptr;
}

std::optional<Value> Blackboard::get(Name key) const {
    std::optional<Value> local = readLocked([&]() -> std::optional<Value> {
        if (const Value* v = findLocked(key)) {
            return *v;
        }
        return std::nullopt;
    });
    if (local) {
        return local;
    }
    return m_parent ? m_parent->get(key) : std::nullopt;
}

bool Blackboard::hasLocal(Name key) const {
    return readLocked([&] { return findLocalLocked(key) != nullptr; });
}

u64 Blackboard::revision() const {
    return readLocked([&] { return m_revision; });
}

u64 Blackboard::revisionOf(Name key) const {
    return readLocked([&]() -> u64 {
        const BlackboardEntry* e = findLocalLocked(key);
        return e != nullptr ? e->revision : 0;
    });
}

void Blackboard::setTime(Duration now) {
    writeLocked([&] { m_now = now; });
}

Duration Blackboard::time() const {
    return readLocked([&] { return m_now; });
}

usize Blackboard::purgeExpired() {
    std::vector<Pending> pending;
    const usize removed = writeLocked([&]() -> usize {
        usize n = 0;
        for (auto it = m_entries.begin(); it != m_entries.end();) {
            if (it->expiresAt <= m_now) {
                const u64 rev = ++m_revision;
                if (!m_listeners.empty()) {
                    pending.push_back(Pending{it->key, ChangeKind::Expired, std::move(it->value), std::nullopt, rev});
                }
                it = m_entries.erase(it);
                ++n;
            } else {
                ++it;
            }
        }
        return n;
    });
    notify(pending);
    return removed;
}

ListenerId Blackboard::subscribe(Name key, std::function<void(const BlackboardChange&)> callback) {
    return writeLocked([&] {
        const ListenerId id = m_nextListener++;
        m_listeners.push_back(Listener{id, key, std::move(callback)});
        return id;
    });
}

bool Blackboard::unsubscribe(ListenerId id) {
    return writeLocked([&] {
        auto it = std::find_if(m_listeners.begin(), m_listeners.end(), [id](const Listener& l) { return l.id == id; });
        if (it == m_listeners.end()) {
            return false;
        }
        m_listeners.erase(it);
        return true;
    });
}

void Blackboard::notify(std::vector<Pending>& pending) {
    if (pending.empty()) {
        return;
    }
    if (m_notifyDepth >= kMaxNotifyDepth) {
        return; // 재귀 알림 폭주 방지 — 값은 이미 바뀌었고 알림만 끊는다
    }
    // 콜백이 구독을 바꿔도 안전하게 사본으로
    std::vector<Listener> listeners = readLocked([&] { return m_listeners; });
    ++m_notifyDepth;
    for (const Pending& p : pending) {
        BlackboardChange c{p.key, p.kind, p.previous ? &*p.previous : nullptr, p.current ? &*p.current : nullptr,
                           p.revision};
        for (const Listener& l : listeners) {
            if (!l.key.valid() || l.key == p.key) {
                l.callback(c);
            }
        }
    }
    --m_notifyDepth;
}

BlackboardSnapshot Blackboard::snapshot() const {
    return readLocked([&] {
        BlackboardSnapshot s;
        std::vector<BlackboardEntry> visible;
        visible.reserve(m_entries.size());
        for (const auto& e : m_entries) {
            if (e.expiresAt > m_now) {
                visible.push_back(e);
            }
        }
        s.m_entries = std::make_shared<const std::vector<BlackboardEntry>>(std::move(visible));
        s.m_revision = m_revision;
        return s;
    });
}

VoidResult Blackboard::restore(const BlackboardSnapshot& snapshot) {
    std::vector<Pending> pending;
    VoidResult r = writeLocked([&]() -> VoidResult {
        for (const auto& e : snapshot.entries()) {
            if (const Schema* s = schemaLocked(e.key); s != nullptr && s->type != e.value.type()) {
                return makeError(ErrorCode::ValidationFailed, "snapshot value does not match declared type",
                                 nameString(e.key));
            }
        }
        const u64 rev = ++m_revision;
        m_entries.assign(snapshot.entries().begin(), snapshot.entries().end());
        for (auto& e : m_entries) {
            e.revision = rev;
            if (!m_listeners.empty()) {
                pending.push_back(Pending{e.key, ChangeKind::Restored, std::nullopt, e.value, rev});
            }
        }
        return {};
    });
    notify(pending);
    return r;
}

usize Blackboard::size() const {
    return readLocked([&] {
        return static_cast<usize>(std::count_if(m_entries.begin(), m_entries.end(),
                                                 [&](const BlackboardEntry& e) { return e.expiresAt > m_now; }));
    });
}

void Blackboard::forEach(const std::function<void(const BlackboardEntry&)>& fn) const {
    std::vector<BlackboardEntry> copy = readLocked([&] { return m_entries; });
    for (const auto& e : copy) {
        if (e.expiresAt > m_now) {
            fn(e);
        }
    }
}

void Blackboard::hash(axiontela::Fnv1a64& h) const {
    readLocked([&] {
        for (const auto& e : m_entries) {
            if (e.expiresAt > m_now) {
                h.u64le(e.key.hash());
                hashValue(h, e.value);
            }
        }
    });
}

} // namespace cognoryta
