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
#include <array>
#include <cmath>

#include "screens/WeatherScreens.h"
#include "screens/DrawUtils.h"
#include "display/DisplayManager.h"
#include "config/ConfigManager.h"
#include "time/TimeService.h"
#include "wireless/WiFiManager.h"

extern ConfigManager configManager;

namespace {
constexpr uint16_t BG_COLOR = LCD_BLACK;
constexpr uint16_t MUTED = 0x8410;
constexpr uint16_t ACCENT = 0xFD20;

// Panel is a fixed 240x240, so the layouts are written as literal geometry.
// NOLINTBEGIN(readability-magic-numbers)
constexpr int16_t PANEL_W = 240;
constexpr int16_t ICON_BOX = 80;

// Packed into the icon cache alongside the condition. Conditions top out at
// WX_THUNDER (9), so this never collides with the 0xFF repaint sentinel.
constexpr uint8_t NIGHT_BIT = 0x80;

// Weather clock geometry. The icon and the temperature share a row and are
// centred on the same axis (icon 80..160, temperature 100..140, both centred
// on y=120). The condition and detail lines get the full panel width because
// they do not fit beside the icon: "Partly cloudy" is 156px and
// "H100%  100.0km/h" is 192px, so right-aligning either one to x=232 puts its
// left edge inside the icon box.
constexpr int16_t ICON_X = 8;
constexpr int16_t ICON_Y = 80;
constexpr int16_t TIME_Y = 8;
constexpr int16_t DATE_Y = 54;
constexpr int16_t TEMP_Y = 100;
constexpr int16_t CONDITION_Y = 172;
constexpr int16_t DETAIL_Y = 196;

// The fallback message shares the condition row rather than sitting in the
// icon box, which the weather icon owns.
constexpr int16_t NO_DATA_Y = CONDITION_Y;
constexpr int16_t TEXT_RIGHT = 232;
// NOLINTEND(readability-magic-numbers)

/**
 * @brief Round a temperature to integer degrees without producing "-0"
 */
auto roundTemp(float celsius) -> int {
    const int rounded = static_cast<int>(std::lround(WeatherClient::toDisplayTemp(celsius)));
    return (rounded == 0) ? 0 : rounded;
}

/**
 * @brief Format the current temperature for display
 */
auto formatTemp(float celsius) -> String {
    return String(roundTemp(celsius)) + String(WeatherClient::temperatureUnit());
}

/**
 * @brief Paint HH:MM with separate hour/minute colours and colon blink support
 */
void drawSplitClock(int16_t yPos, uint8_t size, const LocalTime& local, const TimeSettings& cfg, String& hourCache,
                    String& minuteCache, bool& lastColonVisible, bool& colonPainted) {
    auto* gfx = DisplayManager::getGfx();
    if (gfx == nullptr) {
        return;
    }

    const auto glyphW = static_cast<int16_t>(DrawUtils::GLYPH_W * size);
    const auto startX = static_cast<int16_t>((PANEL_W - (5 * glyphW)) / 2);

    std::array<char, 4> hourBuf{};
    std::array<char, 4> minBuf{};
    if (local.valid) {
        snprintf(hourBuf.data(), hourBuf.size(), "%02d", TimeService::displayHour(local, cfg.format12h));
        snprintf(minBuf.data(), minBuf.size(), "%02d", local.minute);
    } else {
        snprintf(hourBuf.data(), hourBuf.size(), "--");
        snprintf(minBuf.data(), minBuf.size(), "--");
    }

    DrawUtils::cachedText(startX, yPos, String(hourBuf.data()), hourCache, size, cfg.hour_color, BG_COLOR, ALIGN_LEFT);
    DrawUtils::cachedText(static_cast<int16_t>(startX + (3 * glyphW)), yPos, String(minBuf.data()), minuteCache, size,
                          cfg.minute_color, BG_COLOR, ALIGN_LEFT);

    const bool colonOn = !local.valid || TimeService::colonVisible(local, cfg.colon_blink);
    if (colonOn != lastColonVisible || !colonPainted) {
        lastColonVisible = colonOn;
        colonPainted = true;
        gfx->setTextSize(size);
        gfx->setTextColor(colonOn ? cfg.minute_color : BG_COLOR, BG_COLOR);
        gfx->setCursor(static_cast<int16_t>(startX + (2 * glyphW)), yPos);
        gfx->print(':');
    }
}

/**
 * @brief Label for a forecast row (TODAY, TOMORROW, or weekday when clock is synced)
 */
auto forecastDayLabel(size_t index, const LocalTime& local) -> const char* {
    static constexpr int DAYS_PER_WEEK = 7;
    static constexpr std::array<const char*, DAYS_PER_WEEK> WEEKDAYS = {
        "SUNDAY", "MONDAY", "TUESDAY", "WEDNESDAY", "THURSDAY", "FRIDAY", "SATURDAY",
    };

    if (index == 0) {
        return "TODAY";
    }
    if (index == 1) {
        return "TOMORROW";
    }
    if (local.valid && local.weekday >= 0 && local.weekday < DAYS_PER_WEEK) {
        return WEEKDAYS[(static_cast<size_t>(local.weekday) + index) % WEEKDAYS.size()];
    }

    return "IN 2 DAYS";
}

}  // namespace

