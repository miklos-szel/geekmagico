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
#include <ESP8266WiFi.h>
#include <ArduinoJson.h>
#include <Logger.h>
#include <Updater.h>
#include <LittleFS.h>
#include <flash_hal.h>
#include <new>

#include "boot/RescueMode.h"
#include "project_version.h"
#include "config/ConfigManager.h"
#include "display/Backlight.h"
#include "display/DisplayManager.h"
#include "web/Webserver.h"

extern ConfigManager configManager;

bool RescueMode::_active = false;

// RTC memory layout: 4-byte aligned struct stored at user RTC offset 0
// ESP8266 RTC user memory starts at offset 64 (256 bytes user area = 64 uint32_t slots)
static constexpr uint32_t RTC_MAGIC = 0x524D4246;  // "RMBF" – Rescue Mode Boot Flag
static constexpr int RTC_OFFSET = 0;               // First user-accessible RTC slot (byte offset)

struct RtcBootData {
    uint32_t magic;
    uint32_t crashCount;
};

static_assert(sizeof(RtcBootData) % 4 == 0, "RTC data must be 4-byte aligned");

extern const char* AP_SSID;
extern const char* AP_PASSWORD;
static constexpr uint16_t RESCUE_PORT = 80;

static constexpr int16_t DBG_PADDING = 5;
static constexpr int16_t DBG_Y_START = 5;
static constexpr int16_t DBG_LINE_HEIGHT = 16;
static constexpr uint8_t DBG_FONT_SIZE = 1;
static constexpr size_t LOG_BUF_SIZE = 96;
static constexpr int RESCUE_AP_DELAY_MS = 100;
static constexpr int REBOOT_DELAY_MS = 500;
static constexpr uint32_t FLASH_KB_DIV = 1024;
static constexpr uint32_t OTA_OFFSET = 0x1000;
static constexpr uint32_t OTA_MASK = 0xFFFFF000;
static constexpr uint8_t RESCUE_BACKLIGHT_PERCENT = 80;

static Webserver* rescueWebserver = nullptr;

// Self-contained recovery page held in flash (0 bytes DRAM, no LittleFS needed)
// so a sealed board with no serial bridge can always be recovered from any browser.
// NOLINTBEGIN(modernize-avoid-c-arrays)
static const char RESCUE_HTML[] PROGMEM =
    "<!doctype html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>GeekMagicO Rescue</title>"
    "<style>body{font-family:sans-serif;max-width:520px;margin:1.5rem auto;padding:0 1rem;background:#16181a;color:#eee}"
    "h1{color:#f55;margin-bottom:.25rem}section{background:#22252a;padding:1rem;border-radius:8px;margin:1rem 0}"
    "button,input{font-size:1rem;margin:.35rem 0}button{padding:.5rem 1rem;border:0;border-radius:6px;background:#2b7de9;color:#fff;cursor:pointer}"
    "button.warn{background:#c93b3b}pre{background:#111;padding:.75rem;border-radius:6px;overflow:auto;font-size:.85rem}</style>"
    "</head><body><h1>GeekMagicO Rescue Mode</h1><p>No-wire recovery interface.</p>"
    "<section><h3>Status</h3><pre id='st'>Loading...</pre></section>"
    "<section><h3>1. Flash Firmware (firmware.bin)</h3>"
    "<form id='fw'><input type='file' name='firmware' accept='.bin' required><br><button type='submit'>Upload Firmware</button></form></section>"
    "<section><h3>2. Flash Filesystem (littlefs.bin)</h3>"
    "<form id='fs'><input type='file' name='firmware' accept='.bin' required><br><button type='submit'>Upload LittleFS</button></form></section>"
    "<section><h3>3. Actions</h3>"
    "<button class='warn' onclick='act(\"/api/v1/rescue/factory-reset\")'>Factory Reset</button> "
    "<button onclick='act(\"/api/v1/rescue/reboot\")'>Reboot</button>"
    "<p id='msg'></p></section>"
    "<script>"
    "const st=document.getElementById('st'),msg=document.getElementById('msg');"
    "fetch('/api/v1/rescue/status').then(r=>r.json()).then(d=>st.textContent=JSON.stringify(d,null,2)).catch(e=>st.textContent=e);"
    "function act(u){if(!confirm('Proceed with '+u+'?'))return;msg.textContent='Working...';"
    "fetch(u,{method:'POST'}).then(r=>r.json()).then(d=>msg.textContent=d.message||d.status).catch(e=>msg.textContent=e);}"
    "function bind(id,url){document.getElementById(id).onsubmit=async e=>{e.preventDefault();"
    "const fd=new FormData(e.target);msg.textContent='Uploading... do not unplug.';"
    "try{const r=await fetch(url,{method:'POST',body:fd});const d=await r.json();msg.textContent=(r.ok?'OK: ':'ERR: ')+(d.message||d.status);}"
    "catch(err){msg.textContent='Upload finished or connection closed: '+err;}};}"
    "bind('fw','/api/v1/rescue/ota');bind('fs','/api/v1/rescue/ota?target=fs');"
    "</script></body></html>";
