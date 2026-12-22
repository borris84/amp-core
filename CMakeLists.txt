# Ampersand Project
# Copyright (C) 2025, Bruce MacKinnon KC1FSZ
# Copyright (C) 2026, Patrick Perdue, N2DYI
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# ( at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
#
cmake_minimum_required(VERSION 3.13)
project(ampersand C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 23)
#add_compile_options(-fstack-protector-all -Wall -Wpedantic -g -fstack-usage -Wstack-usage=8192)
add_compile_options(-fstack-protector-all -Wall -Wpedantic -g)

# ----- USB (local) Parrot ----------------------------------------------------

add_executable(main-local-parrot
  src/demos/main-local-parrot.cpp
  src/EventLoop.cpp
  src/Message.cpp
  src/Line.cpp
  src/LineUsb.cpp
  src/Transcoder_G711_ULAW.cpp
  src/Transcoder_SLIN_48K.cpp
  src/Transcoder_SLIN_16K.cpp
  src/BridgeIn.cpp
  src/BridgeOut.cpp
  src/IAX2Util.cpp
  src/Resampler.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/NetUtils.cpp
  kc1fsz-tools-cpp/src/DTMFDetector2.cpp
  kc1fsz-tools-cpp/src/StdPollTimer.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
  itu-g711-codec/src/codec.cpp
  itu-g711-codec/src/Plc.cpp
  cmsis-dsp-mock/src/main.cpp
  sound-map/src/sound-map.cpp
)

target_include_directories(main-local-parrot PRIVATE src)
target_include_directories(main-local-parrot PRIVATE include)
target_include_directories(main-local-parrot PRIVATE kc1fsz-tools-cpp/include)
target_include_directories(main-local-parrot PRIVATE itu-g711-codec/src)
target_include_directories(main-local-parrot PRIVATE cmsis-dsp-mock/include)
target_include_directories(main-local-parrot PRIVATE sound-map/include)

target_link_libraries(main-local-parrot -lasound -lusb-1.0)

# ----- tone-test-1

add_executable(tone-test-1
  src/tests/tone-test-1.cpp
  src/Message.cpp
  src/Line.cpp
  src/LineUsb.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/DTMFDetector2.cpp
  kc1fsz-tools-cpp/src/StdPollTimer.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
  itu-g711-codec/src/codec.cpp
  cmsis-dsp-mock/src/main.cpp
)

target_include_directories(tone-test-1 PRIVATE src)
target_include_directories(tone-test-1 PRIVATE kc1fsz-tools-cpp/include)
target_include_directories(tone-test-1 PRIVATE itu-g711-codec/src)
target_include_directories(tone-test-1 PRIVATE cmsis-dsp-mock/include)
target_link_libraries(tone-test-1 -lasound)

# ----- tone-test-2

add_executable(tone-test-2
  src/tests/tone-test-2.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
)

target_include_directories(tone-test-2 PRIVATE src)
target_include_directories(tone-test-2 PRIVATE kc1fsz-tools-cpp/include)
target_link_libraries(tone-test-2 -lasound)

# ----- mixer-test-1

add_executable(mixer-test-1
  src/tests/mixer-test-1.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
)

target_include_directories(mixer-test-1 PRIVATE src)
target_include_directories(mixer-test-1 PRIVATE kc1fsz-tools-cpp/include)
target_link_libraries(mixer-test-1 -lasound)

# ----- Protocol Test

add_executable(protocol-test
  src/tests/protocol-test-1.cpp
  src/EventLoop.cpp
  src/Message.cpp
  src/RegisterTask.cpp
  src/Line.cpp
  src/LineIAX2.cpp
  src/PrivateNodes.cpp
  src/IAX2FrameFull.cpp
  src/IAX2Util.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/NetUtils.cpp
  kc1fsz-tools-cpp/src/MicroDNS.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
  kc1fsz-tools-cpp/src/md5/md5c.c
  kc1fsz-tools-cpp/src/StdPollTimer.cpp
)

