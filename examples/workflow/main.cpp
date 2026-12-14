// Workflow 예제: 업무 자동화 작업 흐름 (데이터 가져오기 → 검증 → 외부 작업 → 결과 확인 → 실패 시 재시도 · 복구 → 종료).
//
// Behavior Tree 로 표현한다:
//   Sequence "Job"
//     Action  ValidateInput
//     Selector
//       Retry(3)
//         Sequence
//           Action  SubmitExternalJob   (비동기, 제한 시간 · 실패하면 compensation = 제출 취소)
//           Action  CheckResult
//       Action  Recover                 (재시도를 다 써도 실패하면 사용자 정의 복구)
//     Action  Archive
//
// 외부 시스템은 모의 (MockJobService). 처음 두 번은 실패하고 세 번째에 성공한다.
// 비가역 작업 (이미 외부에 보낸 요청) 을 자동으로 되돌린다고 가정하지 않는다 — compensate 는 사용자가 정의한 "취소 요청" 이다.

#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

#include <cognoryta/behaviortree/BehaviorTree.hpp>
#include <cognoryta/scheduler/Scheduler.hpp>

using namespace cognoryta;
using namespace cognoryta::literals;

namespace {

class MockJobService {
public:
    // 제출 번호 (성공 여부는 결과 확인 때 알 수 있다)
    int submit() { return ++m_submitted; }
    bool succeeded(int ticket) const { return ticket >= 3; }
    void cancel(int ticket) { m_cancelled.push_back(ticket); }
    int submitted() const { return m_submitted.load(); }
    const std::vector<int>& cancelled() const { return m_cancelled; }

private:
    std::atomic<int> m_submitted{0};
    std::vector<int> m_cancelled;
};

MockJobService g_service;
const Key<i64> kTicket{"ticket"};
const Key<std::string> kInput{"input"};
const Key<std::string> kLog{"log"};

void appendLog(Blackboard& bb, const std::string& line) {
    (void)bb.set(kLog, bb.getOr(kLog, std::string()) + line + "\n");
}

// 외부 작업 제출: 결과 확인과 짝을 이룬다. 실패로 끝나면 compensate 가 제출을 취소한다.
class SubmitExternalJob final : public Action {
public:
    ActionStatus start(TickContext& ctx) override {
        m_ticket = g_service.submit();
        (void)ctx.blackboard->set(kTicket, static_cast<i64>(m_ticket));
        appendLog(*ctx.blackboard, "submitted #" + std::to_string(m_ticket));
        return ActionStatus::Succeeded;
    }

private:
    int m_ticket = 0;
};

class CheckResult final : public Action {
public:
    ActionStatus start(TickContext&) override { return ActionStatus::Running; } // 결과는 다음 tick 에
    ActionStatus update(TickContext& ctx) override {
        const int ticket = static_cast<int>(ctx.blackboard->getOr(kTicket, 0));
        const bool ok = g_service.succeeded(ticket);
        appendLog(*ctx.blackboard, "result #" + std::to_string(ticket) + (ok ? " ok" : " failed"));
        return ok ? ActionStatus::Succeeded : ActionStatus::Failed;
    }
    void compensate(TickContext& ctx) override {
        const int ticket = static_cast<int>(ctx.blackboard->getOr(kTicket, 0));
        g_service.cancel(ticket); // 사용자 정의 보상: 외부 시스템에 취소 요청
        appendLog(*ctx.blackboard, "compensate: cancel #" + std::to_string(ticket));
    }
};

} // namespace

int main() {
    World world({.seed = 3});
    ActionRegistry& actions = world.actions();
    (void)actions.add(ActionDefinition::fromFunction("ValidateInput"_n, [](TickContext& ctx) {
        const std::string in = ctx.blackboard->getOr(kInput, std::string());
        appendLog(*ctx.blackboard, "validate '" + in + "'");
        return in.empty() ? ActionStatus::Failed : ActionStatus::Succeeded;
    }));
    (void)actions.add(ActionDefinition::make<SubmitExternalJob>("SubmitExternalJob"_n));
    (void)actions.add(ActionDefinition::make<CheckResult>("CheckResult"_n).withTimeout(1s).withCompensation());
    (void)actions.add(ActionDefinition::fromFunction("Recover"_n, [](TickContext& ctx) {
        appendLog(*ctx.blackboard, "recover: notify operator");
        return ActionStatus::Failed; // 복구했지만 작업은 실패로 남긴다
    }));
    (void)actions.add(ActionDefinition::fromFunction("Archive"_n, [](TickContext& ctx) {
        appendLog(*ctx.blackboard, "archive");
        return ActionStatus::Succeeded;
    }));

    BehaviorTreeBuilder b("Job"_n);
    b.sequence()
        .action("ValidateInput"_n)
        .selector()
            .retry(3)
                .sequence()
                    .action("SubmitExternalJob"_n)
                    .action("CheckResult"_n)
                .end()
            .action("Recover"_n)
        .end()
        .action("Archive"_n)
    .end();
    auto def = b.build(actions);
    if (!def) {
        std::printf("invalid: %s\n", def.error().message.c_str());
        return 1;
    }

    // 작업 두 개: 정상 입력 · 빈 입력 (검증 실패)
    auto good = world.createAgent({.type = "Job"_n}, std::make_unique<BehaviorTree>(*def)).value();
    auto bad = world.createAgent({.type = "Job"_n}, std::make_unique<BehaviorTree>(*def)).value();
    (void)world.blackboard(good)->set(kInput, std::string("invoice-2024-001.csv"));
    Scheduler scheduler(world, {.deterministic = true});
    for (int i = 0; i < 50; ++i) {
        scheduler.update(100ms);
    }
    std::printf("--- good job (%s)\n%s", agentStateName(world.state(good).value()),
                world.blackboard(good)->getOr(kLog, std::string()).c_str());
    std::printf("--- bad job (%s)\n%s", agentStateName(world.state(bad).value()),
                world.blackboard(bad)->getOr(kLog, std::string()).c_str());
    std::printf("submitted %d, cancelled %zu\n", g_service.submitted(), g_service.cancelled().size());

    const bool ok = world.state(good).value() == AgentState::Completed &&
                    world.state(bad).value() == AgentState::Failed && g_service.submitted() == 3 &&
                    g_service.cancelled().size() == 2;
    std::printf("%s\n", ok ? "OK" : "FAILED");
    return ok ? 0 : 1;
}
