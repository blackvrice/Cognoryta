# Cognoryta 0.1.0 공개 API

헤더가 기준 문서입니다(각 헤더 머리말에 사용법과 규칙이 있습니다). 이 문서는 모듈별 진입점을 정리합니다.
모든 C++ 이름은 `cognoryta` 이름공간(inline `abi_v0_1`)에 있고, `_n` 리터럴은 `cognoryta::literals`에 있습니다.

오류: 실패할 수 있는 함수는 `Result<T>` / `VoidResult`(`axiontela::Result`)를 돌려줍니다. `ErrorCode`는 Axiontela의 것입니다
(`InvalidArgument` · `NotFound` · `AlreadyExists` · `ValidationFailed` · `Timeout` · `Cancelled` · `OutOfRange` …).

## Core — `Cognoryta::Core`

| 헤더 | 주요 API |
|---|---|
| `core/Types.hpp` | `u8..u64` · `i8..i64` · `f32/f64` · `Result` · `VoidResult` · `Duration`(ns) · `seconds()` · `toSeconds()` · `Status { Idle, Running, Success, Failure, Suspended, Aborted }` |
| `core/Name.hpp` | `Name` · `"x"_n`(consteval) · `Name::intern(text)`(역조회 등록 · 충돌 검사) · `nameString(name)` |
| `core/Budget.hpp` | `CancellationSource` / `CancellationToken` · `ExecutionBudget(maxSteps)` · `setDeadline` · `consume()` · `reason()`(`BudgetStop`) |
| `core/Version.hpp` | `COGNORYTA_VERSION_MAJOR/MINOR/PATCH` · `COGNORYTA_VERSION_STRING` · `COGNORYTA_ABI_NAMESPACE`(생성 헤더) |
| `value/Value.hpp` | `Value`(15개 형식, `ValueType`) · `Key<T>` · `Vector3` · `EnumValue` · `Timestamp` · `EntityRef` · `UserValue` |
| `blackboard/Blackboard.hpp` | `Blackboard(parent, Concurrency)` · `declare` · `set` / `get` / `getOr` / `getChecked` · `compareAndSet` · `remove` · `Batch` + `apply` · `setReadOnly` · `SetOptions{ttl}` · `snapshot` / `restore` · `subscribe` / `unsubscribe` · `revision` · `purgeExpired` |
| `event/Event.hpp` | `Event{type, payload, priority, target, source}` · `EventBus` · `subscribe(type, handler, filter)` · `publish` · `enqueue(event, delay)` · `cancel(seq)` · `dispatchPending(now, max)` · `history()` · `EventBusConfig{maxQueueSize, maxPublishDepth, historyCapacity}` |
| `context/Context.hpp` | `TickContext` · `CommandBuffer`(`setValue` · `removeValue` · `postEvent` · `agentCommand(Destroy/Suspend/Resume/Cancel)` · `custom`) · `Executor` · `InlineExecutor` |
| `debug/Trace.hpp` | `TraceBuffer(capacity)` · `TraceRecord` · `TraceKind` · `records()` · `exportJson()` · `setAgentFilter` |
| `profiling/Profiling.hpp` | `LatencyHistogram`(평균 · P50 · P95 · P99) · `ProfileScope` · `monotonicNanoseconds()` |

## Action — `Cognoryta::Action`

| 헤더 | 주요 API |
|---|---|
| `condition/Condition.hpp` | `Condition::constant` · `isTrue` · `exists` · `compare(key, op, value)` · `compareKeys` · `inRange` · `elapsedSince` · `eventReceived` · `custom` · `allOf` · `anyOf` · `notOf` · `xorOf` · 연산자 `&&` `\|\|` `!` · `evaluate(ctx)` · `describe()` |
| `action/Action.hpp` | `Action`(가상: `initialize` · `validate` · `start` · `update` · `cancel` · `suspend` · `resume` · `cleanup` · `compensate`) · `ActionStatus` · `ActionFailure` · `ActionDefinition::make<T>` / `fromFunction` / `async` · `.withTimeout` · `.withRetries(n, delay)` · `.withPrecondition` · `.withEffect` · `.withAffinity` · `.uninterruptible()` · `.withCompensation()` · `ActionRegistry` · `ActionRunner`(`tick` · `cancel` · `suspend` · `resume` · `result()`) |
| `action/Behavior.hpp` | `Behavior`(가상: `tick` · `abort` · `reset` · `status` · `kind` · `hash`) · `makeFunctionBehavior` |

## StateMachine — `Cognoryta::StateMachine`

