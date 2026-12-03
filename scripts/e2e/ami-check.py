#!/usr/bin/env python3
"""Talks to the hub's AMI the way allmon3 does (suite-links.sh).

  ami-check.py <host> <port> <node> <linked node>

The same messages as allmon3's ami_conn/ami_parser (including the space before
ActionID, and reading until the buffer ends with a blank line), and its parsing of
XStat (Conn: lines split from the right, LinkedNodes modes, Var: lines) and SawStat.
"""
import re
import socket
import sys
import uuid

host, port, node, linked = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4]
failed = False

def check(ok, msg):
    global failed
    print(("  ok   " if ok else "  FAIL ") + msg)
    if not ok:
        failed = True

class Conn:
    def __init__(self):
        self.s = socket.create_connection((host, port), timeout=5)
        self.banner = self.s.recv(1024).decode()
    def cmd(self, cmd):
        cmd += " ActionID: %s\r\n\r\n" % uuid.uuid4()
        self.s.sendall(cmd.encode())
        resp = ""
        while True:
            part = self.s.recv(1024)
            if part == b"":
                raise BrokenPipeError("other side went away")
            resp += part.decode()
            if resp[-4:] == "\r\n\r\n":
                return resp
    def asl_cmd(self, cmdstr):
        r = self.cmd(f"ACTION: COMMAND\r\nCOMMAND: {cmdstr}\r\n")
        if re.match(r"^Response\:\s+Error\s", r):
            o = re.search(r"^.*Output:\s+(.*)", r, re.MULTILINE)
            return "ERR: " + (o.group(1) if o else "")
        if re.match(r"^Response\:\s+Success\s", r):
            out = "OK:\r\n"
            for l in re.split("\r\n", r):
                if re.match(r"^Output:\s", l):
                    out += re.search(r"^Output:\s(.*)$", l).group(1) + "\r\n"
            return out
        return "ERR: command output responded with something I didn't understand"
    def login(self, user, secret):
        return self.cmd("ACTION: LOGIN\r\nUSERNAME: %s\r\nSECRET: %s\r\nEVENTS: 0\r\n" % (user, secret))

def xstat(c):
    r = c.cmd(f"ACTION: RptStatus\r\nCOMMAND: XStat\r\nNODE: {node}\r\n")
    conns, vars_ = {}, {}
    for l in re.split(r'[\n\r]+', r):
        if re.match("^Conn", l):
            ce = l.replace("Conn: ", "").rsplit(maxsplit=6)
            if len(ce) == 6:
                conns[ce[0].strip()] = {"IP": ce[2], "DIR": ce[3], "CTIME": ce[4], "CSTATE": ce[5]}
            elif len(ce) == 5:
                conns[ce[0].strip()] = {"IP": None, "DIR": ce[2], "CTIME": ce[3], "CSTATE": ce[4]}
            else:
                raise Exception("parsing RptStatus XStat failed with a malformed Conn: entry")
        elif re.match(r"^LinkedNodes:", l):
            for link in l.split(","):
                link = re.sub(r"\s", "", link).replace("LinkedNodes:", "")
                m = re.search(r'^([A-Z])(\S+)', link)
                if m and m.group(2) in conns:
                    conns[m.group(2)]["MODE"] = {"T": "Transceive", "R": "Monitor", "C": "Connecting"}.get(m.group(1), "Unknown")
        elif re.match(r"^Var:\s", l):
            k, v = l[5:].split("=", 1)
            vars_[k] = v
    return r, conns, vars_

def sawstat(c):
    r = c.cmd(f"ACTION: RptStatus\r\nCOMMAND: SawStat\r\nNODE: {node}\r\n")
    out = {}
    for l in re.split(r'[\n\r]+', r):
        if re.match("^Conn", l):
            ce = re.split(r"\s+", l)
            out[ce[1]] = {"PTT": ce[2], "SSK": ce[3], "SSU": ce[4]}
    return out

print("---- allmon3's conversation")
c = Conn()
check(re.match("^Asterisk Call Manager", c.banner) is not None, "banner: " + c.banner.strip())
r = c.login("allmon", "s3cret")
check(re.compile('Response: Success\r\n', re.MULTILINE).match(r) is not None, "login")
v = c.asl_cmd("core show version")
check(v.startswith("OK:") and "Ampersand" in v, "core show version: " + v.split("\r\n")[1])
v = c.asl_cmd("core show uptime seconds")
up = re.search(r"System uptime:\s+(\d+)", v)
check(up is not None and int(up.group(1)) >= 0, "uptime %s s" % (up.group(1) if up else "?"))
raw, conns, vars_ = xstat(c)
print("  XStat Conn:", conns)
check(linked in conns, "XStat lists %s" % linked)
if linked in conns:
    e = conns[linked]
    check(e["DIR"] == "OUT" and e["CSTATE"] == "ESTABLISHED" and e.get("MODE") == "Transceive" and
          re.match(r"^\d\d:\d\d:\d\d$", e["CTIME"]) is not None, "OUT, ESTABLISHED, Transceive, HH:MM:SS")
    # (allmon3 takes the IP from the reconnects column, as it does with app_rpt)
    line = [l for l in raw.split("\r\n") if l.startswith("Conn: " + linked)][0]
    check(line.split()[2] == "127.0.0.1", "the peer address is in app_rpt's column: " + line.strip())
links = vars_.get("RPT_LINKS", "").split(",")
check(vars_.get("RPT_NUMLINKS") == links[0] and "T" + linked in links[1:],
      "Var: RPT_NUMLINKS=%s, RPT_LINKS has T%s" % (vars_.get("RPT_NUMLINKS"), linked))
ss = sawstat(c)
print("  SawStat:", ss)
check(linked in ss and ss[linked]["PTT"] == "0", "SawStat: %s not keyed" % linked)
v = c.asl_cmd(f"rpt lstats {node}")
check("ESTABLISHED" in v and linked in v, "rpt lstats")
print("---- link commands from allmon3's form")
v = c.asl_cmd(f"rpt cmd {node} ilink 2 {linked}")
check("monitor" in v, "ilink 2 (monitor): " + v.split("\r\n")[1])
raw, conns, vars_ = xstat(c)
check(conns.get(linked, {}).get("MODE") == "Monitor", "XStat shows Monitor")
v = c.asl_cmd(f"rpt cmd {node} ilink 3 {linked}")
check("transceive" in v, "ilink 3 (back to transceive): " + v.split("\r\n")[1])
v = c.asl_cmd("bogus command")
check(v.startswith("ERR:"), "an unknown command is an error: " + v.strip())
c.s.close()

print("---- users")
c = Conn()
r = c.login("allmon", "wrong")
check("Authentication failed" in r, "a wrong secret is refused")
try:
    c.s.settimeout(2)
    gone = c.s.recv(100) == b""
except Exception:
    gone = False
check(gone, "and the connection is closed")
c = Conn()
c.login("viewer", "look")
v = c.asl_cmd(f"rpt cmd {node} ilink 1 {linked}")
check("may only look" in v, "a read-only user can't change links")
raw, conns, vars_ = xstat(c)
check(linked in conns, "but can look (and the link is still up)")
c.cmd("ACTION: Logoff\r\n")

print("PASS" if not failed else "FAILED")
sys.exit(1 if failed else 0)
