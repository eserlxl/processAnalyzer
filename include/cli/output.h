// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef CLI_OUTPUT_H
#define CLI_OUTPUT_H

#include <cstddef>
#include <iosfwd>
#include <optional>
#include <span>
#include <vector>
#include <string>
#include <string_view>
#include "analyzer/process_model.h"
#include "analyzer/system_model.h"

namespace process_analyzer {

// Escape a string for embedding in a JSON string literal (RFC 8259 §7).
// Preserve valid UTF-8 and replace each invalid byte with U+FFFD.
std::string jsonEscape(std::string_view value);

// Text of a process for a terminal: control characters and invalid UTF-8 bytes
// become \n, \t, \r or \xNN. A backslash and all other text stay as they are.
std::string escapeForTerminal(std::string_view value);

// Terminal columns in one line of escaped text, using wcwidth for each character.
std::size_t displayWidth(std::string_view text);
// The name escaped for a terminal and padded with blanks to that many columns.
std::string paddedName(std::string_view name, std::size_t width);

// Format kernel clock ticks as seconds with two decimal places, or empty if the tick rate is unavailable.
std::optional<std::string> formatCpuSeconds(unsigned long long ticks);

// The printers below must only get names for which this is true.
bool isColumn(std::string_view name);
// All recognized column names in their display order.
[[nodiscard]] std::span<const std::string_view> columnNames();
// Fields after the PID and ranking metrics. A null process requests the table header.
std::string topTableFields(const std::vector<std::string>& columns, std::size_t width,
                           const ProcessInfo* process = nullptr, bool noTruncateCmdline = false);
std::string topJsonFields(const std::vector<std::string>& columns, const ProcessInfo& process);
std::vector<std::string> getDefaultColumnsForTable(bool fullDetails);
void printProcessTable(const std::vector<ProcessInfo>& processes, const std::vector<std::string>& columns, bool noTruncateCmdline);
void printProcessCsv(const std::vector<ProcessInfo>& processes, const std::vector<std::string>& columns);
void printProcessJson(const std::vector<ProcessInfo>& processes, const std::vector<std::string>& columns);
// Newline-delimited JSON: one compact JSON object per process per line, for
// streaming into log/data pipelines (no enclosing array).
void printProcessNdjson(const std::vector<ProcessInfo>& processes, const std::vector<std::string>& columns);
// Emit a single field's raw value, one process per line, with no header,
// quoting, or delimiters — for scripting (e.g. `--field pid` piped into a
// shell loop). `field` must be one of the recognized column names.
void printProcessField(const std::vector<ProcessInfo>& processes, std::string_view field);
void printVerticalProcessDetails(const ProcessInfo& info);
// Render the processes as an indented parent/child forest keyed on ppid; any
// process whose ppid is not present in the set is treated as a root.
// With columns, only the name is indented and it always comes last.
// `noTruncateCmdline` adds the whole command line after the name. A column `cmdline` is still cut.
void printProcessForest(const std::vector<ProcessInfo>& processes, bool noTruncateCmdline,
                        std::vector<std::string> columns = {});
// The disk table of `system`. As in df, available is what ordinary users can still write.
void printDiskTable(const std::vector<MountPointInfo>& mounts, std::ostream& out);
// Fit the sections of system or the process table of top into a window.
std::string fitReport(std::string_view report, std::size_t rows, std::size_t columns, bool processTable = false);

} // namespace process_analyzer

#endif // CLI_OUTPUT_H
