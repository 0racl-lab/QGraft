# SPDX-License-Identifier: MIT OR Apache-2.0
# Copyright (c) 2026 0racl-lab
"""
server.py - the operator sidecar for the Guardians inference-check pilot.

Runs next to a Lite node and answers inference checks over HTTP.

  GET  /health          -> {"status": "ok", "model_id": ..., "version": ...}
  POST /v1/infer        body {"prompt": "23+45="}
                        -> {"model_id": ..., "prompt": ..., "output": "068", "output_hash": ...}

Standard library HTTP server + numpy. No outbound network access needed.
"""

import json
import os
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import qgraft_infer as Q  # noqa: E402

VERSION = "pilot-v1"
PORT = int(os.environ.get("QGRAFT_PORT", "8471"))
MODEL_PATH = os.environ.get("QGRAFT_MODEL", Q.DEFAULT_MODEL_PATH)
EXPECTED_MODEL_ID = os.environ.get("QGRAFT_EXPECTED_MODEL_ID", "")
MAX_BODY = 1024

WEIGHTS = Q.load_model(MODEL_PATH)
MODEL_ID = Q.model_id(WEIGHTS)
if EXPECTED_MODEL_ID and EXPECTED_MODEL_ID != MODEL_ID:
    sys.exit(f"model id mismatch: expected {EXPECTED_MODEL_ID}, got {MODEL_ID}")


class Handler(BaseHTTPRequestHandler):
    server_version = "qgraft-sidecar/" + VERSION

    def _send(self, code, payload):
        body = json.dumps(payload).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path == "/health":
            self._send(200, {"status": "ok", "model_id": MODEL_ID, "version": VERSION})
        else:
            self._send(404, {"error": "not found"})

    def do_POST(self):
        if self.path != "/v1/infer":
            self._send(404, {"error": "not found"})
            return
        try:
            length = int(self.headers.get("Content-Length", "0"))
        except ValueError:
            length = 0
        if length <= 0 or length > MAX_BODY:
            self._send(400, {"error": "bad body size"})
            return
        try:
            req = json.loads(self.rfile.read(length))
            prompt = req["prompt"]
        except (ValueError, KeyError, TypeError):
            self._send(400, {"error": "expected JSON {\"prompt\": \"ab+cd=\"}"})
            return
        if not Q.valid_prompt(prompt):
            self._send(400, {"error": "prompt must look like 23+45= or 71-09="})
            return
        output = Q.generate(WEIGHTS, [prompt])[0]
        self._send(200, {
            "model_id": MODEL_ID,
            "prompt": prompt,
            "output": output,
            "output_hash": Q.output_hash(MODEL_ID, prompt, output),
        })

    def log_message(self, fmt, *args):
        sys.stderr.write("%s %s\n" % (time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()), fmt % args))


if __name__ == "__main__":
    print(f"qgraft sidecar {VERSION} on :{PORT}, model {MODEL_ID[:16]}...", flush=True)
    ThreadingHTTPServer(("0.0.0.0", PORT), Handler).serve_forever()
