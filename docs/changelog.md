# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html); see [Compatibility](compatibility.md) for what stays stable in 1.x.

## [Unreleased]

### Added

- `--count N` for `list`, `name`, and `user` keeps the first N matches after sorting, in every output format and with `--field`.
- The column `start-ticks` gives the clock ticks from boot to the start of a process. Unlike `start-time`, it does not move when the clock is set. Together with the PID it identifies a process across reports from one boot and the same PID and time namespaces.
- `--sample MS` sets the length of the sample for `top` (default 500 ms) and `system` (default 200 ms).
- `top` and `summary` accept the connection filters, such as `--local-port` and `--net-state`.
- `--output ndjson` for `top`, `system`, and `summary` writes one JSON object per line: one for each process of a `top` ranking, one for a whole report of `system` or `summary`. With `--watch`, they write report after report, so that a script can record them over time. Each object has the time of its report as `report_time`, and so do the JSON reports of `system` and `summary`.
- `top --io` also shows the CPU share of the same sample, as `cpu_percent` in JSON and NDJSON. A `--watch` frame leaves it out when the window has no room for it beside the names or the chosen columns.
- `summary --watch [SECONDS]` repeats the counts and totals as text or NDJSON.
- `--iterations N` ends `--watch` after N reports.
- `--local-addr` and `--local-addr-regex` filter by the local address of a connection. In the C++ library these are `localAddressContains` and `localAddressRegex`.
- `--pid` takes several process IDs in `list`, `name`, `user`, `top`, and `summary`, as in `--pid 241,270`.
- `show PID --ancestors` shows the parent of a process, the parent of that one, and so on.
- `list`, `name`, and `user` accept `--columns` with `--output tree` and show the columns before the indented names.
- `--state` accepts several states, as in `--state R,D` or `-s T,t`.
- `--net-protocol` accepts pairs by socket type or address family, as in `--net-protocol tcp,tcp6`, or all four protocols.
- `--cwd` and `--cwd-regex` filter by working directory. In the C++ library these are `currentWorkingDirectoryContains` and `currentWorkingDirectoryRegex`.
- `--open-file` and `--open-file-regex` filter by the target of an open file descriptor. In the C++ library these are `openFileContains` and `openFileRegex`.
- `--subtree PID` selects a process and all its descendants in `list`, `name`, `user`, `top`, and `summary`.
- `show PID --open-files` shows the size of each regular file, also of a deleted one that still fills the disk. In the C++ library this is `sizeBytes` in `OpenFileDescriptorInfo`.
- When a search with a connection filter finds no process, a note says if a socket in the network namespace of `processAnalyzer` matches. A port in use by another user's process no longer looks free. For scripts, `summary` gives this answer as `socket_found` in JSON and NDJSON.
- The column and sort key `swap` give the private memory of a process that is in swap, as `swap_kb` in the machine formats. The vertical report shows it as `Swap Memory`. In the C++ library these are `swapKB` with `swapKnown` in `ProcessInfo`, and `ProcessSortField::swap`.

### Changed

- `summary`, `top`, and `system` follow the rule that the last `--output` counts, so `summary -o table -o json` prints JSON. An unknown format is still an error.
- Tables and the frames of `system --watch` measure text in terminal columns, so they stay aligned with wide characters such as `网`.
- On a terminal, `top --watch` shows as many of the first processes as fit in the window, and the `cmdline` column adapts to its width. With `--no-truncate-cmdline`, or when the output goes to a file or a pipe, the table stays complete.
- The rows of a process table end at their last text. Before, spaces filled the last column, so in a window of 100 to 134 columns an empty line followed every short row of `list`.
- On a terminal, `--watch` sends the codes that clear the screen together with the new report, and the messages of `system --watch` follow below it. Before, the screen was empty for a moment, which made it flicker, for example over SSH.
- When a filter chose the processes, the heading of a text report of `top` or `summary` says `filtered`, so a frame of `--watch` or a saved report does not pass for the whole machine.
- The disk table of `system` shows every size below 1 GiB in MiB. Before, any free space from 52 to 153 MiB appeared as `0.1 GiB`, for example on `/boot/efi`.
- For a frame that shows processes, `top` reads the list of processes, the boot time, and each account name only once. Only `--subtree` needs a second look at the list. `top --mem --output json` needs less memory for large results.
- Reading a saved process tree needs less memory when it holds command lines of more than 128 KiB.
- `show PID --descendants` and `getAllDescendantProcesses()` read the full records of the descendants only. This saves time and memory on machines with many processes. A child that started before its parent no longer counts, because it belongs to a former process with that PID.
- The connection filters read only the socket tables that can hold a match. As soon as they know that no socket matches, they stop going through the open files of processes. This saves time on machines with many sockets.
- When a search with `--exec-path` and `--cmdline-regex` finds nothing, the program no longer tries the pattern on processes whose path rules them out. With long command lines, this could take seconds.

