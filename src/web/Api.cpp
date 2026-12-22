// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * GeekMagicO - a fork of GeekMagic Open Firmware
 * <https://github.com/Times-Z/GeekMagic-Open-Firmware>
 *
 * Copyright (C) 2026 Times-Z
 * Copyright (C) 2026 GeekMagicO contributors
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <Arduino.h>
#include <Logger.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <Updater.h>
#include <flash_hal.h>

#include "web/Webserver.h"
#include "web/Api.h"
#include "display/DisplayManager.h"
#include "screens/ScreenManager.h"
#include "config/ConfigManager.h"
#include "wireless/WiFiManager.h"
#include "ntp/NTPClient.h"

extern ConfigManager configManager;
extern WiFiManager* wifiManager;
extern NTPClient* ntpClient;

namespace {

bool otaError = false;
bool otaCompleted = false;
bool otaAuthFailed = false;
int otaMode = U_FLASH;
size_t otaSize = 0;
String otaStatus;
volatile bool otaInProgress = false;
volatile bool otaCancelRequested = false;
size_t otaTotal = 0;
int lastOtaPercent = -1;

constexpr int OTA_TEXT_X_OFFSET = 50;
constexpr int OTA_TEXT_Y_OFFSET = 80;
constexpr int OTA_LOADING_Y_OFFSET = 110;
constexpr int WIFI_CONNECT_TIMEOUT_MS = 15000;
constexpr int AP_FLUSH_DELAY_MS = 250;
constexpr int REBOOT_DELAY_MS = 1000;
constexpr int OTA_REBOOT_DELAY_MS = 2000;
constexpr int ROTATION_MIN = 0;
constexpr int ROTATION_MAX = 7;
constexpr uint32_t OTA_SECURITY_SPACE = 0x1000;
constexpr uint32_t OTA_BIN_MASK = 0xFFFFF000;
constexpr int PERCENT_SCALE = 100;
constexpr const char* AUTH_REALM = "GeekMagicO";
constexpr const char* AUTH_FAIL_MESSAGE = "Authentication required";

void otaHandleStart(Webserver* webserver, HTTPUpload& upload, int mode) {
    Logger::info((String("OTA start: ") + upload.filename).c_str(), "API::OTA");

    otaError = false;
    otaCompleted = false;
    otaMode = mode;
    otaSize = 0;
    otaStatus = "";
    otaInProgress = true;
    otaCancelRequested = false;
    otaTotal = static_cast<size_t>(upload.contentLength);
    lastOtaPercent = -1;

    ScreenManager::suspend();
    DisplayManager::clearScreen();
    DisplayManager::drawTextWrapped(OTA_TEXT_X_OFFSET, OTA_TEXT_Y_OFFSET, "Uploading...", 2, LCD_WHITE, LCD_BLACK,
                                    true);
    DisplayManager::drawLoadingBar(0.0F, OTA_LOADING_Y_OFFSET);

    size_t place = 0;
    if (mode == U_FS) {
        // Unmount LittleFS before erasing/writing the filesystem partition, and
        // reserve the true flash partition size rather than fs_info.totalBytes.
        LittleFS.end();
        place = static_cast<size_t>(FS_end - FS_start);
    } else {
        place = static_cast<size_t>(
            (ESP.getFreeSketchSpace() - OTA_SECURITY_SPACE) &  // NOLINT(readability-static-accessed-through-instance)
            OTA_BIN_MASK);
    }

    if (!Update.begin(place, mode)) {
        otaError = true;
        otaStatus = Update.getErrorString();
        Logger::error((String("Update.begin failed: ") + otaStatus).c_str(), "API::OTA");
        if (mode == U_FS) {
            LittleFS.begin();
        }
        ScreenManager::resume();
        return;
    }

    if (webserver->raw().hasArg("md5") && !Update.setMD5(webserver->raw().arg("md5").c_str())) {
        otaError = true;
        otaStatus = "Invalid md5 parameter";
        Logger::error("OTA rejected: invalid md5 parameter", "API::OTA");
        Update.end();
        if (mode == U_FS) {
            LittleFS.begin();
        }
        ScreenManager::resume();
    }
}

void otaHandleWrite(HTTPUpload& upload) {
    if (otaError) {
        return;
    }

    if (otaCancelRequested) {
        Update.end();
        if (otaMode == U_FS) {
            LittleFS.begin();
        }
        otaError = true;
        otaStatus = "Update canceled";
        otaInProgress = false;
        Logger::warn("OTA canceled by user", "API::OTA");

        DisplayManager::drawTextWrapped(OTA_TEXT_X_OFFSET, OTA_TEXT_Y_OFFSET, "Canceled", 2, LCD_WHITE, LCD_BLACK,
                                        true);
        DisplayManager::drawLoadingBar(0.0F, OTA_LOADING_Y_OFFSET);
        ScreenManager::resume();
        return;
    }

    if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
        otaError = true;
        otaStatus = Update.getErrorString();
        Logger::error((String("Write failed: ") + otaStatus).c_str(), "API::OTA");
        Update.end();
        if (otaMode == U_FS) {
            LittleFS.begin();
        }
        ScreenManager::resume();
        return;
    }

