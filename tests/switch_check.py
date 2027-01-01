"""Checks turning the TV on and changing its input, against fake TVs on this PC. Changes no displays.

    python tests/switch_check.py <path to switch_check.exe>
"""
import shutil, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from fake_tv import FakeTv

PC, OTHER = "extInput:hdmi?port=3", "extInput:hdmi?port=1"

# what, the TV, chosen port, when Windows sees it, commands it should get, seconds allowed
CASES = [
    ("on, another input", dict(input=OTHER), 3, "always", ["setPlayContent"], 4),
    ("on, an app open", dict(input=None), 3, "always", ["setPlayContent"], 4),
    ("on, already on the PC's input", dict(input=PC), 3, "always", [], 1.5),
    ("on, hides the PC on other inputs", dict(input=OTHER), 3, "on-input", ["setPlayContent"], 5),
    ("on, never changes input", dict(input=OTHER, stuck=True), 3, "always", ["setPlayContent"], 9),
    ("input set to \"Don't change\"", dict(input=OTHER), 0, "always", [], 1.5),
    ("off, slow to start", dict(power="standby", input=OTHER, boot_seconds=5), 3, "always", ["setPowerStatus", "setPlayContent"], 14),
]


def run(number, case):
    what, tv, port, sees, expected, limit = case
    address = f"127.0.0.{number + 10}"
    fake = FakeTv(address, **tv)
    with tempfile.TemporaryDirectory() as folder:  # the program keeps its settings next to itself
        exe = shutil.copy(sys.argv[1], folder)
        start = time.monotonic()
        try:
            p = subprocess.run([exe, address, str(port), sees], capture_output=True, text=True, timeout=30)
            output, took = p.stdout.split(), time.monotonic() - start
        except subprocess.TimeoutExpired:
            output, took = ["timed out"], 30
    sent = list(dict.fromkeys(method for _, method, _ in fake.log))  # retries are fine
    uris = {params["uri"] for _, method, params in fake.log if method == "setPlayContent"}
    ok = output == ["switched"] and sent == expected and uris <= {PC} and took <= limit
    return ok, f"{'PASS' if ok else 'FAIL'}  {what}: sent {sent or 'nothing'}, {' '.join(output) or 'no switch'} after {took:.1f} s"


with ThreadPoolExecutor(len(CASES)) as pool:
    results = list(pool.map(run, range(len(CASES)), CASES))
for _, line in results:
    print(line)
sys.exit(not all(ok for ok, _ in results))
