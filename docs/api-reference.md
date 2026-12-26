# API Reference

The `processAnalyzer` project exposes a C++ API primarily through the headers in the `include/` directory. This document provides a high-level overview of the core components and their functionalities.

For the most detailed and up-to-date information, please consult the header files directly.

-   [`include/analyzer/core.h`](../include/analyzer/core.h): Defines the main `ProcessAnalyzer` class.
-   [`include/analyzer/process_model.h`](../include/analyzer/process_model.h): Defines data structures related to individual processes (`ProcessInfo`, `ThreadInfo`, `ProcessFilter`, etc.).
-   [`include/analyzer/system_model.h`](../include/analyzer/system_model.h): Defines data structures for system-wide metrics (`SystemMemoryInfo`, `SystemCpuStats`, etc.).
-   [`include/analyzer/network_model.h`](../include/analyzer/network_model.h): Defines data structures for network information (`NetworkConnection`, etc.).
-   [`include/utils/`](../include/utils/): Contains general-purpose utility headers for tasks like string manipulation, file handling, and system interactions.

---

## `ProcessAnalyzer` Class

The `ProcessAnalyzer` class (from `analyzer/core.h`) is the central entry point for all analysis and monitoring tasks. It provides a unified interface to the underlying `/proc` filesystem data.

```cpp

ProcessAnalyzer analyzer; // Create an instance
```

### Core Process Information
-   `getPids()` returns positive process IDs in ascending order. It returns `fileNotFound` if the proc root is missing, `analyzerPermissionDenied` if access is denied, and `analyzerSystemError` for other listing failures.
-   `getProcessDetails(pid)`: Fetches a comprehensive `ProcessInfo` struct for a specific PID, containing static and quasi-static data. `nice` is the nice value, `priority` the kernel priority. Check `uidKnown`, `ioAvailable` and `startTimeKnown` before you use the owner, the I/O counters, or the start and elapsed time: they are placeholders when the flag is false.
-   `snapshot()`: Returns a `std::vector<ProcessInfo>` containing details for all running processes at a single point in time. This is useful for creating a complete system snapshot.

### Process Hierarchy and Relationships
-   `getParentProcess(pid)`: Returns the parent process details for a given PID. Only parent PID `0` is treated as having no parent (`analyzerProcessNotFound`); parent PID `1` is looked up like any other process.
-   `getChildProcesses(pid)`: Filters one snapshot for immediate child processes in ascending PID order. An absent parent returns an empty list, denied access to the parent or proc directory returns `analyzerPermissionDenied`, and individual unreadable processes are skipped.
-   `getAllDescendantProcesses(pid)`: Takes one snapshot, indexes it by parent PID, and returns descendants in breadth-first order (level by level, parents in discovery order, siblings by PID) without revisiting any PID or including the root. An absent root returns an empty list, denied access to the root or proc directory returns `analyzerPermissionDenied`, and individual unreadable processes are skipped.

### Detailed Process Context
-   `getProcessThreads(pid)` returns thread details in ascending thread ID order. It reports denied access to the task directory as `analyzerPermissionDenied`.
-   `getProcessEnvironment(pid)`: Returns the environment variables of a process as a key-value map.
-   `getProcessMemoryMaps(pid)`: Fetches the memory mapping details, useful for understanding a process's address space.
-   `getProcessResourceLimits(pid)`: Gets the `rlimit` resource limits (e.g., max open files, stack size).
-   `getProcessCgroupInfo(pid)`: Retrieves cgroup membership information, critical for containerized environments.
-   `getProcessOpenFileDetails(pid)`: Lists the open file descriptors of a process with the text of their links. The type (`file`, `device`, `pipe`, `socket`, `anonInode`, `other`) is that of the open file itself, so a deleted file is still a `file`. Returns `analyzerPermissionDenied` or `analyzerProcessNotFound` when the descriptors cannot be read; a descriptor closed during the call is left out.
-   `getNetworkConnections(pid)` matches the process's socket descriptors against the tables in its own network namespace under `/proc/<pid>/net`. It returns each socket once, in table order (TCP, TCP6, UDP, UDP6) and row order within each table. A process with no sockets returns an empty list without reading the tables. Missing IPv6 tables are skipped. Other table read errors are returned to the caller. Descriptor access errors are the same as for `getProcessOpenFileDetails(pid)`.

### Process Performance Metrics

