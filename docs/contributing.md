# Contributing to processAnalyzer

We welcome and appreciate contributions to the `processAnalyzer` project! Whether it's reporting a bug, suggesting a new feature, improving documentation, or submitting code, your help makes `processAnalyzer` better for everyone.

## How to Contribute

1.  **Report Bugs**: If you find a bug, please open an issue on our GitHub repository. Provide a clear description of the bug, steps to reproduce it, and your environment details (OS, compiler, `processAnalyzer` version). Report security problems privately as described in [SECURITY.md](../SECURITY.md).
2.  **Suggest Features**: Have an idea for a new feature or enhancement? Open an issue to discuss your idea. This allows for feedback and ensures alignment with the project's goals.
3.  **Improve Documentation**: Spotted a typo, an unclear explanation, or missing information? Documentation improvements are always welcome.
4.  **Submit Code**:
    *   Fork the repository.
    *   Create a new branch for your feature or bug fix (`git checkout -b feature/your-feature-name`).
    *   Make your changes, ensuring code adheres to the project's coding style (e.g., using `.clang-format`). [What to Change](project-structure.md#what-to-change) names the files, tests, and guides that belong to a new filter, column, sort key, section of `show`, part of `system`, or command.
    *   Write or update unit tests to cover your changes.
    *   Ensure all existing tests pass.
    *   Commit your changes with a clear and concise commit message.
    *   Push your branch to your fork.
    *   Open a Pull Request to the `main` branch of the original repository. Describe your changes thoroughly.

## Coding Style

*   Before you stage your changes, format the C++ lines in them with `git clang-format -f` (`clang-format` 20 or newer, rules in `.clang-format`). It skips a new file until you announce the file with `git add -N`. Leave the other lines as they are, because older code does not follow every rule.
*   Follow best practices for C++ development, including clear naming conventions, robust error handling, and efficient algorithms.

## Development Setup

To get your development environment ready, follow the [Building from Source](build.md#building-from-source) instructions in the [Build Guide](build.md) (or the quick steps in [README.md](../README.md)).

## Testing

Unit tests are a crucial part of `processAnalyzer` and are located in the `tests/` directory. We use Google Test as our testing framework.

Tests of code that reads `/proc` use the `MockProc` class in `tests/utils/testing_framework.h`, which creates such a directory tree. The fixture `MockProcTest` has one as `mockProc`, so write `TEST_F(MockProcTest, Name)`. It supplies files only: `sendSignal()`, `setProcessNiceValue()` and `setProcessCpuAffinity()` refuse a tree without a matching `self/status` and otherwise act on real processes, so their tests use a child that the test starts and waits for.

### Using the `MockProc` Utility

The `MockProc` class provides two main ways to create mock processes and system files: direct creation methods and a fluent "builder" API.

#### Fluent Process Builder (Preferred)

The most convenient way to create a complex mock process is with the `buildProcess(pid)` method, which returns a builder object. This allows you to chain calls to configure the process.

**Example:**
```cpp
mockProc->buildProcess(300)
    .withName("fluent_proc")
    .withParent(50)
    .withCmdline({"/bin/fluent", "--mode=fast"})
    .withMap({.addressRange="1000-2000", .perms="r-xp", .pathname="/lib/libc.so"})
    .create();
process_analyzer::ProcessAnalyzer analyzer(mockProc->getPath());
```

#### High-Level `addProcess`

For simpler cases, use `addProcess(pid, options)`. Set `populateDefaultStat` to `true` to create the `stat` file that `getProcessDetails()` needs.

**Example:**
```cpp
MockProc::AddProcessOptions options;
options.name = "my_app";
options.populateDefaultStat = true;
options.exePath = "/usr/bin/my_app";
options.environVars = {{"USER", "test"}, {"LANG", "C"}};
mockProc->addProcess(205, options);
```

#### Low-Level Creation Methods

`MockProc` also offers several low-level methods for creating specific files and directories in your mock `/proc` filesystem:
*   `createStatus(pid, data)`: Creates a mock `/proc/<pid>/status` file.
*   `createCmdline(pid, args)`: Creates a mock `/proc/<pid>/cmdline` file.
*   `createEnviron(pid, env_vars)`: Creates a mock `/proc/<pid>/environ` file.
*   `createFdDir(pid, fds)`: Creates a mock `/proc/<pid>/fd` directory.
*   `createMaps(pid, entries)`: Creates a mock `/proc/<pid>/maps` file.
*   `createIo(pid, stats)`: Creates a mock `/proc/<pid>/io` file.
*   `createStat(pid, data)`: Creates a mock `/proc/<pid>/stat` file. Set `data.pid` to the same PID, because the analyzer refuses a file with another one.
*   `createSystemStat(data)`: Creates a mock `/proc/stat` file without lines for single CPUs. In a vector, the first element is the total and holds the other counters, and the elements after it become `cpu0`, `cpu1` and so on.
*   `createMeminfo(data)`: Creates a mock `/proc/meminfo` file.

Using these utilities is highly encouraged to simplify test creation and maintain consistency across the test suite.

Thank you for contributing to `processAnalyzer`!
