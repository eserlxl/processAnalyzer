# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2024 Eser KUBALI

cmake_minimum_required(VERSION 3.21)

# Automatically discover all test source files
file(GLOB_RECURSE TEST_SOURCES CONFIGURE_DEPENDS "*.cpp")

# Consolidate all tests into a single executable
add_executable(ProcessAnalyzerTests ${TEST_SOURCES})

# Link the single test executable
target_include_directories(ProcessAnalyzerTests PRIVATE ${PROJECT_SOURCE_DIR}/tests)
target_link_libraries(ProcessAnalyzerTests PRIVATE
    processAnalyzerLib processAnalyzerCliLib GTest::gtest_main)
target_compile_options(ProcessAnalyzerTests PRIVATE ${WARNING_OPTIONS})
# Some tests run the program itself.
add_dependencies(ProcessAnalyzerTests processAnalyzer)

set_target_properties(ProcessAnalyzerTests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    UNITY_BUILD OFF # Several test files use the same names.
    COMPILE_WARNING_AS_ERROR ON)
# This test replaces a function that the library calls with the same setting.
set_source_files_properties(analyzer/system_disk_usage.cpp PROPERTIES COMPILE_DEFINITIONS _FILE_OFFSET_BITS=64)
# This one reads the examples of the guides.
set_source_files_properties(cli/args.cpp PROPERTIES COMPILE_DEFINITIONS "PROJECT_DIR=\"${PROJECT_SOURCE_DIR}\"")

include(GoogleTest)
# On a slow or busy machine the test program can need more than the default of 5 seconds to list its tests, which would stop the build.
gtest_discover_tests(ProcessAnalyzerTests DISCOVERY_TIMEOUT 120 PROPERTIES TIMEOUT 120)

function(add_program_test name arguments status output)
    add_test(NAME Program.${name}
        COMMAND "${CMAKE_COMMAND}" "-Dprogram=${CMAKE_CROSSCOMPILING_EMULATOR};$<TARGET_FILE:processAnalyzer>"
            "-Darguments=${arguments}" -Dexpected_status=${status} "-Dexpected_output=${output}"
            "-Dexpected_error=${ARGN}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cli/exit.cmake")
    set_tests_properties(Program.${name} PROPERTIES TIMEOUT 120)
endfunction()
add_program_test(HelpSucceeds --help 0 "^Usage: processAnalyzer")
string(REPLACE "." "[.]" escaped_version "${PROJECT_VERSION}")
add_program_test(VersionSucceeds --version 0 "^processAnalyzer ${escaped_version}\n$")
add_program_test(ShortVersionSucceeds -V 0 "^processAnalyzer ${escaped_version}\n$")
add_program_test(CommandWithVersionSucceeds "signal;--version" 0 "^processAnalyzer ${escaped_version}\n$")
add_program_test(DefaultListsProcesses "" 0
    "^PID +USER +NAME +STATE +RSS[(]KB[)] +VM[(]KB[)] +THREADS +CMDLINE *\n[- ]+\n[1-9][0-9]* ")
add_program_test(ListSucceeds "list;--field;pid" 0 "^[1-9][0-9]*\n")
add_program_test(NoMatchExitsOne "list;--pid;2147483647;--field;pid" 1 "^$")
add_program_test(UnknownCommandFails unknown-command 2 "^$" "Error: Unknown command 'unknown-command'. Use list, show, pid, name, user, system, top, signal, renice, affinity, summary, or help.\n")
add_program_test(FailedCommandFails "pid;2147483647" 1 "^$" "Error: no process with PID 2147483647.\n")
add_test(NAME Program.OutputFailureExitsThree
    COMMAND "${CMAKE_COMMAND}" "-Dprogram=${CMAKE_CROSSCOMPILING_EMULATOR};$<TARGET_FILE:processAnalyzer>"
        "-Darguments=--help" -Dexpected_status=3 "-Dexpected_output=^$"
        "-Dexpected_error=Error: cannot write the output: No space left on device\n"
        "-Doutput_file=/dev/full" -P "${CMAKE_CURRENT_SOURCE_DIR}/cli/exit.cmake")