    otaSize += upload.currentSize;
    EspClass::wdtFeed();

    if (otaTotal > 0) {
        const float progress = static_cast<float>(otaSize) / static_cast<float>(otaTotal);
        const int percent = static_cast<int>(progress * static_cast<float>(PERCENT_SCALE));
        if (percent != lastOtaPercent) {
            lastOtaPercent = percent;
            DisplayManager::drawLoadingBar(progress, OTA_LOADING_Y_OFFSET);
        }
    }
}

void otaHandleEnd(HTTPUpload& upload, int mode) {
    if (otaError) {
        return;
    }

    if (upload.totalSize == 0) {
        Update.end();
        if (mode == U_FS) {
            LittleFS.begin();
        }
        otaError = true;
        otaStatus = "Empty upload";
        ScreenManager::resume();
        return;
    }

    if (Update.end(true)) {
        if (mode == U_FS) {
            Logger::info("OTA FS update complete, mounting file system...", "API::OTA");
            LittleFS.begin();
        }

        otaCompleted = true;
        otaStatus = String("Update OK (") + String(otaSize) + " bytes)";
        Logger::info(otaStatus.c_str(), "API::OTA");

        DisplayManager::drawLoadingBar(1.0F, OTA_LOADING_Y_OFFSET);
        DisplayManager::drawTextWrapped(OTA_TEXT_X_OFFSET, OTA_TEXT_Y_OFFSET, "Success!", 2, LCD_GREEN, LCD_BLACK,
                                        true);
    } else {
        otaError = true;
        otaStatus = Update.getErrorString();
        if (mode == U_FS) {
            LittleFS.begin();
        }
        ScreenManager::resume();
    }
}

void otaHandleAborted() {
    Update.end();
    if (otaMode == U_FS) {
        LittleFS.begin();
    }
    otaError = true;
    otaCompleted = false;
    otaStatus = "Update aborted";
    otaInProgress = false;
    otaCancelRequested = false;

    DisplayManager::drawTextWrapped(OTA_TEXT_X_OFFSET, OTA_TEXT_Y_OFFSET, "Aborted", 2, LCD_RED, LCD_BLACK, true);
    DisplayManager::drawLoadingBar(0.0F, OTA_LOADING_Y_OFFSET);
    ScreenManager::resume();
}

}  // namespace

/**
 * @brief Register API endpoints for the webserver
 * @param webserver Pointer to the Webserver instance
 *
 * @return void
 */
