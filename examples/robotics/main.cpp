// Robotics 예제: 이동 로봇의 작업 수행 (대기 → 목표 수신 → 이동 요청 → 장애물 확인 → 작업 → 완료 또는 복구).
//
// 상위 흐름은 State Machine, 이동 중의 세부 행동은 BT 대신 Action + 조건으로 둔다.
// 실제 이동 계획 · 센서는 사용자 정의 Adapter (MotionAdapter · ObstacleSensor) 로 주입한다 — 여기서는 모의 구현.
// 실제 로봇에서는 Navoryta (경로) · 장치 드라이버가 Adapter 를 구현한다. Cognoryta 는 그것을 필수로 갖지 않는다.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>

#include <cognoryta/scheduler/Scheduler.hpp>
#include <cognoryta/statemachine/StateMachine.hpp>

using namespace cognoryta;
using namespace cognoryta::literals;

namespace {

// ---- Adapter 인터페이스 (사용자 정의) ---------------------------------------------------------------------------------
struct MotionAdapter {
    virtual ~MotionAdapter() = default;
    virtual void requestMove(double x, double y) = 0;
    virtual bool arrived() const = 0;
    virtual void stop() = 0;
    virtual void step(double dt) = 0; // 모의 세계 진행
};
struct ObstacleSensor {
    virtual ~ObstacleSensor() = default;
    virtual bool blocked() const = 0;
};

// ---- 모의 구현 -------------------------------------------------------------------------------------------------------
class MockMotion final : public MotionAdapter {
public:
    void requestMove(double x, double y) override {
        m_tx = x;
        m_ty = y;
        m_moving = true;
    }
    bool arrived() const override { return std::hypot(m_tx - m_x, m_ty - m_y) < 0.05; }
    void stop() override { m_moving = false; }
    void step(double dt) override {
        if (!m_moving || m_paused) {
            return;
        }
        const double dx = m_tx - m_x, dy = m_ty - m_y, d = std::hypot(dx, dy);
        const double s = std::min(d, 0.5 * dt); // 0.5 m/s
        if (d > 0) {
            m_x += dx / d * s;
            m_y += dy / d * s;
        }
    }
    void setPaused(bool p) { m_paused = p; }
    double x() const { return m_x; }

private:
    double m_x = 0, m_y = 0, m_tx = 0, m_ty = 0;
    bool m_moving = false, m_paused = false;
};
class MockSensor final : public ObstacleSensor {
public:
    bool blocked() const override { return m_blocked; }
    bool m_blocked = false;
};

const Key<f64> kGoalX{"goalX"};
const Key<i64> kTasksDone{"tasksDone"};
const Key<i64> kRecoveries{"recoveries"};

} // namespace

