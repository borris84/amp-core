#!/usr/bin/env python3
"""A bare IAX2 client, as a phone app is, for the local IAX users tests.

  iax-user-client.py call PORT USER SECRET NODE [--name N] [--number X] [--no-token] [--hold S]
  iax-user-client.py register PORT USER SECRET [--refresh S] [--release]

Prints one line: accept / accept, hung up by the hub / reject <cause> / calltoken
asked / regack refresh=N / regrej <cause> / timeout.
"""
import argparse, hashlib, random, socket, struct, sys, time

IAX = 6
NEW, PING, PONG, ACK, HANGUP, REJECT, ACCEPT, AUTHREQ, AUTHREP = 1, 2, 3, 4, 5, 6, 7, 8, 9
LAGRQ, LAGRP, REGREQ, REGAUTH, REGACK, REGREJ, REGREL, CALLTOKEN = 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 40
IE_CALLED, IE_CALLING_NUM, IE_CALLING_NAME, IE_USER, IE_CAP, IE_FORMAT, IE_VERSION = 1, 2, 4, 6, 8, 9, 0x0b
IE_AUTHMETHODS, IE_CHALLENGE, IE_MD5, IE_REFRESH, IE_CAUSE, IE_TOKEN = 0x0e, 0x0f, 0x10, 0x13, 0x16, 0x36
ULAW = 0x04

def ie(i, v):
    if isinstance(v, str):
        v = v.encode()
    return bytes([i, len(v)]) + v

def frame(scall, dcall, ts, oseq, iseq, sub, ies=b""):
    return struct.pack(">HHIBBBB", 0x8000 | scall, dcall, ts, oseq, iseq, IAX, sub) + ies

def parse(b):
    scall, dcall, ts, oseq, iseq, typ, sub = struct.unpack(">HHIBBBB", b[:12])
    ies, p = {}, 12
    while p + 2 <= len(b):
        i, n = b[p], b[p + 1]
        ies[i] = b[p + 2:p + 2 + n]
        p += 2 + n
    return dict(full=bool(scall & 0x8000), scall=scall & 0x7fff, dcall=dcall & 0x7fff, ts=ts,
                oseq=oseq, iseq=iseq, type=typ, sub=sub, ies=ies)

def md5(s):
    return hashlib.md5(s.encode()).hexdigest()

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("what", choices=["call", "register"])
    ap.add_argument("port", type=int)
    ap.add_argument("user")
    ap.add_argument("secret")
    ap.add_argument("node", nargs="?")
    ap.add_argument("--name")
    ap.add_argument("--number")
    ap.add_argument("--no-token", action="store_true")
    ap.add_argument("--hold", type=float, default=0)
    ap.add_argument("--refresh", type=int, default=60)
    ap.add_argument("--release", action="store_true")
    a = ap.parse_args()

    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))
    hub = ("127.0.0.1", a.port)
    me = random.randint(100, 30000)
    t0 = time.time()
    ts = lambda: int((time.time() - t0) * 1000)
    oseq, iseq, them = 0, 0, 0

    def send(sub, ies=b""):
        nonlocal oseq
        s.sendto(frame(me, them, ts(), oseq, iseq, sub, ies), hub)
        if sub not in (ACK,):
            oseq = (oseq + 1) & 0xff

    def ack(f):
        s.sendto(frame(me, them, f["ts"], oseq, iseq, ACK), hub)

    def recv(until):
        s.settimeout(max(0.05, until - time.time()))
        try:
            b, _ = s.recvfrom(4096)
        except socket.timeout:
            return None
        if len(b) < 12 or not (b[0] & 0x80):
            return {}   # a mini frame (audio)
        return parse(b)

    if a.what == "register":
        sub = REGREL if a.release else REGREQ
        base = ie(IE_USER, a.user) + ie(IE_REFRESH, struct.pack(">H", a.refresh))
        send(sub, base)
        end = time.time() + 5
        while time.time() < end:
            f = recv(end)
            if not f or f.get("type") != IAX:
                continue
            them = f["scall"]
            iseq = (f["oseq"] + 1) & 0xff
            if f["sub"] == REGAUTH:
                ch = f["ies"].get(IE_CHALLENGE, b"").decode()
                send(sub, base + ie(IE_MD5, md5(ch + a.secret)))
            elif f["sub"] == REGACK:
                ack(f)
                r = struct.unpack(">H", f["ies"].get(IE_REFRESH, b"\0\0"))[0]
                print("regack refresh=%d" % r)
                return
            elif f["sub"] == REGREJ:
                ack(f)
                print("regrej " + f["ies"].get(IE_CAUSE, b"").decode())
                return
        print("timeout")
        return

    ies = ie(IE_VERSION, struct.pack(">H", 2)) + ie(IE_CALLED, a.node) + ie(IE_USER, a.user) + \
        ie(IE_CAP, struct.pack(">I", ULAW)) + ie(IE_FORMAT, struct.pack(">I", ULAW))
    if a.number:
        ies += ie(IE_CALLING_NUM, a.number)
    if a.name:
        ies += ie(IE_CALLING_NAME, a.name)
    send(NEW, ies + (b"" if a.no_token else ie(IE_TOKEN, "")))
    end = time.time() + 6
    accepted = False
    while time.time() < end:
        f = recv(end)
        if f is None:
            continue
        if not f or f["type"] != IAX:
            if f and f.get("full"):
                iseq = (f["oseq"] + 1) & 0xff
                ack(f)
            continue
        if f["sub"] == CALLTOKEN:
            if a.no_token:
                print("calltoken asked")
                return
            oseq = 0
            send(NEW, ies + ie(IE_TOKEN, f["ies"].get(IE_TOKEN, b"")))
            continue
        them = f["scall"]
        if f["sub"] != ACK:
            iseq = (f["oseq"] + 1) & 0xff
        if f["sub"] == AUTHREQ:
            ch = f["ies"].get(IE_CHALLENGE, b"").decode()
            send(AUTHREP, ie(IE_MD5, md5(ch + a.secret)))
        elif f["sub"] == ACCEPT:
            ack(f)
            accepted = True
            end = time.time() + a.hold
        elif f["sub"] == REJECT:
            ack(f)
            print("reject " + f["ies"].get(IE_CAUSE, b"").decode())
            return
        elif f["sub"] == HANGUP:
            ack(f)
            print("accept, hung up by the hub" if accepted else "hung up")
            return
        elif f["sub"] in (PING, LAGRQ):
            send(PONG if f["sub"] == PING else LAGRP)
        elif f["sub"] != ACK:
            ack(f)
    if accepted:
        send(HANGUP, ie(IE_CAUSE, "done"))
        print("accept")
    else:
        print("timeout")

main()
