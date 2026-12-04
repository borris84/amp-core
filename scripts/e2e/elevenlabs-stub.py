#!/usr/bin/env python3
"""A stand-in for ElevenLabs' text-to-speech API, for tests.

    elevenlabs-stub.py <port> <log file>

POST /v1/text-to-speech/<voice>?output_format=... with xi-api-key "testkey" gets 1 s of
a 440 Hz tone at -40 dBFS, 48 kHz 16-bit little-endian mono; another key gets a 401.
Each request is logged as one JSON line (voice, query, key, model_id, text).
"""
import json, math, struct, sys
from http.server import BaseHTTPRequestHandler, HTTPServer
from urllib.parse import urlparse, parse_qs

port, log_file = int(sys.argv[1]), sys.argv[2]
amp = 32767 * 10 ** (-40 / 20)
PCM = b"".join(struct.pack("<h", int(round(amp * math.sin(2 * math.pi * 440 * i / 48000))))
               for i in range(48000))

class H(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass
    def do_POST(self):
        u = urlparse(self.path)
        body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
        rec = {"voice": u.path.rsplit("/", 1)[-1], "query": parse_qs(u.query),
               "key": self.headers.get("xi-api-key"), "model_id": body.get("model_id"),
               "text": body.get("text")}
        with open(log_file, "a") as f:
            f.write(json.dumps(rec) + "\n")
        if not u.path.startswith("/v1/text-to-speech/"):
            self.send_response(404); self.end_headers(); return
        if rec["key"] != "testkey":
            msg = json.dumps({"detail": {"status": "invalid_api_key", "message": "Invalid API key"}}).encode()
            self.send_response(401)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(msg)))
            self.end_headers(); self.wfile.write(msg); return
        self.send_response(200)
        self.send_header("Content-Type", "audio/pcm")
        self.send_header("Content-Length", str(len(PCM)))
        self.end_headers(); self.wfile.write(PCM)

HTTPServer(("127.0.0.1", port), H).serve_forever()
