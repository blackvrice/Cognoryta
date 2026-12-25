#include <cognoryta/serialization/DefinitionSerializer.hpp>

#include <axiontela/utility/Fnv1a.hpp>

#include <bit>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {
namespace {

constexpr u8 kMagic[4] = {'C', 'G', 'R', 'Y'};
constexpr u8 kKindFsm = 1;
constexpr u8 kKindBt = 2;
constexpr u8 kKindSchema = 3;
constexpr usize kHeaderSize = 20; // 4 magic + 2 ver + 1 kind + 1 flags + 4 payloadSize + 8 checksum
constexpr u32 kMaxStringLen = 1u << 20;
constexpr u32 kMaxArrayLen = 1u << 18;

// ---- Binary Writer / Reader -------------------------------------------------------------------------------------

class BinWriter {
public:
    void u8v(u8 v) { m_buf.push_back(v); }
    void u16v(u16 v) {
        m_buf.push_back(static_cast<u8>(v & 0xFFu));
        m_buf.push_back(static_cast<u8>((v >> 8) & 0xFFu));
    }
    void u32v(u32 v) {
        for (int i = 0; i < 4; ++i) {
            m_buf.push_back(static_cast<u8>((v >> (i * 8)) & 0xFFu));
        }
    }
    void i32v(i32 v) { u32v(static_cast<u32>(v)); }
    void u64v(u64 v) {
        for (int i = 0; i < 8; ++i) {
            m_buf.push_back(static_cast<u8>((v >> (i * 8)) & 0xFFu));
        }
    }
    void i64v(i64 v) { u64v(static_cast<u64>(v)); }
    void f64v(f64 v) { u64v(std::bit_cast<u64>(v)); }
    void str(std::string_view s) {
        u32v(static_cast<u32>(s.size()));
        m_buf.insert(m_buf.end(), s.begin(), s.end());
    }
    void name(Name n) {
        u64v(n.hash());
        if (!n.valid()) {
            u32v(0);
            return;
        }
        std::string s = nameString(n);
        if (!s.empty() && s[0] != '#' && s != "<none>") {
            str(s);
        } else {
            u32v(0);
        }
    }
    void value(const Value& v, u32 depth = 0) {
        if (depth > 32) {
            u8v(static_cast<u8>(ValueType::None));
            return;
        }
        u8v(static_cast<u8>(v.type()));
        switch (v.type()) {
        case ValueType::None: break;
        case ValueType::Bool: u8v(*v.get<bool>() ? 1 : 0); break;
        case ValueType::Int: i64v(*v.get<i64>()); break;
        case ValueType::UInt: u64v(*v.get<u64>()); break;
        case ValueType::Float: f64v(*v.get<f64>()); break;
        case ValueType::String: str(*v.get<std::string>()); break;
        case ValueType::Vector3: {
            const auto* vec = v.get<Vector3>();
            f64v(vec->x);
            f64v(vec->y);
            f64v(vec->z);
            break;
        }
        case ValueType::Enum: {
            const auto* e = v.get<EnumValue>();
            name(e->type);
            i64v(e->value);
            break;
        }
        case ValueType::Timestamp: i64v(v.get<Timestamp>()->time.count()); break;
        case ValueType::Duration: i64v(v.get<Duration>()->count()); break;
        case ValueType::Identifier: name(*v.get<Name>()); break;
        case ValueType::Handle: u64v(v.get<EntityRef>()->value); break;
        case ValueType::Array: {
            const auto* arr = v.array();
            u32v(static_cast<u32>(arr->size()));
            for (const Value& elem : *arr) {
                value(elem, depth + 1);
            }
            break;
        }
        case ValueType::Map: {
            const auto* m = v.map();
            u32v(static_cast<u32>(m->size()));
            for (const auto& [k, val] : *m) {
                name(k);
                value(val, depth + 1);
            }
            break;
        }
        case ValueType::User:
            // 보안상 포인터는 저장하지 않음
            break;
        }
    }
    void condition(const Condition& c) {
        const ConditionSpec spec = c.exportSpec();
        u32v(static_cast<u32>(spec.nodes.size()));
        u32v(spec.root);
        for (const auto& n : spec.nodes) {
            u8v(static_cast<u8>(n.kind));
            u8v(static_cast<u8>(n.op));
            u8v(n.constant ? 1 : 0);
            name(n.key);
            name(n.key2);
            value(n.value);
            f64v(n.lo);
            f64v(n.hi);
            i64v(n.duration.count());
            u32v(static_cast<u32>(n.children.size()));
            for (u32 ch : n.children) {
                u32v(ch);
            }
        }
    }

    std::vector<u8> finish(u8 kind) {
        axiontela::Fnv1a64 h;
        h.bytes(std::span<const u8>(m_buf.data(), m_buf.size()));
        const u64 checksum = h.value();

        BinWriter hdr;
        hdr.u8v(kMagic[0]);
        hdr.u8v(kMagic[1]);
        hdr.u8v(kMagic[2]);
        hdr.u8v(kMagic[3]);
        hdr.u16v(kSerializationFormatVersion);
        hdr.u8v(kind);
        hdr.u8v(0);
        hdr.u32v(static_cast<u32>(m_buf.size()));
        hdr.u64v(checksum);
        hdr.m_buf.insert(hdr.m_buf.end(), m_buf.begin(), m_buf.end());
        return std::move(hdr.m_buf);
    }

private:
    std::vector<u8> m_buf;
};

class BinReader {
public:
    BinReader(std::span<const u8> data, u32 maxDepth) : m_data(data), m_maxDepth(maxDepth) {}

    bool ok() const noexcept { return m_error.empty(); }
    const std::string& error() const noexcept { return m_error; }
    usize remaining() const noexcept { return m_data.size() - m_pos; }