// NOLINTBEGIN(readability-magic-numbers)

/**
 * @brief Paint the weather clock chrome and start the icon animation if set
 *
 * @return void
 */
void WeatherClockScreen::enter() {
    DisplayManager::getGfx()->fillScreen(BG_COLOR);

    _hourCache = "";
    _minuteCache = "";
    _ampmCache = "";
    _dateCache = "";
    _tempCache = "";
    _conditionCache = "";
    _detailCache = "";
    _noDataCache = "";
    _lastColonVisible = true;
    _colonPainted = false;
    _iconCondition = 0xFF;
}

/**
 * @brief Repaint the changed parts of the weather clock
 *
 * @return void
 */
void WeatherClockScreen::tick() {
    const LocalTime local = TimeService::now();
    const TimeSettings& timeCfg = configManager.settings.time;
    const WeatherNow& weather = WeatherClient::current();

    drawSplitClock(TIME_Y, 5, local, timeCfg, _hourCache, _minuteCache, _lastColonVisible, _colonPainted);

    const String ampm = (timeCfg.format12h && local.valid) ? (TimeService::isPm(local) ? "PM" : "AM") : "";
    DrawUtils::cachedText(200, TIME_Y + 24, ampm, _ampmCache, 2, MUTED, BG_COLOR, ALIGN_LEFT);

    DrawUtils::cachedText(PANEL_W / 2, DATE_Y, TimeService::formatDate(local, timeCfg.date_format.c_str()), _dateCache,
                          2, MUTED, BG_COLOR, ALIGN_CENTER);

    if (!weather.valid) {
        // Clear whatever was painted the last time weather was valid so it
        // doesn't linger behind the fallback message.
        DrawUtils::cachedText(TEXT_RIGHT, TEMP_Y, "", _tempCache, 5, ACCENT, BG_COLOR, ALIGN_RIGHT);
        DrawUtils::cachedText(PANEL_W / 2, CONDITION_Y, "", _conditionCache, 2, MUTED, BG_COLOR, ALIGN_CENTER);
        DrawUtils::cachedText(PANEL_W / 2, DETAIL_Y, "", _detailCache, 2, MUTED, BG_COLOR, ALIGN_CENTER);

        // The icon claims something about the weather, so it goes when the
        // reading does.
        if (_iconCondition != 0xFF) {
            DisplayManager::getGfx()->fillRect(ICON_X, ICON_Y, ICON_BOX, ICON_BOX, BG_COLOR);
            _iconCondition = 0xFF;
        }

        DrawUtils::cachedText(PANEL_W / 2, NO_DATA_Y, "No weather data", _noDataCache, 2, MUTED, BG_COLOR, ALIGN_CENTER);
        return;
    }

    if (_noDataCache.length() != 0) {
        DrawUtils::cachedText(PANEL_W / 2, NO_DATA_Y, "", _noDataCache, 2, MUTED, BG_COLOR, ALIGN_CENTER);
    }

    // The cache key carries the night bit, or the icon would never swap after
    // dark; it is the normalised flag, so conditions with no night artwork do
    // not repaint an identical image at dusk and dawn.
    const bool night = DrawUtils::weatherIconIsNight(weather.condition, weather.isNight);
    const auto iconKey = static_cast<uint8_t>(static_cast<uint8_t>(weather.condition) | (night ? NIGHT_BIT : 0U));

    if (iconKey != _iconCondition) {
        // weatherGlyph() switches on the raw condition, so it must never see
        // the packed key -- every case would miss and fall to the unknown ring.
        if (!DrawUtils::weatherIcon(ICON_X, ICON_Y, ICON_BOX, weather.condition, weather.isNight)) {
            DrawUtils::weatherGlyph(ICON_X, ICON_Y, ICON_BOX, weather.condition, BG_COLOR);
        }
        _iconCondition = iconKey;
    }

    DrawUtils::cachedText(TEXT_RIGHT, TEMP_Y, formatTemp(weather.tempC), _tempCache, 5, ACCENT, BG_COLOR, ALIGN_RIGHT);
    DrawUtils::cachedText(PANEL_W / 2, CONDITION_Y, WeatherClient::conditionLabel(weather.condition), _conditionCache, 2,
                          MUTED, BG_COLOR, ALIGN_CENTER);

    const String detail = String("H") + String(weather.humidity) + "%  " +
                          String(WeatherClient::toDisplayWind(weather.windMs), 1) + WeatherClient::windUnit();
    DrawUtils::cachedText(PANEL_W / 2, DETAIL_Y, detail, _detailCache, 2, MUTED, BG_COLOR, ALIGN_CENTER);
}

