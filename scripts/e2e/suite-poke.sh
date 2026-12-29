#!/bin/bash
# The answer to a POKE. Transceive (the Mac app) sends one to see whether a node can be 
# called, and only takes a PONG without anything after its header (see poke-check.py).
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0
env AMP_IAX_PORT=4569 AMP_CONTROL_SOCKET=/tmp/e2e/pk-h.sock $HUB > $LOG/pk-hub.log 2>&1 & A=$!
env AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=/tmp/e2e/pk-p.sock $PARROT > $LOG/pk-parrot.log 2>&1 & B=$!
C=
if [ -x $SERVER ]; then
    $SERVER --config /tmp/e2e/pk.json --httpport 0 --iaxport 4571 --controlsocket /tmp/e2e/pk-s.sock > $LOG/pk-server.log 2>&1 & C=$!
fi
sleep 5
for p in "hub 4569" "parrot 4570" ${C:+"server 4571"}; do
    set -- $p
    echo "---- $1"
    python3 /e2e/poke-check.py $2 || { fail; tail -5 $LOG/pk-$1.log; }
done
kill $A $B $C 2>/dev/null
finish
