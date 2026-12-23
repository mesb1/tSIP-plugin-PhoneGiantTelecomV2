/** \file
    \brief Communication with Giant Telecom USB DECT "Skype" phones
    (GE 28300 / GE 1878 / Thomson "2-in-1 Phone", USB 0FD1:0004), tSIP plugin interface v2 variant.

    Protocol reconstructed by static analysis of the vendor application
    "SKYLINK 2-in-1 Phone Utility.exe" v2.0.0.11 (Giant Telecom Ltd., 2006);
    see README.md for details. Call signalling verified on hardware with the v1 (plugin interface v1) variant;
    contact list / call logs (F8E6/F8E7) are not verified yet.

    Transport: HID, 16-byte input/output reports (+ report ID 0).
    A message is a byte stream split into ceil(len/16) consecutive reports:
        [0..1] opcode, little endian, 0xF8xx
        [2..3] total message length (header included), little endian, max 200
        [4..]  payload
    Most call-related messages carry a call ID (1..0x40) in payload[0].
*/

#include "CommThread.h"
#include "HostApi.h"
#include "HidDevice.h"
#include "Log.h"
#include "CustomConf.h"
#include "Mutex.h"
#include "ScopedLock.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <algorithm>
#include <deque>
#include <string>
#include <vector>
#include <json/json.h>

using namespace nsHidDevice;

namespace {

enum { PKT_LEN = 16 };
enum { MAX_MSG_LEN = 200 };
enum { MAX_NAME_LEN = 17 };     ///< vendor app truncates caller name to 17 characters

/** Device -> PC */
enum {
    DEV_DIAL            = 0xF8C3,   ///< [id][kind: 0x17 = voicemail][n][digits...]; n = 0: redial
    DEV_ANSWER          = 0xF8C4,   ///< [id] incoming call answered on handset
    DEV_C5              = 0xF8C5,   ///< [id] (used with voicemail playback)
    DEV_HANGUP          = 0xF8C6,   ///< [id or 0xF0 = all]
    DEV_C7              = 0xF8C7,
    DEV_DTMF            = 0xF8C8,   ///< [id][n][digits...]
    DEV_CALL_INFO       = 0xF8E1,   ///< [id] ~1 s after PC_CALLER_INFO, ignored by vendor application
    DEV_LIST            = 0xF8E3,   ///< [type][n][m][number: n][name: m] number selected / entered on handset (type 0 / 2)
    DEV_HOLD            = 0xF8E4,   ///< hold / resume
    DEV_QUERY_REPLY     = 0xF8E5,   ///< [sub] handset event (0x24 sent before dialing), ignored by vendor application
    DEV_E9              = 0xF8E9,   ///< 22 bytes right after connecting, ignored by vendor application
    DEV_MENU            = 0xF8E6,   ///< list request: [0x20][len][sub][args...], replied with PC_MENU_REPLY
    DEV_E8              = 0xF8E8,
    DEV_EB              = 0xF8EB,
    DEV_OPEN_CONFIRM    = 0xF8ED
};

/** PC -> device */
enum {
    PC_CALLER_INFO      = 0xF8D1,   ///< [id][0x16 incoming / 0x10 outgoing][n][name...]
    PC_CALL_PROCEEDING  = 0xF8D2,   ///< [id] (sent after PC_CALL_ACCEPTED for handset-originated call)
    PC_CALL_CONNECTED   = 0xF8D3,   ///< [id] vendor app: sent when incoming call was answered on handset (after F8C4)
    PC_CALL_CONNECTED_OUT = 0xF8EC, ///< [id] vendor app: call dialed on handset is answered (Skype INPROGRESS); for other calls it makes the handset ring
    PC_CALL_END         = 0xF8D4,   ///< [id] call ended by PC/remote side
    PC_CALL_RELEASE     = 0xF8D5,   ///< [id] release call ID (also as ack of DEV_HANGUP)
    PC_STATUS           = 0xF8D7,   ///< [status << 4 | 0x01 (Skype NOT available / logged out)]; bit 0x02 only when vendor app exits. Online = 0x10
    PC_SKYPE_VERSION    = 0xF8E8,   ///< header only (length 4), sent once after connecting
    PC_QUERY            = 0xF8E5,   ///< [sub]
    PC_CALL_ACCEPTED    = 0xF8E1,   ///< [id] call dialed on handset accepted
    PC_MENU_REPLY       = 0xF8E7,   ///< [0x20][number of following bytes][sub + 1][0][data...]
    PC_TIME             = 0xF8EA    ///< [year-1900][month 1..12][day][hour][min][sec]
};

volatile bool connected = false;
volatile bool exited = true;
HANDLE threadHandle = NULL;

Mutex mutexEvents;
std::deque<CallEvent> events;

bool PopCallEvent(CallEvent &ev) {
    ScopedLock<Mutex> lock(mutexEvents);
    if (events.empty())
        return false;
    ev = events.front();
    events.pop_front();
    return true;
}

std::string HexDump(const unsigned char *buf, int len) {
    std::string s;
    char tmp[4];
    for (int i=0; i<len; i++) {
        snprintf(tmp, sizeof(tmp), "%02X ", buf[i]);
        s += tmp;
    }
    return s;
}

/** U+00C0 ... U+017F -> ASCII */
const char translitTable[] =
    "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty"
    "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlL"
    "lLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";

/** \brief Cyrillic letter -> Latin transliteration (handset display has no Cyrillic glyphs), NULL if not Cyrillic */
const char* CyrillicToLatin(unsigned int cp) {
    static const char* const tab[] = {
        // U+0410 ... U+041F
        "A", "B", "V", "G", "D", "E", "Zh", "Z", "I", "Y", "K", "L", "M", "N", "O", "P",
        // U+0420 ... U+042F
        "R", "S", "T", "U", "F", "Kh", "Ts", "Ch", "Sh", "Shch", "", "Y", "", "E", "Yu", "Ya",
        // U+0430 ... U+043F
        "a", "b", "v", "g", "d", "e", "zh", "z", "i", "y", "k", "l", "m", "n", "o", "p",
        // U+0440 ... U+044F
        "r", "s", "t", "u", "f", "kh", "ts", "ch", "sh", "shch", "", "y", "", "e", "yu", "ya"
    };
    if (cp >= 0x410 && cp <= 0x44F)
        return tab[cp - 0x410];
    switch (cp) {
    case 0x401: return "Yo";
    case 0x451: return "yo";
    case 0x404: return "Ye";
    case 0x454: return "ye";
    case 0x406: return "I";
    case 0x456: return "i";
    case 0x407: return "Yi";
    case 0x457: return "yi";
    case 0x490: return "G";
    case 0x491: return "g";
    default: return NULL;
    }
}

/** \brief Convert UTF-8 text to ASCII for handset display (Latin letters with accents and Cyrillic are transliterated) */
std::string Utf8ToAscii(const std::string &s) {
    std::string out;
    for (unsigned int i=0; i<s.size(); ) {
        unsigned char c = s[i];
        unsigned int cp;
        int n;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; n = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; n = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; n = 4; }
        else { i++; continue; }
        for (int k=1; k<n && i+k<s.size(); k++)
            cp = (cp << 6) | (s[i+k] & 0x3F);
        i += n;
        if (cp >= 0x20 && cp < 0x7F)
            out += static_cast<char>(cp);
        else if (cp >= 0xC0 && cp < 0x180)
            out += translitTable[cp - 0xC0];
        else if (CyrillicToLatin(cp) != NULL)
            out += CyrillicToLatin(cp);
        else if (cp >= 0x80)
            out += '?';
    }
    return out;
}

