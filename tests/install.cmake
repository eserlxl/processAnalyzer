# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Eser KUBALI

cmake_minimum_required(VERSION 3.21)

# DESTDIR also holds absolute install destinations.
set(stage "${CMAKE_CURRENT_BINARY_DIR}/install-test")
file(REMOVE_RECURSE "${stage}")
set(ENV{DESTDIR} "${stage}")

# A real install has left the list of its files in the build folder, perhaps as root.
set(manifest "${build}/install_manifest.txt")
file(RENAME "${manifest}" "${manifest}.before-test" RESULT ignored)
execute_process(COMMAND "${CMAKE_COMMAND}" --install "${build}" --prefix / --config "${config}"
    RESULT_VARIABLE status)
file(REMOVE "${manifest}")
file(RENAME "${manifest}.before-test" "${manifest}" RESULT ignored)

file(GLOB_RECURSE files "${stage}/*")
file(REMOVE_RECURSE "${stage}")
set(expected "${stage}/${bindir}/processAnalyzer")
cmake_path(NORMAL_PATH expected)
if(NOT status STREQUAL "0" OR NOT files STREQUAL expected)
    message(FATAL_ERROR "Install returned '${status}' with files '${files}', expected '${expected}'.")
endif()
