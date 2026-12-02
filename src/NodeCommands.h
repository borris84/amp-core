/**
 * Copyright (C) 2026, Ampersand project contributors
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
#include <string>
#include <vector>

#include "SquelchTrim.h"
#include "PlaybackQueue.h"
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
 *   squelch trim <node>         The trim of a node
 *   squelch trim <node> <ms>    Sets the trim of a node (off, or 0, takes it away)
 *   squelch trim reload         Reads the file of trims again
 *   rpt playback <node> [-h] <file> [[-h] <file> ...]
 *                               Plays sound files to the conference (the
 *                               files after -h wait until nobody is 
 *                               transmitting). "playback" works too.
 *   playback                    What is playing and waiting
 *   playback stop               Stops it and empties the queue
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

    /**
     * Turns on the playback commands.
     * @param allowChanges If false only the status can be looked at.
     */
    void setPlayback(PlaybackQueue* playback, bool allowChanges) {
        _playback = playback;
        _allowPlayback = allowChanges;
    }

    static std::string formatVariables(const std::string& node, 
        const StatsCounters::NodeStatus& status);

    static std::string formatStats(const std::string& node, 
        const StatsCounters::NodeStatus& status, const StatsCounters::Snapshot& s,
        const std::string& lastCommand, long uptimeSec);

private:

    std::string _node() const;
    std::string _squelchTrim(const std::vector<std::string>& w) const;

    std::string _playbackCommand(const std::vector<std::string>& args) const;

    SquelchTrim* _trims = nullptr;
    PlaybackQueue* _playback = nullptr;
    bool _allowPlayback = false;
    bool _allowTrimChanges = false;

    const std::string _nodeConfigured;
    const StatsCounters& _counters;
    const time_t _startTime;
};

    }
}