/** \brief Cut text to at most maxLen bytes, not inside of UTF-8 sequence */
std::string CutUtf8(const std::string &s, unsigned int maxLen) {
    if (s.size() <= maxLen)
        return s;
    unsigned int n = maxLen;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80)
        n--;
    return s.substr(0, n);
}

/** \brief Windows-1251 byte for Cyrillic code point, 0 if there is none */
unsigned char Cp1251FromCodePoint(unsigned int cp) {
    if (cp >= 0x410 && cp <= 0x44F)
        return static_cast<unsigned char>(0xC0 + (cp - 0x410));
    switch (cp) {
    case 0x401: return 0xA8;    case 0x451: return 0xB8;
    case 0x404: return 0xAA;    case 0x454: return 0xBA;
    case 0x406: return 0xB2;    case 0x456: return 0xB3;
    case 0x407: return 0xAF;    case 0x457: return 0xBF;
    case 0x490: return 0xA5;    case 0x491: return 0xB4;
    default: return 0;
    }
}

/** \brief UTF-8 -> Windows-1251; characters that are not ASCII / Cyrillic are transliterated to ASCII */
std::string Utf8ToCp1251(const std::string &s) {
    std::string out;
    for (unsigned int i=0; i<s.size(); ) {
        unsigned char c = s[i];
        unsigned int cp, n;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; n = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; n = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; n = 4; }
        else { i++; continue; }
        for (unsigned int k=1; k<n && i+k<s.size(); k++)
            cp = (cp << 6) | (s[i+k] & 0x3F);
        std::string piece = s.substr(i, n);
        i += n;
        unsigned char b = Cp1251FromCodePoint(cp);
        if (b)
            out += static_cast<char>(b);
        else
            out += Utf8ToAscii(piece);
    }
    return out;
}

/** \brief Name / text for handset display, at most MAX_NAME_LEN bytes, encoding as in customConf.nameEncoding:
    0 = ASCII (accents removed, Cyrillic transliterated), 1 = UTF-8 (what the vendor application sends), 2 = Windows-1251 */
std::string Utf8ToDisplay(const std::string &s) {
    switch (customConf.nameEncoding) {
    case 1: {
        std::string out;
        for (unsigned int i=0; i<s.size(); i++) {
            if (static_cast<unsigned char>(s[i]) >= 0x20 && s[i] != 0x7F)
                out += s[i];
        }
        return CutUtf8(out, MAX_NAME_LEN);
    }
    case 2:
        return Utf8ToCp1251(s).substr(0, MAX_NAME_LEN);
    default:
        return Utf8ToAscii(s).substr(0, MAX_NAME_LEN);
    }
}

/** \brief User part of SIP URI, e.g. "123" from "sip:123@host;transport=udp" */
/** \brief Ask tSIP for a list (SearchContacts / GetHistory)

    tSIP was seen answering the same request with only the first entry (1 contact instead of 4, 0 / 1 history entries
    instead of 13 / 9) and with the full list a moment later. An answer smaller than the previous one is therefore
    asked for again (3 tries in total, 100 ms apart) and the largest one is used; an answer that stays smaller is accepted.
    \return 0 if an answer was received
*/
int InvokeList(const char *method, const Json::Value &params, const char *key, unsigned int previousCount, Json::Value &best) {
    int bestStatus = -1;
    unsigned int bestCount = 0;
    for (unsigned int attempt = 0; attempt < 3; attempt++) {
        Json::Value result;
        DWORD t0 = GetTickCount();
        int status = HostInvoke(method, params, &result);
        unsigned int count = (status == 0 && result[key].isArray()) ? static_cast<unsigned int>(result[key].size()) : 0;
        LOG("Giant: %s: attempt %u, status %d, %u item(s) returned by tSIP in %u ms (previous load: %u)", method, attempt + 1, status, count,
            static_cast<unsigned int>(GetTickCount() - t0), previousCount);
        if (status == 0 && (bestStatus != 0 || count > bestCount)) {
            best = result;
            bestStatus = 0;
            bestCount = count;
        } else if (bestStatus != 0) {
            bestStatus = status;
        }
        if (status == 0 && count >= previousCount)
            break;
        if (attempt < 2)
            Sleep(100);
    }
    return bestStatus;
}

std::string NumberFromUri(std::string uri) {
    size_t pos = uri.find('<');
    if (pos != std::string::npos)
        uri = uri.substr(pos + 1);
    const char* schemes[] = { "sips:", "sip:", "tel:" };
    for (unsigned int i=0; i<sizeof(schemes)/sizeof(schemes[0]); i++) {
        if (uri.compare(0, strlen(schemes[i]), schemes[i]) == 0) {
            uri = uri.substr(strlen(schemes[i]));
            break;
        }
    }
    pos = uri.find_first_of("@;>");
    if (pos != std::string::npos)
        uri = uri.substr(0, pos);
    return uri;
}

