#!/usr/bin/env python3
"""Drives amp-central the way its page does (suite-central.sh).

  central-check.py <base url> <ca file> <step>

Steps (each prints ok/FAIL lines and exits 1 on a failure):
  online      both hubs are connected, hub A has the callers, keyed shows up live
  actions     commands by role, channel moves, tags, bulk drop, the audit log
  offline     hub A is shown offline (argument: expected state)
  online-a    hub A is back
  readonly    hub B (AMP_CENTRAL_WRITE=OFF) refuses changes
  settings    hub A's noise reduction, trims, permanent links and switches in the status; by role
  archive     hub A's archive: the list, on/off, downloads (by role, a big file in
              parts, bad names), delete; hub B (read only) doesn't send files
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


async def step_settings():
    adm = await login("admin", "admin-pass-1")
    op = await login("net", "net-pass-12")
    st = await state(adm)
    on = {s["key"]: s for s in st[A]["settings"] or []}
    check(on.get("AMP_NOISE_CHECK", {}).get("on") is True and on.get("AMP_DTMF_MUTE", {}).get("on") is False,
          "what is turned on: " + "; ".join("%s: %s" % (s["name"], s["value"]) for s in on.values()))
    check("private" in (st[A]["features"] or []) and "echolink" not in st[A]["features"], "what the hub has")
    c = calls(st, A)["1001"]
    check(all(c.get(k) is False for k in ("dtmfMuted", "noiseMuted", "broadcastMuted")) and "behind" in c,
          "each call says whether it is muted, and what is behind it")

    def part(st, k):
        return st[A]["status"].get(k)
    code, text = await cmd(op, A, "denoise 1001 on")
    check(code == 403, "an operator can't change noise reduction")
    code, text = await cmd(adm, A, "denoise 1001 on")
    st = await wait_status(adm, lambda st: part(st, "denoise") == ["1001"])
    check(code == 200 and part(st, "denoise") == ["1001"], "an admin can, and the status shows it")
    code, text = await cmd(op, A, "emphasis 1001 deemph")
    check(code == 403, "an operator can't change the emphasis correction")
    code, text = await cmd(adm, A, "emphasis 1001 deemph")
    st = await wait_status(adm, lambda st: part(st, "emphasis") == {"1001": "deemph"})
    check(code == 200 and part(st, "emphasis") == {"1001": "deemph"}, "an admin can, and the status shows it")
    check(part(st, "trims") == {"1001": 300}, "the squelch trims: %s" % part(st, "trims"))
    code, text = await cmd(op, A, f"rpt cmd {A} ilink 13 iax:radio@127.0.0.1:4599/1888,s3cret")
    st = await wait_status(adm, lambda st: part(st, "links"))
    check(part(st, "links") == [{"mode": "T", "node": "1888", "trunk": False}], "permanent links, without the address: %s" % part(st, "links"))
    code, text = await cmd(op, A, "private")
    check(code == 403, "an operator can't see the private nodes")
    code, text = await cmd(adm, A, "private put 1777 radio@192.0.2.5:4569/1777,s3cret")
    check(code == 200, "an admin adds one: " + text.strip())
    code, text = await cmd(adm, A, "private")
    check("1777" in text, "and sees it")
    r = await op.get(BASE + "/api/audit")
    log = await r.text()
    check("1888,***" in log and "1777,***" in log and "s3cret" not in log, "the secrets aren't in the log")
    for s in (adm, op):
        await s.close()


ARCH = "/tmp/e2e/central-arch"


async def step_archive():
    import os
    adm = await login("admin", "admin-pass-1")
    op = await login("net", "net-pass-12")
    look = await login("look", "look-pass-1")
    # Recordings are made as hub A's caller talks
    files = []
    for _ in range(40):
        code, text = await cmd(look, A, "archive json 50")
        j = json.loads(text) if code == 200 and text.strip().startswith("{") else {}
        files = [f for f in j.get("list", []) if not f["name"].endswith("-big.wav")]
        if files:
            break
        await asyncio.sleep(0.5)
    check(code == 200 and j.get("state") == "on" and files, "a viewer sees the list: %d recording(s)" % len(files))
    st = await wait_status(adm, lambda st: (st[A].get("status", {}).get("archive") or {}).get("files", 0) > 0)
    check((st[A].get("status", {}).get("archive") or {}).get("state") == "on", "the hub's status has the archive")
    name = files[0]["name"] if files else "none.wav"

    async def get(s, hub, file):
        r = await s.get(BASE + f"/api/archive/{hub}/{file}")
        return r.status, await r.read(), r.headers

    code, body, _ = await get(look, A, name)
    check(code == 403, "a viewer can't download (%d)" % code)
    code, body, hdr = await get(op, A, name)
    want = open(os.path.join(ARCH, name), "rb").read()
    check(code == 200 and body == want, "an operator downloads %s: %d bytes, the same as on the hub" % (name, len(body)))
    check(f'filename="{A}-{name}"' in hdr.get("Content-Disposition", ""), "as an attachment")
    code, body, _ = await get(op, A, "2020-01-01-00-00-00-big.wav")
    want = open(os.path.join(ARCH, "2020-01-01-00-00-00-big.wav"), "rb").read()
    check(code == 200 and body == want, "a big file (%d bytes) comes in parts, whole" % len(body))
    for bad in ("..%2Fetc%2Fpasswd", ".hidden.wav", "nothere.wav", "x.txt"):
        code, _, _ = await get(op, A, bad)
        check(code == 404, f"{bad}: not found ({code})")
    code, _, _ = await get(op, B, "x.wav")
    check(code == 404, "hub B (read only) doesn't send files (%d)" % code)
    # On and off
    code, text = await cmd(look, A, "archive off")
    check(code == 403, "a viewer can't turn it off")
    code, text = await cmd(op, A, "archive off")
    check(code == 200 and "Archive off" in text, "an operator turns it off")
    st = await wait_status(op, lambda st: (st[A]["status"].get("archive") or {}).get("state") == "off")
    check(st[A]["status"]["archive"]["state"] == "off", "the status says off")
    code, text = await cmd(op, A, "archive on")
    check(code == 200 and "Archive on" in text, "and on again")
    # Delete: admins only
    code, text = await cmd(op, A, f"archive delete {name}")
    check(code == 403, "an operator can't delete")
    code, text = await cmd(adm, A, f"archive delete {name}")
    check(code == 200 and "deleted" in text and not os.path.exists(os.path.join(ARCH, name)), "an admin deletes it")
    r = await adm.get(BASE + "/api/audit")
    actions = [x["action"] for x in await r.json()]
    check(any(a.startswith("archive download") for a in actions), "downloads are in the audit log")
    for s in (adm, op, look):
        await s.close()


async def lists_view(s):
    r = await s.get(BASE + "/api/lists")
    return await r.json()


async def wait_lists(s, cond, secs=10):
    for _ in range(secs * 4):
        v = await lists_view(s)
        if cond(v):
            return v
        await asyncio.sleep(0.25)
    return await lists_view(s)


async def step_lists():
    admin = await login("admin", "admin-pass-1")
    op = await login("net", "net-pass-12")
    viewer = await login("look", "look-pass-1")
    v = await lists_view(admin)
    check(v["managed"] is False, "the lists aren't kept here yet: nothing is sent to the hubs")
    code, text = await cmd(admin, A, "database show allowlist/" + A)
    check("1001" in text, "hub A has its own list: " + text.strip().replace("\n", " | "))
    # Import hub A's lists
    r = await admin.post(BASE + "/api/lists/import", json={"hub": A}, headers=H)
    res = await r.json()
    check(r.status == 200 and res["added"] == 2 and res["managed"], "imported from hub A (2 new entries)")
    v = await wait_lists(admin, lambda v: v["hubs"][A]["inSync"])
    check(v["hubs"][A]["inSync"], "hub A is in sync")
    check(v["hubs"][A]["nodePolicy"] == "allowlist" and v["hubs"][A]["appPolicy"] == "open",
          "hub A's policies are shown: nodes %s, apps %s" % (v["hubs"][A]["nodePolicy"], v["hubs"][A]["appPolicy"]))
    check(not v["hubs"][B]["inSync"], "hub B (read only) isn't, and is shown so")
    # An operator adds an entry: every hub that can take it gets it
    r = await op.post(BASE + "/api/lists", json={"family": "denylist", "entry": "1999", "reason": "e2e"}, headers=H)
    check(r.status == 200, "operator adds 1999 to the denylist")
    v = await wait_lists(admin, lambda v: v["hubs"][A]["inSync"])
    code, text = await cmd(admin, A, "database show denylist/" + A)
    check("1999" in text and ": e2e" in text, "hub A has it: " + text.strip().replace("\n", " | "))
    r = await viewer.post(BASE + "/api/lists", json={"family": "denylist", "entry": "1", "reason": ""}, headers=H)
    check(r.status == 403, "a viewer can't")
    r = await op.post(BASE + "/api/lists", json={"family": "nolist", "entry": "1"}, headers=H)
    check(r.status == 400, "a list that doesn't exist is refused")
    r = await admin.get(BASE + "/api/audit")
    check(any(x["action"].startswith("add 1999 to the denylist") for x in await r.json()), "logged")
    for x in (admin, op, viewer):
        await x.close()


async def step_lists_offline():
    s = await login("net", "net-pass-12")
    r = await s.post(BASE + "/api/lists", json={"family": "allowlist", "entry": "W2XYZ", "reason": "while away"}, headers=H)
    check(r.status == 200, "an entry is added while hub A is offline")
    await s.close()


async def step_lists_back():
    s = await login("admin", "admin-pass-1")
    v = await wait_lists(s, lambda v: v["hubs"][A]["online"] and v["hubs"][A]["inSync"], 20)
    check(v["hubs"][A]["inSync"], "hub A is brought up to date when it comes back")
    code, text = await cmd(s, A, "database show allowlist/" + A)
    check("W2XYZ" in text, "it has the entry: " + text.strip().replace("\n", " | "))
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
    elif STEP == "settings":
        await step_settings()
    elif STEP == "archive":
        await step_archive()
    elif STEP == "lists":
        await step_lists()
    elif STEP == "lists-offline":
        await step_lists_offline()
    elif STEP == "lists-back":
        await step_lists_back()
    print("PASS" if not failed else "FAILED")
    sys.exit(1 if failed else 0)


asyncio.run(main())
