// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "cli/output.h"
#include "analyzer/core.h"
#include "utils/string.h"
#include "utils/time.h"
#include <iostream>
#include <array>
#include <clocale>
#include <cwchar>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <vector>
#include <algorithm>
#include <format>
#include <type_traits>
#include <utility>
#include <string_view>

namespace process_analyzer {

namespace {
    constexpr unsigned char firstNonAsciiByte = 0x80U;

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
        std::string_view key;
        std::string_view unit; // follows the name in the header of a table
        std::size_t width;
        bool numeric;
        std::optional<std::string> (*value)(const ProcessInfo&); // empty when it is unknown
        std::optional<std::string> (*textValue)(const ProcessInfo&) = nullptr; // table and vertical form when different
    };

    // A column that shows one member. Its value is unknown while one of the flags is false.
    template <auto Member, auto... Flags>
    constexpr ColumnSpec column(std::string_view name, std::string_view key, std::size_t width,
                                std::string_view unit = "") {
        constexpr bool isNumber = std::is_arithmetic_v<std::remove_cvref_t<decltype(ProcessInfo{}.*Member)>>;
        const auto value = [](const ProcessInfo& info) -> std::optional<std::string> {
            if (!((info.*Flags) && ...)) return std::nullopt;
            if constexpr (isNumber) {
                return std::to_string(info.*Member);
            } else {
                return info.*Member;
            }
        };
        return {.name = name, .key = key, .unit = unit, .width = width, .numeric = isNumber, .value = value};
    }

    // A text column whose empty string means the value is unavailable.
    template <auto Member>
    constexpr ColumnSpec nonEmptyColumn(std::string_view name, std::string_view key, std::size_t width) {
        const auto value = [](const ProcessInfo& info) -> std::optional<std::string> {
            const auto& text = info.*Member;
            if (text.empty()) return std::nullopt;
            return text;
        };
        return {.name = name, .key = key, .unit = "", .width = width, .numeric = false, .value = value};
    }

    template <auto... Ticks>
    constexpr ColumnSpec cpuTimeColumn(std::string_view name, std::string_view key, std::size_t width) {
        const auto value = [](const ProcessInfo& info) {
            return formatCpuSeconds((static_cast<unsigned long long>(info.*Ticks) + ...));
        };
        return {.name = name, .key = key, .unit = "(S)", .width = width, .numeric = true, .value = value};
    }

    constexpr auto columnSpecs = std::to_array<ColumnSpec>({
        column<&ProcessInfo::pid>("pid", "pid", 8),
        column<&ProcessInfo::ppid>("ppid", "ppid", 8),
        column<&ProcessInfo::uid, &ProcessInfo::uidKnown>("uid", "uid", 10),
        column<&ProcessInfo::username, &ProcessInfo::uidKnown>("user", "user", 15),
        column<&ProcessInfo::name>("name", "name", 25),
        column<&ProcessInfo::state>("state", "state", 12),
        column<&ProcessInfo::residentMemoryKB>("rss", "rss_kb", 10, "(KB)"),
        column<&ProcessInfo::virtualMemoryKB>("vm", "vm_kb", 10, "(KB)"),
        column<&ProcessInfo::swapKB, &ProcessInfo::swapKnown>("swap", "swap_kb", 10, "(KB)"),
        column<&ProcessInfo::threadCount>("threads", "threads", 8),
        column<&ProcessInfo::cmdline>("cmdline", "cmdline", 40),
        {
            .name = "start-time", .key = "start_time", .unit = " (UTC)", .width = 22, .numeric = false,
            .value = [](const ProcessInfo& info) -> std::optional<std::string> {
                if (!info.startTimeKnown) return std::nullopt;
                auto formatted = utils::formatTimestamp(info.startTimeUnix);
                if (!formatted) return std::nullopt;
                std::ranges::replace(*formatted, ' ', 'T');
                *formatted += 'Z';
                return *formatted;
            },
            .textValue = [](const ProcessInfo& info) -> std::optional<std::string> {
                if (!info.startTimeKnown) return std::nullopt;
                const auto formatted = utils::formatTimestamp(info.startTimeUnix);
                if (!formatted) return std::nullopt;
                return *formatted;
            },
        },
        column<&ProcessInfo::startTimeTicks>("start-ticks", "start_ticks", 12),
        {
            .name = "elapsed-time", .key = "elapsed_time_seconds", .unit = "", .width = 16, .numeric = true,
            .value = [](const ProcessInfo& info) -> std::optional<std::string> {
                if (!info.startTimeKnown) return std::nullopt;
                return std::to_string(info.elapsedSeconds);
            },
            .textValue = [](const ProcessInfo& info) -> std::optional<std::string> {
                if (!info.startTimeKnown) return std::nullopt;
                const auto formatted = utils::formatElapsedTime(info.elapsedSeconds);
                if (!formatted) return std::nullopt;
                return *formatted;
            },
        },
        nonEmptyColumn<&ProcessInfo::executablePath>("exec-path", "exec_path", 30),
        column<&ProcessInfo::nice>("nice", "nice", 6),
        nonEmptyColumn<&ProcessInfo::currentWorkingDirectory>("cwd", "cwd", 30),
        cpuTimeColumn<&ProcessInfo::cpuUserTimeTicks, &ProcessInfo::cpuKernelTimeTicks>("cpu-time", "cpu_time_seconds", 11),
        cpuTimeColumn<&ProcessInfo::cpuUserTimeTicks>("cpu-user-time", "cpu_user_time_seconds", 16),
        cpuTimeColumn<&ProcessInfo::cpuKernelTimeTicks>("cpu-kernel-time", "cpu_kernel_time_seconds", 18),
        column<&ProcessInfo::ioReadBytes, &ProcessInfo::ioAvailable>("io-read", "io_read_bytes", 16, "(B)"),
        column<&ProcessInfo::ioWriteBytes, &ProcessInfo::ioAvailable>("io-write", "io_write_bytes", 16, "(B)"),
        column<&ProcessInfo::priority>("priority", "priority", 8),
    });

