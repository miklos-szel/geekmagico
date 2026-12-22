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

extern ConfigManager configManager;

namespace {

constexpr uint16_t BLACK = 0x0000;
constexpr uint16_t WHITE = 0xFFFF;
constexpr uint16_t MUTED = 0x8CB4;
constexpr uint16_t CARD = 0x10C3;
constexpr uint16_t CARD_TODAY = 0x2125;
constexpr uint16_t TRACK = 0x2146;
constexpr uint16_t HUMIDITY = 0x4D1F;
constexpr uint16_t WIND = 0x566F;
constexpr uint16_t STALE = 0xFCC0;

constexpr uint8_t SECONDS_PER_MINUTE = 60;
constexpr const char* NO_VALUE = "--";

/**
 * @brief Colour that reflects the current conditions
 */
auto accentFor(const WeatherNow& weather) -> uint16_t {
    constexpr uint16_t SKY = 0x5DDF;
    constexpr uint16_t TWILIGHT = 0x8C1F;
    constexpr uint16_t SUN = 0xFD25;
    constexpr uint16_t SLATE = 0x9D38;
    constexpr uint16_t RAIN = 0x4D1F;
    constexpr uint16_t ICE = 0xA7FF;
    constexpr uint16_t BOLT = 0xFFE0;

    if (!weather.valid) {
        return SKY;
    }
    if (DrawUtils::weatherIconIsNight(weather.condition, weather.isNight)) {
        return TWILIGHT;
    }

    switch (weather.condition) {
        case WX_CLEAR:
            return SUN;
        case WX_CLOUDY:
        case WX_FOG:
            return SLATE;
        case WX_DRIZZLE:
        case WX_RAIN:
            return RAIN;
        case WX_SNOW:
        case WX_SLEET:
            return ICE;
        case WX_THUNDER:
            return BOLT;
        case WX_PARTLY_CLOUDY:
        case WX_UNKNOWN:
        default:
            return SKY;
    }
}

/**
 * @brief Whole degrees in the configured unit
 */
auto wholeDegrees(float celsius) -> String {
    return String(static_cast<int>(std::lround(WeatherClient::toDisplayTemp(celsius))));
}

auto degreesWithSign(float celsius) -> String { return wholeDegrees(celsius) + String(SmoothText::DEGREE); }

/**
 * @brief Wind without its unit; one decimal only where whole numbers are coarse
 */
auto windValue(const WeatherNow& weather) -> String {
    constexpr float WHOLE_NUMBERS_FROM = 10.0F;
    if (!weather.valid) {
        return NO_VALUE;
    }

    const float wind = WeatherClient::toDisplayWind(weather.windMs);
    const bool metersPerSecond = configManager.settings.weather.wind == "ms";
    String text(wind, (metersPerSecond && wind < WHOLE_NUMBERS_FROM) ? 1U : 0U);
    return text;
}

auto windLabel() -> const char* {
    const std::string& unit = configManager.settings.weather.wind;
    if (unit == "kmh") {
        return "KM/H";
    }
    return (unit == "mph") ? "MPH" : "M/S";
}

auto humidityValue(const WeatherNow& weather) -> String {
    return weather.valid ? String(weather.humidity) + "%" : String(NO_VALUE);
}

auto conditionText(const WeatherNow& weather) -> String {
    return weather.valid ? WeatherClient::conditionLabel(weather.condition) : "No data";
}

auto weekdayName(int weekday) -> const char* {
    static constexpr std::array<const char*, 7> DAYS = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    return DAYS[static_cast<size_t>(weekday) % DAYS.size()];
}

auto monthName(int month) -> const char* {
    static constexpr std::array<const char*, 12> MONTHS = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN",
                                                           "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
    return MONTHS[static_cast<size_t>(month - 1) % MONTHS.size()];
}

/**
 * @brief AM or PM, empty on a 24-hour clock
 */
auto meridiem(const LocalTime& local) -> const char* {
    if (!configManager.settings.time.format12h || !local.valid) {
        return "";
    }
    return TimeService::isPm(local) ? "PM" : "AM";
}

// Panel is a fixed 240x240, so the layouts are written as literal geometry.
// NOLINTBEGIN(readability-magic-numbers)

void dropMark(int16_t centerX, int16_t centerY) {
    auto* gfx = DisplayManager::getGfx();
    gfx->fillTriangle(centerX, static_cast<int16_t>(centerY - 8), static_cast<int16_t>(centerX - 4), centerY,
                      static_cast<int16_t>(centerX + 4), centerY, HUMIDITY);
    gfx->fillCircle(centerX, static_cast<int16_t>(centerY + 2), 5, HUMIDITY);
}

void windMark(int16_t leftX, int16_t centerY) {
    auto* gfx = DisplayManager::getGfx();
    gfx->fillRect(leftX, static_cast<int16_t>(centerY - 6), 12, 2, WIND);
    gfx->fillRect(leftX, static_cast<int16_t>(centerY - 1), 15, 2, WIND);
    gfx->fillRect(leftX, static_cast<int16_t>(centerY + 4), 9, 2, WIND);
}

}  // namespace

