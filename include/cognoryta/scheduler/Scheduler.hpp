#pragma once
// Agent 갱신 스케줄러 (Agent 타깃).
//
//   Scheduler scheduler(world, {.workerThreads = 4, .maxAgentsPerUpdate = 5000});
//   UpdateStats s = scheduler.update(16ms);
//
// 한 번의 update(dt):
//   1. 시각 = 이전 시각 + dt, 갱신 번호 +1. 모든 Blackboard 의 만료 판정 시각을 맞춘다.
//   2. World EventBus 의 예정 이벤트를 전달한다 (maxEventsPerUpdate 까지). target 이 있는 이벤트는 그 Agent 수신함으로.
//   3. 갱신할 Agent 를 고른다: 켜져 있고, 끝나지 · 멈추지 않았고, nextUpdate ≤ 지금.
//      maxAgentsPerUpdate 를 넘으면 (priority 큰 것, 오래 기다린 것, 생성 순) 으로 고른다 — 남은 것은 다음 갱신에 먼저.
//   4. Agent 마다 TickContext (로컬 Blackboard · 수신함 · 예산 · 난수 · 추적 · 지연 명령) 를 만들어 Behavior 를 tick.
//      병렬 모드: Axiontela JobSystem 으로 나눠 실행. AgentAffinity::CallerThread Agent 는 그 뒤 호출 스레드에서.
//      frameTimeBudget 이 있으면 (직렬 · 비결정론 모드에서만) 시간을 넘으면 남은 Agent 를 다음 갱신으로 미룬다.
//   5. 지연 명령 (공유 Blackboard 쓰기 · 이벤트 · Agent 제어) 을 Agent 순서대로 적용한다 → 결과가 작업 스레드 수와 무관.
//   6. 갱신 중 제거 요청된 Agent 를 지운다.
//
// 결정론 모드 (deterministic=true): 직렬 실행 · 시간 예산 없음 (단계 예산만) · 고정 순서. 같은 입력 (World 시드 · dt 열 ·
//   외부 호출) → 같은 World::stateHash(). 보장 범위와 깨지는 조건은 DETERMINISM 절 (ARCHITECTURE.md) 참고.
//   병렬 모드도 Behavior 가 자기 데이터와 지연 명령만 쓰면 결과가 같다 (시험으로 확인) 하지만 보장하지 않는다.
//
// 비동기 Action 용 Executor: asyncWorkerThreads > 0 이면 별도 JobSystem 을 만든다 (병렬 갱신 풀과 분리 — 오래 걸리는 작업이
//   갱신을 막지 않게). 0 이면 그 자리에서 실행 (InlineExecutor).
//
// 스레드 안전: update 와 World 의 함수는 같은 스레드에서 부른다.

#include <memory>
#include <vector>

#include <cognoryta/agent/World.hpp>
#include <cognoryta/core/Types.hpp>
#include <cognoryta/profiling/Profiling.hpp>

namespace axiontela::inline AXIONTELA_ABI_NAMESPACE {
class JobSystem;
} // namespace axiontela

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {

struct SchedulerConfig {
    u32 workerThreads = 0;          // 병렬 갱신 작업 스레드 (0 = 직렬). COGNORYTA_ENABLE_MULTITHREADING=OFF 면 무시
    u32 asyncWorkerThreads = 0;     // 비동기 Action 작업 스레드 (0 = 그 자리에서)
    u32 minAgentsPerJob = 256;      // 병렬 조각의 최소 Agent 수 (v0.2.0: 1,000 이하 병렬 오버헤드 제거)
    bool deterministic = false;
    bool deterministicParallel = false; // true: deterministic=true 여도 workerThreads > 0 이면 병렬 tick + 결정론 커밋
    bool starvationAging = true;    // true: maxAgentsPerUpdate 로 밀린 Agent 에 에이징 보너스 부여 (우선순위 기아 방지)
    u32 agingBoostPerFrame = 1;     // 밀린 프레임당 우선순위 가산치
    u32 maxAgentsPerUpdate = 0;     // 0 = 무제한
    Duration frameTimeBudget{0};    // 0 = 없음 (실제 시간 — 결정론 모드에서는 무시)
    u32 maxEventsPerUpdate = 4096;
    usize latencySamples = 1024;    // 갱신 지연 백분위용 표본 수
    axiontela::JobSystem* externalJobs = nullptr; // 비소유 외부 JobSystem 주입 (설정 시 내부 풀 생성 안 함)
};

struct UpdateStats {
    u64 frame = 0;
    u32 dueAgents = 0;      // 갱신 시각이 된 Agent
    u32 updatedAgents = 0;  // 실제로 tick 한 Agent
    u32 deferredAgents = 0; // 한도 · 시간 예산으로 미룬 Agent
    u32 completedAgents = 0;
    u32 failedAgents = 0;
    u32 budgetExhausted = 0; // 단계 예산을 다 쓴 Agent
    u32 eventsDispatched = 0;
    u32 commandsApplied = 0;
    u32 commandErrors = 0;
    u32 destroyedAgents = 0;
    u64 elapsedNs = 0;
};

struct SchedulerStats {
    TimingStat update;
    TimingStat events;
    TimingStat tick;
    TimingStat commands;
    u64 agentTicks = 0;
    u64 updates = 0;
    u64 totalBudgetExhausted = 0;
    u64 totalDeferredAgents = 0;
    u64 totalEventsDispatched = 0;
};

class Scheduler {
public:
    explicit Scheduler(World& world, SchedulerConfig config = {});
    ~Scheduler();
    Scheduler(const Scheduler&) = delete;
    Scheduler& operator=(const Scheduler&) = delete;

    UpdateStats update(Duration dt);

    [[nodiscard]] const SchedulerConfig& config() const noexcept { return m_config; }
    [[nodiscard]] const SchedulerStats& stats() const noexcept { return m_stats; }
    [[nodiscard]] const LatencyHistogram& latency() const noexcept { return m_latency; }
    [[nodiscard]] Executor& asyncExecutor() noexcept;
    [[nodiscard]] u32 workerCount() const noexcept;
    void resetStats();

private:
    struct Impl;
    void tickAgent(u32 dense, bool callerThread, UpdateStats* counters);

    World& m_world;
    SchedulerConfig m_config;
    std::unique_ptr<Impl> m_impl;
    SchedulerStats m_stats;
    LatencyHistogram m_latency;
    std::vector<u32> m_due;
};

} // namespace cognoryta
