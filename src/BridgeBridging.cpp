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
 * Bridging check: nodes that bring other nodes into ours are warned, then
 * dropped. Runs on the loop thread.
 */
#include <algorithm>
#include <cctype>
#include <map>
#include <sstream>

#include "kc1fsz-tools/Log.h"

#include "Bridge.h"
#include "LinkList.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

static const char* DEFAULT_WARNING = "Attention, node $node $call. You are bridging node $nodes "
    "to $our_node. Please disconnect them within $seconds seconds to stay connected to us. Thank you.";

void Bridge::setBridgeCheck(bool on, unsigned graceSec, const string& warningTemplate,
    const NodeDatabase* nodeDb, const vector<string>& localNodes) {
    _bridgeCheck = on;
    _bridgeGraceSec = graceSec;
    _bridgeWarning = warningTemplate.empty() ? DEFAULT_WARNING : warningTemplate;
    _nodeDb = nodeDb;
    _localNodes = localNodes;
}

vector<string> Bridge::bridgedNodes(const string& linkReport, const vector<string>& ours) {
    vector<string> out;
    istringstream ss(linkReport);
    string t;
    while (getline(ss, t, ',')) {
        // "T2000" (transceive), "R2000" (monitor), "C2000" (connecting), or
        // others (ex: an app user's call sign, not a node: not counted)
        size_t a = t.find_first_not_of(" \t\r\n");
        size_t b = t.find_last_not_of(" \t\r\n");
        if (a == string::npos)
            continue;
        t = t.substr(a, b - a + 1);
        if (t.size() > 1 && (t[0] == 'T' || t[0] == 'R' || t[0] == 'C') && isdigit((unsigned char)t[1]))
            t = t.substr(1);
        if (t.empty() || t.find_first_not_of("0123456789") != string::npos)
            continue;
        if (std::find(ours.begin(), ours.end(), t) != ours.end() ||
            std::find(out.begin(), out.end(), t) != out.end())
            continue;
        out.push_back(t);
    }
    return out;
}

string Bridge::fillBridgeWarning(const string& text, const string& node, const string& call,
    const vector<string>& nodes, const string& ourNode, unsigned seconds) {
    string list;
    for (size_t i = 0; i < nodes.size(); i++)
        list += (i ? ", " : "") + addSpaces(nodes[i].c_str());
    // (the longer names first: $nodes before $node)
    const pair<string, string> vars[] = {
        { "$our_node", addSpaces(ourNode.c_str()) },
        { "$nodes", list },
        { "$node", addSpaces(node.c_str()) },
        { "$call", call.empty() ? "" : addSpaces(call.c_str()) },
        { "$seconds", to_string(seconds) },
    };
    string out;
    for (size_t i = 0; i < text.size(); ) {
        bool done = false;
        if (text[i] == '$')
            for (const auto& v : vars)
                if (text.compare(i, v.first.size(), v.first) == 0) {
                    out += v.second;
                    i += v.first.size();
                    done = true;
                    break;
                }
        if (!done)
            out += text[i++];
    }
    // (an unknown call sign leaves a double space)
    string clean;
    for (char c : out)
        if (!(c == ' ' && !clean.empty() && clean.back() == ' '))
            clean += c;
    return clean;
}

bool Bridge::_isOwnNode(const string& node) const {
    return std::find(_localNodes.begin(), _localNodes.end(), node) != _localNodes.end() ||
        std::find(_ownNodes.begin(), _ownNodes.end(), node) != _ownNodes.end();
}

