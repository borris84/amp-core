#!/usr/bin/env python3
"""Opens amp-central's page in headless Chromium (over the DevTools protocol) and
checks it: logging in, the hub cards, calls, a talking call, selecting nodes, the
tags and log views. Any JavaScript error fails it. Screenshots go to <dir>.

  ui-check.py <base url> <user> <password> <screenshot dir>
"""
import asyncio
import base64
import json
import os
import subprocess
import sys
import time
import urllib.request

import aiohttp

BASE, USER, PW, SHOTS = sys.argv[1:5]
failed = False


def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg)
    if not ok:
        failed = True


AUDIT = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "a11y-audit.js")).read()


async def audit(p, where):
    """The accessibility checks (a11y-audit.js) on the page as it is now."""
    r = await p.js(AUDIT)
    check(not r, f"accessibility ({where}): " + ("no problems" if not r else "; ".join(r[:8]) +
                                                 (f" ... and {len(r) - 8} more" if len(r) > 8 else "")))


class Page:
    def __init__(self, ws):
        self.ws = ws
        self.id = 0
        self.pending = {}
        self.errors = []

    async def reader(self):
        async for msg in self.ws:
            m = json.loads(msg.data)
            if "id" in m and m["id"] in self.pending:
                self.pending.pop(m["id"]).set_result(m)
            elif m.get("method") == "Runtime.exceptionThrown":
                d = m["params"]["exceptionDetails"]
                self.errors.append(d.get("exception", {}).get("description") or d.get("text"))
            elif m.get("method") == "Runtime.consoleAPICalled" and m["params"]["type"] == "error":
                self.errors.append(" ".join(str(a.get("value", a.get("description"))) for a in m["params"]["args"]))
            elif m.get("method") == "Log.entryAdded" and m["params"]["entry"]["level"] == "error":
                self.errors.append(m["params"]["entry"]["text"])

    async def call(self, method, **params):
        self.id += 1
        fut = asyncio.get_running_loop().create_future()
        self.pending[self.id] = fut
        await self.ws.send_str(json.dumps({"id": self.id, "method": method, "params": params}))
        r = await asyncio.wait_for(fut, 15)
        if "error" in r:
            raise Exception(f"{method}: {r['error']}")
        return r.get("result", {})

    async def js(self, expr):
        r = await self.call("Runtime.evaluate", expression=expr, awaitPromise=True, returnByValue=True)
        if "exceptionDetails" in r:
            raise Exception(f"{expr}: {r['exceptionDetails']}")
        return r["result"].get("value")

    async def wait_js(self, expr, secs=10):
        for _ in range(secs * 5):
            try:
                if await self.js(expr):
                    return True
            except Exception:
                pass
            await asyncio.sleep(0.2)
        return False

    async def shot(self, name):
        r = await self.call("Page.captureScreenshot", format="png")
        os.makedirs(SHOTS, exist_ok=True)
        with open(os.path.join(SHOTS, name + ".png"), "wb") as f:
            f.write(base64.b64decode(r["data"]))