-   `getProcessUsage(pids, duration)` takes a vector of PIDs and waits once for the requested `std::chrono::milliseconds`. It returns a vector of `ProcessUsage` records in input order, each with `pid`, `startTimeTicks`, `cpuPercentage`, `readBytesPerSec`, `writeBytesPerSec` and `ioAvailable`. The optional third argument defaults to `ProcessUsageMode::cpuAndIo`. Use `ProcessUsageMode::cpu` to skip I/O reads or `ProcessUsageMode::diskIo` to skip the system CPU count.
-   `getProcessCpuUsage(pid, duration)` and `getAllProcessesCpuUsage(duration)` return one `ProcessCpuUsage` or a vector of them.
-   `getProcessDiskIoUsage(pid, duration)` and `getAllProcessesDiskIoUsage(duration)` return one `ProcessDiskIoUsage` or a vector of them.

The two reads must agree on PID and start ticks. If a process exits or its PID is reused, the single-process calls return `analyzerProcessNotFound` and the vector calls omit it.

Each process has its own elapsed time, measured with a monotonic clock just after each read of `/proc/<pid>/stat`. CPU usage is the increase in user and kernel ticks divided by elapsed seconds, clock ticks per second and the number of `cpuN` lines in `/proc/stat` (at least one). The result is a percentage of the whole machine, limited to 0–100%.

Read and write rates use the byte increases over the same elapsed seconds. A falling counter contributes zero, as does a zero-length interval. If either read of `/proc/<pid>/io` fails, `ioAvailable` is false and both rates are zero placeholders.

### Process Control & Manipulation
*Note: These functions often require elevated privileges. The three that change a process give `invalidArgument` for a PID below 1 and for a proc path of another PID namespace.*
-   `sendSignal(pid, signal)`: Sends a signal (e.g., `SIGTERM`, `SIGKILL`) to a process. From Linux 5.3 on, a process that reuses the PID in the meantime does not get it.
-   `setProcessPriority(pid, niceValue)`: Adjusts the scheduling priority (niceness) of the process's main thread.
-   `getProcessCpuAffinity(pid)`: Returns the CPU affinity of the process's main thread as a `CpuSet` (list of CPU core IDs), parsed from `/proc/<pid>/status`.
-   `setProcessCpuAffinity(pid, affinity)`: Sets the CPU affinity of the process's main thread via `sched_setaffinity`. The list must not be empty, and every number must be below `CPU_SETSIZE`. The kernel leaves out CPUs that do not exist or are not allowed; `getProcessCpuAffinity` returns what it set.

`setProcessPriority` and `setProcessCpuAffinity` hand the bare PID to the kernel. If the process ends right between the check and the change and its PID is reused, the new process is changed.

### System-wide Information & Statistics
-   `getSystemInfo()`: Gets static system information (e.g., hostname, OS version, kernel version).
-   `getSystemBootTimeUnix()`: Returns the system boot time as a Unix timestamp.
-   `getSystemClockTicksPerSecond()`: Returns the number of clock ticks per second (`USER_HZ`), essential for interpreting certain `/proc` values.
-   `getSystemMemoryInfo()`: Retrieves system-wide memory and swap usage (total, free, available, cached).
-   `getSystemLoadAverage()`: Gets the 1, 5, and 15-minute system load averages.
-   `getSystemDiskUsage()`: Returns usage statistics for mounted filesystems parsed from `/proc/mounts`, decoding octal escape sequences (such as `\040`, `\011`, `\012`, and `\134`) in device names and mount points. When multiple entries share a mount point, only the last entry is kept (if that last entry has an excluded type, the path is omitted). Excludes `tmpfs`, `squashfs`, and kernel virtual/pseudo filesystems (`proc`, `sysfs`, `devtmpfs`, `cgroup`, `cgroup2`, `devpts`, `hugetlbfs`, `mqueue`, `debugfs`, `tracefs`, `securityfs`, `pstore`, `bpf`, `autofs`, `fusectl`, `efivarfs`, `configfs`, `binfmt_misc`, `ramfs`). `overlay` and FUSE filesystems (`fuse`, `fuseblk`, `fuse.*`) are included when `statvfs()` succeeds and reports nonzero capacity; entries where `statvfs()` fails or reports zero total size are skipped. Note that an unresponsive or dead network mount can still block `statvfs()`, as `df` does.
-   `getSystemDiskIoStats()`: Gets aggregated device-level disk I/O statistics.
-   `getNetworkInterfaceStats()`: Retrieves I/O statistics for all network interfaces.
-   `getSystemActivityStats()`: Provides system-wide statistics like context switches and total processes and threads created since boot.
-   `getSystemCpuStats()`: Returns raw aggregate CPU time counters (user, nice, system, idle, iowait, irq, softirq, steal, guest, guestNice) from the first `cpu` line in `/proc/stat`.

