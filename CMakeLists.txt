# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Eser KUBALI

cmake_minimum_required(VERSION 3.21)
project(processAnalyzer VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED True)

add_library(processAnalyzerWarnings INTERFACE)
if(MSVC)
    target_compile_options(processAnalyzerWarnings INTERFACE /W4)
else()
    target_compile_options(processAnalyzerWarnings INTERFACE -Wall -Wextra -Wpedantic)
endif()

if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
    if(MSVC)
        target_compile_options(processAnalyzerWarnings INTERFACE /WX)
    else()
        target_compile_options(processAnalyzerWarnings INTERFACE -Werror)
    endif()

    if(NOT DEFINED CMAKE_CXX_CLANG_TIDY)
        find_program(CLANG_TIDY_EXE clang-tidy)
        if(CLANG_TIDY_EXE)
            execute_process(COMMAND "${CLANG_TIDY_EXE}" --version OUTPUT_VARIABLE CLANG_TIDY_VERSION)
        endif()
        # Clang 18 finds no std::expected in libstdc++.
        if(CLANG_TIDY_VERSION MATCHES "version ([0-9]+)" AND CMAKE_MATCH_1 GREATER 18)
            set(CMAKE_CXX_CLANG_TIDY "${CLANG_TIDY_EXE};-p;${CMAKE_BINARY_DIR}")
        else()
            message(WARNING "clang-tidy 19 or newer not found. Static analysis will be skipped.")
        endif()
    endif()
endif()

