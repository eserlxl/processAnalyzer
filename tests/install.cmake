# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Eser KUBALI

cmake_minimum_required(VERSION 3.21)

# DESTDIR also holds absolute install destinations.
set(stage "${CMAKE_CURRENT_BINARY_DIR}/install-test")
file(REMOVE_RECURSE "${stage}")
set(ENV{DESTDIR} "${stage}")

# A real install has left the list of its files in the build folder, perhaps as root.
set(manifest "${build}/install_manifest.txt")
file(RENAME "${manifest}" "${manifest}.before-test" NO_REPLACE RESULT ignored) # keeps the one of an interrupted test
execute_process(COMMAND "${CMAKE_COMMAND}" --install "${build}" --prefix / --config "${config}"
    RESULT_VARIABLE status)
file(REMOVE "${manifest}")
file(RENAME "${manifest}.before-test" "${manifest}" RESULT ignored)

file(GLOB_RECURSE files "${stage}/*")
find_program(program processAnalyzer PATHS "${stage}/${bindir}" NO_DEFAULT_PATH) # finds only what can be executed
file(REMOVE_RECURSE "${stage}")
set(exe "${stage}/${bindir}/processAnalyzer")
set(manpage "${stage}/${mandir}/man1/processAnalyzer.1")
cmake_path(NORMAL_PATH exe)
cmake_path(NORMAL_PATH manpage)
set(expected "${exe};${manpage}")
list(SORT expected)
list(SORT files)
if(NOT status STREQUAL "0" OR NOT files STREQUAL expected OR NOT program)
    message(FATAL_ERROR "Install returned '${status}' with files '${files}' and program '${program}', expected '${expected}'.")
endif()
