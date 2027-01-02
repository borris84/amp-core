#!/bin/bash
# Runs the end-to-end tests in Docker. See README.md.
#
#   run.sh [--build-only] [-j N] [suite ...]
#
# -j N runs N suites at a time (default: E2E_JOBS, or 8). Each suite has its own
# container and network, so they don't get in each other's way. The longest ones
# start first; each suite's output is printed when it ends.
#
# Suites: unit check poke textack parrotlist connectlog aprs vnak codecs auth app-greeting caltone echo listen opus-fec stream stats control tones summary summary-sounds summary-silence summary-levels archive channels trim emphasis denoise silence jitter messages playback links linklist loops trunks multinode hubcodec utf8 lists rxtimeout bridging broadcast private privatehost speech load iaxusers echolink echolink-levels usrp server server-echolink server-ami central  (default: all)
#
# Environment:
#   PARROT_DIR  asl-parrot checkout    (default: two levels above amp-core's parent)
#   HUB_DIR     amp-hub checkout       (default: ../amp-hub next to PARROT_DIR)
#   SERVER_DIR  amp-server checkout    (default: ../amp-server next to PARROT_DIR, optional)
#   CENTRAL_DIR amp-central checkout   (default: ../amp-central next to PARROT_DIR, optional)
#   E2E_PLATFORM  docker --platform value (default: the host's)
set -eu
HERE="$(cd "$(dirname "$0")" && pwd)"
CORE="$(cd "$HERE/../.." && pwd)"
PARROT_DIR="${PARROT_DIR:-$(cd "$CORE/.." && pwd)}"
HUB_DIR="${HUB_DIR:-$(cd "$PARROT_DIR/../amp-hub" && pwd)}"
# amp-server is optional (its suite and build are skipped when it isn't there)
SERVER_DIR="${SERVER_DIR:-$(cd "$PARROT_DIR/../amp-server" 2>/dev/null && pwd || true)}"
# amp-central is optional too (its suite is skipped when it isn't there)
CENTRAL_DIR="${CENTRAL_DIR:-$(cd "$PARROT_DIR/../amp-central" 2>/dev/null && pwd || true)}"
IMAGE=amp-e2e
VOLUME=amp-e2e-work
PLATFORM=()
[ -n "${E2E_PLATFORM:-}" ] && PLATFORM=(--platform "$E2E_PLATFORM")

BUILD_ONLY=0
JOBS=${E2E_JOBS:-8}
while [ $# -gt 0 ]; do
    case "$1" in
        --build-only) BUILD_ONLY=1; shift ;;
        -j) JOBS=$2; shift 2 ;;
        -j*) JOBS=${1#-j}; shift ;;
        *) break ;;
    esac
