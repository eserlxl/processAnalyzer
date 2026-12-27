// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "cli/output.h"
#include "utils/string.h"
#include "utils/time.h"
#include <iostream>
#include <array>
#include <map>
#include <optional>
#include <set>
#include <vector>
#include <algorithm>
#include <cassert>
#include <utility>
#include <string_view>

namespace {
    constexpr unsigned char firstNonAsciiByte = 0x80U;

    // Helper to get string value of a ProcessInfo field based on column name; empty when it is unknown
    std::optional<std::string> getProcessInfoValue(const ProcessInfo& info, std::string_view col) {
        if (col == "uid" && !info.uidKnown) return std::nullopt;
        if ((col == "start-time" || col == "elapsed-time") && !info.startTimeKnown) return std::nullopt;
        if ((col == "io-read" || col == "io-write") && !info.ioAvailable) return std::nullopt;
        if (col == "pid") return std::to_string(info.pid);
        if (col == "ppid") return std::to_string(info.ppid);
        if (col == "uid") return std::to_string(info.uid);
        if (col == "user") return info.username;
        if (col == "name") return info.name;
        if (col == "state") return info.state;
        if (col == "rss") return std::to_string(info.residentMemory);
        if (col == "vm") return std::to_string(info.virtualMemory);
        if (col == "threads") return std::to_string(info.threadCount);
        if (col == "cmdline") return info.cmdline;
        // New columns for Iteration 13
        if (col == "start-time") {
            return utils::formatTimestamp(info.startTimeUnix).value_or("N/A");
        }
        if (col == "elapsed-time") return info.elapsedTime;
        if (col == "exec-path") return info.executablePath;
        if (col == "nice") return std::to_string(info.nice);
        if (col == "cwd") return info.currentWorkingDirectory;
        if (col == "cpu-time") {
            return std::to_string(static_cast<unsigned long long>(info.cpuUserTimeTicks) + info.cpuKernelTimeTicks);
        }
        if (col == "cpu-user-time") return std::to_string(info.cpuUserTimeTicks);
        if (col == "cpu-kernel-time") return std::to_string(info.cpuKernelTimeTicks);
        if (col == "io-read") return std::to_string(info.ioReadBytes);
        if (col == "io-write") return std::to_string(info.ioWriteBytes);
        if (col == "priority") return std::to_string(info.priority);
        std::unreachable();
    }

    std::size_t validUtf8SequenceLength(std::string_view value) {
        constexpr unsigned char lastContinuationByte = 0xBFU;
        constexpr unsigned char firstTwoByteLead = 0xC2U;
        constexpr unsigned char firstThreeByteLead = 0xE0U;
        constexpr unsigned char surrogateLead = 0xEDU;
        constexpr unsigned char firstFourByteLead = 0xF0U;
        constexpr unsigned char lastFourByteLead = 0xF4U;
        constexpr unsigned char minSecondForThreeBytes = 0xA0U;
        constexpr unsigned char firstSurrogateSecond = 0xA0U;
        constexpr unsigned char minSecondForFourBytes = 0x90U;
        constexpr unsigned char firstOutOfRangeSecond = 0x90U;

        if (value.empty()) return 0;
        const auto lead = static_cast<unsigned char>(value.front());
        if (lead < firstNonAsciiByte) return 1;
        if (lead < firstTwoByteLead || lead > lastFourByteLead) return 0;

        std::size_t length = 2;
        if (lead >= firstFourByteLead) {
            length = 4;
        } else if (lead >= firstThreeByteLead) {
            length = 3;
        }
        if (value.size() < length) return 0;
        const auto second = static_cast<unsigned char>(value[1]);
        // Reject overlong forms, surrogates, and values above U+10FFFF.
        if ((lead == firstThreeByteLead && second < minSecondForThreeBytes) ||
            (lead == surrogateLead && second >= firstSurrogateSecond) ||
            (lead == firstFourByteLead && second < minSecondForFourBytes) ||
            (lead == lastFourByteLead && second >= firstOutOfRangeSecond)) {
            return 0;
        }
        for (std::size_t i = 1; i < length; ++i) {
            const auto byte = static_cast<unsigned char>(value[i]);
            if (byte < firstNonAsciiByte || byte > lastContinuationByte) return 0;
        }
        return length;
    }

