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

#include <ArduinoJson.h>
#include <Logger.h>

#include "wireless/WiFiManager.h"
#include "display/DisplayManager.h"
#include "screens/ScreenManager.h"

static constexpr int LOADING_BAR_TEXT_X = 10;
static constexpr int LOADING_BAR_TEXT_Y = 50;
static constexpr int LOADING_BAR_Y = 120;
static constexpr uint32_t AP_RETRY_INTERVAL_MS = 300000UL;
static constexpr uint32_t AP_RETRY_TIMEOUT_MS = 8000UL;

/**
 * @brief Maximum number of attempts to connect to a wifi network
 */
static constexpr int MAX_CONNECTION_ATTEMPTS = 20;

/**
 * @brief Delay in milliseconds between wifi connection attempts
 */
static constexpr uint32_t CONNECTION_DELAY_MS = 500;

/**
 * @brief WifiManager constructor
 *
 * @param staSsid The SSID for the WiFi station mode
 * @param staPass The password for the WiFi station mode
 * @param apSsid The SSID for the WiFi access point mode
 * @param apPass The password for the WiFi access point mode
 */
WiFiManager::WiFiManager(const char* staSsid, const char* staPass, const char* apSsid, const char* apPass)
    : _staSsid(staSsid != nullptr ? staSsid : ""),
      _staPass(staPass != nullptr ? staPass : ""),
      _apSsid(apSsid),
      _apPass(apPass) {}

auto WiFiManager::begin() -> void {
    if (!startStationMode()) {
        startAccessPointMode();
    }

    Logger::info("Wifi active", "WiFiManager");
    Logger::info(String("Mode : " + String(_apMode ? "AP" : "STA")).c_str(), "WiFiManager");
    Logger::info(String("SSID : " + (_apMode ? String(_apSsid) : _staSsid)).c_str(), "WiFiManager");
    Logger::info(String("IP   : " + getIP().toString()).c_str(), "WiFiManager");
}

/**
 * @brief Periodically retry STA when running in AP fallback mode with saved credentials
 *
 * Allows the device to self-heal after a power outage where the router boots
 * more slowly than the ESP8266. Only attempts reconnect while zero clients are
 * attached to the setup AP so an active configuration session is never dropped.
 */
auto WiFiManager::loop() -> void {
    if (!_apMode || _staSsid.isEmpty()) {
        return;
    }

    if (static_cast<int32_t>(millis() - _nextApRetryMs) < 0) {
        return;
    }

    _nextApRetryMs = millis() + AP_RETRY_INTERVAL_MS;

    if (WiFi.softAPgetStationNum() > 0) {
        return;
    }

    Logger::info("AP fallback retry: attempting saved WiFi STA", "WiFiManager");
    WiFi.mode(WIFI_STA);
    WiFi.begin(_staSsid.c_str(), _staPass.c_str());

    const uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED && (millis() - start) < AP_RETRY_TIMEOUT_MS) {
        delay(CONNECTION_DELAY_MS);
        EspClass::wdtFeed();
    }

    if (WiFi.status() == WL_CONNECTED) {
        _apMode = false;
        Logger::info((String("Recovered STA connection: ") + WiFi.localIP().toString()).c_str(), "WiFiManager");
        return;
    }

    startAccessPointMode();
}

/**
 * @brief Attempts to connect the device to a WiFi network in station mode
 *
 * @return true if the device successfully connects to the WiFi network false otherwise
 */
auto WiFiManager::startStationMode() -> bool {
    if (_staSsid.isEmpty()) {
        Logger::info("No WiFi SSID configured, skipping STA connect", "WiFiManager");
        return false;
    }

    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(_staSsid.c_str(), _staPass.c_str());
    int attempts = 0;

    Logger::info("Connecting to WiFi...", "WiFiManager");

    while (WiFi.status() != WL_CONNECTED && attempts < MAX_CONNECTION_ATTEMPTS) {
        delay(CONNECTION_DELAY_MS);
        EspClass::wdtFeed();
        attempts++;
    }

    if (WiFi.status() == WL_CONNECTED) {
        _apMode = false;
        return true;
    }

    return false;
}

/**
 * @brief Begin an asynchronous WiFi scan
 *
 * Returns immediately. A blocking scan holds the radio for several seconds
 * and, while the device is serving its own access point, that drops the
 * browser's connection before the response can be sent.
 *
 * @return void
 */
auto WiFiManager::startScan() -> void {
    if (WiFi.scanComplete() == WIFI_SCAN_RUNNING) {
        return;
    }

    // The STA radio has to be enabled to scan at all. In setup mode the
    // device runs WIFI_AP only (see startAccessPointMode()), and a scan
    // issued in that mode silently returns nothing on the ESP8266 core.
    // Switching to WIFI_AP_STA keeps the access point up - it does not by
    // itself connect the station or touch the current STA credentials.
    if (WiFi.getMode() == WIFI_AP) {
        WiFi.mode(WIFI_AP_STA);
    }

    Logger::info("Starting async WiFi scan", "WiFiManager");

    // async = true, show_hidden = false
    WiFi.scanNetworks(true, false);
}

/**
 * @brief Whether a scan is still running
 *
 * @return true while results are not yet available
 */
