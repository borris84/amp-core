/**
 * Copyright (C) 2025, Bruce MacKinnon KC1FSZ
 * Copyright (C) 2026, Patrick Perdue, N2DYI
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#pragma once

#include <algorithm>
#include <functional>
#include <ctime>
#include <deque>
#include <mutex>
#include <map>
#include <set>
#include <memory>
#include <string>
#include <vector>

// 3rd party
#include <nlohmann/json.hpp>

// KC1FSZ tools
#include "kc1fsz-tools/fixedvector.h"
#include "kc1fsz-tools/threadsafequeue.h"

#include "amp/Ampersand.h"
#include "Runnable2.h"
#include "MessageConsumer.h"
#include "Message.h"
#include "BridgeCall.h"
#include "BridgeTap.h"
#include "CallAudio.h"
#include "ConnectLog.h"
#include "StatsCounters.h"
#include "ParrotSummary.h"
#include "WavArchive.h"
#include "SquelchTrim.h"
#include "PlaybackQueue.h"
#include "LinksFile.h"
#include "NodeLists.h"
#include "NodeDatabase.h"
#include "CallerLanguages.h"
#include "HubActions.h"
#include "NoiseBook.h"

using json = nlohmann::json;

namespace kc1fsz {

class Log;
class Clock;

    namespace amp {

/**
 * This is a very central/important class in the system. All lines contribute
 * audio/controls into the Bridge and it is responsible for mixing the audio
 * and redistributing it.
 */
class Bridge : public MessageConsumer, public Runnable2 {
public:

    friend class BridgeCall;

    /**
    * Takes text and adds a space between each letter. Relevant to 
    * text-to-speech.
    */
    static std::string addSpaces(const char* text);

    /**
     * @param bus Used to request TTS, network tests, and to post link messages.
     * @param netDestLineId The line ID of the IAX network connection.
     * @param simpleTtsLineId The line ID of the "simple" text-to-speech unit,
     * or zero if this isn't being used.
     * @param callSpace The pre-allocated bank of BrideCalls. This is 
     * passed as a parameter to allow flexibility around the max number
     * of calls.
     * @param callSpaceLen The number of calls in the bank.
     */
    Bridge(Log& log, Log& traceLog, Clock& clock, MessageConsumer& bus, 
        BridgeCall::Mode defaultMode, 
        unsigned lineId, unsigned ttsLineId, 
        unsigned netTestLineId, const char* netTestBindAddr, 
        unsigned netDestLineId, unsigned statsLineId,
        unsigned simpleTtsLineId,
        BridgeCall* callSpace, unsigned callSpaceLen,
        bool parrotConference = false);

    void reset();

    void setLocalNodeNumber(const char* nodeNumber);
    /**
     * "Node ... connected/disconnected" spoken to the callers who just gave a
     * command (on unless this turns it off).
     */
    void setLinkAnnouncements(bool on) { _linkAnnouncements = on; }
    /**
     * This node's own radio speaks (amp-server): command mode is said instead of its 
     * tones, and what the radio hears about nodes that connect and disconnect. The
     * conference goes on under it.
     */
    struct RadioSpeech {
        bool on = false;
        // Every node that comes and goes, not only after a command from the radio
        bool all = true;
        // The nodes behind the links too, from the link lists (with all)
        bool network = false;
        // Wait until nobody transmits
        bool hold = false;
        // Read text messages
        bool messages = false;
        // How much quieter it is while someone talks
        float duckDb = 9;
        // What a node is called: its number, its call sign (if the node list has it), or both
        enum class Names { NODE, CALL, BOTH } names = Names::NODE;
    };
    void setRadioSpeech(const RadioSpeech& s) { _radioSpeech = s; }

    /** 
     * The audio processing of the radio, or null: what it hears from the other calls goes 
     * through it, before speech and tones are added. 
     */
    void setRadioAudio(RadioAudio* a) { _radioAudio = a; }
    /** What a node is called in speech. @param kind What goes in front of a number, ex: "Node " */
    std::string sayNode(const std::string& node, const char* kind) const;
    /**
     * Where calls to EchoLink stations go (node numbers 3 and 6 digits): the
     * EchoLink line of this node. 0: there's none (they go to the network).
     */
    void setEchoLinkLine(unsigned lineId) { _echoLinkLineId = lineId; }
    /**
     * A brick wall limiter on the audio of the EchoLink stations, both what 
     * comes from them and what goes to them: no sample over ceilingDb (dBFS, 
     * peak). From the next station that connects.
     */
    void setEchoLinkLimiter(bool on, float ceilingDb) { 
        _echoLinkLimiter = on; _echoLinkLimiterDb = ceilingDb; }

    void setKerchunkFilterNodes(std::vector<std::string> nodes);

    void setKerchunkFilterDelayMs(unsigned ms);

    /**
     * Sets optional text greeting that will be spoken to any new caller.
     */
    void setGreeting(const char* greeting);

    /**
     * Sets optional audio that is played to each new app caller (ASL App
     * Authentication) after a delay, like the "connected to node" playback
     * in the ASL3 [allstar-public] dialplan (which waits 3 seconds). Only 
     * the app caller hears it.
     *
     * @param frames 48K audio (see loadAudioFile48K()). Must stay valid while 
     *   the Bridge is running. Null or empty turns this off.
     */
    void setAppGreetingAudio(const std::vector<PCM16Frame>* frames, unsigned delayMs);

