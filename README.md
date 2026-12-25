# Cognoryta

Cognoryta는 특정 게임 엔진, 애플리케이션, 산업 분야에 묶이지 않는 C++23 의사결정 · 행동 관리 SDK입니다.
headless로 동작하며 게임 AI, 로봇, 산업 장비, 업무 자동화, 서버 자동화에서 같은 API를 씁니다.

- Agent · Blackboard · Event · Condition · Action(동기 · 비동기 · 재시도 · 제한 시간 · 취소 · 보상)
- Finite State Machine(이벤트 · 조건 · 시간 · 활동 완료 전이, 검증)
- Behavior Tree(정의 공유, Agent마다 실행 상태만 따로)
- Scheduler(갱신 주기 · 우선순위 · 실행 예산 · 병렬 갱신 · 결정론 모드)
- Debug Trace · Profiling · 안정 C ABI

- 버전 0.2.0. API · ABI는 0.x 동안 마이너 버전마다 바뀔 수 있습니다([ABI_POLICY.md](ABI_POLICY.md)).
- 이름공간 `cognoryta`(inline ABI 태그 `abi_v0_2`), C ABI 접두사 `cognoryta_`, CMake 타깃 `Cognoryta::Cognoryta`
- 필수 의존성: [Axiontela](https://github.com/blackvrice/Axiontela) 0.3.0(타입 · 오류 · Handle · Job System · 난수 · 해시 · 프로파일링)과 스레드.
  그 밖의 외부 라이브러리는 쓰지 않습니다(시험 전용 doctest만 포함).
- 라이선스: MIT

> **검증 범위.** 로컬: **Windows 11 x64 / MSVC 19.44** (Debug · Release · ASan). GitHub Actions: Windows x64 · ARM64, Linux GCC 14
> x64 · ARM64, Clang 19 ASan/UBSan · TSan, macOS arm64 · x64, fuzz 통과. 바이너리 패키지는 windows-x64-msvc 만 있습니다
> ([v0.1.0 릴리스](https://github.com/blackvrice/Cognoryta/releases/tag/v0.1.0)).
> 상태는 [DEVELOPMENT_CHECKLIST.md](DEVELOPMENT_CHECKLIST.md)에 있습니다.

> **안전.** Cognoryta의 판단을 하드웨어 안전 인터록이나 독립적인 비상 정지 시스템의 대체물로 쓰지 마세요([SECURITY.md](SECURITY.md)).

## 모듈

| CMake 타깃 | 내용 | 의존 |
|---|---|---|
| `Cognoryta::Core` | 타입 · `Name` · 예산/취소 · `Value` · `Blackboard` · `EventBus` · `TickContext`/`CommandBuffer` · Trace · Profiling | Axiontela |
| `Cognoryta::Action` | `Condition` · `Action`/`ActionDefinition`/`ActionRegistry`/`ActionRunner` · `Behavior` 인터페이스 | Core |
| `Cognoryta::StateMachine` | FSM · HFSM · 병렬 Statechart · History · Stack FSM · Hot Reload | Action |
| `Cognoryta::BehaviorTree` | 고급 BT · Observer Abort · Subtree / Dynamic Subtree · Hot Reload | Action |
| `Cognoryta::Agent` | `World`(Agent 수명 · 그룹 · Event-Driven/Sleeping · 상태 해시) · `Scheduler` | Action |
| `Cognoryta::Hybrid` | 선택적 FSM ↔ BT 양방향 통합 (`BehaviorTreeActivity` · `StateMachineActivity`) | StateMachine, BehaviorTree |
| `Cognoryta::Serialization` | Versioned Binary · JSON 정의 직렬화 · Schema 직렬화 | StateMachine, BehaviorTree |
| `Cognoryta::CAPI` | C ABI v0.2 — 공유 라이브러리 `cognoryta_c` | 위 전부(PRIVATE) |
| `Cognoryta::Cognoryta` | 켜진 모듈 전부 | |

모듈 그래프는 [cmake/CognorytaModules.cmake](cmake/CognorytaModules.cmake) 한 곳에서 정의합니다.
`tools/check_module_deps.cmake`가 소스의 `#include`가 이 표를 벗어나거나 순환을 만들지 않는지, 공개 헤더가 플랫폼 헤더나 다른 SDK를 끌어오지 않는지 검사합니다(ctest `ModuleDependencies`).

## 빠른 사용

```cpp
#include <cognoryta/behaviortree/BehaviorTree.hpp>
#include <cognoryta/scheduler/Scheduler.hpp>
using namespace cognoryta;
using namespace cognoryta::literals;

World world({.seed = 1});
world.actions().add(ActionDefinition::fromFunction("Patrol"_n, [](TickContext& ctx) {
    return ActionStatus::Running; // 사용자 정의 행동
}));
world.actions().add(ActionDefinition::fromFunction("Attack"_n, [](TickContext&) { return ActionStatus::Succeeded; }));

BehaviorTreeBuilder b("Guard"_n);
b.reactiveSelector()
    .sequence().condition(Condition::isTrue("enemyVisible"_n)).action("Attack"_n).end()
    .action("Patrol"_n)
 .end();
auto tree = b.build(world.actions()).value();         // 불변 정의 — 여러 Agent가 공유

auto guard = world.createAgent({.type = "Guard"_n}, std::make_unique<BehaviorTree>(tree)).value();
Scheduler scheduler(world, {.workerThreads = 4});
scheduler.update(16ms);                               // 매 프레임 / 주기
```

C에서:

```c
cognoryta_world* w; cognoryta_world_create(NULL, &w);
cognoryta_agent_id a; cognoryta_agent_create(w, NULL, NULL, NULL, &a);
```

## 빌드

```powershell
.\build.cmd --preset windows-msvc
.\build.cmd --build build/windows-msvc --config Release
.\build.cmd ctest --test-dir build/windows-msvc -C Release
```

Linux / macOS: `cmake --preset linux-gcc` · `cmake --preset macos-clang`(macOS 미검증). 프리셋 목록은 [CMakePresets.json](CMakePresets.json).
Axiontela는 기본적으로 잠금 파일([axiontela.lock.json](axiontela.lock.json))의 바이너리 패키지를 SHA-256으로 검증해 받습니다([DEPENDENCIES.md](DEPENDENCIES.md)).

주요 옵션: `COGNORYTA_BUILD_TESTS` · `_EXAMPLES` · `_BENCHMARKS` · `_SHARED`, `COGNORYTA_ENABLE_CAPI` · `_STATEMACHINE` · `_BEHAVIORTREE` · `_MULTITHREADING` · `_PROFILING` · `_DEBUG_TRACE` · `_SANITIZERS` · `_LTO`.
후속 버전 모듈(Utility · RuleEngine · GOAP · HTN …)의 옵션은 해당 모듈이 구현될 때 추가합니다.

## 다른 프로젝트에서

```cmake
find_package(Cognoryta 0.1 CONFIG REQUIRED)            # 또는 COMPONENTS StateMachine BehaviorTree
target_link_libraries(App PRIVATE Cognoryta::Cognoryta) # 필요한 모듈만: Cognoryta::StateMachine
```

바이너리 패키지와 소비자 시험은 [PACKAGING.md](PACKAGING.md)를 보세요.

## 예제

| 예제 | 분야 | 사용 기능 |
|---|---|---|
| [examples/game_ai](examples/game_ai/main.cpp) | 게임 NPC | 순찰 · 적 발견 · 공격 BT, 위험 회피 FSM, 그룹 Blackboard |
| [examples/industrial_control](examples/industrial_control/main.cpp) | 측정 장비 | 비동기 장비 Action · 제한 시간 · 재시도 · 사용자 안전 조건(SafeStop) |
| [examples/workflow](examples/workflow/main.cpp) | 업무 자동화 | 검증 → 외부 작업 → 결과 확인 → 재시도 · 보상 · 복구 (BT) |
| [examples/robotics](examples/robotics/main.cpp) | 이동 로봇 | 목표 수신 · 이동 Adapter · 장애물 · 복구 (FSM) |
| [examples/c_abi](examples/c_abi/main.c) | 서버 자동화 | 순수 C로 BT · C 콜백 Action |

모든 예제는 모의 장치를 쓰며, 끝에서 결과를 스스로 확인해 ctest(`Example_*`)로 실행됩니다.

## 문서

[ARCHITECTURE.md](ARCHITECTURE.md) · [API.md](API.md) · [ABI_POLICY.md](ABI_POLICY.md) · [DEPENDENCIES.md](DEPENDENCIES.md) ·
[INTEGRATION.md](INTEGRATION.md) · [PACKAGING.md](PACKAGING.md) · [PERFORMANCE.md](PERFORMANCE.md) · [TEST_STRATEGY.md](TEST_STRATEGY.md) ·
[SECURITY.md](SECURITY.md) · [ROADMAP.md](ROADMAP.md) · [DEVELOPMENT_CHECKLIST.md](DEVELOPMENT_CHECKLIST.md) · [CHANGELOG.md](CHANGELOG.md) · [AGENTS.md](AGENTS.md)