/**
 * @brief Paint the forecast chrome and request a forecast
 *
 * @return void
 */
void WeatherForecastScreen::enter() {
    auto* gfx = DisplayManager::getGfx();
    gfx->fillScreen(BG_COLOR);

    _headerCache = "";
    _labelCache.fill(String());
    _rangeCache.fill(String());
    _conditionCache.fill(0xFF);

    gfx->fillRect(0, 0, PANEL_W, 30, 0x18E3);
    // Size 2 text is 16px tall; y=7 centres it vertically inside the 30px header bar.
    DrawUtils::drawText(PANEL_W / 2, 7, "FORECAST", 2, LCD_WHITE, 0x18E3, ALIGN_CENTER);

    // Fetching here rather than in tick() keeps the second HTTP request off
    // the loop for every theme that does not show a forecast.
    const bool forecastMissing = !WeatherClient::forecast().valid;
    if (forecastMissing || !_fetched || (millis() - _lastFetchMs) > REFRESH_INTERVAL_MS) {
        if (WiFiManager::isConnected()) {
            _lastAttemptMs = millis();
            if (WeatherClient::refreshForecast()) {
                _fetched = true;
                _lastFetchMs = millis();
            }
        }
    }
}

/**
 * @brief Repaint the forecast columns
 *
 * @return void
 */
