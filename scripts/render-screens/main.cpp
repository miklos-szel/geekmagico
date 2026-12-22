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

/**
 * Renders the firmware's own screens to PNG on a desktop machine.
 *
 * The panel is write-only and the device has no RAM for a frame, so a real
 * screenshot is impossible. This links the unmodified screen, weather and
 * time sources against small stand-ins for the hardware (see shim/) and
 * captures what they would have sent to the panel.
 */

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Arduino_GFX_Library.h>
#include <LittleFS.h>
#include <Logger.h>
#include <zlib.h>
#include <functional>
#include <vector>

#include "config/ConfigManager.h"
#include "display/DisplayManager.h"
#include "display/Gif.h"
#include "net/HttpJson.h"
#include "screens/PhotoAlbumScreen.h"
#include "screens/WeatherScreens.h"
#include "storage/FileStore.h"
#include "weather/WeatherClient.h"
#include "wireless/WiFiManager.h"

namespace {

constexpr int PANEL = 240;
constexpr time_t JUNE_17_2026_UTC = 1781654400;  // Wednesday, 00:00 UTC

/**
 * @brief A panel that remembers what was drawn and how much was sent
 */
class HostPanel : public Arduino_GFX {
   public:
    HostPanel() : Arduino_GFX(PANEL, PANEL) {}

    auto begin(int32_t) -> bool override { return true; }
    void writePixelPreclipped(int16_t x, int16_t y, uint16_t color) override {
        frame[(static_cast<size_t>(y) * PANEL) + static_cast<size_t>(x)] = color;
        ++pixelsSent;
    }

    std::array<uint16_t, static_cast<size_t>(PANEL) * PANEL> frame{};
    size_t pixelsSent = 0;
};

struct Reading {
    int tempC;
    int feelsC;
    int humidity;
    int windKmh;
    int code;  // World Weather Online condition code
    bool night;
};

HostPanel panel;
uint32_t fakeMillis = 1000;
time_t fakeTime = 0;
bool wifiUp = true;
bool staleFound = false;
std::string httpBody;
std::string assetDir;
std::string pictureDir;
std::string outDir;

void put32(std::vector<uint8_t>& out, uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8) {
        out.push_back(static_cast<uint8_t>(value >> shift));
    }
}

void putChunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& body) {
    put32(out, static_cast<uint32_t>(body.size()));
    const size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), body.begin(), body.end());
    put32(out, static_cast<uint32_t>(crc32(0, out.data() + start, static_cast<uInt>(out.size() - start))));
}

void savePng(const std::string& name) {
    std::vector<uint8_t> raw;
    for (int y = 0; y < PANEL; ++y) {
        raw.push_back(0);
        for (int x = 0; x < PANEL; ++x) {
            const uint16_t color = panel.frame[static_cast<size_t>((y * PANEL) + x)];
            const int red = color >> 11;
            const int green = (color >> 5) & 0x3F;
            const int blue = color & 0x1F;
            raw.push_back(static_cast<uint8_t>((red << 3) | (red >> 2)));
            raw.push_back(static_cast<uint8_t>((green << 2) | (green >> 4)));
            raw.push_back(static_cast<uint8_t>((blue << 3) | (blue >> 2)));
        }
    }

    uLongf packedLen = compressBound(raw.size());
    std::vector<uint8_t> packed(packedLen);
    compress2(packed.data(), &packedLen, raw.data(), raw.size(), Z_BEST_COMPRESSION);
    packed.resize(packedLen);

    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<uint8_t> head;
    put32(head, PANEL);
    put32(head, PANEL);
    head.insert(head.end(), {8, 2, 0, 0, 0});
    putChunk(png, "IHDR", head);
    putChunk(png, "IDAT", packed);
    putChunk(png, "IEND", {});

    const std::string path = outDir + "/" + name + ".png";
    FILE* file = fopen(path.c_str(), "wb");
    if (file == nullptr || fwrite(png.data(), 1, png.size(), file) != png.size()) {
        fprintf(stderr, "Cannot write %s\n", path.c_str());
        exit(1);
    }
    fclose(file);
}

