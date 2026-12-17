cmake_minimum_required(VERSION 3.20)
project(cc89 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Compiler warnings
add_compile_options(-Wall -Wextra -Wpedantic)

# Optional sanitizers (CI runs a dedicated ASan+UBSan build). They need the
# frame pointer for readable stack traces, so it is enabled alongside them.
option(CC_SANITIZE_ASAN "Build cc89/test_lexer with AddressSanitizer" OFF)
option(CC_SANITIZE_UBSAN "Build cc89/test_lexer with UndefinedBehaviorSanitizer" OFF)

if(CC_SANITIZE_ASAN OR CC_SANITIZE_UBSAN)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        message(WARNING
            "CC_SANITIZE_ASAN/CC_SANITIZE_UBSAN need a GNU or Clang-like compiler; "
            "the sanitizer flags are ignored.")
    else()
        set(CC89_SANITIZER_FLAGS -fno-omit-frame-pointer -g)
        if(CC_SANITIZE_ASAN)
            list(APPEND CC89_SANITIZER_FLAGS -fsanitize=address)
        endif()
        if(CC_SANITIZE_UBSAN)
            list(APPEND CC89_SANITIZER_FLAGS -fsanitize=undefined -fno-sanitize-recover=all)
        endif()
    endif()
endif()

# All compiler sources: every .cpp under src/, excluding test files (which
# carry their own main()). CONFIGURE_DEPENDS re-scans for added/removed files
# on each build, so this never needs hand-editing again.
file(GLOB_RECURSE CC89_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/*.cpp)
list(FILTER CC89_SOURCES EXCLUDE REGEX "/tests/")

add_executable(cc89 ${CC89_SOURCES})

target_include_directories(cc89 PRIVATE ${CMAKE_SOURCE_DIR}/src)

# Tests
add_executable(test_lexer
    src/lexer/tests/test_lexer.cpp
    src/lexer/lexer.cpp
    src/utils/diagnostic.cpp
)
target_include_directories(test_lexer PRIVATE ${CMAKE_SOURCE_DIR}/src/lexer)

# Apply the sanitizer flags to every build target.
if(CC89_SANITIZER_FLAGS)
    foreach(tgt IN ITEMS cc89 test_lexer)
        target_compile_options(${tgt} PRIVATE ${CC89_SANITIZER_FLAGS})
        target_link_options(${tgt} PRIVATE ${CC89_SANITIZER_FLAGS})
    endforeach()
endif()

# --------------------------------------------------------------------------- #
# CTest
#
# The suite must run identically on Linux x86-64 and macOS ARM64, so the cc89
# smoke tests only use --parse/--codegen: both stop before the gcc assemble/
# link step and never execute x86-64 host tooling.
# --------------------------------------------------------------------------- #
include(CTest)

if(BUILD_TESTING)
    add_test(NAME test_lexer COMMAND $<TARGET_FILE:test_lexer>)

    # Benchmarks that parse cleanly today, and (separately) the subset that also
    # survives the whole front-to-codegen path. Bump these as the compiler grows.
    set(CC89_PARSE_SOURCES
        basic.c
        basic2.c
        binarytree.c
        linkedlist.c
        mixed.c
        powmod.c
        primes.c
        simple1.c
        simple2.c
        thermopylae.c)
    set(CC89_CODEGEN_SOURCES
        basic.c
        basic2.c
        mixed.c
        primes.c
        simple1.c
        thermopylae.c)

    foreach(src IN LISTS CC89_PARSE_SOURCES)
        get_filename_component(stem ${src} NAME_WE)
        add_test(NAME cc89_parse_${stem}
            COMMAND cc89 --parse ${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/${src})
    endforeach()

    foreach(src IN LISTS CC89_CODEGEN_SOURCES)
        get_filename_component(stem ${src} NAME_WE)
        add_test(NAME cc89_codegen_${stem}
            COMMAND cc89 --codegen ${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/${src})
    endforeach()
endif()

# clang-format target. On Windows, hint the standalone LLVM install; on PATH-based
# systems (Linux/CI) the hint is harmlessly ignored.
find_program(CLANG_FORMAT clang-format HINTS "C:/Program Files/LLVM/bin")
if(CLANG_FORMAT)
    file(GLOB_RECURSE FORMAT_SOURCES CONFIGURE_DEPENDS
        ${CMAKE_SOURCE_DIR}/src/*.cpp
        ${CMAKE_SOURCE_DIR}/src/*.h
        ${CMAKE_SOURCE_DIR}/src/*.hpp)
    # Manual target: `cmake --build <dir> --target format` reformats in place.
    add_custom_target(format
        COMMAND ${CLANG_FORMAT} -i ${FORMAT_SOURCES}
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        COMMENT "Running clang-format"
    )
    # Only auto-format as part of the build on Windows (the original dev flow).
    # On Linux/CI a different clang-format version would rewrite tracked sources
    # on every build, so there `format` stays opt-in via the manual target above.
    if(WIN32)
        add_dependencies(cc89 format)
    endif()
endif()
