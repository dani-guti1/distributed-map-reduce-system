# Task reassignment validation

## Run

From the repository root on Linux or WSL:

```sh
python3 -B tests/test_failures.py
```

Requires Python 3 (standard library only), GCC/cc, GNU Make, GNU coreutils
`stdbuf`, and local TCP sockets. No existing node processes are required.

The suite copies `common/` sources and headers, plus the C sources, headers, and
Makefiles of each module, into a fresh `/tmp/map-pending-tests-*` directory and
runs `make clean` and `make all` for manager_node, worker_node, master_node, and
programs there. The node Makefiles locate `common/` through `VPATH = ../common`.
Existing repository binaries are neither reused nor modified. Logs, generated
input, output, and binaries remain under that temporary directory for inspection.
The suite prints its artifact path. These artifacts may later be removed by the
OS; this document is the durable validation record.

Each case starts a fresh manager and registers real workers in order. The client
runs the real protocol. `gated_swap_case.py` is a processing fixture invoked through
Python: it waits for a gate file, then swaps ASCII case. Gates prevent healthy
workers from finishing before the required failures have been observed. For the
second-request failure, only the failing worker's first task is initially released.
The original six cases exercise the pending-task section. The connected-worker
cases release selected tasks before triggering failure, so workers are already idle.
They use SIGKILL on test-owned worker process groups to control failure timing;
one also uses the real optional request limit of 2 during reassignment. Timeouts turn hangs into test errors. Cleanup terminates
only process groups started by the test, including processing children.

## Scenarios and expected outcomes

| Test | Expected result |
| --- | --- |
| No failures, two workers, 7-byte blocks | Exit 0, every task confirmed once, exact output |
| First worker fails on request 1 | Pending task recovered, exit 0 |
| First two workers fail on request 1 | Two tasks pending simultaneously; FIFO retries precede new work |
| First worker fails on request 2, 17-byte blocks | First task completes; failed second request is reassigned |
| Two tasks and two workers, first worker fails | Recovery without new input tasks; available state reported |
| Both workers fail with unfinished work | Exit 3, no success message or output files |

Success cases compare the exact set of output filenames and all output bytes,
including a short final block when tasks exceed workers. They check that each
task is confirmed exactly once and reconstruct the pending queue from map logs
to verify FIFO order and priority over new tasks. Assertions depend on existing
English runtime messages. The availability message now records entry into the
worker FIFO on every completion; its assertions and FIFO checks use that format.

## Executed results — 2026-11-05

Command: `python3 -B tests/test_failures.py`

- Result: **6 tests passed**, 2.994 seconds, exit status 0.
- Clean builds: all four modules succeeded; **no compiler warnings** in build.log.
- Artifacts: `/tmp/map-pending-tests-qgdddlqv`.
- FIFO trace: tasks 1 and 2 queued; task 3 confirmed; tasks 1 then 2 reassigned
  and confirmed; only then was new task 4 assigned.
- `git diff --check` returned 0 for tracked changes; additions were still untracked.
- Only test scripts and this validation document were added. Production sources,
  protocol, arguments, and supplied registry utilities were not changed.

## Limits and following increments

This verifies pending-task recovery, connected idle-worker FIFO reuse, and
recovery through unused reservations under the assignment failure model. It does not cover send failures, malformed peers, directory
input, invalid arguments, or every possible event timing.
The ephemeral manager port is selected by binding and closing a probe socket;
there is a small external port-reuse race before the manager binds it.

The connected-worker TODO recorded on 2026-11-05 is resolved by the
2026-11-06 increment below.

The unused-reservation TODO is resolved by the final increment documented below.


## Connected available workers — 2026-11-06

Implementation: `client_node/map.c` now keeps a separate FIFO of worker indices.
Every confirmed completion appends the worker. After each response or disconnect,
`dispatch_available_workers` pairs the oldest available worker with the oldest
pending task, or new input when no pending task exists. Disconnected idle workers
are removed without changing the relative order of survivors. Send failure returns
the task to the pending FIFO and discards that worker. Initial dispatch, protocol,
CLI, manager, worker, and protected registry sources remain unchanged.

