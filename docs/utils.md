# Utils Library Documentation

The `utils` namespace provides file, path, string, system and time functions. The headers are in [`include/utils/`](../include/utils/).

## Usage

Include the header for the functions you need. The compatibility header `utils/core.h` includes all utility headers except `utils/scoped_fd.h`.

This example reads `README.md` from the project root using `utils/file.h`.

```cpp
#include "utils/file.h"
#include <iostream>

int main() {
    auto result = utils::readTextFile("README.md");
    if (result) {
        std::cout << "File content: " << *result << std::endl;
    } else {
        std::cerr << "Error reading file: " << result.error().message() << std::endl;
        return 1;
    }
    return 0;
}
```

## Error Handling

`utils/types.h` defines `Result<T>` as `std::expected<T, std::error_code>`. For a `Result<bool>`, `if (result)` checks whether the call succeeded. Check `*result` after success to see whether the answer was true.

- `std::error_code make_error_code(UtilsError e)` converts a utility error to an error code.
- `const UtilsErrorCategory& utilsErrorCategory()` returns the shared category for these codes.
- `const char* UtilsErrorCategory::name() const noexcept` returns `"UtilsError"`.
- `std::string UtilsErrorCategory::message(int ev) const` describes the error.
- `std::error_condition UtilsErrorCategory::default_error_condition(int code) const noexcept` maps a code to its standard condition when one exists.

The custom error codes are defined in the `UtilsError` enum:
- `UtilsError::none`: No error.
- `UtilsError::fileNotFound`: The specified file was not found.
- `UtilsError::permissionDenied`: Access to the file or resource was denied.
- `UtilsError::ioError`: A general input/output error occurred.
- `UtilsError::invalidArgument`: An invalid argument was provided to the function.
- `UtilsError::unsupportedOperation`: The attempted operation is not supported.
- `UtilsError::pathError`: A path manipulation failure occurred.
- `UtilsError::commandExecutionError`: An error occurred during external command execution.
- `UtilsError::fileTooLarge`: The file is too large to be processed.
- `UtilsError::fileAlreadyExists`: The file already exists.
- `UtilsError::directoryNotEmpty`: The directory is not empty.
- `UtilsError::notADirectory`: The path is not a directory.
- `UtilsError::notAFile`: The path is not a file.
- `UtilsError::isADirectory`: The path is a directory, but a file was expected.
- `UtilsError::diskFull`: The disk is full.
- `UtilsError::noSpaceOnDevice`: No space left on the device.
- `UtilsError::tempDirectoryError`: Failed to find or create a temporary directory.
- `UtilsError::traversalStopped`: The directory traversal was stopped by the callback.
- `UtilsError::pathNotRelative`: The path is not relative.
- `UtilsError::pathNotAbsolute`: The path is not absolute.
- `UtilsError::basePathNotAncestor`: The base path is not an ancestor of the given path.
- `UtilsError::invalidPathFormat`: The path format is invalid.
- `UtilsError::invalidBase64Input`: The Base64 input is invalid.
- `UtilsError::invalidUrlEncoding`: The URL encoding is invalid.
- `UtilsError::invalidUuidFormat`: The UUID format is invalid.
- `UtilsError::envVarNotFound`: The environment variable was not found.
- `UtilsError::commandNotFound`: The command was not found.
- `UtilsError::commandFailed`: The command failed to execute.
- `UtilsError::processSpawnFailure`: Failed to spawn a new process.
- `UtilsError::permissionDeniedCwd`: Permission denied for changing CWD.
- `UtilsError::invalidTimeFormat`: The time format is invalid.
- `UtilsError::timeParseError`: An error occurred while parsing a time string.
- `UtilsError::outOfRange`: A value was out of range.
- `UtilsError::unknownError` indicates an unspecified error.

Utility error codes with a standard equivalent compare equal to the corresponding `std::errc` condition. `UtilsError::none` compares equal to a default-constructed `std::error_condition`.

