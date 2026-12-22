/** Shared save helper: POST JSON and surface the device's own message. */
async function postConfig(url, payload) {
  try {
    const res = await apiFetch(url, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(payload),
    });
    const data = await res.json().catch(() => ({}));
    return {
      ok: res.ok && data.status !== "error",
      status: data.status || (res.ok ? "ok" : "error"),
      data,
      message: data.message || (res.ok ? "Saved" : "Request failed (HTTP " + res.status + ")"),
    };
  } catch (e) {
    return { ok: false, status: "network", data: {}, message: "Request failed: " + e };
  }
}

async function getConfig(url) {
  const res = await apiFetch(url);
  if (!res.ok) throw new Error("HTTP " + res.status);
  return res.json();
}

/**
 * Load state shared by every settings form. Until the device has answered, the
 * form is disabled: saving the placeholder defaults would overwrite what is
 * really stored.
 */
function loadable() {
  return {
    ready: false,
    loadError: "",
    async loadWith(fn) {
      this.loadError = "";
      try {
        await fn();
        this.ready = true;
      } catch (e) {
        this.ready = false;
        this.loadError = "Could not load settings from the device (" + (e.message || e) + ").";
      }
    },
  };
}

function networkPage() {
  return {
    ...loadable(),
    city: "",
    ssid: "",
    password: "",
    showPassword: false,
    networks: [],
    scanning: false,
    connecting: false,
    cityStatus: "",
    cityOk: true,
    wifiStatus: "",
    wifiOk: true,
    connected: false,
    apMode: false,
    connectedSsid: "",
    ip: "",
    rssi: 0,
    signalLevel,

    async init() {
      await this.load();
      await this.refreshStatus();
    },

    load() {
      return this.loadWith(async () => {
        const cfg = await getConfig("/api/v1/weather/config");
        this.city = cfg.city || "";
      });
    },

    async refreshStatus() {
      try {
        const s = await getConfig("/api/v1/wifi/status");
        this.connected = !!s.connected;
        this.apMode = !!s.ap_mode;
        this.ip = s.ip || "";
        this.rssi = s.rssi || 0;
        this.connectedSsid = s.ssid || "";
        if (s.ssid) this.ssid = this.ssid || s.ssid;
      } catch (e) {
        /* ignore */
      }
    },

    async saveCity() {
      const r = await postConfig("/api/v1/weather/config", { city: this.city.trim() });
      this.cityOk = r.ok;
      this.cityStatus = r.message;
    },

    async scan() {
      this.scanning = true;
      this.networks = [];
      this.wifiOk = true;
      this.wifiStatus = "Scanning…";

      const deadline = Date.now() + 20000;

      try {
        while (Date.now() < deadline) {
          const res = await apiFetch("/api/v1/wifi/scan");
          const data = await res.json();

          if (Array.isArray(data)) {
            this.networks = data;
            break;
          }

          if (data.status === "done") {
            this.networks = data.networks || [];
            break;
          }

          if (data.status === "error") {
            this.wifiOk = false;
            this.wifiStatus = "Scan unavailable";
            this.scanning = false;
            return;
          }

          await new Promise((r) => setTimeout(r, 800));
        }

        const bestByName = new Map();
        for (const net of this.networks) {
          if (!net.ssid) continue;
          const prev = bestByName.get(net.ssid);
          if (!prev || (net.rssi || -999) > (prev.rssi || -999)) {
            bestByName.set(net.ssid, net);
          }
        }
        this.networks = [...bestByName.values()].sort(
          (a, b) => (b.rssi || 0) - (a.rssi || 0),
        );

        this.wifiOk = this.networks.length > 0;
        this.wifiStatus = this.networks.length
          ? `Found ${this.networks.length} network(s)`
          : "No networks found — try again";
      } catch (e) {
        this.wifiOk = false;
        this.wifiStatus = "Scan failed: " + e;
      }

      this.scanning = false;
    },

    use(net) {
      this.ssid = net.ssid;
      setTimeout(() => {
        const pw = document.getElementById("wifipass");
        if (pw) pw.focus();
      }, 30);
    },

    async connect() {
      if (!this.ssid.trim()) {
        this.wifiOk = false;
        this.wifiStatus = "Please enter or select a WiFi network";
        return;
      }

      this.connecting = true;
      this.wifiOk = true;
      this.wifiStatus = "Connecting…";

      const wasAp = this.apMode;
      const r = await postConfig("/api/v1/wifi/connect", {
        ssid: this.ssid.trim(),
        password: this.password,
      });

      this.connecting = false;

      if (r.status === "connecting" || (wasAp && r.status === "network")) {
        this.wifiOk = true;
        this.wifiStatus =
          "Switching from Setup AP to WiFi — check the device screen for its new IP address.";
        return;
      }

      this.wifiOk = r.ok;
      this.wifiStatus = r.message;
      if (r.ok) {
        this.password = "";
        await this.refreshStatus();
      }
    },
  };
}

