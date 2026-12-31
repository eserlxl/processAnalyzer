# Testing

The project uses **GoogleTest** for unit testing. Tests are automatically discovered and built when you follow the standard build instructions.

CTest also runs `processAnalyzer` to check `--version` and each exit status: 0 for `--help`, `--version`, and `list`, 1 when no process matches or a PID is absent, 2 for an unknown command, and 3 when writing output fails. It also builds a small project that embeds the libraries, and it checks the default build type and that an installation consists of the program and its manual page only.

## Running the Test Suite

The tests need a writable `/tmp`, and `TMPDIR` must not contain blanks.

1.  **Run all tests via CTest** from the repository root, four at a time:
    ```bash
    ctest --preset default --output-on-failure
    ```
    For a build with Clang or Make, name its folder: `ctest --test-dir build/clang -j 4 --output-on-failure` or `ctest --test-dir build/make -j 4 --output-on-failure`. With a multi-configuration generator, add the configuration that you built, such as `-C Release`.

    `Program.EmbedsInAnotherProject` builds a second project and can be slow on a small machine. Ninja runs up to four compiler jobs for it at a time, Make only one. A package build can leave it out:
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

## Check an installed program

These shell lines need no test framework:

```sh
(
    set -e
    processAnalyzer --version
    processAnalyzer --help
    processAnalyzer list --pid "$$" --output json
    code=0
    processAnalyzer show --pid 2147483647 >/dev/null || code=$?
    test "$code" -eq 1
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
