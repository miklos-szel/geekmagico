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

#include "ntp/NTPClient.h"
#include <coredecls.h>
#include <ctime>
#include <array>
#include <lwip/apps/sntp.h>
#include <Logger.h>
#include <wireless/WiFiManager.h>
#include "config/ConfigManager.h"

extern ConfigManager configManager;

static constexpr const char* TAG = "NTPClient";

/**
 * @brief Default NTP server
 */
static constexpr const char* DEFAULT_NTP_SERVER1 = "pool.ntp.org";

/**
 * @brief Milliseconds per second
 */
static constexpr uint32_t MILLIS_PER_SECOND = 1000UL;

/**
 * @brief Non-blocking SNTP sync timeout in milliseconds
 */
static constexpr uint32_t DEFAULT_NTP_TIMEOUT_MS = 10000UL;

/**
 * @brief Manual sync wait budget in milliseconds
 */
static constexpr uint32_t MANUAL_SYNC_TIMEOUT_MS = 4000UL;

/**
 * @brief Retry delay after a failed sync attempt
 */
static constexpr uint32_t RETRY_INTERVAL_MS = 60000UL;

/**
 * @brief Poll delay for manual sync wait
 */
static constexpr uint32_t POLL_DELAY_MS = 100UL;

/**
 * @brief Reasonable epoch time to 2020/09/13
 */
static constexpr time_t REASONABLE_EPOCH = 1600000000UL;

/**
 * @brief Status buffer size
 */
static constexpr size_t STATUS_BUFFER_SIZE = 64U;

/**
 * @brief Year base for struct tm
 */
static constexpr int TM_YEAR_BASE = 1900;

namespace {
// Set by ESP8266's settimeofday_cb whenever SNTP genuinely updates the clock.
// Without this, checking time(nullptr) > REASONABLE_EPOCH on a periodic or
// manual re-sync immediately succeeds on the stale clock and kills SNTP before
// any packet is exchanged.
volatile bool sntpTimeUpdated = false;
}  // namespace

NTPClient::NTPClient() = default;

/**
 * @brief Initialize the NTP client
 * @param syncIntervalSeconds Sync interval in seconds (default: 6 hours)
 * @param maxRetries Maximum number of retries on failure (default: 3)
 *
 * @return void
 */
void NTPClient::begin(uint32_t syncIntervalSeconds, uint8_t maxRetries) {
    _syncIntervalSeconds = syncIntervalSeconds;
    _maxRetries = maxRetries;
    _lastStatus = "not started";
    _syncInFlight = false;
    _nextSyncAttemptMs = millis();

    settimeofday_cb([]() { sntpTimeUpdated = true; });

    Logger::info("NTP client initialized", TAG);
}

/**
 * @brief Start a non-blocking SNTP query
 */
void NTPClient::startSyncAttempt() {
    const char* srv = configManager.getNtpServer();
    const char* server1 = (srv != nullptr && srv[0] != '\0') ? srv : DEFAULT_NTP_SERVER1;
    const char* server2 = (srv != nullptr && srv[0] != '\0') ? DEFAULT_NTP_SERVER1 : nullptr;

    sntp_stop();
    sntpTimeUpdated = false;

    if (server2 != nullptr) {
        configTime(0, 0, server1, server2);
    } else {
        configTime(0, 0, server1);
    }

    _syncInFlight = true;
    _syncStartedMs = millis();
    _lastStatus = "syncing";
    Logger::info("Starting NTP sync...", TAG);
}

/**
 * @brief Record a completed SNTP sync and stop the background timer
 */
void NTPClient::completeSync(time_t now) {
    _syncInFlight = false;
    _lastSync = now;
    _lastOk = true;
    const auto intervalMs = static_cast<uint32_t>(_syncIntervalSeconds * MILLIS_PER_SECOND);
    _nextSyncAttemptMs = static_cast<uint32_t>(millis()) + intervalMs;

    std::array<char, STATUS_BUFFER_SIZE> buf{};
    struct tm parts {};
    if (gmtime_r(&now, &parts) != nullptr) {
        snprintf(buf.data(), buf.size(), "Synced (UTC): %04d-%02d-%02d %02d:%02d:%02d", parts.tm_year + TM_YEAR_BASE,
                 parts.tm_mon + 1, parts.tm_mday, parts.tm_hour, parts.tm_min, parts.tm_sec);
        _lastStatus = buf.data();
    } else {
        _lastStatus = "Synced";
    }

    sntp_stop();
    Logger::info(_lastStatus.c_str(), TAG);
}

/**
 * @brief Main loop to handle periodic non-blocking NTP sync
 *
 * @return void
 */
void NTPClient::loop() {
    if (!WiFiManager::isConnected()) {
        if (_syncInFlight) {
            sntp_stop();
            _syncInFlight = false;
        }
        _lastStatus = "network unavailable";
        return;
    }

    const uint32_t nowMs = millis();

    if (_syncInFlight) {
        const time_t now = time(nullptr);
        if (sntpTimeUpdated && now > REASONABLE_EPOCH) {
            completeSync(now);
            return;
        }

        if ((nowMs - _syncStartedMs) >= DEFAULT_NTP_TIMEOUT_MS) {
            sntp_stop();
            _syncInFlight = false;
            _lastOk = false;
            _lastStatus = "sync timed out";
            _nextSyncAttemptMs = nowMs + RETRY_INTERVAL_MS;
            Logger::warn("NTP sync timed out, will retry", TAG);
        }

        return;
    }

    if (static_cast<int32_t>(nowMs - _nextSyncAttemptMs) >= 0) {
        startSyncAttempt();
    }
}

/**
 * @brief Trigger an immediate NTP sync
 *
 * Bounded to a single short wait so a web API call never stalls for 30s+.
 *
 * @return true if sync was successful false otherwise
 */
auto NTPClient::syncNow() -> bool {
    if (!WiFiManager::isConnected()) {
        _lastStatus = "network unavailable";
        _lastOk = false;

        Logger::warn("Manual NTP sync requested but network is unavailable", TAG);

        return false;
    }

    startSyncAttempt();

    const uint32_t start = millis();
    while ((millis() - start) < MANUAL_SYNC_TIMEOUT_MS) {
        const time_t now = time(nullptr);
        if (sntpTimeUpdated && now > REASONABLE_EPOCH) {
            completeSync(now);
            return true;
        }

        delay(POLL_DELAY_MS);
        EspClass::wdtFeed();
    }

    sntp_stop();
    _syncInFlight = false;
    _lastOk = false;
    _lastStatus = "sync failed";
    _nextSyncAttemptMs = millis() + RETRY_INTERVAL_MS;

    Logger::error("Manual NTP sync timed out", TAG);

    return false;
}

/**
 * @brief Check if the last sync was successful
 *
 * @return true if last sync was successful or false otherwise
 */
auto NTPClient::lastSyncOk() const -> bool { return _lastOk; }

/**
 * @brief Get the time of the last successful sync
 *
 * @return time_t of the last sync
 */
auto NTPClient::lastSyncTime() const -> time_t { return _lastSync; }

/**
 * @brief Get the last sync status message
 *
 * @return String containing the last status
 */
auto NTPClient::lastStatus() const -> String { return _lastStatus; }
