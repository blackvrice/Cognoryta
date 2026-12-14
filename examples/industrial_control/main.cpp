// Industrial Control 예제: 측정 장비의 행동 관리.
//
//   Off → Initializing → Ready → Measuring → Verifying → Done
//                ↘ (실패 · 시간 초과) Fault → (재시도 3회까지) Initializing / (넘으면) Shutdown (Failure)
//   어느 상태에서나: 사용자 정의 안전 조건 (온도 > 80) 이 참이면 SafeStop (가장 높은 우선순위)
//
// 실제 장비 대신 모의 장비 (MockInstrument) 를 쓴다. 장비 호출은 비동기 Action (작업 스레드) 으로 — 장비 응답을 기다리는
// 동안 갱신이 막히지 않는다. ★ Cognoryta 의 판단은 하드웨어 안전 인터록 · 비상 정지의 대체물이 아니다 (SECURITY.md).

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>

#include <cognoryta/scheduler/Scheduler.hpp>
#include <cognoryta/statemachine/StateMachine.hpp>

using namespace cognoryta;
using namespace cognoryta::literals;

namespace {

// 모의 장비: 초기화는 처음 한 번 실패한다 (재시도 경로를 보이기 위해). 측정은 정해진 값.
class MockInstrument {
public:
    bool initialize(const CancellationToken& cancel) {
        for (int i = 0; i < 20; ++i) { // 20ms 걸리는 장비 초기화
            if (cancel.cancelled()) {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return ++m_initAttempts >= 2;
    }
    bool measure(const CancellationToken& cancel, double* out) {
        for (int i = 0; i < 10; ++i) {
            if (cancel.cancelled()) {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        std::lock_guard lock(m_mutex);
        *out = 4.2 + 0.01 * m_measurements++;
        return true;
    }
    int initAttempts() const { return m_initAttempts.load(); }

private:
    std::atomic<int> m_initAttempts{0};
    std::mutex m_mutex;
    int m_measurements = 0;
};

const Key<f64> kResult{"result"};
const Key<f64> kTemperature{"temperature"};
const Key<i64> kFaults{"faults"};

} // namespace

int main() {
    for (const char* n : {"Off", "Initializing", "Ready", "Measuring", "Verifying", "Done", "Fault", "Shutdown",
                          "SafeStop", "Initialize", "Measure", "Verify", "Start"}) {
        (void)Name::intern(n);
    }
    MockInstrument instrument;
    std::atomic<double> lastMeasurement{0.0};

    World world({.seed = 1, .traceCapacity = 512});
    ActionRegistry& actions = world.actions();
    (void)actions.add(ActionDefinition::async("Initialize"_n, [&](const CancellationToken& t) {
        return instrument.initialize(t);
    }).withTimeout(2s));
    (void)actions.add(ActionDefinition::async("Measure"_n, [&](const CancellationToken& t) {
        double v = 0;
        const bool ok = instrument.measure(t, &v);
        lastMeasurement = v; // 결과는 다음 tick 에 Verify 가 Blackboard 로 옮긴다 (작업 스레드는 Blackboard 를 만지지 않는다)
        return ok;
    }).withTimeout(1s));
    (void)actions.add(ActionDefinition::fromFunction("Verify"_n, [&](TickContext& ctx) {
        const double v = lastMeasurement.load();
        (void)ctx.blackboard->set(kResult, v);
        return v > 0.0 && v < 100.0 ? ActionStatus::Succeeded : ActionStatus::Failed;
    }));

    StateMachineBuilder b("Instrument"_n);
    b.state({.id = "Off"_n})
        .state({.id = "Initializing"_n, .activity = "Initialize"_n})
        .state({.id = "Ready"_n})
        .state({.id = "Measuring"_n, .activity = "Measure"_n})
        .state({.id = "Verifying"_n, .activity = "Verify"_n})
        .state({.id = "Fault"_n, .onEnter = [](TickContext& ctx) {
                    Blackboard& bb = *ctx.blackboard;
                    (void)bb.set(kFaults, bb.getOr(kFaults, 0) + 1);
                }})
        .state({.id = "Done"_n, .final = true})
        .state({.id = "Shutdown"_n, .final = true, .finalStatus = Status::Failure})
        .state({.id = "SafeStop"_n, .final = true, .finalStatus = Status::Failure})
        .initial("Off"_n)
        .onEvent("Off"_n, "Initializing"_n, "Start"_n)
        .onSuccess("Initializing"_n, "Ready"_n)
        .onFailure("Initializing"_n, "Fault"_n)
        .onCondition("Ready"_n, "Measuring"_n, Condition())
        .onSuccess("Measuring"_n, "Verifying"_n)
        .onFailure("Measuring"_n, "Fault"_n)
        .onSuccess("Verifying"_n, "Done"_n)
        .onFailure("Verifying"_n, "Fault"_n)
        .onCondition("Fault"_n, "Shutdown"_n, Condition::compare("faults"_n, CompareOp::GreaterEqual, 3), 1)
        .onTimeout("Fault"_n, "Initializing"_n, 100ms) // 냉각 뒤 재시도
        .onCondition(Name{}, "SafeStop"_n, Condition::compare("temperature"_n, CompareOp::Greater, 80.0), 100);
    auto report = b.validate(&actions);
    for (const auto& w : report.warnings) {
        std::printf("warning: %s\n", w.c_str());
    }
    auto def = b.build(&actions);
    if (!def) {
        std::printf("invalid: %s\n", def.error().message.c_str());
        return 1;
    }

    auto run = [&](double temperature, Name* finalState, i64* faults) {
        auto id = world.createAgent({.type = "Instrument"_n}, std::make_unique<StateMachine>(*def, world.actionsShared()))
                      .value();
        (void)world.blackboard(id)->set(kTemperature, temperature);
        (void)world.sendEvent(id, Event{"Start"_n});
        Scheduler scheduler(world, {.asyncWorkerThreads = 1});
        for (int i = 0; i < 2000 && world.state(id).value() != AgentState::Completed &&
                        world.state(id).value() != AgentState::Failed;
             ++i) {
            scheduler.update(5ms);
            std::this_thread::sleep_for(std::chrono::milliseconds(1)); // 모의 장비가 실제 시간에 응답
        }
        *finalState = static_cast<StateMachine*>(world.behavior(id))->currentState();
        *faults = world.blackboard(id)->getOr(kFaults, 0);
        const AgentState s = world.state(id).value();
        (void)world.destroyAgent(id);
        return s;
    };

    Name state;
    i64 faults = 0;
    const AgentState normal = run(25.0, &state, &faults);
    std::printf("normal run : %s, final state %s, faults %lld, init attempts %d, result %.2f\n", agentStateName(normal),
                nameString(state).c_str(), static_cast<long long>(faults), instrument.initAttempts(),
                lastMeasurement.load());
    const bool okNormal = normal == AgentState::Completed && state == "Done"_n && faults == 1;

    const AgentState hot = run(95.0, &state, &faults);
    std::printf("overheated : %s, final state %s\n", agentStateName(hot), nameString(state).c_str());
    const bool okHot = hot == AgentState::Failed && state == "SafeStop"_n;

    std::printf("%s\n", okNormal && okHot ? "OK" : "FAILED");
    return okNormal && okHot ? 0 : 1;
}