set_tests_properties(Program.OutputFailureExitsThree PROPERTIES TIMEOUT 120)

set(THIS_COMPILER
    "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}" "-DCMAKE_CXX_COMPILER_ARG1=${CMAKE_CXX_COMPILER_ARG1}"
    "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}" "-DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS}")

# Another project exports both libraries but uses only the core.
# It compiles with -O2, like RelWithDebInfo and many packages: GCC has warnings there that -O3 does not show.
# Flags of the user come last, because the last level of optimization counts.
add_test(NAME Program.EmbedsInAnotherProject
    COMMAND "${CMAKE_CTEST_COMMAND}" --build-and-test
        "${CMAKE_CURRENT_SOURCE_DIR}/consumer" "${CMAKE_CURRENT_BINARY_DIR}/consumer"
        --build-generator "${CMAKE_GENERATOR}" --build-makeprogram "${CMAKE_MAKE_PROGRAM}"
        --build-target consumer --build-noclean --build-options ${THIS_COMPILER} -DCMAKE_BUILD_TYPE=
            "-DCMAKE_CXX_FLAGS=-O2 -Werror=mismatched-new-delete ${CMAKE_CXX_FLAGS}"
        --test-command ${CMAKE_CROSSCOMPILING_EMULATOR} ./consumer)
# It compiles the core library again, which takes minutes on a small machine: with Ninja in up to four jobs, with Make in one.
set_tests_properties(Program.EmbedsInAnotherProject PROPERTIES TIMEOUT 600)
if(CMAKE_GENERATOR MATCHES "Ninja")
    set_tests_properties(Program.EmbedsInAnotherProject PROPERTIES PROCESSORS 4)
endif()

function(add_build_type_test name given expected)
    set(build "${CMAKE_CURRENT_BINARY_DIR}/${name}")
    set(arguments -S "${PROJECT_SOURCE_DIR}" -B "${build}" -G "${CMAKE_GENERATOR}"
        "-DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}" ${THIS_COMPILER}
        "-DCMAKE_BUILD_TYPE=${given}" -DBUILD_TESTING=OFF -DCMAKE_CXX_CLANG_TIDY=)
    add_test(NAME Program.${name}
        COMMAND "${CMAKE_COMMAND}" "-Dprogram=${CMAKE_COMMAND}" "-Darguments=${arguments}" -Dexpected_status=0
            "-Dbuild=${build}" "-Dexpected_build_type=${expected}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cli/exit.cmake")
    set_tests_properties(Program.${name} PROPERTIES TIMEOUT 120)
endfunction()
if(NOT CMAKE_CONFIGURATION_TYPES)
    add_build_type_test(IsOptimizedByDefault "" Release)
    add_build_type_test(KeepsBuildType Debug Debug)
endif()

add_test(NAME Program.InstallsOnlyProgramAndManPage
    COMMAND "${CMAKE_COMMAND}" "-Dbuild=${CMAKE_BINARY_DIR}" "-Dbindir=${CMAKE_INSTALL_BINDIR}"
        "-Dmandir=${CMAKE_INSTALL_MANDIR}" "-Dconfig=$<CONFIG>" -P "${CMAKE_CURRENT_SOURCE_DIR}/install.cmake")
set_tests_properties(Program.InstallsOnlyProgramAndManPage PROPERTIES TIMEOUT 120)

add_test(NAME Program.ManPageListsOptions
    COMMAND "${CMAKE_COMMAND}" "-Dprogram=${CMAKE_CROSSCOMPILING_EMULATOR};$<TARGET_FILE:processAnalyzer>"
        "-Dmanpage=${PROJECT_SOURCE_DIR}/docs/processAnalyzer.1"
        "-Dguide=${PROJECT_SOURCE_DIR}/docs/usage.md"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cli/manpage.cmake")
set_tests_properties(Program.ManPageListsOptions PROPERTIES TIMEOUT 120)
