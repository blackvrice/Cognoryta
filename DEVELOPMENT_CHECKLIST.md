# Cognoryta 0.2.0 개발 체크리스트

상태: TODO · IN_PROGRESS · IMPLEMENTED(코드 있음) · TESTED(자동 시험 통과) · VERIFIED(시험 + 실제 사용 경로 확인: 예제 · 소비자 · 새니타이저) · BLOCKED.
코드 작성만으로 VERIFIED 처리하지 않습니다.

## v0.2.0 구현 및 검증 현황 (Windows 11 x64 / MSVC 19.44 기준)

| # | 항목 | 상태 | 근거 |
|---|---|---|---|
| 1 | Axiontela 0.3.0 의존성 업그레이드 | VERIFIED | `axiontela.lock.json` SHA-256 검증, Debug/Release 빌드, 패키지 소비자 테스트 통과 |
| 2 | Core · Blackboard · Event · Action 안정화 | VERIFIED | `Core`, `Action`, `V020Features` 테스트(Scope, Dirty, Default 복원, Coalescing, 재진입 방지, Suspend Timeout 보정, 비동기 세대 토큰) |
| 3 | HFSM (계층 상태 · LCA Exit/Entry · Local/Global 전이) | VERIFIED | `StateMachine`, `V020Features`, `Example_hfsm_statechart`, `Example_rts_simulation` |
| 4 | Statechart (병렬 Orthogonal Region · Shallow/Deep History · Choice/Junction/Fork/Join · Completion · Deferred Event) | VERIFIED | `V020Features`, `Example_hfsm_statechart` |
| 5 | Stack FSM (`StackStateMachine`) | VERIFIED | `V020Features`, `Example_hfsm_statechart`, C ABI 테스트 |
| 6 | 고급 Behavior Tree (Memory/Random/WeightedRandom/Priority, RepeatUntil/Cooldown/Delay/RateLimiter/Guard/RunOnce, WaitEvent/SetBB/CompareBB/EmitEvent/CustomNode) | VERIFIED | `BehaviorTree`, `V020Features`, `Example_advanced_bt`, `Example_server_automation` |
| 7 | Observer Abort (`None`/`Self`/`LowerPriority`/`Both`) | VERIFIED | `V020Features`, `Example_advanced_bt`, 벤치마크 |
| 8 | Subtree & Dynamic Subtree (키 매핑 · Local/Parent 스코프 · 순환/깊이 검출 · 동적 교체) | VERIFIED | `V020Features`, `Example_advanced_bt` |
| 9 | FSM ↔ BT 연동 (`Cognoryta::Hybrid`) | VERIFIED | `V020Features`, `Example_advanced_bt`, `Example_rts_simulation`, `ModuleDependencies` |
| 10 | 정의 직렬화 (`Cognoryta::Serialization`, Versioned Binary + JSON + Schema) | VERIFIED | `V020Features`, `Example_serialization_hotreload`, C ABI 테스트 (Round-Trip, 체크섬 손상 거부) |
| 11 | Hot Reload (`Restart` · `PreserveCompatibleState` · `FinishCurrentAction` · `CancelAndRestart` · Rollback) | VERIFIED | `V020Features`, `Example_serialization_hotreload`, C ABI 테스트 |
| 12 | 대규모 Agent 실행 최적화 (Event-Driven/Sleeping · Anti-Starvation · 병렬 결정론) | VERIFIED | `V020Features`, `Example_massive_agents`, 벤치마크(50,000 mixed Agent 8스레드 9.12ms) |
| 13 | Debug Trace 확장 & `World::debugSnapshotJson()` | TESTED | `V020Features`, C ABI 테스트 |
| 14 | Navoryta 선택적 연동 (`integrations/navoryta/NavorytaAdapter.hpp`) | TESTED (Mock) | `Example_rts_simulation` Mock 검증 완료; 실제 Navoryta 바이너리 연동은 선택적 통합 범위 |
| 15 | C ABI v0.2 (`COGNORYTA_C_ABI_VERSION` 0.2, Capabilities, HFSM, Stack FSM, Serialization, Hot Reload, Stats) | VERIFIED | `CAPI`, `V020Features`, `consumer_c` |
| 16 | 단위 · 통합 · 결정론 · 스트레스 · 모듈 의존 테스트 (23개 ctest) | VERIFIED | Debug · Release 23/23 통과 |
| 17 | 바이너리 패키지 & 외부 소비자 검증 | VERIFIED (windows-x64-msvc) | `dist/Cognoryta-0.2.0-windows-x64-msvc.zip` + `tools/test_consumer.cmake` 통과 |
| 18 | Linux / macOS / ARM64 CI 및 UBSan / TSan | TODO (CI 실행 대기) | 로컬 환경은 Windows x64 MSVC — GitHub Actions 푸시 후 검증 필요 |