void WeatherForecastScreen::tick() {
    const WeatherForecast& forecast = WeatherClient::forecast();
    const uint32_t nowMs = millis();

    // Refresh periodically when the user stays on the forecast screen, and
    // retry when WiFi becomes ready after boot.
    if (WiFiManager::isConnected()) {
        const bool dueRefresh = forecast.valid && _fetched && (nowMs - _lastFetchMs) > REFRESH_INTERVAL_MS;
        const bool dueRetry = !forecast.valid && (nowMs - _lastAttemptMs) > RETRY_INTERVAL_MS;
        if (dueRefresh || dueRetry) {
            _lastAttemptMs = nowMs;
            if (WeatherClient::refreshForecast()) {
                _fetched = true;
                _lastFetchMs = millis();
            }
        }
    }

    if (!forecast.valid) {
        DrawUtils::cachedText(PANEL_W / 2, 110, "No forecast data", _headerCache, 2, MUTED, BG_COLOR, ALIGN_CENTER);
        return;
    }

    if (_headerCache.length() != 0) {
        DrawUtils::cachedText(PANEL_W / 2, 110, "", _headerCache, 2, MUTED, BG_COLOR, ALIGN_CENTER);
    }

    const LocalTime local = TimeService::now();
    constexpr int16_t rowH = 66;
    constexpr int16_t rowTop = 40;

    for (size_t i = 0; i < FORECAST_DAYS; ++i) {
        const ForecastDay& day = forecast.days[i];
        if (!day.valid) {
            continue;
        }

        const auto rowY = static_cast<int16_t>(rowTop + (static_cast<int16_t>(i) * rowH));

        // A forecast covers a whole day, so it always uses the day artwork.
        if (day.condition != _conditionCache[i]) {
            if (!DrawUtils::weatherIcon(6, rowY, 56, day.condition, false)) {
                DrawUtils::weatherGlyph(6, rowY, 56, day.condition, BG_COLOR);
            }
            _conditionCache[i] = day.condition;
        }

        // +8/+24 rather than +6/+22: the label and range together span 40px,
        // which centres on the 56px icon's axis only from here.
        DrawUtils::cachedText(74, rowY + 8, String(forecastDayLabel(i, local)), _labelCache[i], 1, MUTED, BG_COLOR,
                              ALIGN_LEFT);

        const String range = String(roundTemp(day.maxC)) + "/" + String(roundTemp(day.minC)) +
                             String(WeatherClient::temperatureUnit());
        DrawUtils::cachedText(74, rowY + 24, range, _rangeCache[i], 3, ACCENT, BG_COLOR, ALIGN_LEFT);
    }
}

/**
 * @brief Paint the simple weather clock chrome
 *
 * @return void
 */
void SimpleWeatherClockScreen::enter() {
    DisplayManager::getGfx()->fillScreen(BG_COLOR);

    _hourCache = "";
    _minuteCache = "";
    _ampmCache = "";
    _tempCache = "";
    _lastColonVisible = true;
    _colonPainted = false;
}

/**
 * @brief Repaint the simple weather clock
 *
 * @return void
 */
void SimpleWeatherClockScreen::tick() {
    const LocalTime local = TimeService::now();
    const TimeSettings& timeCfg = configManager.settings.time;
    const WeatherNow& weather = WeatherClient::current();

    drawSplitClock(66, 6, local, timeCfg, _hourCache, _minuteCache, _lastColonVisible, _colonPainted);

    const String temp = weather.valid ? formatTemp(weather.tempC) : String("--");
    DrawUtils::cachedText(PANEL_W / 2, 140, temp, _tempCache, 4, ACCENT, BG_COLOR, ALIGN_CENTER);

    const String ampm = (timeCfg.format12h && local.valid) ? (TimeService::isPm(local) ? "PM" : "AM") : "";
    DrawUtils::cachedText(PANEL_W / 2, 188, ampm, _ampmCache, 2, MUTED, BG_COLOR, ALIGN_CENTER);
}