done
SUITES=("$@")
if [ ${#SUITES[@]} -eq 0 ]; then
    SUITES=(unit nettest check parrot-tail languages translations codecs auth app-greeting caltone echo poke textack parrotlist hub-archive dtmfmute noise noiseblock connectlog aprs listen opus-fec stream stats control tones summary summary-sounds summary-silence summary-levels archive channels trim emphasis denoise silence jitter messages playback links linklist loops trunks multinode hubcodec utf8 lists rxtimeout bridging broadcast private privatehost speech load iaxusers echolink echolink-levels usrp vnak)
    [ -n "$SERVER_DIR" ] && SUITES+=(server server-echolink server-ami server-links)
    [ -n "$CENTRAL_DIR" ] && SUITES+=(central)
fi

MOUNTS=(-v "$HUB_DIR":/hub:ro -v "$PARROT_DIR":/parrot:ro -v "$CORE":/core:ro -v "$HERE":/e2e:ro -v "$VOLUME":/work)
[ -n "$SERVER_DIR" ] && MOUNTS+=(-v "$SERVER_DIR":/server:ro)
[ -n "$CENTRAL_DIR" ] && MOUNTS+=(-v "$CENTRAL_DIR":/central:ro)

docker build -q ${PLATFORM[@]+"${PLATFORM[@]}"} -t $IMAGE "$HERE" >/dev/null

echo "=== Building (needs the network the first time, for libpiper)"
docker run --rm ${PLATFORM[@]+"${PLATFORM[@]}"} "${MOUNTS[@]}" $IMAGE bash /e2e/build.sh
[ $BUILD_ONLY -eq 1 ] && exit 0

# Longest first, so that the last one to start isn't a long one
ORDER="summary summary-sounds summary-silence summary-levels textack load iaxusers listen tones archive codecs stats trunks central multinode hubcodec utf8 lists rxtimeout dtmfmute noise noiseblock aprs bridging broadcast private privatehost speech echolink echolink-levels usrp server-echolink server-ami opus-fec stream trim emphasis denoise silence jitter messages channels links linklist loops control auth server playback app-greeting caltone echo parrot-tail translations languages nettest check parrotlist connectlog vnak poke unit"
rank() { local i=0; for o in $ORDER; do [ "$o" = "$1" ] && { echo $i; return; }; i=$((i + 1)); done; echo 99; }
SORTED=()
for s in $(for s in "${SUITES[@]}"; do echo "$(rank $s) $s"; done | sort -n | awk '{print $2}'); do SORTED+=("$s"); done

OUT=$(mktemp -d)
TAG="amp-e2e-$$"
cleanup() {
    for s in "${SORTED[@]}"; do docker kill "$TAG-$s" >/dev/null 2>&1; done
    rm -rf "$OUT"
}
trap 'echo; echo "Stopping..."; cleanup; exit 130' INT TERM

# The tests run without a network, so nothing they do can reach the outside
run_one() {
    local s=$1 t0=$(date +%s)
    local r=0
    # (a failing suite must not stop this, so not a plain command under set -e)
    local caps=()
    # (it puts the DNS server's address on its own loopback)
    [ "$s" = privatehost ] && caps=(--cap-add NET_ADMIN)
    docker run --rm --name "$TAG-$s" --network none ${caps[@]+"${caps[@]}"} ${PLATFORM[@]+"${PLATFORM[@]}"} "${MOUNTS[@]}" \
        $IMAGE bash "/e2e/suite-$s.sh" > "$OUT/$s.log" 2>&1 || r=$?
    echo $r > "$OUT/$s.rc"
    echo $(( $(date +%s) - t0 )) > "$OUT/$s.sec"
}

START=$(date +%s)
echo "=== Running ${#SORTED[@]} suite(s), $JOBS at a time"
PIDS=()
NAMES=()
next=0
rc=0
RESULTS=""
while [ $next -lt ${#SORTED[@]} ] || [ ${#PIDS[@]} -gt 0 ]; do
    while [ ${#PIDS[@]} -lt $JOBS ] && [ $next -lt ${#SORTED[@]} ]; do
        run_one "${SORTED[$next]}" &
        PIDS+=($!)
        NAMES+=("${SORTED[$next]}")
        next=$((next + 1))
    done
    sleep 1
    KP=()
    KN=()
    for i in "${!PIDS[@]}"; do
        if kill -0 "${PIDS[$i]}" 2>/dev/null; then
            KP+=("${PIDS[$i]}")
            KN+=("${NAMES[$i]}")
            continue
        fi
        wait "${PIDS[$i]}" 2>/dev/null || true
        s=${NAMES[$i]}
        echo
        echo "=== Suite: $s ($(cat "$OUT/$s.sec") s)"
        cat "$OUT/$s.log"
        if [ "$(cat "$OUT/$s.rc")" != "0" ]; then
            echo "*** Suite $s FAILED"
            rc=1
            RESULTS="$RESULTS$(printf '  %-14s %4s s  FAILED' "$s" "$(cat "$OUT/$s.sec")")\n"
        else
            RESULTS="$RESULTS$(printf '  %-14s %4s s  ok' "$s" "$(cat "$OUT/$s.sec")")\n"
        fi
    done
    PIDS=(${KP[@]+"${KP[@]}"})
    NAMES=(${KN[@]+"${KN[@]}"})
done
rm -rf "$OUT"
echo
echo "=== Results ($(( $(date +%s) - START )) s in all)"
printf "$RESULTS"
[ $rc -eq 0 ] && echo "ALL SUITES PASSED" || echo "SOME SUITES FAILED"
exit $rc
