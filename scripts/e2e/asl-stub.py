#!/usr/bin/env python3
"""A stand-in for AllStarLink, for the check suite: the registration server (POST /), the
test servers that say where they see you (GET /ip, and UDP port 8101), the stats API (/stats/<node>), the 
node probe (/probe/<node>) on port 8100, and DNS on port 53.
  2001: everything is right (port 4570)
  2002: the password is refused; AllStarLink last saw it 3 days ago, and it isn't in DNS
  2003: registered, but somebody else registers it too: another address and port. No answer from outside
  anything else: not known
/tmp/e2e/asl-mode: "cgnat" (UDP sees another address), "clock" (the clock is 10 minutes off)"""
import json, socket, struct, threading, time
from datetime import datetime, timedelta, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE, OTHER, THERE = "203.0.113.5", "198.51.100.9", "192.0.2.77"

def mode():
    try:
        return open("/tmp/e2e/asl-mode").read().strip()
    except OSError:
        return ""

def stats(seen, port):
    now = int(time.time())
    return {"stats": {"data": {"apprptvers": "x", "time": str(now - min(seen, 60 * 60 * 24)), "nodes": ""}},
            "node": {"name": 1, "ipaddr": HERE, "regseconds": now - seen, "iptime": "2026-01-02 03:04:05", 
                     "server": {"udpport": port}}}

def probe(v4, port, dns="found"):
    return {"schema": 1, "cached": False, "dns": {"status": dns, "port": port}, "ipv4": v4,
            "ipv6": {"status": "no_address", "address": None, "rtt_ms": None, "reason": None}}

class H(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass
    def date_time_string(self, timestamp=None):
        d = datetime.now(timezone.utc) - (timedelta(minutes=10) if mode() == "clock" else timedelta(0))
        return d.strftime("%a, %d %b %Y %H:%M:%S GMT")
    def answer(self, code, body):
        out = (body if isinstance(body, str) else json.dumps(body)).encode()
        self.send_response(code)
        self.send_header("Content-Length", str(len(out)))
        self.end_headers()
        self.wfile.write(out)
    def do_POST(self):
        req = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        node, d = next(iter(req["data"]["nodes"].items()))
        ok = d["passwd"] == "right"
        print("register", node, req["port"], ok, flush=True)
        self.answer(200, {"ipaddr": HERE, "port": req["port"], "refresh": 179, "data": [
            "%s successfully registered @ %s:%d" % (node, HERE, req["port"]) if ok else node + " not registered: wrong password"]})
    def do_GET(self):
        node = self.path.rsplit("/", 1)[-1]
        if self.path == "/ip":
            self.answer(200, HERE + "\n")
        elif self.path.startswith("/stats/"):
            a = {"2001": stats(40, 4570), "2002": stats(3 * 86400 + 60, 4570), "2003": stats(50, 4999)}.get(node)
            self.answer(200 if a else 404, a or [])
        elif self.path.startswith("/probe/"):
            self.answer(200, {
                "2001": probe({"status": "reachable", "address": HERE, "rtt_ms": 17.2, "reason": None}, 4570),
                "2003": probe({"status": "unreachable", "address": THERE, "rtt_ms": None, "reason": "timeout"}, 4999)
                }.get(node, probe({"status": "no_address"}, None, "not_found")))
        else:
            self.answer(200, "OK")

def udp():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 8101))
    while True:
        _, addr = s.recvfrom(2048)
        s.sendto(("%s:%d" % (OTHER if mode() == "cgnat" else HERE, addr[1])).encode(), addr)

def name(n):
    return b"".join(bytes([len(p)]) + p.encode() for p in n.split(".")) + b"\0"

def dns():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 53))
    ports, ips = {"2001": 4570, "2003": 4999}, {"2001": HERE, "2003": THERE}
    while True:
        q, addr = s.recvfrom(2048)
        parts, p = [], 12
        while q[p]:
            parts.append(q[p + 1:p + 1 + q[p]].decode().lower())
            p += 1 + q[p]
        question, (qtype,) = q[12:p + 5], struct.unpack(">H", q[p + 1:p + 3])
        rd = None
        if qtype == 33 and parts[0] == "_iax" and parts[2] in ports:
            rd = struct.pack(">HHH", 10, 10, ports[parts[2]]) + name("%s.nodes.allstarlink.org" % parts[2])
        elif qtype == 1 and parts[0] in ips:
            rd = socket.inet_aton(ips[parts[0]])
        r = q[:2] + struct.pack(">HHHHH", 0x8180 | (0 if rd else 3), 1, 1 if rd else 0, 0, 0) + question
        if rd:
            r += b"\xc0\x0c" + struct.pack(">HHIH", qtype, 1, 60, len(rd)) + rd
        s.sendto(r, addr)

for f in (udp, dns):
    threading.Thread(target=f, daemon=True).start()
ThreadingHTTPServer(("127.0.0.1", 8100), H).serve_forever()