    u8 u8v() {
        if (m_pos + 1 > m_data.size()) {
            fail("unexpected end of binary stream");
            return 0;
        }
        return m_data[m_pos++];
    }
    u16 u16v() {
        if (m_pos + 2 > m_data.size()) {
            fail("unexpected end of binary stream");
            return 0;
        }
        const u16 v = static_cast<u16>(m_data[m_pos]) | (static_cast<u16>(m_data[m_pos + 1]) << 8);
        m_pos += 2;
        return v;
    }
    u32 u32v() {
        if (m_pos + 4 > m_data.size()) {
            fail("unexpected end of binary stream");
            return 0;
        }
        u32 v = 0;
        for (int i = 0; i < 4; ++i) {
            v |= static_cast<u32>(m_data[m_pos + i]) << (i * 8);
        }
        m_pos += 4;
        return v;
    }
    i32 i32v() { return static_cast<i32>(u32v()); }
    u64 u64v() {
        if (m_pos + 8 > m_data.size()) {
            fail("unexpected end of binary stream");
            return 0;
        }
        u64 v = 0;
        for (int i = 0; i < 8; ++i) {
            v |= static_cast<u64>(m_data[m_pos + i]) << (i * 8);
        }
        m_pos += 8;
        return v;
    }
    i64 i64v() { return static_cast<i64>(u64v()); }
    f64 f64v() { return std::bit_cast<f64>(u64v()); }
    std::string str() {
        const u32 len = u32v();
        if (!ok()) {
            return {};
        }
        if (len > kMaxStringLen || m_pos + len > m_data.size()) {
            fail("invalid string length in binary stream");
            return {};
        }
        std::string s(reinterpret_cast<const char*>(m_data.data() + m_pos), len);
        m_pos += len;
        return s;
    }
    Name name() {
        const u64 hash = u64v();
        const std::string text = str();
        if (!ok()) {
            return Name{};
        }
        if (!text.empty()) {
            auto r = Name::intern(text);
            if (r) {
                return *r;
            }
        }
        return Name::fromHash(hash);
    }
    Value value(u32 depth = 0) {
        if (depth > m_maxDepth) {
            fail("value nesting depth limit exceeded");
            return {};
        }
        const auto type = static_cast<ValueType>(u8v());
        if (!ok()) {
            return {};
        }
        switch (type) {
        case ValueType::None: return {};
        case ValueType::Bool: return Value(u8v() != 0);
        case ValueType::Int: return Value(i64v());
        case ValueType::UInt: return Value(u64v());
        case ValueType::Float: return Value(f64v());
        case ValueType::String: return Value(str());
        case ValueType::Vector3: {
            const f64 x = f64v();
            const f64 y = f64v();
            const f64 z = f64v();
            return Value(Vector3{x, y, z});
        }
        case ValueType::Enum: {
            const Name t = name();
            const i64 v = i64v();
            return Value(EnumValue{t, v});
        }
        case ValueType::Timestamp: return Value(Timestamp{Duration{i64v()}});
        case ValueType::Duration: return Value(Duration{i64v()});
        case ValueType::Identifier: return Value(name());
        case ValueType::Handle: return Value(EntityRef{u64v()});
        case ValueType::Array: {
            const u32 count = u32v();
            if (!ok() || count > kMaxArrayLen) {
                fail("invalid array size");
                return {};
            }
            ValueArray arr;
            arr.reserve(count);
            for (u32 i = 0; i < count && ok(); ++i) {
                arr.push_back(value(depth + 1));
            }
            return Value(std::move(arr));
        }
        case ValueType::Map: {
            const u32 count = u32v();
            if (!ok() || count > kMaxArrayLen) {
                fail("invalid map size");
                return {};
            }
            ValueMap m;
            m.reserve(count);
            for (u32 i = 0; i < count && ok(); ++i) {
                Name k = name();
                Value val = value(depth + 1);
                m.emplace_back(k, std::move(val));
            }
            return Value(std::move(m));
        }
        default:
            fail("unsupported or corrupted value type");
            return {};
        }
    }
    Result<Condition> condition(const ConditionRegistry* reg) {
        ConditionSpec spec;
        const u32 count = u32v();
        spec.root = u32v();
        if (!ok() || count > kMaxArrayLen) {
            return makeError(ErrorCode::ValidationFailed, "invalid condition node count");
        }
        spec.nodes.reserve(count);
        for (u32 i = 0; i < count && ok(); ++i) {
            ConditionNodeDesc d;
            d.kind = static_cast<ConditionKind>(u8v());
            d.op = static_cast<CompareOp>(u8v());
            d.constant = u8v() != 0;
            d.key = name();
            d.key2 = name();
            d.value = value();
            d.lo = f64v();
            d.hi = f64v();
            d.duration = Duration{i64v()};
            const u32 cc = u32v();
            if (!ok() || cc > kMaxArrayLen) {
                return makeError(ErrorCode::ValidationFailed, "invalid condition child count");
            }
            d.children.reserve(cc);
            for (u32 k = 0; k < cc && ok(); ++k) {
                d.children.push_back(u32v());
            }
            spec.nodes.push_back(std::move(d));
        }
        if (!ok()) {
            return makeError(ErrorCode::ValidationFailed, m_error);
        }
        return Condition::fromSpec(spec, reg);
    }

    VoidResult validateHeader(u8 expectedKind, usize maxBytes) {
        if (m_data.size() > maxBytes) {
            return makeError(ErrorCode::OutOfRange, "serialized input exceeds maxInputBytes");
        }
        if (m_data.size() < kHeaderSize) {
            return makeError(ErrorCode::ValidationFailed, "binary input too small for header");
        }
        if (std::memcmp(m_data.data(), kMagic, 4) != 0) {
            return makeError(ErrorCode::ValidationFailed, "invalid binary magic header");
        }
        m_pos = 4;
        const u16 ver = u16v();
        if (ver != kSerializationFormatVersion) {
            return makeError(ErrorCode::VersionMismatch,
                             "unsupported binary format version " + std::to_string(ver));
        }
        const u8 kind = u8v();
        (void)u8v(); // flags
        if (kind != expectedKind) {
            return makeError(ErrorCode::ValidationFailed, "unexpected definition kind in binary stream");
        }
        const u32 payloadSize = u32v();
        const u64 expectedChecksum = u64v();
        if (m_pos + payloadSize != m_data.size()) {
            return makeError(ErrorCode::ValidationFailed, "binary payload size mismatch");
        }
        axiontela::Fnv1a64 h;
        h.bytes(std::span<const u8>(m_data.data() + m_pos, payloadSize));
        if (h.value() != expectedChecksum) {
            return makeError(ErrorCode::ValidationFailed, "binary checksum mismatch (corrupted data)");
        }
        return {};
    }

private:
    void fail(const char* msg) {
        if (m_error.empty()) {
            m_error = msg;
        }
    }
    std::span<const u8> m_data;
    usize m_pos = 0;
    u32 m_maxDepth = 64;
    std::string m_error;
};

// ---- 경량 JSON Writer / Parser ----------------------------------------------------------------------------------

void escapeJsonString(std::string& out, std::string_view s) {
    out += '"';
    for (char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) >= 0x20) {
                out += c;
            }
            break;
        }
    }
    out += '"';
}

void writeJsonName(std::string& out, Name n) {
    if (!n.valid()) {
        out += "{\"hash\":0,\"text\":\"\"}";
        return;
    }
    std::string s = nameString(n);
    out += "{\"hash\":";
    out += std::to_string(n.hash());
    out += ",\"text\":";
    if (!s.empty() && s[0] != '#' && s != "<none>") {
        escapeJsonString(out, s);
    } else {
        out += "\"\"";
    }
    out += '}';
}

void writeJsonValue(std::string& out, const Value& v, u32 depth = 0) {
    if (depth > 32) {
        out += "{\"type\":0}";
        return;
    }
    out += "{\"type\":";
    out += std::to_string(static_cast<u32>(v.type()));
    switch (v.type()) {
    case ValueType::None: break;
    case ValueType::Bool:
        out += ",\"b\":";
        out += (*v.get<bool>() ? "true" : "false");
        break;
    case ValueType::Int:
        out += ",\"i\":";
        out += std::to_string(*v.get<i64>());
        break;
    case ValueType::UInt:
        out += ",\"u\":";
        out += std::to_string(*v.get<u64>());
        break;
    case ValueType::Float: {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.17g", *v.get<f64>());
        out += ",\"f\":";
        out += buf;
        break;
    }
    case ValueType::String:
        out += ",\"s\":";
        escapeJsonString(out, *v.get<std::string>());
        break;
    case ValueType::Vector3: {
        const auto* vec = v.get<Vector3>();
        char buf[160];
        std::snprintf(buf, sizeof(buf), ",\"v\":[%.17g,%.17g,%.17g]", vec->x, vec->y, vec->z);
        out += buf;
        break;
    }
    case ValueType::Enum: {
        const auto* e = v.get<EnumValue>();
        out += ",\"enumType\":";
        writeJsonName(out, e->type);
        out += ",\"i\":";
        out += std::to_string(e->value);
        break;
    }
    case ValueType::Timestamp:
        out += ",\"i\":";
        out += std::to_string(v.get<Timestamp>()->time.count());
        break;
    case ValueType::Duration:
        out += ",\"i\":";
        out += std::to_string(v.get<Duration>()->count());
        break;
    case ValueType::Identifier:
        out += ",\"name\":";
        writeJsonName(out, *v.get<Name>());
        break;
    case ValueType::Handle:
        out += ",\"u\":";
        out += std::to_string(v.get<EntityRef>()->value);
        break;
    case ValueType::Array: {
        out += ",\"arr\":[";
        const auto* arr = v.array();
        for (usize i = 0; i < arr->size(); ++i) {
            if (i) {
                out += ',';
            }
            writeJsonValue(out, (*arr)[i], depth + 1);
        }
        out += ']';
        break;
    }
    case ValueType::Map: {
        out += ",\"map\":[";
        const auto* m = v.map();
        for (usize i = 0; i < m->size(); ++i) {
            if (i) {
                out += ',';
            }
            out += "{\"k\":";
            writeJsonName(out, (*m)[i].first);
            out += ",\"v\":";
            writeJsonValue(out, (*m)[i].second, depth + 1);
            out += '}';
        }
        out += ']';
        break;
    }
    case ValueType::User: break;
    }
    out += '}';
}