    /**
     * When there is no greeting sound file: words spoken to each app caller 
     * (only), delayMs after it connects. Filled in when it is spoken:
     *   $links     how many connections this node has (the caller included)
     *   $node      this node's number
     *   $callsign  the app caller's call sign
     * Ex: "This is the east coast hub. There are $links connected."
     * Empty turns it off.
     * @param aloneText Said instead when the caller is the only one connected
     *   (ex: "This is the east coast hub. You are the only one connected.").
     *   Empty: text is said then too.
     */
    void setAppGreetingText(const std::string& text, unsigned delayMs,
        const std::string& aloneText = "") {
        _appGreetingText = text; _appGreetingTextDelayMs = delayMs;
        _appGreetingTextAlone = aloneText;
    }
    /**
     * The other nodes of this program. A link to one of them isn't a connection
     * of its own: the stations on that node are counted instead (stations()
     * gives them). Ex: EchoLink's node, linked to the conference.
     */
    void setOwnNodes(const std::vector<std::string>& nodes,
        std::function<unsigned(const std::string& node)> stations) {
        _ownNodes = nodes; _ownNodeStations = stations;
    }
    /** The connections here, not counting links to this program's own nodes. */
    unsigned stations() const;

    /** 
     * Fills in an app greeting (public for tests): $links, $alinks (every node 
     * that is connected, those behind the links too), $node, $callsign.
     */
    static std::string fillAppGreeting(const std::string& text, unsigned links, 
        const std::string& node, const std::string& callsign, unsigned allLinks);

    /**
     * Sets the maximum length of a parrot session. Zero means no limit.
     * Defaults to 120 seconds.
     */
    void setParrotSessionLimitMs(unsigned ms) { _parrotSessionLimitMs = ms; }
    /** The calibration tone (DTMF 4): frequency, level (dBFS, of its peak: a full
        scale sine is 0) and the longest it plays before it stops by itself. */
    void setParrotCalTone(float hz, float dbfs, unsigned maxMs) {
        _parrotCalToneHz = hz; _parrotCalToneDbfs = dbfs; _parrotCalToneMaxMs = maxMs; }

    /**
     * Turns on the parrot listen channel. A parrot caller who presses DTMF 0
     * leaves their parrot session and joins the listen channel, where they
     * hear every parrot session (what the parrot sends each caller, and each
     * caller's live audio) and the other listeners. Listeners talk only to 
     * each other; parrot callers never hear them. There is no session limit
     * on the listen channel. While any listener is talking the parrot audio
     * is ducked by duckDb.
     *
     * @param prompt Spoken (TTS) to a caller entering the listen channel.
     */
    void setParrotListen(bool enabled, const char* prompt, float duckDb);

    /**
     * @param prompt Spoken to a listener who presses 0 again to go back to the
     * parrot (empty: nothing is said).
     */
    void setParrotListenExitPrompt(const char* prompt) { 
        _parrotListenExitPrompt = prompt ? prompt : ""; 
        _parrotListenExitPromptSet = true; }

    /**
     * The real time echo (DTMF 6, and 6 again to go back to the parrot): what 
     * the caller sends comes straight back. It says the summary's echo block
     * first, and the parrot.back block on the way out.
     * @param jitterMs The jitter buffer's margin in the echo (20 to 1000): 
     * the echo comes back this much (and up to 20 ms) after it is sent.
     */
    void setParrotEcho(bool enabled, unsigned jitterMs) {
        _parrotEchoEnabled = enabled; _parrotEchoJitterMs = jitterMs; }

    /**
     * The delay of the jitter buffer for what comes in from the network, which gives late 
     * frames time to arrive. It follows what each call needs, between these two; the same 
     * for both is a fixed one. The default is a fixed 200 ms.
     */
    void setJitterBuffer(unsigned minMs, unsigned maxMs) { _jbMinMs = minMs; _jbMaxMs = maxMs; }

    /**
     * @param on True: what the listeners say goes into the Icecast stream (which
     * already carries the parrot sessions, so their audio isn't added again).
     */
    void setParrotListenStream(bool on) { _parrotListenStream = on; }

    /**
     * Does this call have anything to do with the others? Not a parrot caller (unless it's a
     * conference parrot) or one in a program: they are alone. (See 
     * LineIAX2::setLinkListAllowed().)
     */
    bool isWithOthers(unsigned lineId, unsigned callId) const;

    /**
     * What the parrot says after a successful network test. {ms} is replaced by
     * the ping time in milliseconds. Empty: the default
     * ("Network test succeeded. Ping time {ms} milliseconds.").
     */
    void setParrotPingText(const char* text);

    void setParrotLevelThresholds(std::vector<int>& thresholds);

    /**
     * Sound files for the levels: dir/<n>/*.s48 (48 kHz 16-bit little-endian
     * mono, no header), n the level number 0-6 (see ParrotSummary::levelNumber).
     * {level_audio} in the summary plays one of them, picked at random. Empty
     * turns this off.
     */
    void setParrotLevelAudioDir(const char* dir);
    /** One of the level's files, at random (not the same as last time when
        there are others). @returns False if there are none. */
    bool loadParrotLevelAudio(int level, std::vector<PCM16Frame>& out);
    /** True: the level ("good", "high"...) is from the average, not the peak */
    void setParrotLevelFromAverage(bool a) { _parrotLevelFromAverage = a; }
    // A recording with less audio than this (a kerchunk) gets no reply at all
    void setParrotMinRecordMs(unsigned ms) { _parrotMinRecordMs = ms; }