void Bridge::_bridgeCheckTick() {
    if (!_bridgeCheck)
        return;
    const uint64_t now = _clock.timeMs();

    // Ours: this node, the others here, and everything connected here
    vector<string> ours = _localNodes;
    ours.push_back(_nodeNumber);
    for (unsigned i = 0; i < _calls.size(); i++)
        if (_calls[i].isActive())
            ours.push_back(_calls[i].getRemoteNodeNumber());

    for (unsigned i = 0; i < _calls.size(); i++) {
        BridgeCall& c = _calls[i];
        const string node = c.getRemoteNodeNumber();
        // (a back door is there on purpose, for a node that brings a network of its own;
        // a link from another node of this program brings that node's links, as it should)
        const bool ownNode = _isOwnNode(node);
        const bool checked = c.isActive() && c.isNormal() && !c.isTrunk() && !c.isPermanent() &&
            !c.isAppClient() && !c.isBackdoor() && !ownNode && !_isPermanentLink(node) &&
            !(_lists && _lists->has("bridgeignore", node));
        const vector<string> bridged = checked ? bridgedNodes(c.getLinkReport(), ours) : vector<string>();
        string list;
        for (size_t k = 0; k < bridged.size(); k++)
            list += (k ? ", " : "") + bridged[k];

        if (bridged.empty()) {
            if (c._bridgeWarnedMs) {
                _log.info("Bridging: %s isn't bringing other nodes in any more, it stays", node.c_str());
                c._bridgeWarnedMs = 0;
                c._bridgeNodes.clear();
            }
            continue;
        }
        if (!c._bridgeWarnedMs) {
            c._bridgeWarnedMs = now;
            c._bridgeNodes = list;
            NodeDatabase::Info info;
            const string call = _nodeDb && _nodeDb->find(node, info) ? info.call : "";
            const string text = fillBridgeWarning(_bridgeWarning, node, call, bridged, _nodeNumber,
                _bridgeGraceSec);
            _log.info("Bridging: %s is bringing %s into %s: warned, dropped in %u s unless they go",
                node.c_str(), list.c_str(), _nodeNumber.c_str(), _bridgeGraceSec);
            _log.info("Bridging warning to %s: %s", node.c_str(), text.c_str());
            // Only that node hears it
            c.requestTTS(text.c_str());
        } else {
            c._bridgeNodes = list;
            if (now - c._bridgeWarnedMs >= (uint64_t)_bridgeGraceSec * 1000) {
                _log.info("Bridging: %s still brings %s in after %u s, dropped", node.c_str(),
                    list.c_str(), _bridgeGraceSec);
                _dropCallOf(c);
                c._bridgeWarnedMs = 0;
                c._bridgeNodes.clear();
            }
        }
    }
}

// ----- Noise ----------------------------------------------------------------

static const char* DEFAULT_NOISE_WARNING = "Attention, node $node $call. You are sending noise to $our_node, "
    "which is potentially harmful interference to the network. This is what we hear from you. $clip "
    "Please check your equipment. You are now being disconnected.";
static const char* DEFAULT_NOISE_HUB_WARNING = "Attention, node $node $call. Your hub is sending noise to "
    "$our_node, which is potentially harmful interference to the network. It may come from one of the $count "
    "nodes that are connected to you. Please find it, and disconnect it. If this goes on, your hub will be "
    "disconnected.";
static const char* DEFAULT_NOISE_HUB_DROP_WARNING = "Attention, node $node $call. Your hub is still sending "
    "noise to $our_node. This is what we hear from you. $clip Please check the nodes that are connected to "
    "you. Your hub is now being disconnected.";
// All of it can't take longer than this
#define NOISE_TELLING_MAX_MS (120 * 1000)

void Bridge::setNoiseCheck(const NoiseCheck& check, const NodeDatabase* nodeDb,
    const vector<string>& localNodes) {
    _noise = check;
    _noiseBook.setForgetMs(check.forgetMs);
    static const char* WHEN = " You can connect again in $block.";
    if (_noise.warning.empty())
        _noise.warning = string(DEFAULT_NOISE_WARNING) + (_noise.blockMs ? WHEN : "");
    if (_noise.hubWarning.empty())
        _noise.hubWarning = DEFAULT_NOISE_HUB_WARNING;
    if (_noise.hubDropWarning.empty())
        _noise.hubDropWarning = string(DEFAULT_NOISE_HUB_DROP_WARNING) + 
            (_noise.blockMs && _noise.blockHubs ? WHEN : "");
    _nodeDb = nodeDb;
    _localNodes = localNodes;
}