target_include_directories(protocol-test PRIVATE src)
target_include_directories(protocol-test PRIVATE include)
target_include_directories(protocol-test PRIVATE kc1fsz-tools-cpp/include)
target_include_directories(protocol-test PRIVATE itu-g711-codec/src)
target_include_directories(protocol-test PRIVATE cmsis-dsp-mock/include)
target_include_directories(protocol-test PRIVATE alsa-mock/include)
target_include_directories(protocol-test PRIVATE hid-mock/include)
target_include_directories(protocol-test PRIVATE amp-server/sw/include)
target_link_libraries(protocol-test -lcurl)

# ---- DTMF Test ------

add_executable(dtmf-test-1
  src/tests/dtmf-test-1.cpp
  kc1fsz-tools-cpp/src/DTMFDetector2.cpp
  kc1fsz-tools-cpp/src/Common.cpp
)

target_include_directories(dtmf-test-1 PRIVATE src)
target_include_directories(dtmf-test-1 PRIVATE kc1fsz-tools-cpp/include)

# ----- RegisterTask Test

add_executable(register-test
  src/tests/register-test-1.cpp
  src/RegisterTask.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
)

target_include_directories(register-test PRIVATE src)
target_include_directories(register-test PRIVATE kc1fsz-tools-cpp/include)
target_include_directories(register-test PRIVATE amp-server/sw/include)
target_link_libraries(register-test -lcurl)

# ----- stats-test --------------------------------------------------------

add_executable(stats-test
  src/tests/stats-test-1.cpp
  src/StatsTask.cpp
  src/EventLoop.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/StdPollTimer.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
)

target_include_directories(stats-test PRIVATE src)
target_include_directories(stats-test PRIVATE kc1fsz-tools-cpp/include)
target_include_directories(stats-test PRIVATE amp-server/sw/include)
target_link_libraries(stats-test -lcurl)

# ----- manager-test ----------------------------------------------------

add_executable(manager-test
  src/tests/manager-test-1.cpp
  src/ManagerTask.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
)

target_include_directories(manager-test PRIVATE src)
target_include_directories(manager-test PRIVATE kc1fsz-tools-cpp/include)
target_include_directories(manager-test PRIVATE amp-server/sw/include)

# ----- ini-test ----------------------------------------------------

#add_executable(ini-test
#  src/tests/ini-test-1.cpp
#  inih/ini.c
#)

#set_source_files_properties(inih/ini.c
#    PROPERTIES COMPILE_OPTIONS "-DINI_STOP_ON_FIRST_ERROR=1"
#)

#target_include_directories(ini-test PRIVATE src)
#target_include_directories(ini-test PRIVATE inih)

# ----- seq-test ----------------------------------------------------

add_executable(seq-test
  src/Message.cpp
  src/tests/seq-test-2.cpp
  src/tests/TestUtil.cpp
  kc1fsz-tools-cpp/src/Common.cpp
)

target_include_directories(seq-test PRIVATE src)
target_include_directories(seq-test PRIVATE include)
target_include_directories(seq-test PRIVATE kc1fsz-tools-cpp/include)
target_include_directories(seq-test PRIVATE amp-server/sw/include)

# ----- retx-test ----------------------------------------------------

add_executable(retx-test
  src/tests/retx-test.cpp
  src/tests/TestUtil.cpp
  src/IAX2FrameFull.cpp
  kc1fsz-tools-cpp/src/Common.cpp
)

add_compile_options(-fstack-protector-all -Wall -Wpedantic -g)
target_include_directories(retx-test PRIVATE src)
target_include_directories(retx-test PRIVATE include)
target_include_directories(retx-test PRIVATE kc1fsz-tools-cpp/include)
target_include_directories(retx-test PRIVATE amp-server/sw/include)

# ----- hello-ed25519 ----------------------------------------------------

add_executable(hello-ed
  src/demos/hello-ed25519.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  ed25519/src/add_scalar.c
  ed25519/src/ge.c
  ed25519/src/keypair.c
  ed25519/src/seed.c
  ed25519/src/sign.c
  ed25519/src/fe.c
  ed25519/src/key_exchange.c
  ed25519/src/sc.c
  ed25519/src/sha512.c
  ed25519/src/verify.c
)
target_include_directories(hello-ed PRIVATE src)
target_include_directories(hello-ed PRIVATE include)
target_include_directories(hello-ed PRIVATE kc1fsz-tools-cpp/include)
target_include_directories(hello-ed PRIVATE ed25519/src)

# ----- hello-usb ----------------------------------------------------

