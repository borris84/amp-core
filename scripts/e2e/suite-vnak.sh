#!/bin/bash
# A gap in a caller's sequence numbers (a lost numbered frame): the hub and the
# parrot ask for the missing frame with one VNAK, not one for every frame that
# comes after it, ask again only while the gap lasts, and carry on once it is
# filled (see vnak-client.py). And the other way: a storm of VNAKs is answered once.
. /e2e/common.sh
for prog in hub parrot; do
    if [ $prog = hub ]; then BIN=$HUB; PORT=4569; else BIN=$PARROT; PORT=4570; fi
    start_node $BIN AMP_IAX_PORT=$PORT AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
    got=$(python3 /e2e/vnak-client.py $PORT 999999 2>&1 | tail -1)
    want="burst=1 repeat=1 after=0 pong=yes"
    if [ "$got" = "$want" ]; then echo "  ok   $prog: $got"; else echo "  FAIL $prog: $got (want $want)"; fail; fi
done

# A peer that asks for the same frame many times at once is answered once (a hub
# used to resend everything for each, tens of thousands of packets a second)
start_node $HUB AMP_IAX_PORT=4569 AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
got=$(python3 /e2e/vnak-client.py 4569 999999 storm 2>&1 | tail -1)
echo "  $got"
python3 - "$got" <<'PY' || fail
import sys
v = dict(kv.split("=") for kv in sys.argv[1].split()[1:]) if sys.argv[1].startswith("storm ") else {}
w, r = int(v.get("waiting", 0)), int(v.get("resent", -1))
ok = w >= 1 and 1 <= r <= 3 * w
print(("  ok   " if ok else "  FAIL ") + "100 VNAKs: %d frame(s) resent for %d waiting" % (r, w))
sys.exit(not ok)
PY
grep -E "VNAK from" $LOG/node.log | tail -2 | cut -c1-120
finish