function weatherPage() {
  return {
    ...loadable(),
    cfg: {
      city: "",
      interval_min: 20,
      wind: "kmh",
      temp: "c",
      pressure: "hpa",
    },
    apiKey: "",
    forecastKey: "",
    apiKeySet: false,
    forecastKeySet: false,
    current: null,
    refreshing: false,
    refreshStatus: "",
    refreshOk: true,
    cityStatus: "",
    cityOk: true,
    unitStatus: "",
    unitOk: true,
    intervalStatus: "",
    intervalOk: true,
    keyStatus: "",
    keyOk: true,
    forecastKeyStatus: "",
    forecastKeyOk: true,

    get numericCityKeyless() {
      return !this.apiKeySet && /^\d+$/.test((this.cfg.city || "").trim());
    },

    async init() {
      await this.load();
      await this.refreshCurrent();
    },

    load() {
      return this.loadWith(async () => {
        const cfg = await getConfig("/api/v1/weather/config");
        this.cfg = {
          city: cfg.city || "",
          interval_min: cfg.interval_min || 20,
          wind: cfg.wind || "kmh",
          temp: cfg.temp || "c",
          pressure: cfg.pressure || "hpa",
        };
        this.apiKeySet = !!cfg.api_key_set;
        this.forecastKeySet = !!cfg.forecast_key_set;
      });
    },

    /** Plain words for what the device reports about a fetch. */
    fetchProblem(status) {
      if (/HTTP 401/.test(status)) {
        return "OpenWeatherMap refused the API key (HTTP 401). New keys can take a couple of hours to start working.";
      }
      if (/HTTP 404/.test(status)) return "OpenWeatherMap does not know this city (HTTP 404).";
      if (/HTTP 429/.test(status)) return "Too many requests for this API key (HTTP 429).";
      if (/HTTP -/.test(status)) return "The weather service could not be reached (" + status + ").";
      if (/NoMemory/.test(status)) return "The device ran out of memory reading the reply.";
      return "Last attempt: " + status + ".";
    },

    ageText(seconds) {
      return seconds < 60 ? "just now" : formatUptime(seconds).replace(/ \d+s$/, "") + " ago";
    },

    dayName(index) {
      if (index === 0) return "Today";
      const day = new Date(Date.now() + index * 86400000);
      return day.toLocaleDateString("en-US", { weekday: "long" });
    },

    async refreshCurrent() {
      try {
        this.current = await getConfig("/api/v1/weather/current");
      } catch (e) {
        this.current = null;
      }
    },

    async forceRefresh() {
      this.refreshing = true;
      this.refreshStatus = "Fetching weather…";
      this.refreshOk = true;
      const r = await postConfig("/api/v1/weather/refresh", {});
      this.refreshOk = r.ok;
      await this.refreshCurrent();
      const forecastOk = !!(this.current && this.current.forecast && this.current.forecast.status === "ok");
      this.refreshStatus = !r.ok
        ? this.fetchProblem(r.message)
        : forecastOk
          ? "Weather and forecast updated"
          : "Weather updated, but not the forecast";
      this.refreshOk = r.ok && forecastOk;
      this.refreshing = false;
    },

    async saveCity() {
      const r = await postConfig("/api/v1/weather/config", {
        city: this.cfg.city.trim(),
      });
      this.cityOk = r.ok;
      this.cityStatus = r.message;
      await this.refreshCurrent();
    },

    async saveUnits() {
      const r = await postConfig("/api/v1/weather/config", {
        wind: this.cfg.wind,
        temp: this.cfg.temp,
        pressure: this.cfg.pressure,
      });
      this.unitOk = r.ok;
      this.unitStatus = r.message;
      await this.refreshCurrent();
    },

    async saveInterval() {
      const r = await postConfig("/api/v1/weather/config", {
        interval_min: Number(this.cfg.interval_min),
      });
      this.intervalOk = r.ok;
      this.intervalStatus = r.message;
    },

    async saveKey() {
      if (!this.apiKey.trim()) {
        this.keyOk = false;
        this.keyStatus = "Enter a key first, or click Clear key to remove the saved one";
        return;
      }
      const r = await postConfig("/api/v1/weather/config", {
        api_key: this.apiKey.trim(),
      });
      this.keyOk = r.ok;
      this.keyStatus = r.message;
      if (r.ok) {
        this.apiKeySet = true;
        this.apiKey = "";
        await this.refreshCurrent();
      }
    },

    async clearKey() {
      if (!confirm("Remove the saved OpenWeatherMap API key and switch back to keyless mode?")) {
        return;
      }
      const r = await postConfig("/api/v1/weather/config", { api_key: "" });
      this.keyOk = r.ok;
      this.keyStatus = r.ok ? "API key removed" : r.message;
      if (r.ok) {
        this.apiKeySet = false;
        this.apiKey = "";
        await this.refreshCurrent();
      }
    },

    async saveForecastKey() {
      if (!this.forecastKey.trim()) {
        this.forecastKeyOk = false;
        this.forecastKeyStatus = "Enter a forecast key first, or click Clear key";
        return;
      }
      const r = await postConfig("/api/v1/weather/config", {
        forecast_key: this.forecastKey.trim(),
      });
      this.forecastKeyOk = r.ok;
      this.forecastKeyStatus = r.message;
      if (r.ok) {
        this.forecastKeySet = true;
        this.forecastKey = "";
        await this.refreshCurrent();
      }
    },

    async clearForecastKey() {
      if (!confirm("Remove the saved forecast API key?")) return;
      const r = await postConfig("/api/v1/weather/config", { forecast_key: "" });
      this.forecastKeyOk = r.ok;
      this.forecastKeyStatus = r.ok ? "Forecast key removed" : r.message;
      if (r.ok) {
        this.forecastKeySet = false;
        this.forecastKey = "";
        await this.refreshCurrent();
      }
    },
  };
}

