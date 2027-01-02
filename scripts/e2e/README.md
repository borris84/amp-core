# End-to-end tests

These run the real programs (amp-hub and asl-parrot, built from your checkouts)
in Docker, with no network, and place calls into them with `call-test` and
`parrot-listen-test` (sources in `src/tests/`). They check what the programs
actually put on the wire: negotiated CODECs, audio levels, lost-frame
concealment, who gets let in, and the parrot features.

## Running

You need Docker, plus checkouts of `asl-parrot` (this `amp-core` is normally 
its submodule) and `amp-hub` next to each other, with their submodules 
initialized. An `amp-server` checkout next to them is used too if it is there 
(its build and the `server` suite are skipped otherwise), and so is an
`amp-central` checkout (the `central` suite).

    scripts/e2e/run.sh                    # everything
    scripts/e2e/run.sh codecs auth        # some suites
    scripts/e2e/run.sh -j 1 stats         # one at a time
    scripts/e2e/run.sh --build-only

The suites run in parallel, 8 at a time by default (`-j N` or `E2E_JOBS`). Each one has
its own container and network, so they can't get in each other's way; they mostly wait
on real time (calls, transmissions), so this cuts a full run from about half an hour to
about six minutes. The longest suites start first, each suite's output is printed when it
ends, and a table of how long each took comes at the end. Ctrl-C stops the containers.

    PARROT_DIR=... HUB_DIR=... SERVER_DIR=... scripts/e2e/run.sh    # other locations

The first run downloads packages and the libpiper runtime, so it needs the 
network. Builds are kept in a Docker volume (`amp-e2e-work`), so later runs are
incremental. The suites themselves run with `--network none`.

amp-core is always taken from the working tree this script is in, not from the
copies inside the hub and parrot, so you can test amp-core changes before
committing them.

On an Apple Silicon Mac Docker runs arm64 Linux natively. Set `E2E_PLATFORM`
(ex: `linux/amd64`) to use another.

## Suites

