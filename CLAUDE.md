# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project

C/POSIX distributed "map" system (university SSDD practical). Three node types talk over TCP: a **manager** (worker registry), **workers** (run a processing program on one input block), and the **map** client (splits input into blocks and schedules them on reserved workers). The assignment statements are in `docs/enunciado-map.html` and `docs/enunciado-extra-map.html`. Check them for required behavior.

## Build & run

Linux/WSL, GCC, GNU Make, pthreads. From the repo root:

```sh
make                      # builds manager_node, worker_node, client_node (not programas)
make -C programas         # example processing programs (swap_case, multigrep)
make clean
```

Each node's Makefile finds shared sources with `VPATH = ../common` and `-I../common`. There are no symlinks or copies of `common/` inside the node directories. Builds use `-Wall` and are currently warning-free, so keep them that way.

Manual smoke test (separate terminals, run from the repo root):

```sh
./manager_node/manager 12345
./worker_node/worker localhost 12345 [requests_until_failure]
./client_node/map localhost 12345 <num_workers> <block_size> <input_file_or_dir> <output_dir> <program> [args...]
# e.g. ./client_node/map localhost 12345 2 8 entrada/abecedario.txt salida programas/swap_case.py
```

Start at least `num_workers` workers before running map. The optional worker argument simulates a crash: the worker `exit(1)`s on its Nth complete request, and `0` makes it unreachable (it exits before `accept`).

## Tests

```sh
python3 -B tests/test_failures.py                                   # whole suite
python3 -B tests/test_failures.py PendingTaskTests.test_no_failures # single test
```

The tests use only the standard library (`unittest`). `setUpClass` copies `common/` and the `.c`/`.h`/Makefile of each module into a fresh `/tmp/map-pending-tests-*` dir and builds there. If you add a shared source directory, add it to that copy step too. It starts real nodes, uses `tests/gated_swap_case.py` as a gate-controlled processing program, and kills worker process groups to control failure timing. **Assertions parse runtime log messages**, so check the tests before changing any `[MAP]`/`[WORKER]`/`[MANAGER]` message text. `tests/README.md` is the durable validation record: it lists scenarios, expected outcomes, and dated results of executed runs.
## Architecture

**Wire protocol** (all integers in network byte order; strings are a `uint32` length that includes the NUL, followed by the bytes):

- Worker → manager: `'W'`, then the worker's `uint16` task port. The manager takes the IP from the connection and replies `'K'`, and the connection closes.
- Map → manager: `'M'`, then a `uint32` worker count. The manager replies with N × (`uint32` IP, `uint16` port), or with a single `INADDR_NONE` on denial. **The map keeps this socket open for the whole job.** The manager's per-connection thread blocks until the socket closes, then releases the reservation.
- Map → worker (one persistent connection, many tasks): program, input file, output directory (strings), block_size, block_index (index within the file), argc, then argc argument strings. The worker replies `'K'` only after the program succeeds. Closing without `'K'` is how a failure is signaled.

**manager_node/manager.c**: thread-per-connection server. One request per connection. `srv_addr_arr.{c,h}` is supplied course code that provides the thread-safe registry and reservation (`srv_addr_arr_alloc`). **Do not modify `srv_addr_arr.c`/`.h`.**

**worker_node/worker.c**: single-threaded. It registers with the manager using an OS-chosen port, then serves one client connection at a time. Each task forks a child whose stdin is a pipe and whose stdout is the output file `<outdir>/<input_basename>-<block:%05d>`. The parent streams the block into the pipe. Diagnostics must go to stderr in the child so they don't contaminate the output.

**client_node/map.c**: the core scheduler.
- Input can be a single file or a directory. For a directory, only the regular files directly inside it are used. A global task index maps to a (file, block_index) pair.
- Each reserved endpoint gets a stable `worker_complete_info` record with `enum worker_state`: `RESERVED` (not connected yet), `AVAILABLE`, `BUSY`, `FAILED` (never retried). Only AVAILABLE/BUSY own a socket.
- Initial dispatch connects only as many workers as there are tasks. Extra reservations stay unconnected as spares for recovery.
- A `select()` loop runs over busy sockets. When a worker fails, its task goes into a FIFO `pending_task_queue`. Idle workers enter a FIFO `available_worker_queue`. `dispatch_available_workers` pairs the oldest idle worker with the oldest pending task before any new task. If no worker is idle, it connects the unused reserved endpoints in reservation order.
- All readiness events in a `select` batch are processed before any new connection is opened, because a new connection can reuse a descriptor number.
- Exit codes: 0 success, 1 argument/input/reservation-request error, 2 reservation reply failure, 3 work left unfinished with no workers left.

`common/` holds `common_srv`/`common_cln` (socket creation helpers, supplied) and `common.c` (`send_all`, `receive_all`, `parse_port`, which have documented error contracts in `common.h`). `ejemplos_sockets/` contains standalone course examples that the system doesn't use.

## Conventions

- All identifiers, comments, runtime messages and new docs are in **English**, using `snake_case`. Migrate any remaining Spanish identifiers only when you are already changing that code. Explanations in chat can be in Spanish.
- Prefix every runtime message with `[MANAGER]`, `[WORKER]` or `[MAP]`. Send progress to stdout and errors to stderr. Keep useful diagnostics that show connection, reservation, assignment, completion, failure, reassignment and release. Only report success after checking the result.
- Style: 4-space indentation, braces on the same line, `static` for internal helpers, and `main` should read as the high-level flow. Comments should explain why, along with ownership and lifetime of memory and descriptors and the error contracts. Don't narrate statements.
- Section comment banners (counts are asterisks after `// `):
  - Standard section: a line of 68, then `// ************* TITLE` (13), …, `// ************* END OF ...` (13), then a line of 68.
  - Compact section: `// ************************ TITLE` (24), closed by a line of 90.
  - Major loop/operation: three lines of 85 width with the uppercase title centered on the middle line.
- Mark deferred work with a specific `TODO` comment that says what remains and why. Mirror it in `tests/README.md`.
- Put new test or verification scripts in `tests/` and record executed results in `tests/README.md`. Don't claim a test passed without running it. Don't commit binaries, `.o` files, or runtime output.

## Working agreement

- This repository is a public portfolio piece, so code should be readable by someone who has never seen it.
- Before modifying files: review the relevant code, explain findings and propose the specific change, then **wait for explicit approval**. Approving one increment does not approve the next. Read-only inspection needs no approval.
- Refactors are small, reviewable increments that preserve behavior, protocol, CLI arguments and outputs. Report bugs or missing features found during a refactor separately rather than fixing them silently.
- Verify every increment with a clean `-Wall` build plus the relevant integration tests, and report what was run and its results.
