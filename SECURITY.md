# Security Policy

## Supported versions

Security fixes go into the newest version only.

## Reporting a vulnerability

Report a security problem privately using "Report a vulnerability" on the [GitHub Security page](https://github.com/eserlxl/processAnalyzer/security) of this repository. If that button is missing, open an issue that says only that you found a security problem, without any detail, and wait for a private way to send it.

Report bugs and all other problems as a public [GitHub issue](https://github.com/eserlxl/processAnalyzer/issues).

## What to include

- The output of `processAnalyzer --version`.
- Your Linux distribution and kernel version.
- The exact command you ran.
- What happened.

Remove passwords and secrets from command lines and environments before you send a report.

## What counts as a security problem

- Data of another process that makes `processAnalyzer` crash, hang, or control the terminal (for example, a command line or filename whose escape sequences run in the terminal).
- An action on the wrong process (for example, `signal` sending a signal to a different process after PID reuse instead of stopping).
- More rights than the caller has (for example, `processAnalyzer` reads or changes something that its user may not).

## What does not count

- `processAnalyzer` shows what the kernel lets its user read (for example, command lines or process metadata of other users that `/proc` exposes).
- `--field` and CSV output contain the raw bytes of names, arguments, and paths, because they are made for other programs and not for a terminal.
- Text reports are UTF-8 in every locale. A terminal with an 8-bit character set, such as ISO 8859-9, can take a byte of a letter for a control code.
- `renice` and `affinity` use the numeric PID, so they can reach a new process that has reused it. So can `signal`, but only on Linux before 5.3, in a build with a C library that does not know `pidfd_open`, or where a system call filter blocks that call.