// NOLINTEND(modernize-avoid-c-arrays)

// Rescue OTA failure state. A failure at any stage has to survive until the response
// handler runs, because Update.hasError() alone does not cover an aborted upload or a
// rejected md5 -- and reporting success for a partial flash bricks a board that has no
// USB-to-serial bridge. Reset at UPLOAD_FILE_START so a retry starts clean.
static bool rescueOtaFailed = false;
static bool rescueOtaCompleted = false;
static int rescueOtaMode = U_FLASH;
static String rescueOtaError;

/**
 * @brief Read boot data from RTC memory
 * @param data Reference to RtcBootData struct to fill
 *
 * @return true if read was successful, false on error
 */
static auto readRtcBoot(RtcBootData& data) -> bool {
    return ESP.rtcUserMemoryRead(  // NOLINT(readability-static-accessed-through-instance)
        RTC_OFFSET, reinterpret_cast<uint32_t*>(&data), sizeof(data));
}

/**
 * @brief Write boot data to RTC memory
 * @param data Reference to RtcBootData struct to write
 *
 * @return true if write was successful, false on error
 */
static auto writeRtcBoot(const RtcBootData& data) -> bool {
    return ESP.rtcUserMemoryWrite(RTC_OFFSET,  // NOLINT(readability-static-accessed-through-instance)
                                  const_cast<uint32_t*>(reinterpret_cast<const uint32_t*>(&data)), sizeof(data));
}

/**
 * @brief Inspect RTC memory and increment crash counter.
 *        Returns true if boot loop is detected.
 */
auto RescueMode::checkBootLoop() -> bool {
    RtcBootData data{};

    // Inspect and increment RTC memory first so even an EEPROM fault cannot
    // prevent three rapid resets from reaching Rescue Mode.
    bool readOk = readRtcBoot(data);
    std::array<char, LOG_BUF_SIZE> logBuf{};
    snprintf(logBuf.data(), logBuf.size(), "RTC read ok=%s magic=0x%08X crashCount=%u", readOk ? "true" : "false",
             data.magic, data.crashCount);
    Logger::info(logBuf.data(), "RescueMode");

    if (!readOk || data.magic != RTC_MAGIC) {
        data.magic = RTC_MAGIC;
        data.crashCount = 1;
        writeRtcBoot(data);

        Logger::info("RTC initialized, crashCount=1", "RescueMode");
    } else {
        data.crashCount++;
        writeRtcBoot(data);

        snprintf(logBuf.data(), logBuf.size(), "Crash counter incremented to %u (threshold=%u)", data.crashCount,
                 BOOT_LOOP_THRESHOLD);
        Logger::info(logBuf.data(), "RescueMode");
    }

    if (data.crashCount >= BOOT_LOOP_THRESHOLD) {
        _active = true;
        Logger::warn("Boot loop detected (RTC), entering rescue mode", "RescueMode");

        return true;
    }

    String persistentStr = configManager.secure.get("rescue_persistent_crash_count", "0");
    auto persistentCount = static_cast<uint32_t>(persistentStr.toInt());

    persistentCount++;
    bool putOk = configManager.secure.put("rescue_persistent_crash_count", String(persistentCount).c_str());
    if (!putOk) {
        Logger::warn("Failed to persist rescue_persistent_crash_count", "RescueMode");
    } else {
        Logger::info((String("Persistent boot counter incremented to ") + String(persistentCount)).c_str(),
                     "RescueMode");
    }

    configManager.secure.put("rescue_last_boot_clean", "0");

    if (persistentCount >= BOOT_LOOP_THRESHOLD) {
        _active = true;
        Logger::warn("Boot loop detected (persistent counter), entering rescue mode", "RescueMode");

        return true;
    }

    return false;
}

