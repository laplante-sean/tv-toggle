"""A stand-in for the TV's network control, on 127.0.0.1 only. State is read from a file so a test can change it."""
import json, sys
from http.server import BaseHTTPRequestHandler, HTTPServer

state_file, log_file = sys.argv[1], sys.argv[2]

class Tv(BaseHTTPRequestHandler):
    def do_POST(self):
        request = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        method, state = request["method"], open(state_file).read().strip()
        key_ok = self.headers.get("X-Auth-PSK") == "test-key-0000"
        if method == "getPowerStatus":
            reply = {"result": [{"status": state}], "id": 1}
        elif not key_ok:
            reply = {"error": [403, "Forbidden"], "id": 1}
        else:
            reply = {"result": [], "id": 1}
            with open(log_file, "a") as f:
                f.write(f"{method} {json.dumps(request['params'])}\n")
        body = json.dumps(reply).encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)
    def log_message(self, *a): pass

HTTPServer(("127.0.0.1", 80), Tv).serve_forever()
