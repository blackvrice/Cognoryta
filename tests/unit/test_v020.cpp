#include "doctest/doctest.h"

#include <atomic>
#include <string>
#include <vector>

#include <cognoryta/behaviortree/BehaviorTree.hpp>
#include <cognoryta/blackboard/Blackboard.hpp>
#include <cognoryta/capi/cognoryta.h>
#include <cognoryta/condition/Condition.hpp>
#include <cognoryta/event/Event.hpp>
#include <cognoryta/hybrid/HybridBehavior.hpp>
#include <cognoryta/scheduler/Scheduler.hpp>
#include <cognoryta/serialization/DefinitionSerializer.hpp>
#include <cognoryta/statemachine/StackStateMachine.hpp>
#include <cognoryta/statemachine/StateMachine.hpp>

using namespace cognoryta;
using namespace cognoryta::literals;

// ---- 1. HFSM & Statechart ---------------------------------------------------------------------------------------

TEST_CASE("v0.2.0 HFSM: nested states and LCA Exit/Entry order") {
    std::vector<std::string> log;
    auto rec = [&](const char* tag) { return [&log, tag](TickContext&) { log.emplace_back(tag); }; };

    StateMachineBuilder b("UnitHFSM"_n);
    b.state({.id = "Alive"_n, .onEnter = rec("+Alive"), .onExit = rec("-Alive"), .kind = StateKind::Composite, .initialChild = "Idle"_n})
        .state({.id = "Idle"_n, .onEnter = rec("+Idle"), .onExit = rec("-Idle"), .parent = "Alive"_n})
        .state({.id = "Move"_n, .onEnter = rec("+Move"), .onExit = rec("-Move"), .parent = "Alive"_n, .kind = StateKind::Composite, .initialChild = "Moving"_n})
        .state({.id = "Moving"_n, .onEnter = rec("+Moving"), .onExit = rec("-Moving"), .parent = "Move"_n})
        .state({.id = "WaitingPath"_n, .onEnter = rec("+WaitPath"), .onExit = rec("-WaitPath"), .parent = "Move"_n})
        .state({.id = "Combat"_n, .onEnter = rec("+Combat"), .onExit = rec("-Combat"), .parent = "Alive"_n, .kind = StateKind::Composite, .initialChild = "Search"_n})
        .state({.id = "Search"_n, .onEnter = rec("+Search"), .onExit = rec("-Search"), .parent = "Combat"_n})
        .state({.id = "Attack"_n, .onEnter = rec("+Attack"), .onExit = rec("-Attack"), .parent = "Combat"_n})
        .state({.id = "Dead"_n, .onEnter = rec("+Dead"), .final = true})
        .initial("Alive"_n)
        .onEvent("Idle"_n, "Move"_n, "Go"_n)
        .onEvent("Moving"_n, "WaitingPath"_n, "Blocked"_n)
        .onEvent("Move"_n, "Combat"_n, "EnemySeen"_n) // 부모 전이
        .onEvent("Search"_n, "Attack"_n, "Locked"_n)
        .onEvent("Alive"_n, "Dead"_n, "Killed"_n);

    auto def = b.build().value();
    CHECK(def->hasHierarchy());
    StateMachine fsm(def);
    Blackboard bb;
    TickContext ctx;
    ctx.blackboard = &bb;

    CHECK(fsm.tick(ctx) == Status::Running);
    CHECK(fsm.isStateActive("Alive"_n));
    CHECK(fsm.isStateActive("Idle"_n));
    CHECK(log == std::vector<std::string>{"+Alive", "+Idle"});

    log.clear();
    (void)fsm.dispatchEvent("Go"_n);
    fsm.tick(ctx);
    CHECK(fsm.isStateActive("Alive"_n));
    CHECK(fsm.isStateActive("Move"_n));
    CHECK(fsm.isStateActive("Moving"_n));
    CHECK_FALSE(fsm.isStateActive("Idle"_n));
    // LCA(Idle, Move) = Alive → Alive 는 나가지 않는다!
    CHECK(log == std::vector<std::string>{"-Idle", "+Move", "+Moving"});

    log.clear();
    (void)fsm.dispatchEvent("EnemySeen"_n);
    fsm.tick(ctx);
    // Moving → Move 순으로 Exit, Combat → Search 순으로 Enter (Alive 유지)
    CHECK(log == std::vector<std::string>{"-Moving", "-Move", "+Combat", "+Search"});

    log.clear();
    (void)fsm.dispatchEvent("Killed"_n);
    CHECK(fsm.tick(ctx) == Status::Success);
    CHECK(log == std::vector<std::string>{"-Search", "-Combat", "-Alive", "+Dead"});
}

