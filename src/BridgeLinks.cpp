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
 *
 * The Bridge's outbound links: app_rpt's ilink functions, permanent links
 * that are redialed, and monitor links. Everything here runs on the loop
 * thread.
 */
#include <algorithm>
#include <cstring>

#include "kc1fsz-tools/Log.h"
#include "kc1fsz-tools/Common.h"

#include "Bridge.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

// How long a link that was dialed is shown as connecting
static const time_t CONNECT_TIMEOUT_SEC = 30;
static const unsigned REDIAL_MIN_SEC = 5;
static const unsigned REDIAL_MAX_SEC = 60;

void Bridge::setLinks(LinksFile* links) {
    _links = links;
    _refreshPermanent();
}

void Bridge::_refreshPermanent() {
    _permanentNodes.clear();
    if (_links)
        for (const auto& l : _links->all())
            _permanentNodes.push_back(l.node);
}

bool Bridge::_isPermanentLink(const string& node) const {
    return std::find(_permanentNodes.begin(), _permanentNodes.end(), node) != _permanentNodes.end();
}

bool Bridge::_connectedTo(const string& node) const {
    for (unsigned i = 0; i < _calls.size(); i++)
        if (_calls[i].isActive() && !_calls[i].isPermanent() && !_calls[i].isTrunkChannel() &&
            _calls[i].getRemoteNodeNumber() == node)
            return true;
    return false;
}

void Bridge::_dial(const string& node, const string& target, char mode) {
    const string t = target.empty() ? node : target;
    _log.info("Link: dialing %s (%s)%s", node.c_str(), mode == 'R' ? "monitor" : "transceive",
        t != node ? (" at " + t).c_str() : "");
    _pending.erase(std::remove_if(_pending.begin(), _pending.end(),
        [&node](const PendingLink& p) { return p.node == node; }), _pending.end());
    PendingLink p;
    p.node = node;
    p.target = t;
    p.mode = mode;
    p.since = time(nullptr);
    _pending.push_back(p);

    PayloadCall payload;
    strcpyLimited(payload.localNumber, _nodeNumber.c_str(), sizeof(payload.localNumber));
    strcpyLimited(payload.targetNumber, t.c_str(), sizeof(payload.targetNumber));
    MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_NODE,
        sizeof(payload), (const uint8_t*)&payload, 0, 0);
    // 3 and 6 digits: an EchoLink station
    const bool echoLink = _echoLinkLineId && t.size() == 7 && t[0] == '3' &&
        t.find_first_not_of("0123456789") == string::npos;
    msg.setDest(echoLink ? _echoLinkLineId : _networkDestLineId, Message::UNKNOWN_CALL_ID);
    _bus.consume(msg);
}

void Bridge::_dropCallOf(BridgeCall& call) {
    MessageEmpty msg = MessageEmpty::signal(Message::SignalType::DROP_CALL);
    msg.setDest(call._lineId, call._callId);
    _bus.consume(msg);
}

/**
 * A call has started: if it's a link we dialed (or one in the links file)
 * it gets its mode.
 */
void Bridge::_linkCallStarted(BridgeCall& call) {
    if (call.isTrunkChannel()) {
        _trunkCallStarted(call);
        return;
    }
    const string node = call.getRemoteNodeNumber();
    char mode = 0;
    for (auto it = _pending.begin(); it != _pending.end(); ++it)
        if (it->node == node) {
            mode = it->mode;
            _pending.erase(it);
            break;
        }
    LinksFile::Link l;
    if (!mode && _links && _links->find(node, l))
        mode = l.mode;
    if (mode == 'R') {
        call.setMonitor(true);
        _log.info("Link: %s is a monitor link (it doesn't hear us)", node.c_str());
    }
    auto r = _redial.find(node);
    if (r != _redial.end())
        r->second.backoffSec = REDIAL_MIN_SEC;
}

void Bridge::_linkCallFailed(const string& target) {
    _pending.erase(std::remove_if(_pending.begin(), _pending.end(),
        [&target](const PendingLink& p) {
            return p.target.compare(0, target.size(), target) == 0 ||
                p.node == LinksFile::nodeOf(target);
        }), _pending.end());
}

