#ifndef CustomConfH
#define CustomConfH

namespace Json
{
    class Value;
}

struct CustomConf
{
    /** USB VID/PID, default: GE 28300 / 1878 "2-in-1 Phone" (Thomson Inc.) 0FD1:0004 */
    unsigned int vid;
    unsigned int pid;
    /** Status reported to handset in F8D7 (Skype user status code):
        0 = offline, 1 = online, 2 = SkypeMe, 3 = away, 4 = N/A, 5 = DND, 6 = invisible */
    unsigned int userStatus;
    /** Log every received / sent message (protocol debugging) */
    bool logPackets;
    /** Interval of status (F8D7) refresh [ms] */
    unsigned int statusInterval;

    CustomConf(void);
    void toJson(Json::Value &jv) const;
    void fromJson(const Json::Value &jv);
};

extern CustomConf customConf;

#endif // CustomConfH
