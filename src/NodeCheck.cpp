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
#include <curl/curl.h>

#include <arpa/inet.h>
#include <dirent.h>
#include <netdb.h>
#include <netinet/in.h>
#include <resolv.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <future>
#include <iostream>
#include <set>
#include <sstream>

#include "kc1fsz-tools/MicroDNS.h"
#include "kc1fsz-tools/raiiholder.h"

#include "NodeCheck.h"
#include "RegistrationStatus.h"

using namespace std;
using json = nlohmann::json;

namespace kc1fsz {
    namespace amp {

using Level = NodeCheck::Level;

// AllStarLink's services, as ASL3's asl-node-auth-check uses them (the environment can name
// others, for tests)
static const char* CONNTEST_HTTP = "https://conntest-east1.allstarlink.org/ip,"
    "https://conntest-west1.allstarlink.org/ip,https://conntest-west2.allstarlink.org/ip";
static const char* CONNTEST_UDP = "conntest-east1.allstarlink.org:4570,"
    "conntest-west1.allstarlink.org:4569,conntest-west2.allstarlink.org:4569";
static const char* STATS_API = "https://stats.allstarlink.org/api/stats/";
static const char* NODEPROBE = "https://nodeprobe.allstarlink.org/v1/nodes/";

static const long HTTP_TIMEOUT_SEC = 8;
static const int UDP_TIMEOUT_SEC = 2;
// The registration is repeated every 3 minutes
static const long REGISTERED_WITHIN_SEC = 600;
static const long CLOCK_OFF_SEC = 60;

// ===== Settings =================================================================

// Every setting of the programs, without AMP_ (and AMP_NODE<n>_). The e2e suite "check" looks
// whether there are others in the sources.
static const set<string> KNOWN = {
    "AMI_BIND", "AMI_HIDE_KEYED", "AMI_USERS_FILE", "APPAUTH_REQUEST_URL", "APPAUTH_URL", "APP_GREETING_DELAY_MS",
    "APP_GREETING_FILE", "APP_GREETING_TEXT", "APP_GREETING_TEXT_ALONE", "APP_POLICY", "APRS_ANNOUNCE",
    "APRS_ANNOUNCE_AGAIN_SEC", "APRS_ANNOUNCE_TEXT", "APRS_ANNOUNCE_WAIT_SEC", "APRS_IGNORE", "APRS_LOG",
    "APRS_NODES", "ARCHIVE", "ARCHIVE_DAYS", "ARCHIVE_DIR", "ARCHIVE_FORMAT", "ARCHIVE_GAP_MS",
    "ARCHIVE_HANG_MS", "ARCHIVE_IDLE_SEC", "ARCHIVE_MAX_MB", "ARCHIVE_MODE", "ARCHIVE_ROTATE", "ASL_DNS_ROOT",
    "ASL_REG_URL", "ASL_STAT_INTERVAL_SEC", "ASL_STAT_URL", "ASTDB_FILE", "ASTDB_URL", "AUTHMODE",
    "BACKDOOR_NODES", "BRIDGE_CHECK", "BRIDGE_GRACE_SEC", "BRIDGE_WARNING", "BROADCAST_ALLOWED",
    "BROADCAST_NODES", "CENTRAL_CA_FILE", "CENTRAL_TOKEN", "CENTRAL_URL", "CENTRAL_WRITE", "CHANNEL_IDLE_SEC",
    "CHANNEL_MAX", "CODEC_G722", "CODEC_OPUS", "CODEC_PRIORITY", "CODEC_SLIN48", "CONNECT_LOG",
    "CONTROL_SOCKET", "CONTROL_SOCKET_MODE", "DECTALK", "DECTALK_DIR", "DENOISE_FILE", "DIREWOLF",
    "DISCONNECT_ALL_KEEP", "DTMF_LINK_NODES", "DTMF_MUTE", "ECHOLINK_BIND", "ECHOLINK_CALL",
    "ECHOLINK_DIR_PORT", "ECHOLINK_INFO", "ECHOLINK_LIMITER", "ECHOLINK_LIMITER_DBFS", "ECHOLINK_LISTS_FILE",
    "ECHOLINK_LIST_SEC", "ECHOLINK_LOCATION", "ECHOLINK_MAX", "ECHOLINK_NAME", "ECHOLINK_NODE",
    "ECHOLINK_PASSWORD", "ECHOLINK_PORT", "ECHOLINK_SERVERS", "ELEVENLABS_API_KEY", "ELEVENLABS_MODEL",
    "ELEVENLABS_SPEED", "ELEVENLABS_URL", "ELEVENLABS_VOICE_ID", "EMPHASIS_FILE", "ESPEAK", "FETCH_FIRST_RETRY_SEC", "GREETING",
    "IAX_ALLOWLIST", "IAX_APPAUTH", "IAX_AUTHMODE", "IAX_PORT", "IAX_PROTO", "IAX_USERS", "JITTER_MAX_MS",
    "JITTER_MIN_MS", "KANTI", "LINKS_FILE", "LINK_ANNOUNCEMENTS", "LINK_TELEMETRY", "LISTS_FILE", "LOOP_CHECK",
    "LOOP_GRACE_SEC", "LOOP_KEEP", "LOOP_STATS", "MAX_CALLS", "NODE_POLICY", "NOISE_BLOCK_HUBS", "NOISE_BLOCK_MIN",
    "NOISE_CHECK", "NOISE_CLIP_SEC",
    "NOISE_FORGET_MIN", "NOISE_HUB_DROP_WARNING", "NOISE_HUB_NODES", "NOISE_HUB_STRIKES", "NOISE_HUB_WARNING",
    "NOISE_HUB_WARN_FROM", "NOISE_IGNORE", "NOISE_LEVEL_DB", "NOISE_SEC", "NOISE_STRIKES", "NOISE_WARNING",
    "NUMBER", "OPUS_BITRATE", "OPUS_COMPLEXITY", "PARROT_ARCHIVE", "PARROT_ARCHIVE_DIR", "PARROT_ECHO",
    "PARROT_ECHO_JITTER_MS", "PARROT_SPEAK_DELAY_MS", "PARROT_SUMMARY_FILE", "PASSWORD", "PIPER_DIR",
    "PLAYBACK_DIR", "PLAYBACK_IDLE_MS", "PLAYBACK_LEAD_IN_MS", "PLAY_DELAY_MS", "PRIVATE_KEY",
    "PRIVATE_NODES_FILE", "PROGRAM_ROOT", "RX_TIMEOUT_BEEP", "RX_TIMEOUT_DROP_SEC", "RX_TIMEOUT_MESSAGE",
    "RX_TIMEOUT_SEC", "SERVER_HTTP_PASSWORD", "SERVER_HTTP_PORT", "SQUELCH_TRIM_FILE", "STREAM_POSITIONS",
    "STREAM_POSITIONS_FILE", "TGSB", "TGSB_PACKS", "TICK_ALIGN", "TRUNK_CHANNEL_IDLE_SEC", "TRUNK_SECRET",
    "TRUNK_SPOKES", "TRUNK_USER", "TTS_CACHE_DIR", "TTS_CACHE_MB", "TTS_ENGINE", "TTS_LUFS", "TTS_PIECES",
    "TTS_TRIM", "USRP", "USRP_BIND", "USRP_DTMF", "USRP_HOST", "USRP_METADATA", "USRP_NAME", "USRP_RXPORT",
    "USRP_TXPORT", "VOTER_CLIENT_PASSWORDS", "VOTER_PORT", "VOTER_PROTO", "VOTER_SERVER_PASSWORD"
};
// Of a stream (AMP_ICECAST_<n>_...)
static const set<string> KNOWN_STREAM = { "HOST", "PORT", "MOUNT", "USER", "PASSWORD", "CHANNELS", "BITRATE", 
    "RATE", "NAME", "DESCRIPTION", "GENRE", "URL", "PUBLIC", "PROTOCOL", "TLS" };
// Those that are ON or OFF, in capitals
static const set<string> ON_OFF = { "APRS_ANNOUNCE", "BRIDGE_CHECK", "CENTRAL_WRITE", "CODEC_G722", "CODEC_OPUS",
    "CODEC_SLIN48", "DTMF_MUTE", "ECHOLINK_LIMITER", "IAX_APPAUTH", "LINK_ANNOUNCEMENTS", "LINK_TELEMETRY",
    "LOOP_CHECK", "LOOP_STATS", "NOISE_BLOCK_HUBS", "NOISE_CHECK", "PARROT_ARCHIVE", "PARROT_ECHO", "TICK_ALIGN" };

/** AMP_NODE1_GREETING -> GREETING. Empty: it isn't one of ours. */
static string baseName(const string& key, bool& stream) {
    stream = false;
    if (!key.starts_with("AMP_"))
        return "";
    string k = key.substr(4);
    if (k.size() > 6 && k.starts_with("NODE") && isdigit((unsigned char)k[4]) && k[5] == '_')
        return k.substr(6);
    if (k.size() > 10 && k.starts_with("ICECAST_") && isdigit((unsigned char)k[8]) && k[9] == '_') {
        stream = true;
        return k.substr(10);
    }
    return k;
}

bool NodeCheck::isKnownSetting(const string& name) {
    return KNOWN.contains(name);
}

/** How many letters are different */
static unsigned distance(const string& a, const string& b) {
    vector<unsigned> row(b.size() + 1);
    for (unsigned j = 0; j <= b.size(); j++)
        row[j] = j;
    for (unsigned i = 1; i <= a.size(); i++) {
        unsigned diag = row[0];
        row[0] = i;
        for (unsigned j = 1; j <= b.size(); j++) {
            const unsigned up = row[j];
            row[j] = min({ up + 1, row[j - 1] + 1, diag + (a[i - 1] == b[j - 1] ? 0 : 1) });
            diag = up;
        }
    }
    return row[b.size()];
}

static string closest(const string& name, const set<string>& all) {
    string best;
    unsigned bestD = max(2u, (unsigned)name.size() / 4) + 1;
    for (const auto& k : all)
        if (const unsigned d = distance(name, k); d < bestD) {
            best = k;
            bestD = d;
        }
    return best;
}

static string trimmed(const string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n");
    return a == string::npos ? "" : s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}

bool NodeCheck::readEnvFile(const string& file, map<string, string>& env, Section& out) {

    ifstream in(file);
    if (!in.is_open()) {
        const int e = errno;
        out.add("config.file_unreadable", Level::ERROR, "The settings file " + file + " can't be read: " + strerror(e),
            e == EACCES ? "Run this with sudo." : "", { { "file", file } });
        return false;
    }
    struct stat st;
    if (stat(file.c_str(), &st) == 0 && (st.st_mode & S_IROTH))
        out.add("config.file_mode", Level::WARNING, "Everybody on this computer can read " + file + 
            ", and there are passwords in it", "sudo chmod 640 " + file, { { "file", file } });

    string line;
    for (unsigned n = 1; getline(in, line); n++) {
        const unsigned first = n;
        // (a backslash at the end: it goes on in the next line)
        while (!line.empty() && line.back() == '\\' && trimmed(line)[0] != '#') {
            string more;
            line.pop_back();
            if (!getline(in, more))
                break;
            line += more;
            n++;
        }
        const string l = trimmed(line);
        if (l.empty() || l[0] == '#' || l[0] == ';')
            continue;
        const string where = "Line " + to_string(first) + " of " + file;
        const size_t eq = l.find('=');
        const string key = eq == string::npos ? "" : l.substr(0, eq);
        if (key.empty() || key.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") != string::npos) {
            // (what is in the line isn't shown: it could be a password)
            out.add("config.line_invalid", Level::ERROR, where + " isn't a setting, so it does nothing",
                eq == string::npos ? "A setting is NAME=value. A comment starts with #." : 
                    "There can be no space before the =, and no \"export\".", { { "line", first } });
            continue;
        }
        string v = trimmed(l.substr(eq + 1));
        if (v.size() >= 1 && (v[0] == '"' || v[0] == '\'')) {
            const size_t end = v.find(v[0], 1);
            if (end == string::npos)
                out.add("config.line_invalid", Level::ERROR, where + " (" + key + "): the closing quote is missing", "",
                    { { "line", first }, { "name", key } });
            v = v.substr(1, end == string::npos ? string::npos : end - 1);
        }
        else if (v.find(" #") != string::npos)
            out.add("config.comment_in_value", Level::ERROR, where + " (" + key + ") has a comment after the value, "
                "which is taken to be a part of the value", "Put the comment on a line of its own.",
                { { "line", first }, { "name", key } });
        if (env.contains(key))
            out.add("config.duplicate_setting", Level::WARNING, where + ": " + key + " is there twice. This one, the last, is used", 
                "", { { "line", first }, { "name", key } });
        env[key] = v;

        bool stream;
        const string base = baseName(key, stream);
        if (base.empty())
            continue;
        const set<string>& known = stream ? KNOWN_STREAM : KNOWN;
        if (base == "ASL_DNS_BASE") {
            // (it was in the file that we shipped)
            if (v != "nodes.allstarlink.org")
                out.add("config.unknown_setting", Level::WARNING, where + ": " + key + " isn't used", 
                    "The setting is AMP_ASL_DNS_ROOT.", { { "line", first }, { "name", key } });
        }
        else if (!known.contains(base)) {
            const string like = closest(base, known);
            out.add("config.unknown_setting", Level::WARNING, where + ": there is no setting " + key + ", so it does nothing", 
                like.empty() ? "" : "Is it " + key.substr(0, key.size() - base.size()) + like + "?", 
                { { "line", first }, { "name", key } });
        }
        else if (!stream && ON_OFF.contains(base) && !v.empty() && v != "ON" && v != "OFF")
            out.add("config.not_on_off", Level::WARNING, where + ": " + key + " is \"" + v.substr(0, 40) + "\"", 
                "It has to be ON or OFF, in capitals.", { { "line", first }, { "name", key } });
    }
    return true;
}

void NodeCheck::checkJsonFile(const string& what, const string& file, bool required, Section& out) {
    const json data = { { "file", file } };
    ifstream in(file);
    if (!in.is_open()) {
        const int e = errno;
        if (required || e != ENOENT)
            out.add("config.file_unreadable", Level::ERROR, what + ": " + file + " can't be read: " + strerror(e),
                e == EACCES ? "Run this with sudo." : "", data);
        return;
    }
    stringstream ss;
    ss << in.rdbuf();
    const string text = ss.str();
    try {
        // (comments aren't JSON, and the programs don't take them)
        (void)json::parse(text);
    } catch (json::parse_error& ex) {
        const size_t at = min(ex.byte ? ex.byte - 1 : 0, text.size());
        const long line = 1 + count(text.begin(), text.begin() + at, '\n');
        out.add("config.json_invalid", Level::ERROR, what + ": " + file + " isn't valid JSON, at line " + 
            to_string(line),
            "Look in that line, and at the end of the one before it, for a comma, a quote or a brace that is missing or too many.",
            { { "file", file }, { "line", line } });
        return;
    }
    out.add("config.json_file", Level::OK, what + ": " + file + " is valid JSON", "", data);
}

void NodeCheck::checkJsonFiles(const map<string, string>& env, Section& out) {
    struct F { const char* name; const char* what; bool required; };
    static const F files[] = {
        { "AMI_USERS_FILE", "The manager's (AMI) users", true },
        { "PARROT_SUMMARY_FILE", "The parrot's summary", true },
        { "LINKS_FILE", "The permanent links", false },
        { "LISTS_FILE", "The allow and deny lists", false },
        { "PRIVATE_NODES_FILE", "The private nodes", false },
        { "SQUELCH_TRIM_FILE", "The squelch trims", false },
        { "DENOISE_FILE", "The noise reduction of nodes", false },
        { "EMPHASIS_FILE", "The emphasis correction of nodes", false },
        { "STREAM_POSITIONS_FILE", "The stereo positions", false } };
    for (const auto& [key, value] : env) {
        bool stream;
        const string base = baseName(key, stream);
        for (const F& f : files)
            if (!stream && base == f.name && !value.empty() && value != "OFF")
                checkJsonFile(f.what, value, f.required, out);
    }
}

void NodeCheck::checkNodes(Setup& s) {
    if (s.nodes.empty()) {
        s.config.add("config.no_nodes", Level::ERROR, "There is no node number in the settings");
        s.stop = true;
        return;
    }
    string list;
    for (const auto& n : s.nodes)
        list += (list.empty() ? "" : ", ") + n.number;
    s.config.add("config.nodes", Level::INFO, (s.nodes.size() == 1 ? "The node is " : "The nodes are ") + list);
}

// ===== The Questions Asked ======================================================

struct HttpAnswer {
    // (0: there was none)
    long code = 0;
    string error;
    string body;
    // The server's clock when it answered, and ours (0: it didn't say)
    time_t serverTime = 0;
    time_t ourTime = 0;
};

static size_t onBody(void* data, size_t size, size_t n, void* p) {
    string* s = (string*)p;
    if (s->size() + size * n > 512 * 1024)
        return 0;
    s->append((const char*)data, size * n);
    return size * n;
}

static size_t onHeader(char* data, size_t size, size_t n, void* p) {
    const string h(data, size * n);
    if (strncasecmp(h.c_str(), "date:", 5) == 0)
        ((HttpAnswer*)p)->serverTime = max((time_t)0, curl_getdate(trimmed(h.substr(5)).c_str(), nullptr));
    return size * n;
}

static HttpAnswer httpGet(const string& url) {
    HttpAnswer a;
    CURL* curl = curl_easy_init();
    if (!curl) {
        a.error = "curl_easy_init failed";
        return a;
    }
    raiiholder<CURL> holder(curl, [](CURL* c) { curl_easy_cleanup(c); });
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "ampersand-node-check/1.0");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, HTTP_TIMEOUT_SEC);
    // (the address that nodes call is an IPv4 one)
    curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, onBody);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &a.body);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, onHeader);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &a);
    const CURLcode rc = curl_easy_perform(curl);
    a.ourTime = ::time(nullptr);
    if (rc != CURLE_OK)
        a.error = curl_easy_strerror(rc);
    else
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &a.code);
    return a;
}

