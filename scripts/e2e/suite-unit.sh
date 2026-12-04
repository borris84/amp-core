#!/bin/bash
# The unit-style tests (no hub needed).
. /e2e/common.sh
for t in gsm-test loudness-test plc-tests codec-assignment-test audio-file-test net-test stream-test stats-counters-test node-commands-test tone-detect-test parrot-summary-test wav-archive-test node-archive-test squelch-trim-test playback-test hub-control-test; do
    echo "--- $t"
    $W/bin/$t 2>&1 | tail -3
    [ ${PIPESTATUS[0]} -eq 0 ] || fail
done
finish
