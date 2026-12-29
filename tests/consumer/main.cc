// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/types.h" // the header of the application
#include "analyzer/core.h"

int main() {
    [[maybe_unused]] const OwnType own;
    const process_analyzer::ProcessAnalyzer analyzer("proc");
    return analyzer.getProcPath() == "proc" ? 0 : 1;
}
