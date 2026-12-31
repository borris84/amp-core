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
#include <iostream>
#include <thread>
#include <fstream>
#include <sstream>

extern "C" {
    #include "base64.h"
}

#ifdef _WIN32
#include <process.h>
#endif

// 3rd Party
#include <nlohmann/json.hpp>
#include "httplib.h"

#include "kc1fsz-tools/Log.h"
#include "kc1fsz-tools/CircularBuffer2Locked.h"
#include "kc1fsz-tools/Clock.h"
#include "kc1fsz-tools/threadsafequeue.h"
#include "kc1fsz-tools/linux/FileUtils.h"

#if !defined(_WIN32) && !defined(__APPLE__)
#include "sound-map.h"
#include "serial-map.h"
#include "LineUsb.h"
#endif

#include "Message.h"
#include "MessageConsumer.h"
#include "WebUi.h"
#include "ThreadUtil.h"
#include "TraceLog.h"
#include "SerialUtil.h"
#include "AudioProcessing.h"

#define CMEDIA_VENDOR_ID ("0d8c")
// The largest number of log lines that will be returned in a single response
#define LOG_PAYLOAD_LIMIT 128

using namespace std;

using json = nlohmann::json;

// https://github.com/yhirose/cpp-httplib
// https://github.com/nlohmann/json

/* 
External Resources
------------------
In order to simplify deployment, the static asset files (.html, .css, etc.) 
are converted into static resources and linked directly into the binary. This 
is done using the xxd command. Here's an example of what this looks like in a 
typical CMake file:

# Converting an html file into a .c file 
set(RESOURCE0 "${CMAKE_CURRENT_SOURCE_DIR}/amp-core/www/index.html")
set(OBJECT0 "${CMAKE_CURRENT_BINARY_DIR}/resource-amp-core-www-index.c")
set(NAME0 "_amp_core_www_index_html")
add_custom_command(
    OUTPUT ${OBJECT0}
    COMMAND xxd
    ARGS 
        -n ${NAME0}
        -i 
        ${RESOURCE0}
        ${OBJECT0}
    DEPENDS ${RESOURCE0}
)
*/
extern unsigned char _amp_core_www_index_html[];
extern unsigned int _amp_core_www_index_html_len;
extern unsigned char _amp_core_www_config_html[];
extern unsigned int _amp_core_www_config_html_len;
extern unsigned char _amp_core_www_main_css[];
extern unsigned int _amp_core_www_main_css_len;
extern unsigned char _amp_core_www_log_html[];
extern unsigned int _amp_core_www_log_html_len;

namespace kc1fsz {

