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

// Host stand-in for the parts of the ESP8266 Arduino core the screens use.
#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

#define PROGMEM
#define PGM_P const char*
#define F(text) (text)
#define strncpy_P strncpy
#define memcpy_P memcpy
#define pgm_read_byte(addr) (*reinterpret_cast<const unsigned char*>(addr))
#define pgm_read_ptr(addr) (*reinterpret_cast<const void* const*>(addr))
#define IRAM_ATTR

class __FlashStringHelper;

class String {
   public:
    String() = default;
    String(const char* text) : _text(text != nullptr ? text : "") {}
    explicit String(char chr) : _text(1, chr) {}
    explicit String(int value) : _text(std::to_string(value)) {}
    explicit String(unsigned int value) : _text(std::to_string(value)) {}
    explicit String(long value) : _text(std::to_string(value)) {}
    explicit String(unsigned long value) : _text(std::to_string(value)) {}
    explicit String(unsigned char value) : _text(std::to_string(value)) {}
    explicit String(float value, int decimals = 2) {
        std::array<char, 48> buf{};
        snprintf(buf.data(), buf.size(), "%.*f", decimals, static_cast<double>(value));
        _text = buf.data();
    }

    auto c_str() const -> const char* { return _text.c_str(); }
    auto length() const -> unsigned int { return static_cast<unsigned int>(_text.size()); }
    auto isEmpty() const -> bool { return _text.empty(); }
    auto reserve(size_t size) -> bool { _text.reserve(size); return true; }
    auto concat(const char* text) -> bool { _text += text; return true; }
    auto concat(char chr) -> bool { _text += chr; return true; }
    auto toFloat() const -> float { return strtof(_text.c_str(), nullptr); }
    auto toInt() const -> long { return strtol(_text.c_str(), nullptr, 10); }
    void toLowerCase() { std::transform(_text.begin(), _text.end(), _text.begin(), ::tolower); }
    void trim() {
        const auto first = _text.find_first_not_of(" \t\r\n");
        const auto last = _text.find_last_not_of(" \t\r\n");
        _text = (first == std::string::npos) ? "" : _text.substr(first, last - first + 1);
    }
    auto endsWith(const char* tail) const -> bool {
        const size_t len = strlen(tail);
        return _text.size() >= len && _text.compare(_text.size() - len, len, tail) == 0;
    }
    auto operator[](size_t index) const -> char { return _text[index]; }
    auto operator+=(const char* text) -> String& { _text += text; return *this; }
    auto operator+=(const String& other) -> String& { _text += other._text; return *this; }
    auto operator+=(char chr) -> String& { _text += chr; return *this; }
    auto operator==(const String& other) const -> bool { return _text == other._text; }
    auto operator!=(const String& other) const -> bool { return _text != other._text; }

    friend auto operator+(String lhs, const String& rhs) -> String { lhs += rhs; return lhs; }
    friend auto operator+(String lhs, const char* rhs) -> String { lhs += rhs; return lhs; }

   private:
    std::string _text;
};

using std::max;
using std::min;

// The virtual clock, so a render never depends on when it is run.
auto hostMillis() -> uint32_t;
auto hostTime() -> time_t;

inline auto millis() -> uint32_t { return hostMillis(); }
inline auto micros() -> uint32_t { return hostMillis() * 1000U; }
inline void yield() {}
inline void delay(uint32_t) {}
inline void randomSeed(uint32_t seed) { srand(seed); }
inline auto random(long low, long high) -> long { return low + (rand() % (high - low)); }

// TimeService asks the C library for the time; hand it the virtual clock.
#define time(arg) hostTime()

struct HostSerial {
    void println(const char* text) { fprintf(stderr, "%s\n", text); }
};
inline HostSerial Serial;

struct EspClass {
    static void wdtFeed() {}
    static auto getCycleCount() -> uint32_t { return 0; }
};