/**
 * A caller that the lists don't let in any more (put on the denylist, or taken off
 * the allowlist with the allowlist policy) is dropped, as it would be refused if it
 * called now. Only calls that came in over the network: not ones we made (links,
 * which the links file decides), not trunks, not links between this program's own
 * nodes, not the radio, not EchoLink's (its line checks its own lists).
 */
void Bridge::_listsCheck() {
    // (a dropped call is active until its line says it has ended: once is enough)
    _listsDropped.erase(std::remove_if(_listsDropped.begin(), _listsDropped.end(),
        [this](const pair<unsigned, unsigned>& d) {
            for (unsigned i = 0; i < _calls.size(); i++)
                if (_calls[i].isActive() && _calls[i]._lineId == d.first && _calls[i]._callId == d.second)
                    return false;
            return true;
        }), _listsDropped.end());
    for (unsigned i = 0; i < _calls.size(); i++) {
        BridgeCall& c = _calls[i];
        if (std::find(_listsDropped.begin(), _listsDropped.end(),
            make_pair(c._lineId, c._callId)) != _listsDropped.end())
            continue;
        if (!c.isActive() || c._lineId != _networkDestLineId || c.isOriginated() ||
            c.isTrunk() || c.isPermanent())
            continue;
        const string who = c.getRemoteNodeNumber();
        if (who.empty() || std::find(_ownNodes.begin(), _ownNodes.end(), who) != _ownNodes.end() ||
            _isPermanentLink(who))
            continue;
        string why;
        if (!_lists->admits(c.isAppClient(), who, why)) {
            _log.info("Lists: %s dropped: %s", who.c_str(), why.c_str());
            _dropCallOf(c);
            _listsDropped.push_back(make_pair(c._lineId, c._callId));
        }
    }
}

void Bridge::_linksOneSecTick() {
    const time_t now = time(nullptr);

    if (_lists) {
        string err;
        if (_lists->reloadIfChanged(err))
            _log.info("Lists read again from %s", _lists->getPath().c_str());
        else if (!err.empty())
            _log.error("Lists file not used, the lists stay as they were: %s", err.c_str());
        _listsCheck();
    }

    if (_links) {
        string err;
        if (_links->reloadIfChanged(err)) {
            _log.info("Links read again from %s (%u permanent)", _links->getPath().c_str(),
                (unsigned)_links->all().size());
            _refreshPermanent();
        } else if (!err.empty())
            _log.error("Links file not used, the links stay as they were: %s", err.c_str());
    }

    // Dials that never came up
    _pending.erase(std::remove_if(_pending.begin(), _pending.end(),
        [this, now](const PendingLink& p) {
            if (now - p.since < CONNECT_TIMEOUT_SEC)
                return false;
            _log.info("Link: %s didn't connect", p.node.c_str());
            return true;
        }), _pending.end());

    if (!_links)
        return;
    // (not before the node has its number: amp-server learns it from its
    // configuration, a moment after it starts)
    if (_nodeNumber.empty())
        return;
    // Permanent links that aren't up are dialed again, less and less often
    for (const auto& l : _links->all()) {
        if (_connectedTo(l.node)) {
            _redial[l.node].backoffSec = REDIAL_MIN_SEC;
            _redial[l.node].next = 0;
            continue;
        }
        bool pending = false;
        for (const auto& p : _pending)
            if (p.node == l.node)
                pending = true;
        if (pending)
            continue;
        Redial& r = _redial[l.node];
        if (now < r.next)
            continue;
        // It's in the network already, behind another link: this would make a loop
        const string behind = l.mode == 'T' && !l.trunk ? _networkBehind(l.node) : "";
        if (!behind.empty()) {
            if (_loopNotDialed[l.node] != behind)
                _log.info("Loop: permanent link %s isn't dialed while it is linked through %s",
                    l.node.c_str(), behind.c_str());
            _loopNotDialed[l.node] = behind;
            continue;
        }
        _loopNotDialed.erase(l.node);
        _dial(l.node, l.target, l.mode);
        r.next = now + r.backoffSec;
        r.backoffSec = std::min(REDIAL_MAX_SEC, r.backoffSec * 2);
    }
    // Forget the ones that aren't permanent any more
    for (auto it = _redial.begin(); it != _redial.end(); )
        it = _isPermanentLink(it->first) ? std::next(it) : _redial.erase(it);
}

