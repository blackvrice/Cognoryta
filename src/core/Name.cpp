#include <cognoryta/core/Name.hpp>

#include <cstdio>
#include <mutex>
#include <unordered_map>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {
namespace {

struct NameTable {
    std::mutex mutex;
    std::unordered_map<u64, std::string> names;
};

NameTable& table() {
    static NameTable t; // 함수 지역 정적 — 초기화 순서 문제 없음
    return t;
}

} // namespace

Result<Name> Name::intern(std::string_view text) {
    if (text.empty()) {
        return makeError(ErrorCode::InvalidArgument, "empty name");
    }
    const Name n(text);
    if (!n.valid()) {
        return makeError(ErrorCode::InvalidArgument, "name hashes to 0", std::string(text));
    }
    NameTable& t = table();
    std::lock_guard lock(t.mutex);
    auto [it, inserted] = t.names.try_emplace(n.hash(), text);
    if (!inserted && it->second != text) {
        return makeError(ErrorCode::AlreadyExists, "name hash collision with '" + it->second + "'", std::string(text));
    }
    return n;
}

std::string nameString(Name name) {
    if (!name.valid()) {
        return "<none>";
    }
    {
        NameTable& t = table();
        std::lock_guard lock(t.mutex);
        if (auto it = t.names.find(name.hash()); it != t.names.end()) {
            return it->second;
        }
    }
    char buf[24];
    std::snprintf(buf, sizeof(buf), "#%016llx", static_cast<unsigned long long>(name.hash()));
    return buf;
}

} // namespace cognoryta
