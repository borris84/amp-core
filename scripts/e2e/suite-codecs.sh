#!/bin/bash
# Two calls into the hub with each CODEC, with and without lost frames.
# Checks the negotiated CODEC, the level, and (48K CODECs) 15 kHz.
. /e2e/common.sh
export AMP_IAX_PORT=4569 AMP_CODEC_G722=ON AMP_CODEC_OPUS=ON AMP_CODEC_SLIN48=ON
start_node $HUB
T="iax:radio@127.0.0.1:4569/999999,none"
run() {  # codec dropEvery signal
    echo "---- $1 loss 1/$2 $3"
    $CALL "$T" $1 $2 6 $3 > $LOG/ct.log 2>&1
    local rc=$?
    sed -n '/^-----/,$p' $LOG/ct.log | grep -E "^(Requested|A sent|B frames|1 kHz|15 kHz|Voice|Waveform|Weakest|FAIL|PASS)"
    [ $rc -eq 0 ] || fail
    sleep 2
}
for c in ulaw slin16 g722 opus slin48; do run $c 0 tones; done
# Lost frames: speech-like for everything (this is what matters), steady tones
# for the PLC CODECs. A steady tone is NOT used with Opus: libopus's own 
# concealment dips a steady tone by up to 17 dB, which speech doesn't show.
for c in slin16 g722 opus slin48; do run $c 10 voice; done
for c in slin16 slin48; do run $c 10 tones; done
finish
