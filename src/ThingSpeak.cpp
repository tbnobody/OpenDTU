// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Copyright (C) 2026 OpenDTUIoTConnect contributors
 */
#include "ThingSpeak.h"
#include "NetworkSettings.h"
#include "defaults.h"
#include <Hoymiles.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
#include <memory>

#undef TAG
static const char* TAG = "thingspeak";

ThingSpeakClass ThingSpeak;

namespace {

constexpr uint32_t UPLOAD_TASK_STACK = 8192;
constexpr uint32_t RETRY_DELAY_NETWORK_MS = 60 * 1000; // connection problems
constexpr uint32_t RETRY_DELAY_REJECTED_MS = 20 * 1000; // HTTP error / rejected
constexpr uint32_t RETRY_DELAY_LOWMEM_MS = 30 * 1000;
constexpr uint8_t MAX_ATTEMPTS_REJECTED = 3;
constexpr uint32_t IO_TIMEOUT_S = 10;

// TLS needs one large contiguous block (record buffer) plus some smaller ones
constexpr uint32_t MIN_FREE_HEAP_TLS = 50000;
constexpr uint32_t MIN_MAX_ALLOC_TLS = 24000;

// Any time before 2024 means NTP has not synchronized yet
constexpr time_t MIN_VALID_TIME = 1704067200;

struct ParsedUrl {
    bool Secure;
    char Host[THINGSPEAK_MAX_URL_STRLEN + 1];
    uint16_t Port;
    char Path[THINGSPEAK_MAX_URL_STRLEN + 1]; // without trailing slash, may be empty
};

bool parseUrl(const char* url, ParsedUrl& out)
{
    const char* p;
    if (strncmp(url, "https://", 8) == 0) {
        out.Secure = true;
        out.Port = 443;
        p = url + 8;
    } else if (strncmp(url, "http://", 7) == 0) {
        out.Secure = false;
        out.Port = 80;
        p = url + 7;
    } else {
        return false;
    }

    const size_t hostLen = strcspn(p, ":/");
    if (hostLen == 0 || hostLen >= sizeof(out.Host)) {
        return false;
    }
    memcpy(out.Host, p, hostLen);
    out.Host[hostLen] = '\0';
    p += hostLen;

    if (*p == ':') {
        char* end;
        const unsigned long port = strtoul(p + 1, &end, 10);
        if (port == 0 || port > 65535) {
            return false;
        }
        out.Port = static_cast<uint16_t>(port);
        p = end;
    }

    strlcpy(out.Path, p, sizeof(out.Path));
    size_t len = strlen(out.Path);
    while (len > 0 && out.Path[len - 1] == '/') {
        out.Path[--len] = '\0';
    }
    return true;
}

// Reads one line (without CR/LF) into buf. Returns false on timeout/close.
bool readLine(Client& client, char* buf, size_t size)
{
    const size_t len = client.readBytesUntil('\n', buf, size - 1);
    buf[len] = '\0';
    if (len > 0 && buf[len - 1] == '\r') {
        buf[len - 1] = '\0';
    }
    return len > 0 || client.connected();
}

} // namespace

void ThingSpeakClass::init(Scheduler& scheduler)
{
    scheduler.addTask(_loopTask);
    _loopTask.setCallback(std::bind(&ThingSpeakClass::loop, this));
    _loopTask.setIterations(TASK_FOREVER);
    _loopTask.setInterval(1 * TASK_SECOND);
    _loopTask.enable();
}

void ThingSpeakClass::loop()
{
    processFinishedJob();

    const auto& config = Configuration.get().ThingSpeak;
    if (!config.Enabled) {
        // Drop buffered data when disabled, it would be outdated anyway
        _queueCount = 0;
        _collectedOnce = false;
        return;
    }

    const uint32_t now = millis();
    if (!_collectedOnce || now - _lastCollectMillis >= config.Interval * 1000UL) {
        _lastCollectMillis = now;
        _collectedOnce = true;
        collect();
    }

    startNextUpload();
}

