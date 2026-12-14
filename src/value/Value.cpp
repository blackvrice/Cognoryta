#include <cognoryta/value/Value.hpp>

#include <algorithm>
#include <bit>
#include <cstdio>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

const char* valueTypeName(ValueType t) noexcept {
    switch (t) {
    case ValueType::None: return "None";
    case ValueType::Bool: return "Bool";
    case ValueType::Int: return "Int";
    case ValueType::UInt: return "UInt";
    case ValueType::Float: return "Float";
    case ValueType::String: return "String";
    case ValueType::Vector3: return "Vector3";
    case ValueType::Enum: return "Enum";
    case ValueType::Timestamp: return "Timestamp";
    case ValueType::Duration: return "Duration";
    case ValueType::Identifier: return "Identifier";
    case ValueType::Handle: return "Handle";
    case ValueType::Array: return "Array";
    case ValueType::Map: return "Map";
    case ValueType::User: return "User";
    }
    return "?";
}

Value::Value(ValueArray a) : m_storage(std::make_shared<const ValueArray>(std::move(a))) {}

Value::Value(ValueMap m) {
    std::stable_sort(m.begin(), m.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
    // 중복 키: 마지막 값이 남는다
    ValueMap unique;
    unique.reserve(m.size());
    for (auto& kv : m) {
        if (!unique.empty() && unique.back().first == kv.first) {
            unique.back().second = std::move(kv.second);
        } else {
            unique.push_back(std::move(kv));
        }
    }
    m_storage = std::make_shared<const ValueMap>(std::move(unique));
}

const ValueArray* Value::array() const noexcept {
    if (auto p = std::get_if<std::shared_ptr<const ValueArray>>(&m_storage)) {
        return p->get();
    }
    return nullptr;
}

const ValueMap* Value::map() const noexcept {
    if (auto p = std::get_if<std::shared_ptr<const ValueMap>>(&m_storage)) {
        return p->get();
    }
    return nullptr;
}

const Value* Value::field(Name key) const noexcept {
    const ValueMap* m = map();
    if (m == nullptr) {
        return nullptr;
    }
    auto it = std::lower_bound(m->begin(), m->end(), key, [](const auto& kv, Name k) { return kv.first < k; });
    if (it != m->end() && it->first == key) {
        return &it->second;
    }
    return nullptr;
}

std::optional<f64> Value::toNumber() const noexcept {
    switch (type()) {
    case ValueType::Bool: return *get<bool>() ? 1.0 : 0.0;
    case ValueType::Int: return static_cast<f64>(*get<i64>());
    case ValueType::UInt: return static_cast<f64>(*get<u64>());
    case ValueType::Float: return *get<f64>();
    case ValueType::Duration: return toSeconds(*get<Duration>());
    case ValueType::Timestamp: return toSeconds(get<Timestamp>()->time);
    case ValueType::Enum: return static_cast<f64>(get<EnumValue>()->value);
    default: return std::nullopt;
    }
}

std::string Value::toString() const {
    char buf[96];
    switch (type()) {
    case ValueType::None: return "none";
    case ValueType::Bool: return *get<bool>() ? "true" : "false";
    case ValueType::Int: std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(*get<i64>())); return buf;
    case ValueType::UInt:
        std::snprintf(buf, sizeof(buf), "%llu", static_cast<unsigned long long>(*get<u64>()));
        return buf;
    case ValueType::Float: std::snprintf(buf, sizeof(buf), "%.17g", *get<f64>()); return buf;
    case ValueType::String: return "\"" + *get<std::string>() + "\"";
    case ValueType::Vector3: {
        const Vector3& v = *get<Vector3>();
        std::snprintf(buf, sizeof(buf), "(%g, %g, %g)", v.x, v.y, v.z);
        return buf;
    }
    case ValueType::Enum: {
        const EnumValue& e = *get<EnumValue>();
        return nameString(e.type) + "::" + std::to_string(e.value);
    }
    case ValueType::Timestamp: return "@" + std::to_string(get<Timestamp>()->time.count()) + "ns";
    case ValueType::Duration: return std::to_string(get<Duration>()->count()) + "ns";
    case ValueType::Identifier: return nameString(*get<Name>());
    case ValueType::Handle:
        std::snprintf(buf, sizeof(buf), "handle:%llu", static_cast<unsigned long long>(get<EntityRef>()->value));
        return buf;
    case ValueType::Array: {
        std::string s = "[";
        const ValueArray& a = *array();
        for (usize i = 0; i < a.size(); ++i) {
            s += (i ? ", " : "") + a[i].toString();
        }
        return s + "]";
    }
    case ValueType::Map: {
        std::string s = "{";
        const ValueMap& m = *map();
        for (usize i = 0; i < m.size(); ++i) {
            s += (i ? ", " : "") + nameString(m[i].first) + ": " + m[i].second.toString();
        }
        return s + "}";
    }
    case ValueType::User: return "user:" + nameString(get<UserValue>()->type);
    }
    return "?";
}

bool operator==(const Value& a, const Value& b) {
    if (a.type() != b.type()) {
        return false;
    }
    if (const ValueArray* x = a.array()) {
        return *x == *b.array();
    }
    if (const ValueMap* x = a.map()) {
        return *x == *b.map();
    }
    return a.m_storage == b.m_storage;
}

void hashValue(axiontela::Fnv1a64& h, const Value& v) noexcept {
    h.byte(static_cast<u8>(v.type()));
    switch (v.type()) {
    case ValueType::None: break;
    case ValueType::Bool: h.byte(*v.get<bool>() ? 1 : 0); break;
    case ValueType::Int: h.i64le(*v.get<i64>()); break;
    case ValueType::UInt: h.u64le(*v.get<u64>()); break;
    case ValueType::Float: h.u64le(std::bit_cast<u64>(*v.get<f64>())); break;
    case ValueType::String: {
        const std::string& s = *v.get<std::string>();
        h.u64le(s.size()).string(s);
        break;
    }
    case ValueType::Vector3: {
        const Vector3& x = *v.get<Vector3>();
        h.u64le(std::bit_cast<u64>(x.x)).u64le(std::bit_cast<u64>(x.y)).u64le(std::bit_cast<u64>(x.z));
        break;
    }
    case ValueType::Enum: h.u64le(v.get<EnumValue>()->type.hash()).i64le(v.get<EnumValue>()->value); break;
    case ValueType::Timestamp: h.i64le(v.get<Timestamp>()->time.count()); break;
    case ValueType::Duration: h.i64le(v.get<Duration>()->count()); break;
    case ValueType::Identifier: h.u64le(v.get<Name>()->hash()); break;
    case ValueType::Handle: h.u64le(v.get<EntityRef>()->value); break;
    case ValueType::Array:
        h.u64le(v.array()->size());
        for (const Value& e : *v.array()) {
            hashValue(h, e);
        }
        break;
    case ValueType::Map:
        h.u64le(v.map()->size());
        for (const auto& [k, e] : *v.map()) {
            h.u64le(k.hash());
            hashValue(h, e);
        }
        break;
    case ValueType::User: h.u64le(v.get<UserValue>()->type.hash()); break;
    }
}

} // namespace cognoryta