deque<string> Bridge::noiseWarningSteps(const string& text, const string& node, const string& call,
    const string& ourNode) {
    static const string CLIP = "$clip";
    deque<string> steps;
    for (size_t at = 0; at <= text.size(); ) {
        const size_t clip = std::min(text.find(CLIP, at), text.size());
        string say = fillBridgeWarning(text.substr(at, clip - at), node, call, {}, ourNode, 0);
        say.erase(0, say.find_first_not_of(' '));
        say.erase(say.find_last_not_of(' ') + 1);
        // (not a piece that has nothing to say in it)
        if (std::any_of(say.begin(), say.end(), [](unsigned char c) { return c >= 0x80 || isalnum(c); }))
            steps.push_back(say);
        if (clip == text.size())
            break;
        steps.push_back("");
        at = clip + CLIP.size();
    }
    return steps;
}

bool Bridge::_noiseIsHub(BridgeCall& c) const {
    unsigned behind = 0;
    // (not those that it is only trying to connect to)
    visitLinkList(c.getLinkReportOthers(), [&behind](char mode, const string&) { behind += mode != 'C'; });
    c._noiseBehind = std::max(c._noiseBehind, behind);
    return _noise.hubNodes > 0 && c._noiseBehind >= _noise.hubNodes;
}

bool Bridge::_noiseBlocks(BridgeCall& c) const {
    return _noise.blockMs > 0 && (_noise.blockHubs || !_noiseIsHub(c));
}

// A transmission was muted for noise (once for each)
void Bridge::_noiseHeard(BridgeCall& c, bool buzz) {
    const string node = c.getRemoteNodeNumber();
    // (those of its earlier calls count too)
    const NoiseBook::Entry known = _noiseBook.heard(node, _clock.timeMs());
    c._noiseStrikes = known.strikes;
    c._noiseBehind = known.behind;
    if (known.strikes == 1)
        c._noiseWarned = 0;
    const bool hub = _noiseIsHub(c);
    _noiseBook.setBehind(node, c._noiseBehind);
    _log.info("Noise: %s sends nothing but %s, muted until it stops transmitting (%u of %u%s)",
        node.c_str(), buzz ? "mains buzz" : "noise", c._noiseStrikes, 
        hub ? _noise.hubStrikes : _noise.strikes, 
        hub ? (", a hub with " + to_string(c._noiseBehind) + " behind it").c_str() : "");
}

void Bridge::_noiseCheckTick() {
    if (!_noise.on)
        return;
    const uint64_t now = _clock.timeMs();
    for (unsigned i = 0; i < _calls.size(); i++) {
        BridgeCall& c = _calls[i];
        if (!c.isActive() || c._noiseStrikes == 0)
            continue;
        const string node = c.getRemoteNodeNumber();
        if (c._noiseTelling) {
            const bool over = c._noiseSteps.empty() && !c.isPlayingMessage();
            // (a second more, for the end of it to get there)
            if ((over && c._noiseTold) || now - c._noiseTellingMs > NOISE_TELLING_MAX_MS) {
                if (c._noiseDropping) {
                    _log.info("Noise: %s has been told, dropped", node.c_str());
                    if (_noiseBlocks(c)) {
                        _noiseBook.block(node, now + _noise.blockMs);
                        _log.info("Noise: %s may not connect for %s", node.c_str(), 
                            NoiseBook::minutes(_noise.blockMs).c_str());
                    }
                    _dropCallOf(c);
                    c._noiseStrikes = 0;
                }
                c._noiseSteps.clear();
                c._noiseTelling = c._noiseDropping = c._noiseUnkeyed = false;
            }
            c._noiseTold = over;
            continue;
        }
        const bool hub = _noiseIsHub(c);
        const unsigned limit = hub ? _noise.hubStrikes : _noise.strikes;
        const bool drop = limit > 0 && c._noiseStrikes >= limit;
        const bool warn = hub && _noise.hubWarnFrom > 0 && c._noiseStrikes >= _noise.hubWarnFrom &&
            c._noiseStrikes > c._noiseWarned;
        if (!drop && !warn)
            continue;
        if (_isOwnNode(node) || _isPermanentLink(node) || !c.isNormal())
            continue;
        // It has to have stopped (and not just for a moment) to hear anything
        if (c.isTransmitting()) {
            c._noiseUnkeyed = false;
            continue;
        }
        if (!c._noiseUnkeyed) {
            c._noiseUnkeyed = true;
            continue;
        }
        NodeDatabase::Info info;
        const string call = _nodeDb && _nodeDb->find(node, info) ? info.call : "";
        string say = !hub ? _noise.warning : drop ? _noise.hubDropWarning : _noise.hubWarning;
        if (hub) 
            for (const auto& v : { pair<string, unsigned>("$count", c._noiseBehind), 
                    pair<string, unsigned>("$left", limit > c._noiseStrikes ? limit - c._noiseStrikes : 0) })
                for (size_t at = 0; (at = say.find(v.first, at)) != string::npos; )
                    say.replace(at, v.first.size(), to_string(v.second));
        const string block = NoiseBook::minutes(_noiseBlocks(c) ? _noise.blockMs : 0);
        for (size_t at = 0; (at = say.find("$block", at)) != string::npos; at += block.size())
            say.replace(at, 6, block);
        c._noiseSteps = noiseWarningSteps(say, node, call, _nodeNumber);
        c._noiseTelling = true;
        c._noiseDropping = drop;
        c._noiseWarned = c._noiseStrikes;
        c._noiseTold = false;
        c._noiseTellingMs = now;
        string text;
        for (const string& s : c._noiseSteps)
            text += (text.empty() ? "" : " ") + (s.empty() ? string("(the noise)") : s);
        _log.info("Noise: %s has been muted for it %u time%s, warned%s", node.c_str(), 
            c._noiseStrikes, c._noiseStrikes == 1 ? "" : "s", drop ? " and then dropped" : ", it stays");
        _log.info("Noise warning to %s: %s", node.c_str(), text.c_str());
    }
}

