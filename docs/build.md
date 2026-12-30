# Build Instructions

This document provides detailed instructions on how to build `processAnalyzer` from source, run its tests, install the CLI, and use the library from another CMake project.

## Prerequisites

To build and run `processAnalyzer`, ensure your system meets the following requirements:

*   **Operating System**: Linux (relies on `/proc` filesystem), kernel version 5.x or newer recommended.
*   **Compiler**: GCC 14 or newer, or Clang with `libstdc++` 14 or newer. Clang 18 is too old, because it finds no `std::expected` there. [Compatibility](compatibility.md#build-and-systems) names the tested versions and systems.
*   **Build System**: CMake (version 3.21 or higher) and Ninja (used by the default preset) or Make.
*   **VCS**: `git` for cloning the repository.
*   **Testing** requires GoogleTest 1.14 or newer. If CMake cannot find a compatible installed package configuration, it reuses local GoogleTest sources or fetches 1.14.0. Skip the tests with `-DBUILD_TESTING=OFF`.

### Dependency Installation (Debian-based Systems)

You can install the necessary tools on Debian-based systems (like Ubuntu 24.04+) with the following command:

```bash
sudo apt-get update && sudo apt-get install -y build-essential g++-14 cmake ninja-build git libgtest-dev
```

## Building from Source

Follow these steps to clone the repository and compile the project:

1.  **Clone the repository**:
    ```bash
    git clone https://github.com/eserlxl/processAnalyzer.git
    cd processAnalyzer
    ```

2.  **Configure and Build**:

    The default preset builds `build/processAnalyzer` with Ninja in `Release` mode. If your default compiler is older than GCC 14, add `-DCMAKE_CXX_COMPILER=g++-14` when first configuring each GCC build directory.
    ```bash
    cmake --preset default
    cmake --build --preset default
    ```

    To build only the program, add `-DBUILD_TESTING=OFF` to the first command. The tests take about three quarters of the build time. `-DBUILD_TESTING=ON` brings them back.

    The top-level build runs `clang-tidy` 19 or newer when available. To switch it off, configure with `cmake --preset default -DCMAKE_CXX_CLANG_TIDY=`. To restore automatic detection, run `cmake --preset default -U CMAKE_CXX_CLANG_TIDY`.

    With CMake 3.24 or newer, a compiler warning stops the build. If your compiler knows a warning that ours does not, let it pass:
    ```bash
    cmake --preset default --compile-no-warning-as-error
    ```

    With Clang and `libstdc++` 14 or newer, the executable is `build/clang/processAnalyzer`.
    ```bash
    cmake -S . -B build/clang -G Ninja -DCMAKE_CXX_COMPILER=clang++ && cmake --build build/clang
    ```

    For Make, select the generator in a separate directory. The executable is `build/make/processAnalyzer`.
    ```bash
    cmake -S . -B build/make -G "Unix Makefiles" && cmake --build build/make -j 4
    ```

    `CMAKE_BUILD_TYPE` defaults to `Release` only when `processAnalyzer` is the main project and the generator has a single configuration (such as Ninja or Make). For a Debug build, override `CMAKE_BUILD_TYPE` when configuring (for example, `cmake --preset default -DCMAKE_BUILD_TYPE=Debug`). With a multi-configuration generator, choose the configuration at build time with `cmake --build <folder> --config Release`.

    To build the tests without a network, install GoogleTest 1.14 or newer and pass `-DFETCHCONTENT_FULLY_DISCONNECTED=ON`. With CMake 3.22 or newer, add `-DCMAKE_REQUIRE_FIND_PACKAGE_GTest=ON` to stop at once if a compatible GoogleTest package is missing.
    ```bash
    cmake --preset default -DFETCHCONTENT_FULLY_DISCONNECTED=ON -DCMAKE_REQUIRE_FIND_PACKAGE_GTest=ON
    ```

## Running Tests

To verify the build, run the unit tests. Tests are built automatically unless `-DBUILD_TESTING=OFF` is passed.

1.  **Run all tests via CTest** from the repository root:
    ```bash
    ctest --preset default --output-on-failure
    ```
    For a build with Clang or Make, name its folder: `ctest --test-dir build/clang -j 4 --output-on-failure` or `ctest --test-dir build/make -j 4 --output-on-failure`.

    `Program.EmbedsInAnotherProject` builds a second project and can be slow on a small machine. Ninja runs four compiler jobs for it at a time, Make only one. A package build can leave it out:
    ```bash
    ctest --preset default -E EmbedsInAnotherProject --output-on-failure
    ```

2.  **Run tests directly**, with GoogleTest flags to select them. For Clang or Make, replace `build/` with `build/clang/` or `build/make/`.

    ```bash
    # Run all unit tests
    ./build/tests/ProcessAnalyzerTests

    # List available test suites and cases
    ./build/tests/ProcessAnalyzerTests --gtest_list_tests

    # Run only the UtilsTest suite
    ./build/tests/ProcessAnalyzerTests --gtest_filter="UtilsTest.*"
    ```

## Installation

On Arch Linux, the AUR package [`processanalyzer`](https://aur.archlinux.org/packages/processanalyzer) builds and installs the program.

After a build of your own, install `processAnalyzer` and its manual page, by default under `/usr/local`, and check that the installed program is on your `PATH`:

```bash
sudo cmake --install build
processAnalyzer --help
```

For a build with Clang or Make, name `build/clang` or `build/make` instead of `build`.

## Using the Library in Another CMake Project

To embed the core library (`processAnalyzerLib`) in another CMake project, add this repository as a subdirectory and link against `processAnalyzerLib` (its public C++23 requirement and include directory propagate automatically, and tests are skipped when not built as the top-level project):

```cmake
add_subdirectory(path/to/processAnalyzer)
add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE processAnalyzerLib)
```

With `add_subdirectory`, the parent project gets only the library targets and no install rules. Add `EXCLUDE_FROM_ALL` to the call to build only the libraries that you link.
If the parent project installs an export of the library, it installs the headers as well. A folder of their own keeps them apart from other headers with the same names:

```cmake
install(TARGETS processAnalyzerLib EXPORT my_app INCLUDES DESTINATION include/processAnalyzer)
install(DIRECTORY path/to/processAnalyzer/include/ DESTINATION include/processAnalyzer)
install(EXPORT my_app DESTINATION lib/cmake/my_app)
```

To link these targets into a shared library, set `CMAKE_POSITION_INDEPENDENT_CODE` to `ON` in the parent project before calling `add_subdirectory`.