```cpp
StateMachineBuilder b("Door"_n);
b.state({.id = "Closed"_n}).state({.id = "Open"_n, .activity = "Hold"_n, .onEnter = ..., .onExit = ...})
 .initial("Closed"_n)
 .onEvent("Closed"_n, "Open"_n, "Push"_n, /*guard*/ {}, /*priority*/ 0)
 .onCondition(from, to, condition, priority)
 .onTimeout("Open"_n, "Closed"_n, 2s)
 .onSuccess(from, to) .onFailure(from, to) .onFinished(from, to)   // 상태 활동(Action) 완료
 .transition({...})                        // Internal · Self · 모든 상태에서(from = Name{}) 전이
 .maxTransitionsPerTick(16)                 // tick 당 전이 상한 (무한 전이 방지)
 .transitionOrder(TransitionOrder::Unified); // 조건 전이 고르는 순서 (아래)
ValidationReport r = b.validate(&registry); // 도달 불가 · 초기 상태 · 중복 · 모호한 전이 · 알 수 없는 Action
auto def = b.build(&registry);              // Result<shared_ptr<const StateMachineDefinition>>
StateMachine fsm(def.value(), registry);    // Behavior
fsm.currentState(); fsm.dispatchEvent("Push"_n); fsm.forceState(ctx, "Open"_n);
fsm.snapshot(now); fsm.restore(snapshot, now);
```

전이 고르는 순서 (`TransitionOrder`, C++ 만 — C ABI 는 기본값):
- `StateFirst` (기본): 지금 상태의 전이를 (우선순위 내림 → 선언 순) 먼저 보고, 모든 상태 전이는 우선순위가 **더 높을 때만** 이긴다.
- `Unified`: 두 목록을 한 목록처럼 (우선순위 내림 → 선언 순) 평가해 처음 참인 전이. guard 를 이 순서대로 부르므로 guard 의 부작용 ·
  난수 소비 순서가 정의 순서를 따른다 (외부 엔진의 기존 FSM 의미를 그대로 옮길 때).

## BehaviorTree — `Cognoryta::BehaviorTree`

```cpp
BehaviorTreeBuilder b("Guard"_n);
b.reactiveSelector()                         // sequence · selector · reactiveSequence · reactiveSelector · parallel(s, f)
   .timeout(5s).sequence()                   // 데코레이터: inverter · succeeder · failer · repeat(n) · retry(n) · timeout(d)
      .condition(Condition::isTrue("enemy"_n))
      .action("Attack"_n)
      .wait(500ms)
   .end()
   .action("Patrol"_n)
 .end();
auto def = b.build(registry);                // 검증 실패 → 오류
BehaviorTree bt(def.value());                // Agent마다 하나, 정의는 공유
bt.nodeStatus(i); bt.nodeStatuses(); bt.toJson(); bt.abort(ctx);
```

Wait · Timeout은 시뮬레이션 시각(`TickContext::now`) 기준입니다.

## Agent — `Cognoryta::Agent`

| 헤더 | 주요 API |
|---|---|
| `agent/World.hpp` | `World(WorldConfig{seed, traceCapacity, …})` · `actions()` · `globalBlackboard()` · `events()` · `trace()` · `createAgent(AgentDesc, behavior)` · `createAgents(n, desc, factory)` · `destroyAgent` / `destroyAgents` · `alive` · `suspend` / `resume` / `cancel` / `restart` · `setEnabled` · `setPriority` · `setUpdateInterval` · `setMaxSteps` · `setBehavior` · `createGroup` / `destroyGroup` / `groupBlackboard` / `groupMembers` / `suspendGroup` / `resumeGroup` · `state` · `info` · `snapshot` · `behavior` · `blackboard` · `hasCapability` · `forEachAgent` · `sendEvent` · `broadcast` · `events().enqueue`(지연 이벤트) · `stateHash` |
| `scheduler/Scheduler.hpp` | `Scheduler(world, SchedulerConfig{workerThreads, asyncWorkerThreads, minAgentsPerJob, deterministic, maxAgentsPerUpdate, frameTimeBudget, maxEventsPerUpdate})` · `update(dt) → UpdateStats` · `stats()` · `latency()` |

`AgentDesc`: `type` · `group` · `priority` · `updateInterval` · `staggerFirstUpdate` · `maxStepsPerTick` · `affinity` ·
`localBlackboard` · `wakeOnEvent` · `restartOnCompletion` · `inboxCapacity` · `userData` · `capabilities`.

