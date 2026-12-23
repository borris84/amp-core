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

#include "Bridge.h"
#include "HubActions.h"

#include <memory>
#include <vector>

namespace kc1fsz {
    namespace amp {

/**
 * NodeActions for a Bridge: each one is run on the loop thread (the Bridge
 * runs HubActions every tick, see Bridge::setActions()).
 */
class BridgeNodeActions : public NodeActions {
public:

    BridgeNodeActions(Bridge& bridge, HubActions& actions)
    :   _bridge(bridge), _actions(actions) { }

    std::string ilink(unsigned function, const std::string& node) override {
        return _actions.run([this, function, node]() { return _bridge.ilink(function, node); });
    }
    std::string function(const std::string& digits) override {
        return _actions.run([this, digits]() { return _bridge.runFunction(digits); });
    }
    std::string dropCall(const std::string& node) override {
        return _actions.run([this, node]() { return _bridge.dropNode(node); });
    }
    std::string moveToChannel(const std::string& node, unsigned channel) override {
        return _actions.run([this, node, channel]() { return _bridge.moveNode(node, channel); });
    }
    std::string sendDtmf(const std::string& node, const std::string& digits) override {
        return _actions.run([this, node, digits]() { return _bridge.sendDtmf(node, digits); });
    }
    std::string listLinks() override {
        return _actions.run([this]() { return _bridge.listLinks(); });
    }
    bool permanentLinks(std::vector<PermanentLinkStatus>& links) override {
        // (shared: if the loop thread is late, the task can still run after this returns)
        auto result = std::make_shared<std::vector<PermanentLinkStatus>>();
        const std::string r = _actions.run([this, result]() { 
            return _bridge.permanentLinks(*result) ? std::string("ok") : std::string(); 
        });
        if (r != "ok")
            return false;
        links = *result;
        return true;
    }

private:

    Bridge& _bridge;
    HubActions& _actions;
};

    }
}
