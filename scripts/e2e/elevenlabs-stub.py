#!/usr/bin/env python3
"""A stand-in for ElevenLabs' text-to-speech API, for tests.

    elevenlabs-stub.py <port> <log file>

POST /v1/text-to-speech/<voice>?output_format=... with xi-api-key "testkey" gets 1 s of
a 440 Hz tone at -40 dBFS, 48 kHz 16-bit little-endian mono; another key gets a 401.
Each request is logged as one JSON line (voice, query, key, model_id, text, voice_settings).
GET /v1/voices/<voice>/settings gets the voice's stored settings (logged as {"get": path}).
GET /v1/models gets three models and their languages (eleven_v4_turbo: en, fr, de, es, it, pt,
nl, ja; not Thai); another key gets a 401.
The model "no_lang_model" (en, fr) refuses a language_code with a 400, as some models do;
the voice "FAILVOICE" always gets a 500 (ElevenLabs is down, but answers /v1/models).
"""
import json, math, struct, sys
from http.server import BaseHTTPRequestHandler, HTTPServer
from urllib.parse import urlparse, parse_qs

port, log_file = int(sys.argv[1]), sys.argv[2]
amp = 32767 * 10 ** (-40 / 20)
PCM = b"".join(struct.pack("<h", int(round(amp * math.sin(2 * math.pi * 440 * i / 48000))))
               for i in range(48000))

MODELS = [
    {"model_id": "eleven_multilingual_v2", "can_do_text_to_speech": True,
     "languages": [{"language_id": "en", "name": "English"}]},
    {"model_id": "eleven_v4_turbo", "can_do_text_to_speech": True,
     "languages": [{"language_id": l, "name": l} for l in ("en", "fr", "de", "es", "it", "pt", "nl", "ja")]},
    {"model_id": "no_lang_model", "can_do_text_to_speech": True,
     "languages": [{"language_id": l, "name": l} for l in ("en", "fr")]},
]

SETTINGS = {"stability": 0.3, "similarity_boost": 0.8, "style": 0.1, "use_speaker_boost": False,
            "speed": 1.0, "other": "x"}

class H(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass
    def do_GET(self):
        u = urlparse(self.path)
        with open(log_file, "a") as f:
            f.write(json.dumps({"get": u.path, "key": self.headers.get("xi-api-key")}) + "\n")
        if u.path == "/v1/models":
            if self.headers.get("xi-api-key") != "testkey":
                self.send_response(401); self.send_header("Content-Length", "0"); self.end_headers(); return
            msg = json.dumps(MODELS).encode()
        elif u.path.startswith("/v1/voices/") and u.path.endswith("/settings"):
            msg = json.dumps(SETTINGS).encode()
        else:
            self.send_response(404); self.end_headers(); return
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(msg)))
        self.end_headers(); self.wfile.write(msg)
    def do_POST(self):
        u = urlparse(self.path)
        body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
        rec = {"voice": u.path.rsplit("/", 1)[-1], "query": parse_qs(u.query),
               "key": self.headers.get("xi-api-key"), "model_id": body.get("model_id"),
               "text": body.get("text"), "voice_settings": body.get("voice_settings")}
        if "language_code" in body:
            rec["language_code"] = body["language_code"]
        with open(log_file, "a") as f:
            f.write(json.dumps(rec) + "\n")
        if not u.path.startswith("/v1/text-to-speech/"):
            self.send_response(404); self.end_headers(); return
        if rec["voice"] == "FAILVOICE":
            self.send_response(500); self.send_header("Content-Length", "0"); self.end_headers(); return
        if rec["model_id"] == "no_lang_model" and "language_code" in body:
            msg = json.dumps({"detail": {"status": "invalid_request",
                "message": "language_code is not supported for this model"}}).encode()
            self.send_response(400)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(msg)))
            self.end_headers(); self.wfile.write(msg); return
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
