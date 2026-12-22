#!/usr/bin/env python3
"""Calls a node and leaves a gap in the sequence numbers, for the vnak suite.

  vnak-client.py PORT NODE

After the call is accepted, one numbered frame is skipped and 20 voice frames
that come after it are sent at once. The node should ask for the missing frame
with a single VNAK, not one for each frame (a peer resends everything after the
gap on each VNAK). 150 ms later one more frame past the gap is sent: the gap is
still there, so the node asks again. Then the missing frame is sent and the
call goes on in order: no more VNAKs, and a PING is answered (a node answers
only what comes in sequence).

Prints one line: burst=N repeat=N after=N pong=yes|no (or timeout).

  vnak-client.py PORT NODE storm

The other way round: the node's frames aren't acknowledged, so they wait to be
sent again, and 100 VNAKs that ask for the same frame come at once (app_rpt sends
one for every frame past a gap). The node should answer the first, not each one.
Prints: storm waiting=N resent=N (N frames resent within 80 ms of the VNAKs).
"""
import os, random, socket, struct, sys, time

IAX, VOICE = 6, 2
NEW, PING, PONG, ACK, HANGUP, ACCEPT, LAGRQ, LAGRP, VNAK, CALLTOKEN = 1, 2, 3, 4, 5, 7, 0x0b, 0x0c, 0x12, 40
IE_CALLED, IE_CALLING_NUM, IE_USER, IE_CAP, IE_FORMAT, IE_VERSION, IE_CAUSE, IE_TOKEN = 1, 2, 6, 8, 9, 0x0b, 0x16, 0x36
ULAW = 0x04


def ie(i, v):
    if isinstance(v, str):
        v = v.encode()
    return bytes([i, len(v)]) + v


def main():
    port, node = int(sys.argv[1]), sys.argv[2]
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))
    hub = ("127.0.0.1", port)
    me = random.randint(100, 30000)
    t0 = time.time()
    ts = lambda: int((time.time() - t0) * 1000)
    st = {"oseq": 0, "iseq": 0, "them": 0}

    def raw(oseq, typ, sub, body=b"", t=None):
        s.sendto(struct.pack(">HHIBBBB", 0x8000 | me, st["them"], ts() if t is None else t, oseq,
                             st["iseq"], typ, sub) + body, hub)

    def send(typ, sub, body=b""):
        raw(st["oseq"], typ, sub, body)
        st["oseq"] = (st["oseq"] + 1) & 0xff

    def ack(f):
        raw(st["oseq"], IAX, ACK, t=f["ts"])

    def frames(seconds, quiet=False):
        """Frames from the node for a while, answered as a client would (quiet: not
        answered at all)."""
        end = time.time() + seconds
        got = []
        while True:
            s.settimeout(max(0.01, end - time.time()))
            try:
                b, _ = s.recvfrom(4096)
            except socket.timeout:
                return got
            if len(b) < 12 or not (b[0] & 0x80):
                continue  # a mini frame (audio)
            scall, _, t, oseq, iseq, typ, sub = struct.unpack(">HHIBBBB", b[:12])
            f = dict(scall=scall & 0x7fff, ts=t, oseq=oseq, iseq=iseq, type=typ, sub=sub, body=b[12:])
            if os.environ.get("VNAK_DEBUG"):
                print("<", typ, sub, "o", oseq, "i", iseq, file=sys.stderr)
            got.append(f)
            if typ == IAX and sub == CALLTOKEN:
                continue
            st["them"] = f["scall"]
            if quiet:
                continue
            if typ == IAX and sub in (ACK, VNAK):
                continue
            if oseq == st["iseq"]:
                st["iseq"] = (st["iseq"] + 1) & 0xff
            if typ == IAX and sub == PING:
                send(IAX, PONG)
            elif typ == IAX and sub == LAGRQ:
                send(IAX, LAGRP)
            else:
                ack(f)
            if time.time() >= end:
                return got

    vnaks = lambda got: sum(1 for f in got if f["type"] == IAX and f["sub"] == VNAK)

    ies = ie(IE_VERSION, struct.pack(">H", 2)) + ie(IE_CALLED, node) + ie(IE_CALLING_NUM, "1999") + ie(IE_USER, "radio") + \
        ie(IE_CAP, struct.pack(">I", ULAW)) + ie(IE_FORMAT, struct.pack(">I", ULAW))
    send(IAX, NEW, ies + ie(IE_TOKEN, ""))
    accepted = False
    end = time.time() + 6
    while not accepted and time.time() < end:
        for f in frames(0.2):
            if f["type"] == IAX and f["sub"] == CALLTOKEN:
                st["oseq"] = 0
                send(IAX, NEW, ies + ie(IE_TOKEN, f["body"][2:2 + f["body"][1]]))
            elif f["type"] == IAX and f["sub"] == ACCEPT:
                accepted = True
    if not accepted:
        print("timeout")
        return
    if len(sys.argv) > 3 and sys.argv[3] == "storm":
        base = st["iseq"]
        # (until the node has sent something that waits for an ACK, up to 5 s: on
        # a busy machine its first frames after the answer can take a while)
        waiting = set()
        end = time.time() + 5
        while time.time() < end and (not waiting or time.time() < end - 3.5):
            waiting |= {f["oseq"] for f in frames(0.5, quiet=True)}
        for _ in range(100):
            raw(st["oseq"], IAX, VNAK)
        resent = len(frames(0.08, quiet=True))
        send(IAX, HANGUP, ie(IE_CAUSE, "done"))
        print("storm waiting=%d resent=%d" % (len(waiting), resent))
        return
    frames(1.5)  # let the call settle (answer, link list, greeting)

    audio = bytes([0xff]) * 160
    missing = st["oseq"]
    st["oseq"] = (missing + 22) & 0xff  # anything we answer meanwhile is past the gap too
    for k in range(1, 21):
        raw((missing + k) & 0xff, VOICE, ULAW, audio)
    burst = vnaks(frames(0.5))
    raw((missing + 21) & 0xff, VOICE, ULAW, audio)
    repeat = vnaks(frames(0.3))

    # The gap filled; the node threw away what came after it, so go on from there
    raw(missing, VOICE, ULAW, audio)
    raw((missing + 1) & 0xff, VOICE, ULAW, audio)
    st["oseq"] = (missing + 2) & 0xff
    send(IAX, PING)  # answered only if the node is back in sequence
    got = frames(0.5)
    after = vnaks(got)
    pong = any(f["type"] == IAX and f["sub"] == PONG for f in got)
    send(IAX, HANGUP, ie(IE_CAUSE, "done"))
    print("burst=%d repeat=%d after=%d pong=%s" % (burst, repeat, after, "yes" if pong else "no"))


main()
