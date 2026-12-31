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
#include <memory>
#include <string>

#include "ControlServer.h"
#include "NodeCommands.h"
#include "StatsCounters.h"

namespace kc1fsz {

class Log;

    namespace amp {

/**
 * The local command socket of a node (what scripts use instead of 
 * "asterisk -rx"), set up from the environment:
 *
 *   AMP_CONTROL_SOCKET       Where the socket is. OFF turns it off. The default 
 *                            is the one passed to startFromEnv().
 *   AMP_CONTROL_SOCKET_MODE  Permissions in octal (default 660). Use 666 to let
 *                            any user on the machine query the node.
 */
class NodeControl {
public:

    NodeControl(Log& log, const std::string& nodeNumber, const StatsCounters& counters);
    ~NodeControl();

    /**
     * @param defaultPath Used when neither overridePath nor AMP_CONTROL_SOCKET 
     *   is set.
     * @param overridePath For example from a command line argument. It wins over
     *   AMP_CONTROL_SOCKET (OFF still turns it off).
     * @returns True if the socket is up. A failure is logged once and is
     *   not fatal.
     */
    bool startFromEnv(const std::string& defaultPath, const std::string& overridePath = "");

    bool start(const std::string& path, unsigned mode);

    /**
     * Makes the squelch trim commands available (before start()). The trims
     * can only be changed if the socket isn't one that anybody can write to.
     */
    void setSquelchTrim(SquelchTrim* trims) { _trims = trims; _commands.setSquelchTrim(trims, false); }

    /** The same for the noise reduction commands. */
    void setEmphasis(EmphasisNodes* nodes) { _emphasis = nodes; _commands.setEmphasis(nodes, false); }
    void setDenoise(DenoiseNodes* nodes) { _denoise = nodes; _commands.setDenoise(nodes, false); }

    /** Turns on the playback commands. Call before start(). */
    void setPlayback(PlaybackQueue* playback) { _playback = playback; _commands.setPlayback(playback, false); }

    /** Turns on the link and call commands. Call before start(). */
    void setActions(NodeActions* actions) { _actions = actions; _commands.setActions(actions, false); }

    /** Turns on the allow/deny list commands. Call before start(). */
    void setLists(NodeLists* lists) { _lists = lists; _commands.setLists(lists, false); }

    void setVersion(const std::string& v) { _commands.setVersion(v); }

    /** The commands (thread-safe), for AMI. */
    const NodeCommands& commands() const { return _commands; }
    NodeCommands& commands() { return _commands; }

    /**
     * Several nodes: the socket's commands go here instead (ex: a NodeDirectory).
     * Call before start().
     */
    void setDispatcher(std::function<std::string(const std::string&)> d) { _dispatcher = d; }

    /**
     * The socket's permissions from AMP_CONTROL_SOCKET_MODE (default 660).
     * Changes are only allowed when the socket isn't one that anyone can write to.
     */
    static unsigned modeFromEnv(Log& log);
    static bool modeAllowsChanges(unsigned mode) { return (mode & 0002) == 0; }

    void stop();

private:

    Log& _log;
    NodeCommands _commands;
    SquelchTrim* _trims = nullptr;
    EmphasisNodes* _emphasis = nullptr;
    DenoiseNodes* _denoise = nullptr;
    PlaybackQueue* _playback = nullptr;
    NodeActions* _actions = nullptr;
    NodeLists* _lists = nullptr;
    std::unique_ptr<ControlServer> _server;
    std::function<std::string(const std::string&)> _dispatcher;
};

    }
}