/**
 * @brief Called once the device has been running stably for BOOT_STABLE_MS.
 *        Resets the crash counter so the device won't enter rescue mode next reboot.
 */
auto RescueMode::markBootStable() -> void {
    RtcBootData data{};
    data.magic = RTC_MAGIC;
    data.crashCount = 0;
    writeRtcBoot(data);

    configManager.secure.put("rescue_persistent_crash_count", "0");
    configManager.secure.put("rescue_last_boot_clean", "1");

    Logger::info("Boot stable, crash counter reset (RTC + persistent)", "RescueMode");
}

/**
 * @brief Check if rescue mode is active
 *
 * @return true if rescue mode is active, false otherwise
 */
auto RescueMode::isActive() -> bool { return _active; }

/**
 * @brief Start rescue mode: AP + debug screen + minimal API (no auth)
 */
auto RescueMode::run() -> void {
    _active = true;

    // Bring up the AP and recovery server BEFORE touching the display so a
    // display fault can never make Rescue Mode unreachable. Keep SDK flash
    // untouched so saved STA credentials survive rescue sessions.
    WiFi.persistent(false);  // NOLINT(readability-static-accessed-through-instance)
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_SSID, AP_PASSWORD);
    delay(RESCUE_AP_DELAY_MS);

    IPAddress rescueApIp = WiFi.softAPIP();
    Logger::warn((String("Rescue AP started, IP: ") + rescueApIp.toString()).c_str(), "RescueMode");

    rescueWebserver = new (std::nothrow) Webserver(RESCUE_PORT);
    if (rescueWebserver != nullptr) {
        rescueWebserver->begin();
        registerRescueApi();
    } else {
        Logger::error("Failed to allocate rescue webserver", "RescueMode");
    }

    DisplayManager::begin();
    // Never let a saved brightness=0 setting hide the Rescue Mode screen.
    Backlight::setBrightness(RESCUE_BACKLIGHT_PERCENT);
    drawDebugScreen();

    Logger::info("Rescue mode ready", "RescueMode");
}

/**
 * @brief Rescue mode main loop – handles web requests only
 */
auto RescueMode::loop() -> void {
    if (rescueWebserver != nullptr) {
        rescueWebserver->handleClient();
    }

    ESP.wdtFeed();  // NOLINT(readability-static-accessed-through-instance)
}

/**
 * @brief Draw rescue mode debug screen with system info
 */
auto RescueMode::drawDebugScreen() -> void {
    DisplayManager::clearScreen();

    auto* gfx = DisplayManager::getGfx();
    if (gfx == nullptr) {
        return;
    }

    int16_t yPos = DBG_Y_START;

    gfx->setTextSize(DBG_FONT_SIZE);
    gfx->setTextColor(LCD_RED, LCD_BLACK);
    gfx->setCursor(DBG_PADDING, yPos);
    gfx->print(F("!! RESCUE MODE !!"));
    yPos += DBG_LINE_HEIGHT * 2;

    gfx->setTextColor(LCD_WHITE, LCD_BLACK);

    // Firmware version
    gfx->setCursor(DBG_PADDING, yPos);
    gfx->print(F("FW: "));
    gfx->print(PROJECT_VER_STR);
    yPos += DBG_LINE_HEIGHT;

    // Free heap
    gfx->setCursor(DBG_PADDING, yPos);
    gfx->print(F("Heap free: "));
    gfx->print(ESP.getFreeHeap());  // NOLINT(readability-static-accessed-through-instance)
    gfx->print(F(" B"));
    yPos += DBG_LINE_HEIGHT;

    // Heap fragmentation
    gfx->setCursor(DBG_PADDING, yPos);
    gfx->print(F("Heap frag: "));
    gfx->print(ESP.getHeapFragmentation());  // NOLINT(readability-static-accessed-through-instance)
    gfx->print(F("%"));
    yPos += DBG_LINE_HEIGHT;

    // CPU frequency
    gfx->setCursor(DBG_PADDING, yPos);
    gfx->print(F("CPU: "));
    gfx->print(ESP.getCpuFreqMHz());  // NOLINT(readability-static-accessed-through-instance)
    gfx->print(F(" MHz"));
    yPos += DBG_LINE_HEIGHT;

    // Screen dimensions
    gfx->setCursor(DBG_PADDING, yPos);
    gfx->print(F("Screen: "));
    gfx->print(gfx->width());
    gfx->print(F("x"));
    gfx->print(gfx->height());
    yPos += DBG_LINE_HEIGHT;

    // Flash size
    gfx->setCursor(DBG_PADDING, yPos);
    gfx->print(F("Flash: "));
    gfx->print(ESP.getFlashChipRealSize() / FLASH_KB_DIV);  // NOLINT(readability-static-accessed-through-instance)
    gfx->print(F(" KB"));
    yPos += DBG_LINE_HEIGHT;

    // Reset reason
    gfx->setCursor(DBG_PADDING, yPos);
    gfx->print(F("Reset: "));
    gfx->print(ESP.getResetReason());  // NOLINT(readability-static-accessed-through-instance)
    yPos += DBG_LINE_HEIGHT * 2;

    // AP info
    gfx->setTextColor(LCD_GREEN, LCD_BLACK);
    gfx->setCursor(DBG_PADDING, yPos);
    gfx->print(F("AP: "));
    gfx->print(AP_SSID);
    yPos += DBG_LINE_HEIGHT;

    gfx->setCursor(DBG_PADDING, yPos);
    gfx->print(F("URL: http://"));
    gfx->print(WiFi.softAPIP().toString());
}

