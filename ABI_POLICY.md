# ABI 정책

Cognoryta는 두 가지 바이너리 인터페이스를 가집니다. 규칙이 다릅니다.

| | C++ API (`Cognoryta::Core` …) | C ABI (`Cognoryta::CAPI`, `cognoryta_c`) |
|---|---|---|
| 용도 | 같은 컴파일러 · 표준 라이브러리로 빌드한 C++ 프로그램 | 다른 컴파일러 · 다른 언어(C · C# · Rust · Python · Nova FFI) |
| 안정성(0.x) | MINOR마다 바뀔 수 있음 | MINOR마다 바뀔 수 있음, PATCH에서는 유지 |
| 안정성(1.0 이후) | 소스 호환만 목표(ABI는 MAJOR 단위) | MAJOR 안에서 바이너리 호환 |
| 버전 표시 | inline 이름공간 `cognoryta::abi_v<MAJOR>_<MINOR>` | `COGNORYTA_C_ABI_VERSION`(헤더) · `cognoryta_abi_version()`(라이브러리) |

## C++ ABI

- inline 이름공간 태그(`COGNORYTA_ABI_NAMESPACE`, 예 `abi_v0_1`)가 심볼에 들어갑니다. 서로 다른 MINOR를 한 프로세스에 섞어 링크하면
  조용히 섞이지 않고 링크 오류로 드러납니다.
- Windows 패키지는 동적 CRT(`/MD`, Debug는 `/MDd`)로 빌드합니다. 소비자도 같은 CRT를 써야 합니다. Debug 라이브러리는 접미사 `d`입니다.
- 공개 헤더에 플랫폼 헤더(`windows.h` · `unistd.h`)와 다른 SDK 헤더(Axiontela 제외)를 넣지 않습니다(`ModuleDependencies` 시험).

## C ABI 규칙

헤더 [include/cognoryta/capi/cognoryta.h](include/cognoryta/capi/cognoryta.h) 머리말이 규칙의 원문입니다. 요약:

1. **불투명 핸들**과 짝 함수(`*_create` / `*_destroy`). NULL destroy는 아무 일도 하지 않습니다.
2. **고정 크기 정수**(`uint32_t` · `int64_t` …)와 C 호환 구조체만. 불(bool)은 `cognoryta_bool`(`int32_t`).
3. **struct_size**: 입력 구조체의 첫 칸. 라이브러리는 아는 크기까지만 읽고 나머지는 기본값 — 옛 헤더로 빌드한 프로그램이 새 라이브러리와 동작합니다.
   새 필드는 **끝에만** 추가합니다. 0이면 `INVALID_ARGUMENT`.
4. **열거형 값**은 고정 숫자. 값을 바꾸거나 재사용하지 않고 새 값만 추가합니다(`COGNORYTA_ERROR_TYPE_MISMATCH = 12`는 예약 — 현재 반환하지 않음).
5. **호출 규약** `COGNORYTA_CALL`(Windows `__cdecl`). 내보내기 `COGNORYTA_API`.
6. **오류**: `cognoryta_result` + 호출 스레드별 `cognoryta_last_error()`. 실패하면 출력 인수는 바뀌지 않습니다.
7. **예외 금지**: 모든 진입점이 C++ 예외를 잡아 `COGNORYTA_ERROR_INTERNAL`로 바꿉니다(`std::bad_alloc` → `OUT_OF_MEMORY`).
8. **소유권**: 라이브러리가 돌려주는 `const char*`는 같은 스레드의 다음 `cognoryta_*` 호출 전까지 유효합니다. 버퍼 출력은 `(buffer, capacity, *written)` 형식입니다.
9. **콜백 수명**: `user_data` + `release` — 라이브러리가 콜백을 더 쓰지 않게 되면 `release`를 한 번 부릅니다.
10. **정의 핸들**(FSM · BT): Agent가 참조를 가지므로 핸들을 먼저 해제해도 됩니다. Scheduler는 World 참조를 가집니다.

## 버전 확인

```c
if (!cognoryta_check_abi(COGNORYTA_C_ABI_VERSION)) { /* 헤더와 라이브러리 불일치 */ }
```

0.x 동안 `check_abi`는 MAJOR와 MINOR가 모두 같아야 참입니다. 1.0부터는 MAJOR가 같고 라이브러리 MINOR ≥ 헤더 MINOR이면 참입니다.

## 시험

- `tests/capi/test_capi.c`: 순수 C(C11) 컴파일러로 헤더를 컴파일하고 전체 시나리오(World · FSM · BT · 콜백 · 비동기 · 이벤트 · 오류 경로)를 실행합니다.
- `tests/capi/test_capi.cpp`: 잘못된 핸들 · NULL · 작은 struct_size(옛 구조체) · 버퍼 부족 · 콜백 release 횟수.
- 패키지 소비자 `consumer_c`: 설치된 `cognoryta_c` 공유 라이브러리만으로 빌드 · 실행.

**미검증**: 다른 컴파일러로 빌드한 프로그램과의 실제 바이너리 혼용(예: MinGW 프로그램 + MSVC `cognoryta_c.dll`), 이전 C ABI 버전과의 호환(이전 버전 없음).