    namespace amp {

json enumAudioDevice();
json enumMixSet(const string& menuName, const string& arg, Log& log);
json enumIODevice();
json enumInputSignal(const string& device);
json enumOutputSignal(const string& device);
json enumSerialDevice();

static void checkJSON(json j, const char* name) {
    if (!j[name].is_string()) {
        string msg = name;
        msg += " is missing/invalid";
        throw invalid_argument(msg);
    }
}

WebUi::WebUi(Log& log, Clock& clock, unsigned listenPort,
    unsigned networkDestLineId, unsigned radioDestLineId, const char* configFileName,
    const char* version, TraceLog& traceLog) 
:   _log(log), 
    _clock(clock),
    _listenPort(listenPort),
    _networkDestLineId(networkDestLineId),
    _radioDestLineId(radioDestLineId),
    _configFileName(configFileName),
    _version(version),
    _traceLog(traceLog) {
}

std::string WebUi::localIdentity(const json& cfg) {
    auto str = [&cfg](const char* k) {
        return cfg.contains(k) && cfg[k].is_string() ? cfg[k].get<std::string>() : std::string();
    };
    if (str("loginMode") == "app") {
        std::string c;
        for (char ch : str("appCallsign"))
            if (!isspace((unsigned char)ch))
                c += (char)toupper((unsigned char)ch);
        return c;
    }
    std::string n = str("node");
    trim(n);
    return n;
}

void WebUi::consume(const Message& msg) {   
    if (msg.isSignal(Message::SignalType::CALL_LEVELS)) {
        assert(msg.size() == sizeof(PayloadCallLevels));
        const PayloadCallLevels* payload = (const PayloadCallLevels*)msg.body();
        json o;
        o["usb-rx-meter"] = payload->rx0Db;
        o["usb-tx-meter"] = payload->tx0Db;
        o["net-rx-meter"] = payload->rx1Db;
        o["net-tx-meter"] = payload->tx1Db;
        _levels.set(o);
    }
}

bool WebUi::_changeConfig(std::function<void(json& cfg)> change, bool startOver) {
    std::lock_guard<std::mutex> lock(_configFileMutex);
    json cfg = json::object();
    {
        ifstream in(_configFileName);
        if (in.is_open())
            cfg = json::parse(in, nullptr, false);
        if (!cfg.is_object()) {
            if (!startOver) {
                _log.error("%s can't be read, so it isn't changed", _configFileName.c_str());
                return false;
            }
            cfg = json::object();
        }
    }
    change(cfg);
    cfg["lastUpdateMs"] = _clock.timeUs() / 1000;
    cfg["version"] = _version;
    ofstream cf(_configFileName);
    cf << cfg.dump(4, ' ', false, nlohmann::json::error_handler_t::replace) << endl;
    return cf.good();
}

/** @param given { "rx", "tx", "radio" }: what is there goes over what is in the file */
static void changeAudio(json& cfg, const json& given) {
    if (!given.is_object())
        return;
    json audio = cfg.contains("audio") && cfg["audio"].is_object() ? cfg["audio"] : json::object();
    for (const char* s : { "rx", "tx", "radio" })
        if (given.contains(s) && given[s].is_object())
            audio[s] = AudioProcessing::complete(s, given[s]);
    cfg["audio"] = audio;
}

// https://github.com/joedf/base64.c/blob/master/base64.h
bool WebUi::_checkAuthorization(const string& auth) const {
    string up = string("user:") + _uiPwd;
    // Prevent an overrun on the output of the encoding process
    if (b64e_size(up.length() > 64))
        return false;
    unsigned char encoded[65];
    b64_encode((const unsigned char*)up.c_str(), up.length(), encoded);
    string target = string("Basic ") + string((const char*)encoded);
    return auth == target;
}

void WebUi::uiThread(WebUi* ui, MessageConsumer* bus, CircularBuffer2Locked* logBuffer) {

    amp::setThreadName("amp-ui");
    
    ui->_log.info("ui_thread start (HTTP port is %d)", ui->_listenPort);

    // HTTP
    httplib::Server svr;

    svr.set_pre_request_handler([ui](const auto& req, auto& res) {
        if (!ui->_uiPwd.empty()) {
            if (req.has_header("Authorization")) {
                if (ui->_checkAuthorization(req.get_header_value("Authorization"))) 
                    return httplib::Server::HandlerResponse::Unhandled;
            }
            ui->_log.info("Requesting authentication");
            // Generate challenge
            res.set_header("WWW-Authenticate", "Basic realm=\"Ampersand\"");
            res.status = httplib::StatusCode::Unauthorized_401;
            return httplib::Server::HandlerResponse::Handled;
        }
        return httplib::Server::HandlerResponse::Unhandled;
    });

    // ------ Common -----------------------------------------------------------

    svr.Get("/main.css", [](const httplib::Request &, httplib::Response &res) {
        res.set_content((const char*)_amp_core_www_main_css, _amp_core_www_main_css_len,
            "text/css");
        //res.set_file_content("../amp-core/www/main.css");
    });

    // ------ Main Page --------------------------------------------------------

    svr.Get("/", [](const httplib::Request &, httplib::Response &res) {
        res.set_content((const char*)_amp_core_www_index_html, _amp_core_www_index_html_len,
            "text/html");
        //res.set_file_content("../amp-core/www/index.html");
    });

    svr.Get("/favorites", [ui](const httplib::Request &, httplib::Response &res) {
        auto l = json::array();
        // Parse the comma-separated list
        json cfg = ui->_config.getCopy();
        if (cfg.contains("favorites"))
            for (auto p : parseFavorites(cfg["favorites"].get<std::string>())) {
                json o;
                o["n"] = p.first;
                o["l"] = p.second;
                l.push_back(o);
            }
        res.set_content(l.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    svr.Get("/levels", [ui](const httplib::Request &, httplib::Response &res) {
        // The levels document gets posted in periodically
        res.set_content(ui->_levels.getCopy().dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    svr.Get("/controls", [ui](const httplib::Request &, httplib::Response &res) {
        json o;
        o["ptt"] = ui->_ptt.load();
        res.set_content(o.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    svr.Get("/status", [ui](const httplib::Request &, httplib::Response &res) {
        // The status document gets posted in periodically
        res.set_content(ui->_status.getCopy().dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    svr.Post("/status-pressed", [ui, bus](const httplib::Request &, httplib::Response &res, 
        const httplib::ContentReader &content_reader) {

        // Pull out the JSON content from the post body
        std::string body;
        content_reader([&body](const char *data, size_t data_length) {
            body.append(data, data_length);
            return true;
        });
        json data = json::parse(body);

        if (data.contains("action")) {
            if (data["action"] == "tone") {
                PayloadTone payload;
                string freq = data["freq"];
                payload.freq = std::stof(freq);
                payload.level = 0.5;
                payload.durationMs = 3000;
                ui->_log.info("Tone %f %f", payload.freq, payload.level);
                MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::TONE, 
                    sizeof(payload), (const uint8_t*)&payload, 0, 0);
                msg.setDest(ui->_radioDestLineId, Message::UNKNOWN_CALL_ID);
                bus->consume(msg);
            } else if (data["action"] == "ptt") {
                ui->_ptt.store(!ui->_ptt.load());
                MessageEmpty msg;
                if (ui->_ptt.load()) 
                    msg = MessageEmpty::signal(Message::SignalType::COS_ON);
                else 
                    msg = MessageEmpty::signal(Message::SignalType::COS_OFF);
                msg.setDest(ui->_radioDestLineId, Message::UNKNOWN_CALL_ID);
                bus->consume(msg);
            } 
            else if (data["action"] == "call") {
                // (the node number, or the AllStarLink call sign in app login mode)
                const string localNode = localIdentity(ui->_config.getCopy());
                string targetNode = data["node"];
                // ### TODO: CLEAN UP
                trim(targetNode);
                if (!localNode.empty() && !targetNode.empty()) {
                    PayloadCall payload;
                    strcpyLimited(payload.localNumber, localNode.c_str(), sizeof(payload.localNumber));
                    strcpyLimited(payload.targetNumber, targetNode.c_str(), sizeof(payload.targetNumber));
                    MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::CALL_NODE, 
                        sizeof(payload), (const uint8_t*)&payload, 0, 0);
                    msg.setDest(ui->_networkDestLineId, Message::UNKNOWN_CALL_ID);
                    bus->consume(msg);
                } else {
                    // ### TODO: ERROR MESSAGE
                }
            } else if (data["action"] == "dtmf") {
                string symbol = data["symbol"].get<std::string>();
                if (symbol.size() >= 1) {

                    // Send the DTMF generation request to the network
                    {
                        PayloadDtmfGen payload;
                        payload.symbol = symbol[0];
                        MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::DTMF_GEN, 
                            sizeof(payload), (const uint8_t*)&payload, 0, 0);
                        msg.setDest(ui->_radioDestLineId, Message::UNKNOWN_CALL_ID);
                        bus->consume(msg);
                    }

                    // Per Joe KA9OPL, generate some audio feedback on DTMF pad
                    {
                        PayloadTone payload;
                        payload.freq = 440;
                        payload.level = 0.5;
                        payload.durationMs = 100;
                        MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::TONE, 
                            sizeof(payload), (const uint8_t*)&payload, 0, 0);
                        msg.setDest(ui->_radioDestLineId, Message::UNKNOWN_CALL_ID);
                        bus->consume(msg);
                    }
                }
            }
            else if (data["action"] == "dropcall") {
                MessageEmpty msg = MessageEmpty::signal(Message::SignalType::DROP_CALL);
                int lineId = data["lineId"].get<int>();
                int callId = data["callId"].get<int>();
                msg.setDest(lineId, callId);
                bus->consume(msg);
            }
            else if (data["action"] == "dropall") {
                // As ilink 6: the permanent links stay
                if (ui->_actions)
                    ui->_log.info("Web page: %s", ui->_actions->ilink(6, "").c_str());
                else {
                    MessageEmpty msg = MessageEmpty::signal(Message::SignalType::DROP_ALL_CALLS);
                    msg.setDest(ui->_networkDestLineId, Message::UNKNOWN_CALL_ID);
                    bus->consume(msg);
                }
            }
            else if (data["action"] == "capture") {
                ofstream trace("./capture.txt");
                ui->_traceLog.visitAll([&trace](const string& str) {
                    trace << str << endl;
                });
            }
        }
    });

    // { "digits": "*70", "node": "" (the one that is connected, or this one if none is), 
    //   "local" (this node) or a node number, "button": true (part of something longer) }
    // -> { "ok": bool, "message": "..." }
    svr.Post("/dtmf", [ui, bus](const httplib::Request& req, httplib::Response &res) {
        json o;
        o["ok"] = false;
        try {
            const json data = json::parse(req.body);
            const string node = data.value("node", "");
            const bool button = data.value("button", false);
            string digits;
            bool valid = true;
            for (char c : data.value("digits", "")) {
                if (isspace((unsigned char)c))
                    continue;
                digits += (char)toupper((unsigned char)c);
                valid = valid && strchr("0123456789ABCD*#", digits.back());
            }
            string r;
            if (digits.empty())
                r = "Give the digits to send.";
            else if (!valid || digits.size() > 40)
                r = "Nothing was sent: only 0 to 9, A to D, * and #, up to 40.";
            else {
                if (node != "local" && ui->_actions)
                    r = ui->_actions->sendDtmf(node, digits);
                else if (node != "local" && !node.empty())
                    r = "DTMF can't be sent to other nodes here.";
                // For this node: as if its radio had received them
                if (r.empty()) {
                    // (# is the end of command mode)
                    if (!button && digits[0] != '*' && digits != "#")
                        r = node.empty() ? "Nothing was sent: no node is connected." :
                            "Nothing was sent: commands for this node start with *.";
                    else {
                        for (char d : digits) {
                            PayloadDtmfGen payload = { .symbol = d };
                            MessageWrapper msg(Message::Type::SIGNAL, Message::SignalType::DTMF_GEN, 
                                sizeof(payload), (const uint8_t*)&payload, 0, 0);
                            msg.setDest(ui->_radioDestLineId, Message::UNKNOWN_CALL_ID);
                            bus->consume(msg);
                        }
                        r = "Sent " + digits + " to this node.";
                    }
                }
                trim(r);
                ui->_log.info("Web page: %s", r.c_str());
                o["ok"] = r.starts_with("Sent");
            }
            o["message"] = r;
        } catch (const std::exception&) {
            o["message"] = "That request isn't understood.";
        }
        res.set_content(o.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    // ------ Permanent links (ilink 13/12/11) ----------------------------------

    // { "available": true, "links": [ { "node", "mode" (T|R), "trunk", "target", "state" } ] }
    svr.Get("/links", [ui](const httplib::Request &, httplib::Response &res) {
        json o;
        vector<PermanentLinkStatus> links;
        o["available"] = ui->_actions != nullptr && ui->_actions->permanentLinks(links);
        auto a = json::array();
        for (const auto& l : links) {
            json e;
            e["node"] = l.node;
            e["mode"] = string(1, l.mode);
            e["trunk"] = l.trunk;
            e["target"] = l.target;
            e["state"] = l.state;
            a.push_back(e);
        }
        o["links"] = a;
        res.set_content(o.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    // { "action": "add", "node": "2000" (or a full target), "mode": "T"|"R" } or
    // { "action": "remove", "node": "2000" } -> { "ok": bool, "message": "..." }
    svr.Post("/links-change", [ui](const httplib::Request& req, httplib::Response &res) {
        json o;
        o["ok"] = false;
        try {
            const json data = json::parse(req.body);
            const string action = data.value("action", "");
            string node = data.value("node", "");
            trim(node);
            if (!ui->_actions)
                o["message"] = "Permanent links aren't available here.";
            else if (node.empty())
                o["message"] = "Give a node number.";
            else if (action == "add") {
                const string mode = data.value("mode", "T");
                const string r = ui->_actions->ilink(mode == "R" ? 12 : 13, node);
                ui->_log.info("Web page: %s", r.c_str());
                o["ok"] = r.find("is a permanent") != string::npos;
                o["message"] = r;
            }
            else if (action == "remove") {
                const string r = ui->_actions->ilink(11, node);
                ui->_log.info("Web page: %s", r.c_str());
                o["ok"] = r.find("isn't a permanent link any more") != string::npos;
                o["message"] = r;
            }
            else
                o["message"] = "Unknown action.";
        } catch (const std::exception&) {
            o["message"] = "That request isn't understood.";
        }
        res.set_content(o.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    // ------ Config Page-------------------------------------------------------

    svr.Get("/config", [](const httplib::Request &, httplib::Response &res) {
        res.set_content((const char*)_amp_core_www_config_html, _amp_core_www_config_html_len,
            "text/html");
        //res.set_file_content("../amp-core/www/config.html");
    });
    // What the program runs on, so that the configuration page can leave out 
    // what doesn't apply there (the USB radio interface on Windows and the Mac, for one)
    svr.Get("/platform", [](const httplib::Request &, httplib::Response &res) {
#ifdef _WIN32
        res.set_content("{\"os\":\"windows\"}", "application/json");
#elif defined(__APPLE__)
        res.set_content("{\"os\":\"mac\"}", "application/json");
#else
        res.set_content("{\"os\":\"linux\"}", "application/json");
#endif
    });
    // Looks for problems with the settings and the registration. (Not a GET: it asks other servers.)
    svr.Post("/node-check", [ui](const httplib::Request &, httplib::Response &res) {
        // (one at a time)
        std::unique_lock<std::mutex> lock(ui->_nodeCheckMutex, std::try_to_lock);
        if (!ui->_nodeCheck || !lock.owns_lock()) {
            res.status = ui->_nodeCheck ? 409 : 404;
            return;
        }
        res.set_content(ui->_nodeCheck().dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });
    // The speech engines, and hearing one in the browser: { settings of the page, "text" }
    // -> a WAV file, or 400 and what is wrong
    svr.Get("/speech-engines", [ui](const httplib::Request &, httplib::Response &res) {
        res.set_content(ui->_speechEngines ? ui->_speechEngines().dump() : "[]", "application/json");
    });
    svr.Post("/speech-preview", [ui](const httplib::Request& req, httplib::Response &res) {
        string err = "there is no speech here", wav;
        try {
            const json data = json::parse(req.body);
            if (ui->_speechPreview)
                wav = ui->_speechPreview(data, data.value("text", ""), err);
        } catch (const std::exception&) {
            err = "the request isn't right";
        }
        if (wav.empty()) {
            res.status = httplib::StatusCode::BadRequest_400;
            res.set_content(err, "text/plain");
        } else
            res.set_content(wav, "audio/wav");
    });
    svr.Get("/config-load", [ui](const httplib::Request &, httplib::Response &res) {
        // The config document gets posted in whenever it changes. The AllStarLink
        // account's password isn't sent back to the page (only whether there is
        // one); a save with it empty keeps it.
        json c = ui->_config.getCopy();
        if (c.is_object() && c.contains("appPassword")) {
            c["appPasswordSet"] = c["appPassword"].is_string() && !c["appPassword"].get<std::string>().empty();
            c["appPassword"] = "";
        }
        // (these are in /audio)
        c.erase("audio");
        c.erase("audioPresets");
        res.set_content(c.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });
    svr.Post("/config-save", [ui](const httplib::Request &, httplib::Response &res, 
        const httplib::ContentReader &content_reader) {
        std::string body;
        content_reader([&](const char *data, size_t data_length) {
            body.append(data, data_length);
            return true;
        });
        json jBody = json::parse(body);
        // The page's settings go over what is in the file; the settings that
        // aren't on the page (set by hand) stay
        ui->_changeConfig([&jBody, ui](json& merged) {
            for (auto it = jBody.begin(); it != jBody.end(); ++it) {
                if (it.key() == "audioPresets")
                    continue;
                if (it.key() == "audio") {
                    if (ui->_audio)
                        changeAudio(merged, it.value());
                    continue;
                }
                // (an empty password from the page is the one that is there, which
                // the page isn't given; nor is whether there is one kept)
                if (it.key() == "appPasswordSet")
                    continue;
                if (it.key() == "appPassword" && it.value().is_string() && 
                    it.value().get<std::string>().empty() && merged.contains("appPassword"))
                    continue;
                merged[it.key()] = it.value();
            }
        }, true);
    });

    // ------ Audio processing (part of the configuration page) ----------------

    // { "available", "table": what there is (see AudioProcessing::describe()), "settings": 
    //   { "rx", "tx", "radio" }, "presets": { "name": { settings } } (the user's own) }
    svr.Get("/audio", [ui](const httplib::Request &, httplib::Response &res) {
        json o;
        o["available"] = ui->_audio != nullptr;
        if (ui->_audio) {
            const json cfg = ui->_config.getCopy();
            const json audio = cfg.is_object() && cfg.contains("audio") && cfg["audio"].is_object() ? 
                cfg["audio"] : json::object();
            o["table"] = ui->_audio->describe();
            for (const char* s : { "rx", "tx", "radio" })
                o["settings"][s] = AudioProcessing::complete(s, audio.value(s, json::object()));
            o["presets"] = cfg.is_object() && cfg.contains("audioPresets") && cfg["audioPresets"].is_object() ?
                cfg["audioPresets"] : json::object();
        }
        res.set_content(o.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });
    svr.Get("/audio-meters", [ui](const httplib::Request &, httplib::Response &res) {
        res.set_content(ui->_audio ? ui->_audio->meters().dump() : "{}", "application/json");
    });
    // { "rx", "tx", "radio" } -> { "ok" }. It is used within a second, without a break in the audio.
    svr.Post("/audio-save", [ui](const httplib::Request& req, httplib::Response &res) {
        json o = { { "ok", false } };
        const json given = json::parse(req.body, nullptr, false);
        if (ui->_audio && given.is_object())
            o["ok"] = ui->_changeConfig([&given](json& cfg) { changeAudio(cfg, given); });
        res.set_content(o.dump(), "application/json");
    });
    // { "action": "save", "presets": { "name": { settings }, ... } } or { "action": "delete", "name" }
    // -> { "ok", "message", "presets": all of them now }
    svr.Post("/audio-presets", [ui](const httplib::Request& req, httplib::Response &res) {
        json o = { { "ok", false }, { "message", "That request isn't understood." } };
        const json given = json::parse(req.body, nullptr, false);
        if (ui->_audio && given.is_object() && given.contains("action") && given["action"].is_string()) {
            const string action = given["action"].get<string>();
            json add = json::object();
            string wrong;
            if (action == "save" && given.contains("presets") && given["presets"].is_object())
                for (auto it = given["presets"].begin(); it != given["presets"].end(); ++it) {
                    string name = it.key();
                    trim(name);
                    if (name.empty() || name.size() > 60 || !it.value().is_object()) {
                        wrong = "A preset needs a name of up to 60 characters.";
                        continue;
                    }
                    add[name] = AudioProcessing::complete("rx", it.value());
                    add[name].erase("enabled");
                }
            else if (action != "delete" || !given.contains("name") || !given["name"].is_string())
                wrong = "That request isn't understood.";
            if (!wrong.empty())
                o["message"] = wrong;
            else {
                json now;
                bool full = false;
                const bool ok = ui->_changeConfig([&](json& cfg) {
                    if (!cfg.contains("audioPresets") || !cfg["audioPresets"].is_object())
                        cfg["audioPresets"] = json::object();
                    json all = cfg["audioPresets"];
                    if (action == "delete")
                        all.erase(given["name"].get<string>());
                    else
                        all.update(add);
                    full = all.size() > 100;
                    if (!full)
                        cfg["audioPresets"] = all;
                    now = cfg["audioPresets"];
                });
                o["ok"] = ok && !full;
                o["message"] = full ? "There can't be more than 100 presets." : 
                    ok ? "" : "The configuration file can't be changed.";
                o["presets"] = now;
            }
        }
        res.set_content(o.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    // This is the end-point that supplies choices for the dynamic select/option
    // menus.
    svr.Get("/config-select-options", 
        [ui](const httplib::Request& req, httplib::Response &res) {

        json a;
        const string menuName = req.get_param_value("name");      
        const string arg = req.get_param_value("arg");      

        //ui->_log.info("config-select-options start %s", menuName.c_str());

        if (menuName == "aslTxMixASet" || 
            menuName == "aslTxMixBSet" || 
            menuName == "aslRxMixerSet" || 
            menuName == "hwsidetonegain")
            a = enumMixSet(menuName, arg, ui->_log);
        else if (menuName == "aslAudioDevice")
            a = enumAudioDevice();
        else if (menuName == "aslCosDevice" || menuName == "aslCtcssDevice" ||
            menuName == "aslPttDevice")
            a = enumIODevice();
        else if (menuName == "aslCosSignal" || menuName == "aslCtcssSignal") 
            a = enumInputSignal(arg);
        else if (menuName == "aslPttSignal")
            a = enumOutputSignal(arg);
        else if (menuName == "sa818port" || menuName == "sa818port_1")
            a = enumSerialDevice();

        res.set_content(a.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");

        //ui->_log.info("config-select-options stop %s", menuName.c_str());
    });

    svr.Get("/hiddevice-list", [ui](const httplib::Request &, httplib::Response &res) {

        ui->_log.info("hiddevice-list start");

        auto a = json::array();

#if !defined(_WIN32) && !defined(__APPLE__)

        json o;
        o["value"] = "";
        o["desc"] = "None";
        a.push_back(o);

        visitUSBDevices2([&a](const char* vendorName, const char* productName, 
            const char* vendorId, const char* productId, 
            const char* portPath, int, int) {
                // Skip some things that aren't relevant
                if (strstr(vendorName, "Linux Foundation") != 0)
                    return;
                // Make the value
                string val("usb ");
                val += "port:";
                val += portPath;
                // Make the description
                string desc("USB ");
                desc += portPath;
                desc += " ";
                desc += vendorName;
                desc += " ";
                desc += productName;
                json o;
                o["value"] = val;
                o["desc"] = desc;
                a.push_back(o);
            }
        );
#endif        
        res.set_content(a.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");

        ui->_log.info("hiddevice-list stop");
    });

#if !defined(_WIN32) && !defined(__APPLE__)

    // An end-point for programming SA818 radios
    svr.Post("/program-sa818", [ui, bus](const httplib::Request &, httplib::Response &res, 
        const httplib::ContentReader &content_reader) {

        // Pull out the JSON content from the post body
        std::string body;
        content_reader([&body](const char *data, size_t data_length) {
            body.append(data, data_length);
            return true;
        });

        json cfg = json::parse(body);
        json result;

        int radio = cfg["radio"].get<int>();

        if ((radio == 0 || radio == 1) && cfg.contains("sa818port")) {

            string sa818portQuery = cfg["sa818port"].get<std::string>().c_str();
            if (!sa818portQuery.empty()) {

                ui->_log.info("SA818 port config [%s]", sa818portQuery.c_str());

                string sa818Device;
                if (sa818portQuery.starts_with("usbser")) 
                    // NOTE: The "usbser " part gets ignored
                   resolveUSBSerialDevice(sa818portQuery.substr(7).c_str(), sa818Device);
                else if (sa818portQuery.starts_with("stdser"))
                    sa818Device = sa818portQuery.substr(7);

                if (!sa818Device.empty()) {

                    ui->_log.info("Resolved to SA818 device %s", sa818Device.c_str());

                    {
                        // Get the configuration parameters and program the device
                        checkJSON(cfg, "sa818bw");
                        unsigned bw = std::stoi(cfg["sa818bw"].get<std::string>());
                        checkJSON(cfg, "sa818txf");
                        float f = std::stof(cfg["sa818txf"].get<std::string>());
                        unsigned txKhz = f * 10000;
                        checkJSON(cfg, "sa818rxf");
                        f = std::stof(cfg["sa818rxf"].get<std::string>());
                        unsigned rxKhz = f * 10000;
                        checkJSON(cfg, "sa818txpl");
                        unsigned txPl = std::stoi(cfg["sa818txpl"].get<std::string>());
                        checkJSON(cfg, "sa818rxpl");
                        unsigned rxPl = std::stoi(cfg["sa818rxpl"].get<std::string>());
                        checkJSON(cfg, "sa818sq");
                        unsigned sq = std::stoi(cfg["sa818sq"].get<std::string>());
                        checkJSON(cfg, "sa818vol");
                        unsigned vol = std::stoi(cfg["sa818vol"].get<std::string>());
                        checkJSON(cfg, "sa818emp");
                        bool emp = cfg["sa818emp"].get<std::string>() == "1";
                        checkJSON(cfg, "sa818lpf");
                        bool lpf = cfg["sa818lpf"].get<std::string>() == "0";
                        checkJSON(cfg, "sa818hpf");
                        bool hpf = cfg["sa818hpf"].get<std::string>() == "0";

                        int rc = SerialUtil::configureSA818(ui->_log, sa818Device.c_str(), bw, txKhz, rxKhz,
                            txPl, rxPl, sq, vol, emp, lpf, hpf);
                        if (rc != 0) {
                            ui->_log.error("SA818 config error %d", rc);
                            result["status"] = "fail";
                            result["msg"] = "Programming error: " +  std::to_string(rc);
                        } else {
                            result["status"] = "ok";
                        }
                    }
                } else {
                    result["status"] = "fail";
                    result["msg"] = "SA818 not found";
                }
            }
            else {
                result["status"] = "fail";
                result["msg"] = "SA818 not selected";
            }
        } else {
            result["status"] = "fail";
            result["msg"] = "SA818 not selected";
        }

        res.set_content(result.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

#endif

    svr.Get("/log", [](const httplib::Request &, httplib::Response &res) {
        res.set_content((const char*)_amp_core_www_log_html, _amp_core_www_log_html_len,
            "text/html");
        //res.set_file_content("../amp-core/www/log.html");
    });

    svr.Get("/log-data", [ui, logBuffer](const httplib::Request& req, httplib::Response &res) {

        string logState = "0";
        if (req.has_param("log_state")) 
            logState = req.get_param_value("log_state");

        // When starting from the beginning of the log the client is given 
        // the instruction to clear the screen. Otherwise, new lines are 
        // just appended to the existing screen.
        json o;
        if (logState == "0")
            o["clear"] = true;
        else
            o["clear"] = false;

        auto a = json::array();
        unsigned startingSeq = atoi(logState.c_str());
        unsigned maxSeq = startingSeq;
        unsigned payloadSize = 0;

        //ui->_log.info("Starting seq %s", logState.c_str());

        // GO FAST! This is blocking the multi-threaded logger!
        logBuffer->visit([&a, startingSeq, &maxSeq, &payloadSize](const void* b, unsigned len) {

            assert(len <= sizeof(LogEntry));
            LogEntry entry;
            memcpy(&entry, b, len);

            // Ignore what we've seen already
            if (entry.seq <= startingSeq) 
                return;

            // There is a limit to the number of rows we'll give out in one pull
            if (payloadSize < LOG_PAYLOAD_LIMIT) {
                maxSeq = std::max(maxSeq, entry.seq);
                // This works because the data is null-terminated
                a.push_back((const char*)entry.text);
                payloadSize++;
            }
        });

        o["lines"] = a;

        char token[16];
        snprintf(token, sizeof(token), "%u", maxSeq);
        o["log_state"] = token;

        //ui->_log.info("Ending seq %s", token);

        res.set_content(o.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace), "application/json");
    });

    // OK to use this const
    if (!svr.listen("0.0.0.0", ui->_listenPort)) {
        ui->_log.error("Unable to bind to HTTP port %d", ui->_listenPort);
    }

    ui->_log.info("ui_thread end");
}

// ----- Menu Choice Generators -----------------------------------------------

json enumAudioDevice() {

    auto a = json::array();

    json o;
    o["value"] = "";
    o["desc"] = "None";
    a.push_back(o);

#if !defined(_WIN32) && !defined(__APPLE__)
    visitUSBDevices2([&a](
        const char* vendorName, const char* productName, 
        const char* vendorId, const char* productId,                 
        const char* portPath, int, int) {
            // Only doing C-Media devices at the moment
            if (strcasecmp(vendorId, CMEDIA_VENDOR_ID) == 0) {
                // Make the internal value
                string val("usbaud ");
                val += portPath;
                // Make the display description
                string desc("USB Audio ");
                desc += portPath;
                desc += " ";
                desc += vendorName;
                desc += " ";
                desc += productName;
                json o;
                o["value"] = val;
                o["desc"] = desc;
                a.push_back(o);                
            }
        }
    );
#endif
    return a;
}

json enumMixSet(const string& menuName, const string& arg, Log& log) {
    auto a = json::array();
#if !defined(_WIN32) && !defined(__APPLE__)
    if (arg.starts_with("usbaud ")) {
        // Try to locate that sound device and get its volume range
        int alsaDev;
        string ossDev;
        int rc = resolveUSBSoundDevice(arg.substr(7).c_str(), alsaDev, ossDev);
        if (rc == 0) {

            char name[32];
            snprintf(name, 32, "hw:%d", alsaDev);

            // The mixer parameter name depends on whether we are talking about play or capture
            if (menuName == "aslTxMixASet" || menuName == "aslTxMixBSet") {
                int rc2 = visitMixerRangeDb(name, "Speaker Playback Volume",
                    [&a](int db) {
                        json o;
                        char t[32];
                        snprintf(t, sizeof(t), "%d", db);
                        o["value"] = t;
                        snprintf(t, sizeof(t), "%ddB", db);
                        o["desc"] = t;
                        a.push_back(o);
                    }
                );
                if (rc2 != 0) 
                    log.error("Failed to enumerate mixer %s", name);
            }
            else if (menuName == "aslRxMixerSet" || menuName == "hwsidetonegain") {
                const bool sidetone = menuName == "hwsidetonegain";
                int rc2 = visitMixerRangeDb(name, sidetone ? "Mic Playback Volume" : "Mic Capture Volume",
                    [&a, sidetone](int db) {
                        // (the lowest one is "mute")
                        if (sidetone && db < -100)
                            return;
                        json o;
                        char t[32];
                        snprintf(t, sizeof(t), "%d", db);
                        o["value"] = t;
                        snprintf(t, sizeof(t), "%ddB", db);
                        o["desc"] = t;
                        a.push_back(o);
                    }
                );
                if (rc2 != 0) 
                    log.error("Failed to enumerate mixer %s", name);
            }
        }
    }
#endif            
    return a;
}

json enumIODevice() {
    auto a = json::array();
#if !defined(_WIN32) && !defined(__APPLE__)
    json o;
    o["value"] = "";
    o["desc"] = "None";
    a.push_back(o);

    // Look for the CM108s
    visitUSBDevices2([&a](
        const char* vendorName, const char* productName, 
        const char* vendorId, const char* productId,                 
        const char* portPath, int, int) {
        // Only doing C-Media devices at the moment
        if (strcasecmp(vendorId, CMEDIA_VENDOR_ID) == 0) {
            // Make the internal value
            string val("usbaud ");
            val += portPath;
            // Make the display description
            string desc("USB Audio [");
            desc += portPath;
            desc += "] ";
            desc += vendorName;
            desc += " ";
            desc += productName;
            json o;
            o["value"] = val;
            o["desc"] = desc;
            a.push_back(o);                
        }
    }
    );

    // Look for the serial UARTS
    visitUSBSerialDevices([&a](const char* dev, const char* portPath) {
        // Make the internal value
        string val("usbser ");
        val += portPath;
        // Make the display description
        string desc("USB Serial [");
        desc += portPath;
        desc += "] ";
        desc += dev;
        json o;
        o["value"] = val;
        o["desc"] = desc;
        a.push_back(o);                
    }
    );

    // #### TODO: GPIOS

#endif
    return a;
}

json enumInputSignal(const string& device) {
    auto a = json::array();
    if (device.starts_with("usbaud ")) {
        json o1;
        o1["value"] = "voldn";
        o1["desc"] = "Volume Down (Default for COS)";
        a.push_back(o1);
        json o2;
        o2["value"] = "volup";
        o2["desc"] = "Volume Up (Default for CTCSS)";
        a.push_back(o2);
    }
    else if (device.starts_with("usbser ")) {
        json o1;
        o1["value"] = "cts";
        o1["desc"] = "CTS";
        a.push_back(o1);
        json o2;
        o2["value"] = "dcd";
        o2["desc"] = "DCD";
        a.push_back(o2);
    }
    return a;
}

json enumOutputSignal(const string& device) {

    auto a = json::array();

    if (device.starts_with("usbaud ")) {
        json o1;
        o1["value"] = "gpio3";
        o1["desc"] = "GPIO3 (Default for PTT)";
        a.push_back(o1);
    }
    else if (device.starts_with("usbser ")) {
        json o1;
        o1["value"] = "rts";
        o1["desc"] = "RTS";
        a.push_back(o1);
        json o2;
        o2["value"] = "dtr";
        o2["desc"] = "DTR";
        a.push_back(o2);
    }
    return a;
}

json enumSerialDevice() {

    auto a = json::array();

    json o;
    o["value"] = "";
    o["desc"] = "None";
    a.push_back(o);

#if !defined(_WIN32) && !defined(__APPLE__)
    // Traverse the USB serial devices
    visitUSBSerialDevices(
        [&a](const char* dev, const char* portPath) {
            // Make the value
            char value[32];
            snprintf(value, sizeof(value), "usbser %s", portPath);
            // Make the description
            string desc("USB Serial [");
            desc += portPath;
            desc += "] ";
            desc += dev;
            json o;
            o["value"] = value;
            o["desc"] = desc;
            a.push_back(o);
        }
    );
#endif

    // Add non-USB serial ports
    visitDir("/dev", [&a](const string& fn) {
        if (fn.starts_with("ttyAMA")) {
            json o2;
            o2["value"] = string("stdser /dev/") + fn;
            o2["desc"] = string("Serial [/dev/") + fn + string("]");
            a.push_back(o2);
        }
    });

    return a;
}
    }
}
