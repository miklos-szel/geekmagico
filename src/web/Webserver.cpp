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
#include <ESP8266WebServer.h>
#include <LittleFS.h>
#include <functional>
#include <Logger.h>
#include <cstring>
#include <cstdlib>
#include <array>

#include "web/Webserver.h"

static constexpr size_t URI_BUF_SIZE = 96;
static constexpr size_t PATH_BUF_SIZE = 128;
static constexpr size_t LOG_MSG_BUF_SIZE = 128;
static constexpr bool LOG_STATIC_HIT_INFO = false;
static constexpr unsigned long MS_PER_SECOND = 1000UL;

namespace {

struct ContentTypeMapping {
    const char* suffix;
    const char* mimeType;
};

constexpr const char* DEFAULT_CONTENT_TYPE = "application/octet-stream";
constexpr const char* HTML_CONTENT_TYPE = "text/html";

constexpr std::array<ContentTypeMapping, 12> CONTENT_TYPE_MAPPINGS = {{
    {".html", HTML_CONTENT_TYPE},
    {".htm", HTML_CONTENT_TYPE},
    {".css", "text/css"},
    {".js", "application/javascript"},
    {".json", "application/json"},
    {".png", "image/png"},
    {".jpg", "image/jpeg"},
    {".jpeg", "image/jpeg"},
    {".gif", "image/gif"},
    {".svg", "image/svg+xml"},
    {".ico", "image/x-icon"},
    {".txt", "text/plain"},
}};

auto hasSuffix(const char* value, const char* suffix) -> bool {
    if (value == nullptr || suffix == nullptr) {
        return false;
    }

    const size_t valueLen = strlen(value);
    const size_t suffixLen = strlen(suffix);
    if (valueLen < suffixLen) {
        return false;
    }

    return strcmp(value + valueLen - suffixLen, suffix) == 0;
}

}  // namespace

Webserver::Webserver(uint16_t port) : _server(port) {}

/**
 * @brief Initializes the LittleFS filesystem
 * @param formatIfFailed Whether to format the filesystem if mounting fails
 *
 * @return true if filesystem is mounted false otherwise
 */
auto Webserver::beginFS(bool formatIfFailed) -> bool {
    if (LittleFS.begin()) {
        return true;
    };

    if (formatIfFailed) {
        return LittleFS.begin();
    };

    return false;
}

// NOLINTBEGIN(readability-convert-member-functions-to-static)
/**
 * @brief Starts the webserver
 *
 * @return void
 */
void Webserver::begin() {
    Logger::info("Starting webserver", "Webserver");

    // Only headers asked for up front are kept; the API checks this one.
    _server.collectHeaders("Origin");
    _server.begin();
}
// NOLINTEND(readability-convert-member-functions-to-static)

/**
 * @brief Handles incoming client requests
 *
 * Also drives the lifetime window, so a caller only has to keep calling this.
 *
 * @return void
 */
auto Webserver::handleClient() -> void {
    if (_closed) {
        return;
    }

    checkLifetimeWindow();
    if (_closed) {
        return;
    }

    _server.handleClient();
}

/**
 * @brief Start the countdown after which the web server shuts down
 *
 * Passing 0 leaves the server up forever. The caller is responsible for not
 * arming this while the device is still in setup/AP mode, which would lock the
 * user out before they could configure WiFi.
 *
 * @param lifetimeSeconds Seconds to stay reachable, 0 to stay up forever
 *
 * @return void
 */
auto Webserver::armLifetimeWindow(uint16_t lifetimeSeconds) -> void {
    if (lifetimeSeconds == 0) {
        disarmLifetimeWindow();
        return;
    }

    _lifetimeSeconds = lifetimeSeconds;
    _lifetimeExpiresAtMs = millis() + (static_cast<unsigned long>(lifetimeSeconds) * MS_PER_SECOND);
    _lifetimeArmed = true;

    Logger::info((String("Web server will shut down in ") + String(lifetimeSeconds) + "s").c_str(), "Webserver");
}

/**
 * @brief Cancel the lifetime window, keeping the server up
 *
 * @return void
 */
auto Webserver::disarmLifetimeWindow() -> void {
    _lifetimeArmed = false;
    _lifetimeSeconds = 0;
}

/**
 * @brief Mark an upload or OTA as in flight
 *
 * While busy, the lifetime window will not close the server; the check runs
 * again on the next loop.
 *
 * @param busy Whether a transfer is in progress
 *
 * @return void
 */
auto Webserver::setBusy(bool busy) -> void { _busy = busy; }

/**
 * @brief Whether a transfer is currently in flight
 *
 * @return true when busy
 */
auto Webserver::isBusy() const -> bool { return _busy; }

/**
 * @brief Whether the lifetime window has already closed the server
 *
 * @return true when the server has stopped serving
 */
auto Webserver::isClosed() const -> bool { return _closed; }

