# 다른 SDK · 애플리케이션과의 연동

0.1.0의 연동 지점은 모두 **사용자 쪽 코드**입니다. Cognoryta 저장소에는 다른 SDK 전용 코드가 없습니다(빈 `integrations/` 디렉터리도 만들지 않았습니다).

## 연동 지점

| 필요 | Cognoryta 쪽 지점 |
|---|---|
| 외부 상태를 판단에 넣기(센서 · ECS · 물리 질의 · 외부 모델 결과) | Blackboard에 쓰기(갱신 전), 또는 `Condition::custom` |
| 외부에서 일어난 일 알리기 | `World::sendEvent` · `broadcast` · `events().enqueue` |
| 외부 시스템 조작(이동 · 애니메이션 · 장비 · 네트워크 요청) | `Action` 하위 클래스 / `ActionDefinition::fromFunction` / `async`. 특정 스레드에서만 → `ThreadAffinity::CallerThread` |
| 엔티티와 Agent 연결 | `AgentDesc::userData`(u64) · `Value::Entity`(`EntityRef`) |
| 비동기 작업을 자체 스레드 풀로 | `Executor` 구현을 `TickContext::executor`로(Scheduler의 `asyncWorkerThreads` 대신) |
| 실행 추적을 편집기 · 디버거로 | `TraceBuffer::exportJson` · `BehaviorTree::toJson` · `nodeStatuses` · `StateMachine::currentState` |

## SDK별 계획

| SDK | 연동 방식 | 상태 |
|---|---|---|
| Axiontela | 필수 기반 (타입 · Job System · 난수 · 해시 · 프로파일링) | 구현 · 시험 |
| Navoryta | 이동 Action Adapter(경로 질의 → 이동 요청 → 도착/실패) | TODO — `examples/robotics`의 `MotionAdapter`가 형태 |
| Cytoryta | ECS Entity ↔ Agent 매핑, Component → Blackboard 동기화 | TODO |
| Dynamoryta | 물리 질의 Condition(시야 · 거리) | TODO |
| Semantoryta | 스크립트 Action · Condition | TODO |
| Serivexa | 정의 · 스냅샷 직렬화 | TODO (Serialization 모듈과 함께) |
| Nexoryta | 분산 Agent 메시지 | TODO (MultiAgent 모듈과 함께) |
| Kinetoryta · Sonoryta · Afferoryta | 애니메이션 · 오디오 Action, 입력 이벤트 | TODO |
| GraphicsSDK · Genesyra | 디버그 시각화 · 편집기(BT · FSM JSON, Trace JSON 소비) | TODO |

각 Adapter는 별도 타깃(`Cognoryta::Integration<Sdk>`)으로, 해당 SDK 바이너리 패키지가 있을 때만 빌드하는 구조로 추가합니다. 핵심 모듈은 의존하지 않습니다.

## Nova

Nova 저장소와 FFI 문서를 이 작업 환경에서 찾지 못해 **Nova 연동은 검증하지 않았습니다.**
Nova가 다음을 지원하면 C ABI를 그대로 쓸 수 있습니다:

1. C 공유 라이브러리 로드(`cognoryta_c.dll` / `libcognoryta_c.so` / `.dylib`)와 `cdecl` 호출
2. 불투명 포인터, `uint64_t` · `int64_t` · `double` · `int32_t` 값 전달
3. 첫 칸이 `uint32_t struct_size`인 C 구조체를 값/포인터로 전달
4. Nova 함수를 C 함수 포인터로 넘기는 콜백(`cognoryta_action_start_fn` 등)과 `void* user_data` — 사용자 정의 Action · Condition에 필요
5. 콜백이 갱신을 부른 스레드에서만 불리도록: `COGNORYTA_ACTION_CALLER_THREAD` · `COGNORYTA_AGENT_CALLER_THREAD`

4번(콜백)이 없으면 Agent 생성 · Blackboard · FSM/BT 정의 · 이벤트 · 갱신은 가능하지만 사용자 정의 Action · Condition은 C/C++ 쪽에 있어야 합니다.
명세의 Nova 예제(Agent 생성 · Blackboard · 사용자 Condition/Action · FSM · BT · Rule · Goal/Plan)는 Nova FFI를 확인한 뒤 작성합니다. Rule · Goal · Plan은 해당 모듈 자체가 후속 버전입니다.

## Sandbox

Cognoryta에는 Sandbox 전용 코드가 없습니다. Sandbox 통합(바이너리 패키지 다운로드 · 버전 고정 · SHA-256 확인 · `find_package` · ECS · Navigation Action · 회귀 검증)은
Sandbox 저장소에서 별도 작업으로 합니다. 이 작업에서는 수행하지 않았습니다.
