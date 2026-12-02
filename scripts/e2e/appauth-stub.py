# Stand-in for https://api.allstarlink.org/v1/appauth/validate, for tests that
# have no network. Accepts the token "testtok" for any callsign (the reply is
# OHYES + the callsign in upper case); anything else gets "?".
import http.server, urllib.parse

class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        q = urllib.parse.parse_qs(urllib.parse.urlparse(self.path).query)
        t = q.get("t", [""])[0]
        u = q.get("u", [""])[0]
        body = ("OHYES" + u.upper()) if t == "testtok" else "?"
        self.send_response(200)
        self.send_header("Content-Type", "text/plain")
        self.end_headers()
        self.wfile.write(body.encode())

    def log_message(self, *a):
        pass

http.server.HTTPServer(("127.0.0.1", 8099), H).serve_forever()