void setClock(int hour, int minute, int second) {
    fakeTime = JUNE_17_2026_UTC + (hour * 3600) + (minute * 60) + second;
}

/** @brief Feed a reading through the real wttr.in parser */
void setWeather(const Reading& now) {
    JsonDocument doc;
    JsonObject cur = doc["current_condition"].add<JsonObject>();
    cur["temp_C"] = std::to_string(now.tempC);
    cur["FeelsLikeC"] = std::to_string(now.feelsC);
    cur["humidity"] = std::to_string(now.humidity);
    cur["pressure"] = "1016";
    cur["windspeedKmph"] = std::to_string(now.windKmh);
    cur["weatherCode"] = std::to_string(now.code);
    cur["weatherDesc"][0]["value"] = "Sample";
    cur["weatherIconUrl"][0]["value"] = now.night ? "http://example.com/night.png" : "http://example.com/day.png";

    const std::array<int, FORECAST_DAYS> codes = {now.code, 116, 302};
    for (int day = 0; day < FORECAST_DAYS; ++day) {
        JsonObject item = doc["weather"].add<JsonObject>();
        item["maxtempC"] = std::to_string(now.tempC + 3 - day);
        item["mintempC"] = std::to_string(now.tempC - 6 - day);
        item["hourly"][0]["weatherCode"] = std::to_string(codes[static_cast<size_t>(day)]);
    }

    httpBody.clear();
    serializeJson(doc, httpBody);
    if (!WeatherClient::refreshNow()) {
        fprintf(stderr, "Sample weather was rejected: %s\n", WeatherClient::lastStatus().c_str());
        exit(1);
    }
}

void render(Screen& screen, const std::string& name) {
    panel.pixelsSent = 0;
    screen.enter();
    screen.tick();
    savePng(name);
    printf("%-24s %7zu px\n", name.c_str(), panel.pixelsSent);
}

/** @brief Pixels sent by one tick, which is what shows up as flicker */
void reportTick(Screen& screen, const char* what) {
    panel.pixelsSent = 0;
    screen.tick();
    printf("  tick: %-22s %7zu px\n", what, panel.pixelsSent);
}

/** @brief An incrementally updated panel must equal one painted from scratch */
void checkIncremental(Screen& screen, const char* what) {
    screen.tick();
    const auto incremental = panel.frame;
    screen.enter();
    screen.tick();

    int stale = 0;
    int left = PANEL;
    int top = PANEL;
    int right = 0;
    int bottom = 0;
    for (int i = 0; i < PANEL * PANEL; ++i) {
        if (incremental[static_cast<size_t>(i)] != panel.frame[static_cast<size_t>(i)]) {
            ++stale;
            left = min(left, i % PANEL);
            right = max(right, i % PANEL);
            top = min(top, i / PANEL);
            bottom = max(bottom, i / PANEL);
        }
    }
    if (stale != 0) {
        printf("  STALE: %d px in (%d,%d)-(%d,%d) after %s\n", stale, left, top, right, bottom, what);
        staleFound = true;
    }
}

}  // namespace

// ------------------------------------------------- stand-ins for the firmware

auto hostMillis() -> uint32_t { return fakeMillis; }
auto hostTime() -> time_t { return fakeTime; }

fs::FS LittleFS;
auto fs::FS::open(const char* path, const char* mode) -> fs::File {
    const std::string wanted(path);
    const bool picture = wanted.rfind("/image/", 0) == 0;
    return File(fopen(((picture ? pictureDir + wanted.substr(6) : assetDir + wanted)).c_str(), mode));
}

void Logger::log(LogLevel, const char* message, const char*) { fprintf(stderr, "log: %s\n", message); }

SecureStorage::SecureStorage(size_t) {}
ConfigManager::ConfigManager(const char* name) : filename(name) {}
auto ConfigManager::save() -> bool { return true; }
ConfigManager configManager;