/**
 * @brief Clear the panel and forget what was on it
 *
 * @return void
 */
void WeatherClockBase::enter() {
    auto* gfx = DisplayManager::getGfx();
    if (gfx == nullptr) {
        return;
    }

    gfx->fillScreen(BLACK);
    _accent = accentFor(WeatherClient::current());
    _fields.fill(String());
    _colonState = 0;
    _secondsShown = 0;
    paintChrome();

    if ((configManager.settings.display.seconds_mask & (1U << themeId())) != 0) {
        paintSeconds(0, SECONDS_PER_MINUTE, false);
    }
}

/**
 * @brief Repaint whatever changed since the last tick
 *
 * @return void
 */
void WeatherClockBase::tick() {
    if (DisplayManager::getGfx() == nullptr) {
        return;
    }

    const LocalTime local = TimeService::now();
    const WeatherNow& weather = WeatherClient::current();

    const uint16_t newAccent = accentFor(weather);
    const bool recolor = newAccent != _accent;
    if (recolor) {
        _accent = newAccent;
        _fields.fill(String());
        _colonState = 0;
    }

    paintFields(local, weather);

    if (local.valid && (configManager.settings.display.seconds_mask & (1U << themeId())) != 0) {
        const auto second = static_cast<uint8_t>(local.second);
        if (second < _secondsShown) {
            paintSeconds(second, _secondsShown, false);
            _secondsShown = second;
        }
        if (recolor) {
            paintSeconds(0, second, true);
        } else if (second > _secondsShown) {
            paintSeconds(_secondsShown, second, true);
        }
        _secondsShown = second;
    }

    // Last, because a due fetch blocks for as long as the server takes.
    WeatherClient::ensureForecast();
}

/**
 * @brief Record a field's value and report whether it needs repainting
 *
 * @param field Index of the field
 * @param value What it should show
 *
 * @return true when the panel shows something else
 */
// NOLINTNEXTLINE(readability-convert-member-functions-to-static): it writes _fields
auto WeatherClockBase::changed(size_t field, const String& value) -> bool {
    // An empty cache means "nothing painted yet", so it must never match.
    const String key = String('=') + value;
    const bool differs = _fields.at(field) != key;
    if (differs) {
        _fields.at(field) = key;
    }

    return differs;
}

/**
 * @brief The user's seconds colour; white, the default, follows the weather
 */
auto WeatherClockBase::secondsColor() const -> uint16_t {
    const uint16_t chosen = configManager.settings.time.second_color;
    return (chosen == WHITE) ? _accent : chosen;
}

/**
 * @brief Paint HH:MM and its colon
 */