The queue uses array compaction on removal (linear in the number of idle workers)
for simple ownership and no stale entries. Availability means the order observed
by map. `select` supplies a set, so events ready together are processed in worker
array order; exact remote completion timestamps are not available.

New scenarios:

| Test | Expected and observed result |
| --- | --- |
| B becomes idle before A; C fails; B finishes recovered task; D fails | First retry goes to B, second to A; B rejoins the tail |
| Oldest idle worker disconnects before busy worker fails | Disconnected entry removed; retry goes to surviving idle worker |
| Reassigned task reaches worker with request limit 2 | Worker fails on retry; task is recovered by next idle worker |

These cases reconstruct worker FIFO events from logs, reject duplicate queue
entries, check recipient sockets, and also run the existing output, task FIFO,
and exactly-once confirmation checks. Controlled process-group termination avoids
leaving a processing child that could overwrite a recovered task's output.

Executed checks:

- `python3 -B tests/test_failures.py`: **9 passed**, 3.330 seconds, exit 0.
- All four modules built cleanly with their existing Makefiles and `-Wall`:
  **no warnings** in the inspected build log.
- `git diff --check`: passed.
- Artifacts: `/tmp/map-pending-tests-gdnxqzdi`.
- Earlier regression run after the production edit: original **6 passed**,
  2.783 seconds; artifacts `/tmp/map-pending-tests-ke509s18`.

At the end of this increment, unused reserved endpoints were still deferred.
That TODO and the corresponding initial-dispatch code marker are resolved by the
final increment below. The per-event scheduling described above was subsequently
changed to per-readiness-batch scheduling for safe descriptor reuse.


## Reserved workers not yet connected — 2026-11-06

Implemented in `client_node/map.c`, retaining the user-defined
`worker_complete_info` name. Each received endpoint now owns a stable record in
reservation order, even when the worker is not connected or a connection fails.
The new `enum worker_state` documents four states:

- `WORKER_RESERVED`: reserved, with no connection attempt yet.
- `WORKER_AVAILABLE`: connected and waiting for a task.
- `WORKER_BUSY`: connected with an assigned task.
- `WORKER_FAILED`: discarded for the remainder of the job, never retried.

Only AVAILABLE/BUSY records own a socket; RESERVED/FAILED use -1 and never enter
`select`. The active count measures connected workers, not reservation records.

The scheduler first drains the available-worker FIFO. When pending work remains
with no idle connection, it tries unused endpoints in reservation order, discards
unreachable workers, and sends through the existing task protocol. An unsuccessful
connection does not consume a task. Successful connections join the available FIFO
before assignment. A failed replacement may itself be replaced. Exhausted reserves
leave work pending for a busy worker, or produce exit 3 if no connection remains.
Initial send failures can also reach recovery before the exhaustion check.

All responses in a `select` readiness batch are processed before opening new
connections. This prevents interpreting an old readiness bit as belonging to a
replacement that reused the same descriptor. Availability events ready together
are still recorded in worker-array order. The replacement-chain trace below
actually reused descriptor 4 for workers 1, 2, and 3 and completed successfully.

The initial no-worker error now uses the common unfinished-work exit-3 path.
The initial dispatch summary reports connected workers rather than total records.
Tests were reviewed for diagnostic dependencies; new reservation traces identify
retention, connection attempts, unreachable endpoints, and successful connections.

New scenarios (all executed):

| Scenario | Expected and observed result |
| --- | --- |
| One task, three healthy reservations | Only first worker connected; no unnecessary recovery attempts |
| Only active worker fails | First unused worker recovers task; remaining spare untouched |
| First unused worker started with argument 0 | Skip it, use next reservation in order |
| Every unused worker started with argument 0 | Exit 3 after all candidates attempted |
| Reserves unreachable but another connected worker is busy | Keep task pending; busy worker later completes both tasks |
| Connected worker idle and an unused reservation exists | Idle worker receives retry; unused reservation stays unconnected |
| First replacement also fails on request 1 | Next reservation recovers the same task |
| Initial worker unreachable | Next worker receives original task; spare remains unused |
| Every initial connection fails | Exit 3, no output or success announcement |

