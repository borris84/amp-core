#!/usr/bin/env python3
"""Checks an MP3 stream captured from Icecast (see suite-stream.sh).

  stream-check.py header <mp3> <rate> <kbps> <channels>
      The MP3 frame headers: sampling rate, bit rate, mono/stereo, and that the
      frames run on without a gap.

  stream-check.py tones <mp3> <mono|stereo> <hz,hz,...> [peak]
      Decodes the stream (lame --decode) and finds the tones, one per call in
      the order that the calls connected. Mono: each tone has to be there.
      Stereo: each tone has to be panned where the placement rules put it
      (1st centre, 2nd 100% L, 3rd 100% R, 4th 50% L, 5th 50% R, 6th 33% L...).
      With "peak", also requires that the audio never clips and that the 
      limiter is holding it at its ceiling.

  stream-check.py run <mp3> <hz> <min|max> <seconds>
      The longest stretch of the stream (mono, in 100 ms steps) that carries a
      steady tone at hz (above -40 dBFS): at least (min) or under (max) seconds.

  stream-check.py edges <mp3> <hz> <quiet|loud>
      What is in the stream before the tone at hz first shows up and after it
      last shows up (300 ms away from the tone): silence (quiet) or something
      (loud, ex: speech).

Exit status 0 if everything passed.
"""
import math, struct, subprocess, sys, tempfile, os

BR_V1 = [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0]
BR_V2 = [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0]
SR_V1 = [44100, 48000, 32000, 0]
failed = False

def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg)
    if not ok:
        failed = True

def _header(data, i):
    """(frame length, (version, rate, kbps, channels)) for the header at i, or None."""
    if i + 4 > len(data) or data[i] != 0xff or (data[i + 1] & 0xe0) != 0xe0:
        return None
    ver = (data[i + 1] >> 3) & 3
    layer = (data[i + 1] >> 1) & 3
    bri, sri, pad = data[i + 2] >> 4, (data[i + 2] >> 2) & 3, (data[i + 2] >> 1) & 1
    mode = data[i + 3] >> 6
    if layer != 1 or ver == 1 or sri == 3 or bri in (0, 15):
        return None
    sr = SR_V1[sri] // (1 if ver == 3 else 2 if ver == 2 else 4)
    kbps = (BR_V1 if ver == 3 else BR_V2)[bri]
    n = (144 if ver == 3 else 72) * kbps * 1000 // sr + pad
    return n, (ver, sr, kbps, 1 if mode == 3 else 2)

def find_start(data):
    """We join the stream part way through (and Icecast may send a little filler 
    first), so the audio starts at the first place where several frames in a 
    row line up."""
    i = 0
    while i < len(data):
        j, ok = i, 0
        while ok < 4:
            h = _header(data, j)
            if h is None:
                break
            j += h[0]
            ok += 1
        if ok == 4:
            break
        i += 1
    return i

def parse_mp3(data):
    """Frame headers: (version, rate, kbps, channels) for each, and whether they chain."""
    i = find_start(data)
    frames, chained = [], True
    while i < len(data):
        h = _header(data, i)
        if h is None:
            chained = False
            break
        if i + h[0] > len(data):
            break
        frames.append(h[1])
        i += h[0]
    return frames, chained

def read_wav(path):
    d = open(path, "rb").read()
    pos, fmt, pcm = 12, None, None
    while pos + 8 <= len(d):
        tag, size = d[pos:pos + 4], struct.unpack("<I", d[pos + 4:pos + 8])[0]
        if tag == b"fmt ":
            fmt = struct.unpack("<HHIIHH", d[pos + 8:pos + 24])
        elif tag == b"data":
            pcm = d[pos + 8:pos + 8 + size]
            break
        pos += 8 + size + (size & 1)
    ch, rate = fmt[1], fmt[2]
    n = len(pcm) // 2
    s = struct.unpack("<%dh" % n, pcm[:n * 2])
    return rate, [list(s[c::ch]) for c in range(ch)]