/**
 * @brief Set CORS headers for rescue API responses
 */
static void rescueCors() {
    rescueWebserver->raw().sendHeader("Access-Control-Allow-Origin", "*");
    rescueWebserver->raw().sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    rescueWebserver->raw().sendHeader("Access-Control-Allow-Headers", "Content-Type");
}

/**
 * @brief Handle GET /api/v1/rescue/status – return JSON with system info
 */
static void handleRescueStatus() {
    JsonDocument doc;

    doc["status"] = "rescue";
    doc["firmware"] = PROJECT_VER_STR;
    doc["free_heap"] = ESP.getFreeHeap();                    // NOLINT(readability-static-accessed-through-instance)
    doc["heap_fragmentation"] = ESP.getHeapFragmentation();  // NOLINT(readability-static-accessed-through-instance)
    doc["cpu_mhz"] = ESP.getCpuFreqMHz();                    // NOLINT(readability-static-accessed-through-instance)

    auto* gfx = DisplayManager::getGfx();

    if (gfx != nullptr) {
        doc["screen_width"] = gfx->width();
        doc["screen_height"] = gfx->height();
    }

    doc["flash_size"] = ESP.getFlashChipRealSize();  // NOLINT(readability-static-accessed-through-instance)
    doc["reset_reason"] = ESP.getResetReason();      // NOLINT(readability-static-accessed-through-instance)

    RtcBootData data{};
    const uint32_t rtcBootCounter = (readRtcBoot(data) && data.magic == RTC_MAGIC) ? data.crashCount : 0;
    doc["boot_counter_rtc"] = rtcBootCounter;

    String persistentStr = configManager.secure.get("rescue_persistent_crash_count", "0");
    doc["boot_counter_persistent"] = persistentStr.toInt();
    doc["last_boot_clean"] = configManager.secure.get("rescue_last_boot_clean", "1");

    String json;
    serializeJson(doc, json);

    rescueCors();
    rescueWebserver->raw().send(HTTP_CODE_OK, "application/json", json);
}

/**
 * @brief Handle POST /api/v1/rescue/reboot – reboot device immediately
 */
static void handleRescueReboot() {
    JsonDocument doc;

    doc["status"] = "ok";
    doc["message"] = "Rebooting...";

    String json;
    serializeJson(doc, json);

    RescueMode::markBootStable();

    rescueCors();
    rescueWebserver->raw().send(HTTP_CODE_OK, "application/json", json);

    delay(REBOOT_DELAY_MS);
    ESP.restart();  // NOLINT(readability-static-accessed-through-instance)
}

/**
 * @brief Handle POST /api/v1/rescue/ota – firmware upload
 *        Expects multipart/form-data with file field "firmware".
 *
 *        An optional "md5" URL query parameter (e.g. /api/v1/rescue/ota?md5=<hex>) makes
 *        Update.end() verify the flashed image against that digest. It has to be a query
 *        parameter rather than a form field: ESP8266WebServer only publishes multipart form
 *        fields once the entire body has been parsed (_parseForm in Parsing-impl.h), which
 *        is long after this callback first runs, whereas URL arguments are parsed up front.
 *
 * @return void
 */