    void appendHexByte(std::string& out, unsigned int byte) {
        constexpr std::string_view hexDigits = "0123456789abcdef";
        constexpr unsigned int nibbleBits = 4U;
        constexpr unsigned int nibbleMask = 0xFU;
        out += hexDigits[(byte >> nibbleBits) & nibbleMask];
        out += hexDigits[byte & nibbleMask];
    }

    struct ColumnSpec {
        std::string_view name;
        std::size_t width;
        bool numeric;
    };

    ColumnSpec lookupColumnSpec(std::string_view col) {
        constexpr auto columnSpecs = std::to_array<ColumnSpec>({
            {.name = "pid",          .width = 8,  .numeric = true},
            {.name = "ppid",         .width = 8,  .numeric = true},
            {.name = "uid",          .width = 10, .numeric = true},
            {.name = "user",         .width = 15, .numeric = false},
            {.name = "name",         .width = 25, .numeric = false},
            {.name = "state",        .width = 12, .numeric = false},
            {.name = "rss",          .width = 10, .numeric = true},
            {.name = "vm",           .width = 10, .numeric = true},
            {.name = "threads",      .width = 8,  .numeric = true},
            {.name = "cmdline",      .width = 40, .numeric = false},
            {.name = "start-time",   .width = 22, .numeric = false},
            {.name = "elapsed-time", .width = 16, .numeric = false},
            {.name = "exec-path",    .width = 30, .numeric = false},
            {.name = "nice",         .width = 6,  .numeric = true},
            {.name = "cwd",          .width = 30, .numeric = false},
            {.name = "cpu-time",        .width = 15, .numeric = true},
            {.name = "cpu-user-time",   .width = 20, .numeric = true},
            {.name = "cpu-kernel-time", .width = 22, .numeric = true},
            {.name = "io-read",         .width = 16, .numeric = true},
            {.name = "io-write",        .width = 16, .numeric = true},
            {.name = "priority",        .width = 8,  .numeric = true},
        });
        for (const auto& spec : columnSpecs) {
            if (spec.name == col) {
                return spec;
            }
        }
        std::unreachable();
    }

    // Appends one cell and the space before it. Widths count code points. A text
    // that is cut ends in '~', any other long value moves the rest of its row.
    void appendCell(std::string& row, std::string_view text, std::size_t width, bool cut) {
        std::size_t codePoints = 0;
        std::size_t cutAt = 0;
        for (std::size_t i = 0; i < text.size(); ++codePoints) {
            if (codePoints + 1 == width) cutAt = i;
            i += std::max(validUtf8SequenceLength(text.substr(i)), std::size_t{1});
        }
        if (!row.empty()) row += ' ';
        if (cut && codePoints > width) {
            row.append(text.substr(0, cutAt)) += '~';
        } else {
            row.append(text).append(codePoints < width ? width - codePoints : 0, ' ');
        }
    }
}

// Escape a string for embedding in a JSON string literal (RFC 8259 §7):
// the short escapes for the common control characters, \uXXXX for any
// other control byte below 0x20, and \" / \\ for quote and backslash.
std::string jsonEscape(std::string_view value) {
    constexpr unsigned char firstPrintableChar = 0x20U; // chars below this are control chars
    std::string out;
    out.reserve(value.size());
    while (!value.empty()) {
        const char ch = value.front();
        const unsigned int byte = static_cast<unsigned char>(ch);
        if (byte >= firstNonAsciiByte) {
            const auto length = validUtf8SequenceLength(value);
            if (length == 0) {
                out += "\xEF\xBF\xBD";
                value.remove_prefix(1);
            } else {
                out += value.substr(0, length);
                value.remove_prefix(length);
            }
            continue;
        }
        value.remove_prefix(1);
        switch (ch) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (byte < firstPrintableChar) {
                    out += "\\u00";
                    appendHexByte(out, byte);
                } else {
                    out += ch;
                }
                break;
        }
    }
    return out;
}

std::string escapeForTerminal(std::string_view value) {
    constexpr unsigned char firstPrintableChar = 0x20U;
    constexpr unsigned char delChar = 0x7FU;

    std::string out;
    out.reserve(value.size());
    while (!value.empty()) {
        const char ch = value.front();
        const unsigned int byte = static_cast<unsigned char>(ch);
        if (byte >= firstNonAsciiByte) {
            const auto character = value.substr(0, validUtf8SequenceLength(value));
            // UTF-8 preserves code point order, so we can check C1 and direction controls directly.
            const bool isControl = (character >= "\u0080" && character <= "\u009f") ||
                character == "\u061c" || character == "\u200e" || character == "\u200f" ||
                (character >= "\u202a" && character <= "\u202e") ||
                (character >= "\u2066" && character <= "\u2069");
            if (!character.empty() && !isControl) {
                out += character;
                value.remove_prefix(character.size());
                continue;
            }
        }
        value.remove_prefix(1);
        switch (ch) {
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (byte < firstPrintableChar || byte >= delChar) {
                    out += "\\x";
                    appendHexByte(out, byte);
                } else {
                    out += ch;
                }
                break;
        }
    }
    return out;
}