    static_assert(std::ranges::all_of(columnSpecs, [](const ColumnSpec& spec) { return !spec.key.empty(); }));

    constexpr auto columnNameList = [] {
        std::array<std::string_view, columnSpecs.size()> names{};
        for (std::size_t i = 0; i < columnSpecs.size(); ++i) {
            names[i] = columnSpecs[i].name;
        }
        return names;
    }();

    const ColumnSpec& columnSpec(std::string_view name) {
        const auto spec = std::ranges::find(columnSpecs, name, &ColumnSpec::name);
        if (spec == columnSpecs.end()) std::unreachable();
        return *spec;
    }

    std::optional<std::string> displayValue(const ColumnSpec& spec, const ProcessInfo& info) {
        return (spec.textValue != nullptr ? spec.textValue : spec.value)(info);
    }

    std::string valueText(const ProcessInfo& info, std::string_view column) {
        return columnSpec(column).value(info).value_or("N/A");
    }

    std::string displayText(const ProcessInfo& info, std::string_view column) {
        return displayValue(columnSpec(column), info).value_or("N/A");
    }

    bool isAscii(std::string_view text) {
        return std::ranges::all_of(text, [](unsigned char ch) { return ch < firstNonAsciiByte; });
    }

    struct TextSize {
        std::size_t bytes = 0;
        std::size_t columns = 0;
    };

    TextSize fittingPrefix(std::string_view text, std::size_t width, bool cut = true) {
        // Any number of combining marks fits in a column, so a cut text has a limit of bytes too. A flag can need 14 for each column.
        constexpr std::size_t maxBytesPerColumn = 16;
        // A combining mark just past the limit still fits.
        const auto limit = std::min(text.size(), width);
        if (isAscii(text.substr(0, limit + 1))) return {.bytes = limit, .columns = limit};

        static const auto utf8 = ::newlocale(LC_CTYPE_MASK, "C.UTF-8", nullptr);
        const auto previous = utf8 ? ::uselocale(utf8) : nullptr;
        TextSize size;
        while (!text.empty()) {
            const auto length = std::max<std::size_t>(1, validUtf8SequenceLength(text));
            std::size_t columns = 1;
            if (previous && length > 1) {
                std::mbstate_t state{};
                wchar_t ch{};
                if (std::mbrtowc(&ch, text.data(), text.size(), &state) == length) {
                    const int measured = ::wcwidth(ch);
                    if (measured >= 0) columns = static_cast<std::size_t>(measured);
                }
            }
            if (size.columns + columns > width || (cut && size.bytes + length > maxBytesPerColumn * width)) break;
            size.bytes += length;
            size.columns += columns;
            text.remove_prefix(length);
        }
        if (previous) ::uselocale(previous);
        return size;
    }

