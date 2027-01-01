"""A stand-in for the TV's network control, on this PC only. It answers like a Sony BRAVIA.

Used by switch_check.py. By hand:  python fake_tv.py <state file> <log file>
The state file holds "active" or "standby", and can be changed while it runs.
"""
import json, sys, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

KEY = "test-key-0000"


class FakeTv:
    """`input` is the URI being shown, or None while an app is open."""

    def __init__(self, address="127.0.0.1", power="active", input=None, boot_seconds=0, stuck=False):
        self.power, self.input, self.boot_seconds, self.stuck = power, input, boot_seconds, stuck
        self.ready_at, self.log = 0, []
        tv = self

        class Handler(BaseHTTPRequestHandler):
            def do_POST(self):
                request = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                reply = {"id": 1, **tv.answer(request["method"], request["params"], self.headers.get("X-Auth-PSK") == KEY)}
                body = json.dumps(reply, separators=(",", ":")).encode()
                self.send_response(200)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *a): pass

        self.server = ThreadingHTTPServer((address, 80), Handler)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def answer(self, method, params, key_ok):
        if method == "getPowerStatus":
            return {"result": [{"status": self.power}]}
        if not key_ok:
            return {"error": [403, "Forbidden"]}
        if method == "getPlayingContentInfo":
            return {"result": [{"uri": self.input, "title": "HDMI"}]} if self.input else {"error": [7, "Illegal State"]}
        self.log.append((time.monotonic(), method, params[0] if params else None))
        if method == "setPowerStatus":
            self.power = "active" if params[0]["status"] else "standby"
            self.ready_at = time.monotonic() + self.boot_seconds
        if method == "setPlayContent":
            if time.monotonic() < self.ready_at:
                return {"error": [7, "Illegal State"]}
            if not self.stuck:
                self.input = params[0]["uri"]
        return {"result": []}


if __name__ == "__main__":
    state_file, log_file = sys.argv[1], sys.argv[2]
    tv, written = FakeTv(), 0
    while True:
        tv.power = open(state_file).read().strip() or tv.power
        with open(log_file, "a") as f:
            for _, method, params in tv.log[written:]:
                f.write(f"{method} {json.dumps(params)}\n")
                written += 1
        time.sleep(0.2)
