# Testing

The project uses **GoogleTest** for unit testing. Tests are automatically discovered and built when you follow the standard build instructions.

CTest also runs `processAnalyzer` to check `--version` and each exit status: 0 for `--help`, `--version`, and `list`, 1 when no process matches or a PID is absent, 2 for an unknown command, and 3 when writing output fails. It also builds a small project that embeds the libraries, and it checks the default build type and that an installation consists of the program and its manual page only.

## Running the Test Suite

These commands use the default build. For Clang or Make, use the [test commands for your build directory](build.md#running-tests). The tests need a writable `/tmp`, and `TMPDIR` must not contain blanks.

1.  **Run all tests with CTest**:
    From the repository root, run the full suite with four tests at a time.
    ```bash
    ctest --preset default --output-on-failure
    ```

2.  **Run the test executable directly**:
    Use GoogleTest flags to select tests.

    ```bash
    # Run all unit tests
    ./build/tests/ProcessAnalyzerTests

    # Example: Run only the UtilsTest suite
    ./build/tests/ProcessAnalyzerTests --gtest_filter="UtilsTest.*"
    ```

## Check an installed program

These shell lines need no test framework:

```sh
(
    set -e
    processAnalyzer --version
    processAnalyzer --help
    processAnalyzer list --pid "$$" --output json
    status=0
    processAnalyzer show --pid 2147483647 >/dev/null || status=$?
    test "$status" -eq 1
    processAnalyzer summary --output json
)
```

## Code Coverage

Install `gcovr` and a reader matching your compiler's major version (`gcov` for GCC or `llvm-cov` for Clang). CMake tries versioned names such as `gcov-14` first and warns if no `llvm-cov` matches Clang. If you had to select a compiler for the default build, select it here again.

```bash
cmake -S . -B build/coverage -G Ninja -DCMAKE_BUILD_TYPE=Debug -DENABLE_COVERAGE=ON
cmake --build build/coverage
# Clear counts from earlier runs, keeping the compiled objects.
find build/coverage -type f -name '*.gcda' -delete
ctest --test-dir build/coverage --output-on-failure
cmake --build build/coverage --target coverage
```

The report is written to `build/coverage/coverage.html`, with one page per file beside it.

For more detailed information on the build process and testing, see the [Build Instructions](build.md) document.