void WeatherClockBase::paintClock(size_t field, const ClockStyle& style, const LocalTime& local) {
    const TimeSettings& cfg = configManager.settings.time;

    std::array<char, 4> hour{};
    std::array<char, 4> minute{};
    if (local.valid) {
        snprintf(hour.data(), hour.size(), cfg.format12h ? "%d" : "%02d",
                 TimeService::displayHour(local, cfg.format12h));
        snprintf(minute.data(), minute.size(), "%02d", local.minute);
    } else {
        snprintf(hour.data(), hour.size(), NO_VALUE);
        snprintf(minute.data(), minute.size(), NO_VALUE);
    }

    if (changed(field, String(hour.data()) + ":" + minute.data())) {
        const uint16_t minuteColor =
            (style.minutesInAccent && cfg.minute_color == WHITE) ? _accent : cfg.minute_color;
        const std::array<TextRun, 2> runs = {{{hour.data(), cfg.hour_color}, {minute.data(), minuteColor, style.colonGap}}};
        const int16_t startX = SmoothText::draw(*style.font, style.slot, runs.data(), runs.size(), style.align, BLACK);
        _colonX = static_cast<int16_t>(startX + SmoothText::width(*style.font, runs.data(), 1) + (style.colonGap / 2));
        _colonState = 0;
    }

    constexpr uint8_t COLON_ON = 1;
    constexpr uint8_t COLON_OFF = 2;
    const uint8_t state = TimeService::colonVisible(local, cfg.colon_blink) ? COLON_ON : COLON_OFF;
    if (state != _colonState) {
        _colonState = state;
        const uint16_t color = (state == COLON_ON) ? _accent : BLACK;
        DisplayManager::getGfx()->fillCircle(_colonX, style.upperDotY, style.dotRadius, color);
        DisplayManager::getGfx()->fillCircle(_colonX, style.lowerDotY, style.dotRadius, color);
    }
}

/**
 * @brief Paint a weather icon, or clear its slot when there is no reading
 */
void WeatherClockBase::paintIcon(size_t field, int16_t xPos, int16_t yPos, int16_t size, uint8_t condition, bool night,
                                 uint16_t background) {
    const bool nightArt = DrawUtils::weatherIconIsNight(condition, night);
    if (!changed(field, String(condition) + (nightArt ? "n" : "d"))) {
        return;
    }

    if (condition == WX_UNKNOWN) {
        DisplayManager::getGfx()->fillRect(xPos, yPos, size, size, background);
    } else if (!DrawUtils::weatherIcon(xPos, yPos, size, condition, night, background)) {
        DrawUtils::weatherGlyph(xPos, yPos, size, condition, background);
    }
}

/**
 * @brief Paint the temperature with a drawn degree ring in the accent colour
 */
void WeatherClockBase::paintTemperature(size_t field, const SmoothFont& font, const TextSlot& slot,
                                        const WeatherNow& weather, uint16_t background) {
    constexpr int16_t RING_RADIUS = 5;
    constexpr int16_t RING_GAP = 2;

    const String value = weather.valid ? wholeDegrees(weather.tempC) : String(NO_VALUE);
    if (!changed(field, value)) {
        return;
    }

    const TextRun run = {value.c_str(), WHITE};
    SmoothText::draw(font, slot, &run, 1, SlotAlign::LEFT, background);

    if (weather.valid) {
        const auto ringX =
            static_cast<int16_t>(slot.x + SmoothText::width(font, &run, 1) + RING_GAP + RING_RADIUS);
        const auto ringY = static_cast<int16_t>(slot.y + RING_RADIUS + 1);
        DisplayManager::getGfx()->fillCircle(ringX, ringY, RING_RADIUS, _accent);
        DisplayManager::getGfx()->fillCircle(ringX, ringY, RING_RADIUS - 2, background);
    }
}

/**
 * @brief Paint one line of text in a single colour
 */
void WeatherClockBase::paintText(size_t field, const SmoothFont& font, const TextSlot& slot, const String& text,
                                 uint16_t color, SlotAlign align, uint16_t background) {
    if (changed(field, text)) {
        const TextRun run = {text.c_str(), color};
        SmoothText::draw(font, slot, &run, 1, align, background);
    }
}

/**
 * @brief Paint "WED 17 JUN", month first when the date format says so
 */