    /**
     * True: the parrot's greeting (the network test, authentication, the CODEC...)
     * and its goodbye go into the Icecast stream like the rest of a session.
     * False (the default): the stream has a session from the first recording on.
     */
    void setParrotStreamGreetings(bool a) { _parrotStreamGreetings = a; }

    /**
     * Channels: a call can move itself (DTMF *0N, or *00 to get back) to a
     * channel of its own, where it only hears, and is heard by, the other calls in 
     * that channel, so that a few nodes can talk without tying up the main one 
     * (channel 0). Nothing that is reported outside (to the stats server, in the list 
     * of linked nodes that is sent to each node) changes: every node is still 
     * just connected to this one. The audio that is streamed (Icecast) is the main
     * channel's.
     *
     * @param maxChannel The highest channel number. 0 turns channels off (the 
     *   default).
     * @param idleSec A channel that has had no one talking in it for this long 
     *   sends the calls that are in it back to the main channel. 0 means never.
     */
    void setChannels(unsigned maxChannel, unsigned idleSec);

    /**
     * Whether the parrot says when it finds a PL tone (CTCSS) or a DCS code in 
     * a recording (on by default).
     */
    void setParrotToneDetect(bool enabled) { _parrotToneDetect = enabled; }

    /**
     * Sets what the parrot says after a recording from a file (see ParrotSummary
     * for what is in it). The file is read again when it is changed, so no restart
     * is needed. If it can't be used the built-in wording is used (or what 
     * was loaded last).
     */
    void setParrotSummaryFile(const char* fileName);

    /**
     * Which language each parrot caller is spoken to in, from their call sign
     * (logged when the call comes up). Not owned.
     */
    void setCallerLanguages(const CallerLanguages* l) { _callerLanguages = l; }

    /**
     * How long the parrot waits after it starts transmitting before it says anything, 
     * so that the radios it is talking to have time to key up. Applies to everything
     * that it says (default 500).
     */
    void setParrotSpeakDelayMs(unsigned ms) { _parrotSpeakDelayMs = ms; }

    /**
     * Where the parrot asks what software a caller's node runs (the AllStarLink 
     * stats API: the node number goes at the end), with the network test. 
     * Empty: it isn't asked.
     */
    void setParrotStatsApiUrl(const char* url) { _parrotStatsApiUrl = url ? url : ""; }

    /**
     * Turns on archiving of the audio that callers send to the parrot (not what the
     * parrot plays back): a WAV file in this folder for each transmission, at the 
     * CODEC's own sampling rate (8000, 16000 or 48000), named 
     * YYYY-MM-DD-HH-MM-SS-<node number or call sign>.wav. Off unless this is called.
     * @returns False (and says why in the log) if the folder can't be used.
     */
    bool setParrotArchive(const char* dir);

    /**
     * The squelch trim of each caller (see BridgeIn::setTrimMs()), by node number or
     * call sign. It is looked at when a call starts and every second after that, so a
     * change is picked up at the node's next transmission. The table must stay valid
     * while the Bridge is running. Null (the default) means no trims.
     */
    void setSquelchTrim(SquelchTrim* trims) { _squelchTrim = trims; }

    /**
     * The callers whose audio goes through noise reduction, looked at in the same way.
     * @param make Makes what does it (see NoiseReducer).
     */
    /** The nodes whose emphasis is corrected (before the noise reduction) */
    void setEmphasis(EmphasisNodes* nodes) { _emphasis = nodes; }

    void setDenoise(DenoiseNodes* nodes, BridgeIn::FilterFactory make) { 
        _denoise = nodes; 
        _denoiseFactory = make; 
    }

    /**
     * Mutes a caller that sends DTMF until it stops transmitting (see 
     * BridgeIn::setDtmfMute()). Its commands still work. Not in the parrot, and not for
     * trunks between hubs.
     */
    void setDtmfMute(bool on) { _dtmfMute = on; }