### System Performance Metrics
Each function reads its counters, sleeps for `duration` and reads them again. Rates are per second of the time that really passed between the two reads. A counter that fell counts as 0, and a CPU, interface or device that is missing from one of the two reads is left out.

-   `getSystemCpuUsage(duration)`: Samples `/proc/stat` before and after the given `std::chrono::milliseconds` sleep, returns `SystemCpuUsage.cpuPercentage` in `[0, 100]`.
-   `getPerCpuUsage(duration)`: Samples `/proc/stat` per-CPU lines before and after the given `std::chrono::milliseconds` sleep; returns `PerCpuUsage.cpuUsages` — one `SingleCpuUsage{cpuId, cpuPercentage}` per core, each in `[0, 100]`.
-   `getNetworkInterfaceRates(duration)`: Samples `/proc/net/dev` counters before and after `duration`, returns one `NetworkInterfaceRates{interfaceName, rxBytesPerSec, txBytesPerSec, rxPacketsPerSec, txPacketsPerSec}` per interface.
-   `getSystemDiskIoRates(duration)`: Samples `/proc/diskstats` before and after `duration`, returns one `DiskIoDeviceRates{deviceName, readsPerSec, writesPerSec, sectorsReadPerSec, sectorsWrittenPerSec}` per block device.
-   `getSystemActivityRates(duration)`: Samples `/proc/stat` activity counters before and after `duration`, returns `SystemActivityRates{contextSwitchesPerSec, interruptsPerSec, processForkRate}`.

### Process Query & Filtering
-   `queryProcesses(filter, sortBy, sortOrder)`: A powerful method to find, filter, and sort processes based on flexible criteria. The `filter` is a `ProcessFilter` struct, and sorting can be done on attributes like `cpu`, `memory`, `pid`, etc.

`ProcessFilter::nameContains` matches a case-sensitive substring.

When `ProcessFilter::pidFilter` is set to a positive PID, both `queryProcesses` and `streamQueryProcesses` look up that PID directly and apply the remaining filters. With a valid filter, a nonpositive PID or an absent process yields an empty result.

With `networkConnectionFilter`, both methods read the socket tables once per network namespace for that query. If the `/proc/<pid>/ns/net` link cannot be read, the tables are kept separately for that PID. Processes whose connections cannot be read are skipped.

Both query methods evaluate filters in ascending PID order before applying the requested result order. When `customPredicate` is set to an empty function, `queryProcesses` returns `invalidArgument` and `streamQueryProcesses` throws `std::invalid_argument` when iteration begins.

### C++23 Streaming API (Generators)
These methods provide an efficient, lazy-loaded way to iterate over processes without collecting them all in memory at once. This is ideal for performance-critical applications or tools that need to handle a very large number of processes.

The `ProcessAnalyzer` instance must outlive its generators.

-   `streamPids()` yields positive PIDs in ascending order. The stream is empty if the proc root cannot be listed.
-   `streamProcesses()`: Streams `ProcessInfo` structs for all running processes.
-   `streamQueryProcesses(filter, sortBy, sortOrder)` owns its filter, so the generator can be saved and iterated after the original filter goes out of scope.



---

## Error Handling

The library uses `utils::Result<T>` (an alias for `std::expected`) to report errors. Most functions return a `utils::Result` which contains either the requested value or a `std::error_code`.

You should check the result before accessing the value.

```cpp
auto result = analyzer.getProcessDetails(99999); // A PID that likely doesn't exist
if (result) {
    ProcessInfo p = *result;
    // ...
} else {
    std::cerr << "Error fetching process details: " << result.error().message() << std::endl;
}
```

---

## Key Data Structures

The API uses several Plain Old Data (POD) structures to represent process and system information. These are defined in the `_model.h` headers.

*   `ProcessInfo`: A comprehensive struct holding most of the details for a single process (PID, name, state, memory, CPU times, owner, etc.).
*   `ProcessFilter`: A struct used with `queryProcesses` to specify filtering criteria (e.g., by name, user ID, memory usage, or a regex pattern).
*   `SystemMemoryInfo`: Contains total, free, available, and cached memory/swap values.
*   `SystemLoadAverage`: Holds the 1, 5, and 15-minute load averages.
*   `NetworkConnection`: Details of a network socket (protocol, local/remote addresses, TCP state).
*   For more details, please consult the header files in `include/analyzer/`.

---

## `utils` Namespace

The `utils` namespace offers a robust set of helper functions for common tasks, with headers located in the `include/utils/` directory. These must be included directly (e.g., `#include "utils/string.h"`).

Key utilities include string trimming, splitting, type conversions, file reading/writing, and path manipulation. For a comprehensive overview, please refer to **[docs/utils.md](utils.md)**.