void WeatherClockBase::paintDate(size_t field, const TextSlot& slot, const LocalTime& local, uint16_t color,
                                 SlotAlign align) {
    constexpr uint8_t WORD_GAP = 8;

    String date;
    const char* weekday = "";
    if (local.valid) {
        weekday = weekdayName(local.weekday);
        const String day = String(local.day);
        const bool monthFirst = configManager.settings.time.date_format == "MM/DD/YYYY";
        date = monthFirst ? String(monthName(local.month)) + " " + day : day + " " + monthName(local.month);
    }

    if (changed(field, date + meridiem(local))) {
        const std::array<TextRun, 3> runs = {
            {{weekday, color}, {date.c_str(), color, WORD_GAP}, {meridiem(local), _accent, WORD_GAP}}};
        const uint8_t count = (meridiem(local)[0] == '\0') ? 2 : 3;
        SmoothText::draw(ClockFonts::TEXT, slot, runs.data(), count, align, BLACK);
    }
}

/**
 * @brief Amber dot while the weather on screen is out of date
 */
void WeatherClockBase::paintStaleMark(size_t field, int16_t xPos, int16_t yPos) {
    const bool stale = WeatherClient::isStale();
    if (changed(field, stale ? "1" : "0")) {
        DisplayManager::getGfx()->fillCircle(xPos, yPos, 3, stale ? STALE : BLACK);
    }
}

/**
 * @brief Seconds as a bar that fills over the minute
 */
void WeatherClockBase::paintSecondsBar(int16_t xPos, int16_t yPos, int16_t width, int16_t height, uint8_t from,
                                       uint8_t until, bool lit) const {
    const auto start = static_cast<int16_t>((width * from) / SECONDS_PER_MINUTE);
    const auto end = static_cast<int16_t>((width * until) / SECONDS_PER_MINUTE);
    DisplayManager::getGfx()->fillRect(static_cast<int16_t>(xPos + start), yPos, static_cast<int16_t>(end - start),
                                       height, lit ? secondsColor() : TRACK);
}

// ------------------------------------------------------------------ Pro

void ClockProScreen::paintChrome() {
    auto* gfx = DisplayManager::getGfx();
    gfx->fillRoundRect(6, 114, 228, 82, 12, CARD);
    gfx->fillRoundRect(6, 202, 74, 34, 9, CARD);
    gfx->fillRoundRect(83, 202, 78, 34, 9, CARD);
    gfx->fillRoundRect(164, 202, 70, 34, 9, CARD);
}

void ClockProScreen::paintSeconds(uint8_t from, uint8_t until, bool lit) {
    paintSecondsBar(8, 105, 224, 3, from, until, lit);
}

void ClockProScreen::paintFields(const LocalTime& local, const WeatherNow& weather) {
    enum Field : uint8_t { DATE, CLOCK, MARK, ICON, TEMP, TEXT, HIGH_TEMP, LOW_TEMP, FEELS, HUM, SPEED, L1, L2, L3, ARROWS };
    static constexpr ClockStyle CLOCK_STYLE = {
        &ClockFonts::CLOCK_LARGE, {0, 40, 240, 56, 93}, SlotAlign::CENTER, 20, 5, 56, 79, false};

    paintDate(DATE, {20, 8, 200, 18, 22}, local, MUTED, SlotAlign::CENTER);
    paintStaleMark(MARK, 12, 16);
    paintClock(CLOCK, CLOCK_STYLE, local);

    paintIcon(ICON, 16, 127, 56, weather.valid ? weather.condition : WX_UNKNOWN, weather.isNight, CARD);
    paintTemperature(TEMP, ClockFonts::TEMPERATURE, {84, 123, 98, 34, 156}, weather, CARD);
    paintText(TEXT, ClockFonts::TEXT, {84, 170, 144, 18, 184}, conditionText(weather), MUTED, SlotAlign::LEFT, CARD);

    const ForecastDay& today = WeatherClient::forecast().days[0];
    const bool known = weather.valid && today.valid;
    const TextSlot highSlot = {191, 124, 37, 16, 138};
    const TextSlot lowSlot = {191, 145, 37, 16, 159};
    if (changed(ARROWS, known ? "1" : "0")) {
        auto* gfx = DisplayManager::getGfx();
        gfx->fillTriangle(183, 135, 189, 135, 186, 129, known ? accent() : CARD);
        gfx->fillTriangle(183, 151, 189, 151, 186, 157, known ? MUTED : CARD);
    }
    paintText(HIGH_TEMP, ClockFonts::TEXT, highSlot, known ? degreesWithSign(today.maxC) : String(), WHITE,
              SlotAlign::RIGHT, CARD);
    paintText(LOW_TEMP, ClockFonts::TEXT, lowSlot, known ? degreesWithSign(today.minC) : String(), MUTED,
              SlotAlign::RIGHT, CARD);

    paintText(L1, ClockFonts::LABEL, {10, 210, 33, 18, 224}, "FEELS", accent(), SlotAlign::LEFT, CARD);
    paintText(FEELS, ClockFonts::TEXT, {43, 210, 35, 18, 225},
              weather.valid ? degreesWithSign(weather.feelsLikeC) : String(NO_VALUE), WHITE, SlotAlign::RIGHT, CARD);
    paintText(L2, ClockFonts::LABEL, {87, 210, 27, 18, 224}, "HUM", HUMIDITY, SlotAlign::LEFT, CARD);
    paintText(HUM, ClockFonts::TEXT, {114, 210, 45, 18, 225}, humidityValue(weather), WHITE, SlotAlign::RIGHT, CARD);
    paintText(L3, ClockFonts::LABEL, {168, 210, 31, 18, 224}, windLabel(), WIND, SlotAlign::LEFT, CARD);
    paintText(SPEED, ClockFonts::TEXT, {199, 210, 33, 18, 225}, windValue(weather), WHITE, SlotAlign::RIGHT, CARD);
}