void registerApiEndpoints(Webserver* webserver) {
    Logger::info("Registering API endpoints", "API");

    // @openapi {get} /wifi/scan version=v1 group=WiFi summary="Scan WiFi networks (async, poll until done)"
    // requiresAuth=true responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/wifi/scan", HTTP_GET, [webserver]() { handleWifiScan(webserver); });

    // @openapi {post} /wifi/connect version=v1 group=WiFi summary="Connect to a WiFi network" requiresAuth=true
    // requestBody=application/json requestBodySchema=ssid:string,password:string
    // example={"ssid":"MyNetwork","password":"password123"}
    // responses=200:application/json,400:application/json,401:application/json
    webserver->raw().on("/api/v1/wifi/connect", HTTP_POST, [webserver]() { handleWifiConnect(webserver); });

    // @openapi {get} /wifi/status version=v1 group=WiFi summary="Get WiFi connection status" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/wifi/status", HTTP_GET, [webserver]() { handleWifiStatus(webserver); });

    // @openapi {post} /ntp/sync version=v1 group=NTP summary="Trigger NTP sync" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/ntp/sync", HTTP_POST, [webserver]() { handleNtpSync(webserver); });

    // @openapi {get} /ntp/status version=v1 group=NTP summary="Get NTP status" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/ntp/status", HTTP_GET, [webserver]() { handleNtpStatus(webserver); });

    // @openapi {get} /ntp/config version=v1 group=NTP summary="Get NTP configuration" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/ntp/config", HTTP_GET, [webserver]() { handleNtpConfigGet(webserver); });

    // @openapi {post} /ntp/config version=v1 group=NTP summary="Set NTP configuration" requiresAuth=true
    // requestBody=application/json requestBodySchema=ntp_server:string example={"ntp_server":"pool.ntp.org"}
    // responses=200:application/json,400:application/json,401:application/json
    webserver->raw().on("/api/v1/ntp/config", HTTP_POST, [webserver]() { handleNtpConfigSet(webserver); });

    // @openapi {get} /display/rotation version=v1 group=Display summary="Get display rotation" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/display/rotation", HTTP_GET, [webserver]() { handleDisplayRotationGet(webserver); });

    // @openapi {post} /display/rotation version=v1 group=Display summary="Set display rotation" requiresAuth=true
    // requestBody=application/json requestBodySchema=rotation:integer example={"rotation":0}
    // responses=200:application/json,400:application/json,401:application/json
    webserver->raw().on("/api/v1/display/rotation", HTTP_POST, [webserver]() { handleDisplayRotationSet(webserver); });

    // @openapi {post} /reboot version=v1 group=System summary="Reboot the device" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/reboot", HTTP_POST, [webserver]() { handleReboot(webserver); });

    // @openapi {post} /ota/fw version=v1 group=OTA summary="Upload firmware (OTA, optional ?md5=<hex>)"
    // requiresAuth=true requestBody=multipart/form-data
    // responses=200:application/json,401:application/json,500:application/json
    webserver->raw().on(
        "/api/v1/ota/fw", HTTP_POST, [webserver]() { handleOtaFinished(webserver); },
        [webserver]() { handleOtaUpload(webserver, U_FLASH); });

    // @openapi {post} /ota/fs version=v1 group=OTA summary="Upload filesystem (OTA, optional ?md5=<hex>)"
    // requiresAuth=true requestBody=multipart/form-data
    // responses=200:application/json,401:application/json,500:application/json
    webserver->raw().on(
        "/api/v1/ota/fs", HTTP_POST, [webserver]() { handleOtaFinished(webserver); },
        [webserver]() { handleOtaUpload(webserver, U_FS); });

    // @openapi {get} /ota/status version=v1 group=OTA summary="Get OTA status" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/ota/status", HTTP_GET, [webserver]() { handleOtaStatus(webserver); });

    // @openapi {post} /ota/cancel version=v1 group=OTA summary="Cancel OTA" requiresAuth=true
    // responses=200:application/json,401:application/json
    webserver->raw().on("/api/v1/ota/cancel", HTTP_POST, [webserver]() { handleOtaCancel(webserver); });
}

/**
 * @brief Whether a browser sent this request from some other site's page
 *
 * Auth is off by default, so without this any page the user has open could
 * change settings or upload firmware. Browsers attach Origin to such requests
 * and scripts cannot forge it; tools like curl send none and are let through.
 */
static auto isCrossOrigin(Webserver* webserver) -> bool {
    const String& origin = webserver->raw().header("Origin");
    if (origin.isEmpty()) {
        return false;
    }

    constexpr const char* SCHEME_END = "://";
    const int schemeEnd = origin.indexOf(SCHEME_END);

    return schemeEnd < 0 || origin.substring(schemeEnd + strlen(SCHEME_END)) != webserver->raw().hostHeader();
}

/**
 * @brief Check whether the request is allowed through
 *
 * @param webserver Pointer to the Webserver instance
 *
 * @return true if the request may proceed
 */
auto checkAuth(Webserver* webserver) -> bool {
    if (isCrossOrigin(webserver)) {
        return false;
    }

    if (!configManager.isWebAuthEnabled()) {
        return true;
    }

    const char* user = configManager.getWebUser();
    String pass = configManager.getWebPassword();

    if (pass.length() == 0) {
        Logger::warn("Web auth enabled but no password set, allowing request", "API");
        return true;
    }

    return webserver->raw().authenticate(user, pass.c_str());
}

