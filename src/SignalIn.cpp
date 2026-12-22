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
/*
CM108 - HID offset 0, HID mask 0x02 used for COS.
*/
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>
#include <termios.h>
#include <sys/ioctl.h>

#include <cassert>
#include <iostream>
#include <cstring>

#include "kc1fsz-tools/Common.h"
#include "kc1fsz-tools/Log.h"
#include "kc1fsz-tools/Clock.h"

#include "MessageConsumer.h"
#include "SignalIn.h"

#define DEST_CALL_ID (1)
// How often to look for a device that is missing
#define RETRY_SECS (2)

using namespace std;

namespace kc1fsz {
    namespace amp {

SignalIn::SignalIn(Log& log, Clock& clock, MessageConsumer& bus, unsigned radioLineId,
    Message::SignalType sigTypeOn, Message::SignalType sigTypeOff) 
:   _log(log), _clock(clock), _bus(bus), _radioLineId(radioLineId), _sigTypeOn(sigTypeOn),
    _sigTypeOff(sigTypeOff) {
}

int SignalIn::connect(std::function<int(bool retry)> opener) {
    _opener = opener;
    _retryCount = 0;
    int rc = _opener(false);
    // (what was open before isn't the signal any more)
    if (rc < 0)
        _closeDevice();
    return rc;
}

int SignalIn::openHid(const char* deviceName, const char* signalName) {

    // Ignore inconsequential opens
    if (_mode == Mode::MODE_HID && _deviceName == deviceName && _signalName == signalName)
        return 0;

    _closeDevice();

    if (strcmp(signalName, "voldn") == 0) {
        _hidOffset = 0;
        _hidMask = 0x02;
    } else if (strcmp(signalName, "volup") == 0) {
        _hidOffset = 0;
        _hidMask = 0x01;
    } else {
        if (!_retrying)
            _log.error("Unrecognized HID signal [%s]", signalName);
        return -1;
    }

    int fd;
    if ((fd = ::open(deviceName, O_RDWR | O_NONBLOCK | O_CLOEXEC)) < 0) {
        if (_retrying)
            return -1;
        if (errno == EACCES)
            _log.error("Cannot open HID device, permission denied");
        else 
            _log.error("Cannot open HID device %s %d", deviceName, errno);
        return -1;
    }

    _fd = fd;
    _hidAccPtr = 0;
    _hidPacketSize = 4;
    assert(_hidPacketSize <= MAX_HID_MESSAGE_SIZE);

    _mode = Mode::MODE_HID;
    _deviceName = deviceName;
    _signalName = signalName;

    return 0;
}

int SignalIn::openSerial(const char* deviceName, const char* signalName) {

    // Ignore inconsequential opens
    if (_mode == Mode::MODE_SERIAL && _deviceName == deviceName && _signalName == signalName)
        return 0;

    _closeDevice();

    if (strcmp(signalName, "cts") == 0)
        _ticomMask = TIOCM_CTS;
    else if (strcmp(signalName, "dcd") == 0)
        _ticomMask = TIOCM_CD;
    else {
        if (!_retrying)
            _log.error("Unrecognized serial signal [%s]", signalName);
        return -1;
    }

    int fd;
    if ((fd = ::open(deviceName, O_RDWR | O_NONBLOCK | O_NOCTTY | O_CLOEXEC)) < 0) {
        if (!_retrying)
            _log.error("Cannot open serial device %d", errno);
        return -1;
    }

    _fd = fd;
    _mode = Mode::MODE_SERIAL;    
    _deviceName = deviceName;
    _signalName = signalName;

    return 0;
}

void SignalIn::close() {
    _opener = nullptr;
    _closeDevice();
}

void SignalIn::_closeDevice() {
    if (_fd != -1)
        ::close(_fd);
    _fd = -1;
    _mode = Mode::MODE_NONE;
    _deviceName.clear();
    _signalName.clear();
    _rawKnown = false;
    // Nobody is going to see this signal end now, so it ends here
    _report(false);
}

void SignalIn::_deviceLost(int err) {
    _log.error("Input signal device %s is gone (%d)%s", _deviceName.c_str(), err,
        _opener ? ", waiting for it to come back" : "");
    _retryCount = 0;
    _closeDevice();
}

void SignalIn::setInvert(bool b) {
    if (_invert == b)
        return;
    _invert = b;
    if (_rawKnown)
        _setRaw(_raw);
}

void SignalIn::_pollHidStatus() {

    if (_fd == -1)
        return;

    // We're not assuming that the HID packet will arrive in once piece. This
    // code accumulates until a complete packet is received.
    char buffer[16];
    int rc = read(_fd, buffer, sizeof(buffer));
    if (rc > 0) {
        for (unsigned i = 0; i < (unsigned)rc; i++) {
            // NOTE ON BUFFER SAFETY: There is an assert above that checks to make
            // sure that _hidPacketSize < MAX_HID_MESSAGE_SIZE to prevent overrun.
            _hidAcc[_hidAccPtr++] = buffer[i];
            // Full packet accumulated yet?  If so, process and reset the 
            // accumulation.
            if (_hidAccPtr == _hidPacketSize) {
                _processHidPacket(_hidAcc, _hidPacketSize);
                _hidAccPtr = 0;
            }
        }
    }
    else if (rc == -1 && (errno == EWOULDBLOCK || errno == EINTR)) {
        // Ignore this case, normal
    }
    else {
        _deviceLost(rc == -1 ? errno : 0);
    }
}

void SignalIn::_processHidPacket(const uint8_t* packet, unsigned packetLen) {
    // Note that HID messages may be generated for a number of reasons (ex: the 
    // other inputs). Only a change of our signal is reported.
    _setRaw((packet[_hidOffset] & _hidMask) != 0);
}

void SignalIn::_pollSerialStatus() {

    if (_fd == -1)
        return;

    int status = 0;
    if (ioctl(_fd, TIOCMGET, &status) == 0)
        // Mask off the bit we care about
        _setRaw((status & _ticomMask) != 0);
    else
        _deviceLost(errno);
}

void SignalIn::_setRaw(bool raw) {
    _raw = raw;
    _rawKnown = true;
    _report(_invert ? !raw : raw);
}

void SignalIn::_report(bool active) {
    if (active == _active)
        return;
    _active = active;
    MessageEmpty msg = MessageEmpty::signal((active) ? _sigTypeOn : _sigTypeOff);
    msg.setDest(_radioLineId, DEST_CALL_ID);
    _bus.consume(msg);
}

// ----- Runnable ---------------------------------------------------------

int SignalIn::getPolls(pollfd* fds, unsigned fdsCapacity) {
    return 0;
}

void SignalIn::audioRateTick(uint32_t) {
    if (_mode == Mode::MODE_HID)
        _pollHidStatus();
    else if (_mode == Mode::MODE_SERIAL)
        _pollSerialStatus();
}

void SignalIn::oneSecTick() {
    if (_fd != -1 || !_opener)
        return;
    if (++_retryCount < RETRY_SECS)
        return;
    _retryCount = 0;
    _retrying = true;
    int rc = _opener(true);
    _retrying = false;
    if (rc < 0)
        _closeDevice();
    else
        _log.important("Input signal %s is connected to %s", _signalName.c_str(), _deviceName.c_str());
}

    }
}
