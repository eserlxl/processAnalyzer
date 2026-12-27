# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Eser KUBALI

cmake_minimum_required(VERSION 3.21)
project(Consumer LANGUAGES CXX)

set(CMAKE_JOB_POOLS compile=4)
set(CMAKE_JOB_POOL_COMPILE compile)

# Like a project that keeps a copy of ours: CMake refuses to install an export that names its own folders.
set(vendor "${CMAKE_CURRENT_BINARY_DIR}/vendor")
file(REMOVE_RECURSE "${vendor}")
file(COPY ../../CMakeLists.txt ../../include ../../src DESTINATION "${vendor}"
    PATTERN consumer EXCLUDE) # This folder can be below src.
add_subdirectory("${vendor}" processAnalyzer)
if(TARGET processAnalyzer)
    message(FATAL_ERROR "The parent project got the program too.")
endif()
export(TARGETS processAnalyzerLib processAnalyzerCliLib FILE targets.cmake)
install(TARGETS processAnalyzerLib processAnalyzerCliLib EXPORT consumer)
install(EXPORT consumer DESTINATION lib/cmake/consumer)

# The application has a header with the name of one of ours.
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/include/utils/types.h" "#error This is the header of the application\n")
add_executable(consumer main.cc)
target_include_directories(consumer PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/include")
target_link_libraries(consumer PRIVATE processAnalyzerLib)

# The headers need C++23, also in a project with an older default.
get_target_property(features processAnalyzerLib INTERFACE_COMPILE_FEATURES)
if(NOT "cxx_std_23" IN_LIST features)
    message(FATAL_ERROR "processAnalyzerLib does not ask its users for C++23.")
endif()