add_executable(hello-usb
  src/tests/hello-usb.c
)
target_include_directories(hello-usb PRIVATE src)
target_include_directories(hello-usb PRIVATE include)
target_include_directories(hello-usb PRIVATE kc1fsz-tools-cpp/include)
target_link_libraries(hello-usb -lusb-1.0)

# ----- bridge-test ----------------------------------------------------

add_executable(bridge-test
  src/tests/bridge-test-1.cpp
  src/tests/TestUtil.cpp
  src/Message.cpp
  src/Bridge.cpp
  src/NodeLists.cpp
  src/BridgeLinks.cpp
  src/BridgeTrunks.cpp
  src/BridgeRxTimeout.cpp
  src/BridgeBridging.cpp
  src/NodeDatabase.cpp
  src/FileRefresher.cpp
  src/CallCountries.cpp
  src/CallerLanguages.cpp
  src/LinksFile.cpp
  src/HubActions.cpp
  src/BridgeCall.cpp
  src/BridgeIn.cpp
  src/BridgeOut.cpp
  src/Transcoder_G711_ULAW.cpp
  src/Transcoder_SLIN_48K.cpp
  src/Transcoder_SLIN_16K.cpp
  src/IAX2Util.cpp
  src/Resampler.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
  itu-g711-codec/src/codec.cpp
  itu-g711-codec/src/Plc.cpp
  cmsis-dsp-mock/src/main.cpp
)

target_include_directories(bridge-test PRIVATE src)
target_include_directories(bridge-test PRIVATE include)
target_include_directories(bridge-test PRIVATE kc1fsz-tools-cpp/include)
target_include_directories(bridge-test PRIVATE amp-server/sw/include)
target_include_directories(bridge-test PRIVATE cmsis-dsp-mock/include)
target_include_directories(bridge-test PRIVATE itu-g711-codec/src)
# This program has a large stack size because of the jitter buffer
#target_link_options(bridge-test PRIVATE -Wl,--stack,4096000)

# ----- config-test ----------------------------------------------------

add_executable(config-test
  src/tests/config-test.cpp
  kc1fsz-tools-cpp/src/Common.cpp
)

target_include_directories(config-test PRIVATE src)
target_include_directories(config-test PRIVATE include)
target_include_directories(config-test PRIVATE kc1fsz-tools-cpp/include)
target_include_directories(config-test PRIVATE json/include)

# ----- signal-1 --------------------------------------------------------

add_executable(signal-1
  src/demos/signal-1.cpp
  src/SignalIn.cpp
  src/SignalOut.cpp
  src/EventLoop.cpp
  src/Message.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
  kc1fsz-tools-cpp/src/StdPollTimer.cpp
)

target_include_directories(signal-1 PRIVATE src)
target_include_directories(signal-1 PRIVATE include)
target_include_directories(signal-1 PRIVATE kc1fsz-tools-cpp/include)
target_include_directories(signal-1 PRIVATE json/include)

# ----- res-test -----------------------------------------------------------

#add_executable(res-test
#  src/demos/res-test.cpp
#  build/index.html.o
#)

#target_include_directories(res-test PRIVATE src)

# ----- usb-1 -----------------------------------------------------------

add_executable(usb-1
  src/demos/usb-1.cpp
  sound-map/src/sound-map.cpp
  sound-map/src/sound-map-2.cpp
  sound-map/src/usb-dir.c
)

target_include_directories(usb-1 PRIVATE src)
target_include_directories(usb-1 PRIVATE sound-map/include)
target_link_libraries(usb-1 -lasound -lusb-1.0)

# ----- usb-2 -----------------------------------------------------------

add_executable(usb-2
  src/demos/usb-2.cpp
  src/LineUsb2.cpp
  sound-map/src/sound-map.cpp
  sound-map/src/sound-map-2.cpp
  sound-map/src/usb-dir.c
)

target_include_directories(usb-2 PRIVATE src)
target_include_directories(usb-2 PRIVATE include)
target_include_directories(usb-2 PRIVATE cmsis-dsp-mock/include)
target_include_directories(usb-2 PRIVATE kc1fsz-sdrc/sw/src)
target_include_directories(usb-2 PRIVATE kc1fsz-tools-cpp/include)
target_include_directories(usb-2 PRIVATE sound-map/include)
target_link_libraries(usb-2 -lasound -lusb-1.0)

