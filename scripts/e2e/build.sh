#!/bin/bash
# Runs in the container: builds amp-hub, asl-parrot and the test programs from
# the checkouts mounted at /hub, /parrot and /core. Builds are kept in the
# /work volume so reruns are incremental.
#
# amp-core is taken from /core (the working tree under test), not from the 
# submodule copies in the hub and parrot.
set -u
W=/work
mkdir -p $W/bin
SYNC="rsync -a --delete --exclude=.git --exclude=.DS_Store"

echo "--- sources"
$SYNC /hub/ $W/hub/
$SYNC /parrot/ $W/parrot/
[ -d /server ] && $SYNC /server/ $W/server/
for d in $W/hub/amp-core $W/parrot/amp-core $( [ -d /server ] && echo $W/server/amp-core ); do
    $SYNC /core/src/ $d/src/
    $SYNC /core/include/ $d/include/
    # (the web pages are built into the programs)
    $SYNC /core/www/ $d/www/
done

build() {  # name dir builddir target [extra cmake args]
    local name=$1 dir=$2 bdir=$3 target=$4; shift 4
    cmake -S $dir -B $bdir -DCMAKE_BUILD_TYPE=RelWithDebInfo "$@" >$W/$name-cmake.log 2>&1 \
      && cmake --build $bdir --target $target -j"$(nproc)" >$W/$name-build.log 2>&1
    local rc=$?
    echo "$name build rc=$rc"
    [ $rc -ne 0 ] && { grep -E "error|Error" $W/$name-cmake.log $W/$name-build.log | head -20; exit 1; }
}
build hub $W/hub $W/hub-build "amp-hub piper_voice"
build parrot $W/parrot $W/parrot-build asl-parrot
[ -d /server ] && build server $W/server $W/server-build "amp-server amp-server-rx amp-server-tgsb amp-server-kanti"
# A hub without the Opus FEC branch, for the opus-fec suite
build hub-nofec $W/hub $W/hub-build-nofec amp-hub -DCMAKE_CXX_FLAGS=-DAMP_DISABLE_OPUS_FEC