void writeJsonCondition(std::string& out, const Condition& c) {
    const ConditionSpec spec = c.exportSpec();
    out += "{\"root\":";
    out += std::to_string(spec.root);
    out += ",\"nodes\":[";
    for (usize i = 0; i < spec.nodes.size(); ++i) {
        if (i) {
            out += ',';
        }
        const auto& n = spec.nodes[i];
        out += "{\"kind\":";
        out += std::to_string(static_cast<u32>(n.kind));
        out += ",\"op\":";
        out += std::to_string(static_cast<u32>(n.op));
        out += ",\"constant\":";
        out += (n.constant ? "true" : "false");
        out += ",\"key\":";
        writeJsonName(out, n.key);
        out += ",\"key2\":";
        writeJsonName(out, n.key2);
        out += ",\"value\":";
        writeJsonValue(out, n.value);
        char buf[96];
        std::snprintf(buf, sizeof(buf), ",\"lo\":%.17g,\"hi\":%.17g", n.lo, n.hi);
        out += buf;
        out += ",\"duration\":";
        out += std::to_string(n.duration.count());
        out += ",\"children\":[";
        for (usize k = 0; k < n.children.size(); ++k) {
            if (k) {
                out += ',';
            }
            out += std::to_string(n.children[k]);
        }
        out += "]}";
    }
    out += "]}";
}

struct JsonVal {
    enum class Kind : u8 { Null, Bool, Number, String, Array, Object };
    Kind kind = Kind::Null;
    bool b = false;
    f64 num = 0.0;
    i64 i = 0;
    u64 u = 0;
    bool isInt = false;
    std::string str;
    std::vector<JsonVal> arr;
    std::map<std::string, JsonVal> obj;

    const JsonVal* field(const std::string& k) const {
        if (kind != Kind::Object) {
            return nullptr;
        }
        auto it = obj.find(k);
        return it != obj.end() ? &it->second : nullptr;
    }
    u64 asU64(u64 def = 0) const { return kind == Kind::Number ? (isInt ? u : static_cast<u64>(num)) : def; }
    i64 asI64(i64 def = 0) const { return kind == Kind::Number ? (isInt ? i : static_cast<i64>(num)) : def; }
    f64 asF64(f64 def = 0.0) const { return kind == Kind::Number ? num : def; }
    bool asBool(bool def = false) const { return kind == Kind::Bool ? b : def; }
};

class JsonParser {
public:
    JsonParser(std::string_view src, u32 maxDepth) : m_src(src), m_maxDepth(maxDepth) {}

    Result<JsonVal> parse() {
        skipWs();
        auto v = parseValue(0);
        if (!v) {
            return v;
        }
        skipWs();
        if (m_pos != m_src.size()) {
            return makeError(ErrorCode::ValidationFailed, "unexpected trailing characters in JSON");
        }
        return v;
    }

private:
    void skipWs() {
        while (m_pos < m_src.size() &&
               (m_src[m_pos] == ' ' || m_src[m_pos] == '\t' || m_src[m_pos] == '\n' || m_src[m_pos] == '\r')) {
            ++m_pos;
        }
    }

    Result<JsonVal> parseValue(u32 depth) {
        if (depth > m_maxDepth) {
            return makeError(ErrorCode::ValidationFailed, "JSON nesting depth limit exceeded");
        }
        skipWs();
        if (m_pos >= m_src.size()) {
            return makeError(ErrorCode::ValidationFailed, "unexpected end of JSON");
        }
        const char c = m_src[m_pos];
        if (c == '{') {
            return parseObject(depth + 1);
        }
        if (c == '[') {
            return parseArray(depth + 1);
        }
        if (c == '"') {
            auto s = parseString();
            if (!s) {
                return std::unexpected(s.error());
            }
            JsonVal v;
            v.kind = JsonVal::Kind::String;
            v.str = std::move(*s);
            return v;
        }
        if (c == 't' && m_src.substr(m_pos, 4) == "true") {
            m_pos += 4;
            JsonVal v;
            v.kind = JsonVal::Kind::Bool;
            v.b = true;
            return v;
        }
        if (c == 'f' && m_src.substr(m_pos, 5) == "false") {
            m_pos += 5;
            JsonVal v;
            v.kind = JsonVal::Kind::Bool;
            v.b = false;
            return v;
        }
        if (c == 'n' && m_src.substr(m_pos, 4) == "null") {
            m_pos += 4;
            return JsonVal{};
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            return parseNumber();
        }
        return makeError(ErrorCode::ValidationFailed, "unexpected token in JSON");
    }

    Result<std::string> parseString() {
        if (m_pos >= m_src.size() || m_src[m_pos] != '"') {
            return makeError(ErrorCode::ValidationFailed, "expected '\"' in JSON");
        }
        ++m_pos;
        std::string out;
        while (m_pos < m_src.size()) {
            const char c = m_src[m_pos++];
            if (c == '"') {
                return out;
            }
            if (c == '\\') {
                if (m_pos >= m_src.size()) {
                    return makeError(ErrorCode::ValidationFailed, "unterminated escape in JSON string");
                }
                const char e = m_src[m_pos++];
                switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                default: out += e; break;
                }
            } else {
                out += c;
            }
        }
        return makeError(ErrorCode::ValidationFailed, "unterminated JSON string");
    }

    Result<JsonVal> parseNumber() {
        const usize start = m_pos;
        bool hasFloat = false;
        if (m_src[m_pos] == '-') {
            ++m_pos;
        }
        while (m_pos < m_src.size() && std::isdigit(static_cast<unsigned char>(m_src[m_pos]))) {
            ++m_pos;
        }
        if (m_pos < m_src.size() && m_src[m_pos] == '.') {
            hasFloat = true;
            ++m_pos;
            while (m_pos < m_src.size() && std::isdigit(static_cast<unsigned char>(m_src[m_pos]))) {
                ++m_pos;
            }
        }
        if (m_pos < m_src.size() && (m_src[m_pos] == 'e' || m_src[m_pos] == 'E')) {
            hasFloat = true;
            ++m_pos;
            if (m_pos < m_src.size() && (m_src[m_pos] == '+' || m_src[m_pos] == '-')) {
                ++m_pos;
            }
            while (m_pos < m_src.size() && std::isdigit(static_cast<unsigned char>(m_src[m_pos]))) {
                ++m_pos;
            }
        }
        std::string token(m_src.substr(start, m_pos - start));
        JsonVal v;
        v.kind = JsonVal::Kind::Number;
        char* endPtr = nullptr;
        v.num = std::strtod(token.c_str(), &endPtr);
        if (endPtr != token.c_str() + token.size()) {
            return makeError(ErrorCode::ValidationFailed, "invalid number in JSON");
        }
        if (!hasFloat) {
            v.isInt = true;
            if (!token.empty() && token[0] == '-') {
                v.i = std::strtoll(token.c_str(), nullptr, 10);
                v.u = static_cast<u64>(v.i);
            } else {
                v.u = std::strtoull(token.c_str(), nullptr, 10);
                v.i = static_cast<i64>(v.u);
            }
        }
        return v;
    }

    Result<JsonVal> parseArray(u32 depth) {
        ++m_pos; // '['
        JsonVal v;
        v.kind = JsonVal::Kind::Array;
        skipWs();
        if (m_pos < m_src.size() && m_src[m_pos] == ']') {
            ++m_pos;
            return v;
        }
        while (true) {
            auto elem = parseValue(depth);
            if (!elem) {
                return elem;
            }
            v.arr.push_back(std::move(*elem));
            skipWs();
            if (m_pos < m_src.size() && m_src[m_pos] == ',') {
                ++m_pos;
                continue;
            }
            if (m_pos < m_src.size() && m_src[m_pos] == ']') {
                ++m_pos;
                return v;
            }
            return makeError(ErrorCode::ValidationFailed, "expected ',' or ']' in JSON array");
        }
    }

    Result<JsonVal> parseObject(u32 depth) {
        ++m_pos; // '{'
        JsonVal v;
        v.kind = JsonVal::Kind::Object;
        skipWs();
        if (m_pos < m_src.size() && m_src[m_pos] == '}') {
            ++m_pos;
            return v;
        }
        while (true) {
            skipWs();
            auto key = parseString();
            if (!key) {
                return std::unexpected(key.error());
            }
            skipWs();
            if (m_pos >= m_src.size() || m_src[m_pos] != ':') {
                return makeError(ErrorCode::ValidationFailed, "expected ':' in JSON object");
            }
            ++m_pos;
            auto val = parseValue(depth);
            if (!val) {
                return val;
            }
            v.obj.emplace(std::move(*key), std::move(*val));
            skipWs();
            if (m_pos < m_src.size() && m_src[m_pos] == ',') {
                ++m_pos;
                continue;
            }
            if (m_pos < m_src.size() && m_src[m_pos] == '}') {
                ++m_pos;
                return v;
            }
            return makeError(ErrorCode::ValidationFailed, "expected ',' or '}' in JSON object");
        }
    }

    std::string_view m_src;
    usize m_pos = 0;
    u32 m_maxDepth = 64;
};