| `UtilsError` | `std::errc` |
| --- | --- |
| `fileNotFound`, `commandNotFound` | `no_such_file_or_directory` |
| `permissionDenied`, `permissionDeniedCwd`, `analyzerPermissionDenied` | `permission_denied` |
| `analyzerProcessNotFound` | `no_such_process` |
| `invalidArgument`, `pathError`, `invalidPathFormat`, `pathNotRelative`, `pathNotAbsolute`, `basePathNotAncestor`, `invalidBase64Input`, `invalidUrlEncoding`, `invalidUuidFormat`, `invalidTimeFormat`, `timeParseError`, `analyzerParsingError` | `invalid_argument` |
| `outOfRange` | `result_out_of_range` |
| `ioError` | `io_error` |
| `fileTooLarge` | `file_too_large` |
| `fileAlreadyExists` | `file_exists` |
| `directoryNotEmpty` | `directory_not_empty` |
| `notADirectory` | `not_a_directory` |
| `isADirectory` | `is_a_directory` |
| `diskFull`, `noSpaceOnDevice` | `no_space_on_device` |
| `traversalStopped` | `operation_canceled` |
| `unsupportedOperation`, `tempDirectoryError` | `operation_not_supported` |

All other codes keep their own `UtilsError` conditions. None of them implies `std::errc::operation_not_permitted`.

Many functions pass on the code of the operating system, which is not equal to a `UtilsError` value. Compare with `std::errc` to match both, as in `result.error() == std::errc::directory_not_empty`. At present no function returns `notAFile`, `isADirectory`, `directoryNotEmpty`, `diskFull`, `noSpaceOnDevice`, `tempDirectoryError`, `pathError`, `invalidPathFormat`, `pathNotRelative`, `pathNotAbsolute`, `basePathNotAncestor`, `invalidBase64Input`, `invalidUrlEncoding`, `invalidUuidFormat`, `commandNotFound`, `commandFailed`, `commandExecutionError`, `processSpawnFailure`, `permissionDeniedCwd` or `analyzerSystemError`.

### Analyzer-Specific Errors
These errors are used within the `analyzer` component.
- `UtilsError::analyzerPermissionDenied`: Analyzer: Permission denied during process analysis.
- `UtilsError::analyzerParsingError`: Analyzer: A parsing error occurred.
- `UtilsError::analyzerProcessNotFound`: Analyzer: The specified process was not found.
- `UtilsError::analyzerSystemError`: Analyzer: A system-level error occurred.


## File System and Directory Operations

All path functions that return `Result` reject a NUL byte in any path argument with `UtilsError::invalidArgument`.

### File I/O

Missing paths (`ENOENT`, `ENOTDIR`) return `UtilsError::fileNotFound`, permission failures (`EACCES`, `EPERM`) return `UtilsError::permissionDenied`, and other OS errors return the corresponding `std::generic_category()` error code.

- `Result<std::string> readTextFile(const std::filesystem::path& path)`: Reads the entire content of a file into a `std::string`.
- `Result<std::string> readTextFileAt(int directoryFd, const std::filesystem::path& name)` reads a file relative to an open directory.
- `Result<std::vector<std::byte>> readBinaryFile(const std::filesystem::path& path)`: Reads the entire content of a binary file (including pseudo-files such as `/proc` entries) into a `std::vector<std::byte>`.
- `Result<void> writeTextFile(const std::filesystem::path& path, std::string_view content)`: Writes `content` to a file, overwriting it if it exists, and checks both flush and close before returning success.
- `Result<void> appendToFile(const std::filesystem::path& path, std::string_view content)`: Appends `content` to the end of a file and checks both flush and close before returning success.

`utils/scoped_fd.h` defines `ScopedFd`, which owns one file descriptor and cannot be copied or moved.

- `explicit ScopedFd(int fd) noexcept` takes ownership of `fd`.
- `~ScopedFd()` closes the descriptor if still open.
- `int ScopedFd::get() const noexcept` returns the descriptor or `-1` after closing it.
- `int ScopedFd::close() noexcept` releases the descriptor and returns the result of closing it, or zero if already closed.

### Filesystem Manipulation

Include `utils/filesystem_operations.h` for these functions and directory traversal.

