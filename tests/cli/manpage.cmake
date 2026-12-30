# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Eser KUBALI

cmake_minimum_required(VERSION 3.21)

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
# `top` has an entry for each value of --output.
set(option "--[a-z][a-z0-9-]*( (nd)?json)?")
file(READ "${manpage}" man_text)
string(REPLACE "\\-" "-" man_text "${man_text}")
string(REPLACE "\\fB" "" man_text "${man_text}")
# .IP puts the heading on the same line and .TP puts it on the next one.
string(REGEX MATCHALL "\n[.]SS [^\n]*|\n([.]IP \"|[.]TP\n)-[^\n]*" headings "${man_text}")
foreach(heading IN LISTS headings)
    if(heading MATCHES "\n[.]SS (.+)")
        set(section "${CMAKE_MATCH_1}")
    else()
        string(REGEX MATCHALL "${option}" line_opts "${heading}")
        list(TRANSFORM line_opts PREPEND "${section} ")
        list(APPEND man_options ${line_opts})
    endif()
endforeach()

string(REGEX REPLACE "\r?\n" "\n" help_output "${help_output}")
string(REPLACE ";" "\\;" help_output "${help_output}")
string(REPLACE "\n" ";" help_lines "${help_output}")
set(options "")
foreach(line IN LISTS help_lines)
    if(line MATCHES "^([^ ].*):$")
        string(REGEX REPLACE " [(].*" "" section "${CMAKE_MATCH_1}")
        string(REGEX REPLACE " for (.+) and (.+)$" " (\\1, \\2)" section "${section}")
    elseif(line MATCHES "^  -")
        # Keep only the option column before the two-space gap to the description.
        string(STRIP "${line}" opt_col)
        string(REGEX REPLACE "  +.*$" "" opt_col "${opt_col}")
        string(REGEX MATCHALL "${option}" line_opts "${opt_col}")
        list(TRANSFORM line_opts PREPEND "${section} ")
        list(APPEND options ${line_opts})
    endif()
endforeach()
list(LENGTH options option_count)
if(option_count EQUAL 0)
    message(FATAL_ERROR "No long options found in --help output.")
endif()

set(missing "")
foreach(opt IN LISTS options)
    list(FIND man_options "${opt}" index)
    if(index EQUAL -1)
        list(APPEND missing "${opt}")
    else()
        list(REMOVE_AT man_options ${index})
    endif()
endforeach()
if(missing)
    list(JOIN missing ", " missing_text)
    message(FATAL_ERROR "Manual page '${manpage}' is missing options from --help: ${missing_text}")
endif()
