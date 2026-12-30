# Compatibility in 1.x

This page states what stays the same across all `1.x` releases of `processAnalyzer`, for authors of scripts, programs, and packages.

## Command line

**Stays the same in 1.x:**

- Commands and their meaning.
- Options and their meaning.
- Column names (for `--columns` and `--field`) and sort keys (for `--sort-by`).
- Exit status values (`0` success, `1` no match or missing PID, `2` invalid command line, `3` runtime failure).
- Default values (such as default columns, sort order, `--count`, `--perf`, `--sample`, and `--watch`).
- Machine output formats (`--output json`, `--output ndjson`, `--output csv`, and `--field`): keys, value types, units, and the meaning of `null` (and `N/A` in CSV and `--field`). See [Usage Guide](usage.md) for the exact tables.

**May change in a 1.x release:**

- New commands, options, columns, keys, and enum or output values may be added. Scripts should ignore JSON/NDJSON keys they do not know and read CSV columns by header name.
- The order of keys in JSON and NDJSON objects.
- Everything meant for people: tables, vertical reports, trees, `system` text output, `--watch` text frames, `--help` text, and the wording of messages and notes on standard error.

## C++ library

**Stays the same in 1.x:**

- Source compatibility of the public headers `analyzer/core.h`, `analyzer/process_model.h`, `analyzer/system_model.h`, and `analyzer/network_model.h`. Their names are in the namespace `process_analyzer`.
- Source compatibility of `Result` and the errors in `utils/types.h` (`UtilsError`, `utilsErrorCategory()`, `make_error_code()`). Their names are in the namespace `process_analyzer::utils`.

**Not promised:**

- Binary compatibility (ABI). Build the library and the program that uses it together.
- The number and order of members in structs and records. Do not use structured bindings or positional initializers for them.
- That enumerations do not grow. Add a `default` branch to every `switch` on a library enumeration.
- The numeric values behind error codes. Compare against the error names or against `std::errc`, not against integers.
- Anything in the namespace `process_analyzer::Internal`.
- That `process_analyzer` gets no new names. After `using namespace process_analyzer;`, one of them can clash with a name of yours.
- The headers in `include/cli/` and the other headers in `include/utils/`, which exist for the program itself.

## Build and systems

Requirements:

- C++23 with `std::generator` and `std::expected`: GCC 14 or newer, or Clang 19 or newer with `libstdc++` 14 or newer.
- CMake 3.21 or newer (as set in `CMakeLists.txt`). Stopping the build on warnings requires CMake 3.24 or newer.
- Linux with `/proc` (kernel 5.x or newer recommended).
- GoogleTest 1.14 or newer to build the tests.

The whole test suite has passed on:

- Arch Linux with GCC 16 and with Clang 23.
- Debian 13 with GCC 14 and with Clang 19, also as a 32-bit system with GCC 14.
- Ubuntu 24.04 with GCC 14 and Ubuntu 26.04 with GCC 15.
- Alpine Linux 3.25 with musl and GCC 15.
- The Linux kernels 5.4, 5.15, 6.8, 7.0, and 7.3.

The tests need a writable `/tmp`, and `TMPDIR` must not contain blanks (see [Testing](testing.md)).

Raising a requirement is a change for a new minor version (`1.x.0`), not a patch version (`1.x.y`).

## Deprecation and removal

A feature is retired in two steps. It is marked as deprecated in [changelog.md](changelog.md) in one version, and it is removed in the next major version (`2.0.0` or later) at the earliest.
