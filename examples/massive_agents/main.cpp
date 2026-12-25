// Cognoryta v0.2.0 예제: MassiveAgentSimulation (10,000 Agent · 차등 갱신 주기 · Event-Driven · 병렬)
#include <cstdio>

#include <cognoryta/behaviortree/BehaviorTree.hpp>
#include <cognoryta/scheduler/Scheduler.hpp>

using namespace cognoryta;
using namespace cognoryta::literals;

int main() {
    constexpr u32 kTotalAgents = 10000;
    World world({.seed = 123});
    (void)world.actions().add(ActionDefinition::fromFunction("Think"_n, [](TickContext&) {
        return ActionStatus::Running;
    }));
    auto sharedBT = BehaviorTreeBuilder("SharedAI"_n).action("Think"_n).build(world.actions()).value();

    // 차등 갱신 주기 + Event-Driven 대기 Agent 혼합 배치
    AgentId firstSleeping{};
    for (u32 i = 0; i < kTotalAgents; ++i) {
        AgentDesc desc;
        desc.type = "Citizen"_n;
        desc.localBlackboard = false;
        if (i < 500) {
            desc.priority = 10;
            desc.updateInterval = 16ms; // 중요: 매 Tick
        } else if (i < 3500) {
            desc.priority = 5;
            desc.updateInterval = 64ms; // 일반: 4 Tick
        } else if (i < 7000) {
            desc.priority = 1;
            desc.updateInterval = 256ms; // 비활성: 16 Tick
        } else {
            desc.eventDriven = true; // 대기: 이벤트 발생 시에만
        }
        auto id = world.createAgent(desc, std::make_unique<BehaviorTree>(sharedBT)).value();
        if (i == 7000) {
            firstSleeping = id;
        }
    }

    Scheduler sched(world, {.workerThreads = 4, .minAgentsPerJob = 256, .maxAgentsPerUpdate = 4000});
    u64 totalUpdated = 0;
    for (int f = 0; f < 16; ++f) {
        if (f == 8) {
            (void)world.sendEvent(firstSleeping, Event{"WakeSignal"_n});
        }
        totalUpdated += sched.update(16ms).updatedAgents;
    }

    auto info = world.info(firstSleeping).value();
    if (totalUpdated == 0 || info.tickCount != 1) {
        std::fprintf(stderr, "MassiveAgentSimulation check failed (updated=%llu, sleepTicks=%llu)\n",
                     static_cast<unsigned long long>(totalUpdated), static_cast<unsigned long long>(info.tickCount));
        return 1;
    }

    std::printf("[massive_agents] OK (agents=%u, 16-frame ticks=%llu, mean=%.1f us)\n", kTotalAgents,
                static_cast<unsigned long long>(totalUpdated), sched.stats().update.meanNs() / 1000.0);
    return 0;
}