# ----- trace-log -----------------------------------------------------------

add_executable(trace-log
  src/tests/trace-log.cpp
  src/TraceLog.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
)

target_include_directories(trace-log PRIVATE src)
target_include_directories(trace-log PRIVATE kc1fsz-tools-cpp/include)

# ----- hello-usb-serial -----------------------------------------------------------

add_executable(hello-usb-serial
  src/demos/hello-usb-serial.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
  kc1fsz-tools-cpp/src/StdPollTimer.cpp
  kc1fsz-tools-cpp/src/crc/crc.c
  kc1fsz-sdrc/sw/src/DigitalAudioPortRxHandler.cpp
  cobs-c/cobs.c

)

target_include_directories(hello-usb-serial PRIVATE src)
target_include_directories(hello-usb-serial PRIVATE kc1fsz-tools-cpp/include)
target_include_directories(hello-usb-serial PRIVATE kc1fsz-tools-cpp/include/kc1fsz-tools/crc)
target_include_directories(hello-usb-serial PRIVATE cobs-c)
target_include_directories(hello-usb-serial PRIVATE kc1fsz-sdrc/sw/src)

# ----- hello-poker -----------------------------------------------------------

add_executable(hello-poker
  src/demos/hello-poker.cpp
  src/Poker.cpp
  src/IAX2FrameFull.cpp
  src/IAX2Util.cpp
  src/Message.cpp
  src/ThreadUtil.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
  kc1fsz-tools-cpp/src/MicroDNS.cpp
  kc1fsz-tools-cpp/src/NetUtils.cpp
)

target_include_directories(hello-poker PRIVATE src)
target_include_directories(hello-poker PRIVATE kc1fsz-tools-cpp/include)

# ----- hello-poker-async ----------------------------------------------------

add_executable(hello-poker-async
  src/demos/hello-poker-async.cpp
  src/Poker.cpp
  src/IAX2FrameFull.cpp
  src/IAX2Util.cpp
  src/MultiRouter.cpp
  src/Message.cpp
  src/EventLoop.cpp
  src/ThreadUtil.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
  kc1fsz-tools-cpp/src/MicroDNS.cpp
  kc1fsz-tools-cpp/src/NetUtils.cpp
  kc1fsz-tools-cpp/src/StdPollTimer.cpp
)

target_include_directories(hello-poker-async PRIVATE src)
target_include_directories(hello-poker-async PRIVATE kc1fsz-tools-cpp/include)

# ----- white-noise --------------------------------------------------------

add_executable(white-noise
  src/demos/white-noise.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
  kc1fsz-tools-cpp/src/StdPollTimer.cpp
)

target_include_directories(white-noise PRIVATE src)
target_include_directories(white-noise PRIVATE kc1fsz-tools-cpp/include)

# ----- load-server-1

add_executable(load-server-1
  src/tests/load-server-1.cpp
  src/Message.cpp
  src/Line.cpp
  src/IAX2FrameFull.cpp
  src/IAX2Util.cpp
  src/Resampler.cpp
  #src/Transcoder_G711_ULAW.cpp
  #src/NodeParrot.cpp
  src/Bridge.cpp
  src/NodeLists.cpp
  src/BridgeLinks.cpp
  src/BridgeTrunks.cpp
  src/BridgeRxTimeout.cpp
  src/BridgeBridging.cpp
  src/NodeDatabase.cpp
  src/FileRefresher.cpp
  src/CallCountries.cpp
  src/CallerLanguages.cpp
  src/LinksFile.cpp
  src/HubActions.cpp
  src/BridgeCall.cpp
  src/BridgeIn.cpp
  src/BridgeOut.cpp
  src/KerchunkFilter.cpp
  src/EventLoop.cpp
  src/MultiRouter.cpp
  src/LineIAX2.cpp
  src/PrivateNodes.cpp
  src/Transcoder_G711_ULAW.cpp
  src/Transcoder_SLIN_48K.cpp
  src/Transcoder_SLIN_16K.cpp
  src/Transcoder_SLIN_8K.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/NetUtils.cpp
  kc1fsz-tools-cpp/src/MicroDNS.cpp
  kc1fsz-tools-cpp/src/DTMFDetector2.cpp
  kc1fsz-tools-cpp/src/StdPollTimer.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
  kc1fsz-tools-cpp/src/fixed_math.cpp
  kc1fsz-tools-cpp/src/md5/md5c.c
  kc1fsz-tools-cpp/src/md5/md5c.c
  kc1fsz-tools-cpp/src/crc/crc.c
  itu-g711-codec/src/codec.cpp
  itu-g711-codec/src/Plc.cpp
  cmsis-dsp-mock/src/main.cpp
  ed25519/src/add_scalar.c
  ed25519/src/ge.c
  ed25519/src/keypair.c
  ed25519/src/seed.c
  ed25519/src/sign.c
  ed25519/src/fe.c
  ed25519/src/key_exchange.c
  ed25519/src/sc.c
  ed25519/src/sha512.c
  ed25519/src/verify.c
  #alsa-mock/src/asoundlib.c
)
target_compile_options(load-server-1 PRIVATE -fstack-protector-all -Wall -Wpedantic -g -O3 -mtune=native)

