# 시험 전략

도구: doctest(`tests/third_party`), ctest. 시험 실패를 숨기거나 검증을 끄고 통과시키지 않습니다.

```powershell
.\build.cmd ctest --test-dir build/windows-msvc -C Debug --output-on-failure
.\build.cmd ctest --test-dir build/windows-msvc -C Release --output-on-failure
```

## ctest 목록

| ctest | 파일 | 내용 |
|---|---|---|
| `Core` | `unit/test_core.cpp` · `test_blackboard.cpp` · `test_event.cpp` | Name · Value · 예산/취소 · Blackboard 타입 안전 · 계층 · TTL · CAS · Batch · Snapshot · 알림 · 동시 읽기 · EventBus 우선순위 · 지연 · 취소 · 재귀 깊이 |
| `Action` | `unit/test_condition.cpp` · `test_action.cpp` | Condition 합성 · describe · Action 수명 · 재시도 · 제한 시간 · 취소 · 중단 불가 · 비동기 · 스레드 지정 · 보상 · 예외 · 인스턴스 재사용 |
| `StateMachine` | `unit/test_statemachine.cpp` | 이벤트 · 조건 · 시간 · 활동 완료 전이 · 우선순위 · 내부 전이 · 검증(도달 불가 · 모호 · 중복 · 초기 상태) · 무한 전이 방지 · 스냅샷 |
| `BehaviorTree` | `unit/test_behaviortree.cpp` | 0.1.0 노드 전부 · Reactive · 중단 · 정의 공유 · 검증 · JSON · 예산 |
| `Agent` | `unit/test_agent.cpp` | Agent 수명 · 세대 Handle · 그룹 · 일괄 생성/제거 · 정지/재개 · 갱신 주기 · 우선순위 상한 · 이벤트 전달 · CommandBuffer · 스냅샷 |
| `AgentIntegration` | `integration/test_integration.cpp` | BT+FSM 혼합 · **병렬 갱신 = 직렬 갱신(상태 해시)** · 비동기 Action과 Executor · Agent 취소 → 비동기 취소 · CallerThread 보장 · EventBus → FSM |
| `Deterministic` | `deterministic/test_determinism.cpp` | 같은 시드 · 입력 → 같은 해시 · 고정 기준 해시 · FSM 스냅샷/복원 후 같은 미래 |
| `Stress` | `stress/test_stress.cpp` | 2만 Agent가 한 트리 공유 + 병렬 · 생성/제거 반복(Handle 안전) · 비동기 취소 반복 · 이벤트 폭주 상한 |
| `CAPI` | `capi/test_capi.c` · `test_capi.cpp` | 순수 C 시나리오 · 버전 · 오류 · struct_size · 값 · 조건 · BT/FSM · 콜백 release · 비동기 · 이벤트 · 해시 |
| `ModuleDependencies` | `tools/check_module_deps.cmake` | `#include`가 모듈 그래프를 따르는지, 순환 · 플랫폼 헤더 · 다른 SDK 금지 |
| `Example_*` | `examples/` | 예제 5개가 결과를 스스로 확인 |
| `BenchmarkSmoke` | `benchmarks/` | `cognoryta_bench --quick` 실행(성능 판정 아님, 깨지지 않는지만) |
| 헤더 자기 완결 | `tests/CMakeLists.txt` | 공개 헤더 각각을 단독으로 컴파일(OBJECT 라이브러리) |

## 그 밖의 검증

| 항목 | 방법 | 상태 |
|---|---|---|
| 패키지 소비자 | `tools/test_consumer.cmake` — 설치 → 별도 프로젝트 `packaging/consumer_test` find_package · 빌드 · 실행 (C++ 전체 · 단일 모듈 · C) | Windows x64 Debug · Release 통과 |
| AddressSanitizer | `windows-msvc-asan` 프리셋으로 전체 ctest | Windows MSVC 통과 |
| UBSan · LeakSanitizer · TSan | `linux-clang-asan` · `linux-clang-tsan` 프리셋 (CI) | **미실행** (로컬 Linux 없음) |
| Fuzz | `tests/fuzz/fuzz_builder.cpp` (libFuzzer): 무작위 BT · FSM 빌더 명령열 → 검증 → 32 tick 실행 | MSVC ASan+libFuzzer 90초 66,310회, 오류 없음. Linux Clang CI 작업은 미실행 |
| 멀티플랫폼 | `.github/workflows/ci.yml` (Windows · Linux · macOS, x64 · ARM64, 공유, 새니타이저, fuzz, 릴리스) | **미실행** |

## 시험이 다루지 않는 것 (알려진 공백)

- 메모리 할당 실패 주입(할당자 교체 시험 없음). C ABI는 `bad_alloc`을 `OUT_OF_MEMORY`로 바꾸지만 이 경로를 강제로 일으키는 시험은 없습니다.
- 직렬화된 정의의 손상 입력: 0.1.0에는 정의 파일 형식이 없습니다(스냅샷은 메모리 객체). Serialization 모듈은 후속 버전입니다.
- 장시간(수 시간) headless 실행: 하지 않았습니다. Stress 시험은 수 초입니다.
- Sandbox 통합 회귀: Cognoryta 저장소 밖의 작업입니다([INTEGRATION.md](INTEGRATION.md)).