Name parseJsonName(const JsonVal* v) {
    if (v == nullptr) {
        return Name{};
    }
    if (v->kind == JsonVal::Kind::String) {
        if (v->str.empty()) {
            return Name{};
        }
        auto r = Name::intern(v->str);
        return r ? *r : Name(v->str);
    }
    if (v->kind == JsonVal::Kind::Object) {
        const auto* t = v->field("text");
        if (t != nullptr && t->kind == JsonVal::Kind::String && !t->str.empty()) {
            auto r = Name::intern(t->str);
            if (r) {
                return *r;
            }
        }
        const auto* h = v->field("hash");
        if (h != nullptr) {
            return Name::fromHash(h->asU64());
        }
    }
    return Name{};
}

Value parseJsonValue(const JsonVal* v, u32 depth = 0) {
    if (v == nullptr || v->kind != JsonVal::Kind::Object || depth > 32) {
        return {};
    }
    const auto* t = v->field("type");
    if (t == nullptr) {
        return {};
    }
    const auto type = static_cast<ValueType>(t->asU64());
    switch (type) {
    case ValueType::None: return {};
    case ValueType::Bool: return Value(v->field("b") ? v->field("b")->asBool() : false);
    case ValueType::Int: return Value(v->field("i") ? v->field("i")->asI64() : i64{0});
    case ValueType::UInt: return Value(v->field("u") ? v->field("u")->asU64() : u64{0});
    case ValueType::Float: return Value(v->field("f") ? v->field("f")->asF64() : 0.0);
    case ValueType::String: return Value(v->field("s") ? v->field("s")->str : std::string{});
    case ValueType::Vector3: {
        const auto* arr = v->field("v");
        if (arr != nullptr && arr->kind == JsonVal::Kind::Array && arr->arr.size() == 3) {
            return Value(Vector3{arr->arr[0].asF64(), arr->arr[1].asF64(), arr->arr[2].asF64()});
        }
        return Value(Vector3{});
    }
    case ValueType::Enum:
        return Value(EnumValue{parseJsonName(v->field("enumType")), v->field("i") ? v->field("i")->asI64() : 0});
    case ValueType::Timestamp: return Value(Timestamp{Duration{v->field("i") ? v->field("i")->asI64() : 0}});
    case ValueType::Duration: return Value(Duration{v->field("i") ? v->field("i")->asI64() : 0});
    case ValueType::Identifier: return Value(parseJsonName(v->field("name")));
    case ValueType::Handle: return Value(EntityRef{v->field("u") ? v->field("u")->asU64() : 0});
    case ValueType::Array: {
        ValueArray out;
        if (const auto* arr = v->field("arr"); arr != nullptr && arr->kind == JsonVal::Kind::Array) {
            for (const auto& elem : arr->arr) {
                out.push_back(parseJsonValue(&elem, depth + 1));
            }
        }
        return Value(std::move(out));
    }
    case ValueType::Map: {
        ValueMap out;
        if (const auto* m = v->field("map"); m != nullptr && m->kind == JsonVal::Kind::Array) {
            for (const auto& entry : m->arr) {
                out.emplace_back(parseJsonName(entry.field("k")), parseJsonValue(entry.field("v"), depth + 1));
            }
        }
        return Value(std::move(out));
    }
    default: return {};
    }
}

Result<Condition> parseJsonCondition(const JsonVal* v, const ConditionRegistry* reg) {
    if (v == nullptr || v->kind != JsonVal::Kind::Object) {
        return Condition{};
    }
    const auto* nodes = v->field("nodes");
    if (nodes == nullptr || nodes->kind != JsonVal::Kind::Array || nodes->arr.empty()) {
        return Condition{};
    }
    ConditionSpec spec;
    spec.root = static_cast<u32>(v->field("root") ? v->field("root")->asU64() : 0);
    for (const auto& jn : nodes->arr) {
        ConditionNodeDesc d;
        d.kind = static_cast<ConditionKind>(jn.field("kind") ? jn.field("kind")->asU64() : 0);
        d.op = static_cast<CompareOp>(jn.field("op") ? jn.field("op")->asU64() : 0);
        d.constant = jn.field("constant") ? jn.field("constant")->asBool(true) : true;
        d.key = parseJsonName(jn.field("key"));
        d.key2 = parseJsonName(jn.field("key2"));
        d.value = parseJsonValue(jn.field("value"));
        d.lo = jn.field("lo") ? jn.field("lo")->asF64() : 0.0;
        d.hi = jn.field("hi") ? jn.field("hi")->asF64() : 0.0;
        d.duration = Duration{jn.field("duration") ? jn.field("duration")->asI64() : 0};
        if (const auto* ch = jn.field("children"); ch != nullptr && ch->kind == JsonVal::Kind::Array) {
            for (const auto& c : ch->arr) {
                d.children.push_back(static_cast<u32>(c.asU64()));
            }
        }
        spec.nodes.push_back(std::move(d));
    }
    return Condition::fromSpec(spec, reg);
}

