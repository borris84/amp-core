#!/usr/bin/env python3
"""Opens amp-server's configuration page in headless Chromium (over the DevTools
protocol) and checks the CODEC priority list: what it shows, turning a CODEC on,
moving it with the buttons (focus stays on the button pressed, each change is
announced), the accessibility checks (a11y-audit.js), and that Save sends the
list to the server. Any JavaScript error fails it. Screenshots go to <dir>.

  codec-ui-check.py <base url> <screenshot dir>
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

    async def press(self, aria_label):
        """Focuses the button with this name and presses Enter on it, as a keyboard user would."""
        await self.js(f"document.querySelector('button[aria-label={json.dumps(aria_label)}]').focus()")
        for t in ("keyDown", "keyUp"):
            await self.call("Input.dispatchKeyEvent", type=t, key="Enter", code="Enter",
                            windowsVirtualKeyCode=13, nativeVirtualKeyCode=13,
                            **({"text": "\r"} if t == "keyDown" else {}))
        await asyncio.sleep(0.15)

    async def order(self):
        return await self.js("[...document.querySelectorAll('#codec-priority-list li')].map(li => li.dataset.codec).join(',')")

    async def value(self):
        return await self.js("document.getElementById('config_codecPriority').value")

    async def status(self):
        await asyncio.sleep(0.15)
        return await self.js("document.getElementById('codec-priority-status').textContent")


async def audio_checks(p):
    """The audio processing section"""
    print("  -- audio processing")
    check(await p.wait_js("audio !== null && !document.getElementById('audio-section').hidden"), "the section is there")
    check(await p.js("[...document.querySelectorAll('#audio-parts details')].every(d => !d.open)"), "everything is closed")
    tops = "[...document.querySelectorAll('#audio-parts > details > summary')].map(s => s.textContent).join(' | ')"
    check(await p.js(tops) == "Receive: what this node hears: off | Transmit: what you hear from this node: off | Radio: emphasis and PL filter: off | Your presets",
          "the parts, and that they are off: " + await p.js(tops))
    # Open everything: what a screen reader and a keyboard get
    await p.js("document.querySelectorAll('#audio-parts details').forEach(d => { d.open = true; })")
    ctl = "[...document.querySelectorAll('#audio-parts input, #audio-parts select')]"
    n = await p.js(ctl + ".length")
    check(n > 200 and await p.js(ctl + ".every(e => e.labels.length === 1 && e.labels[0].textContent.trim() && !e.name && !e.disabled)"),
          f"all {n} controls have a label, and none is in the page's own form")
    check(await p.js("[...document.querySelectorAll('#audio-parts [aria-describedby]')].every(e => document.getElementById(e.getAttribute('aria-describedby')))"), "the help that they name is there")
    mine = [x for x in await p.js(AUDIT) if "audio" in x.lower() or "id \"" in x]
    check(not mine, "accessibility: " + ("no problems" if not mine else "; ".join(mine[:5])))
    check(await p.js("document.getElementById('audio_rx_compressor_ratio').offsetParent === null && document.getElementById('audio_rx_compressor_mid_ratio').offsetParent !== null"),
          "three bands: the settings for one are hidden")
    await p.shot("audio-1-open")
    put = "(id, v) => { const e = document.getElementById(id); if (e.type == 'checkbox') e.checked = v; else e.value = v; e.dispatchEvent(new Event('change', { bubbles: true })); }"
    await p.js(f"window.put = {put}")
    await p.js("put('audio_rx_compressor_bands', '1')")
    check(await p.js("document.getElementById('audio_rx_compressor_ratio').offsetParent !== null && document.getElementById('audio_rx_compressor_mid_ratio').offsetParent === null"),
          "one band: the other way around")
    # A preset, and a number over its limit
    status = "new Promise(r => setTimeout(() => r(document.getElementById('audio-status').textContent), 400))"
    await p.js("audioLoadPreset(AUDIO_CHAINS[0])")
    check(await p.js(status) == "Choose a preset first.", "no preset chosen: said so")
    await p.js("put('audio_rx_preset', 'b1'); audioLoadPreset(AUDIO_CHAINS[0])")
    st = await p.js(status)
    check(st.startswith("Even Level is loaded for receive."), "a preset: " + st)
    check(await p.js("document.getElementById('audio_rx_agc_enabled').checked && !document.getElementById('audio_rx_enabled').checked"), "it is in the controls, and doesn't turn anything on")
    await p.js("put('audio_rx_output_gain_db', '999')")
    check(await p.js("+document.getElementById('audio_rx_output_gain_db').value < 100"), "a number over the limit becomes the limit")
    await p.js("put('audio_rx_output_gain_db', '0'); put('audio_rx_enabled', true); put('audio_rx_agc_target_lufs', '-18'); put('audio_tx_enabled', true)")
    await p.js("put('audio_radio_deemphasis_enabled', true); put('audio_radio_pl_filter', '2'); put('audio_radio_pl_tone_hz', '127.3')")
    # The order, by keyboard: the focus stays
    await p.press("Move Equalizer later")
    check(await p.js(status) == "Equalizer is now 2 of 6" and await p.js("document.activeElement.getAttribute('aria-label')") == "Move Equalizer later",
          "a stage moves later, announced, and the focus stays")
    # Enter in a number applies this section, and nothing else on the page
    await p.js("document.getElementById('audio_rx_agc_target_lufs').focus()")
    for t in ("keyDown", "keyUp"):
        await p.call("Input.dispatchKeyEvent", type=t, key="Enter", code="Enter", windowsVirtualKeyCode=13, nativeVirtualKeyCode=13,
                     **({"text": "\r"} if t == "keyDown" else {}))
    await asyncio.sleep(1)
    check(await p.js(status) == "Audio settings applied.", "Enter applies them")
    got = await p.js("fetch('/audio').then(r => r.json()).then(j => [j.settings.rx.enabled, j.settings.rx.agc_target_lufs, j.settings.rx.stage_order.split(',')[0], j.settings.radio.pl_tone_hz].join(' '))")
    check(got == "true -18 expander 127.3", "the server has them: " + got)
    check(await p.js("fetch('/config-load').then(r => r.json()).then(j => 'audio' in j)") is False, "they aren't in the page's own settings")
    # Presets of one's own
    await p.js("document.getElementById('audio_rx_preset_name').value = 'Mine <1>'; audioSavePreset(AUDIO_CHAINS[0])")
    check(await p.js(status) == "Preset Mine <1> is saved.", "saved as a preset")
    check(await p.js("[...document.getElementById('audio_tx_preset').options].some(o => o.text == 'Mine <1>')"), "it can be chosen for transmit too")
    await p.js("(async () => { const f = new File([JSON.stringify({ presets: [{ name: 'From a file', settings: { agc_enabled: true, agc_target_lufs: 99 } }] })], 'x.json'); await audioImport({ files: [f], value: '' }); })()")
    check(await p.js("audio.presets['From a file'].agc_target_lufs") == -3, "one from a file, with its limits kept")
    await p.js("audioImport({ files: [new File(['no'], 'x.json')], value: '' })")
    check(await p.js(status) == "That isn't a file of audio presets.", "a file that isn't one")
    await p.js("window.confirm = () => true; document.getElementById('audio_own_presets').value = 'From a file'; audioDelete(document.getElementById('audio_own_presets'))")
    await asyncio.sleep(0.4)
    check(await p.js("Object.keys(audio.presets).join()") == "Mine <1>", "and deleted")
    m = "document.getElementById('audio_tx_meters').textContent"
    check(await p.wait_js(m + ".includes('No audio yet')", 4), "measurements: " + await p.js(m))
    await p.js("document.querySelectorAll('#audio-parts details').forEach(d => { d.open = false; })")


async def main():
    chrome = subprocess.Popen(["chromium", "--headless=new", "--no-sandbox", "--disable-gpu",
                               "--remote-debugging-port=9223", "--window-size=1200,1000", "about:blank"],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        for _ in range(50):
            try:
                targets = json.load(urllib.request.urlopen("http://127.0.0.1:9223/json"))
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

                await p.call("Page.navigate", url=BASE + "/config")
                check(await p.wait_js("document.querySelectorAll('#codec-priority-list li').length === 7"),
                      "the list has the 7 CODECs")
                await p.shot("codec-1-loaded")
                check(await p.value() == "opus,slin16,slin8,g726,ulaw", "the setting is opus,slin16,slin8,g726,ulaw: " + await p.value())
                check(await p.order() == "opus,slin16,slin8,g726,ulaw,slin48,g722",
                      "the list shows what is on, then what is off: " + await p.order())

                # What a screen reader gets
                check(await p.js("document.querySelector('fieldset.codec-priority legend').textContent.trim() === 'CODEC Priority'"),
                      "a group (fieldset) named by its legend, CODEC Priority")
                check(await p.js("!!document.getElementById(document.querySelector('fieldset.codec-priority').getAttribute('aria-describedby'))"),
                      "the group is described by its help text")
                check(await p.js("document.querySelector('#codec-priority-list').tagName === 'OL'"),
                      "an ordered list (positions are read out)")
                check(await p.js("[...document.querySelectorAll('#codec-priority-list input')].every(b => b.labels.length === 1 && b.labels[0].textContent.trim())"),
                      "each check box has a label")
                check(await p.js("[...document.querySelectorAll('#codec-priority-list button')].every(b => /^Move .+ (up|down)$/.test(b.getAttribute('aria-label')))"),
                      "each button says what it moves (Move <CODEC> up/down)")
                check(await p.js("document.getElementById('codec-priority-status').getAttribute('role') === 'status'"),
                      "changes are announced (role=status)")
                check(await p.js("document.getElementById('codec_ulaw').disabled && document.getElementById('codec_ulaw').checked"),
                      "the base CODECs are shown as always on")
                problems = await p.js(AUDIT)
                mine = [x for x in problems if "codec" in x.lower()]
                check(not mine, "accessibility of the CODEC list: " + ("no problems" if not mine else "; ".join(mine)))
                if len(problems) > len(mine):
                    print(f"  (elsewhere on the page, not part of this: {len(problems) - len(mine)} problems, ex: {problems[0]})")

                # Turn on 48K linear (a click on its check box) ...
                await p.js("document.getElementById('codec_slin48').click()")
                check(await p.value() == "opus,slin16,slin8,g726,ulaw,slin48", "48K linear on: it goes last: " + await p.value())
                check("48K Linear" in await p.status() and "on" in await p.status(), "announced: " + await p.status())
                # ... and move it up, with the keyboard, to just after Opus
                for _ in range(4):
                    await p.press("Move 48K Linear (Ampersand nodes only) up")
                check(await p.value() == "opus,slin48,slin16,slin8,g726,ulaw", "moved up 4 times: " + await p.value())
                check(await p.js("document.activeElement.getAttribute('aria-label') === 'Move 48K Linear (Ampersand nodes only) up'"),
                      "focus stays on the button")
                st = await p.status()
                check(st == "48K Linear (Ampersand nodes only) moved to 2 of 7", "announced: " + st)
                # Opus can't go higher: said so, and focus stays
                await p.press("Move Opus (48 kHz) up")
                st = await p.status()
                check(st == "Opus (48 kHz) is already first", "at the top: " + st)
                check(await p.js("document.activeElement.getAttribute('aria-label') === 'Move Opus (48 kHz) up' && document.activeElement.getAttribute('aria-disabled') === 'true'"),
                      "the top button is marked unavailable (aria-disabled) but keeps focus")
                await p.shot("codec-2-moved")

                # The courtesy tones: off until they are turned on, and all the same
                box = "document.getElementById('config_courtesyEnable')"
                tones = "['Local', 'Remote', 'Unlinked'].map(t => document.getElementById('config_courtesyTone' + t).value).join(' ')"
                check(await p.js(f"!{box}.checked && !{box}.disabled && {box}.labels.length === 1"),
                      "courtesy tones: a check box with a label, off")
                check(await p.js(tones) == " ".join(["(440,0,100,2048)"] * 3), "three tones, 440 Hz for 100 ms: " + await p.js(tones))
                mon = "document.getElementById('config_courtesyToneMonitor')"
                check(await p.js(f"{mon}.value + ' ' + {mon}.labels.length") == "(660,0,100,2048)(440,0,100,2048) 1", "and one of its own for monitor mode")
                await p.js(f"{mon}.value = '(330,0,100,2048)'")
                await p.js(f"{box}.click()")
                await p.js("document.getElementById('config_courtesyToneRemote').value = '(660,0,100,2048)'")
                st = "document.getElementById('config_rxStartTrim')"
                check(await p.js(f"{st}.value === '0' && !{st}.disabled && {st}.labels.length === 1"),
                      "start trim: a field with a label, 0")
                await p.js(f"{st}.value = '15'")
                nr = "document.getElementById('config_rxDenoise')"
                check(await p.js(f"!{nr}.checked && !{nr}.disabled && {nr}.labels.length === 1"),
                      "noise reduction: a check box with a label, off")
                await p.js(f"{nr}.click()")
                # Speech: the engines and what they have, and hearing it
                sp = "['Enable','Announce','Names','Messages','Duck','Hold','Engine','Accent','Voice','Rate','Pitch','Level'].map(n => document.getElementById('config_speech' + n))"
                check(await p.js(f"{sp}.every(e => !e.disabled && e.labels.length === 1)"), "the speech settings can be used, and have labels")
                vals = f"{sp}.map(e => e.type == 'checkbox' ? e.checked : e.value).join(',')"
                check(await p.js(vals) == "false,all,node,false,9,false,espeak,en-gb,,220,50,0", "speech: off, eSpeak, British: " + await p.js(vals))
                names = "[...document.getElementById('config_speechEngine').options].map(o => o.text).join(',')"
                check(await p.js(names) == "eSpeak NG,TGSpeechBox,Kanti Tiny,DECtalk (not installed)", "the engines: " + await p.js(names))
                listen = "(async () => { await speechListen(); return [document.getElementById('speech-status').textContent, speechAudio ? speechAudio.duration > 0.5 : ''].join('|'); })()"
                r = await p.js(listen)
                # (the test's browser may not play without a real click)
                check("isn't" not in r and "didn't" not in r and "true" in r, "Listen: " + r)
                await p.js("(() => { const e = document.getElementById('config_speechEngine'); e.value = 'dectalk'; e.dispatchEvent(new Event('change')); })()")
                check(await p.js("document.getElementById('config_speechVoice').selectedOptions[0].text") == "Perfect Paul", "another engine has its own voices")
                rp = "document.getElementById('config_speechRate').value + ' ' + document.getElementById('config_speechPitch').value"
                check(await p.js(rp) == "300 35", "and its own speed and pitch: " + await p.js(rp))
                init = "document.getElementById('config_speechInit')"
                check(await p.js(f"{init}.offsetParent !== null && {init}.labels.length === 1"), "DECtalk has a box for its commands, with a label")
                await p.js(f"{init}.value = '[:log text on]'")
                r = await p.js("speechListen().then(() => document.getElementById('speech-status').textContent)")
                check(r == "Can't play it: [:log text on] can't be used here", "a command that isn't for the voice: " + r)
                await p.js(f"{init}.value = '[:dv ap 90]'")
                r = await p.js("speechListen().then(() => document.getElementById('speech-status').textContent)")
                check(r == "Can't play it: DECtalk isn't installed", "one that isn't there says so: " + r)
                await p.js("(() => { const e = document.getElementById('config_speechEngine'); e.value = 'tgsb'; e.dispatchEvent(new Event('change')); document.getElementById('config_speechVoice').value = 'Beth'; document.getElementById('config_speechEnable').click(); document.getElementById('config_speechNames').value = 'both'; document.getElementById('config_speechMessages').click(); document.getElementById('config_speechDuck').value = '12'; document.getElementById('config_speechHold').click(); })()")
                check(await p.js(f"{init}.offsetParent === null"), "the other engines don't have it")
                # EchoLink can be filled in on a node that never had it
                el = "[...document.querySelectorAll('[name^=echolink]')]"
                check(await p.js(f"{el}.length === 9 && {el}.every(e => !e.disabled && e.labels.length === 1)"),
                      "the EchoLink fields can be used, and have labels")
                for name, label in (("echolinkEnable", "EchoLink:"), ("speechNames", "Say Nodes By:")):
                    e = f"document.getElementById('config_{name}')"
                    check(await p.js(f"!{e}.hasAttribute('aria-describedby') && !{e}.closest('[role=group],fieldset') && {e}.labels[0].textContent == '{label}'"),
                          label + " only its label is read")
                check(await p.js("document.getElementById('config_echolinkNode').value") == "1999", "its internal node is 1999")
                await p.js("document.getElementById('config_echolinkCall').value = 'N0CALL-L'")
                mine = [x for x in await p.js(AUDIT) if "courtesy" in x.lower() or "rxd" in x.lower() or "rxs" in x.lower() or "echolink" in x.lower() or "speech" in x.lower()]
                check(not mine, "accessibility of those: " + ("no problems" if not mine else "; ".join(mine)))

                await audio_checks(p)

                # The node check: a list of findings (this server's node number is the example)
                await p.js("document.querySelector('#check-button').click()")
                await p.wait_js("document.querySelector('#check-status').textContent.startsWith('Done')", 30)
                got = await p.js("document.querySelector('#check-status').textContent + ' ' + document.querySelector('#check-results').textContent")
                check("The node number is still the example" in got and "To do: " in got, "node check: " + got[:60])
                got = await p.js("[...document.querySelectorAll('#check-results h3')].map(h => h.textContent.split(' ')[0]).join(', ')")
                check(got == "Settings, This", "its headings: " + str(got))

                got = await p.js("[...document.querySelector('#config_duplexmode').options].map(o => o.text).join(', ')")
                check(got == "Disabled, Enabled, Enabled (Hardware)", "sidetone choices: " + str(got))
                await p.js("document.querySelector('#config_duplexmode').value = '2'")

                # Save: the server gets the list
                await p.js("document.querySelector('input[type=submit][value=Save]').click()")
                await asyncio.sleep(1.5)
                saved = await p.js("fetch('/config-load').then(r => r.json()).then(j => j.codecPriority)")
                check(saved == "opus,slin48,slin16,slin8,g726,ulaw", "saved: " + str(saved))

                got = await p.js("fetch('/config-load').then(r => r.json()).then(j => [j.courtesyEnable, j.courtesyToneLocal, j.courtesyToneRemote, j.courtesyToneMonitor, j.echolinkEnable, j.echolinkCall, j.rxDenoise, j.rxStartTrim].join(' '))")
                check(got == "1 (440,0,100,2048) (660,0,100,2048) (330,0,100,2048) OFF N0CALL-L 1 15", "saved with it: " + got)

                got = await p.js("fetch('/config-load').then(r => r.json()).then(j => [j.duplexmode, j.echogain, j.hwsidetonegain].join(' '))")
                check(got == "2 0 0", "the hardware sidetone, and its own gain: " + got)

                got = await p.js("fetch('/config-load').then(r => r.json()).then(j => [j.speechEnable, j.speechEngine, j.speechAccent, j.speechVoice, j.speechInit].join(' '))")
                check(got == "1 tgsb en-gb Beth [:dv ap 90]", "and the speech settings: " + got)

                # Reloaded, the page shows the saved order
                await p.call("Page.navigate", url=BASE + "/config")
                check(await p.wait_js("document.getElementById('config_codecPriority').value === 'opus,slin48,slin16,slin8,g726,ulaw'"),
                      "reloaded: the list is as saved")
                check(await p.order() == "opus,slin48,slin16,slin8,g726,ulaw,g722", "and in that order: " + await p.order())

                check(await p.js(box + ".checked"), "and the courtesy tones are on")
                check(await p.js(vals) == "true,all,both,true,12,true,tgsb,en-gb,Beth,220,50,0", "and the speech is as saved: " + await p.js(vals))
                await p.js(f"{box}.click()")
                await p.js("document.querySelector('input[type=submit][value=Save]').click()")
                await asyncio.sleep(1.5)
                check(await p.js("fetch('/config-load').then(r => r.json()).then(j => j.courtesyEnable)") == "0",
                      "turned off again: saved as off")

                check(await p.wait_js("audio !== null"), "the audio processing is there again")
                check(await p.js("[audio.settings.rx.enabled, audio.settings.rx.agc_target_lufs, audio.settings.rx.stage_order.split(',')[0], audio.settings.tx.enabled, audio.settings.radio.pl_filter].join(' ')") == "true -18 expander true 2",
                      "and as it was saved")
                check(await p.js("document.querySelector('#audio_radio > summary').textContent") == "Radio: emphasis and PL filter: de-emphasis, PL notch 127.3 Hz", "the radio part says what is on")

                check(not p.errors, "no JavaScript errors" + ("" if not p.errors else ": " + "; ".join(p.errors[:5])))
                rd.cancel()
    finally:
        chrome.terminate()
    print("PASS" if not failed else "FAILED")
    sys.exit(1 if failed else 0)


asyncio.run(main())