namespace {

constexpr uint16_t PRO_HEADER_BG = 0x10A2;
constexpr uint16_t PRO_CARD_BG = 0x18E3;
constexpr uint16_t PRO_BORDER = 0x31A6;
constexpr uint16_t PRO_GHOST = 0x18E3;
constexpr uint16_t PRO_LABEL = 0x9CD3;
constexpr uint16_t PRO_HUM_ACCENT = 0x05DF;
constexpr uint16_t PRO_WIND_ACCENT = 0x3E8A;
constexpr uint16_t PRO_PRESS_ACCENT = 0xB4DF;

constexpr uint8_t PRO_DIGIT_DASH = 10;
constexpr uint8_t PRO_DIGIT_UNSET = 0xFF;
constexpr int PRO_DECIMAL_BASE = 10;

// Condition-reactive accent colour for the Weather Clock Pro theme.
auto proAccentFor(const WeatherNow& weather) -> uint16_t {
    if (!weather.valid) {
        return 0x3DDF;  // Cool sky blue before first reading
    }
    if (weather.isNight && (weather.condition == WX_CLEAR || weather.condition == WX_PARTLY_CLOUDY)) {
        return 0x7B5F;  // Twilight indigo/periwinkle
    }
    switch (weather.condition) {
        case WX_CLEAR:
            return 0xFCA0;  // Warm solar amber
        case WX_PARTLY_CLOUDY:
            return 0x5DDF;  // Bright sky cyan
        case WX_CLOUDY:
        case WX_FOG:
            return 0x9D38;  // Soft slate silver-blue
        case WX_DRIZZLE:
        case WX_RAIN:
            return 0x2C9F;  // Crisp rain blue
        case WX_SNOW:
        case WX_SLEET:
            return 0xA7FF;  // Icy cyan-white
        case WX_THUNDER:
            return 0xFFE0;  // Electric yellow
        case WX_UNKNOWN:
        default:
            return 0xFD20;
    }
}

auto proShortWeekday(int weekday) -> const char* {
    static constexpr int DAYS_PER_WEEK = 7;
    static constexpr std::array<const char*, DAYS_PER_WEEK> SHORT_DAYS = {
        "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT",
    };
    if (weekday >= 0 && weekday < DAYS_PER_WEEK) {
        return SHORT_DAYS[static_cast<size_t>(weekday)];
    }
    return "---";
}

auto proCityLabel() -> String {
    if (configManager.settings.city.empty()) {
        return {"NO CITY"};
    }
    String city(configManager.settings.city.c_str());
    city.toUpperCase();
    constexpr unsigned int MAX_CITY_CHARS = 15;
    if (city.length() > MAX_CITY_CHARS) {
        city = city.substring(0, MAX_CITY_CHARS - 1) + ".";
    }
    return city;
}

}  // namespace

/**
 * @brief Paint the static cards and accent lines for Weather Clock Pro
 */
void WeatherClockProScreen::paintChrome(uint16_t accent) {
    auto* gfx = DisplayManager::getGfx();
    if (gfx == nullptr) {
        return;
    }

    // Top atmospheric header strip (y = 0..24)
    gfx->fillRect(0, 0, PANEL_W, 24, PRO_HEADER_BG);
    gfx->fillCircle(10, 12, 3, accent);
    gfx->drawFastHLine(0, 24, PANEL_W, PRO_BORDER);
    gfx->drawFastHLine(60, 24, 120, accent);

    // Right-side AM/PM + Seconds pills beside the rounded-segment clock
    gfx->fillRoundRect(193, 32, 37, 19, 5, PRO_CARD_BG);
    gfx->drawRoundRect(193, 32, 37, 19, 5, PRO_BORDER);
    gfx->fillRoundRect(193, 55, 37, 29, 6, PRO_CARD_BG);
    gfx->drawRoundRect(193, 55, 37, 29, 6, PRO_BORDER);

    // 60-second progress bar track (y = 90..93)
    gfx->fillRoundRect(10, 90, 220, 3, 1, PRO_CARD_BG);

    // Hero weather card (pure black inside so the 80x80 .wxi blends seamlessly)
    gfx->drawRoundRect(8, 100, 224, 86, 10, PRO_BORDER);
    gfx->fillRoundRect(227, 110, 3, 66, 1, accent);

    // Three bottom telemetry pills (y = 192..234)
    constexpr std::array<int16_t, 3> PILL_X = {8, 85, 162};
    constexpr std::array<uint16_t, 3> PILL_ACCENTS = {PRO_HUM_ACCENT, PRO_WIND_ACCENT, PRO_PRESS_ACCENT};
    for (size_t i = 0; i < PILL_X.size(); ++i) {
        gfx->fillRoundRect(PILL_X[i], 192, 70, 42, 7, PRO_CARD_BG);
        gfx->drawRoundRect(PILL_X[i], 192, 70, 42, 7, PRO_BORDER);
        gfx->fillRect(static_cast<int16_t>(PILL_X[i] + 14), 193, 42, 2, PILL_ACCENTS[i]);
    }
    DrawUtils::drawText(43, 199, "HUM %", 1, PRO_LABEL, PRO_CARD_BG, ALIGN_CENTER);

    _accentCache = accent;
    _lastSecBarW = -1;
}

