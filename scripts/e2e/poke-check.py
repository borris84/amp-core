#!/usr/bin/env python3
"""Checks a node's answers to POKEs, for the poke suite.   poke-check.py PORT"""
import socket, struct, sys

port, fails = int(sys.argv[1]), 0


def poke(src, ts, ies=b""):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(2)
    s.connect(("127.0.0.1", port))
    s.send(struct.pack(">HHIBBBB", 0x8000 | src, 0, ts, 0, 0, 6, 0x1e) + ies)
    try:
        return s.recv(2048), "127.0.0.1:%d" % s.getsockname()[1]
    except socket.timeout:
        return b"", ""


def check(what, got, want):
    global fails
    ok = got == want
    fails += not ok
    print("  %s %s" % ("ok  " if ok else "FAIL", what) + ("" if ok else ": %s (want %s)" % (got.hex(), want.hex())))


ie = lambda i, v: bytes([i, len(v)]) + v.encode()
# (Asterisk's answers to the same POKEs)
for src, ts in ((0, 0), (1234, 0), (1, 5)):
    check("call %d, time %d: 12 bytes, as Asterisk" % (src, ts), poke(src, ts)[0],
          struct.pack(">HHIBBBB", 0x8001, src, ts, 0, 1, 6, 3))
# A forwarded one: our address as the node sees it, and where the PONG goes on to
got, me = poke(0, 7, ie(0x22, "10.1.2.3:4569"))
check("a forwarded POKE: with the addresses", got,
      struct.pack(">HHIBBBB", 0x8000, 0, 7, 0, 0, 6, 3) + ie(0x12, me) + ie(0x21, "10.1.2.3:4569"))
sys.exit(fails != 0)