    /**
     * Noise check: a caller that sends nothing but noise (an open squelch, hash, the buzz of
     * the mains, see NoiseDetector) for periodMs is muted until it stops transmitting. The 
     * transmission that makes it `strikes` of them, each at most forgetMs after the one 
     * before, is the last: when it stops it is told so (only it hears that) and dropped. 
     * Links that we keep up ourselves are muted, but not dropped. Not checked: trunks, 
     * and the nodes and call signs in `ignore`.
     * 
     * A hub (a caller that has at least hubNodes nodes and stations linked behind it) gets
     * more time, as somebody behind it makes the noise: from transmission hubWarnFrom on it 
     * is told so each time and stays, and is still heard meanwhile. The one that makes it 
     * hubStrikes is the last.
     *
     * The transmissions are counted by name (see NoiseBook), so one that is dropped and calls
     * again is dropped after the next one, until its noise is forgotten.
     */
    struct NoiseCheck {
        bool on = false;
        unsigned periodMs = 2000;
        // The least level that is noise (RMS, dBFS)
        float minDb = -36;
        // 0: only muted, never dropped
        unsigned strikes = 3;
        unsigned forgetMs = 60 * 60 * 1000;
        // How much of the noise can be played back to it. It is only kept in memory.
        unsigned clipMs = 3000;
        // $node, $call and $our_node are filled in, and the noise is played where $clip is.
        // Empty: the default.
        std::string warning;
        std::vector<std::string> ignore;
        // 0: hubs are like all others
        unsigned hubNodes = 0;
        // 0: not told before the last time
        unsigned hubWarnFrom = 3;
        // 0: never dropped
        unsigned hubStrikes = 5;
        // As `warning`, and $count is how many there are behind it, $left how many times more 
        // until it is dropped. The first is for those that stay, the second for the last.
        std::string hubWarning, hubDropWarning;
        // One that was dropped may not connect for this long (0: it may at once). In the 
        // warnings $block is how long that is ("60 minutes").
        uint64_t blockMs = 0;
        // Hubs too (not only single nodes)
        bool blockHubs = false;
    };
    /** Who has sent noise, and who is blocked for it */
    NoiseBook& getNoiseBook() { return _noiseBook; }
    void setNoiseCheck(const NoiseCheck& check, const NodeDatabase* nodeDb, 
        const std::vector<std::string>& localNodes);
    /** 
     * The pieces of a noise warning: what is said, filled in, and an empty one where the
     * noise is played (public for tests). 
     */
    static std::deque<std::string> noiseWarningSteps(const std::string& text, const std::string& node,
        const std::string& call, const std::string& ourNode);

    /**
     * Sound files played to the calls in the main channel (see PlaybackQueue).
     * Held files wait until no call in the main channel is transmitting. The 
     * queue must stay valid while the Bridge is running. Null (the default) 
     * means none.
     */
    void setPlayback(PlaybackQueue* playback) { _playback = playback; }

    /**
     * Outbound links (app_rpt ilink). The links file holds the permanent ones,
     * which are dialed when the hub starts and redialed when they drop. Null
     * (the default) means no permanent links. Must stay valid while running.
     */
    void setLinks(LinksFile* links);
    /**
     * The nodes that there are, so that the radio's DTMF commands are carried out as soon
     * as the number is complete. Without it (or for a node that isn't in it) they wait 
     * until no more digits come.
     */
    void setDialList(const NodeDatabase* nodes) { _dialList = nodes; }

    /**
     * The node's allow/deny lists. Read again when the file changes; our own 
     * links to a node on the denylist are refused. Null (the default): none.
     */
    void setLists(NodeLists* lists) { _lists = lists; }

    /**
     * Work handed over from other threads (see HubActions), run every tick.
     */
    void setActions(HubActions* actions) { _actions = actions; }

    /**
     * Only these nodes (or call signs) may use the DTMF link functions (*1, 
     * *2, *3, *71). Empty (the default) means anybody. The permanent ones (*811, *812, 
     * *813) are for the node's own radio and the nodes in this list: nobody else if it is empty.
     */
    void setDtmfLinkNodes(const std::vector<std::string>& nodes) { _dtmfLinkNodes = nodes; }

    /**
     * Connected nodes (or call signs) that never show as transmitting in the manager (AMI) and
     * the "rpt" commands, ex: a node that only links others together. They are heard as usual.
     */
    void setHideKeyed(const std::vector<std::string>& nodes) { 
        _hideKeyed = nodes; 
        for (auto& n : _hideKeyed)
            for (char& c : n)
                c = (char)toupper((unsigned char)c);
    }

    /**
     * Nodes (or call signs) that "disconnect all" (ilink 6, *71) leaves connected,
     * though they aren't permanent links: only ilink 1 (or 11) drops them.
     */
    void setDisconnectAllKeep(const std::vector<std::string>& nodes) { _disconnectAllKeep = nodes; }

    /**
     * DTMF *77 and *78 turn this node's archive on and off: f(true) turns it on,
     * f(false) off, and returns what to say. Only for the nodes in the DTMF link
     * list (setDtmfLinkNodes): with no list, or no f, they do nothing.
     */
    void setDtmfArchive(std::function<std::string(bool)> f) { _dtmfArchive = f; }

    /**
     * Shared channels: how long a spoke keeps a channel call to its core 
     * after the last of its nodes has left that channel.
     */
    void setTrunkChannelIdleSec(unsigned sec) { _trunkChannelIdleSec = sec; }

    /**
     * RX timeout: a connection that transmits for longer than limitSec is
     * muted both ways (nobody hears it, it hears nothing but its own 
     * messages); it gets the message and the others in its channel get the
     * beep. When it unkeys the message is played to it again (half-duplex 
     * nodes miss the first), then it is unmuted. Still transmitting after
     * dropSec: dropped. Trunk calls between hubs never time out.
     *
     * @param limitSec 0 turns it off.
     * @param message / beep Sound to play (48K frames); when empty the text is 
     *   spoken instead; when both are empty a short tone is used for the beep.
     */
    /**
     * Bridging check: a connected node whose link report (the "L" list that ASL
     * nodes send) has nodes in it other than ours (this node, the other local
     * nodes, the nodes connected here) is bringing them into this node. It is 
     * told so (a spoken warning to that call only, from the template) and 
     * dropped graceSec later unless its link report is clean by then. Not 
     * checked: nodes on the bridgeignore list, our permanent links, trunks, apps.
     *
     * The template's $node, $call (from the node list), $nodes, $our_node and 
     * $seconds are filled in.
     */
    void setBridgeCheck(bool on, unsigned graceSec, const std::string& warningTemplate,
        const NodeDatabase* nodeDb, const std::vector<std::string>& localNodes);

