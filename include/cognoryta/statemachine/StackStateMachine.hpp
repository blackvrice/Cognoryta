#pragma once
// Stack Finite State Machine (StateMachine 타깃).
//
// 기존 상태를 보존하면서 임시 상태로 Push 한 뒤 Pop 으로 이전 상태로 복귀할 수 있다.
//   - PushState: 현재 top 상태를 일시 정지 (활동 Action suspend) 후 새 상태 진입
//   - PopState: 현재 top 상태 종료 (활동 Action cancel + onExit) 후 이전 상태 재개 (활동 Action resume)
//   - ReplaceState: 현재 top 상태 종료 후 새 상태로 교체
//   - PeekState / ClearStack / Suspend / Resume / Maximum Stack Depth
//
// 스레드 안전: 정의는 불변 공유, 인스턴스는 한 스레드가 쓴다.

#include <memory>
#include <vector>

#include <cognoryta/statemachine/StateMachine.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

class StackStateMachine final : public Behavior {
public:
    static constexpr u32 kDefaultMaxDepth = 32;

    explicit StackStateMachine(std::shared_ptr<const StateMachineDefinition> definition,
                               std::shared_ptr<const ActionRegistry> registry = nullptr,
                               u32 maxDepth = kDefaultMaxDepth);

    Status tick(TickContext& ctx) override;
    void abort(TickContext& ctx) override;
    void reset() override;
    [[nodiscard]] Status status() const noexcept override { return m_status; }
    [[nodiscard]] Name kind() const noexcept override;
    void hash(axiontela::Fnv1a64& h) const override;

    // --- Stack 연산 ---
    VoidResult pushState(TickContext& ctx, Name state);
    VoidResult popState(TickContext& ctx);
    VoidResult replaceState(TickContext& ctx, Name state);
    void clearStack(TickContext& ctx);

    void suspend(TickContext& ctx);
    void resume(TickContext& ctx);

    VoidResult dispatchEvent(Name event);

    [[nodiscard]] Name peekState() const noexcept;
    [[nodiscard]] std::vector<Name> stack() const; // 바닥 → 꼭대기
    [[nodiscard]] u32 depth() const noexcept { return static_cast<u32>(m_stack.size()); }
    [[nodiscard]] u32 maxDepth() const noexcept { return m_maxDepth; }
    void setMaxDepth(u32 maxDepth) noexcept { m_maxDepth = maxDepth == 0 ? 1 : maxDepth; }
    [[nodiscard]] bool empty() const noexcept { return m_stack.empty(); }
    [[nodiscard]] ActionStatus topActivityStatus() const noexcept;
    [[nodiscard]] const StateMachineDefinition& definition() const noexcept { return *m_def; }

private:
    struct Frame {
        u32 state = 0;
        Duration enterTime{0};
        ActionRunner activity;
        bool suspended = false;
    };

    void enterFrame(TickContext& ctx, Frame& f);
    void exitFrame(TickContext& ctx, Frame& f);
    [[nodiscard]] std::optional<u32> selectTransition(const TickContext& ctx, const Frame& top, Name event,
                                                      bool eventPhase) const;
    [[nodiscard]] bool transitionEnabled(const TickContext& ctx, const Frame& top,
                                         const StateMachineDefinition::Transition& t, Name event) const;

    std::shared_ptr<const StateMachineDefinition> m_def;
    std::shared_ptr<const ActionRegistry> m_registry;
    std::vector<Frame> m_stack;
    std::vector<Name> m_queue;
    std::vector<Name> m_scratchEvents;
    u32 m_maxDepth = kDefaultMaxDepth;
    Status m_status = Status::Idle;
    bool m_started = false;
    u64 m_transitionCount = 0;
};

} // namespace cognoryta