Argument-0 workers are explicitly awaited before starting map, ensuring the test
really exercises an unreachable registered endpoint. Assertions check attempt
order, absence of unnecessary connections, return codes, and (for success cases)
exact output bytes and filenames and task confirmations. Existing FIFO checks also
cover the newly connected workers where applicable.

Executed checks:

- `python3 -B tests/test_failures.py`: **18 passed**, 4.257 seconds, exit 0.
- Clean builds of manager, worker, map, and example programs: **no warnings**
  in the inspected build log, using the existing Makefiles and `-Wall`.
- `git diff --check`: passed.
- Artifacts: `/tmp/map-pending-tests-ogjrp1hl`.
- Original nine-test regression after the implementation: **9 passed**, 3.687
  seconds; artifacts `/tmp/map-pending-tests-pvxlyg0v`.

Only map.c, the reusable integration suite, and this record changed. The manager,
worker, protected registry utilities, arguments, and wire protocol are unchanged.
The unused-reservation TODO is removed because its implementation and scenarios
are complete. This validation does not claim coverage of arbitrary network
partitions, forced send errors, partial manager replies, or every failure timing.


## Shared sources in the test build — 2026-11-09

After the node Makefiles switched from symlinked shared files to
`VPATH = ../common`, `setUpClass` no longer built: it copied only the module
directories, so `make -C build/manager_node all` failed and 0 tests ran.
`setUpClass` now also copies the `.c`/`.h` files of `common/` to `build/common`.
Only the test setup and this record changed.

Executed checks:

- Before the fix: `python3 -B tests/test_failures.py` errored in `setUpClass`
  (manager_node build, exit status 2); 0 tests ran.
- After the fix: **18 passed**, 3.950 seconds, exit 0.
- Clean builds of all four modules: **no warnings** in build.log.
- Artifacts: `/tmp/map-pending-tests-r4zpkkcr`.


## Refactoring increment 1: map job state — 2026-11-09

Structural refactoring of `client_node/map.c` only; no behavior, protocol, CLI,
or runtime message changed. The scheduler state that `main` previously passed
around as loose variables (worker records and their count, active worker count,
both FIFOs, total/unassigned/completed task counters) is now grouped in
`struct map_job`, declared in a new JOB STATE section together with the queue
and worker record types it contains. Storage is still main's stack arrays sized
to the reservation. Scheduler functions now take `struct map_job *`:
`dispatch_available_workers` went from 9 parameters to 3,
`connect_next_reserved_worker` from 4 to 1, and `select_next_task`,
`enqueue_available_worker`, `disconnect_worker` and `wait_for_worker_responses`
read the counters and records from the job.

Executed checks:

- `make -C client_node`: clean build, **no warnings** with `-Wall`.
- `python3 -B tests/test_failures.py`: **18 passed**, 3.995 seconds, exit 0;
  no warnings in build.log. Artifacts: `/tmp/map-pending-tests-dz28elmk`.
- `git diff --check`: passed.


## Refactoring increment 2: map main as high-level flow — 2026-11-09

Structural refactoring of `client_node/map.c` only; no behavior, protocol, CLI,
or runtime message changed (messages keep their text and relative order).
`main` went from about 210 to 73 lines and now reads as: parse arguments,
collect inputs, request the reservation, build the job state, dispatch initial
tasks, run until all tasks are confirmed, tear down. Extracted functions:

- `dispatch_initial_tasks` and `start_initial_task` (INITIAL TASK DISPATCH).
- `run_until_all_tasks_confirmed`, `handle_ready_workers`,
  `handle_worker_response` and `recover_disconnected_worker`
  (TASK CONFIRMATION AND REASSIGNMENT, which also holds
  `dispatch_available_workers`).
- `close_all_workers` and `worker_is_connected`, replacing the repeated
  teardown loop and the repeated AVAILABLE/BUSY state test.

Also removed the `worker_capacity`, `input_file` and `reserved_worker_count`
aliases and the banners that wrapped single declarations or one `printf`,
replaced the mixed 85/68-asterisk banner with a standard section, renamed the
WORKER EXECUTION TRACKING section to WORKER STATE TRACKING, moved the
descriptor-reuse comment to the function that enforces it, and rewrote two
comments that referred to earlier code instead of current reasons.
`worker_complete_info` keeps its name by the author's decision.

Executed checks:

