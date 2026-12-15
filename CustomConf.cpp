#include "CustomConf.h"
#include <json/json.h>

CustomConf customConf;

CustomConf::CustomConf(void):
    vid(0x0FD1),
    pid(0x0004),
    userStatus(1),
    logPackets(true),
    statusInterval(5000)
{
}

void CustomConf::toJson(Json::Value &jv) const
{
    jv = Json::Value(Json::objectValue);
    jv["vid"] = vid;
    jv["pid"] = pid;
    jv["userStatus"] = userStatus;
    jv["logPackets"] = logPackets;
    jv["statusInterval"] = statusInterval;
}

void CustomConf::fromJson(const Json::Value &jv)
{
    if (jv.type() != Json::objectValue)
        return;
    jv.getUInt("vid", vid);
    jv.getUInt("pid", pid);
    unsigned int tmp = userStatus;
    jv.getUInt("userStatus", tmp);
    if (tmp <= 6)
        userStatus = tmp;
    jv.getBool("logPackets", logPackets);
    jv.getUInt("statusInterval", statusInterval);
    if (statusInterval < 1000)
        statusInterval = 1000;
}