static bool isIPv4(const string& s) {
    in_addr a;
    return inet_pton(AF_INET, s.c_str(), &a) == 1;
}

/** Asks a UDP server where it sees us. Empty: no answer. */
static string udpAddress(const string& target) {
    const size_t colon = target.rfind(':');
    if (colon == string::npos)
        return "";
    addrinfo hints = {}, *found = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(target.substr(0, colon).c_str(), target.substr(colon + 1).c_str(), &hints, &found) != 0)
        return "";
    raiiholder<addrinfo> foundHolder(found, [](addrinfo* a) { freeaddrinfo(a); });
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return "";
    raiiholder<int> fdHolder(&fd, [](int* f) { ::close(*f); });
    const timeval tv = { UDP_TIMEOUT_SEC, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    // (once more: a packet can get lost)
    for (int i = 0; i < 2; i++) {
        if (sendto(fd, "ping", 4, 0, found->ai_addr, found->ai_addrlen) != 4)
            return "";
        char b[256];
        const ssize_t n = recv(fd, b, sizeof(b), 0);
        if (n > 0) {
            // 1.2.3.4:port
            const string ip = trimmed(string(b, n).substr(0, string(b, n).find(':')));
            return isIPv4(ip) ? ip : "";
        }
    }
    return "";
}

