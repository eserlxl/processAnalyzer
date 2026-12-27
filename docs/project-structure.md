# Project Structure of processAnalyzer

This document outlines the directory layout of the `processAnalyzer` repository and what belongs in each folder.

```text
processAnalyzer/
├── docs/                # Project documentation, guides, API reference, and changelog.
├── include/             # C++ header files.
│   ├── analyzer/        # Public ProcessAnalyzer API, data models, and internal analyzer helpers.
│   ├── cli/             # CLI argument parsing, command dispatch, output formatting, and summary headers.
│   └── utils/           # Low-level file, filesystem, path, string, system, time, and result-type headers.
├── src/                 # C++ source files (including the CLI entry point at the root of src/).
│   ├── analyzer/        # Implementation of /proc reading, querying, process control, network, and system metrics.
│   ├── cli/             # Implementation of CLI parsing, command handlers, summaries, and output renderers.
│   └── utils/           # Implementation of the internal utility library.
└── tests/               # GoogleTest unit and integration tests.
    ├── analyzer/        # Tests for process inspection, streaming, filtering, control, network, and system stats.
    ├── cli/             # Tests for CLI argument parsing, command dispatch, summaries, and output formats.
    ├── consumer/        # A small CMake project that embeds the two libraries, configured by a test.
    └── utils/           # Tests for utility modules and the MockProc testing framework.
```

The repository root holds the top-level CMake build and preset definitions, formatter and static-analysis configuration, license, and landing README. Build outputs are generated out of source (by default under `build/`) and are not tracked in Git.
