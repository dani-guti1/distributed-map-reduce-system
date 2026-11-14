# Integration tests

`test_failures.py` runs the real manager, workers and master and checks how the
master recovers from worker failures.

## Running

From the repository root, on Linux or WSL:

```sh
python3 -B tests/test_failures.py                                            # all tests
python3 -B tests/test_failures.py FailureRecoveryTests.test_no_failures      # one test
```

Requirements: Python 3 (standard library only), a C compiler, GNU Make, GNU
coreutils `stdbuf` and local TCP sockets. No node needs to be running.

## How it works

- **Isolated build.** The suite copies the sources and Makefiles to a fresh
  `/tmp/master-worker-tests-*` directory and builds every node there, so the
  binaries in the repository are neither used nor modified. Logs, inputs and
  outputs of every test stay in that directory, whose path is printed.
- **Real processes.** Each test starts its own manager on a free port, registers
  workers in a fixed order and runs the master against a generated input.
- **Controlled timing.** The processing program is `gated_swap_case.py`, which
  waits until the test creates a gate file for its block before swapping the
  case of the data. Tests release blocks one by one, so failures happen at exact
  points instead of depending on timing.
- **Failures.** Workers crash through their failure argument (on their Nth
  task, or before accepting any connection) or are killed with `SIGKILL`.
- **Checks.** Successful runs must produce exactly the expected output files and
  bytes, with every task confirmed once. Failed tasks must be retried in FIFO
  order and before new input, which the tests verify by parsing the master's
  log. Runs without enough workers must exit with status 3.

## Scenarios

| Test | Scenario |
| --- | --- |
| `test_no_failures` | Two workers, no failures |
| `test_first_request_failure` | The first worker crashes on its first task |
| `test_multiple_pending_tasks_use_fifo` | Two workers crash; their tasks are retried in FIFO order before new input |
| `test_failure_on_second_request` | A worker completes one task and crashes on its second |
| `test_task_count_equals_worker_count` | No input left when a worker fails; an idle worker recovers its task |
| `test_all_workers_fail_with_status_three` | Every worker fails with work left; exit 3 and no output |
| `test_idle_workers_follow_availability_order_and_rejoin_tail` | Retries go to the longest-idle worker, which then rejoins the end of the queue |
| `test_disconnected_idle_worker_is_removed` | An idle worker disconnects and is removed from the queue |
| `test_reassigned_task_survives_another_worker_failure` | A retried task reaches a worker that also fails and is recovered again |
| `test_unused_reservations_stay_unconnected_without_failure` | Fewer tasks than workers; spares are never connected |
| `test_unused_worker_recovers_only_active_worker_failure` | The only active worker fails; the first spare recovers its task |
| `test_unreachable_unused_worker_is_skipped_in_reservation_order` | An unreachable spare is skipped for the next one |
| `test_all_unused_workers_unreachable_exit_three` | Every spare is unreachable; exit 3 |
| `test_unreachable_reserves_leave_task_for_busy_worker` | Spares are unreachable; the task waits for a busy worker |
| `test_connected_idle_worker_precedes_unused_reservation` | An idle connected worker is preferred over a spare |
| `test_replacement_failure_uses_next_unused_reservation` | A spare fails too; the next spare recovers the task |
| `test_initial_unreachable_worker_preserves_next_input_task` | An unreachable worker at start does not consume a task |
| `test_all_initial_connections_fail_with_status_three` | No worker is reachable at start; exit 3 |

The suite covers these scenarios, not every possible timing: it does not test
network partitions, partial messages or failures while sending a task.