struct DnsAnswer {
    enum { FOUND, NOT_FOUND, FAILED } status = FAILED;
    string target;
    unsigned port = 0;
    // (empty: there is none)
    string ip;
};

/** As other nodes look a node up: SRV, then A of its target */
static DnsAnswer nodeDns(const string& node, const string& root) {
    DnsAnswer r;
    unsigned char b[NS_PACKETSZ * 4];
    auto query = [&b](const string& name, int type) {
        for (int i = 0; ; i++) {
            const int n = res_query(name.c_str(), ns_c_in, type, b, sizeof(b));
            if (n >= 0)
                return min(n, (int)sizeof(b));
            if (h_errno == HOST_NOT_FOUND || h_errno == NO_DATA)
                return -1;
            if (i > 0)
                return -2;
        }
    };
    int n = query("_iax._udp." + node + "." + root, ns_t_srv);
    if (n < 0) {
        r.status = n == -1 ? DnsAnswer::NOT_FOUND : DnsAnswer::FAILED;
        return r;
    }
    uint16_t pri, weight, port;
    char host[256];
    if (microdns::parseDNSAnswer_SRV(b, n, &pri, &weight, &port, host, sizeof(host)) < 0)
        return r;
    r.target = host;
    r.port = port;
    n = query(host, ns_t_a);
    if (n == -2)
        return r;
    uint32_t addr;
    if (n >= 0 && microdns::parseDNSAnswer_A(b, n, &addr) >= 0) {
        char d[32];
        snprintf(d, sizeof(d), "%u.%u.%u.%u", addr >> 24 & 255, addr >> 16 & 255, addr >> 8 & 255, addr & 255);
        r.ip = d;
    }
    r.status = DnsAnswer::FOUND;
    return r;
}