// BT 전위 배열을 빌더 호출로 재귀 복원
VoidResult rebuildBtNode(BehaviorTreeBuilder& b, const std::vector<BehaviorTreeDefinition::Node>& nodes,
                         const std::vector<Condition>& conds, const std::vector<Name>& actionIds,
                         const std::vector<Value>& values, const std::vector<Name>& subtreeIds,
                         const std::vector<SubtreeBinding>& bindings, u32 idx, u32 depth, u32 maxDepth) {
    if (depth > maxDepth) {
        return makeError(ErrorCode::ValidationFailed, "behavior tree nesting depth limit exceeded");
    }
    if (idx >= nodes.size()) {
        return makeError(ErrorCode::ValidationFailed, "behavior tree node index out of range");
    }
    const auto& n = nodes[idx];
    b.nextWeight(n.weight);
    b.nextPriority(n.priority);

    switch (n.type) {
    case NodeType::Sequence: b.sequence(n.name); break;
    case NodeType::Selector: b.selector(n.name); break;
    case NodeType::ReactiveSequence: b.reactiveSequence(n.name); break;
    case NodeType::ReactiveSelector: b.reactiveSelector(n.name); break;
    case NodeType::MemorySequence: b.memorySequence(n.name); break;
    case NodeType::MemorySelector: b.memorySelector(n.name); break;
    case NodeType::RandomSequence: b.randomSequence(n.name); break;
    case NodeType::RandomSelector: b.randomSelector(n.name); break;
    case NodeType::WeightedRandomSelector: b.weightedRandomSelector(n.name); break;
    case NodeType::PrioritySelector: b.prioritySelector(n.name); break;
    case NodeType::Parallel: b.parallel(n.param, n.param2, n.name); break;
    case NodeType::Inverter: b.inverter(n.name); break;
    case NodeType::Succeeder: b.succeeder(n.name); break;
    case NodeType::Failer: b.failer(n.name); break;
    case NodeType::Repeat: b.repeat(n.param, n.name); break;
    case NodeType::RepeatUntilSuccess: b.repeatUntilSuccess(n.param, n.name); break;
    case NodeType::RepeatUntilFailure: b.repeatUntilFailure(n.param, n.name); break;
    case NodeType::Retry: b.retry(n.param, n.name); break;
    case NodeType::Timeout: b.timeout(n.duration, n.name); break;
    case NodeType::Cooldown: b.cooldown(n.duration, n.name); break;
    case NodeType::Delay: b.delay(n.duration, n.name); break;
    case NodeType::RateLimiter: b.rateLimiter(n.param, n.duration, n.name); break;
    case NodeType::Guard:
        if (n.condition >= conds.size()) {
            return makeError(ErrorCode::ValidationFailed, "invalid condition slot in Guard node");
        }
        b.guard(conds[n.condition], n.abortPolicy, n.name);
        break;
    case NodeType::Conditional:
        if (n.condition >= conds.size()) {
            return makeError(ErrorCode::ValidationFailed, "invalid condition slot in Conditional node");
        }
        b.conditional(conds[n.condition], n.abortPolicy, n.name);
        break;
    case NodeType::RunOnce: b.runOnce(n.name); break;
    case NodeType::Condition:
        if (n.condition >= conds.size()) {
            return makeError(ErrorCode::ValidationFailed, "invalid condition slot");
        }
        b.condition(conds[n.condition], n.name);
        return {};
    case NodeType::Action:
        if (n.actionSlot >= actionIds.size()) {
            return makeError(ErrorCode::ValidationFailed, "invalid action slot");
        }
        b.action(actionIds[n.actionSlot], n.name);
        return {};
    case NodeType::Wait: b.wait(n.duration, n.name); return {};
    case NodeType::WaitEvent: b.waitEvent(n.key, n.duration, n.name); return {};
    case NodeType::SetBlackboardValue:
        if (n.valueSlot >= values.size()) {
            return makeError(ErrorCode::ValidationFailed, "invalid value slot");
        }
        b.setBlackboard(n.key, values[n.valueSlot], n.name);
        return {};
    case NodeType::CompareBlackboardValue:
        if (n.valueSlot >= values.size()) {
            return makeError(ErrorCode::ValidationFailed, "invalid value slot");
        }
        b.compareBlackboard(n.key, n.compareOp, values[n.valueSlot], n.name);
        return {};
    case NodeType::EmitEvent:
        if (n.valueSlot >= values.size()) {
            return makeError(ErrorCode::ValidationFailed, "invalid value slot");
        }
        b.emitEvent(n.key, values[n.valueSlot], n.name);
        return {};
    case NodeType::Subtree:
    case NodeType::DynamicSubtree:
        if (n.subtreeSlot >= subtreeIds.size() || n.subtreeSlot >= bindings.size()) {
            return makeError(ErrorCode::ValidationFailed, "invalid subtree slot");
        }
        b.dynamicSubtree(subtreeIds[n.subtreeSlot], bindings[n.subtreeSlot], n.name);
        return {};
    case NodeType::CustomNode:
        return makeError(ErrorCode::Unsupported, "CustomNode with native callback cannot be serialized");
    }

    const u32 end = idx + n.subtreeSize;
    if (end > nodes.size() || end <= idx + 1) {
        return makeError(ErrorCode::ValidationFailed, "invalid subtreeSize in serialized behavior tree");
    }
    u32 child = idx + 1;
    while (child < end) {
        if (nodes[child].subtreeSize == 0) {
            return makeError(ErrorCode::ValidationFailed, "zero subtreeSize in serialized behavior tree");
        }
        if (auto r = rebuildBtNode(b, nodes, conds, actionIds, values, subtreeIds, bindings, child, depth + 1, maxDepth);
            !r) {
            return r;
        }
        child += nodes[child].subtreeSize;
    }
    if (isComposite(n.type)) {
        b.end();
    }
    return {};
}

} // namespace

// ---- StateMachine Binary ----------------------------------------------------------------------------------------

Result<std::vector<u8>> serializeStateMachineBinary(const StateMachineDefinition& def,
                                                    const SerializationOptions& options) {
    BinWriter w;
    w.name(def.name());
    w.u32v(def.version());
    w.u32v(def.revision());
    w.u32v(def.maxTransitionsPerTick());
    w.u8v(static_cast<u8>(def.transitionOrder()));
    w.name(def.states()[def.initialState()].desc.id);

    w.u32v(static_cast<u32>(options.metadata.size()));
    for (const auto& [k, v] : options.metadata) {
        w.str(k);
        w.str(v);
    }

    w.u32v(static_cast<u32>(def.states().size()));
    for (const auto& st : def.states()) {
        const auto& d = st.desc;
        w.name(d.id);
        w.name(d.parent);
        w.u8v(static_cast<u8>(d.kind));
        w.name(d.initialChild);
        w.name(d.historyDefault);
        w.name(d.activity);
        w.u8v(d.final ? 1 : 0);
        w.u8v(static_cast<u8>(d.finalStatus));
        w.u32v(static_cast<u32>(d.deferredEvents.size()));
        for (Name ev : d.deferredEvents) {
            w.name(ev);
        }
        w.u32v(static_cast<u32>(d.forkTargets.size()));
        for (Name ft : d.forkTargets) {
            w.name(ft);
        }
    }

    w.u32v(static_cast<u32>(def.transitions().size()));
    for (const auto& tr : def.transitions()) {
        const auto& d = tr.desc;
        w.name(d.from);
        w.name(d.to);
        w.u8v(static_cast<u8>(d.trigger));
        w.name(d.event);
        w.condition(d.guard);
        w.i64v(d.timeout.count());
        w.i32v(d.priority);
        w.u8v(static_cast<u8>(d.kind));
    }

    return w.finish(kKindFsm);
}

Result<std::shared_ptr<const StateMachineDefinition>> deserializeStateMachineBinary(std::span<const u8> data,
                                                                                    const DeserializationContext& ctx) {
    BinReader r(data, ctx.options.maxNestingDepth);
    if (auto h = r.validateHeader(kKindFsm, ctx.options.maxInputBytes); !h) {
        return std::unexpected(h.error());
    }
    const Name defName = r.name();
    const u32 ver = r.u32v();
    const u32 rev = r.u32v();
    const u32 maxTrans = r.u32v();
    const auto order = static_cast<TransitionOrder>(r.u8v());
    const Name initial = r.name();

    const u32 metaCount = r.u32v();
    if (!r.ok() || metaCount > kMaxArrayLen) {
        return makeError(ErrorCode::ValidationFailed, "invalid metadata count");
    }
    for (u32 i = 0; i < metaCount && r.ok(); ++i) {
        (void)r.str();
        (void)r.str();
    }

    StateMachineBuilder b(defName);
    b.version(ver).revision(rev).maxTransitionsPerTick(maxTrans).transitionOrder(order).initial(initial);

    const u32 stateCount = r.u32v();
    if (!r.ok() || stateCount > kMaxArrayLen) {
        return makeError(ErrorCode::ValidationFailed, "invalid state count");
    }
    for (u32 i = 0; i < stateCount && r.ok(); ++i) {
        StateDesc d;
        d.id = r.name();
        d.parent = r.name();
        d.kind = static_cast<StateKind>(r.u8v());
        d.initialChild = r.name();
        d.historyDefault = r.name();
        d.activity = r.name();
        d.final = r.u8v() != 0;
        d.finalStatus = static_cast<Status>(r.u8v());
        const u32 defEvCount = r.u32v();
        if (!r.ok() || defEvCount > kMaxArrayLen) {
            return makeError(ErrorCode::ValidationFailed, "invalid deferred event count");
        }
        d.deferredEvents.reserve(defEvCount);
        for (u32 k = 0; k < defEvCount && r.ok(); ++k) {
            d.deferredEvents.push_back(r.name());
        }
        const u32 forkCount = r.u32v();
        if (!r.ok() || forkCount > kMaxArrayLen) {
            return makeError(ErrorCode::ValidationFailed, "invalid fork target count");
        }
        d.forkTargets.reserve(forkCount);
        for (u32 k = 0; k < forkCount && r.ok(); ++k) {
            d.forkTargets.push_back(r.name());
        }
        b.state(std::move(d));
    }

    const u32 transCount = r.u32v();
    if (!r.ok() || transCount > kMaxArrayLen) {
        return makeError(ErrorCode::ValidationFailed, "invalid transition count");
    }
    for (u32 i = 0; i < transCount && r.ok(); ++i) {
        TransitionDesc t;
        t.from = r.name();
        t.to = r.name();
        t.trigger = static_cast<TransitionTrigger>(r.u8v());
        t.event = r.name();
        auto cond = r.condition(ctx.conditions);
        if (!cond) {
            return std::unexpected(cond.error());
        }
        t.guard = std::move(*cond);
        t.timeout = Duration{r.i64v()};
        t.priority = r.i32v();
        t.kind = static_cast<TransitionKind>(r.u8v());
        b.transition(std::move(t));
    }
    if (!r.ok()) {
        return makeError(ErrorCode::ValidationFailed, r.error());
    }
    return b.build(ctx.actions);
}

