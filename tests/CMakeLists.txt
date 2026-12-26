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
    processAnalyzerLib processAnalyzerCliLib processAnalyzerWarnings GTest::gtest_main)

set_target_properties(ProcessAnalyzerTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")

include(GoogleTest)
gtest_discover_tests(ProcessAnalyzerTests PROPERTIES TIMEOUT 120)

add_test(NAME Program.HelpSucceeds
    COMMAND "${CMAKE_COMMAND}" "-Dprogram=$<TARGET_FILE:processAnalyzer>"
        -Darguments=--help -Dexpected_status=0 "-Dexpected_output=^Usage: processAnalyzer"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cli/exit.cmake")
add_test(NAME Program.UnknownCommandFails
    COMMAND "${CMAKE_COMMAND}" "-Dprogram=$<TARGET_FILE:processAnalyzer>"
        -Darguments=unknown-command -Dexpected_status=1
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cli/exit.cmake")
add_test(NAME Program.FailedCommandFails
    COMMAND "${CMAKE_COMMAND}" "-Dprogram=$<TARGET_FILE:processAnalyzer>"
        "-Darguments=pid;2147483647" -Dexpected_status=1
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cli/exit.cmake")
set_tests_properties(Program.HelpSucceeds Program.UnknownCommandFails Program.FailedCommandFails
    PROPERTIES TIMEOUT 120)
