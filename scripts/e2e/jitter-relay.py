#!/usr/bin/env python3
"""A UDP relay that delays what goes to the node, each packet by a different time (in order,
as most networks do): jitter-relay.py <listen port> <node port> <most ms> [<stall ms>]
With a stall, every 3 s nothing gets through for that long, and then all of it at once."""
import heapq, random, select, socket, sys, time

listen, node, most = (int(a) for a in sys.argv[1:4])
stall = int(sys.argv[4]) if len(sys.argv) > 4 else 0
random.seed(1)
front = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
front.bind(("127.0.0.1", listen))
backs = {}      # caller's address: the socket that stands for it at the node
callers = {}    # that socket: the caller's address
last = {}
queue = []
n = 0
while True:
    now = time.monotonic()
    while queue and queue[0][0] <= now:
        _, _, sock, data = heapq.heappop(queue)
        sock.send(data)
    wait = max(0, queue[0][0] - now) if queue else 1
    for s in select.select([front] + list(callers), [], [], wait)[0]:
        data, addr = s.recvfrom(4096)
        if s is not front:
            front.sendto(data, callers[s])
            continue
        if addr not in backs:
            b = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            b.connect(("127.0.0.1", node))
            backs[addr] = b
            callers[b] = addr
        now = time.monotonic()
        due = now + random.uniform(0, most) / 1000
        if stall and now % 3 < stall / 1000:
            due = max(due, now - now % 3 + stall / 1000)
        due = max(due, last.get(addr, 0))
        last[addr] = due
        n += 1
        heapq.heappush(queue, (due, n, backs[addr], data))