    /** The node numbers in a link report that aren't in `ours` (public for tests). */
    /**
     * Loop check: two links that lead to each other (each one's link list has the
     * other, or both have a node that neither of them is) are a loop, and what is said 
     * goes round it. The link that reaches fewer nodes (of two that reach as many,
     * the newer) is told and dropped if it is still there after graceSec. Trunks, 
     * permanent links, this program's own nodes and setLoopKeep's nodes aren't 
     * dropped if the other one can be. Nothing else is exempt (not the bridgeignore list). Links 
     * that would make a loop aren't dialed either.
     */
    void setLoopCheck(bool on, unsigned graceSec);
    /**
     * Loop check: links to these nodes (or call signs) are kept, like permanent 
     * links, if the other link in the loop can be dropped instead.
     */
    void setLoopKeep(const std::vector<std::string>& nodes) { _loopKeep = nodes; }
    /**
     * Broadcast nodes: while one is connected in the main channel, only it and the
     * allowed nodes (numbers or call signs) are heard there. Trunk peers are told,
     * and keep their own callers out too.
     */
    void setBroadcast(const std::vector<std::string>& nodes, const std::vector<std::string>& allowed);
    static std::vector<std::string> bridgedNodes(const std::string& linkReport,
        const std::vector<std::string>& ours);
    /** Fills in a bridging warning (public for tests). */
    static std::string fillBridgeWarning(const std::string& text, const std::string& node,
        const std::string& call, const std::vector<std::string>& nodes, const std::string& ourNode,
        unsigned seconds);

    void setRxTimeout(unsigned limitSec, unsigned dropSec,
        const std::vector<PCM16Frame>& messageAudio, const std::string& messageText,
        const std::vector<PCM16Frame>& beepAudio, const std::string& beepText);

    // ----- Called on the loop thread (directly, or through HubActions) -----

    /** app_rpt ilink 1, 2, 3, 6, 8, 11, 12, 13, 18. @returns What is displayed. */
    std::string ilink(unsigned function, const std::string& node);
    /** DTMF functions as if a caller pressed them (*1, *2, *3, *71, *806, *811, *812, *813). */
    std::string runFunction(const std::string& digits);
    /** DTMF digits to a node that is connected, see NodeActions. */
    std::string sendDtmf(const std::string& node, const std::string& digits);
    /** 
     * *4 (command mode): the node that the digits so far stand for, which must be connected.
     * 0 is the last one (lastLinkNode()). 
     * @returns Empty if there is none, or if more digits could make it another one.
     */
    std::string commandNode(const std::string& digits) const;
    /** 
     * The last node that this one connected to, or was told to connect to, disconnect or
     * command (app_rpt's node 0). If there was none, the only one that is connected.
     */
    std::string lastLinkNode() const;
    /** Can this DTMF command only be this one, whatever is pressed after it? */
    bool isDtmfComplete(const std::string& cmd) const;
    /** *811 (remove), *812 (monitor) or *813 (transceive) and a node: the permanent links */
    static bool isPermanentFunction(const std::string& cmd) {
        return cmd.size() > 4 && cmd.starts_with("*81") && cmd[3] >= '1' && cmd[3] <= '3' &&
            cmd.find_first_not_of("0123456789", 4) == std::string::npos; 
    }
    /** On the network (not the radio, or an EchoLink station) */
    bool isNodeConnected(const std::string& node) const;
    std::string dropNode(const std::string& node);
    std::string moveNode(const std::string& node, unsigned channel);
    std::string listLinks();
    /** The permanent links and how they are doing. @returns false if there is no links file. */
    bool permanentLinks(std::vector<PermanentLinkStatus>& links);

    /**
     * Gives the tap a copy of the audio of every call, every tick (see 
     * BridgeTap). Parrot sessions contribute what the parrot sends the caller 
     * plus the caller's live audio, other calls contribute what they say.
     * The listen channel isn't included. Must be set before the Bridge is
     * running. Pass null to take all of them off. There can be more than one
     * (ex: streaming and the archive): addTap.
     */
    void setTap(BridgeTap* tap) { 
        if (tap == nullptr) _taps.clear(); else addTap(tap); }
    /**
     * Says something to everybody in the main channel when nobody transmits, once (it needs the 
     * playback, see setPlayback()). Left out if that takes more than maxWaitMs. (Any thread)
     */
    void sayWhenClear(const std::string& text, unsigned maxWaitMs);
    /** What each call sends, by itself (ex: AprsDecoder). Null: none */
    void setCallAudio(CallAudio* c) { _callAudio = c; }
    /** Told about every connection that comes up or goes away (not a channel's trunk call) */
    void setConnectTap(std::function<void(const ConnectEvent&)> tap) { _connectTap = tap; }
    void addTap(BridgeTap* tap) {
        if (tap && std::find(_taps.begin(), _taps.end(), tap) == _taps.end()) 
            _taps.push_back(tap); }

    /**
     * The counters that go to the ASL stats server (keyups, TX time, 
     * kerchunks, time outs, commands, keyed state and the connected nodes).
     * Every call is counted separately, so two callers transmitting at the same
     * time for 10 seconds each add 20 seconds. Must be set before the Bridge 
     * is running.
     */
    void setStats(StatsCounters* stats) { _stats = stats; }