target_include_directories(load-server-1 PRIVATE src)
target_include_directories(load-server-1 PRIVATE include)
target_include_directories(load-server-1 PRIVATE kc1fsz-tools-cpp/include)
target_include_directories(load-server-1 PRIVATE kc1fsz-tools-cpp/include/kc1fsz-tools/crc)
target_include_directories(load-server-1 PRIVATE itu-g711-codec/src)
target_include_directories(load-server-1 PRIVATE cmsis-dsp-mock/include)
target_include_directories(load-server-1 PRIVATE alsa-mock/include)
target_include_directories(load-server-1 PRIVATE hid-mock/include)
target_include_directories(load-server-1 PRIVATE json/include)
target_include_directories(load-server-1 PRIVATE ed25519/src)

# ----- load-client-1

add_executable(load-client-1
  src/tests/load-client-1.cpp
  src/Message.cpp
  src/Line.cpp
  src/IAX2FrameFull.cpp
  src/IAX2Util.cpp
  src/Resampler.cpp
  #src/Transcoder_G711_ULAW.cpp
  #src/NodeParrot.cpp
  src/Bridge.cpp
  src/NodeLists.cpp
  src/BridgeLinks.cpp
  src/BridgeTrunks.cpp
  src/BridgeRxTimeout.cpp
  src/BridgeBridging.cpp
  src/NodeDatabase.cpp
  src/FileRefresher.cpp
  src/CallCountries.cpp
  src/CallerLanguages.cpp
  src/LinksFile.cpp
  src/HubActions.cpp
  src/BridgeCall.cpp
  src/BridgeIn.cpp
  src/BridgeOut.cpp
  src/KerchunkFilter.cpp
  src/EventLoop.cpp
  src/MultiRouter.cpp
  src/LineIAX2.cpp
  src/PrivateNodes.cpp
  src/Transcoder_G711_ULAW.cpp
  src/Transcoder_SLIN_48K.cpp
  src/Transcoder_SLIN_16K.cpp
  src/Transcoder_SLIN_8K.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/NetUtils.cpp
  kc1fsz-tools-cpp/src/MicroDNS.cpp
  kc1fsz-tools-cpp/src/DTMFDetector2.cpp
  kc1fsz-tools-cpp/src/StdPollTimer.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
  kc1fsz-tools-cpp/src/fixed_math.cpp
  kc1fsz-tools-cpp/src/md5/md5c.c
  kc1fsz-tools-cpp/src/md5/md5c.c
  kc1fsz-tools-cpp/src/crc/crc.c
  itu-g711-codec/src/codec.cpp
  itu-g711-codec/src/Plc.cpp
  cmsis-dsp-mock/src/main.cpp
  ed25519/src/add_scalar.c
  ed25519/src/ge.c
  ed25519/src/keypair.c
  ed25519/src/seed.c
  ed25519/src/sign.c
  ed25519/src/fe.c
  ed25519/src/key_exchange.c
  ed25519/src/sc.c
  ed25519/src/sha512.c
  ed25519/src/verify.c
  #alsa-mock/src/asoundlib.c
)
target_compile_options(load-client-1 PRIVATE -fstack-protector-all -Wall -Wpedantic -g -O3 -mtune=native)

