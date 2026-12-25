cmake_minimum_required(VERSION 3.28)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" _cognoryta_version LIMIT_COUNT 1)
project(Cognoryta VERSION ${_cognoryta_version}
    DESCRIPTION "High-Performance Cross-Platform Decision, Reasoning and Behavior SDK" LANGUAGES CXX)

# Cognoryta — 독립 C++23 의사결정 · 행동 SDK. ARCHITECTURE.md
#
# 타깃 (모듈 그래프의 단일 진실원: cmake/CognorytaModules.cmake)
#   Cognoryta::Core          core · value · context · blackboard · event · debug · profiling
#   Cognoryta::Action        condition · action                               (Core)
#   Cognoryta::StateMachine  FSM 정의 · 인스턴스                                (Action)
#   Cognoryta::BehaviorTree  Behavior Tree 정의 · 인스턴스                      (Action)
#   Cognoryta::Agent         agent · scheduler                                (Action)
#   Cognoryta::CAPI          C ABI (cognoryta_*) — 공유 라이브러리 cognoryta_c  (전부)
#   Cognoryta::Cognoryta     켜진 모든 C++ 모듈
#
# Axiontela 는 필수 의존성 (Base · Utility · Random · Profiling · Task) — cmake/AxiontelaDependency.cmake.

set(COGNORYTA_IS_TOP_LEVEL ${PROJECT_IS_TOP_LEVEL})
option(COGNORYTA_BUILD_TESTS "Build Cognoryta tests" ${COGNORYTA_IS_TOP_LEVEL})
option(COGNORYTA_BUILD_EXAMPLES "Build Cognoryta examples" ${COGNORYTA_IS_TOP_LEVEL})
option(COGNORYTA_BUILD_BENCHMARKS "Build Cognoryta benchmarks" ${COGNORYTA_IS_TOP_LEVEL})
option(COGNORYTA_BUILD_SHARED "Build the C++ modules as shared libraries" OFF)
option(COGNORYTA_INSTALL "Generate install rules" ON)
option(COGNORYTA_WARNINGS_AS_ERRORS "Treat warnings as errors" OFF)
option(COGNORYTA_ENABLE_CAPI "Build the C ABI (cognoryta_c)" ON)
option(COGNORYTA_ENABLE_STATEMACHINE "Build the StateMachine module" ON)
option(COGNORYTA_ENABLE_BEHAVIORTREE "Build the BehaviorTree module" ON)
option(COGNORYTA_ENABLE_HYBRID "Build the optional FSM-BT Hybrid module" ON)
option(COGNORYTA_ENABLE_SERIALIZATION "Build the optional Definition Serialization module" ON)
option(COGNORYTA_ENABLE_MULTITHREADING "Parallel agent update through the Axiontela JobSystem" ON)
option(COGNORYTA_ENABLE_PROFILING "Record Axiontela profiling scopes in the scheduler" ON)
option(COGNORYTA_ENABLE_DEBUG_TRACE "Compile trace recording sites (runtime opt-in per world)" ON)
option(COGNORYTA_ENABLE_SANITIZERS "ASan (+UBSan on GCC/Clang)" OFF)
option(COGNORYTA_ENABLE_TSAN "ThreadSanitizer (GCC/Clang)" OFF)
option(COGNORYTA_ENABLE_LTO "Interprocedural optimization in Release" OFF)
set(COGNORYTA_AXIONTELA_MODE "PACKAGE" CACHE STRING "Axiontela dependency mode: PACKAGE | SYSTEM | SOURCE")
set(COGNORYTA_AXIONTELA_SOURCE_DIR "${PROJECT_SOURCE_DIR}/../Axiontela" CACHE PATH "Axiontela checkout (SOURCE mode)")

if(COGNORYTA_BUILD_SHARED)
    set(BUILD_SHARED_LIBS ON)
endif()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(cmake/CognorytaCompilerSettings.cmake)
include(cmake/AxiontelaDependency.cmake)
include(cmake/CognorytaModules.cmake)

find_package(Threads REQUIRED)
axiontela_dependency(
    MODE ${COGNORYTA_AXIONTELA_MODE}
    LOCKFILE "${PROJECT_SOURCE_DIR}/axiontela.lock.json"
    SOURCE_DIR "${COGNORYTA_AXIONTELA_SOURCE_DIR}"
    COMPONENTS Base Utility Random Profiling Task)

# --- 버전 헤더 ---------------------------------------------------------------
set(COGNORYTA_GENERATED_INCLUDE_DIR "${PROJECT_BINARY_DIR}/generated/include")
if(NOT DEFINED COGNORYTA_GIT_COMMIT)
    find_package(Git QUIET)
    set(COGNORYTA_GIT_COMMIT "unknown")
    if(GIT_FOUND AND EXISTS "${PROJECT_SOURCE_DIR}/.git")
        execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
            OUTPUT_VARIABLE COGNORYTA_GIT_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(NOT COGNORYTA_GIT_COMMIT)
            set(COGNORYTA_GIT_COMMIT "unknown")
        endif()
    endif()
endif()
configure_file(cmake/Version.hpp.in "${COGNORYTA_GENERATED_INCLUDE_DIR}/cognoryta/core/Version.hpp" @ONLY)

# --- 모듈 ------------------------------------------------------------------------
cognoryta_resolve_modules()
cognoryta_add_modules()

message(STATUS "Cognoryta ${PROJECT_VERSION}: modules = ${COGNORYTA_ENABLED_MODULES}")

if(COGNORYTA_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
if(COGNORYTA_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()
if(COGNORYTA_BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()
if(COGNORYTA_INSTALL)
    include(cmake/CognorytaInstall.cmake)
endif()
