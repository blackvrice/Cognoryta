#pragma once
// Behavior — Agent 가 실행하는 의사결정 단위의 공통 인터페이스 (Action 타깃).
//
// StateMachine (statemachine/) · BehaviorTree (behaviortree/) 가 구현하고, Agent (agent/) 는 이 인터페이스만 안다.
// 그래서 Agent 모듈은 FSM · BT 모듈에 의존하지 않고, 사용자는 필요한 모듈만 링크한다.
//
//   class MyBrain final : public Behavior { Status tick(TickContext&) override { ... } ... };
//   auto b = makeFunctionBehavior("Idle"_n, [](TickContext&) { return Status::Running; });
//
// 스레드 안전: 인스턴스는 한 번에 한 스레드만 쓴다. 서로 다른 인스턴스는 병렬로 tick 해도 된다
// (공유하는 정의 데이터는 불변).

#include <functional>
#include <memory>

#include <axiontela/utility/Fnv1a.hpp>
#include <cognoryta/context/Context.hpp>
#include <cognoryta/core/Name.hpp>
#include <cognoryta/core/Types.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

class Behavior {
public:
    virtual ~Behavior() = default;
    // Running 이면 다음 tick 에 계속. Success · Failure 면 끝 (reset 전까지 같은 결과).
    virtual Status tick(TickContext& ctx) = 0;
    // 실행 중인 Action 을 취소하고 Aborted 상태가 된다
    virtual void abort(TickContext& ctx) = 0;
    // 처음 상태로 (실행 중이면 먼저 abort 한다)
    virtual void reset() = 0;
    [[nodiscard]] virtual Status status() const noexcept = 0;
    // 종류 이름 ("StateMachine" · "BehaviorTree" · 사용자)
    [[nodiscard]] virtual Name kind() const noexcept = 0;
    // 결정론 상태 해시 (기본: 상태만)
    virtual void hash(axiontela::Fnv1a64& h) const { h.byte(static_cast<u8>(status())); }
};

// 함수 하나로 된 Behavior
[[nodiscard]] std::unique_ptr<Behavior> makeFunctionBehavior(Name kind, std::function<Status(TickContext&)> fn);

} // namespace cognoryta