`copyFile`, `moveFile` and `createSymlink` return `UtilsError::invalidArgument` without creating directories if the destination is empty, ends in a slash, or has `.` or `..` as its last component.

- `Result<void> createDirectories(const std::filesystem::path& path)`: Creates all directories in the specified path.
- `Result<void> createSymlink(const std::filesystem::path& targetPath, const std::filesystem::path& linkPath)` creates a symbolic link.
- `Result<std::filesystem::path> readSymlink(const std::filesystem::path& linkPath)` reads a symbolic link's target.
- `Result<void> remove(const std::filesystem::path& path, bool recursive = false)` removes a file, symbolic link, or directory. With `recursive` set to `true`, it also removes the contents of a directory.
  - A final `.` or `..` returns `UtilsError::invalidArgument` without deleting anything, even with trailing slashes.
  - A trailing slash requires a directory or a symbolic link. Other entries return `UtilsError::notADirectory`. Removing `link/` removes only the link, even if it dangles or points to a directory.
- `Result<std::filesystem::path> createTemporaryFile(std::string_view prefix = "", std::string_view suffix = "")`: Creates a unique temporary file with mode `0600` (and `O_CLOEXEC`) inside the system temporary directory. Rejects a `prefix` or `suffix` containing `'/'` or an embedded NUL byte with `UtilsError::invalidArgument`, and returns an error if the temporary directory is unavailable.
- `Result<std::filesystem::path> createTemporaryDirectory(std::string_view prefix = "")`: Creates a unique temporary directory with mode `0700` inside the system temporary directory. Rejects a `prefix` containing `'/'` or an embedded NUL byte with `UtilsError::invalidArgument`, and returns an error if the temporary directory is unavailable.
- `Result<std::vector<std::filesystem::path>> listDirectory(const std::filesystem::path& path)`: Lists all entries (files and directories) within a directory. A missing path returns `UtilsError::fileNotFound`, and anything that is not a directory returns `UtilsError::notADirectory`.
- `Result<void> copyFile(const std::filesystem::path& source, const std::filesystem::path& destination)` copies a file from `source` to `destination`. Like `cp`, it writes into an existing destination, so a failed copy can leave it incomplete.
- `Result<void> moveFile(const std::filesystem::path& source, const std::filesystem::path& destination)` moves or renames a file or symbolic link. It checks `source` without following links before creating destination directories, so a missing source returns `UtilsError::fileNotFound` and creates nothing. It returns `UtilsError::invalidArgument` if `destination` is `source` itself, another name of the same file, or the file that the symbolic link `source` leads to. A destination symbolic link can be replaced with its target.
  - If `report` is a regular file, passing `report/` or `report/child` as `source` returns `UtilsError::notADirectory`.
  - Across filesystems, `moveFile` copies a regular file or symbolic link to a hidden name in the destination directory and refuses to move directories. It preserves regular file permissions and modification time but drops the set-user-ID and set-group-ID bits.
  - If `source` is a regular file and has a different device, inode, size, or modification time after the copy, `moveFile` returns `std::errc::device_or_resource_busy` and leaves both paths untouched.
  - The staged copy replaces `destination` before `moveFile` removes `source`. If that removal fails, `moveFile` returns the error and both copies remain.

### Path Information and Status

Include `utils/filesystem_attributes.h` for status and permissions.

- `Result<uintmax_t> getFileSize(const std::filesystem::path& filePath)`: Gets the size of a file in bytes.
- `Result<bool> exists(const std::filesystem::path& path)`: Checks if a file or directory exists. Returns an error if status cannot be determined.
- `Result<bool> isSymlink(const std::filesystem::path& path)` checks whether the path itself is a symbolic link.
- `Result<bool> isFile(const std::filesystem::path& path)`: Checks if a path points to a regular file. Returns `false` if the path does not exist, or an error for other failures.
- `Result<bool> isDirectory(const std::filesystem::path& path)`: Checks if a path points to a directory. Returns `false` if the path does not exist, or an error for other failures.
- `Result<bool> isReadable(const std::filesystem::path& path)`: Checks if the calling user may read the file or folder. Returns an error when the path cannot be checked, for example because it does not exist.
- `Result<bool> isWritable(const std::filesystem::path& path)`: Checks if the calling user may write to the file or folder. Returns an error when the path cannot be checked, for example because it does not exist.
- `Result<bool> isExecutable(const std::filesystem::path& path)`: Checks if the calling user may run the file or enter the folder. Returns an error when the path cannot be checked, for example because it does not exist.

