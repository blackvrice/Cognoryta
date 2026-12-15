# 컴파일러 설정 — Axiontela · Kinetoryta 와 같은 기준 (C++23 · 경고 · 런타임 · 새니타이저).
if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 23)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_DEBUG_POSTFIX d)

# Axiontela 패키지와 같은 MSVC 런타임 (/MD) — 섞으면 링크가 깨진다
option(COGNORYTA_MSVC_STATIC_RUNTIME "Use the static MSVC runtime (/MT) — Axiontela must match" OFF)
if(COGNORYTA_MSVC_STATIC_RUNTIME)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()

# 모든 코드는 PIC — 정적 C++ 라이브러리를 공유 C ABI 라이브러리 (cognoryta_c) 에 넣는다.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(BUILD_SHARED_LIBS)
    # 공개 헤더에 export 매크로가 없다 (Axiontela 와 같은 방식). 전역 데이터를 공개 헤더에 두지 않는다.
    set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)
endif()
if(NOT CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
endif()

if(COGNORYTA_ENABLE_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _cog_ipo OUTPUT _cog_ipo_msg)
    if(_cog_ipo)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    else()
        message(WARNING "Cognoryta: LTO not supported: ${_cog_ipo_msg}")
    endif()
endif()

add_library(cognoryta_warnings INTERFACE)
if(MSVC)
    target_compile_options(cognoryta_warnings INTERFACE /W4 /Zc:preprocessor /utf-8
        $<$<COMPILE_LANGUAGE:CXX>:/permissive- /Zc:__cplusplus>)
    if(COGNORYTA_WARNINGS_AS_ERRORS)
        target_compile_options(cognoryta_warnings INTERFACE /WX)
    endif()
else()
    target_compile_options(cognoryta_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion
        -Wsign-conversion $<$<COMPILE_LANGUAGE:CXX>:-Wnon-virtual-dtor -Wold-style-cast -Woverloaded-virtual>
        # 공개 API 는 기본 멤버 초기화가 있는 집합체 + 지정 초기화 ({.id = …}) 로 쓰게 만들었다 — 빠진 필드는 기본값이 의도다.
        # -Wextra 의 이 경고 (Clang 은 -Wmissing-designated-field-initializers 포함) 는 그 쓰임마다 걸리므로 끈다.
        -Wno-missing-field-initializers)
    if(COGNORYTA_WARNINGS_AS_ERRORS)
        target_compile_options(cognoryta_warnings INTERFACE -Werror)
    endif()
endif()
if(MSVC)
    add_compile_options(/utf-8)
endif()

if(COGNORYTA_ENABLE_SANITIZERS AND COGNORYTA_ENABLE_TSAN)
    message(FATAL_ERROR "Cognoryta: ASan/UBSan and TSan cannot be combined")
endif()
if(COGNORYTA_ENABLE_SANITIZERS)
    if(MSVC)
        add_compile_options(/fsanitize=address)
        # 미리 빌드된 Axiontela 패키지 (ASan 아님) 와 링크하려면 컨테이너 주석을 꺼야 한다 (LNK2038 annotate_*).
        add_compile_definitions(_DISABLE_VECTOR_ANNOTATION _DISABLE_STRING_ANNOTATION)
    else()
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all)
        add_link_options(-fsanitize=address,undefined)
        # C 실행 파일 (C ABI 예제 · 시험) 이 C++ 로 만든 .so 를 링크할 때 UBSan 의 C++ 런타임 (vptr 검사) 도 링크한다 (Clang)
        if(CMAKE_CXX_COMPILER_ID MATCHES "Clang") # C 는 아직 enable_language 전일 수 있다 — 같은 도구 모음
            add_link_options($<$<LINK_LANGUAGE:C>:-fsanitize-link-c++-runtime>)
        endif()
    endif()
endif()
if(COGNORYTA_ENABLE_TSAN)
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
    add_link_options(-fsanitize=thread)
endif()
