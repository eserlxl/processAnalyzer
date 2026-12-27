# Code Examples

This document provides examples of how to integrate `processAnalyzer` into your C++ applications.

## Streaming, Filtering, and Sorting Processes

This query finds processes with "bash" in their name and lists them by decreasing resident memory (RSS). When iteration starts, the generator collects and sorts all matches before yielding the first one.

```cpp
#include <iostream>
#include "analyzer/core.h"

int main() {
    ProcessAnalyzer analyzer;

    ProcessFilter filter;
    filter.nameContains = "bash";

    auto processStream = analyzer.streamQueryProcesses(
        filter, ProcessSortField::rss, SortOrder::desc
    );

    std::cout << "--- Finding 'bash' processes, sorted by memory usage ---\n";
    for (const auto& proc : processStream) {
        std::cout << "PID: " << proc.pid
                  << ", Name: " << proc.name
                  << ", Memory: " << proc.residentMemory << " KB\n";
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
    ProcessAnalyzer analyzer;
    auto result = analyzer.snapshot();

    if (result) {
        const auto& processes = *result;
        std::cout << "Processes read: " << processes.size() << "\n";

        for (const auto& proc : processes) {
            std::cout << "PID: " << proc.pid << ", Name: " << proc.name << std::endl;
        }
    } else {
        std::cerr << "Error getting processes: " << result.error().message() << std::endl;
        return 1;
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
    try {
        ProcessAnalyzer analyzer;
        
        // System Memory Info
        auto memInfoResult = analyzer.getSystemMemoryInfo();
        if (memInfoResult) {
            const auto& mem = *memInfoResult;
            std::cout << "System Memory:" << std::endl;
            std::cout << "  - Total: " << mem.memTotal / 1024 << " MB" << std::endl;
            std::cout << "  - Free:  " << mem.memFree / 1024 << " MB" << std::endl;
            std::cout << "  - Available: " << mem.memAvailable / 1024 << " MB" << std::endl;
        }

        // System Load Average
        auto loadResult = analyzer.getSystemLoadAverage();
        if (loadResult) {
            const auto& load = *loadResult;
            std::cout << "Load Average: " 
                      << load.oneMin << " (1m), " 
                      << load.fiveMin << " (5m), " 
                      << load.fifteenMin << " (15m)" << std::endl;
        }

    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}
```

For more details on the API, refer to the [API Reference](api-reference.md).

## Monitoring Process Performance

`getProcessUsage(pids, duration)` samples CPU and disk I/O together. It returns at once, without the wait, if none of the processes exists. This example measures the calling process over one 500 ms interval.

```cpp
#include <iostream>
#include <chrono>
#include <unistd.h>
#include "analyzer/core.h"

int main() {
    ProcessAnalyzer analyzer;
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
        std::cout << "Disk I/O unavailable\n";
    }

    return 0;
}
```

To sample all processes over one interval, pass the PID vector from `getPids()` to `getProcessUsage`. The separate `getAllProcessesCpuUsage(duration)` and `getAllProcessesDiskIoUsage(duration)` calls each wait for their own interval.

## Monitoring Network Throughput

Use `getNetworkInterfaceStats()` for cumulative byte/packet counters, or
`getNetworkInterfaceRates(duration)` for live bytes-per-second rates (sampled over
`duration`).

```cpp
#include "analyzer/core.h"
#include <chrono>
#include <iostream>

int main() {
    ProcessAnalyzer analyzer;

    // Counters accumulate until the interface resets.
    auto statsResult = analyzer.getNetworkInterfaceStats();
    if (statsResult) {
        for (const auto& iface : *statsResult) {
            std::cout << iface.interfaceName
                      << "  RX: " << iface.rxBytes << " bytes"
                      << "  TX: " << iface.txBytes << " bytes\n";
        }
    }

    // Live throughput over 200 ms
    auto ratesResult = analyzer.getNetworkInterfaceRates(std::chrono::milliseconds(200));
    if (ratesResult) {
        for (const auto& r : *ratesResult) {
            std::cout << r.interfaceName
                      << "  RX: " << r.rxBytesPerSec << " bytes/s"
                      << "  TX: " << r.txBytesPerSec << " bytes/s\n";
        }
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
    ProcessAnalyzer analyzer;

    // Counters accumulate until the device resets.
    auto statsResult = analyzer.getSystemDiskIoStats();
    if (statsResult) {
        for (const auto& dev : *statsResult) {
            std::cout << dev.deviceName
                      << "  reads: "  << dev.readsCompleted
                      << "  writes: " << dev.writesCompleted << "\n";
        }
    }

    // Live I/O rate over 200 ms
    auto ratesResult = analyzer.getSystemDiskIoRates(std::chrono::milliseconds(200));
    if (ratesResult) {
        for (const auto& r : *ratesResult) {
            std::cout << r.deviceName
                      << "  reads/s: "  << r.readsPerSec
                      << "  writes/s: " << r.writesPerSec << "\n";
        }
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
    ProcessAnalyzer analyzer;

    // Live activity rates over 200 ms
    auto ratesResult = analyzer.getSystemActivityRates(std::chrono::milliseconds(200));
    if (ratesResult) {
        const auto& r = *ratesResult;
        std::cout << "context switches/s: " << r.contextSwitchesPerSec << "\n"
                  << "interrupts/s: "       << r.interruptsPerSec      << "\n"
                  << "processes and threads created/s: " << r.processForkRate << "\n";
    }

    return 0;
}
```

## ⚡ Library Quick Start

The C++ API allows you to integrate process and system monitoring directly into your applications. You can link against the library by adding the project as a subdirectory in your CMake configuration. Check values that come from users, such as PIDs, patterns, and paths, before you pass them to the library.

**Example `main.cpp`:**
```cpp
#include <iostream>
#include "analyzer/core.h"

int main() {
    try {
        ProcessAnalyzer analyzer;
        for (const auto& process : analyzer.streamProcesses()) {
            std::cout << "PID: " << process.pid
                      << ", Name: " << process.name << std::endl;
        }
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}
```

**Example `CMakeLists.txt`:**
```cmake
cmake_minimum_required(VERSION 3.21)
project(MyMonitor)

set(CMAKE_CXX_STANDARD 23)

# Add processAnalyzer as a subdirectory
add_subdirectory(path/to/processAnalyzer)

add_executable(MyMonitor main.cpp)
target_link_libraries(MyMonitor PRIVATE processAnalyzerLib)
```