Below a folder that the calling user may not enter, these three return `false`, also for a missing file.

### Permissions

- `Result<std::filesystem::perms> getPermissions(const std::filesystem::path& path)`: Gets the permissions of a file or directory.
- `Result<void> setPermissions(const std::filesystem::path& path, std::filesystem::perms prms)`: Sets the permissions of a file or directory.
- `Result<void> addPermissions(const std::filesystem::path& path, std::filesystem::perms prms)`: Adds specified permissions to a file or directory.
- `Result<void> removePermissions(const std::filesystem::path& path, std::filesystem::perms prms)`: Removes specified permissions from a file or directory.
- `Result<void> chown(const std::filesystem::path& path, const std::string& owner, const std::string& group)`: Changes the owner and group of a file or directory.
  - **Linux**: Resolves the names `owner` and `group` and changes both; an empty name leaves that part as it is. Returns `UtilsError::invalidArgument` for an unknown name or an embedded NUL byte, or the error of the operating system.
  - **Other Platforms**: On non-Linux systems, this function is **unsupported** and will return `UtilsError::unsupportedOperation`.

### Directory Traversal

- `enum class TraversalControl : std::uint8_t { Continue, skipDir, stop }` controls traversal from within the callback.
  - `Continue`: Continue traversal normally.
  - `skipDir`: If the current entry is a directory, do not traverse into it. Continue with its siblings.
  - `stop`: Stop the entire traversal immediately.
- `using TraversalCallback = std::function<TraversalControl(const std::filesystem::directory_entry& entry)>`: The callback function signature. It receives a `directory_entry` and returns a `TraversalControl` value.
- `struct TraversalOptions`: A struct to configure traversal behavior:
  - `bool recursive = true`: Traverse subdirectories.
  - `bool followSymlinks = false`: Follow symbolic links to directories.
  - `bool includeDirectories = true`: Invoke the callback for directory entries.
  - `bool includeFiles = true`: Invoke the callback for file entries.
  - `int maxDepth = -1`: Maximum recursion depth (`-1` for unlimited).
- `Result<void> traverseDirectory(const std::filesystem::path& dirPath, TraversalCallback callback, const TraversalOptions& options = {})`: Traverses a directory, invoking the callback for each entry that matches the options.
  - **Links:** without `followSymlinks` every link is passed to the callback as a file and never entered. With it, links to directories are entered, links that lead nowhere are passed as files, and a directory that is already on the current path is passed to the callback but not entered again.
  - **Errors:** a missing root returns `UtilsError::fileNotFound`, a root that is not a directory `UtilsError::notADirectory`, and an empty callback or a `maxDepth` below `-1` `UtilsError::invalidArgument`. When the callback returns `TraversalControl::stop`, the result is `UtilsError::traversalStopped`. A directory that cannot be opened ends the walk with the operating system's error. Removing a subdirectory during the walk causes no error. The callback may still receive its entry.

**Example: Find all `.cpp` files in a directory**
```cpp
#include "utils/filesystem_operations.h"
#include <iostream>

int main() {
    utils::TraversalOptions options;
    options.includeDirectories = false;

    auto callback = [](const std::filesystem::directory_entry& entry) {
        if (entry.path().extension() == ".cpp") {
            std::cout << "Found C++ file: " << entry.path() << std::endl;
        }
        return utils::TraversalControl::Continue;
    };

    auto result = utils::traverseDirectory("src", callback, options);

    if (!result) {
        std::cerr << "Error during traversal: " << result.error().message() << std::endl;
        return 1;
    }

    return 0;
}
```

## Path Manipulation

Include `utils/path.h`.