    unsigned getCallCount() const;

    /** The active calls that come from one line (ex: the IAX2 line: linked nodes). */
    unsigned getCallCount(unsigned lineId) const;

    /** Those that hear this node: without the ones that it only monitors. */
    unsigned getListenerCount(unsigned lineId) const;

    std::vector<std::string> getConnectedNodes() const;

    /**
     * @returns Effective time of the status document for this call. Used
     * to track changes.
     */
    uint64_t getStatusDocStampMs() const;

    /**
     * @returns The latest live status document in JSON format.
     */
    json getStatusDoc() const;

    /**
     * @returns The latest audio levels in JSON format. Generally used for 
     * UI display.
     */
    json getLevelsDoc() const;

    // ----- MessageConsumer --------------------------------------------------

    void consume(const Message& frame);

    // ----- Runnable2 --------------------------------------------------------
    
    void audioRateTick(uint32_t tickMs);
    void oneSecTick();
    void tenSecTick();

private:

    static constexpr auto RESET_VISITOR = [](BridgeCall& s) { s.reset(); return true; };
    static constexpr auto ACTIVE_PRED = [](const BridgeCall& c) { return c.isActive(); };

    void _visitActiveCalls(std::function<bool(BridgeCall&)> cb);
    void _visitActiveCalls(std::function<bool(const BridgeCall&)> cb) const;

    Log& _log;
    Log& _traceLog;
    Clock& _clock;
    MessageConsumer& _bus;
    const BridgeCall::Mode _defaultMode;
    unsigned _lineId;
    unsigned _ttsLineId;
    unsigned _netTestLineId;
    unsigned _networkDestLineId;
    unsigned _echoLinkLineId = 0;
    std::string _lastLinkNode;
    const NodeDatabase* _dialList = nullptr;
    bool _echoLinkLimiter = false;
    float _echoLinkLimiterDb = -5.0f;
    bool _linkAnnouncements = true;
    RadioSpeech _radioSpeech;
    RadioAudio* _radioAudio = nullptr;
    // The last time that it had something to do
    uint64_t _radioAudioMs = 0;
    // (only used in a tick)
    std::vector<const BridgeCall*> _talkers;
    // When someone was transmitting last (the main channel, with the radio's own receiver)
    uint64_t _talkMs = 0;
    bool _speechMustWait() const;
    void _textMessage(const std::string& text);
    unsigned _statsLineId;
    unsigned _simpleTtsLineId;

    std::string _nodeNumber;
    std::string _greetingText;
    const std::vector<PCM16Frame>* _appGreetingAudio = nullptr;
    unsigned _appGreetingDelayMs = 3000;
    std::string _appGreetingText;
    std::string _appGreetingTextAlone;
    std::vector<std::string> _ownNodes;
    std::function<unsigned(const std::string&)> _ownNodeStations;
    unsigned _appGreetingTextDelayMs = 3000;
    struct PendingGreeting {
        unsigned lineId;
        unsigned callId;
        uint64_t dueMs;
    };
    std::vector<PendingGreeting> _pendingGreetings;
    void _greetingsTick();
    unsigned _connectionCount() const;
    // _connectionCount() and the nodes behind the links (from their link lists)
    unsigned _allConnectionCount() const;

    unsigned _parrotSessionLimitMs = 120 * 1000;
    float _parrotCalToneHz = 1000;
    float _parrotCalToneDbfs = -16;
    unsigned _parrotCalToneMaxMs = 60 * 1000;
    bool _parrotToneDetect = true;
    unsigned _parrotSpeakDelayMs = 500;
    std::string _parrotStatsApiUrl;
    SquelchTrim* _squelchTrim = nullptr;
    DenoiseNodes* _denoise = nullptr;
    EmphasisNodes* _emphasis = nullptr;
    BridgeIn::FilterFactory _denoiseFactory;
    bool _dtmfMute = false;
    PlaybackQueue* _playback = nullptr;
    // This tick's playback audio
    int16_t _playbackFrame[BLOCK_SIZE_48K];
    bool _playbackSet = false;
    // The tap's id for the playback (call slots are below this)
    static constexpr unsigned PLAYBACK_TAP_ID = 100000;
    ParrotSummary _parrotSummary;
    const CallerLanguages* _callerLanguages = nullptr;
    std::unique_ptr<WavArchive> _archive;
    void _reloadParrotSummary();
    // The summary for a language: the summary file's translation next to it
    // (parrot-summary.fr.json for parrot-summary.json), if it has every block
    // that the English one has. English ("en" or empty): _parrotSummary.
    // nullptr if there isn't a whole translation.
    ParrotSummary* _parrotSummaryFor(const std::string& language);
    std::string _parrotSummaryPath;
    struct ParrotTranslation {
        std::unique_ptr<ParrotSummary> summary;
        std::string state;      // what was logged last
        std::string err;        // why the file couldn't be used, the last time it was read
    };
    std::map<std::string, ParrotTranslation> _parrotTranslations;
    std::string _parrotLevelAudioDir;
    std::map<int, std::string> _parrotLevelAudioLast;
    std::vector<std::string> _parrotLevelAudioFiles(int level) const;
    bool _parrotListenEnabled = false;
    std::string _parrotListenPrompt;
    // (not set: the summary's parrot.back block)
    std::string _parrotListenExitPrompt;
    bool _parrotListenExitPromptSet = false;
    bool _parrotEchoEnabled = true;
    unsigned _parrotEchoJitterMs = 60;
    unsigned _jbMinMs = 200, _jbMaxMs = 200;
    bool _parrotListenStream = false;
    // Gain applied to the parrot audio while a listener is talking
    float _parrotListenDuckGain = 0.1f;
    // The current gain, which moves toward the target a frame at a time
    float _parrotListenGain = 1.0f;
    uint64_t _lastListenTalkMs = 0;

