#!/usr/bin/env python3
"""Nodes that answer IAX2 POKEs with PONGs (the timestamp sent back) for the nettest
suite: port 4601 answers each one, 4602 doesn't answer the first two of each test
(answers the third), 4603 isn't there."""
import select, socket, struct

socks = {}
for port in (4601, 4602):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", port))
    socks[s] = port
seen = {}
while True:
    for s in select.select(list(socks), [], [])[0]:
        buf, addr = s.recvfrom(2048)
        if len(buf) < 12 or buf[10] != 6 or buf[11] != 0x1e:
            continue
        src, = struct.unpack(">H", buf[0:2])
        ts, = struct.unpack(">I", buf[4:8])
        port = socks[s]
        # (one test is one source port: count its pokes)
        n = seen[addr] = seen.get(addr, 0) + 1
        if port == 4602 and n < 3:
            print("poke %d from %s to %d dropped" % (n, addr, port), flush=True)
            continue
        print("poke %d from %s to %d answered" % (n, addr, port), flush=True)
        pong = struct.pack(">HHIBBBB", 0x8000 | 1, src & 0x7fff, ts, 0, 1, 6, 3)
        s.sendto(pong, addr)