static void handleRescueOtaStart() {
    rescueOtaFailed = false;
    rescueOtaCompleted = false;
    rescueOtaError = "";

    const bool isFs = rescueWebserver->raw().hasArg("target") && rescueWebserver->raw().arg("target") == "fs";
    rescueOtaMode = isFs ? U_FS : U_FLASH;

    size_t maxSize = 0;
    if (isFs) {
        LittleFS.end();
        maxSize = static_cast<size_t>(FS_end - FS_start);
    } else {
        maxSize = static_cast<size_t>(
            (ESP.getFreeSketchSpace() - OTA_OFFSET) & OTA_MASK);  // NOLINT(readability-static-accessed-through-instance)
    }
    Logger::info(isFs ? "Rescue FS OTA upload started" : "Rescue FW OTA upload started", "RescueMode");

    if (!Update.begin(maxSize, rescueOtaMode)) {
        rescueOtaFailed = true;
        rescueOtaError = Update.getErrorString();
        Logger::error((String("Rescue Update.begin failed: ") + rescueOtaError).c_str(), "RescueMode");
        return;
    }

    if (rescueWebserver->raw().hasArg("md5") && !Update.setMD5(rescueWebserver->raw().arg("md5").c_str())) {
        rescueOtaFailed = true;
        rescueOtaError = "Invalid md5 parameter";
        Logger::error("Rescue OTA rejected: invalid md5 parameter", "RescueMode");
        Update.end();
    }
}

static void handleRescueOtaEnd(HTTPUpload& upload) {
    if (rescueOtaFailed) {
        return;
    }

    if (upload.totalSize == 0) {
        rescueOtaFailed = true;
        rescueOtaError = "Empty upload";
        Update.end();
        return;
    }

    // end(true) is deliberate: a multipart upload never announces its length up front, so
    // begin() reserved maxSize and the image is legitimately shorter than that reservation.
    if (Update.end(true)) {
        rescueOtaCompleted = true;
        if (rescueOtaMode == U_FS) {
            LittleFS.begin();
        }
        Logger::info("Rescue OTA upload finished", "RescueMode");
    } else {
        rescueOtaFailed = true;
        rescueOtaError = Update.getErrorString();
        Logger::error((String("Rescue Update.end failed: ") + rescueOtaError).c_str(), "RescueMode");
    }
}

static void handleRescueOtaUpload() {
    HTTPUpload& upload = rescueWebserver->raw().upload();
    EspClass::wdtFeed();

    if (upload.status == UPLOAD_FILE_START) {
        handleRescueOtaStart();
    } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (rescueOtaFailed) {
            return;
        }

        if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
            rescueOtaFailed = true;
            rescueOtaError = Update.getErrorString();
            Logger::error((String("Rescue OTA write failed: ") + rescueOtaError).c_str(), "RescueMode");
            Update.end();
        }
        EspClass::wdtFeed();
    } else if (upload.status == UPLOAD_FILE_END) {
        handleRescueOtaEnd(upload);
    } else if (upload.status == UPLOAD_FILE_ABORTED) {
        Update.end();
        if (rescueOtaMode == U_FS) {
            LittleFS.begin();
        }
        rescueOtaFailed = true;
        rescueOtaCompleted = false;
        rescueOtaError = "Upload aborted";
        Logger::error("Rescue OTA upload aborted", "RescueMode");
    }
}

/**
 * @brief Handle POST /api/v1/rescue/ota – send JSON response and reboot only on a clean flash
 *
 *        Returns 500 with the concrete Updater error when anything went wrong, and does not
 *        reboot: this is the last-resort recovery path on a board with no serial bridge, so a
 *        half-written image must never be reported as success.
 *
 * @return void
 */
static void handleRescueOtaFinished() {
    JsonDocument doc;

    const bool failed = rescueOtaFailed || !rescueOtaCompleted || Update.hasError();

    if (failed) {
        String message = rescueOtaError;
        if (message.length() == 0) {
            message = Update.hasError() ? Update.getErrorString() : String("No firmware data received");
        }

        doc["status"] = "error";
        doc["message"] = message;
    } else {
        // Clear crash counters before restarting so the newly flashed image
        // boots normally instead of landing straight back in Rescue Mode.
        RescueMode::markBootStable();
        doc["status"] = "ok";
        doc["message"] = "OTA update successful, rebooting...";
    }

    String json;
    serializeJson(doc, json);

    rescueCors();
    rescueWebserver->raw().send(failed ? HTTP_CODE_INTERNAL_ERROR : HTTP_CODE_OK, "application/json", json);

    if (failed) {
        return;
    }

    delay(REBOOT_DELAY_MS);
    ESP.restart();  // NOLINT(readability-static-accessed-through-instance)
}

