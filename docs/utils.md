# Utilities

The helpers in [`include/utils/`](../include/utils/) are in the namespace `process_analyzer::utils`. They exist for the program itself and can change in any version, except `Result` and the errors in `utils/types.h`.

## Errors (`utils/types.h`)

`Result<T>` is `std::expected<T, std::error_code>`.

- `std::error_code make_error_code(UtilsError e)` — converts a `UtilsError` to an error code.
- `const UtilsErrorCategory& utilsErrorCategory()` — returns the shared error category (`name()`, `message(int)`, `default_error_condition(int)`).

| `UtilsError` | Message | `std::errc` |
| --- | --- | --- |
| `none` | No error | (default condition) |
| `fileNotFound` | File or directory not found | `no_such_file_or_directory` |
| `permissionDenied` | Permission denied | `permission_denied` |
| `analyzerPermissionDenied` | Analyzer: Permission denied | `permission_denied` |
| `analyzerProcessNotFound` | Analyzer: Process not found | `no_such_process` |
| `invalidArgument` | Invalid argument | `invalid_argument` |
| `analyzerParsingError` | Analyzer: Parsing error | `invalid_argument` |
| `outOfRange` | Value out of range | `result_out_of_range` |
| `ioError` | I/O error | `io_error` |
| `fileTooLarge` | File is too large to process | `file_too_large` |
| `notADirectory` | Not a directory | `not_a_directory` |
| `unknownError` | Unknown error | (none) |

Other OS errors keep their `std::generic_category()` code; compare them with `std::errc`. None of these codes implies `std::errc::operation_not_permitted`.

## Internal Helpers

`utils/core.h` includes `types.h`, `file.h`, `path.h`, `string.h`, and `time.h` (all except `scoped_fd.h`).

### `utils/file.h`

- `Result<std::string> readTextFile(const std::filesystem::path& path)` — reads a file into a string.
- `Result<std::string> readTextFileAt(int directoryFd, const std::filesystem::path& name, std::size_t limit = std::string::npos)` — reads at most `limit` bytes of a file relative to an open directory.

### `utils/scoped_fd.h`

- `ScopedFd` — owns one file descriptor (non-copyable, non-movable): `explicit ScopedFd(int descriptor) noexcept`, `~ScopedFd()`, `int get() const noexcept`, `int close() noexcept`.

### `utils/path.h`

- `bool hasEmbeddedNul(const std::filesystem::path& path)` — returns `true` if the path contains a NUL byte.

### `utils/string.h`

`defaultRadix` is `10`. Case operations are ASCII-only.

- `template <typename TInt> std::optional<TInt> parseInteger(std::string_view text, int base = defaultRadix)` — parses an integer in base 2–36 without throwing.
- `std::string trim(std::string_view s)` — removes leading and trailing ASCII whitespace.
- `bool containsIgnoreCase(std::string_view str, std::string_view subStr)` — checks for a substring, ignoring ASCII case.
- `std::string toLower(std::string_view s)` — converts ASCII letters to lowercase.
- `std::string toUpper(std::string_view s)` — converts ASCII letters to uppercase.
- `std::string replaceAll(std::string_view s, std::string_view target, std::string_view replacement)` — replaces every occurrence of `target`.
- `std::string join(const std::vector<std::string>& parts, std::string_view delimiter)` — joins strings with `delimiter`.
- `std::vector<std::string> split(std::string_view s, char delimiter, bool skipEmpty = false)` — splits on one byte, keeping empty fields by default.
- `Result<long> toLong(std::string_view s, int base = defaultRadix)` — parses a `long` in base 2–36 (trims whitespace, allows one leading `+`).
- `Result<double> toDouble(std::string_view s)` — parses a finite `double` (trims whitespace, allows one leading `+`).

### `utils/time.h`

- `Result<std::string> formatTimestamp(std::chrono::system_clock::time_point tp, const std::string& formatStr)` — formats a time point in UTC with `std::put_time` (avoid `%s`).
- `Result<std::string> formatTimestamp(long long unixTimestamp)` — formats Unix seconds in UTC as `YYYY-MM-DD HH:MM:SS` (negative values before 1970).
- `Result<std::string> formatElapsedTime(long long seconds)` — formats a non-negative duration such as `1h 2m 3s`.