std::string NormalizeNumber(const std::string &s) {
    std::string out;
    for (unsigned int i=0; i<s.size(); i++) {
        char c = s[i];
        if ((c >= '0' && c <= '9') || c == '+' || c == '*' || c == '#')
            out += c;
    }
    return out;
}

/** \brief Look for contact with exactly matching number in tSIP phonebook
    \return contact name (UTF-8) or empty string
*/
std::string FindContactName(const std::string &number) {
    std::string norm = NormalizeNumber(number);
    if (norm.empty())
        return "";
    Json::Value params(Json::objectValue);
    params["query"] = number;
    params["limit"] = 20;
    Json::Value result;
    if (HostInvoke("SearchContacts", params, &result) != 0)
        return "";
    const Json::Value &contacts = result["contacts"];
    if (!contacts.isArray())
        return "";
    for (unsigned int i=0; i<contacts.size(); i++) {
        const Json::Value &c = contacts[i];
        const Json::Value &numbers = c["numbers"];
        if (!numbers.isArray() || !c["name"].isString())
            continue;
        for (unsigned int j=0; j<numbers.size(); j++) {
            if (numbers[j].isString() && NormalizeNumber(numbers[j].asString()) == norm)
                return c["name"].asString();
        }
    }
    return "";
}

/** \brief Name for handset: phonebook > resolved name > SIP display name > number */
std::string GetDisplayName(const CallEvent &ev) {
    std::string number = NumberFromUri(ev.peer);
    std::string name = FindContactName(number);
    if (name.empty())
        name = ev.resolvedName;
    if (name.empty())
        name = ev.peerName;
    if (name.empty())
        name = number;
    return Utf8ToDisplay(name);
}


class GiantPhone {
public:
    GiantPhone(HidDevice &dev, int inReportLen, int outReportLen):
        dev(dev),
        inReportLen(inReportLen),
        outReportLen(outReportLen),
        rxExpected(0),
        lastStatusTick(0),
        lastTimeUpdate(0),
        nextCallId(0),
        state(IDLE),
        callId(0),
        tsipUid(0),
        gotC5(false),
        connectTrigger(false),
        connectTriggerTick(0),
        stateTick(0),
        pendingRelease(0)
    {}

    int Init(void);
    /** \return 0 on success, non-zero on I/O error */
    int Poll(void);

private:
    enum CallState {
        IDLE = 0,
        OUTGOING,       ///< dialed on handset, tSIP call in progress
        INCOMING,       ///< handset ringing
        CONNECTED
    };

    HidDevice &dev;
    int inReportLen;
    int outReportLen;

    std::vector<unsigned char> rxBuf;
    unsigned int rxExpected;

    DWORD lastStatusTick;
    time_t lastTimeUpdate;
    unsigned char nextCallId;

    CallState state;
    unsigned char callId;   ///< call ID used with handset
    int tsipUid;            ///< tSIP call uid, 0 = none
    std::string lastNumber; ///< for redial
    std::string selectedNumber;     ///< number reported by handset in F8E3 (used by following F8C3 with empty number)
    bool gotC5;             ///< handset acknowledged call dialed on it (F8C5)
    bool connectTrigger;    ///< tSIP side condition for "connected" is met (see customConf.outgoingConnectOn)
    DWORD connectTriggerTick;
    DWORD stateTick;
    unsigned char pendingRelease;   ///< call ID ended with F8D4 only, F8D5 is sent when handset acknowledges with F8C6 (0 = none)

    void SetState(CallState s) {
        if (s != state)
            LOG("Giant: call state %d -> %d (call ID 0x%02X, tSIP uid %d)", state, s, callId, tsipUid);
        state = s;
        stateTick = GetTickCount();
        if (s != IDLE)
            pendingRelease = 0;
        if (s == IDLE)
            tsipUid = 0;
    }

    unsigned char AllocCallId(void) {
        nextCallId++;
        if (nextCallId > 0x40)
            nextCallId = 1;
        return nextCallId;
    }

    int Send(unsigned int opcode, const unsigned char *payload, unsigned int len);
    int Send(unsigned int opcode, unsigned char b) {
        return Send(opcode, &b, 1);
    }
    int Receive(std::vector<unsigned char> &msg, bool &complete);

    int SendStatus(void);
    int SendTime(void);
    int SendCallerInfo(unsigned char id, bool incoming, const std::string &name);
    int EndCall(unsigned char id);
    int SendConnectedOut(void);
    int TryConnectOutgoing(void);
    std::string GetLastDialedNumber(void);

    int HandleMessage(const std::vector<unsigned char> &msg);
    int HandleCallEvent(const CallEvent &ev);

    /* contact list and call logs (E6 requests / E7 replies) */
    struct Contact {
        std::string number;
        std::string name;   ///< ASCII, for handset display
    };
    struct LogEntry {
        std::string number;
        std::string name;
        unsigned char month, day, hour, minute;
        unsigned int duration;
    };
    enum { LOG_MISSED = 0, LOG_ANSWERED, LOG_DIALED, LOG_TYPES };
    std::vector<Contact> contacts;
    std::vector<LogEntry> callLogs[LOG_TYPES];

    void LoadContacts(void);
    void LoadCallLog(unsigned int type);
    int SendMenuReply(unsigned char sub, const std::vector<unsigned char> &data);
    int HandleMenu(const unsigned char *p, unsigned int plen);
};

