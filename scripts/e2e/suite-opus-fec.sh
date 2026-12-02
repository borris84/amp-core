#!/bin/bash
# Opus through the hub with lost frames, with and without the FEC branch (the
# second hub is built with -DAMP_DISABLE_OPUS_FEC). The signal is speech-like,
# because Opus only adds FEC data to speech-like packets. "bad frames" are 20 ms
# frames that are less than 3 dB SNR against the original: Opus doesn't match a
# synthetic waveform closely even with no loss, so the point is the difference.
. /e2e/common.sh
export AMP_IAX_PORT=4569 AMP_CODEC_OPUS=ON AMP_CODEC_SLIN48=ON
T="iax:radio@127.0.0.1:4569/999999,none"
bad() {  # prints the bad frame count for $1 loss 1/$2
    $CALL "$T" opus $1 10 voice > $LOG/ct.log 2>&1
    grep -E "^Waveform" $LOG/ct.log | sed 's/Waveform vs original (offset [0-9]* samples): //' >&2
    grep -oE "frames under 3 dB: [0-9]+" $LOG/ct.log | grep -oE "[0-9]+$"
    sleep 2
}
declare -A N
for variant in nofec fec; do
    if [ $variant = fec ]; then BIN=$HUB; else BIN=$W/hub-build-nofec/amp-hub; fi
    echo "=== hub $variant"
    start_node $BIN
    for loss in 0 10 5; do
        printf "loss 1/%-2s " $loss
        N[$variant,$loss]=$(bad $loss)
    done
done
echo "bad frames at loss 1/10: no FEC ${N[nofec,10]}, FEC ${N[fec,10]} (no loss: ${N[fec,0]})"
echo "bad frames at loss 1/5:  no FEC ${N[nofec,5]}, FEC ${N[fec,5]}"
[ "${N[fec,10]}" -le "${N[nofec,10]}" ] || { echo "FAIL: FEC is worse at 1/10"; fail; }
[ $((${N[fec,5]} + 20)) -lt "${N[nofec,5]}" ] || { echo "FAIL: FEC doesn't help at 1/5"; fail; }
finish