TEST_CASE("v0.2.0 Statechart: Parallel orthogonal regions, Completion, History, Choice, Deferred") {
    StateMachineBuilder b("Chart"_n);
    b.parallel("Active"_n)
        .region("Locomotion"_n, "Active"_n, "Walk"_n)
        .state({.id = "Walk"_n, .parent = "Locomotion"_n, .deferredEvents = {"Reload"_n}})
        .state({.id = "Run"_n, .parent = "Locomotion"_n})
        .state({.id = "LocoDone"_n, .final = true, .parent = "Locomotion"_n, .kind = StateKind::Final})
        .region("Weapon"_n, "Active"_n, "Ready"_n)
        .state({.id = "Ready"_n, .parent = "Weapon"_n})
        .state({.id = "Firing"_n, .parent = "Weapon"_n})
        .state({.id = "WeaponDone"_n, .final = true, .parent = "Weapon"_n, .kind = StateKind::Final})
        .state({.id = "Paused"_n})
        .state({.id = "Done"_n, .final = true})
        .initial("Active"_n)
        .onEvent("Walk"_n, "Run"_n, "Sprint"_n)
        .onEvent("Ready"_n, "Firing"_n, "Fire"_n)
        .onEvent("Run"_n, "LocoDone"_n, "FinishAll"_n)
        .onEvent("Firing"_n, "WeaponDone"_n, "FinishAll"_n)
        .onCompletion("Active"_n, "Done"_n);

    auto def = b.build().value();
    StateMachine fsm(def);
    Blackboard bb;
    TickContext ctx;
    ctx.blackboard = &bb;

    fsm.tick(ctx);
    CHECK(fsm.isStateActive("Active"_n));
    CHECK(fsm.isStateActive("Walk"_n));
    CHECK(fsm.isStateActive("Ready"_n));

    // 각 Region 독립 전이
    (void)fsm.dispatchEvent("Sprint"_n);
    (void)fsm.dispatchEvent("Fire"_n);
    fsm.tick(ctx);
    CHECK(fsm.isStateActive("Run"_n));
    CHECK(fsm.isStateActive("Firing"_n));

    // 두 Region 모두 Final 도달 → Active Completion 이벤트 → Done
    (void)fsm.dispatchEvent("FinishAll"_n);
    CHECK(fsm.tick(ctx) == Status::Success);
    CHECK(fsm.isStateActive("Done"_n));
}

TEST_CASE("v0.2.0 Statechart: Shallow & Deep History and Choice") {
    StateMachineBuilder b("HistoryChoice"_n);
    b.composite("Work"_n, "Step1"_n)
        .state({.id = "Step1"_n, .parent = "Work"_n})
        .composite("Step2"_n, "SubA"_n, "Work"_n)
        .state({.id = "SubA"_n, .parent = "Step2"_n})
        .state({.id = "SubB"_n, .parent = "Step2"_n})
        .history("WorkH"_n, "Work"_n, true /*deep*/, "Step1"_n)
        .state({.id = "Interrupt"_n})
        .choice("Decide"_n)
        .state({.id = "High"_n})
        .state({.id = "Low"_n})
        .initial("Work"_n)
        .onEvent("Step1"_n, "Step2"_n, "Next"_n)
        .onEvent("SubA"_n, "SubB"_n, "DeepNext"_n)
        .onEvent("Work"_n, "Interrupt"_n, "Pause"_n)
        .onEvent("Interrupt"_n, "WorkH"_n, "Resume"_n)
        .onEvent("Work"_n, "Decide"_n, "Branch"_n)
        .onCondition("Decide"_n, "High"_n, Condition::compare("score"_n, CompareOp::GreaterEqual, 50.0), 10)
        .onCondition("Decide"_n, "Low"_n, Condition::constant(true), 0);

    auto def = b.build().value();
    StateMachine fsm(def);
    Blackboard bb;
    TickContext ctx;
    ctx.blackboard = &bb;

    fsm.tick(ctx);
    (void)fsm.dispatchEvent("Next"_n);
    (void)fsm.dispatchEvent("DeepNext"_n);
    fsm.tick(ctx);
    CHECK(fsm.isStateActive("SubB"_n));

    (void)fsm.dispatchEvent("Pause"_n);
    fsm.tick(ctx);
    CHECK(fsm.isStateActive("Interrupt"_n));
    CHECK_FALSE(fsm.isStateActive("SubB"_n));

    // Deep History 복원 → SubB 로 정확히 복귀
    (void)fsm.dispatchEvent("Resume"_n);
    fsm.tick(ctx);
    CHECK(fsm.isStateActive("Work"_n));
    CHECK(fsm.isStateActive("Step2"_n));
    CHECK(fsm.isStateActive("SubB"_n));

    // Choice 분기
    (void)bb.set("score"_n, Value(80.0));
    (void)fsm.dispatchEvent("Branch"_n);
    fsm.tick(ctx);
    CHECK(fsm.isStateActive("High"_n));
}

