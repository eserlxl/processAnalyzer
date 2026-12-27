# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Eser KUBALI

execute_process(COMMAND ${program} ${arguments} RESULT_VARIABLE status OUTPUT_VARIABLE output)
if(NOT "${status}" STREQUAL "${expected_status}")
    message(FATAL_ERROR "${arguments} returned '${status}', expected '${expected_status}'.")
endif()
if(NOT "${output}" MATCHES "${expected_output}")
    message(FATAL_ERROR "${arguments} printed '${output}', which does not match '${expected_output}'.")
endif()