// ----- Loops ----------------------------------------------------------------

namespace {
// How many nodes a link list has
unsigned reachCount(const string& report) {
    unsigned n = 0;
    visitLinkList(report, [&n](char, const string&) { n++; });
    return n;
}
}

bool Bridge::inNodeList(const vector<string>& list, const string& node) {
    return std::any_of(list.begin(), list.end(), [&node](const string& e) {
        return e.size() == node.size() && std::equal(e.begin(), e.end(), node.begin(),
            [](char x, char y) { return toupper((unsigned char)x) == toupper((unsigned char)y); });
    });
}

void Bridge::setLoopCheck(bool on, unsigned graceSec) {
    _loopCheck = on;
    _loopGraceSec = graceSec;
}

string Bridge::_networkBehind(const string& node) const {
    if (!_loopCheck || !isPublicNode(node))
        return "";
    for (unsigned i = 0; i < _calls.size(); i++) {
        const BridgeCall& c = _calls[i];
        // (what we dial goes in the main channel)
        if (!c.isActive() || !c.isNormal() || c.isPermanent() || c.isMonitor() || c.isTrunkChannel() ||
            c.getChannel() != 0 || c.getRemoteNodeNumber() == node)
            continue;
        bool found = false;
        visitLinkList(c.getLinkReportOthers(), [&](char mode, const string& n) {
            found |= mode == 'T' && n == node; });
        if (found)
            return c.getRemoteNodeNumber();
    }
    return "";
}

// What a link leads to when it comes up isn't news: until this long after its first list, 
// and this long after its start if there is none (an empty one looks the same)
#define FAR_SETTLE_MS (10 * 1000)
#define FAR_NO_LIST_MS (45 * 1000)
// A node has to be missing from the lists for this long: links come back, and nodes move
#define FAR_GONE_MS (10 * 1000)
// Those that come or go within this time are said together, and only counted if there 
// are more than FAR_NAMES behind the same link
#define FAR_COLLECT_MS (2 * 1000)
#define FAR_NAMES (3)
// A node says that a link came up or went away before the lists show it. (The lists come 
// at least every 10 to 30 seconds.)
#define FAR_HEARD_MS (60 * 1000)
#define FAR_HEARD_MAX (200)

/** 
 * "<from> CONNECTED,<from>,<node>" or "<from> REMDISC,<node>", as app_rpt tells it to all of 
 * its links, and they to theirs. Only the lists decide who is there: this says where.
 */