int GiantPhone::Send(unsigned int opcode, const unsigned char *payload, unsigned int len) {
    std::vector<unsigned char> msg(4 + len);
    unsigned int total = msg.size();
    msg[0] = opcode & 0xFF;
    msg[1] = (opcode >> 8) & 0xFF;
    msg[2] = total & 0xFF;
    msg[3] = (total >> 8) & 0xFF;
    if (len)
        memcpy(&msg[4], payload, len);
    if (customConf.logPackets) {
        LOG("Giant TX: %s", HexDump(&msg[0], msg.size()).c_str());
    }

    int reportLen = outReportLen - 1;   // excluding report ID
    if (reportLen < PKT_LEN)
        reportLen = PKT_LEN;
    for (unsigned int offset = 0; offset < total; offset += PKT_LEN) {
        unsigned char report[64];
        memset(report, 0, sizeof(report));
        unsigned int chunk = total - offset;
        if (chunk > PKT_LEN)
            chunk = PKT_LEN;
        memcpy(report, &msg[offset], chunk);
        int status = dev.WriteReport(HidDevice::E_REPORT_OUT, 0, report, reportLen);
        if (status != 0) {
            LOG("Giant: error writing report: %s", HidDevice::GetErrorDesc(status).c_str());
            return status;
        }
    }
    return 0;
}

int GiantPhone::Receive(std::vector<unsigned char> &msg, bool &complete) {
    complete = false;
    unsigned char buf[64];
    memset(buf, 0, sizeof(buf));
    int size = inReportLen - 1;
    if (size > (int)sizeof(buf) - 1)
        size = sizeof(buf) - 1;
    int status = dev.ReadReport(HidDevice::E_REPORT_IN, 0, (char*)buf, &size, 50);
    if (status == HidDevice::E_ERR_TIMEOUT)
        return 0;
    if (status != 0) {
        LOG("Giant: error reading report: %s", HidDevice::GetErrorDesc(status).c_str());
        return status;
    }

    if (rxExpected == 0) {
        unsigned int len = buf[2] | (buf[3] << 8);
        if (buf[1] != 0xF8 || len < 4 || len > MAX_MSG_LEN) {
            LOG("Giant: unexpected report, ignoring: %s", HexDump(buf, PKT_LEN).c_str());
            return 0;
        }
        rxExpected = len;
        rxBuf.clear();
    }
    unsigned int chunk = rxExpected - rxBuf.size();
    if (chunk > PKT_LEN)
        chunk = PKT_LEN;
    rxBuf.insert(rxBuf.end(), buf, buf + chunk);
    if (rxBuf.size() >= rxExpected) {
        msg = rxBuf;
        rxExpected = 0;
        rxBuf.clear();
        complete = true;
        if (customConf.logPackets) {
            LOG("Giant RX: %s", HexDump(&msg[0], msg.size()).c_str());
        }
    }
    return 0;
}

int GiantPhone::SendStatus(void) {
    lastStatusTick = GetTickCount();
    /* Vendor application (SKYLINK 2-in-1 Phone Utility.exe 2.0.0.11): periodic F8D7 (every 2000 ms):
       bits 7..4 = user status (ONLINE = 1 ...), bit 0x01 = Skype NOT available / logged out, bit 0x02 is set ONLY
       in the message sent while the application is exiting. "PC available, online" = 0x10 (verified on handset). */
    unsigned char status = (customConf.userStatus & 0x0F) << 4;
    if (customConf.statusBit0)
        status |= 0x01;
    if (customConf.statusBit1)
        status |= 0x02;
    if (customConf.statusOverride >= 0)
        status = static_cast<unsigned char>(customConf.statusOverride);
    return Send(PC_STATUS, status);
}

int GiantPhone::SendTime(void) {
    time(&lastTimeUpdate);
    struct tm *t = localtime(&lastTimeUpdate);
    unsigned char buf[6];
    buf[0] = t->tm_year;
    buf[1] = t->tm_mon + 1;
    buf[2] = t->tm_mday;
    buf[3] = t->tm_hour;
    buf[4] = t->tm_min;
    buf[5] = t->tm_sec;
    return Send(PC_TIME, buf, sizeof(buf));
}

int GiantPhone::SendCallerInfo(unsigned char id, bool incoming, const std::string &name) {
    std::string n = name.empty() ? std::string("Unknown Number") : name;
    n = CutUtf8(n, MAX_NAME_LEN);   // not inside of UTF-8 sequence
    std::vector<unsigned char> buf;
    buf.push_back(id);
    buf.push_back(incoming ? 0x16 : 0x10);
    buf.push_back(static_cast<unsigned char>(n.size()));
    buf.insert(buf.end(), n.begin(), n.end());
    return Send(PC_CALLER_INFO, &buf[0], buf.size());
}

/** \brief End call on handset (PC / remote side ended it)

    Vendor application (SKYLINK 2-in-1 Phone Utility.exe, handler of Skype call end): when the last command from handset
    was F8C6 (hangup on handset) it replies with F8D5 only; otherwise (call ended by remote party / PC) it sends F8D4
    ONLY, and F8D5 follows as reply to F8C6 when the user hangs up on the handset. remoteEndMode (same as in the v1 plugin):
    0 = F8D4 only (default), 1 = F8D4 + F8D5 at once (handset then showed "Net In Use" and ignored keys), 2 = F8D5 only.
*/
int GiantPhone::EndCall(unsigned char id) {
    int status = 0;
    int mode = customConf.remoteEndMode;
    if (mode == 0 || mode == 1)
        status = Send(PC_CALL_END, id);
    if (status == 0 && (mode == 1 || mode == 2))
        status = Send(PC_CALL_RELEASE, id);
    pendingRelease = (mode == 0) ? id : 0;     // F8D5 is sent when handset acknowledges with F8C6
    return status;
}

/** \brief Tell handset that call is connected: F8EC (vendor application, call dialed on handset) or F8D3 */
int GiantPhone::SendConnectedOut(void) {
    return Send(customConf.outgoingConnectEC ? PC_CALL_CONNECTED_OUT : PC_CALL_CONNECTED, callId);
}

/** \brief Call dialed on handset: report "connected" when remote side answered (tSIP call_state) and handset acknowledged the call */
int GiantPhone::TryConnectOutgoing(void) {
    if (state != OUTGOING || !connectTrigger)
        return 0;
    DWORD now = GetTickCount();
    if (now - connectTriggerTick < customConf.outgoingConnectDelay)
        return 0;
    if (!gotC5 && now - stateTick < 1500)
        return 0;       // vendor application order: F8D1, F8C5 from handset, then F8EC
    SetState(CONNECTED);
    return SendConnectedOut();
}

