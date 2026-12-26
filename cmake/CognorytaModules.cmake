# Cognoryta 모듈 그래프 — 단일 진실원.
#
# 표의 순서 = 위상 순서 (앞의 모듈만 의존할 수 있다). tools/check_module_deps.cmake 가 소스의 #include 를
# 이 표와 대조한다 (ctest -R ModuleDependencies). 순환 의존은 표의 형식상 만들 수 없다.
# 0.1.0 에 구현된 모듈만 있다 — 구현되지 않은 모듈 (Utility · RuleEngine · Planning …) 은 빈 타깃을 만들지 않는다.
#
#   모듈            디렉터리 (include/cognoryta/<dir> · src/<dir>)                         의존
set(COGNORYTA_MODULES Core Action StateMachine BehaviorTree Agent Hybrid Serialization CAPI)

set(COGNORYTA_MODULE_Core_DIRS core value context blackboard event debug profiling)
set(COGNORYTA_MODULE_Core_DEPS "")
set(COGNORYTA_MODULE_Action_DIRS condition action)
set(COGNORYTA_MODULE_Action_DEPS Core)
set(COGNORYTA_MODULE_StateMachine_DIRS statemachine)
set(COGNORYTA_MODULE_StateMachine_DEPS Action)
set(COGNORYTA_MODULE_BehaviorTree_DIRS behaviortree)
set(COGNORYTA_MODULE_BehaviorTree_DEPS Action)
set(COGNORYTA_MODULE_Agent_DIRS agent scheduler)
set(COGNORYTA_MODULE_Agent_DEPS Action)
set(COGNORYTA_MODULE_Hybrid_DIRS hybrid)
set(COGNORYTA_MODULE_Hybrid_DEPS StateMachine BehaviorTree)
set(COGNORYTA_MODULE_Serialization_DIRS serialization)
set(COGNORYTA_MODULE_Serialization_DEPS StateMachine BehaviorTree)
set(COGNORYTA_MODULE_CAPI_DIRS capi)
set(COGNORYTA_MODULE_CAPI_DEPS Agent StateMachine BehaviorTree Hybrid Serialization)

# 선택 모듈 → 빌드 옵션 (Core · Action · Agent 는 항상 켠다: 다른 모든 것의 기반)
set(COGNORYTA_MODULE_StateMachine_OPTION COGNORYTA_ENABLE_STATEMACHINE)
set(COGNORYTA_MODULE_BehaviorTree_OPTION COGNORYTA_ENABLE_BEHAVIORTREE)
set(COGNORYTA_MODULE_Hybrid_OPTION COGNORYTA_ENABLE_HYBRID)
set(COGNORYTA_MODULE_Serialization_OPTION COGNORYTA_ENABLE_SERIALIZATION)
set(COGNORYTA_MODULE_CAPI_OPTION COGNORYTA_ENABLE_CAPI)
set(COGNORYTA_ALWAYS_ON_MODULES Core Action Agent)

option(COGNORYTA_CAPI_SHARED "Build the C ABI as a shared library (cognoryta_c)" ON)

# 켜진 모듈의 의존을 함께 켠다 (끄라고 한 모듈이 필요하면 알리고 켠다)
function(cognoryta_resolve_modules)
    set(enabled "")
    foreach(m IN LISTS COGNORYTA_MODULES)
        if(m IN_LIST COGNORYTA_ALWAYS_ON_MODULES)
            list(APPEND enabled ${m})
        elseif(DEFINED COGNORYTA_MODULE_${m}_OPTION AND ${COGNORYTA_MODULE_${m}_OPTION})
            list(APPEND enabled ${m})
        endif()
    endforeach()
    set(changed TRUE)
    while(changed)
        set(changed FALSE)
        foreach(m IN LISTS enabled)
            foreach(d IN LISTS COGNORYTA_MODULE_${m}_DEPS)
                if(NOT d IN_LIST enabled)
                    message(STATUS "Cognoryta: module ${m} needs ${d} — enabling ${d}")
                    list(APPEND enabled ${d})
                    set(changed TRUE)
                endif()
            endforeach()
        endforeach()
    endwhile()
    set(ordered "")
    foreach(m IN LISTS COGNORYTA_MODULES)
        if(m IN_LIST enabled)
            list(APPEND ordered ${m})
        endif()
    endforeach()
    set(COGNORYTA_ENABLED_MODULES ${ordered} PARENT_SCOPE)
    set(COGNORYTA_ENABLED_MODULES ${ordered} CACHE INTERNAL "")
endfunction()