// ---- 2. Stack FSM -----------------------------------------------------------------------------------------------

TEST_CASE("v0.2.0 StackStateMachine: push, pop, replace, maxDepth, suspend/resume action") {
    int suspendedCount = 0;
    int resumedCount = 0;
    int cancelledCount = 0;

    class TrackAction final : public Action {
    public:
        TrackAction(int* s, int* r, int* c) : m_s(s), m_r(r), m_c(c) {}
        ActionStatus start(TickContext&) override { return ActionStatus::Running; }
        ActionStatus update(TickContext&) override { return ActionStatus::Running; }
        void onSuspend(TickContext&) override { ++(*m_s); }
        void onResume(TickContext&) override { ++(*m_r); }
        void cancel(TickContext&) override { ++(*m_c); }
    private:
        int* m_s;
        int* m_r;
        int* m_c;
    };

    ActionRegistry reg;
    (void)reg.add(ActionDefinition::make<TrackAction>("MoveAct"_n, &suspendedCount, &resumedCount, &cancelledCount));
    (void)reg.add(ActionDefinition::make<TrackAction>("AttackAct"_n, &suspendedCount, &resumedCount, &cancelledCount));

    StateMachineBuilder b("Stack"_n);
    b.state({.id = "Move"_n, .activity = "MoveAct"_n})
        .state({.id = "Attack"_n, .activity = "AttackAct"_n})
        .state({.id = "Heal"_n})
        .initial("Move"_n);
    auto def = b.build(&reg).value();

    StackStateMachine sm(def, nullptr, 2);
    Blackboard bb;
    TickContext ctx;
    ctx.blackboard = &bb;

    // 빈 스택 Pop 오류
    CHECK_FALSE(sm.popState(ctx).has_value());

    sm.tick(ctx);
    CHECK(sm.peekState() == "Move"_n);
    CHECK(sm.depth() == 1);

    // Push Attack → Move 활동 suspend
    CHECK(sm.pushState(ctx, "Attack"_n).has_value());
    CHECK(sm.peekState() == "Attack"_n);
    CHECK(sm.depth() == 2);
    CHECK(suspendedCount == 1);

    // 최대 깊이 초과
    CHECK_FALSE(sm.pushState(ctx, "Heal"_n).has_value());
    // 없는 상태 Push
    CHECK_FALSE(sm.pushState(ctx, "Unknown"_n).has_value());

    sm.tick(ctx); // AttackAct 시작
    CHECK(sm.popState(ctx).has_value());
    CHECK(sm.peekState() == "Move"_n);
    CHECK(cancelledCount == 1);
    CHECK(resumedCount == 1);

    CHECK(sm.replaceState(ctx, "Heal"_n).has_value());
    CHECK(sm.peekState() == "Heal"_n);
    CHECK(sm.depth() == 1);
}

// ---- 3. Advanced Behavior Tree + Observer Abort + Subtrees ------------------------------------------------------