- `Result<std::filesystem::path> canonicalPath(const std::filesystem::path& path)`: Returns the canonical path.
- `Result<std::filesystem::path> makeRelative(const std::filesystem::path& path, const std::filesystem::path& base)` makes `path` relative to `base`. An empty argument stands for the current directory. A leading `./` on either argument leaves the result unchanged, even for missing paths.
- `Result<bool> pathsEquivalent(const std::filesystem::path& p1, const std::filesystem::path& p2)` checks whether both paths refer to the same file. Use `result && *result` to confirm equivalence.
- `Result<std::filesystem::path> getAbsolutePath(const std::filesystem::path& path)` returns an absolute path or an error.
- `std::string getFileName(const std::filesystem::path& path)`: Extracts the file name from a path.
- `std::string getFileNameWithoutExtension(const std::filesystem::path& path)`: Extracts the file name without its extension.
- `std::string getFileExtension(const std::filesystem::path& path)`: Extracts the file extension from a path.
- `std::filesystem::path getParentPath(const std::filesystem::path& path)`: Gets the parent path of a given path.
- `std::filesystem::path joinPaths(const std::vector<std::filesystem::path>& paths)`: Joins multiple path components into a single path.
- `bool hasEmbeddedNul(const std::filesystem::path& path)`: Returns `true` if the path's native representation contains an embedded NUL byte.

## String Manipulation

Include `utils/string.h` for string operations and numeric parsing. Case conversion and case-insensitive comparisons use ASCII.

- `std::string trim(std::string_view s)`: Removes leading and trailing whitespace from a string view.
- `bool startsWith(std::string_view s, std::string_view prefix)`: Checks if a string view starts with a specified prefix.
- `bool endsWith(std::string_view s, std::string_view suffix)`: Checks if a string view ends with a specified suffix.
- `bool contains(std::string_view s, std::string_view substring)`: Checks if a string view contains a specified substring.
- `bool startsWithIgnoreCase(std::string_view str, std::string_view prefix)`: Checks if a string view starts with a specified prefix, ignoring case.
- `bool endsWithIgnoreCase(std::string_view str, std::string_view suffix)`: Checks if a string view ends with a specified suffix, ignoring case.
- `bool containsIgnoreCase(std::string_view str, std::string_view subStr)`: Checks if a string view contains a specified substring, ignoring case.
- `std::string toLower(std::string_view s)`: Converts a string view to its lowercase equivalent.
- `std::string toUpper(std::string_view s)`: Converts a string view to its uppercase equivalent.
- `std::string replaceAll(std::string_view s, std::string_view target, std::string_view replacement)`: Replaces all occurrences of a target substring with a replacement substring in a string view.
- `std::string replaceFirst(std::string_view s, std::string_view from, std::string_view to)`: Replaces the first occurrence of a target substring with a replacement substring in a string view.
- `std::string replaceN(std::string_view s, std::string_view from, std::string_view to, size_t count)`: Replaces up to 'count' occurrences of a target substring with a replacement substring in a string view.
- `std::string join(const std::vector<std::string>& parts, std::string_view delimiter)`: Joins a vector of strings into a single string using a specified delimiter.
- `template<typename... Args> std::string format(std::format_string<Args...> fmt, Args&&... args)`: Formats a string using a format string and arguments.
- `std::vector<std::string> split(std::string_view s, char delimiter, bool skipEmpty = false)`: Splits a string view into a vector of strings based on a character delimiter.
- `std::vector<std::string> split(std::string_view s, std::string_view delimiter, bool skipEmpty = false)`: Splits a string view into a vector of strings based on a string view delimiter.

## Numeric Parsing/Validation

Numeric conversions and checks reject multiple leading signs. Integer bases must be between 2 and 36. `defaultRadix` is 10.

- `template<typename TInt> std::optional<TInt> parseInteger(std::string_view text, int base = defaultRadix)` parses an integer and returns `std::nullopt` on failure.
- `bool isInteger(std::string_view s)`: Checks if a string is a decimal integer in the range of `long long`. For another type, call its conversion.
- `bool isFloatingPoint(std::string_view s)`: Checks if a string is a finite number in the range of `double`.
- `Result<long> toLong(std::string_view s, int base = defaultRadix)` converts a string to a `long`.
- `Result<double> toDouble(std::string_view s)`: Converts a string to a `double`.
- `Result<int> toInt(std::string_view s, int base = defaultRadix)` converts a string to an `int`.
- `Result<float> toFloat(std::string_view s)`: Converts a string to a `float`.
- `Result<bool> parseBool(std::string_view s)`: Parses a string into a boolean (`true`, `false`, `1`, `0`).