auto WiFiManager::scanInProgress() -> bool { return WiFi.scanComplete() == WIFI_SCAN_RUNNING; }

/**
 * @brief Collect the results of a finished scan
 *
 * Results are freed once read, so the next request starts a fresh scan, which
 * is what the Rescan button expects.
 *
 * @param out Array receiving one object per network
 *
 * @return Number of networks, or a negative WIFI_SCAN_* status
 */
auto WiFiManager::collectScanResults(JsonArray& out) -> int8_t {
    const int8_t found = WiFi.scanComplete();

    if (found < 0) {
        return found;
    }

    for (int8_t i = 0; i < found; ++i) {
        JsonObject obj = out.add<JsonObject>();

        obj["ssid"] = WiFi.SSID(i);                             // NOLINT(readability-misplaced-array-index)
        obj["rssi"] = static_cast<int>(WiFi.RSSI(i));           // NOLINT(readability-misplaced-array-index)
        obj["enc"] = static_cast<int>(WiFi.encryptionType(i));  // NOLINT(readability-misplaced-array-index)
    }

    WiFi.scanDelete();

    Logger::info((String("WiFi scan finished, ") + String(found) + " networks").c_str(), "WiFiManager");

    return found;
}


auto WiFiManager::connectToNetwork(const char* ssid, const char* pass, uint32_t timeoutMs) -> bool {
    Logger::info(String("Connecting to " + String(ssid)).c_str(), "WiFiManager");

    const bool wasSuspended = ScreenManager::isSuspended();
    if (!wasSuspended) {
        ScreenManager::suspend();
    }

    DisplayManager::clearScreen();
    DisplayManager::drawTextWrapped(LOADING_BAR_TEXT_X, LOADING_BAR_TEXT_Y, "WiFi connecting...", 2, LCD_WHITE,
                                    LCD_BLACK, true);
    DisplayManager::drawLoadingBar(0.0F, LOADING_BAR_Y);

    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(ssid, pass);

    const uint32_t start = millis();

    while (WiFi.status() != WL_CONNECTED && (millis() - start) < timeoutMs) {
        delay(CONNECTION_DELAY_MS);
        EspClass::wdtFeed();
        const float progress =
            (timeoutMs > 0) ? (static_cast<float>(millis() - start) / static_cast<float>(timeoutMs)) : 0.5F;
        DisplayManager::drawLoadingBar(progress, LOADING_BAR_Y);
    }

    if (WiFi.status() == WL_CONNECTED) {
        _apMode = false;
        _staSsid = (ssid != nullptr) ? ssid : "";
        _staPass = (pass != nullptr) ? pass : "";

        Logger::info(String("Connected: " + WiFi.localIP().toString()).c_str(), "WiFiManager");
        DisplayManager::clearScreen();
        DisplayManager::drawTextWrapped(LOADING_BAR_TEXT_X, LOADING_BAR_TEXT_Y, "Connected!", 2, LCD_GREEN, LCD_BLACK,
                                        true);
        DisplayManager::drawTextWrapped(LOADING_BAR_TEXT_X, LOADING_BAR_TEXT_Y + TWO_LINES_SPACE,
                                        "IP: " + WiFi.localIP().toString(), 2, LCD_WHITE, LCD_BLACK, true);

        DisplayManager::drawLoadingBar(1.0F, LOADING_BAR_Y + TWO_LINES_SPACE);

        if (!wasSuspended) {
            // Brief pause so the IP is legible on screen before resuming the active theme.
            constexpr uint32_t IP_DISPLAY_MS = 2500;
            constexpr uint32_t IP_POLL_MS = 100;
            const uint32_t shownAt = millis();
            while ((millis() - shownAt) < IP_DISPLAY_MS) {
                delay(IP_POLL_MS);
                EspClass::wdtFeed();
            }
            ScreenManager::resume();
        }

        return true;
    }

    DisplayManager::clearScreen();
    DisplayManager::drawTextWrapped(LOADING_BAR_TEXT_X, LOADING_BAR_TEXT_Y, "Failed to connect!", 2, LCD_RED, LCD_BLACK,
                                    true);
    Logger::warn("Failed to connect to WiFi", "WiFiManager");

    DisplayManager::drawLoadingBar(1.0F, LOADING_BAR_Y);

    startAccessPointMode();

    if (!wasSuspended) {
        ScreenManager::resume();
    }

    return false;
}

auto WiFiManager::isConnected() -> bool { return WiFi.status() == WL_CONNECTED; }

auto WiFiManager::getConnectedSSID() -> String { return WiFi.SSID(); }

/**
 * @brief Starts the WiFi Access Point (AP) mode
 *
 * @return true Always returns true to indicate the AP mode was started
 */
auto WiFiManager::startAccessPointMode() -> bool {
    WiFi.mode(WIFI_AP);
    WiFi.softAP(_apSsid, _apPass);

    _apMode = true;
    _nextApRetryMs = millis() + AP_RETRY_INTERVAL_MS;

    return true;
}

auto WiFiManager::isApMode() const -> bool { return _apMode; }

auto WiFiManager::getIP() const -> IPAddress { return _apMode ? WiFi.softAPIP() : WiFi.localIP(); }
