/**
 * Copyright (C) 2025, Bruce MacKinnon KC1FSZ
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
#include <string>

#include <cstdint>

#include "Message.h"
#include "Runnable2.h"

namespace kc1fsz {

class Log;
class Clock;
class MessageConsumer;

    namespace amp {

class SignalIn : public Runnable2 {
public:

    SignalIn(Log& log, Clock& clock, MessageConsumer& bus, unsigned radioLineId,
         Message::SignalType sigTypeOn, Message::SignalType sigTypeOff);

    int openHid(const char* hidDeviceName, const char* signal);
    int openSerial(const char* serialDeviceName, const char* signal);
    /**
     * Opens the signal with a function that finds its device and calls openHid() or
     * openSerial(), and keeps it open: if that fails, or the device goes away (a USB
     * interface that was unplugged or lost its power for a moment), the function is 
     * called again until it works. The device may come back with another name, so 
     * the function should look for it each time. 
     *
     * @param opener Called with false the first time and true for each retry (when 
     * it shouldn't log). Returns 0 when the signal is open.
     * @returns What the opener returned.
     */
    int connect(std::function<int(bool retry)> opener);

    /** Closes the signal (for good: no more retries). An active signal goes inactive. */
    void close();

    void setInvert(bool b);

    bool isOpen() const { return _fd != -1; }

    // ----- Runnable ---------------------------------------------------------

    virtual int getPolls(pollfd* fds, unsigned fdsCapacity);
    virtual void audioRateTick(uint32_t tickMs);
    virtual void oneSecTick();

private:

    enum Mode {
        MODE_NONE,
        MODE_HID,
        MODE_SERIAL
    };

    Log& _log;
    Clock& _clock;
    MessageConsumer& _bus;
    unsigned _radioLineId;
    Message::SignalType _sigTypeOn;
    Message::SignalType _sigTypeOff;

    std::string _deviceName;
    std::string _signalName;
    Mode _mode = Mode::MODE_NONE;

    // (-1 is closed: 0 is a real descriptor)
    int _fd = -1;
    bool _invert = false;
    // The last level that was read (before any inversion), if there was one
    bool _raw = false;
    bool _rawKnown = false;
    // What the rest of the system was told last
    bool _active = false;

    std::function<int(bool)> _opener;
    bool _retrying = false;
    unsigned _retryCount = 0;

    void _closeDevice();
    void _deviceLost(int err);
    void _setRaw(bool raw);
    void _report(bool active);

    // ----- HID Related -----------------------------------------------------

    void _pollHidStatus();
    void _processHidPacket(const uint8_t* packet, unsigned packetLen);
    
    static const unsigned MAX_HID_MESSAGE_SIZE = 8;
    uint8_t _hidAcc[MAX_HID_MESSAGE_SIZE] = {};
    unsigned _hidAccPtr = 0;

    // These can be configured according to the behavior of the HID device.
    unsigned _hidPacketSize = 4;
    // CM108 Volume Down button is register 0, bit 0x02.
    unsigned _hidOffset = 0;
    uint8_t _hidMask = 0x02;

    // ----- Serial Related ---------------------------------------------------

    int _ticomMask = 0;

    void _pollSerialStatus();
};

    }
}

   