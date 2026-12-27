# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Eser KUBALI

execute_process(COMMAND ${program} ${arguments} RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(NOT "${status}" STREQUAL "${expected_status}")
    message(FATAL_ERROR "${arguments} returned '${status}', expected '${expected_status}'. Standard error: '${error}'")
endif()
if(NOT "${output}" MATCHES "${expected_output}")
    message(FATAL_ERROR "${arguments} printed '${output}', which does not match '${expected_output}'. Standard error: '${error}'")
endif()
if(expected_error AND NOT "${error}" STREQUAL "${expected_error}")
    message(FATAL_ERROR "${arguments} printed '${error}' on standard error, expected '${expected_error}'.")
endif()