TEST_CASE("v0.2.0 BehaviorTree: new composites, decorators, leaves") {
    ActionRegistry reg;
    int runs = 0;
    (void)reg.add(ActionDefinition::fromFunction("Count"_n, [&](TickContext&) {
        ++runs;
        return ActionStatus::Succeeded;
    }));
    int failTimes = 2;
    (void)reg.add(ActionDefinition::fromFunction("Flaky"_n, [&](TickContext&) {
        return (--failTimes >= 0) ? ActionStatus::Failed : ActionStatus::Succeeded;
    }));

    BehaviorTreeBuilder b("AdvBT"_n);
    b.sequence()
        .setBlackboard("x"_n, Value(10))
        .compareBlackboard("x"_n, CompareOp::Equal, Value(10))
        .repeatUntilSuccess(5).action("Flaky"_n)
        .runOnce().action("Count"_n)
        .prioritySelector()
            .nextPriority(1).condition(Condition::constant(false))
            .nextPriority(10).action("Count"_n)
        .end()
        .delay(100ms).action("Count"_n)
        .waitEvent("Go"_n, 500ms)
        .emitEvent("DoneEv"_n, Value(1))
     .end();

    auto def = b.build(reg).value();
    BehaviorTree bt(def);
    Blackboard bb;
    CommandBuffer cmds;
    axiontela::random::CounterRng rng(7);
    TickContext ctx;
    ctx.blackboard = &bb;
    ctx.commands = &cmds;
    ctx.rng = &rng;

    // Flaky 2번 실패 후 3번째 성공 → Delay 100ms 대기 → WaitEvent 대기
    CHECK(bt.tick(ctx) == Status::Running); // Flaky #1 fail
    CHECK(bt.tick(ctx) == Status::Running); // Flaky #2 fail
    ctx.now = 50ms;
    CHECK(bt.tick(ctx) == Status::Running); // Flaky #3 succ → Delay 시작 (now=50ms)
    ctx.now = 160ms;
    CHECK(bt.tick(ctx) == Status::Running); // Delay 끝 → WaitEvent 시작
    std::vector<Event> inbox{Event{"Go"_n}};
    ctx.inbox = inbox;
    ctx.now = 200ms;
    CHECK(bt.tick(ctx) == Status::Success);
    CHECK(runs == 3);
    CHECK(cmds.size() == 1);
}

TEST_CASE("v0.2.0 BehaviorTree: Observer Abort (Self and LowerPriority)") {
    ActionRegistry reg;
    int patrolCancelled = 0;
    int combatRuns = 0;
    class PatrolAct final : public Action {
    public:
        explicit PatrolAct(int* c) : m_c(c) {}
        ActionStatus start(TickContext&) override { return ActionStatus::Running; }
        ActionStatus update(TickContext&) override { return ActionStatus::Running; }
        void cancel(TickContext&) override { ++(*m_c); }
    private:
        int* m_c;
    };
    (void)reg.add(ActionDefinition::make<PatrolAct>("Patrol"_n, &patrolCancelled));
    (void)reg.add(ActionDefinition::fromFunction("Attack"_n, [&](TickContext&) {
        ++combatRuns;
        return ActionStatus::Succeeded;
    }));

    BehaviorTreeBuilder b("ObserverBT"_n);
    b.memorySelector()
        .guard(Condition::isTrue("enemySeen"_n), AbortPolicy::LowerPriority)
            .action("Attack"_n)
        .guard(Condition::isTrue("canPatrol"_n), AbortPolicy::Self)
            .action("Patrol"_n)
     .end();

    auto def = b.build(reg).value();
    BehaviorTree bt(def);
    Blackboard bb;
    (void)bb.set("enemySeen"_n, Value(false));
    (void)bb.set("canPatrol"_n, Value(true));
    TickContext ctx;
    ctx.blackboard = &bb;

    CHECK(bt.tick(ctx) == Status::Running); // Patrol 실행 중
    CHECK(patrolCancelled == 0);

    // 적 발견 → LowerPriority Observer Abort 가 Patrol 을 즉시 취소하고 Attack 실행!
    (void)bb.set("enemySeen"_n, Value(true));
    CHECK(bt.tick(ctx) == Status::Success);
    CHECK(patrolCancelled == 1);
    CHECK(combatRuns == 1);
}