/**
 * @brief Enforce auth and challenge the client if it fails
 * @param webserver Pointer to the Webserver instance
 *
 * @return true if the request may proceed
 */
auto requireAuth(Webserver* webserver) -> bool {
    if (checkAuth(webserver)) {
        return true;
    }

    if (isCrossOrigin(webserver)) {
        sendStatus(webserver, HTTP_CODE_FORBIDDEN, "error", "Cross-site request refused");
        return false;
    }

    webserver->raw().requestAuthentication(BASIC_AUTH, AUTH_REALM, AUTH_FAIL_MESSAGE);

    Logger::warn(("Unauthorized request from " + webserver->raw().client().remoteIP().toString()).c_str(), "API");

    return false;
}

/**
 * @brief OTA status endpoint
 */
void handleOtaStatus(Webserver* webserver) {
    if (!requireAuth(webserver)) {
        return;
    }

    JsonDocument doc;
    doc["inProgress"] = otaInProgress;
    doc["bytesWritten"] = otaSize;
    doc["totalBytes"] = otaTotal;
    doc["error"] = otaError;
    doc["message"] = otaStatus;

    sendJson(webserver, HTTP_CODE_OK, doc);
}

/**
 * @brief OTA cancel endpoint
 */
void handleOtaCancel(Webserver* webserver) {
    if (!requireAuth(webserver)) {
        return;
    }

    otaCancelRequested = true;
    otaStatus = "Cancel requested";

    sendStatus(webserver, HTTP_CODE_OK, "cancelling", "Cancel request received");
}

/**
 * @brief Reboot endpoint
 */
void handleReboot(Webserver* webserver) {
    if (!requireAuth(webserver)) {
        return;
    }

    sendStatus(webserver, HTTP_CODE_OK, "rebooting", "Rebooting...");

    delay(REBOOT_DELAY_MS);
    EspClass::restart();
}

/**
 * @brief Manual NTP sync trigger endpoint
 */
void handleNtpSync(Webserver* webserver) {
    if (!requireAuth(webserver)) {
        return;
    }

    if (ntpClient == nullptr) {
        sendStatus(webserver, HTTP_CODE_INTERNAL_ERROR, "error", "NTP client not initialized");
        return;
    }

    const bool syncOk = ntpClient->syncNow();
    JsonDocument doc;
    doc["status"] = syncOk ? "ok" : "error";
    doc["lastStatus"] = ntpClient->lastStatus();
    doc["lastSyncTime"] = static_cast<uint32_t>(ntpClient->lastSyncTime());

    sendJson(webserver, HTTP_CODE_OK, doc);
}

/**
 * @brief Return NTP status
 */
void handleNtpStatus(Webserver* webserver) {
    if (!requireAuth(webserver)) {
        return;
    }

    if (ntpClient == nullptr) {
        sendStatus(webserver, HTTP_CODE_INTERNAL_ERROR, "error", "NTP client not initialized");
        return;
    }

    JsonDocument doc;
    doc["lastOk"] = ntpClient->lastSyncOk();
    doc["lastStatus"] = ntpClient->lastStatus();
    doc["lastSyncTime"] = static_cast<uint32_t>(ntpClient->lastSyncTime());

    sendJson(webserver, HTTP_CODE_OK, doc);
}

/**
 * @brief Get NTP configuration
 */
void handleNtpConfigGet(Webserver* webserver) {
    if (!requireAuth(webserver)) {
        return;
    }

    JsonDocument doc;
    doc["ntp_server"] = configManager.getNtpServer();
    sendJson(webserver, HTTP_CODE_OK, doc);
}

/**
 * @brief Set NTP configuration
 */
void handleNtpConfigSet(Webserver* webserver) {
    if (!requireAuth(webserver)) {
        return;
    }

    JsonDocument ddoc;
    if (!readJsonBody(webserver, ddoc)) {
        return;
    }

    const char* server = ddoc["ntp_server"] | "";
    if (strlen(server) == 0) {
        sendStatus(webserver, HTTP_CODE_BAD_REQUEST, "error", "ntp_server missing");
        return;
    }

    configManager.setNtpServer(server);
    if (!configManager.save()) {
        sendStatus(webserver, HTTP_CODE_INTERNAL_ERROR, "error", "Failed to save config");
        return;
    }

    if (ntpClient != nullptr) {
        ntpClient->syncNow();
    }

    JsonDocument doc;
    doc["status"] = "ok";
    doc["ntp_server"] = server;
    sendJson(webserver, HTTP_CODE_OK, doc);
}