- `make -C client_node`: clean build, **no warnings** with `-Wall`.
- `python3 -B tests/test_failures.py`: **18 passed**, 3.797 seconds, exit 0;
  no warnings in build.log. Artifacts: `/tmp/map-pending-tests-_df1fdka`.
- `git diff --check`: passed.

Follow-up within increment 2, requested by the author for clarity:

- The spare-worker branch of `dispatch_initial_tasks` now has a comment
  explaining why the loop continues instead of stopping.
- Runtime message changed from `Reserved worker N retained without connecting
  for recovery.` to `Reserved worker N not connected: all input tasks are
  already assigned. Kept as a spare to recover a failed task if no connected
  worker is free.` No test asserted the old text.
- `python3 -B tests/test_failures.py`: **18 passed**, 4.055 seconds, exit 0;
  no build warnings. The new message appears in the map logs of the
  unused-reservation scenarios. Artifacts: `/tmp/map-pending-tests-qudg17hx`.

Second follow-up within increment 2, requested by the author for clarity:

- `dispatch_available_workers` no longer checks `pending_tasks.count == 0`
  before trying an unused reservation. The check never changed behavior: a
  record stays `WORKER_RESERVED` only once every input task is assigned, and
  the unassigned count never grows, so with unassigned work and no pending work
  no spare exists and `connect_next_reserved_worker` returns 0 without logging.
  The invariant is now stated in a comment instead of being implicit, and the
  function header says spares are tried when no connected worker is idle.
- `python3 -B tests/test_failures.py`: **18 passed**, 3.847 seconds, exit 0;
  no build warnings. Artifacts: `/tmp/map-pending-tests-en5fagom`.


## Refactoring increment 3: protocol constants — 2026-11-10

The protocol bytes and the reservation denial marker were repeated as literals
in all three programs. They are now named once in the shared headers that the
course template reserves for definitions shared with each server's clients:

- `manager_node/manager.h`: `MANAGER_REQUEST_WORKER_REGISTRATION` ('W'),
  `MANAGER_REQUEST_WORKER_RESERVATION` ('M'), `MANAGER_REGISTRATION_CONFIRMED`
  ('K') and `MANAGER_RESERVATION_DENIED` (`INADDR_NONE`).
- `worker_node/worker.h`: `WORKER_TASK_COMPLETED` ('K'), plus a description
  of the task message layout that `send_task` and `receive_task` share.

Both headers replace the template's Spanish placeholder comments with English
protocol documentation. `map.c` now includes both headers and `worker.c`
includes `manager.h`. `manager.c` gained `send_reservation_denial`, replacing
three copies of the denial send; their three send-failure messages became one,
`[MANAGER] Failed to send reservation denial`. The messages explaining why a
reservation is denied are unchanged, and no test asserted the old texts. The
worker's unexpected-registration-reply message prints the expected byte from
the constant; its text is unchanged. The wire bytes are identical.

Executed checks:

- Clean builds of manager, worker and map from a copy of the tree:
  **no warnings** with `-Wall`.
- `python3 -B tests/test_failures.py`: **18 passed**, 3.955 seconds, exit 0;
  no build warnings. Artifacts: `/tmp/map-pending-tests-zxbd7lit`.
- Manual denial checks (not covered by the suite), manager with no workers:
  map requesting 1 worker printed `Manager denied the worker reservation.` and
  exited 2; map requesting 2000 workers exited 2 and the manager logged
  `Reservation rejected ... worker count 2000 is outside 1..1024.`
- `git diff --check`: passed.

Limitation: `client_node/Makefile` lists the header dependencies under a dead
`mgfs.o` target, so an incremental `make` does not rebuild `map.o` when
`manager.h` or `worker.h` change. Clean builds (as the suite does) are correct.


## Makefile header dependencies — 2026-11-10

Problem: header dependencies were hand-written and incomplete. In
`client_node/Makefile` they sat under a dead `mgfs.o` target, so editing
`manager.h` or `worker.h` did not rebuild `map.o`. The manager Makefile also
carried an unused `libutil` target and `-Iutil`, and the client used `-fPIC`,
which executables do not need.