### Fixed

- `system` and `getSystemInfo()` take the last `NAME` when `os-release` holds several, as a shell does that reads the file. An image that appends its own name no longer shows the one of its base.
- `system` keeps its tables aligned when a counter of a network interface or a disk has more than 14 digits, the name of a disk has more than 14 characters, or a file system has 10,000 GiB or more.
- The message for an unknown command names the commands.
- The hint after an unknown option names only options that the command accepts, and no filter that the command line already has.
- For a name or a user that begins with a dash, the message suggests `list --brief` with `--name TEXT` or `--user TEXT`, which prints the same five columns as `name` and `user`.
- `--sort-by -rss`, as `ps` writes it, gets a message that names `--sort-by rss --sort-order desc`.
- After a value such as `.5`, `--watch` and `--perf` say which numbers they accept.
- When a search such as `name 'nginx|sshd'`, `list --remote-addr example.org`, or `list --remote-addr 10.0.0.5:443` finds nothing, a note says what the filter compares and names the options for a regular expression and for a port.
- `--remote-addr` ignores case and takes a complete IPv6 address in its long form, such as `2001:DB8:0:0:0:0:0:1` for `2001:db8::1`. Before, it looked for the text as given and found neither the capitals that some routers print nor the long form that Java prints.
- A search for a connection state that no process can have, such as `--net-protocol udp --net-state listen` or `--net-state time_wait`, says so. Before, a note asked for root, which does not help.
- `show PID --affinity` and `affinity` leave out CPUs that are switched off or missing, as `taskset` does. On a virtual machine with 2 CPUs and room for 8, they named all 8, and a test failed.
- `list --output tree` and `show PID --descendants` also print a very long chain of processes in which each one started the next, as a script leaves that starts itself again and again. A chain of some 50,000 processes ended them with a segmentation fault.
- `show` and `getProcessDetails()` also treat a process as gone that ends just after they have opened its folder in `/proc`. In that rare case the answer was `File or directory not found`, and `show` ended with status 3 instead of 1.
- When `top --io` cannot read the counters of another user's process, its note names both capabilities that this takes. `CAP_SYS_PTRACE` alone is not enough.
- A search with a connection filter reports an error when it runs out of file descriptors or memory while it looks for the sockets of a process, and so does `queryProcesses()`. It left that process out before.
- When memory runs out while the library lists processes, threads, or open files, a program that uses it gets `std::bad_alloc` or an error. Before, this could end the program with `std::terminate()`. When a signal interrupts the opening of a folder, the library tries again instead of reporting an error.
- When memory runs out, the library no longer returns a part of a list as if it were complete, for example from `getProcessMemoryMaps()` or `getNetworkConnections()`, and `system --output json` no longer prints a cut JSON object with exit status 0. A program that uses the library gets `std::bad_alloc`, and the command ends with status 3.
- When its output goes to a file or a pipe, `top --watch` also prints a note that begins to apply in a later frame, such as the one about skipped processes.
- `top --watch` and `summary --watch` look up the account of `--user` for every report, so they follow one that is created or gets another number in the meantime.
- `system --watch` keeps the frame in the window when an error message takes more than one row, and shows device names beside mount points with letters such as `é`.
- On older kernels, such as Linux 7.0, `show PID --env` and `getProcessEnvironment()` report an empty environment for a zombie instead of denied access.
- A program that is compiled with `-Wextra` can name single filters, as in `ProcessFilter{.nameContains = "bash"}`, without a warning for every other member.
- On 32-bit systems with glibc 2.34 or newer, `formatTimestamp()` accepts times before December 1901 and after January 2038.
- JSON and NDJSON also write the control characters U+007F to U+009F and the line ends U+2028 and U+2029 as escapes. Some terminals obey such control characters, and functions such as `splitlines()` in Python split an NDJSON record at U+0085, U+2028, and U+2029. Text reports escape U+2028 and U+2029 as well.
- In a narrow window, `system --watch` shortens a long heading and keeps the number of hidden lines behind it.
- In a short window, such as half of a split terminal, `system --watch` shows the first sections with values. Before, many or even all headings had no value there.
- With GCC 16, a build with `-O1` or `-O2`, such as one with `-DCMAKE_BUILD_TYPE=RelWithDebInfo`, no longer stops at a warning.