std::vector<std::string> getDefaultColumnsForTable(bool fullDetails) {
    if (fullDetails) {
        return {"pid", "user", "name", "state", "rss", "vm", "threads", "cmdline"};
    }
    return {"pid", "user", "name", "state", "rss"};
}

void printVerticalProcessDetails(const ProcessInfo& info) {
    std::cout << "PID:               " << info.pid << "\n"
              << "PPID:              " << info.ppid << "\n"
              << "UID:               " << getProcessInfoValue(info, "uid").value_or("N/A") << "\n"
              << "User:              " << escapeForTerminal(info.username) << "\n"
              << "Name:              " << escapeForTerminal(info.name) << "\n"
              << "State:             " << escapeForTerminal(info.state) << "\n"
              << "Nice Value:        " << info.nice << "\n"
              << "RSS Memory:        " << info.residentMemory << " KB\n"
              << "Virtual Memory:    " << info.virtualMemory << " KB\n"
              << "Threads:           " << info.threadCount << "\n"
              << "Start Time (UTC):  " << getProcessInfoValue(info, "start-time").value_or("N/A") << "\n"
              << "Elapsed Time:      " << getProcessInfoValue(info, "elapsed-time").value_or("N/A") << "\n"
              << "Executable Path:   " << escapeForTerminal(info.executablePath) << "\n"
              << "Working Directory: " << escapeForTerminal(info.currentWorkingDirectory) << "\n"
              << "CPU User Time:     " << info.cpuUserTimeTicks << " ticks\n"
              << "CPU Kernel Time:   " << info.cpuKernelTimeTicks << " ticks\n"
              << "IO Read:           " << (info.ioAvailable ? std::to_string(info.ioReadBytes) + " B" : "N/A") << "\n"
              << "IO Write:          " << (info.ioAvailable ? std::to_string(info.ioWriteBytes) + " B" : "N/A") << "\n"
              << "Command:           " << escapeForTerminal(info.cmdline) << "\n";
}

void printProcessTable(const std::vector<ProcessInfo>& processes, const std::vector<std::string>& columns, bool noTruncateCmdline) {
    if (processes.empty()) return;

    std::vector<ColumnSpec> selected;
    selected.reserve(columns.size());
    std::string header;
    std::string rule;
    for (const auto& name : columns) {
        const auto& col = selected.emplace_back(lookupColumnSpec(name));
        std::string title = name;
        std::ranges::transform(title, title.begin(), ::toupper);
        if (name == "rss" || name == "vm") title += "(KB)";
        if (name == "cpu-time" || name == "cpu-user-time" || name == "cpu-kernel-time") title += "(TICKS)";
        if (name == "io-read" || name == "io-write") title += "(B)";
        if (name == "start-time") title += " (UTC)";
        appendCell(header, title, col.width, false);
        appendCell(rule, std::string(col.width, '-'), col.width, false);
    }
    std::cout << header << '\n' << rule << '\n';

    for (const auto& info : processes) {
        std::string row;
        for (const auto& col : selected) {
            const bool cut = !col.numeric && !(col.name == "cmdline" && noTruncateCmdline);
            std::string value = getProcessInfoValue(info, col.name).value_or("N/A");
            // A character has at most 4 bytes, so the rest of a long text cannot show.
            if (cut) value.resize(std::min(value.size(), 4 * (col.width + 1)));
            appendCell(row, escapeForTerminal(value), col.width, cut);
        }
        std::cout << row << '\n';
    }
}

void printProcessCsv(const std::vector<ProcessInfo>& processes, const std::vector<std::string>& columns) {
    // Header
    std::cout << utils::join(columns, ",") << '\n';

    // Rows
    for (const auto& info : processes) {
        std::vector<std::string> values;
        for (const auto& col : columns) {
            std::string value = getProcessInfoValue(info, col).value_or("N/A");

            // Quote if necessary (RFC 4180: comma, quote, or embedded CR/LF)
            if (value.contains(',') || value.contains('"') || value.contains('\n') || value.contains('\r')) {
                value = std::string("\"") + utils::replaceAll(value, "\"", "\"\"") + "\"";
            }
            values.push_back(value);
        }
        const auto row = utils::join(values, ",");
        std::cout << (row.empty() ? std::string_view{"\"\""} : row) << '\n';
    }
}