Change: the three node Makefiles now share one layout. `CPPFLAGS` holds the
include paths, `VPATH = ../common` finds shared sources, and `-MMD -MP` makes
the compiler write a `.d` file per object listing every project header it
includes; the Makefile includes those files. The hand-written header rules,
`vpath %.h`, `libutil`, `-Iutil` and `-fPIC` were removed, and `clean` also
deletes the `.d` files. The root Makefile was converted from CRLF to LF line
endings. `.gitignore` now ignores `*.o`, `*.d` and the built node binaries
plus `programas/swap_case` (the tracked `programas/multigrep` is unaffected).

Executed checks:

- `make clean && make` from the root: all three nodes build, **no warnings**.
- Incremental rebuilds after `touch` (objects recompiled, all relinked):
  `manager.h` → manager.o, worker.o, map.o; `worker.h` → worker.o, map.o;
  `common.h` → every object that includes it in all three nodes;
  `common_cln.h` → worker.o, map.o (the supplied `common_cln.c` does not
  include its own header, so its object correctly stays). A second `make`
  compiles nothing.
- `python3 -B tests/test_failures.py`: **18 passed**, 3.865 seconds, exit 0;
  no build warnings. Artifacts: `/tmp/map-pending-tests-0kpvnbc2`.
- `git diff --check`: passed.

This resolves the Makefile limitation noted at the end of increment 3.


## Refactoring increment 4: worker structure — 2026-11-10

Structural refactoring of `worker_node/worker.c` only. Protocol, arguments,
failure timing and exit statuses are unchanged; two log messages changed.

- Failure simulation: the countdown and its original value, previously two
  loose ints threaded through main and the connection handler, are now
  `struct failure_simulation` (`requests_until_failure`,
  `configured_failure_request`, renamed from `failure_request_number`). Its
  three functions live in one FAILURE SIMULATION section instead of two.
  `simulate_failure_before_task` receives the input file and block index for
  its diagnostics, so the section does not depend on the task type.
- Sections follow the worker's lifecycle: failure simulation, manager
  registration, task reception, task execution, client connection handling,
  main. Every function is still defined before use, without prototypes.
- `main` declares each variable where it is first used and reads as a flow.
  The accept loop moved to `serve_clients`, which returns only if `accept`
  fails, removing the nonstandard inline banners and the unreachable code
  after `while (1)`. `connection_handler` is now `handle_client_connection`.
- `simulate_failure_before_accept` is called once after registration instead
  of on every loop iteration. Equivalent: the countdown only decreases in
  `simulate_failure_before_task`, which exits when it reaches 0.
- Includes grouped as system headers, then project headers, as in map.c.
  `register_with_manager`'s parameter is now `task_port_in_network_order`.
- Log changes (no test asserts them): `Task listener created; assigned port
  (network byte order)=N.` → `Task listener created on port N.` and
  `Client connected: address=A; port (network byte order)=N.` →
  `Client connected from A:N.`, both converting with `ntohs`.

Executed checks:

- `make` from the root: clean build, **no warnings** with `-Wall`.
- `python3 -B tests/test_failures.py`: **18 passed**, 3.837 seconds, exit 0;
  no build warnings. Artifacts: `/tmp/map-pending-tests-rju67vid`.
- Manual run with a manager, a worker with argument 0, one with argument 1
  and one without, and map requesting 3 workers with 8-byte blocks on
  `entrada/abecedario.txt` and `programas/swap_case.py`:
  - Worker 0 registered, logged the simulated failure before accept, exit 1;
    map reported reserved worker 1 unreachable.
  - Worker 1 received task 1 and logged the simulated failure on request 1
    with prior requests=0, exit 1; map queued task 1 and reassigned it.
  - Map exit 0, output identical to the case-swapped input.
  - The listener port the worker printed (46107) matched the endpoint the
    map received from the manager, confirming the host-order conversion.
- `git diff --check`: passed.


## Refactoring increment 5: manager.c consistency — 2026-11-10

Formatting and consistency changes to `manager_node/manager.c` only. Behavior,
protocol, arguments and runtime messages are unchanged.

- `main` already used `argc`/`argv` (changed by the author before this
  increment). Its section is now a standard MAIN EXECUTION FLOW section with
  opening and END OF lines, named as in map.c and worker.c.
