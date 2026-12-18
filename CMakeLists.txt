cmake_minimum_required(VERSION 3.20)
project(cc89 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Compiler warnings
option(CC_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)
add_compile_options(-Wall -Wextra -Wpedantic)
if(CC_WARNINGS_AS_ERRORS)
    add_compile_options(-Werror)
endif()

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

# --------------------------------------------------------------------------- #
# Modular compiler libraries
#
# Each compiler subsystem builds as its own static library so incremental
# edits recompile only the touched translation unit, builds parallelize across
# cores, and unit tests can link just the layer they exercise.
# --------------------------------------------------------------------------- #

add_library(cc89_support STATIC
    src/utils/diagnostic.cpp
)
target_include_directories(cc89_support PUBLIC ${CMAKE_SOURCE_DIR}/src)

add_library(cc89_preprocessor STATIC
    src/preprocessor/Preprocessor.cpp
    src/preprocessor/MacroExpander.cpp
    src/preprocessor/ExprEval.cpp
)
target_link_libraries(cc89_preprocessor PUBLIC cc89_support)

add_library(cc89_lexer STATIC
    src/lexer/lexer.cpp
)
target_link_libraries(cc89_lexer PUBLIC cc89_support)

add_library(cc89_frontend STATIC
    src/parser/parser.cpp
    src/semanticanalyzer/SemanticAnalyzer.cpp
    src/semanticanalyzer/TypeChecker.cpp
    src/semanticanalyzer/ConstEval.cpp
    src/semanticanalyzer/InitChecker.cpp
)
target_link_libraries(cc89_frontend PUBLIC cc89_lexer)

add_library(cc89_tacky STATIC
    src/tacky/tacky.cpp
    src/tacky/Pass.cpp
)
target_link_libraries(cc89_tacky PUBLIC cc89_support)

add_library(cc89_codegen STATIC
    src/codegen/ABI.cpp
    src/codegen/AsmWriter.cpp
    src/codegen/codegen.cpp
    src/registerallocator/registerAllocator.cpp
)
target_link_libraries(cc89_codegen PUBLIC cc89_support)

add_library(cc89_driver STATIC
    src/driver/DriverOptions.cpp
)
target_include_directories(cc89_driver PUBLIC ${CMAKE_SOURCE_DIR}/src)

add_executable(cc89
    src/main.cpp
)
target_link_libraries(cc89 PRIVATE
    cc89_driver
    cc89_preprocessor
    cc89_frontend
    cc89_tacky
    cc89_codegen
)

# Tests
add_executable(test_lexer
    src/lexer/tests/test_lexer.cpp
)
target_include_directories(test_lexer PRIVATE ${CMAKE_SOURCE_DIR}/src/lexer)
target_link_libraries(test_lexer PRIVATE cc89_lexer)

# Driver CLI tests: only cc89_driver is needed, keeping option parsing
# decoupled from the rest of the compiler.
add_executable(test_driver
    src/driver/tests/test_driver.cpp
)
target_link_libraries(test_driver PRIVATE cc89_driver)

# TypeContext / ABI isolation tests (Issue #17).
add_executable(test_type_context
    src/types/tests/test_type_context.cpp
)
target_link_libraries(test_type_context PRIVATE cc89_codegen)

# Compiler pass unit tests (Issue #22).
add_executable(test_cfg
    src/cfg/tests/test_cfg.cpp
)
target_link_libraries(test_cfg PRIVATE cc89_support)

add_executable(test_sema
    src/semanticanalyzer/tests/test_sema.cpp
)
target_link_libraries(test_sema PRIVATE cc89_frontend)

add_executable(test_tacky_passes
    src/tacky/tests/test_tacky_passes.cpp
)
target_link_libraries(test_tacky_passes PRIVATE cc89_tacky)

add_executable(test_regalloc
    src/registerallocator/tests/test_regalloc.cpp
)
target_link_libraries(test_regalloc PRIVATE cc89_codegen)

add_executable(test_preprocessor
    src/preprocessor/tests/test_preprocessor.cpp
)
target_link_libraries(test_preprocessor PRIVATE cc89_preprocessor)

# Apply the sanitizer flags to every build target.
if(CC89_SANITIZER_FLAGS)
    foreach(tgt IN ITEMS
            cc89_support cc89_preprocessor cc89_lexer cc89_frontend cc89_tacky cc89_codegen cc89_driver
            cc89 test_lexer test_driver test_type_context
            test_cfg test_sema test_tacky_passes test_regalloc test_preprocessor)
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
    add_test(NAME test_driver COMMAND $<TARGET_FILE:test_driver>)
    add_test(NAME test_type_context COMMAND $<TARGET_FILE:test_type_context>)
    add_test(NAME test_cfg COMMAND $<TARGET_FILE:test_cfg>)
    add_test(NAME test_sema COMMAND $<TARGET_FILE:test_sema>)
    add_test(NAME test_tacky_passes COMMAND $<TARGET_FILE:test_tacky_passes>)
    add_test(NAME test_regalloc COMMAND $<TARGET_FILE:test_regalloc>)
    add_test(NAME test_preprocessor COMMAND $<TARGET_FILE:test_preprocessor>)

    # Driver CLI smoke tests (Issue #2, #5). All cross-platform: -E/-S never invoke
    # gcc, and the failure cases exit before any host tooling is touched.
    add_test(NAME cc89_cli_preprocess
        COMMAND cc89 -E -DFOO=42 -UBAR -o -
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/preprocessor/torture.c)
    set_tests_properties(cc89_cli_preprocess PROPERTIES
        PASS_REGULAR_EXPRESSION "int cli_foo = 42;"
        FAIL_REGULAR_EXPRESSION "error:|Sanitizer|runtime error:")
    add_test(NAME cc89_cli_emit_asm
        COMMAND cc89 -S -O2 -std=c23
                -o ${CMAKE_CURRENT_BINARY_DIR}/cli_simple1.s
                ${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/simple1.c)
    add_test(NAME cc89_cli_include_dir
        COMMAND cc89 -S -O0 -DCLI_TEST
                -I ${CMAKE_CURRENT_SOURCE_DIR}/src/driver/tests/fixtures/inc
                -o ${CMAKE_CURRENT_BINARY_DIR}/cli_include.s
                ${CMAKE_CURRENT_SOURCE_DIR}/src/driver/tests/fixtures/main.c)
    add_test(NAME cc89_cli_bad_flag
        COMMAND cc89 --not-a-flag ${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/simple1.c)
    set_tests_properties(cc89_cli_bad_flag PROPERTIES WILL_FAIL TRUE)
    add_test(NAME cc89_cli_unimpl_target
        COMMAND cc89 --target=aarch64-linux -S
                -o ${CMAKE_CURRENT_BINARY_DIR}/cli_aarch64.s
                ${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/simple1.c)
    set_tests_properties(cc89_cli_unimpl_target PROPERTIES WILL_FAIL TRUE)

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

    # Issue #3 regression suite: brace elision, unsized arrays, unsigned ops.
    # Cross-platform like the rest: --validate/--codegen stop before gcc's
    # assemble/link step, and the invalid fixtures must be rejected.
    # Issue #14 adds the static address-constant pointer initializers
    # (static_ptr_init.c) and their rejection case (invalid_static_local_addr.c).
    # Issue #15 adds the stack-slot overlap regression (struct_stack_slot.c).
    set(CC89_CORE_VALID
        unsigned_ops.c
        brace_elision.c
        unsized_arrays.c
        static_ptr_init.c
        struct_stack_slot.c)
    set(CC89_CORE_INVALID
        invalid_local_unsized.c
        invalid_sizeof_unsized.c
        invalid_inner_unsized.c
        invalid_param_inner_unsized.c
        invalid_brace_excess.c
        invalid_static_local_addr.c)

    foreach(src IN LISTS CC89_CORE_VALID)
        get_filename_component(stem ${src} NAME_WE)
        add_test(NAME c89_core_validate_${stem}
            COMMAND cc89 --validate ${CMAKE_CURRENT_SOURCE_DIR}/tests/c89_core/${src})
        add_test(NAME c89_core_tacky_${stem}
            COMMAND cc89 --tacky ${CMAKE_CURRENT_SOURCE_DIR}/tests/c89_core/${src})
        add_test(NAME c89_core_codegen_${stem}
            COMMAND cc89 --codegen ${CMAKE_CURRENT_SOURCE_DIR}/tests/c89_core/${src})
    endforeach()

    foreach(src IN LISTS CC89_CORE_INVALID)
        get_filename_component(stem ${src} NAME_WE)
        add_test(NAME c89_core_invalid_${stem}
            COMMAND cc89 --validate ${CMAKE_CURRENT_SOURCE_DIR}/tests/c89_core/${src})
        set_tests_properties(c89_core_invalid_${stem} PROPERTIES WILL_FAIL TRUE)
    endforeach()

    # Assembly-content check: unsigned shifts must lower to shrl/shrq and
    # unsigned division to divl, never to arithmetic shifts (sarl/sarq).
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME c89_core_unsigned_asm
            COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/c89_core/check_unsigned_asm.py
                    $<TARGET_FILE:cc89>)
        # Issue #14: static pointer initializers must emit .quad <label>[+/-offset]
        # images, never a silently zero-initialized pointer.
        add_test(NAME c89_core_static_ptr_asm
            COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/c89_core/check_static_ptr_asm.py
                    $<TARGET_FILE:cc89>)
        # Issue #15: brace-initialized automatic structs must get a full-size,
        # properly aligned stack slot that never overlaps a neighboring local.
        add_test(NAME c89_core_struct_stack_asm
            COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/c89_core/check_struct_stack_asm.py
                    $<TARGET_FILE:cc89>)
        # Issue #5: differential preprocessor check against host gcc/clang -E -P.
        add_test(NAME pp_diff_torture
            COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/preprocessor/diff_pp.py
                    $<TARGET_FILE:cc89>)
    endif()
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
