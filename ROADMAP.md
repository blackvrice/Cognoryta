# 로드맵

버전 번호에 기능을 억지로 맞추지 않습니다. 기능 규모 · 의존성 · 검증 결과에 따라 버전을 나누거나 순서를 바꿉니다.
각 버전은 가능한 범위에서 단독으로 쓸 수 있는 바이너리 패키지를 냅니다. 상세 상태는 [DEVELOPMENT_CHECKLIST.md](DEVELOPMENT_CHECKLIST.md).

| 버전 | 목표 | 상태 |
|---|---|---|
| **0.1.0** | Core · Context · Value · Blackboard · Event · Condition · Action(동기 · 비동기 · 재시도 · 제한 시간 · 취소 · 보상) · FSM · 기본 BT · Agent · Scheduler · 실행 예산 · Trace · Profiling · C ABI · 바이너리 패키지 · 예제 4분야 | 완료 (v0.1.0 릴리스) |
| **0.2.0** | Axiontela 0.3.0 · HFSM(중첩 상태 · LCA) · 병렬 Statechart · History · Choice/Junction/Fork/Join · Deferred Event · Stack FSM · BT 확장(Random · Priority · Memory · Cooldown · Delay · RateLimiter · Guard · RunOnce · Observer Abort · Subtree · Dynamic Subtree) · Hybrid(FSM↔BT) · Hot Reload · 정의 직렬화(Versioned Binary + JSON) · Event-Driven/Anti-Starvation Scheduler · C ABI v0.2 · Navoryta 선택적 연동 | Windows x64 구현 · 시험 · 벤치마크 · 패키지 검증 완료 |
| 0.3.0 | Decision Tree · Utility(Consideration · Response Curve · 선택 정책 · Hysteresis · 점수 캐시 · Batch) · Policy · Strategy · Explainability(결정 이유 · 거부 이유) | TODO |
| 0.4.0 | Knowledge(Fact · Relation · Confidence · Source) · Memory(작업 · 단기 · 장기 · 일화 · 만료 · 용량) · Perception(Sensor · Observation · Fusion) · Rule Engine(Forward/Backward · Agenda · Salience · 순환 검출 · 실행 상한) | TODO |
| 0.5.0 | Reasoning(명제 · 술어 · 추론 체인 · 모순 검출 · 증거 추적, 예산 필수) · Fuzzy(Mamdani · Sugeno) · 확률(Bayesian 갱신 · Belief · 기대 효용) | TODO |
| 0.6.0 | Goal 시스템 · GOAP(A* · 회귀 · 계획 수리 · 캐시 · 탐색 예산) · 비동기 Planning | TODO |
| 0.7.0 | HTN(분해 깊이 · 순환 검증) · Task · Workflow(DAG · Checkpoint · Resume · 보상) · Constraint | TODO |
| 0.8.0 | Multi-Agent(Team · Role · 메시지 · Task Allocation · Auction · 협상 인터페이스) · Adaptation(Bandit · UCB · 정책 추적과 복원) | TODO |
| 0.9.0 | SDK 연동 Adapter(Navoryta · Cytoryta · Dynamoryta · Semantoryta · Serivexa · Nexoryta) · 성능 최적화(측정 기반) · 비교 벤치마크 · 플랫폼 간 결정론 검증 · API/ABI 안정화 · Nova 패키지 | TODO |
| 1.0.0 | 정식 안정 버전: C ABI MAJOR 안정, 문서 · 시험 · 패키지 전 플랫폼 검증 | TODO |

## 0.1.0 이후 바로 할 일

1. GitHub Actions를 실제로 실행해 Linux · macOS · ARM64 · 새니타이저 결과 확인, 실패 수정.
2. `minAgentsPerJob` 측정과 조정(1,000 Agent 이하 병렬 이득이 거의 없음).
3. 남은 할당(0.03~0.10/tick) 추적.
4. Nova FFI 확인 후 Nova 예제.
5. Sandbox 통합(별도 작업).
