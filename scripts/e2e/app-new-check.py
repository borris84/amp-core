# Waits for the NEW of an app call and checks what ASL3's [allstar-public] dialplan needs: 
# CALLED_NUMBER "s" (it has no other extension) and the node in CALLING_NUMBER.
#
#   app-new-check.py <port> <node>
import socket, sys

s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("127.0.0.1", int(sys.argv[1])))
s.settimeout(20)
while True:
    p = s.recv(4096)
    # A full frame of type IAX with the subclass NEW (not a POKE, for example)
    if len(p) > 12 and p[0] & 0x80 and p[10] == 6 and p[11] == 1:
        break
ies, i = {}, 12
while i + 2 <= len(p):
    ies[p[i]] = p[i + 2:i + 2 + p[i + 1]]
    i += 2 + p[i + 1]
called, calling, user = (ies.get(n, b"").decode() for n in (1, 2, 6))
print("  called %r, calling %r, user %r" % (called, calling, user))
sys.exit(not (called == "s" and calling == sys.argv[2] and user == "allstar-public"))
