# Cognoryta 아키텍처

## 1. 책임 범위

```
Environment → Perception → Knowledge/Blackboard/Memory → Reasoning → Decision → Planning → Behavior → Action → Feedback
```

0.1.0이 구현하는 구간은 **Blackboard → Decision(Condition) → Behavior(FSM · BT) → Action → Feedback(Event)** 과
이를 돌리는 **Agent · Scheduler**입니다. Perception · Knowledge · Memory · Reasoning · Planning은 후속 버전입니다([ROADMAP.md](ROADMAP.md)).

다른 SDK의 책임(경로 탐색 Navoryta, 물리 Dynamoryta, ECS Cytoryta, 스크립트 Semantoryta, 네트워크 Nexoryta,
학습 · 추론 · LLM 향후 SDK)은 구현하지 않습니다. 이들과는 사용자 정의 Action · Condition · Adapter로 연결합니다([INTEGRATION.md](INTEGRATION.md)).

## 2. 모듈 그래프

```
Axiontela (Base · Task)
   └── Core          core · value · context · blackboard · event · debug · profiling
         └── Action  condition · action (+ Behavior 인터페이스)
               ├── StateMachine     FSM · HFSM · Statechart · StackStateMachine
               ├── BehaviorTree     고급 BT · Observer Abort · Subtree
               ├── Agent            agent(World) · scheduler
               ├── Hybrid           (StateMachine · BehaviorTree 선택 통합)
               ├── Serialization    (StateMachine · BehaviorTree Binary/JSON 직렬화)
               └── CAPI             (위 전부 PRIVATE)
```

- 그래프는 `cmake/CognorytaModules.cmake` 한 곳에서 정의하고, `tools/check_module_deps.cmake`가 `#include`로 검증합니다(순환 · 역방향 · 플랫폼 헤더 · 다른 SDK 금지).
- `Agent`는 `StateMachine` · `BehaviorTree`에 의존하지 않습니다. Agent는 `Behavior` 인터페이스만 압니다 → FSM 단독, BT 단독, 사용자 정의 Behavior 모두 같은 방식으로 실행합니다.
- 거대한 AI Manager는 없습니다. `World`는 Agent 저장소, `Scheduler`는 갱신 정책, 각 Behavior는 자기 실행 상태만 가집니다.

## 3. 핵심 개념

| 개념 | 위치 | 설명 |
|---|---|---|
| `Name` | core/Name.hpp | 64비트 FNV-1a 식별자. `"Attack"_n`은 consteval(문자열 조회 없음). 사람이 읽을 이름은 `Name::intern`으로 등록 |
| `Value` · `Key<T>` | value/ | Bool · Int · UInt · Float · String · Enum · Vector3 · Array · Map · Timestamp · Duration · Name · Entity · User. `Key<T>`는 타입이 정해진 Blackboard 키 |
| `Blackboard` | blackboard/ | 키로 정렬된 연속 배열. 부모 계층(Agent → Group → Global), 스키마 · 읽기 전용 · TTL · Revision · CAS · Batch · Snapshot · 변경 알림. `Concurrency::Synchronized`는 공유 Blackboard용 |
| `EventBus` | event/ | 우선순위 · 지연 · 예약 · 취소 · 범위(대상 Agent) · 이력 · 재귀 깊이와 갱신당 상한(Event storm 방지) |
| `TickContext` | context/ | 한 번의 tick에 필요한 모든 것: Blackboard · 시각 · inbox · CommandBuffer · 예산 · Trace · 난수 · Executor. 전역 상태 없음 |
| `CommandBuffer` | context/ | 병렬 tick 중 다른 Agent · World에 대한 변경을 미뤄 두고 갱신 끝에 결정된 순서로 적용 |
| `Condition` | condition/ | 비교 · 범위 · AND/OR/NOT/XOR · 시간 · 이벤트 · 사용자 함수. 평탄한 프로그램으로 컴파일(트리 포인터 추적 없음) |
| `ActionDefinition` / `ActionRunner` | action/ | 정의(불변, 공유)와 실행(Agent마다). 수명 Initialize → Validate → Start → Update → Succeed/Fail/Cancel → Cleanup, 재시도 · 제한 시간 · 중단 불가 · 스레드 지정 · 보상(compensate) |
| `Behavior` | action/Behavior.hpp | Agent의 두뇌 인터페이스: `tick` · `abort` · `describe` |
| `StateMachineDefinition` / `StateMachine` | statemachine/ | 불변 정의 + Agent별 현재 상태 · 활동 실행기 |
| `BehaviorTreeDefinition` / `BehaviorTree` | behaviortree/ | 불변 평탄 노드 배열(전위 순서) + Agent별 노드 상태 배열 |
| `World` | agent/ | Agent 저장소. hot(갱신 시각 · 우선순위 · 상태)과 cold(Behavior · Blackboard · inbox) 분리 SoA, 세대 Handle |
| `Scheduler` | scheduler/ | 갱신 정책: 주기 · 우선순위 · 상한 · 시간 예산 · 병렬 · 결정론 |

