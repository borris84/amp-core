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
 *
 * Channels shared between hubs. Hubs are in a star: spokes keep a trunk link
 * (a permanent link marked "trunk" in the links file) to one core hub. That
 * call carries the main channel. For each other channel that has some of a
 * spoke's nodes in it the spoke opens a channel call to the core (called
 * number "<core>+ch<N>"), which sits in that channel at both ends, so the
 * ordinary mixing joins the channel across the hubs.
 *
 * Hubs also tell each other (TEXT on the trunk call, "A <node> AMPCH {json}")
 * who is in each channel, so that "who is here" covers every hub. Each hub
 * tells each trunk peer about its own nodes and the ones it has heard of from
 * its other peers; in a star that is all of them, with no loops.
 *
 * Everything here runs on the loop thread.
 */
#include <algorithm>
#include <cstring>

#include <nlohmann/json.hpp>

#include "kc1fsz-tools/Log.h"

#include "Bridge.h"

using namespace std;
using json = nlohmann::json;

namespace kc1fsz {
    namespace amp {

static const time_t CHANNEL_CONNECT_TIMEOUT_SEC = 30;
static const unsigned CHANNEL_REDIAL_MIN_SEC = 5;
static const unsigned CHANNEL_REDIAL_MAX_SEC = 60;
// Membership is sent when it changes, and again this often anyway
static const time_t MEMBERS_REFRESH_SEC = 60;
// Kept under one UDP packet
static const size_t MEMBERS_MAX_BYTES = 1300;

void Bridge::_trunkCallStarted(BridgeCall& call) {
    // A spoke's channel call has come up
    auto it = _chanDial.find(call.getTrunkChannel());
    if (it != _chanDial.end() && call.isOriginated()) {
        it->second.pendingSince = 0;
        it->second.backoffSec = CHANNEL_REDIAL_MIN_SEC;
    }
    _log.info("Trunk: channel %u call %s %s", call.getTrunkChannel(),
        call.isOriginated() ? "to" : "from", call.getRemoteNodeNumber().c_str());
}

unsigned Bridge::_remoteInChannel(unsigned channel) const {
    unsigned n = 0;
    for (const auto& peer : _peerMembers) {
        auto it = peer.second.find(channel);
        if (it != peer.second.end())
            n += it->second.size();
    }
    return n;
}

vector<StatsCounters::ChannelInfo> Bridge::_channelRoster() const {
    vector<StatsCounters::ChannelInfo> out;
    for (unsigned ch = 0; ch <= _maxChannel; ch++) {
        StatsCounters::ChannelInfo info;
        info.channel = ch;
        for (unsigned i = 0; i < _calls.size(); i++) {
            const BridgeCall& c = _calls[i];
            if (c.isActive() && c.isNormal() && !c.isTrunk() && c.getChannel() == ch) {
                StatsCounters::ChannelMember m;
                m.node = c.getRemoteNodeNumber();
                m.talker = c.getInputTalkerId();
                info.members.push_back(m);
            }
        }
        for (const auto& peer : _peerMembers) {
            auto it = peer.second.find(ch);
            if (it == peer.second.end())
                continue;
            for (const auto& r : it->second) {
                StatsCounters::ChannelMember m;
                m.node = r.node;
                m.hub = r.hub;
                m.talker = r.talker;
                info.members.push_back(m);
            }
        }
        if (!info.members.empty())
            out.push_back(info);
    }
    return out;
}

/**
 * Tells each trunk peer who is in each channel: the nodes here and the ones
 * heard of from the other peers.
 */
void Bridge::_trunkSendMembers() {
    const time_t now = time(nullptr);
    for (unsigned i = 0; i < _calls.size(); i++) {
        BridgeCall& peerCall = _calls[i];
        if (!peerCall.isActive() || !peerCall.isTrunk() || peerCall.isTrunkChannel())
            continue;
        const string peer = peerCall.getRemoteNodeNumber();
        json chans = json::object();
        for (unsigned ch = 0; ch <= _maxChannel; ch++) {
            json list = json::array();
            for (unsigned j = 0; j < _calls.size(); j++) {
                const BridgeCall& c = _calls[j];
                if (c.isActive() && c.isNormal() && !c.isTrunk() && c.getChannel() == ch)
                    list.push_back(json::array({ c.getRemoteNodeNumber(), c.getInputTalkerId(), _nodeNumber }));
            }
            for (const auto& other : _peerMembers) {
                if (other.first == peer)
                    continue;
                auto it = other.second.find(ch);
                if (it == other.second.end())
                    continue;
                for (const auto& r : it->second)
                    list.push_back(json::array({ r.node, r.talker, r.hub }));
            }
            if (!list.empty())
                chans[to_string(ch)] = list;
        }
        string body = json({ { "c", chans } }).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
        if (body.size() > MEMBERS_MAX_BYTES) {
            // (a very busy network: the counts are what matter most)
            _log.info("Trunk: membership for %s is too big (%u bytes), cut short", peer.c_str(),
                (unsigned)body.size());
            json c2 = json::object();
            for (auto& [ch, list] : chans.items()) {
                json l2 = json::array();
                for (auto& m : list)
                    l2.push_back(json::array({ m[0], "", m[2] }));
                c2[ch] = l2;
            }
            body = json({ { "c", c2 } }).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
            if (body.size() > MEMBERS_MAX_BYTES)
                continue;
        }
        if (_membersSent[peer] == body && now - _membersSentAt[peer] < MEMBERS_REFRESH_SEC)
            continue;
        _membersSent[peer] = body;
        _membersSentAt[peer] = now;
        const string text = "A " + _nodeNumber + " AMPCH " + body;
        MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_TEXT,
            text.size() + 1, (const uint8_t*)text.c_str(), 0, 0);
        msg.setSource(_lineId, Message::UNKNOWN_CALL_ID);
        msg.setDest(peerCall._lineId, peerCall._callId);
        _bus.consume(msg);
    }
}

void Bridge::_trunkText(BridgeCall& from, const string& text) {
    // "A <node> AMPCH {json}"
    const size_t p = text.find(" AMPCH ");
    if (p == string::npos || from.isTrunkChannel())
        return;
    const string peer = from.getRemoteNodeNumber();
    try {
        json j = json::parse(text.substr(p + 7));
        map<unsigned, vector<RemoteMember>> chans;
        if (j.contains("c") && j["c"].is_object()) {
            for (auto& [ch, list] : j["c"].items()) {
                const unsigned n = (unsigned)atoi(ch.c_str());
                if (n > MAX_CHANNELS || !list.is_array())
                    continue;
                for (auto& m : list) {
                    if (!m.is_array() || m.size() < 3)
                        continue;
                    RemoteMember r;
                    r.node = m[0].is_string() ? m[0].get<string>().substr(0, 32) : "";
                    r.talker = m[1].is_string() ? m[1].get<string>().substr(0, 32) : "";
                    r.hub = m[2].is_string() ? m[2].get<string>().substr(0, 16) : peer;
                    // (our own nodes, coming back round, aren't others)
                    if (!r.node.empty() && r.hub != _nodeNumber)
                        chans[n].push_back(r);
                }
            }
        }
        _peerMembers[peer] = chans;
    } catch (json::exception& ex) {
        _log.info("Trunk: membership from %s isn't valid: %s", peer.c_str(), ex.what());
    }
}

void Bridge::_trunksOneSecTick() {
    const time_t now = time(nullptr);

    // Peers whose trunk is gone take what they said with them
    for (auto it = _peerMembers.begin(); it != _peerMembers.end(); ) {
        bool up = false;
        for (unsigned i = 0; i < _calls.size() && !up; i++)
            up = _calls[i].isActive() && _calls[i].isTrunk() && !_calls[i].isTrunkChannel() &&
                _calls[i].getRemoteNodeNumber() == it->first;
        if (!up) {
            _membersSent.erase(it->first);
            it = _peerMembers.erase(it);
        } else
            ++it;
    }
    // (a new trunk call gets the membership straight away)
    for (auto it = _membersSent.begin(); it != _membersSent.end(); ) {
        bool up = false;
        for (unsigned i = 0; i < _calls.size() && !up; i++)
            up = _calls[i].isActive() && _calls[i].isTrunk() && !_calls[i].isTrunkChannel() &&
                _calls[i].getRemoteNodeNumber() == it->first;
        it = up ? std::next(it) : _membersSent.erase(it);
    }

    if (_maxChannel == 0)
        return;
    _trunkSendMembers();

    // ----- A spoke: channel calls to the core, on demand
    if (!_links)
        return;
    LinksFile::Link core;
    bool haveCore = false;
    for (const auto& l : _links->all())
        if (l.trunk) {
            if (haveCore) {
                if (!_trunkWarned)
                    _log.error("Trunk: only one trunk link is used (to %s); a hub is a spoke of one core",
                        core.node.c_str());
                _trunkWarned = true;
                break;
            }
            core = l;
            haveCore = true;
        }
    if (!haveCore)
        return;
    if (core.target.empty() || core.target.find('@') == string::npos) {
        if (!_trunkWarned)
            _log.error("Trunk: the link to %s needs a target with the trunk login "
                "(iax:amptrunk@host:port/%s,secret) for shared channels", core.node.c_str(), core.node.c_str());
        _trunkWarned = true;
        return;
    }

    bool mainUp = false;
    for (unsigned i = 0; i < _calls.size() && !mainUp; i++)
        mainUp = _calls[i].isActive() && _calls[i].getRemoteNodeNumber() == core.node &&
            !_calls[i].isTrunkChannel();

    for (unsigned ch = 1; ch <= _maxChannel; ch++) {
        unsigned local = 0;
        BridgeCall* chanCall = nullptr;
        for (unsigned i = 0; i < _calls.size(); i++) {
            BridgeCall& c = _calls[i];
            if (!c.isActive())
                continue;
            if (c.isNormal() && !c.isTrunk() && c.getChannel() == ch)
                local++;
            if (c.isTrunkChannel() && c.getTrunkChannel() == ch && c.getRemoteNodeNumber() == core.node)
                chanCall = &c;
        }
        ChannelDial& d = _chanDial[ch];
        if (d.pendingSince && now - d.pendingSince > CHANNEL_CONNECT_TIMEOUT_SEC) {
            _log.info("Trunk: channel %u call to %s didn't connect", ch, core.node.c_str());
            d.pendingSince = 0;
        }
        if (local > 0 && mainUp) {
            d.emptySince = 0;
            if (!chanCall && !d.pendingSince && now >= d.next) {
                const string t = LinksFile::channelTarget(core.target, ch);
                _log.info("Trunk: opening channel %u to %s", ch, core.node.c_str());
                PayloadCall payload;
                strcpyLimited(payload.localNumber, _nodeNumber.c_str(), sizeof(payload.localNumber));
                strcpyLimited(payload.targetNumber, t.c_str(), sizeof(payload.targetNumber));
                MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_NODE,
                    sizeof(payload), (const uint8_t*)&payload, 0, 0);
                msg.setDest(_networkDestLineId, Message::UNKNOWN_CALL_ID);
                _bus.consume(msg);
                d.pendingSince = now;
                d.next = now + d.backoffSec;
                d.backoffSec = std::min(CHANNEL_REDIAL_MAX_SEC, d.backoffSec * 2);
            }
        } else if (chanCall) {
            if (!mainUp) {
                _log.info("Trunk: the trunk to %s is down, closing channel %u", core.node.c_str(), ch);
                _dropCallOf(*chanCall);
            } else if (!d.emptySince)
                d.emptySince = now;
            else if (now - d.emptySince >= (time_t)_trunkChannelIdleSec) {
                _log.info("Trunk: nobody here in channel %u for %u s, closing it", ch, _trunkChannelIdleSec);
                _dropCallOf(*chanCall);
                d.emptySince = 0;
            }
        } else
            d.emptySince = 0;
    }
}

    }
}
