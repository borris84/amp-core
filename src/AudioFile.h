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

#include <cstdint>
#include <string>
#include <vector>

#include "PCM16Frame.h"

namespace kc1fsz {

    namespace amp {

/**
 * Loads a short sound file (ex: an announcement) and converts it to 20ms
 * frames of 48K PCM, ready to go on a BridgeCall play queue. The last frame
 * is padded with silence.
 *
 * Supported formats:
 * - .wav: 16-bit PCM or G.711 mu-law, mono or stereo (mixed to mono),
 *   8, 16 or 48 kHz.
 * - Asterisk raw formats: .ulaw/.ul (8 kHz mu-law), .sln/.raw (8 kHz
 *   16-bit little-endian), .sln16 (16 kHz), .sln48 (48 kHz).
 *
 * @param maxSeconds Longer files are truncated (with a warning in err).
 * @param err Set to a description of the problem on failure, or of any
 *   warning on success.
 * @returns true if the file was loaded.
 */
bool loadAudioFile48K(const char* path, std::vector<PCM16Frame>& frames,
    std::string& err, unsigned maxSeconds = 60);

/**
 * Same as above for a file that has already been read into memory. The
 * name is only used to pick the format by extension.
 */
bool decodeAudioFile48K(const char* name, const uint8_t* data, size_t len,
    std::vector<PCM16Frame>& frames, std::string& err, unsigned maxSeconds = 60);

    }
}