TEST_CASE("v0.2.0 BehaviorTree: Observer survives the Blackboard being destroyed first") {
    ActionRegistry reg;
    (void)reg.add(ActionDefinition::fromFunction("Idle"_n, [](TickContext&) { return ActionStatus::Running; }));
    auto def = BehaviorTreeBuilder("ObserverLifetime"_n)
                   .selector()
                       .guard(Condition::isTrue("go"_n), AbortPolicy::Self)
                           .action("Idle"_n)
                       .action("Idle"_n)
                   .end()
                   .build(reg)
                   .value();
    BehaviorTree bt(def);
    TickContext ctx;
    for (int i = 0; i < 3; ++i) {
        // 매번 새 Blackboard (주소가 같을 수 있다) — 트리는 사라진 것을 건드리지 않고 새것을 다시 구독한다
        auto bb = std::make_unique<Blackboard>();
        (void)bb->set("go"_n, Value(true));
        ctx.blackboard = bb.get();
        CHECK(bt.tick(ctx) == Status::Running);
    }
    ctx.blackboard = nullptr;
}

TEST_CASE("v0.2.0 BehaviorTree: Static & Dynamic Subtree with key mapping and hot swap") {
    ActionRegistry reg;
    (void)reg.add(ActionDefinition::fromFunction("DoubleInput"_n, [](TickContext& ctx) {
        i64 v = ctx.blackboard->getOr(Key<i64>("in"_n), 0);
        (void)ctx.blackboard->set("out"_n, Value(v * 2));
        return ActionStatus::Succeeded;
    }));
    (void)reg.add(ActionDefinition::fromFunction("TripleInput"_n, [](TickContext& ctx) {
        i64 v = ctx.blackboard->getOr(Key<i64>("in"_n), 0);
        (void)ctx.blackboard->set("out"_n, Value(v * 3));
        return ActionStatus::Succeeded;
    }));

    auto subV1 = BehaviorTreeBuilder("Sub"_n).action("DoubleInput"_n).build(reg).value();
    auto subV2 = BehaviorTreeBuilder("Sub"_n).action("TripleInput"_n).build(reg).value();

    auto subReg = std::make_shared<SubtreeRegistry>();
    CHECK(subReg->add("Calc"_n, subV1).has_value());

    SubtreeBinding bind;
    bind.localScope = true;
    bind.inputMappings.emplace_back("value"_n, "in"_n);
    bind.outputMappings.emplace_back("out"_n, "result"_n);

    auto mainDef = BehaviorTreeBuilder("Main"_n).dynamicSubtree("Calc"_n, bind).build(reg).value();
    BehaviorTree bt(mainDef, subReg);

    Blackboard bb;
    (void)bb.set("value"_n, Value(i64{7}));
    TickContext ctx;
    ctx.blackboard = &bb;

    CHECK(bt.tick(ctx) == Status::Success);
    CHECK(bb.getOr(Key<i64>("result"_n), 0) == 14);
    CHECK_FALSE(bb.has("in"_n)); // Local Scope 오염 없음

    // Dynamic Subtree 교체
    CHECK(subReg->replace("Calc"_n, subV2).has_value());
    bt.reset();
    CHECK(bt.tick(ctx) == Status::Success);
    CHECK(bb.getOr(Key<i64>("result"_n), 0) == 21);
}

// ---- 4. Hybrid (FSM ↔ BT) + Serialization + Hot Reload ----------------------------------------------------------

TEST_CASE("v0.2.0 Hybrid: BehaviorTree inside HFSM state") {
    ActionRegistry reg;
    int gathered = 0;
    (void)reg.add(ActionDefinition::fromFunction("Gather"_n, [&](TickContext&) {
        ++gathered;
        return gathered >= 2 ? ActionStatus::Succeeded : ActionStatus::Running;
    }));
    auto gatherTree = BehaviorTreeBuilder("GatherBT"_n).action("Gather"_n).build(reg).value();
    CHECK(reg.add(makeBehaviorTreeActivity("GatherTreeAct"_n, gatherTree)).has_value());

    StateMachineBuilder fb("Worker"_n);
    fb.state({.id = "Idle"_n})
        .state({.id = "Gathering"_n, .activity = "GatherTreeAct"_n})
        .state({.id = "Done"_n, .final = true})
        .initial("Idle"_n)
        .onEvent("Idle"_n, "Gathering"_n, "Start"_n)
        .onSuccess("Gathering"_n, "Done"_n);

    auto fsmDef = fb.build(&reg).value();
    StateMachine fsm(fsmDef);
    Blackboard bb;
    TickContext ctx;
    ctx.blackboard = &bb;

    (void)fsm.dispatchEvent("Start"_n);
    CHECK(fsm.tick(ctx) == Status::Running);
    CHECK(fsm.currentState() == "Gathering"_n);
    CHECK(fsm.tick(ctx) == Status::Success);
    CHECK(fsm.currentState() == "Done"_n);
    CHECK(gathered == 2);
}

