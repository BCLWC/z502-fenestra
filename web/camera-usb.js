/* Z50II Fenestra WebUSB Direct Camera Console Controller.
 * Connects directly from Chrome / Edge (desktop or Android USB-C OTG) to a booted
 * Nikon Z50II running Fenestra FDBG v2. Supports:
 *   1) Syncing the customized card package (skips protected BOOT.BIN, CRC-32 verified)
 *   2) Live Pool 0 / Pool 1 / Session Borrow RAM bars + Hot-Reload / Unload
 *   3) Direct FENESTRA/ SD card file browser (list / upload / download / delete)
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
(function () {
  "use strict";

  const WebUsb = window.FxWebUsb;
  const $ = (id) => document.getElementById(id);

  const I18N = {
    zh: {
      panelTitle: "WebUSB 浏览器直连相机（免拔卡）",
      panelSub: "通过 USB-C 数据线直接向已启动 Fenestra 的 Z50II 同步插件、上传 LUT/快门声、查看实时内存池并热重载。全程本地直连，不经过任何服务器。",
      connect: "连接相机 (WebUSB)",
      connecting: "连接中...",
      refresh: "刷新状态",
      disconnect: "断开连接",
      unsupported: "当前浏览器不支持 WebUSB（Safari / Firefox 不支持）。请使用桌面版 Chrome / Edge，或安卓手机 Chrome + USB-C OTG 数据线连接相机。",
      hintMac: "连接提示：如出现界面被占用，macOS 请先在终端执行下方命令释放 ptpcamerad，再点「连接相机」。",
      copyCmd: "复制命令",
      copiedCmd: "已复制 macOS 释放命令",
      hintWin: "Windows 提示：系统默认 MTP/WPD 驱动可能占用 PTP 接口。若无法直接 claim，请改用「直接写入 SD 卡」，或仅在确认了解后果时使用 WinUSB。",
      hintLinux: "Linux 提示：若提示权限不足或被占用，请关闭 gvfs-gphoto2 进程并配置 Nikon VID 0x04b0 udev 规则。",
      devModeOffTitle: "检测到相机尚未开启「开发者模式」",
      devModeOffDesc: "当前仅能查看状态。请在相机菜单进入「Fenestra → 开发者模式」设为 On，然后点击右上角「刷新状态」以解锁文件同步、内存读取与热重载。",
      cardUnmounted: "SD 卡未挂载或正在忙碌，请退出相机菜单或等待写卡完成。",
      statusDevOn: "开发者模式：开",
      statusDevOff: "开发者模式：关",
      statusDrive: (d) => `盘符 ${d}:\\`,
      tabSync: "同步已选卡包",
      tabPools: "实时内存与热重载",
      tabFiles: "SD 卡文件管理",
      syncIntro: "将第 2 步勾选的插件、PORTS/P_*.BIN、BOOTPKG.BIN 与已添加素材直接写入相机 SD 卡，逐文件进行 IEEE CRC-32 校验。",
      syncSkipBoot: "安全保护：FDBG 协议禁止通过 USB 覆盖或删除 BOOT.BIN。如核心版本变更，请使用 SD 卡直接拷贝 BOOT.BIN。",
      syncPruneLabel: "同时清理 PLUGINS/ 中未勾选的旧 .WLM（保留所有 .CFG 配置）",
      syncStart: "开始同步到相机",
      syncing: "同步中...",
      syncDone: (n, kbps) => `同步完成：共写入 ${n} 个文件（平均 ${kbps} KiB/s，全部 CRC-32 通过）`,
      syncReloadBtn: "立即热重载插件",
      syncPortReboot: "提示：本次更新了 PORTS/P_*.BIN，请重启一次相机使其生效。",
      syncNoBoot: "未生成可同步文件，请先加载基础卡包。",
      syncNeedDev: "请先在相机上开启「开发者模式」并刷新状态。",
      poolTitle: "实时内存池水位",
      pool0Name: "Pool 0（主通用池）",
      pool1Name: "Pool 1（4 MiB 堆）",
      borrowName: "Pool 1 会话借用额度",
      caveName: "双 Cave 扩展池（6.53 MiB DDR）",
      poolFree: (f, t, l) => `可用 ${f} / ${t} KiB（最大连续块 ${l} KiB）`,
      caveFree: (f, t, l, pk) => `可用 ${f} / ${t} KiB（最大块 ${l} KiB · 峰值 ${pk} KiB）`,
      borrowUsed: (u, b, l) => `已借用 ${u} / ${b} KiB（剩余 ${l} KiB）`,
      hotTitle: "运行时插件与热重载",
      hotReloadAll: "全部热重载",
      hotEmpty: "当前无已挂载插件记录。",
      hotColSlot: "槽位",
      hotColFile: "文件",
      hotColPhase: "状态",
      hotColGen: "代数",
      hotColAct: "操作",
      hotReloadOne: "重载",
      hotUnloadOne: "卸载",
      hotUnloadConfirm: (f) => `确定要热卸载 ${f} 吗？不会删除卡内文件。`,
      hotResultMsg: (r) => `热重载完成：结果=${r.result}（更新 ${r.updated} / 失败 ${r.failed} / 跳过 ${r.skipped}）`,
      filesUploadDrop: "点击上传或拖入文件到当前目录（支持 .WLM / .WAV / .cube / .FTH / .TXT / .CFG）",
      filesUploadBtn: "上传文件",
      filesRefreshBtn: "刷新列表",
      filesEmpty: "目录为空。",
      filesColName: "文件名",
      filesColSize: "大小",
      filesColAct: "操作",
      filesDirBadge: "目录",
      filesDownload: "下载",
      filesDelete: "删除",
      filesProtected: "受保护",
      filesDeleteConfirm: (p) => `确定要删除相机 SD 卡上的 FENESTRA/${p} 吗？此操作不可撤销。`,
      filesUploaded: (p, crc) => `已上传 ${p}（CRC-32 ${crc}）`,
      filesDeleted: (p) => `已删除 ${p}`,
      disconnectedToast: "相机 USB 连接已断开",
      connectedToast: (m, fw) => `已连接 ${m} (${fw})`,
      busyErrHint: "接口可能仍被系统服务占用（macOS 请先执行 killall -9 ptpcamerad；Windows 需检查 MTP/WPD 占用）。",
      noDevModeErr: "操作被相机拒绝：请先在相机菜单开启「Fenestra → 开发者模式」。"
    },
    en: {
      panelTitle: "WebUSB Direct Camera Sync (No Card Removal)",
      panelSub: "Sync selected plugins, upload LUTs/WAV audio, monitor live RAM pools, and hot-reload on a booted Z50II over USB-C directly from your browser. Zero cloud uploads.",
      connect: "Connect Camera (WebUSB)",
      connecting: "Connecting...",
      refresh: "Refresh",
      disconnect: "Disconnect",
      unsupported: "WebUSB is not supported in this browser (Safari/Firefox lack WebUSB). Use desktop Chrome/Edge, or Android Chrome with a USB-C OTG cable.",
      hintMac: "macOS tip: If the PTP interface is busy, release ptpcamerad in Terminal first, then click Connect.",
      copyCmd: "Copy Command",
      copiedCmd: "Copied macOS command",
      hintWin: "Windows tip: The built-in MTP/WPD driver may hold the PTP interface. If claim fails, use Write to SD Card (or WinUSB only if you know what you are doing).",
      hintLinux: "Linux tip: Stop gvfs-gphoto2 and add a udev rule for Nikon VID 0x04b0 if permission is denied.",
      devModeOffTitle: "Developer Mode is OFF on camera",
      devModeOffDesc: "Only status is readable right now. On the camera go to Fenestra -> Developer Mode -> On, then click Refresh to unlock file sync, RAM stats, and hot-reload.",
      cardUnmounted: "SD card is unmounted or busy. Exit menus or wait for writes to finish.",
      statusDevOn: "Dev Mode: ON",
      statusDevOff: "Dev Mode: OFF",
      statusDrive: (d) => `Drive ${d}:\\`,
      tabSync: "Sync Package",
      tabPools: "Live RAM & Hot-Reload",
      tabFiles: "Card Files",
      syncIntro: "Uploads your selected plugins, PORTS/P_*.BIN, BOOTPKG.BIN, and added assets straight to the camera SD card with per-file IEEE CRC-32 verification.",
      syncSkipBoot: "Safety: FDBG forbids overwriting or deleting BOOT.BIN over USB. If Core changes, copy BOOT.BIN directly to the SD card.",
      syncPruneLabel: "Also remove unselected .WLM files in PLUGINS/ (preserves all .CFG files)",
      syncStart: "Sync Selected to Camera",
      syncing: "Syncing...",
      syncDone: (n, kbps) => `Synced ${n} file(s) (${kbps} KiB/s avg, all CRC-32 verified)`,
      syncReloadBtn: "Hot-Reload Plugins Now",
      syncPortReboot: "Note: PORTS/P_*.BIN was updated. Reboot the camera once to activate it.",
      syncNoBoot: "Load a base card package in Step 1 first.",
      syncNeedDev: "Enable Developer Mode on the camera and click Refresh first.",
      poolTitle: "Live Memory Pools",
      pool0Name: "Pool 0 (General)",
      pool1Name: "Pool 1 (4 MiB Heap)",
      borrowName: "Pool 1 Session Borrow",
      caveName: "Dual-Cave Pool (6.53 MiB DDR)",
      poolFree: (f, t, l) => `Free ${f} / ${t} KiB (largest ${l} KiB)`,
      caveFree: (f, t, l, pk) => `Free ${f} / ${t} KiB (largest ${l} KiB · peak ${pk} KiB)`,
      borrowUsed: (u, b, l) => `Used ${u} / ${b} KiB (${l} KiB left)`,
      hotTitle: "Loaded Plugins & Hot-Reload",
      hotReloadAll: "Reload All",
      hotEmpty: "No plugin slots reported.",
      hotColSlot: "Slot",
      hotColFile: "File",
      hotColPhase: "Phase",
      hotColGen: "Gen",
      hotColAct: "Actions",
      hotReloadOne: "Reload",
      hotUnloadOne: "Unload",
      hotUnloadConfirm: (f) => `Hot-unload ${f}? The file on the SD card will remain.`,
      hotResultMsg: (r) => `Hot-reload done: ${r.result} (updated ${r.updated} / failed ${r.failed} / skipped ${r.skipped})`,
      filesUploadDrop: "Click to upload or drop files into this folder (.WLM / .WAV / .cube / .FTH / .TXT / .CFG)",
      filesUploadBtn: "Upload Files",
      filesRefreshBtn: "Refresh",
      filesEmpty: "Directory is empty.",
      filesColName: "Name",
      filesColSize: "Size",
      filesColAct: "Actions",
      filesDirBadge: "DIR",
      filesDownload: "Download",
      filesDelete: "Delete",
      filesProtected: "Protected",
      filesDeleteConfirm: (p) => `Delete FENESTRA/${p} from the camera SD card? This cannot be undone.`,
      filesUploaded: (p, crc) => `Uploaded ${p} (CRC-32 ${crc})`,
      filesDeleted: (p) => `Deleted ${p}`,
      disconnectedToast: "Camera USB disconnected",
      connectedToast: (m, fw) => `Connected ${m} (${fw})`,
      busyErrHint: "The USB interface may be claimed by the OS (on macOS run: killall -9 ptpcamerad; on Windows check MTP/WPD).",
      noDevModeErr: "Refused by camera: enable Fenestra -> Developer Mode on the camera first."
    }
  };

  const QUICK_DIRS = [
    { path: "", label: "FENESTRA/" },
    { path: "PLUGINS", label: "PLUGINS/" },
    { path: "PORTS", label: "PORTS/" },
    { path: "SND", label: "SND/" },
    { path: "LUTS", label: "LUTS/" },
    { path: "THEMES", label: "THEMES/" }
  ];

  const st = {
    lang: "zh",
    tab: "sync",
    conn: null, // { device, transport, fxp2, fdbg, deviceInfo, hello, status }
    busy: false,
    lastError: "",
    curDir: "",
    dirEntries: [],
    pools: null,
    cave: null,
    hotPlugins: [],
    hotMsg: "",
    lastSyncPortUpdated: false,
    lastSyncCount: 0
  };

  function t(key) {
    return (I18N[st.lang] || I18N.zh)[key];
  }

  function customizer() {
    return window.Z502Customizer || null;
  }

  function toast(msg, kind) {
    const c = customizer();
    if (c && c.showToast) c.showToast(msg, kind);
  }

  function fmtBytes(n) {
    const c = customizer();
    if (c && c.fmtBytes) return c.fmtBytes(n);
    if (n < 1024) return `${n} B`;
    if (n < 1024 * 1024) return `${(n / 1024).toFixed(1)} KiB`;
    return `${(n / (1024 * 1024)).toFixed(2)} MiB`;
  }

  function fmtKiB(bytes) {
    return (bytes / 1024).toFixed(1);
  }

  function esc(s) {
    return String(s == null ? "" : s)
      .replace(/&/g, "&amp;")
      .replace(/</g, "&lt;")
      .replace(/>/g, "&gt;")
      .replace(/"/g, "&quot;");
  }

  function updateDockButton() {
    const btn = $("usb-sync-dock-btn");
    if (!btn) return;
    const ready = Boolean(st.conn && st.conn.status && st.conn.status.devMode && st.conn.status.cardMounted);
    btn.classList.toggle("hidden", !ready);
    btn.disabled = st.busy;
  }

  function setProgress(pct, text) {
    const wrap = $("usb-progress-wrap");
    const bar = $("usb-progress-bar");
    const label = $("usb-progress-text");
    if (!wrap || !bar || !label) return;
    wrap.classList.toggle("hidden", !text && pct <= 0);
    bar.style.width = `${Math.max(0, Math.min(100, pct))}%`;
    label.textContent = text || "";
  }

  function formatConnectError(err) {
    const msg = String((err && err.message) || err || "Unknown error");
    if (/claimInterface|Access denied|Unable to claim/i.test(msg)) {
      return `${msg}\n${t("busyErrHint")}`;
    }
    if (WebUsb && err instanceof WebUsb.FdbgError && err.code === 1) {
      return t("noDevModeErr");
    }
    return msg;
  }

  function renderError() {
    const box = $("usb-error-box");
    if (!box) return;
    if (!st.lastError) {
      box.classList.add("hidden");
      box.textContent = "";
      return;
    }
    box.classList.remove("hidden");
    box.textContent = st.lastError;
  }

  function renderPoolCard(name, usedPct, metaText, barClass) {
    return (
      `<div class="usb-pool-card">` +
        `<div class="usb-pool-head"><strong>${esc(name)}</strong><span>${usedPct.toFixed(0)}%</span></div>` +
        `<div class="usb-bar-track"><div class="usb-bar-fill ${barClass}" style="width:${Math.max(0, Math.min(100, usedPct)).toFixed(1)}%"></div></div>` +
        `<div class="usb-pool-meta">${esc(metaText)}</div>` +
      `</div>`
    );
  }

  function renderPoolsAndHot() {
    const grid = $("usb-pool-grid");
    if (grid) {
      if (!st.pools) {
        grid.innerHTML = "";
      } else {
        const p0 = st.pools.pool0;
        const p1 = st.pools.pool1;
        const hb = st.pools.heapBorrow;
        const p0Used = p0.totalBytes > 0 ? ((p0.totalBytes - p0.freeBytes) * 100 / p0.totalBytes) : 0;
        const p1Used = p1.totalBytes > 0 ? ((p1.totalBytes - p1.freeBytes) * 100 / p1.totalBytes) : 0;
        const hbUsed = hb.budgetBytes > 0 ? (hb.usedBytes * 100 / hb.budgetBytes) : 0;
        grid.innerHTML =
          renderPoolCard(
            t("pool0Name"),
            p0Used,
            t("poolFree")(fmtKiB(p0.freeBytes), fmtKiB(p0.totalBytes), fmtKiB(p0.largestBytes)),
            p0Used >= 85 ? "is-err" : p0Used >= 65 ? "is-warn" : ""
          ) +
          renderPoolCard(
            t("pool1Name"),
            p1Used,
            t("poolFree")(fmtKiB(p1.freeBytes), fmtKiB(p1.totalBytes), fmtKiB(p1.largestBytes)),
            p1Used >= 85 ? "is-err" : p1Used >= 65 ? "is-warn" : ""
          ) +
          renderPoolCard(
            t("borrowName"),
            hbUsed,
            t("borrowUsed")(fmtKiB(hb.usedBytes), fmtKiB(hb.budgetBytes), fmtKiB(hb.leftBytes)),
            hbUsed >= 85 ? "is-err" : hbUsed >= 65 ? "is-warn" : "is-accent"
          ) +
          (st.cave && st.cave.ready && st.cave.totalBytes > 0
            ? renderPoolCard(
                t("caveName"),
                st.cave.usedBytes * 100 / st.cave.totalBytes,
                t("caveFree")(
                  fmtKiB(st.cave.freeBytes),
                  fmtKiB(st.cave.totalBytes),
                  fmtKiB(st.cave.largestBytes),
                  fmtKiB(st.cave.peakUsedBytes)
                ),
                (st.cave.usedBytes * 100 / st.cave.totalBytes) >= 85 ? "is-err" : "is-accent"
              )
            : "");
      }
    }

    const hotMsg = $("usb-hot-msg");
    if (hotMsg) {
      hotMsg.classList.toggle("hidden", !st.hotMsg);
      hotMsg.textContent = st.hotMsg;
    }

    const tbody = $("usb-hot-tbody");
    if (!tbody) return;
    if (!st.hotPlugins.length) {
      tbody.innerHTML = `<tr><td colspan="5" class="usb-empty">${esc(t("hotEmpty"))}</td></tr>`;
      return;
    }
    tbody.innerHTML = st.hotPlugins.map((p) => {
      const cls = p.phase === "ACTIVE" ? "badge-verified" : p.phase === "FAULT" ? "badge-danger" : "badge-cat";
      const fileArg = esc(p.file);
      return (
        `<tr>` +
          `<td>#${p.slot}</td>` +
          `<td><code>${fileArg}</code></td>` +
          `<td><span class="badge ${cls}">${esc(p.phase)}</span></td>` +
          `<td>${p.generation}</td>` +
          `<td class="usb-row-actions">` +
            `<button class="btn btn-sm" type="button" data-hot-reload="${fileArg}" ${st.busy ? "disabled" : ""}>${esc(t("hotReloadOne"))}</button>` +
            `<button class="btn btn-ghost btn-sm" type="button" data-hot-unload="${fileArg}" ${st.busy ? "disabled" : ""}>${esc(t("hotUnloadOne"))}</button>` +
          `</td>` +
        `</tr>`
      );
    }).join("");

    tbody.querySelectorAll("[data-hot-reload]").forEach((btn) => {
      btn.addEventListener("click", () => runHotReload(btn.getAttribute("data-hot-reload")));
    });
    tbody.querySelectorAll("[data-hot-unload]").forEach((btn) => {
      btn.addEventListener("click", () => runHotUnload(btn.getAttribute("data-hot-unload")));
    });
  }

  function renderDirPills() {
    const wrap = $("usb-dir-pills");
    if (!wrap) return;
    wrap.innerHTML = QUICK_DIRS.map((d) => {
      const active = d.path === st.curDir ? " active" : "";
      return `<button class="tab-btn${active}" type="button" data-usb-dir="${esc(d.path)}">${esc(d.label)}</button>`;
    }).join("");
    wrap.querySelectorAll("[data-usb-dir]").forEach((btn) => {
      btn.addEventListener("click", () => loadDir(btn.getAttribute("data-usb-dir") || ""));
    });
  }

  function renderFilesTable() {
    renderDirPills();
    const tbody = $("usb-files-tbody");
    if (!tbody) return;
    if (!st.dirEntries.length) {
      tbody.innerHTML = `<tr><td colspan="3" class="usb-empty">${esc(t("filesEmpty"))}</td></tr>`;
      return;
    }
    const sorted = st.dirEntries.slice().sort((a, b) => {
      if (a.isDir !== b.isDir) return a.isDir ? -1 : 1;
      return a.name.localeCompare(b.name);
    });
    tbody.innerHTML = sorted.map((e) => {
      const rel = st.curDir ? `${st.curDir}/${e.name}` : e.name;
      const upper = rel.toUpperCase();
      const isProtected = upper === "BOOT.BIN" || upper.startsWith("PORTS/");
      if (e.isDir) {
        return (
          `<tr>` +
            `<td><button class="usb-link-btn" type="button" data-open-dir="${esc(rel)}"><code>${esc(e.name)}/</code></button> <span class="badge badge-cat">${esc(t("filesDirBadge"))}</span></td>` +
            `<td>--</td>` +
            `<td></td>` +
          `</tr>`
        );
      }
      return (
        `<tr>` +
          `<td><code>${esc(e.name)}</code></td>` +
          `<td>${esc(fmtBytes(e.size))}</td>` +
          `<td class="usb-row-actions">` +
            `<button class="btn btn-sm" type="button" data-dl-file="${esc(rel)}" ${st.busy ? "disabled" : ""}>${esc(t("filesDownload"))}</button>` +
            (isProtected
              ? `<span class="badge badge-cat">${esc(t("filesProtected"))}</span>`
              : `<button class="btn btn-ghost btn-sm" type="button" data-rm-file="${esc(rel)}" ${st.busy ? "disabled" : ""}>${esc(t("filesDelete"))}</button>`) +
          `</td>` +
        `</tr>`
      );
    }).join("");

    tbody.querySelectorAll("[data-open-dir]").forEach((btn) => {
      btn.addEventListener("click", () => loadDir(btn.getAttribute("data-open-dir") || ""));
    });
    tbody.querySelectorAll("[data-dl-file]").forEach((btn) => {
      btn.addEventListener("click", () => downloadRemoteFile(btn.getAttribute("data-dl-file")));
    });
    tbody.querySelectorAll("[data-rm-file]").forEach((btn) => {
      btn.addEventListener("click", () => deleteRemoteFile(btn.getAttribute("data-rm-file")));
    });
  }

  function renderTabs() {
    document.querySelectorAll("[data-usb-tab]").forEach((btn) => {
      btn.classList.toggle("active", btn.getAttribute("data-usb-tab") === st.tab);
    });
    const panes = {
      sync: $("usb-pane-sync"),
      pools: $("usb-pane-pools"),
      files: $("usb-pane-files")
    };
    for (const [k, el] of Object.entries(panes)) {
      if (el) el.classList.toggle("hidden", st.tab !== k);
    }
  }

  function renderAll() {
    const supported = WebUsb && WebUsb.isWebUsbSupported();
    const conn = st.conn;

    const panel = $("usb-panel");
    if (!panel) return;

    const title = $("usb-panel-title");
    const sub = $("usb-panel-sub");
    if (title) title.textContent = t("panelTitle");
    if (sub) sub.textContent = t("panelSub");

    const unsupported = $("usb-unsupported");
    if (unsupported) {
      unsupported.classList.toggle("hidden", Boolean(supported));
      unsupported.textContent = t("unsupported");
    }

    const osHints = $("usb-os-hints");
    if (osHints) {
      osHints.classList.toggle("hidden", Boolean(conn) || !supported);
      const macText = $("usb-hint-mac");
      const winText = $("usb-hint-win");
      const linuxText = $("usb-hint-linux");
      const copyBtn = $("usb-copy-mac-btn");
      if (macText) macText.textContent = t("hintMac");
      if (winText) winText.textContent = t("hintWin");
      if (linuxText) linuxText.textContent = t("hintLinux");
      if (copyBtn) copyBtn.textContent = t("copyCmd");
    }

    const connectBtn = $("usb-connect-btn");
    const refreshBtn = $("usb-refresh-btn");
    const disconnectBtn = $("usb-disconnect-btn");
    if (connectBtn) {
      connectBtn.classList.toggle("hidden", Boolean(conn));
      connectBtn.disabled = !supported || st.busy;
      connectBtn.textContent = st.busy ? t("connecting") : t("connect");
    }
    if (refreshBtn) {
      refreshBtn.classList.toggle("hidden", !conn);
      refreshBtn.disabled = st.busy;
      refreshBtn.textContent = t("refresh");
    }
    if (disconnectBtn) {
      disconnectBtn.classList.toggle("hidden", !conn);
      disconnectBtn.disabled = st.busy;
      disconnectBtn.textContent = t("disconnect");
    }

    const statusStrip = $("usb-status-strip");
    if (statusStrip) {
      statusStrip.classList.toggle("hidden", !conn);
      if (conn) {
        const s = conn.status;
        const devCls = s.devMode ? "badge-verified" : "badge-experimental";
        statusStrip.innerHTML =
          `<span class="badge badge-cat">${esc(conn.deviceInfo.model)}</span>` +
          `<span class="badge badge-cat">${esc(conn.hello.firmware)}</span>` +
          `<span class="badge ${devCls}">${esc(s.devMode ? t("statusDevOn") : t("statusDevOff"))}</span>` +
          `<span class="badge badge-cat">${esc(t("statusDrive")(s.drive))}</span>` +
          `<span class="badge badge-cat">chunk ${s.maxChunk} B</span>`;
      }
    }

    const devBanner = $("usb-devmode-banner");
    if (devBanner) {
      const showDev = Boolean(conn && !conn.status.devMode);
      devBanner.classList.toggle("hidden", !showDev);
      if (showDev) {
        devBanner.innerHTML = `<strong>${esc(t("devModeOffTitle"))}</strong><div>${esc(t("devModeOffDesc"))}</div>`;
      }
    }

    const cardBanner = $("usb-card-banner");
    if (cardBanner) {
      const showCard = Boolean(conn && conn.status.devMode && !conn.status.cardMounted);
      cardBanner.classList.toggle("hidden", !showCard);
      cardBanner.textContent = t("cardUnmounted");
    }

    const workspace = $("usb-workspace");
    if (workspace) {
      workspace.classList.toggle("hidden", !conn);
    }

    if (typeof window !== "undefined" && typeof window.dispatchEvent === "function" && typeof window.CustomEvent === "function") {
      window.dispatchEvent(new window.CustomEvent("z502:usb-state", {
        detail: {
          connected: Boolean(conn),
          devMode: Boolean(conn && conn.status && conn.status.devMode),
          busy: st.busy
        }
      }));
    }

    // Labels inside tabs
    const lbls = {
      "usb-tab-sync": t("tabSync"),
      "usb-tab-pools": t("tabPools"),
      "usb-tab-files": t("tabFiles"),
      "usb-sync-intro": t("syncIntro"),
      "usb-sync-skip-boot": t("syncSkipBoot"),
      "usb-sync-prune-label": t("syncPruneLabel"),
      "usb-pool-title": t("poolTitle"),
      "usb-hot-title": t("hotTitle"),
      "usb-hot-reload-all-btn": t("hotReloadAll"),
      "usb-hot-th-slot": t("hotColSlot"),
      "usb-hot-th-file": t("hotColFile"),
      "usb-hot-th-phase": t("hotColPhase"),
      "usb-hot-th-gen": t("hotColGen"),
      "usb-hot-th-act": t("hotColAct"),
      "usb-files-upload-text": t("filesUploadDrop"),
      "usb-files-upload-btn": t("filesUploadBtn"),
      "usb-files-refresh-btn": t("filesRefreshBtn"),
      "usb-files-th-name": t("filesColName"),
      "usb-files-th-size": t("filesColSize"),
      "usb-files-th-act": t("filesColAct")
    };
    for (const [id, text] of Object.entries(lbls)) {
      const el = $(id);
      if (el) el.textContent = text;
    }

    const canWrite = Boolean(conn && conn.status.devMode && conn.status.cardMounted);
    const syncBtn = $("usb-sync-start-btn");
    if (syncBtn) {
      syncBtn.disabled = st.busy || !canWrite;
      syncBtn.textContent = st.busy ? t("syncing") : t("syncStart");
    }
    const postReload = $("usb-sync-reload-btn");
    if (postReload) {
      postReload.classList.toggle("hidden", st.lastSyncCount === 0 || !canWrite);
      postReload.disabled = st.busy;
      postReload.textContent = t("syncReloadBtn");
    }
    const portNote = $("usb-sync-port-note");
    if (portNote) {
      portNote.classList.toggle("hidden", !st.lastSyncPortUpdated);
      portNote.textContent = t("syncPortReboot");
    }

    const hotAllBtn = $("usb-hot-reload-all-btn");
    if (hotAllBtn) hotAllBtn.disabled = st.busy || !canWrite;

    const uploadBtn = $("usb-files-upload-btn");
    if (uploadBtn) uploadBtn.disabled = st.busy || !canWrite;

    renderTabs();
    renderError();
    renderPoolsAndHot();
    renderFilesTable();
    updateDockButton();
  }

  function handleTransportError(err) {
    if (st.conn && st.conn.transport && st.conn.transport.tainted) {
      void disconnectCamera(true);
    }
    return formatConnectError(err);
  }

  async function refreshStatus() {
    if (!st.conn || st.busy) return;
    st.busy = true;
    st.lastError = "";
    renderAll();
    try {
      const status = await st.conn.fdbg.status();
      st.conn.status = status;
      if (status.devMode) {
        if (st.tab === "pools") {
          const [pools, cave, hotPlugins] = await Promise.all([
            st.conn.fdbg.poolStat(),
            st.conn.fdbg.caveStat().catch(() => null),
            st.conn.fdbg.hotList()
          ]);
          st.pools = pools;
          st.cave = cave;
          st.hotPlugins = hotPlugins;
        } else if (st.tab === "files" && status.cardMounted) {
          st.dirEntries = await st.conn.fdbg.listDir(st.curDir);
        }
      }
    } catch (err) {
      st.lastError = formatConnectError(err);
    } finally {
      st.busy = false;
      renderAll();
    }
  }

  async function connectCamera() {
    if (!WebUsb || !WebUsb.isWebUsbSupported()) {
      st.lastError = t("unsupported");
      renderAll();
      return;
    }
    st.busy = true;
    st.lastError = "";
    st.lastSyncCount = 0;
    st.lastSyncPortUpdated = false;
    renderAll();
    try {
      const conn = await WebUsb.requestAndConnect({ timeoutMs: 15000 });
      st.conn = conn;
      toast(t("connectedToast")(conn.deviceInfo.model, conn.hello.firmware), "ok");
      if (conn.status.devMode) {
        st.pools = await conn.fdbg.poolStat().catch(() => null);
        st.cave = await conn.fdbg.caveStat().catch(() => null);
        st.hotPlugins = await conn.fdbg.hotList().catch(() => []);
        if (conn.status.cardMounted) {
          st.dirEntries = await conn.fdbg.listDir(st.curDir).catch(() => []);
        }
      }
    } catch (err) {
      if (err && err.name === "NotFoundError") {
        // User canceled device picker
        st.lastError = "";
      } else {
        st.lastError = formatConnectError(err);
        toast(String(err.message || err), "err");
      }
    } finally {
      st.busy = false;
      renderAll();
    }
  }

  async function disconnectCamera(silent) {
    const conn = st.conn;
    st.conn = null;
    st.pools = null;
    st.cave = null;
    st.hotPlugins = [];
    st.dirEntries = [];
    st.hotMsg = "";
    st.lastSyncCount = 0;
    st.lastSyncPortUpdated = false;
    setProgress(0, "");
    renderAll();
    if (conn) {
      await conn.transport.close().catch(() => {});
      if (!silent) toast(t("disconnectedToast"), "ok");
    }
  }

  async function loadPoolsTab() {
    if (!st.conn || !st.conn.status.devMode || st.busy) return;
    st.busy = true;
    st.lastError = "";
    renderAll();
    try {
      const [pools, cave, hotPlugins] = await Promise.all([
        st.conn.fdbg.poolStat(),
        st.conn.fdbg.caveStat().catch(() => null),
        st.conn.fdbg.hotList()
      ]);
      st.pools = pools;
      st.cave = cave;
      st.hotPlugins = hotPlugins;
    } catch (err) {
      st.lastError = formatConnectError(err);
    } finally {
      st.busy = false;
      renderAll();
    }
  }

  async function loadDir(subdir) {
    if (st.busy) return;
    st.curDir = String(subdir || "");
    if (!st.conn || !st.conn.status.devMode || !st.conn.status.cardMounted) {
      renderAll();
      return;
    }
    st.busy = true;
    st.lastError = "";
    renderAll();
    try {
      st.dirEntries = await st.conn.fdbg.listDir(st.curDir);
    } catch (err) {
      st.lastError = formatConnectError(err);
      st.dirEntries = [];
    } finally {
      st.busy = false;
      renderAll();
    }
  }

  async function runHotReload(target) {
    if (!st.conn || !st.conn.status.devMode) return;
    st.busy = true;
    st.lastError = "";
    renderAll();
    try {
      const res = await st.conn.fdbg.hotReload(target || "", 20000);
      st.hotMsg = t("hotResultMsg")(res);
      toast(st.hotMsg, res.result === "UPDATED" || res.result === "NO_CHANGE" ? "ok" : "err");
      const [pools, cave, hotPlugins] = await Promise.all([
        st.conn.fdbg.poolStat().catch(() => st.pools),
        st.conn.fdbg.caveStat().catch(() => st.cave),
        st.conn.fdbg.hotList().catch(() => st.hotPlugins)
      ]);
      st.pools = pools;
      st.cave = cave;
      st.hotPlugins = hotPlugins;
    } catch (err) {
      st.lastError = formatConnectError(err);
      toast(st.lastError, "err");
    } finally {
      st.busy = false;
      renderAll();
    }
  }

  async function runHotUnload(target) {
    if (!st.conn || !st.conn.status.devMode) return;
    if (!window.confirm(t("hotUnloadConfirm")(target))) return;
    st.busy = true;
    st.lastError = "";
    renderAll();
    try {
      const res = await st.conn.fdbg.hotUnload(target, 20000);
      st.hotMsg = t("hotResultMsg")(res);
      toast(st.hotMsg, res.result === "UPDATED" || res.result === "NO_CHANGE" ? "ok" : "err");
      const [pools, cave, hotPlugins] = await Promise.all([
        st.conn.fdbg.poolStat().catch(() => st.pools),
        st.conn.fdbg.caveStat().catch(() => st.cave),
        st.conn.fdbg.hotList().catch(() => st.hotPlugins)
      ]);
      st.pools = pools;
      st.cave = cave;
      st.hotPlugins = hotPlugins;
    } catch (err) {
      st.lastError = formatConnectError(err);
      toast(st.lastError, "err");
    } finally {
      st.busy = false;
      renderAll();
    }
  }

  async function syncSelectedPackage() {
    if (!st.conn) {
      const panel = $("usb-panel");
      if (panel && panel.scrollIntoView) panel.scrollIntoView({ behavior: "smooth", block: "start" });
      return;
    }
    if (!st.conn.status.devMode) {
      st.lastError = t("syncNeedDev");
      renderAll();
      return;
    }
    const c = customizer();
    if (!c || !c.buildCardArtifacts) return;

    let built;
    try {
      built = c.buildCardArtifacts();
    } catch (err) {
      st.lastError = String((err && err.message) || err || t("syncNoBoot"));
      toast(st.lastError, "err");
      renderAll();
      return;
    }

    const uploads = [];
    for (const f of built.files) {
      if (f.isDir) continue;
      const rel = f.rel.replace(/^FENESTRA\//i, "");
      if (rel.toUpperCase() === "BOOT.BIN") continue; // protected by FDBG
      uploads.push({ remote: rel, data: f.data });
    }
    if (!uploads.length) {
      st.lastError = t("syncNoBoot");
      renderAll();
      return;
    }

    st.tab = "sync";
    st.busy = true;
    st.lastError = "";
    st.lastSyncPortUpdated = false;
    st.lastSyncCount = 0;
    renderAll();

    const totalBytes = uploads.reduce((sum, u) => sum + u.data.length, 0);
    let sentBefore = 0;
    let portUpdated = false;
    const t0 = Date.now();
    try {
      const prune = Boolean($("usb-sync-prune") && $("usb-sync-prune").checked);
      if (prune) {
        const keepUpper = new Set(built.mods.map((m) => m.file.toUpperCase()));
        const existing = await st.conn.fdbg.listDir("PLUGINS").catch(() => []);
        for (const e of existing) {
          if (!e.isDir && /\.WLM$/i.test(e.name) && !keepUpper.has(e.name.toUpperCase())) {
            await st.conn.fdbg.deleteFile(`PLUGINS/${e.name}`);
          }
        }
      }

      for (let i = 0; i < uploads.length; i++) {
        const u = uploads[i];
        if (u.remote.toUpperCase().startsWith("PORTS/")) portUpdated = true;
        await st.conn.fdbg.writeFile(u.remote, u.data, (done, sz) => {
          const overall = totalBytes > 0 ? ((sentBefore + done) * 100 / totalBytes) : 100;
          setProgress(overall, `[${i + 1}/${uploads.length}] ${u.remote} (${fmtBytes(done)} / ${fmtBytes(sz)})`);
        });
        sentBefore += u.data.length;
      }
      if (!built.bootpkg) {
        await st.conn.fdbg.deleteFile("BOOTPKG.BIN").catch(() => {});
      }

      const elapsedSec = Math.max(0.001, (Date.now() - t0) / 1000);
      const kbps = (totalBytes / 1024 / elapsedSec).toFixed(1);
      st.lastSyncCount = uploads.length;
      st.lastSyncPortUpdated = portUpdated;
      const doneMsg = t("syncDone")(uploads.length, kbps);
      setProgress(100, doneMsg);
      toast(doneMsg, "ok");
    } catch (err) {
      st.lastError = handleTransportError(err);
      setProgress(0, "");
      toast(st.lastError, "err");
    } finally {
      st.busy = false;
      renderAll();
    }
  }

  async function downloadRemoteFile(remote) {
    if (!st.conn || !remote) return;
    st.busy = true;
    st.lastError = "";
    renderAll();
    try {
      const res = await st.conn.fdbg.readFile(remote, (done) => {
        setProgress(50, `${remote} (${fmtBytes(done)})`);
      });
      const name = remote.split("/").pop() || "download.bin";
      const blob = new Blob([res.data], { type: "application/octet-stream" });
      const url = URL.createObjectURL(blob);
      const a = document.createElement("a");
      a.href = url;
      a.download = name;
      document.body.appendChild(a);
      a.click();
      a.remove();
      setTimeout(() => URL.revokeObjectURL(url), 4000);
      setProgress(100, `${name} (${fmtBytes(res.data.length)}, CRC-32 ${res.crc32})`);
    } catch (err) {
      st.lastError = formatConnectError(err);
      setProgress(0, "");
    } finally {
      st.busy = false;
      renderAll();
    }
  }

  async function deleteRemoteFile(remote) {
    if (!st.conn || !remote) return;
    if (!window.confirm(t("filesDeleteConfirm")(remote))) return;
    st.busy = true;
    st.lastError = "";
    renderAll();
    try {
      await st.conn.fdbg.deleteFile(remote);
      toast(t("filesDeleted")(remote), "ok");
      st.dirEntries = await st.conn.fdbg.listDir(st.curDir);
    } catch (err) {
      st.lastError = formatConnectError(err);
    } finally {
      st.busy = false;
      renderAll();
    }
  }

  async function uploadFilesToDir(fileList) {
    if (!st.conn || !st.conn.status.devMode || st.busy || !fileList || !fileList.length) return;
    if (String(st.curDir || "").toUpperCase() === "PORTS" || String(st.curDir || "").toUpperCase().startsWith("PORTS/")) {
      st.lastError = st.lang === "zh"
        ? "安全保护：禁止在文件管理器直接覆盖 PORTS/，请使用「同步当前卡包」。"
        : "Safety: direct uploads into PORTS/ are disabled. Use Sync Package instead.";
      toast(st.lastError, "err");
      renderAll();
      return;
    }
    st.busy = true;
    st.lastError = "";
    renderAll();
    try {
      for (const f of Array.from(fileList)) {
        const remote = st.curDir ? `${st.curDir}/${f.name}` : f.name;
        const data = new Uint8Array(await f.arrayBuffer());
        const res = await st.conn.fdbg.writeFile(remote, data, (done, sz) => {
          setProgress(sz > 0 ? (done * 100 / sz) : 100, `${remote} (${fmtBytes(done)} / ${fmtBytes(sz)})`);
        });
        toast(t("filesUploaded")(remote, res.crc32), "ok");
      }
      st.dirEntries = await st.conn.fdbg.listDir(st.curDir);
    } catch (err) {
      st.lastError = formatConnectError(err);
      setProgress(0, "");
      toast(st.lastError, "err");
    } finally {
      st.busy = false;
      renderAll();
    }
  }

  function wire() {
    const connectBtn = $("usb-connect-btn");
    const refreshBtn = $("usb-refresh-btn");
    const disconnectBtn = $("usb-disconnect-btn");
    if (connectBtn) connectBtn.addEventListener("click", connectCamera);
    if (refreshBtn) refreshBtn.addEventListener("click", refreshStatus);
    if (disconnectBtn) disconnectBtn.addEventListener("click", () => disconnectCamera(false));

    const copyMacBtn = $("usb-copy-mac-btn");
    if (copyMacBtn) {
      copyMacBtn.addEventListener("click", async () => {
        try {
          await navigator.clipboard.writeText("killall -9 ptpcamerad");
          toast(t("copiedCmd"), "ok");
        } catch (_e) {
          toast("killall -9 ptpcamerad", "ok");
        }
      });
    }

    document.querySelectorAll("[data-usb-tab]").forEach((btn) => {
      btn.addEventListener("click", () => {
        if (st.busy) return;
        st.tab = btn.getAttribute("data-usb-tab") || "sync";
        renderTabs();
        if (st.tab === "pools") loadPoolsTab();
        if (st.tab === "files") loadDir(st.curDir);
      });
    });

    const syncBtn = $("usb-sync-start-btn");
    if (syncBtn) syncBtn.addEventListener("click", syncSelectedPackage);
    const dockSyncBtn = $("usb-sync-dock-btn");
    if (dockSyncBtn) dockSyncBtn.addEventListener("click", syncSelectedPackage);
    const postReloadBtn = $("usb-sync-reload-btn");
    if (postReloadBtn) postReloadBtn.addEventListener("click", () => runHotReload(""));

    const hotAllBtn = $("usb-hot-reload-all-btn");
    if (hotAllBtn) hotAllBtn.addEventListener("click", () => runHotReload(""));

    const filesRefreshBtn = $("usb-files-refresh-btn");
    if (filesRefreshBtn) filesRefreshBtn.addEventListener("click", () => loadDir(st.curDir));

    const uploadBtn = $("usb-files-upload-btn");
    const uploadInput = $("usb-files-upload-input");
    if (uploadBtn && uploadInput) {
      uploadBtn.addEventListener("click", () => uploadInput.click());
      uploadInput.addEventListener("change", (e) => {
        uploadFilesToDir(e.target.files);
        e.target.value = "";
      });
    }

    const drop = $("usb-files-drop");
    if (drop) {
      drop.addEventListener("dragover", (e) => { e.preventDefault(); drop.classList.add("dragover"); });
      drop.addEventListener("dragleave", () => drop.classList.remove("dragover"));
      drop.addEventListener("drop", (e) => {
        e.preventDefault();
        drop.classList.remove("dragover");
        if (e.dataTransfer && e.dataTransfer.files && e.dataTransfer.files.length) {
          uploadFilesToDir(e.dataTransfer.files);
        }
      });
    }

    if (typeof navigator !== "undefined" && navigator.usb && typeof navigator.usb.addEventListener === "function") {
      navigator.usb.addEventListener("disconnect", (ev) => {
        if (st.conn && ev && ev.device === st.conn.device) {
          disconnectCamera(true);
          toast(t("disconnectedToast"), "err");
        }
      });
    }
  }

  function setLang(lang) {
    st.lang = lang === "en" ? "en" : "zh";
    renderAll();
  }

  async function uploadNamedFile(dir, filename, bytes, opts) {
    if (!st.conn || !st.conn.status.devMode || st.busy || !filename || !bytes) {
      return null;
    }
    st.busy = true;
    st.lastError = "";
    renderAll();
    const remote = dir ? `${dir}/${filename}` : filename;
    try {
      const res = await st.conn.fdbg.writeFile(remote, bytes, (done, sz) => {
        setProgress(sz > 0 ? (done * 100 / sz) : 100, `${remote} (${fmtBytes(done)} / ${fmtBytes(sz)})`);
      });
      if (!opts || !opts.silent) toast(t("filesUploaded")(remote, res.crc32), "ok");
      if (st.tab === "files" && st.curDir === (dir || "")) {
        st.dirEntries = await st.conn.fdbg.listDir(st.curDir);
      }
      return { remote, crc32: res.crc32 };
    } catch (err) {
      st.lastError = handleTransportError(err);
      setProgress(0, "");
      if (!opts || !opts.silent) toast(st.lastError, "err");
      return null;
    } finally {
      st.busy = false;
      renderAll();
    }
  }

  window.Z502CameraUsb = {
    setLang,
    isConnected: () => Boolean(st.conn),
    canUpload: () => Boolean(st.conn && st.conn.status && st.conn.status.devMode && !st.busy),
    uploadNamedFile,
    syncSelectedPackage
  };

  if (customizer() && customizer().getLang) {
    st.lang = customizer().getLang();
  }
  wire();
  renderAll();
})();
