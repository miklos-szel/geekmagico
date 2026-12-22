const DEFAULT_OTA_URL =
  "https://raw.githubusercontent.com/miklos-szel/geekmagico/ota/manifest.json";
const OTA_URL_STORAGE_KEY = "gm.otaUrl";

function parseSemver(version) {
  const m = String(version || "").trim().match(/^v?(\d+)\.(\d+)\.(\d+)/);
  if (!m) return null;
  return [Number(m[1]), Number(m[2]), Number(m[3])];
}

function compareVersions(current, remote) {
  const cur = String(current || "").trim();
  const rem = String(remote || "").trim();
  if (!rem) return "unknown";
  if (cur && cur === rem) return "same";

  const a = parseSemver(cur);
  const b = parseSemver(rem);
  if (!a || !b) return cur ? "different" : "unknown";

  for (let i = 0; i < 3; i += 1) {
    if (b[i] > a[i]) return "newer";
    if (b[i] < a[i]) return "older";
  }
  return "different";
}

function isValidMd5(value) {
  return typeof value === "string" && /^[0-9a-fA-F]{32}$/.test(value.trim());
}

function resolveUrl(href, base) {
  try {
    return new URL(href, base).href;
  } catch (e) {
    return href;
  }
}

function otaUploadHandler() {
  let savedUrl = DEFAULT_OTA_URL;
  try {
    savedUrl = localStorage.getItem(OTA_URL_STORAGE_KEY) || DEFAULT_OTA_URL;
  } catch (e) {
    /* ignore storage errors */
  }

  return {
    uploading: false,
    phaseLabel: "",
    uploadMessage: "",
    uploadOk: true,
    uploadType: "firmware",
    progress: 0,
    etaText: "",
    xhr: null,
    abortController: null,

    otaUrl: savedUrl,
    directUrlType: "firmware",
    checking: false,
    checkMessage: "",
    checkOk: true,
    manifest: null,

    get isDefaultUrl() {
      return this.otaUrl.trim() === DEFAULT_OTA_URL;
    },

    get isDirectBinUrl() {
      try {
        const u = new URL(this.otaUrl.trim());
        return u.pathname.toLowerCase().endsWith(".bin");
      } catch (e) {
        return this.otaUrl.trim().toLowerCase().endsWith(".bin");
      }
    },

    resetOtaUrl() {
      this.otaUrl = DEFAULT_OTA_URL;
      this.manifest = null;
      this.checkMessage = "";
      try {
        localStorage.removeItem(OTA_URL_STORAGE_KEY);
      } catch (e) {
        /* ignore */
      }
    },

    saveOtaUrl() {
      const trimmed = this.otaUrl.trim();
      try {
        if (!trimmed || trimmed === DEFAULT_OTA_URL) {
          localStorage.removeItem(OTA_URL_STORAGE_KEY);
        } else {
          localStorage.setItem(OTA_URL_STORAGE_KEY, trimmed);
        }
      } catch (e) {
        /* ignore */
      }
    },

    versionRelation(currentVersion) {
      if (!this.manifest) return "unknown";
      return compareVersions(currentVersion, this.manifest.version);
    },

    versionBadgeLabel(currentVersion) {
      switch (this.versionRelation(currentVersion)) {
        case "newer":
          return "Update available";
        case "same":
          return "Up to date";
        case "older":
          return "Older version";
        case "different":
          return "Release build available";
        default:
          return "Manifest loaded";
      }
    },

    versionBadgeClass(currentVersion) {
      switch (this.versionRelation(currentVersion)) {
        case "newer":
          return "is-accent";
        case "same":
          return "is-ok";
        case "older":
        case "different":
          return "is-warn";
        default:
          return "";
      }
    },

    async checkForUpdates() {
      const url = this.otaUrl.trim();
      if (!url) {
        this.checkOk = false;
        this.checkMessage = "Enter a manifest or .bin URL";
        return;
      }

      if (!/^https?:\/\//i.test(url)) {
        this.checkOk = false;
        this.checkMessage = "URL must start with http:// or https://";
        return;
      }

      this.saveOtaUrl();

      if (this.isDirectBinUrl) {
        await this.flashDirectUrl();
        return;
      }

      this.checking = true;
      this.checkOk = true;
      this.checkMessage = "Checking for updates…";
      this.manifest = null;

      try {
        const resp = await fetch(url, { cache: "no-store" });
        if (!resp.ok) {
          this.checkOk = false;
          this.checkMessage =
            resp.status === 404
              ? "Manifest not found (HTTP 404). Publish the ota branch with scripts/publish-ota.sh or enter another URL."
              : "Failed to fetch manifest (HTTP " + resp.status + ")";
          return;
        }

        const data = await resp.json();
        const fw = data && data.firmware && data.firmware.url ? data.firmware : null;
        const fs = data && data.littlefs && data.littlefs.url ? data.littlefs : null;
        if (!data || !data.version || (!fw && !fs)) {
          this.checkOk = false;
          this.checkMessage = "Invalid OTA manifest format";
          return;
        }

        this.manifest = {
          version: String(data.version),
          published_at: data.published_at ? String(data.published_at) : "",
          release_url: data.release_url ? String(data.release_url) : "",
          requires_fs: !!data.requires_fs,
          notes: data.notes ? String(data.notes) : "",
          firmware: fw
            ? {
                url: resolveUrl(fw.url, url),
                size: Number(fw.size) || 0,
                md5: isValidMd5(fw.md5) ? fw.md5.trim().toLowerCase() : "",
              }
            : null,
          littlefs: fs
            ? {
                url: resolveUrl(fs.url, url),
                size: Number(fs.size) || 0,
                md5: isValidMd5(fs.md5) ? fs.md5.trim().toLowerCase() : "",
              }
            : null,
        };
        this.checkOk = true;
        this.checkMessage = "";
      } catch (e) {
        this.checkOk = false;
        this.checkMessage = "Could not fetch manifest (network or CORS error)";
      } finally {
        this.checking = false;
      }
    },

    async flashFromManifest(target) {
      if (!this.manifest) return;
      const entry = target === "firmware" ? this.manifest.firmware : this.manifest.littlefs;
      if (!entry || !entry.url) return;

      const filename = target === "firmware" ? "firmware.bin" : "littlefs.bin";
      await this.downloadAndFlash(entry.url, target, entry.md5, entry.size, filename);
    },

    async flashDirectUrl() {
      const url = this.otaUrl.trim();
      if (!url || !/^https?:\/\//i.test(url)) {
        this.uploadOk = false;
        this.uploadMessage = "Enter a valid http:// or https:// .bin URL";
        return;
      }

      this.saveOtaUrl();
      const target = this.directUrlType;
      const filename = target === "firmware" ? "firmware.bin" : "littlefs.bin";
      await this.downloadAndFlash(url, target, "", 0, filename);
    },

    async downloadAndFlash(url, target, md5, expectedSize, filename) {
      if (this.uploading) return;

      if (
        target === "fs" &&
        !window.confirm(
          "Flashing littlefs.bin replaces the web UI, icons, pictures, and config.json (WiFi credentials in EEPROM survive). Continue?"
        )
      ) {
        return;
      }

      this.uploading = true;
      this.phaseLabel = "Downloading";
      this.uploadOk = true;
      this.uploadMessage = "Downloading " + filename + "…";
      this.progress = 0;
      this.etaText = "";
      this.abortController = new AbortController();

      let blob = null;
      try {
        const resp = await fetch(url, {
          cache: "no-store",
          signal: this.abortController.signal,
        });
        if (!resp.ok) {
          throw new Error("Download failed (HTTP " + resp.status + ")");
        }

        const total = Number(resp.headers.get("Content-Length")) || Number(expectedSize) || 0;
        const startTime = Date.now();

        if (resp.body && typeof resp.body.getReader === "function") {
          const reader = resp.body.getReader();
          const chunks = [];
          let received = 0;

          while (true) {
            const { done, value } = await reader.read();
            if (done) break;
            chunks.push(value);
            received += value.byteLength;
            if (total > 0) {
              this.progress = Math.min(100, Math.round((received / total) * 100));
              const elapsed = (Date.now() - startTime) / 1000;
              const rate = received / Math.max(elapsed, 0.001);
              const remaining = Math.max(0, total - received);
              this.etaText = rate > 0 ? "ETA: " + Math.round(remaining / rate) + "s" : "";
            } else {
              this.progress = Math.min(99, this.progress + 2);
            }
          }
          blob = new Blob(chunks, { type: "application/octet-stream" });
        } else {
          const buf = await resp.arrayBuffer();
          blob = new Blob([buf], { type: "application/octet-stream" });
          this.progress = 100;
        }
      } catch (e) {
        this.uploading = false;
        this.phaseLabel = "";
        this.etaText = "";
        this.abortController = null;
        this.uploadOk = false;
        if (e && e.name === "AbortError") {
          this.uploadMessage = "Download canceled";
        } else {
          this.uploadMessage =
            e && e.message && e.message.startsWith("Download failed")
              ? e.message
              : "Download failed (network or CORS error)";
        }
        return;
      }

      this.abortController = null;

      if (!blob || blob.size === 0) {
        this.uploading = false;
        this.phaseLabel = "";
        this.uploadOk = false;
        this.uploadMessage = "Downloaded file is empty";
        return;
      }

      // ESP8266 application binaries always begin with magic byte 0xE9.
      if (target === "firmware") {
        const header = new Uint8Array(await blob.slice(0, 1).arrayBuffer());
        if (header[0] !== 0xe9) {
          this.uploading = false;
          this.phaseLabel = "";
          this.uploadOk = false;
          this.uploadMessage = "Downloaded file is not a valid ESP8266 firmware binary";
          return;
        }
      }

      this.uploadBlob(blob, filename, target, md5);
    },

    async uploadFile() {
      const fileInput = this.$refs.fileInput;
      if (!fileInput.files.length) {
        this.uploadOk = false;
        this.uploadMessage = "Please select a .bin file";
        return;
      }

      const file = fileInput.files[0];
      if (!file.name.toLowerCase().endsWith(".bin")) {
        this.uploadOk = false;
        this.uploadMessage = "Only .bin files are allowed";
        return;
      }

      if (
        this.uploadType === "fs" &&
        !window.confirm(
          "Flashing littlefs.bin replaces the web UI, icons, pictures, and config.json (WiFi credentials in EEPROM survive). Continue?"
        )
      ) {
        return;
      }

      this.uploadBlob(file, file.name, this.uploadType, "");
    },

    uploadBlob(blob, filename, target, md5) {
      let endpoint = target === "firmware" ? "/api/v1/ota/fw" : "/api/v1/ota/fs";
      if (isValidMd5(md5)) {
        endpoint += "?md5=" + encodeURIComponent(md5.trim().toLowerCase());
      }

      this.uploading = true;
      this.phaseLabel = "Flashing";
      this.uploadOk = true;
      this.uploadMessage = "Uploading " + filename + "… do not unplug the device.";
      this.progress = 0;
      this.etaText = "";

      const formData = new FormData();
      formData.append("file", blob, filename);

      this.xhr = new XMLHttpRequest();
      const startTime = Date.now();

      this.xhr.upload.onprogress = (e) => {
        if (e.lengthComputable) {
          this.progress = Math.round((e.loaded / e.total) * 100);
          const elapsed = (Date.now() - startTime) / 1000;
          const rate = e.loaded / Math.max(elapsed, 0.001);
          const remaining = e.total - e.loaded;
          this.etaText = rate > 0 ? "ETA: " + Math.round(remaining / rate) + "s" : "";
        } else {
          this.progress = Math.min(99, this.progress + 1);
        }
      };

      this.xhr.onload = () => {
        this.uploading = false;
        this.phaseLabel = "";
        let data = {};
        try {
          data = JSON.parse(this.xhr.responseText || "{}");
        } catch (e) {
          /* ignore */
        }

        const ok =
          this.xhr.status >= 200 &&
          this.xhr.status < 300 &&
          data.status !== "error" &&
          data.status !== "Error";

        this.uploadOk = ok;
        if (ok) {
          this.progress = 100;
          this.etaText = "";
          this.uploadMessage =
            (data.message || "Update OK") + " — restarting, this page reloads when the device is back.";
          waitForDevice().then((back) => {
            if (back) return;
            this.uploadOk = false;
            this.uploadMessage = "The device has not come back at this address. Check its screen for the IP.";
          });
        } else {
          this.etaText = "";
          this.uploadMessage =
            "OTA failed: " + (data.message || this.xhr.responseText || "HTTP " + this.xhr.status);
        }
        this.xhr = null;
      };

      this.xhr.onerror = () => {
        this.uploading = false;
        this.phaseLabel = "";
        this.uploadOk = false;
        this.uploadMessage = "Upload failed (network error)";
        this.xhr = null;
      };

      this.xhr.onabort = () => {
        this.uploading = false;
        this.phaseLabel = "";
        this.uploadOk = false;
        this.uploadMessage = "Upload canceled";
        this.xhr = null;
      };

      this.xhr.open("POST", endpoint);
      this.xhr.withCredentials = true;
      this.xhr.send(formData);
    },

    async cancelUpload() {
      if (this.abortController) {
        try {
          this.abortController.abort();
        } catch (e) {
          // ignore
        }
        this.abortController = null;
      }

      const wasUploadingToDevice = !!this.xhr;
      if (this.xhr) {
        try {
          this.xhr.abort();
        } catch (e) {
          // ignore
        }
        this.xhr = null;
      }

      if (wasUploadingToDevice) {
        try {
          await apiFetch("/api/v1/ota/cancel", { method: "POST" });
        } catch (e) {
          // ignore
        }
      }

      this.uploading = false;
      this.phaseLabel = "";
      this.progress = 0;
      this.etaText = "";
    },
  };
}