async def main():
    chrome = subprocess.Popen(["chromium", "--headless=new", "--no-sandbox", "--disable-gpu",
                               "--ignore-certificate-errors", "--remote-debugging-port=9222",
                               "--window-size=1400,1000", "about:blank"],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        for _ in range(50):
            try:
                targets = json.load(urllib.request.urlopen("http://127.0.0.1:9222/json"))
                page_t = [t for t in targets if t["type"] == "page"][0]
                break
            except Exception:
                time.sleep(0.2)
        async with aiohttp.ClientSession() as s:
            async with s.ws_connect(page_t["webSocketDebuggerUrl"], max_msg_size=0) as ws:
                p = Page(ws)
                rd = asyncio.create_task(p.reader())
                for d in ("Page", "Runtime", "Log"):
                    await p.call(d + ".enable")
                await p.call("Emulation.setDeviceMetricsOverride", width=1400, height=1000,
                             deviceScaleFactor=1, mobile=False)

                await p.call("Page.navigate", url=BASE + "/")
                check(await p.wait_js("location.pathname === '/login' && !!document.querySelector('#login')"),
                      "not logged in: sent to the login page")
                await p.shot("1-login")
                await audit(p, "login page")
                await p.js(f"""(() => {{ const f = document.querySelector('#login');
                    f.user.value = {json.dumps(USER)}; f.password.value = 'wrong';
                    f.requestSubmit(); }})()""")
                check(await p.wait_js("document.querySelector('#err').textContent.includes('Wrong')"),
                      "a wrong password says so")
                check(await p.js("document.querySelector('#err').getAttribute('role') === 'alert'"),
                      "and it is announced (role=alert)")
                # (the browser reports the 401 of that try; it's expected)
                p.errors.clear()
                await p.js(f"""(() => {{ const f = document.querySelector('#login');
                    f.password.value = {json.dumps(PW)}; f.requestSubmit(); }})()""")
                check(await p.wait_js("location.pathname === '/' && document.querySelectorAll('.card.hub').length >= 2"),
                      "logged in: the hub cards")
                check(await p.wait_js("document.querySelector('#conn').classList.contains('up')"),
                      "the live connection is up")
                n = await p.js("document.querySelectorAll('table.calls tr th.node').length")
                check(n >= 1, f"calls are listed ({n})")
                check(await p.wait_js("!!document.querySelector('tr.keyed')", 20),
                      "a call lights up while it talks")
                await p.shot("2-hubs-talking")
                await audit(p, "hubs")
                check(await p.js("!!document.querySelector('.talking-badge') && [...document.querySelectorAll('caption')].some(c => c.textContent.includes('talking'))"),
                      "who is talking is said in words too (not only a color)")
                me = await p.js("document.querySelector('#me').textContent")
                check(USER in me and "admin" in me, "who is logged in: " + me)

                # Select two nodes: the selection bar appears
                await p.js("""document.querySelectorAll('table.calls input[type=checkbox]').forEach((c, i) => {
                    if (i < 2) c.click(); })""")
                check(await p.wait_js("!document.querySelector('#selbar').classList.contains('hidden')"),
                      "selecting nodes shows the selection bar")
                await p.shot("3-selected")
                await audit(p, "hubs with a selection")

                # Keyboard: the focus stays on a control while live updates come in
                await p.js("document.querySelector('button[aria-label^=\"Drop 1001\"]').focus()")
                label0 = await p.js("document.activeElement.getAttribute('aria-label')")
                await p.js("window.__keyed0 = document.querySelector('tr.keyed') !== null")
                changed = await p.wait_js("(document.querySelector('tr.keyed') !== null) !== window.__keyed0", 15)
                label1 = await p.js("document.activeElement.getAttribute('aria-label')")
                check(changed and label1 == label0, f"the focus stays on '{label0}' through a live update (now '{label1}')")
                # Announcing talkers (a screen reader can't see the highlight)
                await p.js("document.querySelector('#announce-talkers').click()")
                check(await p.wait_js("document.querySelector('#events-live').textContent.includes('talking on')", 20),
                      "with announcements on, a talker is announced: " +
                      str(await p.js("document.querySelector('#events-live').textContent")))
                # Typing in a hub's form survives live updates
                await p.js("document.querySelector('.card.hub input[name=node]').value = '2000'")
                await asyncio.sleep(3)
                kept = await p.js("document.querySelector('.card.hub input[name=node]').value")
                check(kept == "2000", "what is typed in a hub's form isn't wiped by updates")

                await p.js("document.querySelector('nav button[data-view=channels]').click()")
                check(await p.wait_js("[...document.querySelectorAll('#channels caption')].some(c => c.textContent.startsWith('Channel 3: 1 node'))"),
                      "the channels view lists 1001 in channel 3: " +
                      str(await p.js("[...document.querySelectorAll('#channels caption')].map(c => c.textContent).join(' | ')")))
                await p.shot("4-channels")
                await audit(p, "channels")
                await p.js("document.querySelector('nav button[data-view=tags]').click()")
                check(await p.wait_js("!document.querySelector('#view-tags').classList.contains('hidden')"), "the tags view")
                check(await p.js("document.activeElement.id === 'tags-title'"), "switching views moves the focus to the view's heading")
                await p.shot("5-tags")
                await audit(p, "tags")
                await p.js("document.querySelector('nav button[data-view=lists]').click()")
                check(await p.wait_js("[...document.querySelectorAll('#lists caption')].some(c => c.textContent.startsWith('denylist: 1 entry'))"),
                      "the lists view shows the denylist")
                await p.shot("6-lists")
                await audit(p, "lists")
                await p.js("document.querySelector('nav button[data-view=archive]').click()")
                await p.js("const s = document.querySelector('#archive-hub'); s.value = '999999'; s.dispatchEvent(new Event('change'))")
                check(await p.wait_js("[...document.querySelectorAll('#archive caption')].some(c => c.textContent.startsWith('Recordings on Hub A'))"
                                      " && !!document.querySelector('#archive a[download]')"),
                      "the archive view lists hub A's recordings with download links")
                check(await p.js("document.querySelector('#archive-state').textContent.includes('Hub A: archive on')"),
                      "and says it is on")
                await p.shot("7-archive")
                await audit(p, "archive")
                # Settings: what is there, and turning noise reduction on and off
                await p.js("document.querySelector('nav button[data-view=settings]').click()")
                await p.js("{ const s = document.querySelector('#settings-hub'); s.value = '999999'; s.dispatchEvent(new Event('change')); }")
                check(await p.wait_js("document.querySelector('#settings').textContent.includes('Noise check')"
                                      " && !!document.querySelector('[data-key=\"denoise-1001\"]')"
                                      " && !!document.querySelector('[data-key=\"trim-1001\"]')"
                                      " && !!document.querySelector('[data-key=\"link-1888\"]')"),
                      "the settings view: switches, noise reduction, trims and permanent links")
                await p.js("""(() => { document.querySelector('[data-key="trim-node"]').value = '55';
                    const i = document.querySelector('[data-key="denoise-node"]'); i.value = '1002'; i.focus(); i.form.requestSubmit(); })()""")
                check(await p.wait_js("!!document.querySelector('[data-key=\"denoise-1002\"]')"), "a node is added to noise reduction")
                check(await p.js("document.activeElement.dataset.key === 'denoise-node'"
                                 " && document.activeElement.value === ''"
                                 " && document.querySelector('[data-key=\"trim-node\"]').value === '55'"),
                      "the focus and what was typed in the other form stay")
                await p.js("""(() => { document.querySelector('[data-key="emphasis-kind"]').value = 'preemph';
                    const i = document.querySelector('[data-key="emphasis-node"]'); i.value = '1002'; i.focus(); i.form.requestSubmit(); })()""")
                check(await p.wait_js("(document.querySelector('[data-key=\"emphasis-1002\"]')?.closest('tr').textContent || '').includes('pre-emphasis')"),
                      "a node gets pre-emphasis")
                await p.js("document.querySelector('[data-key=\"private-show\"]').click()")
                check(await p.wait_js("(document.querySelector('[data-key=\"private-out\"]') || {}).textContent?.includes('1777')"),
                      "the private nodes are shown to an admin")
                await p.shot("8-settings")
                await audit(p, "settings")
                await p.js("document.querySelector('[data-key=\"emphasis-1002\"]').click()")
                check(await p.wait_js("!document.querySelector('[data-key=\"emphasis-1002\"]')"), "and it is turned off again")
                await p.js("document.querySelector('[data-key=\"denoise-1002\"]').click()")
                check(await p.wait_js("!document.querySelector('[data-key=\"denoise-1002\"]')"), "and taken off again")
                # A hub that is read only, and one that is older than this page
                pick = "{ const s = document.querySelector('#settings-hub'); s.value = '%s'; s.dispatchEvent(new Event('change')); }"
                await p.js(pick % "999998")
                check(await p.wait_js("document.querySelector('#settings-note').textContent.includes('read only')"
                                      " && !document.querySelector('#settings form')"), "a read-only hub says so, with nothing to change")
                await p.js("{ const h = state.hubs.find(h => h.node === '999998'); h.settings = null; h.features = null; h.allowChanges = true;"
                           " for (const k of ['emphasis', 'denoise', 'trims', 'links', 'positions']) delete h.status[k]; drawHubs(); drawSettings(); }")
                check(await p.js("document.querySelector('#settings-note').textContent.includes('older amp-hub')"
                                 " && document.querySelector('#settings').children.length === 0"), "an older hub says so")
                await audit(p, "settings of an older hub")
                await p.js("document.querySelector('nav button[data-view=hubs]').click()")
                check(await p.wait_js("[...document.querySelectorAll('.tag.plain')].some(t => t.textContent === 'noise reduction')"
                                      " && !!document.querySelector('button[aria-label^=\"Denoise off for 1001\"]')"),
                      "a call with noise reduction says so, with a button")
                EMPH = "document.querySelector('select[aria-label^=\"Emphasis correction for 1001\"]')"
                check(await p.wait_js(EMPH + "?.value === 'deemph' && [...document.querySelectorAll('.tag.plain')].some(t => t.textContent === 'de-emphasis')"),
                      "a call with de-emphasis says so, with a menu")
                await p.js("{ const s = " + EMPH + "; s.focus(); s.value = 'off'; s.dispatchEvent(new Event('change')); }")
                check(await p.wait_js("![...document.querySelectorAll('.tag.plain')].some(t => t.textContent === 'de-emphasis')"
                                      " && " + EMPH + ".value === 'off' && document.activeElement.dataset.key === 'emphasis'"),
                      "the menu turns it off, and keeps the focus")
                await audit(p, "hubs with noise reduction")
                await p.js("document.querySelector('nav button[data-view=log]').click()")
                check(await p.wait_js("document.querySelectorAll('#log tr').length > 1"), "the log view lists changes")
                await p.shot("7-log")
                await audit(p, "log")

                check(not p.errors, "no JavaScript errors" + ("" if not p.errors else ": " + "; ".join(p.errors[:5])))
                rd.cancel()
    finally:
        chrome.terminate()
    print("PASS" if not failed else "FAILED")
    sys.exit(1 if failed else 0)


asyncio.run(main())