| Suite | What it checks |
|---|---|
| `unit` | PLC (8/16/48 kHz), CODEC negotiation/frame sizes/Opus/FEC, sound file reader (every format and rate, resampling flat to near the top with nothing folded back or imaged), the playback queue (immediate and held files, lead-in, back to back, long files), the links file, HubActions, the link/call commands and AMI replies (as allmon3 parses them), IP address comparison. |
| `codecs` | Two calls into the hub per CODEC (ULAW, slin16, G.722, Opus, slin48): negotiated CODEC, level, 15 kHz on 48K CODECs, and lost frames. |
| `auth` | Hub and parrot, `AMP_IAX_AUTHMODE=OPEN`: unregistered nodes are answered; app callers with a valid token are, with a bad token or with app authentication off they are rejected. |
| `app-greeting` | The sound file played to app callers after `AMP_APP_GREETING_DELAY_MS`: when it starts, how long, level; none for a node call. Words instead, filled in when spoken; the words for a caller who is alone (`AMP_APP_GREETING_TEXT_ALONE`), with a link to another node of the hub not counted as a connection, and the caller on that node counted. |
| `listen` | The parrot listen channel (DTMF 0): hears parrot sessions live and in playback, ducking by the set amount, the session limit, `AMP_PARROT_SESSION_LIMIT_SEC=0`, and the channel off. |
| `stream` | Icecast streaming from the parrot and the hub, against a real Icecast server: 48 kHz stereo/mono and 8 kHz 16 kbps streams at once (MP3 format checked), stereo placement of 7 calls, the -0.1 dBFS limiter, a server that isn't up yet, one that dies and returns (quiet logging, automatic reconnect), a wrong password, bad settings. Fixed positions (`AMP_STREAM_POSITIONS`): two callers fixed (hard right, half left) and one not fixed (it gets the centre). Positions changed while the hub runs: by command (saved to the file), by editing the file, and the file used after a restart. |
| `stats` | What is reported to the ASL stats server (a stand-in server records it): every field app_rpt sends, key-ups and TX time counted per caller (two callers talking at once for 10 s = 20 s), kerchunks, time outs from the session limit, DTMF commands, keyed/keytime reports at key and unkey, and the node list, for the parrot and the hub. |
| `control` | The local command socket (`rpt show variables`, `rpt stats`) against a running parrot and hub: the variables while callers talk and after, the connection list, wrong node / unknown command, socket permissions, `OFF`, a bad path, and the socket going away when the program stops. |
| `server` | amp-server (needs the `amp-server` checkout, see `SERVER_DIR`): a private caller is let in, `rpt show variables` / `rpt stats` while callers talk, and the stats it reports (counts, TX time, keyed/keytime reports, node list). |
| `server-links` | amp-server's web page (needs the `amp-server` checkout): permanent links added, listed, made monitor, kept by Disconnect All and removed, in the links file and dialed again after a restart; app login (ASL002, against a stand-in for the ASL API): no node number and no registration, a client ID made and kept, a token for each call (call sign, client ID, JSON), the hub takes it as an app call, a wrong password says why and makes no call, the password isn't logged or given to the page, and an empty one from the page keeps it. The pages in Chromium (links-ui-check.py): the links with the keyboard, what is announced, the login fields for node and app, the accessibility checks. |
| `tones` | The parrot finding a PL tone or DCS code in a recording (a caller sends audio with the tone under it after the greeting): what it logs and what it says, no report when there is none, DCS 023 and its inverted form (read as 047), and `AMP_PARROT_TONE_DETECT=OFF`. The `unit` suite also tests the detectors on all 50 tones and 83 codes, voice, noise and hum. |
| `summary` | What the parrot says after a recording, checked on the audio that comes back (sorted into speech, the caller's tone and quiet): the built-in wording, the wait before it speaks, the recording first / in the middle / last, custom phrases and blocks, no "playback" unless the summary has it, a file edited while it runs, and a file with a mistake. The unit suite tests the template (order, random phrases without repeats, errors, long text). |
| `summary-levels`, `summary-sounds`, `summary-silence` | The rest of it, as suites of their own so that they run at the same time: the seven levels and short transmissions; sound files for the levels and the greeting from the file; a caller that hangs up, and transmissions with no sound in them. |
| `parrotlist` | Who a parrot caller is told about (the "L" text): nobody in the normal parrot and program mode, everybody in the listen channel (in and out with DTMF 0) and in a conference parrot. |
| `archive` | The optional archive of what callers send to the parrot: nothing is made unless it is on, a WAV file for each transmission named with the time and the caller's node, at the rate of each CODEC (ULAW and 8K linear 8 kHz, 16K linear and G.722 16 kHz, 48K linear and Opus 48 kHz), the content is only the caller's tone (not the parrot's speech), and a folder that can't be used is reported. |
| `channels` | Hub channels: three callers each send their own tone and what each one hears is measured through a scripted sequence (all in the main channel, two move to channel 1 with `*01`, one comes back with `*00`, a channel that doesn't exist, the idle time sends the last one back). Checks who hears whom, what the hub says to each, and that the linked nodes (`rpt show variables`) and what is reported to the stats server are always all three nodes. |
| `noiseblock` | The noise check when a node that was dropped calls again: its noise still counts, `AMP_NOISE_BLOCK_MIN` refuses it until the time is over or `noise unblock`, and hubs aren't blocked. |
| `connectlog` | The connection log (hub) in Supermon's format: callers that connect and hang up, a link that the hub makes and drops, each once and with who they are and where from, two nodes in one file, the file moved away while the hub runs, and a path that can't be written. |
| `aprs` | APRS packets (hub), made and decoded by Direwolf: two callers that send a packet at the same time while a third sends noise are both decoded and logged with who sent them (the mix of them isn't), also with the DTMF mute and noise check on; the Direwolves end when the callers are quiet; a Direwolf that isn't there or doesn't work doesn't disturb the hub. |
| `emphasis` | Emphasis correction of chosen nodes (hub): a caller's 300 Hz and 3 kHz tones as they are, with de-emphasis and with pre-emphasis for that node, set from the control socket while the hub runs; another node isn't changed; the file of them after a restart and edited by hand. |
| `check` | The node check of the hub and the server (`--check` and the page): settings with mistakes, registration, address, DNS and reachability, with a stand-in for AllStarLink (`asl-stub.py`). |
| `denoise` | Noise reduction of chosen nodes (hub): a caller's 10 kHz tone (which it takes out), as it is, with noise reduction for that node (gone) and for another node (unchanged), set from the control socket while the hub runs; the file of them after a restart and edited by hand. |
| `jitter` | The delay from one caller to another through the hub: with the fixed 200 ms, with the adaptive one (much less from the second transmission on), and through a relay that makes packets late, or stops for 120 ms now and then (hardly anything is lost). |
| `trim` | The squelch trim (hub): a caller sends 3.5 s of one tone and then 0.5 s of another (a squelch tail) and a listener's audio is measured: with no trim, 300 ms and 500 ms (set from the control socket while the hub runs) the audio starts later by the trim, ends when the sender stopped and the tail is cut by the trim. Also: the trim is kept in the file and is there after a restart, taking it away, bad values, a file written by hand with several nodes (at startup, and edited while the hub runs, a mistake in it, `squelch trim reload`, and the hub's own changes not being read back), and trims that can be seen but not changed on a socket that anyone can write to. |
| `silence` | Pauses of nothing but zeros in a transmission (hub): listeners stay keyed through a 6 s one and are unkeyed at the unkey, another caller is as loud during one, and a station that never unkeys holds them for 5 s at most. |
| `messages` | What the hub says to one caller is heard instead of the conference, not over it: a bridging warning, and an app user's greeting (nothing of the conference before it either). Other callers hear the conference all the time. |
| `loops` | Loops (hub): two links that lead to each other are found, the newer one is told and dropped, others stay, one that goes away in time stays, and a node that is in the network already isn't dialed. Link lists are sent as soon as they change. |
| `playback` | Sound files played to the conference (hub) with `rpt playback`: a 1 s countdown (.sln16) and a 1.5 s announcement (44.1 kHz stereo .wav) held with `-h`. While a caller talks the countdown plays at once and the announcement waits for the caller to stop, then 0.5 s of quiet, then a 0.5 s lead-in. With nobody talking: lead-in, countdown, announcement straight after it, keyed the whole time. Two held files back to back (44.1 and 22.05 kHz) with no gap, a long file stopped with `playback stop`, a missing file, the wrong node and a socket that anyone can write to. |
| `links` | Two hubs (A 999999 on 4570, B 999998 on 4571). `ilink 3` from A to B with an explicit target: both list the call, callers on each hear the other; a second `ilink 3` is a no-op. allmon3's AMI conversation, replayed with its own parsing (`ami-check.py`): banner, login, `core show version/uptime`, XStat (Conn: columns, LinkedNodes modes, `Var:` lines), SawStat, `rpt lstats`, ilink 2/3 through `Command`, an unknown command, a wrong secret (refused and closed) and a read-only user. `ilink 2` makes the link one-way. `ilink 13`: in the links file; B restarts, A gets INVAL, hangs up and dials again; A restarts and dials at startup; `ilink 1` on it is dialed again, `ilink 11` isn't. `ilink 6` and `*71`. A caller's DTMF `*1<node>`, refused for a caller not in `AMP_DTMF_LINK_NODES`. Bad input. |
| `central` | amp-central (needs the amp-central checkout next to asl-parrot): its unit tests; a test CA and a server with TLS; users of each role and two hubs dialing in over `wss://` (one read-only). The callers on hub A show up, and one of them talking is pushed live over the page's WebSocket; a foreign Origin is refused; a wrong token and an untrusted certificate don't connect. Viewer/operator/admin permissions, the CSRF header, channel moves, a tag moved across the hubs (a node that isn't connected is said so), linking A to B from the page, a bulk drop, and the audit log (changes logged with the user, reads not). Hub A going away and coming back, and the server restarting (the hubs dial again). |
| `trunks` | Shared channels: a core and two spokes with trunk links to it, callers on each (one tone per hub). The main channel is heard on every hub through the core; two spokes' nodes in channel 2 hear each other and not the core's node in main (and the other way round), then the core's node joins channel 2 and both hear it. Channel calls open on demand and close after the idle time; `channels` on a spoke and the core list everyone network-wide; channel calls aren't in `RPT_LINKS`. A silent node stays in channel 2 while another hub talks there, and goes back to main when it is quiet everywhere. The core restarts and the trunks come back; a wrong secret, a spoke acting as a core, and a channel call from a node that isn't a spoke are refused. |
| `multinode` | Three nodes on one port, callers on each (one tone per node): each node's callers hear each other and nothing of the other nodes; linking two of the nodes on the same port joins just those two. `rpt localnodes`, `rpt stats <node>` and `node <n> calls` go to the right node, an unknown node is said so; AMI XStat for each node (and one that isn't here), `Command rpt localnodes`; each node reported to the stats server. |
| `lists` | Allow/deny lists with a core's policies (nodes allowlist, apps open): node calls refused until on the allowlist (ASL3's `database put`), an app user let in, refused once on the denylist (any case) and let in again after `database del`; the denylist wins over the allowlist; our own link to a denied node is refused; a hand-written file is read again; a socket anyone can write to can only look. The central suite checks amp-central's side: importing a hub's lists, an operator's entry reaching the hub, a read-only hub shown out of sync, an entry added while a hub is offline arriving when it comes back, and the Lists view. A connected node put on the denylist, and one taken off the allowlist, is dropped (once). |
| `noise` | Noise check: a caller that sends hash three times is muted after 2 s each time; after the third it is told so with its call sign, hears its own noise, and is dropped, and nobody else hears any of that. Buzz is muted, a tone and a node on the ignore list are not. A second hub has the default message, and drops after one. |
| `dtmfmute` | DTMF mute: a caller sends tones in its audio (one long digit, and short blips as ASL leaves them), and a digit as data. With it on nobody hears any of it, or the rest of that transmission, and the next one is heard; its commands still work, and it is shown as muted. With it off the tones are heard. |
| `rxtimeout` | RX timeout (5 s, dropped 15 s later), four callers: one talks past the limit and is muted (shown as timed out; the others stop hearing it and hear the beep; it hears nothing while muted), is told again when it stops and is then heard again and hears again; a stuck key is muted and then dropped; both counted as time-outs. |
| `bridging` | Bridging check (8 s grace): four callers send link lists ("L", as ASL nodes do). One bringing in two nodes is shown as bridging, warned with its call sign from a node list file (only it hears the warning) and dropped; one that unlinks in time stays; one on the bridgeignore list and one listing only our own nodes aren't warned. |
| `broadcast` | A core and a spoke with a trunk, `AMP_BROADCAST_NODES` and `AMP_BROADCAST_ALLOWED` on the core: while the broadcast node is connected, the main channel on both hubs hears only it and the allowed nodes (one on each hub), the others are shown as not heard and logged but still hear it, two of them go to channel 2 by DTMF and hear each other there, everyone is heard again when it ends; the spoke ends a broadcast by itself when the core stops answering. |
| `usrp` | A USRP partner on each of two nodes, as DVSwitch's Analog_Bridge: its own ports, or rpt.conf's `host:txport:rxport`; not a link; the IAX callers hear it and it hears them (a clean tone: the byte order), keyed then unkeyed (keyup 0); it isn't heard after a keyup 0 or when it just stops, and doesn't hear itself; its SET_INFO call sign (JSON) is read, and it is told the talker (1001) within a second; DTMF packets and tones; each node's partner is its own. |
| `private` | `AMP_IAX_AUTHMODE=REQUIRED` with no DNS: private nodes let in from their host and refused from another, an unlisted node refused; a node with `AUTHMODE=OPEN` takes it; a private node (another hub) called by its number; the hub's own nodes link to each other. Back door number 1666: its callers are 999999's links (in `calls` and the link lists 999999's links are told), they are told only of each other, audio both ways, no greeting, no bridging check; the hub's own links aren't checked for bridging. |
| `privatehost` | Private nodes at a host name, with another number in the URI than their own (`51018` at `radio@host/151018`), with a stand-in DNS server: what the call asks for, linked and shown as 51018, `ilink` 1, 2, 3, 11 and 13 by that number (a permanent link is dialed once), a name that is only in `/etc/hosts`, and a name nothing knows. |
| `speech` | ElevenLabs through a stand-in server: what is asked for (voice, `pcm_48000`, the key, eleven_v4_turbo, the text), brought from about -44 to -23 LUFS and heard, said again from what was said before; a wrong key: the reason logged and Piper used, also at -23 LUFS; `AMP_TTS_LUFS=OFF`; "Node ... connected" after `*3` only with `AMP_LINK_ANNOUNCEMENTS=ON`. |
| `echolink` | EchoLink on a private node (1999) linked by its number alone to the conference (999999), with a stand-in directory and test stations at their own loopback addresses: the directory login (ONLINE, then BUSY at 3 of 3), stations let in, refused for the denylist, for not being in the directory and when full (and told why); the info text; audio both ways with an IAX caller on the conference, nothing back to the talker, nothing sent when nobody talks; chat between stations and `echolink chat`; connecting out with `ilink 3 3444444`; a station's goodbye. A connected station put on the denylist by call sign is dropped. |
| `server-echolink` | EchoLink on amp-server: EchoLink's node (1999) always linked to the radio's (999999) in-process; directory login; stations let in and one refused by the lists file; audio both ways with an IAX caller at full level; the configuration page's save keeps the settings that aren't on it, and a new location goes to the directory without a restart. A connected station put on EchoLink's denylist is dropped. |
| `poke` | The answer to a POKE, from the hub, the parrot and the server: the same 12 bytes as Asterisk's (Transceive, the Mac app, takes nothing else), and the address extensions only for a POKE that was forwarded. |
| `textack` | A caller like a SharkRF M1KE, on the hub and the parrot: its link lists are acknowledged (also when sent again), so it doesn't give up and call again. A node that calls again from the same address without a hangup ends its earlier call; from another address it doesn't. The reason of a hangup is in the log. |
| `vnak` | A caller's lost numbered frame, on the hub and the parrot: 20 frames after the gap bring one VNAK (not 20), another frame 150 ms later brings one more, and once the gap is filled the call goes on with no more VNAKs and a PING answered. |
| `opus-fec` | Opus with lost frames through a hub with and without FEC (`-DAMP_DISABLE_OPUS_FEC`). |

## Known results

- Opus with lost frames and a *steady tone* dips the tone by up to 17 dB (libopus's 
  own concealment). Speech-like signals don't. `codecs` uses speech-like 
  signals for Opus with loss for that reason.
- `call-test` drops frames *after* encoding them, like a real network. (Dropping
  before the encode hides the loss from stateful encoders like Opus.)

## Test programs

`call-test <target> <codec> [dropEvery] [toneSec] [tones|voice]`, 
`call-test <target> app-greeting <delayMs> <greetingMs>`, 
`call-test <target> answer` and `parrot-listen-test <host:port/node> [duckDb]`
are documented at the top of their source files.
