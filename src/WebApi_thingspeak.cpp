// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Copyright (C) 2026 OpenDTUIoTConnect contributors
 */
#include "WebApi_thingspeak.h"
#include "Configuration.h"
#include "NetworkSettings.h"
#include "ThingSpeak.h"
#include "WebApi.h"
#include "WebApi_errors.h"
#include "defaults.h"
#include "helper.h"
#include <AsyncJson.h>
#include <HoymilesUtils.h>
#include <parser/StatisticsParser.h>

namespace {

// Measurement values that may be mapped to a ThingSpeak field, per channel type
bool isAllowedField(const uint8_t type, const uint8_t field)
{
    switch (type) {
    case TYPE_AC:
        return field == FLD_PAC || field == FLD_UAC || field == FLD_IAC || field == FLD_F || field == FLD_PF;
    case TYPE_DC:
        return field == FLD_PDC || field == FLD_UDC || field == FLD_IDC || field == FLD_YD || field == FLD_YT || field == FLD_IRR;
    case TYPE_INV:
        return field == FLD_YD || field == FLD_YT || field == FLD_PDC || field == FLD_T || field == FLD_EFF;
    default:
        return false;
    }
}

bool isValidApiKey(const String& key)
{
    if (key.length() != THINGSPEAK_MAX_APIKEY_STRLEN) {
        return false;
    }
    for (const char c : key) {
        if (!isUpperCase(c) && !isDigit(c)) {
            return false;
        }
    }
    return true;
}

} // namespace

void WebApiThingSpeakClass::init(AsyncWebServer& server, Scheduler& scheduler)
{
    using std::placeholders::_1;

    server.on("/api/thingspeak/status", HTTP_GET, static_cast<ArRequestHandlerFunction>(std::bind(&WebApiThingSpeakClass::onThingSpeakStatus, this, _1)));
    server.on("/api/thingspeak/config", HTTP_GET, static_cast<ArRequestHandlerFunction>(std::bind(&WebApiThingSpeakClass::onThingSpeakAdminGet, this, _1)));
    server.on("/api/thingspeak/config", HTTP_POST, static_cast<ArRequestHandlerFunction>(std::bind(&WebApiThingSpeakClass::onThingSpeakAdminPost, this, _1)));
}

void WebApiThingSpeakClass::onThingSpeakStatus(AsyncWebServerRequest* request)
{
    if (!WebApi.checkCredentialsReadonly(request)) {
        return;
    }

    AsyncJsonResponse* response = new AsyncJsonResponse();
    auto& root = response->getRoot();
    const auto& config = Configuration.get().ThingSpeak;
    const auto& status = ThingSpeak.getStatus();
    const uint32_t now = millis();

    root["enabled"] = config.Enabled;
    root["network_connected"] = NetworkSettings.isConnected();
    root["upload_running"] = ThingSpeak.isUploadRunning();
    root["waiting_for_data"] = status.WaitingForData;
    root["queue_count"] = ThingSpeak.getQueueCount();
    root["queue_size"] = THINGSPEAK_QUEUE_SIZE;
    root["success_count"] = status.SuccessCount;
    root["error_count"] = status.ErrorCount;
    root["dropped_count"] = status.DroppedCount;
    root["last_error"] = static_cast<uint8_t>(status.LastError);
    root["last_http_code"] = status.LastHttpCode;

    JsonArray channels = root["channels"].to<JsonArray>();
    for (uint8_t c = 0; c < THINGSPEAK_MAX_CHANNELS; c++) {
        JsonObject channel = channels.add<JsonObject>();
        channel["enabled"] = config.Channels[c].Enabled;
        // Seconds since the last successful upload, -1 = never
        channel["last_upload"] = status.LastUploadMillis[c] == 0 ? -1 : static_cast<int32_t>((now - status.LastUploadMillis[c]) / 1000);
        channel["last_entry_id"] = status.LastEntryId[c];
    }

    WebApi.sendJsonResponse(request, response, __FUNCTION__, __LINE__);
}