// ---- StateMachine JSON ------------------------------------------------------------------------------------------

Result<std::string> serializeStateMachineJson(const StateMachineDefinition& def, const SerializationOptions& options) {
    std::string out = "{\"formatVersion\":";
    out += std::to_string(kSerializationFormatVersion);
    out += ",\"kind\":\"StateMachine\",\"name\":";
    writeJsonName(out, def.name());
    out += ",\"version\":" + std::to_string(def.version()) + ",\"revision\":" + std::to_string(def.revision());
    out += ",\"maxTransitionsPerTick\":" + std::to_string(def.maxTransitionsPerTick());
    out += ",\"transitionOrder\":" + std::to_string(static_cast<u32>(def.transitionOrder()));
    out += ",\"initial\":";
    writeJsonName(out, def.states()[def.initialState()].desc.id);
    if (!options.metadata.empty()) {
        out += ",\"metadata\":{";
        for (usize i = 0; i < options.metadata.size(); ++i) {
            if (i) {
                out += ',';
            }
            escapeJsonString(out, options.metadata[i].first);
            out += ':';
            escapeJsonString(out, options.metadata[i].second);
        }
        out += '}';
    }
    out += ",\"states\":[";
    for (usize i = 0; i < def.states().size(); ++i) {
        if (i) {
            out += ',';
        }
        const auto& d = def.states()[i].desc;
        out += "{\"id\":";
        writeJsonName(out, d.id);
        out += ",\"parent\":";
        writeJsonName(out, d.parent);
        out += ",\"kind\":" + std::to_string(static_cast<u32>(d.kind));
        out += ",\"initialChild\":";
        writeJsonName(out, d.initialChild);
        out += ",\"historyDefault\":";
        writeJsonName(out, d.historyDefault);
        out += ",\"activity\":";
        writeJsonName(out, d.activity);
        out += ",\"final\":";
        out += (d.final ? "true" : "false");
        out += ",\"finalStatus\":" + std::to_string(static_cast<u32>(d.finalStatus));
        out += ",\"deferredEvents\":[";
        for (usize k = 0; k < d.deferredEvents.size(); ++k) {
            if (k) {
                out += ',';
            }
            writeJsonName(out, d.deferredEvents[k]);
        }
        out += "],\"forkTargets\":[";
        for (usize k = 0; k < d.forkTargets.size(); ++k) {
            if (k) {
                out += ',';
            }
            writeJsonName(out, d.forkTargets[k]);
        }
        out += "]}";
    }
    out += "],\"transitions\":[";
    for (usize i = 0; i < def.transitions().size(); ++i) {
        if (i) {
            out += ',';
        }
        const auto& d = def.transitions()[i].desc;
        out += "{\"from\":";
        writeJsonName(out, d.from);
        out += ",\"to\":";
        writeJsonName(out, d.to);
        out += ",\"trigger\":" + std::to_string(static_cast<u32>(d.trigger));
        out += ",\"event\":";
        writeJsonName(out, d.event);
        out += ",\"guard\":";
        writeJsonCondition(out, d.guard);
        out += ",\"timeout\":" + std::to_string(d.timeout.count());
        out += ",\"priority\":" + std::to_string(d.priority);
        out += ",\"kind\":" + std::to_string(static_cast<u32>(d.kind));
        out += '}';
    }
    out += "]}";
    return out;
}

Result<std::shared_ptr<const StateMachineDefinition>> deserializeStateMachineJson(std::string_view json,
                                                                                  const DeserializationContext& ctx) {
    if (json.size() > ctx.options.maxInputBytes) {
        return makeError(ErrorCode::OutOfRange, "JSON input exceeds maxInputBytes");
    }
    JsonParser parser(json, ctx.options.maxNestingDepth);
    auto rootRes = parser.parse();
    if (!rootRes) {
        return std::unexpected(rootRes.error());
    }
    const JsonVal& root = *rootRes;
    if (root.kind != JsonVal::Kind::Object) {
        return makeError(ErrorCode::ValidationFailed, "JSON root must be an object");
    }
    const auto* fver = root.field("formatVersion");
    if (fver == nullptr || fver->asU64() != kSerializationFormatVersion) {
        return makeError(ErrorCode::VersionMismatch, "unsupported JSON formatVersion");
    }
    const auto* kind = root.field("kind");
    if (kind == nullptr || kind->str != "StateMachine") {
        return makeError(ErrorCode::ValidationFailed, "JSON kind is not StateMachine");
    }

    StateMachineBuilder b(parseJsonName(root.field("name")));
    if (const auto* v = root.field("version")) {
        b.version(static_cast<u32>(v->asU64(1)));
    }
    if (const auto* r = root.field("revision")) {
        b.revision(static_cast<u32>(r->asU64(1)));
    }
    if (const auto* m = root.field("maxTransitionsPerTick")) {
        b.maxTransitionsPerTick(static_cast<u32>(m->asU64(16)));
    }
    if (const auto* o = root.field("transitionOrder")) {
        b.transitionOrder(static_cast<TransitionOrder>(o->asU64(0)));
    }
    b.initial(parseJsonName(root.field("initial")));

    const auto* states = root.field("states");
    if (states == nullptr || states->kind != JsonVal::Kind::Array) {
        return makeError(ErrorCode::ValidationFailed, "missing states array in JSON");
    }
    for (const auto& js : states->arr) {
        StateDesc d;
        d.id = parseJsonName(js.field("id"));
        d.parent = parseJsonName(js.field("parent"));
        d.kind = static_cast<StateKind>(js.field("kind") ? js.field("kind")->asU64() : 0);
        d.initialChild = parseJsonName(js.field("initialChild"));
        d.historyDefault = parseJsonName(js.field("historyDefault"));
        d.activity = parseJsonName(js.field("activity"));
        d.final = js.field("final") ? js.field("final")->asBool() : false;
        d.finalStatus = static_cast<Status>(js.field("finalStatus") ? js.field("finalStatus")->asU64(2) : 2);
        if (const auto* de = js.field("deferredEvents"); de != nullptr && de->kind == JsonVal::Kind::Array) {
            for (const auto& e : de->arr) {
                d.deferredEvents.push_back(parseJsonName(&e));
            }
        }
        if (const auto* ft = js.field("forkTargets"); ft != nullptr && ft->kind == JsonVal::Kind::Array) {
            for (const auto& e : ft->arr) {
                d.forkTargets.push_back(parseJsonName(&e));
            }
        }
        b.state(std::move(d));
    }

    if (const auto* trans = root.field("transitions"); trans != nullptr && trans->kind == JsonVal::Kind::Array) {
        for (const auto& jt : trans->arr) {
            TransitionDesc t;
            t.from = parseJsonName(jt.field("from"));
            t.to = parseJsonName(jt.field("to"));
            t.trigger = static_cast<TransitionTrigger>(jt.field("trigger") ? jt.field("trigger")->asU64() : 0);
            t.event = parseJsonName(jt.field("event"));
            auto cond = parseJsonCondition(jt.field("guard"), ctx.conditions);
            if (!cond) {
                return std::unexpected(cond.error());
            }
            t.guard = std::move(*cond);
            t.timeout = Duration{jt.field("timeout") ? jt.field("timeout")->asI64() : 0};
            t.priority = static_cast<i32>(jt.field("priority") ? jt.field("priority")->asI64() : 0);
            t.kind = static_cast<TransitionKind>(jt.field("kind") ? jt.field("kind")->asU64() : 0);
            b.transition(std::move(t));
        }
    }
    return b.build(ctx.actions);
}