/** Asks the running program. @returns false if it isn't there (or doesn't let us) */
static bool askProgram(const string& path, const string& command, string& answer, int& err) {
    sockaddr_un addr = {};
    addr.sun_family = AF_UNIX;
    if (path.size() >= sizeof(addr.sun_path)) {
        err = ENAMETOOLONG;
        return false;
    }
    strcpy(addr.sun_path, path.c_str());
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        err = errno;
        return false;
    }
    raiiholder<int> fdHolder(&fd, [](int* f) { ::close(*f); });
    const timeval tv = { 3, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    if (connect(fd, (sockaddr*)&addr, sizeof(addr)) < 0) {
        err = errno;
        return false;
    }
    const string c = command + "\n";
    if (write(fd, c.data(), c.size()) != (ssize_t)c.size()) {
        err = errno;
        return false;
    }
    answer.clear();
    char b[1024];
    ssize_t n;
    while ((n = read(fd, b, sizeof(b))) > 0)
        answer.append(b, n);
    return true;
}

/** 
 * Is a UDP port taken on this computer?
 * @param who The program that has it (empty: not known, that takes root)
 */
static bool portInUse(unsigned port, string& who) {
    set<string> inodes;
    for (const char* f : { "/proc/net/udp", "/proc/net/udp6" }) {
        ifstream in(f);
        string line;
        getline(in, line);
        while (getline(in, line)) {
            istringstream ss(line);
            string sl, local, remote, state, queue, timer, retr, uid, timeout, inode;
            ss >> sl >> local >> remote >> state >> queue >> timer >> retr >> uid >> timeout >> inode;
            const size_t c = local.rfind(':');
            if (c != string::npos && strtoul(local.c_str() + c + 1, nullptr, 16) == port)
                inodes.insert("socket:[" + inode + "]");
        }
    }
    who.clear();
    if (inodes.empty())
        return false;
    if (DIR* proc = opendir("/proc")) {
        while (dirent* p = readdir(proc)) {
            if (!isdigit((unsigned char)p->d_name[0]) || !who.empty())
                continue;
            const string dir = string("/proc/") + p->d_name;
            if (DIR* fds = opendir((dir + "/fd").c_str())) {
                while (dirent* f = readdir(fds)) {
                    char target[64];
                    const ssize_t n = readlink((dir + "/fd/" + f->d_name).c_str(), target, sizeof(target));
                    if (n > 0 && inodes.contains(string(target, min(n, (ssize_t)sizeof(target))))) {
                        // (comm is cut off after 15 letters, and it can be a thread's name)
                        ifstream cmd(dir + "/cmdline");
                        getline(cmd, who, '\0');
                        who = who.substr(who.rfind('/') + 1);
                        break;
                    }
                }
                closedir(fds);
            }
        }
        closedir(proc);
    }
    return true;
}

// ===== The Checks ===============================================================

bool NodeCheck::Section::has(Level level) const {
    return any_of(findings.begin(), findings.end(), [level](const Finding& f) { return f.level == level; });
}

unsigned NodeCheck::Report::count(Level level) const {
    unsigned n = 0;
    for (const auto& s : sections)
        n += count_if(s.findings.begin(), s.findings.end(), [level](const Finding& f) { return f.level == level; });
    return n;
}

static vector<string> splitList(const string& s) {
    vector<string> r;
    string t;
    stringstream ss(s);
    while (getline(ss, t, ','))
        if (!trimmed(t).empty())
            r.push_back(trimmed(t));
    return r;
}

static string envOr(const char* name, const char* def) {
    const char* v = getenv(name);
    return v && *v ? v : def;
}

static string hostOf(const string& url) {
    const size_t a = url.find("://");
    const string h = a == string::npos ? url : url.substr(a + 3);
    return h.substr(0, h.find_first_of(":/"));
}

static string ago(long sec) {
    if (sec < 5)
        return "just now";
    if (sec < 120)
        return to_string(sec) + " seconds ago";
    if (sec < 7200)
        return to_string(sec / 60) + " minutes ago";
    if (sec < 172800)
        return to_string(sec / 3600) + " hours ago";
    return to_string(sec / 86400) + " days ago";
}

/** What is asked about each node */
struct NodeAnswers {
    HttpAnswer stats, probe;
    DnsAnswer dns;
};

