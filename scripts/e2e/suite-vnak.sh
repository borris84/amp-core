#!/bin/bash
# A gap in a caller's sequence numbers (a lost numbered frame): the hub and the
# parrot ask for the missing frame with one VNAK, not one for every frame that
# comes after it, ask again only while the gap lasts, and carry on once it is
# filled (see vnak-client.py).
. /e2e/common.sh
for prog in hub parrot; do
    if [ $prog = hub ]; then BIN=$HUB; PORT=4569; else BIN=$PARROT; PORT=4570; fi
    start_node $BIN AMP_IAX_PORT=$PORT AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
    got=$(python3 /e2e/vnak-client.py $PORT 999999 2>&1 | tail -1)
    want="burst=1 repeat=1 after=0 pong=yes"
    if [ "$got" = "$want" ]; then echo "  ok   $prog: $got"; else echo "  FAIL $prog: $got (want $want)"; fail; fi
done
finish
