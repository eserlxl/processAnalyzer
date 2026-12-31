# Features

## Commands

- `list` shows readable processes. It is the default command. `name <text>` matches part of a process name and `user <username>` matches an owner.
- `show <pid>`, `show --pid <pid>`, and `pid <pid>` show one process. Use `--ancestors` to trace its parents, nearest first. Other [inspection options](usage.md#inspection-options) add children, descendants, threads, open files, sockets, environment variables, memory maps, resource limits, cgroups, and CPU affinity.
- `show --pid <pid> --perf [ms]` samples CPU use and disk I/O in two scans with one wait between them (200 ms by default).
- `top` ranks processes by live CPU usage, disk I/O (`--io`), or resident memory (`--mem`). With `--io`, it shows the read and write rates and CPU share from the same sample. Set the row limit with `--count N` and choose [process details](usage.md#top-command) with `--columns`.
- `system` reports system information, uptime, load, CPU and memory use, filesystem space, disk I/O, network traffic, and system activity.
- `--sample MS` sets the sample length in milliseconds for `top` and `top --io` (default 500) and for CPU usage and all rates in `system` (default 200). `top --mem` takes no sample.
- `summary` reports counts by state, zombies, thread totals, and memory sums for all readable processes or those that match its filters. The RSS sum can count shared pages several times.
- The [process management commands](usage.md#process-management-commands) send a signal (`signal`), set the main thread's nice value (`renice`), or set its CPU affinity (`affinity`).
- `help` and `--help` list commands and options. `--version` and `-V` print the program version.

## Filters and sort keys

`list`, `name`, `user`, `top`, and `summary` accept these [process filters](usage.md#filtering-options).
`name` refuses `--name` and `user` refuses `--user`, because the argument of the command is that filter.
Use `--pid 241,270` to select several processes in one report. Separate positive PIDs with commas and no spaces.
Use `--subtree 241` for a process and all its descendants. A watch finds new children on each report.
Use `--state R,D` for the states that contribute to the load average or `-s T,t` for both kinds of stop. The state is that of the main thread.
Use `--net-protocol tcp,tcp6` for TCP on both address families or `--net-protocol tcp,udp` for both IPv4 protocols.

| Match | Options |
| :--- | :--- |
| Process, parent, owner, or state | `--pid`, `--subtree`, `--ppid`, `--user`, `--uid`, `--state` |
| Substring | `--name` (ignores ASCII case), `--cmdline`, `--exec-path`, `--cwd`, `--open-file` |
| Regular expression | `--name-regex`, `--cmdline-regex`, `--exec-path-regex`, `--cwd-regex`, `--open-file-regex` |
| Resident or virtual memory in KB | `--min-rss`, `--max-rss`, `--min-vm`, `--max-vm` |
| Thread count or kernel priority | `--min-threads`, `--max-threads`, `--min-priority`, `--max-priority` |
| Socket, including one in another network namespace | `--local-port`, `--remote-port`, `--local-addr`, `--local-addr-regex`, `--remote-addr`, `--remote-addr-regex`, `--net-protocol`, `--net-state` |

Use `list --open-file '(deleted)'` to find processes that still hold deleted files open. `show <pid> --open-files` gives the size of each regular file.
For a busy mount, check `list --open-file /mnt/backup`, `list --cwd /mnt/backup`, and `list --exec-path /mnt/backup` separately.

`list`, `name`, and `user` also support the following options.

- Choose a [sort key](usage.md#sort-field-reference) with `--sort-by` and set `--sort-order` to `asc` or `desc`. The keys are `pid`, `ppid`, `uid`, `user`, `name`, `state`, `rss`, `vm`, `swap`, `threads`, `start-time`, `cmdline`, `exec-path`, `cwd`, `cpu-time`, `cpu-user-time`, `cpu-kernel-time`, `io-read`, `io-write`, and `priority`.
- Keep the first `N` matches after sorting with `--count N`. By default, listings show all matches.

## Output

- [Process reports](usage.md#output-control) support table, vertical, tree, CSV, JSON, and NDJSON output. Inspection options require the vertical report, which has fixed fields. Use `--columns` with table, CSV, JSON, or NDJSON output. Use `--field` for a single raw value. Text values can contain line breaks. Use `--output ndjson` for one record per process.
- With `list`, `name`, and `user`, `-o tree --columns pid,user,rss` shows the chosen columns before the indented name. The name always appears once, at the end.
- Use `--columns pid,start-ticks` to identify processes across snapshots from one boot and the same PID and time namespaces.
- `top`, `system`, and `summary` support `--output json` and `--output ndjson`. NDJSON writes one object per process for `top` and one per report for `system` and `summary`, each with the UTC `report_time`. The JSON reports of `system` and `summary` also include it.
- Use `--watch [SECONDS]` with `top`, `system`, or `summary` for repeated text or NDJSON reports. The default interval is two seconds. Add `--iterations N` to stop after `N` reports, including empty ones.

Record ten summaries five seconds apart.

```bash
processAnalyzer summary --watch 5 --iterations 10 -o ndjson > run.ndjson
```

## C++ library

- The [C++23 API](api-reference.md) supports process queries, streaming with `std::generator`, process control, and system and process measurements.
- Use `getProcessEnvironment(pid)` to read a vector of `KEY=VALUE` strings.
- Everything is in the namespace `process_analyzer`. `utils::Result` (`std::expected`) and the error codes in `utils/types.h` report library errors. The other helpers in [utils.md](utils.md) exist for the program itself and can change in any version.