static void checkProgram(const NodeCheck::Setup& s, NodeCheck::Section& out, 
    map<string, RegistrationStatus::Entry>& reg, bool& regKnown) {

    regKnown = false;
    if (s.controlSocket.empty()) {
        // (this is the running program)
        reg = RegistrationStatus::all();
        regKnown = true;
        out.add("program.running", Level::OK, s.program + " " + s.version + " is running");
        return;
    }

    string who;
    const bool taken = portInUse(s.iaxPort, who);
    const json portData = { { "port", s.iaxPort }, { "program", who } };
    const string port = "UDP port " + to_string(s.iaxPort);
    const bool ours = who.empty() || who.starts_with(s.program);

    string answer;
    int err = 0;
    const bool talks = s.controlSocket != "OFF" && askProgram(s.controlSocket, "core show version", answer, err);
    if (!talks) {
        if (err == EACCES || err == EPERM)
            out.add("program.running", Level::ERROR, "This user may not ask the running " + s.program, "Run this with sudo.");
        else if (s.controlSocket == "OFF" && taken && ours)
            out.add("program.running", Level::INFO, "The control socket is off, so " + s.program + 
                " can't be asked about its registration");
        else {
            out.add("program.running", Level::ERROR, s.program + " isn't running", 
                "Start it: sudo systemctl start " + s.program + ". If it doesn't stay up, look at its log: "
                "sudo journalctl -u " + s.program + " -n 50");
            if (taken)
                out.add("program.iax_port", Level::ERROR, port + " is taken" + (who.empty() ? "" : " by " + who), 
                    "Two programs can't share a port: stop that one, or give this one another port.", portData);
        }
        return;
    }

    const string running = trimmed(answer.substr(answer.rfind(' ') == string::npos ? 0 : answer.rfind(' ') + 1));
    if (running != s.version)
        out.add("program.running", Level::WARNING, "The running " + s.program + " is version " + running + 
            ", but this one is " + s.version, "Restart it to use the installed one: sudo systemctl restart " + s.program,
            { { "running", running }, { "installed", s.version } });
    else
        out.add("program.running", Level::OK, s.program + " " + s.version + " is running");

    if (!taken)
        out.add("program.iax_port", Level::ERROR, "Nothing on this computer listens on " + port + " (IAX)", 
            "If the port was changed, restart " + s.program + ". Its log says why it couldn't be opened.", portData);
    else if (!ours)
        out.add("program.iax_port", Level::ERROR, port + " (IAX) is taken by " + who + ", not by " + s.program,
            "Stop that one, or give this one another port.", portData);
    else
        out.add("program.iax_port", Level::OK, s.program + " listens on " + port + " (IAX)", "", portData);

    if (askProgram(s.controlSocket, "rpt show registrations json", answer, err)) {
        const json j = json::parse(answer, nullptr, false);
        if (j.is_object()) {
            reg = RegistrationStatus::fromJson(j);
            regKnown = true;
        }
    }
}

static string checkPublicAddress(const vector<string>& httpHosts, const vector<HttpAnswer>& http, 
    const vector<string>& udpHosts, const vector<string>& udp, NodeCheck::Section& out) {

    set<string> httpIps, udpIps;
    string firstError;
    for (size_t i = 0; i < http.size(); i++) {
        const string ip = trimmed(http[i].body);
        if (http[i].code == 200 && isIPv4(ip))
            httpIps.insert(ip);
        else {
            out.add("public_ip.http_probe", Level::INFO, "No answer from " + hostOf(httpHosts[i]) + " (web)");
            if (firstError.empty())
                firstError = http[i].error;
        }
    }
    for (size_t i = 0; i < udp.size(); i++) {
        if (!udp[i].empty())
            udpIps.insert(udp[i]);
        else
            out.add("public_ip.iax_probe", Level::INFO, "No answer from " + udpHosts[i] + " (UDP)");
    }
    auto list = [](const set<string>& s) {
        string r;
        for (const auto& i : s)
            r += (r.empty() ? "" : ", ") + i;
        return r;
    };

    if (httpIps.empty())
        out.add("public_ip.http_consensus", Level::ERROR, "AllStarLink's test servers can't be reached" + 
            (firstError.empty() ? "" : ": " + firstError), "Look at this computer's internet connection and DNS.");
    else if (httpIps.size() > 1)
        out.add("public_ip.http_consensus", Level::ERROR, "The test servers see different addresses for this computer: " + 
            list(httpIps), "The provider probably shares addresses between customers (CGNAT), or there are two "
            "internet connections. Other nodes can't call one that keeps changing its address.", { { "ips", httpIps } });
    if (udpIps.empty())
        out.add("public_ip.iax_consensus", Level::ERROR, "No test server answered over UDP, which IAX uses", 
            "A firewall probably doesn't let UDP out.");
    else if (udpIps.size() > 1)
        out.add("public_ip.iax_consensus", Level::ERROR, "Over UDP (as IAX), the test servers see different addresses for this computer: " + 
            list(udpIps), "The provider probably shares addresses between customers (CGNAT), or there are two "
            "internet connections.", { { "ips", udpIps } });

    if (httpIps.size() == 1 && udpIps.size() == 1) {
        const json data = { { "http_ip", *httpIps.begin() }, { "iax_ip", *udpIps.begin() } };
        if (httpIps == udpIps)
            out.add("public_ip.http_iax_match", Level::OK, "The address of this computer on the internet is " + 
                *udpIps.begin(), "", data);
        else
            out.add("public_ip.http_iax_match", Level::WARNING, "The registration goes out from " + *httpIps.begin() + 
                ", but IAX from " + *udpIps.begin(), "AllStarLink takes the address of the registration to be the "
                "node's. The provider probably shares addresses between customers (CGNAT), or a VPN or proxy "
                "takes one of the two.", data);
    }
    // (UDP is what other nodes see)
    return udpIps.size() == 1 ? *udpIps.begin() : httpIps.size() == 1 ? *httpIps.begin() : "";
}

static void checkClock(const vector<const HttpAnswer*>& answers, NodeCheck::Section& out) {
    for (const HttpAnswer* a : answers) {
        if (a->serverTime == 0)
            continue;
        const long off = (long)(a->ourTime - a->serverTime);
        if (labs(off) > CLOCK_OFF_SEC)
            out.add("system.clock", Level::ERROR, "The clock of this computer is " + to_string(labs(off)) + 
                " seconds " + (off > 0 ? "ahead" : "behind"), 
                "Certificates and logins depend on it. Turn on time synchronization: sudo timedatectl set-ntp true",
                { { "offset_sec", off } });
        else
            out.add("system.clock", Level::OK, "The clock of this computer is right", "", { { "offset_sec", off } });
        return;
    }
}

/** A number that can also be there as text */
static long number(const json& j, const char* key) {
    if (!j.is_object() || !j.contains(key))
        return 0;
    if (j[key].is_number())
        return j[key].get<long>();
    return j[key].is_string() ? atol(j[key].get<string>().c_str()) : 0;
}