echo "--- test programs"
cd $W/hub
C=amp-core/src
K=kc1fsz-tools-cpp/src
mkdir -p $W/cobj
for f in kc1fsz-tools-cpp/src/md5/md5c.c ed25519/src/*.c g726-codec/src/g711.c g726-codec/src/g72x.c \
         g726-codec/src/g726_32.c libg722/g722_encode.c libg722/g722_decode.c; do
    gcc -O2 -c -Ikc1fsz-tools-cpp/include -Ig726-codec/src -Ilibg722 -Ied25519/src \
        -o $W/cobj/$(echo $f | tr / _).o $f || { echo "C compile failed: $f"; exit 1; }
done
INC="-I$C -Iamp-core/include -Ikc1fsz-tools-cpp/include -Iitu-g711-codec/src -Icmsis-dsp-mock/include \
     -Ied25519/src -Ig726-codec/src -Ilibg722 -Ijson/include"
CMSIS="cmsis-dsp-mock/src/main.cpp cmsis-dsp-mock/src/main-float.cpp"
TRANS="$C/Transcoder_G711_ULAW.cpp $C/Transcoder_SLIN_8K.cpp $C/Transcoder_SLIN_16K.cpp \
       $C/Transcoder_SLIN_48K.cpp $C/Transcoder_G726.cpp $C/Transcoder_G722.cpp $C/Transcoder_Opus.cpp $C/Transcoder_GSM.cpp"
IAX="$C/LineIAX2.cpp $C/PrivateNodes.cpp $C/LineIAX2_base.cpp $C/IAX2Util.cpp $C/IAX2FrameFull.cpp $C/Message.cpp $C/Line.cpp \
     $C/EventLoop.cpp $C/BridgeOut.cpp $C/Resampler.cpp"
TOOLS="$K/Common.cpp $K/NetUtils.cpp $K/MicroDNS.cpp $K/StdPollTimer.cpp $K/TaggedBuffer.cpp \
       $K/fixed_math.cpp $K/linux/StdClock.cpp $K/linux/MTLog.cpp"
cc_test() {  # name sources...
    local name=$1; shift
    c++ -std=c++23 -O2 -Wall -Wpedantic $INC -o $W/bin/$name "$@" $W/cobj/*.o -lopus -lgsm -lcurl \
        > $W/$name-build.log 2>&1
    local rc=$?
    echo "$name build rc=$rc"
    [ $rc -ne 0 ] && { grep -E "error" $W/$name-build.log | head; exit 1; }
}
cc_test stream-callers-test $C/tests/stream-callers-test.cpp $C/SubAudibleDetector.cpp $IAX $TRANS $TOOLS itu-g711-codec/src/codec.cpp $CMSIS
cc_test local-users-test $C/tests/local-users-test.cpp $C/LocalUsersFile.cpp $IAX $TRANS $TOOLS itu-g711-codec/src/codec.cpp $CMSIS
cc_test amp-load $C/tools/amp-load.cpp $IAX $TRANS $TOOLS itu-g711-codec/src/codec.cpp $CMSIS
cc_test stream-test $C/tests/stream-test.cpp $C/StreamMixer.cpp $C/StreamConfig.cpp $C/Mp3Encoder.cpp \
    $C/Resampler.cpp $CMSIS -lmp3lame
cc_test resampler-test $C/tests/resampler-test.cpp $C/Resampler.cpp
cc_test stats-counters-test $C/tests/stats-counters-test.cpp $C/StatsTask.cpp $TOOLS
cc_test node-commands-test $C/tests/node-commands-test.cpp $C/SquelchTrim.cpp $C/PlaybackQueue.cpp $C/AudioFile.cpp itu-g711-codec/src/codec.cpp $C/NodeCommands.cpp $C/NodeLists.cpp $C/ControlServer.cpp $C/NodeControl.cpp $TOOLS
c++ -std=c++23 -O2 -Wall -Wpedantic -o $W/bin/amp-rx $C/tools/amp-rx.cpp || { echo "amp-rx build failed"; exit 1; }
# (the radio line needs headers of kc1fsz-sdrc, which only amp-server has)
[ -d /server ] && { cd $W/server; cc_test signal-courtesy-test -Ikc1fsz-sdrc/sw/include -Ikc1fsz-sdrc/sw/src \
    $C/tests/signal-courtesy-test.cpp $C/SignalIn.cpp $C/SignalOut.cpp $C/LineRadio.cpp \
    $C/Message.cpp $C/Line.cpp $C/IAX2Util.cpp $C/Resampler.cpp $TRANS $TOOLS $K/StateMachine.cpp $K/DTMFDetector2.cpp \
    itu-g711-codec/src/codec.cpp $CMSIS; cd $W/hub; }
gcc -O2 -w -c -o $W/rnnoise.o $C/rnnoise/rnnoise-all.c || { echo "rnnoise build failed"; exit 1; }
xxd -n _amp_core_www_audio_presets_json -i /core/www/audio-presets.json > $W/audio-presets.c && gcc -c -o $W/audio-presets.o $W/audio-presets.c || { echo "audio presets build failed"; exit 1; }
cc_test audio-processing-test $C/tests/audio-processing-test.cpp $C/AudioProcessing.cpp $W/audio-presets.o
cc_test noise-reducer-test $C/tests/noise-reducer-test.cpp $C/NoiseReducer.cpp $W/rnnoise.o
cc_test gsm-test $C/tests/gsm-test.cpp $C/Transcoder_GSM.cpp
cc_test loudness-test $C/tests/loudness-test.cpp $C/Loudness.cpp
cc_test echolink-station-test $C/tests/echolink-station-test.cpp $C/Transcoder_GSM.cpp $C/RtcpPackets.cpp
cc_test tone-detect-test $C/tests/tone-detect-test.cpp $C/SubAudibleDetector.cpp
cc_test parrot-summary-test $C/tests/parrot-summary-test.cpp $C/ParrotSummary.cpp
cc_test node-stats-test $C/tests/node-stats-test.cpp $C/NodeStats.cpp $TOOLS
cc_test caller-languages-test $C/tests/caller-languages-test.cpp $C/CallCountries.cpp $C/CallerLanguages.cpp $C/NodeDatabase.cpp $C/FileRefresher.cpp $C/ElevenLabsTTS.cpp $C/SpeechCache.cpp $C/SpeechPieces.cpp $TOOLS
cc_test poker-test $C/tests/poker-test.cpp $C/Poker.cpp $C/NodeStats.cpp $C/ThreadUtil.cpp $IAX $TRANS $TOOLS itu-g711-codec/src/codec.cpp $CMSIS
cc_test wav-archive-test $C/tests/wav-archive-test.cpp $C/WavArchive.cpp $TOOLS
cc_test node-archive-test $C/tests/node-archive-test.cpp $C/NodeArchive.cpp $C/WavArchive.cpp $C/StreamMixer.cpp $C/Resampler.cpp $TOOLS $CMSIS
cc_test connect-log-test $C/tests/connect-log-test.cpp $C/ConnectLog.cpp $C/LogFile.cpp $C/AprsDecoder.cpp $C/ThreadUtil.cpp $C/NodeDatabase.cpp $C/FileRefresher.cpp $TOOLS
cc_test dtmf-decoder-test $C/tests/dtmf-decoder-test.cpp
cc_test dtmf-mute-test $C/tests/dtmf-mute-test.cpp -I$C/tests $C/BridgeIn.cpp $C/KerchunkFilter.cpp $C/Message.cpp \
    $C/Resampler.cpp $C/IAX2Util.cpp itu-g711-codec/src/Plc.cpp itu-g711-codec/src/codec.cpp $TRANS $TOOLS $CMSIS
cc_test noise-detector-test $C/tests/noise-detector-test.cpp -I$C/tests $C/BridgeIn.cpp $C/KerchunkFilter.cpp $C/Message.cpp \
    $C/Resampler.cpp $C/IAX2Util.cpp itu-g711-codec/src/Plc.cpp itu-g711-codec/src/codec.cpp $TRANS $TOOLS $CMSIS
# (a whole Bridge: everything in amp-server but its main())
[ -d /server ] && { cd $W/server; c++ -std=c++23 -O2 -Wall $INC -Isound-map/include -o $W/bin/config-poller-test $C/tests/config-poller-test.cpp \
    $(find $W/server-build/CMakeFiles/amp-server.dir -name '*.o' ! -path '*amp-server.dir/src/main.cpp.o') \
    $(sed 's/.* -o amp-server//' $W/server-build/CMakeFiles/amp-server.dir/link.txt) > $W/config-poller-test-build.log 2>&1 \
    || { echo "config-poller-test build failed"; grep error $W/config-poller-test-build.log | head; exit 1; }; cd - > /dev/null; }
[ -d /server ] && { cd $W/server; c++ -std=c++23 -O2 -Wall $INC -o $W/bin/dtmf-command-test $C/tests/dtmf-command-test.cpp \
    $(find $W/server-build/CMakeFiles/amp-server.dir -name '*.o' ! -path '*amp-server.dir/src/main.cpp.o') \
    $(sed 's/.* -o amp-server//' $W/server-build/CMakeFiles/amp-server.dir/link.txt) > $W/dtmf-command-test-build.log 2>&1 \
    || { echo "dtmf-command-test build failed"; grep -E "error|undefined" $W/dtmf-command-test-build.log | head; exit 1; }; cd $W/hub; }
cc_test speech-service-test $C/tests/speech-service-test.cpp $C/SpeechService.cpp $C/SpeechEnginesLinux.cpp $C/Loudness.cpp $C/ThreadUtil.cpp $C/Message.cpp $C/IAX2Util.cpp $TRANS $TOOLS itu-g711-codec/src/codec.cpp $C/Resampler.cpp $CMSIS
cc_test squelch-trim-test $C/tests/squelch-trim-test.cpp $C/SquelchTrim.cpp $C/PlaybackQueue.cpp $C/AudioFile.cpp itu-g711-codec/src/codec.cpp $C/NodeCommands.cpp $C/NodeLists.cpp $TOOLS
cc_test call-test $C/tests/call-test.cpp $IAX $TRANS $TOOLS itu-g711-codec/src/codec.cpp $CMSIS
cc_test parrot-listen-test $C/tests/parrot-listen-test.cpp $IAX $TRANS $TOOLS itu-g711-codec/src/codec.cpp $CMSIS
cc_test utf8-test $C/tests/utf8-test.cpp
cc_test speech-cache-test $C/tests/speech-cache-test.cpp $C/SpeechCache.cpp $C/SpeechPieces.cpp
cc_test codec-assignment-test $C/tests/codec-assignment-test.cpp $C/IAX2Util.cpp \
    $C/Transcoder_G722.cpp $C/Transcoder_Opus.cpp $K/Common.cpp $K/NetUtils.cpp $K/StdPollTimer.cpp \
    $K/linux/StdClock.cpp
cc_test audio-file-test $C/tests/audio-file-test.cpp $C/AudioFile.cpp \
    itu-g711-codec/src/codec.cpp $CMSIS
cc_test playback-test $C/tests/playback-test.cpp $C/PlaybackQueue.cpp $C/AudioFile.cpp $C/NodeCommands.cpp $C/NodeLists.cpp $C/SquelchTrim.cpp \
    itu-g711-codec/src/codec.cpp $TOOLS
cc_test hub-control-test $C/tests/hub-control-test.cpp $C/LinksFile.cpp $C/HubActions.cpp $C/AmiServer.cpp $C/NodeDirectory.cpp \
    $C/NodeCommands.cpp $C/NodeLists.cpp $C/SquelchTrim.cpp $C/PlaybackQueue.cpp $C/AudioFile.cpp itu-g711-codec/src/codec.cpp $TOOLS
cc_test plc-tests itu-g711-codec/src/tests/plc-tests.cpp itu-g711-codec/src/Plc.cpp
cc_test bridge-in-gap-test $C/tests/bridge-in-gap-test.cpp -I$C/tests $C/BridgeIn.cpp $C/BridgeOut.cpp $C/KerchunkFilter.cpp $C/Message.cpp \
    $C/Resampler.cpp $C/IAX2Util.cpp itu-g711-codec/src/Plc.cpp itu-g711-codec/src/codec.cpp $TRANS $TOOLS $CMSIS
cc_test jitter-buffer-test $C/tests/jitter-buffer-test.cpp $K/Common.cpp
cc_test tick-aligner-test $C/tests/tick-aligner-test.cpp
cc_test net-test kc1fsz-tools-cpp/tests/net-test-1.cpp kc1fsz-tools-cpp/src/NetUtils.cpp \
    kc1fsz-tools-cpp/src/Common.cpp
echo "build ok"
