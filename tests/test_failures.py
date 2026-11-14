"""Test how the master recovers from worker failures, using real nodes and
controlled task completion."""
import collections
import os
from pathlib import Path
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]


class FailureRecoveryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.artifacts = Path(tempfile.mkdtemp(prefix='master-worker-tests-'))
        print(f'Artifacts: {cls.artifacts}', flush=True)
        cls.build = cls.artifacts / 'build'
        cls.build.mkdir()
        # Copy sources; never reuse existing binaries. Node Makefiles find shared
        # sources through VPATH = ../common, so common/ must sit beside them.
        shutil.copytree(ROOT / 'common', cls.build / 'common',
                        ignore=lambda directory, names: [
                            name for name in names
                            if not name.endswith(('.c', '.h'))])
        with (cls.artifacts / 'build.log').open('w') as log:
            for module in ('manager_node', 'worker_node', 'master_node', 'programs'):
                destination = cls.build / module
                destination.mkdir()
                for source in (ROOT / module).iterdir():
                    if source.suffix in ('.c', '.h') or source.name == 'Makefile':
                        shutil.copy2(source, destination / source.name)
                for target in ('clean', 'all'):
                    subprocess.run(['make', '-C', str(destination), target],
                                   stdout=log, stderr=subprocess.STDOUT,
                                   check=True, timeout=30)

    def setUp(self):
        self.directory = self.artifacts / self._testMethodName
        self.directory.mkdir()
        self.output = self.directory / 'output'
        self.output.mkdir()
        self.gates = self.directory / 'gates'
        self.gates.mkdir()
        self.processes = []
        self.addCleanup(self.stop_processes)

    def stop_processes(self):
        # Each process group includes any processing children owned by that node.
        for process in reversed(self.processes):
            try:
                os.killpg(process.pid, signal.SIGTERM)
            except ProcessLookupError:
                pass
        for process in self.processes:
            try:
                process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                os.killpg(process.pid, signal.SIGKILL)
                process.wait(timeout=3)

    def start(self, name, arguments):
        with (self.directory / f'{name}.log').open('w') as log:
            process = subprocess.Popen(['stdbuf', '-oL', '-eL', *map(str, arguments)],
                                       cwd=ROOT, stdout=log, stderr=subprocess.STDOUT,
                                       start_new_session=True)
        self.processes.append(process)
        return process

    def log(self, name='master'):
        return (self.directory / f'{name}.log').read_text()

    def wait_for(self, name, text):
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            if text in self.log(name):
                return
            time.sleep(0.01)
        self.fail(f'Missing {text!r} in {name}; artifacts: {self.directory}\n{self.log(name)}')

    def launch_job(self, limits, task_count=8, block_size=11):
        with socket.socket() as probe:
            probe.bind(('127.0.0.1', 0))
            port = probe.getsockname()[1]
        self.start('manager', [self.build / 'manager_node/manager', port])
        self.wait_for('manager', 'Listening socket ready')
        self.workers = []
        for index, limit in enumerate(limits):
            arguments = [self.build / 'worker_node/worker', '127.0.0.1', port]
            if limit is not None:
                arguments.append(limit)
            self.workers.append(self.start(f'worker-{index}', arguments))
            # Registration order is synchronized by acknowledgment, not a sleep.
            self.wait_for(f'worker-{index}', 'Registration confirmed')
            if limit == 0:
                # Ensure the registered endpoint is unreachable before the master starts.
                self.assertEqual(self.workers[-1].wait(timeout=3), 1)
        self.blocks = [(f'{index:02d}'.encode() + b'aBzX09!?_' * block_size)[:block_size]
                       for index in range(task_count)]
        if task_count > len(limits):
            self.blocks[-1] = self.blocks[-1][:-1]
        input_path = self.directory / 'input.txt'
        input_path.write_bytes(b''.join(self.blocks))
        self.client = self.start('master', [self.build / 'master_node/master', '127.0.0.1',
                                        port, len(limits), block_size, input_path,
                                        self.output, sys.executable,
                                        ROOT / 'tests/gated_swap_case.py', self.gates])
        self.wait_for('master', 'Initial dispatch complete')

    def release(self, task='all'):
        (self.gates / task).touch()

    def verify_success(self, expected_retries):
        self.assertEqual(self.client.wait(timeout=15), 0, self.log())
        self.assertIn('All tasks completed and confirmed.', self.log())
        expected = {f'input.txt-{index:05d}': block.swapcase()
                    for index, block in enumerate(self.blocks)}
        self.assertEqual({path.name: path.read_bytes() for path in self.output.iterdir()},
                         expected)
        confirmations = re.findall(r'Task (\d+) confirmed by worker', self.log())
        self.assertCountEqual(confirmations, map(str, range(1, len(self.blocks) + 1)))
        pending = collections.deque()
        retries = 0
        for line in self.log().splitlines():
            queued = re.search(r'Task (\d+) queued in FIFO', line)
            assigned = re.search(r'Reassigning pending task (\d+)', line)
            if queued:
                pending.append(queued.group(1))
            elif assigned:
                self.assertTrue(pending, line)
                self.assertEqual(assigned.group(1), pending.popleft(), line)
                retries += 1
            elif 'Assigning new task' in line:
                self.assertFalse(pending, line)
        self.assertFalse(pending)
        self.assertEqual(retries, expected_retries)

    def worker_socket(self, index):
        match = re.search(rf'Sending initial task {index + 1}:.*socket=(\d+)', self.log())
        self.assertIsNotNone(match)
        return match.group(1)

    def make_available(self, index):
        self.release(f'{index:02d}')
        self.wait_for('master', f'Worker available and connected on socket {self.worker_socket(index)};')

    def crash_worker(self, index):
        # Kill the processing child too: it must not overwrite a recovered output.
        os.killpg(self.workers[index].pid, signal.SIGKILL)
        self.workers[index].wait(timeout=3)

    def verify_worker_fifo(self):
        available = collections.deque()
        for line in self.log().splitlines():
            joined = re.search(r'Worker available and connected on socket (\d+);', line)
            assigned = re.search(r'(?:Reassigning pending task|Assigning new task).*socket (\d+)', line)
            disconnected = re.search(r'Available worker disconnected \(socket (\d+)\)', line)
            if joined:
                self.assertNotIn(joined.group(1), available)
                available.append(joined.group(1))
            elif assigned:
                self.assertTrue(available, line)
                self.assertEqual(available.popleft(), assigned.group(1), line)
            elif disconnected:
                available.remove(disconnected.group(1))

    def test_idle_workers_follow_availability_order_and_rejoin_tail(self):
        self.launch_job([None, None, None, None], task_count=4)
        self.make_available(1)
        self.make_available(0)
        self.crash_worker(2)
        self.wait_for('master', f'Reassigning pending task 3 in FIFO order to socket {self.worker_socket(1)}.')
        self.release('02')
        self.wait_for('master', 'Task 3 confirmed by worker')
        # The recovered worker rejoins behind worker 0, which is still waiting.
        self.crash_worker(3)
        self.wait_for('master', f'Reassigning pending task 4 in FIFO order to socket {self.worker_socket(0)}.')
        self.release()
        self.verify_success(2)
        self.verify_worker_fifo()

    def test_disconnected_idle_worker_is_removed(self):
        self.launch_job([None, None, None], task_count=3)
        self.make_available(1)
        self.make_available(0)
        self.crash_worker(1)
        self.wait_for('master', f'Available worker disconnected (socket {self.worker_socket(1)})')
        self.crash_worker(2)
        self.wait_for('master', f'Reassigning pending task 3 in FIFO order to socket {self.worker_socket(0)}.')
        self.release()
        self.verify_success(1)
        self.verify_worker_fifo()

    def test_reassigned_task_survives_another_worker_failure(self):
        self.launch_job([None, 2, None], task_count=3)
        self.make_available(1)
        self.make_available(0)
        self.crash_worker(2)
        self.wait_for('master', f'Reassigning pending task 3 in FIFO order to socket {self.worker_socket(0)}.')
        self.assertEqual(self.workers[1].wait(timeout=3), 1)
        self.assertIn('Simulated failure before executing request 2', self.log('worker-1'))
        self.release()
        self.verify_success(2)
        self.verify_worker_fifo()

    def assert_reserved_attempts(self, expected):
        attempts = re.findall(r'Trying unused reserved worker (\d+) for pending work', self.log())
        self.assertEqual(attempts, list(map(str, expected)))

    def test_unused_reservations_stay_unconnected_without_failure(self):
        self.launch_job([None, None, None], task_count=1)
        self.release()
        self.verify_success(0)
        self.assert_reserved_attempts([])
        self.assertNotIn('Reserved worker 2 connected', self.log())
        self.assertNotIn('Reserved worker 3 connected', self.log())

    def test_unused_worker_recovers_only_active_worker_failure(self):
        self.launch_job([1, None, None], task_count=1)
        self.wait_for('master', 'Reserved worker 2 connected')
        self.release()
        self.verify_success(1)
        self.verify_worker_fifo()
        self.assert_reserved_attempts([2])
        self.assertNotIn('Reserved worker 3 connected', self.log())

    def test_unreachable_unused_worker_is_skipped_in_reservation_order(self):
        self.launch_job([1, 0, None, None], task_count=1)
        self.wait_for('master', 'Reserved worker 3 connected')
        self.release()
        self.verify_success(1)
        self.verify_worker_fifo()
        self.assert_reserved_attempts([2, 3])
        self.assertIn('Reserved worker 2 is unreachable', self.log())
        self.assertNotIn('Reserved worker 4 connected', self.log())

    def test_all_unused_workers_unreachable_exit_three(self):
        self.launch_job([1, 0, 0], task_count=1)
        self.assertEqual(self.client.wait(timeout=8), 3, self.log())
        self.assert_reserved_attempts([2, 3])
        self.assertNotIn('All tasks completed', self.log())
        self.assertEqual(list(self.output.iterdir()), [])

    def test_unreachable_reserves_leave_task_for_busy_worker(self):
        self.launch_job([1, None, 0, 0], task_count=2)
        self.wait_for('master', 'Reserved worker 4 is unreachable')
        self.assertIsNone(self.client.poll())
        self.assertNotIn('Reassigning pending task', self.log())
        self.release()
        self.verify_success(1)
        self.assert_reserved_attempts([3, 4])
        self.verify_worker_fifo()

    def test_connected_idle_worker_precedes_unused_reservation(self):
        self.launch_job([None, None, None], task_count=2)
        self.make_available(0)
        self.crash_worker(1)
        self.wait_for('master', f'Reassigning pending task 2 in FIFO order to socket {self.worker_socket(0)}.')
        self.release()
        self.verify_success(1)
        self.verify_worker_fifo()
        self.assert_reserved_attempts([])
        self.assertNotIn('Reserved worker 3 connected', self.log())

    def test_replacement_failure_uses_next_unused_reservation(self):
        self.launch_job([1, 1, None], task_count=1)
        self.wait_for('master', 'Reserved worker 3 connected')
        self.release()
        self.verify_success(2)
        self.verify_worker_fifo()
        self.assert_reserved_attempts([2, 3])
        self.assertEqual(self.workers[1].wait(timeout=3), 1)

    def test_initial_unreachable_worker_preserves_next_input_task(self):
        self.launch_job([0, None, None], task_count=1)
        self.release()
        self.verify_success(0)
        self.assertIn('Reserved worker 1 is unreachable', self.log())
        self.assertIn('Reserved worker 2 connected', self.log())
        self.assertNotIn('Reserved worker 3 connected', self.log())
        self.assert_reserved_attempts([])

    def test_all_initial_connections_fail_with_status_three(self):
        self.launch_job([0, 0], task_count=1)
        self.assertEqual(self.client.wait(timeout=8), 3, self.log())
        self.assert_reserved_attempts([])
        self.assertNotIn('All tasks completed', self.log())
        self.assertEqual(list(self.output.iterdir()), [])

    def test_no_failures(self):
        self.launch_job([None, None], block_size=7)
        self.release()
        self.verify_success(0)

    def test_first_request_failure(self):
        self.launch_job([1, None])
        self.wait_for('master', 'Task 1 queued in FIFO')
        self.assertEqual(self.workers[0].wait(timeout=3), 1)
        self.release()
        self.verify_success(1)

    def test_multiple_pending_tasks_use_fifo(self):
        self.launch_job([1, 1, None])
        self.wait_for('master', 'pending: 2')
        self.release()
        self.verify_success(2)

    def test_failure_on_second_request(self):
        self.launch_job([2, None], block_size=17)
        self.release('00')
        self.wait_for('master', 'Task 3 queued in FIFO')
        self.assertEqual(self.workers[0].wait(timeout=3), 1)
        self.assertIn('Simulated failure before executing request 2', self.log('worker-0'))
        self.release()
        self.verify_success(1)

    def test_task_count_equals_worker_count(self):
        self.launch_job([1, None], task_count=2)
        self.wait_for('master', 'Task 1 queued in FIFO')
        self.release()
        self.verify_success(1)
        self.assertNotIn('Assigning new task', self.log())
        self.assertIn('Worker available and connected', self.log())

    def test_all_workers_fail_with_status_three(self):
        self.launch_job([1, 1], task_count=3)
        self.assertEqual(self.client.wait(timeout=8), 3, self.log())
        self.assertIn('No workers available with unfinished work', self.log())
        self.assertNotIn('All tasks completed', self.log())
        self.assertEqual(list(self.output.iterdir()), [])
        for worker in self.workers:
            self.assertEqual(worker.wait(timeout=3), 1)


if __name__ == '__main__':
    unittest.main(verbosity=2)