/**
 * @brief Initialize Weather Clock Pro and paint its chrome
 */
void WeatherClockProScreen::enter() {
    auto* gfx = DisplayManager::getGfx();
    if (gfx != nullptr) {
        gfx->fillScreen(BG_COLOR);
    }

    _lastDigits.fill(PRO_DIGIT_UNSET);
    _lastColonVisible = true;
    _colonPainted = false;
    _lastSecBarW = -1;
    _iconCondition = 0xFF;

    _cityCache = "";
    _dateCache = "";
    _secCache = "";
    _modeCache = "";
    _tempCache = "";
    _conditionCache = "";
    _feelsCache = "";
    _humCache = "";
    _windLabelCache = "";
    _windValCache = "";
    _pressLabelCache = "";
    _pressValCache = "";
    _noDataCache = "";

    paintChrome(proAccentFor(WeatherClient::current()));
}

/**
 * @brief Paint the rounded-segment clock, seconds pill, and 60s progress bar
 */
void WeatherClockProScreen::paintClock(const LocalTime& local, uint16_t accent) {
    auto* gfx = DisplayManager::getGfx();
    if (gfx == nullptr) {
        return;
    }

    const TimeSettings& timeCfg = configManager.settings.time;
    const int hour = TimeService::displayHour(local, timeCfg.format12h);

    const std::array<uint8_t, 4> digits = {
        static_cast<uint8_t>(local.valid ? (hour / PRO_DECIMAL_BASE) : PRO_DIGIT_DASH),
        static_cast<uint8_t>(local.valid ? (hour % PRO_DECIMAL_BASE) : PRO_DIGIT_DASH),
        static_cast<uint8_t>(local.valid ? (local.minute / PRO_DECIMAL_BASE) : PRO_DIGIT_DASH),
        static_cast<uint8_t>(local.valid ? (local.minute % PRO_DECIMAL_BASE) : PRO_DIGIT_DASH),
    };

    constexpr std::array<int16_t, 4> DIGIT_X = {10, 51, 107, 148};
    for (size_t i = 0; i < digits.size(); ++i) {
        if (digits[i] != _lastDigits[i]) {
            const uint16_t foreground = (i < 2) ? timeCfg.hour_color : timeCfg.minute_color;
            DrawUtils::roundedSegDigit(DIGIT_X[i], 30, 36, 54, 7, digits[i], foreground, PRO_GHOST, BG_COLOR);
            _lastDigits[i] = digits[i];
        }
    }

    const bool colonOn = local.valid && TimeService::colonVisible(local, timeCfg.colon_blink);
    if (colonOn != _lastColonVisible || !_colonPainted) {
        _lastColonVisible = colonOn;
        _colonPainted = true;
        const uint16_t dotColor = colonOn ? accent : PRO_GHOST;
        gfx->fillCircle(97, 46, 3, dotColor);
        gfx->fillCircle(97, 68, 3, dotColor);
    }

    const String modeTag = timeCfg.format12h ? (local.valid ? (TimeService::isPm(local) ? "PM" : "AM") : "--") : "24H";
    DrawUtils::cachedText(212, 38, modeTag, _modeCache, 1, accent, PRO_CARD_BG, ALIGN_CENTER);

    std::array<char, 4> secBuf{};
    if (local.valid) {
        snprintf(secBuf.data(), secBuf.size(), "%02d", local.second);
    } else {
        snprintf(secBuf.data(), secBuf.size(), "--");
    }
    DrawUtils::cachedText(212, 62, String(secBuf.data()), _secCache, 2, timeCfg.second_color, PRO_CARD_BG,
                          ALIGN_CENTER);

    paintSecondsBar(local, accent);
}

