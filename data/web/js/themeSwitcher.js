function themeSwitcher() {
  return {
    scheme: localStorage.getItem("picoPreferredColorScheme") || "auto",

    get effectiveScheme() {
      if (this.scheme === "auto") {
        return window.matchMedia("(prefers-color-scheme: dark)").matches
          ? "dark"
          : "light";
      }
      return this.scheme;
    },

    get isDark() {
      return this.effectiveScheme === "dark";
    },

    applyScheme() {
      document.documentElement.setAttribute("data-theme", this.effectiveScheme);
    },

    toggleTheme() {
      const next = this.effectiveScheme === "dark" ? "light" : "dark";
      this.scheme = next;
      localStorage.setItem("picoPreferredColorScheme", next);
      this.applyScheme();
    },

    init() {
      this.scheme = localStorage.getItem("picoPreferredColorScheme") || "auto";
      this.applyScheme();
      window
        .matchMedia("(prefers-color-scheme: dark)")
        .addEventListener("change", () => {
          if (this.scheme === "auto") this.applyScheme();
        });
    },
  };
}