static json member(const json& j, const char* key) {
    return j.is_object() && j.contains(key) ? j[key] : json();
}

/** @param elsewhere What DNS says about the node isn't this computer */
static void checkProbe(const HttpAnswer& a, unsigned iaxPort, bool elsewhere, NodeCheck::Section& out) {

    const char* id = "node.inbound_reachability";
    const json j = json::parse(a.body, nullptr, false);
    if (a.code != 200 || !j.is_object()) {
        const string code = member(member(j, "error"), "code").is_string() ? 
            member(member(j, "error"), "code").get<string>() : "";
        const long wait = number(member(j, "error"), "retry_after");
        if (code == "rate_limited" || a.code == 429)
            out.add(id, Level::WARNING, "Not tested whether other nodes can call this one: too many tests from here", 
                "Try again in " + (wait ? to_string(wait) + " seconds." : string("a minute.")));
        else
            out.add(id, Level::WARNING, "Not tested whether other nodes can call this one: AllStarLink's test server "
                "gave no answer" + (a.error.empty() ? "" : " (" + a.error + ")"));
        return;
    }
    const json dns = member(j, "dns");
    if (dns.is_object() && dns.value("status", "") == "not_found") {
        out.add(id, Level::WARNING, "Not tested whether other nodes can call this one: it isn't in AllStarLink's DNS");
        return;
    }
    const string port = to_string(number(dns, "port") ? number(dns, "port") : iaxPort);
    bool any = false, answered = false;
    for (const char* f : { "ipv4", "ipv6" }) {
        const json r = member(j, f);
        if (!r.is_object())
            continue;
        auto str = [&r](const char* k) { return r.contains(k) && r[k].is_string() ? r[k].get<string>() : string(); };
        const string status = str("status"), ip = str("address"), reason = str("reason");
        const string fid = string(id) + (strcmp(f, "ipv6") == 0 ? "_ipv6" : "");
        if (status == "reachable") {
            const json rtt = member(r, "rtt_ms");
            out.add(fid, Level::OK, "Other nodes can call this one, at " + ip + " port " + port + 
                (rtt.is_number() ? " (it answered in " + to_string((int)(rtt.get<double>() + 0.5)) + " ms)" : ""), "", r);
            any = answered = true;
        }
        else if (status == "unreachable") {
            const string advice = elsewhere ? "It was tested where AllStarLink says that the node is, which isn't this computer "
                    "(see above). Solve that first." :
                reason == "refused" ? "The packets get to a computer, but nothing listens there: look at which computer the "
                    "router forwards UDP port " + port + " to, and that the program is running." :
                reason == "no_route" ? "There is no way to that address: look at the internet connection." :
                reason == "bad_reply" ? "Something else answered: look at which computer the router forwards UDP port " + port + " to." :
                "Forward UDP port " + port + " in the router to this computer, and let it through the firewall (here, and "
                    "the cloud provider's if there is one). With a shared address (CGNAT) that isn't possible: ask the provider for a public one.";
            out.add(fid, Level::ERROR, "Other nodes can't call this one, at " + ip + " port " + port + 
                (reason == "timeout" || reason.empty() ? ": no answer" : reason == "refused" ? ": nothing listens there" : 
                ": " + reason), advice, r);
            any = true;
        }
        else if (status != "no_address") {
            out.add(fid, Level::WARNING, string("The test server couldn't test ") + (strcmp(f, "ipv6") == 0 ? "IPv6" : "IPv4") +
                (reason.empty() ? "" : " (" + reason + ")") + ". That isn't a problem of this node", "", r);
            any = true;
        }
    }
    if (!any)
        out.add(id, Level::WARNING, "Not tested whether other nodes can call this one: there is no address for it");
    else if (answered && j.value("cached", false))
        out.add(id, Level::INFO, "(that is from a test some moments ago)");
}

