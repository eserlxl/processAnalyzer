# Code Examples

These examples print PIDs because process names can contain line breaks and other control characters. Escape names before displaying them on a terminal.

## Streaming, Filtering, and Sorting Processes

This query finds processes with "bash" in their name and lists them by decreasing resident memory (RSS). When iteration starts, the generator collects and sorts all matches before yielding the first one. A stream ends silently when the scan fails; `snapshot()` and `queryProcesses()` return the error.

```cpp
#include <iostream>
#include "analyzer/core.h"

int main() {
    process_analyzer::ProcessAnalyzer analyzer;

    process_analyzer::ProcessFilter filter;
    filter.nameContains = "bash";

    auto processStream = analyzer.streamQueryProcesses(
        filter, process_analyzer::ProcessSortField::rss, process_analyzer::SortOrder::desc
    );

    std::cout << "--- Finding 'bash' processes, sorted by memory usage ---\n";
    for (const auto& proc : processStream) {
        std::cout << "PID: " << proc.pid
                  << ", Memory: " << proc.residentMemoryKB << " KB\n";
    }

    return 0;
}
```

## Creating a System Snapshot

`snapshot()` reads processes in PID order and returns the records it could collect. Processes that disappear before their details can be read are left out.

```cpp
#include <iostream>
#include "analyzer/core.h"

int main() {
    process_analyzer::ProcessAnalyzer analyzer;
    auto result = analyzer.snapshot();

    if (!result) {
        std::cerr << "Error getting processes: " << result.error().message() << '\n';
        return 1;
    }

    std::cout << "Processes read: " << result->size() << '\n';
    for (const auto& proc : *result) {
        std::cout << "PID: " << proc.pid << '\n';
    }

    return 0;
}
```

## Get System-Wide Statistics

This example shows how to retrieve and display system-wide metrics like memory usage and load average.

```cpp
#include <iostream>
#include "analyzer/core.h"

int main() {
    process_analyzer::ProcessAnalyzer analyzer;

    auto mem = analyzer.getSystemMemoryInfo();
    if (!mem) {
        std::cerr << "Error reading memory: " << mem.error().message() << '\n';
        return 1;
    }
    std::cout << "System Memory:\n"
              << "  - Total: " << mem->totalKB / 1024 << " MiB\n"
              << "  - Free:  " << mem->freeKB / 1024 << " MiB\n"
              << "  - Available: " << mem->availableKB / 1024 << " MiB\n";

    auto load = analyzer.getSystemLoadAverage();
    if (!load) {
        std::cerr << "Error reading load average: " << load.error().message() << '\n';
        return 1;
    }
    std::cout << "Load Average: " << load->oneMin << " (1m), "
              << load->fiveMin << " (5m), " << load->fifteenMin << " (15m)\n";

    return 0;
}
```

For more details on the API, refer to the [API Reference](api-reference.md).

## Monitoring Process Performance

`getProcessUsage(pids, duration)` samples CPU and disk I/O together. It skips the wait if the first scan finds no readable process records. This example uses `getpid()` to sample the caller for 500 ms, so `/proc` must use the caller's PID namespace. Otherwise, read the caller's PID from the `/proc/self` link.

```cpp
#include <iostream>
#include <chrono>
#include <unistd.h>
#include "analyzer/core.h"

int main() {
    process_analyzer::ProcessAnalyzer analyzer;
    const int pid = static_cast<int>(::getpid());

    auto result = analyzer.getProcessUsage({pid}, std::chrono::milliseconds(500));
    if (!result) {
        std::cerr << "Error sampling PID " << pid << ": " << result.error().message() << "\n";
        return 1;
    }
    if (result->empty()) {
        std::cerr << "No sample for PID " << pid << "\n";
        return 1;
    }

    const auto& usage = result->front();
    std::cout << "CPU usage: " << usage.cpuPercentage << "%\n";
    if (usage.ioAvailable) {
        std::cout << "Read:  " << usage.readBytesPerSec  << " bytes/s\n";
        std::cout << "Write: " << usage.writeBytesPerSec << " bytes/s\n";
    } else {
        std::cerr << "Disk I/O unavailable for PID " << pid << '\n';
        return 1;
    }

    return 0;
}
```

To sample all processes over one interval, pass the PID vector from `getPids()` to `getProcessUsage`.

## Monitoring Network Throughput

Use `getNetworkInterfaceStats()` for cumulative byte/packet counters, or
`getNetworkInterfaceRates(duration)` for live bytes-per-second rates (sampled over
`duration`).