# Create a library for the core logic to be shared with tests
add_library(processAnalyzerLib STATIC
    src/analyzer/internal/helpers.cpp
    src/analyzer/internal/filter_helpers.cpp
    src/analyzer/base.cpp
    src/analyzer/control.cpp
    src/analyzer/details.cpp
    src/analyzer/network.cpp
    src/analyzer/performance.cpp
    src/analyzer/query.cpp
    src/analyzer/system.cpp
    src/utils/file.cpp
    src/utils/filesystem_attributes.cpp
    src/utils/filesystem_operations.cpp
    src/utils/path.cpp
    src/utils/string.cpp
    src/utils/system.cpp
    src/utils/time.cpp
)
# Add include directory correctly to the library target
target_include_directories(processAnalyzerLib PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_compile_features(processAnalyzerLib PUBLIC cxx_std_23)
# Without it, statvfs() fails for disks over 16 TiB in a 32-bit program.
target_compile_definitions(processAnalyzerLib PRIVATE _FILE_OFFSET_BITS=64)
target_link_libraries(processAnalyzerLib PRIVATE processAnalyzerWarnings)

# Create a library for CLI logic
add_library(processAnalyzerCliLib STATIC
    src/cli/args.cpp
    src/cli/commands.cpp
    src/cli/output.cpp
    src/cli/summary.cpp
)
target_include_directories(processAnalyzerCliLib PUBLIC ${PROJECT_SOURCE_DIR}/include)
# Before glibc 2.34, threads are in a library of their own.
find_package(Threads REQUIRED)
target_link_libraries(processAnalyzerCliLib PUBLIC processAnalyzerLib
    PRIVATE processAnalyzerWarnings ${CMAKE_THREAD_LIBS_INIT})

if(NOT PROJECT_IS_TOP_LEVEL)
    return()
endif()

# Code Coverage
option(ENABLE_COVERAGE "Enable code coverage reporting" OFF)
if(ENABLE_COVERAGE)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        message(STATUS "Code coverage enabled.")
        target_compile_options(processAnalyzerLib PRIVATE --coverage)
        target_link_options(processAnalyzerLib PUBLIC --coverage)
        target_compile_options(processAnalyzerCliLib PRIVATE --coverage)
        target_link_options(processAnalyzerCliLib PUBLIC --coverage)

        find_program(GCOVR_COMMAND gcovr)
        if(GCOVR_COMMAND)
            string(REGEX MATCH "^[0-9]+" COMPILER_MAJOR "${CMAKE_CXX_COMPILER_VERSION}")
            get_filename_component(COMPILER_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
            if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
                find_program(LLVM_COV_COMMAND NAMES llvm-cov-${COMPILER_MAJOR} llvm-cov HINTS "${COMPILER_DIR}" NO_CACHE)
                if(LLVM_COV_COMMAND)
                    execute_process(COMMAND "${LLVM_COV_COMMAND}" --version OUTPUT_VARIABLE LLVM_COV_VERSION)
                endif()
                if(LLVM_COV_VERSION MATCHES "version ${COMPILER_MAJOR}[.]")
                    set(GCOVR_READER --gcov-executable "${LLVM_COV_COMMAND} gcov")
                else()
                    message(WARNING "llvm-cov ${COMPILER_MAJOR} not found. gcovr may not read Clang coverage data.")
                endif()
            else()
                find_program(GCOV_COMMAND NAMES gcov-${COMPILER_MAJOR} gcov HINTS "${COMPILER_DIR}" NO_CACHE)
                if(GCOV_COMMAND)
                    set(GCOVR_READER --gcov-executable "${GCOV_COMMAND}")
                endif()
            endif()
            add_custom_target(coverage
                COMMAND ${GCOVR_COMMAND} ${GCOVR_READER} --root "${CMAKE_SOURCE_DIR}" -e ".*tests/.*"
                        --html --html-details -o coverage.html
                WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
                COMMENT "Generating code coverage report..."
                VERBATIM
            )
        else()
            message(WARNING "gcovr not found. Cannot generate coverage report.")
        endif()
    else()
        message(WARNING "Code coverage is not supported for this compiler.")
    endif()
endif()

add_executable(processAnalyzer src/main.cpp)
target_include_directories(processAnalyzer PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(processAnalyzer PRIVATE processAnalyzerCliLib processAnalyzerLib processAnalyzerWarnings)

include(GNUInstallDirs)
install(TARGETS processAnalyzer RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

include(CTest)
if(BUILD_TESTING)
    find_package(GTest 1.14 CONFIG QUIET)
    if(NOT TARGET GTest::gtest_main)
        include(FetchContent)

        # Reuse an already fetched googletest source tree when available.
        # This keeps clean out-of-tree builds usable in offline environments.
        if((NOT DEFINED FETCHCONTENT_SOURCE_DIR_GOOGLETEST OR FETCHCONTENT_SOURCE_DIR_GOOGLETEST STREQUAL "") AND
           EXISTS "${PROJECT_SOURCE_DIR}/build/_deps/googletest-src/CMakeLists.txt")
            set(FETCHCONTENT_SOURCE_DIR_GOOGLETEST
                "${PROJECT_SOURCE_DIR}/build/_deps/googletest-src"
                CACHE PATH "Path to pre-fetched googletest sources" FORCE)
        endif()

        FetchContent_Declare(
            googletest
            GIT_REPOSITORY https://github.com/google/googletest.git
            GIT_TAG        v1.14.0
        )

        # Temporarily disable clang-tidy and CMake deprecation warnings for third-party deps
        set(CMAKE_CXX_CLANG_TIDY_BACKUP "${CMAKE_CXX_CLANG_TIDY}")
        set(CMAKE_CXX_CLANG_TIDY "")
        set(CMAKE_WARN_DEPRECATED_BACKUP ${CMAKE_WARN_DEPRECATED})
        set(CMAKE_WARN_DEPRECATED OFF)

        # Prevent googletest from building gmock or adding its own install rules
        set(BUILD_GMOCK OFF)
        set(INSTALL_GTEST OFF)

        # The following will download and add googletest to the project
        FetchContent_MakeAvailable(googletest)

        # Restore configuration
        set(CMAKE_CXX_CLANG_TIDY "${CMAKE_CXX_CLANG_TIDY_BACKUP}")
        set(CMAKE_WARN_DEPRECATED ${CMAKE_WARN_DEPRECATED_BACKUP})
    endif()

    # Add tests subdirectory
    add_subdirectory(tests)
endif()
