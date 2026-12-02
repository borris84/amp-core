#!/usr/bin/env python3
"""A stand-in for the ASL stats server: answers "ok" and writes each request's 
query to a file (one per line, with the time we got it)."""
import sys, time
from http.server import BaseHTTPRequestHandler, HTTPServer
from urllib.parse import urlsplit

port, path = int(sys.argv[1]), sys.argv[2]

class H(BaseHTTPRequestHandler):
    def do_GET(self):
        with open(path, "a") as f:
            f.write("%.3f %s\n" % (time.time(), urlsplit(self.path).query))
        body = b"ok"
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)
    def log_message(self, *a):
        pass

HTTPServer(("127.0.0.1", port), H).serve_forever()
