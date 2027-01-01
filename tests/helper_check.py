"""Checks what the background helper does when the TV is turned off or the controller button is held.
Uses fake TVs on this PC and changes no displays. Needs at least two monitors in use.

    python tests/helper_check.py <path to helper_check.exe>
"""
import shutil, subprocess, sys, tempfile, threading
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from fake_tv import FakeTv

# what, TV power at the start, what happens after 5 seconds, seconds, arguments, commands it should start
CASES = [
    ("TV turned off while in use", "active", "standby", 16, ["on-desktop"], ["--off"]),
    ("TV off from the start, after 'Switch anyway'", "standby", None, 12, ["on-desktop"], []),
    ("TV already off when signing in", "standby", None, 12, ["on-desktop", "--signin"], ["--off"]),
    ("TV stops answering for a moment", "active", "silent", 16, ["on-desktop"], []),
    ("TV turned off, option not chosen", "active", "standby", 16, ["on-desktop", "--keep"], []),
    ("button held while the TV is in use", "active", None, 5, ["on-desktop", "--hold"], ["--off"]),
    ("button held while it isn't", "active", None, 5, ["not-connected", "--hold"], ["--on"]),
]


def run(number, case):
    what, power, later, seconds, arguments, expected = case
    address = f"127.0.0.{number + 30}"
    tv = FakeTv(address, power)

    def change():
        if later == "silent":
            tv.server.shutdown()
            tv.server.server_close()
        else:
            tv.power = later

    if later:
        threading.Timer(5, change).start()
    with tempfile.TemporaryDirectory() as folder:  # the program keeps its settings next to itself
        exe = shutil.copy(sys.argv[1], folder)
        p = subprocess.run([exe, address, str(seconds), *arguments], capture_output=True, text=True, timeout=40)
    output = p.stdout.split()
    ok = p.returncode == 0 and output == expected
    return ok, f"{'PASS' if ok else 'FAIL'}  {what}: {' '.join(output) or 'nothing'}"


with ThreadPoolExecutor(len(CASES)) as pool:
    results = list(pool.map(run, range(len(CASES)), CASES))
for _, line in results:
    print(line)
sys.exit(not all(ok for ok, _ in results))
