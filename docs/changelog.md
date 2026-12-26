# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Changed

- Commands now reject previously ignored options, name them on standard error, and exit with status 1.
- `summary` rejects filters. Its only option besides help is `--output json`.
- `pid`, `signal`, `renice`, and `affinity` reject `--pid` and `-p`. Supply a positive PID as the first operand.
- `signal`, `renice`, and `affinity` reject options other than help and refuse a proc tree from another PID namespace.
- `affinity` rejects CPU numbers above 1023 and prints the CPUs the kernel actually allowed.
- `top` rejects listing options such as `--sort-by` and `--columns`.
- `top` and `system` reject `--watch` with `--output json`.
- `show` and `pid` reject inspection flags with `--field`, `--columns`, or any explicit format except `vertical`.
- `--field` conflicts with `--columns` and `--output`.
- `--columns` rejects repeated names and conflicts with tree and vertical output.
- Text filters reject another option in place of a value. Use `--name=--user` to search for the literal text `--user`.
- Connection filters reject unknown values for `--net-protocol` and `--net-state`.
- Empty listings produce `[]` in JSON, just the header in CSV, and no output with NDJSON or `--field`.
- JSON and NDJSON replace invalid UTF-8 bytes with U+FFFD.
- A one-column CSV quotes an empty field as `""`.
- Human-readable reports escape control characters and invalid UTF-8 bytes in process text and paths.
- Tables separate columns, keep numbers intact, and truncate text only between characters.
- Tables and vertical reports label start times as UTC.
- Unknown UIDs, start times, and elapsed times appear as `N/A` in text and `null` in JSON and NDJSON.
- `show` and `pid` report failed sections on standard error, print the other sections, and exit with status 1 if any requested section fails.
- `show --threads` includes thread state and CPU ticks.
- `show --descendants` prints an indented tree.
- `show --network` prints local and remote ports and widens the columns to fit IPv6 addresses.
- UDP sockets show `ESTABLISHED` or `UNCONN`.
- `top --io` puts processes with unreadable counters last and shows `N/A` in the table or `null` in JSON.
- `system` names unreadable sections on standard error and exits with status 1 if all sections fail.
- `top --watch` and `system --watch` clear only terminals and separate frames with a blank line when redirected.
- Commands report failed output writes and exit with status 1, including during `--watch`.
- `signal` reports that the process exists and can be signaled after a successful signal 0 probe.
- `renice` and `affinity` identify the main thread as the target.
- The default preset builds in Release mode and requires CMake 3.21 or newer.
- `cmake --install` installs only the executable.
- The license changed from GPL-3.0-only to GPL-3.0-or-later.

### Removed

- `--config-file` and `ParsedArguments::configFilePath`. The CLI never read the file.
- `cpu` and `mem-perc` for `--columns` and `--sort-by`, plus the `mem` sort alias.
- `utils.h` and CamelCase header names. Use `utils/core.h` and lowercase paths such as `analyzer/process_model.h`.
- `ProcessSignal` and `setProcessNiceness()`. Use integer signal numbers and `setProcessPriority()`.
- Static `sendSignal()`, `setProcessCpuAffinity()`, and `getSystemBootTimeUnix(path)`. Call them on an instance, as in `ProcessAnalyzer(path).getSystemBootTimeUnix()`.
- `cpuUsage` and `memoryPercentage` in `ProcessInfo` and `ProcessSortField`, and the corresponding limits in `ProcessFilter`.
- `name` in `ProcessCpuUsage` and `ProcessDiskIoUsage`. Disk rate fields now end in `PerSec` instead of `PerSecond`.
- `SocketType::UNIX` became `SocketType::unixSocket`. `OpenFileType` values now start with a lowercase letter.
- The file helpers `readLines()`, `writeBinaryFile()`, `appendToBinaryFile()`, `writeTextFileAtomic()`, and `writeBinaryFileAtomic()`.
- `utils::tryParse()` and `utils::default_radix`. For integers, use `utils::parseInteger()` and `utils::defaultRadix`.

### Fixed

- `list`, `name`, `user`, and `top` apply `--pid` together with the other filters.
- `name` and `--name` ignore ASCII case.
- Regular expressions without back-references avoid excessive backtracking on long inputs.
- `--state t` selects tracing stops.
- `--uid` accepts values through 4294967294 and skips processes with an unknown owner.
- `list`, `name`, and `user` keep equal sort keys in PID order and compare start times in clock ticks.
- `--output tree` preserves the requested order among roots and siblings.
- A process record no longer mixes data from processes that reuse a PID.
- Process titles keep trailing spaces.
- The `nice` column and vertical reports show the nice value. Priority filters and sorting still use kernel priority.
- `show` and `pid` include all requested sections with `--output vertical`.
- `show --network` and connection filters match sockets by inode in each process's network namespace and skip malformed rows.
- `top` and `show --perf` measure elapsed time per process, discard samples from reused PIDs, and count falling counters as zero.
- `show --perf` samples CPU and disk I/O in one wait and shows `N/A` when I/O is unavailable.
- `system` lists overlay and FUSE mounts with capacity, decodes escaped paths, and lists each mount point once.
- `system` measures rates over elapsed time, matches CPUs by number, skips missing devices, and treats counter resets as zero.
- `signal` uses a PID file descriptor when available to avoid signaling a replacement process.
- Clang builds work with libstdc++ 14. Warnings count as errors only in project code.
- Builds without tests skip GoogleTest. Test builds use an installed copy when available.
- Coverage builds instrument both libraries.