/**
 * @brief Get display rotation configuration
 */
void handleDisplayRotationGet(Webserver* webserver) {
    if (!requireAuth(webserver)) {
        return;
    }

    JsonDocument doc;
    doc["rotation"] = configManager.getLCDRotationSafe();
    sendJson(webserver, HTTP_CODE_OK, doc);
}

/**
 * @brief Set display rotation configuration
 */
void handleDisplayRotationSet(Webserver* webserver) {
    if (!requireAuth(webserver)) {
        return;
    }

    JsonDocument ddoc;
    if (!readJsonBody(webserver, ddoc)) {
        return;
    }

    if (!ddoc["rotation"].is<int>()) {
        sendStatus(webserver, HTTP_CODE_BAD_REQUEST, "error", "Invalid JSON or missing rotation");
        return;
    }

    const int rotation = ddoc["rotation"].as<int>();
    if (rotation < ROTATION_MIN || rotation > ROTATION_MAX) {
        sendStatus(webserver, HTTP_CODE_BAD_REQUEST, "error", "rotation must be between 0 and 7");
        return;
    }

    const auto newRotation = static_cast<uint8_t>(rotation);
    configManager.setLCDRotation(newRotation);

    if (!configManager.save()) {
        sendStatus(webserver, HTTP_CODE_INTERNAL_ERROR, "error", "Failed to save config");
        return;
    }

    DisplayManager::setRotation(newRotation, "");
    ScreenManager::settingsChanged();

    JsonDocument doc;
    doc["status"] = "ok";
    doc["rotation"] = newRotation;
    sendJson(webserver, HTTP_CODE_OK, doc);

    Logger::info(("Display rotation updated to " + String(newRotation)).c_str(), "API");
}

/**
 * @brief Handle OTA upload
 * @param webserver Pointer to the Webserver instance
 * @param mode Update mode U_FLASH or U_FS
 *
 * @return void
 */
void handleOtaUpload(Webserver* webserver, int mode) {
    HTTPUpload& upload = webserver->raw().upload();

    if (upload.status == UPLOAD_FILE_START) {
        otaAuthFailed = !checkAuth(webserver);
        if (otaAuthFailed) {
            otaError = true;
            otaCompleted = false;
            otaStatus = "Unauthorized";
            return;
        }
    }

    if (otaAuthFailed) {
        return;
    }

    switch (upload.status) {
        case UPLOAD_FILE_START:
            webserver->setBusy(true);
            otaHandleStart(webserver, upload, mode);
            break;
        case UPLOAD_FILE_WRITE:
            otaHandleWrite(upload);
            break;
        case UPLOAD_FILE_END:
            otaHandleEnd(upload, mode);
            webserver->setBusy(false);
            break;
        case UPLOAD_FILE_ABORTED:
            otaHandleAborted();
            webserver->setBusy(false);
            break;
        default:
            break;
    }
}

/**
 * @brief Handle OTA finished
 */
void handleOtaFinished(Webserver* webserver) {
    otaAuthFailed = false;
    if (!requireAuth(webserver)) {
        return;
    }

    const bool failed = otaError || !otaCompleted || Update.hasError();

    JsonDocument doc;
    doc["status"] = failed ? "error" : "ok";
    doc["message"] = failed ? (otaStatus.isEmpty() ? String("OTA update failed") : otaStatus) : otaStatus;

    otaInProgress = false;
    otaCancelRequested = false;

    sendJson(webserver, failed ? HTTP_CODE_INTERNAL_ERROR : HTTP_CODE_OK, doc);

    if (!failed) {
        delay(OTA_REBOOT_DELAY_MS);
        EspClass::restart();
    }
}

/**
 * @brief Handle WiFi scan
 */
void handleWifiScan(Webserver* webserver) {
    if (!requireAuth(webserver)) {
        return;
    }

    JsonDocument doc;
    JsonArray networks = doc["networks"].to<JsonArray>();

    if (wifiManager == nullptr) {
        doc["status"] = "error";
        sendJson(webserver, HTTP_CODE_OK, doc);
        return;
    }

    if (WiFiManager::scanInProgress()) {
        doc["status"] = "scanning";
        sendJson(webserver, HTTP_CODE_OK, doc);
        return;
    }

    const int8_t found = WiFiManager::collectScanResults(networks);

    if (found < 0) {
        WiFiManager::startScan();
        doc["status"] = "scanning";
    } else {
        doc["status"] = "done";
        doc["count"] = found;
    }

    sendJson(webserver, HTTP_CODE_OK, doc);
}

