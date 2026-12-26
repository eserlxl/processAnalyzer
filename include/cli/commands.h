// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef CLI_COMMANDS_H
#define CLI_COMMANDS_H

struct ParsedArguments;
class ProcessAnalyzer;

// Run a parsed command, writing to standard output and standard error.
// Return the command's exit code.
int runCommand(const ParsedArguments& args, ProcessAnalyzer& analyzer);

#endif // CLI_COMMANDS_H