void ThingSpeakClass::collect()
{
    const auto& config = Configuration.get().ThingSpeak;
    bool anyData = false;

    for (uint8_t c = 0; c < THINGSPEAK_MAX_CHANNELS; c++) {
        const auto& chCfg = config.Channels[c];
        if (!chCfg.Enabled) {
            continue;
        }

        Entry entry = {};
        entry.Channel = c;

        for (uint8_t f = 0; f < THINGSPEAK_FIELD_COUNT; f++) {
            const auto& fCfg = chCfg.Fields[f];
            if (fCfg.Serial == 0) {
                continue;
            }

            auto inv = Hoymiles.getInverterBySerial(fCfg.Serial);
            if (inv == nullptr || !inv->isReachable()) {
                continue;
            }

            // Only data that was really received since the last upload.
            // At night polling is disabled or the inverter does not answer,
            // so getLastUpdate() stays unchanged and nothing is sent.
            // Zeroing runtime data only touches the internal timestamp.
            auto stats = inv->Statistics();
            const uint32_t lastUpdate = stats->getLastUpdate();
            if (lastUpdate == 0 || lastUpdate == _fieldLastUpdate[c][f]) {
                continue;
            }

            const auto type = static_cast<ChannelType_t>(fCfg.Type);
            const auto channel = static_cast<ChannelNum_t>(fCfg.Channel);
            const auto field = static_cast<FieldId_t>(fCfg.Field);
            if (!stats->hasChannelFieldValue(type, channel, field)) {
                continue;
            }

            entry.Values[f] = stats->getChannelFieldValue(type, channel, field);
            entry.Digits[f] = stats->getChannelFieldDigits(type, channel, field);
            entry.FieldMask |= (1 << f);
            _fieldLastUpdate[c][f] = lastUpdate;
        }

        if (entry.FieldMask == 0) {
            continue;
        }

        const time_t now = time(nullptr);
        entry.CreatedAt = now >= MIN_VALID_TIME ? now : 0;
        enqueue(entry);
        anyData = true;
    }

    _status.WaitingForData = !anyData;
}

void ThingSpeakClass::enqueue(const Entry& entry)
{
    if (_queueCount == THINGSPEAK_QUEUE_SIZE) {
        // Buffer full (e.g. long internet outage): drop the oldest value
        ESP_LOGW(TAG, "Buffer full, dropping oldest value");
        popFront();
        _status.DroppedCount++;
    }

    const uint8_t pos = (_queueHead + _queueCount) % THINGSPEAK_QUEUE_SIZE;
    _queue[pos] = entry;
    _queue[pos].Seq = _nextSeq++;
    _queueCount++;
}

void ThingSpeakClass::popFront()
{
    if (_queueCount == 0) {
        return;
    }
    _queueHead = (_queueHead + 1) % THINGSPEAK_QUEUE_SIZE;
    _queueCount--;
}

void ThingSpeakClass::setError(const ThingSpeakError error)
{
    _status.LastError = error;
    _status.ErrorCount++;
}

void ThingSpeakClass::startNextUpload()
{
    if (_job != nullptr || _queueCount == 0) {
        return;
    }

    const uint32_t now = millis();
    if (static_cast<int32_t>(now - _retryAfterMillis) < 0) {
        return;
    }

    if (!NetworkSettings.isConnected()) {
        // Keep the data buffered until the network is back
        _status.LastError = ThingSpeakError::NoNetwork;
        return;
    }

    const auto& config = Configuration.get().ThingSpeak;
    const Entry& entry = _queue[_queueHead];
    const auto& chCfg = config.Channels[entry.Channel];

    if (!chCfg.Enabled) {
        popFront(); // channel was disabled in the meantime
        return;
    }

    if (_lastSendMillis[entry.Channel] != 0 && now - _lastSendMillis[entry.Channel] < THINGSPEAK_CHANNEL_SPACING_MS) {
        return;
    }

    const bool secure = strncmp(config.Url, "https://", 8) == 0;
    if (secure && (ESP.getFreeHeap() < MIN_FREE_HEAP_TLS || ESP.getMaxAllocHeap() < MIN_MAX_ALLOC_TLS)) {
        ESP_LOGW(TAG, "Not enough memory for TLS (free %" PRIu32 ", max block %" PRIu32 ")", ESP.getFreeHeap(), ESP.getMaxAllocHeap());
        setError(ThingSpeakError::LowMemory);
        _retryAfterMillis = now + RETRY_DELAY_LOWMEM_MS;
        return;
    }

    _job = new (std::nothrow) Job();
    if (_job == nullptr) {
        setError(ThingSpeakError::LowMemory);
        _retryAfterMillis = now + RETRY_DELAY_LOWMEM_MS;
        return;
    }

    strlcpy(_job->Url, config.Url, sizeof(_job->Url));
    strlcpy(_job->ApiKey, chCfg.WriteApiKey, sizeof(_job->ApiKey));
    _job->Data = entry;
    _job->Done = false;

    _lastSendMillis[entry.Channel] = now;

    if (xTaskCreate(uploadTask, "thingspeak", UPLOAD_TASK_STACK, _job, 1, nullptr) != pdPASS) {
        ESP_LOGE(TAG, "Could not create upload task");
        delete _job;
        _job = nullptr;
        setError(ThingSpeakError::TaskFailed);
        _retryAfterMillis = now + RETRY_DELAY_LOWMEM_MS;
    }
}