    std::size_t appendText(std::string& out, std::string_view text, std::size_t width, bool cut) {
        const auto size = fittingPrefix(text, width, cut);
        const bool fits = size.bytes == text.size();
        if (!cut || fits) {
            out += text;
            return fits ? size.columns : width;
        }
        if (width == 0) return 0;
        const auto prefix = fittingPrefix(text, width - 1);
        out.append(text.substr(0, prefix.bytes)) += '~';
        // A wide character may have left one column free.
        return prefix.columns + 1;
    }

    void appendCell(std::string& row, std::string_view text, std::size_t width, bool cut) {
        if (!row.empty()) row += ' ';
        const auto used = appendText(row, text, width, cut);
        if (used < width) row.append(width - used, ' ');
    }
}

std::size_t displayWidth(std::string_view text) {
    return fittingPrefix(text, text.size(), false).columns;
}

std::string paddedName(std::string_view name, std::size_t width) {
    std::string cell;
    appendCell(cell, escapeForTerminal(name), width, false);
    return cell;
}

// Escape a string for embedding in a JSON string literal (RFC 8259 §7):
// the short escapes for the common control characters, \uXXXX for all
// others, and \" / \\ for quote and backslash.
// Some terminals obey the control characters from U+0080 to U+009F as well. Some readers
// end a line at U+0085, U+2028, and U+2029, and a record must stay on one line for them too.
std::string jsonEscape(std::string_view value) {
    constexpr unsigned char firstPrintableChar = 0x20U; // chars below this are control chars
    constexpr unsigned char delChar = 0x7FU;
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
                const auto character = value.substr(0, length);
                if (character >= "\u0080" && character <= "\u009f") {
                    out += "\\u00";
                    appendHexByte(out, static_cast<unsigned char>(character.back()));
                } else if (character == "\u2028") {
                    out += "\\u2028";
                } else if (character == "\u2029") {
                    out += "\\u2029";
                } else {
                    out += character;
                }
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
                if (byte < firstPrintableChar || byte == delChar) {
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
            // UTF-8 preserves code point order, so we can check C1 controls, line ends, and direction controls directly.
            const bool isControl = (character >= "\u0080" && character <= "\u009f") ||
                character == "\u061c" || character == "\u200e" || character == "\u200f" ||
                (character >= "\u2028" && character <= "\u202e") ||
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

std::optional<std::string> formatCpuSeconds(unsigned long long ticks) {
    static const auto perSecond = static_cast<unsigned long long>(ProcessAnalyzer::getSystemClockTicksPerSecond().value_or(0));
    if (perSecond == 0) return std::nullopt;
    constexpr unsigned long long hundredths = 100;
    return std::format("{}.{:02}", ticks / perSecond, ticks % perSecond * hundredths / perSecond);
}

bool isColumn(std::string_view name) {
    return std::ranges::contains(columnSpecs, name, &ColumnSpec::name);
}

std::span<const std::string_view> columnNames() {
    return columnNameList;
}

std::vector<std::string> getDefaultColumnsForTable(bool fullDetails) {
    if (fullDetails) {
        return {"pid", "user", "name", "state", "rss", "vm", "threads", "cmdline"};
    }
    return {"pid", "user", "name", "state", "rss"};
}

void printVerticalProcessDetails(const ProcessInfo& info) {
    const auto cpuTime = [&](std::string_view col) {
        const auto value = columnSpec(col).value(info);
        return value ? *value + " s" : "N/A";
    };
    std::cout << "PID:               " << info.pid << "\n"
              << "PPID:              " << info.ppid << "\n"
              << "UID:               " << displayText(info, "uid") << "\n"
              << "User:              " << escapeForTerminal(displayText(info, "user")) << "\n"
              << "Name:              " << escapeForTerminal(info.name) << "\n"
              << "State:             " << escapeForTerminal(info.state) << "\n"
              << "Nice Value:        " << info.nice << "\n"
              << "RSS Memory:        " << info.residentMemoryKB << " KB\n"
              << "Virtual Memory:    " << info.virtualMemoryKB << " KB\n"
              << "Swap Memory:       " << (info.swapKnown ? std::to_string(info.swapKB) + " KB" : "N/A") << "\n"
              << "Threads:           " << info.threadCount << "\n"
              << "Start Time (UTC):  " << displayText(info, "start-time") << "\n"
              << "Elapsed Time:      " << displayText(info, "elapsed-time") << "\n"
              << "Executable Path:   " << escapeForTerminal(displayText(info, "exec-path")) << "\n"
              << "Working Directory: " << escapeForTerminal(displayText(info, "cwd")) << "\n"
              << "CPU User Time:     " << cpuTime("cpu-user-time") << "\n"
              << "CPU Kernel Time:   " << cpuTime("cpu-kernel-time") << "\n"
              << "IO Read:           " << (info.ioAvailable ? std::to_string(info.ioReadBytes) + " B" : "N/A") << "\n"
              << "IO Write:          " << (info.ioAvailable ? std::to_string(info.ioWriteBytes) + " B" : "N/A") << "\n"
              << "Command:           " << escapeForTerminal(info.cmdline) << "\n";
}

namespace {
    std::string columnTitle(const ColumnSpec& col) {
        return utils::toUpper(col.name).append(col.unit);
    }

    // In a window where only the text of a row fits, the padding of its last column would take a line of its own.
    std::string withoutPadding(std::string row) {
        row.erase(row.find_last_not_of(' ') + 1);
        return row;
    }

    std::vector<const ColumnSpec*> printTableHeader(const std::vector<std::string>& columns) {
        std::vector<const ColumnSpec*> selected;
        selected.reserve(columns.size());
        std::string header;
        std::string rule;
        for (const auto& name : columns) {
            const auto* col = selected.emplace_back(&columnSpec(name));
            appendCell(header, columnTitle(*col), col->width, false);
            appendCell(rule, std::string(col->width, '-'), col->width, false);
        }
        std::cout << withoutPadding(std::move(header)) << '\n' << rule << '\n';
        return selected;
    }

    void appendValue(std::string& row, const ProcessInfo& info, const ColumnSpec& col, bool noTruncateCmdline) {
        const bool cut = !col.numeric && !(col.name == "cmdline" && noTruncateCmdline);
        const auto value = displayValue(col, info).value_or("N/A");
        // Before escaping a long argument, keep one extra character (up to two columns) to detect a cut.
        std::string_view text = value;
        if (cut && text.size() > col.width + 2) text = text.substr(0, fittingPrefix(text, col.width + 2).bytes);
        appendCell(row, escapeForTerminal(text), col.width, cut);
    }

    std::string tableRow(const ProcessInfo& info, std::span<const ColumnSpec* const> columns, bool noTruncateCmdline) {
        std::string row;
        for (const auto* col : columns) appendValue(row, info, *col, noTruncateCmdline);
        return row;
    }
} // namespace

std::string topTableFields(const std::vector<std::string>& columns, std::size_t width,
                           const ProcessInfo* process, bool noTruncateCmdline) {
    if (columns.empty()) return {};
    if (columns.size() == 1 && columns.front() == "name") {
        return process ? "  " + escapeForTerminal(process->name) : "  NAME";
    }
    // Leave room for the other fields before cutting the command line.
    std::size_t reserved = columns.size() - 1;
    for (const auto& name : columns) {
        if (name != "cmdline") reserved += columnSpec(name).width;
    }
    std::string row;
    for (const auto& name : columns) {
        auto col = columnSpec(name);
        if (name == "cmdline") {
            const auto available = width > reserved ? width - reserved : 0;
            col.width = std::clamp(available, name.size(), col.width);
        }
        if (process) appendValue(row, *process, col, noTruncateCmdline);
        else appendCell(row, columnTitle(col), col.width, false);
    }
    return withoutPadding("  " + row);
}

void printProcessTable(const std::vector<ProcessInfo>& processes, const std::vector<std::string>& columns, bool noTruncateCmdline) {
    if (processes.empty()) return;

    const auto selected = printTableHeader(columns);
    for (const auto& info : processes) {
        std::cout << withoutPadding(tableRow(info, selected, noTruncateCmdline)) << '\n';
    }
}

void printProcessCsv(const std::vector<ProcessInfo>& processes, const std::vector<std::string>& columns) {
    // Header
    std::vector<std::string> headers;
    headers.reserve(columns.size());
    for (const auto& col : columns) {
        headers.emplace_back(columnSpec(col).key);
    }
    std::cout << utils::join(headers, ",") << '\n';

    // Rows
    for (const auto& info : processes) {
        std::vector<std::string> values;
        for (const auto& col : columns) {
            std::string value = valueText(info, col);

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
    std::string jsonKeyValue(const ProcessInfo& info, const std::string& col) {
        const auto& spec = columnSpec(col);
        const std::string key = "\"" + std::string(spec.key) + "\": ";
        const auto value = spec.value(info);
        if (!value) return key + "null";
        if (spec.numeric) {
            return key + *value;
        }
        return key + '"' + jsonEscape(*value) + '"';
    }
} // namespace

std::string topJsonFields(const std::vector<std::string>& columns, const ProcessInfo& process) {
    std::string fields;
    for (const auto& name : columns) fields += ", " + jsonKeyValue(process, name);
    return fields;
}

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
        std::cout << valueText(info, field) << "\n";
    }
}

void printProcessForest(const std::vector<ProcessInfo>& processes, bool noTruncateCmdline,
                        std::vector<std::string> columns) {
    if (processes.empty()) return;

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

    std::vector<const ColumnSpec*> selected;
    if (!columns.empty()) {
        std::erase(columns, "name");
        columns.emplace_back("name");
        selected = printTableHeader(columns);
    }
    std::set<pid_t> visited;
    // The next one stands last. A script that starts itself again and again makes a tree too deep for a recursive function.
    std::vector<std::pair<const ProcessInfo*, std::size_t>> pending;
    const auto printTree = [&](const ProcessInfo& root) {
        pending.emplace_back(&root, 0U);
        while (!pending.empty()) {
            const auto [node, indent] = pending.back();
            pending.pop_back();
            if (!visited.insert(node->pid).second) {
                continue; // already printed — guards against malformed ppid cycles
            }
            // The last heading belongs to the tree, whose names have no width limit.
            if (selected.size() > 1) {
                std::cout << tableRow(*node, std::span(selected).first(selected.size() - 1), false) << ' ';
            }
            std::cout << std::string(indent, ' ');
            if (selected.empty()) std::cout << node->pid << ' ';
            std::cout << escapeForTerminal(node->name);
            if (noTruncateCmdline && !node->cmdline.empty()) {
                std::cout << "  " << escapeForTerminal(node->cmdline);
            }
            std::cout << '\n';
            if (const auto it = childrenByPpid.find(node->pid); it != childrenByPpid.end()) {
                for (const ProcessInfo* child : it->second | std::views::reverse) pending.emplace_back(child, indent + 2);
            }
        }
    };
    for (const ProcessInfo* root : roots) printTree(*root);
    // Any node not reached from a root (e.g. caught in a ppid cycle) is still
    // printed so the forest never silently drops a process.
    for (const auto& proc : processes) printTree(proc);
}

void printDiskTable(const std::vector<MountPointInfo>& mounts, std::ostream& out) {
    const auto formatSize = [](unsigned long long bytes) {
        constexpr double bytesPerMib = 1024.0 * 1024;
        constexpr double bytesPerGib = bytesPerMib * 1024;
        const auto size = static_cast<double>(bytes);
        return size < bytesPerGib ? std::format("{:.1f} MiB", size / bytesPerMib)
            : std::format("{:.1f} GiB", size / bytesPerGib);
    };
    // The names come last, so that a small window cuts them and not the sizes.
    constexpr std::size_t minSizeWidth = 10;
    constexpr std::size_t minMountWidth = 24;
    constexpr std::size_t minDeviceWidth = 20;
    std::size_t sizeWidth = minSizeWidth;
    std::size_t mountWidth = minMountWidth;
    std::size_t deviceWidth = minDeviceWidth;
    for (const auto& mount : mounts) {
        sizeWidth = std::max(sizeWidth, formatSize(mount.totalSpaceBytes).size());
        mountWidth = std::max(mountWidth, displayWidth(escapeForTerminal(mount.mountPoint)));
        deviceWidth = std::max(deviceWidth, displayWidth(escapeForTerminal(mount.mountSource)));
    }
    const auto header = std::format("{:>{}} {:>{}} {:>{}} {} ", "Total", sizeWidth, "Free", sizeWidth,
                                    "Avail", sizeWidth, paddedName("Mount Point", mountWidth));
    out << header << "Device\n" << std::string(header.size() + deviceWidth, '-') << '\n';
    for (const auto& mount : mounts) {
        out << std::format("{:>{}} {:>{}} {:>{}} {} {}\n", formatSize(mount.totalSpaceBytes), sizeWidth,
                           formatSize(mount.freeSpaceBytes), sizeWidth, formatSize(mount.availableSpaceBytes), sizeWidth,
                           paddedName(mount.mountPoint, mountWidth), escapeForTerminal(mount.mountSource));
    }
}

std::string fitReport(std::string_view report, std::size_t rows, std::size_t columns, bool processTable) {
    struct Part {
        std::vector<std::string> lines; // the heading first, then the header of a table
        bool isTable = false;
        std::size_t shown = 1;
    };
    std::vector<Part> parts;
    bool inPart = false;
    for (const auto range : report | std::views::split('\n')) {
        std::string_view line(range);
        while (line.ends_with(' ')) line.remove_suffix(1);
        if (line.empty()) {
            inPart = false;
            continue;
        }
        if (!inPart) {
            parts.push_back({.lines = {std::string(line)}});
            inPart = true;
            continue;
        }
        auto& part = parts.back();
        if (processTable) {
            // A colon in a command line belongs to the row.
            part.lines.emplace_back(line);
            part.isTable = part.lines.size() > 2;
            continue;
        }
        const auto colon = line.find(':');
        if (line.find_first_not_of('-') == std::string_view::npos) {
            part.isTable = part.lines.size() == 2; // the line between heading and rule is the header
        } else if (part.isTable || colon == std::string_view::npos) {
            part.lines.emplace_back(line);
        } else {
            const auto value = line.find_first_not_of(' ', colon + 1);
            auto pair = std::string(line.substr(0, colon + 1));
            if (value != std::string_view::npos) pair.append(" ").append(line.substr(value));
            auto joined = part.lines.back() + "  " + pair;
            if (part.lines.size() > 1 && displayWidth(joined) <= columns) {
                part.lines.back() = std::move(joined);
            } else {
                part.lines.push_back(std::move(pair));
            }
        }
    }

    // With fewer than two rows for each title, some would stand alone. Then only the first sections appear, each with a value.
    if (parts.size() > rows / 2 && parts.back().lines.front().starts_with("===")) {
        std::size_t needed = 0;
        std::size_t fitting = 0;
        for (const auto& part : parts) {
            needed += part.isTable ? 3 : 2;
            if (needed > rows) break;
            ++fitting;
        }
        parts.resize(std::max<std::size_t>(fitting, 1));
    }
    // Every part gets its heading, and then one more line in turn as long as there is room.
    if (parts.size() > rows) parts.resize(rows);
    std::size_t room = rows - parts.size();
    for (bool changed = true; changed;) {
        changed = false;
        for (auto& part : parts) {
            // The header of a table says nothing without a row below it.
            const std::size_t cost = part.isTable && part.shown == 1 ? 2 : 1;
            if (part.shown + cost > part.lines.size() || cost > room) continue;
            part.shown += cost;
            room -= cost;
            changed = true;
        }
    }

    std::string out;
    for (auto& part : parts) {
        std::size_t hidden = part.lines.size() - part.shown;
        if (hidden > 0 && part.shown == 1 && (part.isTable || processTable)) --hidden;
        if (hidden > 0) {
            auto& heading = part.lines.front();
            auto note = std::format(" (+{} line{})", hidden, hidden == 1 ? "" : "s");
            if (columns > note.size() && displayWidth(heading) + note.size() > columns) {
                heading.resize(fittingPrefix(heading, columns - note.size() - 1).bytes);
                note += '~';
            }
            heading += note;
        }
        for (const auto& line : part.lines | std::views::take(part.shown)) {
            appendText(out, line, columns, true);
            out += '\n';
        }
    }
    return out;
}

} // namespace process_analyzer