static void checkNode(const NodeCheck::Setup& s, const NodeCheck::Node& n, const NodeAnswers& a, 
    const string& publicIp, const map<string, RegistrationStatus::Entry>& reg, bool regKnown, NodeCheck::Section& out) {

    const time_t now = ::time(nullptr);

    // Is it registered? What the program says, then what AllStarLink says
    const auto it = reg.find(n.number);
    bool registered = false;
    if (regKnown) {
        if (it == reg.end())
            out.add("node.registration_state", Level::WARNING, "The running " + s.program + " hasn't registered this node yet", 
                "It starts to about 10 seconds after it is started. If the settings were changed since then, restart it.");
        else {
            const RegistrationStatus::Entry& e = it->second;
            registered = e.ok;
            if (e.ok)
                out.add("node.registration_state", Level::OK, "Registered " + ago(now - e.lastGood) + 
                    (e.perceived.empty() ? "" : ". The server sees it at " + e.perceived), "", 
                    { { "state", "Registered" }, { "address", e.perceived } });
            else
                out.add("node.registration_state", Level::ERROR, "Not registered: " + e.error, 
                    e.error.starts_with("the registration server refused") ? "Compare the node number and its password with "
                        "those on allstarlink.org (Portal, Node Settings)." : "Look at the internet connection of this computer.", 
                    { { "state", "Unregistered" }, { "last_registered", e.lastGood } });
        }
    }

    bool wrongPort = false;
    const json stats = json::parse(a.stats.body, nullptr, false);
    const json info = member(stats, "node");
    if (a.stats.code != 200 || !info.is_object())
        out.add("node.stats_unavailable", Level::WARNING, "AllStarLink's stats server has nothing about this node" + 
            (a.stats.error.empty() ? a.stats.code == 200 ? "" : " (HTTP " + to_string(a.stats.code) + ")" : ": " + a.stats.error),
            a.stats.code == 404 ? "Is the number right?" : "");
    else {
        const long since = number(info, "regseconds");
        if (since == 0 || now - since > REGISTERED_WITHIN_SEC) {
            out.add("node.registered_recently", registered ? Level::WARNING : Level::ERROR, 
                since == 0 ? "AllStarLink has never seen this node registered" : 
                    "AllStarLink last saw this node registered " + ago(now - since),
                registered ? "It can take some minutes until that is updated." : "", { { "registered_at", since } });
        }
        else
            out.add("node.registered_recently", Level::OK, "AllStarLink saw this node registered " + ago(now - since), "",
                { { "registered_at", since } });
        const long port = number(member(info, "server"), "udpport");
        if ((wrongPort = port && port != (long)s.iaxPort))
            out.add("node.udp_port", Level::ERROR, "AllStarLink has port " + to_string(port) + " for this node, but the settings say " +
                to_string(s.iaxPort), "The registration says which port it is, so another program or computer is probably "
                "registering the same node number. If the port was just changed, wait 5 minutes and try again.",
                { { "registered_port", port }, { "bindport", s.iaxPort } });
        const json changed = member(info, "iptime");
        if (changed.is_string())
            out.add("node.ip_last_changed", Level::INFO, "Its address last changed on " + changed.get<string>() + " UTC");
        const long reported = number(member(member(stats, "stats"), "data"), "time");
        if (n.stats && now - reported > 1800)
            out.add("node.stats_report", Level::WARNING, reported == 0 ? "The node has never sent its status to AllStarLink's stats server" :
                "The node last sent its status to AllStarLink's stats server " + ago(now - reported), 
                "Until it does, stats.allstarlink.org and some apps show it as off the air.");
    }

    // What other nodes find when they look for it
    const json dnsData = { { "target", a.dns.target }, { "port", a.dns.port }, { "published", a.dns.ip }, { "public_ip", publicIp } };
    if (a.dns.status == DnsAnswer::FAILED)
        out.add("node.dns_registration", Level::WARNING, "The DNS lookup of this node failed", 
            "Look at the DNS servers of this computer (/etc/resolv.conf). It needs them to call other nodes.", dnsData);
    else if (a.dns.status == DnsAnswer::NOT_FOUND || a.dns.ip.empty())
        out.add("node.dns_registration", Level::ERROR, "This node isn't in AllStarLink's DNS, so other nodes can't find it", 
            registered ? "It takes up to 10 minutes after the first registration." : 
                "It is there some minutes after it registers.", dnsData);
    else {
        if (!publicIp.empty() && a.dns.ip != publicIp)
            out.add("node.dns_ipv4", Level::WARNING, "Other nodes find this one at " + a.dns.ip + 
                ", but the address of this computer is " + publicIp, "If the address has just changed, wait 5 minutes and try "
                "again. If not, another computer is probably registering the same node number, or a VPN or proxy is in between.", dnsData);
        else
            out.add("node.dns_ipv4", Level::OK, "Other nodes find this one at " + a.dns.ip + " port " + to_string(a.dns.port) + 
                (publicIp.empty() ? "" : ", which is right"), "", dnsData);
        // (said already)
        if (a.dns.port != s.iaxPort && !wrongPort)
            out.add("node.dns_port", Level::ERROR, "Other nodes call it at port " + to_string(a.dns.port) + ", but the settings say " + 
                to_string(s.iaxPort), "If the port was just changed, wait 5 minutes and try again. If not, another program or "
                "computer is probably registering the same node number.", dnsData);
    }

    checkProbe(a.probe, s.iaxPort, a.dns.status == DnsAnswer::FOUND && !a.dns.ip.empty() && 
        (a.dns.port != s.iaxPort || (!publicIp.empty() && a.dns.ip != publicIp)), out);
}

NodeCheck::Report NodeCheck::run(const Setup& s, const string& onlyNode) {

    Report r;
    r.program = s.program;
    r.version = s.version;
    r.started = ::time(nullptr);
    r.sections.push_back(s.config);
    Section& config = r.sections.front();

    // The nodes that AllStarLink can know
    vector<Node> nodes;
    for (const auto& n : s.nodes) {
        if (!onlyNode.empty() && n.number != onlyNode)
            continue;
        const bool digits = !n.number.empty() && n.number.find_first_not_of("0123456789") == string::npos;
        const long v = digits && n.number.size() < 9 ? atol(n.number.c_str()) : 0;
        const json data = { { "node", n.number } };
        const string which = "Node " + n.number;
        if (n.number == "999999")
            config.add("node.well_formed", Level::ERROR, "The node number is still the example (999999)", 
                "Put in your own number and password, from allstarlink.org.", data);
        else if (digits && v >= 1000 && v < 2000)
            config.add("config.private_node_skipped", Level::INFO, which + " is a private node: it isn't registered, so there is nothing to check", "", data);
        else if (v < 2000 || v > 999989)
            config.add("node.well_formed", Level::ERROR, "\"" + n.number + "\" isn't a node number of AllStarLink (2000 to 999989)", "", data);
        else {
            if (n.password.empty() || (n.password == "xxx"))
                config.add("node.password", Level::ERROR, which + " has no password" + (n.password.empty() ? "" : " of its own (it is still the example)") + 
                    ", so it can't be registered", "It is on allstarlink.org: Portal, Node Settings.", data);
            else if (n.password.find_first_of(" \t\"\\") != string::npos)
                config.add("node.password", Level::WARNING, "The password of node " + n.number + " has a space, a quote or a backslash in it", 
                    "Is it a mistake? Compare it with the one on allstarlink.org.", data);
            nodes.push_back(n);
        }
    }
    if (!onlyNode.empty() && none_of(s.nodes.begin(), s.nodes.end(), [&](const Node& n) { return n.number == onlyNode; }))
        config.add("config.node_not_found", Level::ERROR, "Node " + onlyNode + " isn't one of the nodes here", "", { { "node", onlyNode } });
    if (s.iaxPort < 1 || s.iaxPort > 65535)
        config.add("config.iax_port", Level::ERROR, "The IAX port has to be 1 to 65535");
    if (!nodes.empty() && hostOf(s.regUrl) != "register.allstarlink.org")
        config.add("node.registration_server", Level::WARNING, s.regUrl.empty() ? "There is no registration server in the settings, so nothing is registered" :
            "The registration server is " + hostOf(s.regUrl) + ", not AllStarLink's", "AllStarLink's is https://register.allstarlink.org");
    if (s.stop || (!onlyNode.empty() && config.has(Level::ERROR) && nodes.empty())) {
        r.aborted = true;
        r.finished = ::time(nullptr);
        return r;
    }
    if (none_of(config.findings.begin(), config.findings.end(), [](const Finding& f) { 
        return f.level == Level::ERROR || f.level == Level::WARNING; }))
        config.add("config.ok", Level::OK, "Nothing wrong found in the settings");

    // Everything is asked at the same time
    const vector<string> httpHosts = splitList(envOr("AMP_CHECK_CONNTEST_HTTP", CONNTEST_HTTP));
    const vector<string> udpHosts = splitList(envOr("AMP_CHECK_CONNTEST_UDP", CONNTEST_UDP));
    const string statsApi = envOr("AMP_CHECK_STATS_API", STATS_API), nodeprobe = envOr("AMP_CHECK_NODEPROBE", NODEPROBE);
    vector<future<HttpAnswer>> httpF, statsF;
    vector<future<string>> udpF;
    vector<future<DnsAnswer>> dnsF;
    for (const auto& h : httpHosts)
        httpF.push_back(async(launch::async, httpGet, h));
    for (const auto& h : udpHosts)
        udpF.push_back(async(launch::async, udpAddress, h));
    future<HttpAnswer> regF;
    if (!nodes.empty() && !s.regUrl.empty())
        regF = async(launch::async, httpGet, s.regUrl);
    for (const auto& n : nodes) {
        statsF.push_back(async(launch::async, httpGet, statsApi + n.number));
        dnsF.push_back(async(launch::async, nodeDns, n.number, s.dnsRoot));
    }
    // (this one sends packets to the node: one after another)
    auto probeF = async(launch::async, [&nodes, &nodeprobe]() {
        vector<HttpAnswer> a;
        for (const auto& n : nodes)
            a.push_back(httpGet(nodeprobe + n.number));
        return a;
    });

    Section program { "program", "This Computer", "", {} };
    map<string, RegistrationStatus::Entry> reg;
    bool regKnown = false;
    checkProgram(s, program, reg, regKnown);

    vector<HttpAnswer> http;
    vector<string> udp;
    for (auto& f : httpF)
        http.push_back(f.get());
    for (auto& f : udpF)
        udp.push_back(f.get());
    const string publicIp = checkPublicAddress(httpHosts, http, udpHosts, udp, program);
    HttpAnswer regAnswer;
    if (regF.valid()) {
        regAnswer = regF.get();
        const string host = hostOf(s.regUrl);
        // (any answer will do: it is there)
        if (regAnswer.code > 0 && regAnswer.code < 500)
            program.add("node.regserver_reachable", Level::OK, "The registration server (" + host + ") answers");
        else
            program.add("node.regserver_reachable", Level::ERROR, "The registration server (" + host + ") doesn't answer" + 
                (regAnswer.error.empty() ? " (HTTP " + to_string(regAnswer.code) + ")" : ": " + regAnswer.error));
    }
    vector<const HttpAnswer*> clocks = { &regAnswer };
    for (const auto& h : http)
        clocks.push_back(&h);
    checkClock(clocks, program);
    r.sections.push_back(program);

    const vector<HttpAnswer> probes = probeF.get();
    for (size_t i = 0; i < nodes.size(); i++) {
        Section sec { "node", "Node " + nodes[i].number, nodes[i].number, {} };
        const NodeAnswers a = { statsF[i].get(), probes[i], dnsF[i].get() };
        checkNode(s, nodes[i], a, publicIp, reg, regKnown, sec);
        r.sections.push_back(sec);
    }
    r.finished = ::time(nullptr);
    return r;
}