## [1.0.0] - 2026-12-29

The first stable version. [Compatibility](compatibility.md) says what stays the same in all 1.x versions. Scripts and programs written for an alpha version need the changes in these tables.

### Moving from an alpha version

Command line:

| 1.0.0-alpha.2 | 1.0.0 |
| --- | --- |
| Exit status 0 for a search that finds nothing, 1 for a PID that does not exist | 1 for both, like `pgrep` |
| Exit status 1 for a wrong command line | 2 |
| Exit status 1 for any other failure | 3 |
| `list --network 8080`, also with `name` and `user` | `list --local-port 8080` |
| A filter given twice, of which only the last one counted | Give each filter once |
| A name or user that begins with a dash: `name -x`, `user -x` | `list --brief --name -x`, `list --brief --user -x` |
| CPU usage in `top` and `show --perf` as a share of the whole machine, 100 at most | Share of one CPU, as in `ps`: a process with four busy threads shows 400 |

JSON, NDJSON, and CSV (`--columns`, `--field`, and `--sort-by` keep their names):

| 1.0.0-alpha.2 | 1.0.0 |
| --- | --- |
| `rss`, `vm` | `rss_kb`, `vm_kb` |
| `start-time`: `2026-12-28 23:23:00` | `start_time`: `2026-12-28T23:23:00Z`, also with `--field start-time` |
| `elapsed-time`: `1d 2h 3m 4s` | `elapsed_time_seconds`: `93784`, also with `--field elapsed-time` |
| `cpu-time`, `cpu-user-time`, `cpu-kernel-time` in clock ticks | `cpu_time_seconds`, `cpu_user_time_seconds`, `cpu_kernel_time_seconds` in seconds, also with `--field` and in tables |
| `exec-path`, `io-read`, `io-write` | `exec_path`, `io_read_bytes`, `io_write_bytes` |
| `Unknown` for an unknown user, an empty text for an unknown program or working directory | `null` in JSON and NDJSON, `N/A` elsewhere |
| `resident_kb` in `top --mem` | `rss_kb` |
| `total_resident_kb`, `total_virtual_kb` in `summary` | `total_rss_kb`, `total_vm_kb` |
| `device` in the `disk_usage` of `system` | `mount_source` |

C++ library:

| 1.0.0-alpha.2 | 1.0.0 |
| --- | --- |
| `ProcessAnalyzer`, `ProcessInfo`, ... and `utils::Result` | The same names in the namespace `process_analyzer` |
| `utils::UtilsErrorCategory category` | The constructor is private. Use `const auto& category = process_analyzer::utils::utilsErrorCategory()` |
| A file in place of a directory gave `fileNotFound` on file reads or system error `ENOTDIR` on directory lookups | Both give `UtilsError::notADirectory`. Compare with `std::errc::not_a_directory` to match the new code and the old `ENOTDIR` |
| `analyzer.setProcPath(path)` | `process_analyzer::ProcessAnalyzer analyzer(path)` |
| `setProcessPriority()` | `setProcessNiceValue()` |
| `getProcessCpuUsage()`, `getAllProcessesCpuUsage()`, `getProcessDiskIoUsage()`, `getAllProcessesDiskIoUsage()` | `getProcessUsage()`, with `getPids()` for all processes. It returns `ProcessUsage` records only for PIDs with readable `stat` records and the same start time in both scans. Zombies can still appear |
| `cpuPercentage` of a process as a share of the whole machine | Share of one CPU. For the old value use `min(100.0, cpuPercentage / cpuCount)`, where `cpuCount` is the sampled machine's logical CPU count (at least 1) |
| `residentMemory`, `virtualMemory` | `residentMemoryKB`, `virtualMemoryKB` |
| `elapsedTime`, a text | `elapsedSeconds`, a number |
| `MountPointInfo::device` | `mountSource` |
| `memTotal`, `memFree`, `memAvailable`, `buffers`, `cached`, `swapTotal`, `swapFree` | `totalKB`, `freeKB`, `availableKB`, `buffersKB`, `cachedKB`, `swapTotalKB`, `swapFreeKB` |
| `protocol = "TCP"` or `"TCP6"` in a connection filter | `socketType = SocketType::tcp` with `addressFamily = AddressFamily::iPv4` or `iPv6`. Without `addressFamily`, both match |
| `environmentVariables`, `timeout`, `SocketType::raw`, `SocketType::unixSocket` | Removed, because they were never filled. `getProcessEnvironment()` reads the environment |
| `utils/filesystem_operations.h`, `utils/filesystem_attributes.h`, `utils/system.h` | `std::filesystem`, `std::getenv()`, and a process library for commands |
| Text, path, time, and file helpers such as `startsWith()`, `joinPaths()`, `format()`, `parseTimestamp()`, and `writeTextFile()` | `std::string_view`, `std::filesystem::path`, `std::format()`, `std::chrono`, and `std::ofstream`. [Utilities](utils.md) lists the helpers that are left |

