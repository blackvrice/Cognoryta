#pragma once
// Name — 문자열 대신 쓰는 64비트 식별자 (FNV-1a 64, Axiontela Utility). Interned ID.
//
//   using namespace cognoryta::literals;
//   constexpr Name kAttack = "Attack"_n;          // 컴파일 시간에 해시 — 실행 중 문자열 비교가 없다
//   Name n = Name::intern("Patrol").value();      // 실행 중: 해시 + 역조회 표 등록 (충돌 검사)
//   std::string s = nameString(n);                // 디버그 · 추적 출력용 ("Patrol" 또는 "#3f2a...")
//
// 규칙
//   - 빈 문자열은 무효 Name (hash 0). 해시가 우연히 0 이 되는 문자열은 intern 이 거부한다.
//   - intern 은 서로 다른 문자열이 같은 해시를 가지면 AlreadyExists 를 돌려준다 (조용히 섞이지 않는다).
//   - 해시 값은 플랫폼과 무관하다 (바이트 단위 FNV-1a) — 직렬화 · C ABI 에서 안정 ID 로 쓴다.
//
// 스레드 안전: Name 은 값 타입. intern · nameString 은 내부 mutex 로 보호되어 어느 스레드에서나 부를 수 있다.

#include <compare>
#include <functional>
#include <string>
#include <string_view>

#include <axiontela/utility/Fnv1a.hpp>
#include <cognoryta/core/Types.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

class Name {
public:
    constexpr Name() noexcept = default;
    constexpr explicit Name(std::string_view text) noexcept : m_hash(text.empty() ? 0 : axiontela::fnv1a64(text)) {}

    [[nodiscard]] static constexpr Name fromHash(u64 hash) noexcept {
        Name n;
        n.m_hash = hash;
        return n;
    }
    // 해시 + 역조회 표 등록. 충돌이면 AlreadyExists, 빈 문자열이면 InvalidArgument.
    [[nodiscard]] static Result<Name> intern(std::string_view text);

    [[nodiscard]] constexpr u64 hash() const noexcept { return m_hash; }
    [[nodiscard]] constexpr bool valid() const noexcept { return m_hash != 0; }
    constexpr explicit operator bool() const noexcept { return valid(); }

    friend constexpr bool operator==(Name, Name) noexcept = default;
    friend constexpr auto operator<=>(Name, Name) noexcept = default;

private:
    u64 m_hash = 0;
};

// 등록된 문자열 (없으면 "#<16진 해시>", 무효면 "<none>")
[[nodiscard]] std::string nameString(Name name);

inline namespace literals {
[[nodiscard]] consteval Name operator""_n(const char* text, usize length) {
    return Name(std::string_view(text, length));
}
} // namespace literals

} // namespace cognoryta

template <>
struct std::hash<cognoryta::Name> {
    std::size_t operator()(cognoryta::Name n) const noexcept {
        return static_cast<std::size_t>(n.hash() ^ (n.hash() >> 32));
    }
};
