# AGENTS.md — AI 개발 도구용 작업 안내

저장소 전체를 다시 분석하지 않고 작업을 이어가기 위한 요약입니다. 상태의 기준은 [DEVELOPMENT_CHECKLIST.md](DEVELOPMENT_CHECKLIST.md)입니다.

## 규칙
- C++23, 이름공간 `cognoryta`(inline `COGNORYTA_ABI_NAMESPACE`), C ABI 접두사 `cognoryta_`. 주석은 한국어(형제 SDK와 같음).
- 공개 헤더 `include/cognoryta/<dir>/`, 구현 `src/<dir>/`. 디렉터리 → 모듈 대응은 `cmake/CognorytaModules.cmake`가 유일한 기준.
- 새 의존 방향을 만들면 `cmake/CognorytaModules.cmake`의 `_DEPS`도 고치고 `ModuleDependencies` 시험을 통과시킬 것.
- 예외로 오류를 보고하지 않음(`Result` / `VoidResult`). C ABI 경계는 `guarded()`로 감쌈.
- 실행 경로에서 문자열 키 조회 · 반복 할당 금지(`Name`, 용량 재사용). 할당은 `cognoryta_bench`의 allocs/op로 확인.
- 무제한 실행 금지: 새 알고리즘은 `ExecutionBudget` / 상한을 받는다.
- 아직 없는 모듈의 빈 디렉터리 · Stub을 만들지 않음. 측정하지 않은 성능 · 검증하지 않은 플랫폼을 주장하지 않음. 시험 실패를 숨기지 않음.
- PowerShell 5.1의 `Get-Content`/`Set-Content`/`>`는 UTF-8 한글을 깨뜨림 → 파일 편집은 bash `sed` 또는 `py`(Python launcher).

## 명령 (Windows)
```powershell
.\build.cmd --preset windows-msvc                                  # configure (vcvars64 안에서 cmake)
.\build.cmd --build build/windows-msvc --config Release
.\build.cmd ctest --test-dir build/windows-msvc -C Release --output-on-failure
.\build.cmd run build\windows-msvc\bin\Release\cognoryta_bench.exe --quick
.\build.cmd -DBUILD_DIR=build/windows-msvc -DCONFIG=Release -P tools/test_consumer.cmake
.\build.cmd -DBUILD_DIR=build/windows-msvc -DPLATFORM=windows-x64-msvc -P tools/package.cmake
```
`build.cmd run`은 인수를 cmd로 넘기므로 `=`가 든 인수는 `'"-max_total_time=60"'`처럼 따옴표로 감쌀 것. bash에서 `cmd //c build.cmd`는 동작하지 않음 → PowerShell에서 실행.

## 지도
| 찾는 것 | 위치 |
|---|---|
| 갱신 한 번의 흐름 | `src/scheduler/Scheduler.cpp` `update()` |
| Agent 저장 · Handle · 그룹 | `src/agent/World.cpp` |
| Action 수명 · 재시도 · 비동기 | `src/action/Action.cpp` `ActionRunner` |
| BT 노드 의미 | `src/behaviortree/BehaviorTree.cpp` `tickNode` / `tickComposite` |
| FSM 전이 선택 | `src/statemachine/StateMachine.cpp` `tick` / `fire` |
| C ABI | `include/cognoryta/capi/cognoryta.h`, `src/capi/CApi.cpp` |
| 시험 시나리오 공용 | `tests/support/Scenario.hpp` (벤치마크도 사용) |

## 현재 작업 · 다음 작업
- 0.2.0: Axiontela 0.3.0 업그레이드 · HFSM · 병렬 Statechart · History · Stack FSM · 고급 BT · Observer Abort · Subtree / Dynamic Subtree · Hybrid(FSM↔BT) · Serialization(Binary/JSON) · Hot Reload · Event-Driven/Anti-Starvation Scheduler · C ABI v0.2 · Navoryta 선택적 어댑터 구현 및 Windows x64 Debug/Release/패키지 소비자 검증 완료.
- 다음 기능 버전은 0.3.0(Decision Tree · Utility AI · Response Curve · Policy / Strategy · Explainability).