namespace {
    // Keep JSON field types in sync with the column definitions.
    std::string jsonKeyValue(const ProcessInfo& info, const std::string& col) {
        const auto value = getProcessInfoValue(info, col);
        if (!value) return "\"" + col + "\": null";
        if (lookupColumnSpec(col).numeric) {
            return "\"" + col + "\": " + *value;
        }
        return "\"" + col + "\": \"" + jsonEscape(*value) + "\"";
    }
} // namespace

void printProcessJson(const std::vector<ProcessInfo>& processes, const std::vector<std::string>& columns) {
    if (processes.empty()) {
        std::cout << "[]\n";
        return;
    }
    std::cout << "[\n";
    for (size_t i = 0; i < processes.size(); ++i) {
        const auto& info = processes[i];
        std::cout << "  {\n";

        std::vector<std::string> pairs;
        pairs.reserve(columns.size());
        for (const auto& col : columns) {
            pairs.push_back("    " + jsonKeyValue(info, col));
        }
        std::cout << utils::join(pairs, ",\n");
        std::cout << "\n  }";
        if (i < processes.size() - 1) {
            std::cout << ",";
        }
        std::cout << "\n";
    }
    std::cout << "]\n";
}

void printProcessNdjson(const std::vector<ProcessInfo>& processes, const std::vector<std::string>& columns) {
    for (const auto& info : processes) {
        std::vector<std::string> pairs;
        pairs.reserve(columns.size());
        for (const auto& col : columns) {
            pairs.push_back(jsonKeyValue(info, col));
        }
        std::cout << "{" << utils::join(pairs, ", ") << "}\n";
    }
}

void printProcessField(const std::vector<ProcessInfo>& processes, std::string_view field) {
    for (const auto& info : processes) {
        std::cout << getProcessInfoValue(info, field).value_or("N/A") << "\n";
    }
}

namespace {
    constexpr int kForestIndentWidth = 2;

    void printForestNode(const std::map<pid_t, std::vector<const ProcessInfo*>>& childrenByPpid,
                         const ProcessInfo& node, int depth,
                         std::set<pid_t>& visited, bool noTruncateCmdline) {
        if (!visited.insert(node.pid).second) {
            return; // already printed — guards against malformed ppid cycles
        }
        std::cout << std::string(static_cast<std::size_t>(depth) * kForestIndentWidth, ' ')
                  << node.pid << ' ' << escapeForTerminal(node.name);
        if (noTruncateCmdline && !node.cmdline.empty()) {
            std::cout << "  " << escapeForTerminal(node.cmdline);
        }
        std::cout << '\n';
        if (auto it = childrenByPpid.find(node.pid); it != childrenByPpid.end()) {
            for (const ProcessInfo* child : it->second) {
                printForestNode(childrenByPpid, *child, depth + 1, visited, noTruncateCmdline);
            }
        }
    }
} // namespace

void printProcessForest(const std::vector<ProcessInfo>& processes, bool noTruncateCmdline) {
    std::set<pid_t> presentPids;
    for (const auto& proc : processes) {
        presentPids.insert(proc.pid);
    }
    // A process whose ppid is also in the displayed set is a child; everything
    // else (parent not shown, or self-referential) roots the forest.
    // Input order is preserved within roots and each sibling group so --sort-by takes effect.
    std::map<pid_t, std::vector<const ProcessInfo*>> childrenByPpid;
    std::vector<const ProcessInfo*> roots;
    for (const auto& proc : processes) {
        if (proc.ppid != proc.pid && presentPids.contains(proc.ppid)) {
            childrenByPpid[proc.ppid].push_back(&proc);
        } else {
            roots.push_back(&proc);
        }
    }

    std::set<pid_t> visited;
    for (const ProcessInfo* root : roots) {
        printForestNode(childrenByPpid, *root, 0, visited, noTruncateCmdline);
    }
    // Any node not reached from a root (e.g. caught in a ppid cycle) is still
    // printed so the forest never silently drops a process.
    for (const auto& proc : processes) {
        if (!visited.contains(proc.pid)) {
            printForestNode(childrenByPpid, proc, 0, visited, noTruncateCmdline);
        }
    }
}
