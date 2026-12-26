# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Eser KUBALI

execute_process(COMMAND "${program}" ${arguments} RESULT_VARIABLE status OUTPUT_VARIABLE output)
if(NOT "${status}" STREQUAL "${expected_status}")
    message(FATAL_ERROR "${arguments} returned '${status}', expected '${expected_status}'.")
endif()
if(DEFINED expected_output AND NOT "${output}" MATCHES "${expected_output}")
    message(FATAL_ERROR "${arguments} did not print usage to stdout.")
endif()