/** \brief Last number dialed in tSIP (history), empty string if none */
std::string GiantPhone::GetLastDialedNumber(void) {
    Json::Value params(Json::objectValue);
    params["limit"] = 5;
    params["filter"] = "outgoing";
    Json::Value result;
    if (HostInvoke("GetHistory", params, &result) != 0)
        return "";
    const Json::Value &je = result["entries"];
    if (!je.isArray())
        return "";
    for (unsigned int i=0; i<je.size(); i++) {
        const Json::Value &e = je[i];
        if (e["stream"].isBool() && e["stream"].asBool())
            continue;
        if (e["uri"].isString()) {
            std::string n = NumberFromUri(e["uri"].asString());
            if (!n.empty())
                return n;
        }
    }
    return "";
}

int GiantPhone::Init(void) {
    int status = SendStatus();
    if (status == 0 && customConf.sendVersion)
        status = Send(PC_SKYPE_VERSION, NULL, 0);
    if (status == 0)
        status = SendTime();
    return status;
}

int GiantPhone::HandleMessage(const std::vector<unsigned char> &msg) {
    unsigned int opcode = msg[0] | (msg[1] << 8);
    const unsigned char *p = msg.size() > 4 ? &msg[4] : NULL;
    unsigned int plen = msg.size() - 4;
    int status = 0;

    switch (opcode) {
    case DEV_DIAL: {
        if (plen < 3)
            break;
        unsigned char id = p[0];
        unsigned char kind = p[1];
        unsigned int n = p[2];
        if (n > plen - 3)
            n = plen - 3;
        std::string number(p + 3, p + 3 + n);
        LOG("Giant: dial from handset, call ID 0x%02X, kind 0x%02X, number [%s]", id, kind, number.c_str());
        if (state != IDLE) {
            LOG("Giant: dial while call active, ignoring");
            break;
        }
        if (kind == 0x17) {
            LOG("Giant: voicemail is not supported");
            selectedNumber.clear();
            status = EndCall(id);
            break;
        }
        if (number.empty() && !selectedNumber.empty()) {
            // vendor application dials the number received earlier in F8E3 when F8C3 carries no digits
            number = selectedNumber;
            LOG("Giant: using number selected on handset [%s]", number.c_str());
        } else if (number.empty()) {
            number = lastNumber.empty() ? GetLastDialedNumber() : lastNumber;
            LOG("Giant: redial [%s]", number.c_str());
        }
        selectedNumber.clear();
        if (number.empty()) {
            status = EndCall(id);
            break;
        }
        Json::Value params(Json::objectValue);
        params["target"] = number;
        Json::Value result;
        if (HostInvoke("Call", params, &result) != 0 || !result["uid"].isConvertibleTo(Json::intValue)) {
            status = EndCall(id);
            break;
        }
        lastNumber = number;
        callId = id;
        tsipUid = result["uid"].asInt();
        gotC5 = false;
        connectTrigger = (customConf.outgoingConnectOn == 0);   // 0: do not wait for remote side
        connectTriggerTick = GetTickCount();
        SetState(OUTGOING);
        status = Send(PC_CALL_ACCEPTED, id);
        if (status == 0)
            status = Send(PC_CALL_PROCEEDING, id);
        if (status == 0) {
            std::string name = Utf8ToDisplay(FindContactName(number));
            status = SendCallerInfo(id, false, name.empty() ? number : name);
        }
        break;
    }
    case DEV_ANSWER:
        if (plen >= 1)
            LOG("Giant: answer from handset, call ID 0x%02X", p[0]);
        if (state == INCOMING) {
            Json::Value params(Json::objectValue);
            params["uid"] = tsipUid;
            if (HostInvoke("Answer", params, NULL) == 0) {
                SetState(CONNECTED);
                status = Send(PC_CALL_CONNECTED, callId);
            } else {
                status = EndCall(callId);
                SetState(IDLE);
            }
        }
        break;
    case DEV_HANGUP: {
        unsigned char id = plen >= 1 ? p[0] : 0xF0;
        LOG("Giant: hangup from handset, call ID 0x%02X", id);
        if (state != IDLE && (id == 0xF0 || id == callId)) {
            Json::Value params(Json::objectValue);
            params["uid"] = tsipUid;
            if (state == INCOMING) {
                params["sipCode"] = 486;
                params["reason"] = "Busy Here";
            }
            HostInvoke("Hangup", params, NULL);
            status = Send(PC_CALL_RELEASE, callId);
            SetState(IDLE);
        } else {
            // handset acknowledges end of a call ended by PC / remote party (F8D4 sent before): release the call ID
            if (id == 0xF0)
                id = pendingRelease;
            if (id != 0xF0 && id != 0) {
                status = Send(PC_CALL_RELEASE, id);
                if (id == pendingRelease)
                    pendingRelease = 0;
            }
        }
        break;
    }
    case DEV_DTMF: {
        if (plen < 2)
            break;
        unsigned int n = p[1];
        if (n > plen - 2)
            n = plen - 2;
        std::string digits(p + 2, p + 2 + n);
        LOG("Giant: DTMF from handset [%s]", digits.c_str());
        if (state == CONNECTED || state == OUTGOING) {
            Json::Value params(Json::objectValue);
            params["uid"] = tsipUid;
            params["digits"] = digits;
            HostInvoke("SendDtmf", params, NULL);
        }
        break;
    }
    case DEV_LIST: {
        // [type][n][m][number: n bytes][name: m bytes]; type 0/2 = number selected / entered on handset
        if (plen < 3)
            break;
        unsigned int type = p[0];
        unsigned int n = p[1];
        if (n > plen - 3)
            n = plen - 3;
        std::string number(p + 3, p + 3 + n);
        LOG("Giant: handset number info, type %u, number [%s]", type, number.c_str());
        if (type == 0 || type == 2)
            selectedNumber = number;
        break;
    }
    case DEV_C5:
        if (state == OUTGOING && plen >= 1 && p[0] == callId)
            gotC5 = true;
        break;
    case DEV_MENU:
        if (customConf.lists)
            status = HandleMenu(p, plen);
        else
            LOG("Giant: list request ignored (lists disabled)");
        break;
    case DEV_OPEN_CONFIRM:
        LOG("Giant: open confirm");
        break;
    case DEV_HOLD:
        LOG("Giant: hold/resume request (payload format unknown, not supported)");
        break;
    case DEV_C7:
    case DEV_CALL_INFO:
    case DEV_QUERY_REPLY:
    case DEV_E8:
    case DEV_E9:
    case DEV_EB:
        break;
    default:
        LOG("Giant: unknown opcode 0x%04X", opcode);
        break;
    }
    return status;
}