int main() {
    for (const char* n : {"Idle", "Moving", "Blocked", "Working", "Recovering", "Done", "Goal", "Move", "Work",
                          "Recover"}) {
        (void)Name::intern(n);
    }
    auto motion = std::make_shared<MockMotion>();
    auto sensor = std::make_shared<MockSensor>();

    World world({.seed = 11, .traceCapacity = 1024});
    ActionRegistry& actions = world.actions();

    // 이동: 목표 요청 → 도착하면 성공. 장애물이면 멈추고 실패 (FSM 이 Blocked 로).
    class MoveAction final : public Action {
    public:
        MoveAction(std::shared_ptr<MotionAdapter> m, std::shared_ptr<ObstacleSensor> s) : m_m(std::move(m)), m_s(std::move(s)) {}
        ActionStatus start(TickContext& ctx) override {
            m_m->requestMove(ctx.blackboard->getOr(kGoalX, 0.0), 0.0);
            return update(ctx);
        }
        ActionStatus update(TickContext&) override {
            if (m_s->blocked()) {
                m_m->stop();
                return ActionStatus::Failed;
            }
            return m_m->arrived() ? ActionStatus::Succeeded : ActionStatus::Running;
        }
        void cancel(TickContext&) override { m_m->stop(); }

    private:
        std::shared_ptr<MotionAdapter> m_m;
        std::shared_ptr<ObstacleSensor> m_s;
    };
    (void)actions.add(ActionDefinition::make<MoveAction>("Move"_n, std::shared_ptr<MotionAdapter>(motion),
                                                         std::shared_ptr<ObstacleSensor>(sensor))
                          .withTimeout(60s));
    int workTicks = 0;
    (void)actions.add(ActionDefinition::fromFunction("Work"_n, [&workTicks](TickContext& ctx) {
        if (++workTicks % 5 != 0) {
            return ActionStatus::Running; // 작업 5 tick
        }
        (void)ctx.blackboard->set(kTasksDone, ctx.blackboard->getOr(kTasksDone, 0) + 1);
        return ActionStatus::Succeeded;
    }));
    (void)actions.add(ActionDefinition::fromFunction("Recover"_n, [](TickContext& ctx) {
        (void)ctx.blackboard->set(kRecoveries, ctx.blackboard->getOr(kRecoveries, 0) + 1);
        return ActionStatus::Succeeded; // 예: 후진 후 다시 시도
    }));

    StateMachineBuilder b("Robot"_n);
    b.state({.id = "Idle"_n})
        .state({.id = "Moving"_n, .activity = "Move"_n})
        .state({.id = "Blocked"_n})
        .state({.id = "Recovering"_n, .activity = "Recover"_n})
        .state({.id = "Working"_n, .activity = "Work"_n})
        .initial("Idle"_n)
        .onEvent("Idle"_n, "Moving"_n, "Goal"_n)
        .onSuccess("Moving"_n, "Working"_n)
        .onFailure("Moving"_n, "Blocked"_n)
        .onCondition("Blocked"_n, "Recovering"_n, !Condition::isTrue("obstacle"_n))
        .onTimeout("Blocked"_n, "Recovering"_n, 3s)
        .onSuccess("Recovering"_n, "Moving"_n)
        .onSuccess("Working"_n, "Idle"_n);
    auto def = b.build(&actions);
    if (!def) {
        std::printf("invalid: %s\n", def.error().message.c_str());
        return 1;
    }
    auto robot = world.createAgent({.type = "Robot"_n}, std::make_unique<StateMachine>(*def, world.actionsShared())).value();
    Scheduler scheduler(world, {.deterministic = true});
    auto* fsm = static_cast<StateMachine*>(world.behavior(robot));

    Name last;
    auto tick = [&](int frames) {
        for (int i = 0; i < frames; ++i) {
            motion->step(0.1);
            (void)world.blackboard(robot)->set(Key<bool>("obstacle"), sensor->blocked()); // 센서 → Blackboard
            scheduler.update(100ms);
            if (fsm->currentState() != last) {
                last = fsm->currentState();
                std::printf("t=%5.1fs x=%5.2f  %s\n", toSeconds(world.now()), motion->x(), nameString(last).c_str());
            }
        }
    };
    tick(5); // 대기
    (void)world.blackboard(robot)->set(kGoalX, 3.0);
    (void)world.sendEvent(robot, Event{"Goal"_n});
    tick(20); // 이동 중 (2s)
    sensor->m_blocked = true; // 장애물 등장
    tick(10);
    sensor->m_blocked = false; // 장애물 사라짐 → 복구 → 다시 이동
    tick(80);

    const i64 done = world.blackboard(robot)->getOr(kTasksDone, 0);
    const i64 recoveries = world.blackboard(robot)->getOr(kRecoveries, 0);
    std::printf("tasks done %lld, recoveries %lld, final x=%.2f\n", static_cast<long long>(done),
                static_cast<long long>(recoveries), motion->x());
    const bool ok = done == 1 && recoveries == 1 && fsm->currentState() == "Idle"_n && std::fabs(motion->x() - 3.0) < 0.1;
    std::printf("%s\n", ok ? "OK" : "FAILED");
    return ok ? 0 : 1;
}
