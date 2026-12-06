function otaUploadHandler() {
  return {
    uploading: false,
    uploadMessage: "",
    uploadOk: true,
    uploadType: "firmware",
    progress: 0,
    etaText: "",
    xhr: null,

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

      const endpoint =
        this.uploadType === "firmware" ? "/api/v1/ota/fw" : "/api/v1/ota/fs";

      this.uploading = true;
      this.uploadOk = true;
      this.uploadMessage = "Uploading… do not unplug the device.";
      this.progress = 0;
      this.etaText = "";

      const formData = new FormData();
      formData.append("file", file);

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
          this.uploadMessage = (data.message || "Update OK") + " — rebooting…";
        } else {
          this.etaText = "";
          this.uploadMessage =
            "OTA failed: " + (data.message || this.xhr.responseText || "HTTP " + this.xhr.status);
        }
        this.xhr = null;
      };

      this.xhr.onerror = () => {
        this.uploading = false;
        this.uploadOk = false;
        this.uploadMessage = "Upload failed (network error)";
        this.xhr = null;
      };

      this.xhr.onabort = () => {
        this.uploading = false;
        this.uploadOk = false;
        this.uploadMessage = "Upload canceled";
        this.xhr = null;
      };

      this.xhr.open("POST", endpoint);
      this.xhr.withCredentials = true;
      this.xhr.send(formData);
    },

    async cancelUpload() {
      if (this.xhr) {
        try {
          this.xhr.abort();
        } catch (e) {
          // ignore
        }
      }

      try {
        await apiFetch("/api/v1/ota/cancel", { method: "POST" });
      } catch (e) {
        // ignore
      }
      this.uploading = false;
      this.progress = 0;
      this.etaText = "";
    },
  };
}
