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
// All of it can't take longer than this
#define NOISE_TELLING_MAX_MS (120 * 1000)

void Bridge::setNoiseCheck(const NoiseCheck& check, const NodeDatabase* nodeDb,
    const vector<string>& localNodes) {
    _noise = check;
    if (_noise.warning.empty())
        _noise.warning = DEFAULT_NOISE_WARNING;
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

// A transmission was muted for noise (once for each)
void Bridge::_noiseHeard(BridgeCall& c, bool buzz) {
    const uint64_t now = _clock.timeMs();
    if (c._noiseStrikes && now - c._noiseMs > _noise.forgetMs)
        c._noiseStrikes = 0;
    c._noiseStrikes++;
    c._noiseMs = now;
    _log.info("Noise: %s sends nothing but %s, muted until it stops transmitting (%u of %u)",
        c.getRemoteNodeNumber().c_str(), buzz ? "mains buzz" : "noise", c._noiseStrikes, _noise.strikes);
}

void Bridge::_noiseCheckTick() {
    if (!_noise.on || _noise.strikes == 0)
        return;
    const uint64_t now = _clock.timeMs();
    for (unsigned i = 0; i < _calls.size(); i++) {
        BridgeCall& c = _calls[i];
        if (!c.isActive() || c._noiseStrikes < _noise.strikes)
            continue;
        const string node = c.getRemoteNodeNumber();
        if (c._noiseTelling) {
            const bool over = c._noiseSteps.empty() && !c.isPlayingMessage();
            // (a second more, for the end of it to get there)
            if ((over && c._noiseTold) || now - c._noiseTellingMs > NOISE_TELLING_MAX_MS) {
                _log.info("Noise: %s has been told, dropped", node.c_str());
                _dropCallOf(c);
                c._noiseTelling = false;
                c._noiseStrikes = 0;
            }
            c._noiseTold = over;
            continue;
        }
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
        c._noiseSteps = noiseWarningSteps(_noise.warning, node, call, _nodeNumber);
        c._noiseTelling = true;
        c._noiseTold = false;
        c._noiseTellingMs = now;
        string text;
        for (const string& s : c._noiseSteps)
            text += (text.empty() ? "" : " ") + (s.empty() ? string("(the noise)") : s);
        _log.info("Noise: %s has been muted for it %u time%s, warned and then dropped", node.c_str(), 
            c._noiseStrikes, c._noiseStrikes == 1 ? "" : "s");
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