// ---- BehaviorTree Binary ----------------------------------------------------------------------------------------

Result<std::vector<u8>> serializeBehaviorTreeBinary(const BehaviorTreeDefinition& def,
                                                    const SerializationOptions& options) {
    BinWriter w;
    w.name(def.name());
    w.u32v(def.version());
    w.u32v(def.revision());

    w.u32v(static_cast<u32>(options.metadata.size()));
    for (const auto& [k, v] : options.metadata) {
        w.str(k);
        w.str(v);
    }

    const auto nodes = def.nodes();
    w.u32v(static_cast<u32>(nodes.size()));
    for (const auto& n : nodes) {
        if (n.type == NodeType::CustomNode) {
            return makeError(ErrorCode::Unsupported, "CustomNode with native callback cannot be serialized");
        }
        w.u8v(static_cast<u8>(n.type));
        w.u32v(n.subtreeSize);
        w.u32v(n.param);
        w.u32v(n.param2);
        w.i64v(n.duration.count());
        w.name(n.name);
        w.u8v(static_cast<u8>(n.abortPolicy));
        w.u8v(static_cast<u8>(n.compareOp));
        w.name(n.key);
        w.f64v(n.weight);
        w.i32v(n.priority);

        const bool hasCond = n.condition != BehaviorTreeDefinition::kNone;
        w.u8v(hasCond ? 1 : 0);
        if (hasCond) {
            w.condition(def.condition(n.condition));
        }
        const bool hasAct = n.actionSlot != BehaviorTreeDefinition::kNone;
        w.u8v(hasAct ? 1 : 0);
        if (hasAct) {
            w.name(def.action(n.actionSlot)->id);
        }
        const bool hasVal = n.valueSlot != BehaviorTreeDefinition::kNone;
        w.u8v(hasVal ? 1 : 0);
        if (hasVal) {
            w.value(def.value(n.valueSlot));
        }
        const bool hasSub = n.subtreeSlot != BehaviorTreeDefinition::kNone;
        w.u8v(hasSub ? 1 : 0);
        if (hasSub) {
            const auto& sub = def.subtree(n.subtreeSlot);
            w.name(sub.id);
            w.u8v(sub.binding.localScope ? 1 : 0);
            w.u32v(static_cast<u32>(sub.binding.inputMappings.size()));
            for (const auto& [a, b] : sub.binding.inputMappings) {
                w.name(a);
                w.name(b);
            }
            w.u32v(static_cast<u32>(sub.binding.outputMappings.size()));
            for (const auto& [a, b] : sub.binding.outputMappings) {
                w.name(a);
                w.name(b);
            }
            w.u32v(static_cast<u32>(sub.binding.parameters.size()));
            for (const auto& [k, val] : sub.binding.parameters) {
                w.name(k);
                w.value(val);
            }
        }
    }
    return w.finish(kKindBt);
}

Result<std::shared_ptr<const BehaviorTreeDefinition>> deserializeBehaviorTreeBinary(std::span<const u8> data,
                                                                                    const DeserializationContext& ctx) {
    if (ctx.actions == nullptr) {
        return makeError(ErrorCode::InvalidArgument, "BehaviorTree deserialization requires ActionRegistry");
    }
    BinReader r(data, ctx.options.maxNestingDepth);
    if (auto h = r.validateHeader(kKindBt, ctx.options.maxInputBytes); !h) {
        return std::unexpected(h.error());
    }
    const Name defName = r.name();
    const u32 ver = r.u32v();
    const u32 rev = r.u32v();
    const u32 metaCount = r.u32v();
    if (!r.ok() || metaCount > kMaxArrayLen) {
        return makeError(ErrorCode::ValidationFailed, "invalid metadata count");
    }
    for (u32 i = 0; i < metaCount && r.ok(); ++i) {
        (void)r.str();
        (void)r.str();
    }

    const u32 nodeCount = r.u32v();
    if (!r.ok() || nodeCount == 0 || nodeCount > BehaviorTreeDefinition::kMaxNodes) {
        return makeError(ErrorCode::ValidationFailed, "invalid behavior tree node count");
    }
    std::vector<BehaviorTreeDefinition::Node> nodes(nodeCount);
    std::vector<Condition> conds;
    std::vector<Name> actionIds;
    std::vector<Value> values;
    std::vector<Name> subtreeIds;
    std::vector<SubtreeBinding> bindings;

    for (u32 i = 0; i < nodeCount && r.ok(); ++i) {
        auto& n = nodes[i];
        n.type = static_cast<NodeType>(r.u8v());
        n.subtreeSize = r.u32v();
        n.param = r.u32v();
        n.param2 = r.u32v();
        n.duration = Duration{r.i64v()};
        n.name = r.name();
        n.abortPolicy = static_cast<AbortPolicy>(r.u8v());
        n.compareOp = static_cast<CompareOp>(r.u8v());
        n.key = r.name();
        n.weight = r.f64v();
        n.priority = r.i32v();

        if (r.u8v() != 0) {
            auto c = r.condition(ctx.conditions);
            if (!c) {
                return std::unexpected(c.error());
            }
            n.condition = static_cast<u32>(conds.size());
            conds.push_back(std::move(*c));
        }
        if (r.u8v() != 0) {
            n.actionSlot = static_cast<u32>(actionIds.size());
            actionIds.push_back(r.name());
        }
        if (r.u8v() != 0) {
            n.valueSlot = static_cast<u32>(values.size());
            values.push_back(r.value());
        }
        if (r.u8v() != 0) {
            n.subtreeSlot = static_cast<u32>(subtreeIds.size());
            subtreeIds.push_back(r.name());
            SubtreeBinding bind;
            bind.localScope = r.u8v() != 0;
            const u32 inC = r.u32v();
            for (u32 k = 0; k < inC && r.ok(); ++k) {
                Name a = r.name();
                Name b = r.name();
                bind.inputMappings.emplace_back(a, b);
            }
            const u32 outC = r.u32v();
            for (u32 k = 0; k < outC && r.ok(); ++k) {
                Name a = r.name();
                Name b = r.name();
                bind.outputMappings.emplace_back(a, b);
            }
            const u32 pC = r.u32v();
            for (u32 k = 0; k < pC && r.ok(); ++k) {
                Name kName = r.name();
                Value val = r.value();
                bind.parameters.emplace_back(kName, std::move(val));
            }
            bindings.push_back(std::move(bind));
        }
    }
    if (!r.ok()) {
        return makeError(ErrorCode::ValidationFailed, r.error());
    }

    BehaviorTreeBuilder b(defName);
    b.version(ver).revision(rev);
    if (auto res = rebuildBtNode(b, nodes, conds, actionIds, values, subtreeIds, bindings, 0, 0,
                                 ctx.options.maxNestingDepth);
        !res) {
        return std::unexpected(res.error());
    }
    return b.build(*ctx.actions);
}

// ---- BehaviorTree JSON ------------------------------------------------------------------------------------------