`AgentState`: 명세의 13개 값(Created · Idle · Observing · Evaluating · Reasoning · Planning · Executing · Waiting · Suspended · Completed · Failed · Cancelled · Terminated)이 모두 정의되어 있습니다.
0.1.0의 World가 실제로 쓰는 값은 Created · Idle · Executing · Waiting · Suspended · Completed · Failed · Cancelled · Terminated이고, Observing · Evaluating · Reasoning · Planning은 사용자 Behavior나 후속 모듈(Perception · Reasoning · Planning)이 쓰는 값입니다.

## C ABI — `Cognoryta::CAPI` (`cognoryta_c`)

헤더: [include/cognoryta/capi/cognoryta.h](include/cognoryta/capi/cognoryta.h). 규칙은 헤더 머리말과 [ABI_POLICY.md](ABI_POLICY.md)를 보세요.

| 영역 | 함수 |
|---|---|
| 버전 · 오류 · 이름 | `cognoryta_version_string` · `abi_version` · `check_abi` · `last_error` · `result_string` · `name_from` · `name_string` |
| World | `world_create` · `world_destroy` · `world_register_action` · `world_register_async_action` · `world_global_blackboard` · `world_now` · `world_frame` · `world_agent_count` · `world_state_hash` · `world_broadcast` · `world_enqueue_event` · `world_cancel_event` · `world_enable_trace` · `world_trace_json` · `world_trace_count` · `world_trace_clear` |
| Context(콜백 안) | `context_agent` · `context_blackboard` · `context_now` · `context_dt` · `context_frame` · `context_has_event` · `context_post_event` · `context_defer_set` · `context_random` · `cancel_requested` |
| Blackboard | `blackboard_set` · `get` · `has` · `remove` · `declare` · `revision` |
| Condition | `condition_constant` · `is_true` · `exists` · `compare` · `in_range` · `event` · `custom` · `and` · `or` · `not` · `xor` · `evaluate` · `destroy` |
| FSM | `fsm_builder_create` · `add_state` · `add_transition` · `set_initial` · `set_max_transitions` · `build` · `destroy` · `fsm_definition_destroy` |
| BT | `bt_builder_create` · `open` · `end` · `condition` · `action` · `wait` · `build` · `destroy` · `bt_definition_node_count` · `bt_definition_json` · `bt_definition_destroy` |
| 그룹 · Agent | `group_create` · `group_destroy` · `group_blackboard` · `agent_create` · `agent_destroy` · `agent_alive` · `agent_get_state` · `agent_get_info` · `agent_suspend` · `agent_resume` · `agent_cancel` · `agent_restart` · `agent_set_priority` · `agent_set_update_interval` · `agent_set_fsm` · `agent_set_bt` · `agent_blackboard` · `agent_send_event` · `agent_fsm_state` · `agent_bt_node_status` |
| Scheduler | `scheduler_create` · `scheduler_update` · `scheduler_latency` · `scheduler_destroy` |

## 명세 API 이름과의 대응

| 명세 | Cognoryta |
|---|---|
| `CreateAgent` / `DestroyAgent` / `UpdateAgents` | `World::createAgent` / `destroyAgent` / `Scheduler::update` |
| `SuspendAgent` / `ResumeAgent` / `GetAgentState` | `World::suspend` / `resume` / `state` |
| `SetValue` / `GetValue` / `HasValue` / `RemoveValue` | `Blackboard::set` / `get` / `find` / `remove` |
| `SubscribeValueChanged` / `CreateSnapshot` / `RestoreSnapshot` | `Blackboard::subscribe` / `snapshot` / `restore` |
| `EvaluateCondition` | `Condition::evaluate` |
| `CreateStateMachine` · `AddState` · `AddTransition` | `StateMachineBuilder` · `state` · `transition` / `on*` |
| `DispatchEvent` · `GetCurrentState` | `StateMachine::dispatchEvent` / `World::sendEvent` · `currentState` |
| `CreateBehaviorTree` · `CreateTreeInstance` · `TickTree` · `AbortTree` · `ResetTree` · `GetNodeStatus` · `ValidateTree` | `BehaviorTreeBuilder::build` · `BehaviorTree(def)` · `tick` · `abort` · `reset` · `nodeStatus` · `build`(검증 포함) |
| `RegisterAction` · `StartAction` · `UpdateAction` · `CancelAction` · `GetActionResult` | `ActionRegistry::add` · `ActionRunner::tick` · `cancel` · `suspend` / `resume` · `result` |
| `ExplainDecision` | 0.1.0: `TraceBuffer` 기록 + `Condition::describe`. 본격 Explainability는 0.3.0 |

Utility · Rule · Planning API는 해당 버전에서 추가됩니다([ROADMAP.md](ROADMAP.md)).