## System Interaction

Include `utils/system.h`.

- `struct CommandOutput { std::string stdoutStr; std::string stderrStr; int exitCode; }`: Holds command standard output, standard error, and exit code.
- `Result<CommandOutput> executeCommand(std::string_view command)`: Runs the text with `/bin/sh -c` and captures `stdout` and `stderr` separately. `exitCode` is the exit status of the command, or 128 plus the signal number when a signal ended it. If the status is no longer available (`waitpid` reports `ECHILD`), the function still returns both streams with `exitCode` set to `-1`. The function waits until every process that has inherited the two streams closes them, so redirect both for a program that the command leaves in the background, as in `server > log 2>&1 &`. Returns `UtilsError::invalidArgument` for an empty text or an embedded NUL byte, and the error of the operating system when the shell cannot be started. A program that the shell cannot find or run is not such an error: for a single command without redirections, `exitCode` is then 127 or 126, and `stderrStr` holds the message. The caller must escape text from outside, or it can run any command.
- `Result<std::string> getEnv(std::string_view name)`: Retrieves the value of an environment variable. Returns `UtilsError::envVarNotFound` when the variable does not exist, and `UtilsError::invalidArgument` for invalid names.
- `Result<void> setEnv(std::string_view name, std::string_view value)`: Sets an environment variable. Returns `UtilsError::invalidArgument` for invalid names/values.
- `Result<void> unsetEnv(std::string_view name)`: Unsets an environment variable. Returns `UtilsError::invalidArgument` for invalid names.
- `Result<std::filesystem::path> getCurrentWorkingDirectory()`: Gets the current working directory.
- `Result<void> setCurrentWorkingDirectory(const std::filesystem::path& path)`: Sets the current working directory and validates that the path argument is non-empty.

## Time Utilities

Include `utils/time.h`.

- `Result<std::chrono::system_clock::time_point> getCurrentSystemTime()`: Gets the current system time.
- `Result<std::chrono::steady_clock::time_point> getCurrentSteadyTime()`: Gets the current steady time.
- `Result<std::string> formatTimestamp(std::chrono::system_clock::time_point tp, const std::string& formatStr)`: Formats a timestamp in UTC using `std::put_time` format specifiers. Do not use `%s`, for which the C library assumes local time.
- `Result<std::chrono::system_clock::time_point> parseTimestamp(const std::string& timestampStr, const std::string& formatStr)`: Parses the whole input as UTC using `std::get_time` format specifiers, such as `%Y-%m-%d %H:%M:%S`. The `%Z` specifier accepts only `UTC` and `GMT`. `%y` takes up to four digits, so write `%Y%m%d` rather than `%y%m%d`. In some locales `%c` contains a zone too, and that zone is not checked. Month, day and hour can use one digit, and a format without a day means the first of the month. A week number sets the date only together with a weekday, a day of the year (`%j`) only without one, and `AM` or `PM` sets the hour only with `%I`. Otherwise they must agree with the parsed time. Invalid dates are rejected, and dates outside the range of `system_clock` return `UtilsError::outOfRange`.
- `Result<std::string> formatElapsedTime(long long seconds)` formats a duration such as `1h 2m 3s`. Negative durations return `UtilsError::invalidArgument`.
- `Result<std::string> formatTimestamp(long long unixTimestamp)`: Formats Unix seconds in UTC as `YYYY-MM-DD HH:MM:SS`. Negative seconds represent dates before 1970. The supported range is set by the platform's UTC calendar conversion.

## Unit Tests

See [`tests/utils/`](../tests/utils/), including [`file.cpp`](../tests/utils/file.cpp), [`filesystem_operations.cpp`](../tests/utils/filesystem_operations.cpp) and [`types.cpp`](../tests/utils/types.cpp).
