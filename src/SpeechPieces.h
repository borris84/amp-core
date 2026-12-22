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

#include <string>
#include <vector>

namespace kc1fsz {
    namespace amp {

/**
 * Speech is asked for a sentence (or a clause) at a time and the pieces are
 * joined, so that what repeats ("Parrot connected.", "Peak is minus 8db,") is
 * paid for once whatever it is said with.
 */
struct SpeechPiece {
    enum End { LAST, SENTENCE, CLAUSE };
    std::string text;
    End end = LAST;
};

/**
 * Cuts text after the end of each sentence (". ", "! ", "? ", and "。！？"
 * "؟ " "। "), and with clauses also after each comma (", ", "، ", "，、").
 * Not after one or two letters that start with a capital ("St. Louis",
 * "U.S."), nor inside a number ("14.5"). A tag ("[happy]") stays with the
 * sentence after it. 
 * @param clauses Also at commas.
 */
void splitSpeech(const std::string& text, bool clauses, std::vector<SpeechPiece>& out);

    }
}
