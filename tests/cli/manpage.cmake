# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Eser KUBALI

execute_process(
    COMMAND ${program} --help
    RESULT_VARIABLE status
    OUTPUT_VARIABLE help_output
    ERROR_VARIABLE error_output)
if(NOT status STREQUAL "0")
    message(FATAL_ERROR "--help returned '${status}'. Standard error: '${error_output}'")
endif()

if(NOT EXISTS "${manpage}")
    message(FATAL_ERROR "Manual page '${manpage}' does not exist.")
endif()
file(READ "${manpage}" man_text)
string(REPLACE "\\-" "-" man_text "${man_text}")

string(REGEX REPLACE "\r?\n" "\n" help_output "${help_output}")
string(REPLACE ";" "\\;" help_output "${help_output}")
string(REPLACE "\n" ";" help_lines "${help_output}")
set(options "")
foreach(line IN LISTS help_lines)
    if(line MATCHES "^  -")
        # Keep only the option column before the two-space gap to the description.
        string(STRIP "${line}" opt_col)
        string(REGEX REPLACE "  +.*$" "" opt_col "${opt_col}")
        string(REGEX MATCHALL "--[a-z][a-z0-9-]*" line_opts "${opt_col}")
        list(APPEND options ${line_opts})
    endif()
endforeach()
list(REMOVE_DUPLICATES options)
list(LENGTH options option_count)
if(option_count EQUAL 0)
    message(FATAL_ERROR "No long options found in --help output.")
endif()

set(missing "")
foreach(opt IN LISTS options)
    if(NOT man_text MATCHES "(^|[^a-z0-9-])${opt}($|[^a-z0-9-])")
        list(APPEND missing "${opt}")
    endif()
endforeach()
if(missing)
    list(JOIN missing ", " missing_text)
    message(FATAL_ERROR "Manual page '${manpage}' is missing options from --help: ${missing_text}")
endif()