// ------------------------------------------------------------- Forecast

void ClockForecastScreen::paintChrome() {
    auto* gfx = DisplayManager::getGfx();
    for (int16_t day = 0; day < FORECAST_DAYS; ++day) {
        gfx->fillRoundRect(static_cast<int16_t>(4 + (day * 79)), 158, 74, 78, 10, (day == 0) ? CARD_TODAY : CARD);
    }
    dropMark(186, 98);
    windMark(181, 131);
}

void ClockForecastScreen::paintSeconds(uint8_t from, uint8_t until, bool lit) {
    paintSecondsBar(8, 66, 224, 3, from, until, lit);
}

void ClockForecastScreen::paintDay(uint8_t index, const LocalTime& local) {
    constexpr size_t FIRST_FIELD = 7;
    constexpr size_t FIELDS_PER_DAY = 3;

    const ForecastDay& day = WeatherClient::forecast().days[index];
    const auto left = static_cast<int16_t>(4 + (index * 79));
    const uint16_t card = (index == 0) ? CARD_TODAY : CARD;
    const size_t field = FIRST_FIELD + (index * FIELDS_PER_DAY);
    const TextSlot rangeSlot = {static_cast<int16_t>(left + 2), 214, 70, 17, 228};

    const char* label = "TODAY";
    if (index != 0) {
        label = local.valid ? weekdayName(local.weekday + index) : NO_VALUE;
    }
    paintText(field, ClockFonts::LABEL, {static_cast<int16_t>(left + 8), 163, 58, 11, 172}, label,
              (index == 0) ? accent() : MUTED, SlotAlign::CENTER, card);
    paintIcon(field + 1, static_cast<int16_t>(left + 17), 174, 40, day.valid ? day.condition : WX_UNKNOWN, false,
              card);

    const String high = day.valid ? wholeDegrees(day.maxC) : String(NO_VALUE);
    const String low = day.valid ? wholeDegrees(day.minC) : String();
    if (changed(field + 2, high + "/" + low)) {
        const String highSign = high + String(SmoothText::DEGREE);
        const String lowSign = low + String(SmoothText::DEGREE);
        const std::array<TextRun, 2> full = {{{highSign.c_str(), WHITE}, {lowSign.c_str(), MUTED, 5}}};
        const std::array<TextRun, 2> bare = {{{high.c_str(), WHITE}, {low.c_str(), MUTED, 5}}};
        // Three-digit or negative pairs only fit without their degree signs.
        const bool fits = SmoothText::width(ClockFonts::TEXT, full.data(), full.size()) <= rangeSlot.width;
        SmoothText::draw(ClockFonts::TEXT, rangeSlot, (day.valid && fits) ? full.data() : bare.data(), full.size(),
                         SlotAlign::CENTER, card);
    }
}

