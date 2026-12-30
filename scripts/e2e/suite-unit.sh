#!/bin/bash
# The unit-style tests (no hub needed).
. /e2e/common.sh
for t in resampler-test gsm-test loudness-test plc-tests bridge-in-gap-test jitter-buffer-test tick-aligner-test codec-assignment-test utf8-test speech-cache-test local-users-test audio-file-test net-test stream-test stats-counters-test node-commands-test tone-detect-test parrot-summary-test node-stats-test caller-languages-test wav-archive-test node-archive-test connect-log-test squelch-trim-test playback-test hub-control-test noise-reducer-test audio-processing-test dtmf-decoder-test dtmf-mute-test noise-detector-test dtmf-command-test signal-courtesy-test speech-service-test config-poller-test; do
    [[ $t = signal-courtesy-test || $t = dtmf-command-test || $t = speech-service-test || $t = config-poller-test ]] && [ ! -d /server ] && continue
    echo "--- $t"
    $W/bin/$t 2>&1 | grep -vE "^[^(]* I: " | tail -40
    [ ${PIPESTATUS[0]} -eq 0 ] || fail
done
finish