- One blank line between sections, and one after each standard section title
  and before its END OF line, as in map.c and worker.c. Compact sections stay
  compact: each holds one small function or type.
- Includes grouped as system headers, then project headers.
- New `format_ipv4_address` (compact section ADDRESS FORMATTING) wraps
  `inet_ntop` with a caller-supplied buffer. Worker registration and the accept
  log both use it; the accept log previously used `inet_ntoa`, whose static
  buffer is shared by all threads. The printed text is the same.
- The registry TODO in `main` now says once what is missing and why: the
  protected `srv_addr_arr` API has no destructor.
- The reservation-lifecycle header comment was rewrapped to the line width.

Executed checks:

- `make` from the root: clean build, **no warnings** with `-Wall`.
- `python3 -B tests/test_failures.py`: **18 passed**, 4.098 seconds, exit 0;
  no build warnings. Artifacts: `/tmp/map-pending-tests-kgs66mls`.
- Manual run: manager, one worker, map requesting 1 worker on
  `entrada/abecedario.txt`. Map exit 0. The manager logged both connections as
  `Client connected from 127.0.0.1:<port>.`, the registration, the reservation,
  its release after the map disconnected, and both connection closures.
- `git diff --check`: passed.


## Bug fixes found during the review — 2026-11-10

Two defects reported separately during the structural review, fixed on request.

1. `worker_node/worker.c`, `receive_task_string`: the string length came from
   the network and went straight to `malloc`. A malformed client could make
   the worker allocate up to 2 GiB, and a length of 0 or a negative value
   reached `malloc` before being rejected. The length must now be in 1..65536
   (a local policy far above `PATH_MAX`); otherwise the worker logs
   `Invalid <field> length N; expected 1..65536 bytes.`, closes the
   connection and keeps serving. Since the length is now at least 1, the NUL
   check no longer needs its separate zero-length guard.
2. `client_node/map.c`, `free_inputs`: the loop index was `ssize_t` compared
   against a `size_t` count. It is now `size_t`. Harmless at runtime, but
   `-Wextra` flagged it as a signed/unsigned comparison.

Executed checks:

- `make` from the root: clean build, **no warnings** with `-Wall`. With
  `-Wall -Wextra -fsyntax-only`, the previous map.c reported the
  `file_index < file_count` sign comparison and the fixed one does not.
- `python3 -B tests/test_failures.py`: **18 passed**, 3.788 seconds, exit 0;
  no build warnings. Artifacts: `/tmp/map-pending-tests-5j3f9mh6`.
- Manual malformed-length check: with a manager and a registered worker, a
  Python client connected straight to the worker's task port and sent only a
  program length of 2^31-1, 0xFFFFFFFF (-1), 0 and 65537. For each, the worker
  logged the invalid-length message and closed the connection. A normal map
  job on the same worker afterwards exited 0.
- `git diff --check`: passed.

Limitation: the map does not check string lengths before sending. A path or
argument over 64 KiB would be rejected by every worker and the job would end
with exit 3; no realistic path or argument approaches that size.


## Shared task string limit — 2026-11-10

Follow-up to the string-length fix above, which used a worker-local 64 KiB
limit and left the map unaware of it. The limit is now a protocol constant,
`WORKER_MAX_TASK_STRING_LENGTH` in `worker_node/worker.h`, set to 131072 bytes
including the NUL: Linux's limit for one exec argument (`MAX_ARG_STRLEN` with
4 KiB pages), so a worker never rejects an argument `execvp` would accept.
`PATH_MAX` (4096) was not used because program arguments are not paths.

- `worker.c` checks received lengths against the shared constant.
- `map.c` gained `validate_program_arguments`, called from
  `parse_map_arguments`: an oversized argument ends the map with exit 1 before
  any worker is reserved. Paths are not checked there, because `stat` in
  `validate_map_paths` already fails for paths beyond `PATH_MAX`.

This replaces the 64 KiB value and resolves the limitation recorded above.

Executed checks:

- `make` from the root: clean build, **no warnings** with `-Wall`.
- `python3 -B tests/test_failures.py`: **18 passed**, 4.023 seconds, exit 0;
  no build warnings. Artifacts: `/tmp/map-pending-tests-ff12dxex`.
