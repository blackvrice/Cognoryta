// libFuzzer: 신뢰할 수 없는 정의 입력 → 빌더 → 검증 → 실행.
// 무작위 바이트를 BT 빌더 명령열과 FSM 상태 · 전이 목록으로 해석한다. 기대: 충돌 · 새니타이저 오류 · 무한 루프 없음.
// build() 가 거부하는 정의는 정상 (오류 결과). 통과한 정의는 몇 tick 실행해 실행 경로도 탐색한다.
#include <cstddef>
#include <cstdint>

#include <cognoryta/behaviortree/BehaviorTree.hpp>
#include <cognoryta/blackboard/Blackboard.hpp>
#include <cognoryta/statemachine/StateMachine.hpp>

using namespace cognoryta;
using namespace cognoryta::literals;

namespace {

struct Reader {
    const uint8_t* p;
    size_t n;
    bool empty() const { return n == 0; }
    uint8_t byte() {
        if (n == 0) {
            return 0;
        }
        --n;
        return *p++;
    }
};

const ActionRegistry& registry() {
    static const ActionRegistry r = [] {
        ActionRegistry reg;
        (void)reg.add(ActionDefinition::fromFunction("Ok"_n, [](TickContext&) { return ActionStatus::Succeeded; }));
        (void)reg.add(ActionDefinition::fromFunction("Fail"_n, [](TickContext&) { return ActionStatus::Failed; }));
        (void)reg.add(ActionDefinition::fromFunction("Run"_n, [](TickContext& c) {
            return c.frame % 3 == 0 ? ActionStatus::Succeeded : ActionStatus::Running;
        }));
        return reg;
    }();
    return r;
}

const Name kActions[] = {"Ok"_n, "Fail"_n, "Run"_n, "Missing"_n};
const Name kStates[] = {"S0"_n, "S1"_n, "S2"_n, "S3"_n, "S4"_n, Name{}};
const Name kEvents[] = {"E0"_n, "E1"_n};

void fuzzTree(Reader& in) {
    BehaviorTreeBuilder b;
    for (int i = 0; i < 256 && !in.empty(); ++i) {
        const uint8_t op = in.byte();
        const uint8_t arg = in.byte();
        switch (op % 16) {
        case 0: b.sequence(); break;
        case 1: b.selector(); break;
        case 2: b.reactiveSequence(); break;
        case 3: b.reactiveSelector(); break;
        case 4: b.parallel(arg % 4, (arg >> 2) % 4); break;
        case 5: b.end(); break;
        case 6: b.inverter(); break;
        case 7: b.succeeder(); break;
        case 8: b.failer(); break;
        case 9: b.repeat(arg % 5); break;
        case 10: b.retry(arg % 5); break;
        case 11: b.timeout(Duration{(arg % 50) * 1'000'000LL}); break;
        case 12: b.condition(Condition::isTrue("flag"_n)); break;
        case 13: b.action(kActions[arg % 4]); break;
        case 14: b.wait(Duration{(arg % 30) * 1'000'000LL}); break;
        default: b.condition(Condition::compare("x"_n, static_cast<CompareOp>(arg % 6), static_cast<i64>(arg))); break;
        }
    }
    auto def = b.build(registry());
    if (!def) {
        return;
    }
    BehaviorTree tree(*def);
    Blackboard bb;
    (void)bb.set(Key<bool>("flag"), true);
    (void)bb.set(Key<i64>("x"), 7);
    TickContext ctx;
    ctx.blackboard = &bb;
    for (u64 f = 0; f < 32; ++f) {
        ctx.frame = f;
        ctx.now = Duration{static_cast<i64>(f) * 5'000'000LL};
        tree.tick(ctx);
    }
    tree.abort(ctx);
}

void fuzzMachine(Reader& in) {
    StateMachineBuilder b;
    const int states = 1 + in.byte() % 6;
    for (int i = 0; i < states; ++i) {
        const uint8_t a = in.byte();
        b.state({.id = kStates[a % 6], .activity = (a & 0x40) ? kActions[(a >> 3) % 4] : Name{}, .final = (a & 0x80) != 0});
    }
    b.initial(kStates[in.byte() % 6]);
    b.maxTransitionsPerTick(1 + in.byte() % 8);
    for (int i = 0; i < 32 && !in.empty(); ++i) {
        const uint8_t op = in.byte();
        const Name from = kStates[in.byte() % 6];
        const Name to = kStates[in.byte() % 6];
        const i32 prio = static_cast<int8_t>(in.byte());
        switch (op % 6) {
        case 0: b.onCondition(from, to, Condition::isTrue("flag"_n), prio); break;
        case 1: b.onEvent(from, to, kEvents[op / 6 % 2], {}, prio); break;
        case 2: b.onTimeout(from, to, Duration{(op % 20) * 1'000'000LL}, prio); break;
        case 3: b.onSuccess(from, to, prio); break;
        case 4: b.onFailure(from, to, prio); break;
        default: b.onFinished(from, to, prio); break;
        }
    }
    (void)b.validate(&registry());
    auto def = b.build(&registry());
    if (!def) {
        return;
    }
    StateMachine m(*def);
    Blackboard bb;
    (void)bb.set(Key<bool>("flag"), true);
    std::vector<Event> inbox{Event{kEvents[0]}, Event{kEvents[1]}};
    TickContext ctx;
    ctx.blackboard = &bb;
    for (u64 f = 0; f < 32; ++f) {
        ctx.frame = f;
        ctx.now = Duration{static_cast<i64>(f) * 5'000'000LL};
        ctx.inbox = (f % 4 == 0) ? std::span<const Event>(inbox) : std::span<const Event>();
        m.tick(ctx);
    }
    m.abort(ctx);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size == 0) {
        return 0;
    }
    Reader in{data + 1, size - 1};
    if (data[0] & 1) {
        fuzzMachine(in);
    } else {
        fuzzTree(in);
    }
    return 0;
}
