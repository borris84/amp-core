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

#include <functional>
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace kc1fsz {
    namespace amp {

/**
 * Looks for what keeps a node from being registered or called, as ASL3's asl-node-auth-check
 * does: the settings, the registration, the address that others see, DNS, and whether the node 
 * can be reached from outside. Changes nothing. The finding names (id) are those of ASL's tool
 * where it has the same check, and so is the JSON.
 *
 * It takes some seconds (up to about 15 without a network), so not on the main thread. Linux only.
 */
class NodeCheck {
public:

    enum class Level { INFO, OK, WARNING, ERROR };

    struct Finding {
        std::string id;
        Level level = Level::INFO;
        std::string message;
        // What to do about it
        std::string advice;
        nlohmann::json data = nlohmann::json::object();
    };

    struct Section {
        std::string id;
        std::string title;
        // Empty: not about one node
        std::string node;
        std::vector<Finding> findings;
        void add(const std::string& id, Level level, const std::string& message, 
            const std::string& advice = "", const nlohmann::json& data = nlohmann::json::object()) {
            findings.push_back({ id, level, message, advice, data }); }
        bool has(Level level) const;
    };

    struct Node {
        std::string number;
        std::string password;
        // Reported to the stats server
        bool stats = true;
    };

    /** What to check: the program fills it in from its settings. */
    struct Setup {
        // ex: "amp-hub"
        std::string program;
        std::string version;
        std::vector<Node> nodes;
        unsigned iaxPort = 4569;
        std::string regUrl;
        std::string dnsRoot = "nodes.allstarlink.org";
        // Where to ask the running program (empty: this is the running program)
        std::string controlSocket;
        // What was found in the settings themselves
        Section config { "config", "Settings", "", {} };
        // The settings are so wrong that there is nothing more to check
        bool stop = false;
    };

    struct Report {
        std::string program, version;
        time_t started = 0, finished = 0;
        bool aborted = false;
        std::vector<Section> sections;
        unsigned count(Level level) const;
        // 0: no errors (there may be warnings), 1: errors, 2: it could not be done
        int exitStatus() const { return aborted ? 2 : count(Level::ERROR) > 0 ? 1 : 0; }
    };

    /** @param onlyNode Only this node, if it isn't empty */
    static Report run(const Setup& setup, const std::string& onlyNode = "");

    static std::string toText(const Report& r);
    static nlohmann::json toJson(const Report& r);

    /** 
     * The command line: <program> --check [--json] [--node <node>] [--<fileOption> <file>] 
     * @param setup Makes the setup from the file (empty: not given)
     * @returns the exit status, or -1 if --check isn't there
     */
    static int commandLine(int argc, const char** argv, const std::string& fileOption, 
        std::function<Setup(const std::string& file)> setup);

    // ----- For the settings --------------------------------------------------

    /** Is the number one that AllStarLink could have given, and the password filled in? */
    static void checkNodes(Setup& setup);

    /** 
     * A file of settings, as systemd's EnvironmentFile. Says what is wrong with the lines, with 
     * names that aren't known (a typing mistake), and with values that aren't ON or OFF.
     * @returns false if it can't be read
     */
    static bool readEnvFile(const std::string& file, std::map<std::string, std::string>& env, 
        Section& out);

    /** The name of a setting: is there one like this? (without AMP_ and AMP_NODE<n>_) */
    static bool isKnownSetting(const std::string& name);

    /** A JSON file: says where it is wrong. @param required It is wrong too if it's missing */
    static void checkJsonFile(const std::string& what, const std::string& file, bool required, 
        Section& out);

    /** The JSON files that the environment names */
    static void checkJsonFiles(const std::map<std::string, std::string>& env, Section& out);
};

    }
}
