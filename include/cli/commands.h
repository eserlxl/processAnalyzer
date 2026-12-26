// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef CLI_COMMANDS_H
#define CLI_COMMANDS_H

struct ParsedArguments;
class ProcessAnalyzer;

// Show help if requested or execute the parsed command.
// Return the command's exit code, or 1 if writing to standard output fails.
int runCommand(const ParsedArguments& args, ProcessAnalyzer& analyzer);

#endif // CLI_COMMANDS_H
