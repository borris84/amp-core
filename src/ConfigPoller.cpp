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
#include <filesystem>
#include <fstream>
#include <sstream>
#include <iostream>

#include "kc1fsz-tools/Log.h"

#if !defined(_WIN32) && !defined(__APPLE__)
#include "sound-map.h"
#endif

#include "ConfigPoller.h"

#define CMEDIA_VENDOR_ID ("0d8c")

using namespace std;
using json = nlohmann::json;

namespace kc1fsz {
    namespace amp {

ConfigPoller::ConfigPoller(Log& log, const char* cfgFileName, 
    std::function<void(const json& cfg)> cb,
    std::function<void(const json& cfg)> startupCb) 
:   _log(log),
    _fn(cfgFileName),
    _cb(cb),
    _startupCb(startupCb) { 
}

void ConfigPoller::oneSecTick() {   

    try {
        // Get the last update time. This also has the side-effect of 
        // validating the location of the config file.
        auto ftime = std::filesystem::last_write_time(_fn);
        _configLoadErrorDisplayed = false;

        if (_startup || ftime > _lastUpdate) {
            _lastUpdate = ftime;
            try {
                json j = json::parse(ifstream(_fn));
                _populateDefaults(j);
                // Fire the callbacks
                json rest = j, audio;
                for (const char* k : { "audio", "audioPresets" }) {
                    audio[k] = j.contains(k) ? j[k] : json();
                    rest.erase(k);
                }
                // (these change each time that it is saved)
                rest.erase("lastUpdateMs");
                rest.erase("version");
                const bool onlyAudio = !_startup && _audioCb && rest == _lastRest && audio != _lastAudio;
                _lastRest = rest;
                _lastAudio = audio;
                if (_audioCb)
                    _audioCb(j);
                if (onlyAudio)
                    _log.info("Audio processing settings changed");
                else
                    _cb(j);
                if (_startup && _startupCb)
                    _startupCb(j);
            } catch(json::exception& ex) {
                _log.error("Config file format error %s", ex.what());
            } catch (exception& ex) {
                _log.error("Unable to load config: %s", ex.what());
            }
            _startup = false;
        }

    } catch (exception& ex) {
        if (!_configLoadErrorDisplayed) {
            _log.error("Unable to load config %s", ex.what());
            _configLoadErrorDisplayed = true;
        }
    }
}

static void setDefault(json& j, const char* name, const char* value) {
    if (!j.contains(name))
        j[name] = value;
}

void ConfigPoller::_populateDefaults(json& j) {

    setDefault(j, "node", "");
    setDefault(j, "password", "");
    setDefault(j, "privateKey", "");
    setDefault(j, "callsign", "");
    // How this program is known: "node" (a node number and its password, 
    // registered) or "app" (an AllStarLink account's call sign and password, 
    // calling nodes as an app does, ASL002)
    setDefault(j, "loginMode", "node");
    setDefault(j, "appCallsign", "");
    setDefault(j, "appPassword", "");
    setDefault(j, "iaxPort", "4569");
    setDefault(j, "setupMode", "0");
    setDefault(j, "aslTxMixASet", "0");
    setDefault(j, "aslTxMixBSet", "0");
    setDefault(j, "aslRxMixerSet", "0");
    setDefault(j, "aslStatUrl", "http://stats.allstarlink.org/uhandler.php");
    setDefault(j, "aslRegUrl", "https://register.allstarlink.org");
    setDefault(j, "aslDnsRoot", "nodes.allstarlink.org");
#if defined(_WIN32) || defined(__APPLE__)
    // (none: the file is optional, and there is no /etc/ampersand)
    setDefault(j, "authFile", "");
#else
    setDefault(j, "authFile", "/etc/ampersand/auth.txt");
#endif
    setDefault(j, "hangDelay", "500");
    // The courtesy tones are off until they are turned on. (There was one before, 
    // "courtesyTone", always on: it isn't used any more.)
    setDefault(j, "courtesyEnable", "0");
    setDefault(j, "courtesyToneLocal", "(440,0,100,2048)");
    setDefault(j, "courtesyToneRemote", "(440,0,100,2048)");
    setDefault(j, "courtesyToneUnlinked", "(440,0,100,2048)");
    // (not like the others, so that it can be told that nobody hears you)
    setDefault(j, "courtesyToneMonitor", "(660,0,100,2048)(440,0,100,2048)");
    setDefault(j, "courtesyDelay", "500");
    setDefault(j, "rxDelay", "0");
    setDefault(j, "rxStartTrim", "0");
    setDefault(j, "dtmfMute", "1");
    setDefault(j, "rxDenoise", "0");
    // Speech on the radio (amp-server; see SpeechService)
    setDefault(j, "speechEnable", "0");
    setDefault(j, "speechAnnounce", "all");
    setDefault(j, "speechNames", "node");
    setDefault(j, "speechMessages", "0");
    setDefault(j, "speechDuck", "9");
    setDefault(j, "speechHold", "0");
#ifdef _WIN32
    setDefault(j, "speechEngine", "sapi");
    setDefault(j, "speechAccent", "");
#elif defined(__APPLE__)
    setDefault(j, "speechEngine", "mac");
    setDefault(j, "speechAccent", "");
#else
    setDefault(j, "speechEngine", "espeak");
    setDefault(j, "speechAccent", "en-gb");
#endif
    setDefault(j, "speechVoice", "");
    setDefault(j, "speechRate", "220");
    setDefault(j, "speechPitch", "50");
    setDefault(j, "speechLevel", "0");
    setDefault(j, "speechInit", "");
    setDefault(j, "aslAudioDevice", "");
    setDefault(j, "aslCosDevice", "");
    setDefault(j, "aslPttDevice", "");

    // If there is no USB sound device selected, default to the first C-Media 
    // device we can find.
    if (!j.contains("aslAudioDevice") || j["aslAudioDevice"].get<std::string>().empty()) {
#if !defined(_WIN32) && !defined(__APPLE__)
        visitUSBDevices2([&j](
            const char*, const char*, 
            const char* vendorId, const char*, const char* portPath, int, int) {
                if (strcasecmp(vendorId, CMEDIA_VENDOR_ID) == 0) {
                    string val("usbaud ");
                    val += portPath;
                    j["aslAudioDevice"] = val;
                }
            });
#endif            
    }

    if (!j.contains("aslCosDevice") || j["aslCosDevice"].get<std::string>().empty()) {
#if !defined(_WIN32) && !defined(__APPLE__)
        visitUSBDevices2([&j](
            const char*, const char*, 
            const char* vendorId, const char*, const char* portPath, int, int) {
                if (strcasecmp(vendorId, CMEDIA_VENDOR_ID) == 0) {
                    string val("usbaud ");
                    val += portPath;
                    j["aslCosDevice"] = val;
                }
            });
#endif            
    }
    setDefault(j, "aslCosSignal", "voldn");
    setDefault(j, "aslCosInvert", "0");

    setDefault(j, "aslCtcssDevice", "");
    setDefault(j, "aslCtcssSignal", "");
    setDefault(j, "aslCtcssInvert", "0");

    if (!j.contains("aslPttDevice") || j["aslPttDevice"].get<std::string>().empty()) {
#if !defined(_WIN32) && !defined(__APPLE__)
        visitUSBDevices2([&j](
            const char*, const char*, 
            const char* vendorId, const char*, const char* portPath, int, int) {
                if (strcasecmp(vendorId, CMEDIA_VENDOR_ID) == 0) {
                    string val("usbaud ");
                    val += portPath;
                    j["aslPttDevice"] = val;
                }
            });
#endif            
    }
    setDefault(j, "aslPttSignal", "gpio3");
    setDefault(j, "aslPttInvert", "0");

    if (!j.contains("favorites"))
        j["favorites"] = "2002:ASL Parrot,55553:Parrot,27339:East Coast Reflector";
    setDefault(j, "kfnodes", "");
    // Accept calls from apps using ASL App Authentication (opt-in)
    setDefault(j, "appAuth", "0");
    // The CODECs offered, in order (see setCodecPriority()). Opus is first. A file
    // from before there was a list keeps what its codecG722 and codecSlin48 
    // switches turned on (48K linear goes after Opus); codecOpus is no longer
    // needed: Opus is offered unless the list leaves it out.
    if (!j.contains("codecPriority") || !j["codecPriority"].is_string() ||
        j["codecPriority"].get<std::string>().empty()) {
        auto on = [&j](const char* name) {
            return j.contains(name) && j[name].is_string() && j[name].get<std::string>() == "1";
        };
        std::string p = "opus";
        if (on("codecSlin48"))
            p += ",slin48";
        p += ",slin16";
        if (on("codecG722"))
            p += ",g722";
        // (G.726 before mu-law: many HamVoIP nodes prefer it, and don't negotiate
        // when mu-law is ahead of it)
        p += ",slin8,g726,ulaw";
        j["codecPriority"] = p;
    }
    if (!j.contains("kfdelay"))
        j["kfdelay"] = "2000";
    if (!j.contains("callsign"))
        j["callsign"] = "";
    if (j.contains("aslStatUrl")) {
        // Correct a mistake
        if (j["aslStatUrl"] == "http://stats.allstarlink.org/uhandler")
            j["aslStatUrl"] = "http://stats.allstarlink.org/uhandler.php";
    }

    // EchoLink. (The configuration page turns off the fields that aren't here.)
    setDefault(j, "echolinkEnable", "OFF");
    setDefault(j, "echolinkNode", "1999");
    setDefault(j, "echolinkCall", "");
    setDefault(j, "echolinkPassword", "");
    setDefault(j, "echolinkLocation", "");
    setDefault(j, "echolinkInfo", "");
    setDefault(j, "echolinkMax", "5");
    setDefault(j, "echolinkPort", "5198");
    setDefault(j, "echolinkServers", "");

    // SA818 defaults

    if (!j.contains("sa818port")) {
        j["sa818port"] = "";
    }
    if (!j.contains("sa818bw")) {
        j["sa818bw"] = "1";
    }
    if (!j.contains("sa818txf")) {
        j["sa818txf"] = "";
    }
    if (!j.contains("sa818txpl")) {
        j["sa818txpl"] = "0000";
    }
    if (!j.contains("sa818rxf")) {
        j["sa818rxf"] = "";
    }
    if (!j.contains("sa818rxpl")) {
        j["sa818rxpl"] = "0000";
    }
    if (!j.contains("sa818sq")) {
        j["sa818sq"] = "4";
    }
    if (!j.contains("sa818vol")) {
        j["sa818vol"] = "8";
    }
    if (!j.contains("sa818emp")) {
        j["sa818emp"] = "0";
    }
    if (!j.contains("sa818lpf")) {
        j["sa818lpf"] = "0";
    }
    if (!j.contains("sa818hpf")) {
        j["sa818hpf"] = "0";
    }

    if (!j.contains("sa818port_1")) {
        j["sa818port_1"] = "";
    }
    if (!j.contains("sa818bw_1")) {
        j["sa818bw_1"] = "1";
    }
    if (!j.contains("sa818txf_1")) {
        j["sa818txf_1"] = "";
    }
    if (!j.contains("sa818txpl_1")) {
        j["sa818txpl_1"] = "0000";
    }
    if (!j.contains("sa818rxf_1")) {
        j["sa818rxf_1"] = "";
    }
    if (!j.contains("sa818rxpl_1")) {
        j["sa818rxpl_1"] = "0000";
    }
    if (!j.contains("sa818sq_1")) {
        j["sa818sq_1"] = "4";
    }
    if (!j.contains("sa818vol_1")) {
        j["sa818vol_1"] = "8";
    }
    if (!j.contains("sa818emp_1")) {
        j["sa818emp_1"] = "0";
    }
    if (!j.contains("sa818lpf_1")) {
        j["sa818lpf_1"] = "0";
    }
    if (!j.contains("sa818hpf_1")) {
        j["sa818hpf_1"] = "0";
    }

    if (!j.contains("duplexmode")) {
        j["duplexmode"] = "0";
    }
    if (!j.contains("echogain")) {
        j["echogain"] = "0";
    }
    // (duplexmode 2: the sound card plays the microphone itself, at this level in dB)
    setDefault(j, "hwsidetonegain", "0");
}

    }
}