target_include_directories(load-client-1 PRIVATE src)
target_include_directories(load-client-1 PRIVATE include)
target_include_directories(load-client-1 PRIVATE kc1fsz-tools-cpp/include)
target_include_directories(load-client-1 PRIVATE kc1fsz-tools-cpp/include/kc1fsz-tools/crc)
target_include_directories(load-client-1 PRIVATE itu-g711-codec/src)
target_include_directories(load-client-1 PRIVATE cmsis-dsp-mock/include)
target_include_directories(load-client-1 PRIVATE alsa-mock/include)
target_include_directories(load-client-1 PRIVATE hid-mock/include)
target_include_directories(load-client-1 PRIVATE json/include)
target_include_directories(load-client-1 PRIVATE ed25519/src)
target_include_directories(load-client-1 PRIVATE argparse/include)

# ----- audio-test-2 --------------------------------------------------------

add_executable(audio-test-2
  src/tests/audio-test-2.cpp
  src/tests/dsp_util.cpp
  src/Resampler.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
  kc1fsz-tools-cpp/src/StdPollTimer.cpp
  kc1fsz-tools-cpp/src/fixed_math.cpp
  cmsis-dsp-mock/src/main.cpp
)

target_include_directories(audio-test-2 PRIVATE src)
target_include_directories(audio-test-2 PRIVATE include)
target_include_directories(audio-test-2 PRIVATE kc1fsz-tools-cpp/include)
target_include_directories(audio-test-2 PRIVATE cmsis-dsp-mock/include)

# ----- unit-test

add_executable(unit-test
  src/tests/unit-test.cpp
  src/tests/dsp_util.cpp
  src/Message.cpp
  src/Line.cpp
  src/LineParrot.cpp
  src/SubAudibleDetector.cpp
  src/ParrotSummary.cpp
  src/WavArchive.cpp
  src/SquelchTrim.cpp
  src/PlaybackQueue.cpp
  src/AudioFile.cpp
  src/LineRadio.cpp
  src/IAX2FrameFull.cpp
  src/IAX2Util.cpp
  src/Resampler.cpp
  src/Bridge.cpp
  src/NodeLists.cpp
  src/BridgeLinks.cpp
  src/BridgeTrunks.cpp
  src/BridgeRxTimeout.cpp
  src/BridgeBridging.cpp
  src/NodeDatabase.cpp
  src/FileRefresher.cpp
  src/CallCountries.cpp
  src/CallerLanguages.cpp
  src/LinksFile.cpp
  src/HubActions.cpp
  src/BridgeCall.cpp
  src/BridgeIn.cpp
  src/BridgeOut.cpp
  src/ProgramUtils.cpp
  src/KerchunkFilter.cpp
  src/Transcoder_G711_ULAW.cpp
  src/Transcoder_SLIN_48K.cpp
  src/Transcoder_SLIN_16K.cpp
  src/Transcoder_SLIN_8K.cpp
  src/Transcoder_G726.cpp
  src/Transcoder_GSM.cpp
  src/Transcoder_G722.cpp
  src/Transcoder_Opus.cpp
  src/WebUi_2.cpp
  src/voter/VoterUtil.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/NetUtils.cpp
  kc1fsz-tools-cpp/src/StateMachine.cpp
  kc1fsz-tools-cpp/src/DTMFDetector2.cpp
  kc1fsz-tools-cpp/src/StdPollTimer.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
  kc1fsz-tools-cpp/src/fixed_math.cpp
  kc1fsz-tools-cpp/src/crc/crc.c
  itu-g711-codec/src/codec.cpp
  itu-g711-codec/src/Plc.cpp
  cmsis-dsp-mock/src/main.cpp
  cmsis-dsp-mock/src/main-float.cpp
  #cpp-base64/base64.cpp
  g726-codec/src/g711.c
  g726-codec/src/g72x.c
  g726-codec/src/g726_32.c
  libg722/g722_encode.c
  libg722/g722_decode.c
)
target_compile_options(unit-test PRIVATE -fstack-protector-all -Wall -Wpedantic -g -O3 -mtune=native)

