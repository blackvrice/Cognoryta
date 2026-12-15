#pragma once
// Value — 분야에 무관한 의사결정 데이터 (Value 모듈 디렉터리, Core 타깃).
//
//   Value v = 42;                          // Int (i64)
//   Value f = 0.5;                         // Float (f64)
//   Value s = std::string("idle");         // String
//   Value e = EnumValue{"Mode"_n, 2};      // Enum
//   Value a = ValueArray{Value(1), Value(2)};
//   if (auto x = v.get<i64>()) { ... *x ... }
//   auto n = f.toNumber();                 // Bool/Int/UInt/Float → f64 (그 밖은 nullopt)
//
// 타입: None · Bool · Int · UInt · Float · String · Vector3 · Enum · Timestamp · Duration · Identifier (Name) ·
//       Handle (EntityRef) · Array · Map (Object) · User.
// - Array · Map 은 불변 공유 (shared_ptr<const>) — 복사가 싸고 스냅샷이 원본과 메모리를 나눈다.
// - User 는 형식 Name + 불투명 포인터. 직렬화 · 해시는 형식 Name 과 포인터 동일성만 본다 (내용은 사용자 책임).
// - 정수 / 부호 없는 정수 / 실수는 서로 다른 타입이다 — 타입 검증 (Blackboard 스키마) 이 이를 구분한다.
//   비교 조건 (Condition) 은 toNumber() 로 수치 비교를 한다.
//
// 스레드 안전: 값 타입. 공유된 Array · Map 은 불변이라 동시에 읽어도 된다.

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <cognoryta/core/Name.hpp>
#include <cognoryta/core/Types.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

// 열거자 Duration · Timestamp 는 같은 이름의 형식과 다른 이름공간 (ValueType::) 에 있다 — GCC -Wshadow 만 막는다
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wshadow"
#endif
enum class ValueType : u8 {
    None = 0,
    Bool,
    Int,
    UInt,
    Float,
    String,
    Vector3,
    Enum,
    Timestamp,
    Duration,
    Identifier,
    Handle,
    Array,
    Map,
    User,
};
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
[[nodiscard]] const char* valueTypeName(ValueType t) noexcept;

struct Vector3 {
    f64 x = 0, y = 0, z = 0;
    friend bool operator==(const Vector3&, const Vector3&) = default;
};

struct EnumValue {
    Name type;
    i64 value = 0;
    friend bool operator==(const EnumValue&, const EnumValue&) = default;
};

// 시뮬레이션 시각 (월드 시작 기준). Duration 과 다른 타입으로 구분한다.
struct Timestamp {
    Duration time{0};
    friend bool operator==(const Timestamp&, const Timestamp&) = default;
    friend auto operator<=>(const Timestamp&, const Timestamp&) = default;
};

// 외부 객체 참조 (ECS Entity · 장비 ID · 서버 리소스 ...). Cognoryta 는 의미를 해석하지 않는다.
struct EntityRef {
    u64 value = 0;
    friend bool operator==(const EntityRef&, const EntityRef&) = default;
    friend auto operator<=>(const EntityRef&, const EntityRef&) = default;
};

struct UserValue {
    Name type;
    std::shared_ptr<const void> data;
    friend bool operator==(const UserValue& a, const UserValue& b) noexcept {
        return a.type == b.type && a.data == b.data;
    }
};

class Value;
using ValueArray = std::vector<Value>;
using ValueMap = std::vector<std::pair<Name, Value>>; // 키 순서로 정렬되어 저장된다

class Value {
public:
    Value() noexcept = default;
    Value(bool b) noexcept : m_storage(b) {}
    template <class T>
        requires(std::is_integral_v<T> && !std::is_same_v<T, bool> && std::is_signed_v<T>)
    Value(T v) noexcept : m_storage(static_cast<i64>(v)) {}
    template <class T>
        requires(std::is_integral_v<T> && !std::is_same_v<T, bool> && std::is_unsigned_v<T>)
    Value(T v) noexcept : m_storage(static_cast<u64>(v)) {}
    Value(f32 v) noexcept : m_storage(static_cast<f64>(v)) {}
    Value(f64 v) noexcept : m_storage(v) {}
    Value(std::string s) : m_storage(std::move(s)) {}
    Value(std::string_view s) : m_storage(std::string(s)) {}
    Value(const char* s) : m_storage(std::string(s != nullptr ? s : "")) {}
    Value(Vector3 v) noexcept : m_storage(v) {}
    Value(EnumValue e) noexcept : m_storage(e) {}
    Value(Timestamp t) noexcept : m_storage(t) {}
    Value(Duration d) noexcept : m_storage(d) {}
    Value(Name n) noexcept : m_storage(n) {}
    Value(EntityRef h) noexcept : m_storage(h) {}
    Value(ValueArray a);
    Value(ValueMap m); // 키로 정렬, 중복 키는 마지막 값이 남는다
    Value(UserValue u) : m_storage(std::move(u)) {}

