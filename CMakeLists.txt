cmake_minimum_required(VERSION 3.20)

set(CMAKE_ASM_NASM_OBJECT_FORMAT elf64)
project(singularity VERSION 0.1.0 LANGUAGES C ASM_NASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(SG_BUILD_BENCHMARKS "Build the JIT throughput benchmark" OFF)
option(SG_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

if(SG_ENABLE_SANITIZERS)
    if(NOT CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        message(FATAL_ERROR "SG_ENABLE_SANITIZERS requires GCC or Clang.")
    endif()
    add_compile_options(
        "$<$<COMPILE_LANGUAGE:C>:-fsanitize=address,undefined>"
        "$<$<COMPILE_LANGUAGE:C>:-fno-omit-frame-pointer>"
    )
    add_link_options(-fsanitize=address,undefined)
endif()

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR
   NOT CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    message(FATAL_ERROR "SINGULARITY currently targets Linux x86-64.")
endif()

add_library(singularity STATIC
    src/jit.c
    src/x86_64/emit.asm
)
target_include_directories(singularity PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
set_target_properties(singularity PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

add_executable(singularity_example examples/arithmetic.c)
target_link_libraries(singularity_example PRIVATE singularity)

add_executable(singularity_dump_code examples/dump_code.c)
target_link_libraries(singularity_dump_code PRIVATE singularity)

add_executable(singularity_showcase examples/showcase.c)
target_link_libraries(singularity_showcase PRIVATE singularity)

if(SG_BUILD_BENCHMARKS)
    add_executable(singularity_benchmark benchmarks/throughput.c)
    target_link_libraries(singularity_benchmark PRIVATE singularity)
endif()

include(CTest)
if(BUILD_TESTING)
    find_package(Threads REQUIRED)
    add_executable(singularity_tests tests/test_jit.c tests/abi_probe.asm)
    target_link_libraries(singularity_tests PRIVATE singularity Threads::Threads)
    add_test(NAME singularity_tests COMMAND singularity_tests)
endif()

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    set(compile_targets singularity singularity_example singularity_dump_code singularity_showcase)
    if(SG_BUILD_BENCHMARKS)
        list(APPEND compile_targets singularity_benchmark)
    endif()
    foreach(target ${compile_targets})
        if(target STREQUAL "singularity")
            target_compile_options(${target} PRIVATE
                "$<$<COMPILE_LANGUAGE:C>:-Wall;-Wextra;-Wpedantic;-Werror>"
            )
        else()
            target_compile_options(${target} PRIVATE
                -Wall -Wextra -Wpedantic -Werror
            )
        endif()
    endforeach()
    if(BUILD_TESTING)
        target_compile_options(singularity_tests PRIVATE
            "$<$<COMPILE_LANGUAGE:C>:-Wall;-Wextra;-Wpedantic;-Werror>"
        )
    endif()
endif()