void Bridge::_farHeard(const BridgeCall& call, const string& text) {
    if (!_radioSpeech.on || !_radioSpeech.all || !_radioSpeech.network || !call.isActive())
        return;
    vector<string> f(1);
    for (char c : text) {
        if (c == ' ' || c == ',')
            f.push_back("");
        else if (isalnum((unsigned char)c) || c == '-' || c == '*')
            f.back() += c;
        else
            return;
    }
    const bool up = f.size() == 4 && f[1] == "CONNECTED";
    if (!up && !(f.size() == 3 && f[1] == "REMDISC"))
        return;
    if (_farHeardLately.size() >= FAR_HEARD_MAX)
        _farHeardLately.erase(_farHeardLately.begin());
    _farHeardLately.push_back({ up ? f[3] : f[2], up ? f[2] : f[0], up, _clock.timeMs() });
}

/** The node that a node has connected to (empty: nobody has said so) */
string Bridge::_farParent(const string& node, uint64_t now) const {
    auto self = _farNodes.find(node);
    string parent, with;
    unsigned others = 0;
    for (const FarHeard& h : _farHeardLately) {
        if (!h.up || now >= h.ms + FAR_HEARD_MS || (h.a != node && h.b != node))
            continue;
        // One that was here before it. One that came with it can be linked to this one 
        // instead, unless there is no other.
        const string& other = h.a == node ? h.b : h.a;
        auto f = _farNodes.find(other);
        if (std::any_of(_farLinks.begin(), _farLinks.end(), [&](const auto& l) { return l.second.node == other; }) ||
            (f != _farNodes.end() && self != _farNodes.end() && 
                f->second.sinceMs + FAR_COLLECT_MS < self->second.sinceMs))
            parent = other;
        else if (f != _farNodes.end() && other != with) {
            with = other;
            others++;
        }
    }
    return !parent.empty() ? parent : others == 1 ? with : "";
}

void Bridge::_farNodesTick() {
    if (!_radioSpeech.on || !_radioSpeech.all || !_radioSpeech.network) {
        _farLinks.clear();
        _farNodes.clear();
        _farCame.clear();
        _farGone.clear();
        _farHeardLately.clear();
        return;
    }
    const uint64_t now = _clock.timeMs();

    // The links, and what is behind each of them
    set<string> direct;
    map<string, FarLink> links;
    map<string, set<string>> lists;
    map<string, unsigned> count;
    for (unsigned i = 0; i < _calls.size(); i++) {
        const BridgeCall& c = _calls[i];
        if (!c.isActive() || c.getLineId() != _networkDestLineId || c.isPermanent())
            continue;
        direct.insert(c.getRemoteNodeNumber());
        if (!c.isNormal() || c.isTrunk() || c.isTrunkChannel() || c.isBackdoor() || c.isAppClient())
            continue;
        const string id = to_string(c._callId) + " " + c.getRemoteNodeNumber();
        auto old = _farLinks.find(id);
        FarLink& link = links[id];
        if (old != _farLinks.end())
            link = old->second;
        else {
            link.node = c.getRemoteNodeNumber();
            link.startMs = now;
        }
        const string& list = c.getLinkReportOthers();
        if (link.listMs == 0 && !list.empty())
            link.listMs = now;
        link.settled = link.settled || now >= link.startMs + FAR_NO_LIST_MS || 
            (link.listMs != 0 && now >= link.listMs + FAR_SETTLE_MS);
        visitLinkList(list, [&](char mode, const string& n) {
            // (not those that are still connecting, and not EchoLink stations: 3 and 6 digits)
            if (mode != 'C' && !(n.size() == 7 && n[0] == '3') && lists[n].insert(id).second)
                count[id]++;
        });
    }
    _farLinks = links;
    std::erase_if(_farHeardLately, [now](const auto& h) { return now >= h.ms + FAR_HEARD_MS; });

    if (_farCame.empty() && _farGone.empty())
        _farSayMs = now;
    for (const auto& [node, via] : lists) {
        const bool known = _farNodes.count(node) != 0;
        FarNode& f = _farNodes[node];
        if (!known)
            f.sinceMs = now;
        // It was away for a moment: it can be somewhere else now
        else if (now > f.seenMs + 1500)
            f.parent = _farParent(node, now);
        f.seenMs = now;
        f.links = via;
        if (known || direct.count(node))
            continue;
        for (const string& id : via)
            if (links[id].settled) {
                // The only one behind this link: there is nothing else it can be linked to
                if (count[id] == 1)
                    f.parent = links[id].node;
                _farCame.push_back({ node, links[id].node, f.parent });
                break;
            }
    }
    for (auto it = _farNodes.begin(); it != _farNodes.end(); ) {
        const FarNode& f = it->second;
        // Our own link to it went away, which has been said, or it is connected here now
        auto link = std::find_if(f.links.begin(), f.links.end(), 
            [&](const string& id) { return links.count(id) != 0; });
        const bool silent = direct.count(it->first) || link == f.links.end();
        if (lists.count(it->first) || (!silent && now < f.seenMs + FAR_GONE_MS)) {
            ++it;
            continue;
        }
        if (!silent) {
            string parent = f.parent;
            for (const FarHeard& h : _farHeardLately)
                if (!h.up && h.a == it->first)
                    parent = h.b;
            _farGone.push_back({ it->first, links[*link].node, parent });
        }
        it = _farNodes.erase(it);
    }

    if (now >= _farSayMs + FAR_COLLECT_MS) {
        for (const bool came : { true, false }) {
            vector<FarNews>& news = came ? _farCame : _farGone;
            map<string, unsigned> perLink;
            for (const FarNews& n : news)
                perLink[n.link]++;
            for (const auto& [link, n] : perLink)
                if (n > FAR_NAMES)
                    _farSay(to_string(n) + " nodes" + _farPlace("", link, came));
            for (const FarNews& n : news) {
                if (perLink[n.link] > FAR_NAMES)
                    continue;
                string parent = n.parent;
                auto f = _farNodes.find(n.node);
                if (came && parent.empty() && f != _farNodes.end())
                    parent = f->second.parent = _farParent(n.node, now);
                _farSay(_farName(n.node) + _farPlace(parent, n.link, came));
            }
            news.clear();
        }
    }
}

