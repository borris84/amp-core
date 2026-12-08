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

#include <algorithm>
#include <cctype>
#include <functional>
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

}