## 4. 정의와 실행 상태의 분리

BT · FSM · Action 정의는 `shared_ptr<const ...>`로 불변이며 여러 Agent가 공유합니다.
Agent마다 갖는 것은 실행 상태(BT 노드 상태 배열, FSM 현재 상태와 활동 실행기, Action 인스턴스)뿐입니다.
측정값: 9노드 BT + Blackboard를 가진 Agent 하나가 약 0.5~0.8 KB([PERFORMANCE.md](PERFORMANCE.md)).

정의는 빌더로 만들고 `build()`가 검증합니다(알 수 없는 Action, 자식 수, 잘못된 계층, 도달 불가 상태,
초기 상태 누락, 중복 ID, 모호한 전이). 잘못된 정의는 실행되기 전에 오류로 거부됩니다.

## 5. 한 번의 갱신 (`Scheduler::update(dt)`)

1. 시각을 진행하고 이벤트 큐를 디스패치 → 대상 Agent의 inbox로 전달 (갱신당 상한).
2. 갱신할 Agent 선택: 활성 · 갱신 시각 도달 · 상태가 실행 가능. `maxAgentsPerUpdate`를 넘으면 우선순위 → 갱신 시각 → 생성 순번으로 골라 나머지는 다음 갱신으로 미룹니다.
3. tick: 직렬 또는 Axiontela Job System으로 병렬. 각 Agent는 자기 Blackboard · inbox · CommandBuffer만 씁니다.
   `CallerThread` Agent(UI · 장치 스레드 전용)는 항상 호출 스레드에서 실행됩니다.
4. CommandBuffer를 **선택 순서대로** 적용(다른 Agent의 Blackboard, 이벤트 전송, 정지 · 재개 · 제거).
5. 제거 요청을 적용(tick 중 제거는 지연 — 사용 중 해제 없음), 통계 · 지연 시간 기록.

## 6. 실행 예산 · 취소 · 제한 시간

- `ExecutionBudget`: 단계 수(결정론적)와 마감 시각(실제 시간). BT 노드 하나, FSM 전이 하나가 한 단계입니다. 예산이 다하면 tick은 `Running`으로 돌아오고 다음 갱신에서 이어집니다.
- FSM은 tick당 전이 수 상한(`maxTransitionsPerTick`)으로 무한 전이를 막습니다.
- `CancellationToken`은 비동기 Action 작업 함수까지 전달됩니다. Action 제한 시간은 시뮬레이션 시각 기준입니다.
- 비가역 작업을 자동으로 되돌리지 않습니다. `compensate`는 사용자가 정의한 보상 동작입니다.

## 7. 스레드 모델

