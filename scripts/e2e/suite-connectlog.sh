#!/bin/bash
# The connection log (hub): 999999 and 999998 on one port, both logging to the same file.
#   - three callers connect to 999999, 1002 hangs up at 2 s, the others at 9 s
#   - 999999 links to 999998 and drops the link
#   - the file is moved away while the hub runs
. /e2e/common.sh
export AMP_HTTP_PORT=0 AMP_NET_TEST_BIND_ADDR4=0.0.0.0 TZ=EST5EDT
CLOG=/tmp/e2e/log/connectlog
RX="$W/bin/amp-rx -s /tmp/e2e/cl.sock"
rm -rf /tmp/e2e/log
printf '1001|W1AW|ARRL HQ|Newington, CT\n1002|K1XYZ|Test|Boston, MA\n' > /tmp/e2e/astdb.txt
start_node $HUB AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=/tmp/e2e/cl.sock AMP_NODE1_NUMBER=999998 \
    AMP_LINKS_FILE=/tmp/e2e/cl0.json AMP_NODE1_LINKS_FILE=/tmp/e2e/cl1.json \
    AMP_CONNECT_LOG=$CLOG AMP_ASTDB_FILE=/tmp/e2e/astdb.txt AMP_ASTDB_URL=OFF
[ -f $CLOG ] && [ ! -s $CLOG ] && echo "  ok   an empty log at the start" || { echo "  FAIL"; fail; }
STREAM_CALLERS_ALLOW_END=1 STREAM_CALLERS_SCRIPT="2:2:hangup,9:1:hangup,9:3:hangup" $W/bin/stream-callers-test 127.0.0.1:4570/999999 11 500,700,900 > $LOG/callers.log 2>&1 &
P=$!
for i in $(seq 1 100); do grep -q "All calls up" $LOG/callers.log && break; sleep 0.1; done
sleep 4
mv $CLOG $CLOG.1
$RX "rpt cmd 999999 ilink 3 iax:radio@127.0.0.1:4570/999998,NONE"
sleep 2
$RX "rpt cmd 999999 ilink 1 999998"
wait $P
sleep 3
cat $CLOG.1 $CLOG | tee $LOG/all.log
has() { local n=$(grep -cE "^[A-Z][a-z]{2} [A-Z][a-z]{2} [0-9]{2} [0-9:]{8} E[SD]T 20[0-9]{2} == $2\$" $LOG/all.log)
    [ "$n" = "$1" ] && echo "  ok   $1x $2" || { echo "  FAIL $n and not $1 of: $2"; fail; }; }
IP="\(127.0.0.1\)"
has 1 "999999 Connected AllStar 1001 <=IN== W1AW ARRL HQ Newington, CT $IP"
has 1 "999999 Connected AllStar 1002 <=IN== K1XYZ Test Boston, MA $IP"
has 1 "999999 Connected AllStar 1003 <=IN== $IP"
has 1 "999999 Disconnected AllStar 1001 =v= W1AW ARRL HQ Newington, CT $IP"
has 1 "999999 Disconnected AllStar 1002 =v= K1XYZ Test Boston, MA $IP"
has 1 "999999 Disconnected AllStar 1003 =v= $IP"
has 1 "999999 Connected AllStar 999998 =OUT=> $IP"
has 1 "999998 Connected AllStar 999999 <=IN== $IP"
has 1 "999999 Disconnected AllStar 999998 =v= $IP"
has 1 "999998 Disconnected AllStar 999999 =v= $IP"
[ $(wc -l < $LOG/all.log) = 10 ] && echo "  ok   nothing else" || { echo "  FAIL"; fail; }
grep -q "1002 =v=" $CLOG.1 && grep -q 999998 $CLOG && ! grep -q 999998 $CLOG.1 && echo "  ok   a new file after the old one was moved" || { echo "  FAIL"; fail; }
stop_node
echo "==== A path that can't be written"
start_node $HUB AMP_IAX_PORT=4570 AMP_CONTROL_SOCKET=/tmp/e2e/cl.sock AMP_CONNECT_LOG=/proc/no/connectlog AMP_ASTDB_URL=OFF
grep -q "Can't write to /proc/no/connectlog" $LOG/node.log && $RX "rpt stats 999999" | grep -q "NODE 999999" && 
    echo "  ok   it says so, and the hub runs" || { echo "  FAIL"; tail -5 $LOG/node.log; fail; }
finish
