# Binary Package Consumer — Cognoryta 소스 없이 설치된 바이너리 패키지만으로 빌드하는 독립 프로젝트.
#
#   cmake -S packaging/consumer_test -B build/consumer -DCMAKE_PREFIX_PATH=<cognoryta-설치-경로>
#   cmake --build build/consumer && ctest --test-dir build/consumer
#
# tools/test_consumer.cmake 가 설치 → 이 프로젝트 configure · build · 실행을 자동으로 한다.
cmake_minimum_required(VERSION 3.28)
project(CognorytaConsumer LANGUAGES C CXX)

find_package(Cognoryta 0.2 CONFIG REQUIRED COMPONENTS Core Agent StateMachine BehaviorTree Hybrid Serialization)
message(STATUS "Cognoryta ${Cognoryta_VERSION}: modules ${Cognoryta_MODULES}")

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(consumer_cpp main.cpp)
target_link_libraries(consumer_cpp PRIVATE Cognoryta::Cognoryta)

# 모듈 하나만 골라 링크 (필요한 것만)
add_executable(consumer_fsm_only fsm_only.cpp)
target_link_libraries(consumer_fsm_only PRIVATE Cognoryta::StateMachine)

enable_testing()
add_test(NAME consumer_cpp COMMAND consumer_cpp)
add_test(NAME consumer_fsm_only COMMAND consumer_fsm_only)

if(TARGET Cognoryta::CAPI)
    add_executable(consumer_c main.c)
    target_link_libraries(consumer_c PRIVATE Cognoryta::CAPI)
    # 공유 C ABI 라이브러리를 실행 파일 옆에 (Windows 는 같은 폴더에서 DLL 을 찾는다)
    get_target_property(_cog_capi_type Cognoryta::CAPI TYPE)
    if(WIN32 AND _cog_capi_type STREQUAL "SHARED_LIBRARY")
        add_custom_command(TARGET consumer_c POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:Cognoryta::CAPI> $<TARGET_FILE_DIR:consumer_c>)
    endif()
    add_test(NAME consumer_c COMMAND consumer_c)
endif()
if(Cognoryta_SHARED_CXX AND WIN32)
    foreach(t consumer_cpp consumer_fsm_only)
        add_custom_command(TARGET ${t} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:${t}> $<TARGET_FILE_DIR:${t}>
            COMMAND_EXPAND_LISTS)
    endforeach()
endif()