/**
 * @brief Seconds left before the lifetime window closes
 *
 * @return Remaining seconds, or 0 when not armed or already elapsed
 */
auto Webserver::secondsRemaining() const -> uint16_t {
    if (!_lifetimeArmed) {
        return 0;
    }

    const auto remainingMs = static_cast<int32_t>(_lifetimeExpiresAtMs - millis());
    if (remainingMs <= 0) {
        return 0;
    }

    return static_cast<uint16_t>(static_cast<unsigned long>(remainingMs) / MS_PER_SECOND);
}

/**
 * @brief Close the server once the lifetime window elapses
 *
 * Deferred while a transfer is in flight so an upload is never cut in half.
 *
 * @return void
 */
auto Webserver::checkLifetimeWindow() -> void {
    if (!_lifetimeArmed || _closed) {
        return;
    }

    // Unsigned wraparound safe: compare the signed difference.
    if (static_cast<int32_t>(millis() - _lifetimeExpiresAtMs) < 0) {
        return;
    }

    if (_busy) {
        Logger::info("Web lifetime window elapsed during a transfer, deferring shutdown", "Webserver");
        return;
    }

    _server.close();
    _closed = true;
    _lifetimeArmed = false;

    Logger::info("Web server closed by lifetime window, power-cycle to reopen", "Webserver");
}

/**
 * @brief Register a handler for a route
 * @param uri The URI path to handle
 * @param method The HTTP method to handle
 * @param handler The function to call when the route is accessed
 *
 * @return void
 */
void Webserver::on(const String& uri, HTTPMethod method, std::function<void()> handler) {
    _server.on(uri.c_str(), method, [handler]() { handler(); });
}

/**
 * @brief Register a generic handler (all methods)
 * @param uri The URI path to handle
 * @param handler The function to call when the route is accessed
 *
 * @return void
 */
void Webserver::on(const String& uri, std::function<void()> handler) {
    _server.on(uri.c_str(), [handler]() { handler(); });
}

/**
 * @brief Serve a static file from LittleFS using C-strings
 * @param uriC The URL path
 * @param pathC The filesystem path
 * @param contentTypeC The content type to use. If nullptr or empty string, it will be derived from the file extension
 * @param cacheSeconds The number of seconds to cache the file (0 = no-cache)
 *
 * @return void
 */
void Webserver::serveStaticC(const char* uriC, const char* pathC, const char* contentTypeC, int cacheSeconds) {
    _server.on(uriC, HTTP_GET, [this, pathC, contentTypeC, cacheSeconds, uriC]() {
        const char* chosenPath = pathC;
        const char* contentTypeStr = contentTypeC;

        if (!LittleFS.exists(chosenPath)) {
            char msg[LOG_MSG_BUF_SIZE];
            snprintf(msg, sizeof(msg), "File not found: %s", chosenPath);
            Logger::error(msg, "Webserver");
            _server.send(HTTP_CODE_NOT_FOUND, "text/plain", "Not found");

            return;
        }

        File f = LittleFS.open(chosenPath, "r");
        if (!f) {
            char msg[LOG_MSG_BUF_SIZE];
            snprintf(msg, sizeof(msg), "Failed to open file: %s", chosenPath);
            Logger::error(msg, "Webserver");
            _server.send(HTTP_CODE_INTERNAL_ERROR, "text/plain", "Open failed");

            return;
        }

        size_t size = f.size();

        const char* contentTypeResolved = contentTypeStr;
        if (contentTypeResolved == nullptr || contentTypeResolved[0] == '\0') {
            contentTypeResolved = guessContentTypeC(chosenPath);
        }

        if (cacheSeconds > 0) {
            if (cacheSeconds == 86400) {
                _server.sendHeader("Cache-Control", "public, max-age=86400");
            } else {
                char headerVal[64];
                snprintf(headerVal, sizeof(headerVal), "public, max-age=%d", cacheSeconds);
                _server.sendHeader("Cache-Control", String(headerVal));
            }
        } else {
            _server.sendHeader("Cache-Control", "no-cache, no-store, must-revalidate");
        }

        _server.setContentLength(size);
        _server.streamFile(f, contentTypeResolved);
        f.close();

        if (LOG_STATIC_HIT_INFO) {
            char infoMsg[LOG_MSG_BUF_SIZE];
            snprintf(infoMsg, sizeof(infoMsg), "Served %s for URI: %s", chosenPath, uriC);
            Logger::info(infoMsg, "Webserver");
        }
    });
}

/**
 * @brief Register all files in a LittleFS directory as static routes
 * @param fsDir The LittleFS directory path
 * @param uriPrefix The URI prefix to use
 * @param contentType The content type to use for all files
 *
 * @return void
 */