### Added

- `--version` (`-V`) prints the version.
- A manual page: `man processAnalyzer`.
- A package for Arch Linux: `processanalyzer` in the [AUR](https://aur.archlinux.org/packages/processanalyzer).
- `show <pid>` works like `pid <pid>`.
- `top --columns user,cmdline` shows the chosen columns in place of the name, and `--no-truncate-cmdline` works with `top` as well.
- A Safety section in the [Usage Guide](usage.md#safety), with advice on file capabilities and `sudo` rules.
- [Compatibility](compatibility.md) names what scripts, programs, and packages can rely on. [SECURITY.md](../SECURITY.md) says how to report a security problem.
- The build guide shows how to build the tests without a network, and the test guide how to check an installed program.

### Changed

- `list`, `name`, `user`, `top`, and `summary` report an error when `/proc` shows no process at all, for example because it is not mounted.
- Every search by name, command line, or path leaves the running `processAnalyzer` itself out. Only `--cmdline` did so before.
- `summary` and `top` explain an empty result on standard error, as `list` does.
- A text option such as `--cmdline` takes the next word as its text, even if that is the name of an option.
- Errors about the command line say what to write instead: options that begin like an unknown one, the unit of a number, the word in the place of a missing value.
- Errors about a process name its PID.
- `--watch 2` starts a new frame every two seconds. The time of the sample came on top before.
- `cmdline` holds at most 128 KiB of a command line, like `ps`. A few processes with very long arguments no longer make a search use much memory.
- The disk table of `system` begins with the sizes, so that a small window cuts the names and not them. Disks below 0.05 GiB are shown in MiB.
- `system --watch` shortens its report to fit the terminal. Very short windows show only the first headings.
- Library scans need permission to list the proc directory. A direct PID lookup can succeed with search permission alone on that directory. If the PID directory is missing, the lookup checks the proc directory separately and reports any error opening it.
- `getProcessUsage()` skips non-leader threads and processes whose `stat` record disappears, becomes unreadable or shows a different start time. Zombies can still appear. A nonempty request reports errors listing the proc directory. It no longer needs `/proc/stat`.
- A stream of processes can outlive the analyzer that made it.
- `UtilsError` lost the names that no function reported any more. Compare errors by name or with `std::errc`, not by number.
- The build downloads GoogleTest by its commit, not by a tag.

### Fixed

- `signal`, `renice`, and `affinity` do nothing if the status of the process cannot be read. They acted before, for example when no file descriptor was free, although the number could belong to a thread.
- A file in place of a directory gives `notADirectory` on both file reads and directory lookups.

## [1.0.0-alpha.2] - 2026-12-29

### Added

- `system --output json` lists the errors and dropped packets of each network interface (`rx_errors`, `tx_errors`, `rx_dropped`, `tx_dropped`).
- `system --output json` lists the merged requests, times, and requests in progress of each disk (`reads_merged`, `writes_merged`, `read_time_ms`, `write_time_ms`, `ios_in_progress`, `io_time_ms`, `weighted_io_time_ms`).
- `system --output json` gives the CPU times since boot in clock ticks (`cpu_ticks`).
- `system` shows how much of the CPU time was spent waiting for disks and how much the host of a virtual machine used for others. `SystemCpuUsage` has `ioWaitPercentage` and `stealPercentage`, so a structured binding of it needs three names. Compile programs that use the library again.
- `top --io` says when it cannot read the counters of some processes.
- An empty search with `--net-protocol tcp` or `udp` says on standard error when an IPv6 socket matches.

### Changed

- `--ppid`, `--min-rss`, `--max-rss`, `--min-vm`, `--max-vm`, `--min-threads`, and `--max-threads` reject negative values.
- `user` and `--user` search by the user ID of the account, like `ps` and `pgrep`, and accept such an ID as well. A note on standard error says when there is no account with the given name, unless `--uid` is given as well.
- `toInt()`, `toLong()`, `toFloat()`, and `toDouble()` return `invalidArgument` instead of `outOfRange` when other text follows a number that is too large.
- `executeCommand()` returns the output with exit code -1 when the exit status is not available, because the program ignores `SIGCHLD` or another part of it has already collected the status. It returned an error before.
- `top` reports an error and exits with status 1 when it runs out of file descriptors or memory after the sample. It left out processes before.
- Some patterns with a lookahead need longer than in 1.0.0-alpha.1. For command lines of 11,000 characters, `java.*-Xmx|/(?![^/:]*-sources)[^ ]+\.war` took between 0.4 and 0.7 seconds.
- An installed export of the libraries no longer names the source folder. Name the installed headers with `INCLUDES DESTINATION`, as the build guide shows.
- With CMake older than 3.24, compiler warnings no longer stop the build.
- `ctest --preset default` fails when no test matches the selection, and coverage builds also measure the program itself.
- The hidden build preset `nproc` is gone. No preset works while one in your `CMakeUserPresets.json` inherits it, so let yours inherit `default`.
- `compileFilterRegex()` answers whether a text matches. The groups of its result can have other numbers than in the pattern.
- Library queries check the user, the state and the numeric limits before the regular expressions. That is much faster when few processes pass the first checks.
- When the compiler or its standard library is too old, the build names the versions that work.

### Fixed

- `list --network` and `show --network` find the sockets of a process that has a file with a path longer than 4,095 bytes open.
- A long lookahead in one alternative of a pattern no longer slows down the search for the others. Alternatives inside parentheses still share one search.
- `parseTimestamp()` checks a week number behind `%p` in languages without names for AM and PM.
- A query for one PID no longer reads the beginning of the list of all processes.
- Projects that embed the libraries can install an export of them. They can have a header `utils/types.h` of their own if they include `analyzer/core.h` before our other headers.
- `printProcessSummary()` no longer aligns to the left what the program prints after it.
- A build of the project itself without a preset is optimized: with Ninja or Make, `CMAKE_BUILD_TYPE` is `Release` unless you choose another one, such as `None` for nothing but your own compiler flags. The command for Clang in the build guide made a slow program.
- A new compiler warning no longer makes the program impossible to build: configure with `cmake --preset default --compile-no-warning-as-error` (CMake 3.24 or newer).
- The tests can be built with `CMAKE_UNITY_BUILD`.

## [1.0.0-alpha.1] - 2026-12-27

### Changed

- Commands now reject previously ignored options, name them on standard error, and exit with status 1.
- `pid`, `signal`, `renice`, and `affinity` reject `--pid` and `-p`. Supply a positive PID as the first operand.
- `signal`, `renice`, and `affinity` reject options other than help and refuse thread IDs other than the process ID. They also refuse a proc tree from another PID namespace.
- `affinity` rejects CPU numbers above 1023 and prints the CPUs the kernel actually allowed.
- `top` rejects listing options such as `--sort-by` and `--columns`.
- `top` applies its filters before the sample and measures only the processes that match.
- `top` and `system` reject `--watch` with `--output json`.
- `show` and `pid` reject inspection flags with `--field`, `--columns`, or any explicit format except `vertical`.
- `--field` conflicts with `--columns` and `--output`.
- `--columns` rejects repeated names and conflicts with tree and vertical output.
- Text filters reject another option in place of a value. Use `--name=--user` to search for the literal text `--user`.
- `name` rejects `--name`, and `user` rejects `--user` and `-u`.
- `--cmdline` and `--cmdline-regex` leave out the running `processAnalyzer` itself.
- `list`, `name`, and `user` require a port from 1 to 65535 with `--network`. Range errors for `--network`, `--watch`, and `--perf` name the option and the accepted values.
- Connection filters reject unknown values for `--net-protocol` and `--net-state`, and `--state` rejects letters that stand for no process state.
- `list`, `name`, `user`, `top`, and `summary` report an error and exit with status 1 if they cannot read the proc directory.
- Empty listings produce `[]` in JSON, just the header in CSV, and no output with NDJSON or `--field`.
- Empty listings add a note on standard error if the name was longer than the 15 bytes Linux keeps, or if a filter for executable paths or connections had to skip processes that only root can inspect.
- JSON and NDJSON replace invalid UTF-8 bytes with U+FFFD.
- The `nice` value is a number in JSON and NDJSON.
- A one-column CSV quotes an empty field as `""`.
- Human-readable reports escape control characters and invalid UTF-8 bytes in process text and paths. Each byte of a Unicode text direction control appears as `\xNN`.
- Tables separate columns, keep numbers intact, and truncate text only between characters. The `uid` column is 10 characters wide and `system` uses 15 characters for interface names.
- Tables and vertical reports label start times as UTC.
- Unknown UIDs, start times, elapsed times, and unreadable I/O counters appear as `N/A` in text and `null` in JSON and NDJSON.
- `show` and `pid` report failed sections on standard error, print the other sections, and exit with status 1 if any requested section fails. A process that ended meanwhile gives `Process not found`.
- `show --threads` includes thread state and CPU ticks.
- `show --descendants` indents the names as a tree and lists the process itself first.
- `show --network` prints local and remote ports and widens the columns to fit IPv6 addresses.
- UDP sockets show `ESTABLISHED` or `UNCONN`.
- Sorted process lists put unknown values last in both directions for `uid`, `user`, `io-read`, and `io-write`. `top --io` also puts unreadable counters last and shows `N/A` in the table or `null` in JSON.
- `system` names unreadable sections on standard error and exits with status 1 if all sections fail.
- `system` collects all sections before printing the report and samples rates in sequence when sampling threads cannot start.
- `top --watch` and `system --watch` clear the terminal after sampling, just before printing the next report, and separate reports with a blank line when redirected.
- Commands report failed output writes and exit with status 1, including for `--help` and during `--watch`. A closed pipe can end the command with `SIGPIPE` before it reports the error.
- `signal` reports that the process exists and can be signaled after a successful signal 0 probe.
- `renice` and `affinity` identify the main thread as the target.
- The default preset builds in Release mode and requires CMake 3.21 or newer.
- The top-level build installs only the executable. Projects using `add_subdirectory()` get only the library targets.
- The license changed from GPL-3.0-only to GPL-3.0-or-later.

### Removed

- `--config-file` and `ParsedArguments::configFilePath`. The CLI never read the file.
- `cpu` and `mem-perc` for `--columns` and `--sort-by`, plus the `mem` sort alias.
- `utils.h` and CamelCase header names. Use `utils/core.h` and lowercase paths such as `analyzer/process_model.h`. The file system helpers of `utils/File.h` are in `utils/filesystem_attributes.h` and `utils/filesystem_operations.h`.
- `ProcessSignal` and `setProcessNiceness()`. Use integer signal numbers and `setProcessPriority()`.
- Static `sendSignal()`, `setProcessCpuAffinity()`, and `getSystemBootTimeUnix(path)`. Call them on an instance, as in `ProcessAnalyzer(path).getSystemBootTimeUnix()`.
- `cpuUsage` and `memoryPercentage` in `ProcessInfo` and `ProcessSortField`, and the corresponding limits in `ProcessFilter`.
- `name` in `ProcessCpuUsage` and `ProcessDiskIoUsage`. Disk rate fields now end in `PerSec` instead of `PerSecond` and are `long long` instead of `double`.
- `SocketType::UNIX` became `SocketType::unixSocket`. `OpenFileType` values now start with a lowercase letter.
- The file helpers `readLines()`, `writeBinaryFile()`, `appendToBinaryFile()`, `writeTextFileAtomic()`, and `writeBinaryFileAtomic()`.
- `utils::tryParse()` and `utils::default_radix`. For integers, use `utils::parseInteger()` and `utils::defaultRadix`.

### Fixed

- `list`, `name`, `user`, `top`, and `summary` apply `--pid` together with the other filters. A thread ID other than the process ID matches no process and is refused by `show` and `pid`. `top --mem --pid <pid>` reads only the requested process record.
- `name` and `--name` ignore ASCII case.
- Filters for executable paths no longer match processes without a known path, such as kernel threads.
- Regular expression filters honor anchors in lookaheads. Patterns without back-references or lookaheads avoid excessive backtracking on long inputs.
- `--state t` selects tracing stops.
- `--uid` accepts values through 4294967294 and skips processes with an unknown owner.
- `list`, `name`, `user`, and `top` keep equal sort keys in PID order. Start time sorts compare clock ticks.
- `--output tree` preserves the requested order among roots and siblings.
- A process record no longer mixes data from processes that reuse a PID.
- Process titles keep trailing spaces. Command lines drop all trailing NUL bytes, including the separator for an empty final argument.
- The `nice` column and vertical reports show the nice value. Priority filters and sorting still use kernel priority.
- `show` and `pid` include all requested sections with `--output vertical`.
- `show --network` and connection filters match sockets by inode in each process's network namespace, then in the caller's, and skip malformed rows. Filters count sockets only for the process whose record was read.
- `top` and `show --perf` time CPU and disk I/O samples between their own pairs of reads, discard samples from reused PIDs, and count falling counters as zero.
- `show --perf` samples CPU and disk I/O in one wait and shows `N/A` when I/O is unavailable.
- `system` lists overlay and FUSE mounts with capacity, separates mount fields at single spaces, decodes escaped paths, and lists each mount point once. A 32-bit build also lists disks over 16 TiB.
- `system` measures rates over elapsed time, matches CPUs by number, skips missing devices, and treats counter resets as zero. Its rates in JSON can have a fraction.
- `signal` uses a PID file descriptor and falls back to signaling by PID only if `pidfd_open` returns `ENOSYS` or `EPERM`.
- Clang builds work with libstdc++ 14. The top-level build treats warnings as errors only in project code, skips a `clang-tidy` older than 19, and honors a supplied `CMAKE_CXX_CLANG_TIDY`.
- Builds without tests skip GoogleTest. Test builds accept an installed GoogleTest package only if it declares a compatible version of 1.14 or newer.
- Coverage builds instrument both libraries and use the `gcov` or `llvm-cov` that matches the compiler when available.

### Added

- Long options accept `--option=VALUE` as well as a separate value.
- `--help` groups options by command and shows `--children`, `--perf [ms]`, both forms of `--network`, and `summary [--output json]`.
- `list`, `name`, and `user` support tree output.
- New filters look at the command line, executable path, numeric user ID, memory, thread count, priority, and the remote port, remote address, protocol, and state of connections. `--name-regex`, `--cmdline-regex`, `--exec-path-regex`, and `--remote-addr-regex` take regular expressions.
- `--field` prints a raw column without a header or quoting. Text can contain line breaks. Use `--output ndjson` for one record per process.
- `--columns` and `--field` now accept `cpu-time`, `cpu-user-time`, `cpu-kernel-time`, `io-read`, `io-write`, and `priority`.
- `show` and `pid` accept `--descendants`, `--env`, `--maps`, `--limits`, `--cgroup`, `--affinity`, and `--perf`.
- `top` ranks filtered processes by CPU, disk I/O, or resident memory and accepts a row limit with `--count`.
- `system` reports rates for context switches, interrupts, and process and thread creation. Its disk table shows the space available to ordinary users next to the free space and stays aligned with long mount points.
- `system` and `top` support continuous text reports with `--watch` or a single JSON report with `--output json`.
- `summary` counts readable processes and threads and sums resident and virtual memory. The RSS sum can count shared pages several times. It accepts the same filters as `top`.
- `signal` accepts additional names including `URG`, `XCPU`, `XFSZ`, `VTALRM`, `PROF`, `IO`, `POLL`, `PWR`, and `SYS`.

### C++ library

- `ProcessAnalyzer` reads the parent, children, descendants, threads, open files, sockets, environment, memory maps, resource limits, cgroups, and CPU affinity of a process.
- `ProcessAnalyzer` reads system information, memory, load, CPU, disk, network, and activity counters, mounted filesystems, and rates over a given time.
- `streamPids()` yields integer process IDs. `streamProcesses()` and `streamQueryProcesses()` yield `ProcessInfo` records.
- Utility functions return `Result<T>` (`std::expected`) instead of `std::optional` or out-parameters. Only `parseInteger()` returns `std::optional`.
- `readTextFile()`, `readBinaryFile()`, `writeTextFile()`, `appendToFile()` and `listDirectory()` return the cause of a failure, such as `permissionDenied`, `notADirectory` or a system code, where they returned `ioError`. `readBinaryFile()` reads a pipe to its end instead of failing. `writeTextFile()` and `appendToFile()` no longer report success when the disk is full.
- `SystemActivityStats::interruptsByNumber` replaces `interruptsPerCpu`. The vector is indexed by interrupt number.
- `DiskIoDeviceStats` adds `ioInProgress` and reads `ioProgressMs` and `ioWeightedTimeMs` from the correct fields.
- `utils/path.h` no longer declares `createSymlink()`, `readSymlink()`, or `isSymlink()`. Include `utils/filesystem_operations.h` for the first two and `utils/filesystem_attributes.h` for `isSymlink()`.
- `ProcessInfo` separates `nice` from `priority` and adds `uidKnown`, `ioAvailable`, and `startTimeKnown`. `ProcessDiskIoUsage` also has `ioAvailable`.
- [`getProcessUsage()`](api-reference.md#process-performance-metrics) returns `ProcessUsage` records for several PIDs in one wait. `ProcessUsageMode` selects CPU, disk I/O, or both.
- `ProcessFilter::pidFilter` limits `queryProcesses()` and `streamQueryProcesses()` to a single PID. A thread ID other than the process ID yields no matches.
- `streamQueryProcesses()` takes its filter by value so a saved generator can outlive the original filter.
- `getPids()` returns PIDs in order. `getPids()`, `getChildProcesses()`, and `getAllDescendantProcesses()` report an unreadable proc directory with `fileNotFound` for a missing directory, `analyzerPermissionDenied` for denied access, or the original system code for other errors.
- `getProcessThreads()` returns threads in ID order, skips threads that exit before their record is read, and fails on other read errors or invalid counter fields. If no threads remain, it returns `analyzerProcessNotFound`.
- `queryProcesses()`, `snapshot()`, and process usage scans stop and return the system error when a process read runs out of file descriptors or memory.
- `getParentProcess()` recognizes PID 1 as a parent. `getAllDescendantProcesses()` returns descendants once each, level by level.
- `getNetworkConnections()` reports socket table and descriptor read errors. Connection filters skip unreadable processes.
- `getProcessOpenFileDetails()` classifies deleted regular files as `file`, named pipes as `pipe`, and sockets opened with `O_PATH` as `socket`. It skips descriptors that are gone when checked and omits its own directory handle when listing the calling process. It does not wait for a network mount whose server is gone.
- `getProcessEnvironment()` returns a vector of `KEY=VALUE` strings, empty for zombies.
- `getProcessDetails()`, `sendSignal()`, `setProcessPriority()`, and `setProcessCpuAffinity()` return `analyzerProcessNotFound` for thread IDs other than the process ID. Control operations that fail with `EINVAL` return `invalidArgument`.
- `getSystemMemoryInfo()` returns `analyzerParsingError` if `MemTotal` is missing or zero.
- `getSystemDiskIoStats()` and `getNetworkInterfaceStats()` return `analyzerParsingError` on a malformed counter row.
- The CLI library exposes `runCommand()`, `compileFilterRegex()`, and `escapeForTerminal()`. `ParsedArguments::uidFilter` now holds an optional unsigned 32-bit UID.
- Utilities add `readTextFileAt()`, `hasEmbeddedNul()`, and `ScopedFd`.
- `traverseDirectory()` handles dangling links and avoids cycles. Without `followSymlinks`, it passes a link to a directory as a file, so a walk with `includeFiles = false` leaves it out. `TraversalControl` now uses an 8-bit underlying type.
- `moveFile()` refuses to move anything onto itself or onto another name of the same file, and a symbolic link onto its target. It can replace a symbolic link with its target file. Across filesystems it moves a symbolic link itself and replaces the destination. Before, it copied the content of the target into it. A failed copy across filesystems preserves the destination. A detected change to the source file during the copy returns `std::errc::device_or_resource_busy`.
- `copyFile()`, `moveFile()`, and `createSymlink()` reject an empty destination, a trailing slash, or a final `.` or `..`, including when renaming directories.
- `remove()` removes a symbolic link itself, even if its target is missing or a directory with content. It refuses `/` and paths ending in `.` or `..`. A trailing slash is valid only for directories and symbolic links, and the target of such a link stays intact.
- Path utilities that return `Result<T>` reject embedded NUL bytes with `invalidArgument`.
- `isFile()`, `isDirectory()`, and `isSymlink()` return `false` for a path below a regular file.
- `isReadable()`, `isWritable()`, and `isExecutable()` tell what the calling user may do. Before, they told whether anyone had the permission. They return `Result<bool>` instead of `bool`, so check the value too: `if (isReadable(path))` is also true for a file that you may not read.
- `makeRelative()` treats paths with a leading `./` the same as paths without it, even when the paths do not exist.
- `createTemporaryFile()` and `createTemporaryDirectory()` create private entries and reject slashes and NUL bytes in name parts.
- `executeCommand()` captures output without temporary files.
- `formatTimestamp()` accepts negative Unix seconds and rounds fractional seconds before 1970 down to the preceding whole second. `parseTimestamp()` accepts a month, day or hour of one digit and `UTC` for `%Z`. A format without a day means the first of the month, so the result for a time alone is one day later than before. It returns `outOfRange` for dates that `std::chrono::system_clock` cannot hold.
- Utility errors in `Result<T>` compare equal to their `std::errc` equivalents when one exists. `analyzerSystemError`, `commandExecutionError`, `commandFailed`, and `processSpawnFailure` keep their own error conditions.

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
