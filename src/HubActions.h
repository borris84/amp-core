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

#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace kc1fsz {
    namespace amp {

/**
 * Runs work on the thread that owns the calls (the event loop), for the
 * threads that take commands (the control socket, AMI). The loop thread
 * calls runPending() every tick.
 */
class HubActions {
public:

    using Task = std::function<std::string()>;

    /**
     * Runs the task on the loop thread and waits for what it returns.
     * (Any thread but the loop thread.)
     * @returns What the task returned, or a message if the loop didn't get
     *   to it in time.
     */
    std::string run(Task task, unsigned timeoutMs = 3000);

    /** Runs what is waiting. (The loop thread) */
    void runPending();

private:

    struct Item {
        Task task;
        std::promise<std::string> result;
    };

    std::mutex _mutex;
    std::deque<std::shared_ptr<Item>> _items;
};

/**
 * What a node can be told to do about its connections (app_rpt's ilink and
 * the DTMF functions). The text commands (NodeCommands) use this; the hub
 * implements it. All of it is thread-safe.
 */
/** A permanent link and how it is doing (NodeActions::permanentLinks()). */
struct PermanentLinkStatus {
    std::string node;
    // T transceive, R monitor
    char mode = 'T';
    bool trunk = false;
    // An explicit target (iax:user@host:port/node,secret), if it has one
    std::string target;
    // connected, connecting, down, or "down, dialing again in N s"
    std::string state;
};

class NodeActions {
public:
    virtual ~NodeActions() { }

    /**
     * app_rpt ilink: 1 disconnect, 2 monitor, 3 transceive, 6 disconnect all,
     * 8 local monitor, and 11, 12, 13, 18 for the permanent forms.
     * @returns What is displayed.
     */
    virtual std::string ilink(unsigned function, const std::string& node) = 0;

    /** A string of DTMF functions, as if a caller had pressed them (rpt fun). */
    virtual std::string function(const std::string& digits) = 0;

    /** Drops every call from a node (or call sign). */
    virtual std::string dropCall(const std::string& node) = 0;

    /** Moves a node's calls to a channel (0 is the main channel). */
    virtual std::string moveToChannel(const std::string& node, unsigned channel) = 0;

    /** The permanent links (the links file) and how they are doing. */
    virtual std::string listLinks() = 0;
    /** 
     * The permanent links, for a page (listLinks() is the same as text).
     * @returns false if there are none to have (no links file).
     */
    virtual bool permanentLinks(std::vector<PermanentLinkStatus>& links) { return false; }

    /** 
     * Sends DTMF digits to a node that is connected ("": the only one there is). 
     * @returns What is displayed, starting with "Sent" if they were. Empty if node is "" 
     * and nothing is connected.
     */
    virtual std::string sendDtmf(const std::string& node, const std::string& digits) { 
        return "DTMF can't be sent here.\n"; }
};

    }
}