/**
 * @brief Handle WiFi connect request
 */
void handleWifiConnect(Webserver* webserver) {
    if (!requireAuth(webserver)) {
        return;
    }

    JsonDocument doc;
    if (!readJsonBody(webserver, doc)) {
        return;
    }

    const char* ssid = doc["ssid"] | "";
    const char* password = doc["password"] | "";

    if (strlen(ssid) == 0) {
        sendStatus(webserver, HTTP_CODE_BAD_REQUEST, "error", "missing ssid");
        return;
    }

    if (wifiManager == nullptr) {
        sendStatus(webserver, HTTP_CODE_INTERNAL_ERROR, "error", "WiFi unavailable");
        return;
    }

    // In AP setup mode, switching to WIFI_STA drops the AP radio before a
    // post-connect response could ever reach the browser. Acknowledge first,
    // let the TCP reply flush, then connect and show the new IP on screen.
    if (wifiManager->isApMode()) {
        JsonDocument resp;
        resp["status"] = "connecting";
        resp["ssid"] = ssid;
        resp["message"] = "Connecting to WiFi... check the device screen for the new IP.";
        sendJson(webserver, HTTP_CODE_OK, resp);

        delay(AP_FLUSH_DELAY_MS);
        EspClass::wdtFeed();

        if (wifiManager->connectToNetwork(ssid, password, WIFI_CONNECT_TIMEOUT_MS)) {
            configManager.setWiFi(ssid, password);
            configManager.save();
        }
        return;
    }

    const bool connectOk = wifiManager->connectToNetwork(ssid, password, WIFI_CONNECT_TIMEOUT_MS);

    JsonDocument resp;
    resp["status"] = connectOk ? "connected" : "error";
    resp["ssid"] = ssid;

    if (connectOk) {
        const String ipStr = wifiManager->getIP().toString();
        resp["ip"] = ipStr;
        resp["message"] = String("Connected — IP ") + ipStr;
        configManager.setWiFi(ssid, password);
        configManager.save();
    } else {
        resp["message"] = "Failed to connect to WiFi";
    }

    sendJson(webserver, HTTP_CODE_OK, resp);
}

/**
 * @brief WiFi status
 */
void handleWifiStatus(Webserver* webserver) {
    if (!requireAuth(webserver)) {
        return;
    }

    JsonDocument resp;
    const bool connected = (wifiManager != nullptr) && WiFiManager::isConnected();
    const bool apMode = (wifiManager != nullptr) && wifiManager->isApMode();

    resp["connected"] = connected;
    resp["ap_mode"] = apMode;
    resp["ssid"] = connected ? WiFiManager::getConnectedSSID() : "";
    resp["ip"] = (wifiManager != nullptr) ? wifiManager->getIP().toString() : "";
    resp["rssi"] = connected ? static_cast<int>(WiFi.RSSI()) : 0;

    sendJson(webserver, HTTP_CODE_OK, resp);
}

/**
 * @brief Serialize a document and send it as a JSON response
 */
void sendJson(Webserver* webserver, int code, const JsonDocument& doc) {
    String out;
    serializeJson(doc, out);

    webserver->raw().send(code, "application/json", out);
}

/**
 * @brief Send a short {status, message} response
 */
void sendStatus(Webserver* webserver, int code, const char* status, const char* message) {
    JsonDocument doc;
    doc["status"] = status;

    if (message != nullptr) {
        doc["message"] = message;
    }

    sendJson(webserver, code, doc);
}

/**
 * @brief Parse the request body as JSON, replying with 400 on failure
 */
auto readJsonBody(Webserver* webserver, JsonDocument& doc) -> bool {
    if (!webserver->raw().hasArg("plain") || webserver->raw().arg("plain").length() == 0) {
        sendStatus(webserver, HTTP_CODE_BAD_REQUEST, "error", "Missing JSON body");
        return false;
    }

    const DeserializationError error = deserializeJson(doc, webserver->raw().arg("plain"));
    if (error) {
        sendStatus(webserver, HTTP_CODE_BAD_REQUEST, "error", "Invalid JSON");
        return false;
    }

    return true;
}