- 정의 객체: 불변 → 어느 스레드에서나 읽기.
- Agent 상태: 한 갱신 안에서 한 스레드만 접근.
- Agent 로컬 Blackboard: 기본 `SingleThread`. 그룹 · 전역 Blackboard는 `Synchronized`(읽기-쓰기 잠금).
- 비동기 Action: 작업 함수는 `asyncWorkerThreads` 스레드에서 실행되며 Blackboard를 만지면 안 됩니다(결과는 다음 tick에 Action이 옮깁니다).
- 사용자 Action이 스레드 안전하다고 가정하지 않습니다: `ThreadAffinity::CallerThread` / `AgentAffinity::CallerThread`.

## 8. 결정론 모드

`SchedulerConfig::deterministic = true`일 때:

- Agent 순서: 저장 배열 순서(같은 생성 · 제거 연산열이면 같은 순서). `maxAgentsPerUpdate` 상한이 걸리면 (우선순위, 갱신 시각, 생성 순번)으로 결정적으로 고릅니다.
- 난수: Agent마다 `CounterRng(mixSeed(worldSeed, 생성 순번))`.
- 시각: 호출자가 넘기는 고정 `dt`. `frameTimeBudget`(실제 시간)은 무시합니다.
- 병렬 갱신 결과 = 직렬 결과: CommandBuffer를 선택 순서로 적용하기 때문입니다(시험 `AgentIntegration`, 벤치마크 `Determinism`에서 상태 해시 비교).
- `World::stateHash()`: Agent 상태 · Behavior 상태 · Blackboard 내용의 해시.

**결정론이 깨질 수 있는 조건 (보장하지 않음)**

- 비동기 Action: 작업 스레드의 완료 시점은 실제 시간에 의존합니다.
- 시간 예산(`frameTimeBudget`, `ExecutionBudget` 마감): 실제 시간.
- 사용자 콜백이 외부 상태(시계 · 전역 변수 · 장치)를 읽는 경우.
- 부동소수점: 같은 바이너리 · 같은 플랫폼에서만 시험했습니다. 플랫폼 · 컴파일러 · 최적화 수준이 다르면 결과가 다를 수 있습니다. **플랫폼 간 결정론은 검증하지 않았습니다.**
- 고정소수점 연산은 0.1.0에 없습니다.

## 9. 오류 처리

- C++: `axiontela::Result<T>` / `VoidResult` — `ErrorCode` + 메시지. 예외를 오류 보고에 쓰지 않습니다.
- 잘못된 Handle(제거된 Agent, 세대 불일치)은 `NotFound` 오류이며 UB가 아닙니다. Agent · 그룹 세대는 1부터 시작해 `AgentId` 0은 "대상 없음"을 뜻합니다.
- C ABI: 상태 코드 + 스레드별 `cognoryta_last_error()`. C++ 예외는 경계를 넘지 않습니다(모든 함수가 `guarded`로 감쌈).
- 사용자 콜백이 던진 예외: Action은 `Failed`(`ActionFailure::Exception`), C ABI 콜백은 C 코드라 예외가 없습니다.

## 10. 설계 결정 기록

| 결정 | 이유 |
|---|---|
| Axiontela의 `EventQueue`를 재사용하지 않고 `EventBus`를 따로 둠 | Axiontela 큐는 이벤트 형식이 템플릿 인자로 고정되고 우선순위 · 지연 · 대상 · 취소가 없음. 대신 Handle · Result · JobSystem · 난수 · 해시 · 프로파일링은 Axiontela 것을 씀 |
| C++23 | 형제 SDK(Axiontela · Kinetoryta)와 같은 표준 · 컴파일 설정 |
| 시간은 정수 나노초 `Duration` | 결정론과 누적 오차 방지 |
| Agent 세대를 1부터 | `AgentId{0,0}`이 0으로 인코딩되어 "대상 없음"과 겹치던 결함 수정 |
| `Name`은 해시만 저장 | 문자열 비교 없는 조회. 해시 충돌은 `Name::intern`이 감지해 보고 |
| Action 인스턴스 재사용(`reuseInstance`) | 재시도 · FSM 상태 재진입마다 생기던 힙 할당 제거 (0.78 → 0.03 할당/tick) |