/**
 * @brief Paint the 60-second progress strip below the clock, updating only deltas
 */
void WeatherClockProScreen::paintSecondsBar(const LocalTime& local, uint16_t accent) {
    auto* gfx = DisplayManager::getGfx();
    if (gfx == nullptr) {
        return;
    }

    const auto barW = local.valid ? static_cast<int16_t>((local.second * 220) / 59) : static_cast<int16_t>(0);
    if (barW == _lastSecBarW) {
        return;
    }

    if (_lastSecBarW < 0 || barW < _lastSecBarW) {
        gfx->fillRoundRect(10, 90, 220, 3, 1, PRO_CARD_BG);
        if (barW > 0) {
            gfx->fillRect(10, 90, barW, 3, accent);
        }
    } else {
        gfx->fillRect(static_cast<int16_t>(10 + _lastSecBarW), 90, static_cast<int16_t>(barW - _lastSecBarW), 3,
                      accent);
    }
    _lastSecBarW = barW;
}

/**
 * @brief Paint the hero weather card and bottom telemetry pills
 */
void WeatherClockProScreen::paintWeather(const WeatherNow& weather, uint16_t accent) {
    auto* gfx = DisplayManager::getGfx();
    if (gfx == nullptr) {
        return;
    }

    const String windLabel = String("WIND ") + WeatherClient::windUnit();
    const String pressLabel = String(WeatherClient::pressureUnit());
    DrawUtils::cachedText(120, 199, windLabel, _windLabelCache, 1, PRO_LABEL, PRO_CARD_BG, ALIGN_CENTER);
    DrawUtils::cachedText(197, 199, pressLabel, _pressLabelCache, 1, PRO_LABEL, PRO_CARD_BG, ALIGN_CENTER);

    if (!weather.valid) {
        if (_iconCondition != 0xFF || _tempCache.length() != 0) {
            gfx->fillRect(12, 103, 212, 80, BG_COLOR);
            _iconCondition = 0xFF;
            _tempCache = "";
            _conditionCache = "";
            _feelsCache = "";
        }
        DrawUtils::cachedText(120, 136, "Waiting for weather", _noDataCache, 1, MUTED, BG_COLOR, ALIGN_CENTER);
        DrawUtils::cachedText(43, 212, "--", _humCache, 2, MUTED, PRO_CARD_BG, ALIGN_CENTER);
        DrawUtils::cachedText(120, 212, "--", _windValCache, 2, MUTED, PRO_CARD_BG, ALIGN_CENTER);
        DrawUtils::cachedText(197, 212, "--", _pressValCache, 2, MUTED, PRO_CARD_BG, ALIGN_CENTER);
        return;
    }

    if (_noDataCache.length() != 0) {
        DrawUtils::cachedText(120, 136, "", _noDataCache, 1, MUTED, BG_COLOR, ALIGN_CENTER);
    }

    const bool night = DrawUtils::weatherIconIsNight(weather.condition, weather.isNight);
    const auto iconKey = static_cast<uint8_t>(static_cast<uint8_t>(weather.condition) | (night ? NIGHT_BIT : 0U));
    if (iconKey != _iconCondition) {
        if (!DrawUtils::weatherIcon(13, 103, ICON_BOX, weather.condition, weather.isNight)) {
            DrawUtils::weatherGlyph(13, 103, ICON_BOX, weather.condition, BG_COLOR);
        }
        _iconCondition = iconKey;
    }

    // Oversized temperature with a crisp drawn degree circle + unit
    const int tempInt = roundTemp(weather.tempC);
    const String tempKey = String(tempInt) + WeatherClient::temperatureUnit();
    if (tempKey != _tempCache) {
        gfx->fillRect(96, 106, 128, 36, BG_COLOR);
        DrawUtils::drawText(197, 108, String(tempInt), 4, LCD_WHITE, BG_COLOR, ALIGN_RIGHT);
        gfx->drawCircle(203, 114, 4, accent);
        gfx->drawCircle(203, 114, 3, accent);
        DrawUtils::drawText(210, 110, String(WeatherClient::temperatureUnit()), 2, accent, BG_COLOR, ALIGN_LEFT);
        _tempCache = tempKey;
    }

    DrawUtils::cachedText(222, 148, WeatherClient::conditionLabel(weather.condition), _conditionCache, 1, LCD_WHITE,
                          BG_COLOR, ALIGN_RIGHT);

    const String feels = String("Feels ") + String(roundTemp(weather.feelsLikeC)) + WeatherClient::temperatureUnit();
    DrawUtils::cachedText(222, 164, feels, _feelsCache, 1, PRO_LABEL, BG_COLOR, ALIGN_RIGHT);

    DrawUtils::cachedText(43, 212, String(weather.humidity), _humCache, 2, LCD_WHITE, PRO_CARD_BG, ALIGN_CENTER);

    const float windVal = WeatherClient::toDisplayWind(weather.windMs);
    const String windText = (windVal >= 100.0F) ? String(static_cast<int>(std::lround(windVal))) : String(windVal, 1);
    DrawUtils::cachedText(120, 212, windText, _windValCache, 2, LCD_WHITE, PRO_CARD_BG, ALIGN_CENTER);

    const float pressVal = WeatherClient::toDisplayPressure(weather.pressureHpa);
    const bool isInHg = (configManager.settings.weather.pressure == "inhg");
    const String pressText =
        isInHg ? String(pressVal, 1) : String(static_cast<int>(std::lround(pressVal)));
    DrawUtils::cachedText(197, 212, pressText, _pressValCache, 2, LCD_WHITE, PRO_CARD_BG, ALIGN_CENTER);
}