void WebApiThingSpeakClass::onThingSpeakAdminGet(AsyncWebServerRequest* request)
{
    if (!WebApi.checkCredentials(request)) {
        return;
    }

    AsyncJsonResponse* response = new AsyncJsonResponse();
    auto& root = response->getRoot();
    const CONFIG_T& config = Configuration.get();

    root["enabled"] = config.ThingSpeak.Enabled;
    root["url"] = config.ThingSpeak.Url;
    root["interval"] = config.ThingSpeak.Interval;
    root["min_interval"] = THINGSPEAK_MIN_INTERVAL;

    JsonArray channels = root["channels"].to<JsonArray>();
    for (uint8_t c = 0; c < THINGSPEAK_MAX_CHANNELS; c++) {
        const auto& chCfg = config.ThingSpeak.Channels[c];
        JsonObject channel = channels.add<JsonObject>();
        channel["enabled"] = chCfg.Enabled;
        channel["write_api_key"] = chCfg.WriteApiKey;

        JsonArray fields = channel["fields"].to<JsonArray>();
        for (uint8_t f = 0; f < THINGSPEAK_FIELD_COUNT; f++) {
            const auto& fCfg = chCfg.Fields[f];
            JsonObject field = fields.add<JsonObject>();
            field["serial"] = fCfg.Serial > 0 ? HoymilesUtils::formatSerial(fCfg.Serial) : String("");
            field["type"] = fCfg.Type;
            field["channel"] = fCfg.Channel;
            field["field"] = fCfg.Field;
        }
    }

    WebApi.sendJsonResponse(request, response, __FUNCTION__, __LINE__);
}

