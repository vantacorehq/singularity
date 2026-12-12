cmake_minimum_required(VERSION 3.20)

set(CMAKE_ASM_NASM_OBJECT_FORMAT elf64)
project(singularity VERSION 0.1.0 LANGUAGES C ASM_NASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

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

include(CTest)
if(BUILD_TESTING)
    find_package(Threads REQUIRED)
    add_executable(singularity_tests tests/test_jit.c)
    target_link_libraries(singularity_tests PRIVATE singularity Threads::Threads)
    add_test(NAME singularity_tests COMMAND singularity_tests)
endif()

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    foreach(target singularity singularity_example)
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
            -Wall -Wextra -Wpedantic -Werror
        )
    endif()
endif()