void ClockForecastScreen::paintFields(const LocalTime& local, const WeatherNow& weather) {
    enum Field : uint8_t { CLOCK, WEEKDAY, DAY, ICON, TEMP, FEELS, DETAILS };
    static constexpr ClockStyle CLOCK_STYLE = {
        &ClockFonts::CLOCK_MEDIUM, {6, 14, 176, 44, 56}, SlotAlign::LEFT, 14, 4, 27, 45, false};

    paintClock(CLOCK, CLOCK_STYLE, local);

    // The stale mark shares the weekday's field to stay within FIELD_COUNT.
    const bool stale = WeatherClient::isStale();
    const char* weekday = local.valid ? weekdayName(local.weekday) : "";
    if (changed(WEEKDAY, String(weekday) + (stale ? "!" : ""))) {
        const TextRun run = {weekday, stale ? STALE : accent()};
        SmoothText::draw(ClockFonts::TEXT, {186, 14, 48, 18, 28}, &run, 1, SlotAlign::RIGHT, BLACK);
    }
    const String day = local.valid ? String(local.day) : String();
    if (changed(DAY, day + meridiem(local))) {
        const std::array<TextRun, 2> runs = {{{day.c_str(), WHITE}, {meridiem(local), MUTED, 5}}};
        const uint8_t count = (meridiem(local)[0] == '\0') ? 1 : 2;
        SmoothText::draw(ClockFonts::TEXT, {182, 40, 52, 18, 54}, runs.data(), count, SlotAlign::RIGHT, BLACK);
    }

    paintIcon(ICON, 2, 73, 80, weather.valid ? weather.condition : WX_UNKNOWN, weather.isNight, BLACK);
    paintTemperature(TEMP, ClockFonts::TEMPERATURE, {82, 80, 98, 34, 113}, weather, BLACK);
    paintText(FEELS, ClockFonts::TEXT, {82, 124, 97, 18, 138},
              weather.valid ? String("Feels ") + degreesWithSign(weather.feelsLikeC) : conditionText(weather), MUTED,
              SlotAlign::LEFT, BLACK);

    const String humidity = humidityValue(weather);
    const String wind = windValue(weather);
    if (changed(DETAILS, humidity + wind)) {
        const TextRun humidityRun = {humidity.c_str(), WHITE};
        const TextRun windRun = {wind.c_str(), WHITE};
        SmoothText::draw(ClockFonts::TEXT, {191, 90, 46, 18, 104}, &humidityRun, 1, SlotAlign::RIGHT, BLACK);
        SmoothText::draw(ClockFonts::TEXT, {198, 124, 39, 18, 138}, &windRun, 1, SlotAlign::RIGHT, BLACK);
    }

    for (uint8_t index = 0; index < FORECAST_DAYS; ++index) {
        paintDay(index, local);
    }
}

// ---------------------------------------------------------------- Frame

void ClockFrameScreen::paintChrome() {
    dropMark(116, 212);
    windMark(174, 213);
}

/**
 * @brief Sixty dashes clockwise around the edge, starting at twelve o'clock
 */
void ClockFrameScreen::paintSeconds(uint8_t from, uint8_t until, bool lit) {
    constexpr int16_t SIDE = 240;
    constexpr int16_t PITCH = 16;  // Four sides of 240 over sixty dashes
    constexpr int16_t DASH = 12;
    constexpr int16_t THICK = 4;
    constexpr int16_t INSET = 2;
    constexpr int16_t FAR_EDGE = SIDE - INSET - THICK;
    constexpr int16_t MARGIN = (PITCH - DASH) / 2;

    auto* gfx = DisplayManager::getGfx();
    const uint16_t color = lit ? secondsColor() : TRACK;

    for (uint8_t index = from; index < until; ++index) {
        // Half a side ahead, so second zero sits at the top centre.
        const auto along = static_cast<int16_t>(((index * PITCH) + (SIDE / 2)) % (4 * SIDE));
        const auto offset = static_cast<int16_t>((along % SIDE) + MARGIN);
        const auto mirrored = static_cast<int16_t>(SIDE - offset - DASH);

        switch (along / SIDE) {
            case 0:
                gfx->fillRect(offset, INSET, DASH, THICK, color);
                break;
            case 1:
                gfx->fillRect(FAR_EDGE, offset, THICK, DASH, color);
                break;
            case 2:
                gfx->fillRect(mirrored, FAR_EDGE, DASH, THICK, color);
                break;
            default:
                gfx->fillRect(INSET, mirrored, THICK, DASH, color);
                break;
        }
    }
}

