#pragma once
// 실행 예산 · 취소 · 제한 시간 (Core 모듈).
//
//   CancellationSource src;
//   ExecutionBudget budget(/*maxSteps*/ 64);
//   budget.setCancellation(src.token());
//   while (budget.consume()) { ... }          // 단계 수 · 취소 · 마감을 한 번에 검사
//   if (budget.exhausted()) { ... budget.reason() ... }
//
// - 모든 의사결정 알고리즘은 예산 안에서만 실행한다 (무제한 실행 금지). 예산이 다하면 Running 을 돌려주고
//   다음 tick 에 이어서 실행한다 — 결과가 바뀌지 않고 늦어진다.
// - 마감 (wall-clock deadline) 은 실제 시간을 쓰므로 결정론 모드에서는 쓰지 않는다 (단계 수만 쓴다).
//
// 스레드 안전: CancellationToken 은 여러 스레드에서 동시에 읽어도 된다 (원자 변수). ExecutionBudget 은 한 스레드가 쓴다.

#include <atomic>
#include <chrono>
#include <memory>

#include <cognoryta/core/Types.hpp>

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

class CancellationToken {
public:
    CancellationToken() = default;
    [[nodiscard]] bool cancelled() const noexcept {
        return m_flag != nullptr && m_flag->load(std::memory_order_acquire);
    }
    [[nodiscard]] bool canBeCancelled() const noexcept { return m_flag != nullptr; }

private:
    friend class CancellationSource;
    explicit CancellationToken(std::shared_ptr<std::atomic<bool>> flag) : m_flag(std::move(flag)) {}
    std::shared_ptr<std::atomic<bool>> m_flag;
};

class CancellationSource {
public:
    CancellationSource() : m_flag(std::make_shared<std::atomic<bool>>(false)) {}
    void cancel() noexcept { m_flag->store(true, std::memory_order_release); }
    void reset() noexcept { m_flag->store(false, std::memory_order_release); }
    [[nodiscard]] bool cancelled() const noexcept { return m_flag->load(std::memory_order_acquire); }
    [[nodiscard]] CancellationToken token() const { return CancellationToken(m_flag); }

private:
    std::shared_ptr<std::atomic<bool>> m_flag;
};

enum class BudgetStop : u8 { None = 0, Steps, Deadline, Cancelled };

class ExecutionBudget {
public:
    using WallClock = std::chrono::steady_clock;
    static constexpr u32 kUnlimitedSteps = 0xFFFF'FFFFu;

    ExecutionBudget() = default;
    explicit ExecutionBudget(u32 maxSteps) noexcept : m_maxSteps(maxSteps) {}

    void setMaxSteps(u32 maxSteps) noexcept { m_maxSteps = maxSteps; }
    void setDeadline(WallClock::time_point deadline) noexcept {
        m_deadline = deadline;
        m_hasDeadline = true;
    }
    void clearDeadline() noexcept { m_hasDeadline = false; }
    void setCancellation(CancellationToken token) { m_cancel = std::move(token); }

    // 한 단계를 쓴다. 남은 예산이 없으면 false (이유는 reason()).
    // 마감 시각은 비용 때문에 16 단계마다 확인한다.
    [[nodiscard]] bool consume() noexcept {
        if (m_stop != BudgetStop::None) {
            return false;
        }
        if (m_used >= m_maxSteps) {
            m_stop = BudgetStop::Steps;
            return false;
        }
        if (m_cancel.cancelled()) {
            m_stop = BudgetStop::Cancelled;
            return false;
        }
        if (m_hasDeadline && (m_used & 15u) == 0 && WallClock::now() >= m_deadline) {
            m_stop = BudgetStop::Deadline;
            return false;
        }
        ++m_used;
        return true;
    }

    [[nodiscard]] bool exhausted() const noexcept { return m_stop != BudgetStop::None; }
    [[nodiscard]] BudgetStop reason() const noexcept { return m_stop; }
    [[nodiscard]] u32 used() const noexcept { return m_used; }
    [[nodiscard]] u32 maxSteps() const noexcept { return m_maxSteps; }
    [[nodiscard]] const CancellationToken& cancellation() const noexcept { return m_cancel; }

    // 다음 tick 을 위해 사용량 · 정지 이유를 지운다 (한도 · 마감 · 취소 토큰은 유지)
    void resetUsage() noexcept {
        m_used = 0;
        m_stop = BudgetStop::None;
    }

private:
    u32 m_maxSteps = kUnlimitedSteps;
    u32 m_used = 0;
    BudgetStop m_stop = BudgetStop::None;
    bool m_hasDeadline = false;
    WallClock::time_point m_deadline{};
    CancellationToken m_cancel;
};

} // namespace cognoryta
