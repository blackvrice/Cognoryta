# Changelog

형식: [Keep a Changelog](https://keepachangelog.com/), 버전: [SemVer](https://semver.org/).

## [Unreleased]

### 수정 (첫 CI 실행에서 발견)
- `Blackboard`: `SetOptions` 기본 인수 (`= {}`) 를 감싸는 클래스 안에서 쓰면 GCC · Clang 이 거부 (CWG 1397) → 인수 없는 인라인 오버로드.
  기존 함수의 맹글 이름은 같다 (Windows 0.1.0 lib 그대로 호환).
- `Value.hpp`: GCC `-Wshadow` (열거자 `ValueType::Duration`) 를 그 선언에서만 끈다.
- 빌드: GCC · Clang 에서 `-Wno-missing-field-initializers` (지정 초기화 API), 벤치의 전역 new/delete 교체에 대한 GCC 오탐 억제,
  ASan/UBSan 에서 C 예제는 C++ 링커로.
- CI: MSVC ASan 은 `detect_leaks` 없이, Linux x64 · 공유 작업은 Axiontela 를 소스로 (Axiontela Linux 패키지가 -fPIC 아님).

## [0.2.0] — 2026-12-24

### 추가
- **Axiontela 0.3.0 업그레이드**: `axiontela.lock.json` 및 CMake 패키지 호환성 확보.
- **HFSM & Statechart (`Cognoryta::StateMachine`)**:
  - `StateKind`: `Simple`, `Composite`, `Parallel`, `Region`, `ShallowHistory`, `DeepHistory`, `Choice`, `Junction`, `Fork`, `Join`, `Final`.
  - 최소 공통 조상(LCA) 기반 Exit→Entry 순서 관리, `TransitionKind::Local`, `TransitionTrigger::Completion`, `deferredEvents` 보류 이벤트 재평가.
  - `StateMachine::activeStates()`, `isStateActive()`, `reload(newDef, HotReloadPolicy, ctx)` (실패 시 Rollback).
- **Stack FSM (`StackStateMachine`)**: `pushState`, `popState`, `replaceState`, `peekState`, `clearStack`, `suspend`, `resume`, `maxDepth`, 중단 중 Action 수명 관리.
- **고급 Behavior Tree (`Cognoryta::BehaviorTree`)**:
  - Composite: `MemorySequence`, `MemorySelector`, `RandomSequence`, `RandomSelector`, `WeightedRandomSelector`, `PrioritySelector`, `ParallelAll`/`ParallelAny`/`ParallelThreshold`.
  - Decorator: `RepeatUntilSuccess`, `RepeatUntilFailure`, `Cooldown`, `Delay`, `RateLimiter`, `Guard`, `Conditional`, `RunOnce`.
  - Leaf: `WaitEvent`, `SetBlackboardValue`, `CompareBlackboardValue`, `EmitEvent`, `CustomNode`, `Subtree`, `DynamicSubtree`.
  - **Observer Abort** (`AbortPolicy::None | Self | LowerPriority | Both`): Blackboard 키 구독 및 이벤트 기반 dirty 재평가, 중복 병합, 즉시 중단.
  - **Subtree & Dynamic Subtree**: `SubtreeRegistry`, `SubtreeBinding` (키 매핑, Local/Parent 스코프, 파라미터), 순환/깊이 검출, 런타임 교체.
  - **Hot Reload**: `BehaviorTree::reload(newDef, HotReloadPolicy, ctx)` (호환 상태 유지 및 실패 시 Rollback).
- **선택적 통합 모듈 `Cognoryta::Hybrid`**: `BehaviorTreeActivity` (HFSM/FSM 상태 내 BT 실행), `StateMachineActivity` (BT 내 FSM 실행).
- **정의 직렬화 모듈 `Cognoryta::Serialization`**: Versioned Binary (Magic `"CGRY"` + 포맷 버전 2 + FNV-1a 체크섬) 및 JSON Adapter, `ConditionRegistry`, Blackboard Schema 직렬화, 입력 크기/깊이/손상/버전 검증.
- **Core / Action / Scheduler 개선**:
  - `Blackboard`: `BlackboardScope`, `KeySchema` 조회, `dirtyKeys`/`isDirty`/`clearDirty`, `resetToDefaults()`, 타입 안전 `Batch::set`.
  - `EventBus`: `enqueueCoalesced` 중복 병합, `preventSameTypeReentrancy` 재진입 방지, 취소 O(1) 조회.
  - `ActionRunner`: Suspend 동안 Timeout 정지 보정, 비동기 Action 세대 토큰으로 취소 후 결과 무효화.
  - `World` / `Scheduler`: `eventDriven` / `sleep` / `wake`, 그룹 제어, 우선순위 기아 방지(`starvationAging`), `deterministicParallel` 병렬 결정론, `debugSnapshotJson()`, 확장된 `TraceKind` 및 `SchedulerStats`.
- **C ABI v0.2 (`cognoryta_c`)**: `COGNORYTA_C_ABI_VERSION` 0.2, `cognoryta_capabilities()`, HFSM/Statechart, Stack FSM, 고급 BT/Guard, Hot Reload, Binary/JSON 직렬화, Event 구독, Debug Snapshot, Runtime Stats.
- **Navoryta 선택적 연동**: `integrations/navoryta/NavorytaAdapter.hpp` (핵심 라이브러리 무의존, Mock 검증 샘플 포함).
- **신규 샘플 6종**: `hfsm_statechart`, `advanced_bt`, `serialization_hotreload`, `rts_simulation` (1,200 유닛), `server_automation`, `massive_agents` (10,000 Agent).

## [0.1.0] — 2026-12-15

처음 버전.

### 추가
- Core: `Name`(consteval 해시 · intern), `Duration`, `Status`, `ExecutionBudget` · `CancellationToken`.
- Value(15개 형식) · `Key<T>`; Blackboard(스키마 · 계층 · TTL · Revision · CAS · Batch · Snapshot · 알림 · Synchronized).
- EventBus(우선순위 · 지연 · 취소 · 이력 · 재귀 깊이 · 큐 상한); `TickContext` · `CommandBuffer` · `Executor`.
- Condition(비교 · 범위 · 논리 · 시간 · 이벤트 · 사용자 함수, 평탄 프로그램).
- Action 수명(Initialize → Validate → Start → Update → 끝 → Cleanup) · 재시도 · 제한 시간 · 취소 · 정지/재개 · 중단 불가 · 스레드 지정 · 보상 · 비동기 · 인스턴스 재사용.
- FSM: 이벤트 · 조건 · 시간 · 활동 완료 전이, 우선순위, 내부/자기 전이, 모든 상태 전이, 검증, 무한 전이 방지, 스냅샷/복원, 전이 고르는 순서(`TransitionOrder::StateFirst` · `Unified`).
- Behavior Tree: Sequence · Selector · Reactive Sequence/Selector · Parallel · Inverter · Succeeder · Failer · Repeat · Retry · Timeout · Condition · Action · Wait; 정의 공유, 검증, JSON.
- World(Agent 수명 · 일괄 생성/제거 · 그룹 · 정지/재개 · 갱신 주기 · 우선순위 · 이벤트 · 스냅샷 · 상태 해시) · Scheduler(병렬 · 결정론 · 상한 · 시간 예산 · 지연 통계).
- Trace(링 버퍼 · JSON) · Profiling(지연 백분위).
- C ABI `cognoryta_c`(95개 함수).
- 예제: game_ai · industrial_control · workflow · robotics · c_abi.
- 시험 · 벤치마크 · fuzz 대상 · 패키징 · 소비자 프로젝트 · CI 작업 · 문서.

### 수정(개발 중 발견)
- 첫 Agent의 ID가 0으로 인코딩되어 "대상 없음"과 겹쳐 그 Agent에게 가는 이벤트가 버려지던 결함: Agent · 그룹 세대를 1부터 시작.
- `manifest.json`의 `sharedCxx` 값이 따옴표 없이 쓰여 JSON이 깨지던 결함.

### 알려진 제약
- 패키지는 windows-x64-msvc 하나. 게시 때 다른 플랫폼은 미검증이었다 (그 뒤 CI 결과는 [Unreleased] · DEVELOPMENT_CHECKLIST).
- Agent 정지 중에도 실행 중 Action의 시뮬레이션 시각 제한 시간은 계속 흐릅니다.
- 직렬화 형식 없음(스냅샷은 메모리 객체).
