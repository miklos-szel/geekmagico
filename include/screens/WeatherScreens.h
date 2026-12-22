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
#include <array>

#include "config/Settings.h"
#include "display/SmoothFont.h"
#include "screens/Screen.h"
#include "time/TimeService.h"
#include "weather/WeatherClient.h"

/**
 * @brief Everything the weather clocks have in common
 *
 * Each value on screen is a field that owns a fixed slot. A field is repainted
 * when its text changes and at no other time, which keeps the panel still
 * between minutes. The accent colour follows the weather; when it changes,
 * every field is repainted in place.
 */
class WeatherClockBase : public Screen {
   public:
    void enter() override;
    void tick() override;

   protected:
    static constexpr size_t FIELD_COUNT = 16;

    /** @brief Where and how a theme shows HH:MM */
    struct ClockStyle {
        const SmoothFont* font;
        TextSlot slot;
        SlotAlign align;
        uint8_t colonGap;
        uint8_t dotRadius;
        int16_t upperDotY;
        int16_t lowerDotY;
        bool minutesInAccent;
    };

    /** @brief Paint what never changes; the panel has just been cleared */
    virtual void paintChrome() = 0;

    /** @brief Repaint every field whose value changed */
    virtual void paintFields(const LocalTime& local, const WeatherNow& weather) = 0;

    /** @brief Show the seconds from `from` up to `until`, or hide them when `lit` is false */
    virtual void paintSeconds(uint8_t from, uint8_t until, bool lit) = 0;

    virtual auto themeId() const -> uint8_t = 0;

    auto changed(size_t field, const String& value) -> bool;
    auto accent() const -> uint16_t { return _accent; }
    auto secondsColor() const -> uint16_t;

    void paintClock(size_t field, const ClockStyle& style, const LocalTime& local);
    void paintIcon(size_t field, int16_t xPos, int16_t yPos, int16_t size, uint8_t condition, bool night,
                   uint16_t background);
    void paintTemperature(size_t field, const SmoothFont& font, const TextSlot& slot, const WeatherNow& weather,
                          uint16_t background);
    void paintText(size_t field, const SmoothFont& font, const TextSlot& slot, const String& text, uint16_t color,
                   SlotAlign align, uint16_t background);
    void paintDate(size_t field, const TextSlot& slot, const LocalTime& local, uint16_t color, SlotAlign align);
    void paintStaleMark(size_t field, int16_t xPos, int16_t yPos);
    void paintSecondsBar(int16_t xPos, int16_t yPos, int16_t width, int16_t height, uint8_t from, uint8_t until,
                         bool lit) const;

   private:
    std::array<String, FIELD_COUNT> _fields;
    uint16_t _accent = 0;
    int16_t _colonX = 0;
    uint8_t _colonState = 0;
    uint8_t _secondsShown = 0;
};

/**
 * @brief Large clock over a weather card and three tiles
 */
class ClockProScreen : public WeatherClockBase {
   public:
    auto name() const -> const char* override { return "Weather Clock Pro"; }

   protected:
    void paintChrome() override;
    void paintFields(const LocalTime& local, const WeatherNow& weather) override;
    void paintSeconds(uint8_t from, uint8_t until, bool lit) override;
    auto themeId() const -> uint8_t override { return THEME_CLOCK_PRO; }
};

/**
 * @brief Clock, current weather and a three-day forecast strip
 */
class ClockForecastScreen : public WeatherClockBase {
   public:
    auto name() const -> const char* override { return "Weather Clock Forecast"; }

   protected:
    void paintChrome() override;
    void paintFields(const LocalTime& local, const WeatherNow& weather) override;
    void paintSeconds(uint8_t from, uint8_t until, bool lit) override;
    auto themeId() const -> uint8_t override { return THEME_CLOCK_FORECAST; }

   private:
    void paintDay(uint8_t index, const LocalTime& local);
};

/**
 * @brief Clock whose seconds run around the edge of the panel
 */
class ClockFrameScreen : public WeatherClockBase {
   public:
    auto name() const -> const char* override { return "Weather Clock Frame"; }

   protected:
    void paintChrome() override;
    void paintFields(const LocalTime& local, const WeatherNow& weather) override;
    void paintSeconds(uint8_t from, uint8_t until, bool lit) override;
    auto themeId() const -> uint8_t override { return THEME_CLOCK_FRAME; }
};

/**
 * @brief Light digits and only the essentials
 */
class ClockMinimalScreen : public WeatherClockBase {
   public:
    auto name() const -> const char* override { return "Weather Clock Minimal"; }

   protected:
    void paintChrome() override;
    void paintFields(const LocalTime& local, const WeatherNow& weather) override;
    void paintSeconds(uint8_t from, uint8_t until, bool lit) override;
    auto themeId() const -> uint8_t override { return THEME_CLOCK_MINIMAL; }
};

#endif  // SCREENS_WEATHERSCREENS_H
