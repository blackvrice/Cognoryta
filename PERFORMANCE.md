# 성능

측정값만 적습니다. 측정하지 않은 환경 · 규모에 대해서는 주장하지 않습니다.

## v0.2.0 측정 환경 및 v0.1.0 대비 비교

- Windows 11 Pro x64, 하드웨어 스레드 28, MSVC 19.44, Release(`/O2`), 정적 라이브러리, Axiontela 0.3.0
- 원자료: [benchmarks/results/windows-x64-msvc-v020.json](benchmarks/results/windows-x64-msvc-v020.json) · [.txt](benchmarks/results/windows-x64-msvc-v020.txt)

### v0.1.0 vs v0.2.0 핵심 비교

| 항목 | v0.1.0 평균 | v0.2.0 평균 | v0.2.0 P99 | 할당/연산 |
|---|---|---|---|---|
| Blackboard.get (32키) | 15.9 ns | **12.6 ns** | 14.2 ns | 0.00 |
| Blackboard.set (32키) | 46.0 ns | 55.3 ns | 68.0 ns | 0.00 |
| StateMachine.tick (전이 없음) | 22.2 ns | 25.3 ns | 28.4 ns | 0.00 |
| BehaviorTree.tick (9노드) | 59.7 ns | 72.0 ns | 77.3 ns | 0.00 |
| World.update mixed 1,000 (8스레드) | 142 µs | **136 µs** | 236 µs | 0.05 |
| World.update mixed 10,000 (8스레드) | 604 µs | **593 µs** | 1.15 ms | 0.05 |
| CAPI.blackboard_get | 22.5 ns | **22.4 ns** | 23.8 ns | 0.00 |

### v0.2.0 신규 시나리오 & 규모별 실측

| 항목 | 평균 | P50 | P95 | P99 | 처리량 | 메모리/Agent | 할당 |
|---|---|---|---|---|---|---|---|
| HFSM.tick (중첩 전이) | 217.3 ns | 217.2 ns | 223.9 ns | 231.2 ns | 4.60M trans/s | — | 1.50/op |
| BehaviorTree.tick (10 nodes) | 336.5 ns | 331.6 ns | 352.7 ns | 428.5 ns | 2.97M ops/s | — | 0.00/op |
| BehaviorTree.tick (50 nodes) | 1.74 µs | 1.72 µs | 1.84 µs | 2.13 µs | 573K ops/s | — | 0.00/op |
| BehaviorTree.tick (100 nodes) | 3.58 µs | 3.52 µs | 4.00 µs | 4.45 µs | 279K ops/s | — | 0.00/op |
| BehaviorTree.tick (500 nodes) | 18.55 µs | 18.26 µs | 19.94 µs | 21.84 µs | 53.9K ops/s | — | 0.00/op |
| BehaviorTree.tick (1000 nodes) | 38.78 µs | 37.61 µs | 46.43 µs | 46.71 µs | 25.8K ops/s | — | 0.00/op |
| BehaviorTree.observerAbort | 522.7 ns | 505.1 ns | 611.3 ns | 692.1 ns | 1.91M aborts/s | — | 4.00/op |
| StateMachine.hotReload (preserve) | 541.0 ns | 532.3 ns | 583.2 ns | 672.4 ns | 3.70M reloads/s | — | 6.00/op |
| World.update mixed 1 (0스레드) | 0.35 µs | 0.30 µs | 0.70 µs | 1.30 µs | 2.82M ticks/s | — | 0.07/tick |
| World.update mixed 100 (0스레드) | 15.1 µs | 13.8 µs | 21.6 µs | 51.3 µs | 6.63M ticks/s | 1,311 B | 0.05/tick |
| World.update mixed 500 (0스레드) | 73.6 µs | 69.9 µs | 101.6 µs | 115.0 µs | 6.80M ticks/s | 1,180 B | 0.05/tick |
| World.update mixed 1,000 (8스레드) | 136.1 µs | 130.1 µs | 191.9 µs | 235.7 µs | 7.35M ticks/s | 995 B | 0.05/tick |
| World.update mixed 5,000 (8스레드) | 329.3 µs | 314.7 µs | 422.1 µs | 557.1 µs | 15.18M ticks/s | 1,136 B | 0.05/tick |
| World.update mixed 10,000 (8스레드) | 593.1 µs | 562.4 µs | 851.5 µs | 1.15 ms | 16.86M ticks/s | 1,115 B | 0.05/tick |
| World.update mixed 50,000 (0스레드) | 32.26 ms | 31.97 ms | 42.80 ms | 43.24 ms | 1.55M ticks/s | 1,156 B | 0.12/tick |
| World.update mixed 50,000 (8스레드) | **9.12 ms** | 9.14 ms | 11.48 ms | **12.15 ms** | 5.48M ticks/s | 1,147 B | 0.12/tick |
| World.update light 50,000 (0스레드) | 14.16 ms | 13.86 ms | 17.69 ms | 18.33 ms | 3.53M ticks/s | 792 B | 0.00/tick |

- **16ms / 24ms 프레임 예산 기준**: 8스레드 병렬 실행 시 **50,000 mixed Agent**가 평균 9.12ms (P99 12.15ms)로 16ms 및 24ms 프레임 예산 내에서 실시간 처리됩니다.

---

## v0.1.0 기존 측정 기록

- Windows 11 Pro x64, 하드웨어 스레드 28, MSVC 19.44, Release(`/O2`), 정적 라이브러리
- `benchmarks/bench_main.cpp` (`cognoryta_bench`), 원자료: [benchmarks/results/windows-x64-msvc.json](benchmarks/results/windows-x64-msvc.json) · [.txt](benchmarks/results/windows-x64-msvc.txt)
- 평균 · P50 · P95 · P99는 반복 측정의 분포, 메모리는 프로세스 작업 집합 차이, 할당 수는 전역 `operator new` 계수
- 다시 측정: `cognoryta_bench [--quick] [--filter 이름] [--json 파일]`