function timePage() {
  return {
    ...loadable(),
    cfg: {
      tz_mode: "auto",
      utc_offset_min: 0,
      hour_color: "#FFFFFF",
      minute_color: "#FFFFFF",
      second_color: "#FFFFFF",
      format12h: false,
      date_format: "DD/MM/YYYY",
      colon_blink: false,
      ntp_server: "",
    },
    offsetSource: "manual",
    effectiveOffset: 0,
    tzLookupStatus: "",
    ntpInfo: { lastOk: false, lastStatus: "Checking…", lastSyncTime: 0 },
    syncingNtp: false,
    nowTick: new Date(),
    tzStatus: "",
    tzOk: true,
    styleStatus: "",
    styleOk: true,
    ntpStatus: "",
    ntpOk: true,

    init() {
      setInterval(() => {
        this.nowTick = new Date();
      }, 1000);
      return Promise.all([this.load(), this.loadNtpStatus()]);
    },

    load() {
      return this.loadWith(async () => {
        const cfg = await getConfig("/api/v1/time/config");
        Object.assign(this.cfg, cfg);
        // The clocks show the month by name, so only the order still matters.
        if (cfg.date_format !== "MM/DD/YYYY") this.cfg.date_format = "DD/MM/YYYY";
        this.offsetSource = cfg.offset_source || "manual";
        this.effectiveOffset = cfg.effective_offset_min || 0;
        this.tzLookupStatus = cfg.tz_status || "";
      });
    },

    async loadNtpStatus() {
      try {
        this.ntpInfo = await getConfig("/api/v1/ntp/status");
      } catch (e) {
        /* ignore */
      }
    },

    async syncNtpNow() {
      this.syncingNtp = true;
      this.ntpOk = true;
      this.ntpStatus = "Syncing with NTP server…";
      const r = await postConfig("/api/v1/ntp/sync", {});
      this.ntpOk = r.ok;
      this.ntpStatus = r.data.lastStatus || (r.ok ? "Synced" : r.message);
      await this.loadNtpStatus();
      this.syncingNtp = false;
    },

    /** What the device shows right now: UTC plus its own offset. */
    get previewParts() {
      const d = new Date(this.nowTick.getTime() + this.effectiveOffset * 60000);
      const rawH = d.getUTCHours();
      const twelve = this.cfg.format12h;
      const hh = twelve ? String(rawH % 12 || 12) : String(rawH).padStart(2, "0");
      const mm = String(d.getUTCMinutes()).padStart(2, "0");
      const colon = !this.cfg.colon_blink || d.getUTCSeconds() % 2 === 0 ? ":" : " ";
      const ampm = twelve ? (rawH >= 12 ? "PM" : "AM") : "";
      const part = (options) =>
        d.toLocaleDateString("en-US", { timeZone: "UTC", ...options }).toUpperCase();
      const month = part({ month: "short" });
      const day = d.getUTCDate();
      const date =
        part({ weekday: "short" }) +
        " " +
        (this.cfg.date_format === "MM/DD/YYYY" ? `${month} ${day}` : `${day} ${month}`);
      return { hh, mm, colon, ampm, date };
    },

    offsetLabel() {
      const total = Number(this.effectiveOffset) || 0;
      const abs = Math.abs(total);
      const hours = String(Math.floor(abs / 60)).padStart(2, "0");
      const minutes = String(abs % 60).padStart(2, "0");
      return "UTC" + (total < 0 ? "-" : "+") + hours + ":" + minutes;
    },

    sourceNote() {
      switch (this.offsetSource) {
        case "weather":
          return "from your city, via OpenWeatherMap";
        case "ip":
          return "from IP geolocation";
        case "cached":
          return "cached from the last automatic lookup";
        default:
          return this.cfg.tz_mode === "auto"
            ? "manual fallback until automatic lookup succeeds"
            : "manual setting";
      }
    },

    async saveTz() {
      const r = await postConfig("/api/v1/time/config", {
        tz_mode: this.cfg.tz_mode,
        utc_offset_min: Number(this.cfg.utc_offset_min),
      });
      this.tzOk = r.ok;
      this.tzStatus = r.message;
      await this.load();
    },

    async saveStyle() {
      const r = await postConfig("/api/v1/time/config", {
        hour_color: this.cfg.hour_color,
        minute_color: this.cfg.minute_color,
        second_color: this.cfg.second_color,
        format12h: !!this.cfg.format12h,
        date_format: this.cfg.date_format,
        colon_blink: !!this.cfg.colon_blink,
      });
      this.styleOk = r.ok;
      this.styleStatus = r.message;
      await this.load();
    },

    async saveNtp() {
      const r = await postConfig("/api/v1/time/config", {
        ntp_server: this.cfg.ntp_server.trim(),
      });
      this.ntpOk = r.ok;
      this.ntpStatus = r.message;
      await this.load();
    },
  };
}