void ThingSpeakClass::processFinishedJob()
{
    if (_job == nullptr || !_job->Done) {
        return;
    }

    const uint32_t now = millis();
    const uint8_t channel = _job->Data.Channel;
    // The entry may have been dropped meanwhile because the buffer was full
    const bool isFront = _queueCount > 0 && _queue[_queueHead].Seq == _job->Data.Seq;

    _status.LastHttpCode = _job->HttpCode;

    switch (_job->Error) {
    case ThingSpeakError::None:
        ESP_LOGI(TAG, "Channel %u: upload ok, entry %" PRIu32, channel + 1, _job->EntryId);
        _status.LastError = ThingSpeakError::None;
        _status.SuccessCount++;
        _status.LastUploadMillis[channel] = now;
        _status.LastEntryId[channel] = _job->EntryId;
        if (isFront) {
            popFront();
        }
        break;

    case ThingSpeakError::HttpError:
    case ThingSpeakError::Rejected:
        // Server answered but did not accept the data (wrong key, rate limit, ...).
        // Retry a few times, then drop the value so the buffer cannot get stuck.
        ESP_LOGW(TAG, "Channel %u: upload rejected (HTTP %d)", channel + 1, _job->HttpCode);
        setError(_job->Error);
        if (isFront && ++_queue[_queueHead].Attempts >= MAX_ATTEMPTS_REJECTED) {
            popFront();
            _status.DroppedCount++;
        }
        _retryAfterMillis = now + RETRY_DELAY_REJECTED_MS;
        break;

    default:
        // Connection problems: keep the value buffered and retry later
        ESP_LOGW(TAG, "Channel %u: upload failed (error %u)", channel + 1, static_cast<uint8_t>(_job->Error));
        setError(_job->Error);
        _retryAfterMillis = now + RETRY_DELAY_NETWORK_MS;
        break;
    }

    delete _job;
    _job = nullptr;
}

void ThingSpeakClass::uploadTask(void* param)
{
    auto* job = static_cast<Job*>(param);
    performUpload(*job);
    job->Done = true;
    vTaskDelete(nullptr);
}

void ThingSpeakClass::performUpload(Job& job)
{
    job.Error = ThingSpeakError::None;
    job.HttpCode = 0;
    job.EntryId = 0;

    ParsedUrl url;
    if (!parseUrl(job.Url, url)) {
        job.Error = ThingSpeakError::InvalidUrl;
        return;
    }

    // Request body: api_key=...&field1=...&created_at=...
    char body[320];
    size_t len = 0;
    auto append = [&](const char* fmt, auto... args) {
        if (len < sizeof(body)) {
            len += snprintf(body + len, sizeof(body) - len, fmt, args...);
        }
    };

    append("api_key=%s", job.ApiKey);
    for (uint8_t f = 0; f < THINGSPEAK_FIELD_COUNT; f++) {
        if (job.Data.FieldMask & (1 << f)) {
            append("&field%u=%.*f", f + 1, static_cast<int>(job.Data.Digits[f]), static_cast<double>(job.Data.Values[f]));
        }
    }
    if (job.Data.CreatedAt != 0) {
        struct tm t;
        gmtime_r(&job.Data.CreatedAt, &t);
        append("&created_at=%04d-%02d-%02dT%02d%%3A%02d%%3A%02dZ",
            t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
    }
    if (len >= sizeof(body)) {
        // Implausible values, never send a truncated request
        job.Error = ThingSpeakError::Rejected;
        return;
    }

    // The client and all its buffers (incl. TLS) are released when this function returns
    std::unique_ptr<WiFiClient> client;
    if (url.Secure) {
        auto secureClient = new (std::nothrow) WiFiClientSecure();
        if (secureClient != nullptr) {
            secureClient->setCACert(THINGSPEAK_ROOT_CA_CERT);
            secureClient->setHandshakeTimeout(IO_TIMEOUT_S);
        }
        client.reset(secureClient);
    } else {
        client.reset(new (std::nothrow) WiFiClient());
    }
    if (client == nullptr) {
        job.Error = ThingSpeakError::LowMemory;
        return;
    }
    client->setTimeout(IO_TIMEOUT_S);

    if (!client->connect(url.Host, url.Port)) {
        job.Error = ThingSpeakError::ConnectFailed;
        return;
    }

    // HTTP/1.0: the server answers without chunked encoding and closes the connection
    char header[THINGSPEAK_MAX_URL_STRLEN * 2 + 160];
    snprintf(header, sizeof(header),
        "POST %s/update HTTP/1.0\r\n"
        "Host: %s\r\n"
        "Content-Type: application/x-www-form-urlencoded\r\n"
        "Content-Length: %u\r\n"
        "\r\n",
        url.Path, url.Host, static_cast<unsigned>(len));

    client->print(header);
    client->print(body);

    char line[128];
    if (!readLine(*client, line, sizeof(line)) || sscanf(line, "HTTP/%*s %hd", &job.HttpCode) != 1) {
        job.Error = ThingSpeakError::Timeout;
        client->stop();
        return;
    }

    // Skip response headers
    while (readLine(*client, line, sizeof(line)) && line[0] != '\0') { }

    // Body: ID of the created entry, "0" if ThingSpeak did not accept the update
    readLine(*client, line, sizeof(line));
    client->stop();

    if (job.HttpCode != 200) {
        job.Error = ThingSpeakError::HttpError;
        return;
    }

    job.EntryId = strtoul(line, nullptr, 10);
    if (job.EntryId == 0) {
        job.Error = ThingSpeakError::Rejected;
    }
}
