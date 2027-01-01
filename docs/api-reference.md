# API Reference

Process snapshots and queries are **best effort**. The analyzer reads processes one at a time, so records can reflect different instants. It leaves out processes that disappear or become inaccessible before it can read their details. An exited process can remain visible as a zombie until its parent collects it. A record can be partial. Check `uidKnown` for the owner, `swapKnown` for `swapKB`, `ioAvailable` for I/O counters, and `startTimeKnown` for the Unix start time and elapsed time. See [Error Handling](#error-handling) for a scan that fails.

-   [`include/analyzer/core.h`](../include/analyzer/core.h): Defines the main `ProcessAnalyzer` class.
-   [`include/analyzer/process_model.h`](../include/analyzer/process_model.h): Defines data structures related to individual processes (`ProcessInfo`, `ThreadInfo`, `ProcessFilter`, etc.).
-   [`include/analyzer/system_model.h`](../include/analyzer/system_model.h): Defines data structures for system-wide metrics (`SystemMemoryInfo`, `SystemCpuStats`, etc.).
-   [`include/analyzer/network_model.h`](../include/analyzer/network_model.h): Defines data structures for network information (`NetworkConnection`, etc.).
-   [`include/utils/`](../include/utils/) defines `Result` and the error codes in `utils/types.h`. Its other helpers exist for the program itself and can change in any version.

Everything is in the namespace `process_analyzer`. This page leaves it out: `ProcessAnalyzer` stands for `process_analyzer::ProcessAnalyzer`, and `utils::Result` for `process_analyzer::utils::Result`.

The headers in [`include/cli/`](../include/cli/) belong to the command-line program and can change without notice. See [Compatibility](compatibility.md) for what stays stable in 1.x.

---

## `ProcessAnalyzer` Class

Include `analyzer/core.h` to use `ProcessAnalyzer`.

```cpp
process_analyzer::ProcessAnalyzer analyzer;
```

-   `ProcessAnalyzer()` reads `/proc`, and `explicit ProcessAnalyzer(std::filesystem::path procPath)` another proc directory. It follows links in that directory, so pass only a trusted path. Even for a saved tree, user names come from the caller's account database, and `elapsedSeconds` runs until now.
-   `const std::filesystem::path& getProcPath() const` returns the configured proc directory.

Several threads may call any `const` function of one analyzer at the same time. Functions that return a `Result` still let `std::bad_alloc` and the exceptions of your own predicate or regular expression through.

### Core Process Information

Process and thread numbers are read as whole decimal fields regardless of the global locale. An invalid or out-of-range number in a required `stat` field gives `analyzerParsingError`. Invalid memory and thread counts in `status` leave the `stat` values in place. `swapKB` comes only from `status`. It counts private memory in swap, not shared memory, and is 0 for kernel threads and zombies, which have no line for it. An invalid owner, swap size or I/O counter leaves `uidKnown`, `swapKnown` or `ioAvailable` false.

`ProcessInfo::name` is the name of the main thread. Linux cuts it to 15 bytes, except for kernel threads, so look for a longer program name with `executablePathContains`, or with `cmdlineContains` for a script, whose executable is the interpreter. `state` is the state letter of the main thread as in `ps`, such as `R`, `S`, `D`, `T`, `t` or `Z`, and `stateFilter` takes the same letter in the same case.

`ProcessInfo::cmdline` holds at most the first 128 KiB of the command line, like `ps`. It drops all trailing NUL bytes and replaces each remaining NUL with one space. It preserves existing spaces, including trailing ones. It is empty for a process without a command line and also when `cmdline` cannot be read. Filtering and sorting by command line use this same text.

-   `utils::Result<std::vector<int>> getPids() const` lists positive PIDs in ascending order.
-   `utils::Result<ProcessInfo> getProcessDetails(int pid) const` reads the process again on every call. `nice` is its nice value, `priority` is its kernel priority, and `pid` together with `startTimeTicks` identifies a process within one boot and the same PID and time namespaces. With a readable proc directory, a missing process, one without a `stat` file, or a thread ID that differs from the process ID gives `analyzerProcessNotFound` (`std::errc::no_such_process`), whereas a query with `pidFilter` succeeds with an empty list.
-   `utils::Result<std::vector<ProcessInfo>> snapshot() const` collects the PID list, reads each process in ascending PID order, and keeps the records in memory; the library writes no JSON.

### Process Hierarchy and Relationships
-   `utils::Result<ProcessInfo> getParentProcess(int pid) const` looks up the parent, including PID `1`. A parent PID of `0` gives `analyzerProcessNotFound`.
-   `utils::Result<std::vector<ProcessInfo>> getChildProcesses(int pid) const` reads each process once and returns the immediate children in ascending PID order.
-   `utils::Result<std::vector<ProcessInfo>> getAllDescendantProcesses(int pid) const` finds the descendants through the `stat` files of all processes and then reads their records. A process that left the tree in between is not included, nor is a child that started before its parent, because it belongs to a former process with that PID. The records come breadth first, with siblings in PID order. The result excludes the root and duplicate PIDs.

With a readable proc directory, both child and descendant lookups return an empty list for an absent root process and `analyzerPermissionDenied` for denied access to it.

### Detailed Process Context

Each call for threads, environment, memory maps, resource limits, cgroups or CPU affinity reads files through one open process directory. If a read fails because the process disappeared, the call returns `analyzerProcessNotFound`. Denied access to the process directory gives `analyzerPermissionDenied`, and to a file in it, such as the `environ` of another user's process, `permissionDenied`. Both equal `std::errc::permission_denied`. A missing file such as `cgroup` gives `fileNotFound` while the process's `stat` file is readable.

-   `utils::Result<std::vector<ThreadInfo>> getProcessThreads(int pid) const` lists threads in ascending thread ID order. It skips threads that exit before their `stat` file can be read and returns any other read error. An empty list gives `analyzerProcessNotFound`. Denied access to the task directory gives `analyzerPermissionDenied`.
-   `utils::Result<std::vector<std::string>> getProcessEnvironment(int pid) const` reads `/proc/<pid>/environ` as a vector of `KEY=VALUE` strings. These are the variables that the program was started with. A zombie has an empty environment.
-   `utils::Result<std::vector<MemoryMapInfo>> getProcessMemoryMaps(int pid) const` lists the process's memory mappings.
-   `utils::Result<ResourceLimitInfo> getProcessResourceLimits(int pid) const` reads soft and hard limits such as maximum open files and stack size.
-   `utils::Result<CgroupInfo> getProcessCgroupInfo(int pid) const` lists cgroup memberships.
-   `utils::Result<std::vector<OpenFileDescriptorInfo>> getProcessOpenFileDetails(int pid) const` lists open descriptors and their link targets. The type (`file`, `device`, `pipe`, `socket`, `anonInode`, `other`) describes the open file itself. A deleted file is still a `file` and a Unix socket opened with `O_PATH` is a `socket`. In a saved tree, it describes what the link points to on this computer. `sizeBytes` is the length of a regular file. It is empty for every other type, for a namespace such as `net:[4026531840]`, and in a saved tree, where the link can lead to another file. On a network mount it can be missing or out of date, because the call does not wait for the server. A descriptor closed during the call is left out. An unreadable link has type `unknown`. A file on a network mount whose server is gone does not block the call. Directory access errors include `analyzerPermissionDenied` and `analyzerProcessNotFound`.
-   `utils::Result<std::vector<NetworkConnection>> getNetworkConnections(int pid) const` reports only TCP and UDP sockets over IPv4 and IPv6. It matches socket descriptors against `/proc/<pid>/net` in the process's network namespace, then those without a match against the caller's namespace, from which another program can have passed a socket on. Each match appears once, for each namespace in table order (TCP, TCP6, UDP, UDP6) and row order within each table. A process with no sockets returns an empty list without reading the tables. Missing IPv6 tables are skipped. Other table read errors are returned to the caller.

### Process Performance Metrics

-   `utils::Result<std::vector<ProcessUsage>> getProcessUsage(const std::vector<int>& pids, std::chrono::milliseconds duration, ProcessUsageMode mode = ProcessUsageMode::cpuAndIo) const` scans the requested PIDs twice with one wait between scans. It reads nothing for an empty list. Otherwise it starts with `getPids()`, returns any error from that call and skips IDs absent from the list, including non-leader thread IDs. If the first scan finds no readable records, it returns an empty list without the wait. Results follow input order. Each record contains `pid`, `startTimeTicks`, `cpuPercentage`, `readBytesPerSec`, `writeBytesPerSec` and `ioAvailable`. `ProcessUsageMode::cpu` skips the I/O reads, so `ioAvailable` is false and both rates are zero. `ProcessUsageMode::diskIo` skips the CPU calculation, so `cpuPercentage` is always zero.

Both `stat` reads must succeed and agree on PID and start ticks. A live process with an unreadable record can be missing. A zombie can still appear in the results until its parent collects it.

`cpuPercentage` is a percentage of one CPU, never below 0 and with no upper limit: 100 means one CPU was busy the whole time, and four busy threads show 400. By contrast, `getSystemCpuUsage()` reports 0–100% of the whole machine and `getPerCpuUsage()` reports 0–100% of each CPU, so on a machine with N CPUs a process at N × 100% matches 100% total system CPU.

For each process, the analyzer records the time on a monotonic clock just after each read of `/proc/<pid>/stat` and `/proc/<pid>/io`. CPU usage is the increase in user and kernel ticks divided by the seconds between the two `stat` reads and clock ticks per second. It does not read `/proc/stat`, so it still works when that file is hidden.

Read and write rates are the increases in bytes divided by the seconds between the two `io` reads. When a parent collects an exited child's status, the kernel adds the child's I/O to the parent's counters, so the parent's rates can jump. A falling counter contributes zero, as does a zero-length interval. If either read of `/proc/<pid>/io` fails, `ioAvailable` is false and both rates are zero placeholders.

### Process Control & Manipulation
The three control calls can change real processes even with a mock proc tree and may require elevated privileges. They take the process ID (the main thread's ID) and return `analyzerProcessNotFound` for other thread IDs. They return `invalidArgument` if the PID is below 1 or `self/status` is missing or does not match the caller's PID and namespace. Kernel errors other than a missing process, denied access or an invalid argument keep their system code.

-   `utils::Result<void> sendSignal(int pid, int signal) const` sends a signal to a process. It uses a PID file descriptor to guard against PID reuse, and sends by PID only if `pidfd_open` is unavailable (`ENOSYS`) or blocked (`EPERM`). An invalid signal number gives `invalidArgument`.
-   `utils::Result<void> setProcessNiceValue(int pid, int niceValue) const` sets the nice value of the process's main thread.
-   `utils::Result<CpuSet> getProcessCpuAffinity(int pid) const` reads the main thread's logical CPU IDs from `/proc/<pid>/status`. The list can also hold CPUs that are switched off or missing, because many virtual machines have room for more CPUs than they have. `sched_getaffinity()` leaves them out.
-   `utils::Result<void> setProcessCpuAffinity(int pid, const CpuSet& affinity) const` sets the main thread's CPU affinity. Supply at least one logical CPU ID, each in the range `[0, CPU_SETSIZE)`. Any other list, or one without a usable CPU, gives `invalidArgument`. The kernel leaves out CPUs that it has no room for or that are not allowed. Use `getProcessCpuAffinity` to read the resulting set.

`setProcessNiceValue` and `setProcessCpuAffinity` hand the bare PID to the kernel. If the process ends right between the check and the change and its PID is reused, the new process is changed.

### System-wide Information & Statistics
-   `utils::Result<SystemInfo> getSystemInfo() const` reads uptime, kernel version, hostname and OS name. `kernelVersion` is the first line of `/proc/version`. `hostname` is empty if `/proc/sys/kernel/hostname` cannot be read. Without a readable `etc/os-release` in the proc tree, the OS name comes from `/etc/os-release`.
-   `utils::Result<long long> getSystemBootTimeUnix() const` returns the system boot time in Unix seconds.
-   `static utils::Result<long> getSystemClockTicksPerSecond()` returns the number of clock ticks per second (`USER_HZ`).
-   `utils::Result<SystemMemoryInfo> getSystemMemoryInfo() const` reads memory and swap counters from `/proc/meminfo` in kB. A missing or zero `MemTotal` gives `analyzerParsingError`.
-   `utils::Result<SystemLoadAverage> getSystemLoadAverage() const` reads the load averages over 1, 5 and 15 minutes.
-   `utils::Result<std::vector<MountPointInfo>> getSystemDiskUsage() const` reads mount sources, mount points and filesystem types from `mounts` in the selected proc tree. It accepts an empty mount source and decodes octal escapes in all three fields. Only the last entry for each mount point counts, even if its type is excluded. The analyzer excludes `tmpfs`, `squashfs`, and kernel virtual/pseudo filesystems (`proc`, `sysfs`, `devtmpfs`, `cgroup`, `cgroup2`, `devpts`, `hugetlbfs`, `mqueue`, `debugfs`, `tracefs`, `securityfs`, `pstore`, `bpf`, `autofs`, `fusectl`, `efivarfs`, `configfs`, `binfmt_misc`, `ramfs`). It includes `overlay` and FUSE filesystems (`fuse`, `fuseblk`, `fuse.*`). Even for a saved tree, `statvfs()` measures space at each path in the caller's live mount namespace. Entries where it fails or reports zero capacity are skipped. An unresponsive network mount can still block `statvfs()`, as with `df`.
-   `utils::Result<std::vector<DiskIoDeviceStats>> getSystemDiskIoStats() const` reads `/proc/diskstats` for each block device. Read and write counts accumulate from device creation until reset. A sector has 512 bytes. `ioInProgress` counts operations currently in progress. A disk, its partitions and the mapped devices on them are separate records that count the same transfers, so do not add records together.
-   `utils::Result<std::vector<NetworkInterfaceStats>> getNetworkInterfaceStats() const` reads per-interface counters from `/proc/net/dev` and returns any file read error. The counters accumulate from interface creation until reset.
-   `utils::Result<SystemActivityStats> getSystemActivityStats() const` reads interrupts, context switches and the number of processes and threads created since boot.
-   `utils::Result<SystemCpuStats> getSystemCpuStats() const` reads aggregate CPU time counters (user, nice, system, idle, iowait, irq, softirq, steal, guest, guestNice) in clock ticks from the first `cpu` line in `/proc/stat`. The kernel counts `guest` in `user` too, and `guestNice` in `nice`.

Disk and network interface statistics use decimal counters regardless of the global locale. A malformed data row in `/proc/diskstats` or `/proc/net/dev` makes the corresponding call return `analyzerParsingError` for the whole table.

### System Performance Metrics
Each function reads its counters, sleeps for `duration` and reads them again. Rates are per second of the time that really passed between the two reads. A counter that fell counts as 0, and a CPU, interface or device that is missing from one of the two reads is left out. CPUs are matched by number, interfaces and devices by name.

-   `utils::Result<SystemCpuUsage> getSystemCpuUsage(std::chrono::milliseconds duration) const` reports aggregate CPU usage in `cpuPercentage`, from 0 to 100. Only `idle` and `iowait` are idle time, so `steal` counts as used. `ioWaitPercentage` and `stealPercentage` hold the shares of these two.
-   `utils::Result<PerCpuUsage> getPerCpuUsage(std::chrono::milliseconds duration) const` reports one `SingleCpuUsage{cpuId, cpuPercentage}` per logical CPU in `cpuUsages`. Each percentage ranges from 0 to 100.
-   `utils::Result<std::vector<NetworkInterfaceRates>> getNetworkInterfaceRates(std::chrono::milliseconds duration) const` reports `rxBytesPerSec`, `txBytesPerSec`, `rxPacketsPerSec` and `txPacketsPerSec` for each `interfaceName`.
-   `utils::Result<std::vector<DiskIoDeviceRates>> getSystemDiskIoRates(std::chrono::milliseconds duration) const` reports `readsPerSec`, `writesPerSec`, `sectorsReadPerSec` and `sectorsWrittenPerSec` for each `deviceName`. A sector has 512 bytes. As with `getSystemDiskIoStats()`, do not add records together.
-   `utils::Result<SystemActivityRates> getSystemActivityRates(std::chrono::milliseconds duration) const` reports `contextSwitchesPerSec`, `interruptsPerSec` and `processForkRate`. The last counts both processes and threads created per second.

### Process Query & Filtering
-   `utils::Result<std::vector<ProcessInfo>> queryProcesses(const ProcessFilter& filter = {}, ProcessSortField sortBy = ProcessSortField::pid, SortOrder sortOrder = SortOrder::asc) const` collects all matching records and sorts them. Equal keys stay in ascending PID order.

`queryProcesses` and `streamQueryProcesses` require every supplied `ProcessFilter` condition to match.

| Condition | Fields |
| --- | --- |
| Process, parent, owner or state | `pidFilter`, `ppidFilter`, `uidFilter`, `userFilter`, `stateFilter` |
| Case-sensitive substring or regular expression | `nameContains`, `nameRegex`, `cmdlineContains`, `cmdlineRegex`, `executablePathContains`, `executablePathRegex`, `currentWorkingDirectoryContains`, `currentWorkingDirectoryRegex` |
| Inclusive bounds | `minThreads`, `maxThreads`, `minPriority`, `maxPriority`, `minResidentMemoryKB`, `maxResidentMemoryKB`, `minVirtualMemoryKB`, `maxVirtualMemoryKB` |
| One open descriptor target must match both supplied conditions | `openFileContains`, `openFileRegex` |
| One socket must match all supplied criteria | `networkConnectionFilter` with `localPort`, `remotePort`, `localAddressContains`, `localAddressRegex`, `remoteAddressContains`, `remoteAddressRegex`, `socketType`, `addressFamily` or `state` |
| Caller-supplied test on a `ProcessInfo` | `customPredicate` |

`userFilter` compares the whole `username` of a record, which is the account name if there is one. For a user ID, use `uidFilter`.

An unknown executable path or working directory matches no condition on that field, even an empty substring or a pattern such as `.*`.

The CLI uses `std::regex::ECMAScript | std::regex_constants::__polynomial` to avoid excessive backtracking and usually adds an anchored prefix to search all starting positions together. Back-references require the plain matcher, which can exhaust the stack on older `libstdc++`. `ProcessFilter` uses `std::regex_search` directly, so even with those flags it can retry a long search at each position. Use `^` when the match must start at the beginning.

`ProcessSortField` accepts `pid`, `ppid`, `rss`, `vmsize`, `startTime`, `cpuTime`, `name`, `executablePath`, `cmdline`, `uid`, `user`, `state`, `threads`, `cwd`, `cpuUserTime`, `cpuKernelTime`, `ioReadBytes`, `ioWriteBytes`, `priority` and `swap`. Choose `SortOrder::asc` or `SortOrder::desc`. `startTime` compares `startTimeTicks`, so it also orders processes that started in the same second. CPU times are cumulative ticks. `rss`, `vmsize` and `swap` are memory sizes in KB.

In both sort orders, unknown owners come last for `uid` and `user`, unknown sizes come last for `swap`, and unknown I/O counters come last for `ioReadBytes` and `ioWriteBytes`.

When `ProcessFilter::pidFilter` is set to a positive PID, both `queryProcesses` and `streamQueryProcesses` check access to the proc directory, look up that PID directly and apply the remaining filters. With a readable proc directory and a valid filter, a nonpositive PID, an absent process or a thread ID that differs from the process ID yields an empty result.

The open file filters search the same link targets that `getProcessOpenFileDetails` reports, including ` (deleted)`, pipes, and sockets. Substrings are case-sensitive. Both tests must pass on one target. A descriptor without a readable target cannot match. The search reads only the links and never opens or checks the status of a target. It opens `/proc/<pid>` and `/proc/<pid>/fd` itself, so a filter for these paths also finds the calling process. A connection filter can match a different descriptor.

Both query methods check the process record and `customPredicate` before searching descriptors. They skip processes that disappear or deny access and check the PID's start time again after a match. If the search runs out of file descriptors or memory, `queryProcesses` reports the error.

Set only `socketType` to match both address families, or only `addressFamily` to match both TCP and UDP. An empty `ProcessFilter::NetworkFilterCriteria` in `networkConnectionFilter` still requires at least one TCP or UDP socket. Its `state` must be one of these names in capital letters: `ESTABLISHED`, `SYN_SENT`, `SYN_RECV`, `FIN_WAIT1`, `FIN_WAIT2`, `TIME_WAIT`, `CLOSE`, `CLOSE_WAIT`, `LAST_ACK`, `LISTEN`, `CLOSING`, `UNKNOWN` or, for UDP, `UNCONN`. No connection matches any other text, such as `listen`, and no process has a connection in `TIME_WAIT`, which the kernel lists without an owner.

With `networkConnectionFilter`, both methods read only the socket tables that can hold a match for the protocol, address family, and state. They share them within a query for processes with the same `/proc/<pid>/ns/net` link target. In ascending PID order and without `pidFilter`, `streamQueryProcesses()` reads tables again that are older than 100 ms, because your code can take any time between two matches. `queryProcesses()` reads each of them once. If the link is unreadable, the tables are read for that process alone.

Both query methods evaluate filters in ascending PID order before applying the requested result order. When `customPredicate` is set to an empty function, `queryProcesses` returns `invalidArgument` and `streamQueryProcesses` throws `std::invalid_argument` when iteration begins.

### C++23 Streaming API (Generators)
Reading starts when iteration begins. Each generator owns a copy of the analyzer, so it can outlive the `ProcessAnalyzer` that created it.

Streams cannot report file or directory errors. A failed listing yields no records, and unreadable processes may be missing from the stream. Use `getPids()`, `snapshot()` or `queryProcesses()` to distinguish a failed scan from an empty result.

-   `std::generator<int> streamPids() const` collects the entire PID list in ascending order before yielding the first PID.
-   `std::generator<ProcessInfo> streamProcesses() const` collects the PID list first, then reads and yields one process at a time in ascending PID order.
-   `std::generator<ProcessInfo> streamQueryProcesses(ProcessFilter filter = {}, ProcessSortField sortBy = ProcessSortField::pid, SortOrder sortOrder = SortOrder::asc) const` owns its filter. In ascending PID order it collects the PID list and filters one record at a time. Every other order, including descending PID, uses `queryProcesses` to collect and sort all matches before the first yield. A `pidFilter` bypasses the PID list and yields at most one record.

---

## Error Handling

`utils::Result<T>` is an alias for `std::expected<T, std::error_code>`. Check for success before accessing the value. This example runs in `main()` with the `analyzer` above and `<iostream>`.

```cpp
auto result = analyzer.getProcessDetails(1);
if (!result) {
    std::cerr << "Error reading PID 1: " << result.error().message() << '\n';
    return 1;
}
std::cout << "RSS: " << result->residentMemoryKB << " KB\n";
```

Scans require permission to list the configured proc directory. A direct lookup such as `getProcessDetails(pid)` can succeed with only search permission on that directory. If the PID directory is missing, the analyzer checks the proc directory separately and reports any error opening it. A missing proc directory gives `fileNotFound`, a regular file `notADirectory`, and denied access `analyzerPermissionDenied`. Other errors keep their system code.

If reading a process fails with `std::errc::too_many_files_open`, `std::errc::too_many_files_open_in_system` or `std::errc::not_enough_memory`, queries, snapshots and usage scans stop and return that error.

The meaning of `analyzerProcessNotFound` depends on the call. In a saved tree without `<pid>/fd`, `getProcessOpenFileDetails(pid)` and `getNetworkConnections(pid)` can return it even when `getProcessDetails(pid)` succeeds.

---

## Key Data Structures

The `_model.h` headers define the process, system and network records.

*   `ProcessInfo` holds a process's PID, name, state, memory, CPU times, owner and other details.
*   `ProcessFilter` specifies the criteria for `queryProcesses` and `streamQueryProcesses`.
*   `SystemMemoryInfo` holds total, free, available, buffered and cached memory, plus total and free swap.
*   `SystemLoadAverage` holds the load averages over 1, 5 and 15 minutes.
*   `NetworkConnection` holds a socket's protocol, addresses, ports, state and inode.

---

## `utils` Namespace

See [utils.md](utils.md) for `Result`, the error codes, and the internal helpers in `process_analyzer::utils`.
