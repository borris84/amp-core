/**
 * Copyright (C) 2026, Ampersand project contributors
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

#include <ctime>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "SquelchTrim.h"
#include "PlaybackQueue.h"
#include "HubActions.h"
#include "NodeLists.h"
#include "StatsCounters.h"

namespace kc1fsz {
    namespace amp {

/**
 * The text commands that a script can send to a running node, laid out the
 * way that Asterisk's app_rpt prints them, so that scripts written for
 * "asterisk -rx" can be pointed at this node instead:
 *
 *   rpt show variables <node>   The RPT_* variables (RPT_RXKEYED, RPT_TXKEYED,
 *                               RPT_ETXKEYED, RPT_AUTOPATCHUP, RPT_LINKS, 
 *                               RPT_NUMLINKS, RPT_ALINKS, RPT_NUMALINKS)
 *   rpt stats <node>            Statistics: keyups, TX time, kerchunks, 
 *                               time outs, commands, connected nodes
 *   squelch trim                The squelch trim (milliseconds cut off the end of 
 *                               the transmissions) of every node that has one
 *   rpt show registrations      The registration of each node (json at the end: as JSON)
 *   squelch trim <node>         The trim of a node
 *   squelch trim <node> <ms>    Sets the trim of a node (off, or 0, takes it away)
 *   squelch trim reload         Reads the file of trims again
 *   emphasis                    The nodes whose emphasis is corrected
 *   emphasis <node> [deemph|preemph|off]  Shows it for a node, or sets it
 *   emphasis reload             Reads the file of them again
 *   denoise                     The nodes that have noise reduction
 *   denoise <node> [on|off]     Shows it for a node, or turns it on or off
 *   denoise reload              Reads the file of them again
 *   rpt playback <node> [-h] <file> [[-h] <file> ...]
 *                               Plays sound files to the conference (the
 *                               files after -h wait until nobody is 
 *                               transmitting). "playback" works too.
 *   playback                    What is playing and waiting
 *   playback stop               Stops it and empties the queue
 *   rpt cmd <node> ilink <n> [<node>]   app_rpt's link functions (with actions)
 *   rpt fun <node> <digits>     DTMF functions (*1, *2, *3, *71) as if pressed
 *   rpt nodes <node>            The connected nodes
 *   rpt lstats <node>           The connections (peer, direction, time, state)
 *   calls                       Every call: node, mode, channel, keyed, peer, time
 *   call drop <node>            Drops a node's calls
 *   call channel <node> <n>     Moves a node to a channel (0 is the main channel)
 *   links                       The permanent links and how they are doing
 *   channels                    Who is in each channel, network-wide (shared channels)
 *   core show version, core show uptime [seconds]
 *   database put|del|get|show|deltree allowlist/<node> ...   ASL3's lists
 *   database sync <list>/<node> {json}   Replaces a whole list (amp-central)
 *   lists                       The policies and the lists (lists json: as JSON)
 * The hub's own commands (playback, squelch trim, calls, call, links) also 
 * work with "rpt " in front (some tools only let rpt commands through).
 *   help                        The commands
 *
 * RPT_RXKEYED is 1 while any connection is transmitting to us, RPT_TXKEYED 
 * while we are sending audio to any connection. RPT_ETXKEYED and 
 * RPT_AUTOPATCHUP are always 0 (no external transmitter or autopatch).
 */
class NodeCommands {
public:

    /**
     * @param nodeNumber The node. If it is empty then the number that is set in
     *   the counters is used (for programs that get it from a configuration
     *   that can change).
     * @param counters The state that the Bridge publishes. Must outlive this.
     * @param startTime When the program started (for the uptime).
     */
    NodeCommands(const std::string& nodeNumber, const StatsCounters& counters,
        time_t startTime);

    /**
     * @param line A command, ex: "rpt show variables 61057".
     * @returns What is displayed (always ends with a newline).
     */
    std::string execute(const std::string& line) const;

    /**
     * Turns on the squelch trim commands.
     * @param allowChanges If false the trims can be looked at but not changed
     * (this is so when anybody on the machine can write to the socket).
     */
    void setSquelchTrim(SquelchTrim* trims, bool allowChanges) { 
        _trims = trims; 
        _allowTrimChanges = allowChanges; 
    }

    /** Turns on the noise reduction commands, in the same way. */
    void setEmphasis(EmphasisNodes* nodes, bool allowChanges) { 
        _emphasis = nodes; 
        _allowEmphasisChanges = allowChanges; 
    }

