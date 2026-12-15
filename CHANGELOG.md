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
