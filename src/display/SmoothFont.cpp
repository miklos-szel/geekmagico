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
#include <algorithm>
#include <array>

#include "display/SmoothFont.h"
#include "display/DisplayManager.h"

namespace {

constexpr int16_t PANEL_WIDTH = 240;
constexpr size_t MAX_GLYPHS = 24;
constexpr uint8_t LEVELS = 4;
constexpr uint8_t LEVEL_SHIFT = 6;
constexpr uint8_t RUN_MASK = 0x3F;

/**
 * @brief A glyph part way through being decoded
 */
struct GlyphCursor {
    const uint8_t* next;
    int16_t left;
    int16_t top;
    uint8_t width;
    uint8_t height;
    uint8_t run;
    uint8_t level;
    uint8_t color;  // Index of the TextRun it belongs to
};

auto findGlyph(const SmoothFont& font, char chr, SmoothGlyph& out) -> bool {
    for (uint8_t index = 0; index < font.count; ++index) {
        if (pgm_read_byte(font.codes + index) == static_cast<uint8_t>(chr)) {
            memcpy_P(&out, font.glyphs + index, sizeof(out));
            return true;
        }
    }

    return false;
}

/**
 * @brief Mix two RGB565 colours, level 0 being all background
 */
auto blend(uint16_t foreground, uint16_t background, uint8_t level) -> uint16_t {
    constexpr uint8_t FULL = LEVELS - 1;
    constexpr uint8_t RED_SHIFT = 11;
    constexpr uint8_t GREEN_SHIFT = 5;
    constexpr uint16_t FIVE_BITS = 0x1F;
    constexpr uint16_t SIX_BITS = 0x3F;

    const auto channel = [&](uint8_t shift, uint16_t mask) -> uint16_t {
        const uint16_t front = (foreground >> shift) & mask;
        const uint16_t back = (background >> shift) & mask;
        const auto mixed = static_cast<uint16_t>(((front * level) + (back * (FULL - level))) / FULL);
        return static_cast<uint16_t>(mixed << shift);
    };

    return static_cast<uint16_t>(channel(RED_SHIFT, FIVE_BITS) | channel(GREEN_SHIFT, SIX_BITS) |
                                 channel(0, FIVE_BITS));
}

/**
 * @brief Decode one row of a glyph into the line buffer
 */
void decodeRow(GlyphCursor& glyph, const std::array<uint16_t, LEVELS>& shades, const TextSlot& slot, bool visible,
               std::array<uint16_t, PANEL_WIDTH>& line) {
    for (uint8_t column = 0; column < glyph.width; ++column) {
        if (glyph.run == 0) {
            const uint8_t packed = pgm_read_byte(glyph.next);
            ++glyph.next;
            glyph.level = packed >> LEVEL_SHIFT;
            glyph.run = static_cast<uint8_t>((packed & RUN_MASK) + 1U);
        }
        --glyph.run;

        const int16_t pixel = static_cast<int16_t>(glyph.left + column - slot.x);
        if (visible && glyph.level != 0 && pixel >= 0 && pixel < slot.width) {
            line.at(static_cast<size_t>(pixel)) = shades.at(glyph.level);
        }
    }
}

/**
 * @brief Position every glyph of a line
 *
 * @param firstRow Lowered to the topmost row any glyph reaches
 *
 * @return Number of glyphs placed
 */
auto placeGlyphs(const SmoothFont& font, const TextSlot& slot, int16_t penX, const TextRun* runs, uint8_t runCount,
                 std::array<GlyphCursor, MAX_GLYPHS>& cursors, int16_t& firstRow) -> size_t {
    size_t used = 0;

    for (uint8_t index = 0; index < runCount; ++index) {
        penX = static_cast<int16_t>(penX + runs[index].gapBefore);
        for (const char* chr = runs[index].text; *chr != '\0' && used < MAX_GLYPHS; ++chr) {
            SmoothGlyph glyph{};
            if (!findGlyph(font, *chr, glyph)) {
                continue;
            }
            const auto top = static_cast<int16_t>(slot.baseline - glyph.top);
            cursors.at(used) = {font.data + glyph.offset, static_cast<int16_t>(penX + glyph.left), top, glyph.width,
                                glyph.height, 0, 0, index};
            ++used;
            firstRow = std::min(firstRow, top);
            penX = static_cast<int16_t>(penX + glyph.advance);
        }
    }

    return used;
}

}  // namespace

/**
 * @brief Width of a line in pixels
 *
 * @param font The font
 * @param runs The coloured stretches making up the line
 * @param runCount How many there are
 *
 * @return Total advance width
 */
auto SmoothText::width(const SmoothFont& font, const TextRun* runs, uint8_t runCount) -> int16_t {
    int16_t total = 0;
    SmoothGlyph glyph{};

    for (uint8_t index = 0; index < runCount; ++index) {
        total = static_cast<int16_t>(total + runs[index].gapBefore);
        for (const char* chr = runs[index].text; *chr != '\0'; ++chr) {
            if (findGlyph(font, *chr, glyph)) {
                total = static_cast<int16_t>(total + glyph.advance);
            }
        }
    }

    return total;
}

/**
 * @brief Repaint a slot with a line of text
 *
 * Characters the font does not carry are skipped.
 *
 * @param font The font
 * @param slot Area to repaint, at most as wide as the panel
 * @param runs The coloured stretches making up the line
 * @param runCount How many there are
 * @param align Placement inside the slot
 * @param background Colour behind the text
 *
 * @return X of the first character's origin
 */
auto SmoothText::draw(const SmoothFont& font, const TextSlot& slot, const TextRun* runs, uint8_t runCount,
                      SlotAlign align, uint16_t background) -> int16_t {
    const auto spare = static_cast<int16_t>(slot.width - SmoothText::width(font, runs, runCount));
    int16_t startX = slot.x;
    if (align == SlotAlign::CENTER) {
        startX = static_cast<int16_t>(slot.x + (spare / 2));
    } else if (align == SlotAlign::RIGHT) {
        startX = static_cast<int16_t>(slot.x + spare);
    }

    auto* gfx = DisplayManager::getGfx();
    if (gfx == nullptr || slot.width > PANEL_WIDTH) {
        return startX;
    }

    std::array<GlyphCursor, MAX_GLYPHS> cursors{};
    int16_t firstRow = slot.y;
    const size_t used = placeGlyphs(font, slot, startX, runs, runCount, cursors, firstRow);

    std::array<uint16_t, PANEL_WIDTH> line{};
    std::array<uint16_t, LEVELS> shades{};

    // Start above the slot when a glyph does: its runs have to be consumed in
    // order even where they are clipped away.
    for (int16_t row = firstRow; row < slot.y + slot.height; ++row) {
        const bool visible = row >= slot.y;
        line.fill(background);

        uint8_t shadesFor = runCount;
        for (size_t index = 0; index < used; ++index) {
            GlyphCursor& glyph = cursors.at(index);
            if (row < glyph.top || row >= glyph.top + glyph.height) {
                continue;
            }
            if (glyph.color != shadesFor) {
                shadesFor = glyph.color;
                for (uint8_t level = 0; level < LEVELS; ++level) {
                    shades.at(level) = blend(runs[shadesFor].color, background, level);
                }
            }
            decodeRow(glyph, shades, slot, visible, line);
        }

        if (visible) {
            gfx->draw16bitRGBBitmap(slot.x, row, line.data(), slot.width, 1);
        }
    }

    return startX;
}
