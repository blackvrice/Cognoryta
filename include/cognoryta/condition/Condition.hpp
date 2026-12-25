#pragma once
// Condition — 모든 의사결정 알고리즘이 함께 쓰는 조건 (Action 타깃).
//
//   using namespace cognoryta::literals;
//   Condition lowHp   = Condition::compare("health"_n, CompareOp::Less, 30.0);
//   Condition sees    = Condition::isTrue("enemyVisible"_n);
//   Condition attack  = sees && !lowHp;                         // AND · OR · NOT
//   Condition either  = Condition::xorOf(a, b);
//   Condition custom  = Condition::custom("Armed"_n, [](const TickContext& c) { return ...; });
//   bool ok = attack.evaluate(ctx);
//   std::string why = attack.describe();                        // "(enemyVisible && !(health < 30))"
//
// 종류: Constant · IsTrue (Bool 키) · Exists · Compare (키 op 값) · CompareKeys (키 op 키) · Range (lo ≤ 키 ≤ hi) ·
//       ElapsedSince (now - Timestamp 키 ≥ d: Timeout) · EventReceived (이번 tick inbox) · Custom (함수) ·
//       And · Or · Not · Xor.
// 비교 규칙: 두 값이 모두 수치 (Bool · Int · UInt · Float · Duration · Timestamp · Enum) 면 f64 로 비교한다.
//   아니면 Equal · NotEqual 만 의미가 있다 (값 비교). 키가 없으면 비교는 false (NotEqual 도 false).
// 구조: 불변 평탄 배열 (노드 + 자식 범위) 을 shared_ptr 로 나눈다 — 복사가 싸고 여러 스레드에서 동시에 평가해도 된다
//   (Custom 함수가 스레드 안전하다면). 깊이는 kMaxDepth 까지 — 넘으면 valid() 가 false 이고 BT · FSM 빌더가 거부한다.
// 빈 Condition (기본 생성) 은 항상 true.

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <cognoryta/context/Context.hpp>
#include <cognoryta/core/Name.hpp>
#include <cognoryta/core/Types.hpp>
#include <cognoryta/value/Value.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

enum class CompareOp : u8 { Equal = 0, NotEqual, Less, LessEqual, Greater, GreaterEqual };
[[nodiscard]] const char* compareOpSymbol(CompareOp op) noexcept;
// 두 값을 위 비교 규칙으로 비교한다
[[nodiscard]] bool compareValues(const Value& a, CompareOp op, const Value& b) noexcept;

using ConditionFn = std::function<bool(const TickContext&)>;

// 직렬화 · 검사기용 조건 노드 설명 (함수 포인터는 저장하지 않고 Custom ID 로만 식별)
enum class ConditionKind : u8 {
    Constant = 0,
    IsTrue,
    Exists,
    Compare,
    CompareKeys,
    Range,
    Elapsed,
    Event,
    Custom,
    And,
    Or,
    Not,
    Xor,
};

struct ConditionNodeDesc {
    ConditionKind kind = ConditionKind::Constant;
    CompareOp op = CompareOp::Equal;
    bool constant = true;
    Name key;
    Name key2;
    Value value;
    f64 lo = 0;
    f64 hi = 0;
    Duration duration{0};
    std::vector<u32> children;
};

struct ConditionSpec {
    std::vector<ConditionNodeDesc> nodes;
    u32 root = 0;
};

// Custom Condition 을 안정적인 ID 로 등록 · 역직렬화 시 재연결한다.
class ConditionRegistry {
public:
    VoidResult add(Name id, ConditionFn fn);
    VoidResult replace(Name id, ConditionFn fn);
    bool remove(Name id);
    [[nodiscard]] ConditionFn find(Name id) const;
    [[nodiscard]] usize size() const noexcept { return m_fns.size(); }

private:
    std::unordered_map<Name, ConditionFn> m_fns;
};

namespace detail {
struct ConditionProgram;
}
struct ConditionAccess;

class Condition {
public:
    static constexpr u32 kMaxDepth = 64;

    Condition() = default; // 항상 true

    [[nodiscard]] static Condition constant(bool value);
    [[nodiscard]] static Condition isTrue(Name key);
    [[nodiscard]] static Condition exists(Name key);
    [[nodiscard]] static Condition compare(Name key, CompareOp op, Value rhs);
    [[nodiscard]] static Condition compareKeys(Name lhs, CompareOp op, Name rhs);
    [[nodiscard]] static Condition inRange(Name key, f64 lo, f64 hi);
    [[nodiscard]] static Condition elapsedSince(Name timestampKey, Duration d);
    [[nodiscard]] static Condition eventReceived(Name eventType);
    [[nodiscard]] static Condition custom(Name id, ConditionFn fn);

    [[nodiscard]] static Condition allOf(const std::vector<Condition>& conditions);
    [[nodiscard]] static Condition anyOf(const std::vector<Condition>& conditions);
    [[nodiscard]] static Condition notOf(const Condition& c);
    [[nodiscard]] static Condition xorOf(const Condition& a, const Condition& b);

    friend Condition operator&&(const Condition& a, const Condition& b) { return allOf({a, b}); }
    friend Condition operator||(const Condition& a, const Condition& b) { return anyOf({a, b}); }
    friend Condition operator!(const Condition& c) { return notOf(c); }

    [[nodiscard]] bool evaluate(const TickContext& ctx) const;
    [[nodiscard]] bool empty() const noexcept { return m_program == nullptr; }
    [[nodiscard]] bool valid() const noexcept;
    [[nodiscard]] u32 depth() const noexcept;
    [[nodiscard]] usize nodeCount() const noexcept;
    [[nodiscard]] std::string describe() const;
    // 조건이 참조하는 Blackboard 키 · 이벤트 목록 (중복 제거, 정렬) — Observer Abort 구독용
    [[nodiscard]] std::vector<Name> referencedKeys() const;
    [[nodiscard]] std::vector<Name> referencedEvents() const;
    // 직렬화용 구조 내보내기 / 복원 (Custom 조건은 ConditionRegistry 에서 ID 로 재연결)
    [[nodiscard]] ConditionSpec exportSpec() const;
    [[nodiscard]] static Result<Condition> fromSpec(const ConditionSpec& spec,
                                                    const ConditionRegistry* registry = nullptr);

private:
    friend struct ConditionAccess;
    explicit Condition(std::shared_ptr<const detail::ConditionProgram> p) : m_program(std::move(p)) {}
    std::shared_ptr<const detail::ConditionProgram> m_program;
};

} // namespace cognoryta
