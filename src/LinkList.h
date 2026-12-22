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

#include <algorithm>
#include <cctype>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace kc1fsz {

/**
 * Calls f(mode, node) for each node of an ASL link list ("T2000,R2001,C2002",
 * what an "L" text says without the "L "). The mode is T (transceive), R
 * (receive only) or C (connecting).
 */
inline void visitLinkList(const std::string& list,
    const std::function<void(char, const std::string&)>& f) {
    size_t p = 0;
    while (p < list.size()) {
        size_t e = list.find(',', p);
        if (e == std::string::npos)
            e = list.size();
        std::string t = list.substr(p, e - p);
        p = e + 1;
        while (!t.empty() && isspace((unsigned char)t.back())) t.pop_back();
        while (!t.empty() && isspace((unsigned char)t.front())) t.erase(0, 1);
        if (t.size() < 2)
            continue;
        // (every node has its mode letter: "TK4GDS" is the app K4GDS)
        if (t[0] == 'T' || t[0] == 'R' || t[0] == 'C')
            f(t[0], t.substr(1));
        else
            f('T', t);
    }
}

/**
 * Makes a node's link list the way app_rpt does: each link and then the nodes
 * that it says are linked to it, so the whole network that a node reaches is in
 * it (not only its own links). Each node is in it once, and not the excluded
 * ones (the node itself, and the node that the list goes to).
 */
class LinkListBuilder {
public:

    LinkListBuilder(std::vector<std::string> exclude = {}) : _exclude(std::move(exclude)) { }

    /** @returns False if it was already there (or excluded). */
    bool add(char mode, const std::string& node) {
        if (node.empty() ||
            std::find(_exclude.begin(), _exclude.end(), node) != _exclude.end() ||
            std::find(_nodes.begin(), _nodes.end(), node) != _nodes.end())
            return false;
        _nodes.push_back(node);
        _items.push_back(std::string(1, mode) + node);
        return true;
    }

    /**
     * The nodes behind a link (its link list). Behind a link that isn't
     * transceive, everything is what it is: R behind R, C behind C (as app_rpt).
     * (Add all of the links first, so a node that is linked here directly has
     * its own mode.)
     */
    void addBehind(char mode, const std::string& list) {
        visitLinkList(list, [this, mode](char m, const std::string& n) {
            if (mode == 'R' && m == 'T') m = 'R';
            if (mode == 'C') m = 'C';
            add(m, n);
        });
    }

    /** "T2000", "R2001"... in the order they were added. */
    const std::vector<std::string>& items() const { return _items; }

    std::string str(const char* sep = ",") const {
        std::string r;
        for (size_t i = 0; i < _items.size(); i++)
            r += (i ? sep : "") + _items[i];
        return r;
    }

private:

    std::vector<std::string> _exclude;
    std::vector<std::string> _nodes;
    std::vector<std::string> _items;
};

// Numbers under 2000 are private: the same one can be in two places
inline bool isPublicNode(const std::string& n) {
    return n.size() >= 4 && n.find_first_not_of("0123456789") == std::string::npos && 
        !(n.size() == 4 && n[0] == '1');
}

/** One of the links for findLoops(): report is its link list. */
struct LoopLink { std::string node; std::string report; };
/** Two links (indexes) that make a loop, and a node that shows it. */
struct Loop { unsigned a, b; std::string via; };

/** The links that lead to each other. */
inline std::vector<Loop> findLoops(const std::vector<LoopLink>& links) {
    std::vector<Loop> loops;
    // The nodes that each link leads to (both ways: not what is only monitored), 
    // and the links that lead to each node
    std::vector<std::set<std::string>> behind(links.size());
    std::map<std::string, std::vector<unsigned>> leadTo;
    for (unsigned i = 0; i < links.size(); i++)
        visitLinkList(links[i].report, [&](char mode, const std::string& n) {
            if (mode == 'T' && n != links[i].node && isPublicNode(n) && behind[i].insert(n).second)
                leadTo[n].push_back(i);
        });
    std::set<std::pair<unsigned, unsigned>> seen;
    // Each leads to the other. (Not just one of them: the lists go round a loop,
    // so the links that are in it lead to the ones that aren't as well.)
    for (unsigned i = 0; i < links.size(); i++) {
        auto l = leadTo.find(links[i].node);
        if (l == leadTo.end())
            continue;
        for (unsigned j : l->second)
            if (j > i && behind[i].count(links[j].node) && seen.insert({ i, j }).second)
                loops.push_back({ i, j, links[i].node });
    }
    // Both lead to the same node, which doesn't say what it is linked to itself
    for (const auto& l : leadTo)
        for (size_t x = 0; x < l.second.size(); x++)
            for (size_t y = x + 1; y < l.second.size(); y++) {
                const unsigned i = l.second[x], j = l.second[y];
                if (!behind[i].count(links[j].node) && !behind[j].count(links[i].node) &&
                    seen.insert({ i, j }).second)
                    loops.push_back({ i, j, l.first });
            }
    return loops;
}

}
