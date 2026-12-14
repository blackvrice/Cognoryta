# 보안 · 안전

## 안전이 중요한 시스템

Cognoryta의 판단(FSM · BT · Condition · 사용자 안전 조건)을 **하드웨어 안전 인터록, 독립적인 비상 정지 시스템, 인증된 안전 PLC의 대체물로 쓰지 마세요.**
Cognoryta는 안전 인증을 받지 않았고, 실시간 응답 시간을 보장하지 않으며, 사용자 콜백 · 운영체제 스케줄링 · 메모리 할당에 따라 지연될 수 있습니다.
`examples/industrial_control`의 SafeStop은 상위 수준 행동 관리 예시이며 안전 기능이 아닙니다.

비가역적인 외부 변경(장비 동작 · 외부 요청)을 자동으로 되돌린다고 가정하지 않습니다. `compensate`는 사용자가 정의한 보상 동작일 뿐입니다.

## 신뢰할 수 없는 입력

| 입력 | 처리 |
|---|---|
| 잘못된 Handle(제거된 Agent · 세대 불일치 · 0) | `NotFound` / `COGNORYTA_ERROR_NOT_FOUND` 오류. UB 아님 |
| 잘못된 정의(BT · FSM) | `build()`가 검증해 거부. fuzz 대상 |
| 무한 실행 | tick당 단계 예산(`maxStepsPerTick`), FSM tick당 전이 상한, 이벤트 재귀 깊이 · 큐 크기 · inbox 상한, 갱신당 이벤트 수 상한 |
| 이벤트 폭주 | inbox를 넘는 이벤트는 버리고 계수, 큐 크기 상한 초과 시 `enqueue` 실패 |
| C ABI 인수 | NULL · struct_size 0 · 잘못된 열거 값 검사, 버퍼 크기 검사 |
| 사용자 콜백 예외(C++) | Action은 `Failed(Exception)`, C ABI 경계 밖으로 예외가 나가지 않음 |

0.1.0에는 파일 · 네트워크 입력이 없습니다(직렬화 형식은 후속 버전). 직렬화가 추가되면 크기 · 깊이 · 개수 상한과 fuzz를 함께 추가합니다.

## 의존성 무결성

Axiontela 바이너리 패키지는 `axiontela.lock.json`의 SHA-256으로 검증한 뒤에만 씁니다. 바이너리 패키지에는 파일별 `checksums.sha256`, 압축 파일 `.sha256`, SPDX SBOM(`sbom.spdx.json`)이 들어갑니다.

## 취약점 보고

GitHub 저장소 `blackvrice/Cognoryta`의 Security Advisory(비공개 보고)를 이용해 주세요.
