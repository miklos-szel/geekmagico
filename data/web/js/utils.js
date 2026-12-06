// Apply saved color scheme immediately before first paint to avoid flash.
(function applyInitialTheme() {
  const stored = localStorage.getItem("picoPreferredColorScheme") || "auto";
  const effective =
    stored === "auto"
      ? window.matchMedia("(prefers-color-scheme: dark)").matches
        ? "dark"
        : "light"
      : stored;
  document.documentElement.setAttribute("data-theme", effective);
})();

function humanFileSize(bytes) {
  const value = Number(bytes);
  if (!Number.isFinite(value) || value <= 0) {
    return "0 B";
  }

  const k = 1024;
  const sizes = ["B", "KB", "MB", "GB"];
  const i = Math.min(
    sizes.length - 1,
    Math.floor(Math.log(value) / Math.log(k)),
  );

  return parseFloat((value / Math.pow(k, i)).toFixed(i === 0 ? 0 : 1)) + " " + sizes[i];
}

function formatUptime(seconds) {
  const total = Math.max(0, Math.floor(Number(seconds) || 0));
  const days = Math.floor(total / 86400);
  const hours = Math.floor((total % 86400) / 3600);
  const mins = Math.floor((total % 3600) / 60);
  const secs = total % 60;
  if (days > 0) return `${days}d ${hours}h ${mins}m`;
  if (hours > 0) return `${hours}h ${mins}m`;
  if (mins > 0) return `${mins}m ${secs}s`;
  return `${secs}s`;
}

function signalLevel(rssi) {
  const val = Number(rssi);
  if (!Number.isFinite(val) || val === 0) return 0;
  if (val >= -55) return 4;
  if (val >= -67) return 3;
  if (val >= -78) return 2;
  return 1;
}

// Auth is optional and handled by the browser: when HTTP Basic is enabled on
// the device the browser prompts and then attaches credentials itself.
function apiFetch(url, options = {}) {
  return fetch(url, { credentials: "same-origin", ...options });
}

function includeHTML(id, url, callback) {
  fetch(url)
    .then((response) => response.text())
    .then((data) => {
      const el = document.getElementById(id);
      if (!el) return;
      el.innerHTML = data;
      if (typeof callback === "function") callback();
    });
}
