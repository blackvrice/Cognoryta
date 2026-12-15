# Cognoryta 0.1.0 개발 체크리스트

상태: TODO · IN_PROGRESS · IMPLEMENTED(코드 있음) · TESTED(자동 시험 통과) · VERIFIED(시험 + 실제 사용 경로 확인: 예제 · 소비자 · 새니타이저) · BLOCKED.
코드 작성만으로 VERIFIED 처리하지 않습니다. 시험 · 검증은 모두 **Windows 11 x64 / MSVC 19.44** 에서만 했습니다.

## 개발 진행 (명세 49장 순서)

| # | 항목 | 상태 | 근거 |
|---|---|---|---|
| 1 | 기존 SDK · 바이너리 패키지 규격 분석 | VERIFIED | Axiontela 0.1.0 · Kinetoryta 0.1.0 규격(C++23 · 잠금 파일 · 프리셋 · 설치 · 패키지 이름) 따름, 소비자 시험 통과 |
| 2–6 | 책임 범위 · 아키텍처 · 모듈 의존성 · 로드맵 · 체크리스트 | IMPLEMENTED | ARCHITECTURE.md · ROADMAP.md · 이 문서 |
| 7 | 프로젝트 초기화 (CMake · 프리셋 · 옵션) | VERIFIED | Debug · Release · ASan 빌드 |
| 8 | Core · Context | VERIFIED | `Core` 시험, 예제 |
| 9 | Value · Blackboard | VERIFIED | `Core` 시험(타입 안전 · 계층 · TTL · CAS · Batch · Snapshot · 알림), 예제 |
| 10 | Agent | VERIFIED | `Agent` · `AgentIntegration` · `Stress` 시험, 예제 |
| 11 | Condition · Action (동기 · 비동기 · 취소 · 제한 시간 · 재시도 · 보상) | VERIFIED | `Action` · `AgentIntegration` 시험, industrial_control · workflow 예제 |
| 12 | State Machine (기본 FSM · 상태 전이 · 이벤트 전이) | VERIFIED | `StateMachine` 시험, industrial_control · robotics 예제, fuzz |
| 13 | Behavior Tree (기본 노드 · 정의 공유) | VERIFIED | `BehaviorTree` 시험, game_ai · workflow · c_abi 예제, `Stress`(2만 Agent 공유), fuzz |
| 14 | Event · Scheduler (실행 예산 · 제한 시간 · 갱신 주기) | VERIFIED | `Core` · `Agent` · `AgentIntegration` · `Stress`(이벤트 폭주) 시험 |
| 15 | Debug Trace · Profiling | TESTED | Trace JSON · 지연 백분위 시험, game_ai 예제 Trace 기록 |
| 16 | C ABI | VERIFIED | `CAPI` 시험(순수 C 포함), c_abi 예제, 패키지 소비자 `consumer_c` |
| 17 | 기존 SDK 연동 | Axiontela: VERIFIED / 그 밖: TODO | INTEGRATION.md. 선택 SDK Adapter는 0.9.0 |
| 18 | Unit Test | TESTED | ctest 16개 (Debug · Release) |
| 19 | Integration Test | TESTED | `AgentIntegration` · 소비자 시험. 다른 SDK와의 통합 시험은 해당 Adapter와 함께 TODO |
| 20 | Stress Test · Benchmark | TESTED | `Stress` 시험, `cognoryta_bench` 전체 실행 결과 PERFORMANCE.md |
| 21 | 메모리 · 동시성 검토 | TESTED | 로컬: MSVC ASan, fuzz 90초. CI ([실행](https://github.com/blackvrice/Cognoryta/actions/runs/49551405186)): Clang 19 ASan + UBSan + LeakSanitizer, TSan, MSVC ASan 전체 ctest 통과, libFuzzer 120초 (ASan) 충돌 없음. 병렬=직렬 해시 시험 |
| 22 | 멀티플랫폼 CI | TESTED | [실행](https://github.com/blackvrice/Cognoryta/actions/runs/49551405186): Windows x64 · ARM64 · 공유 · ASan, Linux GCC 14 x64 · ARM64 · 공유, Clang ASan/UBSan · TSan, fuzz, macOS arm64 (Apple Clang — 패키지 · 소비자 시험 포함), lint 통과. macOS x64: [실행](https://github.com/blackvrice/Cognoryta/actions/runs/49553384511) (`macos-15-intel` — `macos-13` 러너는 은퇴) 통과 |
| 23 | 바이너리 패키지 생성 | VERIFIED (windows-x64-msvc) | `dist/Cognoryta-0.1.0-windows-x64-msvc.zip` + `.sha256`, SBOM, 체크섬 |
| 24 | 외부 패키지 소비 프로젝트 | VERIFIED (windows-x64-msvc) | `tools/test_consumer.cmake` Debug · Release 통과, 압축을 푼 zip만으로 빌드 · 실행 통과(함께 넣은 Axiontela로 링크) |
| 25 | 범용 활용 예제 | VERIFIED | 5개 예제 실행 · 자체 확인 (ctest `Example_*`) |
| 26 | 문서 · API 검토 | IMPLEMENTED | README · ARCHITECTURE · API · ABI_POLICY · DEPENDENCIES · INTEGRATION · PACKAGING · PERFORMANCE · TEST_STRATEGY · SECURITY · ROADMAP · CHANGELOG · AGENTS |
| 27 | 0.1.0 Release | 게시 (windows-x64-msvc) | https://github.com/blackvrice/Cognoryta/releases/tag/v0.1.0 — 태그 커밋 8e8fcf9. 그 뒤 main 의 이식성 수정 (헤더 · 빌드 설정, Windows ABI 같음) 은 다음 판에 |

## 완료 조건 (명세 50장)

| 조건 | 상태 |
|---|---|
| 독립 SDK 빌드 · Agent · Blackboard · Condition · Action · FSM · BT · 비동기/취소 · Event · Scheduler · 예산/제한 시간 · C ABI · Unit/Integration Test · Benchmark | 충족 (Windows x64) |
| 메모리 · 동시성 문제 검토 | 충족 (ASan · UBSan · LSan · TSan · MSVC ASan · fuzz — CI) |
| Windows / Linux / macOS CI 결과 확인 | 충족 (CI — macOS arm64 · x64 포함) |
| x64 및 ARM64 빌드 검증 | 충족 — Windows ARM64 (MSVC) · Linux ARM64 (GCC 14) · macOS arm64 빌드 · 시험 통과, macOS x64 도 통과 (CI) |
| Debug / Release 빌드 검증 | 충족 (Windows x64) |
| 바이너리 패키지 생성 · find_package 소비자 빌드 | 충족 (windows-x64-msvc) |
| SDK 순환 의존성 없음 · Sandbox 독립성 | 충족 (`ModuleDependencies` 시험: 다른 SDK 헤더 없음, Sandbox 코드 없음) |
| 게임 이외의 활용 예제 | 충족 (산업 · 업무 · 로봇 · 서버) |
| 공개 API 문서 · 로드맵 · 체크리스트 | 충족 |
| GitHub Release 배포 가능 상태 | 충족 (windows-x64-msvc 게시). Linux 패키지: **BLOCKED** — Axiontela 0.1.0 Linux 패키지가 -fPIC 아님 (cognoryta_c .so 링크 불가). macos-arm64-appleclang 패키지는 CI 에서 만들어지고 소비자 시험 통과 — 릴리스에는 아직 올리지 않았다 |

## 알려진 문제

- Agent를 정지해도 실행 중 Action의 시뮬레이션 시각 제한 시간은 계속 흐릅니다(정지 시간을 빼지 않음).
- 1,000 Agent 이하에서 병렬 갱신 이득이 거의 없음(PERFORMANCE.md).
- 큰 규모에서 남은 할당 0.03~0.10/tick 미추적.
- Nova 연동 미검증(Nova 저장소 없음).
- 명세 39장의 `COGNORYTA_ENABLE_DECISIONTREE` · `_UTILITY` · `_RULEENGINE` · `_REASONING` · `_FUZZY` · `_GOAP` · `_HTN` · `_WORKFLOW` · `_MULTIAGENT` · `_ADAPTATION` 옵션은 모듈이 없어 아직 만들지 않았습니다. `COGNORYTA_ENABLE_DETERMINISM`도 없습니다 — 결정론 모드는 실행 시 설정(`SchedulerConfig::deterministic`)이며 빌드 옵션이 필요 없었습니다.