string Bridge::_farName(const string& node) const {
    return sayNode(node, node.find_first_not_of("0123456789") == string::npos ? "Node " : "User ");
}

/** ex: " connected to node 2 0 0 0.", or " connected behind node 2 0 0 0." if parent isn't known */
string Bridge::_farPlace(const string& parent, const string& link, bool came) const {
    string at = sayNode(parent.empty() ? link : parent, "node ");
    // (after a call sign and a number)
    if (at.ends_with(","))
        at.pop_back();
    return string(came ? " connected " : " disconnected ") + 
        (parent.empty() ? "behind " : came ? "to " : "from ") + at + ".";
}

void Bridge::_farSay(const string& text) {
    _log.info("%s", text.c_str());
    if (_linkAnnouncements)
        for (unsigned i = 0; i < _calls.size(); i++)
            if (_calls[i].isActive() && _calls[i].isNormal() && _calls[i]._isRadio())
                _calls[i].sayNews(text);
}

/** 
 * One of our own links came up or went away: what waits to be said about the nodes behind 
 * the links is old news. On a busy network it could go on for minutes.
 */
void Bridge::_farDrop() {
    unsigned n = _farCame.size() + _farGone.size();
    // (where they are is still wanted, for when they leave)
    for (const FarNews& c : _farCame) {
        auto f = _farNodes.find(c.node);
        if (f != _farNodes.end() && f->second.parent.empty())
            f->second.parent = _farParent(c.node, _clock.timeMs());
    }
    _farCame.clear();
    _farGone.clear();
    for (unsigned i = 0; i < _calls.size(); i++)
        if (_calls[i].isActive())
            n += _calls[i].dropNews();
    if (n > 0)
        _log.info("Speech: %u announcement%s about nodes behind the links dropped", n, n == 1 ? "" : "s");
}