    [[nodiscard]] ValueType type() const noexcept { return static_cast<ValueType>(m_storage.index()); }
    [[nodiscard]] bool isNone() const noexcept { return m_storage.index() == 0; }

    // 타입이 정확히 T 이면 포인터, 아니면 nullptr. T: bool i64 u64 f64 std::string Vector3 EnumValue Timestamp
    // Duration Name EntityRef UserValue
    template <class T>
    [[nodiscard]] const T* get() const noexcept {
        return std::get_if<T>(&m_storage);
    }
    template <class T>
    [[nodiscard]] static constexpr ValueType typeOf() noexcept;

    [[nodiscard]] const ValueArray* array() const noexcept;
    [[nodiscard]] const ValueMap* map() const noexcept;
    // Map 의 필드 (없으면 nullptr). 이진 검색.
    [[nodiscard]] const Value* field(Name key) const noexcept;

    // Bool (0/1) · Int · UInt · Float 를 f64 로. Duration 은 초. 그 밖은 nullopt.
    [[nodiscard]] std::optional<f64> toNumber() const noexcept;
    // 사람이 읽는 표현 (추적 · 디버그 출력용, 형식 고정 아님)
    [[nodiscard]] std::string toString() const;

    // 깊은 비교 (Array · Map 은 내용, User 는 포인터)
    friend bool operator==(const Value& a, const Value& b);

private:
    using Storage = std::variant<std::monostate, bool, i64, u64, f64, std::string, Vector3, EnumValue, Timestamp,
                                 Duration, Name, EntityRef, std::shared_ptr<const ValueArray>,
                                 std::shared_ptr<const ValueMap>, UserValue>;
    Storage m_storage;
};

template <class T>
constexpr ValueType Value::typeOf() noexcept {
    if constexpr (std::is_same_v<T, bool>) {
        return ValueType::Bool;
    } else if constexpr (std::is_same_v<T, i64>) {
        return ValueType::Int;
    } else if constexpr (std::is_same_v<T, u64>) {
        return ValueType::UInt;
    } else if constexpr (std::is_same_v<T, f64>) {
        return ValueType::Float;
    } else if constexpr (std::is_same_v<T, std::string>) {
        return ValueType::String;
    } else if constexpr (std::is_same_v<T, Vector3>) {
        return ValueType::Vector3;
    } else if constexpr (std::is_same_v<T, EnumValue>) {
        return ValueType::Enum;
    } else if constexpr (std::is_same_v<T, Timestamp>) {
        return ValueType::Timestamp;
    } else if constexpr (std::is_same_v<T, Duration>) {
        return ValueType::Duration;
    } else if constexpr (std::is_same_v<T, Name>) {
        return ValueType::Identifier;
    } else if constexpr (std::is_same_v<T, EntityRef>) {
        return ValueType::Handle;
    } else if constexpr (std::is_same_v<T, ValueArray>) {
        return ValueType::Array;
    } else if constexpr (std::is_same_v<T, ValueMap>) {
        return ValueType::Map;
    } else if constexpr (std::is_same_v<T, UserValue>) {
        return ValueType::User;
    } else {
        static_assert(sizeof(T) == 0, "unsupported Value type");
        return ValueType::None;
    }
}

// 결정론 상태 해시에 값을 먹인다 (타입 + 내용; 실수는 비트 패턴; User 는 형식 Name 만).
void hashValue(axiontela::Fnv1a64& h, const Value& v) noexcept;

// 타입이 지정된 키. 같은 이름에 다른 타입으로 접근하면 Blackboard 가 오류를 돌려준다.
//   inline constexpr Key<f64> kHealth{"health"};
template <class T>
struct Key {
    Name name;
    constexpr explicit Key(std::string_view text) noexcept : name(text) {}
    constexpr explicit Key(Name n) noexcept : name(n) {}
    static constexpr ValueType type = Value::typeOf<T>();
};

} // namespace cognoryta