    void _mixListenChannel(uint32_t tickMs);
    void _runTap();
    void _moveToChannel(BridgeCall& call, unsigned channel);
    unsigned _othersInChannel(const BridgeCall& call) const;
    std::string _hereText(const BridgeCall& call) const;
    void _channelsOneSecTick();

    // ----- Links (BridgeLinks.cpp)
    struct PendingLink {
        std::string node;
        std::string target;
        char mode = 'T';
        time_t since = 0;
    };
    struct Redial {
        time_t next = 0;
        unsigned backoffSec = 5;
    };
    void _dial(const std::string& node, const std::string& target, char mode);
    bool _connectedTo(const std::string& node) const;
    void _dropCallOf(BridgeCall& call);
    void _linksOneSecTick();
    void _linkCallStarted(BridgeCall& call);
    void _linkCallFailed(const std::string& target);
    void _refreshPermanent();
    bool _isPermanentLink(const std::string& node) const;
    void _listsCheck();
    std::vector<std::pair<unsigned, unsigned>> _listsDropped;
    bool _dtmfLinkAllowed(const BridgeCall& call) const;
    // ----- Bridging check (BridgeBridging.cpp)
    void _bridgeCheckTick();
    void _noiseCheckTick();
    void _noiseHeard(BridgeCall& call, bool buzz);
    // Is it a hub to the noise check? (Once it was, it is until its noise is forgotten.)
    bool _noiseIsHub(BridgeCall& call) const;
    // Is it blocked when it is dropped?
    bool _noiseBlocks(BridgeCall& call) const;
    bool _isOwnNode(const std::string& node) const;
    NoiseCheck _noise;
    NoiseBook _noiseBook;
    void _loopCheckTick();
    // Tells the radio about the nodes that come and go behind the links
    void _farNodesTick();
    void _farHeard(const BridgeCall& call, const std::string& text);
    std::string _farParent(const std::string& node, uint64_t now) const;
    std::string _farPlace(const std::string& parent, const std::string& link, bool came) const;
    void _farSay(const std::string& text);
    void _farDrop();
    std::string _farName(const std::string& node) const;
    struct FarLink { std::string node; uint64_t startMs = 0, listMs = 0; bool settled = false; };
    struct FarNode { 
        uint64_t sinceMs = 0, seenMs = 0; 
        // The direct links that it is behind
        std::set<std::string> links;
        // The node that it is linked to (empty: not known)
        std::string parent;
    };
    // One that is to be announced, the direct link that it is behind, and its parent
    struct FarNews { std::string node, link, parent; };
    std::map<std::string, FarLink> _farLinks;
    std::map<std::string, FarNode> _farNodes;
    // To be said together, and since when they wait
    std::vector<FarNews> _farCame, _farGone;
    // What the nodes said lately about links that came up (both nodes) and went away
    // (the node that went, and the one that said so)
    struct FarHeard { std::string a, b; bool up; uint64_t ms; };
    std::vector<FarHeard> _farHeardLately;
    uint64_t _farSayMs = 0;
    // The link that a node is already in the network behind (empty: it isn't)
    std::string _networkBehind(const std::string& node) const;
    // A node or call sign in a list (call signs in any case)
    static bool inNodeList(const std::vector<std::string>& list, const std::string& node);
    bool _loopCheck = false;
    unsigned _loopGraceSec = 20;
    // Loops that nothing can be done about, and links that aren't dialed: logged once
    std::string _loopStuck;
    std::map<std::string, std::string> _loopNotDialed;
    bool _bridgeCheck = false;
    unsigned _bridgeGraceSec = 60;
    std::string _bridgeWarning;
    const NodeDatabase* _nodeDb = nullptr;
    std::vector<std::string> _localNodes;

    // ----- Broadcasts (BridgeTrunks.cpp)
    struct PeerBroadcast {
        std::vector<std::string> on;
        std::vector<std::string> allowed;
        time_t heardAt = 0;
    };
    void _broadcastTick();
    void _broadcastText(BridgeCall& from, const std::string& text);
    bool _isTrunkUp(const std::string& peer) const;
    std::vector<std::string> _bcNodes;
    std::vector<std::string> _bcAllowed;
    // trunk peer -> the broadcasts it said there are
    std::map<std::string, PeerBroadcast> _bcPeers;
    // trunk peer -> what it was last told, and when
    std::map<std::string, std::pair<std::string, time_t>> _bcSent;
    std::string _bcLogged;

    // ----- RX timeout (BridgeRxTimeout.cpp)
    void _rxTimeoutTick();
    void _rxTimeoutMessage(BridgeCall& call);
    unsigned _rxLimitSec = 0;
    unsigned _rxDropSec = 600;
    std::vector<PCM16Frame> _rxMessageAudio;
    std::string _rxMessageText;
    std::vector<PCM16Frame> _rxBeepAudio;
    std::string _rxBeepText;