TEST_CASE("v0.2.0 Serialization: Binary & JSON round-trip and corruption rejection") {
    ActionRegistry reg;
    (void)reg.add(ActionDefinition::fromFunction("ActA"_n, [](TickContext&) { return ActionStatus::Succeeded; }));

    // HFSM 직렬화
    StateMachineBuilder fb("SerFSM"_n);
    fb.version(2).revision(3)
        .composite("Root"_n, "S1"_n)
        .state({.id = "S1"_n, .activity = "ActA"_n, .parent = "Root"_n})
        .state({.id = "S2"_n, .final = true, .parent = "Root"_n})
        .initial("Root"_n)
        .onCondition("S1"_n, "S2"_n, Condition::compare("hp"_n, CompareOp::Less, 20.0), 5);
    auto fsmDef = fb.build(&reg).value();

    auto bin1 = serializeStateMachineBinary(*fsmDef).value();
    auto bin2 = serializeStateMachineBinary(*fsmDef).value();
    CHECK(bin1 == bin2); // 결정론적 바이트열

    DeserializationContext dctx{&reg, nullptr, nullptr};
    auto fsmFromBin = deserializeStateMachineBinary(bin1, dctx).value();
    CHECK(fsmFromBin->states().size() == fsmDef->states().size());
    CHECK(fsmFromBin->version() == 2);

    // 체크섬 손상 검출
    bin1.back() ^= 0xFFu;
    CHECK_FALSE(deserializeStateMachineBinary(bin1, dctx).has_value());

    // JSON Round-Trip
    auto json = serializeStateMachineJson(*fsmDef).value();
    auto fsmFromJson = deserializeStateMachineJson(json, dctx).value();
    CHECK(fsmFromJson->states().size() == fsmDef->states().size());

    // BehaviorTree 직렬화
    auto btDef = BehaviorTreeBuilder("SerBT"_n)
                     .sequence()
                         .guard(Condition::isTrue("ready"_n), AbortPolicy::Self)
                             .action("ActA"_n)
                         .wait(250ms)
                     .end()
                     .build(reg)
                     .value();
    auto btBin = serializeBehaviorTreeBinary(*btDef).value();
    auto btFromBin = deserializeBehaviorTreeBinary(btBin, dctx).value();
    CHECK(btFromBin->nodes().size() == btDef->nodes().size());

    auto btJson = serializeBehaviorTreeJson(*btDef).value();
    auto btFromJson = deserializeBehaviorTreeJson(btJson, dctx).value();
    CHECK(btFromJson->nodes().size() == btDef->nodes().size());
}

TEST_CASE("v0.2.0 HotReload: preserve compatible state and rollback on incompatible definition") {
    auto def1 = StateMachineBuilder("HR"_n)
                    .state({.id = "A"_n})
                    .state({.id = "B"_n})
                    .initial("A"_n)
                    .onEvent("A"_n, "B"_n, "Go"_n)
                    .build()
                    .value();
    auto defCompat = StateMachineBuilder("HR"_n)
                         .revision(2)
                         .state({.id = "A"_n})
                         .state({.id = "B"_n})
                         .state({.id = "C"_n})
                         .initial("A"_n)
                         .onEvent("B"_n, "C"_n, "Next"_n)
                         .build()
                         .value();
    auto defIncompat = StateMachineBuilder("HR"_n)
                           .revision(3)
                           .state({.id = "A"_n})
                           .initial("A"_n)
                           .build()
                           .value();

    StateMachine fsm(def1);
    Blackboard bb;
    TickContext ctx;
    ctx.blackboard = &bb;
    (void)fsm.dispatchEvent("Go"_n);
    fsm.tick(ctx);
    CHECK(fsm.currentState() == "B"_n);

    // 불호환 정의 → Rollback (기존 정의 · 상태 B 유지)
    CHECK_FALSE(fsm.reload(defIncompat, HotReloadPolicy::PreserveCompatibleState, &ctx).has_value());
    CHECK(fsm.currentState() == "B"_n);
    CHECK(fsm.definition().revision() == 1);

    // 호환 정의 → 상태 B 보존 + 새 전이(B→C) 사용 가능
    CHECK(fsm.reload(defCompat, HotReloadPolicy::PreserveCompatibleState, &ctx).has_value());
    CHECK(fsm.currentState() == "B"_n);
    CHECK(fsm.definition().revision() == 2);
    (void)fsm.dispatchEvent("Next"_n);
    fsm.tick(ctx);
    CHECK(fsm.currentState() == "C"_n);
}

