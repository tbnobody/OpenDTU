// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <ESPAsyncWebServer.h>
#include <TaskSchedulerDeclarations.h>

class WebApiThingSpeakClass {
public:
    void init(AsyncWebServer& server, Scheduler& scheduler);

private:
    void onThingSpeakStatus(AsyncWebServerRequest* request);
    void onThingSpeakAdminGet(AsyncWebServerRequest* request);
    void onThingSpeakAdminPost(AsyncWebServerRequest* request);
};