### Added

- Long options accept `--option=VALUE` as well as a separate value.
- `--help` groups options by command and shows `--children`, `--perf [ms]`, both forms of `--network`, and `summary [--output json]`.
- `list`, `name`, and `user` support tree output.
- `--name-regex` and `--cmdline-regex` filter by regular expression.
- `--field` prints a raw column without a header or quoting. Text can contain line breaks. Use `--output ndjson` for one record per process.
- `show` and `pid` can display CPU affinity with `--affinity`.
- `top` ranks filtered processes by CPU, disk I/O, or resident memory and accepts a row limit with `--count`.
- `system` reports rates for context switches, interrupts, and process and thread creation.
- `system` and `top` support continuous text reports with `--watch` or a single JSON report with `--output json`.
- `summary` counts readable processes and threads and sums resident and virtual memory. The RSS sum can count shared pages several times.
- `signal` accepts additional names including `URG`, `XCPU`, `XFSZ`, `VTALRM`, `PROF`, `IO`, `POLL`, `PWR`, and `SYS`.

### C++ library

- `ProcessAnalyzer` reads the parent, children, descendants, threads, open files, sockets, environment, memory maps, resource limits, cgroups, and CPU affinity of a process.
- `ProcessAnalyzer` reads system information, memory, load, CPU, disk, network, and activity counters, mounted filesystems, and rates over a given time.
- `streamPids()`, `streamProcesses()`, and `streamQueryProcesses()` return processes through `std::generator`.
- Utility functions return `Result<T>` (`std::expected`) instead of `std::optional` or out-parameters.
- `SystemActivityStats::interruptsByNumber` replaces `interruptsPerCpu`. The vector is indexed by interrupt number.
- `DiskIoDeviceStats` adds `ioInProgress` and reads `ioProgressMs` and `ioWeightedTimeMs` from the correct fields.
- `utils/path.h` no longer declares `createSymlink()`, `readSymlink()`, or `isSymlink()`. Include `utils/filesystem_operations.h` for the first two and `utils/filesystem_attributes.h` for `isSymlink()`.
- `ProcessInfo` separates `nice` from `priority` and adds `uidKnown`, `ioAvailable`, and `startTimeKnown`. `ProcessDiskIoUsage` also has `ioAvailable`.
- [`getProcessUsage()`](api-reference.md#process-performance-metrics) returns `ProcessUsage` records for several PIDs in one wait. `ProcessUsageMode` selects CPU, disk I/O, or both.
- `ProcessFilter::pidFilter` limits `queryProcesses()` and `streamQueryProcesses()` to a single PID.
- `streamQueryProcesses()` takes its filter by value so a saved generator can outlive the original filter.
- `getPids()` and `getProcessThreads()` return results in ID order and report directory access errors.
- `getParentProcess()` recognizes PID 1 as a parent. `getAllDescendantProcesses()` returns descendants once each, level by level.
- `getNetworkConnections()` reports socket table and descriptor read errors. Connection filters skip unreadable processes.
- `getProcessOpenFileDetails()` identifies deleted files by their open descriptors.
- `getProcessEnvironment()` returns a vector of `KEY=VALUE` strings.
- Process control uses `sendSignal()`, `setProcessPriority()`, and `setProcessCpuAffinity()`.
- The CLI library exposes `runCommand()`, `compileFilterRegex()`, and `escapeForTerminal()`. `ParsedArguments::uidFilter` now holds an optional unsigned 32-bit UID.
- Utilities add `readTextFileAt()`, `hasEmbeddedNul()`, and `ScopedFd`.
- `traverseDirectory()` handles dangling links and avoids cycles. `TraversalControl` now uses an 8-bit underlying type.
- `moveFile()` preserves the destination if a copy across filesystems fails.
- `createTemporaryFile()` and `createTemporaryDirectory()` create private entries and reject slashes and NUL bytes in name parts.
- `executeCommand()` captures output without temporary files.
- Utility errors in `Result<T>` (`std::expected`) compare equal to their `std::errc` equivalents.

## [0.1.0] - 2026-02-08

### Added
- Initial release of `processAnalyzer`.
- Feature: List all running processes.
- Feature: Get detailed information for a specific process.
- Feature: Filter processes by name and user.
- Feature: Sort processes by various fields.
- Feature: Customizable output columns and formats (CSV, JSON).
- Feature: Utility library for file system, string, and numeric operations.
- Added unit tests for core functionalities.
- Added comprehensive documentation.