auto WiFiManager::isConnected() -> bool { return wifiUp; }
auto DisplayManager::getGfx() -> Arduino_GFX* { return &panel; }
auto DisplayManager::playGifFullScreen(const String&, uint32_t) -> bool { return false; }
auto DisplayManager::stopGifQuiet() -> bool { return true; }
auto Gif::hasEnoughHeap() -> bool { return true; }

auto FileStore::count(const char*) -> uint16_t { return 1; }
auto FileStore::indexOf(const char*, const char*) -> uint16_t { return 0; }
auto FileStore::nameAt(const char*, uint16_t, String& out) -> bool {
    out = "sample.jpg";
    return true;
}

auto HttpJson::fetchFiltered(const String&, JsonDocument& filter, JsonDocument& doc, String& status) -> bool {
    status = "ok";
    return deserializeJson(doc, httpBody, DeserializationOption::Filter(filter)) == DeserializationError::Ok;
}

auto main(int argc, char** argv) -> int {
    if (argc != 4) {
        fprintf(stderr, "usage: %s <data dir> <picture dir> <output dir>\n", argv[0]);
        return 2;
    }
    assetDir = argv[1];
    pictureDir = argv[2];
    outDir = argv[3];

    ClockProScreen pro;
    ClockForecastScreen forecast;
    ClockFrameScreen frame;
    ClockMinimalScreen minimal;
    PhotoAlbumScreen album;
    const std::array<std::pair<Screen*, std::string>, 4> clocks = {{{&pro, "weather-clock-pro"},
                                                                    {&forecast, "weather-clock-forecast"},
                                                                    {&frame, "weather-clock-frame"},
                                                                    {&minimal, "weather-clock-minimal"}}};

    Settings& cfg = configManager.settings;
    cfg.city = "Vienna";
    cfg.time.tz_mode = "manual";
    const uint8_t defaultSeconds = cfg.display.seconds_mask;

    const Reading sunny = {24, 25, 48, 11, 113, false};
    const Reading night = {16, 15, 67, 6, 113, true};
    const Reading rain = {13, 11, 88, 27, 302, false};
    const Reading arctic = {-24, -31, 100, 104, 116, false};

    setClock(10, 8, 36);
    for (const auto& [screen, name] : clocks) {
        render(*screen, name + "-no-data");
    }
    setWeather(sunny);
    for (const auto& [screen, name] : clocks) {
        render(*screen, name);
    }
    render(album, "photo-album");

    setWeather(rain);
    setClock(17, 42, 12);
    for (const auto& [screen, name] : clocks) {
        render(*screen, name + "-rain");
    }
    setWeather(night);
    setClock(21, 30, 48);
    for (const auto& [screen, name] : clocks) {
        render(*screen, name + "-night");
    }

    // Everything on, with the widest values, then walk one screen through a
    // sequence of changes and compare it with a fresh paint after each.
    cfg.display.seconds_mask = 0xFF;
    for (const auto& [screen, name] : clocks) {
        printf("%s\n", name.c_str());
        cfg.time.format12h = false;
        setWeather(sunny);
        setClock(20, 8, 58);
        screen->enter();
        screen->tick();
        setClock(20, 8, 59);
        reportTick(*screen, "next second");
        setClock(20, 9, 0);
        reportTick(*screen, "next minute");
        checkIncremental(*screen, "minute change");
        setWeather(arctic);
        setClock(0, 0, 30);
        checkIncremental(*screen, "extreme cold at midnight");
        savePng(name + "-extreme");
        wifiUp = false;
        checkIncremental(*screen, "WiFi loss");
        wifiUp = true;
        setWeather(night);
        setClock(21, 5, 10);
        checkIncremental(*screen, "nightfall");
        cfg.time.format12h = true;
        render(*screen, name + "-12h-seconds");
    }
    cfg.time.format12h = false;
    cfg.display.seconds_mask = defaultSeconds;

    return staleFound ? 1 : 0;
}
