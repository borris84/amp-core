#!/usr/bin/env python3
"""Drives amp-central the way its page does (suite-central.sh).

  central-check.py <base url> <ca file> <step>

Steps (each prints ok/FAIL lines and exits 1 on a failure):
  online      both hubs are connected, hub A has the callers, keyed shows up live
  actions     commands by role, channel moves, tags, bulk drop, the audit log
  offline     hub A is shown offline (argument: expected state)
  online-a    hub A is back
  readonly    hub B (AMP_CENTRAL_WRITE=OFF) refuses changes
"""
import asyncio
import json
import ssl
import sys
import time

import aiohttp

BASE, CA, STEP = sys.argv[1], sys.argv[2], sys.argv[3]
A, B = "999999", "999998"
failed = False
H = {"X-Requested-With": "amp-central"}


def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg)
    if not ok:
        failed = True


def ctx():
    return ssl.create_default_context(cafile=CA)


async def login(user, pw):
    s = aiohttp.ClientSession(cookie_jar=aiohttp.CookieJar(unsafe=True),
                              connector=aiohttp.TCPConnector(ssl=ctx()))
    r = await s.post(BASE + "/api/login", json={"user": user, "password": pw}, headers=H)
    if r.status != 200:
        raise Exception(f"login {user}: {r.status} {await r.text()}")
    return s


async def cmd(s, hub, line):
    r = await s.post(BASE + "/api/command", json={"hub": hub, "line": line}, headers=H)
    return r.status, (await r.json())["text"] if r.status == 200 else await r.text()


async def state(s):
    r = await s.get(BASE + "/api/state")
    return {h["node"]: h for h in (await r.json())["hubs"]}


async def wait_status(s, cond, secs=10):
    for _ in range(secs * 4):
        st = await state(s)
        if cond(st):
            return st
        await asyncio.sleep(0.25)
    return await state(s)


def calls(st, hub):
    return {c["node"]: c for c in st[hub].get("status", {}).get("calls", [])}


async def step_online():
    s = await login("admin", "admin-pass-1")
    st = await wait_status(s, lambda st: st[A]["online"] and st[B]["online"] and len(calls(st, A)) >= 2, 20)
    check(st[A]["online"] and st[B]["online"], "both hubs are online")
    check(st[A]["name"] == "Hub A" and "amp-hub" in (st[A]["version"] or ""), "name and version: %s, %s" % (st[A]["name"], st[A]["version"]))
    check({"1001", "1002"} <= set(calls(st, A)), "hub A's callers: %s" % sorted(calls(st, A)))
    c = calls(st, A).get("1001", {})
    check(c.get("ip") == "127.0.0.1" and c.get("channel") == 0 and not c.get("outbound"), "caller details")
    # Live: call 1 talks (the suite's script), seen over the browser WebSocket
    keyed = False
    async with s.ws_connect(BASE.replace("https", "wss") + "/ws", origin=BASE) as ws:
        first = json.loads((await ws.receive()).data)
        check(first["type"] == "state" and first["me"]["role"] == "admin", "the page's WebSocket starts with the state")
        t0 = time.time()
        while time.time() - t0 < 15 and not keyed:
            try:
                m = json.loads((await ws.receive(timeout=2)).data)
            except asyncio.TimeoutError:
                continue
            if m["type"] == "status" and m["node"] == A:
                keyed = any(x["node"] == "1001" and x["keyed"] for x in m["status"]["calls"])
    check(keyed, "1001 shows as talking, pushed live")
    # Another site can't open the WebSocket with the user's cookie
    try:
        async with s.ws_connect(BASE.replace("https", "wss") + "/ws", origin="https://evil.example.com"):
            check(False, "a foreign origin is refused")
    except aiohttp.WSServerHandshakeError as e:
        check(e.status == 403, "a foreign origin is refused")
    await s.close()


