#!/bin/bash
# Private nodes at a host name, and with another number in their URI than their own
# (51018=radio@host/151018,NONE, as in rpt.conf). The container has the address of the
# DNS server that the hub asks on its loopback (run.sh lets this suite add it).
#   A (4570, 999999)  has 51018 in its private node table
#   B (4571, 151018)  what the URI of 51018 asks for
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0 AMP_LOOP_CHECK=OFF
SA=/tmp/e2e/ph-a.sock
SB=/tmp/e2e/ph-b.sock
RA="$W/bin/amp-rx -s $SA"
RB="$W/bin/amp-rx -s $SB"
DNS_ADDR=208.67.222.222
rm -f /tmp/e2e/ph-*.json
python3 - $DNS_ADDR <<'PY' || { echo "  FAIL can't add the DNS address"; exit 1; }
import fcntl, socket, struct, sys
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
def ifreq(addr):
    return struct.pack("16sH2s4s8s", b"lo:1", socket.AF_INET, b"", socket.inet_aton(addr), b"")
fcntl.ioctl(s, 0x8916, ifreq(sys.argv[1]))          # SIOCSIFADDR
fcntl.ioctl(s, 0x891c, ifreq("255.255.255.255"))    # SIOCSIFNETMASK
PY
python3 /e2e/dns-stub.py $DNS_ADDR > $LOG/dns.log 2>&1 &
DNS_PID=$!
# Writes down what a call asks for (it never answers)
python3 -u - > $LOG/new.log 2>&1 <<'PY' &
import socket
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("127.0.0.1", 4572))
while True:
    b = s.recv(2048)
    if len(b) < 12 or b[10:12] != b"\x06\x01":
        continue
    p, ie = 12, {}
    while p + 2 <= len(b):
        ie[b[p]] = b[p + 2:p + 2 + b[p + 1]]
        p += 2 + b[p + 1]
    print("NEW called=%s user=%s from=%s" % tuple(ie.get(i, b"").decode() for i in (1, 6, 2)))
PY
NEW_PID=$!

env AMP_IAX_PORT=4571 AMP_NODE0_NUMBER=151018 AMP_CONTROL_SOCKET=$SB \
    AMP_LINKS_FILE=/tmp/e2e/ph-links-b.json AMP_PRIVATE_NODES_FILE=/tmp/e2e/ph-priv-b.json \
    $HUB > $LOG/hub-b.log 2>&1 &
B_PID=$!
start_node $HUB AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=$SA AMP_LINKS_FILE=/tmp/e2e/ph-links.json \
    AMP_PRIVATE_NODES_FILE=/tmp/e2e/ph-priv.json

ok() { echo "  ok   $1"; }
bad() { echo "  FAIL $1"; $RA calls; fail; }
wait_for() { local i=$(($1 * 5)); shift; while [ $i -gt 0 ]; do "$@" && return 0; sleep 0.2; i=$((i - 1)); done; return 1; }
up() { $RA calls | grep "^51018 " | grep -vq connecting; }
gone() { ! $RA calls | grep -qE "^1?51018 "; }
b_has_a() { $RB calls | grep -q "^999999 "; }
b_empty() { ! b_has_a; }

echo "==== ilink 3: linked, as 51018"
$RA "private put 51018 radio@hubb.test.example:4571/151018,NONE"
$RA "rpt cmd 999999 ilink 3 51018"
wait_for 8 up && ok "A has 51018" || bad "no link"
wait_for 5 b_has_a && ok "B (151018) has 999999" || bad "B hasn't"
$RA calls | grep -q "^151018" && bad "it shows as 151018" || ok "151018 isn't shown"
$RA "rpt nodes 999999" | grep -q "T51018" && ok "T51018 in rpt nodes" || bad "$($RA 'rpt nodes 999999')"
$RA "rpt cmd 999999 ilink 3 51018" | grep -q "already connected" && ok "a second ilink 3 says so" || bad "dialed again"
$RA "rpt cmd 999999 ilink 1 51018"
wait_for 8 gone && wait_for 8 b_empty && ok "ilink 1 51018 disconnects it" || bad "still linked"

echo "==== ilink 2: a monitor link"
$RA "rpt cmd 999999 ilink 2 51018"
wait_for 8 up && grep -q "Link: 51018 is a monitor link" $LOG/node.log && ok "monitor" || bad "not a monitor link"
$RA "rpt cmd 999999 ilink 1 51018" > /dev/null
wait_for 8 gone && wait_for 8 b_empty || bad "still linked"

echo "==== ilink 13: a permanent link, dialed once"
N0=$(grep -c "Link: dialing 51018" $LOG/node.log)
$RA "rpt cmd 999999 ilink 13 51018"
wait_for 8 up && ok "linked" || bad "no link"
sleep 17
N=$(($(grep -c "Link: dialing 51018" $LOG/node.log) - N0))
[ $N -eq 1 ] && ok "not dialed again while it is up" || bad "dialed $N times"
$RA links | grep -q "51018 .*connected" && ok "shown as connected in links" || { $RA links; bad "not shown"; }
$RA "rpt cmd 999999 ilink 11 51018" > /dev/null
wait_for 8 gone && wait_for 8 b_empty && ok "ilink 11 takes it away" || bad "still linked"

echo "==== A name that only this computer knows (/etc/hosts)"
echo "127.0.0.1 hubb.only.local" >> /etc/hosts
$RA "private put 51018 radio@hubb.only.local:4571/151018,NONE"
sleep 2
$RA "rpt cmd 999999 ilink 3 51018" > /dev/null
wait_for 8 up && grep -q "No DNS answer for hubb.only.local" $LOG/node.log && ok "linked" || bad "no link"
$RA "rpt cmd 999999 ilink 1 51018" > /dev/null
wait_for 8 gone && wait_for 8 b_empty || bad "still linked"

echo "==== A name that nothing knows: the call fails, and the next one works"
$RA "private put 51018 radio@nowhere.invalid:4571/151018,NONE"
sleep 2
$RA "rpt cmd 999999 ilink 3 51018" > /dev/null
wait_for 5 grep -q "Can't find the address of nowhere.invalid" $LOG/node.log && ok "says so in the log" || bad "nothing in the log"
wait_for 5 grep -q "Call 999999->51018 failed: DNS lookup error" $LOG/node.log && ok "the call failed" || bad "it didn't fail"
$RA "private put 51018 radio@127.0.0.1:4571/151018,NONE"
$RA "rpt cmd 999999 ilink 3 51018" > /dev/null
wait_for 8 up && ok "linked at a plain address" || bad "no link"

echo "==== What is asked for: the URI's user and number, at the host's address"
$RA "rpt cmd 999999 ilink 1 51018" > /dev/null
wait_for 8 gone && wait_for 8 b_empty || bad "still linked"
$RA "private put 51018 radio-internal@srv.test.example:4572/151018,NONE"
$RA "rpt cmd 999999 ilink 3 51018"
wait_for 5 grep -q "NEW called=151018 user=radio-internal from=999999" $LOG/new.log \
    && ok "151018, as radio-internal, from 999999" || bad "$(cat $LOG/new.log)"
grep -q "dns srv.test.example type 1 rcode 0" $LOG/dns.log && ok "the host was looked up" || bad "no lookup"

grep -q "(0.0.0.0:" $LOG/node.log && bad "a call went to 0.0.0.0" || ok "nothing was sent to 0.0.0.0"
kill $B_PID $NEW_PID $DNS_PID 2>/dev/null
finish
