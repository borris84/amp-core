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

#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace kc1fsz {
    namespace amp {

/**
 * A node's lists, the way ASL3 keeps them in its database: an allowlist and a
 * denylist (and others, ex: bridgeignore), each a set of entries with a reason.
 * An entry is a node number (it matches nodes) or a call sign (it matches app
 * users, without regard to case).
 *
 * Who may connect also depends on two policies, one for nodes and one for apps:
 * OPEN (anybody but the denylist) or ALLOWLIST (only the allowlist, and never
 * the denylist).
 *
 * Kept in a JSON file that can be written by hand and is read again when it
 * changes:
 *
 *   {"allowlist": {"506310": "spoke", "W1AW": ""}, "denylist": {"1999": "abuse"}}
 *
 * Thread-safe.
 */
class NodeLists {
public:

    enum class Policy { OPEN, ALLOWLIST };

    static bool validFamily(const std::string& f);
    static bool validEntry(const std::string& e);
    static bool parsePolicy(const std::string& s, Policy& p);
    static const char* policyName(Policy p) { return p == Policy::OPEN ? "open" : "allowlist"; }

    /** A missing file is fine (empty lists). */
    bool load(const std::string& path, std::string& err);
    bool reloadIfChanged(std::string& err);
    std::string getPath() const;

    void setPolicies(Policy nodes, Policy apps) {
        std::lock_guard<std::mutex> g(_mutex);
        _nodePolicy = nodes; _appPolicy = apps;
    }
    Policy getNodePolicy() const { std::lock_guard<std::mutex> g(_mutex); return _nodePolicy; }
    Policy getAppPolicy() const { std::lock_guard<std::mutex> g(_mutex); return _appPolicy; }

    /**
     * May this caller connect?
     * @param app An app user (who is its call sign), or a node (who is its number).
     * @param why Set when not.
     */
    bool admits(bool app, const std::string& who, std::string& why) const;

    /** Is the entry on the list? (Call signs without regard to case.) */
    bool has(const std::string& family, const std::string& entry) const;

    bool put(const std::string& family, const std::string& entry, const std::string& reason,
        std::string& err);
    /** @returns False if it wasn't there. */
    bool del(const std::string& family, const std::string& entry, std::string& err);
    /** @returns How many were removed. */
    unsigned deltree(const std::string& family, std::string& err);
    /** Replaces a whole list (ex: from amp-central). */
    bool replace(const std::string& family, const std::map<std::string, std::string>& entries,
        std::string& err);

    std::map<std::string, std::string> get(const std::string& family) const;
    std::vector<std::string> families() const;

    /**
     * A short fingerprint of the lists (for checking that copies are the same):
     * FNV-1a 64 of the canonical text "family\tentry\treason\n" sorted, as hex.
     */
    std::string fingerprint() const;
    static std::string fingerprintOf(const std::map<std::string, std::map<std::string, std::string>>& lists);

private:

    static std::string _key(const std::string& entry);
    bool _loadLocked(std::string& err);
    bool _save(std::string& err);
    static std::string _stamp(const std::string& path);

    mutable std::mutex _mutex;
    std::string _path;
    std::string _loadedStamp;
    // family -> entry (as written) -> reason
    std::map<std::string, std::map<std::string, std::string>> _lists;
    Policy _nodePolicy = Policy::OPEN;
    Policy _appPolicy = Policy::OPEN;
};

    }
}
