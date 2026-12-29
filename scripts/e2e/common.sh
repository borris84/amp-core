# Shared by the suites (runs in the container).
W=/work
HUB=$W/hub-build/amp-hub
PARROT=$W/parrot-build/asl-parrot
SERVER=$W/server-build/amp-server
CALL=$W/bin/call-test
LISTEN=$W/bin/parrot-listen-test
export LD_LIBRARY_PATH=$W/hub-build/libpiper:$W/hub-build/libpiper/lib
export AMP_PIPER_DIR=$W/hub-build/libpiper-etc
export AMP_NODE0_NUMBER=999999 AMP_NODE0_PASSWORD=xxx AMP_IAX_PROTO=IPV4 AMP_IAX_AUTHMODE=OPEN
# The parrot requires these. Nothing listens on port 9 (the tests are offline).
export AMP_ASL_REG_URL=http://127.0.0.1:9/ AMP_ASL_STAT_URL=http://127.0.0.1:9/
export AMP_KANTI=$W/server-build/amp-server-kanti AMP_TGSB=$W/server-build/amp-server-tgsb AMP_TGSB_PACKS=$W/server/TGSpeechBox/packs
LOG=/tmp/e2e
mkdir -p $LOG
FAILS=0
NODE_PID=""

# (says where it was called from, for the failures that print nothing else)
fail() { FAILS=$((FAILS + 1)); echo "  (a failure at line ${BASH_LINENO[0]})"; }

# start_node <binary> [VAR=value ...]: (re)starts the hub or parrot
start_node() {
    local bin=$1; shift
    stop_node
    env "$@" $bin > $LOG/node.log 2>&1 &
    NODE_PID=$!
    sleep 3
}
stop_node() {
    [ -n "$NODE_PID" ] && kill $NODE_PID 2>/dev/null
    NODE_PID=""
    sleep 1
}
# A node that crashed leaves its backtrace in its log
crash_report() {
    grep -q "Error: signal" $LOG/node.log 2>/dev/null && { echo "---- the node crashed:"; sed -n '/Error: signal/,$p' $LOG/node.log | head -30; }
}
# finish: prints the result and exits
finish() {
    crash_report
    stop_node
    [ -n "${STUB_PID:-}" ] && kill $STUB_PID 2>/dev/null
    if [ $FAILS -eq 0 ]; then echo "suite ok"; exit 0; fi
    echo "suite: $FAILS failure(s)"; exit 1
}
start_appauth_stub() {
    python3 /e2e/appauth-stub.py &
    STUB_PID=$!
    sleep 1
}
