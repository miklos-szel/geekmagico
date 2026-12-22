/**
 * Media manager for the Pictures page.
 *
 * Uploads run sequentially (ESP8266WebServer handles one multipart at a time),
 * and JPEGs can optionally be center-cropped & resized to 240x240 client-side
 * in an HTML5 canvas before upload so phone photos work with zero CLI tools.
 */
const MAX_NAME_LEN = 31;
const PANEL_SIZE = 240;
// The device refuses uploads below this much free space.
const FREE_SPACE_SLACK = 8192;

function shortenName(name) {
  if (name.length <= MAX_NAME_LEN) return name;

  const dot = name.lastIndexOf(".");
  const ext = dot > 0 ? name.slice(dot).toLowerCase() : "";
  const stem = dot > 0 ? name.slice(0, dot) : name;

  let hash = 0;
  for (let i = 0; i < name.length; i++) {
    hash = (hash * 31 + name.charCodeAt(i)) >>> 0;
  }
  const tag = "_" + hash.toString(36).slice(0, 4);

  const room = MAX_NAME_LEN - ext.length - tag.length;
  return stem.slice(0, Math.max(1, room)) + tag + ext;
}

/** Resize & center-crop a JPEG to 240x240 in-browser; returns original Blob on fallback. */
function resizeJpegToPanel(file) {
  return new Promise((resolve) => {
    const url = URL.createObjectURL(file);
    const img = new Image();
    img.onload = () => {
      URL.revokeObjectURL(url);
      if (img.width <= PANEL_SIZE && img.height <= PANEL_SIZE) {
        resolve(file);
        return;
      }
      const canvas = document.createElement("canvas");
      canvas.width = PANEL_SIZE;
      canvas.height = PANEL_SIZE;
      const ctx = canvas.getContext("2d");
      if (!ctx) {
        resolve(file);
        return;
      }
      const side = Math.min(img.width, img.height);
      const sx = Math.floor((img.width - side) / 2);
      const sy = Math.floor((img.height - side) / 2);
      ctx.drawImage(img, sx, sy, side, side, 0, 0, PANEL_SIZE, PANEL_SIZE);
      canvas.toBlob(
        (blob) => resolve(blob || file),
        "image/jpeg",
        0.85,
      );
    };
    img.onerror = () => {
      URL.revokeObjectURL(url);
      resolve(file);
    };
    img.src = url;
  });
}