string Bridge::ilink(unsigned function, const string& arg) {

    const bool permanent = function > 10;
    const unsigned f = permanent ? function - 10 : function;
    if (f == 6 && !permanent) {
        unsigned n = 0;
        string kept;
        for (unsigned i = 0; i < _calls.size(); i++) {
            BridgeCall& c = _calls[i];
            if (!c.isActive() || c.isPermanent() || _isPermanentLink(c.getRemoteNodeNumber()))
                continue;
            // (only ilink 1 drops these)
            if (inNodeList(_disconnectAllKeep, c.getRemoteNodeNumber())) {
                kept += (kept.empty() ? "" : ", ") + c.getRemoteNodeNumber();
                continue;
            }
            _dropCallOf(c);
            n++;
        }
        _pending.clear();
        _log.info("Link: disconnect all (%u)%s%s", n, kept.empty() ? "" : ", kept: ", kept.c_str());
        return "Disconnecting " + to_string(n) + " connection" + (n == 1 ? "" : "s") +
            " (permanent links stay" + (kept.empty() ? "" : ", and " + kept) + ").\n";
    }
    if (f != 1 && f != 2 && f != 3 && f != 8)
        return "ilink " + to_string(function) + " isn't supported (1, 2, 3, 6, 8, 11, 12, 13, 18).\n";
    if (arg.empty() || arg == "0")
        return "ilink " + to_string(function) + " needs a node.\n";
    // A node number, or a full target (iax:user@host:port/node,secret)
    const string node = LinksFile::nodeOf(arg);
    const string target = (node == arg) ? "" : arg;
    if (!LinksFile::validNode(node))
        return "\"" + arg + "\" isn't a node.\n";
    if (target.size() >= sizeof(PayloadCall::targetNumber))
        return "The target is too long.\n";
    if (node == _nodeNumber)
        return "That is this node.\n";
    _lastLinkNode = node;

    // Disconnect
    if (f == 1) {
        string r;
        if (permanent && _links) {
            string err;
            if (_links->remove(node, err)) {
                _refreshPermanent();
                r += "Node " + node + " isn't a permanent link any more.\n";
            }
            if (!err.empty())
                r += "Warning: " + err + ".\n";
        }
        unsigned n = 0;
        for (unsigned i = 0; i < _calls.size(); i++) {
            BridgeCall& c = _calls[i];
            if (c.isActive() && !c.isPermanent() && c.getRemoteNodeNumber() == node) {
                _dropCallOf(c);
                n++;
            }
        }
        _pending.erase(std::remove_if(_pending.begin(), _pending.end(),
            [&node](const PendingLink& p) { return p.node == node; }), _pending.end());
        _log.info("Link: disconnect %s", node.c_str());
        if (n == 0)
            return r.empty() ? "Node " + node + " isn't connected.\n" : r;
        r += "Disconnecting node " + node + ".\n";
        if (!permanent && _isPermanentLink(node))
            r += "It is a permanent link, so it will be dialed again (ilink 11 takes it away).\n";
        return r;
    }

    if (_lists && _lists->has("denylist", node))
        return "Node " + node + " is on the denylist.\n";

    // Connect: 2 and 8 monitor (this hub has no local radio, so 8 is the
    // same as 2), 3 transceive
    const char mode = (f == 3) ? 'T' : 'R';
    const string modeName = mode == 'T' ? "transceive" : "monitor";
    string r;
    if (permanent) {
        if (!_links)
            return "Permanent links aren't available (no links file).\n";
        LinksFile::Link l;
        _links->find(node, l);
        l.node = node;
        l.mode = mode;
        if (!target.empty())
            l.target = target;
        string err;
        if (!_links->set(l, err))
            return err + ".\n";
        _refreshPermanent();
        _redial[node] = Redial();
        r += "Node " + node + " is a permanent " + modeName + " link.\n";
        if (!err.empty())
            r += "Warning: " + err + ".\n";
    }
    // Already connected: only the mode changes
    for (unsigned i = 0; i < _calls.size(); i++) {
        BridgeCall& c = _calls[i];
        if (c.isActive() && !c.isPermanent() && !c.isTrunkChannel() && c.getRemoteNodeNumber() == node) {
            if (c.isMonitor() != (mode == 'R')) {
                c.setMonitor(mode == 'R');
                _log.info("Link: %s is now %s", node.c_str(), modeName.c_str());
                return r + "Node " + node + " is now " + modeName + ".\n";
            }
            return r + "Node " + node + " is already connected.\n";
        }
    }
    const string behind = mode == 'T' ? _networkBehind(node) : "";
    if (!behind.empty()) {
        _log.info("Loop: %s isn't dialed, it is linked already through %s", node.c_str(), behind.c_str());
        return r + "Node " + node + " is already in the network, through " + behind + 
            (permanent ? ": it is dialed when it isn't.\n" : ". Not connected, that would make a loop.\n");
    }
    string dialTarget = target;
    LinksFile::Link l;
    if (dialTarget.empty() && _links && _links->find(node, l))
        dialTarget = l.target;
    _dial(node, dialTarget, mode);
    if (permanent)
        _redial[node].next = time(nullptr) + REDIAL_MIN_SEC;
    return r + "Connecting to node " + node + " (" + modeName + ").\n";
}

