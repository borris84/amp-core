/**
 * Copyright (C) 2026, Bruce MacKinnon KC1FSZ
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
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>
#include <poll.h>
#include <termios.h>
#include <sys/ioctl.h>

#include <iostream>
#include <cassert>
#include <cstring> 

#include "kc1fsz-tools/Common.h"
#include "kc1fsz-tools/Log.h"
#include "kc1fsz-tools/Clock.h"

#include "MessageConsumer.h"
#include "SignalOut.h"

// How often to look for a device that is missing
#define RETRY_SECS (2)

using namespace std;

namespace kc1fsz {
    namespace amp {

SignalOut::SignalOut(Log& log, Clock& clock, MessageConsumer& bus, 
    Message::SignalType sigTypeOn, Message::SignalType sigTypeOff) 
:   _log(log), 
    _clock(clock), 
    _bus(bus),  
    _sigTypeOn(sigTypeOn),
    _sigTypeOff(sigTypeOff),
    // The debouncer is looking at the last raw value received from the message bus
    _debouncedState(clock, [this]() {
        return _rawValue;
    }) {
    // Attack is immediate
    _debouncedState.setActiveTime(0);
    // Release has some delay
    // ### TODO: MAKE THIS CONFIGURABLE
    _debouncedState.setInactiveTime(200);
}

int SignalOut::connect(std::function<int(bool retry)> opener) {
    _opener = opener;
    _retryCount = 0;
    int rc = _opener(false);
    // (what was open before isn't the signal any more)
    if (rc < 0)
        _closeDevice();
    return rc;
}

int SignalOut::openHid(const char* hidName, const char* signalName) {

    // Ignore inconsequential opens
    if (_mode == Mode::MODE_HID && _deviceName == hidName && _signalName == signalName)
        return 0;

    _closeDevice();

    if ((_fd = ::open(hidName, O_RDWR | O_NONBLOCK | O_CLOEXEC)) < 0) {
        _fd = -1;
        if (_retrying)
            return -1;
        if (errno == EACCES)
            _log.error("Cannot open HID device, permission denied");
        else 
            _log.error("Cannot open HID device %s %d", hidName, errno);
        return -1;
    }

    _hidPacketSize = 4;
    _hidOffset = 0;
    _hidMask = 0x04;
    _mode = Mode::MODE_HID;
    _deviceName = hidName;
    _signalName = signalName;

    _setInitialState();

    return isOpen() ? 0 : -1;
}

int SignalOut::openSerial(const char* deviceName, const char* signalName) {

    // Ignore inconsequential opens
    if (_mode == Mode::MODE_SERIAL && _deviceName == deviceName && _signalName == signalName)
        return 0;
   
    _closeDevice();

    if (strcmp(signalName, "rts") == 0)
        _ticomMask = TIOCM_RTS;
    else if (strcmp(signalName, "dtr") == 0)
        _ticomMask = TIOCM_DTR;
    else {
        if (!_retrying)
            _log.error("Unrecognized serial signal [%s]", signalName);
        return -1;
    }

    // Serial modem control signals are manipulated using ioctl() calls. So 
    // the port needs to be opened for this to work.
    if ((_fd = ::open(deviceName, O_RDWR | O_NONBLOCK | O_NOCTTY | O_CLOEXEC)) < 0) {
        if (!_retrying)
            _log.error("Cannot open serial device %d", errno);
        _fd = -1;
        return -1;
    }

    _mode = Mode::MODE_SERIAL;
    _deviceName = deviceName;
    _signalName = signalName;

    _setInitialState();

    return isOpen() ? 0 : -1;
}

void SignalOut::close() {
    _opener = nullptr;
    _closeDevice();
}

void SignalOut::_deviceLost(int err) {
    _log.error("Output signal device %s is gone (%d)%s", _deviceName.c_str(), err,
        _opener ? ", waiting for it to come back" : "");
    _retryCount = 0;
    _closeDevice();
}

void SignalOut::_setInitialState() {
    // When a device comes back the signal may be on already (ex: the audio 
    // came back first and keyed the transmitter), and it stays on
    if (!_retrying) {
        _rawValue = false;
        _officialValue = false;
    }
    _setOfficialValue(_officialValue);
}

void SignalOut::_closeDevice() {
    if (_fd != -1)
        ::close(_fd);
    _fd = -1;
    _mode = Mode::MODE_NONE;
    _deviceName.clear();
    _signalName.clear();
}

// ----- MessageConsumer --------------------------------------------------

void SignalOut::consume(const Message& msg) {
    if (msg.isSignal(_sigTypeOn))
        _rawValue = true;
    else if (msg.isSignal(_sigTypeOff))
        _rawValue = false;
}

void SignalOut::audioRateTick(uint32_t tickMs) {
    // Look for the transition of the debounced state
    if (_debouncedState.get() != _officialValue) {        
        _officialValue = _debouncedState.get();
        _setOfficialValue(_officialValue);
    }
}

void SignalOut::oneSecTick() {

    if (_fd != -1) {
        // Nothing is written while the signal doesn't change, so look for a 
        // device that went away
        pollfd p = { .fd = _fd, .events = 0, .revents = 0 };
        if (::poll(&p, 1, 0) > 0 && (p.revents & (POLLHUP | POLLERR | POLLNVAL)))
            _deviceLost(ENODEV);
        return;
    }

    if (!_opener || ++_retryCount < RETRY_SECS)
        return;
    _retryCount = 0;
    _retrying = true;
    int rc = _opener(true);
    _retrying = false;
    if (rc < 0)
        _closeDevice();
    else
        _log.important("Output signal %s is connected to %s", _signalName.c_str(), _deviceName.c_str());
}

void SignalOut::_setOfficialValue(bool s) {

    if (_fd == -1)
        return;

    const bool level = _invert ? !s : s;

    if (_mode == Mode::MODE_HID) {
        // RELEVANT: https://github.com/twilly/cm108/blob/master/cm108.c
        // #### TODO: GENERALIZE
        char msg[5] = { 0 };
        // GPIO3
        msg[2] = _hidMask;
        msg[3] = level ? _hidMask : 0;
        int rc = write(_fd, msg, 5);
        if (rc != 5) {
            const int err = errno;
            // (a device that is gone; anything else may be better the next time)
            if (rc == -1 && (err == ENODEV || err == EIO || err == ENXIO))
                _deviceLost(err);
            else
                _log.error("Signal out write error %d %d", rc, err);
        }
    }
    else if (_mode == Mode::MODE_SERIAL) {
        int status = 0;
        if (ioctl(_fd, TIOCMGET, &status) != 0) {
            _deviceLost(errno);
            return;
        }
        if (level)
            status |= _ticomMask;
        else
            status &= ~_ticomMask;
        ioctl(_fd, TIOCMSET, &status);
    }
}

    }
}
