# 의존성

## 필수

| 의존성 | 버전 | 쓰는 곳 | 방식 |
|---|---|---|---|
| Axiontela | 0.1.0 (`axiontela.lock.json`) | `Axiontela::Base`(정수 타입 · `Result`/`Error` · `Handle` · `Fnv1a64` · `random::CounterRng`/`mixSeed` · Profiling), `Axiontela::Task`(`JobSystem` · `parallelFor`) | 바이너리 패키지 (PACKAGE 모드, 기본) |
| 스레드 | — | 비동기 Action 작업 스레드, 공유 Blackboard 잠금 | `Threads::Threads` |

시험 전용: doctest(저장소에 포함, 설치하지 않음).

## Axiontela 가져오기 (`cmake/AxiontelaDependency.cmake`, 형제 SDK와 같은 파일)

| `COGNORYTA_AXIONTELA_MODE` | 동작 |
|---|---|
| `PACKAGE`(기본) | 잠금 파일의 GitHub Release URL에서 플랫폼 패키지를 받아 **SHA-256 확인 후** 캐시(`%LOCALAPPDATA%/axiontela/cache`, `~/.cache/axiontela`)에 풀고 `find_package` |
| `SYSTEM` | 이미 설치된 `Axiontela` (`CMAKE_PREFIX_PATH`) |
| `SOURCE` | `COGNORYTA_AXIONTELA_SOURCE_DIR`의 소스 checkout을 `add_subdirectory` — 패키지가 없는 조합(ARM64 · macOS x64 · 새니타이저)용 |

잠금 파일에 있는 패키지: windows-x64-msvc · linux-x64-gnu · macos-arm64-appleclang.

**알려진 문제 — Axiontela 0.1.0 Linux 패키지.** 정적 lib 가 -fPIC 없이 빌드되어 (Axiontela 는 공유 빌드일 때만 PIC) Cognoryta 의 `cognoryta_c`
(.so) · 공유 빌드에 링크할 수 없다 (`R_X86_64_TPOFF32 … can not be used when making a shared object`). CI 의 Linux 작업은 Axiontela 를
`SOURCE` 로 빌드한다 (Cognoryta 가 `CMAKE_POSITION_INDEPENDENT_CODE ON`). Cognoryta Linux 패키지는 Axiontela 가 PIC 패키지를 낼 때까지 없다.

## Axiontela에서 쓰지 않은 것과 이유

| Axiontela 기능 | 결정 |
|---|---|
| `EventQueue` | 재사용하지 않음. 이벤트 형식이 템플릿 인자로 고정되고 우선순위 · 지연 전달 · 대상 Agent · 취소 · 재귀 상한이 없음 → `cognoryta::EventBus` |
| 직렬화 | 0.1.0에 Cognoryta 직렬화 형식이 없음. Serivexa 연동과 함께 후속 버전에서 결정 |

## 선택 (0.1.0에서 연동 코드 없음)

Serivexa · Nexoryta · Cytoryta · Dynamoryta · Navoryta · Thesoryta · Semantoryta · Kinetoryta · Sonoryta · Afferoryta · GraphicsSDK · Genesyra · Nova:
핵심 라이브러리는 이 SDK들을 포함하지 않으며 없이도 모든 기능이 동작합니다. 연동 방식은 [INTEGRATION.md](INTEGRATION.md)를 보세요.

`ModuleDependencies` 시험이 공개 헤더 · 소스에 이 SDK들의 헤더가 들어오지 않는지 검사합니다. SDK 간 순환 의존성은 없습니다(Cognoryta → Axiontela 한 방향).

## 향후 AI 관련 SDK

Machine Learning · Tensor · Neural Network · Inference · Optimization · NLP · LLM SDK는 아직 없으며 의존성으로 추가하지 않았습니다.
외부 모델의 결과는 Blackboard 값이나 사용자 Condition · Action으로 받습니다.
