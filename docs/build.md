# Build Instructions

This document provides detailed instructions on how to build `processAnalyzer` from source, run its tests, install the CLI, and use the library from another CMake project.

## Prerequisites

To build and run `processAnalyzer`, ensure your system meets the following requirements:

*   **Operating System**: Linux (relies on `/proc` filesystem), kernel version 5.x or newer recommended.
*   **Compiler**: GCC 14 or newer, or Clang with `libstdc++` 14 or newer. Clang 18 is too old, because it finds no `std::expected` there.
*   **Build System**: CMake (version 3.21 or higher) and Ninja (used by the default preset) or Make.
*   **VCS**: `git` for cloning the repository.
*   **Testing** requires GoogleTest 1.14 or newer. If CMake cannot find a compatible installed package configuration, it reuses local GoogleTest sources or fetches 1.14.0. Skip the tests with `-DBUILD_TESTING=OFF`.

### Dependency Installation (Debian-based Systems)

You can install the necessary tools on Debian-based systems (like Ubuntu 24.04+) with the following command:

```bash
sudo apt-get update && sudo apt-get install -y build-essential g++-14 cmake ninja-build git
```

## Building from Source

Follow these steps to clone the repository and compile the project:

1.  **Clone the repository**:
    ```bash
    git clone https://github.com/eserlxl/processAnalyzer.git
    cd processAnalyzer
    ```

2.  **Configure and Build**:

    Use the default CMake preset to configure a `Release` build with Ninja in `build/` and compile the project:
    ```bash
    cmake --preset default
    cmake --build --preset default
    ```
    The executable will be located at `build/processAnalyzer`.

    The top-level build runs `clang-tidy` 19 or newer when available. To switch it off, configure with `cmake --preset default -DCMAKE_CXX_CLANG_TIDY=`. To restore automatic detection, run `cmake --preset default -U CMAKE_CXX_CLANG_TIDY`.

    On systems whose default `c++` compiler is older than GCC 14, select `g++-14` explicitly when configuring:
    ```bash
    cmake --preset default -DCMAKE_CXX_COMPILER=g++-14
    ```

    With CMake 3.24 or newer, a compiler warning stops the build. If your compiler knows a warning that ours does not, let it pass:
    ```bash
    cmake --preset default --compile-no-warning-as-error
    ```

    To build with Clang (using `libstdc++` 14 or newer) in a separate build directory:
    ```bash
    cmake -S . -B build/clang -G Ninja -DCMAKE_CXX_COMPILER=clang++ && cmake --build build/clang
    ```

    To build without Ninja, leave out the preset. CMake then uses Make, and `ctest --test-dir build` runs the tests:
    ```bash
    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build
    ```

    For a Debug build, override `CMAKE_BUILD_TYPE` when configuring (for example, `cmake --preset default -DCMAKE_BUILD_TYPE=Debug`).

## Running Tests

To verify the build, run the unit tests. Tests are built automatically unless `-DBUILD_TESTING=OFF` is passed.

1.  **Run all tests via CTest**:
    From the repository root, run the default test preset:
    ```bash
    ctest --preset default --output-on-failure
    ```

2.  **Run tests directly**:
    The project builds a single test executable at `build/tests/ProcessAnalyzerTests`. Running it directly is useful for debugging or filtering tests with GoogleTest flags.

    ```bash
    # Run all unit tests
    ./build/tests/ProcessAnalyzerTests

    # List available test suites and cases
    ./build/tests/ProcessAnalyzerTests --gtest_list_tests

    # Run only the UtilsTest suite
    ./build/tests/ProcessAnalyzerTests --gtest_filter="UtilsTest.*"
    ```

## Installation

To install the `processAnalyzer` executable system-wide (default prefix `/usr/local`), use the CMake install target after building:

1.  **Configure and Build** (if not already done):
    ```bash
    cmake --preset default
    cmake --build --preset default
    ```

2.  **Install**:
    ```bash
    # This may require sudo depending on the install prefix (default is /usr/local)
    sudo cmake --install build
    ```

3.  **Verify Installation**:
    After successful installation, `processAnalyzer` should be available in your `PATH`:
    ```bash
    processAnalyzer --help
    ```

## Using the Library in Another CMake Project

To embed the core library (`processAnalyzerLib`) in another CMake project, add this repository as a subdirectory and link against `processAnalyzerLib` (its public C++23 requirement and include directory propagate automatically, and tests are skipped when not built as the top-level project):

```cmake
add_subdirectory(path/to/processAnalyzer)
add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE processAnalyzerLib)
```

With `add_subdirectory`, the parent project gets only the library targets and no install rules.
To link these targets into a shared library, set `CMAKE_POSITION_INDEPENDENT_CODE` to `ON` in the parent project before calling `add_subdirectory`.
