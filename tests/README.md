# Pending-task reassignment validation

## Run

From the repository root on Linux or WSL:

```sh
python3 -B tests/test_failures.py
```

Requires Python 3 (standard library only), GCC/cc, GNU Make, GNU coreutils
`stdbuf`, and local TCP sockets. No existing node processes are required.

The suite copies C sources, headers (dereferencing shared links), and Makefiles
into a fresh `/tmp/map-pending-tests-*` directory and runs `make clean` and
`make all` for manager_node, worker_node, client_node, and programas there.
Existing repository binaries are neither reused nor modified. Logs, generated
input, output, and binaries remain under that temporary directory for inspection.
The suite prints its artifact path. These artifacts may later be removed by the
OS; this document is the durable validation record.

Each case starts a fresh manager and registers real workers in order. The client
runs the real protocol. `gated_swap_case.py` is a processing fixture invoked through
Python: it waits for a gate file, then swaps ASCII case. Gates prevent healthy
workers from finishing before the required failures have been observed. For the
second-request failure, only the failing worker's first task is initially released.
This deliberately exercises the section's assumption that no idle worker exists
when a failure is detected. Timeouts turn hangs into test errors. Cleanup terminates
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
English runtime messages; no production diagnostic was changed.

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

This verifies the pending-task section's constrained scenario, not full fault
tolerance. It does not cover send failures, malformed peers, directory input,
invalid arguments, arbitrary timing, or a task failing again after reassignment.
The ephemeral manager port is selected by binding and closing a probe socket;
there is a small external port-reuse race before the manager binds it.

TODO: In the next approved client_node/map.c increment, implement and test immediate
reassignment to connected idle workers in FIFO availability order. Currently the
failure branch only queues work, so pending work can remain blocked if no busy
worker remains to trigger selection. This behavior was identified by inspection,
not exercised by this suite; the current increment authorizes tests only.

TODO: In a subsequent approved client_node/map.c increment, retain unused reserved
endpoints and try them when no connected idle worker is available. Initial dispatch
currently discards their addresses when input tasks run out. Test fewer tasks than
reserved workers, including unreachable unused workers. This is the following
assignment section and is outside the present validation scope.
