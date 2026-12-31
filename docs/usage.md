# Usage Guide for processAnalyzer

This document provides detailed instructions for using the `processAnalyzer` command-line interface (CLI). For C++ library usage, see the [Code Examples](code-examples.md).

On GitHub, the branch `main` can describe more than your version has. Open this page at the tag of the version that `processAnalyzer --version` prints, for example [`v1.0.0`](https://github.com/eserlxl/processAnalyzer/blob/v1.0.0/docs/usage.md).

---

## 📑 Table of Contents

- [Getting Started](#-getting-started)
- [Commands](#-commands)
  - [`list`](#list-command)
  - [`show`](#show-command)
  - [`system`](#system-command)
  - [`top`](#top-command)
  - [`summary`](#summary-command)
  - [Process Management](#process-management-commands)
- [Options Reference](#%EF%B8%8F-options-reference)
  - [Filtering Options](#filtering-options)
  - [Sorting Options](#sorting-options)
  - [Sort Field Reference](#sort-field-reference)
  - [Output Control](#output-control)
  - [Column Reference](#column-reference)
  - [Command JSON Formats](#command-json-formats)
  - [Inspection Options](#inspection-options)
  - [General Options](#general-options)
- [Exit Status](#exit-status)
- [Safety](#safety)
- [Practical Examples](#-practical-examples)
  - [Basic Process Listing](#basic-process-listing)
  - [Advanced Filtering and Sorting](#advanced-filtering-and-sorting)
  - [Detailed Process Inspection](#detailed-process-inspection)
  - [Custom Output Formats](#custom-output-formats)

---

## 🚀 Getting Started

The `processAnalyzer` CLI allows you to monitor and inspect running processes. The basic syntax is:

```text
processAnalyzer [command] [options]
```

-   **`[command]`**: The action to perform, such as `list` or `show`. If no command is provided, `list` is used by default.
-   **`[options]`**: Flags to filter, sort, limit, or format the output.

The CLI reports unsupported options and conflicting combinations on standard error and exits with status 2.
Use `help`, `--help`, or `-h` to display help, and `--version` or `-V` to print the program version. The flags also work after a command other than `help`.
Run examples that start with `./processAnalyzer` from the build directory.

**Common Commands:**

-   `./processAnalyzer list`: List all readable processes.
-   `./processAnalyzer show <PID>`: Get detailed information about a specific process (also `show --pid <PID>`).
-   `./processAnalyzer system`: Show system-wide information (memory, CPU load, disk, network).
-   `./processAnalyzer --help`: Display all available commands and options.

---

## 🔎 Commands

### `list` Command

The `list` command filters and sorts readable processes. It is the default
command. `name <text>` and `user <username>` apply `--name` and `--user` with the
brief columns. All three commands show every match by default. Use `--count N`
to keep the first N matches after sorting.

Each row represents one process. For individual threads, use
`show <PID> --threads` or `ps -L`. Processes can end while the list is made.
The mounted `/proc` determines which processes are visible. A container can
have a private PID namespace or share one with other containers or the host.

```bash
# Show the five processes owned by www-data that use the most resident memory
./processAnalyzer list --user www-data --sort-by rss --sort-order desc --count 5
```

### `show` Command

The `show` command reports details for one process (`show <PID>`,
`show --pid <PID>` / `-p <PID>`, or `pid <PID>`). Inspection options add ancestors,
children, descendants, open files, sockets, threads, environment, maps, limits,
cgroups, affinity, and live performance. Some details require `sudo` (see [Safety](#safety)).

The vertical output includes PID, PPID, UID, user, name, state, nice value, RSS memory (KB), virtual memory (KB), swap memory (KB), thread count, start time (UTC), elapsed time, executable path, working directory, CPU user time (s), CPU kernel time (s), I/O read bytes, I/O write bytes, and the recorded command line (up to 128 KiB).

With `hidepid` or systemd's `ProtectProc`, even root can lack access.
For a hidden PID, `show` can report no such process (status 1). If access to
the PID directory or its `stat` file is denied, `show` reports permission denied
(status 3). The `$$` examples assume `/proc` uses the shell's PID namespace.
If it shows another namespace, take the PID from `list`.

```bash
# Inspect the current shell, including its children and open files
./processAnalyzer show --pid "$$" --children --open-files

# Trace the current shell back through its parents
./processAnalyzer show "$$" --ancestors
```

### `system` Command

The `system` command prints a snapshot of system-wide resource usage (`./processAnalyzer system`).
Use `--output json` for one snapshot or `--output ndjson` for one JSON object
per line. Both formats include the same fields and units.
Use `--sample MS` to set the sample length for CPU usage and all rates.
The default is 200 ms.

**Output sections:**
- **System Information** — hostname, OS name, kernel version, and uptime.
- **Load Average** — 1-minute, 5-minute, and 15-minute load averages.
- **CPU Usage** — overall CPU utilization percentage, the shares of I/O wait and steal (`cpu_iowait_percent` and `cpu_steal_percent` in JSON), and per-logical-CPU breakdown. Total CPU usage is the share of the whole machine (0–100%), and each core line is the share of that one CPU (0–100%); compare with [`top`](#top-command). I/O wait is idle time in which a process waited for a disk. Steal is time that the host of a virtual machine used for others, and it counts as busy. JSON adds the times since boot in clock ticks (`cpu_ticks`), so that a script can compute the usage between two calls; `getconf CLK_TCK` prints the ticks per second (usually 100). `guest` is part of `user`, and `guest_nice` is part of `nice`.
- **Memory (MiB)** — total, free, available (what new programs can use), buffers, cached RAM (`free` also counts reclaimable kernel memory as cache); swap total and free (if swap is present).
- **Disk Usage** — total, free, and available space (in GiB, or MiB below 1 GiB), mount point, and device of each filesystem with nonzero capacity. This includes `overlay` and FUSE mounts but excludes `tmpfs`, `squashfs` and [kernel virtual filesystems](api-reference.md#system-wide-information--statistics). JSON adds the filesystem type and names the source `mount_source`. As in `df`, available is what ordinary users can still write. The space of a read-only mount is still reported, although nothing can be written there. `system` skips entries where `statvfs()` fails, for example when you cannot search a parent directory. Octal escapes in `/proc/mounts` paths are decoded, and when several mounts share a path only the last is used. Each bind mount has a row of its own with the numbers of the whole filesystem. An unresponsive network mount can still block `statvfs()`, as with `df`.
- **Network Interfaces** — for each network interface: RX/TX bytes and packets. JSON adds the counts of errors and dropped packets. The counters belong to the current network namespace.
- **Network Interface Rates** — per-interface RX/TX bytes per second in the current network namespace. JSON adds the packets per second.
- **Disk I/O Stats** — for each block device: reads, writes, sectors read, sectors written (512 bytes each). JSON adds the merged requests, the time that all reads and all writes took, the requests in progress, how long there were any (`io_time_ms`), and the same time weighted by their number (`weighted_io_time_ms`). The same disk can appear in several rows (disk, partition, mapped device), so do not add rows together.
- **Disk I/O Rates** — per-device reads and writes per second. JSON adds the sectors read and written per second. As in Disk I/O Stats, do not add rows together.
- **System Activity** — total context switches, interrupts, and processes and threads created since boot.
- **System Activity Rates** — context switches, interrupts, and processes and threads created per second.

In a container, uptime, load, CPU, memory, disk I/O, and activity are those of the
whole machine, not the limits of the container, unless a tool such as LXCFS
replaces these files of `/proc` or a time namespace shifts the uptime. The
hostname, the OS name, the filesystems, and the network interfaces are those that
the container sees.
In every format, `system` prints the sections it can read and reports failures
on standard error. If no section can be read, it prints nothing and exits
with status 3. When swap is disabled, the text report leaves it out.
JSON and NDJSON give `swap_total` and `swap_free` as 0 in that case. They give
memory in KB, filesystem space in bytes, and rates that can have a fraction.
See [`system` JSON](#system-json) for every key.

For **live monitoring**, pass `--watch [SECONDS]` with text or NDJSON output.
Add `--iterations N` to stop after `N` reports, as described under [`top`](#top-command).

```bash
./processAnalyzer system --watch 1
./processAnalyzer system --sample 1000 --watch 2
```

---

### `top` Command

By default, `top` ranks processes by their share of one CPU during the sample,
as `top(1)` does. 100% means one CPU was busy the whole time, and a process with
four busy threads shows 400%. There is no upper limit. `ps` uses the same scale,
but shows the average since the start of the process. By contrast, `system`
reports the whole machine from 0 to 100% and each CPU from 0 to 100%; on a
four-CPU machine, 400% in `top` matches 100% total in `system`.
For CPU and I/O rankings, `top` applies filters first, waits between scans
(500 ms by default) and measures the time between reads for each process. The
columns show each process after the wait, so `--state R` can list one that sleeps
by then. Within a sample, `top` skips a PID if its directory in `/proc` disappears
or its start time changes. A process that starts during the sample is missing too,
so many short commands can keep a CPU busy without a row of their own.
`system --sample 500` shows the use of each CPU and, as `Forks/s`, the number of
new processes and threads per second.
A zombie can still appear until its parent collects it. In all three rankings,
ties stay in ascending PID order.

**Syntax:**
```bash
./processAnalyzer top
```

It lists up to 15 processes with their PID, live CPU%, and name — useful for
quickly spotting the heaviest consumers during performance diagnosis.

**Options:**
- `--count N` — limit the output to the top `N` processes (default 15).
- `--io` — rank by the sum of the `read_bytes` and `write_bytes` rates in bytes per second, including cancelled writes. The table shows `Read B/s`, `Write B/s`, then `CPU%` from the same sample. When a window has no room for `CPU%` beside the names or the `--columns`, a frame of `--watch` leaves it out. When a parent collects a child's exit status, it inherits the child's I/O counters. A shell can therefore rank high without writing anything itself. Processes with unreadable I/O counters come last. Their rates appear as `N/A` in text and `null` in JSON and NDJSON. Their CPU share still appears. A note on standard error explains this. Without root, expect this for other users' processes and some of your own, such as set-user-ID programs.
- `--mem` — rank by resident memory (no sampling delay). Cannot be combined with `--io` or `--sample`.
- `--sample MS` — set the sample length for CPU or disk I/O. Use whole milliseconds from 1 to 2147483647, as for `system`. Longer samples smooth out brief spikes. CPU time counts in clock ticks (usually 10 ms each), so a single tick in a sample of 20 ms already shows as 50%. Reading the processes before and after the sample takes a few milliseconds more, and rates use the time measured for each process.
- `--columns <col1,col2,...>` — keep the PID and ranking values, then show the chosen [list columns](#column-reference) in place of the name. Include `name` to keep it. The PID and, with `--mem`, RSS appear only once, even if selected.
- `--no-truncate-cmdline` — show the entire recorded command line (up to 128 KiB) in the `cmdline` column of the `top` table.
- `--output json` — emit the ranking as a JSON array instead of a table (see [`top` JSON](#top-json)).
- `--output ndjson` — write one JSON object per process per line in rank order. Every process in the ranking has the same `report_time`. An empty ranking writes nothing.
- `--watch [SECONDS]` — repeat `top`, `system`, or `summary` every `SECONDS` whole seconds (2 by default). If a report takes longer, the next starts at once. Missed frames are skipped. Use text or `--output ndjson`. You cannot combine `--watch` with `--output json`.
- `--iterations N` — stop `--watch` after `N` reports. Use a whole number from 1 to 2147483647. In `top`, `--count` limits the rows in each report.
- All [filters](#filtering-options), including connection filters, work in all three modes. When one is set, the heading of the table says `filtered`. With `--watch`, `top` checks them again for each report.

`top --pid <PID> --watch 1` follows the PID (`show` has no `--watch`). The watch
continues after an empty frame and can show a different process if Linux reuses
the PID. To save samples, run `top --pid <PID> --columns name,start-ticks --watch 1 -o ndjson`
and [compare `pid` and `start_ticks`](#output-control).

```bash
./processAnalyzer top --columns user,cmdline
./processAnalyzer top --io --count 10
./processAnalyzer top --io --sample 100
./processAnalyzer top --pid 241,270
./processAnalyzer top --output json
./processAnalyzer top --watch 2
./processAnalyzer top --user www-data --count 10
./processAnalyzer top --local-port 8080 --watch
```

Select `cmdline` only when it is safe to display arguments. They can include
passwords. An empty or unreadable command line gives an empty field. The table
cuts the command line to at most 40 terminal columns, and to less when the other
columns need the space. A frame of `--watch` on a terminal has the width of the
window, and every other table 80 columns. A trailing `~` marks a cut. With
`--no-truncate-cmdline`, the command line stays whole, and a frame has the layout
of every other table. In a complete report, many columns or long command lines can
still wrap.

**Watch frames**

The first report starts immediately. By default the watch runs until you
interrupt it or a failure ends it. With `--iterations N`, it stops after
`N` reports without waiting after the last one. Each report counts, even
when an empty `top` ranking produces no NDJSON lines or `summary` reports
zero matches.

With `--output ndjson`, `top`, `system`, and `summary` flush each report as soon as it is ready.
They never clear the screen, shorten a report or add blank lines, even on a terminal.
To record ten summaries five seconds apart, run this command.

```bash
./processAnalyzer summary --watch 5 --iterations 10 -o ndjson > run.ndjson
```

To record CPU rankings once a minute, run the first command, stop it with
Ctrl-C, then read the file with `jq`.

```bash
./processAnalyzer top --watch 60 --output ndjson >> top.ndjson
jq -c '{report_time, pid, name, cpu_percent}' top.ndjson
```

Each report covers only its own sample, which is half a second by default. To
cover the whole minute, use `--sample 60000 --watch 60`. Processes that start or
end within that minute are then missing.

If you stop the command while it writes, the last line can be incomplete.
Messages go to standard error, so keep that stream out of the file.
`report_time` has whole seconds, so two reports can have the same value.

Redirected text separates frames with an empty line and contains no screen controls.
In text mode on a terminal, the previous frame stays visible during each reading.
All three commands check the window size and clear the screen
just before the new frame appears. They leave room for the cursor and messages.
`top` shows the heading, the table header and as many of the highest-ranked
processes as fit. In `system` and `summary`, each section gets a heading.
The sections then take turns using the remaining rows, starting at the top.
With fewer than two rows for each section of `system`, only the first sections appear, each with at least one value.

`(+3 lines)` after a heading means three lines are missing. A final `~` marks
a cut line. For a complete report, run the command without `--watch` or
send its output to a file or pipe. Frames also stay complete when the window
size is unknown or you use `top --no-truncate-cmdline`.

### `summary` Command

`summary` counts only readable processes, skipping those whose `/proc/<pid>/stat`
it cannot read. It reports the total count, counts by state, zombies, threads,
and sums of resident (RSS) and virtual memory. Total RSS can count shared pages
several times, once per process that has them resident. Use any
[filter](#filtering-options) to select the processes to count. The heading of the
text report then says `filtered`.
For a single report, use text, `--output json`, or `--output ndjson` (see [`summary` JSON](#summary-json)).
With `--watch [SECONDS]`, `summary` applies the filters again for each report.
It prints zero totals when nothing matches. These reports count toward `--iterations N`.
Use text or `--output ndjson`, as for [`top`](#top-command).

```bash
# Summary of readable processes
./processAnalyzer summary

# Processes, threads, and memory of one user
./processAnalyzer summary --user www-data

# Check the number and memory of the nginx processes every five seconds
./processAnalyzer summary --name nginx --watch 5

# Count each process with an established connection once
./processAnalyzer summary --net-state established

# Machine-readable JSON (a single object) for automation
./processAnalyzer summary --output json
```

### Process Management Commands

These commands take a process ID (the main thread's ID) and report
`Process not found` for any other thread ID. They change process state
and typically require sufficient privileges (run with `sudo` when
targeting a process you do not own). They refuse a `/proc` of another PID
namespace, such as the `/proc` of the host inside a container, because the same
PID can name a different process there. `renice` and `affinity` always use the
numeric PID. If Linux reuses the PID between the check and the operation, the
new process can be affected.

In these examples, replace `PID` with the number of the process you intend to control.

#### `signal` Command

Supply both a PID and a signal number or name. Signal names are case-insensitive
and the `SIG` prefix is optional. Only this process gets the signal, not its children.
A successful signal 0 probe reports that the process exists and can be signaled.
A PID file descriptor keeps the signal from a process that reuses the PID. The
command sends by PID only when `pidfd_open` is missing or a system call filter
blocks it.

```bash
./processAnalyzer signal PID TERM     # graceful termination
./processAnalyzer signal PID KILL     # force kill (same as signal 9)
./processAnalyzer signal PID 9        # numeric form
./processAnalyzer signal PID 0        # existence/permission probe (sends nothing)
```

#### `renice` Command

Set the nice value of a process's main thread (`-20` highest priority through
`19` lowest). Its other threads keep theirs. Lowering the value generally requires
elevated privileges.

```bash
./processAnalyzer renice PID 10       # deprioritize
sudo ./processAnalyzer renice PID -5  # raise priority (needs privileges)
```

#### `affinity` Command

Pin a process's main thread to a set of CPU cores. Its other threads keep theirs.
The CPU list accepts individual indices from 0 to 1023 and inclusive `a-b` ranges;
the set is sorted and de-duplicated. The command prints the CPUs that the kernel
set, without those that do not exist or are not allowed. Read the current affinity
with `show --pid <PID> --affinity`.

```bash
./processAnalyzer affinity PID 0,2-3  # restrict to CPUs 0, 2, and 3
./processAnalyzer affinity PID 0      # pin to a single CPU
```

---

## ⚙️ Options Reference

A long option can also take its value as `--option=VALUE`.
Text filters (`--name`, `--user`, `--cmdline`, `--exec-path`, `--cwd`,
`--open-file`, `--local-addr`, `--remote-addr`, and all `-regex` filters) take
the next word as their value, even if it starts with `-`. The `name` and
`user` commands reject an argument that starts with `-`. Use
`list --brief --name TEXT` or `list --brief --user TEXT` to keep the same columns.

Give each filter option, including `-p`/`--pid`, at most once. For other options,
the last value counts. This also applies when you mix `-o` and
[`--output`](#output-control).

### Filtering Options

`list`, `name`, `user`, `top`, and `summary` accept these filters. The arguments to
`name` and `user` already set their filters, so `name` rejects `--name` and `user`
rejects `--user` and `-u`.

Regular expression filters are case-sensitive and use the ECMAScript syntax of
C++ `std::regex`. The characters `|`, `(`, `{` and `+` are special without a
backslash, as in `grep -E`: `--name-regex '^(fire|chrom)'`. A word boundary is
`\b`, while `\<` and `\|` stand for the characters `<` and `|`.

Searches by process name, command line, executable path, working directory,
or open file leave out the running `processAnalyzer`, like `pgrep`.
A `sudo` or shell that started it can still match. A search by user alone
can include `processAnalyzer`.
Command line searches and sorting use the same recorded text, at most the
first 128 KiB.
To look for two strings in any order, use
`--cmdline-regex '^(?=.*java)(?=.*worker)'`, and to leave out a text such as
`debug`, use `'^(?!.*debug).*java'`. Without the `^`, this can take seconds for long command
lines. A pattern with a back-reference (such as `\1`) can also take very long on
some command lines, because the regular expression library has no fast way for
it. A `.` matches no line break. If the command line can contain a script of
several lines, write `[\s\S]` instead. A letter outside ASCII counts as several
characters, none of them a letter for `\b`: write `(ğ|ş)` instead of `[ğş]`.

| Option | Description | Example |
| :--- | :--- | :--- |
| `--pid <pid,...>`, `-p <pid,...>` | Match any of the listed positive PIDs. Separate them with commas and no spaces. | `--pid 241,270` |
| `--subtree <pid>` | Match one positive PID and all its descendants. | `--subtree 241` |
| `--ppid <pid>` | Filter by Parent Process ID. | `--ppid 1` |
| `--name <name>` | Match a substring of the process name, ignoring ASCII case. Linux cuts the names of user processes to 15 bytes, and a script started as `python3 worker.py` has the name `python3`. Look for these with `--cmdline`. | `--name nginx` |
| `--user <user>`, `-u <user>` | Filter by username, or by user ID if no account has that name. An unknown name gives a note on standard error. | `--user root` |
| `--uid <N>` | Filter by numeric user ID from 0 to 4294967294. | `--uid 1000` |
| `--state <char,...>`, `-s <char,...>` | Match any listed state. Separate letters with commas and no spaces. Each state counts once. Accepted letters are R, S, D, T, t, Z, X, x, K, W, P, and I. Lowercase t selects a tracing stop. Other lowercase letters are converted to uppercase. | `--state R,D` |
| `--cmdline <text>` | Filter by command-line substring. | `--cmdline worker` |
| `--exec-path <text>` | Filter by executable path substring. | `--exec-path /usr/bin` |
| `--cwd <text>` | Match a case-sensitive substring of the working directory. | `--cwd /mnt/backup` |
| `--open-file <text>` | Match a case-sensitive substring of an open descriptor target. | `--open-file '(deleted)'` |
| `--name-regex <pattern>` | Filter by process name, which Linux cuts to 15 bytes for user processes, using a regular expression. | `--name-regex '^python3?$'` |
| `--cmdline-regex <pattern>` | Filter by command line using a regular expression. | `--cmdline-regex '\.py$'` |
| `--exec-path-regex <pattern>` | Filter by executable path using a regular expression. | `--exec-path-regex '/bin/python3(\.\d+)?$'` |
| `--cwd-regex <pattern>` | Match the working directory with a regular expression. | `--cwd-regex '^/mnt/backup(/.*)?$'` |
| `--open-file-regex <pattern>` | Match an open descriptor target with a regular expression. | `--open-file-regex '^/mnt/backup(/.*)?$'` |
| `--min-rss <KB>` | Minimum resident set size in KB. | `--min-rss 51200` |
| `--max-rss <KB>` | Maximum resident set size in KB. | `--max-rss 102400` |
| `--min-vm <KB>` | Minimum virtual memory size in KB. | `--min-vm 1024` |
| `--max-vm <KB>` | Maximum virtual memory size in KB. | `--max-vm 524288` |
| `--min-threads <N>` | Minimum thread count. | `--min-threads 4` |
| `--max-threads <N>` | Maximum thread count. | `--max-threads 16` |
| `--min-priority <N>` | Minimum [kernel priority](#column-reference) (signed; lower = higher priority). This is not the nice value. | `--min-priority 0` |
| `--max-priority <N>` | Maximum kernel priority. | `--max-priority 19` |
| `--local-port <port>` | Filter by local socket port (1–65535), including listening sockets. | `--local-port 8080` |
| `--remote-port <port>` | Filter by remote port (1–65535). | `--remote-port 443` |
| `--local-addr <text>` | Match a substring of a socket's local address. | `--local-addr 127.0.` |
| `--local-addr-regex <pattern>` | Match the local address with a regular expression. | `--local-addr-regex '^::$'` |
| `--remote-addr <text>` | Filter by a connection's remote address (substring). | `--remote-addr 10.0.0` |
| `--remote-addr-regex <pattern>` | Filter by remote address using a regular expression. An IPv6 socket shows an IPv4 client as `::ffff:192.168.1.5`. | `--remote-addr-regex '^(::ffff:)?192\.168\.'` |
| `--net-protocol <proto,...>` | Match TCP or UDP over IPv4, or TCP6 or UDP6 over IPv6. Separate names with commas and no spaces. Case, order, and repetitions do not matter. | `--net-protocol tcp,tcp6` |
| `--net-state <state>` | Filter by connection state. Accepted names are ESTABLISHED, SYN_SENT, SYN_RECV, FIN_WAIT1, FIN_WAIT2, TIME_WAIT, CLOSE, CLOSE_WAIT, LAST_ACK, LISTEN, CLOSING, UNKNOWN, and UNCONN. Names are case-insensitive. A UDP socket that waits for data is UNCONN, not LISTEN. | `--net-state listen` |

Use `summary --subtree PID` to see the memory of a service and all its
workers. Shared pages can count more than once in the RSS sum. For a service
with PID 241, these commands show its totals, watch its busiest processes,
and display the tree with memory use.

```bash
./processAnalyzer summary --subtree 241
./processAnalyzer top --subtree 241 --watch
./processAnalyzer list --subtree 241 -o tree --columns pid,user,rss
```

Other filters apply to each process in the tree. A child can match even if its
parent does not. A missing root gives no matches and a single report exits
with status 1. A watch finds the tree again for each report, so new children
can appear. If the PID is reused between reports, the watch follows the new
process.

The tree follows the current parents. When the parent of a worker ends, another
process, often PID 1, adopts the worker, and the tree no longer includes it. For a
systemd service, `systemctl status NAME` lists the PIDs of all its processes. Pass
them to `summary --pid 241,270`. A program that entered a container later, as with
`docker exec`, is not below the first process of the container either.
`docker top NAME` lists the PIDs of both.

Use `list --state R,D` to see running or runnable processes and those in
uninterruptible sleep, and `list -s T,t` for stopped and traced processes. The
state is that of the main thread. The load average counts every thread in `R` or
`D`, so a program can raise it and still show `S` when only its other threads are
busy. `top` ranks it by the CPU time of all its threads, and
`show PID --threads` lists the state of each.

Open file searches use the link targets listed by `show PID --open-files`,
including `socket:[12345]`, `pipe:[12345]` and names ending in ` (deleted)`,
but not the size behind them. If you give both options, one descriptor must
match both. A connection filter can match a different descriptor. The search
reads only the links in `/proc/PID/fd`. It never opens the targets or asks for
their file status. It misses a file that is only mapped into memory, such as a
shared library that a program still uses after an update has deleted it.
`show PID --maps` lists those files.

A deleted file can still fill the disk while a process holds it open. The first
command below finds such processes. Then `show PID --open-files` gives the size
of each regular file that one of them holds. Files under `/memfd:` and
`/dev/shm/` are in memory and take no disk space. The second command leaves
them out.

```bash
./processAnalyzer list --open-file '(deleted)'
./processAnalyzer list --open-file-regex '^/(?!memfd:|dev/shm/).*\(deleted\)$'
```

To find what keeps a mount busy, check open files, working directories, and
executable paths separately. A shell may still have its working directory on the
mount, or a program may run from it without an open file there. A file that is
only mapped, such as a shared library, keeps the mount busy as well. So does
another mount below it, which `findmnt -R /mnt/backup` lists. A process in a
container shows the paths of its own mounts, so the search can also find one that
uses another filesystem at the same path. `fuser -m /mnt/backup` leaves it out.

```bash
./processAnalyzer list --open-file /mnt/backup
./processAnalyzer list --cwd /mnt/backup
./processAnalyzer list --exec-path /mnt/backup
```

Use the pattern `'^/mnt/backup(/.*)?$'` with `--open-file-regex`, `--cwd-regex`, or
`--exec-path-regex` to include subdirectories and exclude paths such as `/mnt/backup2`.

Filters for executable paths, working directories, open files, and connections
skip processes you cannot inspect. These include other users' processes and
some of your own, such as set-user-ID programs. In a container, root needs `CAP_SYS_PTRACE` for
them. For open files and connections it can also need `CAP_DAC_READ_SEARCH`
or `CAP_DAC_OVERRIDE`.
An unknown executable path or working directory never matches a filter on it,
even with `.*`. The path of a replaced or removed program ends in ` (deleted)`.

Connection filters look for a socket that matches all the criteria. They search
the network namespace of the process and that of `processAnalyzer` itself, from
which systemd or a container engine can pass a socket on to a program in another
namespace. The kernel lists `TIME_WAIT` sockets without an owner and omits TCP
sockets that are closed or only bound, so none of them can match a process. A
UDP socket with a fixed peer is `ESTABLISHED`. Other UDP sockets are `UNCONN`,
as in `ss`. A socket without a peer, such as a listening one, has the remote
address `*`. `--local-addr` and `--remote-addr` ignore case and also take a
complete IPv6 address in its long form, such as `2001:DB8:0:0:0:0:0:1` for
`2001:db8::1`. They look for a part of the address, so both forms also find
`2001:db8::10`. For one address alone, use a regular expression such as
`'^2001:db8::1$'`.

A socket can match although the search finds no process: another user's process,
one that another filter excludes, one outside the container, or the kernel can
hold it. A note on standard error then says that a socket matches. It covers the
network namespace of `processAnalyzer` and leaves out connections that no program
holds, such as those in `TIME_WAIT` or `SYN_RECV`.

For scripts, `summary` gives this answer as `socket_found` in JSON and NDJSON,
whether or not it finds a process. A server that listens only inside a container
with its own network does not count. The exit status is still 1 when no process
was found, which ends a script that uses `set -e`:

```bash
# Does anybody listen on TCP port 5432 here? Prints true or false, or null if that is unknown.
report=$(./processAnalyzer summary --local-port 5432 --net-state listen -o json) || [ $? -eq 1 ]
jq .socket_found <<< "$report"
```

With `--net-protocol`, give one protocol, a pair with the same type
(`tcp,tcp6` or `udp,udp6`) or the same family (`tcp,udp` or `tcp6,udp6`),
or all four for any TCP or UDP socket. Other combinations are rejected.
A server listening on `[::]` uses TCP6 even if it accepts IPv4 clients.
List TCP listeners on both families with one command.

```bash
./processAnalyzer list --net-protocol tcp,tcp6 --net-state listen
```

List processes that listen on all IPv4 addresses (`0.0.0.0`) or all IPv6
addresses (`::`). The anchors exclude loopback addresses such as `::1`. Without
`--net-state listen`, the command also finds UDP servers, which wait in the
state `UNCONN`.

```bash
./processAnalyzer list --net-state listen --local-addr-regex '^(0\.0\.0\.0|::)$'
```

List processes with a connection to an address other than loopback. Without
`--net-state established`, the command also finds servers that only wait for
clients, because the pattern matches their remote address `*`.

```bash
./processAnalyzer list --net-state established --remote-addr-regex '^(?!127\.|::1$|::ffff:127\.)'
```

### Sorting Options

Use these options with `list`, `name`, or `user` to order or limit the results.

| Option | Description |
| :--- | :--- |
| `--sort-by <field>` | Field to sort by. See **Sort Field Reference** below for valid values. |
| `--sort-order <order>` | Sort order. Valid values: `asc` (ascending) or `desc` (descending). Default is `asc`. |
| `--count N` | Keep the first N processes after filtering and sorting. N must be a positive integer. The limit applies to all formats and `--field`. Without it, all matches are shown. |

### Sort Field Reference

Use these values with `--sort-by`. Processes with equal values stay in ascending PID order.
When sorting by `uid`, `user`, `swap`, `io-read`, or `io-write`, unknown values come last in both ascending and descending order.

| Field | Sorts by |
| :--- | :--- |
| `pid` | Process ID |
| `ppid` | Parent process ID |
| `uid` | Numeric user ID |
| `user` | Username (string) |
| `name` | Process name |
| `state` | State character of the main thread (R, S, D, Z, T, …) |
| `rss` | Resident set size (KB) |
| `vm` | Virtual memory size |
| `swap` | Private memory in swap (KB) |
| `threads` | Thread count |
| `start-time` | Process start time in clock ticks since boot |
| `cmdline` | Recorded command line (up to 128 KiB) |
| `cwd` | Current working directory |
| `exec-path` | Executable path |
| `cpu-time` | Combined user and kernel CPU time |
| `cpu-user-time` | User-space CPU time |
| `cpu-kernel-time` | Kernel-space CPU time |
| `io-read` | Bytes fetched from storage |
| `io-write` | Bytes handed over for storage, including cancelled writes |
| `priority` | Kernel priority, not the nice value |

### Output Control

Use these options with `list`, `name`, `user`, `show`, or `pid`. The `--brief`
option applies only to `list`, `name`, and `user`. For `top`, `system`, and
`summary`, omit `--output` for text or choose `json` or `ndjson`.
With `--watch`, the only explicit format is `ndjson`.
[`top`](#top-command) also accepts `--columns` and `--no-truncate-cmdline`.

If you repeat `--output` or `-o`, every value must name a format in the table.
Only the last format has to work with the command. For example,
`summary -o table -o json` prints JSON. `summary -o text -o json` fails because
`text` is an unknown format.

| Option | Description |
| :--- | :--- |
| `--output <format>`, `-o <format>` | Choose `table`, `csv`, `json`, `ndjson`, `vertical`, or `tree`. Listings default to a table. `show` and `pid` default to a vertical report. `-o tree` groups processes by parent PID after filtering, sorting, and applying `--count`. A process whose parent is absent becomes a root. Use `list -o tree` for the whole tree or `list --subtree PID -o tree` for part of it. |
| `--columns <c1,c2...>` | Select distinct columns for table, CSV, JSON, or NDJSON output. `list`, `name`, and `user` also accept columns with `-o tree`. Vertical reports have fixed fields. Without an explicit format, `--columns` selects a table even for `show` and `pid`. |
| `--field <NAME>` | Print one column's raw value for each process without a header or quoting. Use it without `--output` or `--columns`. |
| `--no-truncate-cmdline` | Show the entire recorded command line (up to 128 KiB) in the `cmdline` table column. Put this column last, because a long command line moves the columns after it. In trees, append it after each name. |
| `--brief`, `-b` | Use the short set of default columns (`pid`, `user`, `name`, `state`, `rss`) for `list`; `name` and `user` use it already. |

Table, CSV, JSON, and NDJSON output without `--columns` uses default columns.
`list` prints the short set, `vm`, `threads`, and `cmdline`, or only the short
set with `--brief`. `name`, `user`, `show`, and `pid` always print the short set.

By default, `-o tree` indents each PID and name together. With `--columns`,
the selected columns appear in order, with the same headings and widths as
in a table. The indented name always comes last, even if you omit `name` or
put it first. Use `--columns name` for the names alone. If you select
`cmdline`, its column keeps its usual width even when `--no-truncate-cmdline`
adds the full command line after the name.

To compare snapshots, run `list --columns pid,start-ticks,name,rss -o json`.
Within one boot and the same PID and time namespaces, `pid` and `start_ticks`
together identify a process unless the kernel reuses the PID in the same clock
tick. After a reboot the pair can repeat, above all for processes that start
with the system. To tell boots apart, save `/proc/sys/kernel/random/boot_id` with
each snapshot.

`list --field pid` prints one PID per line. Text values can contain line breaks.
Use `--output ndjson` for one record per process, with one JSON object per
line and no enclosing array.

With no matches, `list`, `name`, `user`, and `top` emit `[]` in JSON and nothing
in NDJSON. In both formats, `summary` gives zero counts and totals and an empty
`by_state` object.
If a PID lookup fails, `show` and `pid` write nothing to standard output. They
report the error on standard error and exit with status 1 for a missing PID.

Empty listings print only the header in CSV and nothing with
`--field`. Table, vertical, and tree listings report that no processes matched.
Without `--watch`, `list`, `name`, `user`, `top`, and `summary` exit with status 1
when nothing matches. They add a note on standard error if:

- the text of a filter was one of the program's own options, or looks like a pattern,
  such as `nginx*` or `^ssh`;
- no address can hold the text of an address filter, such as a host name or an
  address with a port;
- an account name was not found;
- the searched name was longer than 15 bytes;
- no process can have a connection in the wanted state, such as `LISTEN` for UDP or
  `TIME_WAIT`;
- only an IPv6 socket matches a search for `tcp` or `udp`;
- a socket matches but the process that holds it was not found;
- a filter for executable paths, working directories, open files, or connections had
  to skip processes that only root can inspect.

The IPv6 note suggests `--net-protocol TCP,TCP6` or `--net-protocol UDP,UDP6`
for both families.
With `top --watch` or `summary --watch`, notes still go to standard error.
Each note appears once when text is redirected or you use NDJSON. On a text
terminal, it appears below every frame where it applies.
The same rule applies to the note about unreadable I/O counters in `top --io`.

Unknown UIDs, usernames, swap sizes, UTC start times, elapsed times, executable paths,
working directories, and unreadable I/O counters appear as `N/A` in tables, vertical
reports, CSV, and `--field` output, and as `null` in JSON and NDJSON. An empty
command line stays an empty string (`""` in JSON, NDJSON, and single-column
CSV), because kernel threads and ended processes have none.

For `list`, `name`, `user`, `show`, and `pid`, JSON emits an array of objects,
NDJSON emits one compact JSON object per line, and CSV emits a header row
followed by one row per process. All three use the machine keys in
[Column Reference](#column-reference) (snake_case with units
where applicable). Numeric columns are JSON numbers. `--columns` and `--field`
take column names. `--sort-by` accepts the [sort keys](#sort-field-reference).
`--field` prints the machine-format value (`YYYY-MM-DDTHH:MM:SSZ` for `start-time`, whole
seconds for `elapsed-time`, seconds with two decimals for CPU times, and `N/A`
when unknown).

Tables and the text frames of `--watch` add up the terminal columns of all characters
as the C library gives them (`wcwidth`): `é` takes one, `网` two and `सीता` four.
Your terminal may show some characters, especially emoji, with a different width.

Text reports are UTF-8 in every locale. Table, vertical, and tree output, and the
text reports of `show`, `top`, `system`, and `summary`, print control characters
and invalid UTF-8 bytes in names, arguments, and paths as `\n`, `\t`, `\r`, or
`\xNN`, so a process cannot split a row or send control codes to a terminal that
uses UTF-8. One with an 8-bit character set, such as ISO 8859-9, can take a byte
of a letter for a control code. Each byte of the line ends U+2028 and U+2029 and
of a Unicode text direction control appears as `\xNN`.

`--field` and CSV print the raw bytes for other programs, and control codes in
them take effect on a terminal. JSON and NDJSON write control characters and
these line ends as escapes such as `\u001b`, preserve other valid UTF-8, and
replace each invalid byte in text with U+FFFD. A one-column CSV writes an empty
value as `""`, so the row can be read as one field. At command completion, an
output write failure produces a diagnostic on standard error and exit status 3.
If a reader such as `head` closes the pipe early, `SIGPIPE` can end the
program without a diagnostic. Even when no process matches, `top --watch -o ndjson`
checks for a closed pipe and exits with status 3 if it finds one.

### Column Reference

Use the column name with `--columns` or `--field`. JSON, NDJSON, and the CSV
header use the machine key.

| Column | Machine key | Type and unit | Meaning |
| :--- | :--- | :--- | :--- |
| `pid` | `pid` | integer | Process ID. |
| `ppid` | `ppid` | integer | Parent process ID. |
| `uid` | `uid` | integer or `null` | Real numeric user ID. `null` (`N/A`) when the owner could not be read. |
| `user` | `user` | string or `null` | Real username, or numeric UID if no account matches or the lookup fails. `null` (`N/A`) when the owner could not be read. |
| `name` | `name` | string | Process name (Linux cuts user process names to 15 bytes). |
| `state` | `state` | string | State character of the main thread (`R`, `S`, `D`, `Z`, `T`, `t`, …). |
| `rss` | `rss_kb` | integer (KB) | Resident set size in KB. |
| `vm` | `vm_kb` | integer (KB) | Virtual memory size in KB. |
| `swap` | `swap_kb` | integer (KB) or `null` | Private memory in swap in KB. Shared memory in swap is not included. `0` for kernel threads and zombies. `null` (`N/A`) when `/proc/<pid>/status` cannot be read. |
| `threads` | `threads` | integer | Thread count. |
| `cmdline` | `cmdline` | string | Command line, with a space between arguments. Holds at most the first 128 KiB, like `ps`. Empty string when absent or unreadable; never `null`. Tables cut it to 40 terminal columns (less in a tight [`top`](#top-command) table) unless you add `--no-truncate-cmdline`. |
| `start-time` | `start_time` | string (ISO 8601 UTC) or `null` | Start time as `YYYY-MM-DDTHH:MM:SSZ` in JSON, NDJSON, CSV, and `--field` (`YYYY-MM-DD HH:MM:SS` in tables and vertical reports). `null` (`N/A`) when unknown. |
| `start-ticks` | `start_ticks` | integer (ticks) | Clock ticks from boot to process start. This value stays the same when the clock changes and is available even when the UTC start time is unknown. Use `--sort-by start-time` to sort by it. |
| `elapsed-time` | `elapsed_time_seconds` | integer (s) or `null` | Whole seconds since start in JSON, NDJSON, CSV, and `--field` (`1d 2h 3m 4s` in tables and vertical reports). `null` (`N/A`) when the UTC start time is unknown. |
| `exec-path` | `exec_path` | string or `null` | Path to the executable. `null` (`N/A`) when unreadable (no permission) or absent (kernel threads). |
| `nice` | `nice` | integer | Nice value, from -20 to 19. |
| `cwd` | `cwd` | string or `null` | Current working directory. `null` (`N/A`) when unreadable (no permission) or absent (kernel threads). |
| `cpu-time` | `cpu_time_seconds` | number (s) | Total user and kernel CPU time, formatted with two decimals. |
| `cpu-user-time` | `cpu_user_time_seconds` | number (s) | User CPU time, formatted with two decimals. |
| `cpu-kernel-time` | `cpu_kernel_time_seconds` | number (s) | Kernel CPU time, formatted with two decimals. |
| `io-read` | `io_read_bytes` | integer (bytes) or `null` | Total bytes fetched from storage (excludes cached reads; includes ended children once collected). `null` (`N/A`) when `/proc/<pid>/io` cannot be read. |
| `io-write` | `io_write_bytes` | integer (bytes) or `null` | Bytes handed over for storage (`write_bytes`, including cancelled writes and ended children once collected). `null` (`N/A`) when `/proc/<pid>/io` cannot be read. |
| `priority` | `priority` | integer | Kernel priority, like `PR` in `top(1)`, which shows -100 as `rt`: 20 plus the nice value, or negative for real-time processes. Lower values mean higher priority. |

`uid`, `user`, and the filters `--uid` and `--user` refer to the real user of a
process (`ps` shows the effective user, which differs for set-user-ID programs
such as `su`). Account names come from the account database of the system where
the program runs. In a container that shares another PID namespace, the same
user ID can have another name or none; `--uid` is exact.

For a process in a Docker or Podman container, `exec-path`, `cwd`, open files, and
memory maps show paths inside the container. On the host, `/proc/PID/root` leads
there, so its `/usr/bin/python3` is `/proc/PID/root/usr/bin/python3`.

Common `state` letters are `R` (running or runnable), `S` (sleeping), `D`
(waiting without interruption, often for a disk), `T` (stopped), `t` (stopped by
a debugger), `Z` (ended, not yet collected by its parent), and `I` (idle kernel
thread). A process in state `Z` has no executable path and no command line any
more, even for its owner.

`rss` counts the pages in RAM, shared ones included; `vm` is the reserved
address space and says little about RAM, so a search with `--min-vm` can match a
process that uses little RAM. One KB is 1024 bytes. CPU times become `null`
(`N/A`) only if the system clock tick rate cannot be queried.

A process that was moved to swap has a small `rss`. `swap` shows how much of it
is there. To find the processes with the most memory in swap, run this command.

```bash
./processAnalyzer list --sort-by swap --sort-order desc --count 10 --columns pid,user,name,swap,rss
```

### Command JSON Formats

In the tables below, a dot shows nesting (`load_average.one`) and `[]` shows a
JSON array.

`system` and `summary` include `report_time` in JSON and NDJSON, `top` only in
NDJSON. It records when the command began reading the report, in UTC to whole
seconds (`YYYY-MM-DDTHH:MM:SSZ`).

#### `top` JSON

`top --output json` emits a JSON array of objects (`[]` when no process
matches). `top --output ndjson` writes the same objects with `report_time`,
one per line. Read the keys below without the `[].` prefix in NDJSON.
Each object contains `pid`, `name`, and the metric key or keys for
the selected mode. With `--columns`, the chosen columns replace `name` using
the machine keys and values in [Column Reference](#column-reference); `pid`
and, with `--mem`, `rss_kb` appear only once.
CPU and disk I/O use the sample length set by `--sample MS` (default 500 ms).

| Key | Type and unit | Meaning |
| :--- | :--- | :--- |
| `report_time` | string (ISO 8601 UTC) | NDJSON only. Start of the ranking. |
| `[].pid` | integer | Process ID. |
| `[].name` | string | Process name. |
| `[].cpu_percent` | number (%) | Share of one CPU over the sample (default and `--io` modes). It can exceed 100. |
| `[].rss_kb` | integer (KB) | Resident set size in KB (`--mem` mode). |
| `[].read_bytes_per_sec` | integer (bytes/s) or `null` | Storage read rate over the sample (`--io` mode). `null` when `/proc/<pid>/io` cannot be read. |
| `[].write_bytes_per_sec` | integer (bytes/s) or `null` | Storage write rate over the sample, including cancelled writes (`--io` mode). `null` when `/proc/<pid>/io` cannot be read. |

#### `summary` JSON

`summary --output json` writes one JSON object on a single line.
`summary --output ndjson` writes one such line per report, including empty
reports under `--watch`. No value is `null`.

| Key | Type and unit | Meaning |
| :--- | :--- | :--- |
| `report_time` | string (ISO 8601 UTC) | Start of the report. |
| `process_count` | integer | Number of matching readable processes. |
| `by_state` | object (`string -> integer`) | Process count for each observed state letter (`{}` when none matched). |
| `zombie_count` | integer | Number of processes in state `Z`. |
| `total_threads` | integer | Sum of thread counts. |
| `total_rss_kb` | integer (KB) | Sum of resident memory in KB (shared pages can be counted more than once). |
| `total_vm_kb` | integer (KB) | Sum of virtual memory in KB. |
| `socket_found` | boolean | Only with a [connection filter](#filtering-options): whether a socket in the network namespace of `processAnalyzer` matches, whoever holds it. The key is missing if that is unknown because a socket table cannot be read. |

#### `system` JSON

`system --output json` emits a single JSON object with no `null` values.
`system --output ndjson` writes the same object on one line per report.
Both omit unreadable sections (the three CPU usage keys together) and show a
readable empty list as `[]`. If all sections fail, neither writes a report.
CPU percentages and all rates use the sample length set by `--sample MS` (default 200 ms).

Specifically, `system_info` is omitted if `/proc/uptime` or `/proc/version`
fails; `load_average` if `/proc/loadavg` fails; `cpu_usage_percent` /
`cpu_iowait_percent` / `cpu_steal_percent`, `per_cpu`, `cpu_ticks`,
`system_activity`, and `system_activity_rates` if their `/proc/stat` reads
fail; `memory_kb` if `/proc/meminfo` fails or has zero `MemTotal`; `disk_usage`
if `/proc/mounts` fails; `network_interfaces` and `network_interface_rates` if
`/proc/net/dev` fails; and `disk_io_stats` and `disk_io_rates` if
`/proc/diskstats` fails.

| Key | Type and unit | Meaning |
| :--- | :--- | :--- |
| `report_time` | string (ISO 8601 UTC) | Start of the report. |
| `system_info.hostname` | string | System hostname (empty if unreadable). |
| `system_info.os_name` | string | OS name from `os-release` (defaults to `"Linux"`). |
| `system_info.kernel_version` | string | First line of `/proc/version`. |
| `system_info.uptime_seconds` | integer (s) | Whole seconds since boot. |
| `load_average.one` | number | 1-minute load average. |
| `load_average.five` | number | 5-minute load average. |
| `load_average.fifteen` | number | 15-minute load average. |
| `cpu_usage_percent` | number (%) | Total CPU utilization over the sample (includes steal). |
| `cpu_iowait_percent` | number (%) | Share of CPU time in I/O wait over the sample. |
| `cpu_steal_percent` | number (%) | Share of CPU time stolen by the host over the sample. |
| `per_cpu[].cpu_id` | integer | Logical CPU index (`0`, `1`, …). |
| `per_cpu[].usage_percent` | number (%) | Utilization of that logical CPU over the sample. |
| `cpu_ticks.user` | integer (ticks) | User-mode CPU ticks since boot (includes `guest`). |
| `cpu_ticks.nice` | integer (ticks) | Niced user-mode CPU ticks since boot (includes `guest_nice`). |
| `cpu_ticks.system` | integer (ticks) | Kernel-mode CPU ticks since boot. |
| `cpu_ticks.idle` | integer (ticks) | Idle CPU ticks since boot. |
| `cpu_ticks.iowait` | integer (ticks) | I/O-wait CPU ticks since boot. |
| `cpu_ticks.irq` | integer (ticks) | Hardware-interrupt CPU ticks since boot. |
| `cpu_ticks.softirq` | integer (ticks) | Software-interrupt CPU ticks since boot. |
| `cpu_ticks.steal` | integer (ticks) | Stolen CPU ticks since boot. |
| `cpu_ticks.guest` | integer (ticks) | Guest CPU ticks since boot. |
| `cpu_ticks.guest_nice` | integer (ticks) | Niced guest CPU ticks since boot. |
| `memory_kb.total` | integer (KB) | Total RAM (`MemTotal`). |
| `memory_kb.free` | integer (KB) | Unused RAM (`MemFree`). |
| `memory_kb.available` | integer (KB) | Estimate of RAM new programs can use (`MemAvailable`). |
| `memory_kb.buffers` | integer (KB) | Kernel block buffers (`Buffers`). |
| `memory_kb.cached` | integer (KB) | Page cache (`Cached`). |
| `memory_kb.swap_total` | integer (KB) | Total swap space (`0` when swap is disabled). |
| `memory_kb.swap_free` | integer (KB) | Free swap space (`0` when swap is disabled). |
| `disk_usage[].mount_source` | string | Mount source from `/proc/mounts` (device path or filesystem source). |
| `disk_usage[].mount_point` | string | Mount point path. |
| `disk_usage[].filesystem_type` | string | Filesystem type (for example `ext4`, `overlay`). |
| `disk_usage[].total_bytes` | integer (bytes) | Total filesystem capacity. |
| `disk_usage[].free_bytes` | integer (bytes) | Total free space (including space reserved for root). |
| `disk_usage[].available_bytes` | integer (bytes) | Free space available to ordinary users. |
| `network_interfaces[].interface` | string | Network interface name. |
| `network_interfaces[].rx_bytes` | integer (bytes) | Bytes received since interface creation. |
| `network_interfaces[].tx_bytes` | integer (bytes) | Bytes transmitted since interface creation. |
| `network_interfaces[].rx_packets` | integer | Packets received. |
| `network_interfaces[].tx_packets` | integer | Packets transmitted. |
| `network_interfaces[].rx_errors` | integer | Receive errors. |
| `network_interfaces[].tx_errors` | integer | Transmit errors. |
| `network_interfaces[].rx_dropped` | integer | Received packets dropped. As in `/proc/net/dev`, they include those that the device had no room for, which `/sys/class/net/<interface>/statistics` counts apart as `rx_missed_errors`. |
| `network_interfaces[].tx_dropped` | integer | Transmitted packets dropped. |
| `network_interface_rates[].interface` | string | Network interface name. |
| `network_interface_rates[].rx_bytes_per_sec` | number (bytes/s) | Receive byte rate over the sample. |
| `network_interface_rates[].tx_bytes_per_sec` | number (bytes/s) | Transmit byte rate over the sample. |
| `network_interface_rates[].rx_packets_per_sec` | number (packets/s) | Receive packet rate over the sample. |
| `network_interface_rates[].tx_packets_per_sec` | number (packets/s) | Transmit packet rate over the sample. |
| `disk_io_stats[].device` | string | Block device name from `/proc/diskstats`. |
| `disk_io_stats[].reads_completed` | integer | Read operations completed. |
| `disk_io_stats[].writes_completed` | integer | Write operations completed. |
| `disk_io_stats[].sectors_read` | integer (sectors) | 512-byte sectors read. |
| `disk_io_stats[].sectors_written` | integer (sectors) | 512-byte sectors written. |
| `disk_io_stats[].reads_merged` | integer | Adjacent reads merged. |
| `disk_io_stats[].writes_merged` | integer | Adjacent writes merged. |
| `disk_io_stats[].read_time_ms` | integer (ms) | Total time spent reading. |
| `disk_io_stats[].write_time_ms` | integer (ms) | Total time spent writing. |
| `disk_io_stats[].ios_in_progress` | integer | I/O operations currently in progress. |
| `disk_io_stats[].io_time_ms` | integer (ms) | Time spent with at least one I/O in progress. |
| `disk_io_stats[].weighted_io_time_ms` | integer (ms) | I/O time weighted by concurrent I/O count. |
| `disk_io_rates[].device` | string | Block device name from `/proc/diskstats`. |
| `disk_io_rates[].reads_per_sec` | number (reads/s) | Completed reads per second over the sample. |
| `disk_io_rates[].writes_per_sec` | number (writes/s) | Completed writes per second over the sample. |
| `disk_io_rates[].sectors_read_per_sec` | number (sectors/s) | 512-byte sectors read per second over the sample. |
| `disk_io_rates[].sectors_written_per_sec` | number (sectors/s) | 512-byte sectors written per second over the sample. |
| `system_activity.context_switches` | integer | Context switches since boot. |
| `system_activity.interrupts` | integer | Interrupts since boot. |
| `system_activity.forks` | integer | Processes and threads created since boot. |
| `system_activity_rates.context_switches_per_sec` | number (1/s) | Context switches per second over the sample. |
| `system_activity_rates.interrupts_per_sec` | number (1/s) | Interrupts per second over the sample. |
| `system_activity_rates.forks_per_sec` | number (1/s) | Processes and threads created per second over the sample. |

### Inspection Options

Use these options with the default detailed report from `show` or `pid`, which
is also `--output vertical`, to include additional sections. Some sections may
require `sudo` (see [Safety](#safety)). If a section cannot be read, the process
record is gone, or the PID now belongs to another process, the command skips
that section and reports the error on standard error. It prints the other
sections and exits with status 3.
Inspection options conflict with `--columns`, `--field`, and explicit table,
CSV, JSON, NDJSON, or tree output.

| Option | Description |
| :--- | :--- |
| `--ancestors` | Show the parent first, then its parent, up to the process with PPID 0. The table stops before a missing or hidden parent, a repeated PID, or a parent that started later than its child. An empty table gives `No ancestors found.` |
| `--children` | Show direct child processes. |
| `--descendants` | Show the process and its full descendant subtree (children, grandchildren, ...) with PID, user, state, and RSS. The names form an indented tree. `--no-truncate-cmdline` adds the command lines. A process without children gives `No descendants found.` |
| `--threads` | Show the ID, state, CPU time in seconds in user and kernel mode, and name of each thread. |
| `--affinity` | Show the CPU cores that the process's main thread may run on. Like `taskset -cp PID`, it leaves out cores that are switched off or missing, although `/proc/PID/status` can list them. |
| `--open-files` | List open file descriptors; `0`, `1`, and `2` are usually standard input, output, and error, and `pipe:[N]` and `socket:[N]` carry the inode number. The line of a regular file ends with its size in bytes, as in `/var/log/app.log (deleted), 6291456 B`. On a network mount the size can be missing or out of date. A sparse file takes less disk space than that. |
| `--network` | Show TCP, TCP6, UDP, and UDP6 sockets of the process from its network namespace and from yours, with addresses and ports such as `127.0.0.1:8080` or `[::1]:8080`. `*` stands for any address or port. |
| `--env`, `--environment` | List the environment variables that the program was started with. Its own later changes are usually not included. |
| `--maps` | Show memory mappings: hexadecimal address range (end excluded), permissions (read, write, execute, then `p` for private or `s` for shared), and a file path, a label such as `[heap]`, or nothing. |
| `--limits` | Show resource limits (soft/hard limits for CPU, memory, files, etc.). |
| `--cgroup` | Show cgroup membership (id, controllers, hierarchy path). |
| `--perf [ms]` | Wait once between scans (default 200 ms). The CPU share is a percentage of one CPU over the time between `stat` reads, with no upper limit (100% per busy CPU, 400% for four busy threads), unlike `system`'s 0–100% total for the whole machine. I/O rates are the increases in `read_bytes` and `write_bytes` divided by the seconds between `io` reads. Cancelled writes count. I/O shows `N/A` if either read fails. |

### General Options

| Option | Description |
| :--- | :--- |
| `--help`, `-h` | Show the help message and exit. |
| `--version`, `-V` | Show the program version and exit, even if `/proc` is missing. After a command other than `help` it prints only the version, and the command does not run, as with `--help`. |
| `--sample MS` | Set the sample length of `top` (default 500 ms) and `system` (default 200 ms). Use whole milliseconds from 1 to 2147483647. Cannot be combined with `--mem`. |
| `--watch [SECONDS]` | Repeat `top`, `system`, or `summary` as text or NDJSON. Use whole seconds from 1 to 2147483647 (default 2). |
| `--iterations N` | Requires `--watch`. Stop after `N` reports, including empty ones. Use a whole number from 1 to 2147483647. By default there is no limit. |
| `--pid <pid,...>`, `-p <pid,...>` | Select one positive PID for `show`. For `list`, `name`, `user`, `summary`, and every `top` mode, give one PID or a comma-separated list without spaces. |

Each PID counts once. The other filters still apply. Searches skip missing
processes and thread IDs that differ from the process ID. With no matches,
a single report exits with status `1`. A watch continues.

`show <PID>` and `pid <PID>` already set the PID, so adding `--pid` or `-p` is rejected.
`signal`, `renice`, and `affinity` take a positive positional PID and reject `--pid` and `-p`.
`system` also rejects these options.
The process management commands `signal`, `renice`, and `affinity` accept positional arguments and help or version flags only.

---

## Exit Status

The exit status follows `pgrep`:

| Status | Meaning |
| :--- | :--- |
| `0` | Done. For `list`, `name`, `user`, `top`, `summary`, `show`, and `pid`, at least one process matched. For `system`, at least one section was read. |
| `1` | No process matched, or no process was found for the given PID (`show`, `pid`, `signal`, `renice`, `affinity`). Searches still print their normal empty output. |
| `2` | Invalid command line: unknown command, option, or column, missing or invalid value, conflicting options, or invalid regular expression. |
| `3` | Runtime failure: unreadable data, a refused operation, a missing requested section in `show`, failed output write, or an unhandled exception. |

A runtime failure takes precedence over a missing match.
With `--watch`, a report without a match counts toward the limit and the watch
continues if more reports are due. After `--iterations N`, `top` and
`summary` exit with `0` if any report had a match and `1` if none did.
`system` exits with `0` after `N` successful reports. A runtime failure ends
any watch immediately with `3`, even after earlier matches.

If `/proc` contains no process directories at all (for example when it is not mounted), `list`, `name`, `user`, `top`, and `summary` report an error on standard error, write nothing to standard output, and exit with status `3`. With an empty, readable `/proc`, `show` and `pid` report a missing PID and exit with status `1`.

---

## Safety

- **Process control:** `signal`, `renice`, and `affinity` act on the real process at once and ask no question.
- **Privileges and containers:** Without root, the program cannot read details such as open files, environments, memory maps, I/O counters, or sockets of other users' processes (and some of your own, such as set-user-ID programs). Use `sudo` when you need them; root in a container may still lack `CAP_SYS_PTRACE` and `CAP_DAC_READ_SEARCH`. From a rootless container that shows the processes of the host, these details of processes outside it are never readable, not even of your own.
- **Capabilities and `sudo` rules:** Do not give the program file capabilities (such as `setcap cap_sys_ptrace,cap_dac_read_search+ep`) while every user may run it: each of them could then read the environments and memory maps of all processes. A `sudo` rule that allows the program allows `signal`, `renice`, and `affinity` as well; name the allowed commands in the rule, for example `list` and `system`.
- **Sensitive output:** Command lines and environment variables can contain passwords. Review an export before sharing it.
- **CSV in a spreadsheet:** Every user chooses the names and command lines of their processes. Import such columns as text, because a spreadsheet can take a value that starts with `=` for a formula.

---

## 💡 Practical Examples

### Basic Process Listing

1.  **List all processes** (default command):
    ```bash
    ./processAnalyzer
    ```

2.  **Filter by name**: Find all processes with "bash" in their name.
    ```bash
    ./processAnalyzer list --name bash
    ```

3.  **Filter by user**: List all processes owned by the user "root".
    ```bash
    ./processAnalyzer list --user root
    ```

### Advanced Filtering and Sorting

4.  **Find top 5 memory-consuming processes**:
    ```bash
    ./processAnalyzer top --mem --count 5 --output json
    ```

5.  **Find all zombie processes**:
    ```bash
    ./processAnalyzer list --state Z
    ```

6.  **List a user's processes by accumulated CPU time**:
    ```bash
    ./processAnalyzer list --user myuser --sort-by cpu-time --sort-order desc --columns pid,name,cpu-time,cmdline
    ```

### Detailed Process Inspection

7.  **Get detailed information for the current shell**:
    ```bash
    ./processAnalyzer show --pid "$$"
    ```

8.  **Inspect the shell's children, threads, open files, and sockets**:
    ```bash
    ./processAnalyzer show --pid "$$" --children --threads --open-files --network
    ```

9.  **Investigate a web server process**:
    ```bash
    # Inspect the first matching process if one is running
    if NGINX_PID=$(./processAnalyzer list --name nginx --count 1 --field pid); then
        ./processAnalyzer show --pid "$NGINX_PID" --network
    fi
    ```

### Custom Output Formats

10. **Export process list to JSON**:
    This is useful for programmatic analysis with tools like `jq`.
    ```bash
    ./processAnalyzer list --user myuser --output json > myuser_processes.json

    # Count the number of processes using jq
    jq '. | length' myuser_processes.json

    # List processes using more than 100 MiB of RSS
    jq '.[] | select(.rss_kb > 102400) | {pid, name, rss_kb}' myuser_processes.json
    ```
    If the user has no processes, the file contains `[]` and the first command ends with status 1. With a higher status the export failed.

11. **Export specific columns to CSV**:
    ```bash
    ./processAnalyzer list --columns pid,start-time,name,state,rss --output csv > process_report.csv
    ```

    **Visualize the process hierarchy as a forest** with `--output tree`:
    ```bash
    ./processAnalyzer list --output tree
    ./processAnalyzer list --columns pid,user,rss --output tree
    ```

12. **View a process's details in vertical format**:
    This format is useful for readability with wide or numerous fields.
    ```bash
    ./processAnalyzer show --pid 1 --output vertical
    ```