void ClockFrameScreen::paintFields(const LocalTime& local, const WeatherNow& weather) {
    enum Field : uint8_t { DATE, CLOCK, MARK, ICON, TEMP, TEXT, RANGE, HUM, SPEED };
    static constexpr ClockStyle CLOCK_STYLE = {
        &ClockFonts::CLOCK_LARGE, {8, 46, 224, 56, 99}, SlotAlign::CENTER, 18, 5, 62, 85, true};

    paintDate(DATE, {30, 18, 180, 18, 32}, local, MUTED, SlotAlign::CENTER);
    paintStaleMark(MARK, 20, 26);
    paintClock(CLOCK, CLOCK_STYLE, local);

    paintIcon(ICON, 18, 110, 80, weather.valid ? weather.condition : WX_UNKNOWN, weather.isNight, BLACK);
    paintTemperature(TEMP, ClockFonts::TEMPERATURE, {110, 122, 110, 34, 155}, weather, BLACK);
    paintText(TEXT, ClockFonts::TEXT, {110, 166, 120, 18, 180}, conditionText(weather), MUTED, SlotAlign::LEFT, BLACK);

    const ForecastDay& today = WeatherClient::forecast().days[0];
    const String range = (weather.valid && today.valid)
                             ? degreesWithSign(today.maxC) + " / " + degreesWithSign(today.minC)
                             : String();
    paintText(RANGE, ClockFonts::TEXT, {14, 204, 92, 18, 218}, range, WHITE, SlotAlign::LEFT, BLACK);
    paintText(HUM, ClockFonts::TEXT, {126, 204, 46, 18, 218}, humidityValue(weather), WHITE, SlotAlign::LEFT, BLACK);
    paintText(SPEED, ClockFonts::TEXT, {194, 204, 34, 18, 218}, windValue(weather), WHITE, SlotAlign::LEFT, BLACK);
}

// -------------------------------------------------------------- Minimal

void ClockMinimalScreen::paintChrome() {}

void ClockMinimalScreen::paintSeconds(uint8_t from, uint8_t until, bool lit) {
    paintSecondsBar(20, 138, 200, 2, from, until, lit);
}

void ClockMinimalScreen::paintFields(const LocalTime& local, const WeatherNow& weather) {
    enum Field : uint8_t { CLOCK, DATE, MARK, ICON, TEMP, TEXT };
    static constexpr ClockStyle CLOCK_STYLE = {
        &ClockFonts::CLOCK_LIGHT, {0, 28, 240, 60, 86}, SlotAlign::CENTER, 20, 5, 48, 76, false};

    paintClock(CLOCK, CLOCK_STYLE, local);
    paintDate(DATE, {20, 104, 200, 18, 118}, local, accent(), SlotAlign::CENTER);
    paintStaleMark(MARK, 12, 12);

    paintIcon(ICON, 14, 150, 80, weather.valid ? weather.condition : WX_UNKNOWN, weather.isNight, BLACK);
    paintTemperature(TEMP, ClockFonts::TEMPERATURE_LIGHT, {110, 158, 122, 38, 194}, weather, BLACK);

    String detail = conditionText(weather);
    const ForecastDay& today = WeatherClient::forecast().days[0];
    if (weather.valid && today.valid && weather.condition != WX_PARTLY_CLOUDY) {
        detail += String(" ") + degreesWithSign(today.maxC) + "/" + degreesWithSign(today.minC);
    }
    paintText(TEXT, ClockFonts::TEXT, {110, 206, 128, 18, 220}, detail, MUTED, SlotAlign::LEFT, BLACK);
}

// NOLINTEND(readability-magic-numbers)
