#include "center/ipc_protocol.h"

namespace dotisle::center {

std::string encodeIpcRequest(std::string_view command, const json::Value& value) {
    json::Object req;
    req["version"] = json::Value(1);
    req["command"] = json::Value(command);
    req["value"] = value;
    return json::stringify(json::Value(std::move(req)), false) + "\n";
}

std::string encodeSettingUpdateRequest(std::string_view key, const json::Value& value) {
    json::Object payload;
    payload["key"] = json::Value(key);
    payload["value"] = value;
    return encodeIpcRequest("update", json::Value(std::move(payload)));
}

IpcReply decodeIpcReply(std::string_view line) {
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
        line.remove_suffix(1);
    }
    IpcReply reply;
    std::string err;
    auto parsed = json::parse(line, &err);
    if (!parsed || !parsed->isObject()) {
        reply.ok = false;
        reply.message = err.empty() ? "invalid IPC JSON reply" : err;
        return reply;
    }
    reply.payload = parsed->asObject();
    if (const auto* s = parsed->find("success"); s && s->isBool()) {
        reply.ok = s->asBool();
    }
    if (const auto* m = parsed->find("message"); m && m->isString()) {
        reply.message = m->asString();
    } else if (const auto* e = parsed->find("error"); e && e->isString()) {
        reply.message = e->asString();
    }
    return reply;
}

IslandSnapshot parseStateSnapshot(std::string_view line) {
    IslandSnapshot snap;
    const auto reply = decodeIpcReply(line);
    if (!reply.ok) {
        snap.connected = false;
        snap.errorMessage = reply.message.empty() ? "灵动岛状态获取失败" : reply.message;
        return snap;
    }
    snap.connected = true;
    const json::Value root(reply.payload);
    if (const auto* v = root.find("version"); v && v->isString()) snap.version = v->asString();
    if (const auto* v = root.find("renderer"); v && v->isString()) snap.renderer = v->asString();
    if (const auto* v = root.find("processId"); v && v->isNumber()) {
        snap.processId = static_cast<uint32_t>(v->asNumber());
    }
    if (const auto* v = root.find("dataDirectory"); v && v->isString()) snap.dataDirectory = v->asString();
    if (const auto* v = root.find("islandVisible"); v && v->isBool()) snap.islandVisible = v->asBool();
    if (const auto* v = root.find("expanded"); v && v->isBool()) snap.expanded = v->asBool();
    if (const auto* v = root.find("foregroundFullscreen"); v && v->isBool()) snap.foregroundFullscreen = v->asBool();
    if (const auto* v = root.find("mediaMode"); v && v->isString()) snap.mediaMode = v->asString();
    if (const auto* v = root.find("isPlaying"); v && v->isBool()) snap.isPlaying = v->asBool();
    if (const auto* v = root.find("title"); v && v->isString()) snap.title = v->asString();
    if (const auto* v = root.find("artist"); v && v->isString()) snap.artist = v->asString();
    if (const auto* v = root.find("currentLine"); v && v->isString()) snap.currentLine = v->asString();
    if (const auto* v = root.find("position"); v && v->isNumber()) snap.positionSec = v->asNumber();
    if (const auto* v = root.find("duration"); v && v->isNumber()) snap.durationSec = v->asNumber();

    if (const auto* s = root.find("settings"); s && s->isObject()) {
        snap.hasSettings = true;
        snap.rawSettings = s->asObject();
        snap.settings.applyFromJson(snap.rawSettings);
    }
    return snap;
}

} // namespace dotisle::center