target_include_directories(unit-test PRIVATE 
  src
  include
  kc1fsz-tools-cpp/include
  kc1fsz-tools-cpp/include/kc1fsz-tools/crc  
  itu-g711-codec/src
  cmsis-dsp-mock/include
  alsa-mock/include
  hid-mock/include
  json/include
  argparse/include
  g726-codec/src
  libg722
  cpp-httplib
  base64.c
  sound-map/include
  kc1fsz-sdrc/sw/src
  kc1fsz-sdrc/sw/include
)
target_link_libraries(unit-test -lopus -lgsm)

# ----- voter-test

add_executable(voter-test
  src/tests/voter-test.cpp
  src/voter/VoterUtil.cpp
  src/voter/VoterPeer.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/NetUtils.cpp
  kc1fsz-tools-cpp/src/StdPollTimer.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
)
target_compile_options(voter-test PRIVATE -fstack-protector-all -Wall -Wpedantic -g -O3 -mtune=native)

target_include_directories(voter-test PRIVATE src)
target_include_directories(voter-test PRIVATE include)
target_include_directories(voter-test PRIVATE kc1fsz-tools-cpp/include)

# ----- audio-file-test

add_executable(audio-file-test
  src/tests/audio-file-test.cpp
  src/AudioFile.cpp
  src/Resampler.cpp
  itu-g711-codec/src/codec.cpp
  cmsis-dsp-mock/src/main.cpp
  cmsis-dsp-mock/src/main-float.cpp
)
target_include_directories(audio-file-test PRIVATE src include kc1fsz-tools-cpp/include
  itu-g711-codec/src cmsis-dsp-mock/include)

# ----- call-test (end-to-end call test against a conference node, see the file)

add_executable(call-test
  src/tests/call-test.cpp
  src/LineIAX2.cpp
  src/PrivateNodes.cpp
  src/LineIAX2_base.cpp
  src/IAX2Util.cpp
  src/IAX2FrameFull.cpp
  src/Message.cpp
  src/Line.cpp
  src/EventLoop.cpp
  src/BridgeOut.cpp
  src/Resampler.cpp
  src/Transcoder_G711_ULAW.cpp
  src/Transcoder_SLIN_8K.cpp
  src/Transcoder_SLIN_16K.cpp
  src/Transcoder_SLIN_48K.cpp
  src/Transcoder_G726.cpp
  src/Transcoder_GSM.cpp
  src/Transcoder_G722.cpp
  src/Transcoder_Opus.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/NetUtils.cpp
  kc1fsz-tools-cpp/src/MicroDNS.cpp
  kc1fsz-tools-cpp/src/StdPollTimer.cpp
  kc1fsz-tools-cpp/src/TaggedBuffer.cpp
  kc1fsz-tools-cpp/src/fixed_math.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
  kc1fsz-tools-cpp/src/linux/MTLog.cpp
  kc1fsz-tools-cpp/src/md5/md5c.c
  itu-g711-codec/src/codec.cpp
  cmsis-dsp-mock/src/main.cpp
  cmsis-dsp-mock/src/main-float.cpp
  ed25519/src/add_scalar.c
  ed25519/src/ge.c
  ed25519/src/keypair.c
  ed25519/src/seed.c
  ed25519/src/sign.c
  ed25519/src/fe.c
  ed25519/src/key_exchange.c
  ed25519/src/sc.c
  ed25519/src/sha512.c
  ed25519/src/verify.c
  g726-codec/src/g711.c
  g726-codec/src/g72x.c
  g726-codec/src/g726_32.c
  libg722/g722_encode.c
  libg722/g722_decode.c
)
target_include_directories(call-test PRIVATE src include kc1fsz-tools-cpp/include
  itu-g711-codec/src cmsis-dsp-mock/include ed25519/src g726-codec/src libg722 json/include)
target_link_libraries(call-test -lopus -lgsm)

# ----- parrot-listen-test (listen channel test against a running asl-parrot)

