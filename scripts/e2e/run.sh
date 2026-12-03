#!/bin/bash
# Runs the end-to-end tests in Docker. See README.md.
#
#   run.sh [--build-only] [suite ...]
#
# Suites: unit codecs auth app-greeting listen opus-fec stream stats control tones summary archive channels trim playback links server  (default: all)
#
# Environment:
#   PARROT_DIR  asl-parrot checkout    (default: two levels above amp-core's parent)
#   HUB_DIR     amp-hub checkout       (default: ../amp-hub next to PARROT_DIR)
#   SERVER_DIR  amp-server checkout    (default: ../amp-server next to PARROT_DIR, optional)
#   E2E_PLATFORM  docker --platform value (default: the host's)
set -eu
HERE="$(cd "$(dirname "$0")" && pwd)"
CORE="$(cd "$HERE/../.." && pwd)"
PARROT_DIR="${PARROT_DIR:-$(cd "$CORE/.." && pwd)}"
HUB_DIR="${HUB_DIR:-$(cd "$PARROT_DIR/../amp-hub" && pwd)}"
# amp-server is optional (its suite and build are skipped when it isn't there)
SERVER_DIR="${SERVER_DIR:-$(cd "$PARROT_DIR/../amp-server" 2>/dev/null && pwd || true)}"
IMAGE=amp-e2e
VOLUME=amp-e2e-work
PLATFORM=()
[ -n "${E2E_PLATFORM:-}" ] && PLATFORM=(--platform "$E2E_PLATFORM")

BUILD_ONLY=0
if [ "${1:-}" = "--build-only" ]; then BUILD_ONLY=1; shift; fi
SUITES=("$@")
if [ ${#SUITES[@]} -eq 0 ]; then
    SUITES=(unit codecs auth app-greeting listen opus-fec stream stats control tones summary archive channels trim playback links)
    [ -n "$SERVER_DIR" ] && SUITES+=(server)
fi

MOUNTS=(-v "$HUB_DIR":/hub:ro -v "$PARROT_DIR":/parrot:ro -v "$CORE":/core:ro -v "$HERE":/e2e:ro -v "$VOLUME":/work)
[ -n "$SERVER_DIR" ] && MOUNTS+=(-v "$SERVER_DIR":/server:ro)

docker build -q ${PLATFORM[@]+"${PLATFORM[@]}"} -t $IMAGE "$HERE" >/dev/null

echo "=== Building (needs the network the first time, for libpiper)"
docker run --rm ${PLATFORM[@]+"${PLATFORM[@]}"} "${MOUNTS[@]}" $IMAGE bash /e2e/build.sh
[ $BUILD_ONLY -eq 1 ] && exit 0

# The tests run without a network, so nothing they do can reach the outside
rc=0
for s in "${SUITES[@]}"; do
    echo
    echo "=== Suite: $s"
    if ! docker run --rm --network none ${PLATFORM[@]+"${PLATFORM[@]}"} "${MOUNTS[@]}" $IMAGE bash "/e2e/suite-$s.sh"; then
        echo "*** Suite $s FAILED"
        rc=1
    fi
done
echo
[ $rc -eq 0 ] && echo "ALL SUITES PASSED" || echo "SOME SUITES FAILED"
exit $rc
