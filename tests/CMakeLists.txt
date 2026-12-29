# Cognoryta 시험. doctest (tests/third_party/doctest, MIT, 설치하지 않음).
#
#   ctest --preset windows-msvc-debug                  # 전체
#   ctest --preset windows-msvc-debug -L unit          # 단위 · integration · stress · deterministic · static

add_library(CognorytaTestMain OBJECT main.cpp)
target_include_directories(CognorytaTestMain PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_compile_features(CognorytaTestMain PUBLIC cxx_std_23)
target_compile_definitions(CognorytaTestMain PUBLIC DOCTEST_CONFIG_USE_STD_HEADERS)

# cognoryta_add_test(<이름> LABEL <label> MODULES <모듈...> SOURCES <파일...>)
function(cognoryta_add_test name)
    cmake_parse_arguments(T "" "LABEL" "MODULES;SOURCES;LIBS" ${ARGN})
    foreach(m IN LISTS T_MODULES)
        if(NOT TARGET Cognoryta${m})
            message(STATUS "Cognoryta test ${name}: skipped (module ${m} disabled)")
            return()
        endif()
    endforeach()
    add_executable(cognoryta_test_${name} ${T_SOURCES} $<TARGET_OBJECTS:CognorytaTestMain>)
    target_include_directories(cognoryta_test_${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party
                                                              ${CMAKE_CURRENT_SOURCE_DIR})
    foreach(m IN LISTS T_MODULES)
        target_link_libraries(cognoryta_test_${name} PRIVATE Cognoryta::${m})
    endforeach()
    target_link_libraries(cognoryta_test_${name} PRIVATE cognoryta_warnings ${T_LIBS})
    target_compile_definitions(cognoryta_test_${name} PRIVATE DOCTEST_CONFIG_USE_STD_HEADERS)
    add_test(NAME ${name} COMMAND cognoryta_test_${name})
    if(NOT T_LABEL)
        set(T_LABEL unit)
    endif()
    set_tests_properties(${name} PROPERTIES LABELS "${T_LABEL}")
endfunction()

cognoryta_add_test(Core MODULES Core SOURCES unit/test_core.cpp unit/test_blackboard.cpp unit/test_event.cpp)
cognoryta_add_test(Action MODULES Action SOURCES unit/test_condition.cpp unit/test_action.cpp)
cognoryta_add_test(StateMachine MODULES StateMachine SOURCES unit/test_statemachine.cpp)
cognoryta_add_test(BehaviorTree MODULES BehaviorTree SOURCES unit/test_behaviortree.cpp)
cognoryta_add_test(Agent MODULES Agent SOURCES unit/test_agent.cpp)
cognoryta_add_test(AgentIntegration LABEL integration MODULES Agent StateMachine BehaviorTree
                   SOURCES integration/test_integration.cpp)
cognoryta_add_test(Deterministic LABEL deterministic MODULES Agent StateMachine BehaviorTree
                   SOURCES deterministic/test_determinism.cpp)
cognoryta_add_test(Stress LABEL stress MODULES Agent StateMachine BehaviorTree SOURCES stress/test_stress.cpp)
if(TARGET CognorytaCAPI)
    enable_language(C) # test_capi.c: 헤더가 순수 C 로 컴파일되는지
    cognoryta_add_test(CAPI LABEL integration MODULES CAPI SOURCES capi/test_capi.c capi/test_capi.cpp)
endif()
cognoryta_add_test(V020Features LABEL unit MODULES Agent StateMachine BehaviorTree Hybrid Serialization CAPI
                   SOURCES unit/test_v020.cpp)
cognoryta_add_test(V030Features LABEL unit MODULES Core SOURCES unit/test_v030.cpp)

# 공개 헤더 자기 완결성: 헤더 하나만 포함하는 TU 를 컴파일한다 (켜진 모듈의 헤더만)
set(_hdr_sources "")
foreach(m IN LISTS COGNORYTA_ENABLED_MODULES)
    foreach(d IN LISTS COGNORYTA_MODULE_${m}_DIRS)
        file(GLOB _hdrs RELATIVE ${PROJECT_SOURCE_DIR}/include ${PROJECT_SOURCE_DIR}/include/cognoryta/${d}/*.hpp)
        foreach(h IN LISTS _hdrs)
            string(MAKE_C_IDENTIFIER "${h}" _id)
            set(_f ${CMAKE_CURRENT_BINARY_DIR}/header_check/${_id}.cpp)
            file(CONFIGURE OUTPUT ${_f} CONTENT "#include <${h}>\n#include <${h}>\n#ifndef COGNORYTA_ABI_NAMESPACE\n#error ${h} does not include Version.hpp\n#endif\n" @ONLY)
            list(APPEND _hdr_sources ${_f})
        endforeach()
    endforeach()
endforeach()
add_library(cognoryta_header_check OBJECT ${_hdr_sources})
target_link_libraries(cognoryta_header_check PRIVATE CognorytaAll cognoryta_warnings)

add_test(NAME ModuleDependencies COMMAND ${CMAKE_COMMAND} -P "${PROJECT_SOURCE_DIR}/tools/check_module_deps.cmake")
set_tests_properties(ModuleDependencies PROPERTIES LABELS "static")

# libFuzzer 대상 (Clang · MSVC): 무작위 BT 빌더 명령열 · Blackboard 연산 — CI fuzz 작업이 돌린다
option(COGNORYTA_BUILD_FUZZERS "Build libFuzzer targets" OFF)
if(COGNORYTA_BUILD_FUZZERS AND TARGET CognorytaBehaviorTree)
    add_executable(cognoryta_fuzz_builder fuzz/fuzz_builder.cpp)
    target_link_libraries(cognoryta_fuzz_builder PRIVATE Cognoryta::BehaviorTree Cognoryta::StateMachine cognoryta_warnings)
    if(MSVC)
        target_compile_options(cognoryta_fuzz_builder PRIVATE /fsanitize=fuzzer)
    else()
        target_compile_options(cognoryta_fuzz_builder PRIVATE -fsanitize=fuzzer)
        target_link_options(cognoryta_fuzz_builder PRIVATE -fsanitize=fuzzer)
    endif()
endif()
