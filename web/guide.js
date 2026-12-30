/* Bilingual Installation & Asset Placement Guide for Z50II Fenestra Web Customizer.
 * Verified against docs/INSTALL-zh.md and BCLWC/z502-plugins READMEs.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
(function (root) {
  "use strict";

  const RECIPES_TEMPLATE = [
    "mode = fast",
    "live_view = on",
    "",
    "[Classic Chrome]",
    "base = CLASSIC.CUB",
    "",
    "[Soft Portrait]",
    "base = PRONEG.CUB",
    "style = WARM.CUB",
    "style_strength = 40",
    "highlight = -1",
    "shadow = -2",
  ].join("\n") + "\n";

  const CARD_TREE_ZH = [
    "SD卡根目录/",
    "└── FENESTRA/",
    "    ├── BOOT.BIN              Core 核心运行时（升级必覆盖）",
    "    ├── BOOTPKG.BIN           FXBPKG02 按需加载单包（内置静态菜单目录，关闭的插件占 0 B 内存）",
    "    ├── PORTS/P_824B1C.BIN    Z50II C 1.03 平台层（升级必覆盖）",
    "    ├── PLUGINS/*.WLM         已选插件独立副本（删除 BOOTPKG.BIN 时回退读此目录）",
    "    ├── SND/                  自定义快门声 .WAV + 录像提示音 RECSTART.WAV / RECSTOP.WAV",
    "    ├── LUTS/                 3D 色彩 LUT：RECIPES.TXT + ASCII 命名 .cube / .cub",
    "    ├── AI_MODELS/            对焦 AI 模型：Z8M1 (.BIN) 或裸 PCNNP 文件",
    "    ├── THEMES/               菜单背景：BLUE.FTH / EMBER.FTH / JADE.FTH",
    "    ├── RECSTART.WAV          （兼容旧版根目录路径，推荐放入 SND/RECSTART.WAV）",
    "    ├── RECSTOP.WAV           （兼容旧版根目录路径，推荐放入 SND/RECSTOP.WAV）",
    "    └── *.CFG                 各插件自动保存的配置（升级时保留，删掉即重置）",
  ].join("\n");

  const CARD_TREE_EN = [
    "SD Card Root/",
    "└── FENESTRA/",
    "    ├── BOOT.BIN              Core runtime (overwrite when upgrading)",
    "    ├── BOOTPKG.BIN           FXBPKG02 on-demand bundle (static menu catalog, 0 B RAM for disabled plugins)",
    "    ├── PORTS/P_824B1C.BIN    Z50II C 1.03 platform port (overwrite when upgrading)",
    "    ├── PLUGINS/*.WLM         Loose copies of selected plugins (fallback without BOOTPKG.BIN)",
    "    ├── SND/                  Custom shutter .WAVs + optional RECSTART.WAV / RECSTOP.WAV",
    "    ├── LUTS/                 3D LUTs: RECIPES.TXT + ASCII-named .cube / .cub files",
    "    ├── AI_MODELS/            AF AI models: Z8M1 (.BIN) or raw PCNNP drop-in files",
    "    ├── THEMES/               Menu backgrounds: BLUE.FTH / EMBER.FTH / JADE.FTH",
    "    ├── RECSTART.WAV          (Legacy root fallback; SND/RECSTART.WAV is preferred)",
    "    ├── RECSTOP.WAV           (Legacy root fallback; SND/RECSTOP.WAV is preferred)",
    "    └── *.CFG                 Saved plugin settings (keep on upgrade; delete to reset)",
  ].join("\n");

  const TABS = [
    { id: "install", zh: "完整安装与自救", en: "Install & Recovery" },
    { id: "layout",  zh: "SD 卡目录总览", en: "SD Card Layout" },
    { id: "audio",   zh: "快门声 & 录像提示音", en: "Shutter & Rec Beep" },
    { id: "lut",     zh: "3D LUT 命名与格式", en: "3D LUT Rules" },
    { id: "models",  zh: "对焦模型 & 界面主题", en: "AF Models & Themes" },
  ];

  function renderInstall(lang) {
    if (lang === "en") {
      return `
        <div class="guide-callout guide-callout-warn">
          <strong>Critical Safety Notice:</strong> Only for <strong>Nikon Z50II firmware C 1.03</strong>. When flashing <code>z502-c103-loader.zplugin</code> in AnyZCam ZFlashKit, always click <strong>Install</strong> — <strong>never click Flash</strong>. Keep battery above 50% and back up your SD card first.
        </div>
        <div class="guide-grid">
          <div class="guide-card">
            <h3>Prerequisites</h3>
            <ul class="guide-list">
              <li>Camera: <strong>Nikon Z50II</strong> running firmware <strong>C 1.03</strong> (Menu → Setup → Firmware version).</li>
              <li>Battery: <strong>&gt; 50%</strong> charged. Do not power off or remove the card while flashing.</li>
              <li>SD / SDXC Card: both <strong>FAT32</strong> and <strong>exFAT</strong> work for boot and <code>.CFG</code> persistence (back up and format in-camera once if new).</li>
              <li>ZFlashKit boot card: <strong>MBR</strong> partition table required for <code>SAPPLED.BIN</code> service boot.</li>
            </ul>
          </div>
          <div class="guide-card">
            <h3>Step 1: Flash Loader (One-Time Only)</h3>
            <ol class="guide-list">
              <li>Download the latest <code>z502-c103-loader.zplugin</code> from the top banner and <a href="https://anyz.cam" target="_blank" rel="noopener noreferrer">AnyZCam ZFlashKit</a>.</li>
              <li>Prepare the card with <code>SAPPLED.BIN</code>, boot into service mode, and connect via USB.</li>
              <li>In ZFlashKit, click <strong>Install</strong> (never Flash) and select <code>z502-c103-loader.zplugin</code>.</li>
              <li>After completion, unplug USB, power off, remove/reinsert battery, and boot normally. Daily plugin updates <strong>do not</strong> need re-flashing Loader.</li>
            </ol>
          </div>
          <div class="guide-card">
            <h3>Step 2: Copy FENESTRA/ Card Files</h3>
            <ol class="guide-list">
              <li>Select your desired plugins above and download the custom <code>.zip</code> (or click <strong>Write to SD Card</strong>).</li>
              <li>Copy the <code>FENESTRA/</code> folder to the root of your SD card.</li>
              <li>When upgrading, overwrite <code>BOOT.BIN</code>, <code>PORTS/P_824B1C.BIN</code>, <code>BOOTPKG.BIN</code>, and <code>PLUGINS/</code> together. Keep your existing <code>.CFG</code>, <code>SND/</code>, <code>LUTS/</code>, <code>AI_MODELS/</code>, and <code>THEMES/</code>.</li>
              <li>Always <strong>safely eject</strong> the SD card before removing it. If you manually delete a <code>.WLM</code>, also delete or regenerate <code>BOOTPKG.BIN</code>.</li>
            </ol>
          </div>
          <div class="guide-card">
            <h3>Step 3: Enable &amp; Recovery / Revert</h3>
            <ol class="guide-list">
              <li>Insert the card, power on, and open <strong>Setup Menu → Fenestra</strong> (at the top).</li>
              <li>Select <strong>Enable</strong> (shows <code>Next On</code>), power off normally, then power back on. Plugins load automatically in parallel.</li>
              <li><strong>Temporary stock boot:</strong> remove the SD card or rename <code>FENESTRA/</code>.</li>
              <li><strong>Reset a plugin:</strong> delete its <code>FENESTRA/*.CFG</code> file (e.g. <code>SHUTTR.CFG</code>).</li>
              <li><strong>Remove Loader completely:</strong> enter ZFlashKit service mode and click <strong>Revert</strong>.</li>
            </ol>
          </div>
        </div>
      `;
    }
    return `
      <div class="guide-callout guide-callout-warn">
        <strong>重要安全提示：</strong>仅支持 <strong>Nikon Z50II 固件 C 1.03</strong>（严禁其他机型/版本）。用 AnyZCam ZFlashKit 刷入 <code>z502-c103-loader.zplugin</code> 时，务必点击 <strong>Install（安装插件）</strong>——<strong>切勿点击 Flash！</strong>操作前请先备份 SD 卡资料并保持电池电量 &gt; 50%。
      </div>
      <div class="guide-grid">
        <div class="guide-card">
          <h3>准备条件</h3>
          <ul class="guide-list">
            <li>相机：<strong>Nikon Z50II</strong>，固件必须为 <strong>C 1.03</strong>（<code>菜单 → 设定 → 固件版本</code> 核对）。</li>
            <li>电池：建议电量 <strong>&gt; 50%</strong>，刷写期间切勿关机、拔电池或拔卡。</li>
            <li>SD / SDXC 卡：<strong>FAT32 与 exFAT 均已支持</strong>启动和 <code>.CFG</code> 持久化（建议先备份并在机内格式化一次）。</li>
            <li>ZFlashKit 引导卡：需为 <strong>MBR 分区</strong>以便启动 <code>SAPPLED.BIN</code> 服务模式。</li>
          </ul>
        </div>
        <div class="guide-card">
          <h3>第 1 步：刷入一次性 Loader（仅首次需要）</h3>
          <ol class="guide-list">
            <li>下载页面顶部的 <code>z502-c103-loader.zplugin</code> 以及 <a href="https://anyz.cam" target="_blank" rel="noopener noreferrer">AnyZCam ZFlashKit</a>。</li>
            <li>在 ZFlashKit 中准备带 <code>SAPPLED.BIN</code> 的引导卡，插卡进入服务模式并连接 USB。</li>
            <li>在 ZFlashKit 中点击 <strong>「Install（安装插件）」</strong>（<strong>切勿点 Flash</strong>），选中 <code>z502-c103-loader.zplugin</code>。</li>
            <li>刷写完成后拔线、关机、抠电池重装正常开机。以后日常更新插件/卡包<strong>无需重刷 Loader</strong>。</li>
          </ol>
        </div>
        <div class="guide-card">
          <h3>第 2 步：拷贝 FENESTRA/ 卡文件</h3>
          <ol class="guide-list">
            <li>在本页勾选需要的插件，点击生成并下载 <code>.zip</code>（或直接点击「直接写入 SD 卡」）。</li>
            <li>将 <code>FENESTRA</code> 文件夹拷贝到 SD 卡根目录。</li>
            <li>从旧版升级时，务必<strong>同时覆盖</strong> <code>BOOT.BIN</code>、<code>PORTS/P_824B1C.BIN</code>、<code>BOOTPKG.BIN</code> 和 <code>PLUGINS/</code>；原有的 <code>.CFG</code>、<code>SND/</code>、<code>LUTS/</code>、<code>AI_MODELS/</code>、<code>THEMES/</code> 均可保留。</li>
            <li>拷完后务必<strong>安全推出 SD 卡</strong>再拔出。若手动删掉了单个 <code>PLUGINS/*.WLM</code>，须同时删除或用本页重新生成 <code>BOOTPKG.BIN</code>。</li>
          </ol>
        </div>
        <div class="guide-card">
          <h3>第 3 步：机内启用、还原原厂与自救</h3>
          <ol class="guide-list">
            <li>插卡开机，进入 <strong>设定菜单</strong> 顶部的 <strong>Fenestra（扩展功能）</strong>。</li>
            <li>选择 <strong>Enable / 启用</strong>（显示 <code>Next On</code>），正常关机再开机即可并行加载全部已选插件。</li>
            <li><strong>临时恢复原厂：</strong>拔掉 SD 卡，或把卡根目录的 <code>FENESTRA</code> 文件夹改名。</li>
            <li><strong>重置单个插件：</strong>删掉 <code>FENESTRA/</code> 下对应的 <code>.CFG</code>（如 <code>SHUTTR.CFG</code>、<code>COLORLUT.CFG</code>）。</li>
            <li><strong>彻底卸载 Loader：</strong>重新进入 ZFlashKit 服务模式，点击 <strong>Revert（还原）</strong>。</li>
          </ol>
        </div>
      </div>
    `;
  }

  function renderLayout(lang) {
    if (lang === "en") {
      return `
        <div class="guide-code-wrap">
          <div class="guide-code-head">
            <span>Exact SD Card Directory Structure</span>
          </div>
          <pre class="guide-pre">${CARD_TREE_EN}</pre>
        </div>
        <div class="guide-grid">
          <div class="guide-card">
            <h3>Overwrite When Upgrading</h3>
            <ul class="guide-list">
              <li><code>FENESTRA/BOOT.BIN</code></li>
              <li><code>FENESTRA/PORTS/P_824B1C.BIN</code></li>
              <li><code>FENESTRA/BOOTPKG.BIN</code> (rebuilt with your chosen plugins)</li>
              <li><code>FENESTRA/PLUGINS/*.WLM</code></li>
            </ul>
          </div>
          <div class="guide-card">
            <h3>Safe to Keep on Upgrade</h3>
            <ul class="guide-list">
              <li><code>FENESTRA/*.CFG</code> (your saved per-plugin settings)</li>
              <li><code>FENESTRA/SND/</code> (custom shutter WAV files)</li>
              <li><code>FENESTRA/LUTS/</code> (<code>RECIPES.TXT</code> + <code>.cube</code> / <code>.cub</code>)</li>
              <li><code>FENESTRA/AI_MODELS/</code> &amp; <code>FENESTRA/THEMES/</code></li>
              <li><code>FENESTRA/RECSTART.WAV</code> &amp; <code>FENESTRA/RECSTOP.WAV</code></li>
            </ul>
          </div>
        </div>
      `;
    }
    return `
      <div class="guide-code-wrap">
        <div class="guide-code-head">
          <span>SD 卡完整目录结构（拷入 SD 卡根目录）</span>
        </div>
        <pre class="guide-pre">${CARD_TREE_ZH}</pre>
      </div>
      <div class="guide-grid">
        <div class="guide-card">
          <h3>升级版本时：务必覆盖</h3>
          <ul class="guide-list">
            <li><code>FENESTRA/BOOT.BIN</code>（Core 核心运行时）</li>
            <li><code>FENESTRA/PORTS/P_824B1C.BIN</code>（Z50II C 1.03 平台层）</li>
            <li><code>FENESTRA/BOOTPKG.BIN</code>（单包加速镜像，本页可一键重算）</li>
            <li><code>FENESTRA/PLUGINS/*.WLM</code>（插件文件）</li>
          </ul>
        </div>
        <div class="guide-card">
          <h3>升级版本时：可放心保留</h3>
          <ul class="guide-list">
            <li><code>FENESTRA/*.CFG</code>（已保存的插件偏好设置）</li>
            <li><code>FENESTRA/SND/</code>（自定义快门声 WAV）</li>
            <li><code>FENESTRA/LUTS/</code>（<code>RECIPES.TXT</code> 与 <code>.cube</code> / <code>.cub</code>）</li>
            <li><code>FENESTRA/AI_MODELS/</code> 与 <code>FENESTRA/THEMES/</code></li>
            <li><code>FENESTRA/RECSTART.WAV</code> 与 <code>FENESTRA/RECSTOP.WAV</code></li>
          </ul>
        </div>
      </div>
    `;
  }

  function renderAudio(lang) {
    if (lang === "en") {
      return `
        <div class="guide-callout">
          <strong>Unified Audio Folder:</strong> Both custom shutter sounds and custom recording beeps now read from <code>FENESTRA/SND/</code> (recording beeps also keep backward compatibility with <code>FENESTRA/RECSTART.WAV</code> and <code>FENESTRA/RECSTOP.WAV</code> in the root).
        </div>
        <div class="guide-grid">
          <div class="guide-card">
            <h3>Custom Shutter Sound (<code>SHUTTR.WLM</code> v0.4.0+)</h3>
            <ul class="guide-list">
              <li><strong>Folder:</strong> <code>FENESTRA/SND/</code> (also compatible with <code>FENESTRA/SHUTTER_SOUND/</code>).</li>
              <li><strong>Naming:</strong> Any ASCII English/digit/punctuation/space <code>.WAV</code> name (e.g. <code>LEICA_M11.WAV</code>). <strong>No Chinese/non-ASCII filenames</strong>. No <code>PLAYLIST.TXT</code> needed and no need to rename to <code>SHUT1..8.WAV</code>.</li>
              <li><strong>Auto-scan:</strong> Scans alphabetically on boot, up to <strong>60 sounds</strong> (paginated past 10), automatically ignoring macOS <code>._*</code> files.</li>
              <li><strong>Format:</strong> 8/16/24/32-bit PCM, 32-bit IEEE Float, or <code>WAVE_FORMAT_EXTENSIBLE</code>; mono or stereo; 8–192 kHz (auto-resampled to 48 kHz stereo in-camera).</li>
              <li><strong>Menu:</strong> <code>Fenestra → Photo → Custom Shutter Sound</code> (volume 1–5 + preview) and independent <code>E-Shutter Sound</code> (keeps sound in Silent Mode). Settings save by filename hash in <code>FENESTRA/SHUTTR.CFG</code>.</li>
            </ul>
          </div>
          <div class="guide-card">
            <h3>Video Rec Start / Stop Beep (<code>RECBEEP.WLM</code> v0.2.0+)</h3>
            <ul class="guide-list">
              <li><strong>Folder:</strong> Preferred <code>FENESTRA/SND/</code> (backward-compatible fallback to <code>FENESTRA/</code> root).</li>
              <li><strong>Fixed filenames:</strong> Start beep <code>FENESTRA/SND/RECSTART.WAV</code> (or <code>FENESTRA/RECSTART.WAV</code>), stop beep <code>FENESTRA/SND/RECSTOP.WAV</code> (or <code>FENESTRA/RECSTOP.WAV</code>).</li>
              <li><strong>Format:</strong> 8-bit or 16-bit PCM <code>.WAV</code>, mono or stereo, 8–96 kHz, trimmed to max 1.024 s (<code>196,608 B</code>). Missing or invalid files fall back safely to the built-in chime.</li>
              <li><strong>Menu:</strong> <code>Fenestra → Video → Recording Beep</code> (choose Mode, Tone = Custom WAV, Volume 1–5, Preview). Settings save in <code>FENESTRA/RECBEEP.CFG</code>.</li>
            </ul>
          </div>
        </div>
      `;
    }
    return `
      <div class="guide-callout">
        <strong>统一音频目录：</strong>自定义快门声与录像启停提示音均推荐放入 <code>FENESTRA/SND/</code>（录像提示音同时兼容旧版根目录 <code>FENESTRA/RECSTART.WAV</code> 与 <code>FENESTRA/RECSTOP.WAV</code>），且已采用流式读取，不额外占用 192 KiB 插件常驻内存。
      </div>
      <div class="guide-grid">
        <div class="guide-card">
          <h3>自定义快门声（<code>SHUTTR.WLM</code> v0.4.0+）</h3>
          <ul class="guide-list">
            <li><strong>存放目录：</strong><code>FENESTRA/SND/</code>（同时兼容 <code>FENESTRA/SHUTTER_SOUND/</code>）。</li>
            <li><strong>命名规则：</strong><strong>任意英文/数字/常见标点与空格的 <code>.WAV</code></strong>（如 <code>LEICA_M11.WAV</code>、<code>Z9_SHUTTER.WAV</code>）；<strong>不支持中文文件名</strong>。<strong>无需 <code>PLAYLIST.TXT</code>，也不用改名为 <code>SHUT1..8.WAV</code></strong>。</li>
            <li><strong>自动扫描：</strong>开机自动按字母排序，最多支持 <strong>60 个声音</strong>（超过 10 项自动分页），自动忽略 macOS <code>._*</code> 隐藏文件。</li>
            <li><strong>音频规格：</strong>支持 8/16/24/32-bit PCM、32-bit IEEE Float 及 <code>WAVE_FORMAT_EXTENSIBLE</code>；单声道或立体声；8–192 kHz（机内自动重采样为 48 kHz 立体声）。</li>
            <li><strong>机内菜单：</strong><code>Fenestra → 照片 → 自定义快门声</code>（1–5 级音量与试听）及独立开关 <code>电子快门声音</code>（静音模式下也发声）；偏好按文件名哈希保存在 <code>FENESTRA/SHUTTR.CFG</code>，增删其他文件不串位。</li>
          </ul>
        </div>
        <div class="guide-card">
          <h3>录像启停提示音（<code>RECBEEP.WLM</code> v0.2.0+）</h3>
          <ul class="guide-list">
            <li><strong>存放目录：</strong>优先读取 <code>FENESTRA/SND/</code>（未找到时自动回退兼容 <code>FENESTRA/</code> 根目录）。</li>
            <li><strong>固定文件名：</strong>开始音 <code>FENESTRA/SND/RECSTART.WAV</code>（兼容 <code>FENESTRA/RECSTART.WAV</code>），停止音 <code>FENESTRA/SND/RECSTOP.WAV</code>（兼容 <code>FENESTRA/RECSTOP.WAV</code>）。</li>
            <li><strong>音频规格：</strong>8-bit 或 16-bit PCM <code>.WAV</code>，单声道或立体声，8–96 kHz，最长截取 1.024 秒（<code>196,608 B</code>）。缺失或格式无效时，该槽位自动回退内置经典提示音。</li>
            <li><strong>机内菜单：</strong><code>Fenestra → 视频 → 录像提示音</code>（模式 / 音色选「自定义 (WAV)」/ 1–5 级音量 / 试听），偏好保存在 <code>FENESTRA/RECBEEP.CFG</code>。</li>
          </ul>
        </div>
      </div>
    `;
  }

  function renderLut(lang) {
    const isEn = lang === "en";
    const paramRows = isEn
      ? `
        <tr><td><code>base</code>, <code>style</code></td><td>filename</td><td>Apply <code>base</code> first, then layer <code>style</code> (ASCII only, max 58 chars, no subfolder)</td></tr>
        <tr><td><code>base_strength</code>, <code>style_strength</code></td><td>0–100</td><td>Blend strength (default 100)</td></tr>
        <tr><td><code>highlight</code></td><td>-4 to 4</td><td>Positive brightens highlights, negative softens</td></tr>
        <tr><td><code>shadow</code></td><td>-4 to 4</td><td>Positive deepens shadows, negative lifts</td></tr>
        <tr><td><code>saturation</code></td><td>-4 to 4</td><td>Global saturation adjustment</td></tr>
        <tr><td><code>wb_ab</code></td><td>-9 to 9</td><td>Positive shifts amber, negative shifts blue</td></tr>
        <tr><td><code>wb_gm</code></td><td>-9 to 9</td><td>Positive shifts green, negative shifts magenta</td></tr>
        <tr><td><code>chrome</code>, <code>chrome_blue</code></td><td>0–2</td><td>Deepen vivid colors (latter targets blues only)</td></tr>
        <tr><td><code>mode</code> (top global)</td><td><code>fast</code> | <code>exact</code></td><td>Default photo mode before manual menu selection</td></tr>
        <tr><td><code>live_view</code> (top global)</td><td><code>on</code> | <code>off</code></td><td>Default live-view preview state</td></tr>
      `
      : `
        <tr><td><code>base</code>、<code>style</code></td><td>文件名</td><td>先套用 <code>base</code>，再叠加 <code>style</code>（仅 ASCII，最长 58 字符，不能带子目录）</td></tr>
        <tr><td><code>base_strength</code>、<code>style_strength</code></td><td>0–100</td><td>各自强度（默认 100）</td></tr>
        <tr><td><code>highlight</code></td><td>-4 至 4</td><td>正数高光更亮，负数更柔和</td></tr>
        <tr><td><code>shadow</code></td><td>-4 至 4</td><td>正数阴影更深，负数提亮</td></tr>
        <tr><td><code>saturation</code></td><td>-4 至 4</td><td>饱和度调节</td></tr>
        <tr><td><code>wb_ab</code></td><td>-9 至 9</td><td>正数偏琥珀，负数偏蓝</td></tr>
        <tr><td><code>wb_gm</code></td><td>-9 至 9</td><td>正数偏绿，负数偏洋红</td></tr>
        <tr><td><code>chrome</code>、<code>chrome_blue</code></td><td>0–2</td><td>压暗鲜艳颜色；后者仅作用于蓝色</td></tr>
        <tr><td><code>mode</code>（顶部全局）</td><td><code>fast</code> | <code>exact</code></td><td>首次默认模式（菜单改过后以菜单记忆为准）</td></tr>
        <tr><td><code>live_view</code>（顶部全局）</td><td><code>on</code> | <code>off</code></td><td>默认取景预览开关</td></tr>
      `;

    if (isEn) {
      return `
        <div class="guide-grid">
          <div class="guide-card">
            <h3>Directory &amp; Naming Rules</h3>
            <ul class="guide-list">
              <li><strong>Folder:</strong> <code>FENESTRA/LUTS/</code> — must contain both your <code>.cube</code> (or <code>.cub</code>) files and a <strong><code>RECIPES.TXT</code></strong> manifest.</li>
              <li><strong><code>.cube</code> filenames:</strong> <strong>ASCII characters only</strong>, max <strong>58 chars</strong>, <strong>no subfolders</strong> (e.g. <code>CLASSIC.CUB</code> or <code>ClassicChrome.cube</code>).</li>
              <li><strong><code>RECIPES.TXT</code>:</strong> <strong>UTF-8</strong> text, up to <strong>32 recipes</strong>. Lines starting with <code>#</code> are comments; each recipe starts with <code>[Name]</code>.</li>
              <li><strong>i-Menu row tip:</strong> Press <code>i</code> then Up to switch LUTs directly. That row only renders English/digits/symbols — non-ASCII recipe names appear as <code>LUT 1</code>, <code>LUT 2</code>…, so English names are recommended.</li>
            </ul>
          </div>
          <div class="guide-card">
            <h3>.cube Format &amp; Mode Notes</h3>
            <ul class="guide-list">
              <li><strong>Format:</strong> 3D <code>.cube</code> LUT, size <strong>2–65</strong> (sizes &gt; 33 are auto-reduced to 33), input domain <strong>0–1</strong>.</li>
              <li><strong>Use sRGB look LUTs only</strong> — do <strong>not</strong> use Log / N-Log conversion LUTs.</li>
              <li><strong>Scope:</strong> Applies to SOOC <strong>JPEG only</strong> (NEF raw, HEIF, and video stay untouched). Pair with <code>Standard</code> Picture Control or enable <code>Neutral base</code>.</li>
              <li><strong><code>fast</code> vs <code>exact</code>:</strong> <code>fast</code> (default) uses camera color hardware with zero burst penalty; <code>exact</code> computes per-pixel on CPU for highest color accuracy (C15/C30 bursts auto-switch to hardware). Settings save in <code>FENESTRA/COLORLUT.CFG</code>.</li>
            </ul>
          </div>
        </div>
        <div class="guide-code-wrap">
          <div class="guide-code-head">
            <span>RECIPES.TXT Template (UTF-8, save inside FENESTRA/LUTS/)</span>
            <button class="btn btn-ghost btn-sm" id="copy-recipes-btn" type="button">Copy Template</button>
          </div>
          <pre class="guide-pre">${RECIPES_TEMPLATE.trim()}</pre>
        </div>
        <div class="guide-table-wrap">
          <table class="guide-table">
            <thead><tr><th>Key</th><th>Range</th><th>Description</th></tr></thead>
            <tbody>${paramRows}</tbody>
          </table>
        </div>
      `;
    }
    return `
      <div class="guide-grid">
        <div class="guide-card">
          <h3>目录与命名规则</h3>
          <ul class="guide-list">
            <li><strong>存放目录：</strong><code>FENESTRA/LUTS/</code>，目录内必须同时放入 <strong><code>.cube</code>（或 <code>.cub</code>）文件</strong> 和一份 <strong><code>RECIPES.TXT</code></strong> 清单。</li>
            <li><strong><code>.cube</code> 文件名：</strong><strong>仅允许 ASCII 英文/数字/符号</strong>，最长 <strong>58 个字符</strong>，<strong>不能带子文件夹路径</strong>（全部平铺放在 <code>FENESTRA/LUTS/</code> 下，例如 <code>CLASSIC.CUB</code> 或 <code>ClassicChrome.cube</code>）。</li>
            <li><strong><code>RECIPES.TXT</code>：</strong>必须是 <strong>UTF-8 编码</strong>，最多 <strong>32 个配方</strong>，<code>#</code> 开头为注释，每个配方用 <code>[配方名称]</code> 开头。</li>
            <li><strong>i 菜单第三排提示：</strong>拍照时按 <code>i</code> 键再按「上」可进入第三排 <code>LUT</code> 快速切换。该排仅支持英文、数字和常用符号；中文配方名会自动显示为 <code>LUT 1</code>、<code>LUT 2</code>…，建议配方名优先用英文。</li>
          </ul>
        </div>
        <div class="guide-card">
          <h3>.cube 格式要求与模式对比</h3>
          <ul class="guide-list">
            <li><strong>格式要求：</strong>仅支持 <strong>3D <code>.cube</code> LUT</strong>，网格尺寸 <strong>2–65 格</strong>（34 格以上机内自动缩成 33 格），输入范围 <strong>0–1</strong>。</li>
            <li><strong>输入色彩空间：</strong>必须使用面向普通 <strong>sRGB 直出画面</strong>的风格 LUT，<strong>不要使用 Log / N-Log 还原 LUT</strong>。</li>
            <li><strong>生效范围：</strong>仅处理直出 <strong>JPEG</strong>（不影响 NEF 原始数据、HEIF 或视频）。建议搭配相机 <code>Standard</code>，或在插件里打开 <code>固定自然校准 (Neutral base)</code>。</li>
            <li><strong><code>fast</code> 与 <code>exact</code>：</strong><code>fast</code>（默认）走机身色彩硬件，不影响连拍；<code>exact</code> 由 CPU 逐像素计算，色准最高（C15/C30 高速连拍自动切硬件上色）。设置保存在 <code>FENESTRA/COLORLUT.CFG</code>。</li>
          </ul>
        </div>
      </div>
      <div class="guide-code-wrap">
        <div class="guide-code-head">
          <span>RECIPES.TXT 示例模板（UTF-8 编码，保存在 FENESTRA/LUTS/ 内）</span>
          <button class="btn btn-ghost btn-sm" id="copy-recipes-btn" type="button">复制模板</button>
        </div>
        <pre class="guide-pre">${RECIPES_TEMPLATE.trim()}</pre>
      </div>
      <div class="guide-table-wrap">
        <table class="guide-table">
          <thead><tr><th>参数</th><th>范围</th><th>说明</th></tr></thead>
          <tbody>${paramRows}</tbody>
        </table>
      </div>
    `;
  }

  function renderModels(lang) {
    if (lang === "en") {
      return `
        <div class="guide-grid">
          <div class="guide-card">
            <h3>AF AI Models (<code>AFMODEL.WLM</code> v0.2.0+)</h3>
            <ul class="guide-list">
              <li><strong>Folder:</strong> <code>FENESTRA/AI_MODELS/</code> (also compatible with root <code>AI_MODELS/</code>).</li>
              <li><strong>Supported formats:</strong> EXPEED 7 compatible <strong><code>Z8M1</code> (<code>.BIN</code>)</strong> or raw <strong><code>PCNNP</code></strong> drop-in model files.</li>
              <li><strong>Naming &amp; auto-classification:</strong> Use ASCII English/digit filenames (no Chinese; macOS <code>._*</code> files are auto-ignored). <strong>No fixed filename per slot is required</strong> — the plugin runs 7 hardware checks and auto-maps files by exact <code>(hoff, plen)</code> signature to 5 slots: <strong>Bird (744)</strong>, <strong>Animal (740)</strong>, <strong>Airplane (754)</strong>, <strong>People (700)</strong>, and <strong>Vehicle (750)</strong>.</li>
              <li><strong>Hot-reload:</strong> Copy new models into <code>FENESTRA/AI_MODELS/</code>, open <code>Fenestra → Focus</code>, and tap <strong>Refresh</strong> on any slot to switch immediately (saved in <code>FENESTRA/AFMODEL.CFG</code>, stock ROM untouched).</li>
              <li><strong>Compliance:</strong> No factory or third-party AI model weights are bundled. Supply your own legally obtained compatible models.</li>
            </ul>
          </div>
          <div class="guide-card">
            <h3>UI Accent Themes &amp; Backgrounds (<code>UITHEME.WLM</code> v0.2.0+)</h3>
            <ul class="guide-list">
              <li><strong>Folder:</strong> <code>FENESTRA/THEMES/</code>.</li>
              <li><strong>Background fixed filenames:</strong> Blue Hour <code>BLUE.FTH</code>, Ember <code>EMBER.FTH</code>, Jade <code>JADE.FTH</code>.</li>
              <li><strong>FTH 01 format:</strong> Strictly <code>1,036,832 B</code> — 32-byte header (<code>Z50THM01</code> + 720×480 + RGB length + CRC-32) followed by raw top-down RGB888 pixels.</li>
              <li><strong>Accent colors (no files needed):</strong> 7 built-in high-contrast palettes (Stock / Glacier / Mint / Coral / Violet / Titanium / Amber) directly in <code>Fenestra → System → Accent Color</code>. Press <strong>OK</strong> to apply; saved in <code>FENESTRA/UITHEME.CFG</code>.</li>
            </ul>
          </div>
        </div>
      `;
    }
    return `
      <div class="guide-grid">
        <div class="guide-card">
          <h3>对焦 AI 模型热切换（<code>AFMODEL.WLM</code> v0.2.0+）</h3>
          <ul class="guide-list">
            <li><strong>存放目录：</strong><code>FENESTRA/AI_MODELS/</code>（同时兼容卡根目录 <code>AI_MODELS/</code>）。</li>
            <li><strong>支持格式：</strong>兼容 EXPEED 7 的 <strong><code>Z8M1</code>（<code>.BIN</code>）</strong> 或裸 <strong><code>PCNNP</code></strong> drop-in 模型文件。</li>
            <li><strong>命名与自动归类：</strong>文件名建议使用英文/数字（不含中文，自动忽略 macOS <code>._*</code> 隐藏文件）。<strong>无需按槽位固定文件名</strong>，插件会执行 7 重硬件校验并按精确 <code>(hoff, plen)</code> 特征自动归入 5 个独立主体槽位：<strong>鸟类 (744)</strong>、<strong>动物 (740)</strong>、<strong>飞机 (754)</strong>、<strong>人物 (700)</strong>、<strong>车辆 (750)</strong>。</li>
            <li><strong>热更新用法：</strong>将新模型拷进 <code>FENESTRA/AI_MODELS/</code>，进入 <code>Fenestra → 对焦</code>，点击对应槽位的 <strong>刷新卡内模型 / Refresh</strong> 即可热切换，无需重刷或重编插件（配置保存在 <code>FENESTRA/AFMODEL.CFG</code>，绝不改动原厂 ROM）。</li>
            <li><strong>合规说明：</strong>本网站与发行包<strong>不包含任何原厂或第三方 AI 模型权重</strong>，请自行合法准备兼容模型文件。</li>
          </ul>
        </div>
        <div class="guide-card">
          <h3>机身界面配色与菜单背景（<code>UITHEME.WLM</code> v0.2.0+）</h3>
          <ul class="guide-list">
            <li><strong>存放目录：</strong><code>FENESTRA/THEMES/</code>。</li>
            <li><strong>菜单背景固定文件名：</strong>蓝色 <code>BLUE.FTH</code>、红色 <code>EMBER.FTH</code>、绿色 <code>JADE.FTH</code>。</li>
            <li><strong>FTH 01 格式：</strong>文件大小严格为 <code>1,036,832 B</code>（32 字节 <code>Z50THM01</code> 文件头 + 720×480 自上而下无填充 RGB888 裸像素）。</li>
            <li><strong>全局配色（无需外部文件）：</strong>内置 7 套高对比配色（Stock / Glacier / Mint / Coral / Violet / Titanium / Amber），直接在 <code>Fenestra → 系统 → 全局配色</code> 选择并按 <strong>OK</strong> 确认生效，配置保存在 <code>FENESTRA/UITHEME.CFG</code>。</li>
          </ul>
        </div>
      </div>
    `;
  }

  function renderTabHtml(tabId, lang) {
    const l = lang === "en" ? "en" : "zh";
    switch (tabId) {
      case "layout": return renderLayout(l);
      case "audio":  return renderAudio(l);
      case "lut":    return renderLut(l);
      case "models": return renderModels(l);
      case "install":
      default:       return renderInstall(l);
    }
  }

  const api = {
    TABS: TABS,
    RECIPES_TEMPLATE: RECIPES_TEMPLATE,
    renderTabHtml: renderTabHtml,
  };

  if (typeof module !== "undefined" && module.exports) {
    module.exports = api;
  } else {
    root.Z502InstallGuide = api;
  }
})(typeof globalThis !== "undefined" ? globalThis : this);
