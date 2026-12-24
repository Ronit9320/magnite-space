"""A stand-in for `vllm serve`: the parts of its HTTP API Magnite uses, in the shapes of vLLM 0.14 and later.

Counts one token per word. The last user message picks the behaviour: "crash" ends the process mid-reply,
"long" ends with finish_reason "length".
"""
import json
import os
import subprocess
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PORT, MAX_LEN = int(sys.argv[1]), json.loads(sys.argv[2])  # null: an old server that does not report it
# A worker process of its own, like vLLM's engine core.
worker = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(600)"])
if len(sys.argv) > 3:
    with open(sys.argv[3], "w") as handle:
        handle.write(f"{os.getpid()} {worker.pid}")


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, value, status=200):
        data = json.dumps(value).encode()
        self.send_response(status)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        card = {"id": "m", "object": "model"}
        if MAX_LEN is not None:
            card["max_model_len"] = MAX_LEN
        self.reply({"object": "list", "data": [card]} if self.path == "/v1/models" else {})

    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        if self.path == "/tokenize":
            if MAX_LEN is None:
                return self.reply({"detail": "Not Found"}, 404)
            if "messages" in body:
                count = sum(len(m["content"].split()) + 4 for m in body["messages"])
            else:
                count = len(body["prompt"].split())
            return self.reply({"count": count, "max_model_len": MAX_LEN, "tokens": list(range(count))})
        text = body["messages"][-1]["content"]
        if text == "refuse":
            return self.reply({"error": {"message": "max_tokens is too large", "type": "BadRequestError",
                                         "param": "max_tokens", "code": 400}}, 400)
        self.send_response(200)
        self.end_headers()
        for word in ("hello", " there"):
            self.wfile.write(b"data: " + json.dumps(
                {"choices": [{"index": 0, "delta": {"content": word}, "finish_reason": None}]}).encode() + b"\n\n")
            self.wfile.flush()
            if text == "crash":
                os._exit(1)
        reason = "length" if text == "long" else "stop"
        self.wfile.write(b"data: " + json.dumps(
            {"choices": [{"index": 0, "delta": {}, "finish_reason": reason}]}).encode() + b"\n\ndata: [DONE]\n\n")


ThreadingHTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