def decode(mp3):
    data = open(mp3, "rb").read()
    trimmed = tempfile.mktemp(suffix=".mp3")
    open(trimmed, "wb").write(data[find_start(data):])
    out = tempfile.mktemp(suffix=".wav")
    try:
        subprocess.run(["lame", "--decode", "--silent", trimmed, out], check=True)
        return read_wav(out)
    finally:
        os.unlink(trimmed)
        if os.path.exists(out):
            os.unlink(out)

def goertzel_db(x, rate, hz):
    """Level of a tone in dBFS (Hann window)."""
    n = len(x)
    w = 2 * math.pi * hz / rate
    c = 2 * math.cos(w)
    s1 = s2 = 0.0
    for i, v in enumerate(x):
        s0 = v * (0.5 - 0.5 * math.cos(2 * math.pi * i / (n - 1))) + c * s1 - s2
        s2, s1 = s1, s0
    re, im = s1 - s2 * math.cos(w), s2 * math.sin(w)
    return 20 * math.log10(2 * math.hypot(re, im) / (n * 0.5) / 32767 + 1e-9)

def expected_pos(index):
    """Position from -1 (left) to 1 (right) of the Nth connection (0 = first)."""
    if index == 0:
        return 0.0
    n = index - 1
    amount = 1.0 / (n // 2 + 1)
    return -amount if n % 2 == 0 else amount

def expected_gains(pos):
    th = (pos + 1) * math.pi / 4
    return math.cos(th), math.sin(th)

def cmd_header(mp3, rate, kbps, channels):
    frames, chained = parse_mp3(open(mp3, "rb").read())
    print("%s: %d frames" % (mp3, len(frames)))
    check(len(frames) > 50, "has audio (%d frames)" % len(frames))
    check(chained, "frames run on without a gap")
    if frames:
        check(all(f[1:] == frames[0][1:] for f in frames), "format is constant")
        check(frames[0][1] == rate, "sample rate %d (want %d)" % (frames[0][1], rate))
        check(frames[0][2] == kbps, "bit rate %d kbps (want %d)" % (frames[0][2], kbps))
        check(frames[0][3] == channels, "%d channel(s) (want %d)" % (frames[0][3], channels))

def cmd_tones(mp3, kind, hzs, want_peak, positions=None):
    rate, chans = decode(mp3)
    print("%s: decoded %d Hz, %d channel(s), %.1f s" % (mp3, rate, len(chans), len(chans[0]) / rate))
    if len(chans[0]) < rate * 2:
        check(False, "there is audio to look at")
        return
    check(len(chans) == (2 if kind == "stereo" else 1), "decoded as %s" % kind)
    win = rate // 2
    hop = rate
    # The window where the quietest of the tones is loudest: they are all up
    best, best_t = -1000, 0
    for t in range(0, len(chans[0]) - win, hop):
        lvl = min(max(goertzel_db(c[t:t + win], rate, hz) for c in chans) for hz in hzs)
        if lvl > best:
            best, best_t = lvl, t
    print("  all %d tones are up at %.1f s (quietest %.1f dBFS)" % (len(hzs), best_t / rate, best))
    check(best > -45, "every tone is in the stream")
    if kind == "stereo":
        for k, hz in enumerate(hzs):
            l = goertzel_db(chans[0][best_t:best_t + win], rate, hz)
            r = goertzel_db(chans[1][best_t:best_t + win], rate, hz)
            gl, gr = expected_gains(positions[k] if positions else expected_pos(k))
            # The mixer's other channel is exactly silent (stream-test checks that).
            # What shows up is MP3 joint stereo leaking a little across: usually 35 dB
            # or more down, but with seven loud tones through the limiter LAME has been
            # seen at about 20 dB, depending on the exact timing of the input (which 
            # varies when the suites run in parallel). 18 dB still shows the call is
            # hard over to one side.
            if gr < 1e-3:
                ok = r < l - 18
                want = "right >18 dB below left"
            elif gl < 1e-3:
                ok = l < r - 18
                want = "left >18 dB below right"
            else:
                want_db = 20 * math.log10(gl / gr)
                ok = abs((l - r) - want_db) < 1.5
                want = "L-R %.1f dB" % want_db
            check(ok, "call %d (%d Hz): L %.1f R %.1f dBFS, L-R %.1f dB, want %s" % 
                (k + 1, hz, l, r, l - r, want))
    if want_peak:
        peak = max(max(abs(v) for v in c) for c in chans)
        clipped = sum(1 for c in chans for v in c if abs(v) >= 32767)
        db = 20 * math.log10(peak / 32768)
        print("  peak %d (%.2f dBFS), %d clipped samples" % (peak, db, clipped))
        # (MP3 itself overshoots a little: a few samples out of 1.7 million at most)
        check(clipped <= 20, "no clipping")
        # The tones add up to well over full scale, so the limiter has to be working
        check(db > -3.0, "limiter holds the level up under the ceiling")

def cmd_run(mp3, hz, kind, seconds):
    rate, chans = decode(mp3)
    x = chans[0]
    step = rate // 10
    longest = run = 0
    for t in range(0, len(x) - step, step):
        if goertzel_db(x[t:t + step], rate, hz) > -40:
            run += 1
            longest = max(longest, run)
        else:
            run = 0
    print("%s: %.1f s decoded, longest %d Hz stretch %.1f s" % (mp3, len(x) / rate, hz, longest / 10))
    if kind == "min":
        check(longest / 10 >= seconds, "%d Hz for at least %.1f s" % (hz, seconds))
    else:
        check(longest / 10 < seconds, "%d Hz for under %.1f s" % (hz, seconds))

def rms_db(x):
    if not x:
        return -200.0
    return 10 * math.log10(sum(v * v for v in x) / len(x) / (32767.0 * 32767.0) + 1e-20)

def cmd_edges(mp3, hz, want):
    rate, chans = decode(mp3)
    x = chans[0]
    step = rate // 10
    # The tone: stretches of at least a second (speech can have a little of hz in it)
    hits = [t for t in range(0, len(x) - step, step) if goertzel_db(x[t:t + step], rate, hz) > -40]
    on, run = [], []
    for t in hits:
        if run and t != run[-1] + step:
            if len(run) >= 10:
                on += run
            run = []
        run.append(t)
    if len(run) >= 10:
        on += run
    if not on:
        check(False, "the %d Hz tone is in the stream" % hz)
        return
    margin = 3 * step
    before = [rms_db(x[t:t + step]) for t in range(0, max(0, on[0] - margin), step)]
    after = [rms_db(x[t:t + step]) for t in range(on[-1] + step + margin, len(x) - step, step)]
    b, a = max(before or [-200.0]), max(after or [-200.0])
    print("%s: tone from %.1f s to %.1f s; loudest before %.1f dBFS (%.1f s of it), after %.1f dBFS (%.1f s)" %
        (mp3, on[0] / rate, (on[-1] + step) / rate, b, len(before) / 10, a, len(after) / 10))
    check(len(before) >= 20 and len(after) >= 20, "at least 2 s before and after the tone")
    if want == "quiet":
        check(b < -50 and a < -50, "silence before and after the tone")
    else:
        check(b > -40 and a > -40, "something before and after the tone")

def main():
    a = sys.argv
    if len(a) >= 5 and a[1] == "edges":
        cmd_edges(a[2], int(a[3]), a[4])
    elif len(a) >= 6 and a[1] == "run":
        cmd_run(a[2], int(a[3]), a[4], float(a[5]))
    elif len(a) >= 6 and a[1] == "header":
        cmd_header(a[2], int(a[3]), int(a[4]), int(a[5]))
    elif len(a) >= 5 and a[1] == "tones":
        # Options: "peak" (check the limiter), "pos=1,0,-0.5" (where each call should be,
        # -1 left to 1 right, instead of the usual order)
        opts = a[5:]
        pos = next(([float(x) for x in o[4:].split(",")] for o in opts if o.startswith("pos=")), None)
        cmd_tones(a[2], a[3], [float(x) for x in a[4].split(",")], "peak" in opts, pos)
    else:
        print(__doc__)
        return 2
    print("PASS" if not failed else "FAIL")
    return 1 if failed else 0

sys.exit(main())