void Webserver::registerStaticDir(  // NOLINT(readability-convert-member-functions-to-static)
    const String& fsDir, const String& uriPrefix, const String& contentType) {
    String dirPath = fsDir;
    if (dirPath.endsWith("/") && dirPath.length() > 1) {
        dirPath = dirPath.substring(0, dirPath.length() - 1);
    }

    String prefix = uriPrefix;
    if (prefix.endsWith("/") && prefix.length() > 1) {
        prefix = prefix.substring(0, prefix.length() - 1);
    }

    if (!LittleFS.exists(dirPath)) {
        Logger::warn((String("Static dir not found: ") + dirPath).c_str(), "Webserver");
        return;
    }

    _server.serveStatic(prefix.c_str(), LittleFS, dirPath.c_str(), "max-age=86400");

    String info = String("Registered static dir: ") + prefix + " -> " + dirPath;
    if (!contentType.isEmpty()) {
        info += String(" (ct=") + contentType + ")";
    }
    Logger::info(info.c_str(), "Webserver");
}

/**
 * @brief Register a generic static fallback route using onNotFound
 *
 * Serves GET requests from fsBasePath + request URI. API routes are excluded
 * Can optionally exclude '/' to keep an explicit root route
 */
void Webserver::registerGenericStaticFallback(  // NOLINT(readability-convert-member-functions-to-static)
    const String& fsBasePath, bool excludeRoot) {
    String basePath = fsBasePath;
    if (basePath.endsWith("/") && basePath.length() > 1) {
        basePath = basePath.substring(0, basePath.length() - 1);
    }

    _server.onNotFound([this, basePath, excludeRoot]() {
        if (_server.method() != HTTP_GET) {
            _server.send(HTTP_CODE_NOT_FOUND, "text/plain", "Not found");
            return;
        }

        const String& uri = _server.uri();

        if (excludeRoot && uri == "/") {
            _server.send(HTTP_CODE_NOT_FOUND, "text/plain", "Not found");
            return;
        }

        if (uri.startsWith("/api/")) {
            _server.send(HTTP_CODE_NOT_FOUND, "text/plain", "Not found");
            return;
        }

        // Reject path traversal attempts so requests cannot escape /web.
        if (uri.indexOf("..") >= 0 || uri.indexOf('\\') >= 0) {
            _server.send(HTTP_CODE_BAD_REQUEST, "text/plain", "Invalid path");
            return;
        }

        char uriBuf[URI_BUF_SIZE] = {0};
        char fsPath[PATH_BUF_SIZE] = {0};

        strncpy(uriBuf, uri.c_str(), sizeof(uriBuf) - 1);

        const int written = snprintf(fsPath, sizeof(fsPath), "%s%s", basePath.c_str(), uriBuf);
        if (written <= 0 || static_cast<size_t>(written) >= sizeof(fsPath)) {
            _server.send(HTTP_CODE_BAD_REQUEST, "text/plain", "Path too long");
            return;
        }

        // The vendored libraries are stored compressed; streamFile() adds the
        // matching Content-Encoding when it sees the .gz name.
        const char* contentType = guessContentTypeC(fsPath);
        File f = LittleFS.open(fsPath, "r");
        if (!f) {
            f = LittleFS.open(String(fsPath) + ".gz", "r");
        }
        if (!f) {
            _server.send(HTTP_CODE_NOT_FOUND, "text/plain", "Not found");
            return;
        }

        // Pages link their assets with ?v=<release>, so those can be kept for
        // good while the pages themselves are always fetched. Without that a
        // browser goes on showing the previous UI after an update.
        const String& version = _server.arg("v");
        const bool versioned = !version.isEmpty() && version != "dev";
        _server.sendHeader("Cache-Control", versioned ? "public, max-age=31536000, immutable" : "no-cache");

        _server.setContentLength(f.size());
        _server.streamFile(f, contentType);
        f.close();

        if (LOG_STATIC_HIT_INFO) {
            char infoMsg[LOG_MSG_BUF_SIZE];
            snprintf(infoMsg, sizeof(infoMsg), "Served %s for URI: %s", fsPath, uriBuf);
            Logger::info(infoMsg, "Webserver");
        }
    });
}

/**
 * @brief Simple notFound handler registration
 * @param handler The function to call when a route is not found
 *
 * @return void
 */
void Webserver::onNotFound(std::function<void()> handler) {
    _server.onNotFound([handler]() { handler(); });
}

/**
 * @brief Expose underlying server where advanced config is needed
 *
 * @return reference to the underlying ESP8266WebServer
 */
auto Webserver::raw() -> ESP8266WebServer& { return _server; }

auto Webserver::guessContentTypeC(const char* path) -> const char* {
    if (path == nullptr || path[0] == '\0') {
        return DEFAULT_CONTENT_TYPE;
    }

    const size_t len = strlen(path);
    if (path[len - 1] == '/') {
        return HTML_CONTENT_TYPE;
    }

    for (const auto& mapping : CONTENT_TYPE_MAPPINGS) {
        if (hasSuffix(path, mapping.suffix)) {
            return mapping.mimeType;
        }
    }

    return DEFAULT_CONTENT_TYPE;
}