// ===== Output ===================================================================

static const char* levelName(Level l) {
    return l == Level::ERROR ? "error" : l == Level::WARNING ? "warning" : l == Level::OK ? "ok" : "info";
}

static string howMany(unsigned n, const char* what) {
    return to_string(n) + " " + what + (n == 1 ? "" : "s");
}

string NodeCheck::toText(const Report& r) {
    ostringstream o;
    o << r.program << " " << r.version << " node check\n";
    for (const auto& s : r.sections) {
        if (s.findings.empty())
            continue;
        o << "\n" << s.title << "\n";
        for (const auto& f : s.findings) {
            o << "  " << (f.level == Level::ERROR ? "ERROR: " : f.level == Level::WARNING ? "WARNING: " : 
                f.level == Level::OK ? "OK: " : "Info: ") << f.message << ".\n";
            if (!f.advice.empty() && f.level != Level::OK)
                o << "    To do: " << f.advice << "\n";
        }
    }
    const unsigned e = r.count(Level::ERROR), w = r.count(Level::WARNING);
    o << "\nResult: " << (e || w ? howMany(e, "error") + ", " + howMany(w, "warning") : "no problems found");
    o << (r.aborted ? ". The rest wasn't checked because of that.\n" : ".\n");
    return o.str();
}

static string isoTime(time_t t) {
    char b[32];
    tm g;
    gmtime_r(&t, &g);
    strftime(b, sizeof(b), "%Y-%m-%dT%H:%M:%SZ", &g);
    return b;
}

json NodeCheck::toJson(const Report& r) {
    json sections = json::array();
    for (const auto& s : r.sections) {
        json findings = json::array();
        for (const auto& f : s.findings)
            findings.push_back({ { "id", f.id }, { "level", levelName(f.level) }, { "message", f.message }, 
                { "advice", f.advice }, { "data", f.data } });
        sections.push_back({ { "id", s.id }, { "title", s.title }, { "node", s.node.empty() ? json() : json(s.node) },
            { "findings", findings } });
    }
    const unsigned e = r.count(Level::ERROR), w = r.count(Level::WARNING);
    return { { "schema", 1 }, { "tool", r.program }, { "tool_version", r.version }, { "started", isoTime(r.started) },
        { "finished", isoTime(r.finished) }, { "result", r.aborted ? "aborted" : e ? "error" : w ? "warning" : "ok" },
        { "counts", { { "error", e }, { "warning", w }, { "ok", r.count(Level::OK) }, { "info", r.count(Level::INFO) } } },
        { "sections", sections } };
}

int NodeCheck::commandLine(int argc, const char** argv, const string& fileOption, 
    function<Setup(const string& file)> makeSetup) {

    if (none_of(argv + 1, argv + argc, [](const char* a) { return strcmp(a, "--check") == 0; }))
        return -1;
    bool asJson = false;
    string node, file;
    for (int i = 1; i < argc; i++) {
        const string a = argv[i];
        if (a == "--check")
            continue;
        else if (a == "--json")
            asJson = true;
        else if (a == "--node" && i + 1 < argc)
            node = argv[++i];
        else if (a == "--" + fileOption && i + 1 < argc)
            file = argv[++i];
        else {
            cerr << "Usage: --check [--json] [--node <node>] [--" << fileOption << " <file>]" << endl;
            return 2;
        }
    }
    curl_global_init(CURL_GLOBAL_ALL);
    if (!asJson && isatty(1))
        cout << "Checking, this takes some seconds..." << endl;
    const Report r = run(makeSetup(file), node);
    if (asJson)
        cout << toJson(r).dump(2, ' ', false, json::error_handler_t::replace) << endl;
    else
        cout << toText(r);
    return r.exitStatus();
}

    }
}
