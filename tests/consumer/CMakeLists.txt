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
# The application has a header with the name and the include guard of one of ours, and an old way to name its folder.
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/include/utils/types.h"
    "#ifndef UTILS_TYPES_H\n#define UTILS_TYPES_H\nstruct OwnType {};\n#endif\n")
include_directories("${CMAKE_CURRENT_BINARY_DIR}/include")
add_subdirectory("${vendor}" processAnalyzer)
get_cmake_property(components COMPONENTS)
if(NOT components STREQUAL "")
    message(FATAL_ERROR "The embedded project added install components '${components}'.")
endif()
if(TARGET processAnalyzer)
    message(FATAL_ERROR "The parent project got the program too.")
endif()
export(TARGETS processAnalyzerLib processAnalyzerCliLib FILE targets.cmake)
install(TARGETS processAnalyzerLib processAnalyzerCliLib EXPORT consumer)
install(EXPORT consumer DESTINATION lib/cmake/consumer)

add_executable(consumer main.cc)
target_link_libraries(consumer PRIVATE processAnalyzerLib)
target_compile_options(consumer PRIVATE -Werror=missing-field-initializers)

# The headers need C++23, also in a project with an older default.
get_target_property(features processAnalyzerLib INTERFACE_COMPILE_FEATURES)
if(NOT "cxx_std_23" IN_LIST features)
    message(FATAL_ERROR "processAnalyzerLib does not ask its users for C++23.")
endif()

# A parent project decides itself which warnings stop its build and how to optimize.
get_target_property(strict processAnalyzerLib COMPILE_WARNING_AS_ERROR)
if(strict)
    message(FATAL_ERROR "The parent project got our warnings as errors.")
endif()
if(CMAKE_BUILD_TYPE)
    message(FATAL_ERROR "The parent project got our build type.")
endif()
