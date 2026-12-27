# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2024 Eser KUBALI

cmake_minimum_required(VERSION 3.21)

# Automatically discover all test source files
file(GLOB_RECURSE TEST_SOURCES CONFIGURE_DEPENDS "*.cpp")

# Consolidate all tests into a single executable
add_executable(ProcessAnalyzerTests ${TEST_SOURCES})

# Link the single test executable
target_include_directories(ProcessAnalyzerTests PRIVATE
    ${PROJECT_SOURCE_DIR}/include
    ${PROJECT_SOURCE_DIR}/tests
)
target_link_libraries(ProcessAnalyzerTests PRIVATE
    processAnalyzerLib processAnalyzerCliLib GTest::gtest_main)
target_compile_options(ProcessAnalyzerTests PRIVATE ${WARNING_OPTIONS})
# Some tests run the program itself.
add_dependencies(ProcessAnalyzerTests processAnalyzer)

set_target_properties(ProcessAnalyzerTests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    COMPILE_WARNING_AS_ERROR ON)

include(GoogleTest)
gtest_discover_tests(ProcessAnalyzerTests PROPERTIES TIMEOUT 120)

function(add_program_test name arguments status output)
    add_test(NAME Program.${name}
        COMMAND "${CMAKE_COMMAND}" "-Dprogram=${CMAKE_CROSSCOMPILING_EMULATOR};$<TARGET_FILE:processAnalyzer>"
            "-Darguments=${arguments}" -Dexpected_status=${status} "-Dexpected_output=${output}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cli/exit.cmake")
    set_tests_properties(Program.${name} PROPERTIES TIMEOUT 120)
endfunction()
add_program_test(HelpSucceeds --help 0 "^Usage: processAnalyzer")
add_program_test(ListSucceeds "list;--field;pid" 0 "^[1-9][0-9]*\n")
add_program_test(UnknownCommandFails unknown-command 1 "^$")
add_program_test(FailedCommandFails "pid;2147483647" 1 "^$")

# Another project adds this one as a subdirectory and exports its libraries.
add_test(NAME Program.EmbedsInAnotherProject
    COMMAND "${CMAKE_COMMAND}" -S "${CMAKE_CURRENT_SOURCE_DIR}/consumer" -B "${CMAKE_CURRENT_BINARY_DIR}/consumer"
        -G "${CMAKE_GENERATOR}" "-DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
        "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}" "-DCMAKE_CXX_COMPILER_ARG1=${CMAKE_CXX_COMPILER_ARG1}"
        "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}")
set_tests_properties(Program.EmbedsInAnotherProject PROPERTIES TIMEOUT 120)
