/**
 * Copyright (C) 2025, Bruce MacKinnon KC1FSZ, All Rights Reserved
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

#include <cstdint>
#include <functional>

namespace kc1fsz {

class Log;

    namespace amp {

/**
 * This is a C++ "concept" which will be used to place some requirements
 * on the types that can be used in the SequencingBuffer template below.
 * Basically, the objects that are controlled by the sequencing buffer
 * must support three methods.
 */        
template <typename T>
concept HasFrameTimes = requires (const T b) {
    {b.getOrigMs()} -> std::same_as<uint32_t>; 
    {b.getRxMs()} -> std::same_as<uint32_t>; 
};

/**
 * An abstract interface of a SequencingBuffer, often called a "jitter buffer."
 * This interface defines the way that an application interacts with the buffer.
 */
template<HasFrameTimes T> class SequencingBuffer {
public:

    /**
     * Called to play a voice frame.
     * 
     * @param frame The voice content
     * @param localMs The local clock that the voice frame applies to. This is 
     * provided for reference purposes and normally would be ignored - just process 
     * the frame immediately on this method call.
     */
    using playCb = std::function<void(const T& frame, uint32_t localMs)>;

    /**
     * Called when voice interpolation is needed. 
     * 
     * @param origMs The start of the spot in the origin timeline
     * that is missing and therefore needs to be interpolated.
     * @param localMs Same as for playVoice().
     * @param durationMs The duration of the interpolation needed 
     * in milliseconds. This flexibility is provided in case 
     * the stream is being slowed down/sped up.
     */
    using interpCb = std::function<void(uint32_t origMs, uint32_t localMs, uint32_t durationMs)>;

    /**
     * Clears all state and returns statistical parameters to initial condition.
     * This would typically be called at the beginning of a call.
     */
    virtual void reset() = 0;

    /**
     * @returns true if a talkspurt is actively being played.
     */
    virtual bool inTalkspurt() const = 0;

    /**
     * @returns The oldest frame that is waiting on the buffer (not yet played
     * or discarded), or null if there isn't one. Used during an interpolation
     * request, when this is the frame that follows the gap, to let a CODEC 
     * recover the missing frame from it (ex: Opus in-band FEC). The pointer is
     * valid until the next call to consume() or playOut().
     */
    virtual const T* peekFirst() const = 0;

    /**
     * Called when a frame is received.
     * 
     * @return true if the message was consumed, false if it was ignored and can be 
     * discarded (i.e. all full)
     */
    virtual bool consume(Log& log, const T& payload) = 0;

    /**
     * Should be called periodically (precisely on the audio tick interval) to ask the 
     * buffer to produce any outgoing frames that are due at the specified localMs.
     * On each call we would expect (a) zero or more signalling frames and (b) EITHER 
     * one voice frame or one interpolation request.
     * 
     * @param localMs 
     * @param sink Where the frames should be sent.
     */
    virtual void playOut(Log& log, uint32_t localMs, playCb p, interpCb i) = 0;
};
    }
}
