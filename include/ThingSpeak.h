// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "Configuration.h"
#include <TaskSchedulerDeclarations.h>
#include <atomic>
#include <ctime>

#define THINGSPEAK_QUEUE_SIZE 10

// Minimum distance between two updates of the same ThingSpeak channel.
// ThingSpeak (free plan) accepts one update per channel every 15 seconds.
#define THINGSPEAK_CHANNEL_SPACING_MS 16000U

enum class ThingSpeakError : uint8_t {
    None = 0,
    NoNetwork,
    LowMemory,
    InvalidUrl,
    ConnectFailed,
    Timeout,
    HttpError,
    Rejected,
    TaskFailed,
};

struct ThingSpeakStatus {
    uint32_t SuccessCount;
    uint32_t ErrorCount;
    uint32_t DroppedCount;
    int16_t LastHttpCode;
    ThingSpeakError LastError;
    bool WaitingForData; // last collection found no new inverter data (e.g. night)
    uint32_t LastUploadMillis[THINGSPEAK_MAX_CHANNELS]; // 0 = never
    uint32_t LastEntryId[THINGSPEAK_MAX_CHANNELS];
};

class ThingSpeakClass {
public:
    void init(Scheduler& scheduler);

    const ThingSpeakStatus& getStatus() const { return _status; }
    uint8_t getQueueCount() const { return _queueCount; }
    bool isUploadRunning() const { return _job != nullptr; }

private:
    // One buffered update of one ThingSpeak channel. Values are kept as
    // numbers and only formatted when sending, to keep the entry small.
    struct Entry {
        uint32_t Seq;
        time_t CreatedAt; // 0 = time unknown, ThingSpeak uses receive time
        float Values[THINGSPEAK_FIELD_COUNT];
        uint8_t Digits[THINGSPEAK_FIELD_COUNT];
        uint8_t FieldMask; // bit n set = field n+1 contains a value
        uint8_t Channel;
        uint8_t Attempts;
    };

    // Everything the upload task needs. Allocated per upload and freed
    // as soon as the result has been evaluated.
    struct Job {
        char Url[THINGSPEAK_MAX_URL_STRLEN + 1];
        char ApiKey[THINGSPEAK_MAX_APIKEY_STRLEN + 1];
        Entry Data;
        int16_t HttpCode;
        uint32_t EntryId;
        ThingSpeakError Error;
        std::atomic<bool> Done;
    };

    void loop();
    void collect();
    void enqueue(const Entry& entry);
    void popFront();
    void startNextUpload();
    void processFinishedJob();
    void setError(ThingSpeakError error);

    static void uploadTask(void* param);
    static void performUpload(Job& job);

    Task _loopTask;

    Entry _queue[THINGSPEAK_QUEUE_SIZE];
    uint8_t _queueHead = 0;
    uint8_t _queueCount = 0;
    uint32_t _nextSeq = 1;

    // getLastUpdate() of the inverter data last used per field, to send only new data
    uint32_t _fieldLastUpdate[THINGSPEAK_MAX_CHANNELS][THINGSPEAK_FIELD_COUNT] = {};
    uint32_t _lastSendMillis[THINGSPEAK_MAX_CHANNELS] = {};
    uint32_t _lastCollectMillis = 0;
    bool _collectedOnce = false;
    uint32_t _retryAfterMillis = 0;

    Job* _job = nullptr;
    ThingSpeakStatus _status = {};
};

extern ThingSpeakClass ThingSpeak;
