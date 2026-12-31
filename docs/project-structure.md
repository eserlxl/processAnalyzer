# Project Structure of processAnalyzer

This document outlines the directory layout of the `processAnalyzer` repository and what belongs in each folder.

```text
processAnalyzer/
├── docs/                # Project documentation, guides, API reference, and changelog.
├── include/             # C++ header files.
│   ├── analyzer/        # Public ProcessAnalyzer API, data models, and internal analyzer helpers.
│   ├── cli/             # CLI argument parsing, command dispatch, output formatting, and summary headers.
│   └── utils/           # Result and error types, plus internal helpers.
├── src/                 # C++ source files (including the CLI entry point at the root of src/).
│   ├── analyzer/        # Implementation of /proc reading, querying, process control, network, and system metrics.
│   ├── cli/             # Implementation of CLI parsing, command handlers, summaries, and output renderers.
│   └── utils/           # Implementation of the internal helpers.
└── tests/               # GoogleTest unit and integration tests.
    ├── analyzer/        # Tests for process inspection, streaming, filtering, control, network, and system stats.
    ├── cli/             # Tests for CLI argument parsing, command dispatch, summaries, and output formats.
    ├── consumer/        # A small CMake project that embeds the libraries, built and run by a test.
    └── utils/           # Tests for utility modules and the MockProc testing framework.
```

The repository root holds the top-level CMake build and preset definitions, formatter and static-analysis configuration, license, and landing README. Build outputs are generated out of source (by default under `build/`) and are not tracked in Git.

## What to Change

For each new filter, test a process that matches and one that does not.
`Program.ManPageListsOptions` checks only that `--help` and the manual page list the same long options, and values `json` and `ndjson` of `--output`, under matching headings, and that the usage guide has an entry for each option.

| Addition | Files | Tests to extend | Guides |
| :--- | :--- | :--- | :--- |
| Filter | `include/analyzer/process_model.h`, `src/analyzer/internal/filter_helpers.cpp`, `include/cli/args.h`, `src/cli/args.cpp` (`optionScopes`, `printUsage`), `src/cli/commands.cpp` (`makeProcessFilter`) | `EachStaticFilterSelectsItsProcess`, `EachConnectionFilterSelectsItsProcess`, `TextFiltersLeaveOutThisProgram` (`tests/cli/commands.cpp`) | `docs/usage.md`, `docs/features.md`, `docs/processAnalyzer.1`, `docs/api-reference.md` |
| Column | `include/analyzer/process_model.h`, `src/analyzer/details.cpp`, `src/cli/output.cpp` (`columnSpecs`, `printVerticalProcessDetails`) | `EveryColumnShowsItsOwnValue` (`tests/cli/output.cpp`) | `docs/usage.md`, `docs/features.md`, `docs/processAnalyzer.1`, `docs/api-reference.md` |
| Sort key | `include/analyzer/process_model.h`, `src/analyzer/query.cpp`, `src/cli/args.cpp` (`sortSpecs`) | `OrdersEveryFieldInBothDirections` (`tests/analyzer/query.cpp`), `SortKeysAreColumns` (`tests/cli/args.cpp`) | `docs/usage.md`, `docs/features.md`, `docs/processAnalyzer.1`, `docs/api-reference.md` |
| Section of `show` | `include/analyzer/process_model.h`, `include/analyzer/core.h`, `src/analyzer/details.cpp`, `include/cli/args.h`, `src/cli/args.cpp` (`optionScopes`, `printUsage`), `src/cli/commands.cpp` (`runShow`) | `ParseShowFlags`, `ChecksCommandOptions` (`tests/cli/args.cpp`), `FailedSectionExitsWithError` (`tests/cli/commands.cpp`) | `docs/usage.md`, `docs/features.md`, `docs/processAnalyzer.1`, `docs/api-reference.md` |
| Part of `system` | `include/analyzer/system_model.h`, `include/analyzer/core.h`, `src/analyzer/system.cpp`, `include/cli/commands.h`, `src/cli/commands.cpp` | `SystemReportTest.ShowsEveryValue`, `NamesUnreadableParts` (`tests/cli/system_report.cpp`) | `docs/usage.md`, `docs/features.md`, `docs/api-reference.md` |
| Command | `src/cli/args.cpp`, `src/cli/commands.cpp` | `ChecksCommandOptions`, `AcceptsEveryOptionInHelp`, `HelpTakesThePlaceOfACommandOperand` (`tests/cli/args.cpp`), `Program.UnknownCommandFails` (`tests/CMakeLists.txt`) | `README.md`, `docs/usage.md`, `docs/features.md`, `docs/processAnalyzer.1` |

A flag or a text filter names its `ParsedArguments` member in its `optionScopes` entries (`flag` or `text`). The parser reads the value as a regular expression if the long name ends in `-regex`.
A new filter for the texts of a process also belongs in the condition of `makeProcessFilter` that leaves out the running `processAnalyzer`.
