// Cognoryta v0.2.0 예제: RTS Simulation (1,200 유닛 + HFSM + BT + Navoryta 선택적 연동 Mock)
#include <atomic>
#include <cstdio>
#include <memory>
#include <unordered_map>

#include <cognoryta/behaviortree/BehaviorTree.hpp>
#include <cognoryta/hybrid/HybridBehavior.hpp>
#include <cognoryta/scheduler/Scheduler.hpp>
#include <cognoryta/statemachine/StateMachine.hpp>

// 선택적 Navoryta 어댑터 (실제 Navoryta 패키지 없이 Mock INavigationService 로 동작 검증)
#include "../../integrations/navoryta/NavorytaAdapter.hpp"

using namespace cognoryta;
using namespace cognoryta::literals;
using namespace cognoryta::integration::navoryta;

namespace {

class MockNavigationService final : public INavigationService {
public:
    NavRequestHandle requestPath(u64, const Vector3&, const Vector3& dest) override {
        const u64 id = m_nextId.fetch_add(1, std::memory_order_relaxed);
        // x < 0 은 도달 불가 지형으로 시뮬레이션 (경로 실패 처리 테스트)
        const bool unreachable = dest.x < 0.0;
        std::lock_guard lock(m_mutex);
        m_requests[id] = Req{unreachable ? 1 : 2, unreachable};
        return NavRequestHandle{id};
    }
    NavQueryStatus pollStatus(NavRequestHandle handle) override {
        std::lock_guard lock(m_mutex);
        auto it = m_requests.find(handle.id);
        if (it == m_requests.end()) {
            return NavQueryStatus::Cancelled;
        }
        if (it->second.remaining > 0) {
            --it->second.remaining;
            return NavQueryStatus::Pending;
        }
        return it->second.fail ? NavQueryStatus::Failed : NavQueryStatus::Arrived;
    }
    void cancelRequest(NavRequestHandle handle) override {
        std::lock_guard lock(m_mutex);
        m_requests.erase(handle.id);
    }

private:
    struct Req {
        int remaining = 0;
        bool fail = false;
    };
    std::atomic<u64> m_nextId{1};
    std::mutex m_mutex;
    std::unordered_map<u64, Req> m_requests;
};

} // namespace

int main() {
    constexpr u32 kUnitCount = 1200;
    World world({.seed = 42});
    auto nav = std::make_shared<MockNavigationService>();
    std::atomic<u64> attacks{0};
    std::atomic<u64> gathered{0};
    std::atomic<u64> pathFailures{0};

    (void)world.actions().add(makeNavorytaMoveAction("MoveTo"_n, nav));
    (void)world.actions().add(ActionDefinition::fromFunction("AttackTarget"_n, [&](TickContext& ctx) {
        if (!ctx.blackboard->getOr(Key<bool>("targetAlive"_n), false)) {
            return ActionStatus::Failed; // 목표 제거 처리
        }
        attacks.fetch_add(1, std::memory_order_relaxed);
        return ActionStatus::Succeeded;
    }));
    (void)world.actions().add(ActionDefinition::fromFunction("GatherResource"_n, [&](TickContext&) {
        gathered.fetch_add(1, std::memory_order_relaxed);
        return ActionStatus::Succeeded;
    }));
    (void)world.actions().add(ActionDefinition::fromFunction("HandlePathFail"_n, [&](TickContext& ctx) {
        pathFailures.fetch_add(1, std::memory_order_relaxed);
        (void)ctx.blackboard->set("destination"_n, Value(Vector3{10.0, 0.0, 10.0}));
        return ActionStatus::Succeeded;
    }));

    // 세부 전투/이동/채집 BT
    auto combatBT = BehaviorTreeBuilder("CombatBT"_n)
                        .selector()
                            .sequence()
                                .condition(Condition::compare("hp"_n, CompareOp::Less, 30.0))
                                .setBlackboard("destination"_n, Value(Vector3{0.0, 0.0, 0.0}))
                                .action("MoveTo"_n) // 후퇴
                            .end()
                            .sequence()
                                .condition(Condition::isTrue("targetAlive"_n))
                                .action("AttackTarget"_n)
                            .end()
                        .end()
                        .build(world.actions())
                        .value();

    auto gatherBT = BehaviorTreeBuilder("GatherBT"_n)
                        .sequence()
                            .selector()
                                .action("MoveTo"_n)
                                .action("HandlePathFail"_n) // 경로 실패 시 재탐색
                            .end()
                            .action("GatherResource"_n)
                        .end()
                        .build(world.actions())
                        .value();

    (void)world.actions().add(makeBehaviorTreeActivity("CombatAct"_n, combatBT));
    (void)world.actions().add(makeBehaviorTreeActivity("GatherAct"_n, gatherBT));

    // 상위 HFSM
    auto unitFsm = StateMachineBuilder("RtsUnit"_n)
                       .composite("Alive"_n, "Patrol"_n)
                       .state({.id = "Patrol"_n, .activity = "GatherAct"_n, .parent = "Alive"_n})
                       .state({.id = "Combat"_n, .activity = "CombatAct"_n, .parent = "Alive"_n})
                       .state({.id = "Dead"_n, .final = true})
                       .initial("Alive"_n)
                       .onEvent("Patrol"_n, "Combat"_n, "EnemyDetected"_n)
                       .onFailure("Combat"_n, "Patrol"_n) // 목표 제거 후 작업 복귀
                       .onEvent("Alive"_n, "Dead"_n, "UnitKilled"_n)
                       .build(&world.actions())
                       .value();

    std::vector<AgentId> units;
    units.reserve(kUnitCount);
    for (u32 i = 0; i < kUnitCount; ++i) {
        auto id = world.createAgent({.type = "Unit"_n, .updateInterval = (i % 4 == 0 ? 16ms : 32ms)},
                                    std::make_unique<StateMachine>(unitFsm))
                      .value();
        auto* bb = world.blackboard(id);
        (void)bb->set("hp"_n, Value(100.0));
        (void)bb->set("targetAlive"_n, Value(true));
        // 일부 유닛에 도달 불가 좌표를 주어 경로 실패 → 복구 흐름을 검증
        (void)bb->set("destination"_n, Value(Vector3{i % 20 == 0 ? -5.0 : 20.0, 0.0, 5.0}));
        units.push_back(id);
    }

    Scheduler sched(world, {.workerThreads = 4, .minAgentsPerJob = 128});
    for (int f = 0; f < 20; ++f) {
        if (f == 5) {
            for (u32 i = 0; i < kUnitCount; i += 3) {
                (void)world.sendEvent(units[i], Event{"EnemyDetected"_n});
            }
        }
        if (f == 12) {
            for (u32 i = 0; i < kUnitCount; i += 6) {
                (void)world.blackboard(units[i])->set("targetAlive"_n, Value(false));
            }
        }
        sched.update(16ms);
    }

    if (attacks.load() == 0 || gathered.load() == 0 || pathFailures.load() == 0) {
        std::fprintf(stderr, "RTS simulation incomplete (attacks=%llu, gathered=%llu, pathFailures=%llu)\n",
                     static_cast<unsigned long long>(attacks.load()), static_cast<unsigned long long>(gathered.load()),
                     static_cast<unsigned long long>(pathFailures.load()));
        return 1;
    }

    std::printf("[rts_simulation] OK (units=%u, attacks=%llu, gathered=%llu, pathRecoveries=%llu)\n", kUnitCount,
                static_cast<unsigned long long>(attacks.load()), static_cast<unsigned long long>(gathered.load()),
                static_cast<unsigned long long>(pathFailures.load()));
    return 0;
}