- Map with one program argument of 131071 characters (131072 bytes with the
  NUL, exactly the limit): exit 0; the worker received the argument for all
  four tasks.
- Map with a 131072-character argument: the kernel itself refused to start
  the map (`Argument list too long`, exit 126). On systems with 4 KiB pages the
  map's own check is therefore unreachable; it only takes effect where the
  kernel allows longer arguments (larger page sizes). It was not exercised.
- Direct lengths sent to the worker's task port: 131073, 0 and 0xFFFFFFFF were
  each rejected with `Invalid program length N; expected 1..131072 bytes.` and
  the connection was closed.
- `git diff --check`: passed.


## Presentation style: manager.c — 2026-11-10

First file converted to the new presentation style agreed with the author:
a file header comment, light `// ---` banners only around groups of related
functions, no END OF lines and no banner around `main`, and comments kept
only for contracts, ownership and non-obvious reasons.

`manager.c` now has three sections (Worker registration, Worker reservation,
Client connections) instead of ten; `connection_context` moved into Client
connections. Comment lines went from 84 to 55 and the file from 439 to 402
lines. A comparison of both versions with comments, whitespace and function
order ignored shows one difference only: a redundant `return;` at the end of
the `pthread_create` failure branch.

Executed checks:

- `make` from the root: clean build, **no warnings** with `-Wall`.
- `python3 -B tests/test_failures.py`: **18 passed**, 4.124 seconds, exit 0;
  no build warnings. Artifacts: `/tmp/map-pending-tests-gtpv4zmd`.
- Manual run with a manager, one worker and a one-worker map job: map exit 0;
  the manager logged registration, reservation and release as before.
- `git diff --check`: passed.


## Rename: map client → master — 2026-11-10

The client that splits the input and schedules tasks is now called the master,
matching its role in the master-worker architecture and the assignment's own
term ("maestro"). Entries above this one keep the old names as a historical
record: `client_node/map.c` is now `master_node/master.c`, the executable
`map` is now `master`, and the `[MAP]` log prefix is now `[MASTER]`.

- `git mv` moved `client_node/` to `master_node/` and `map.c` to `master.c`.
- Identifiers: `map_config` → `master_config`, `parse_map_arguments` →
  `parse_master_arguments`, `validate_map_paths` → `validate_job_paths`.
  `map_job` and `map_task` keep their names: they describe the map job and its
  tasks, which the master coordinates, not the process.
- Comments that said "map client" in manager, worker, their headers and
  `common.h` now say "master". The supplied `common_cln.h` was not modified.
- Root Makefile, master Makefile, `.gitignore`, `tests/test_failures.py`
  (module list, binary path, log labels), `CLAUDE.md` and `AGENTS.md` updated.
  The temporary directory prefix `map-pending-tests-` was kept so earlier
  artifact paths in this record stay recognizable.

Executed checks:

- `make` from the root: builds `manager_node/manager`, `worker_node/worker` and
  `master_node/master`, **no warnings** with `-Wall`.
- `python3 -B tests/test_failures.py`: **18 passed**, 4.150 seconds, exit 0;
  no build warnings. Artifacts: `/tmp/map-pending-tests-a40ymxow`.
- Manual run with a manager, one worker and `./master_node/master` on
  `entrada/abecedario.txt`: exit 0, every message prefixed with `[MASTER]`.
- `git diff --check`: passed.


## Presentation style: worker.c — 2026-11-10

Same style as manager.c: a file header describing the worker, `// ---`
banners for the five existing sections (Failure simulation, Manager
registration, Task reception, Task execution, Client connections), no END OF
lines and no banner around `main`. The Failure simulation and Task execution
banners carry a short description of how that part works. Comments that
restated the code were removed (for example `// It's the child`, the EINTR and
WIFEXITED narrations, the note before `free_task_request`); contracts,
ownership notes and non-obvious reasons were kept and tightened.

The file went from 641 to 625 lines and from 105 to 95 comment lines, while
gaining the file header and two section descriptions. Comparing both versions
with comments and whitespace ignored shows no code difference.

Executed checks:

- `make` from the root: clean build, **no warnings** with `-Wall`.
- `python3 -B tests/test_failures.py`: **18 passed**, 3.996 seconds, exit 0;
  no build warnings. Artifacts: `/tmp/map-pending-tests-umhivk1p`.
