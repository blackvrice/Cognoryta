#include <cognoryta/scheduler/Scheduler.hpp>

#include <algorithm>

#include <axiontela/task/JobSystem.hpp>

#include "debug/TraceEmit.hpp"

#ifndef COGNORYTA_MULTITHREADING_ENABLED
#define COGNORYTA_MULTITHREADING_ENABLED 1
#endif

namespace cognoryta::inline COGNORYTA_ABI_NAMESPACE {
namespace {

using namespace cognoryta::literals;

class JobSystemExecutor final : public Executor {
public:
    explicit JobSystemExecutor(u32 workers) : m_jobs(workers) {}
    ~JobSystemExecutor() override { m_group.wait(); }
    void submit(std::function<void()> job) override { m_jobs.submit(m_group, std::move(job)); }
    [[nodiscard]] u32 concurrency() const noexcept override { return m_jobs.workerCount(); }

private:
    axiontela::JobSystem m_jobs;
    axiontela::JobGroup m_group; // m_jobs 보다 뒤에 선언 → 먼저 파괴 (wait 뒤)
};

AgentState stateFor(Status s) noexcept {
    switch (s) {
    case Status::Running: return AgentState::Executing;
    case Status::Success: return AgentState::Completed;
    case Status::Failure: return AgentState::Failed;
    case Status::Aborted: return AgentState::Cancelled;
    case Status::Suspended: return AgentState::Waiting;
    case Status::Idle: return AgentState::Idle;
    }
    return AgentState::Idle;
}

bool tickable(AgentState s) noexcept {
    switch (s) {
    case AgentState::Suspended:
    case AgentState::Completed:
    case AgentState::Failed:
    case AgentState::Cancelled:
    case AgentState::Terminated: return false;
    default: return true;
    }
}

} // namespace

struct Scheduler::Impl {
    std::unique_ptr<axiontela::JobSystem> ownedJobs;
    axiontela::JobSystem* jobs = nullptr;
    std::unique_ptr<Executor> async;
    std::vector<u8> ticked;     // 조밀 번호 → 이번 갱신에 tick 했나
    std::vector<u8> budgetHit;
    std::vector<u32> parallel;
    std::vector<u32> serial;
    std::vector<Error> commandErrors; // 용량 재사용 (매 update 할당 제거)
    Duration dt{0};
};

Scheduler::Scheduler(World& world, SchedulerConfig config)
    : m_world(world), m_config(config), m_impl(std::make_unique<Impl>()), m_latency(config.latencySamples) {
#if COGNORYTA_MULTITHREADING_ENABLED
    if (!m_config.deterministic || m_config.deterministicParallel) {
        if (m_config.externalJobs != nullptr) {
            m_impl->jobs = m_config.externalJobs;
        } else if (m_config.workerThreads > 0) {
            m_impl->ownedJobs = std::make_unique<axiontela::JobSystem>(m_config.workerThreads);
            m_impl->jobs = m_impl->ownedJobs.get();
        }
    }
    if (m_config.asyncWorkerThreads > 0) {
        m_impl->async = std::make_unique<JobSystemExecutor>(m_config.asyncWorkerThreads);
    }
#endif
    if (!m_impl->async) {
        m_impl->async = std::make_unique<InlineExecutor>();
    }
    if (m_config.minAgentsPerJob == 0) {
        m_config.minAgentsPerJob = 1;
    }
}

Scheduler::~Scheduler() = default;

Executor& Scheduler::asyncExecutor() noexcept {
    return *m_impl->async;
}

u32 Scheduler::workerCount() const noexcept {
    return m_impl->jobs ? m_impl->jobs->workerCount() : 0;
}

void Scheduler::resetStats() {
    m_stats = {};
    m_latency.clear();
}

void Scheduler::tickAgent(u32 d, bool callerThread, UpdateStats*) {
    World& w = m_world;
    World::Hot& h = w.m_hot[d];
    World::Cold& c = w.m_cold[d];
    c.processing.swap(c.inbox);
    c.inbox.clear();

    ExecutionBudget budget(h.maxSteps);
    TickContext ctx = w.makeContext(d);
    ctx.dt = m_impl->dt;
    ctx.budget = &budget;
    ctx.executor = m_impl->async.get();
    ctx.callerThread = callerThread;
    if (c.blackboard) {
        c.blackboard->setTime(w.m_now);
    }

    Status s = Status::Failure;
    try {
        s = c.behavior->tick(ctx);
    } catch (...) {
        COGNORYTA_TRACE(ctx, TraceKind::Error, "BehaviorException"_n);
        s = Status::Failure;
    }
    ++c.tickCount;
    c.lastStatus = s;
    c.lastUpdate = w.m_now;
    c.lastSteps = budget.used();
    m_impl->ticked[d] = 1;
    m_impl->budgetHit[d] = budget.exhausted() ? 1 : 0;

    AgentState next = stateFor(s);
    if (h.restartOnCompletion && (s == Status::Success || s == Status::Failure)) {
        c.behavior->reset();
        next = AgentState::Idle;
    }
    if (next != h.state) {
        COGNORYTA_TRACE(ctx, TraceKind::AgentState, c.type, static_cast<u8>(s), static_cast<u32>(next));
        h.state = next;
    }
    h.deferredFrames = 0;
    if (h.eventDriven && s == Status::Running && c.inbox.empty()) {
        h.sleeping = true;
        h.state = AgentState::Waiting;
    }
    h.nextUpdate = w.m_now + h.interval;
    COGNORYTA_TRACE(ctx, TraceKind::AgentTick, c.type, static_cast<u8>(s), 0, Name{},
                    static_cast<f64>(budget.used()));
    c.processing.clear();
}

UpdateStats Scheduler::update(Duration dt) {
    World& w = m_world;
    UpdateStats st;
    if (w.m_updating) {
        return st; // 재진입 (이벤트 핸들러 안에서 update) 은 무시한다
    }
    const u64 startNs = monotonicNanoseconds();
    ProfileScope total("cognoryta.update", &m_stats.update);
    if (dt.count() < 0) {
        dt = Duration{0};
    }
    m_impl->dt = dt;
    w.m_updating = true;
    w.setTime(w.m_now + dt, w.m_frame + 1);
    st.frame = w.m_frame;

    // 2. 이벤트
    {
        ProfileScope p("cognoryta.events", &m_stats.events);
        st.eventsDispatched = static_cast<u32>(w.m_events.dispatchPending(
            w.m_now, m_config.maxEventsPerUpdate, [&w](const Event& e) {
                if (w.m_trace) {
                    w.m_trace->record(TraceRecord{w.m_frame, w.m_now, e.target, TraceKind::EventDispatched, 0, 0,
                                                  e.type, Name{}, 0});
                }
                if (e.target != 0) {
                    const u32 d = w.denseIndex(AgentId::fromU64(e.target));
                    if (d != World::kNoIndex) {
                        w.deliver(d, e);
                    }
                }
            }));
    }

    // 3. 갱신 대상
    m_due.clear();
    const u32 n = static_cast<u32>(w.m_hot.size());
    for (u32 d = 0; d < n; ++d) {
        const World::Hot& h = w.m_hot[d];
        if (!h.enabled || h.pendingDestroy || h.sleeping || !tickable(h.state) || !w.m_cold[d].behavior) {
            continue;
        }
        if (h.nextUpdate <= w.m_now) {
            m_due.push_back(d);
        }
    }
    st.dueAgents = static_cast<u32>(m_due.size());
    if (m_config.maxAgentsPerUpdate > 0 && m_due.size() > m_config.maxAgentsPerUpdate) {
        const bool aging = m_config.starvationAging;
        const i64 boost = static_cast<i64>(m_config.agingBoostPerFrame);
        auto before = [&w, aging, boost](u32 a, u32 b) {
            const World::Hot& x = w.m_hot[a];
            const World::Hot& y = w.m_hot[b];
            const i64 px = static_cast<i64>(x.priority) + (aging ? static_cast<i64>(x.deferredFrames) * boost : 0);
            const i64 py = static_cast<i64>(y.priority) + (aging ? static_cast<i64>(y.deferredFrames) * boost : 0);
            if (px != py) {
                return px > py;
            }
            if (x.nextUpdate != y.nextUpdate) {
                return x.nextUpdate < y.nextUpdate;
            }
            return x.sequence < y.sequence;
        };
        std::partial_sort(m_due.begin(), m_due.begin() + m_config.maxAgentsPerUpdate, m_due.end(), before);
        st.deferredAgents = static_cast<u32>(m_due.size() - m_config.maxAgentsPerUpdate);
        if (aging) {
            for (usize k = m_config.maxAgentsPerUpdate; k < m_due.size(); ++k) {
                ++w.m_hot[m_due[k]].deferredFrames;
            }
        }
        m_due.resize(m_config.maxAgentsPerUpdate);
    }

    // 4. tick
    m_impl->ticked.assign(n, 0);
    m_impl->budgetHit.assign(n, 0);
    {
        ProfileScope p("cognoryta.tick", &m_stats.tick);
        w.m_ticking = true;
        const bool allowParallel = !m_config.deterministic || m_config.deterministicParallel;
        const bool parallel = m_impl->jobs && m_impl->jobs->workerCount() > 0 && allowParallel &&
                              m_due.size() >= static_cast<usize>(m_config.minAgentsPerJob) * 2;
        if (parallel) {
            m_impl->parallel.clear();
            m_impl->serial.clear();
            for (u32 d : m_due) {
                // 호출 스레드 Agent 와 공유 Blackboard 에 직접 쓰는 경량 Agent 는 직렬로
                if (w.m_hot[d].affinity == AgentAffinity::CallerThread || !w.m_cold[d].blackboard) {
                    m_impl->serial.push_back(d);
                } else {
                    m_impl->parallel.push_back(d);
                }
            }
            const auto& list = m_impl->parallel;
            axiontela::parallelFor(m_impl->jobs, list.size(), m_config.minAgentsPerJob,
                                   [this, &list](usize b, usize e) {
                                       for (usize k = b; k < e; ++k) {
                                           tickAgent(list[k], false, nullptr);
                                       }
                                   });
            for (u32 d : m_impl->serial) {
                tickAgent(d, true, nullptr);
            }
        } else {
            const bool timed = m_config.frameTimeBudget.count() > 0 && !m_config.deterministic;
            const u64 deadline = startNs + static_cast<u64>(m_config.frameTimeBudget.count());
            for (usize k = 0; k < m_due.size(); ++k) {
                if (timed && (k & 7u) == 0 && monotonicNanoseconds() >= deadline) {
                    st.deferredAgents += static_cast<u32>(m_due.size() - k);
                    break;
                }
                tickAgent(m_due[k], true, nullptr);
            }
        }
        w.m_ticking = false;
    }

    // 5. 지연 명령 (Agent 순서)
    {
        ProfileScope p("cognoryta.commands", &m_stats.commands);
        std::vector<Error>& errors = m_impl->commandErrors;
        errors.clear();
        auto handler = [&w, &errors](const CommandBuffer::AgentCommand& c) {
            if (auto r = w.agentCommand(c); !r) {
                errors.push_back(r.error());
            }
        };
        for (u32 d : m_due) {
            if (!m_impl->ticked[d]) {
                continue;
            }
            ++st.updatedAgents;
            const AgentState s = w.m_hot[d].state;
            st.completedAgents += s == AgentState::Completed ? 1u : 0u;
            st.failedAgents += s == AgentState::Failed ? 1u : 0u;
            st.budgetExhausted += m_impl->budgetHit[d];
            if (w.m_cold[d].commands.empty()) {
                continue;
            }
            // 명령이 Agent 를 만들면 벡터가 재할당될 수 있어 버퍼를 꺼내 적용한다
            CommandBuffer buf = std::move(w.m_cold[d].commands);
            st.commandsApplied += static_cast<u32>(applyCommands(buf, &w.m_events, handler, &errors));
            buf.clear();
            w.m_cold[d].commands = std::move(buf); // 용량 재사용
        }
        st.commandErrors = static_cast<u32>(errors.size());
    }

    // 6. 제거
    st.destroyedAgents = static_cast<u32>(w.m_pendingDestroyCount);
    for (u32 d = 0; d < w.m_hot.size(); ++d) {
        World::Hot& h = w.m_hot[d];
        if (h.pendingDestroy && w.m_cold[d].behavior && w.m_cold[d].behavior->status() == Status::Running) {
            TickContext ctx = w.makeContext(d);
            w.m_cold[d].behavior->abort(ctx);
        }
    }
    w.applyPendingDestroys();
    w.m_updating = false;

    st.elapsedNs = monotonicNanoseconds() - startNs;
    m_latency.add(st.elapsedNs);
    m_stats.agentTicks += st.updatedAgents;
    m_stats.totalBudgetExhausted += st.budgetExhausted;
    m_stats.totalDeferredAgents += st.deferredAgents;
    m_stats.totalEventsDispatched += st.eventsDispatched;
    ++m_stats.updates;
    return st;
}

} // namespace cognoryta