string Bridge::runFunction(const string& digits) {
    string d = digits;
    if (d.empty() || d[0] != '*')
        d = "*" + d;
    if (d == "*71" || d == "*806")
        return ilink(6, "");
    if (isPermanentFunction(d))
        return ilink(10 + d[3] - '0', d.substr(4));
    if (d.size() > 2 && (d[1] == '1' || d[1] == '2' || d[1] == '3') &&
        d.find_first_not_of("0123456789", 2) == string::npos)
        return ilink(d[1] - '0', d.substr(2));
    return "Function " + digits + " isn't supported (*1, *2, *3, *811, *812 and *813 with a node, *71 and *806).\n";
}

string Bridge::sendDtmf(const string& node, const string& digits) {
    // (nodes on the network: the radio, EchoLink stations and so on don't take these)
    const BridgeCall* to = nullptr;
    string found;
    unsigned others = 0;
    for (unsigned i = 0; i < _calls.size(); i++) {
        const BridgeCall& c = _calls[i];
        if (!c.isActive() || c.getLineId() != _networkDestLineId || c.isTrunkChannel())
            continue;
        const string n = c.getRemoteNodeNumber();
        if (node.empty() ? to == nullptr : n == node) {
            to = &c;
            found = n;
        }
        else
            others++;
    }
    if (node.empty() && others > 0)
        return "Nothing was sent: more than one node is connected, choose which one.\n";
    if (!to)
        return node.empty() ? "" : "Nothing was sent: node " + node + " isn't connected (or doesn't take DTMF).\n";
    for (char d : digits) {
        PayloadDtmfGen payload = { .symbol = d };
        MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::DTMF_GEN, 
            sizeof(payload), (const uint8_t*)&payload, 0, _clock.time());
        msg.setSource(_lineId, Message::UNKNOWN_CALL_ID);
        msg.setDest(to->getLineId(), to->getCallId());
        _bus.consume(msg);
    }
    return "Sent " + digits + " to " + found + ".\n";
}

bool Bridge::isNodeConnected(const string& node) const {
    for (unsigned i = 0; i < _calls.size(); i++)
        if (_calls[i].isActive() && _calls[i].getLineId() == _networkDestLineId && 
            _calls[i].getRemoteNodeNumber() == node)
            return true;
    return false;
}

string Bridge::lastLinkNode() const {
    if (!_lastLinkNode.empty())
        return _lastLinkNode;
    string only;
    for (unsigned i = 0; i < _calls.size(); i++) {
        const BridgeCall& c = _calls[i];
        if (!c.isActive() || c.getLineId() != _networkDestLineId || c.isTrunkChannel())
            continue;
        if (!only.empty())
            return "";
        only = c.getRemoteNodeNumber();
    }
    return only;
}

bool Bridge::isDtmfComplete(const string& cmd) const {
    if (cmd == "*70" || cmd == "*71" || cmd == "*76" || cmd == "*806")
        return true;
    if (isPermanentFunction(cmd)) {
        const string node = cmd.substr(4);
        // (as *2 and *3)
        if (cmd[3] != '1' || node == "0")
            return isDtmfComplete("*" + cmd.substr(3));
        // What can be taken away: a permanent link, connected or not, that isn't the
        // start of another one
        if (!_isPermanentLink(node))
            return false;
        return std::none_of(_permanentNodes.begin(), _permanentNodes.end(), [&node](const string& n) { 
            return n.size() > node.size() && n.starts_with(node); });
    }
    if (cmd.size() < 3 || cmd[0] != '*' || cmd[1] < '1' || cmd[1] > '3')
        return false;
    const string node = cmd.substr(2);
    if (node == "0")
        return !lastLinkNode().empty();
    // Only what is connected can be disconnected (one that is still being called waits)
    if (cmd[1] == '1')
        return !commandNode(node).empty();
    // (3 and 6 digits is an EchoLink station)
    if (_echoLinkLineId != 0 && node[0] == '3' && node.size() < 7)
        return false;
    return _dialList && _dialList->isComplete(node);
}

