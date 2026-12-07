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

#ifndef SCREENS_WEATHERSCREENS_H
#define SCREENS_WEATHERSCREENS_H

#include <Arduino.h>

#include "screens/Screen.h"
#include "time/TimeService.h"
#include "weather/WeatherClient.h"

/**
 * @brief Clock with today's conditions and a per-condition weather icon
 */
class WeatherClockScreen : public Screen {
   public:
    void enter() override;
    void tick() override;

    auto needsWeather() const -> bool override { return true; }
    auto name() const -> const char* override { return "Weather Clock Today"; }

   private:
    String _hourCache;
    String _minuteCache;
    String _ampmCache;
    String _dateCache;
    String _tempCache;
    String _conditionCache;
    String _detailCache;
    String _noDataCache;
    bool _lastColonVisible = true;
    bool _colonPainted = false;

    // Condition the icon currently shows. 0xFF forces a repaint next tick.
    uint8_t _iconCondition = 0xFF;
};

/**
 * @brief Multi-day forecast columns
 */
class WeatherForecastScreen : public Screen {
   public:
    void enter() override;
    void tick() override;

    auto needsWeather() const -> bool override { return true; }
    auto needsForecast() const -> bool override { return true; }
    auto name() const -> const char* override { return "Weather Forecast"; }

   private:
    static constexpr uint32_t REFRESH_INTERVAL_MS = 1800000UL;
    static constexpr uint32_t RETRY_INTERVAL_MS = 60000UL;

    uint32_t _lastFetchMs = 0;
    uint32_t _lastAttemptMs = 0;
    bool _fetched = false;
    String _headerCache;
    std::array<String, FORECAST_DAYS> _labelCache;
    std::array<String, FORECAST_DAYS> _rangeCache;
    std::array<uint8_t, FORECAST_DAYS> _conditionCache{};
};

/**
 * @brief Minimal clock with a single temperature line
 */
class SimpleWeatherClockScreen : public Screen {
   public:
    void enter() override;
    void tick() override;

    auto needsWeather() const -> bool override { return true; }
    auto name() const -> const char* override { return "Simple Weather Clock"; }

   private:
    String _hourCache;
    String _minuteCache;
    String _ampmCache;
    String _tempCache;
    bool _lastColonVisible = true;
    bool _colonPainted = false;
};

/**
 * @brief Cloned & upgraded Weather Clock with rounded-segment clock, 60s bar,
 *        condition-reactive accents, drawn degree symbol, and telemetry pills
 */
class WeatherClockProScreen : public Screen {
   public:
    void enter() override;
    void tick() override;

    auto needsWeather() const -> bool override { return true; }
    auto name() const -> const char* override { return "Weather Clock Pro"; }

   private:
    void paintChrome(uint16_t accent);
    void paintClock(const LocalTime& local, uint16_t accent);
    void paintSecondsBar(const LocalTime& local, uint16_t accent);
    void paintWeather(const WeatherNow& weather, uint16_t accent);

    std::array<uint8_t, 4> _lastDigits{};
    bool _lastColonVisible = true;
    bool _colonPainted = false;
    int16_t _lastSecBarW = -1;
    uint16_t _accentCache = 0;
    uint8_t _iconCondition = 0xFF;

    String _cityCache;
    String _dateCache;
    String _secCache;
    String _modeCache;
    String _tempCache;
    String _conditionCache;
    String _feelsCache;
    String _humCache;
    String _windLabelCache;
    String _windValCache;
    String _pressLabelCache;
    String _pressValCache;
    String _noDataCache;
};

#endif  // SCREENS_WEATHERSCREENS_H