Result<std::string> serializeBehaviorTreeJson(const BehaviorTreeDefinition& def, const SerializationOptions& options) {
    std::string out = "{\"formatVersion\":";
    out += std::to_string(kSerializationFormatVersion);
    out += ",\"kind\":\"BehaviorTree\",\"name\":";
    writeJsonName(out, def.name());
    out += ",\"version\":" + std::to_string(def.version()) + ",\"revision\":" + std::to_string(def.revision());
    if (!options.metadata.empty()) {
        out += ",\"metadata\":{";
        for (usize i = 0; i < options.metadata.size(); ++i) {
            if (i) {
                out += ',';
            }
            escapeJsonString(out, options.metadata[i].first);
            out += ':';
            escapeJsonString(out, options.metadata[i].second);
        }
        out += '}';
    }
    out += ",\"nodes\":[";
    const auto nodes = def.nodes();
    for (usize i = 0; i < nodes.size(); ++i) {
        if (i) {
            out += ',';
        }
        const auto& n = nodes[i];
        if (n.type == NodeType::CustomNode) {
            return makeError(ErrorCode::Unsupported, "CustomNode with native callback cannot be serialized");
        }
        out += "{\"type\":" + std::to_string(static_cast<u32>(n.type));
        out += ",\"subtreeSize\":" + std::to_string(n.subtreeSize);
        out += ",\"param\":" + std::to_string(n.param);
        out += ",\"param2\":" + std::to_string(n.param2);
        out += ",\"duration\":" + std::to_string(n.duration.count());
        out += ",\"name\":";
        writeJsonName(out, n.name);
        out += ",\"abortPolicy\":" + std::to_string(static_cast<u32>(n.abortPolicy));
        out += ",\"compareOp\":" + std::to_string(static_cast<u32>(n.compareOp));
        out += ",\"key\":";
        writeJsonName(out, n.key);
        char buf[64];
        std::snprintf(buf, sizeof(buf), ",\"weight\":%.17g", n.weight);
        out += buf;
        out += ",\"priority\":" + std::to_string(n.priority);
        if (n.condition != BehaviorTreeDefinition::kNone) {
            out += ",\"condition\":";
            writeJsonCondition(out, def.condition(n.condition));
        }
        if (n.actionSlot != BehaviorTreeDefinition::kNone) {
            out += ",\"action\":";
            writeJsonName(out, def.action(n.actionSlot)->id);
        }
        if (n.valueSlot != BehaviorTreeDefinition::kNone) {
            out += ",\"value\":";
            writeJsonValue(out, def.value(n.valueSlot));
        }
        if (n.subtreeSlot != BehaviorTreeDefinition::kNone) {
            const auto& sub = def.subtree(n.subtreeSlot);
            out += ",\"subtreeId\":";
            writeJsonName(out, sub.id);
            out += ",\"localScope\":";
            out += (sub.binding.localScope ? "true" : "false");
        }
        out += '}';
    }
    out += "]}";
    return out;
}

Result<std::shared_ptr<const BehaviorTreeDefinition>> deserializeBehaviorTreeJson(std::string_view json,
                                                                                  const DeserializationContext& ctx) {
    if (ctx.actions == nullptr) {
        return makeError(ErrorCode::InvalidArgument, "BehaviorTree deserialization requires ActionRegistry");
    }
    if (json.size() > ctx.options.maxInputBytes) {
        return makeError(ErrorCode::OutOfRange, "JSON input exceeds maxInputBytes");
    }
    JsonParser parser(json, ctx.options.maxNestingDepth);
    auto rootRes = parser.parse();
    if (!rootRes) {
        return std::unexpected(rootRes.error());
    }
    const JsonVal& root = *rootRes;
    if (root.kind != JsonVal::Kind::Object) {
        return makeError(ErrorCode::ValidationFailed, "JSON root must be an object");
    }
    const auto* fver = root.field("formatVersion");
    if (fver == nullptr || fver->asU64() != kSerializationFormatVersion) {
        return makeError(ErrorCode::VersionMismatch, "unsupported JSON formatVersion");
    }
    const auto* kind = root.field("kind");
    if (kind == nullptr || kind->str != "BehaviorTree") {
        return makeError(ErrorCode::ValidationFailed, "JSON kind is not BehaviorTree");
    }
    const auto* jnodes = root.field("nodes");
    if (jnodes == nullptr || jnodes->kind != JsonVal::Kind::Array || jnodes->arr.empty()) {
        return makeError(ErrorCode::ValidationFailed, "missing or empty nodes array in JSON");
    }

    std::vector<BehaviorTreeDefinition::Node> nodes(jnodes->arr.size());
    std::vector<Condition> conds;
    std::vector<Name> actionIds;
    std::vector<Value> values;
    std::vector<Name> subtreeIds;
    std::vector<SubtreeBinding> bindings;

    for (usize i = 0; i < jnodes->arr.size(); ++i) {
        const auto& jn = jnodes->arr[i];
        auto& n = nodes[i];
        n.type = static_cast<NodeType>(jn.field("type") ? jn.field("type")->asU64() : 0);
        n.subtreeSize = static_cast<u32>(jn.field("subtreeSize") ? jn.field("subtreeSize")->asU64(1) : 1);
        n.param = static_cast<u32>(jn.field("param") ? jn.field("param")->asU64() : 0);
        n.param2 = static_cast<u32>(jn.field("param2") ? jn.field("param2")->asU64() : 0);
        n.duration = Duration{jn.field("duration") ? jn.field("duration")->asI64() : 0};
        n.name = parseJsonName(jn.field("name"));
        n.abortPolicy = static_cast<AbortPolicy>(jn.field("abortPolicy") ? jn.field("abortPolicy")->asU64() : 0);
        n.compareOp = static_cast<CompareOp>(jn.field("compareOp") ? jn.field("compareOp")->asU64() : 0);
        n.key = parseJsonName(jn.field("key"));
        n.weight = jn.field("weight") ? jn.field("weight")->asF64(1.0) : 1.0;
        n.priority = static_cast<i32>(jn.field("priority") ? jn.field("priority")->asI64() : 0);

        if (const auto* jc = jn.field("condition")) {
            auto c = parseJsonCondition(jc, ctx.conditions);
            if (!c) {
                return std::unexpected(c.error());
            }
            n.condition = static_cast<u32>(conds.size());
            conds.push_back(std::move(*c));
        }
        if (const auto* ja = jn.field("action")) {
            n.actionSlot = static_cast<u32>(actionIds.size());
            actionIds.push_back(parseJsonName(ja));
        }
        if (const auto* jv = jn.field("value")) {
            n.valueSlot = static_cast<u32>(values.size());
            values.push_back(parseJsonValue(jv));
        }
        if (const auto* js = jn.field("subtreeId")) {
            n.subtreeSlot = static_cast<u32>(subtreeIds.size());
            subtreeIds.push_back(parseJsonName(js));
            SubtreeBinding bind;
            bind.localScope = jn.field("localScope") ? jn.field("localScope")->asBool() : false;
            bindings.push_back(std::move(bind));
        }
    }

    BehaviorTreeBuilder b(parseJsonName(root.field("name")));
    if (const auto* v = root.field("version")) {
        b.version(static_cast<u32>(v->asU64(1)));
    }
    if (const auto* r = root.field("revision")) {
        b.revision(static_cast<u32>(r->asU64(1)));
    }
    if (auto res = rebuildBtNode(b, nodes, conds, actionIds, values, subtreeIds, bindings, 0, 0,
                                 ctx.options.maxNestingDepth);
        !res) {
        return std::unexpected(res.error());
    }
    return b.build(*ctx.actions);
}

// ---- Blackboard Schema Binary -----------------------------------------------------------------------------------

Result<std::vector<u8>> serializeSchemaBinary(std::span<const KeySchema> schema) {
    BinWriter w;
    w.u32v(static_cast<u32>(schema.size()));
    for (const auto& s : schema) {
        w.name(s.key);
        w.u8v(static_cast<u8>(s.type));
        w.u8v(s.readOnly ? 1 : 0);
        w.value(s.defaultValue);
    }
    return w.finish(kKindSchema);
}

Result<std::vector<KeySchema>> deserializeSchemaBinary(std::span<const u8> data, const SerializationOptions& options) {
    BinReader r(data, options.maxNestingDepth);
    if (auto h = r.validateHeader(kKindSchema, options.maxInputBytes); !h) {
        return std::unexpected(h.error());
    }
    const u32 count = r.u32v();
    if (!r.ok() || count > kMaxArrayLen) {
        return makeError(ErrorCode::ValidationFailed, "invalid schema count");
    }
    std::vector<KeySchema> out;
    out.reserve(count);
    for (u32 i = 0; i < count && r.ok(); ++i) {
        KeySchema ks;
        ks.key = r.name();
        ks.type = static_cast<ValueType>(r.u8v());
        ks.readOnly = r.u8v() != 0;
        ks.defaultValue = r.value();
        out.push_back(std::move(ks));
    }
    if (!r.ok()) {
        return makeError(ErrorCode::ValidationFailed, r.error());
    }
    return out;
}

} // namespace cognoryta
