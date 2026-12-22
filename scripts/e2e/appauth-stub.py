# Stand-in for the ASL App Authentication API (ASL002), for tests that have no
# network:
#
#   GET  .../validate?t=TOKEN&u=CALLSIGN  "OHYES" + the call sign in upper case, or "?"
#        Accepts the token "testtok" for any call sign, and the tokens it issued
#        (each once, for the call sign it was issued to, as GETDEL does).
#   POST .../request {"username", "password", "client-id", "request-id"}
#        {"status": true, "auth-token": "<sha256 hex>", "request-id"} when the
#        password is "goodpass" (any call sign), else status false and null.
#
#   appauth-stub.py [port] [log]
# The log has a JSON line for each request (the password left out, with
# "password_ok" instead).
import hashlib, http.server, json, os, sys, threading, urllib.parse

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8099
LOG = sys.argv[2] if len(sys.argv) > 2 else None
issued = {}
lock = threading.Lock()


def log(entry):
    if LOG:
        with lock, open(LOG, "a") as f:
            f.write(json.dumps(entry) + "\n")


class H(http.server.BaseHTTPRequestHandler):
    def reply(self, code, body, ctype):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        q = urllib.parse.parse_qs(urllib.parse.urlparse(self.path).query)
        t = q.get("t", [""])[0]
        u = q.get("u", [""])[0]
        with lock:
            owner = issued.pop(t, None)
        ok = t == "testtok" or (owner is not None and owner.upper() == u.upper())
        log({"kind": "validate", "token": t, "callsign": u, "ok": ok})
        self.reply(200, (("OHYES" + u.upper()) if ok else "?").encode(), "text/plain")

    def do_POST(self):
        n = int(self.headers.get("Content-Length") or 0)
        raw = self.rfile.read(n)
        try:
            j = json.loads(raw)
        except ValueError:
            log({"kind": "request", "bad": raw.decode(errors="replace")})
            return self.reply(400, b"", "text/plain")
        ok = isinstance(j, dict) and j.get("password") == "goodpass" and bool(j.get("username")) and \
            bool(j.get("client-id"))
        token = None
        if ok:
            token = hashlib.sha256(os.urandom(16)).hexdigest()
            with lock:
                issued[token] = j["username"]
        log({"kind": "request", "path": self.path, "content_type": self.headers.get("Content-Type"),
             "username": j.get("username"), "client_id": j.get("client-id"),
             "request_id": j.get("request-id"), "password_ok": ok, "token": token})
        out = {"status": ok, "auth-token": token}
        if isinstance(j.get("request-id"), str):
            out["request-id"] = j["request-id"]
        self.reply(200, json.dumps(out).encode(), "application/json")

    def log_message(self, *a):
        pass


http.server.ThreadingHTTPServer(("127.0.0.1", PORT), H).serve_forever()