add_executable(parrot-listen-test
  src/tests/parrot-listen-test.cpp
  src/LineIAX2.cpp
  src/PrivateNodes.cpp
  src/LineIAX2_base.cpp
  src/IAX2Util.cpp
  src/IAX2FrameFull.cpp
  src/Message.cpp
  src/Line.cpp
  src/EventLoop.cpp
  src/BridgeOut.cpp
  src/Resampler.cpp
  src/Transcoder_G711_ULAW.cpp
  src/Transcoder_SLIN_8K.cpp
  src/Transcoder_SLIN_16K.cpp
  src/Transcoder_SLIN_48K.cpp
  src/Transcoder_G726.cpp
  src/Transcoder_GSM.cpp
  src/Transcoder_G722.cpp
  src/Transcoder_Opus.cpp
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/NetUtils.cpp
  kc1fsz-tools-cpp/src/MicroDNS.cpp
  kc1fsz-tools-cpp/src/StdPollTimer.cpp
  kc1fsz-tools-cpp/src/TaggedBuffer.cpp
  kc1fsz-tools-cpp/src/fixed_math.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
  kc1fsz-tools-cpp/src/linux/MTLog.cpp
  kc1fsz-tools-cpp/src/md5/md5c.c
  itu-g711-codec/src/codec.cpp
  cmsis-dsp-mock/src/main.cpp
  cmsis-dsp-mock/src/main-float.cpp
  ed25519/src/add_scalar.c
  ed25519/src/ge.c
  ed25519/src/keypair.c
  ed25519/src/seed.c
  ed25519/src/sign.c
  ed25519/src/fe.c
  ed25519/src/key_exchange.c
  ed25519/src/sc.c
  ed25519/src/sha512.c
  ed25519/src/verify.c
  g726-codec/src/g711.c
  g726-codec/src/g72x.c
  g726-codec/src/g726_32.c
  libg722/g722_encode.c
  libg722/g722_decode.c
)
target_include_directories(parrot-listen-test PRIVATE src include kc1fsz-tools-cpp/include
  itu-g711-codec/src cmsis-dsp-mock/include ed25519/src g726-codec/src libg722 json/include)
target_link_libraries(parrot-listen-test -lopus -lgsm)

# ----- codec-assignment-test

add_executable(codec-assignment-test
  src/tests/codec-assignment-test.cpp
  src/IAX2Util.cpp
  src/Transcoder_G722.cpp
  src/Transcoder_Opus.cpp
  libg722/g722_encode.c
  libg722/g722_decode.c
  kc1fsz-tools-cpp/src/Common.cpp
  kc1fsz-tools-cpp/src/NetUtils.cpp
  kc1fsz-tools-cpp/src/StdPollTimer.cpp
  kc1fsz-tools-cpp/src/linux/StdClock.cpp
)

target_include_directories(codec-assignment-test PRIVATE src)
target_include_directories(codec-assignment-test PRIVATE include)
target_include_directories(codec-assignment-test PRIVATE kc1fsz-tools-cpp/include)
target_include_directories(codec-assignment-test PRIVATE libg722)
target_link_libraries(codec-assignment-test -lopus -lgsm)

# ----- sa818-config

add_executable(sa818-config
  src/demos/sa818-config.cpp
  src/SerialUtil.cpp
  kc1fsz-tools-cpp/src/Common.cpp
)

target_include_directories(sa818-config PRIVATE src)
target_include_directories(sa818-config PRIVATE include)
target_include_directories(sa818-config PRIVATE kc1fsz-tools-cpp/include)

# ----- program-test-1

add_executable(program-test-1
  src/tests/program-test-1.cpp
  src/ProgramUtils.cpp
  kc1fsz-tools-cpp/src/Common.cpp
)

target_include_directories(program-test-1 PRIVATE src)
target_include_directories(program-test-1 PRIVATE include)
target_include_directories(program-test-1 PRIVATE kc1fsz-tools-cpp/include)
target_include_directories(program-test-1 PRIVATE json/include)
target_include_directories(program-test-1 PRIVATE itu-g711-codec/src)
target_include_directories(program-test-1 PRIVATE cmsis-dsp-mock/include)
target_include_directories(program-test-1 PRIVATE g726-codec/src)

# ----- voter-test-2

add_executable(voter-test-2
  src/tests/voter-test-2.cpp
  kc1fsz-tools-cpp/src/Common.cpp
)

target_include_directories(voter-test-2 PRIVATE src)
target_include_directories(voter-test-2 PRIVATE include)
target_include_directories(voter-test-2 PRIVATE kc1fsz-tools-cpp/include)

# The node list (NodeDatabase, used by the Bridge) is fetched with libcurl
foreach(t bridge-test load-server-1 load-client-1 unit-test)
  target_link_libraries(${t} -lcurl)
endforeach()
