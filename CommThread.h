#ifndef CommThreadH
#define CommThreadH

#include <string>

/** \brief Call state as reported by tSIP "call_state" event (plugin interface v2), UTF-8 strings */
struct CallEvent
{
    int uid;
    std::string stateName;  ///< "INCOMING", "OUTGOING", "TRYING", "RINGING", "PROGRESS", "ESTABLISHED", "CLOSED", ...
    bool hasDetails;
    bool incoming;
    bool stream;            ///< RTP stream (paging TX), not a call
    std::string peer;       ///< peer URI
    std::string peerName;   ///< SIP display name
    std::string resolvedName;
    CallEvent(void): uid(0), hasDetails(false), incoming(false), stream(false) {}
};

int CommThreadStart(void);
int CommThreadStop(void);

/** \brief Queue tSIP call state event for processing in comm thread (non-blocking) */
void PushCallEvent(const CallEvent &ev);

#endif // CommThreadH