// ---- 5. Blackboard, EventBus, ActionRunner, Scheduler & Determinism ---------------------------------------------

TEST_CASE("v0.2.0 Core/Action/Scheduler: dirty tracking, coalescing, suspend timeout, event-driven & deterministic parallel") {
    // Blackboard dirty & resetToDefaults
    Blackboard bb;
    CHECK(bb.declare(Key<i64>("hp"_n), 100).has_value());
    CHECK(bb.set(Key<i64>("hp"_n), 42).has_value());
    CHECK(bb.isDirty("hp"_n));
    bb.clearDirty();
    CHECK_FALSE(bb.isDirty("hp"_n));
    bb.resetToDefaults();
    CHECK(bb.getOr(Key<i64>("hp"_n), 0) == 100);

    // EventBus coalescing & reentrancy guard
    EventBus bus({.coalesceDuplicates = true, .preventSameTypeReentrancy = true});
    auto s1 = bus.enqueue(Event{"Ping"_n, Value(1), 0, 10}).value();
    auto s2 = bus.enqueue(Event{"Ping"_n, Value(2), 5, 10}).value();
    CHECK(s1 == s2);
    CHECK(bus.stats().coalesced == 1);
    int reentrantFailed = 0;
    bus.subscribe("Loop"_n, [&](const Event&) {
        if (!bus.publish(Event{"Loop"_n})) {
            ++reentrantFailed;
        }
    });
    CHECK(bus.publish(Event{"Loop"_n}).has_value());
    CHECK(reentrantFailed == 1);

    // Event-Driven Sleeping Agent & Wake
    World w({.seed = 11});
    int ticks = 0;
    auto a = w.createAgent({.eventDriven = true}, makeFunctionBehavior("ED"_n, [&](TickContext&) {
                               ++ticks;
                               return Status::Running;
                           }))
                 .value();
    Scheduler sched(w);
    sched.update(16ms);
    sched.update(16ms);
    CHECK(ticks == 0); // Sleeping 상태이므로 tick 되지 않음
    CHECK(w.sendEvent(a, Event{"WakeMe"_n}).has_value());
    sched.update(16ms);
    CHECK(ticks == 1); // 이벤트로 깨어나 1회 실행 후 다시 sleep
    sched.update(16ms);
    CHECK(ticks == 1);

    // Deterministic Parallel: worker=0 vs worker=4 동일 stateHash
    auto runDet = [](u32 workers) {
        World dw({.seed = 99});
        (void)dw.actions().add(ActionDefinition::fromFunction("Step"_n, [](TickContext& ctx) {
            i64 c = ctx.blackboard->getOr(Key<i64>("c"_n), 0);
            (void)ctx.blackboard->set("c"_n, Value(c + static_cast<i64>(ctx.rng->nextU64() % 7)));
            return ActionStatus::Running;
        }));
        auto bt = BehaviorTreeBuilder("Det"_n).action("Step"_n).build(dw.actions()).value();
        for (u32 i = 0; i < 600; ++i) {
            (void)dw.createAgent({}, std::make_unique<BehaviorTree>(bt));
        }
        Scheduler s(dw, {.workerThreads = workers, .minAgentsPerJob = 64, .deterministic = true, .deterministicParallel = true});
        for (int f = 0; f < 10; ++f) {
            s.update(16ms);
        }
        return dw.stateHash();
    };
    CHECK(runDet(0) == runDet(4));
}

// ---- 6. C ABI v0.2 ----------------------------------------------------------------------------------------------

