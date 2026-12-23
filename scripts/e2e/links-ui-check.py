#!/usr/bin/env python3
"""Opens amp-server's pages in headless Chromium (over the DevTools protocol) and
checks the permanent links on the main page (the list, adding one with the
keyboard, what is announced, removing one) and the login settings on the
configuration page (node or app: only the fields that go with it are shown, the
password isn't given to the page), with the accessibility checks (a11y-audit.js).
Any JavaScript error fails it. The server is in app login mode with a permanent
link to 999998. Screenshots go to <dir>.

  links-ui-check.py <base url> <screenshot dir>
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

BASE, SHOTS = sys.argv[1:3]
failed = False


def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg)
    if not ok:
        failed = True


AUDIT = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "a11y-audit.js")).read()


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
        r = await self.call("Page.captureScreenshot", format="png", captureBeyondViewport=True)
        os.makedirs(SHOTS, exist_ok=True)
        with open(os.path.join(SHOTS, name + ".png"), "wb") as f:
            f.write(base64.b64decode(r["data"]))

    async def key(self, key, code, vk, text=None):
        for t in ("keyDown", "keyUp"):
            await self.call("Input.dispatchKeyEvent", type=t, key=key, code=code,
                            windowsVirtualKeyCode=vk, nativeVirtualKeyCode=vk,
                            **({"text": text} if text and t == "keyDown" else {}))

    async def type(self, selector, text):
        """Focuses a field and types into it, as a keyboard user would."""
        await self.js(f"document.querySelector({json.dumps(selector)}).focus()")
        await self.call("Input.insertText", text=text)

    async def enter(self):
        await self.key("Enter", "Enter", 13, "\r")
        await asyncio.sleep(0.3)

    async def status(self):
        await asyncio.sleep(0.4)
        return (await self.js("document.getElementById('links-status').textContent")).strip()

    async def audit(self, words):
        problems = await self.js(AUDIT)
        mine = [x for x in problems if any(w in x.lower() for w in words)]
        return problems, mine


async def main():
    chrome = subprocess.Popen(["chromium", "--headless=new", "--no-sandbox", "--disable-gpu",
                               "--remote-debugging-port=9224", "--window-size=1200,1200", "about:blank"],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        for _ in range(50):
            try:
                targets = json.load(urllib.request.urlopen("http://127.0.0.1:9224/json"))
                page_t = [t for t in targets if t["type"] == "page"][0]
                break
            except Exception:
                time.sleep(0.2)
        async with aiohttp.ClientSession() as s:
            async with s.ws_connect(page_t["webSocketDebuggerUrl"], max_msg_size=0) as ws:
                p = Page(ws)
                rd = asyncio.create_task(p.reader())
                for d in ("Page", "Runtime"):
                    await p.call(d + ".enable")

                # ----- The main page: permanent links
                await p.call("Page.navigate", url=BASE + "/")
                check(await p.wait_js("!document.getElementById('links-section').hidden"),
                      "the Permanent Links section is shown")
                check(await p.wait_js("document.querySelectorAll('#links-table-body tr').length === 1"),
                      "it lists the link")
                row = await p.js("[...document.querySelectorAll('#links-table-body tr td')].slice(0, 3).map(td => td.textContent)")
                check(row and row[0] == "999998" and row[1] == "Transceive", "999998, Transceive: %s" % row)
                check(await p.wait_js("document.querySelector('#links-table-body tr td:nth-child(3)').textContent === 'connected'"),
                      "connected")
                await p.shot("links-1-listed")

                # ----- DTMF: typed, Enter, and what is announced
                dt = "document.getElementById('dtmf-status').textContent"
                check(await p.wait_js("[...document.getElementById('dtmf-node').options].map(o => o.text).join() === 'Connected node,This node,999998'"),
                      "DTMF: sent to the connected node, this node or 999998")
                check(await p.js("['dtmf-digits', 'dtmf-node'].every(i => document.getElementById(i).labels.length === 1)"),
                      "its fields have labels")
                await p.type("#dtmf-digits", "0")
                await p.enter()
                check(await p.wait_js(dt + " === 'Sent 0 to 999998.'"), "Enter sends it, and it is announced")
                check(await p.wait_js("document.getElementById('dtmf-digits').value === ''"), "the field is empty again")
                await p.js("document.getElementById('dtmf6-button').click()")
                check(await p.wait_js(dt + " === 'Sent 6 to 999998.'"), "a DTMF button sends to the same node")
                await p.type("#dtmf-digits", "12z")
                await p.enter()
                check(await p.wait_js(dt + ".startsWith('Nothing was sent: only')") and
                      await p.js("document.getElementById('dtmf-digits').value === '12z'"),
                      "a wrong one: said why, and it stays in the field")
                await p.js("document.getElementById('dtmf-node').value = '999998'")
                await p.js("dtmfNodesRender([])")
                check(await p.js("(s => s.value + '/' + s.selectedOptions[0].text)(document.getElementById('dtmf-node'))")
                      == "999998/999998 (not connected)", "the node that is chosen stays chosen when it leaves")
                _, mine = await p.audit(["dtmf-digits", "dtmf-node", "dtmf-send"])
                check(not mine, "accessibility: nothing wrong with them %s" % mine)
                await p.shot("links-1b-dtmf")

                # What a screen reader gets
                check(await p.js("document.getElementById('links-heading').tagName === 'H2' && "
                                 "document.getElementById('links-section').getAttribute('aria-labelledby') === 'links-heading'"),
                      "a section named by its heading, Permanent Links")
                check(await p.js("document.querySelector('#links-table caption').textContent.trim() === 'Permanent links'"),
                      "the table has a caption")
                check(await p.js("[...document.querySelectorAll('#links-table th')].every(th => th.getAttribute('scope') === 'col')"),
                      "its header cells are column headers")
                check(await p.js("document.querySelector('#links-table-body button').getAttribute('aria-label') === 'Remove permanent link 999998'"),
                      "the remove button says which link it removes")
                check(await p.js("document.getElementById('link-node').labels[0].textContent.trim() === 'Node:' && "
                                 "document.getElementById('link-mode').labels[0].textContent.trim() === 'Mode:'"),
                      "the node field and the mode menu have labels")
                check(await p.js("document.getElementById('links-status').getAttribute('role') === 'status'"),
                      "what happens is announced (role=status)")
                problems, mine = await p.audit(["link"])
                check(not mine, "accessibility of the permanent links: " + ("no problems" if not mine else "; ".join(mine)))
                if len(problems) > len(mine):
                    print(f"  (elsewhere on the page, not part of this: {len(problems) - len(mine)} problems, ex: {problems[0]})")

                # Enter with no node: said so, and the field gets the focus
                await p.js("document.getElementById('link-add-button').focus()")
                await p.enter()
                st = await p.status()
                check(st == "Give a node number.", "no node: " + st)
                check(await p.js("document.activeElement.id === 'link-node'"), "the focus goes to the node field")

                # Add 2001 as monitor, with the keyboard
                await p.type("#link-node", "2001")
                await p.js("document.getElementById('link-mode').value = 'R'")
                await p.js("document.getElementById('link-node').focus()")
                await p.enter()
                st = await p.status()
                check(st.startswith("Node 2001 is a permanent monitor link."), "added: " + st)
                check(await p.js("document.getElementById('link-node').value === ''"), "the field is cleared")
                check(await p.wait_js("[...document.querySelectorAll('#links-table-body tr td:first-child')].some(td => td.textContent === '2001')"),
                      "2001 is listed")
                check(await p.js("[...document.querySelectorAll('#links-table-body tr')].find(tr => tr.cells[0].textContent === '2001').cells[1].textContent === 'Monitor'"),
                      "as Monitor")
                await p.shot("links-2-added")

                # Remove it
                await p.js("document.querySelector('button[aria-label=\"Remove permanent link 2001\"]').focus()")
                await p.enter()
                st = await p.status()
                check("2001 isn't a permanent link any more" in st, "removed: " + st)
                check(await p.wait_js("![...document.querySelectorAll('#links-table-body tr td:first-child')].some(td => td.textContent === '2001')"),
                      "2001 is gone from the list")

                # ----- The configuration page: login settings
                await p.call("Page.navigate", url=BASE + "/config")
                check(await p.wait_js("document.getElementById('config_loginMode').value === 'app'"),
                      "the login is app")
                check(await p.js("!document.getElementById('login-app').hidden && document.getElementById('login-node').hidden"),
                      "only the AllStarLink account's fields are shown")
                check(await p.js("document.getElementById('config_appCallsign').value.trim().toUpperCase() === 'N0CALL'"),
                      "the call sign")
                check(await p.js("document.getElementById('config_appPassword').type === 'password' && "
                                 "document.getElementById('config_appPassword').value === ''"),
                      "a password field, empty (the password isn't given to the page)")
                check(await p.js("document.getElementById('app-password-help').textContent.startsWith('Saved.')"),
                      "it says one is saved")
                check(await p.js("document.getElementById('config_appPassword').getAttribute('aria-describedby') === 'app-password-help'"),
                      "the field is described by that")
                check(await p.js("document.getElementById('config_loginMode').getAttribute('aria-describedby') === 'login-mode-help'"),
                      "the menu is described by what the two mean")
                problems, mine = await p.audit(["login", "app", "loginmode"])
                check(not mine, "accessibility of the login settings: " + ("no problems" if not mine else "; ".join(mine)))
                await p.shot("login-1-app")

                await p.js("const m = document.getElementById('config_loginMode'); m.value = 'node'; "
                           "m.dispatchEvent(new Event('change', { bubbles: true }))")
                check(await p.js("document.getElementById('login-app').hidden && !document.getElementById('login-node').hidden"),
                      "node: the node number and password are shown instead")
                check(await p.js("getComputedStyle(document.getElementById('config_appPassword')).display === 'none' || "
                                 "document.getElementById('config_appPassword').offsetParent === null"),
                      "and the account's fields aren't")
                await p.shot("login-2-node")

                check(not p.errors, "no JavaScript errors" + ("" if not p.errors else ": " + "; ".join(p.errors[:5])))
                rd.cancel()
    finally:
        chrome.terminate()
    print("PASS" if not failed else "FAILED")
    sys.exit(1 if failed else 0)


asyncio.run(main())