## 마이크로 벤치마크

| 항목 | 평균 | P99 | 할당/연산 |
|---|---|---|---|
| Blackboard.get (32키) | 15.9 ns | 51 ns | 0 |
| Blackboard.set (32키) | 46.0 ns | 102 ns | 0 |
| Blackboard.get (부모 조회) | 36.4 ns | 56 ns | 0 |
| Blackboard.get (Synchronized, 1스레드) | 33.2 ns | 51 ns | 0 |
| Blackboard.snapshot (32키) | 304 ns | 789 ns | 2 |
| Condition.compare | 15.2 ns | 22 ns | 0 |
| Condition 합성(잎 6개) | 32.0 ns | 45 ns | 0 |
| EventBus.publish (구독자 1) | 12.9 ns | 23 ns | 0 |
| EventBus.enqueue+dispatch | 7.1 M 이벤트/s | — | 0.01 |
| StateMachine.tick (전이 없음) | 22.2 ns | 39 ns | 0 |
| StateMachine.tick (이벤트 전이) | 60.3 ns | 77 ns | 0 |
| StateMachine.tick (장비 FSM, 활동) | 18.5 ns | 32 ns | 0 |
| BehaviorTree.tick (경비 트리, 9노드) | 59.7 ns | 91 ns | 0 |
| C ABI blackboard_set / get | 44.4 / 22.5 ns | 67 / 28 ns | 0 |
| C++ Blackboard.set (같은 연산, 비교용) | 29.4 ns | 47 ns | 0 |

C ABI 호출 오버헤드는 이 연산에서 약 15 ns(값 변환 + 오류 처리 래퍼)입니다.

## Agent 규모 (World.update)

"mixed": Agent의 절반은 9노드 경비 BT, 절반은 장비 FSM(활동 Action 포함), Agent별 로컬 Blackboard, 매 갱신 tick(`tests/support/Scenario.hpp`).
"light": 작은 BT(`repeat(sequence(condition, wait))`)를 모두 공유, 로컬 Blackboard 없음(`localBlackboard=false`, 전역 Blackboard 읽기), inbox 4.

| 규모 | 작업 스레드 | 갱신 평균 | P99 | Agent-tick/s | 메모리/Agent | 할당/tick |
|---|---|---|---|---|---|---|
| mixed 100 | 0 | 13.6 µs | 27.5 µs | 7.3 M | — | 0.03 |
| mixed 1,000 | 0 | 151 µs | 391 µs | 6.6 M | 770 B | 0.03 |
| mixed 1,000 | 8 | 142 µs | 299 µs | 7.0 M | — | 0.03 |
| mixed 10,000 | 0 | 1.58 ms | 2.94 ms | 6.3 M | 855 B | 0.03 |
| mixed 10,000 | 8 | 0.60 ms | 0.98 ms | 16.6 M | 817 B | 0.03 |
| mixed 100,000 | 0 | 42.2 ms | 54.5 ms | 2.4 M | 784 B | 0.10 |
| mixed 100,000 | 8 | 11.9 ms | 14.9 ms | 8.4 M | 785 B | 0.10 |
| light 100,000 | 0 | 13.2 ms | 17.2 ms | 7.6 M | 481 B | 0 |
| light 1,000,000 | 0 | 142 ms | 147 ms | 7.1 M | 473 B | 0 |

- 100만 Agent는 **경량 Agent가 생성 · 갱신 가능하다는 확장성 확인**입니다. 갱신 한 번에 약 142 ms로, 실시간(프레임마다 전부) 처리를 뜻하지 않습니다.
  실제 대규모 배치에서는 `updateInterval` · `maxAgentsPerUpdate` · 이벤트 기반 깨우기로 tick 수를 줄입니다.
- 100 · 1,000 Agent에서는 병렬 갱신이 거의 이득이 없습니다(작업 분배 비용 ≈ 작업량). `minAgentsPerJob`(기본 64) 조정은 아직 측정하지 않았습니다.
- 100,000 mixed 직렬에서 Agent당 처리량이 떨어지는 것은 작업 집합(75 MB)이 캐시를 넘기 때문으로 보입니다(가설, 프로파일러로 확인하지 않음).

## 결정론

`Determinism (2000 agents x 50 updates, 2 runs)`: 두 실행의 상태 해시 일치. 같은 바이너리 · 같은 머신에서만 확인했습니다.

## 최적화 기록

| 변경 | 효과 (mixed 100, 할당/tick) |
|---|---|
| 기준 | 0.78 |
| `ActionDefinition::reuseInstance` — 끝난 Action 인스턴스를 다음 시작에 재사용(`fromFunction` · C ABI Action은 기본) | 0.68 |
| FSM: 활동 실행기 `assign`(재생성 대신), tick 이벤트 목록 멤버 재사용 | 0.31 |
| FSM: 상태마다 활동 실행기 보관(`m_parked`) — 상태를 오가도 인스턴스 유지 | 0.03 |

남은 0.03~0.10 할당/tick은 Blackboard 새 키 삽입(배열 증가)과 큰 규모에서의 inbox · 명령 버퍼 용량 증가로 추정되며 아직 추적하지 않았습니다.

## 비교

BehaviorTree.CPP · Boost.SML · CLIPS 등과의 직접 비교는 하지 않았습니다. 같은 하드웨어 · 같은 시나리오로 비교 벤치마크를 만드는 것은 0.9.0 작업입니다.
언어 · 실행 환경이 다른 라이브러리(py_trees · Drools · Unified Planning)는 처리 속도를 직접 비교하기 어렵습니다.