void WebApiThingSpeakClass::onThingSpeakAdminPost(AsyncWebServerRequest* request)
{
    if (!WebApi.checkCredentials(request)) {
        return;
    }

    AsyncJsonResponse* response = new AsyncJsonResponse();
    JsonDocument root;
    if (!WebApi.parseRequestData(request, response, root)) {
        return;
    }

    auto& retMsg = response->getRoot();

    // Structural check: all values present with the expected types
    bool structureOk = root["enabled"].is<bool>()
        && root["url"].is<String>()
        && root["interval"].is<uint32_t>()
        && root["channels"].is<JsonArray>()
        && root["channels"].size() == THINGSPEAK_MAX_CHANNELS;

    for (uint8_t c = 0; structureOk && c < THINGSPEAK_MAX_CHANNELS; c++) {
        JsonObject channel = root["channels"][c];
        structureOk = channel["enabled"].is<bool>()
            && channel["write_api_key"].is<String>()
            && channel["fields"].is<JsonArray>()
            && channel["fields"].size() == THINGSPEAK_FIELD_COUNT;

        for (uint8_t f = 0; structureOk && f < THINGSPEAK_FIELD_COUNT; f++) {
            JsonObject field = channel["fields"][f];
            structureOk = field["serial"].is<String>()
                && field["type"].is<uint8_t>()
                && field["channel"].is<uint8_t>()
                && field["field"].is<uint8_t>();
        }
    }

    if (!structureOk) {
        retMsg["message"] = "Values are missing!";
        retMsg["code"] = WebApiError::GenericValueMissing;
        WebApi.sendJsonResponse(request, response, __FUNCTION__, __LINE__);
        return;
    }

    // Plausibility checks. Only enforced when the upload is enabled, so a
    // half-finished configuration can still be stored while disabled.
    if (root["enabled"].as<bool>()) {
        const String url = root["url"].as<String>();
        if (url.length() == 0 || url.length() > THINGSPEAK_MAX_URL_STRLEN) {
            retMsg["message"] = "Server URL must between 1 and " STR_EXTRACT(THINGSPEAK_MAX_URL_STRLEN) " characters long!";
            retMsg["code"] = WebApiError::ThingSpeakUrlLength;
            retMsg["param"]["max"] = THINGSPEAK_MAX_URL_STRLEN;
            WebApi.sendJsonResponse(request, response, __FUNCTION__, __LINE__);
            return;
        }

        if (!url.startsWith("http://") && !url.startsWith("https://")) {
            retMsg["message"] = "Server URL must start with http:// or https://!";
            retMsg["code"] = WebApiError::ThingSpeakUrlInvalid;
            WebApi.sendJsonResponse(request, response, __FUNCTION__, __LINE__);
            return;
        }

        if (root["interval"].as<uint32_t>() < THINGSPEAK_MIN_INTERVAL) {
            retMsg["message"] = "Interval must be at least " STR_EXTRACT(THINGSPEAK_MIN_INTERVAL) " seconds!";
            retMsg["code"] = WebApiError::ThingSpeakIntervalInvalid;
            retMsg["param"]["min"] = THINGSPEAK_MIN_INTERVAL;
            WebApi.sendJsonResponse(request, response, __FUNCTION__, __LINE__);
            return;
        }

        for (uint8_t c = 0; c < THINGSPEAK_MAX_CHANNELS; c++) {
            JsonObject channel = root["channels"][c];
            if (!channel["enabled"].as<bool>()) {
                continue;
            }

            if (!isValidApiKey(channel["write_api_key"].as<String>())) {
                retMsg["message"] = "Write API Key must consist of exactly " STR_EXTRACT(THINGSPEAK_MAX_APIKEY_STRLEN) " characters (A-Z, 0-9)!";
                retMsg["code"] = WebApiError::ThingSpeakApiKeyInvalid;
                retMsg["param"]["channel"] = c + 1;
                retMsg["param"]["len"] = THINGSPEAK_MAX_APIKEY_STRLEN;
                WebApi.sendJsonResponse(request, response, __FUNCTION__, __LINE__);
                return;
            }
        }
    }

    // Field mapping is always validated, invalid values must never be stored
    for (uint8_t c = 0; c < THINGSPEAK_MAX_CHANNELS; c++) {
        for (uint8_t f = 0; f < THINGSPEAK_FIELD_COUNT; f++) {
            JsonObject field = root["channels"][c]["fields"][f];
            if (field["serial"].as<String>().length() == 0) {
                continue;
            }

            const uint8_t type = field["type"].as<uint8_t>();
            const uint8_t chan = field["channel"].as<uint8_t>();
            const bool channelOk = (type == TYPE_DC) ? chan < INV_MAX_CHAN_COUNT : chan == CH0;

            if (!channelOk || !isAllowedField(type, field["field"].as<uint8_t>())) {
                retMsg["message"] = "Invalid field mapping!";
                retMsg["code"] = WebApiError::ThingSpeakFieldInvalid;
                retMsg["param"]["channel"] = c + 1;
                retMsg["param"]["field"] = f + 1;
                WebApi.sendJsonResponse(request, response, __FUNCTION__, __LINE__);
                return;
            }
        }
    }

    {
        auto guard = Configuration.getWriteGuard();
        auto& config = guard.getConfig();

        config.ThingSpeak.Enabled = root["enabled"].as<bool>();
        strlcpy(config.ThingSpeak.Url, root["url"].as<String>().c_str(), sizeof(config.ThingSpeak.Url));
        config.ThingSpeak.Interval = root["interval"].as<uint32_t>();

        for (uint8_t c = 0; c < THINGSPEAK_MAX_CHANNELS; c++) {
            JsonObject channel = root["channels"][c];
            auto& chCfg = config.ThingSpeak.Channels[c];
            chCfg.Enabled = channel["enabled"].as<bool>();
            strlcpy(chCfg.WriteApiKey, channel["write_api_key"].as<String>().c_str(), sizeof(chCfg.WriteApiKey));

            for (uint8_t f = 0; f < THINGSPEAK_FIELD_COUNT; f++) {
                JsonObject field = channel["fields"][f];
                auto& fCfg = chCfg.Fields[f];
                fCfg.Serial = strtoull(field["serial"].as<String>().c_str(), nullptr, 16);
                fCfg.Type = field["type"].as<uint8_t>();
                fCfg.Channel = field["channel"].as<uint8_t>();
                fCfg.Field = field["field"].as<uint8_t>();
            }
        }
    }

    WebApi.writeConfig(retMsg);

    WebApi.sendJsonResponse(request, response, __FUNCTION__, __LINE__);
}