void Bridge::_loopCheckTick() {
    if (!_loopCheck)
        return;
    const uint64_t now = _clock.timeMs();

    // Links in different channels don't hear each other: not a loop
    map<unsigned, vector<unsigned>> channels;
    for (unsigned i = 0; i < _calls.size(); i++) {
        const BridgeCall& c = _calls[i];
        if (c.isActive() && c.isNormal() && !c.isPermanent() && !c.isMonitor() && !c.isTrunkChannel() &&
            !c.isAppClient())
            channels[c.getChannel()].push_back(i);
    }
    // The links to drop: which link each one loops with, and the node that shows it
    map<unsigned, pair<string, string>> drop;
    string stuck;
    for (const auto& ch : channels) {
        vector<LoopLink> links;
        for (unsigned i : ch.second)
            links.push_back({ _calls[i].getRemoteNodeNumber(), _calls[i].getLinkReportOthers() });
        for (const Loop& l : findLoops(links)) {
            unsigned a = ch.second[l.a], b = ch.second[l.b];
            auto keep = [this](const BridgeCall& c) {
                const string n = c.getRemoteNodeNumber();
                return c.isTrunk() || _isPermanentLink(n) || inNodeList(_loopKeep, n) ||
                    std::find(_localNodes.begin(), _localNodes.end(), n) != _localNodes.end() ||
                    std::find(_ownNodes.begin(), _ownNodes.end(), n) != _ownNodes.end();
            };
            const bool ka = keep(_calls[a]), kb = keep(_calls[b]);
            if (ka && kb) {
                stuck += (stuck.empty() ? "" : ", ") + links[l.a].node + " and " + links[l.b].node;
                continue;
            }
            // b is the one to drop: the one that reaches fewer nodes (a single node
            // that is also linked elsewhere, rather than another hub's network), and 
            // of two that reach as many, the newer one
            if (!ka && !kb) {
                const unsigned ra = reachCount(links[l.a].report), rb = reachCount(links[l.b].report);
                if (ra < rb || (ra == rb && _calls[a]._callStartMs > _calls[b]._callStartMs))
                    std::swap(a, b);
            }
            else if (kb)
                std::swap(a, b);
            drop.insert({ b, { _calls[a].getRemoteNodeNumber(), l.via } });
        }
    }
    if (stuck != _loopStuck) {
        _loopStuck = stuck;
        if (!stuck.empty())
            _log.info("Loop: %s lead to each other, and are kept (permanent links, trunks or nodes of this hub)",
                stuck.c_str());
    }

    // Hubs that find the same loop don't all break it at once, which would cut off 
    // what is between them: each waits up to 9 s more, by its number
    unsigned extra = 0;
    for (char ch : _nodeNumber)
        extra = (extra * 7 + (unsigned char)ch) % 10;
    const uint64_t graceMs = ((uint64_t)_loopGraceSec + extra) * 1000;

    for (unsigned i = 0; i < _calls.size(); i++) {
        BridgeCall& c = _calls[i];
        if (!c.isActive())
            continue;
        const string node = c.getRemoteNodeNumber();
        auto d = drop.find(i);
        if (c._loopToldMs) {
            // It has been told: dropped when that has been said
            if (now >= c._loopToldMs + 1000 && (!c.isPlayingMessage() || now >= c._loopToldMs + 20000)) {
                _log.info("Loop: %s dropped", node.c_str());
                _dropCallOf(c);
                // (it's active until its line says it has ended)
                c._loopToldMs = now + 10000;
            }
            continue;
        }
        if (d == drop.end()) {
            if (c._loopSinceMs) {
                _log.info("Loop: the one with %s is gone, it stays", node.c_str());
                c._loopSinceMs = 0;
            }
            continue;
        }
        const string& other = d->second.first;
        if (!c._loopSinceMs) {
            c._loopSinceMs = now;
            _log.info("Loop: %s and %s lead to each other (both reach %s): %s is dropped in %u s if it's still so",
                node.c_str(), other.c_str(), d->second.second.c_str(), node.c_str(), (unsigned)(graceMs / 1000));
        } 
        else if (now >= c._loopSinceMs + graceMs) {
            _log.info("Loop: %s still makes a loop with %s (both reach %s), dropping it", node.c_str(),
                other.c_str(), d->second.second.c_str());
            c.requestTTS(("Node " + addSpaces(node.c_str()) + " is making a loop with node " + 
                addSpaces(other.c_str()) + ", and is being disconnected from " + 
                addSpaces(_nodeNumber.c_str()) + ".").c_str());
            c._loopToldMs = now;
        }
    }
}

    }
}
