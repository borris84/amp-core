#!/usr/bin/env python3
"""A stand-in for an EchoLink directory server (TCP), for tests.

    echolink-dir-stub.py <port> <stations file> <log file>

Stations file: "call|number|ip|description" lines. A login ("l" ...) is
logged (0xAC shown as "|", CR as "/") and answered "OK" (or "BAD PASSWORD"
if the password is "wrong"); "s" gets the station list.
"""
import socket, sys, threading

port, stations_file, log_file = int(sys.argv[1]), sys.argv[2], sys.argv[3]

def station_list():
    rows = [l.strip().split("|") for l in open(stations_file) if l.strip()]
    out = "@@@\n%d\n" % len(rows)
    for call, num, ip, desc in rows:
        out += "%s\n%s [ON 12:00]\n%s\n%s\n" % (call, desc, num, ip)
    return (out + "+++").encode("latin-1")

def handle(c):
    c.settimeout(5)
    data = b""
    try:
        while True:
            d = c.recv(4096)
            if not d:
                break
            data += d
            if data[:1] == b"s" or (data[:1] == b"l" and data.count(b"\r") >= 3):
                break
    except socket.timeout:
        pass
    if data[:1] == b"l":
        text = data.decode("latin-1").replace("\xac", "|").replace("\r", "/")
        with open(log_file, "a") as f:
            f.write(text + "\n")
        c.sendall(b"BAD PASSWORD" if "||wrong/" in text else b"OK")
    elif data[:1] == b"s":
        c.sendall(station_list())
    c.close()

s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("127.0.0.1", port))
s.listen(16)
while True:
    c, _ = s.accept()
    threading.Thread(target=handle, args=(c,), daemon=True).start()
