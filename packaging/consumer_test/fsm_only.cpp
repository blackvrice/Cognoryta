// 모듈 하나 (Cognoryta::StateMachine) 만 링크하는 소비자 — Agent · Scheduler 없이 FSM 을 직접 tick.
#include <cstdio>

#include <cognoryta/statemachine/StateMachine.hpp>

using namespace cognoryta;
using namespace cognoryta::literals;

int main() {
    StateMachineBuilder b("Door"_n);
    b.state({.id = "Closed"_n}).state({.id = "Open"_n}).initial("Closed"_n);
    b.onEvent("Closed"_n, "Open"_n, "Push"_n).onTimeout("Open"_n, "Closed"_n, 2s);
    auto def = b.build();
    if (!def) {
        return 1;
    }
    StateMachine door(*def);
    TickContext ctx;
    std::vector<Event> inbox{Event{"Push"_n}};
    ctx.inbox = inbox;
    door.tick(ctx);
    const bool opened = door.currentState() == "Open"_n;
    ctx.inbox = {};
    ctx.now = 3s;
    door.tick(ctx);
    const bool ok = opened && door.currentState() == "Closed"_n;
    std::printf("fsm-only consumer: %s\n", ok ? "OK" : "FAILED");
    return ok ? 0 : 1;
}