function picturesPage() {
  return {
    ...loadable(),
    cfg: { auto_display: true, shuffle: true, interval_s: 30 },
    status: "",
    statusOk: true,

    init() {
      return this.loadWith(async () => {
        const cfg = await getConfig("/api/v1/pictures/config");
        this.cfg.auto_display = !!cfg.auto_display;
        this.cfg.shuffle = !!cfg.shuffle;
        this.cfg.interval_s = cfg.interval_s || 30;
      });
    },

    async save() {
      const r = await postConfig("/api/v1/pictures/config", {
        auto_display: !!this.cfg.auto_display,
        shuffle: !!this.cfg.shuffle,
        interval_s: Number(this.cfg.interval_s),
      });
      this.statusOk = r.ok;
      this.status = r.message;
    },
  };
}

function settingsPage() {
  return {
    ...loadable(),
    cfg: {
      theme: 0,
      auto_switch: false,
      auto_switch_interval_s: 30,
      auto_switch_mask: 0,
      seconds_mask: 0,
      brightness: 60,
      night_mode: true,
      night_start: "22:00",
      night_end: "07:00",
      night_brightness: 15,
      rotation: 0,
      night_active: false,
    },
    themes: [],
    rotate: [],
    seconds: [],
    webReady: false,
    info: {},
    web: {
      auth_enabled: false,
      user: "admin",
      password: "",
      password_set: false,
      lifetime_s: 0,
      ap_mode: false,
      lifetime_remaining_s: 0,
    },
    themeStatus: "",
    themeOk: true,
    switchStatus: "",
    switchOk: true,
    brightnessStatus: "",
    brightnessOk: true,
    nightStatus: "",
    nightOk: true,
    rotationStatus: "",
    rotationOk: true,
    webStatus: "",
    webOk: true,
    resetStatus: "",
    resetOk: true,
    humanFileSize,
    formatUptime,
    signalLevel,

    get storagePct() {
      const total = Number(this.info.fs_total) || 0;
      const used = Number(this.info.fs_used) || 0;
      return total > 0 ? Math.min(100, Math.round((used / total) * 100)) : 0;
    },

    async init() {
      await Promise.all([this.load(), this.loadWeb(), this.loadInfo()]);
      setInterval(() => {
        if (this.web.lifetime_remaining_s > 0) {
          this.web.lifetime_remaining_s--;
        }
      }, 1000);
    },

    load() {
      return this.loadWith(async () => {
        const cfg = await getConfig("/api/v1/display/config");
        Object.assign(this.cfg, cfg);
        this.themes = cfg.themes || [];
        const flags = (mask) => this.themes.map((_, i) => (Number(mask) & (1 << i)) !== 0);
        this.rotate = flags(cfg.auto_switch_mask);
        this.seconds = flags(cfg.seconds_mask);
      });
    },

    async retry() {
      await Promise.all([this.load(), this.loadWeb(), this.loadInfo()]);
    },

    hasSeconds(name) {
      return name.startsWith("Weather Clock");
    },

    toMask(flags) {
      return flags.reduce((mask, on, i) => (on ? mask | (1 << i) : mask), 0);
    },

    async saveSeconds() {
      const r = await postConfig("/api/v1/display/config", {
        seconds_mask: this.toMask(this.seconds),
      });
      this.themeOk = r.ok;
      this.themeStatus = r.message;
    },

    async loadWeb() {
      try {
        const web = await getConfig("/api/v1/web/config");
        Object.assign(this.web, web, { password: "" });
        this.webReady = true;
      } catch (e) {
        this.webReady = false;
        this.loadError = "Could not load security settings from the device (" + e.message + ").";
      }
    },

    async loadInfo() {
      try {
        this.info = await getConfig("/api/v1/system/info");
      } catch (e) {
        this.info = {};
      }
    },

    async pickTheme(index) {
      const r = await postConfig("/api/v1/display/config", { theme: index });
      this.themeOk = r.ok;
      this.themeStatus = r.message;
      if (r.ok) {
        this.cfg.theme = index;
        if (this.themes[index]) {
          this.info.theme = index;
          this.info.theme_name = this.themes[index];
        }
      }
    },

    async saveSwitch() {
      const mask = this.toMask(this.rotate);
      if (this.cfg.auto_switch && this.rotate.filter(Boolean).length < 2) {
        this.switchOk = false;
        this.switchStatus = "Tick at least two themes to switch between them";
        return;
      }
      const r = await postConfig("/api/v1/display/config", {
        auto_switch: !!this.cfg.auto_switch,
        auto_switch_interval_s: Number(this.cfg.auto_switch_interval_s),
        auto_switch_mask: mask,
      });
      this.switchOk = r.ok;
      this.switchStatus = r.message;
    },

    async saveBrightness() {
      const r = await postConfig("/api/v1/display/config", {
        brightness: Number(this.cfg.brightness),
      });
      this.brightnessOk = r.ok;
      this.brightnessStatus = r.message;
    },

    async saveNight() {
      const r = await postConfig("/api/v1/display/config", {
        night_mode: !!this.cfg.night_mode,
        night_start: this.cfg.night_start,
        night_end: this.cfg.night_end,
        night_brightness: Number(this.cfg.night_brightness),
      });
      this.nightOk = r.ok;
      this.nightStatus = r.message;
      if (r.ok) await this.load();
    },

    async saveRotation() {
      const r = await postConfig("/api/v1/display/config", {
        rotation: Number(this.cfg.rotation),
      });
      this.rotationOk = r.ok;
      this.rotationStatus = r.message;
    },

    async saveWeb() {
      const payload = {
        user: this.web.user,
        lifetime_s: Number(this.web.lifetime_s),
        auth_enabled: !!this.web.auth_enabled,
      };
      if (this.web.password) payload.password = this.web.password;

      const r = await postConfig("/api/v1/web/config", payload);
      this.webOk = r.ok;
      this.webStatus = r.message;
      this.web.password = "";
      await this.loadWeb();
    },

    async factoryReset() {
      if (
        !confirm(
          "Clear all settings? Uploaded pictures are kept. The device will reboot.",
        )
      )
        return;
      const r = await postConfig("/api/v1/system/factory-reset", {});
      this.resetOk = r.ok;
      this.resetStatus = r.message;
    },

    async reboot() {
      if (!confirm("Reboot the device?")) return;
      const r = await postConfig("/api/v1/reboot", {});
      this.resetOk = r.ok;
      this.resetStatus = r.ok ? "Rebooting… this page reloads when the device is back." : r.message;
      if (r.ok && !(await waitForDevice())) {
        this.resetOk = false;
        this.resetStatus = "The device has not come back at this address. Check its screen for the IP.";
      }
    },
  };
}
