"""Wait for a test-controlled gate, then transform the input block."""
import pathlib
import sys
import time

data = sys.stdin.buffer.read()
gates = pathlib.Path(sys.argv[1])
deadline = time.monotonic() + 15
while not (gates / 'all').exists() and not (gates / data[:2].decode()).exists():
    if time.monotonic() > deadline:
        raise TimeoutError('Processing gate was not released')
    time.sleep(0.01)
sys.stdout.buffer.write(data.swapcase())
