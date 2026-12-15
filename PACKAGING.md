# 바이너리 패키지

## 만들기

```powershell
.\build.cmd --preset windows-msvc
.\build.cmd -DBUILD_DIR=build/windows-msvc -DPLATFORM=windows-x64-msvc -DOUT_DIR=dist -P tools/package.cmake
```

`tools/package.cmake`는 Debug와 Release를 빌드해 한 접두에 설치하고, Axiontela 패키지를 `deps/Axiontela`에 넣고,
SBOM과 파일별 체크섬을 만든 뒤 압축합니다(Windows는 zip, 그 외는 tar.gz). 결과:

```
dist/Cognoryta-0.1.0-windows-x64-msvc.zip
dist/Cognoryta-0.1.0-windows-x64-msvc.zip.sha256
```

플랫폼 이름은 Axiontela와 같은 `<os>-<arch>-<compiler>` 규칙입니다(windows-x64-msvc · linux-x64-gnu · macos-arm64-appleclang).

## 내용

```
include/cognoryta/...                  공개 C++ 헤더(켜진 모듈만) + capi/cognoryta.h + core/Version.hpp(생성)
lib/CognorytaCore.lib ...              정적 라이브러리(Release), ...d.lib(Debug) + Debug PDB
lib/cognoryta_c.lib, bin/cognoryta_c.dll   C ABI 공유 라이브러리와 import library
lib/cmake/Cognoryta/                   CognorytaConfig · ConfigVersion(SameMinorVersion) · Targets(-debug/-release)
                                       AxiontelaDependency.cmake · axiontela.lock.json · consumer/
deps/Axiontela/                        Axiontela 0.1.0 패키지(함께 넣은 경우)
share/doc/Cognoryta/                   LICENSE · VERSION · manifest.json · README · CHANGELOG · ROADMAP · API · ABI_POLICY · ARCHITECTURE · THIRD_PARTY_NOTICES
sbom.spdx.json                         SPDX 2.3 SBOM
checksums.sha256                       파일별 SHA-256
```

`manifest.json`: SDK 버전 · git commit · 시스템(OS · CPU) · 컴파일러 · C++ ABI 태그 · C ABI 버전 · 켜진 모듈 · 빌드 옵션 · 공유/정적 · 의존성. Debug/Release 구분은 파일 이름(접미사 `d`)과 `CognorytaTargets-debug/-release.cmake`입니다.
구현 소스(`src/`)는 들어가지 않습니다.

## 쓰기

```cmake
find_package(Cognoryta 0.1 CONFIG REQUIRED COMPONENTS StateMachine BehaviorTree)
target_link_libraries(App PRIVATE Cognoryta::Cognoryta)   # 또는 Cognoryta::StateMachine 등 모듈 하나
target_link_libraries(CApp PRIVATE Cognoryta::CAPI)       # C 프로그램
```

`CMAKE_PREFIX_PATH`에 압축을 푼 디렉터리를 줍니다. Axiontela는 `deps/Axiontela`에서 자동으로 찾습니다.
없는 모듈을 `COMPONENTS`로 요구하면 `find_package`가 실패합니다.

## 소비자 시험

```powershell
.\build.cmd -DBUILD_DIR=build/windows-msvc -DCONFIG=Release -P tools/test_consumer.cmake
```

설치 → `packaging/consumer_test`(별도 CMake 프로젝트, Cognoryta 소스를 보지 않음) configure · build · ctest.
`consumer_cpp`(전체 타깃) · `consumer_fsm_only`(`Cognoryta::StateMachine` 하나만) · `consumer_c`(C ABI).

| 플랫폼 | 패키지 생성 | 소비자 시험 |
|---|---|---|
| windows-x64-msvc | 확인 (zip 약 19 MB, Debug PDB 포함), `.sha256` · `checksums.sha256` 검사 통과 | 설치 경로: Debug · Release 통과. 압축을 푼 zip만으로(`deps/Axiontela` 사용): Release 통과 |
| linux-x64-gnu | **BLOCKED** — Axiontela 0.1.0 Linux 패키지의 정적 lib 가 -fPIC 가 아니라 `cognoryta_c` (.so) 를 링크할 수 없다. CI 는 Axiontela SOURCE 로 빌드 · 시험만 (통과) | — |
| macos-arm64-appleclang | CI 에서 확인 (tar.gz 약 50 MB) — v0.1.0 릴리스에는 없다 (태그 뒤 이식성 수정 포함 판) | CI `tools/test_consumer.cmake` Release 통과 |
| ARM64 · macOS x64 | Axiontela 패키지가 없어 SOURCE 모드 빌드 · 시험만 (패키지 없음) | — |

## 릴리스

`v*` 태그를 밀면 `.github/workflows/ci.yml`의 `release` 작업이 빌드 작업들의 패키지를 GitHub Release에 올립니다(미실행).
