# Testing

The project uses **GoogleTest** for unit testing. Tests are automatically discovered and built when you follow the standard build instructions.

CTest also runs `processAnalyzer` to check that `--help` prints usage and exits with status 0, while an unknown command and a lookup for a nonexistent PID both exit with status 1.

## Running the Test Suite

After building the project, you can run tests in two ways:

1.  **Run all tests with CTest**:
    This is the recommended way to run the entire test suite. From the repository root, execute:
    ```bash
    ctest --preset default --output-on-failure
    ```
    The preset runs four tests at a time.

2.  **Run the test executable directly**:
    This method allows for more granular control, such as running specific test cases or using GoogleTest flags. The single test executable is located at `build/tests/ProcessAnalyzerTests`.

    ```bash
    # Run all unit tests
    ./build/tests/ProcessAnalyzerTests

    # Example: Run only the UtilsTest suite
    ./build/tests/ProcessAnalyzerTests --gtest_filter="UtilsTest.*"
    ```

## Code Coverage

Install `gcovr` and the reader from the same major release as your compiler, `gcov` for GCC and `llvm-cov` for Clang. CMake looks for a name with the release number first, such as `gcov-14`, and passes the reader to `gcovr`. If no `llvm-cov` matches a Clang compiler, CMake warns and leaves the default reader in place.

```bash
cmake -S . -B build/coverage -DCMAKE_BUILD_TYPE=Debug -DENABLE_COVERAGE=ON
cmake --build build/coverage
ctest --test-dir build/coverage --output-on-failure
cmake --build build/coverage --target coverage
```

The report is written to `build/coverage/coverage.html`, with one page per file beside it.

For more detailed information on the build process and testing, see the [Build Instructions](build.md) document.
