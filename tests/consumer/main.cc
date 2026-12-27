// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"

int main() {
    const ProcessAnalyzer analyzer("proc");
    return analyzer.getProcPath() == "proc" ? 0 : 1;
}