function fileManager(dir) {
  return {
    dir,
    files: [],
    current: "",
    loaded: false,
    freeBytes: 0,
    totalBytes: 0,
    usedBytes: 0,
    uploading: false,
    cancelRequested: false,
    autoResize: true,
    dragOver: false,
    queue: [],
    status: "",
    statusOk: true,
    checked: {},
    deletingBulk: false,
    previewName: "",
    previewUrl: "",
    humanFileSize,

    get freeHR() {
      return humanFileSize(this.freeBytes);
    },

    get usedHR() {
      return humanFileSize(this.usedBytes);
    },

    get totalHR() {
      return humanFileSize(this.totalBytes);
    },

    get usedPct() {
      return this.totalBytes > 0
        ? Math.min(100, Math.round((this.usedBytes / this.totalBytes) * 100))
        : 0;
    },

    async init() {
      await this.refresh();
    },

    async refresh() {
      this.loaded = false;
      try {
        const res = await apiFetch(`/api/v1/files?dir=${this.dir}`);
        if (!res.ok) throw new Error("HTTP " + res.status);
        const data = await res.json();
        this.files = data.files || [];
        this.current = data.current || "";
        this.freeBytes = data.freeBytes || 0;
        this.totalBytes = data.totalBytes || 0;
        this.usedBytes = data.usedBytes || 0;
      } catch (e) {
        this.files = [];
        this.statusOk = false;
        this.status = "Could not read file list: " + e;
      }

      const present = new Set(this.files.map((f) => f.name));
      for (const name of Object.keys(this.checked)) {
        if (!present.has(name)) delete this.checked[name];
      }

      this.loaded = true;
    },

    enqueueFiles(fileList) {
      if (this.uploading) return;
      const picked = Array.from(fileList || []);
      const accepted = picked.filter((f) => /\.(jpe?g|gif)$/i.test(f.name));
      const skipped = picked.length - accepted.length;

      let renamed = 0;
      const taken = new Set();
      this.queue = accepted.map((f) => {
        // Two folders can hold the same name; the device has only one.
        let short = shortenName(f.name);
        for (let n = 2; taken.has(short.toLowerCase()); n++) {
          short = shortenName(f.name.replace(/(\.[^.]*)$/, `-${n}$1`));
        }
        taken.add(short.toLowerCase());
        if (short !== f.name) renamed++;
        return {
          file: f,
          name: short,
          original: f.name,
          size: f.size,
          state: short !== f.name ? "will rename" : "queued",
        };
      });

      this.statusOk = accepted.length > 0;
      this.status =
        `${accepted.length} file(s) ready` +
        (skipped > 0 ? ` — ${skipped} skipped (not JPG/GIF)` : "") +
        (renamed > 0 ? ` — ${renamed} renamed` : "");
    },

    onPick(event) {
      this.enqueueFiles(event.target.files);
      event.target.value = "";
    },

    onDrop(event) {
      this.dragOver = false;
      this.enqueueFiles(event.dataTransfer && event.dataTransfer.files);
    },

    async uploadAll() {
      if (this.queue.length === 0) {
        this.statusOk = false;
        this.status = "Choose or drop files first";
        return;
      }

      this.uploading = true;
      this.cancelRequested = false;

      let done = 0;
      let failed = 0;

      for (const item of this.queue) {
        if (this.cancelRequested) {
          item.state = "cancelled";
          continue;
        }

        let blobToSend = item.file;
        const isJpeg = /\.jpe?g$/i.test(item.name);
        if (this.autoResize && isJpeg) {
          item.state = "resizing…";
          blobToSend = await resizeJpegToPanel(item.file);
        }

        if (blobToSend.size + FREE_SPACE_SLACK > this.freeBytes) {
          item.state = "no space";
          failed++;
          this.statusOk = false;
          this.status = "Out of space on the device — stopping";
          break;
        }

        item.state = "uploading…";

        try {
          const form = new FormData();
          form.append("upload", blobToSend, item.name);

          const res = await apiFetch(`/api/v1/files?dir=${this.dir}`, {
            method: "POST",
            body: form,
          });
          const data = await res.json().catch(() => ({}));

          if (res.ok && data.status === "ok") {
            item.state = "done";
            done++;
            if (typeof data.freeBytes === "number") {
              this.freeBytes = data.freeBytes;
            }
          } else {
            item.state = data.message || "failed";
            failed++;
          }
        } catch (e) {
          item.state = "failed";
          failed++;
        }
      }

      this.uploading = false;
      this.statusOk = failed === 0;
      this.status = `Uploaded ${done}, failed ${failed}`;
      this.queue = this.queue.filter((item) => item.state !== "done");
      await this.refresh();
    },

    cancel() {
      this.cancelRequested = true;
      this.status = "Cancelling after the current file…";
    },

    clearQueue() {
      this.queue = [];
      this.status = "";
    },

    get selectedNames() {
      return Object.keys(this.checked).filter((name) => this.checked[name]);
    },

    get allChecked() {
      return (
        this.files.length > 0 &&
        this.files.every((f) => this.checked[f.name])
      );
    },

    toggleAll(value) {
      for (const f of this.files) this.checked[f.name] = value;
    },

    openPreview(name) {
      this.previewName = name;
      this.previewUrl = `/api/v1/files/raw?dir=${encodeURIComponent(this.dir)}&name=${encodeURIComponent(name)}`;
    },

    closePreview() {
      this.previewName = "";
      this.previewUrl = "";
    },

    async deleteOne(name) {
      const res = await apiFetch(`/api/v1/files?dir=${this.dir}`, {
        method: "DELETE",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ name }),
      });
      const data = await res.json().catch(() => ({}));
      return { ok: res.ok, message: data.message };
    },

    async remove(name) {
      if (!confirm(`Delete ${name}? This cannot be undone.`)) return;

      try {
        const r = await this.deleteOne(name);
        this.statusOk = r.ok;
        this.status = r.message || (r.ok ? "Deleted" : "Delete failed");
      } catch (e) {
        this.statusOk = false;
        this.status = "Delete failed: " + e;
      }

      delete this.checked[name];
      await this.refresh();
    },

    async removeSelected() {
      const names = this.selectedNames;
      if (names.length === 0) return;

      const label =
        names.length === this.files.length
          ? `all ${names.length} picture(s)`
          : `${names.length} selected picture(s)`;
      if (!confirm(`Delete ${label}? This cannot be undone.`)) return;

      this.deletingBulk = true;
      let done = 0;
      let failed = 0;

      for (const name of names) {
        try {
          const r = await this.deleteOne(name);
          if (r.ok) done++;
          else failed++;
        } catch (e) {
          failed++;
        }
        this.status = `Deleting… ${done + failed}/${names.length}`;
      }

      this.checked = {};
      this.deletingBulk = false;
      this.statusOk = failed === 0;
      this.status = `Deleted ${done}, failed ${failed}`;
      await this.refresh();
    },

    async select(name) {
      try {
        const res = await apiFetch(`/api/v1/files/set?dir=${this.dir}`, {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify({ name }),
        });
        const data = await res.json().catch(() => ({}));
        this.statusOk = res.ok;
        this.status = data.message || (res.ok ? "Pinned " + name : "Failed");
        if (res.ok) this.current = name;
        return res.ok;
      } catch (e) {
        this.statusOk = false;
        this.status = "Failed: " + e;
        return false;
      }
    },
  };
}