TEST_CASE("v0.2.0 C ABI: capabilities, Stack FSM, Serialization, Debug Snapshot, Runtime Stats") {
    CHECK(cognoryta_abi_version() == COGNORYTA_C_ABI_VERSION);
    const uint64_t caps = cognoryta_capabilities();
    CHECK((caps & COGNORYTA_CAP_HFSM) != 0);
    CHECK((caps & COGNORYTA_CAP_STACK_FSM) != 0);
    CHECK((caps & COGNORYTA_CAP_SERIALIZATION) != 0);
    CHECK((caps & COGNORYTA_CAP_HOT_RELOAD) != 0);

    cognoryta_world* w = nullptr;
    REQUIRE(cognoryta_world_create(nullptr, &w) == COGNORYTA_OK);

    cognoryta_fsm_builder* fb = nullptr;
    REQUIRE(cognoryta_fsm_builder_create(cognoryta_name_from("CStack"), &fb) == COGNORYTA_OK);
    cognoryta_state_desc s1{};
    s1.struct_size = sizeof(s1);
    s1.id = cognoryta_name_from("Idle");
    REQUIRE(cognoryta_fsm_builder_add_state(fb, &s1) == COGNORYTA_OK);
    cognoryta_state_desc s2{};
    s2.struct_size = sizeof(s2);
    s2.id = cognoryta_name_from("Work");
    REQUIRE(cognoryta_fsm_builder_add_state(fb, &s2) == COGNORYTA_OK);
    REQUIRE(cognoryta_fsm_builder_set_initial(fb, s1.id) == COGNORYTA_OK);

    cognoryta_fsm_definition* def = nullptr;
    REQUIRE(cognoryta_fsm_builder_build(fb, w, &def) == COGNORYTA_OK);
    cognoryta_fsm_builder_destroy(fb);

    // Binary Serialization Round Trip via C ABI
    size_t binSize = 0;
    CHECK(cognoryta_fsm_serialize_binary(def, nullptr, 0, &binSize) == COGNORYTA_ERROR_BUFFER_TOO_SMALL);
    std::vector<uint8_t> bin(binSize);
    REQUIRE(cognoryta_fsm_serialize_binary(def, bin.data(), bin.size(), &binSize) == COGNORYTA_OK);
    cognoryta_fsm_definition* def2 = nullptr;
    REQUIRE(cognoryta_fsm_deserialize_binary(bin.data(), binSize, w, &def2) == COGNORYTA_OK);

    cognoryta_agent_id agent = 0;
    REQUIRE(cognoryta_agent_create(w, nullptr, nullptr, nullptr, &agent) == COGNORYTA_OK);
    REQUIRE(cognoryta_agent_set_stack_fsm(w, agent, def2, 8) == COGNORYTA_OK);
    REQUIRE(cognoryta_agent_stack_push(w, agent, s1.id) == COGNORYTA_OK);
    REQUIRE(cognoryta_agent_stack_push(w, agent, s2.id) == COGNORYTA_OK);
    CHECK(cognoryta_agent_stack_depth(w, agent) == 2);
    cognoryta_name top = 0;
    REQUIRE(cognoryta_agent_stack_peek(w, agent, &top) == COGNORYTA_OK);
    CHECK(top == s2.id);
    REQUIRE(cognoryta_agent_stack_pop(w, agent) == COGNORYTA_OK);
    CHECK(cognoryta_agent_stack_depth(w, agent) == 1);

    // Debug Snapshot & Runtime Stats
    size_t snapLen = 0;
    CHECK(cognoryta_world_debug_snapshot_json(w, nullptr, 0, &snapLen) == COGNORYTA_ERROR_BUFFER_TOO_SMALL);
    std::string snap(snapLen, '\0');
    REQUIRE(cognoryta_world_debug_snapshot_json(w, snap.data(), snap.size(), &snapLen) == COGNORYTA_OK);
    CHECK(snap.find("agentCount") != std::string::npos);

    cognoryta_scheduler* sched = nullptr;
    REQUIRE(cognoryta_scheduler_create(w, nullptr, &sched) == COGNORYTA_OK);
    REQUIRE(cognoryta_scheduler_update(sched, 16000000, nullptr) == COGNORYTA_OK);
    cognoryta_runtime_stats rstats{};
    rstats.struct_size = sizeof(rstats);
    REQUIRE(cognoryta_scheduler_get_stats(sched, &rstats) == COGNORYTA_OK);
    CHECK(rstats.total_updates == 1);

    cognoryta_scheduler_destroy(sched);
    cognoryta_fsm_definition_destroy(def2);
    cognoryta_fsm_definition_destroy(def);
    cognoryta_world_destroy(w);
}