namespace {

enum { CONTACT_REC_LEN = 51, LOG_REC_LEN = 57 };
enum { REC_NUMBER_LEN = 33, REC_NAME_LEN = 17 };
enum { STATUS_SKYPEOUT = 7 };   ///< contact status shown for regular phone numbers

void PutField(std::vector<unsigned char> &rec, unsigned int offset, unsigned int len, const std::string &s) {
    for (unsigned int i=0; i<len && i<s.size(); i++)
        rec[offset + i] = static_cast<unsigned char>(s[i]);
}

void PutWord(std::vector<unsigned char> &v, unsigned int value) {
    v.push_back(value & 0xFF);
    v.push_back((value >> 8) & 0xFF);
}

char LowerAscii(char c) {
    return (c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c;
}

bool NameLess(const std::pair<std::string, std::string> &a, const std::pair<std::string, std::string> &b) {
    const std::string &x = a.first, &y = b.first;
    for (unsigned int i=0; i<x.size() && i<y.size(); i++) {
        char cx = LowerAscii(x[i]), cy = LowerAscii(y[i]);
        if (cx != cy)
            return cx < cy;
    }
    return x.size() < y.size();
}

/** \brief Number of entries in requested page (same rules as vendor application) */
unsigned int PageSize(unsigned int start, unsigned int count, unsigned int total) {
    if (start >= total)
        return 0;
    if (count > total - start)
        return total - start;
    return count;
}

}   // namespace

void GiantPhone::LoadContacts(void) {
    unsigned int previousCount = static_cast<unsigned int>(contacts.size());
    contacts.clear();
    Json::Value params(Json::objectValue);
    params["query"] = "";
    params["limit"] = 200;      // tSIP maximum
    Json::Value result;
    int invokeStatus = InvokeList("SearchContacts", params, "contacts", previousCount, result);
    const Json::Value &jc = result["contacts"];
    if (invokeStatus != 0 || !jc.isArray())
        return;
    for (unsigned int i=0; i<jc.size() && i<30; i++) {
        const Json::Value &c = jc[i];
        LOG("Giant:   tSIP contact %u: [%s], %u number(s)", i, c["name"].isString() ? c["name"].asCString() : "?",
            c["numbers"].isArray() ? static_cast<unsigned int>(c["numbers"].size()) : 0u);
    }
    std::vector<std::pair<std::string, std::string> > list;   // name, number
    for (unsigned int i=0; i<jc.size(); i++) {
        const Json::Value &c = jc[i];
        std::string name = c["name"].isString() ? Utf8ToDisplay(c["name"].asString()) : "";
        const Json::Value &numbers = c["numbers"];
        if (!numbers.isArray())
            continue;
        for (unsigned int j=0; j<numbers.size(); j++) {
            if (!numbers[j].isString())
                continue;
            std::string number = NumberFromUri(numbers[j].asString());
            if (number.empty())
                continue;
            list.push_back(std::make_pair(name.empty() ? number : name, number));
        }
    }
    std::stable_sort(list.begin(), list.end(), NameLess);
    for (unsigned int i=0; i<list.size(); i++) {
        Contact c;
        c.name = list[i].first;
        c.number = list[i].second;
        contacts.push_back(c);
    }
    LOG("Giant: %u contact entries loaded", static_cast<unsigned int>(contacts.size()));
}

void GiantPhone::LoadCallLog(unsigned int type) {
    std::vector<LogEntry> &entries = callLogs[type];
    unsigned int previousCount = static_cast<unsigned int>(entries.size());
    entries.clear();
    Json::Value params(Json::objectValue);
    params["limit"] = 200;      // tSIP maximum
    params["filter"] = (type == LOG_MISSED) ? "missed" : ((type == LOG_ANSWERED) ? "incoming" : "outgoing");
    Json::Value result;
    LOG("Giant: loading call log, filter %s", params["filter"].asCString());
    int invokeStatus = InvokeList("GetHistory", params, "entries", previousCount, result);
    const Json::Value &je = result["entries"];
    if (invokeStatus != 0 || !je.isArray())
        return;
    for (unsigned int i=0; i<je.size(); i++) {
        const Json::Value &e = je[i];
        // "incoming" filter in tSIP includes missed calls
        if (type == LOG_ANSWERED && e["missed"].isBool() && e["missed"].asBool())
            continue;
        LogEntry entry;
        entry.number = NumberFromUri(e["uri"].isString() ? e["uri"].asString() : "");
        std::string name;
        const char* nameFields[] = { "contactName", "resolvedName", "peerName" };
        for (unsigned int k=0; k<sizeof(nameFields)/sizeof(nameFields[0]) && name.empty(); k++) {
            if (e[nameFields[k]].isString())
                name = e[nameFields[k]].asString();
        }
        entry.name = name.empty() ? entry.number : Utf8ToDisplay(name);
        unsigned int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
        if (e["timestamp"].isString())
            sscanf(e["timestamp"].asString().c_str(), "%u-%u-%u %u:%u:%u", &year, &month, &day, &hour, &minute, &second);
        entry.month = month;
        entry.day = day;
        entry.hour = hour;
        entry.minute = minute;
        int duration = e["duration"].isConvertibleTo(Json::intValue) ? e["duration"].asInt() : 0;
        entry.duration = duration < 0 ? 0 : (duration > 0xFFFF ? 0xFFFF : duration);
        entries.push_back(entry);
    }
    LOG("Giant: call log type %u: %u entries loaded", type, static_cast<unsigned int>(entries.size()));
}

int GiantPhone::SendMenuReply(unsigned char sub, const std::vector<unsigned char> &data) {
    std::vector<unsigned char> buf;
    buf.push_back(0x20);
    buf.push_back(static_cast<unsigned char>(2 + data.size()));   // number of bytes following this one
    buf.push_back(sub + 1);
    buf.push_back(0);
    buf.insert(buf.end(), data.begin(), data.end());
    return Send(PC_MENU_REPLY, &buf[0], buf.size());
}

int GiantPhone::HandleMenu(const unsigned char *p, unsigned int plen) {
    if (p == NULL || plen < 3 || p[0] != 0x20)
        return 0;
    unsigned char sub = p[2];
    switch (sub) {
    case 0:     // contact list page: [filter][start, LE word][count]
    case 2: {   // jump to first contact with letter: [filter][letter][count]
        if (plen < ((sub == 0) ? 7u : 6u))
            break;
        unsigned char filter = p[3];
        unsigned int start = 0, count;
        if (sub == 0) {
            start = p[4] | (p[5] << 8);
            count = p[6];
        } else {
            count = p[5];
            if (count == 0)
                return 0;   // vendor application does not reply in this case
        }
        if (contacts.empty() || start == 0)
            LoadContacts();
        unsigned int total = contacts.size();
        if (sub == 2) {
            char letter = LowerAscii(static_cast<char>(p[4]));
            start = total ? total - 1 : 0;
            for (unsigned int i=0; i<total; i++) {
                if (!contacts[i].name.empty() && LowerAscii(contacts[i].name[0]) == letter) {
                    start = i;
                    break;
                }
            }
        }
        unsigned int n = PageSize(start, count, total);
        unsigned int recOffset = 4 + ((sub == 0) ? 12 : 14);
        while (n > 0 && recOffset + n * CONTACT_REC_LEN > MAX_MSG_LEN)
            n--;
        LOG("Giant: contacts request: sub %u, filter %u, start %u, count %u -> %u of %u", sub, filter, start, count, n, total);
        std::vector<unsigned char> data;
        data.push_back(filter);
        PutWord(data, total);
        if (sub == 2)
            PutWord(data, start);
        data.push_back(static_cast<unsigned char>(n));
        for (unsigned int i=0; i<n; i++) {
            const Contact &c = contacts[start + i];
            std::vector<unsigned char> rec(CONTACT_REC_LEN, 0);
            PutField(rec, 0, REC_NUMBER_LEN - 1, c.number);
            PutField(rec, REC_NUMBER_LEN, REC_NAME_LEN, c.name);
            rec[REC_NUMBER_LEN + REC_NAME_LEN] = STATUS_SKYPEOUT;
            data.insert(data.end(), rec.begin(), rec.end());
        }
        return SendMenuReply(sub, data);
    }
    case 4: {   // call log page: [type: 0 missed, 1 answered, 2 dialed][start, LE word][count]
        if (plen < 7)
            break;
        unsigned char type = p[3];
        unsigned int start = p[4] | (p[5] << 8);
        unsigned int count = p[6];
        std::vector<unsigned char> data;
        data.push_back(type);
        if (type >= LOG_TYPES) {
            PutWord(data, 0);
            data.push_back(0);
            return SendMenuReply(sub, data);
        }
        if (start == 0 || callLogs[type].empty())
            LoadCallLog(type);
        const std::vector<LogEntry> &entries = callLogs[type];
        unsigned int total = entries.size();
        unsigned int n = PageSize(start, count, total);
        while (n > 0 && 4 + 12 + n * LOG_REC_LEN > MAX_MSG_LEN)
            n--;
        LOG("Giant: call log request: type %u, start %u, count %u -> %u of %u", type, start, count, n, total);
        PutWord(data, total);
        data.push_back(static_cast<unsigned char>(n));
        for (unsigned int i=0; i<n; i++) {
            const LogEntry &e = entries[start + i];
            std::vector<unsigned char> rec(LOG_REC_LEN, 0);
            PutField(rec, 0, REC_NUMBER_LEN - 1, e.number);
            PutField(rec, REC_NUMBER_LEN, REC_NAME_LEN, e.name);
            unsigned int o = REC_NUMBER_LEN + REC_NAME_LEN;
            rec[o++] = STATUS_SKYPEOUT;
            rec[o++] = e.month;
            rec[o++] = e.day;
            rec[o++] = e.hour;
            rec[o++] = e.minute;
            rec[o++] = e.duration & 0xFF;
            rec[o++] = (e.duration >> 8) & 0xFF;
            data.insert(data.end(), rec.begin(), rec.end());
        }
        return SendMenuReply(sub, data);
    }
    case 8: {   // delete call log: [type, 3 = all][index, LE word, 0xFFEE = all]
        if (plen < 4)
            break;
        LOG("Giant: delete call log request (type %u) - tSIP history can't be modified by plugin, ignored", p[3]);
        std::vector<unsigned char> data(1, p[3]);
        return SendMenuReply(sub, data);
    }
    case 10: {  // voicemail list: always empty
        std::vector<unsigned char> data;
        PutWord(data, 0);
        data.push_back(0);
        return SendMenuReply(sub, data);
    }
    default:
        LOG("Giant: unsupported list request, sub %u", sub);
        break;
    }
    return 0;
}

int GiantPhone::HandleCallEvent(const CallEvent &ev) {
    int status = 0;
    if (ev.stream)
        return 0;   // RTP stream (paging), not a call
    if (state == IDLE) {
        if (ev.stateName == "INCOMING" && ev.hasDetails && ev.incoming) {
            callId = AllocCallId();
            tsipUid = ev.uid;
            std::string name = GetDisplayName(ev);
            LOG("Giant: incoming call, tSIP uid %d, showing [%s]", ev.uid, name.c_str());
            /* Vendor application sends only F8D1 (0x16) for incoming call, but the tested handset (GE 28300) then shows
               the number without ringing. customConf.incomingRingMode:
               0 - F8D1 (0x16) only; 1 - F8D1 (0x16) + F8E5 0x22 (handset did not ring);
               2 - F8D1 (0x10) + F8EC (default; makes the handset ring, tested); 3 - F8D1 (0x16) + F8EC (untested) */
            int mode = customConf.incomingRingMode;
            status = SendCallerInfo(callId, mode != 2, name);
            if (status == 0 && mode == 1)
                status = Send(PC_QUERY, static_cast<unsigned char>(0x22));
            if (status == 0 && (mode == 2 || mode == 3))
                status = Send(PC_CALL_CONNECTED_OUT, callId);
            SetState(INCOMING);
        } else if (customConf.notifyOutgoing && ev.hasDetails && !ev.incoming &&
                   (ev.stateName == "OUTGOING" || ev.stateName == "TRYING")) {
            // call started in tSIP (not from handset): tell handset about it (best effort, protocol guessed)
            callId = AllocCallId();
            tsipUid = ev.uid;
            std::string name = GetDisplayName(ev);
            LOG("Giant: outgoing call started in tSIP, uid %d, showing [%s], call ID 0x%02X", ev.uid, name.c_str(), callId);
            status = SendCallerInfo(callId, false, name);
            if (status == 0)
                status = SendConnectedOut();
            SetState(CONNECTED);
        }
        return status;
    }
    if (ev.uid != tsipUid) {
        return 0;   // other (second) call - not handled by handset
    }
    if (ev.stateName == "CLOSED") {
        LOG("Giant: call closed in tSIP");
        status = EndCall(callId);
        SetState(IDLE);
    } else if (state == OUTGOING) {
        // call dialed on handset: when is it "connected" for the handset?
        bool reached = (ev.stateName == "ESTABLISHED") ||
            (customConf.outgoingConnectOn == 1 && (ev.stateName == "RINGING" || ev.stateName == "PROGRESS"));
        if (reached && !connectTrigger) {
            LOG("Giant: tSIP call state %s", ev.stateName.c_str());
            connectTrigger = true;
            connectTriggerTick = GetTickCount();
        }
        status = TryConnectOutgoing();
    } else if (state == INCOMING && ev.stateName == "ESTABLISHED") {
        // answered in tSIP window / auto answer, not on handset
        LOG("Giant: incoming call answered outside handset");
        if (customConf.answeredInTsipConnected) {
            SetState(CONNECTED);
            status = Send(PC_CALL_CONNECTED, callId);
        } else {
            status = EndCall(callId);
            SetState(IDLE);
        }
    }
    return status;
}

int GiantPhone::Poll(void) {
    std::vector<unsigned char> msg;
    bool complete;
    int status = Receive(msg, complete);
    if (status)
        return status;
    if (complete) {
        status = HandleMessage(msg);
        if (status)
            return status;
    }

    CallEvent ev;
    while (PopCallEvent(ev)) {
        status = HandleCallEvent(ev);
        if (status)
            return status;
    }
    status = TryConnectOutgoing();      // C5 / delay may complete after the tSIP event
    if (status)
        return status;

    if (GetTickCount() - lastStatusTick > customConf.statusInterval) {
        status = SendStatus();
        if (status)
            return status;
    }
    if (difftime(time(NULL), lastTimeUpdate) > 5*60) {
        status = SendTime();
        if (status)
            return status;
    }
    return 0;
}

DWORD WINAPI CommThreadProc(LPVOID data) {
    HidDevice hidDevice;
    unsigned int loopCnt = 0;
    std::string lastDiag;

    LOG("Giant: running comm thread, VID:PID = %04X:%04X", customConf.vid, customConf.pid);

    while (connected) {
        if (loopCnt % 40 == 0) {
            int status = HidDevice::E_ERR_NOTFOUND;
            if (customConf.unixHidraw != 2)
                status = hidDevice.Open(customConf.vid, customConf.pid, NULL, NULL, PKT_LEN + 1);
            else
                hidDevice.ClearDiagnostics();
            if (status != 0 && customConf.unixHidraw >= 1)
                status = hidDevice.OpenUnixHidraw(customConf.vid, customConf.pid, customConf.unixHidrawDevice, PKT_LEN + 1);
            if (status == 0) {
                int inLen = 0, outLen = 0, featLen = 0;
                hidDevice.GetReportLengths(inLen, outLen, featLen);
                LOG("Giant: phone connected (%s), report lengths: in %d, out %d, feature %d",
                    hidDevice.GetPath().c_str(), inLen, outLen, featLen);
                if (outLen < PKT_LEN + 1) {
                    LOG("Giant: unexpected output report length, device not supported");
                } else {
                    // events from before connection are not relevant for handset
                    {
                        ScopedLock<Mutex> lock(mutexEvents);
                        events.clear();
                    }
                    GiantPhone phone(hidDevice, inLen, outLen);
                    if (phone.Init() == 0) {
                        while (connected) {
                            if (phone.Poll() != 0)
                                break;
                        }
                    }
                }
                hidDevice.Close();
                LOG("Giant: phone disconnected");
            } else {
                // log enumeration details whenever they change (e.g. Wine/winebus does not expose the device)
                std::string diag = hidDevice.GetDiagnostics();
                if (diag != lastDiag) {
                    lastDiag = diag;
                    LOG("Giant: HID enumeration:\n%s", diag.c_str());
                }
                if (loopCnt % 400 == 0)
                    LOG("Giant: error opening phone: %s", HidDevice::GetErrorDesc(status).c_str());
            }
        } else {
            // not connected - drop events
            ScopedLock<Mutex> lock(mutexEvents);
            events.clear();
        }
        loopCnt++;
        Sleep(50);
    }

    hidDevice.Close();
    exited = true;
    return 0;
}

}   // namespace


void PushCallEvent(const CallEvent &ev) {
    ScopedLock<Mutex> lock(mutexEvents);
    if (events.size() < 100)
        events.push_back(ev);
}

int CommThreadStart(void) {
    if (!exited)
        return 0;
    DWORD dwtid;
    exited = false;
    connected = true;
    threadHandle = CreateThread(NULL, 0, CommThreadProc, NULL, 0, &dwtid);
    if (threadHandle == NULL) {
        connected = false;
        exited = true;
        return -1;
    }
    return 0;
}

int CommThreadStop(void) {
    connected = false;
    if (threadHandle) {
        WaitForSingleObject(threadHandle, INFINITE);
        CloseHandle(threadHandle);
        threadHandle = NULL;
    }
    exited = true;
    return 0;
}
