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
#include <chrono>

#include "HubActions.h"

using namespace std;

namespace kc1fsz {
    namespace amp {

string HubActions::run(Task task, unsigned timeoutMs) {
    auto item = make_shared<Item>();
    item->task = std::move(task);
    future<string> f = item->result.get_future();
    {
        lock_guard<mutex> g(_mutex);
        _items.push_back(item);
    }
    if (f.wait_for(chrono::milliseconds(timeoutMs)) != future_status::ready)
        // (the task stays queued and runs later; its result is dropped)
        return "The node didn't answer in time.\n";
    return f.get();
}

void HubActions::runPending() {
    deque<shared_ptr<Item>> items;
    {
        lock_guard<mutex> g(_mutex);
        if (_items.empty())
            return;
        items.swap(_items);
    }
    for (auto& item : items) {
        try {
            item->result.set_value(item->task());
        } catch (exception& ex) {
            item->result.set_value(string("Failed: ") + ex.what() + "\n");
        }
    }
}

    }
}