    // ----- Trunks between hubs: shared channels (BridgeTrunks.cpp)
    struct RemoteMember {
        std::string node;
        std::string hub;
        std::string talker;
    };
    struct ChannelDial {
        time_t pendingSince = 0;
        time_t next = 0;
        unsigned backoffSec = 5;
        time_t emptySince = 0;
    };
    void _trunksOneSecTick();
    void _trunkText(BridgeCall& from, const std::string& text);
    void _trunkCallStarted(BridgeCall& call);
    void _trunkSendMembers();
    unsigned _remoteInChannel(unsigned channel) const;
    std::vector<StatsCounters::ChannelInfo> _channelRoster() const;
    // trunk peer (hub) -> channel -> who is there (as that hub said)
    std::map<std::string, std::map<unsigned, std::vector<RemoteMember>>> _peerMembers;
    std::map<std::string, std::string> _membersSent;
    std::map<std::string, time_t> _membersSentAt;
    std::map<unsigned, ChannelDial> _chanDial;
    unsigned _trunkChannelIdleSec = 60;
    bool _trunkWarned = false;

    LinksFile* _links = nullptr;
    NodeLists* _lists = nullptr;
    HubActions* _actions = nullptr;
    std::vector<std::string> _dtmfLinkNodes;
    std::vector<std::string> _hideKeyed;
    std::vector<std::string> _disconnectAllKeep;
    std::vector<std::string> _loopKeep;
    std::function<std::string(bool)> _dtmfArchive;
    std::vector<PendingLink> _pending;
    std::map<std::string, Redial> _redial;
    std::vector<std::string> _permanentNodes;
    static constexpr unsigned MAX_CHANNELS = 99;
    unsigned _maxChannel = 0;
    unsigned _channelIdleMs = 0;
    uint64_t _channelActiveMs[MAX_CHANNELS + 1] = { 0 };
    void _publishStatus();
    StatsCounters::NodeStatus _lastStatus;
    bool _lastStatusSet = false;

    std::vector<BridgeTap*> _taps;
    CallAudio* _callAudio = nullptr;
    // What sayWhenClear() was given. The first one is being made into speech if _sayAllAsked.
    struct SayAll { std::string text; unsigned maxWaitMs; };
    std::mutex _sayAllMutex;
    std::deque<SayAll> _sayAll;
    // (these only in the main thread)
    bool _sayAllAsked = false;
    uint64_t _sayAllAskedMs = 0;
    std::vector<int16_t> _sayAllPcm;
    void _sayAllTick();
    void _sayAllSpeech(const Message& msg);
    std::function<void(const ConnectEvent&)> _connectTap;
    void _connectEvent(const BridgeCall& call, bool up);
    StatsCounters* _stats = nullptr;
    std::vector<std::string> _kerchunkFilterNodes;
    unsigned _kerchunkFilterDelayMs;

    fixedvector<BridgeCall> _calls;

    // The last time a change was made to the call list (i.e. started or 
    // ended a call);
    uint64_t _lastCallListChangeMs;

    // (N2DYI's levels, from the average in dBFS: way too high, critically high, high, good, 
    // low, very low, and nothing heard. The original parrot has -2, -5, -9, -12 from the peak.)
    std::vector<int> _parrotLevelThresholds = { -16, -19, -22, -30, -39, -59 };
    bool _parrotLevelFromAverage = true;
    unsigned _parrotMinRecordMs = 1000;
    bool _parrotStreamGreetings = false;

    std::string _statusMessageText;
    uint64_t _statusMessageUpdateMs = 0;
    unsigned _statusMessageLevel = 0;

    uint64_t _maxTickUs = 0;
    const bool _parrotConference;
};

// #### TODO: CAN WE CONSOLIDATE THE CONFIG POLLER WITH THIS?

/**
 * A utility that polls for changes to the status document and fires a lambda
 * callback whenever something new is available. Would probably be used to 
 * keep UIs up to date efficiently.
 */
class BridgeStatusDocPoller : public Runnable2 {
public:

    /**
     * @param maxIntervalMs The maximum interval that is allowed before a
     * event will be fired.
     */
    BridgeStatusDocPoller(Log& log, Clock& clock, const Bridge& bridge, 
        unsigned maxIntervalMs,
        std::function<void(const json& doc)> cb) 
    :   _log(log), _clock(clock), _bridge(bridge), _maxIntervalMs(maxIntervalMs), 
        _cb(cb) { }

    // ----- Runnable2 ----------------------------------------------------

    void quarterSecTick() {     
        uint64_t stampMs = _bridge.getStatusDocStampMs();
        if (stampMs > _lastUpdateMs) {
            _lastUpdateMs = stampMs;
            _cb(_bridge.getStatusDoc());
        }
    }

    void tenSecTick() {     
        uint64_t stampMs = _bridge.getStatusDocStampMs();
        _lastUpdateMs = stampMs;
        _cb(_bridge.getStatusDoc());
    }

private:

    Log& _log;
    Clock& _clock;
    const Bridge& _bridge;
    const unsigned _maxIntervalMs;
    const std::function<void(const json& doc)> _cb;

    uint64_t _lastUpdateMs = 0;
};

    }
}
