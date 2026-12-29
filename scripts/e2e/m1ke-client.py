#!/usr/bin/env python3
"""Calls a node the way a SharkRF M1KE does, for the textack suite.

  m1ke-client.py PORT NODE keep SECONDS

Sends its link list ("L N0CALL") every 10 s. Until that is acknowledged it is
sent again every 500 ms; after 10 times the call is given up, without a hangup, 
and a new one is made. Prints: calls=N resent=N lists=N acks=N (acks: lists that
got an ACK with their own time stamp).

  m1ke-client.py PORT NODE again

A resent list gets another ACK. Then the same node calls again without a hangup,
first from another address (the first call must stay), then from the first call's
(it must be ended). Prints: resend=yes|no other=kept|ended same=kept|ended
The last call hangs up with the reason "Bye now" and code 16.
"""
import random, socket, struct, sys, time

IAX, TEXT = 6, 7
NEW, PING, PONG, ACK, HANGUP, ACCEPT, LAGRQ, LAGRP, CALLTOKEN = 1, 2, 3, 4, 5, 7, 0x0b, 0x0c, 40


def ie(i, v):
    v = v.encode() if isinstance(v, str) else v
    return bytes([i, len(v)]) + v


class Call:
    def __init__(self, port, node, ip="127.0.0.1", s=None):
        self.hub = ("127.0.0.1", port)
        if s is None:
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.bind((ip, 0))
        self.s, self.me, self.t0 = s, random.randint(100, 30000), time.time()
        self.oseq = self.iseq = self.them = 0
        self.acked, self.reached, self.acks, self.ended, self.up = False, 0, [], False, False
        ies = ie(0x0b, struct.pack(">H", 2)) + ie(1, node) + ie(2, "1999") + ie(4, "N0CALL") + ie(6, "radio") + \
            ie(8, struct.pack(">I", 0x2e)) + ie(9, struct.pack(">I", 0))
        self.ies = ies
        self.send(IAX, NEW, ies + ie(0x36, ""))
        end = time.time() + 6
        while not self.up and time.time() < end:
            self.run(0.1)
        if not self.up:
            print("timeout")
            sys.exit(1)

    def ts(self):
        return int((time.time() - self.t0) * 1000)

    def raw(self, oseq, typ, sub, body=b"", t=None, again=False):
        self.s.sendto(struct.pack(">HHIBBBB", 0x8000 | self.me, self.them | (0x8000 if again else 0),
                                  self.ts() if t is None else t, oseq, self.iseq, typ, sub) + body, self.hub)

    def send(self, typ, sub, body=b"", t=None):
        self.raw(self.oseq, typ, sub, body, t)
        self.oseq = (self.oseq + 1) & 0xff

    def run(self, seconds):
        end = time.time() + seconds
        while time.time() < end:
            self.s.settimeout(max(0.005, end - time.time()))
            try:
                b, _ = self.s.recvfrom(4096)
            except socket.timeout:
                return
            if len(b) < 12 or not b[0] & 0x80:
                continue
            scall, dcall, t, oseq, iseq, typ, sub = struct.unpack(">HHIBBBB", b[:12])
            if dcall & 0x7fff != self.me:
                continue  # for a call that was given up
            if typ == IAX and sub == CALLTOKEN:
                self.oseq = 0
                self.send(IAX, NEW, self.ies + ie(0x36, b[14:14 + b[13]]))
                continue
            self.them = scall & 0x7fff
            self.reached = iseq  # what the node says it has had so far
            if typ == IAX and sub == ACK:
                self.acks.append(t)
                continue
            if oseq == self.iseq:
                self.iseq = (self.iseq + 1) & 0xff
            if typ == IAX and sub == ACCEPT:
                self.up = True
            if typ == IAX and sub == HANGUP:
                self.ended = True
            if typ == IAX and sub in (PING, LAGRQ):
                self.send(IAX, PONG if sub == PING else LAGRP, t=t)
            else:
                self.raw(self.oseq, IAX, ACK, t=t)

    def send_list(self):
        """Returns (its sequence number, its time stamp)"""
        q, t = self.oseq, self.ts()
        self.send(TEXT, 0, b"L N0CALL\0", t)
        return q, t


def keep(port, node, seconds):
    c = Call(port, node)
    calls, resent, lists, acks = 1, 0, 0, 0
    end = time.time() + seconds
    while time.time() < end:
        c.run(1.2)
        q, t = c.send_list()
        lists += 1
        c.run(0.5)
        n = 0
        while ((c.reached - q - 1) & 0xff) >= 128 and n < 10:
            c.raw(q, TEXT, 0, b"L N0CALL\0", t, again=True)
            n += 1
            c.run(0.5)
        acks += t in c.acks
        resent += n
        if n == 10:
            c = Call(port, node, s=c.s)
            calls += 1
        else:
            c.run(max(0, min(8.3, end - time.time())))
    c.send(IAX, HANGUP)
    print("calls=%d resent=%d lists=%d acks=%d" % (calls, resent, lists, acks))


def again(port, node):
    a = Call(port, node)
    a.run(1)
    q, t = a.send_list()
    a.run(0.4)
    a.raw(q, TEXT, 0, b"L N0CALL\0", t, again=True)
    a.run(0.4)
    resend = "yes" if a.acks.count(t) == 2 else "no (%d)" % a.acks.count(t)
    b = Call(port, node, ip="127.0.0.2")
    a.run(1.5)
    other = "ended" if a.ended else "kept"
    c = Call(port, node)
    a.run(1.5)
    same = "ended" if a.ended else "kept"
    b.run(0.1)
    c.run(0.1)
    if b.ended or c.ended:
        same += " (and another call too)"
    b.send(IAX, HANGUP)
    c.send(IAX, HANGUP, ie(0x16, "Bye\nnow") + ie(0x2a, bytes([16])))
    c.run(0.5)
    print("resend=%s other=%s same=%s" % (resend, other, same))


port, node = int(sys.argv[1]), sys.argv[2]
keep(port, node, float(sys.argv[4])) if sys.argv[3] == "keep" else again(port, node)