    void setDenoise(DenoiseNodes* nodes, bool allowChanges) { 
        _denoise = nodes; 
        _allowDenoiseChanges = allowChanges; 
    }

    /**
     * Turns on the playback commands.
     * @param allowChanges If false only the status can be looked at.
     */
    void setPlayback(PlaybackQueue* playback, bool allowChanges) {
        _playback = playback;
        _allowPlayback = allowChanges;
    }

    /**
     * Turns on the link and call commands (ilink, rpt fun, call drop/channel).
     * @param allowChanges If false only what doesn't change anything works.
     */
    void setActions(NodeActions* actions, bool allowChanges) {
        _actions = actions;
        _allowActions = allowChanges;
    }

    /**
     * Turns on the allow/deny list commands (ASL3's "database ... allowlist/<node>").
     * @param allowChanges If false the lists can be looked at but not changed.
     */
    void setLists(NodeLists* lists, bool allowChanges) { _lists = lists; _allowLists = allowChanges; }

    /**
     * Commands of a part of the program of its own (ex: "echolink ..."):
     * a line whose first word (after an optional "rpt") is word goes to f.
     * @param help Lines for "help" (each ends with a newline).
     */
    using Extension = std::function<std::string(const std::vector<std::string>& words,
        bool canChange)>;
    void addExtension(const std::string& word, const std::string& help, Extension f) {
        _extensions.push_back({ word, help, std::move(f) });
    }
    /** What "core show version" says. */
    void setVersion(const std::string& v) { _version = v; }

    /**
     * Same as execute(), for a caller that isn't the socket (AMI): changes 
     * are allowed if canChange is true, whatever the socket's permissions.
     */
    std::string execute(const std::string& line, bool canChange) const;

    // app_rpt's AMI RptStatus replies, without the Response/ActionID lines
    static std::string formatXStat(const std::string& node, 
        const StatsCounters::NodeStatus& status, time_t now);
    static std::string formatSawStat(const std::string& node, 
        const StatsCounters::NodeStatus& status, time_t now);
    static std::string formatLstats(const StatsCounters::NodeStatus& status, time_t now);
    static std::string formatNodes(const StatsCounters::NodeStatus& status);
    static std::string formatChannels(const StatsCounters::NodeStatus& status);
    static std::string formatCalls(const StatsCounters::NodeStatus& status, time_t now);

    static std::string formatVariables(const std::string& node, 
        const StatsCounters::NodeStatus& status);

    static std::string formatStats(const std::string& node, 
        const StatsCounters::NodeStatus& status, const StatsCounters::Snapshot& s,
        const std::string& lastCommand, long uptimeSec);

private:

    struct Ext {
        std::string word;
        std::string help;
        Extension f;
    };
    std::vector<Ext> _extensions;

    std::string _node() const;
    std::string _squelchTrim(const std::vector<std::string>& w) const;
    std::string _emphasisCommand(const std::vector<std::string>& w) const;
    std::string _denoiseCommand(const std::vector<std::string>& w) const;

    std::string _playbackCommand(const std::vector<std::string>& args) const;
    std::string _execute(const std::vector<std::string>& w, const std::string& line) const;
    std::string _hubCommand(const std::vector<std::string>& w) const;
    std::string _refused(const char* what) const;
    std::string _database(const std::vector<std::string>& w, const std::string& line) const;
    std::string _listsCommand(const std::vector<std::string>& w) const;
    NodeLists* _lists = nullptr;
    bool _allowLists = false;
    // From the socket the flags decide; from AMI the user does
    bool _changesAllowed(bool socketAllows) const { return _perUser ? _canChange : socketAllows; }

    NodeActions* _actions = nullptr;
    bool _allowActions = false;
    std::string _version = "Ampersand";
    // Set for the length of one execute(line, canChange)
    mutable bool _canChange = true;
    mutable bool _perUser = false;
    mutable std::mutex _executeMutex;

    SquelchTrim* _trims = nullptr;
    EmphasisNodes* _emphasis = nullptr;
    bool _allowEmphasisChanges = false;
    DenoiseNodes* _denoise = nullptr;
    bool _allowDenoiseChanges = false;
    PlaybackQueue* _playback = nullptr;
    bool _allowPlayback = false;
    bool _allowTrimChanges = false;

    const std::string _nodeConfigured;
    const StatsCounters& _counters;
    const time_t _startTime;
};

    }
}
