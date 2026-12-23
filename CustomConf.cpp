#include "CustomConf.h"
#include <json/json.h>

CustomConf customConf;

CustomConf::CustomConf(void):
    vid(0x0FD1),
    pid(0x0004),
    userStatus(1),
    logPackets(false),
    statusInterval(2000),
    statusBit1(false),
    statusBit0(false),
    sendVersion(true),
    notifyOutgoing(true),
    outgoingConnectEC(true),
    incomingRingMode(2),
    answeredInTsipConnected(true),
    outgoingConnectDelay(0),
    statusOverride(-1),
    outgoingConnectOn(2),
    remoteEndMode(0),
    unixHidraw(0),
    unixHidrawDevice(""),
    nameEncoding(0),
    lists(true)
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
    jv["statusBit1"] = statusBit1;
    jv["statusBit0"] = statusBit0;
    jv["sendVersion"] = sendVersion;
    jv["notifyOutgoing"] = notifyOutgoing;
    jv["outgoingConnectEC"] = outgoingConnectEC;
    jv["incomingRingMode"] = incomingRingMode;
    jv["answeredInTsipConnected"] = answeredInTsipConnected;
    jv["outgoingConnectDelay"] = outgoingConnectDelay;
    jv["statusOverride"] = statusOverride;
    jv["outgoingConnectOn"] = outgoingConnectOn;
    jv["remoteEndMode"] = remoteEndMode;
    jv["unixHidraw"] = unixHidraw;
    jv["unixHidrawDevice"] = unixHidrawDevice;
    jv["nameEncoding"] = nameEncoding;
    jv["lists"] = lists;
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
    jv.getBool("statusBit1", statusBit1);
    jv.getBool("statusBit0", statusBit0);
    jv.getBool("sendVersion", sendVersion);
    jv.getBool("notifyOutgoing", notifyOutgoing);
    jv.getBool("outgoingConnectEC", outgoingConnectEC);
    jv.getInt("incomingRingMode", incomingRingMode);
    if (incomingRingMode < 0 || incomingRingMode > 3)
        incomingRingMode = 2;
    jv.getBool("answeredInTsipConnected", answeredInTsipConnected);
    jv.getUInt("outgoingConnectDelay", outgoingConnectDelay);
    if (outgoingConnectDelay > 60000)
        outgoingConnectDelay = 60000;
    jv.getInt("statusOverride", statusOverride);
    if (statusOverride < -1 || statusOverride > 255)
        statusOverride = -1;
    jv.getInt("outgoingConnectOn", outgoingConnectOn);
    if (outgoingConnectOn < 0 || outgoingConnectOn > 2)
        outgoingConnectOn = 2;
    jv.getInt("remoteEndMode", remoteEndMode);
    if (remoteEndMode < 0 || remoteEndMode > 2)
        remoteEndMode = 0;
    jv.getInt("unixHidraw", unixHidraw);
    if (unixHidraw < 0 || unixHidraw > 2)
        unixHidraw = 0;
    jv.getString("unixHidrawDevice", unixHidrawDevice);
    jv.getInt("nameEncoding", nameEncoding);
    if (nameEncoding < 0 || nameEncoding > 2)
        nameEncoding = 0;
    jv.getBool("lists", lists);
}