- `git diff --check`: passed.


## Presentation style: master.c and conventions — 2026-11-10

Last file converted to the new presentation style. `master.c` gained a file
header and went from ten sections to seven:

- Command-line configuration (unchanged).
- Input files and tasks: merges Input collection and Task construction, with a
  description of how files become globally numbered block tasks.
- Worker reservation and Task transmission (unchanged).
- Job state: the state types plus the queue and worker-state operations,
  merging Task scheduling and Worker state tracking, with a description of the
  scheduling rules (pending FIFO first, longest-idle worker, spares last).
- Initial dispatch.
- Task confirmation and reassignment, with a description of the event loop.
  `wait_for_worker_responses` moved here, next to the loop that calls it.

`main` has no banner. Redundant comments were removed (for example before
`closedir`, `free(full_path)`, the empty-file check and the final `return` of
`request_worker_reservation`), and long contracts were shortened. The comments
written at the author's request in `dispatch_initial_tasks` and
`dispatch_available_workers`, and the author's own note in `discard_worker`,
were kept. The file went from 968 to 934 lines. Comparing both versions with
comments, whitespace and function order ignored shows no code difference.

The comment conventions in `CLAUDE.md` and `AGENTS.md` now describe this style
(file header, dash banners around groups of functions, no END OF lines or
`main` banner, contract and reason comments only) instead of the asterisk
banners.

Executed checks:

- `make` from the root: clean build, **no warnings** with `-Wall`.
- `python3 -B tests/test_failures.py`: **18 passed**, 4.092 seconds, exit 0;
  no build warnings. Artifacts: `/tmp/map-pending-tests-37rqgdk3`.
- `git diff --check`: passed.


## Rename: Spanish directory names → English — 2026-11-11

Directories renamed with `git mv` (entries above keep the old paths as a
historical record):

| Before | After |
| --- | --- |
| `entrada/` | `input/` |
| `entrada/pruebas_directorio/` | `input/directory_test/` |
| `entrada/pruebas_directorio/ignorar/` | `input/directory_test/ignored/` |
| `salida/` | `sample_output/` |
| `salida/salida_prueba_directorio/` | `sample_output/directory_test/` |
| `programas/` | `programs/` |
| `ejemplos_sockets/` | `socket_examples/` |

`salida/` became `sample_output/` rather than `output/` because README.md and
AGENTS.md use `output/` as the fresh directory for new runs. File names inside
the directories were not changed. References were updated in README.md,
AGENTS.md, CLAUDE.md, `.gitignore`, `tests/test_failures.py` (module list) and
the description at the top of this file.

Executed checks:

- `make` and `make -C programs`: clean builds, no warnings. The rebuilt
  `programs/multigrep` is identical to the tracked binary.
- `sample_output/` matches fresh runs byte for byte: `input/abecedario.txt`
  with `programs/swap_case.py` and 8-byte blocks; `input/el_quijote.txt` with
  `programs/multigrep la el` and 524288-byte blocks; `input/directory_test`
  with `programs/swap_case.py` and 8-byte blocks (the empty file and the
  `ignored/` subdirectory produce no output).
- `python3 -B tests/test_failures.py`: **18 passed**, 3.891 seconds, exit 0;
  no build warnings. Artifacts: `/tmp/map-pending-tests-7atmv_cs`.
- `git diff --check`: passed.

Follow-up the same day, requested by the author: `sample_output/` was renamed
to `output/` (so `salida/` → `output/` and `salida/salida_prueba_directorio/`
→ `output/directory_test/`). Since `output/` now holds the reference results,
the run examples in README.md, AGENTS.md and CLAUDE.md write to `results/`
instead, and `.gitignore` ignores `results/`.

- Running the README commands from the repository root wrote `results/`, whose
  blocks for `abecedario.txt` and `el_quijote.txt` match `output/` byte for
  byte; `git status` did not list `results/`.
- `python3 -B tests/test_failures.py`: **18 passed**, 3.999 seconds, exit 0;
  no build warnings. Artifacts: `/tmp/map-pending-tests-pcxwxrr4`.
- `git diff --check`: passed.