string Bridge::commandNode(const string& digits) const {
    const string node = digits == "0" ? lastLinkNode() : digits;
    if (!isNodeConnected(node))
        return "";
    for (unsigned i = 0; i < _calls.size(); i++) {
        const BridgeCall& c = _calls[i];
        const string n = c.getRemoteNodeNumber();
        if (c.isActive() && c.getLineId() == _networkDestLineId && n.size() > digits.size() && 
            n.starts_with(digits))
            return "";
    }
    return node;
}

bool Bridge::_dtmfLinkAllowed(const BridgeCall& call) const {
    if (_dtmfLinkNodes.empty())
        return true;
    return std::find(_dtmfLinkNodes.begin(), _dtmfLinkNodes.end(), call.getRemoteNodeNumber()) !=
        _dtmfLinkNodes.end();
}

string Bridge::dropNode(const string& node) {
    unsigned n = 0;
    for (unsigned i = 0; i < _calls.size(); i++) {
        BridgeCall& c = _calls[i];
        if (c.isActive() && !c.isPermanent() && c.getRemoteNodeNumber() == node) {
            _dropCallOf(c);
            n++;
        }
    }
    if (n == 0)
        return "Node " + node + " isn't connected.\n";
    _log.info("Dropping %s (command)", node.c_str());
    string r = "Dropped " + node + ".\n";
    if (_isPermanentLink(node))
        r += "It is a permanent link, so it will be dialed again (ilink 11 takes it away).\n";
    return r;
}

string Bridge::moveNode(const string& node, unsigned channel) {
    if (_maxChannel == 0)
        return "Channels are not turned on.\n";
    if (channel > _maxChannel)
        return "The channels are 0 to " + to_string(_maxChannel) + ".\n";
    unsigned n = 0;
    for (unsigned i = 0; i < _calls.size(); i++) {
        BridgeCall& c = _calls[i];
        if (c.isActive() && c.isNormal() && !c.isTrunk() && c.getRemoteNodeNumber() == node) {
            _moveToChannel(c, channel);
            n++;
        }
    }
    if (n == 0)
        return "Node " + node + " isn't connected.\n";
    return "Node " + node + " is in " + (channel == 0 ? string("the main channel") :
        "channel " + to_string(channel)) + ".\n";
}

bool Bridge::permanentLinks(vector<PermanentLinkStatus>& result) {
    result.clear();
    if (!_links)
        return false;
    const time_t now = time(nullptr);
    for (const auto& l : _links->all()) {
        PermanentLinkStatus st;
        st.node = l.node;
        st.mode = l.mode;
        st.trunk = l.trunk;
        st.target = l.target;
        if (_connectedTo(l.node))
            st.state = "connected";
        else {
            bool pending = false;
            for (const auto& p : _pending)
                pending |= (p.node == l.node);
            auto it = _redial.find(l.node);
            if (pending)
                st.state = "connecting";
            else if (it != _redial.end() && it->second.next > now)
                st.state = "down, dialing again in " + to_string(it->second.next - now) + " s";
            else
                st.state = "down";
        }
        result.push_back(st);
    }
    return true;
}

string Bridge::listLinks() {
    vector<PermanentLinkStatus> all;
    if (!permanentLinks(all))
        return "Permanent links aren't available (no links file).\n";
    if (all.empty())
        return "No permanent links.\n";
    string r = "Permanent links:\n";
    for (const auto& l : all) {
        char b[160];
        snprintf(b, sizeof(b), "   %-12s %-11s %-6s %s", l.node.c_str(),
            l.mode == 'T' ? "transceive" : "monitor", l.trunk ? "trunk" : "", l.state.c_str());
        r += b;
        if (!l.target.empty())
            r += "  (" + l.target + ")";
        r += "\n";
    }
    return r;
}

    }
}
