# 설치 규칙 · CMake 패키지 (find_package(Cognoryta CONFIG)). PACKAGING.md
#
#   <prefix>/include/cognoryta/...                 공개 헤더 (+ 생성된 core/Version.hpp)
#   <prefix>/lib/Cognoryta<Module>[d].lib|.a       C++ 모듈
#   <prefix>/bin|lib/cognoryta_c[d].dll|.so|.dylib C ABI
#   <prefix>/lib/cmake/Cognoryta/                  CognorytaConfig · ConfigVersion · Targets
#   <prefix>/share/doc/Cognoryta/                  LICENSE · 문서 · manifest.json
#
# Debug · Release 를 같은 접두에 차례로 설치하면 한 패키지에 두 구성이 들어간다 (Debug 는 접미사 d).

set(COGNORYTA_INSTALL_CMAKEDIR "${CMAKE_INSTALL_LIBDIR}/cmake/Cognoryta" CACHE STRING "Install dir for CMake package files")

set(_cog_targets ${COGNORYTA_ALL_TARGETS} CognorytaAll)
if(TARGET CognorytaCAPI)
    list(APPEND _cog_targets CognorytaCAPI)
endif()

install(TARGETS ${_cog_targets}
    EXPORT CognorytaTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT Development
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT Runtime
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT Runtime
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

# 켜진 모듈의 헤더만 설치한다 (꺼진 모듈 헤더가 링크되지 않는 선언을 노출하지 않게)
foreach(m IN LISTS COGNORYTA_ENABLED_MODULES)
    foreach(d IN LISTS COGNORYTA_MODULE_${m}_DIRS)
        if(EXISTS "${PROJECT_SOURCE_DIR}/include/cognoryta/${d}")
            install(DIRECTORY "${PROJECT_SOURCE_DIR}/include/cognoryta/${d}" DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/cognoryta
                COMPONENT Development FILES_MATCHING PATTERN "*.hpp" PATTERN "*.h")
        endif()
    endforeach()
endforeach()
install(FILES "${COGNORYTA_GENERATED_INCLUDE_DIR}/cognoryta/core/Version.hpp"
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/cognoryta/core COMPONENT Development)

if(MSVC)
    install(DIRECTORY "${PROJECT_BINARY_DIR}/pdb/Debug/" DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT Development
        CONFIGURATIONS Debug OPTIONAL FILES_MATCHING PATTERN "*.pdb")
    foreach(t IN LISTS _cog_targets)
        get_target_property(_type ${t} TYPE)
        if(_type STREQUAL "SHARED_LIBRARY")
            install(FILES "$<TARGET_PDB_FILE:${t}>" DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT Development
                CONFIGURATIONS Debug RelWithDebInfo OPTIONAL)
        endif()
    endforeach()
endif()

install(EXPORT CognorytaTargets NAMESPACE Cognoryta:: DESTINATION ${COGNORYTA_INSTALL_CMAKEDIR} COMPONENT Development)

file(READ "${PROJECT_SOURCE_DIR}/axiontela.lock.json" _lock)
string(JSON COGNORYTA_AXIONTELA_VERSION GET "${_lock}" sdks Axiontela version)
get_target_property(_cog_core_type CognorytaCore TYPE)
if(_cog_core_type STREQUAL "SHARED_LIBRARY")
    set(COGNORYTA_BUILD_SHARED_CXX ON)
else()
    set(COGNORYTA_BUILD_SHARED_CXX OFF)
endif()
set(COGNORYTA_PACKAGE_MODULES "${COGNORYTA_ENABLED_MODULES}")

configure_package_config_file("${PROJECT_SOURCE_DIR}/cmake/CognorytaConfig.cmake.in"
    "${PROJECT_BINARY_DIR}/CognorytaConfig.cmake"
    INSTALL_DESTINATION ${COGNORYTA_INSTALL_CMAKEDIR})
# 0.x: 마이너가 같아야 호환. 1.0 이후 SameMajorVersion
write_basic_package_version_file("${PROJECT_BINARY_DIR}/CognorytaConfigVersion.cmake"
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMinorVersion)
install(FILES "${PROJECT_BINARY_DIR}/CognorytaConfig.cmake" "${PROJECT_BINARY_DIR}/CognorytaConfigVersion.cmake"
    "${PROJECT_SOURCE_DIR}/cmake/AxiontelaDependency.cmake" "${PROJECT_SOURCE_DIR}/axiontela.lock.json"
    DESTINATION ${COGNORYTA_INSTALL_CMAKEDIR} COMPONENT Development)
install(FILES "${PROJECT_SOURCE_DIR}/packaging/consumer/CognorytaDependency.cmake"
    "${PROJECT_SOURCE_DIR}/cmake/AxiontelaDependency.cmake"
    DESTINATION ${COGNORYTA_INSTALL_CMAKEDIR}/consumer COMPONENT Development)

# Package Manifest · Dependency Manifest
string(TIMESTAMP _cog_date "%Y-%m-%d" UTC)
set(COGNORYTA_MANIFEST "{
  \"name\": \"Cognoryta\",
  \"version\": \"${PROJECT_VERSION}\",
  \"description\": \"${PROJECT_DESCRIPTION}\",
  \"abi\": { \"cxxNamespace\": \"abi_v${PROJECT_VERSION_MAJOR}_${PROJECT_VERSION_MINOR}\", \"cAbi\": \"0.1\" },
  \"modules\": \"${COGNORYTA_ENABLED_MODULES}\",
  \"options\": { \"multithreading\": \"${COGNORYTA_ENABLE_MULTITHREADING}\", \"profiling\": \"${COGNORYTA_ENABLE_PROFILING}\", \"debugTrace\": \"${COGNORYTA_ENABLE_DEBUG_TRACE}\" },
  \"compiler\": \"${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}\",
  \"system\": \"${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}\",
  \"sharedCxx\": \"${COGNORYTA_BUILD_SHARED_CXX}\",
  \"msvcStaticRuntime\": \"${COGNORYTA_MSVC_STATIC_RUNTIME}\",
  \"gitCommit\": \"${COGNORYTA_GIT_COMMIT}\",
  \"generated\": \"${_cog_date}\",
  \"dependencies\": [
    { \"name\": \"Axiontela\", \"version\": \"${COGNORYTA_AXIONTELA_VERSION}\", \"license\": \"MIT\", \"components\": [\"Base\", \"Utility\", \"Random\", \"Profiling\", \"Task\"], \"linkage\": \"static\" },
    { \"name\": \"Threads\", \"version\": \"system\", \"license\": \"system\" }
  ],
  \"testOnly\": [ { \"name\": \"doctest\", \"license\": \"MIT\", \"note\": \"vendored in tests/third_party, not installed\" } ]
}
")
file(GENERATE OUTPUT "${PROJECT_BINARY_DIR}/manifest.json" CONTENT "${COGNORYTA_MANIFEST}")
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_BINARY_DIR}/manifest.json" "${PROJECT_SOURCE_DIR}/VERSION"
    DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/Cognoryta COMPONENT Development)
foreach(f README.md CHANGELOG.md ROADMAP.md API.md ABI_POLICY.md ARCHITECTURE.md THIRD_PARTY_NOTICES.md)
    if(EXISTS "${PROJECT_SOURCE_DIR}/${f}")
        install(FILES "${PROJECT_SOURCE_DIR}/${f}" DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/Cognoryta COMPONENT Development)
    endif()
endforeach()
