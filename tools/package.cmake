# 바이너리 패키지 (GitHub Releases) — Debug + Release 를 한 접두에 설치하고 Axiontela 를 deps/ 에 함께 넣어 압축 · 체크섬.
#   cmake -DBUILD_DIR=build/windows-msvc -DPLATFORM=windows-x64-msvc [-DOUT_DIR=dist] [-DCONFIGS="Debug;Release"]
#         [-DBUNDLE_AXIONTELA=ON] -P tools/package.cmake
# 결과: <OUT_DIR>/Cognoryta-<ver>-<platform>.(zip|tar.gz) + .sha256, 패키지 안 checksums.sha256 (파일별).
# 플랫폼 이름 규칙은 Axiontela 와 같다: <os>-<arch>-<compiler> (windows-x64-msvc · linux-x64-gnu · macos-arm64-appleclang).
cmake_minimum_required(VERSION 3.28)
if(NOT BUILD_DIR OR NOT PLATFORM)
    message(FATAL_ERROR "BUILD_DIR and PLATFORM are required")
endif()
get_filename_component(_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
get_filename_component(BUILD_DIR "${BUILD_DIR}" ABSOLUTE BASE_DIR "${_root}")
if(NOT OUT_DIR)
    set(OUT_DIR "${_root}/out/packages")
endif()
get_filename_component(OUT_DIR "${OUT_DIR}" ABSOLUTE BASE_DIR "${_root}")
if(NOT CONFIGS)
    set(CONFIGS Debug Release)
endif()
if(NOT DEFINED BUNDLE_AXIONTELA)
    set(BUNDLE_AXIONTELA ON)
endif()
file(STRINGS "${_root}/VERSION" _ver LIMIT_COUNT 1)
set(_name "Cognoryta-${_ver}-${PLATFORM}")
set(_stage "${OUT_DIR}/${_name}")
file(REMOVE_RECURSE "${_stage}")
file(MAKE_DIRECTORY "${OUT_DIR}")

foreach(c IN LISTS CONFIGS)
    execute_process(COMMAND ${CMAKE_COMMAND} --build "${BUILD_DIR}" --config ${c} RESULT_VARIABLE r)
    if(r)
        message(FATAL_ERROR "build ${c} failed")
    endif()
    execute_process(COMMAND ${CMAKE_COMMAND} --install "${BUILD_DIR}" --config ${c} --prefix "${_stage}" RESULT_VARIABLE r)
    if(r)
        message(FATAL_ERROR "install ${c} failed — configure with -DCOGNORYTA_INSTALL=ON")
    endif()
endforeach()

if(BUNDLE_AXIONTELA)
    file(STRINGS "${BUILD_DIR}/CMakeCache.txt" _ax REGEX "^Axiontela_DIR:")
    string(REGEX REPLACE "^Axiontela_DIR:[A-Z]+=" "" _ax "${_ax}")
    get_filename_component(_axroot "${_ax}/../../.." ABSOLUTE)
    if(NOT EXISTS "${_axroot}/lib/cmake/Axiontela/AxiontelaConfig.cmake")
        message(FATAL_ERROR "Axiontela package not found at ${_axroot} (SOURCE mode builds cannot bundle — use -DBUNDLE_AXIONTELA=OFF)")
    endif()
    file(COPY "${_axroot}/" DESTINATION "${_stage}/deps/Axiontela")
endif()

# SBOM (SPDX 2.3 JSON): 패키지에 들어 있는 구성 요소 — Cognoryta 와 (함께 넣었으면) Axiontela.
# doctest 는 시험에만 쓰고 패키지에 들어가지 않으므로 넣지 않는다.
file(READ "${_root}/axiontela.lock.json" _lock)
string(JSON _axver GET "${_lock}" sdks Axiontela version)
string(TIMESTAMP _now "%Y-%m-%dT%H:%M:%SZ" UTC)
string(UUID _uuid NAMESPACE 6ba7b811-9dad-11d1-80b4-00c04fd430c8 NAME "${_name}" TYPE SHA1)
set(_axpkg "")
set(_axrel "")
if(BUNDLE_AXIONTELA)
    set(_axpkg ",
    { \"SPDXID\": \"SPDXRef-Package-Axiontela\", \"name\": \"Axiontela\", \"versionInfo\": \"${_axver}\",
      \"downloadLocation\": \"NOASSERTION\", \"licenseConcluded\": \"MIT\", \"licenseDeclared\": \"MIT\",
      \"copyrightText\": \"Copyright (c) 2026 Axiontela contributors\", \"filesAnalyzed\": false }")
    set(_axrel ",
    { \"spdxElementId\": \"SPDXRef-Package-Cognoryta\", \"relationshipType\": \"DEPENDS_ON\", \"relatedSpdxElement\": \"SPDXRef-Package-Axiontela\" }")
endif()
file(WRITE "${_stage}/sbom.spdx.json" "{
  \"spdxVersion\": \"SPDX-2.3\",
  \"dataLicense\": \"CC0-1.0\",
  \"SPDXID\": \"SPDXRef-DOCUMENT\",
  \"name\": \"${_name}\",
  \"documentNamespace\": \"https://github.com/blackvrice/Cognoryta/spdx/${_name}-${_uuid}\",
  \"creationInfo\": { \"created\": \"${_now}\", \"creators\": [\"Tool: Cognoryta tools/package.cmake\"] },
  \"packages\": [
    { \"SPDXID\": \"SPDXRef-Package-Cognoryta\", \"name\": \"Cognoryta\", \"versionInfo\": \"${_ver}\",
      \"downloadLocation\": \"https://github.com/blackvrice/Cognoryta\", \"licenseConcluded\": \"MIT\", \"licenseDeclared\": \"MIT\",
      \"copyrightText\": \"Copyright (c) 2026 Cognoryta contributors\", \"filesAnalyzed\": false }${_axpkg}
  ],
  \"relationships\": [
    { \"spdxElementId\": \"SPDXRef-DOCUMENT\", \"relationshipType\": \"DESCRIBES\", \"relatedSpdxElement\": \"SPDXRef-Package-Cognoryta\" }${_axrel}
  ]
}
")

# 파일별 체크섬
file(GLOB_RECURSE _files RELATIVE "${_stage}" "${_stage}/*")
list(SORT _files)
set(_sums "")
foreach(f IN LISTS _files)
    if(NOT f STREQUAL "checksums.sha256")
        file(SHA256 "${_stage}/${f}" h)
        string(APPEND _sums "${h}  ${f}\n")
    endif()
endforeach()
# LF 고정: Linux · macOS 의 sha256sum -c / shasum -c 로 바로 검사할 수 있게
file(CONFIGURE OUTPUT "${_stage}/checksums.sha256" CONTENT "${_sums}" @ONLY NEWLINE_STYLE LF)

if(PLATFORM MATCHES "^windows")
    set(_archive "${OUT_DIR}/${_name}.zip")
    set(_fmt zip)
else()
    set(_archive "${OUT_DIR}/${_name}.tar.gz")
    set(_fmt gnutar)
endif()
file(REMOVE "${_archive}")
execute_process(COMMAND ${CMAKE_COMMAND} -E tar cf "${_archive}" --format=${_fmt} "${_name}" WORKING_DIRECTORY "${OUT_DIR}"
    RESULT_VARIABLE r)
if(r)
    message(FATAL_ERROR "archive failed")
endif()
file(SHA256 "${_archive}" h)
get_filename_component(_an "${_archive}" NAME)
file(CONFIGURE OUTPUT "${_archive}.sha256" CONTENT "${h}  ${_an}\n" @ONLY NEWLINE_STYLE LF)
file(SIZE "${_archive}" _size)
message(STATUS "package: ${_archive} (${_size} bytes)\nsha256: ${h}")
