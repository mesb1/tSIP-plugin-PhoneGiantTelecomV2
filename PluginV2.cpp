/** \file
    \brief tSIP plugin interface v2 glue for Giant Telecom USB DECT phone (GE 28300 / 1878)
*/

#include "..\tSIP\tSIP\phone\tSIP_plugin_v2.h"
#include "HostApi.h"
#include "CommThread.h"
#include "CustomConf.h"
#include "Log.h"
#include "Utils.h"
#include <windows.h>
#include <string>
#include <fstream>
#include <json/json.h>

namespace {

const struct TSIP_HOST_API *host = NULL;
bool started = false;

const char metadata[] =
    "{\"name\":\"Giant Telecom USB DECT phone\","
    "\"version\":\"0.2\","
    "\"description\":\"GE 28300 / 1878 SKYLINK 2-in-1 Phone (USB 0FD1:0004), experimental\"}";

std::string GetConfigPath(void) {
    std::string path = Utils::GetDllPath();
    if (path == "")
        return "";
    return Utils::ReplaceFileExtension(path, ".cfg");
}

void LoadConfig(void) {
    std::string path = GetConfigPath();
    if (path == "")
        return;
    std::ifstream ifs(path.c_str());
    if (!ifs.good()) {
        // first run - write defaults so that user can find and edit them
        Json::Value root;
        customConf.toJson(root["customConf"]);
        Json::StyledWriter writer;
        std::ofstream ofs(path.c_str());
        ofs << writer.write(root);
        return;
    }
    std::string text((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    Json::Value root;
    Json::Reader reader;
    if (reader.parse(text, root) && root.isObject()) {
        customConf.fromJson(root["customConf"]);
    }
}

std::string GetString(const Json::Value &jv, const char *name) {
    const Json::Value &v = jv[name];
    return v.isString() ? v.asString() : std::string();
}

}   // namespace


/** Used by Log.cpp */
void Log(char* txt) {
    if (host && TSIP_HOST_HAS(host, Log) && host->Log)
        host->Log(host->cookie, txt);
}

int HostInvoke(const char *method, const Json::Value &params, Json::Value *result) {
    if (host == NULL || !TSIP_HOST_HAS(host, Invoke) || host->Invoke == NULL)
        return TSIP_ERR_NOT_AVAILABLE;
    Json::FastWriter writer;
    std::string json = writer.write(params);
    char *res = NULL;
    int status = host->Invoke(host->cookie, method, json.c_str(), &res);
    if (res) {
        if (result) {
            Json::Reader reader;
            if (!reader.parse(res, *result))
                *result = Json::Value();
        }
        if (status != TSIP_OK)
            LOG("Giant: Invoke %s failed (%d): %s", method, status, res);
        host->Free(host->cookie, res);
    } else if (status != TSIP_OK) {
        LOG("Giant: Invoke %s failed (%d)", method, status);
    }
    return status;
}


namespace {

const char* TSIP_V2_CALL GetMetadata(void) {
    return metadata;
}

int TSIP_V2_CALL Start(void) {
    if (started)
        return TSIP_OK;
    LoadConfig();
    CommThreadStart();
    started = true;
    return TSIP_OK;
}

int TSIP_V2_CALL Stop(void) {
    if (!started)
        return TSIP_OK;
    CommThreadStop();
    started = false;
    return TSIP_OK;
}

void TSIP_V2_CALL Shutdown(void) {
    Stop();
    host = NULL;
}

void TSIP_V2_CALL OnEvent(const char *type, const char *json) {
    if (type == NULL || json == NULL || strcmp(type, "call_state") != 0)
        return;
    Json::Value jv;
    Json::Reader reader;
    if (!reader.parse(json, jv) || !jv.isObject())
        return;
    CallEvent ev;
    ev.uid = jv["uid"].isInt() ? jv["uid"].asInt() : (jv["uid"].isUInt() ? (int)jv["uid"].asUInt() : 0);
    ev.stateName = GetString(jv, "stateName");
    if (ev.stateName.empty() && jv["state"].isInt()) {
        // fallback: numeric state (enum ua_state_e in tSIP)
        static const char* const names[] = { "CLOSED", "INCOMING", "OUTGOING", "TRYING", "RINGING", "PROGRESS", "ESTABLISHED" };
        int st = jv["state"].asInt();
        if (st >= 0 && st < (int)(sizeof(names)/sizeof(names[0])))
            ev.stateName = names[st];
    }
    ev.hasDetails = jv.isMember("incoming");
    ev.incoming = jv["incoming"].isBool() ? jv["incoming"].asBool() : (jv["incoming"].isInt() && jv["incoming"].asInt() != 0);
    ev.stream = jv["stream"].isBool() && jv["stream"].asBool();
    ev.peer = GetString(jv, "peer");
    ev.peerName = GetString(jv, "peerName");
    ev.resolvedName = GetString(jv, "resolvedName");
    PushCallEvent(ev);
}

void TSIP_V2_CALL ShowSettings(void *parentHwnd) {
    std::string msg = "Settings: edit customConf section in\n" + GetConfigPath() +
        "\n(see README.md for the list of fields) and restart the plugin.";
    MessageBox((HWND)parentHwnd, msg.c_str(), "Giant Telecom USB DECT phone", MB_ICONINFORMATION);
}

}   // namespace


/** Enable plugin by default when found in "phone" directory for the first time */
extern "C" __declspec(dllexport) int TSIP_V2_CALL tSipPluginAutoload(void) {
    return 1;
}

extern "C" __declspec(dllexport) int TSIP_V2_CALL tSipPluginInit(const struct TSIP_HOST_API *hostApi, struct TSIP_PLUGIN_API *plugin) {
    if (hostApi == NULL || plugin == NULL)
        return TSIP_ERR_INVALID_ARG;
    if (!TSIP_HOST_HAS(hostApi, Invoke) || !TSIP_HOST_HAS(hostApi, Free))
        return TSIP_ERR_NOT_AVAILABLE;
    host = hostApi;
    if (TSIP_PLUGIN_HAS(plugin, GetMetadata))
        plugin->GetMetadata = GetMetadata;
    if (TSIP_PLUGIN_HAS(plugin, Start))
        plugin->Start = Start;
    if (TSIP_PLUGIN_HAS(plugin, Stop))
        plugin->Stop = Stop;
    if (TSIP_PLUGIN_HAS(plugin, Shutdown))
        plugin->Shutdown = Shutdown;
    if (TSIP_PLUGIN_HAS(plugin, OnEvent))
        plugin->OnEvent = OnEvent;
    if (TSIP_PLUGIN_HAS(plugin, ShowSettings))
        plugin->ShowSettings = ShowSettings;
    return TSIP_OK;
}

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved) {
    return TRUE;
}
