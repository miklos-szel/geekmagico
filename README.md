# GeekMagicO

Open-source firmware for the **GeekMagic SmallTV Ultra** — a full replacement for the stock
closed firmware, with the same feature set and none of the phone-home.

[![License: GPLV3](https://img.shields.io/badge/License-GPLV3-yellow.svg?style=for-the-badge)](LICENSE)

A fork of [Times-Z/GeekMagic-Open-Firmware](https://github.com/Times-Z/GeekMagic-Open-Firmware); see [Credits](#credits).

## Contents

- [Screenshots](#screenshots)
- [What it does](#what-it-does)
- [Supported hardware](#supported-hardware)
- [Migrating from the stock firmware](#migrating-from-the-stock-firmware)
  - [Step 1 — flash the firmware over the stock updater](#step-1--flash-the-firmware-over-the-stock-updater)
  - [Step 2 — flash the filesystem](#step-2--flash-the-filesystem)
  - [First boot](#first-boot)
  - [Going back to the stock firmware](#going-back-to-the-stock-firmware)
- [Updating](#updating)
- [Security model](#security-model)
- [Rescue boot mode](#rescue-boot-mode)
- [Contact](#contact)
- [Contributing](#contributing)
- [Technical reference](#technical-reference)
  - [Building](#building)
  - [Rendering the screens](#rendering-the-screens)
  - [How URL updates work](#how-url-updates-work)
  - [Publishing a release](#publishing-a-release)
  - [Stack](#stack)
  - [API](#api)
  - [On stored secrets](#on-stored-secrets)
  - [Hardware](#hardware)
- [Credits](#credits)
- [License](#license)

## Screenshots

### On the device

| Weather Clock Pro | Weather Clock Forecast | Weather Clock Frame | Weather Clock Minimal |
|:---:|:---:|:---:|:---:|
| <img src="docs/images/device/weather-clock-pro.png" alt="Weather Clock Pro: large clock, weather card, humidity and wind" width="200"> | <img src="docs/images/device/weather-clock-forecast.png" alt="Weather Clock Forecast: clock, current weather and three days ahead" width="200"> | <img src="docs/images/device/weather-clock-frame.png" alt="Weather Clock Frame: seconds running around the edge of the screen" width="200"> | <img src="docs/images/device/weather-clock-minimal.png" alt="Weather Clock Minimal: light digits, date and temperature" width="200"> |

The colours follow the weather and the time of day:

| Rain | Night | Night | Photo Album |
|:---:|:---:|:---:|:---:|
| <img src="docs/images/device/weather-clock-pro-rain.png" alt="Weather Clock Pro in rain, with blue accents" width="200"> | <img src="docs/images/device/weather-clock-forecast-night.png" alt="Weather Clock Forecast on a clear night, with violet accents" width="200"> | <img src="docs/images/device/weather-clock-frame-night.png" alt="Weather Clock Frame on a clear night" width="200"> | <img src="docs/images/device/photo-album.png" alt="Photo Album showing a picture full screen" width="200"> |

<sub>These are rendered on a computer from the firmware's own drawing code, because the panel cannot be read back. See [Rendering the screens](#rendering-the-screens).</sub>

### In the browser

| Settings | Weather |
|:---:|:---:|
| <img src="docs/images/web/settings.jpg" alt="Settings page: theme choice, seconds and auto switch" width="400"> | <img src="docs/images/web/weather.jpg" alt="Weather page: current conditions, city and units" width="400"> |
| **Time** | **Pictures** |
| <img src="docs/images/web/time.jpg" alt="Time page: time zone and clock appearance with a live preview" width="400"> | <img src="docs/images/web/pictures.jpg" alt="Pictures page: slideshow settings and picture library" width="400"> |
| **Network** | |
| <img src="docs/images/web/network.jpg" alt="Network page: connection status, city and WiFi setup" width="400"> | |

## What it does

A five-tab web interface — **Network, Weather, Time, Pictures, Settings** — driving a themed
240x240 display:

| | |
|---|---|
| **Weather** | Current conditions and a multi-day forecast. Works with no API key at all; set an OpenWeatherMap key for higher refresh rates. |
| **Clock** | Four weather clocks: Pro, Forecast, Frame and Minimal. Optional seconds on each, hour and minute colours, 12/24h, colon blink. The timezone resolves itself, with a manual UTC offset as fallback. |
| **Photo album** | JPG and GIF slideshow from onboard storage, in order or shuffled, with **folder upload** from the browser. |
| **Themes** | Five screens, switchable by hand or on a timer. |
| **Display** | Brightness control and a scheduled night mode. |
| **System** | OTA firmware updates, screen rotation, factory reset, rescue boot mode. |

## Supported hardware

**SmallTV Ultra only.** ESP8266 (esp12e), 4MB flash, ST7789 240x240 SPI display.

Earlier versions of the upstream project also supported the HelloCubic Lite; GeekMagicO
targets a single device so the display layouts can be tuned rather than compromised. If you
have a cube, use [upstream](https://github.com/Times-Z/GeekMagic-Open-Firmware).

## Migrating from the stock firmware

You do **not** need a USB-to-TTL adapter, and you do not need to open the case. The stock
firmware's own update page is the entry point. Two steps, in this order.

Grab `firmware.bin` and `littlefs.bin` from the [latest release](https://github.com/miklos-szel/geekmagico/releases/latest) first.

### Step 1 — flash the firmware over the stock updater

Point a browser at your device's update page and upload **`firmware.bin`**:

```
http://<your-device-ip>/update
```

The device reboots into GeekMagicO. At this point the screen may look wrong or the
orientation may be off — that is expected, because only half the job is done: the firmware
is flashed but the filesystem (web UI and configuration) is not.

> **If the stock page answers `ERROR[4]: Not Enough Space`,** the build you are holding is too
> large for this route. The stock updater has to fit the incoming image alongside its own
> 505KB sketch below the 1MB mark, which caps `firmware.bin` at roughly **528KB**. Releases are
> kept under 512KB for this reason. A build that exceeds it can only be installed by flashing
> over serial with `esptool`, which does mean opening the case.

### Step 2 — flash the filesystem

With no filesystem present, GeekMagicO brings up a WiFi access point and exposes a
minimal upload route for exactly this purpose:

- **SSID:** `GeekMagicO`
- **Password:** `$str0ngPa$$w0rd`

Join it, then upload **`littlefs.bin`** at:

```
http://192.168.4.1/legacyupdate
```

That page offers **two** upload forms. Use the **FileSystem** one — `littlefs.bin` sent through
the firmware form would be written into the sketch slot and leave the device unbootable.

The device reboots and the full web UI comes up. Done.

> **Why two steps:** `/legacyupdate` is only registered while LittleFS is empty or
> unmountable — that is, exactly the state Step 1 leaves you in. Once the filesystem is
> flashed, the route disappears and normal OTA updates happen through **Settings → Firmware
> update**.

### First boot

Connect to the `GeekMagicO` access point and open <http://192.168.4.1>, then:

1. **Network** — pick your WiFi (2.4GHz only; the ESP8266 has no 5GHz radio) and set your city
2. **Weather** — optionally add an [OpenWeatherMap API key](https://openweathermap.org/api) for faster refreshes
3. **Settings** — choose a theme and set brightness

The device leaves AP mode once it joins your network and shows its new IP on screen.

### Going back to the stock firmware

Restore a full flash backup taken **before** you flashed GeekMagicO. Take one first — see
[`backup/readme.md`](backup/readme.md). Upstream also publishes a factory dump for the
SmallTV Ultra at `backup/Smalltv-Ultra/`.

## Updating

Once GeekMagicO is installed, **Settings → Firmware & Filesystem OTA Update** supports updating
directly from a URL in addition to manual `.bin` uploads.

- **Default source:** `https://raw.githubusercontent.com/miklos-szel/geekmagico/ota/manifest.json`
- **Custom URLs:** You can point the field at any custom `manifest.json` or direct CORS-enabled
  `.bin` URL (such as a fork or local server), and reset to the default at any time.

See [How URL updates work](#how-url-updates-work) for the details.

## Security model

The device is a LAN appliance and behaves like one by default. There is **no API token** —
that concept was removed in GeekMagicO. Requests that a browser sends from another website are refused, so a page you happen to have open
cannot reach the device. Two opt-in controls replace the token, both under
**Settings → Web security**:

**Optional password.** Turn on HTTP Basic auth and set a password. The browser handles the
prompt; the password is stored in the device's obfuscated EEPROM store, never in
`config.json`. Off by default, matching the stock firmware.

**Web lifetime window.** Set the web server to shut down N seconds after boot (60 is a
sensible value; `0` means always on). After the window closes the device serves nothing at
all — useful when it lives on a shelf as a photo frame. It deliberately does **not** arm
while the device is in setup/AP mode, and it will not fire mid-upload or mid-OTA.

> **To get back in, power-cycle the device** — the window reopens on the next boot. There is
> no remote way to reopen it, which is the point.

Forgot the password, or locked yourself out? See [Rescue mode](#rescue-boot-mode).

## Rescue boot mode

If the device fails to boot several times in a row, it enters **Rescue Mode**: a minimal
access point and recovery API that works even when the main firmware is broken.

- `GET /api/v1/rescue/status` — system and debug info
- `POST /api/v1/rescue/reboot` — reboot
- `POST /api/v1/rescue/ota` — upload new firmware (multipart, file field `firmware`).
  Returns `500` with the Updater error in `message` if the flash failed, and only reboots
  on a clean write. Append `?md5=<hex>` to have the image verified against that digest.
- `POST /api/v1/rescue/factory-reset` — clear settings, including a forgotten web password

Rescue Mode uses the same AP credentials as setup mode and requires no authentication —
it is the deliberate escape hatch. The crash counter resets automatically after a stable boot.

## Contact

Questions, bug reports, or anything else: [hello@miklos-szel.com](mailto:hello@miklos-szel.com)

## Contributing

Issues and pull requests welcome at [github.com/miklos-szel/geekmagico](https://github.com/miklos-szel/geekmagico). CI runs `pio check --fail-on-defect high` (clang-tidy) and
a full build; both must pass. See [`CLAUDE.md`](CLAUDE.md) for the conventions this codebase
holds to.

## Technical reference

### Building

Requires [PlatformIO](https://docs.platformio.org/en/latest/core/installation/methods/installer-script.html).

```bash
cp data/config.json.example data/config.json
pio run                  # firmware.bin
pio run --target buildfs # littlefs.bin
```

Output lands in `.pio/build/esp12e/`. There is also a devcontainer (`build` / `buildfs`
aliases) and `./scripts/build-with-docker.sh`, which collects both images into `build/`.

`data/config.json` is gitignored. It is baked into `littlefs.bin` and read as `/config.json`
on every boot, so anything you put there ships with an image you build this way. Do not share that file.

#### Pre-seeding a build

Beyond WiFi, the example file exposes the two settings that otherwise have to be typed into the
web UI on every fresh device:

| Key | Meaning |
|---|---|
| `city` | Either a city name (`"Budapest"`) or a numeric [OpenWeatherMap city ID](https://openweathermap.org/find) (`"3054643"`). An ID avoids the ambiguity of duplicate city names. |
| `weather.api_key` | OpenWeatherMap key. Leave it empty to use the keyless provider, which is what makes the device work out of the box. |
| `weather.forecast_key` | Key for the forecast endpoint, when it differs from the current-conditions one. |
| `ntp_server` | Only applied during the WiFi migration below; otherwise the configured default is kept. |

Two asymmetries are worth knowing before you bake a key in:

- **WiFi credentials are erased, the weather key is not.** `wifi_ssid` / `wifi_password` are
  migrated into EEPROM on first boot and stripped from the file. `city` and `weather.api_key`
  are ordinary settings, so they stay in `/config.json` in plaintext — exactly as the web UI
  already stores them. If you share a `littlefs.bin` you pre-seeded, your key is inside it.
- **Re-flashing `littlefs.bin` overwrites `/config.json`.** A baked-in value comes back on every
  filesystem flash and silently replaces whatever was later set through the web UI.

### Rendering the screens

```bash
./scripts/render-screens/render.sh
```

This compiles the real screen code for your computer with small stand-ins for the hardware, and
writes a PNG per theme and situation to `.pio/screens/`. It also fails if a partial repaint ever
differs from a full one, so run it after changing anything in `src/screens/`. Colours are the ones
sent to the panel; how the panel shows them is a different matter.

### How URL updates work

Your browser downloads the manifest and `.bin` image over HTTPS and streams it
to the device's `/api/v1/ota/fw?md5=<hex>` (or `/fs?md5=<hex>`) endpoint, where the ESP8266
verifies the MD5 before rebooting. This avoids TLS overhead on the ESP8266 while keeping
`firmware.bin` within the 512KB ceiling.

### Publishing a release

Publish a release to the `ota` branch with:

```bash
make release VERSION=1.5.2 MSG="Short release summary"
```

Your own `data/config.json` is left out of the published `littlefs.bin`; only the example file is
included, and publishing stops if the image contains credentials.

This runs clang-tidy, commits pending changes, merges into `main` if on a feature branch, tags
`vX.Y.Z-geekmagico`, builds clean release binaries into `build/`, publishes `manifest.json` +
images to the single-commit orphan `ota` branch, and pushes `main` and the tag. To only rebuild
and republish the `ota` branch without tagging, run `make ota` (or `make ota-local` without
pushing).

### Stack

| Component | Technology |
|---|---|
| MCU | ESP8266 (esp12e) |
| Build | PlatformIO + Arduino framework |
| Filesystem | LittleFS |
| Display | [Arduino_GFX](https://github.com/moononournation/Arduino_GFX) (ST7789, SPI, RGB565) |
| Decoders | [AnimatedGIF](https://github.com/bitbank2/AnimatedGIF), [TJpg_Decoder](https://github.com/Bodmer/TJpg_Decoder) |
| Web UI | [Pico.css](https://picocss.com/docs) + [Alpine.js](https://alpinejs.dev/), vendored — no CDN |

### API

The device exposes a JSON API over HTTP. See [`swagger.yml`](swagger.yml), which is generated
from `// @openapi` comments in the source — run `./scripts/openapi.sh` after changing a
handler rather than editing it by hand.

### On stored secrets

WiFi credentials and the web password live in EEPROM, obfuscated with a key derived from the
device's MAC address, chip ID, and a build-time salt via SHA-256. This raises the bar against
casual flash dumps. It is **not** encryption: there is no secure element, and anyone who
knows the salt, MAC and chip ID can reconstruct the key. Do not assume confidentiality
against a determined attacker with physical access.

### Hardware

The teardown, pin mapping and display initialization are in [`docs/hardware.md`](docs/hardware.md).

## Credits

This is a fork of [Times-Z/GeekMagic-Open-Firmware](https://github.com/Times-Z/GeekMagic-Open-Firmware).

All of the hardware reverse-engineering this depends on — the teardown, the pin mapping,
the ST7789 initialization sequence, the LittleFS/OTA plumbing — is upstream's work, and it
is preserved in [`docs/hardware.md`](docs/hardware.md). GeekMagicO builds on that
foundation to reach feature parity with the original GeekMagic firmware.

The original device firmware is by [GeekMagicClock](https://github.com/GeekMagicClock/smalltv-ultra).

- [Times-Z](https://github.com/Times-Z/GeekMagic-Open-Firmware) — the open firmware this forks, and all the hardware reverse-engineering
- [GeekMagicClock](https://github.com/GeekMagicClock/smalltv-ultra) — the original device

## License

GPLv3 — see [LICENSE](LICENSE). Copyright is shared between the upstream author (Times-Z) and
GeekMagicO contributors; upstream notices are preserved in every file per the license terms.
The clock fonts are generated from Inter and Montserrat, under the
[SIL Open Font License](licenses/fonts-OFL.txt).
