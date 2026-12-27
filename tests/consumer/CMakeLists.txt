# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Eser KUBALI

cmake_minimum_required(VERSION 3.21)
project(Consumer LANGUAGES CXX)

set(CMAKE_JOB_POOLS compile=4)
set(CMAKE_JOB_POOL_COMPILE compile)

add_subdirectory(../.. processAnalyzer)
export(TARGETS processAnalyzerLib processAnalyzerCliLib FILE targets.cmake)

add_executable(consumer main.cc)
target_link_libraries(consumer PRIVATE processAnalyzerLib)

# The headers need C++23, also in a project with an older default.
get_target_property(features processAnalyzerLib INTERFACE_COMPILE_FEATURES)
if(NOT "cxx_std_23" IN_LIST features)
    message(FATAL_ERROR "processAnalyzerLib does not ask its users for C++23.")
endif()
