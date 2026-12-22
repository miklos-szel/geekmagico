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

#pragma once

#include <Arduino.h>

class Print {
   public:
    virtual ~Print() = default;
    virtual auto write(uint8_t chr) -> size_t = 0;

    auto print(const char* text) -> size_t {
        size_t written = 0;
        while (*text != '\0') {
            written += write(static_cast<uint8_t>(*text++));
        }
        return written;
    }
    auto print(const String& text) -> size_t { return print(text.c_str()); }
    auto print(const __FlashStringHelper* text) -> size_t { return print(reinterpret_cast<const char*>(text)); }
    auto print(char chr) -> size_t { return write(static_cast<uint8_t>(chr)); }
};
