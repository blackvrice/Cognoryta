# Cognoryta v0.2.0 기능 및 마이그레이션 가이드

## 1. HFSM & Statechart 의미론
Cognoryta v0.2.0의 `StateMachine`은 기존 평탄 FSM API를 100% 유지하면서 다음 계층/Statechart 의미론을 지원합니다(전체 UML 2.5 표준 준수를 주장하지 않으며, 아래 명시된 규칙만 보장합니다):
- **최소 공통 조상(LCA) 기반 Exit/Entry**: External 전이 시 `LCA(from, to)`를 계산하여 가장 깊은 활성 리프부터 `LCA` 직계 자식까지 역순으로 Exit하고, `LCA` 직계 자식부터 `to`까지 외부→내부 순으로 Entry합니다.
- **Local 전이**: `from`이 `to`의 조상일 때 `from` 자신을 Exit/Enter하지 않고 자식 서브트리만 교체합니다.
- **우선순위 및 충돌 해결**:
  1. 가장 깊은 활성 자식 상태의 전이가 부모 상태의 전이보다 우선합니다.
  2. 같은 상태 내에서는 `priority` 내림차순 → 선언 순서입니다.
  3. Parallel 상태의 각 Orthogonal Region은 선언 순서대로 논리적 동시 실행(Run-to-completion)을 수행합니다.
- **History / Pseudo-States**: `ShallowHistory`(직계 자식 복원), `DeepHistory`(리프 경로 복원), `Choice`/`Junction`(즉시 분기), `Fork`/`Join`, `Completion` 트리거, `deferredEvents`(상태 변경 후 재평가).
- **무한 전이 방지**: `maxTransitionsPerTick` 및 `kMaxPseudoDepth(16)` 상한으로 차단합니다.

## 2. Stack FSM (`StackStateMachine`)
- `pushState` 시 현재 top 상태의 활동 Action을 `suspend()`하고 새 상태를 진입합니다.
- `popState` 시 현재 top 상태를 Exit/취소하고 이전 상태를 `resume()`합니다.
- 빈 스택 Pop, 최대 깊이(`maxDepth`) 초과, 알 수 없는 상태 Push는 모두 `ErrorCode`로 안전하게 거부합니다.

## 3. 고급 Behavior Tree · Observer Abort · Subtree
- **Observer Abort**: `Guard`/`Conditional`에 `AbortPolicy::Self | LowerPriority | Both`를 지정하면 조건이 참조하는 Blackboard 키를 구독하여 변경된 조건만 dirty 재평가합니다(중복 변경 병합, 재진입 방지).
- **Subtree / Dynamic Subtree**: `SubtreeBinding`으로 `localScope`, `inputMappings`, `outputMappings`, 고정 `parameters`를 지원하며, `SubtreeRegistry::replace()`로 런타임 교체가 가능합니다. 정적 순환 참조 및 최대 중첩 깊이(`kMaxSubtreeDepth = 16`)를 검증합니다.

## 4. 직렬화 포맷 (`Cognoryta::Serialization`)
- **Versioned Binary**: 20바이트 헤더 (`"CGRY"` + `formatVersion=2` + `kind` + `flags` + `payloadSize` + `FNV-1a 64 checksum`) + Little-Endian 결정론적 페이로드.
- **JSON Adapter**: 외부 Visual Editor가 동일 스키마로 읽고 쓸 수 있는 구조(`formatVersion`, `kind`, `name`, `version`, `revision`, `states`/`transitions` 또는 `nodes`).
- Native 함수 포인터/메모리 주소는 저장하지 않으며, `ActionRegistry`/`ConditionRegistry`/`SubtreeRegistry`로 ID 기반 재연결합니다.

## 5. Hot Reload
- `StateMachine::reload` / `BehaviorTree::reload`에서 `Restart`, `PreserveCompatibleState`, `FinishCurrentAction`, `CancelAndRestart`를 지원합니다.
- `PreserveCompatibleState`는 새 정의의 호환성을 먼저 검증하고, 불가 시 기존 정의와 실행 상태를 그대로 유지(Rollback)하며 오류를 반환합니다.

## 6. v0.1.0 → v0.2.0 마이그레이션 가이드
- C++ ABI 인라인 네임스페이스가 `abi_v0_1` → `abi_v0_2`로 변경되었으므로 재컴파일이 필요합니다.
- C ABI 버전이 `0.1` → `0.2`로 상승했습니다(`cognoryta_check_abi(COGNORYTA_C_ABI_VERSION)`). 기존 v0.1 `struct_size`를 채워 호출하는 코드는 새 구조체에서도 호환됩니다.
- Axiontela 의존성이 `0.1.0` → `0.3.0`으로 업그레이드되었습니다.
- 선택 모듈 `Cognoryta::Hybrid`와 `Cognoryta::Serialization`이 추가되었습니다(`Cognoryta::Cognoryta`에 자동 포함).
