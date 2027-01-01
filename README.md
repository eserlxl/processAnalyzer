# processAnalyzer

[![Version](https://img.shields.io/badge/Version-1.0.0-blue.svg)](https://github.com/eserlxl/processAnalyzer/releases)
[![C++23](https://img.shields.io/badge/C%2B%2B-23-blue.svg)](https://en.cppreference.com/w/cpp/23)
[![CMake](https://img.shields.io/badge/CMake-3.21%2B-blue.svg)](https://cmake.org/)
[![Platform](https://img.shields.io/badge/Platform-Linux-lightgrey.svg)](https://www.linux.org/)
[![License: GPL v3 or later](https://img.shields.io/badge/License-GPLv3%2B-blue.svg)](LICENSE)
[![Maintenance](https://img.shields.io/badge/Maintained-Yes-green.svg)](https://github.com/eserlxl/processAnalyzer/pulse)

**processAnalyzer** is a Linux command-line tool and C++23 library for inspecting processes and system metrics through `/proc`. It lists, filters, and ranks processes, shows one process in detail, and reports system figures as text, JSON, or NDJSON. It can also send a signal to a process and set its nice value and CPU affinity.

## Contents

- [Quick start](#quick-start)
- [Install](#install)
- [Everyday use](#everyday-use)
- [Use as a library](#use-as-a-library)
- [Safety](#safety)
- [Documentation](#documentation)
- [Development](#development)
- [License](#license)

## Quick start

This needs Linux, CMake 3.21, Ninja, and GCC 14, or newer versions of them.

```bash
git clone https://github.com/eserlxl/processAnalyzer.git
cd processAnalyzer
cmake --preset default && cmake --build --preset default
./build/processAnalyzer top
```

If your default compiler is older, configure with `cmake --preset default -DCMAKE_CXX_COMPILER=g++-14`. To build only the program, in about a quarter of the time, configure with `-DBUILD_TESTING=OFF`. The [Build Guide](docs/build.md) lists the packages to install and shows how to build with Clang or with Make.

## Install

On Arch Linux, install [`processanalyzer`](https://aur.archlinux.org/packages/processanalyzer) from the AUR, for example with `yay -S processanalyzer`. Everywhere else, install what you built:

```bash
sudo cmake --install build    # installs /usr/local/bin/processAnalyzer and its manual page
```

Without root, choose a folder of your own: `cmake --install build --prefix ~/.local` puts the program into `~/.local/bin`, which has to be in your `PATH`.

## Everyday use

```bash
processAnalyzer                                         # list all readable processes
processAnalyzer list --user www-data --sort-by rss --sort-order desc --count 5
processAnalyzer list --local-port 443                   # processes with a socket on local port 443
processAnalyzer show --pid $$ --open-files --threads    # one process in detail, here your shell
processAnalyzer top --watch                             # live ranking by CPU use, also --io or --mem
processAnalyzer top --io --sample 100                   # disk I/O rates and CPU share over 100 ms
processAnalyzer system                                  # load, CPU, memory, disks, and network
processAnalyzer summary                                 # counts by state, threads, and memory sums
processAnalyzer summary --net-state established         # processes with established connections
```

For scripts, these commands accept `--output json` and `--output ndjson`. Of the two, `--watch` takes only `ndjson`: `top` writes one JSON object per ranked process, `system` and `summary` write one per report. The extra sections of `show`, such as `--open-files`, exist only in its default text report.

The [Usage Guide](docs/usage.md) explains every command and option. [Features](docs/features.md) is the short list.

## Use as a library

Add this repository to your CMake project and link `processAnalyzerLib`:

```cmake
add_subdirectory(path/to/processAnalyzer)
target_link_libraries(my_app PRIVATE processAnalyzerLib)
```

```cpp
#include <iostream>
#include "analyzer/core.h"

int main() {
    process_analyzer::ProcessAnalyzer analyzer;
    for (const auto& process : analyzer.streamProcesses()) {
        std::cout << process.pid << " " << process.residentMemoryKB << " KB\n";
    }
}
```

A stream ends silently when the scan fails; `snapshot()` and `queryProcesses()` return the error. The [Code Examples](docs/code-examples.md) are complete programs, and the [API Reference](docs/api-reference.md) lists the functions and data types.

## Safety

- `signal`, `renice`, and `affinity` act on the real process at once and ask no question.
- Reading details of other users' processes (such as open files and environment) requires `sudo`; in a container, root may still lack `CAP_SYS_PTRACE` and `CAP_DAC_READ_SEARCH`.
- Do not give the program file capabilities (`setcap`) while every user may run it, and name only allowed commands (such as `list` and `system`) in `sudo` rules.
- Command lines and environment variables can contain passwords. Review an export before sharing it.
- See [Safety in the Usage Guide](docs/usage.md#safety) for details, and [SECURITY.md](SECURITY.md) to report security problems privately.

## Documentation

**User guides**

| Document | Contents |
| :--- | :--- |
| [Usage Guide](docs/usage.md) | Every command and option, with examples |
| [Features](docs/features.md) | Commands, filters, sort keys, output formats, and library features in short |
| [Configuration](docs/configuration.md) | There is no configuration file, options set each run |
| [Build Guide](docs/build.md) | Requirements, build, tests, installation, and use from another CMake project |
| [Code Examples](docs/code-examples.md) | Programs that use the library |
| [API Reference](docs/api-reference.md) | Classes, functions, and data types of the library |
| [Utilities](docs/utils.md) | `Result`, errors, and internal helpers |
| [Compatibility](docs/compatibility.md) | What stays stable in 1.x versions |
| [Changelog](docs/changelog.md) | What changed in each version |

**Maintainer docs**

| Document | Contents |
| :--- | :--- |
| [Contributing](docs/contributing.md) | How to report, change, format, and test |
| [Project Structure](docs/project-structure.md) | What belongs in which folder |
| [Testing](docs/testing.md) | Test runs and coverage reports |

## Development

```bash
cmake --preset default && cmake --build --preset default && ctest --preset default
```

This has to pass before every commit. The build treats compiler warnings as errors (with CMake 3.24 or newer) and runs `clang-tidy` 19 or newer when it is installed. Contributions are welcome: start with the [Contributing Guidelines](docs/contributing.md).

## License

This project is licensed under the [GNU General Public License](LICENSE), version 3 or later (`GPL-3.0-or-later`).
