#!/usr/bin/env python3
"""A DNS server for the nettest suite (UDP, port 53): ASL's SRV records for a few
nodes and their hosts' A records (127.0.0.1). Each SRV answer carries extra TXT
records, so it is much bigger than 128 bytes, as real answers can be.
  1001: port 4601   1002: port 4602   1003: port 4603 (nothing answers)
  1004: port 4601, SERVFAIL the first time it's asked
  anything else: no such name
The address to listen on can be given (default: 127.0.0.1)."""
import socket, struct, sys

SRV = {"1001": 4601, "1002": 4602, "1003": 4603, "1004": 4601}
asked = {}

def name(n):
    return b"".join(bytes([len(p)]) + p.encode() for p in n.split(".")) + b"\0"

def qname(buf, p):
    parts = []
    while buf[p]:
        parts.append(buf[p + 1:p + 1 + buf[p]].decode())
        p += 1 + buf[p]
    return ".".join(parts), p + 1

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind((sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1", 53))
while True:
    q, addr = s.recvfrom(2048)
    qid, = struct.unpack(">H", q[:2])
    n, p = qname(q, 12)
    qtype, = struct.unpack(">H", q[p:p + 2])
    question = q[12:p + 4]
    low = n.lower()
    answers, extra, rcode = [], [], 3
    node = low.split(".")[2] if low.startswith("_iax._udp.") else None
    if qtype == 33 and node in SRV:
        asked[node] = asked.get(node, 0) + 1
        if node == "1004" and asked[node] == 1:
            rcode = 2
        else:
            rcode = 0
            rdata = struct.pack(">HHH", 10, 10, SRV[node]) + name("n%s.test.example" % node)
            answers.append(b"\xc0\x0c" + struct.pack(">HHIH", 33, 1, 60, len(rdata)) + rdata)
            for i in range(4):
                t = ("padding record %d " % i).ljust(60, "x").encode()
                rd = bytes([len(t)]) + t
                extra.append(b"\xc0\x0c" + struct.pack(">HHIH", 16, 1, 60, len(rd)) + rd)
    elif qtype == 1 and low.endswith(".test.example"):
        rcode = 0
        answers.append(b"\xc0\x0c" + struct.pack(">HHIH", 1, 1, 60, 4) + socket.inet_aton("127.0.0.1"))
    flags = 0x8180 | rcode
    r = struct.pack(">HHHHHH", qid, flags, 1, len(answers), 0, len(extra)) + question
    r += b"".join(answers) + b"".join(extra)
    print("dns %s type %d rcode %d %d bytes" % (n, qtype, rcode, len(r)), flush=True)
    s.sendto(r, addr)