async def step_actions():
    admin = await login("admin", "admin-pass-1")
    op = await login("net", "net-pass-12")
    viewer = await login("look", "look-pass-1")

    st, text = await cmd(viewer, A, "calls")
    check(st == 200 and "1001" in text, "a viewer can read: calls")
    st, text = await cmd(viewer, A, "call drop 1002")
    check(st == 403, "a viewer can't drop")
    st, text = await cmd(op, A, "squelch trim 1001 300")
    check(st == 403, "an operator can't change trims (admin)")
    st, text = await cmd(admin, A, "squelch trim 1001 300")
    check(st == 200 and "300 ms" in text, "an admin can: " + text.strip())
    r = await op.post(BASE + "/api/command", json={"hub": A, "line": "calls"})
    check(r.status == 403, "a request without X-Requested-With is refused (CSRF)")

    # A channel move from the operator
    st, text = await cmd(op, A, "call channel 1001 2")
    check(st == 200 and "channel 2" in text, "operator: call channel 1001 2: " + text.strip())
    s = await wait_status(op, lambda st: calls(st, A).get("1001", {}).get("channel") == 2)
    check(calls(s, A)["1001"]["channel"] == 2, "the status shows it")

    # Tags: a group moved together, wherever its nodes are
    r = await op.post(BASE + "/api/tags", json={"name": "net", "nodes": ["1001", "1002", "4444"]}, headers=H)
    check(r.status == 200, "operator saves a tag")
    r = await viewer.post(BASE + "/api/tags", json={"name": "x", "nodes": ["1"]}, headers=H)
    check(r.status == 403, "a viewer can't")
    r = await op.post(BASE + "/api/bulk", json={"action": "channel", "channel": 3, "nodes": ["1001", "1002", "4444"]}, headers=H)
    res = await r.json()
    print("   ", [(x["node"], x["hub"], x["text"].strip()) for x in res])
    check(any(x["node"] == "4444" and x["hub"] is None for x in res), "a node that isn't connected is said so")
    s = await wait_status(op, lambda st: all(calls(st, A).get(n, {}).get("channel") == 3 for n in ("1001", "1002")))
    check(all(calls(s, A)[n]["channel"] == 3 for n in ("1001", "1002")), "both moved to channel 3")

    # Link the hubs from the page (operator), seen on B's card
    st, text = await cmd(op, A, f"rpt cmd {A} ilink 3 iax:radio@127.0.0.1:4571/{B},NONE")
    check(st == 200 and "Connecting" in text, "operator links A to B: " + text.strip())
    s = await wait_status(op, lambda st: A in calls(st, B) and calls(st, A).get(B, {}).get("mode") == "T")
    check(A in calls(s, B) and calls(s, A)[B]["outbound"], "B shows A, A shows B outbound")
    st, text = await cmd(op, A, f"rpt cmd {A} ilink 1 {B}")
    check(st == 200 and "Disconnecting" in text, "and unlinks")

    # Bulk drop
    r = await op.post(BASE + "/api/bulk", json={"action": "drop", "nodes": ["1002"]}, headers=H)
    s = await wait_status(op, lambda st: "1002" not in calls(st, A))
    check("1002" not in calls(s, A), "bulk drop 1002")

    # The audit log: who did what
    r = await viewer.get(BASE + "/api/audit")
    check(r.status == 403, "a viewer can't see the log")
    r = await op.get(BASE + "/api/audit")
    log = await r.json()
    actions = [(x["user"], x["action"]) for x in log]
    for want in [("net", "call channel 1001 2"), ("admin", "squelch trim 1001 300"), ("net", "call drop 1002"),
                 ("net", "call channel 1001 3")]:
        check(want in actions, "logged: %s %s" % want)
    check(not any(a == "calls" for _, a in actions), "reading isn't logged")
    for x in (admin, op, viewer):
        await x.close()


async def step_offline(want):
    s = await login("admin", "admin-pass-1")
    st = await wait_status(s, lambda st: st[A]["online"] == (want == "online"), 30)
    check(st[A]["online"] == (want == "online"), "hub A is %s" % want)
    if want == "offline":
        check(st[A]["lastSeen"] is not None, "with the time it was last seen")
        st2, text = await cmd(s, A, "calls")
        check(st2 == 409, "a command for it says it isn't connected")
    await s.close()


async def step_readonly():
    s = await login("admin", "admin-pass-1")
    st = await state(s)
    check(st[B]["allowChanges"] is False, "hub B says it is read only")
    code, text = await cmd(s, B, "call drop 1234")
    check(code == 200 and "may only look" in text, "and refuses a change: " + text.strip())
    code, text = await cmd(s, B, "calls")
    check(code == 200, "but answers reads")
    await s.close()


async def main():
    if STEP == "online":
        await step_online()
    elif STEP == "actions":
        await step_actions()
    elif STEP in ("offline", "online-a"):
        await step_offline("offline" if STEP == "offline" else "online")
    elif STEP == "readonly":
        await step_readonly()
    print("PASS" if not failed else "FAILED")
    sys.exit(1 if failed else 0)


asyncio.run(main())