function(_cognoryta_module_sources module out)
    set(srcs "")
    foreach(dir IN LISTS COGNORYTA_MODULE_${module}_DIRS)
        file(GLOB s CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/src/${dir}/*.cpp")
        list(APPEND srcs ${s})
    endforeach()
    set(${out} ${srcs} PARENT_SCOPE)
endfunction()

function(cognoryta_add_modules)
    set(all_targets "")
    foreach(m IN LISTS COGNORYTA_ENABLED_MODULES)
        set(t Cognoryta${m})
        _cognoryta_module_sources(${m} srcs)
        if(m STREQUAL "CAPI")
            if(COGNORYTA_CAPI_SHARED)
                add_library(${t} SHARED ${srcs})
                set_target_properties(${t} PROPERTIES OUTPUT_NAME cognoryta_c
                    VERSION ${PROJECT_VERSION} SOVERSION ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
                    CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON WINDOWS_EXPORT_ALL_SYMBOLS OFF)
                target_compile_definitions(${t} PRIVATE COGNORYTA_C_BUILD_SHARED=1 PUBLIC COGNORYTA_C_SHARED=1)
                if(UNIX AND NOT APPLE)
                    # 안에 넣은 정적 모듈의 C++ 심볼도 숨긴다 — 같은 모듈을 정적으로 쓰는 프로그램과 정의가 겹치지 않게 (ASan ODR)
                    target_link_options(${t} PRIVATE "LINKER:--exclude-libs,ALL")
                endif()
            else()
                add_library(${t} STATIC ${srcs})
                set_target_properties(${t} PROPERTIES OUTPUT_NAME cognoryta_c_static)
            endif()
        else()
            add_library(${t} ${srcs})
            set_target_properties(${t} PROPERTIES OUTPUT_NAME ${t})
        endif()
        add_library(Cognoryta::${m} ALIAS ${t})
        set_target_properties(${t} PROPERTIES EXPORT_NAME ${m})
        if(MSVC)
            set_target_properties(${t} PROPERTIES
                COMPILE_PDB_NAME ${t}
                COMPILE_PDB_NAME_DEBUG ${t}d
                COMPILE_PDB_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/pdb/$<CONFIG>")
        endif()
        target_include_directories(${t} PUBLIC
            "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
            "$<BUILD_INTERFACE:${COGNORYTA_GENERATED_INCLUDE_DIR}>"
            "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
        target_include_directories(${t} PRIVATE "${PROJECT_SOURCE_DIR}/src")
        target_compile_features(${t} PUBLIC cxx_std_23)
        target_compile_options(${t} INTERFACE "$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>" "$<$<COMPILE_LANG_AND_ID:C,MSVC>:/utf-8>")
        target_link_libraries(${t} PRIVATE $<BUILD_INTERFACE:cognoryta_warnings>)
        # 빌드 옵션은 구현 파일에만 (공개 헤더 · ABI 에 영향 없음)
        target_compile_definitions(${t} PRIVATE
            COGNORYTA_DEBUG_TRACE_ENABLED=$<BOOL:${COGNORYTA_ENABLE_DEBUG_TRACE}>
            COGNORYTA_PROFILING_ENABLED=$<BOOL:${COGNORYTA_ENABLE_PROFILING}>
            COGNORYTA_MULTITHREADING_ENABLED=$<BOOL:${COGNORYTA_ENABLE_MULTITHREADING}>)
        # C ABI 는 C++ 모듈을 공개하지 않는다 (PRIVATE) — C 소비자에게 C++ · Axiontela 가 새지 않게
        set(_vis PUBLIC)
        if(m STREQUAL "CAPI")
            set(_vis PRIVATE)
        endif()
        foreach(d IN LISTS COGNORYTA_MODULE_${m}_DEPS)
            if(TARGET Cognoryta${d})
                target_link_libraries(${t} ${_vis} Cognoryta${d})
            endif()
        endforeach()
        if(NOT m STREQUAL "CAPI")
            list(APPEND all_targets ${t})
        endif()
    endforeach()

    # Core: Axiontela (공개 헤더가 Base 를 쓴다) · Utility (FNV-1a) · Random · Profiling
    target_link_libraries(CognorytaCore PUBLIC Axiontela::Base Axiontela::Utility Axiontela::Random
                                        PRIVATE Axiontela::Profiling Threads::Threads)
    # Agent: 병렬 갱신 (JobSystem)
    target_link_libraries(CognorytaAgent PRIVATE Axiontela::Task Axiontela::Profiling Threads::Threads)

    add_library(CognorytaAll INTERFACE)
    add_library(Cognoryta::Cognoryta ALIAS CognorytaAll)
    set_target_properties(CognorytaAll PROPERTIES EXPORT_NAME Cognoryta)
    target_link_libraries(CognorytaAll INTERFACE ${all_targets})

    set(COGNORYTA_ALL_TARGETS ${all_targets} PARENT_SCOPE)
    set(COGNORYTA_ALL_TARGETS ${all_targets} CACHE INTERNAL "")
endfunction()
