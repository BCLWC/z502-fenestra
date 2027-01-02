/* Z50II Fenestra Web Customizer — client-side card package builder.
 * Supports:
 *   1) Auto-loading a hosted ./release/manifest.json bundle (GitHub Pages mode)
 *   2) Drag-and-drop / file picker for any z502-fenestra-*-card.zip
 *   3) Local FENESTRA/ folder import
 *   4) Dynamic FXBPKG01 BOOTPKG.BIN generation + ZIP download or direct SD write
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
(function () {
  "use strict";

  const Catalog = window.Z502PluginCatalog;
  const BootPkg = window.FxBootPkg;
  const Zip = window.FxZip;
  const Guide = window.Z502InstallGuide;
  const LOADER_RELEASES_URL = "https://github.com/BCLWC/z502-loader/releases";
  const LOADER_API_URL = "https://api.github.com/repos/BCLWC/z502-loader/releases?per_page=1";

  const I18N = {
    zh: {
      title: "Z50II Fenestra 插件自选打包器",
      subtitle: "像点菜一样勾选你需要的功能，浏览器本地自动重算并生成专属 BOOTPKG.BIN 与完整 SD 卡文件包，不上传任何文件。",
      loaderReleasesLink: "Loader 下载",
      releasesLink: "官方 Releases",
      usbLink: "USB 直连相机",
      usbSyncDock: "USB 同步到相机",
      guideLink: "完整安装教程",
      guideTitle: "完整安装与素材放置教程",
      guideDocsLink: "GitHub 文档",
      copiedRecipes: "已复制 RECIPES.TXT 示例模板",
      loaderPanelTitle: "前置引导器（z502-loader）",
      loaderPanelDesc: "仅首次使用或升级 Loader 时需要。请使用 AnyZCam ZFlashKit 的「Install（安装插件）」刷入 .zplugin（切勿点 Flash）；日常更新插件只需在下方重新打包 SD 卡文件，无需重刷 Loader。",
      loaderDownloadLatest: "下载最新 Loader (.zplugin)",
      loaderAllReleases: "全部版本",
      loaderPrerelease: "测试版",
      loaderDownloadBtnWithTag: (tag) => `下载 Loader ${tag} (.zplugin)`,
      step1Title: "加载基础卡包（一次即可）",
      changeSource: "更换卡包",
      dropTitle: "拖入官方卡包 .zip，或选择本地 FENESTRA 文件夹",
      dropHint: "支持任意版本的 z502-fenestra-*-card.zip（可从官方 Releases 下载），也支持直接读取已插在电脑上的 SD 卡目录。全程本地计算，零上传。",
      pickZip: "选择卡包 .zip",
      pickDir: "选择 FENESTRA 目录",
      step2Title: "按场景一键选择，或自由勾选插件",
      memTitle: "机身内存估算（按需加载 + 11 MiB Pool 0 + 6.53 MiB 双 Cave DDR）",
      selectAll: "全选可用",
      selectNone: "清空",
      step3Title: "打包选项与可选素材（快门声 / LUT / 主题）",
      previewTree: "预览卡内文件结构",
      hideTree: "收起文件结构",
      optBootpkgTitle: "生成按需加载 BOOTPKG.BIN（FXBPKG02，推荐）",
      optBootpkgDesc: "内置静态菜单目录：关闭的插件开机占 0 B 内存，支持插件独立「自启」开关、显式关闭自动卸载回收内存，并搭配原生 OpenVG 矢量胶囊/灯条菜单控件。",
      optLooseTitle: "同时写入 PLUGINS/*.WLM 独立副本",
      optLooseDesc: "仅包含已勾选插件，方便日后删掉 BOOTPKG.BIN 时回退目录加载。",
      assetSndTitle: "自定义快门声 / 提示音（SND/）",
      assetLutTitle: "3D LUT 文件（LUTS/）",
      assetThemeTitle: "界面主题文件（THEMES/）",
      addWav: "+ 添加 .WAV",
      addCube: "+ 添加 .CUBE",
      addFth: "+ 添加 .FTH",
      writeSd: "直接写入 SD 卡",
      downloadZip: "生成并下载 SD 卡包 (.zip)",
      creditsTitle: "致谢与贡献者",
      creditsLicense: "PolyForm Noncommercial 1.0.0 + 商业摄影例外",
      creditsIntro: "本项目的完成离不开以下上游开源项目、核心贡献者及社区真机测试伙伴的无私支持：",
      creditsSpecialLabel: "特别鸣谢",
      footerNotice: "安全说明：本工具仅处理 SD 卡上的 FENESTRA/ 文件，绝不触碰 DCIM/、NIKON/、NVM/ 或机身闪存；所有插件默认关闭、可随时在相机菜单或拔卡恢复原厂。仅适用于 Nikon Z50II 固件 C 1.03。",
      searchPlaceholder: "搜索插件名称或关键词...",
      updatedPrefix: "更新 ",
      sortByUpdated: "按更新时间",
      sortByUpdatedActive: "最新更新优先",
      badgeVerified: "真机已测",
      badgeTested: "稳定测试",
      badgeExperimental: "实验性",
      badgeNotInPack: "当前卡包未包含",
      badgeExtra: "新插件",
      modePreview: "预览模式（待加载卡包）",
      modeHosted: "已自动加载托管发行包",
      modeLocal: "本地离线打包模式",
      selectedCount: (n) => `已选 ${n} 个插件`,
      needSourceAlert: "请先在第 1 步拖入或选择一个官方 z502-fenestra-*-card.zip（或本地 FENESTRA 目录）",
      needPluginAlert: "请至少勾选 1 个插件（若不需要插件可清空，但需关闭 BOOTPKG.BIN）",
      writingSdConfirm: (n) =>
        `即将把 BOOT.BIN、PORTS/、BOOTPKG.BIN 和已选的 ${n} 个插件写入所选目录的 FENESTRA/ 中。\n\n` +
        `• 不会修改或删除 DCIM/、NIKON/、NVM/ 或你已有的 .CFG 配置文件。\n` +
        `• 会清理 FENESTRA/PLUGINS/ 中未勾选的旧 .WLM 文件。\n\n确认继续？`
    },
    en: {
      title: "Z50II Fenestra Card Pack Customizer",
      subtitle: "Pick only the camera plugins you want. Your browser rebuilds a verified BOOTPKG.BIN and ready-to-copy SD card package completely offline.",
      loaderReleasesLink: "Loader Releases",
      releasesLink: "Official Releases",
      usbLink: "WebUSB Camera",
      usbSyncDock: "Sync via USB",
      guideLink: "Install Guide",
      guideTitle: "Full Install & Asset Placement Guide",
      guideDocsLink: "GitHub Docs",
      copiedRecipes: "Copied RECIPES.TXT template",
      loaderPanelTitle: "NOR Bootloader (z502-loader)",
      loaderPanelDesc: "Only needed for first-time setup or loader upgrades. Install the .zplugin via AnyZCam ZFlashKit (use Install, never Flash). Daily plugin updates only need the SD card files below.",
      loaderDownloadLatest: "Download Latest Loader (.zplugin)",
      loaderAllReleases: "All Releases",
      loaderPrerelease: "Pre-release",
      loaderDownloadBtnWithTag: (tag) => `Download Loader ${tag} (.zplugin)`,
      step1Title: "Load Base Card Package",
      changeSource: "Change Package",
      dropTitle: "Drop an official card .zip or choose a local FENESTRA folder",
      dropHint: "Works with any z502-fenestra-*-card.zip from GitHub Releases or an existing SD card FENESTRA/ folder. 100% local in your browser.",
      pickZip: "Choose .zip",
      pickDir: "Choose FENESTRA Folder",
      step2Title: "Pick a Preset or Toggle Plugins",
      memTitle: "Camera RAM Estimate (On-Demand + 11 MiB Pool 0 + 6.53 MiB Dual-Cave DDR)",
      selectAll: "Select All",
      selectNone: "Clear",
      step3Title: "Build Options & Optional Assets (WAV / LUT / Theme)",
      previewTree: "Preview Card Tree",
      hideTree: "Hide Card Tree",
      optBootpkgTitle: "Generate On-Demand BOOTPKG.BIN (FXBPKG02, Recommended)",
      optBootpkgDesc: "Bundles static menu catalog: disabled plugins use 0 B RAM at boot, support per-plugin Auto-Start and automatic unload on explicit Off, with native OpenVG toggle pills and light bars.",
      optLooseTitle: "Also Include Loose PLUGINS/*.WLM Copies",
      optLooseDesc: "Contains only selected plugins so deleting BOOTPKG.BIN cleanly falls back to folder loading.",
      assetSndTitle: "Custom Shutter / Beep Audio (SND/)",
      assetLutTitle: "3D LUT Files (LUTS/)",
      assetThemeTitle: "UI Theme Files (THEMES/)",
      addWav: "+ Add .WAV",
      addCube: "+ Add .CUBE",
      addFth: "+ Add .FTH",
      writeSd: "Write to SD Card",
      downloadZip: "Build & Download Card .zip",
      creditsTitle: "Acknowledgments & Contributors",
      creditsLicense: "PolyForm Noncommercial 1.0.0 + Commercial Photo Exception",
      creditsIntro: "This project is made possible by the following upstream open-source projects, contributors, and community testers:",
      creditsSpecialLabel: "Special Thanks",
      footerNotice: "Safety: This tool only produces FENESTRA/ card files and never touches DCIM/, NIKON/, NVM/, or camera flash. All plugins start disabled and are fully reversible. Nikon Z50II C 1.03 only.",
      searchPlaceholder: "Search plugins...",
      updatedPrefix: "Updated ",
      sortByUpdated: "Sort: Updated",
      sortByUpdatedActive: "Newest First",
      badgeVerified: "HW Verified",
      badgeTested: "Tested",
      badgeExperimental: "Experimental",
      badgeNotInPack: "Not in bundle",
      badgeExtra: "Bundled",
      modePreview: "Preview Mode (Load a .zip)",
      modeHosted: "Hosted Release Loaded",
      modeLocal: "Local Offline Mode",
      selectedCount: (n) => `${n} plugin(s) selected`,
      needSourceAlert: "Please load an official z502-fenestra-*-card.zip (or FENESTRA folder) in Step 1 first.",
      needPluginAlert: "Select at least 1 plugin (or uncheck BOOTPKG.BIN for a core-only card).",
      writingSdConfirm: (n) =>
        `This will write BOOT.BIN, PORTS/, BOOTPKG.BIN, and ${n} selected plugin(s) into FENESTRA/ inside the chosen folder.\n\n` +
        `- DCIM/, NIKON/, NVM/, and your existing .CFG settings are untouched.\n` +
        `- Unselected .WLM files in FENESTRA/PLUGINS/ will be removed.\n\nProceed?`
    }
  };

  const VIEWS = ["loader", "plugins", "audio", "assets", "usb", "guide"];
  const HASH_TO_VIEW = {
    loader: "loader", "loader-panel": "loader",
    plugins: "plugins", "source-panel": "plugins",
    audio: "audio", "audio-panel": "audio",
    assets: "assets",
    usb: "usb", "usb-panel": "usb",
    guide: "guide", "guide-panel": "guide", "credits-panel": "guide"
  };

  const state = {
    view: "loader",
    sourcePickerOpen: false,
    usbConnected: false,
    lang: "zh",
    category: "all",
    search: "",
    activePreset: "recommended",
    sortByUpdated: false,
    guideTab: "install",
    pluginMeta: Object.create(null),
    loader: null,
    source: null, // { label, version, bootBin, portName, portBin, identity, identityHex, plugins: Map<stem,{file,data,source}>, extraDirs: Set }
    selected: new Set(Catalog.PRESETS[0].plugins),
    assets: {
      SND: new Map(),    // filename -> Uint8Array
      LUTS: new Map(),
      THEMES: new Map()
    },
    showTree: false
  };

  const $ = (id) => document.getElementById(id);

  function fmtBytes(n) {
    if (n >= 1024 * 1024) return (n / (1024 * 1024)).toFixed(2) + " MB";
    if (n >= 1024) return (n / 1024).toFixed(1) + " KB";
    return n + " B";
  }

  let toastTimer = null;
  function showToast(msg, kind) {
    const el = $("toast");
    el.textContent = msg;
    el.className = "toast " + (kind || "");
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => el.classList.add("hidden"), 2800);
  }

  function t(key) {
    return I18N[state.lang][key];
  }

  const CREDITS = [
    {
      name: "WonderLantern/Fenestra",
      url: "https://github.com/WonderLantern/Fenestra",
      zh: "设计并开源跨机型 ABI v3 PIE Core/Port 架构、EL0 模块沙箱、安全保护体系与插件 SDK 规范。",
      en: "Upstream ABI v3 PIE Core/Port architecture, EL0 module sandbox, safety guards, and plugin SDK."
    },
    {
      name: "Make-Z63-Great-Again/M6GA-Fenestra",
      url: "https://github.com/Make-Z63-Great-Again/M6GA-Fenestra",
      zh: "开源 Z6III 平台实现、分类菜单与基础设施服务，以及 BOOTPKG.BIN 零拷贝 DMA 加载、多核并行启动等冷启动优化。",
      en: "Z6III platform implementation, category menu, BOOTPKG.BIN zero-copy DMA loading, and cold-boot concurrency optimizations."
    },
    {
      name: "Make-Z63-Great-Again/M6GA-Loader",
      url: "https://github.com/Make-Z63-Great-Again/M6GA-Loader",
      zh: "提供极简 8 KiB 一次性 NOR SD 卡引导器原型。",
      en: "Minimal 8 KiB one-time NOR SD card bootloader prototype."
    },
    {
      name: "emf37/z5ii-qemu & EXPEED 7 逆向社区",
      url: "https://github.com/emf37/z5ii-qemu",
      zh: "QEMU 离线仿真模型、QEMU 社区以及 AnyZCam SAPLUGIN（.zplugin）公开封装规范。",
      en: "Offline EXPEED 7 QEMU emulation model, QEMU community, and AnyZCam SAPLUGIN (.zplugin) format."
    },
    {
      name: "Wayne-u/z52-fxcore",
      url: "https://github.com/Wayne-u/z52-fxcore",
      zh: "色彩硬件拟合实现（lut_grade，经许可衍生使用）。",
      en: "Hardware color grading fit implementation (lut_grade, derived with permission)."
    },
    {
      name: "@JackyHii",
      url: "https://github.com/JackyHii",
      zh: "协作开发并维护 Z50II 3D Color LUT 服务与插件（colorlut.wlm），以及防卡死专项审计（fix/freeze-audit）12 项核心修复。",
      en: "Co-developed and maintains the Z50II 3D Color LUT service & plugin (colorlut.wlm) plus core freeze-audit fixes."
    }
  ];

  function renderCredits() {
    const grid = $("credits-grid");
    if (!grid) return;
    grid.innerHTML = "";
    for (const c of CREDITS) {
      const card = document.createElement("div");
      card.className = "credit-card";
      const role = state.lang === "zh" ? c.zh : c.en;
      card.innerHTML =
        `<div class="credit-name"><a href="${escapeHtml(c.url)}" target="_blank" rel="noopener noreferrer">${escapeHtml(c.name)}</a></div>` +
        `<p class="credit-role">${escapeHtml(role)}</p>`;
      grid.appendChild(card);
    }
  }

  function applyI18n() {
    document.documentElement.lang = state.lang === "zh" ? "zh-CN" : "en";
    document.querySelectorAll("[data-i18n]").forEach((el) => {
      const key = el.getAttribute("data-i18n");
      if (key === "previewTree") {
        el.textContent = state.showTree ? t("hideTree") : t("previewTree");
      } else if (I18N[state.lang][key]) {
        el.textContent = I18N[state.lang][key];
      }
    });
    $("search-input").placeholder = t("searchPlaceholder");
    updateModeBadge();
    renderPresets();
    renderTabs();
    renderGrid();
    renderSourceSummary();
    renderDock();
    renderCredits();
    renderGuide();
    renderLoaderPanel();
    updateSortButton();
    applyFlowI18n();
    updateFlowBadges();
    if (window.Z502CameraUsb && window.Z502CameraUsb.setLang) {
      window.Z502CameraUsb.setLang(state.lang);
    }
    if (window.Z502AudioStudio && window.Z502AudioStudio.setLang) {
      window.Z502AudioStudio.setLang(state.lang);
    }
    if (state.showTree) renderTreePreview();
  }

  function copyTextFallback(text) {
    const ta = document.createElement("textarea");
    ta.value = text;
    ta.setAttribute("readonly", "readonly");
    ta.style.position = "fixed";
    ta.style.opacity = "0";
    document.body.appendChild(ta);
    ta.select();
    document.execCommand("copy");
    ta.remove();
  }

  function renderGuide() {
    const tabsEl = $("guide-tabs");
    const bodyEl = $("guide-body");
    if (!tabsEl || !bodyEl || !Guide) return;

    tabsEl.innerHTML = "";
    for (const tab of Guide.TABS) {
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "tab-btn" + (state.guideTab === tab.id ? " active" : "");
      btn.textContent = state.lang === "zh" ? tab.zh : tab.en;
      btn.addEventListener("click", () => {
        state.guideTab = tab.id;
        renderGuide();
      });
      tabsEl.appendChild(btn);
    }

    bodyEl.innerHTML = Guide.renderTabHtml(state.guideTab, state.lang);
    const copyBtn = $("copy-recipes-btn");
    if (copyBtn) {
      copyBtn.addEventListener("click", async () => {
        try {
          if (navigator.clipboard && navigator.clipboard.writeText) {
            await navigator.clipboard.writeText(Guide.RECIPES_TEMPLATE);
          } else {
            copyTextFallback(Guide.RECIPES_TEMPLATE);
          }
          showToast(t("copiedRecipes"), "ok");
        } catch (_err) {
          copyTextFallback(Guide.RECIPES_TEMPLATE);
          showToast(t("copiedRecipes"), "ok");
        }
      });
    }
  }

  function updateSortButton() {
    const btn = $("sort-toggle-btn");
    if (!btn) return;
    btn.classList.toggle("active", !!state.sortByUpdated);
    btn.textContent = state.sortByUpdated ? t("sortByUpdatedActive") : t("sortByUpdated");
  }

  function pad2(n) {
    return n < 10 ? "0" + n : String(n);
  }

  function parseTimestampMs(val) {
    if (!val) return 0;
    if (typeof val === "number") return Number.isFinite(val) && val > 0 ? val : 0;
    if (val instanceof Date) {
      const ms = val.getTime();
      return Number.isFinite(ms) && ms > 0 ? ms : 0;
    }
    const ms = Date.parse(String(val));
    return Number.isFinite(ms) && ms > 0 ? ms : 0;
  }

  function fmtUpdatedTime(val) {
    const ms = parseTimestampMs(val);
    if (!ms) return { ms: 0, short: "", full: "" };
    const d = new Date(ms);
    const ymd = `${d.getFullYear()}-${pad2(d.getMonth() + 1)}-${pad2(d.getDate())}`;
    const hm = `${pad2(d.getHours())}:${pad2(d.getMinutes())}`;
    const hms = `${hm}:${pad2(d.getSeconds())}`;
    return { ms: ms, short: `${ymd} ${hm}`, full: `${ymd} ${hms}` };
  }

  function getPluginMeta(id, modInfo) {
    const pm = state.pluginMeta[id] || {};
    const version = (modInfo && modInfo.version) || pm.version || "";
    const rawUpdated = (modInfo && modInfo.updatedAt) || pm.updatedAt || "";
    const commit = (modInfo && modInfo.commit) || pm.commit || "";
    const fmt = fmtUpdatedTime(rawUpdated);
    return {
      version: version,
      updatedAt: rawUpdated,
      updatedMs: fmt.ms,
      updatedShort: fmt.short,
      updatedFull: fmt.full,
      commit: commit
    };
  }

  function safeLoaderUrl(url) {
    if (typeof url === "string" && url.startsWith("https://github.com/BCLWC/z502-loader/")) {
      return url;
    }
    return "";
  }

  function normalizeLoaderRelease(raw) {
    if (!raw || typeof raw !== "object") return null;
    if (Array.isArray(raw.assets)) {
      const tag = typeof raw.tag_name === "string" ? raw.tag_name.trim() : "";
      if (!tag || raw.draft) return null;
      const zAsset = raw.assets.find((a) => a && /\.zplugin$/i.test(a.name || ""));
      const shaAsset = raw.assets.find((a) => a && /^sha256sums\.txt$/i.test(a.name || ""));
      return {
        tag: tag,
        prerelease: !!raw.prerelease,
        htmlUrl: safeLoaderUrl(raw.html_url) || LOADER_RELEASES_URL,
        zpluginName: zAsset ? String(zAsset.name || "") : "",
        zpluginUrl: zAsset ? safeLoaderUrl(zAsset.browser_download_url) : "",
        zpluginSize: zAsset && Number.isFinite(Number(zAsset.size)) ? Number(zAsset.size) : 0,
        shaUrl: shaAsset ? safeLoaderUrl(shaAsset.browser_download_url) : ""
      };
    }
    const tag = typeof raw.tag === "string" ? raw.tag.trim() : "";
    if (!tag) return null;
    return {
      tag: tag,
      prerelease: !!raw.prerelease,
      htmlUrl: safeLoaderUrl(raw.html_url) || LOADER_RELEASES_URL,
      zpluginName: typeof raw.zplugin_name === "string" ? raw.zplugin_name : "",
      zpluginUrl: safeLoaderUrl(raw.zplugin_url),
      zpluginSize: Number.isFinite(Number(raw.zplugin_size)) ? Number(raw.zplugin_size) : 0,
      shaUrl: safeLoaderUrl(raw.sha256_url)
    };
  }

  function applyLoaderMetadata(raw) {
    const info = normalizeLoaderRelease(raw);
    if (!info) return;
    state.loader = info;
    renderLoaderPanel();
  }

  function renderLoaderPanel() {
    const badge = $("loader-version-badge");
    const dlBtn = $("loader-download-btn");
    const relBtn = $("loader-releases-btn");
    const shaBtn = $("loader-sha-btn");
    if (!badge || !dlBtn || !relBtn || !shaBtn) return;

    relBtn.href = LOADER_RELEASES_URL;
    const info = state.loader;
    if (!info) {
      badge.textContent = "z502-loader";
      dlBtn.href = LOADER_RELEASES_URL;
      dlBtn.textContent = t("loaderDownloadLatest");
      dlBtn.removeAttribute("title");
      shaBtn.classList.add("hidden");
      return;
    }

    const parts = [info.tag];
    if (info.prerelease) parts.push(t("loaderPrerelease"));
    if (info.zpluginSize > 0) parts.push(fmtBytes(info.zpluginSize));
    badge.textContent = parts.join(" · ");

    dlBtn.href = info.zpluginUrl || info.htmlUrl || LOADER_RELEASES_URL;
    dlBtn.textContent = info.zpluginUrl ? t("loaderDownloadBtnWithTag")(info.tag) : t("loaderDownloadLatest");
    if (info.zpluginName) dlBtn.title = info.zpluginName;
    else dlBtn.removeAttribute("title");

    if (info.shaUrl) {
      shaBtn.href = info.shaUrl;
      shaBtn.classList.remove("hidden");
    } else {
      shaBtn.classList.add("hidden");
    }
  }

  async function tryLoadLatestLoader() {
    if (window.location.protocol === "file:") return;
    try {
      const res = await fetch(LOADER_API_URL, {
        cache: "no-store",
        headers: { Accept: "application/vnd.github+json" }
      });
      if (!res.ok) return;
      const list = await res.json();
      if (!Array.isArray(list)) return;
      const rel = list.find((r) => r && !r.draft);
      if (rel) applyLoaderMetadata(rel);
    } catch (_err) {
      // Keep build-time fallback or static Releases link active
    }
  }

  function updateModeBadge() {
    const el = $("build-mode-badge");
    if (!state.source) el.textContent = t("modePreview");
    else if (state.source.hosted) el.textContent = t("modeHosted");
    else el.textContent = t("modeLocal");
  }

  // ---- Source Loading ----
  function normalizeFenestraPath(rawPath) {
    const norm = rawPath.replace(/\\/g, "/").replace(/^\/+/, "");
    const parts = norm.split("/").filter(Boolean);
    const idx = parts.findIndex((p) => p.toUpperCase() === "FENESTRA");
    if (idx >= 0) return parts.slice(idx + 1).join("/");
    return parts.join("/");
  }

  function ingestFileMap(fileMap, label, hosted, metaByPath) {
    let bootBin = null;
    let portName = null;
    let portBin = null;
    let bootpkgRaw = null;
    const plugins = new Map();
    const preservedSnd = new Map();

    const lookupMeta = (rawPath, rel, stem) => {
      if (!(metaByPath instanceof Map)) return null;
      return metaByPath.get(rel) || metaByPath.get(rawPath) || metaByPath.get(stem) || null;
    };

    for (const [rawPath, bytes] of fileMap.entries()) {
      const rel = normalizeFenestraPath(rawPath);
      const up = rel.toUpperCase();
      const base = rel.split("/").pop() || "";
      if (!rel || !base || base.startsWith(".")) continue;

      if (up === "BOOT.BIN") {
        bootBin = bytes;
      } else if (/^PORTS\/P_[0-9A-F]+\.BIN$/.test(up)) {
        portName = rel.split("/").pop().toUpperCase();
        portBin = bytes;
      } else if (up === "BOOTPKG.BIN") {
        bootpkgRaw = bytes;
      } else if (/^PLUGINS\/[^/]+\.WLM$/.test(up)) {
        const fname = rel.split("/").pop();
        const stem = fname.replace(/\.wlm$/i, "").toLowerCase();
        if (BootPkg.isValidStem(stem)) {
          const meta = lookupMeta(rawPath, rel, stem) || {};
          plugins.set(stem, {
            stem: stem,
            file: stem.toUpperCase() + ".WLM",
            data: bytes,
            from: "PLUGINS",
            version: meta.version || "",
            updatedAt: meta.updatedAt || "",
            commit: meta.commit || ""
          });
        }
      } else if (/^SND\/[^/]+$/.test(up) && !up.endsWith("/")) {
        preservedSnd.set(rel.split("/").pop(), bytes);
      }
    }

    let identity = null;
    if (portBin) {
      identity = BootPkg.portIdentity(portBin);
    }

    // If BOOTPKG.BIN exists, also recover any .WLM only present inside BOOTPKG.BIN
    if (bootpkgRaw) {
      try {
        const parsed = BootPkg.parseBootPkg(bootpkgRaw);
        if (!identity) identity = parsed.identity;
        for (const e of parsed.entries) {
          if (!plugins.has(e.stem)) {
            plugins.set(e.stem, { stem: e.stem, file: e.file, data: e.data, from: "BOOTPKG" });
          }
        }
      } catch (_err) {
        // Ignore broken old BOOTPKG.BIN if loose files exist
      }
    }

    if (!bootBin || !portBin) {
      throw new Error(state.lang === "zh"
        ? "未找到完整的 FENESTRA/BOOT.BIN 与 FENESTRA/PORTS/P_*.BIN，请确认选择的是 Z50II Fenestra 卡包。"
        : "Missing FENESTRA/BOOT.BIN or FENESTRA/PORTS/P_*.BIN in the selected package.");
    }
    if (plugins.size === 0) {
      throw new Error(state.lang === "zh"
        ? "未在卡包中找到任何 .WLM 插件文件。"
        : "No .WLM plugin files found in the package.");
    }

    state.source = {
      label: label,
      hosted: !!hosted,
      bootBin: bootBin,
      portName: portName,
      portBin: portBin,
      identity: identity,
      identityHex: BootPkg.toHex(identity),
      plugins: plugins
    };

    // Merge bundled SND assets if user hasn't added their own yet
    if (state.assets.SND.size === 0 && preservedSnd.size > 0) {
      for (const [k, v] of preservedSnd.entries()) state.assets.SND.set(k, v);
    }

    // Keep only selected plugins that exist in this package; if none remain, apply Recommended
    const kept = new Set();
    for (const id of state.selected) {
      if (plugins.has(id)) kept.add(id);
    }
    if (kept.size === 0) {
      applyPreset("recommended", true);
    } else {
      state.selected = kept;
    }

    $("clear-source-btn").classList.remove("hidden");
    state.sourcePickerOpen = false;
    updateModeBadge();
    renderSourceSummary();
    renderPresets();
    renderTabs();
    renderGrid();
    renderAssetLists();
    renderDock();
    updateFlowBadges();
    if (state.showTree) renderTreePreview();
  }

  async function loadFromZipFile(file) {
    try {
      const buf = new Uint8Array(await file.arrayBuffer());
      const entries = await Zip.parseZip(buf);
      const map = new Map();
      const metaByPath = new Map();
      for (const [p, entry] of entries.entries()) {
        if (!entry.isDir) {
          map.set(p, entry.data);
          if (entry.mtime) metaByPath.set(p, { updatedAt: entry.mtime });
        }
      }
      ingestFileMap(map, file.name, false, metaByPath);
      showToast(
        state.lang === "zh"
          ? `已加载 ${file.name}（识别到 ${state.source.plugins.size} 个插件）`
          : `Loaded ${file.name} (${state.source.plugins.size} plugins found)`,
        "ok"
      );
    } catch (err) {
      showToast(String(err.message || err), "err");
    }
  }

  async function loadFromFileList(fileList) {
    try {
      const map = new Map();
      const metaByPath = new Map();
      let rootLabel = "FENESTRA/";
      for (const f of Array.from(fileList)) {
        const rel = f.webkitRelativePath || f.name;
        if (rel.includes("/")) rootLabel = rel.split("/")[0];
        const up = rel.toUpperCase();
        if (up.endsWith(".BIN") || up.endsWith(".WLM") || up.includes("/SND/")) {
          map.set(rel, new Uint8Array(await f.arrayBuffer()));
          if (f.lastModified > 0) metaByPath.set(rel, { updatedAt: f.lastModified });
        }
      }
      ingestFileMap(map, rootLabel, false, metaByPath);
      showToast(
        state.lang === "zh"
          ? `已读取本地目录（识别到 ${state.source.plugins.size} 个插件）`
          : `Loaded local folder (${state.source.plugins.size} plugins found)`,
        "ok"
      );
    } catch (err) {
      showToast(String(err.message || err), "err");
    }
  }

  async function tryLoadHostedRelease() {
    if (window.location.protocol === "file:") return;
    try {
      const res = await fetch("./release/manifest.json", { cache: "no-store" });
      if (!res.ok) return;
      const manifest = await res.json();
      if (manifest && manifest.loader) applyLoaderMetadata(manifest.loader);
      if (manifest && manifest.plugin_meta && typeof manifest.plugin_meta === "object") {
        const nextMeta = Object.create(null);
        for (const [pid, pm] of Object.entries(manifest.plugin_meta)) {
          if (!pm || typeof pm !== "object") continue;
          nextMeta[pid.toLowerCase()] = {
            version: typeof pm.version === "string" ? pm.version : "",
            updatedAt: typeof pm.updated_at === "string" ? pm.updated_at : "",
            commit: typeof pm.commit === "string" ? pm.commit : ""
          };
        }
        state.pluginMeta = nextMeta;
      }
      if (!manifest || !manifest.boot || !manifest.port || !Array.isArray(manifest.plugins)) return;

      const map = new Map();
      const metaByPath = new Map();
      const jobs = [];
      const fetchBin = async (relUrl, fenPath) => {
        const r = await fetch("./release/" + relUrl, { cache: "no-store" });
        if (!r.ok) throw new Error("Fetch failed: " + relUrl);
        map.set("FENESTRA/" + fenPath, new Uint8Array(await r.arrayBuffer()));
      };
      jobs.push(fetchBin(manifest.boot, "BOOT.BIN"));
      jobs.push(fetchBin(manifest.port, "PORTS/" + manifest.port.split("/").pop()));
      for (const p of manifest.plugins) {
        jobs.push(fetchBin(p.path, "PLUGINS/" + p.file));
        const stem = String(p.id || "").toLowerCase();
        if (stem) {
          metaByPath.set(stem, {
            version: typeof p.version === "string" ? p.version : "",
            updatedAt: typeof p.updated_at === "string" ? p.updated_at : "",
            commit: typeof p.commit === "string" ? p.commit : ""
          });
        }
      }
      await Promise.all(jobs);
      ingestFileMap(map, manifest.version || "Hosted Release", true, metaByPath);
    } catch (_err) {
      // No hosted bundle present; stay in clean drag-and-drop mode
    }
  }

  // ---- Rendering ----
  function getAllDisplayPlugins() {
    const list = Catalog.PLUGINS.map((p) => Object.assign({}, p));
    if (state.source) {
      for (const [stem, info] of state.source.plugins.entries()) {
        if (!Catalog.BY_ID[stem]) {
          list.push({
            id: stem,
            name: stem,
            category: "system",
            status: "tested",
            recommended: false,
            isExtra: true,
            titleZh: info.file,
            titleEn: info.file,
            descZh: "从当前卡包自动发现的新插件模块（未在内置说明中列出，可直接勾选打包）。",
            descEn: "Additional plugin module auto-discovered from the loaded card bundle."
          });
        }
      }
    }
    return list;
  }

  function renderSourceSummary() {
    const box = $("source-summary");
    const dz = $("zip-dropzone");
    const toggleBtn = $("toggle-source-btn");
    if (!state.source) {
      box.classList.add("hidden");
      if (dz) dz.classList.remove("hidden");
      if (toggleBtn) toggleBtn.classList.add("hidden");
      return;
    }
    if (dz) dz.classList.toggle("hidden", !state.sourcePickerOpen);
    if (toggleBtn) {
      toggleBtn.classList.remove("hidden");
      toggleBtn.textContent = state.sourcePickerOpen
        ? (state.lang === "zh" ? "收起上传框" : "Hide Picker")
        : t("changeSource");
    }
    box.classList.remove("hidden");
    box.className = "source-summary";
    const s = state.source;
    box.innerHTML = state.lang === "zh"
      ? `<div><strong>已就绪：</strong><code>${escapeHtml(s.label)}</code> · <code>BOOT.BIN</code> (${fmtBytes(s.bootBin.length)}) · <code>${escapeHtml(s.portName)}</code> (${fmtBytes(s.portBin.length)}) · 共 <strong>${s.plugins.size}</strong> 个可用插件</div>` +
        `<div>目标 ID: <code>${s.identityHex.slice(0, 12)}...</code></div>`
      : `<div><strong>Ready:</strong> <code>${escapeHtml(s.label)}</code> · <code>BOOT.BIN</code> (${fmtBytes(s.bootBin.length)}) · <code>${escapeHtml(s.portName)}</code> (${fmtBytes(s.portBin.length)}) · <strong>${s.plugins.size}</strong> plugins</div>` +
        `<div>Target ID: <code>${s.identityHex.slice(0, 12)}...</code></div>`;
  }

  function applyPreset(presetId, silent) {
    const preset = Catalog.PRESETS.find((p) => p.id === presetId);
    if (!preset) return;
    state.activePreset = presetId;
    state.selected = new Set(
      preset.plugins.filter((id) => !state.source || state.source.plugins.has(id))
    );
    renderPresets();
    renderGrid();
    renderAssetBoxes();
    renderDock();
    updateFlowBadges();
    if (state.showTree) renderTreePreview();
    if (!silent) {
      showToast(
        state.lang === "zh"
          ? `已应用「${preset.zh}」预设（${state.selected.size} 个插件）`
          : `Applied "${preset.en}" preset (${state.selected.size} plugins)`,
        "ok"
      );
    }
  }

  function renderPresets() {
    const row = $("presets-row");
    row.innerHTML = "";
    for (const p of Catalog.PRESETS) {
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "preset-btn" + (state.activePreset === p.id ? " active" : "");
      btn.innerHTML =
        `<span class="p-name">${escapeHtml(state.lang === "zh" ? p.zh : p.en)}</span>` +
        `<span class="p-desc">${escapeHtml(state.lang === "zh" ? p.descZh : p.descEn)}</span>`;
      btn.addEventListener("click", () => applyPreset(p.id, false));
      row.appendChild(btn);
    }
  }

  function renderTabs() {
    const wrap = $("category-tabs");
    wrap.innerHTML = "";
    const all = getAllDisplayPlugins();
    for (const cat of Catalog.CATEGORIES) {
      const count = cat.id === "all"
        ? all.length
        : all.filter((p) => p.category === cat.id).length;
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "tab-btn" + (state.category === cat.id ? " active" : "");
      btn.textContent = `${state.lang === "zh" ? cat.zh : cat.en} (${count})`;
      btn.addEventListener("click", () => {
        state.category = cat.id;
        renderTabs();
        renderGrid();
      });
      wrap.appendChild(btn);
    }
  }

  function renderGrid() {
    const grid = $("plugin-grid");
    grid.innerHTML = "";
    const frag = document.createDocumentFragment();
    const q = state.search.trim().toLowerCase();
    const all = getAllDisplayPlugins().filter((p) => {
      if (state.category !== "all" && p.category !== state.category) return false;
      if (!q) return true;
      const hay = [p.id, p.name, p.titleZh, p.titleEn, p.descZh, p.descEn, p.cfg || ""].join(" ").toLowerCase();
      return hay.includes(q);
    });

    if (state.sortByUpdated) {
      const indexed = all.map((p, idx) => ({
        p: p,
        idx: idx,
        ms: getPluginMeta(p.id, state.source ? state.source.plugins.get(p.id) : null).updatedMs
      }));
      indexed.sort((a, b) => (b.ms - a.ms) || (a.idx - b.idx));
      all.length = 0;
      for (const it of indexed) all.push(it.p);
    }

    const catMap = Object.create(null);
    for (const c of Catalog.CATEGORIES) catMap[c.id] = state.lang === "zh" ? c.zh : c.en;

    for (const p of all) {
      const available = !state.source || state.source.plugins.has(p.id);
      const checked = available && state.selected.has(p.id);
      const modInfo = state.source ? state.source.plugins.get(p.id) : null;
      const meta = getPluginMeta(p.id, modInfo);

      const card = document.createElement("div");
      card.className = "plugin-card" + (checked ? " selected" : "") + (!available ? " unavailable" : "");

      const statusClass = p.status === "verified" ? "badge-verified"
        : p.status === "experimental" ? "badge-experimental" : "badge-tested";
      const statusText = p.status === "verified" ? t("badgeVerified")
        : p.status === "experimental" ? t("badgeExperimental") : t("badgeTested");

      const title = state.lang === "zh" ? p.titleZh : p.titleEn;
      const desc = state.lang === "zh" ? p.descZh : p.descEn;
      const caution = state.lang === "zh" ? p.cautionZh : p.cautionEn;
      const fileLabel = p.id.toUpperCase() + ".WLM";
      const verStr = meta.version ? `<span class="meta-tok">v${escapeHtml(meta.version)}</span>` : "";
      const sizeStr = modInfo ? `<span class="meta-tok">${escapeHtml(fmtBytes(modInfo.data.length))}</span>` : "";
      const updatedTitle = meta.updatedFull + (meta.commit ? ` (${meta.commit})` : "");
      const updatedHtml = meta.updatedMs > 0
        ? `<div class="card-updated" title="${escapeHtml(updatedTitle)}">${escapeHtml(t("updatedPrefix") + meta.updatedShort)}</div>`
        : "";

      let tagsHtml = "";
      const est = getPluginRamKb(p.id, modInfo);
      const isHeavy = est.totalKb >= 500;
      const ramLabel = est.serviceKb > 0
        ? (state.lang === "zh"
            ? `RAM ~${Math.round(est.sessionKb)} KB + ${Math.round(est.serviceKb)} KB 运行`
            : `RAM ~${Math.round(est.sessionKb)} KB + ${Math.round(est.serviceKb)} KB active`)
        : `RAM ~${Math.round(est.sessionKb)} KB`;
      tagsHtml += `<span class="mini-tag ${isHeavy ? "mini-tag-heavy" : "mini-tag-ram"}">${escapeHtml(ramLabel)}</span>`;
      if (p.cfg) tagsHtml += `<span class="mini-tag">${escapeHtml(p.cfg)}</span>`;
      if (p.assetDir) tagsHtml += `<span class="mini-tag">FENESTRA/${escapeHtml(p.assetDir)}/</span>`;

      card.innerHTML =
        `<div class="card-top">` +
          `<div class="card-check-wrap">` +
            `<input class="card-checkbox" type="checkbox" ${checked ? "checked" : ""} ${!available ? "disabled" : ""}>` +
            `<div>` +
              `<div class="card-title">${escapeHtml(title)}</div>` +
              `<div class="card-meta-line"><span class="meta-tok">${escapeHtml(fileLabel)}</span>${verStr}${sizeStr}</div>` +
              updatedHtml +
            `</div>` +
          `</div>` +
          `<div class="badges">` +
            `<span class="badge badge-cat">${escapeHtml(catMap[p.category] || p.category)}</span>` +
            (available
              ? `<span class="badge ${statusClass}">${escapeHtml(p.isExtra ? t("badgeExtra") : statusText)}</span>`
              : `<span class="badge badge-missing">${escapeHtml(t("badgeNotInPack"))}</span>`) +
          `</div>` +
        `</div>` +
        `<p class="card-desc">${escapeHtml(desc)}</p>` +
        (caution ? `<div class="card-caution">${escapeHtml(caution)}</div>` : "") +
        (tagsHtml ? `<div class="card-footer-tags">${tagsHtml}</div>` : "");

      if (available) {
        const inputEl = card.querySelector("input");
        const toggle = () => {
          const isNow = !state.selected.has(p.id);
          if (isNow) state.selected.add(p.id);
          else state.selected.delete(p.id);
          card.classList.toggle("selected", isNow);
          if (inputEl) inputEl.checked = isNow;
          state.activePreset = null;
          document.querySelectorAll("#presets-row .preset-btn").forEach((b) => b.classList.remove("active"));
          renderAssetBoxes();
          renderDock();
          updateFlowBadges();
          if (state.showTree) renderTreePreview();
        };
        card.addEventListener("click", (e) => {
          if (e.target.tagName === "INPUT") return;
          toggle();
        });
        inputEl.addEventListener("change", toggle);
      }

      frag.appendChild(card);
    }
    grid.appendChild(frag);
    renderAssetBoxes();
  }

  function renderAssetBoxes() {
    // All 3 asset boxes stay visible on View 4; show clear plugin-enabled hints instead of hiding.
    const isZh = state.lang === "zh";
    const lutEl = $("asset-lut-status");
    if (lutEl) {
      lutEl.textContent = state.selected.has("colorlut")
        ? (isZh ? "COLORLUT.WLM 已勾选 · 放入 .cube/.cub 与 RECIPES.TXT" : "COLORLUT.WLM enabled · Add .cube/.cub & RECIPES.TXT")
        : (isZh ? "添加 .cube 文件时将自动勾选 COLORLUT.WLM" : "Uploading .cube auto-enables COLORLUT.WLM");
    }
    const thEl = $("asset-theme-status");
    if (thEl) {
      thEl.textContent = state.selected.has("uitheme")
        ? (isZh ? "UITHEME.WLM 已勾选 · BLUE.FTH / EMBER.FTH / JADE.FTH" : "UITHEME.WLM enabled · BLUE / EMBER / JADE.FTH")
        : (isZh ? "添加 .fth 文件时将自动勾选 UITHEME.WLM" : "Uploading .fth auto-enables UITHEME.WLM");
    }
    const sndEl = $("asset-snd-status");
    if (sndEl) {
      sndEl.textContent = (state.selected.has("shuttr") || state.selected.has("recbeep"))
        ? (isZh ? "音频插件已勾选 · 可从第 3 步一键加入或手动上传" : "Audio plugin enabled · Add from Step 3 or upload")
        : (isZh ? "添加 .WAV 文件时将自动勾选快门声插件" : "Uploading .WAV auto-enables shutter plugin");
    }
  }

  function setView(viewId, opts) {
    const next = VIEWS.includes(viewId) ? viewId : "loader";
    state.view = next;
    const toastEl = $("toast");
    if (toastEl && (!opts || opts.keepToast !== true)) {
      toastEl.classList.add("hidden");
      clearTimeout(toastTimer);
    }
    document.querySelectorAll(".view-page").forEach((el) => {
      el.classList.toggle("is-active", el.getAttribute("data-view-page") === next);
    });
    document.querySelectorAll(".flow-step").forEach((btn) => {
      const active = btn.getAttribute("data-view") === next;
      btn.classList.toggle("active", active);
      if (active) btn.setAttribute("aria-current", "step");
      else btn.removeAttribute("aria-current");
    });
    if (!opts || opts.scroll !== false) {
      window.scrollTo(0, 0);
    }
    if (!opts || opts.hash !== false) {
      if (window.history && window.history.replaceState) {
        window.history.replaceState(null, "", "#" + next);
      }
    }
    if (next === "audio" && window.Z502AudioStudio && window.Z502AudioStudio.onShow) {
      window.requestAnimationFrame(() => window.Z502AudioStudio.onShow());
    }
  }

  function applyFlowI18n() {
    const isZh = state.lang === "zh";
    const set = (id, text) => { const el = $(id); if (el) el.textContent = text; };
    set("flow-lbl-loader", isZh ? "引导器" : "Loader");
    set("flow-lbl-plugins", isZh ? "选插件" : "Plugins");
    set("flow-lbl-audio", isZh ? "WAV 音频" : "WAV Audio");
    set("flow-lbl-assets", isZh ? "LUT 与打包" : "LUT & Pack");
    set("flow-lbl-usb", isZh ? "USB 直连" : "WebUSB");
    set("flow-lbl-guide", isZh ? "教程与致谢" : "Guide");
    set("hero-start-btn", isZh ? "直接去第 2 步：选插件 →" : "Go to Step 2: Plugins →");
    set("hero-audio-cta", isZh ? "打开 WAV 音频工坊" : "Open WAV Studio");
    set("hero-skip-note", isZh ? "已刷过 Loader 的老用户可直接跳过本页" : "Already have Loader? Skip to Step 2.");
    set("ov-t1", isZh ? "刷入引导器（一次即可）" : "Flash Loader (One-time)");
    set("ov-d1", isZh ? "下载 .zplugin，用 AnyZCam ZFlashKit 点 Install 安装（切勿点 Flash）。" : "Install .zplugin via AnyZCam ZFlashKit (use Install, never Flash).");
    set("ov-t2", isZh ? "选插件 · 做音频 · 配 LUT" : "Pick Plugins · Audio · LUT");
    set("ov-d2", isZh ? "按上方流程图切换界面，勾选插件、转换 48 kHz 快门声、加入 .cube 调色与主题。" : "Switch steps in the top bar to pick plugins, build 48 kHz WAVs, and add LUTs/themes.");
    set("ov-t3", isZh ? "下载卡包或 WebUSB 直传" : "Download ZIP or WebUSB");
    set("ov-d3", isZh ? "底部悬浮栏随时一键生成 SD 卡包，也可插上 USB 线免拔卡同步并热重载。" : "Build a card ZIP from the bottom dock anytime, or sync directly over USB-C.");
    set("vf-hint-loader", isZh ? "仅适用于 Nikon Z50II 固件 C 1.03 · 全程浏览器本地处理" : "Nikon Z50II C 1.03 only · 100% local in your browser");
    set("vf-next-loader", isZh ? "下一步：选择插件 →" : "Next: Plugins →");
    set("vf-prev-plugins", isZh ? "← 上一步：引导器" : "← Prev: Loader");
    set("vf-next-plugins", isZh ? "下一步：WAV 音频工坊 →" : "Next: WAV Studio →");
    set("vf-prev-audio", isZh ? "← 上一步：选插件" : "← Prev: Plugins");
    set("vf-next-audio", isZh ? "下一步：LUT 与打包 →" : "Next: LUT & Pack →");
    set("vf-prev-assets", isZh ? "← 上一步：WAV 音频" : "← Prev: WAV Audio");
    set("vf-next-assets", isZh ? "下一步：USB 直连相机 →" : "Next: WebUSB →");
    set("vf-prev-usb", isZh ? "← 上一步：LUT 与打包" : "← Prev: LUT & Pack");
    set("vf-next-usb", isZh ? "下一步：安装教程与致谢 →" : "Next: Guide →");
    set("vf-prev-guide", isZh ? "← 上一步：USB 直连" : "← Prev: WebUSB");
    set("vf-next-guide", isZh ? "回到第 2 步：选插件" : "Back to Step 2: Plugins");
    set("assets-panel-sub", isZh ? "上传 3D LUT（.cube）、菜单主题（.fth）或检查已加入的音频素材，并配置 BOOTPKG.BIN 打包方式。" : "Upload 3D LUTs (.cube), UI themes (.fth), or review WAV files, and configure BOOTPKG.BIN.");
    set("assets-copy-recipes-btn", isZh ? "复制配方模板" : "Copy RECIPES.TXT");
    set("open-audio-studio-btn", isZh ? "去音频工坊" : "WAV Studio");
  }

  function updateFlowBadges() {
    const isZh = state.lang === "zh";
    const bl = $("flow-badge-loader");
    if (bl) bl.textContent = state.loader ? state.loader.tag : (isZh ? "首次必装" : "1st time");

    const bp = $("flow-badge-plugins");
    if (bp) {
      const selCount = state.source ? getSelectedModules().length : state.selected.size;
      bp.textContent = isZh ? `${selCount} 个` : `${selCount}`;
      bp.classList.toggle("is-has", selCount > 0);
    }

    const ba = $("flow-badge-audio");
    if (ba) {
      const n = state.assets.SND.size;
      ba.textContent = n > 0 ? (isZh ? `${n} 音频` : `${n} WAV`) : "WAV";
      ba.classList.toggle("is-has", n > 0);
    }

    const bas = $("flow-badge-assets");
    if (bas) {
      const n = state.assets.LUTS.size + state.assets.THEMES.size;
      bas.textContent = n > 0 ? (isZh ? `${n} 素材` : `${n}`) : "LUT";
      bas.classList.toggle("is-has", n > 0);
    }

    const bu = $("flow-badge-usb");
    if (bu) {
      bu.textContent = state.usbConnected ? (isZh ? "已连接" : "Live") : "USB";
      bu.classList.toggle("is-live", state.usbConnected);
    }

    const bg = $("flow-badge-guide");
    if (bg) bg.textContent = isZh ? "文档" : "Docs";
  }

  function renderAssetLists() {
    const pairs = [
      ["SND", "snd-list"],
      ["LUTS", "lut-list"],
      ["THEMES", "theme-list"]
    ];
    for (const [bucket, listId] of pairs) {
      const wrap = $(listId);
      wrap.innerHTML = "";
      for (const [name, data] of state.assets[bucket].entries()) {
        const chip = document.createElement("span");
        chip.className = "asset-chip";
        chip.innerHTML = `<span>${escapeHtml(name)} (${fmtBytes(data.length)})</span>`;
        const rm = document.createElement("button");
        rm.type = "button";
        rm.textContent = "×";
        rm.addEventListener("click", () => {
          state.assets[bucket].delete(name);
          renderAssetLists();
          renderDock();
          updateFlowBadges();
          if (state.showTree) renderTreePreview();
        });
        chip.appendChild(rm);
        wrap.appendChild(chip);
      }
    }
  }

  function getSelectedModules() {
    if (!state.source) return [];
    const mods = [];
    for (const id of state.selected) {
      const info = state.source.plugins.get(id);
      if (info) mods.push(info);
    }
    const orderedStems = BootPkg.orderNames(mods.map((m) => m.stem));
    return orderedStems.map((s) => state.source.plugins.get(s));
  }

  function canBuildStaticBootPkg(mods) {
    const cat = Catalog.STATIC_MENU_CATALOG || {};
    return mods.length > 0 && mods.every((m) => Boolean(cat[m.stem]));
  }

  function computeSummaryBytes() {
    const mods = getSelectedModules();
    let pluginBytes = 0;
    for (const m of mods) pluginBytes += m.data.length;
    let bootpkgBytes = 0;
    if ($("opt-bootpkg").checked && mods.length > 0) {
      const isV2 = canBuildStaticBootPkg(mods);
      bootpkgBytes = 128 + mods.length * 128 + (isV2 ? (24 + mods.length * 384) : 0);
      for (const m of mods) bootpkgBytes += m.data.length + ((4 - (m.data.length & 3)) & 3);
    }
    let coreBytes = state.source ? (state.source.bootBin.length + state.source.portBin.length) : 0;
    let assetBytes = 0;
    for (const bucket of ["SND", "LUTS", "THEMES"]) {
      for (const data of state.assets[bucket].values()) assetBytes += data.length;
    }
    const total = coreBytes + bootpkgBytes + ($("opt-loose-wlm").checked ? pluginBytes : 0) + assetBytes;
    return { mods, pluginBytes, bootpkgBytes, total };
  }

  function fmtMiB(kb) {
    return (kb / 1024).toFixed(2) + " MiB";
  }

  function getPluginRamKb(id, modInfo) {
    const meta = Catalog.BY_ID[id];
    let sessionKb = meta ? meta.defaultSessionKb : Catalog.MEMORY_BUDGET.fallbackSessionKb;
    let parsedHeader = false;
    if (modInfo && modInfo.data) {
      const info = BootPkg.inspectModuleMemory(modInfo.data);
      if (info && info.sessionBytes > 0) {
        sessionKb = info.sessionBytes / 1024;
        parsedHeader = true;
      }
    }
    const serviceKb = meta ? (meta.serviceRamKb || 0) : 0;
    return {
      sessionKb: sessionKb,
      serviceKb: serviceKb,
      totalKb: sessionKb + serviceKb,
      parsedHeader: parsedHeader
    };
  }

  function computeMemoryEstimate() {
    const budget = Catalog.MEMORY_BUDGET;
    const ids = state.source
      ? getSelectedModules().map((m) => m.stem)
      : Array.from(state.selected);
    let sessionKb = 0;
    let serviceKb = 0;
    let parsedCount = 0;
    const items = [];
    for (const id of ids) {
      const modInfo = state.source ? state.source.plugins.get(id) : null;
      const est = getPluginRamKb(id, modInfo);
      sessionKb += est.sessionKb;
      serviceKb += est.serviceKb;
      if (est.parsedHeader) parsedCount++;
      items.push({ id: id, sessionKb: est.sessionKb, serviceKb: est.serviceKb, totalKb: est.totalKb });
    }
    const totalKb = sessionKb + serviceKb;
    let level = "ok";
    if (totalKb > budget.cautionKb) level = "danger";
    else if (totalKb > budget.recommendedKb) level = "warn";
    items.sort((a, b) => b.totalKb - a.totalKb);
    return {
      sessionKb: sessionKb,
      serviceKb: serviceKb,
      totalKb: totalKb,
      level: level,
      parsedExact: state.source !== null && parsedCount === ids.length && ids.length > 0,
      topHeavy: items.slice(0, 2)
    };
  }

  function renderMemoryMeter(mem) {
    const budget = Catalog.MEMORY_BUDGET;
    const box = $("mem-meter");
    box.className = "mem-meter state-" + mem.level;

    const recPct = (budget.recommendedKb / budget.scaleKb) * 100;
    const maxPct = (budget.cautionKb / budget.scaleKb) * 100;
    $("mem-tick-rec").style.left = recPct.toFixed(1) + "%";
    $("mem-tick-max").style.left = maxPct.toFixed(1) + "%";
    $("mem-label-rec").style.left = recPct.toFixed(1) + "%";
    $("mem-label-max").style.left = maxPct.toFixed(1) + "%";
    $("mem-label-rec").textContent = state.lang === "zh" ? "同时开启推荐 ≤ 3.5 MiB" : "Concurrent Rec ≤ 3.5 MiB";
    $("mem-label-max").textContent = state.lang === "zh" ? "同时开启上限 5.0 MiB" : "Concurrent Max 5.0 MiB";

    const sessPct = Math.min(100, (mem.sessionKb / budget.scaleKb) * 100);
    const svcPct = Math.min(Math.max(0, 100 - sessPct), (mem.serviceKb / budget.scaleKb) * 100);
    $("mem-bar-session").style.width = sessPct.toFixed(1) + "%";
    $("mem-bar-service").style.width = svcPct.toFixed(1) + "%";

    const onDemand = $("opt-bootpkg") && $("opt-bootpkg").checked;
    const badge = $("mem-status-badge");
    const dockBadge = $("dock-mem-badge");
    const badgeClass = mem.level === "ok" ? "badge-verified"
      : mem.level === "warn" ? "badge-experimental" : "badge-danger";
    const statusLabel = mem.level === "ok"
      ? (state.lang === "zh" ? "充裕（推荐）" : "Comfortable")
      : mem.level === "warn"
        ? (state.lang === "zh" ? "全开偏满（按需安全）" : "Tight if all ON")
        : (state.lang === "zh" ? "切勿全开（按需可用）" : "Do not enable all");
    badge.className = "badge " + badgeClass;
    badge.textContent = statusLabel;
    dockBadge.className = "badge " + badgeClass;
    dockBadge.textContent = onDemand
      ? (state.lang === "zh"
          ? `开机 0 B · 全开峰值 ~${fmtMiB(mem.totalKb)}`
          : `Boot 0 B · All-ON ~${fmtMiB(mem.totalKb)}`)
      : `RAM ~${fmtMiB(mem.totalKb)} · ${statusLabel}`;

    const modeNote = mem.parsedExact
      ? (state.lang === "zh" ? "（按 .WLM 头部精确计算）" : " (exact .WLM headers)")
      : "";
    const bootNote = onDemand
      ? (state.lang === "zh" ? "开机常驻 0 B（按需加载） · " : "Boot 0 B (on-demand) · ")
      : "";
    $("mem-numbers").textContent = state.lang === "zh"
      ? `${bootNote}若全部同时开启 ~${fmtMiB(mem.totalKb)}（EL0 会话 ${fmtMiB(mem.sessionKb)} + 服务峰值 ${fmtMiB(mem.serviceKb)}）${modeNote}`
      : `${bootNote}All-active peak ~${fmtMiB(mem.totalKb)} (EL0 ${fmtMiB(mem.sessionKb)} + Service ${fmtMiB(mem.serviceKb)})${modeNote}`;

    const heavyText = mem.topHeavy
      .filter((x) => x.totalKb >= 350)
      .map((x) => `${x.id.toUpperCase()} (~${Math.round(x.totalKb)} KB)`)
      .join("、");

    if (mem.level === "ok") {
      $("mem-detail").textContent = state.lang === "zh"
        ? "新框架按需加载下，未启用插件占 0 B 内存，关掉功能会自动卸载释放；外加 6.53 MiB 双 Cave 物理 DDR 扩展池承接模型/字体/主题等纯 CPU 内存，当前已选全部开启仍在 3.5 MiB 推荐线以内（Pool 0 常余 5.5+ MiB）。"
        : "With FXBPKG02 on-demand loading and auto-unload on Off, disabled plugins use 0 B RAM, while the 6.53 MiB Dual-Cave DDR pool offloads AF model staging, fonts, themes, and loader metadata—keeping Pool 0 at 5.5+ MiB free.";
    } else if (mem.level === "warn") {
      $("mem-detail").textContent = state.lang === "zh"
        ? `当前所选全部同时开启约 ${fmtMiB(mem.totalKb)}（3.5–5.0 MiB 区间）。${heavyText ? `主要大户：${heavyText}。` : ""}得益于 6.53 MiB 双 Cave 扩展池、按需加载与关闭自动卸载回收，可放心全部打包进卡包，实测同时开 9 个插件 Pool 0 仍余 5.56 MiB！`
        : `Running every selected plugin simultaneously takes ~${fmtMiB(mem.totalKb)} (3.5–5.0 MiB). ${heavyText ? `Largest: ${heavyText}. ` : ""}With the 6.53 MiB Dual-Cave DDR pool, FXBPKG02 on-demand loading, and auto-unload on Off, you can safely bundle everything—even 9 active plugins leave 5.56 MiB free in Pool 0.`;
    } else {
      $("mem-detail").textContent = state.lang === "zh"
        ? `注意：若把已选插件一次性全部同时开启（~${fmtMiB(mem.totalKb)}）会超过 5.0 MiB 并发上限！${heavyText ? `主要大户：${heavyText}。` : ""}使用 FXBPKG02 按需加载打包进卡包本身占 0 B 开机内存，但在机身里请按需启用（用完在「插件开关」关掉即可瞬间回收内存），切勿把所有重型插件同时长开。`
        : `Caution: enabling every selected plugin at once (~${fmtMiB(mem.totalKb)}) exceeds the 5.0 MiB concurrent cap! ${heavyText ? `Top consumers: ${heavyText}. ` : ""}Bundling them into FXBPKG02 costs 0 B at boot, but only enable what you need at a time and toggle off unused heavy plugins in Plugin Switches to reclaim RAM immediately.`;
    }
  }

  function renderDock() {
    const { mods, bootpkgBytes, total } = computeSummaryBytes();
    const mem = computeMemoryEstimate();
    renderMemoryMeter(mem);
    const selCount = state.source ? mods.length : state.selected.size;
    $("dock-count").textContent = t("selectedCount")(selCount);
    if (state.source) {
      const parts = [];
      if (bootpkgBytes > 0) parts.push(`BOOTPKG.BIN ${fmtBytes(bootpkgBytes)}`);
      parts.push((state.lang === "zh" ? "卡包总计 " : "Total ") + fmtBytes(total));
      $("dock-size").textContent = parts.join(" · ");
    } else {
      $("dock-size").textContent = state.lang === "zh" ? "加载卡包后即可生成" : "Load a base .zip to build";
    }
    $("download-zip-btn").disabled = !state.source;
    $("write-sd-btn").disabled = !state.source;
    if (typeof window.showDirectoryPicker === "function") {
      $("write-sd-btn").classList.remove("hidden");
    }
  }

  function buildCardArtifacts() {
    if (!state.source) throw new Error(t("needSourceAlert"));
    const mods = getSelectedModules();
    const wantBootPkg = $("opt-bootpkg").checked;
    const wantLoose = $("opt-loose-wlm").checked;
    if (wantBootPkg && mods.length === 0) {
      throw new Error(t("needPluginAlert"));
    }

    let bootpkg = null;
    if (wantBootPkg && mods.length > 0) {
      const useStatic = canBuildStaticBootPkg(mods);
      bootpkg = BootPkg.buildBootPkg(
        mods.map((m) => ({ stem: m.stem, data: m.data })),
        useStatic
          ? { identity: state.source.identity, staticGates: true, onDemand: true, catalog: Catalog.STATIC_MENU_CATALOG }
          : { identity: state.source.identity }
      );
    }

    const files = []; // { rel: "FENESTRA/...", data: Uint8Array, isDir?: boolean }
    files.push({ rel: "FENESTRA/BOOT.BIN", data: state.source.bootBin });
    files.push({ rel: "FENESTRA/PORTS/" + state.source.portName, data: state.source.portBin });
    if (bootpkg) {
      files.push({ rel: "FENESTRA/BOOTPKG.BIN", data: bootpkg.bytes });
    }
    if (wantLoose) {
      for (const m of mods) {
        files.push({ rel: "FENESTRA/PLUGINS/" + m.file, data: m.data });
      }
    }

    // Ensure helpful asset directories exist when corresponding plugins are selected
    const neededDirs = new Set();
    if (state.selected.has("shuttr") || state.selected.has("recbeep")) neededDirs.add("SND");
    if (state.selected.has("colorlut")) neededDirs.add("LUTS");
    if (state.selected.has("afmodel")) neededDirs.add("AI_MODELS");
    if (state.selected.has("uitheme")) neededDirs.add("THEMES");

    for (const dir of neededDirs) {
      const bucket = state.assets[dir];
      if (bucket && bucket.size > 0) {
        for (const [name, data] of bucket.entries()) {
          files.push({ rel: `FENESTRA/${dir}/${name}`, data: data });
        }
      } else {
        files.push({ rel: `FENESTRA/${dir}/`, data: null, isDir: true });
      }
    }

    // Build SHA256SUMS.txt covering every file under FENESTRA/
    const sumLines = [];
    for (const f of files) {
      if (f.isDir) continue;
      sumLines.push(`${BootPkg.toHex(BootPkg.sha256(f.data))}  ${f.rel}`);
    }
    sumLines.sort();
    const shaTxt = Zip.encodeUtf8(sumLines.join("\n") + "\n");

    // Build a concise human-readable summary file
    const mem = computeMemoryEstimate();
    const readmeLines = [
      "Z50II Fenestra Custom SD Card Package",
      `Source: ${state.source.label}`,
      `Target ID: ${state.source.identityHex}`,
      `BOOTPKG.BIN: ${bootpkg ? `included (${bootpkg.count} plugins, ${bootpkg.bytes.length} bytes)` : "not generated"}`,
      `Estimated Camera RAM: ~${fmtMiB(mem.totalKb)} (${bootpkg && bootpkg.staticGates ? "On-demand 0 B disabled at boot; " : ""}EL0 session ${fmtMiB(mem.sessionKb)} + Active service peak ${fmtMiB(mem.serviceKb)}; Recommended <= ${fmtMiB(Catalog.MEMORY_BUDGET.recommendedKb)}, Caution ${fmtMiB(Catalog.MEMORY_BUDGET.cautionKb)})`,
      "",
      "Selected plugins:"
    ];
    for (const m of mods) {
      const meta = Catalog.BY_ID[m.stem];
      const title = meta ? `${meta.titleZh} / ${meta.titleEn}` : m.file;
      readmeLines.push(`  - ${m.file} (${m.data.length} B)  ${title}`);
    }
    readmeLines.push(
      "",
      "Install:",
      "  1. Copy the FENESTRA folder to the root of your SD card (overwrite BOOT.BIN, PORTS/, BOOTPKG.BIN, PLUGINS/).",
      "  2. Safely eject the SD card before removing it from your computer.",
      "  3. Existing .CFG plugin settings on your card are preserved."
    );
    const readmeBytes = Zip.encodeUtf8(readmeLines.join("\n") + "\n");

    return { files, mods, bootpkg, shaTxt, readmeBytes };
  }

  function renderTreePreview() {
    const pre = $("tree-preview");
    if (!state.source) {
      pre.textContent = state.lang === "zh"
        ? "尚未加载基础卡包，加载后将显示精确的文件树与大小。"
        : "Load a base package first to inspect the exact file tree and sizes.";
      return;
    }
    try {
      const { files } = buildCardArtifacts();
      const lines = ["SD Card Root/"];
      for (const f of files) {
        lines.push(f.isDir ? `  ${f.rel} (empty dir)` : `  ${f.rel} (${fmtBytes(f.data.length)})`);
      }
      lines.push("  SHA256SUMS.txt");
      lines.push("  README-CUSTOM.txt");
      pre.textContent = lines.join("\n");
    } catch (err) {
      pre.textContent = String(err.message || err);
    }
  }

  async function handleDownloadZip() {
    try {
      const { files, mods, shaTxt, readmeBytes } = buildCardArtifacts();
      const zipEntries = files.map((f) => ({ path: f.rel, data: f.data, isDir: !!f.isDir }));
      zipEntries.push({ path: "SHA256SUMS.txt", data: shaTxt });
      zipEntries.push({ path: "README-CUSTOM.txt", data: readmeBytes });

      const zipBytes = await Zip.createZip(zipEntries, { compress: true });
      const blob = new Blob([zipBytes], { type: "application/zip" });
      const url = URL.createObjectURL(blob);
      const a = document.createElement("a");
      a.href = url;
      a.download = `z502-fenestra-custom-${mods.length}plugins.zip`;
      document.body.appendChild(a);
      a.click();
      a.remove();
      setTimeout(() => URL.revokeObjectURL(url), 4000);
      showToast(
        state.lang === "zh"
          ? `已生成自定义卡包（含 ${mods.length} 个插件，${fmtBytes(zipBytes.length)}）`
          : `Downloaded custom ZIP (${mods.length} plugins, ${fmtBytes(zipBytes.length)})`,
        "ok"
      );
    } catch (err) {
      showToast(String(err.message || err), "err");
    }
  }

  async function ensureSubdir(rootHandle, parts) {
    let cur = rootHandle;
    for (const p of parts) {
      cur = await cur.getDirectoryHandle(p, { create: true });
    }
    return cur;
  }

  async function writeFileToHandle(dirHandle, name, bytes) {
    const fh = await dirHandle.getFileHandle(name, { create: true });
    const wr = await fh.createWritable();
    await wr.write(bytes);
    await wr.close();
  }

  async function handleWriteSd() {
    try {
      const { files, mods, bootpkg } = buildCardArtifacts();
      if (!window.confirm(t("writingSdConfirm")(mods.length))) return;
      const picked = await window.showDirectoryPicker({ mode: "readwrite" });

      // Accept either SD root or an already-selected FENESTRA folder
      const fenDir = picked.name.toUpperCase() === "FENESTRA"
        ? picked
        : await picked.getDirectoryHandle("FENESTRA", { create: true });

      // Clean unselected .WLM inside FENESTRA/PLUGINS/ only (never touch .CFG or other folders)
      const selectedWlmUpper = new Set(mods.map((m) => m.file.toUpperCase()));
      try {
        const plugDir = await fenDir.getDirectoryHandle("PLUGINS", { create: false });
        for await (const [name, handle] of plugDir.entries()) {
          if (handle.kind === "file" && /\.WLM$/i.test(name) && !selectedWlmUpper.has(name.toUpperCase())) {
            await plugDir.removeEntry(name);
          }
        }
      } catch (_e) {
        // PLUGINS doesn't exist yet
      }

      if (!bootpkg) {
        try { await fenDir.removeEntry("BOOTPKG.BIN"); } catch (_e) {}
      }

      for (const f of files) {
        const rel = f.rel.replace(/^FENESTRA\//i, "");
        if (f.isDir) {
          const parts = rel.split("/").filter(Boolean);
          await ensureSubdir(fenDir, parts);
        } else {
          const parts = rel.split("/").filter(Boolean);
          const fileName = parts.pop();
          const dir = await ensureSubdir(fenDir, parts);
          await writeFileToHandle(dir, fileName, f.data);
        }
      }

      showToast(
        state.lang === "zh"
          ? `写入完成！共写入 ${mods.length} 个插件。请务必安全推出 SD 卡后再拔卡。`
          : `SD card updated with ${mods.length} plugin(s). Safely eject before removing.`,
        "ok"
      );
    } catch (err) {
      if (err && err.name === "AbortError") return;
      showToast(String(err.message || err), "err");
    }
  }

  function escapeHtml(s) {
    return String(s == null ? "" : s)
      .replace(/&/g, "&amp;")
      .replace(/</g, "&lt;")
      .replace(/>/g, "&gt;")
      .replace(/"/g, "&quot;");
  }

  // ---- Wire Events ----
  function wireAssetInput(btnId, inputId, bucket, autoPluginId) {
    $(btnId).addEventListener("click", () => $(inputId).click());
    $(inputId).addEventListener("change", async (e) => {
      const files = Array.from(e.target.files || []);
      for (const f of files) {
        state.assets[bucket].set(f.name, new Uint8Array(await f.arrayBuffer()));
      }
      if (files.length && autoPluginId) {
        const canSelect = !state.source || state.source.plugins.has(autoPluginId);
        if (canSelect && !state.selected.has(autoPluginId)) {
          state.selected.add(autoPluginId);
          state.activePreset = null;
          renderPresets();
          renderGrid();
        }
      }
      e.target.value = "";
      renderAssetBoxes();
      renderAssetLists();
      renderDock();
      updateFlowBadges();
      if (state.showTree) renderTreePreview();
    });
  }

  function init() {
    $("lang-toggle").addEventListener("click", () => {
      state.lang = state.lang === "zh" ? "en" : "zh";
      applyI18n();
    });

    $("pick-zip-btn").addEventListener("click", () => $("zip-input").click());
    $("pick-dir-btn").addEventListener("click", () => $("dir-input").click());

    $("zip-input").addEventListener("change", (e) => {
      const f = e.target.files && e.target.files[0];
      if (f) loadFromZipFile(f);
      e.target.value = "";
    });

    $("dir-input").addEventListener("change", (e) => {
      if (e.target.files && e.target.files.length) loadFromFileList(e.target.files);
      e.target.value = "";
    });

    $("clear-source-btn").addEventListener("click", () => {
      state.source = null;
      state.sourcePickerOpen = false;
      $("clear-source-btn").classList.add("hidden");
      updateModeBadge();
      renderSourceSummary();
      renderGrid();
      renderDock();
      updateFlowBadges();
      if (state.showTree) renderTreePreview();
    });

    const toggleSourceBtn = $("toggle-source-btn");
    if (toggleSourceBtn) {
      toggleSourceBtn.addEventListener("click", () => {
        state.sourcePickerOpen = !state.sourcePickerOpen;
        renderSourceSummary();
      });
    }

    const dz = $("zip-dropzone");
    dz.addEventListener("dragover", (e) => { e.preventDefault(); dz.classList.add("dragover"); });
    dz.addEventListener("dragleave", () => dz.classList.remove("dragover"));
    dz.addEventListener("drop", (e) => {
      e.preventDefault();
      dz.classList.remove("dragover");
      const f = e.dataTransfer && e.dataTransfer.files && e.dataTransfer.files[0];
      if (f && /\.zip$/i.test(f.name)) loadFromZipFile(f);
      else showToast(state.lang === "zh" ? "请拖入 .zip 卡包文件" : "Please drop a .zip archive", "err");
    });

    $("select-all-btn").addEventListener("click", () => {
      state.activePreset = null;
      const all = getAllDisplayPlugins();
      state.selected = new Set(
        all.filter((p) => !state.source || state.source.plugins.has(p.id)).map((p) => p.id)
      );
      renderPresets();
      renderGrid();
      renderDock();
      updateFlowBadges();
      if (state.showTree) renderTreePreview();
    });

    $("select-none-btn").addEventListener("click", () => {
      state.activePreset = null;
      state.selected = new Set();
      renderPresets();
      renderGrid();
      renderDock();
      updateFlowBadges();
      if (state.showTree) renderTreePreview();
    });

    const sortBtn = $("sort-toggle-btn");
    if (sortBtn) {
      sortBtn.addEventListener("click", () => {
        state.sortByUpdated = !state.sortByUpdated;
        updateSortButton();
        renderGrid();
      });
    }

    $("search-input").addEventListener("input", (e) => {
      state.search = e.target.value;
      renderGrid();
    });

    $("opt-bootpkg").addEventListener("change", () => {
      renderDock();
      if (state.showTree) renderTreePreview();
    });
    $("opt-loose-wlm").addEventListener("change", () => {
      renderDock();
      if (state.showTree) renderTreePreview();
    });

    $("toggle-tree-btn").addEventListener("click", () => {
      state.showTree = !state.showTree;
      $("tree-preview").classList.toggle("hidden", !state.showTree);
      $("toggle-tree-btn").textContent = state.showTree ? t("hideTree") : t("previewTree");
      if (state.showTree) renderTreePreview();
    });

    wireAssetInput("add-snd-btn", "snd-input", "SND", "shuttr");
    wireAssetInput("add-lut-btn", "lut-input", "LUTS", "colorlut");
    wireAssetInput("add-theme-btn", "theme-input", "THEMES", "uitheme");

    const copyRecBtn = $("assets-copy-recipes-btn");
    if (copyRecBtn && Guide) {
      copyRecBtn.addEventListener("click", async () => {
        try {
          if (navigator.clipboard && navigator.clipboard.writeText) {
            await navigator.clipboard.writeText(Guide.RECIPES_TEMPLATE);
          } else {
            copyTextFallback(Guide.RECIPES_TEMPLATE);
          }
          showToast(t("copiedRecipes"), "ok");
        } catch (_err) {
          copyTextFallback(Guide.RECIPES_TEMPLATE);
          showToast(t("copiedRecipes"), "ok");
        }
      });
    }

    document.querySelectorAll("[data-view]").forEach((btn) => {
      btn.addEventListener("click", () => setView(btn.getAttribute("data-view")));
    });
    document.querySelectorAll("[data-goto-view]").forEach((btn) => {
      btn.addEventListener("click", () => setView(btn.getAttribute("data-goto-view")));
    });

    const openAudioBtn = $("open-audio-studio-btn");
    if (openAudioBtn) {
      openAudioBtn.addEventListener("click", () => setView("audio"));
    }

    window.addEventListener("hashchange", () => {
      const h = (window.location.hash || "").replace(/^#/, "");
      if (HASH_TO_VIEW[h]) setView(HASH_TO_VIEW[h], { hash: false });
    });

    window.addEventListener("z502:usb-state", (e) => {
      state.usbConnected = Boolean(e && e.detail && e.detail.connected);
      updateFlowBadges();
    });

    $("download-zip-btn").addEventListener("click", handleDownloadZip);
    $("write-sd-btn").addEventListener("click", handleWriteSd);

    function addSndAsset(filename, bytes, opts) {
      if (!filename || !bytes) return;
      state.assets.SND.set(filename, bytes);
      if (opts && (opts.pluginId === "shuttr" || opts.pluginId === "recbeep")) {
        const canSelect = !state.source || state.source.plugins.has(opts.pluginId);
        if (canSelect && !state.selected.has(opts.pluginId)) {
          state.selected.add(opts.pluginId);
          state.activePreset = null;
          renderPresets();
          renderGrid();
        }
      }
      renderAssetBoxes();
      renderAssetLists();
      renderDock();
      updateFlowBadges();
      if (state.showTree) renderTreePreview();
    }

    window.Z502Customizer = {
      buildCardArtifacts,
      addSndAsset,
      setView,
      showToast,
      fmtBytes,
      getLang: () => state.lang
    };

    const initHash = (window.location.hash || "").replace(/^#/, "");
    setView(HASH_TO_VIEW[initHash] || "loader", { scroll: false, hash: false });
    applyI18n();
    tryLoadHostedRelease();
    tryLoadLatestLoader();
  }

  init();
})();
