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

// LittleFS backed by a host directory: icons come from data/, pictures from
// the sample folder render.sh creates.
#pragma once

#include <Arduino.h>
#include <memory>

namespace fs {

class File {
   public:
    File() = default;
    explicit File(FILE* handle) : _handle(handle, [](FILE* open) { if (open != nullptr) { fclose(open); } }) {}

    explicit operator bool() const { return _handle != nullptr; }
    auto read(uint8_t* buf, size_t len) -> int { return static_cast<int>(fread(buf, 1, len, _handle.get())); }
    auto read() -> int { return fgetc(_handle.get()); }
    auto position() const -> size_t { return static_cast<size_t>(ftell(_handle.get())); }
    auto seek(size_t pos) -> bool { return fseek(_handle.get(), static_cast<long>(pos), SEEK_SET) == 0; }
    auto size() const -> size_t {
        const long here = ftell(_handle.get());
        fseek(_handle.get(), 0, SEEK_END);
        const long end = ftell(_handle.get());
        fseek(_handle.get(), here, SEEK_SET);
        return static_cast<size_t>(end);
    }
    auto available() const -> int { return static_cast<int>(size() - position()); }
    void close() { _handle.reset(); }

   private:
    std::shared_ptr<FILE> _handle;
};

class FS {
   public:
    auto open(const char* path, const char* mode) -> File;
    auto open(const String& path, const char* mode) -> File { return open(path.c_str(), mode); }
    auto exists(const String& path) -> bool { return static_cast<bool>(open(path, "r")); }
};

}  // namespace fs

using fs::File;
extern fs::FS LittleFS;