/**
 * @brief Repaint only changed elements of Weather Clock Pro
 */
void WeatherClockProScreen::tick() {
    const LocalTime local = TimeService::now();
    const TimeSettings& timeCfg = configManager.settings.time;
    const WeatherNow& weather = WeatherClient::current();
    const uint16_t accent = proAccentFor(weather);

    // If weather condition changed the accent colour, refresh the accent highlights.
    if (accent != _accentCache) {
        auto* gfx = DisplayManager::getGfx();
        if (gfx != nullptr) {
            gfx->fillCircle(10, 12, 3, accent);
            gfx->drawFastHLine(60, 24, 120, accent);
            gfx->fillRoundRect(227, 110, 3, 66, 1, accent);
        }
        _accentCache = accent;
        _colonPainted = false;
        _modeCache = "";
        _tempCache = "";
        _lastSecBarW = -1;
    }

    DrawUtils::cachedText(18, 8, proCityLabel(), _cityCache, 1, LCD_WHITE, PRO_HEADER_BG, ALIGN_LEFT);

    const String dateText = local.valid
                                ? (String(proShortWeekday(local.weekday)) + " " +
                                   TimeService::formatDate(local, timeCfg.date_format.c_str()))
                                : String("--- --/--/----");
    DrawUtils::cachedText(232, 8, dateText, _dateCache, 1, PRO_LABEL, PRO_HEADER_BG, ALIGN_RIGHT);

    paintClock(local, accent);
    paintWeather(weather, accent);
}

// NOLINTEND(readability-magic-numbers)
