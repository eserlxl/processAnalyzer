# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Eser KUBALI

cmake_minimum_required(VERSION 3.21)

# Two runs at the same time would share the stage, and one could replace the list of a real installation.
file(LOCK "${build}/install-test.lock" GUARD PROCESS)

# DESTDIR also holds absolute install destinations. The others belong under the prefix.
set(stage "${CMAKE_CURRENT_BINARY_DIR}/install-test")
set(prefix "/test-prefix")
cmake_path(ABSOLUTE_PATH bindir BASE_DIRECTORY "${prefix}")
cmake_path(ABSOLUTE_PATH mandir BASE_DIRECTORY "${prefix}")
file(REMOVE_RECURSE "${stage}")
set(ENV{DESTDIR} "${stage}")

# An interrupted test may have left only the backup of a real install.
set(manifest "${build}/install_manifest.txt")
set(backup "${manifest}.before-test")
if(EXISTS "${manifest}")
    file(RENAME "${manifest}" "${backup}" NO_REPLACE RESULT saved)
    if(saved STREQUAL "NO_REPLACE")
        message(FATAL_ERROR "An earlier run of this test was interrupted. Of '${manifest}' and '${backup}', "
            "keep the one that lists your installation under the first name and delete the other.")
    elseif(NOT saved STREQUAL "0")
        message(FATAL_ERROR "Cannot back up '${manifest}' (${saved}).")
    endif()
elseif(NOT EXISTS "${backup}")
    unset(backup)
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" --install "${build}" --prefix "${prefix}" --config "${config}"
    RESULT_VARIABLE status)
if(backup)
    file(RENAME "${backup}" "${manifest}" RESULT restored)
    if(NOT restored STREQUAL "0")
        message(FATAL_ERROR "Cannot restore '${manifest}' from '${backup}' (${restored}).")
    endif()
else()
    file(REMOVE "${manifest}")
endif()

file(GLOB_RECURSE files "${stage}/*")
find_program(program processAnalyzer PATHS "${stage}${bindir}" NO_DEFAULT_PATH) # finds only what can be executed
file(REMOVE_RECURSE "${stage}")
set(exe "${stage}${bindir}/processAnalyzer")
set(manpage "${stage}${mandir}/man1/processAnalyzer.1")
cmake_path(NORMAL_PATH exe)
cmake_path(NORMAL_PATH manpage)
set(expected "${exe};${manpage}")
list(SORT expected)
list(SORT files)
if(NOT status STREQUAL "0" OR NOT files STREQUAL expected OR NOT program)
    message(FATAL_ERROR "Install returned '${status}' with files '${files}' and program '${program}', expected '${expected}'.")
endif()
