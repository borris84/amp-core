#!/usr/bin/env python3
"""A stand-in for the AllStarLink stats API (GET /v1/stats/<node>), for the nettest
suite, on port 8099:
  1001: ASL3 (3.10.9), reported a minute ago    1002: HamVoIP, reported now
  1003: reported 2 hours ago                    1004: no version
  1005: a web page (as when there are too many questions)
  1007: known, but hasn't reported (stats is null)
  anything else: 404 and []"""
import json, sys, time
from http.server import BaseHTTPRequestHandler, HTTPServer

def stats(age, vers):
    return {"stats": {"id": 1, "node": 0, "data": {"apprptvers": vers, "apprptuptime": "100",
            "time": str(int(time.time()) - age), "nodes": "", "links": []}}, "node": {}}

class H(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass
    def do_GET(self):
        node = self.path.rsplit("/", 1)[-1]
        print("GET " + self.path, flush=True)
        body, ctype = None, "application/json"
        if node == "1001": body = stats(60, "3.10.9")
        elif node == "1002": body = stats(0, "hamvoip-1.7.1-01/22/2022")
        elif node == "1003": body = stats(7200, "3.10.9")
        elif node == "1004": body = stats(30, "")
        elif node == "1005": body, ctype = "<!DOCTYPE html><html>slow down</html>", "text/html"
        elif node == "1007": body = {"stats": None, "node": {}, "keyups": []}
        else: body = []
        out = (body if isinstance(body, str) else json.dumps(body)).encode()
        self.send_response(404 if body == [] else 200)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(out)))
        self.end_headers()
        self.wfile.write(out)

HTTPServer(("127.0.0.1", 8099), H).serve_forever()
