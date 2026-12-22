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

#ifndef SCREENS_DRAWUTILS_H
#define SCREENS_DRAWUTILS_H

#include <Arduino.h>
#include <cstdint>

/**
 * @brief Horizontal placement for built-in font text
 */
enum TextAlign : uint8_t {
    ALIGN_LEFT = 0,
    ALIGN_CENTER,
    ALIGN_RIGHT,
};

/**
 * @brief Shared drawing helpers for screens
 */
class DrawUtils {
   public:
    static constexpr int16_t GLYPH_W = 6;

    static auto textWidth(const String& text, uint8_t size) -> int16_t;

    static void drawText(int16_t xPos, int16_t yPos, const String& text, uint8_t size, uint16_t foreground, uint16_t background,
                         TextAlign align);

    static void weatherGlyph(int16_t xPos, int16_t yPos, int16_t size, uint8_t condition, uint16_t background);

    static auto weatherIconIsNight(uint8_t condition, bool night) -> bool;
    static auto weatherIcon(int16_t xPos, int16_t yPos, int16_t size, uint8_t condition, bool night,
                            uint16_t background) -> bool;
};

#endif  // SCREENS_DRAWUTILS_H