```cpp
#include "analyzer/core.h"
#include <chrono>
#include <iostream>

int main() {
    process_analyzer::ProcessAnalyzer analyzer;

    // Counters accumulate until the interface resets.
    auto statsResult = analyzer.getNetworkInterfaceStats();
    if (!statsResult) {
        std::cerr << "Error reading network counters: " << statsResult.error().message() << '\n';
        return 1;
    }
    for (const auto& iface : *statsResult) {
        std::cout << iface.interfaceName
                  << "  RX: " << iface.rxBytes << " bytes"
                  << "  TX: " << iface.txBytes << " bytes\n";
    }

    // Live throughput over 200 ms
    auto ratesResult = analyzer.getNetworkInterfaceRates(std::chrono::milliseconds(200));
    if (!ratesResult) {
        std::cerr << "Error sampling network rates: " << ratesResult.error().message() << '\n';
        return 1;
    }
    for (const auto& r : *ratesResult) {
        std::cout << r.interfaceName
                  << "  RX: " << r.rxBytesPerSec << " bytes/s"
                  << "  TX: " << r.txBytesPerSec << " bytes/s\n";
    }

    return 0;
}
```

## Monitoring System Disk I/O

Use `getSystemDiskIoStats()` for cumulative block-device counters, or
`getSystemDiskIoRates(duration)` for live reads/writes per second.

```cpp
#include "analyzer/core.h"
#include <chrono>
#include <iostream>

int main() {
    process_analyzer::ProcessAnalyzer analyzer;

    // Counters accumulate until the device resets.
    auto statsResult = analyzer.getSystemDiskIoStats();
    if (!statsResult) {
        std::cerr << "Error reading disk counters: " << statsResult.error().message() << '\n';
        return 1;
    }
    for (const auto& dev : *statsResult) {
        std::cout << dev.deviceName
                  << "  reads: "  << dev.readsCompleted
                  << "  writes: " << dev.writesCompleted << "\n";
    }

    // Live I/O rate over 200 ms
    auto ratesResult = analyzer.getSystemDiskIoRates(std::chrono::milliseconds(200));
    if (!ratesResult) {
        std::cerr << "Error sampling disk rates: " << ratesResult.error().message() << '\n';
        return 1;
    }
    for (const auto& r : *ratesResult) {
        std::cout << r.deviceName
                  << "  reads/s: "  << r.readsPerSec
                  << "  writes/s: " << r.writesPerSec << "\n";
    }

    return 0;
}
```

## Monitoring System Activity Rates

`getSystemActivityRates(duration)` samples `/proc/stat` to report context switches, interrupts and the number of processes and threads created per second.

```cpp
#include "analyzer/core.h"
#include <chrono>
#include <iostream>

int main() {
    process_analyzer::ProcessAnalyzer analyzer;

    // Live activity rates over 200 ms
    auto ratesResult = analyzer.getSystemActivityRates(std::chrono::milliseconds(200));
    if (!ratesResult) {
        std::cerr << "Error sampling system activity: " << ratesResult.error().message() << '\n';
        return 1;
    }
    const auto& r = *ratesResult;
    std::cout << "context switches/s: " << r.contextSwitchesPerSec << "\n"
              << "interrupts/s: "       << r.interruptsPerSec      << "\n"
              << "processes and threads created/s: " << r.processForkRate << "\n";

    return 0;
}
```

## ⚡ Library Quick Start

Link `processAnalyzerLib` by adding this repository as a CMake subdirectory. Check values from users, such as PIDs, patterns, and paths, before passing them to the library.

**Example `main.cpp`:**
```cpp
#include <iostream>
#include "analyzer/core.h"

int main() {
    process_analyzer::ProcessAnalyzer analyzer;
    auto result = analyzer.queryProcesses();
    if (!result) {
        std::cerr << "Error: " << result.error().message() << '\n';
        return 1;
    }
    for (const auto& process : *result) {
        std::cout << "PID: " << process.pid << '\n';
    }
    return 0;
}
```

**Example `CMakeLists.txt`:**
```cmake
cmake_minimum_required(VERSION 3.21)
project(MyMonitor LANGUAGES CXX)

# Add processAnalyzer as a subdirectory
add_subdirectory(path/to/processAnalyzer)

add_executable(MyMonitor main.cpp)
target_link_libraries(MyMonitor PRIVATE processAnalyzerLib)
```