/**
 * @brief Handle POST /api/v1/rescue/reset – reset rescue counters (RTC + persistent)
 */
static void handleRescueReset() {
    JsonDocument doc;

    // Reset RTC
    RtcBootData data{};
    data.magic = RTC_MAGIC;
    data.crashCount = 0;
    writeRtcBoot(data);

    // Reset persistent storage
    configManager.secure.put("rescue_persistent_crash_count", "0");
    configManager.secure.put("rescue_last_boot_clean", "1");

    doc["status"] = "ok";
    doc["message"] = "Rescue counters reset";

    String json;
    serializeJson(doc, json);

    rescueCors();
    rescueWebserver->raw().send(HTTP_CODE_OK, "application/json", json);

    Logger::info("Rescue counters reset via rescue API", "RescueMode");
}

/**
 * @brief Handle POST /api/v1/rescue/factory-reset - clear settings
 *
 * Wipes the configuration and stored secrets, leaving uploaded files alone.
 * This is the escape hatch for a forgotten web password or a web lifetime
 * window that locked the device down.
 */
static auto handleRescueFactoryReset() -> void {
    JsonDocument doc;

    bool removedConfig = true;
    if (LittleFS.begin()) {
        if (LittleFS.exists("/config.json")) {
            removedConfig = LittleFS.remove("/config.json");
        }
    } else {
        removedConfig = false;
    }

    configManager.secure.remove("wifi_ssid");
    configManager.secure.remove("wifi_password");
    configManager.secure.remove("web_password");

    // Reset crash counters too so the next reboot exits Rescue Mode cleanly.
    RescueMode::markBootStable();

    doc["status"] = removedConfig ? "ok" : "error";
    doc["message"] = removedConfig ? "Settings cleared, uploaded files kept" : "Failed to remove config";

    String json;
    serializeJson(doc, json);

    rescueCors();
    rescueWebserver->raw().send(removedConfig ? HTTP_CODE_OK : HTTP_CODE_INTERNAL_ERROR, "application/json", json);

    Logger::warn("Factory reset performed via rescue API", "RescueMode");
}

/**
 * @brief Register rescue API endpoints (no auth)
 */
auto RescueMode::registerRescueApi() -> void {
    // GET / — embedded no-LittleFS recovery web UI (no auth)
    rescueWebserver->raw().on("/", HTTP_GET, []() {
        rescueWebserver->raw().send_P(HTTP_CODE_OK, "text/html", RESCUE_HTML);
    });

    // GET /api/v1/rescue/status — debug info (no auth)
    rescueWebserver->raw().on("/api/v1/rescue/status", HTTP_GET, handleRescueStatus);

    // POST /api/v1/rescue/reboot — reboot device (no auth)
    rescueWebserver->raw().on("/api/v1/rescue/reboot", HTTP_POST, handleRescueReboot);

    // POST /api/v1/rescue/reset — reset rescue counters (no auth)
    rescueWebserver->raw().on("/api/v1/rescue/reset", HTTP_POST, handleRescueReset);

    // POST /api/v1/rescue/factory-reset — clear settings and secrets (no auth)
    rescueWebserver->raw().on("/api/v1/rescue/factory-reset", HTTP_POST, handleRescueFactoryReset);

    // POST /api/v1/rescue/ota — firmware upload (no auth)
    rescueWebserver->raw().on("/api/v1/rescue/ota", HTTP_POST, handleRescueOtaFinished, handleRescueOtaUpload);

    // CORS preflight
    rescueWebserver->raw().onNotFound([]() {
        if (rescueWebserver->raw().method() == HTTP_OPTIONS) {
            rescueCors();
            rescueWebserver->raw().send(HTTP_CODE_OK);
        } else {
            rescueWebserver->raw().send(HTTP_CODE_NOT_FOUND, "text/plain", "Not found");
        }
    });

    Logger::info("Rescue API endpoints registered", "RescueMode");
}
