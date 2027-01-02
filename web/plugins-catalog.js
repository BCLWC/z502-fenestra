/* Curated catalog and presets for Nikon Z50II C 1.03 Fenestra plugins.
 * Unknown .WLM modules found in future releases are automatically accepted by app.js.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
(function (root) {
  "use strict";

  const CATEGORIES = [
    { id: "all",    zh: "全部功能", en: "All" },
    { id: "photo",  zh: "照片",     en: "Photo" },
    { id: "video",  zh: "视频",     en: "Video" },
    { id: "assist", zh: "拍摄辅助", en: "Assist" },
    { id: "system", zh: "系统",     en: "System" }
  ];

  // status: "verified" (hardware tested), "tested" (host/QEMU + cfg tested), "experimental" (caution)
  const PLUGINS = [
    {
      id: "shuttr",
      name: "shutter",
      category: "photo",
      status: "verified",
      recommended: true,
      titleZh: "自定义快门声 & 静音电子快门音",
      titleEn: "Custom Shutter Sound & Silent E-Shutter",
      descZh: "用 SD 卡里的 WAV 音频替换电子快门声（支持 1–5 档音量），并可在静音模式下保留电子快门提示音（类 Z8 体验）。",
      descEn: "Replace shutter sound with WAV files from FENESTRA/SND/ (volume 1–5) and optionally enable Z8-style electronic shutter sound in Silent Mode.",
      cfg: "SHUTTR.CFG",
      assetDir: "SND",
      assetExt: ".wav",
      assetHintZh: "将 16-bit PCM WAV 放到 FENESTRA/SND/（如 SHUT1.WAV 或任意英文名）",
      assetHintEn: "Place 16-bit PCM WAV files in FENESTRA/SND/"
    },
    {
      id: "precap",
      name: "precapture",
      category: "photo",
      status: "verified",
      recommended: true,
      titleZh: "RAW 预拍摄 & 预拍时长扩展（C15 / C30）",
      titleEn: "RAW Pre-Release & Extended Pre-Burst (C15 / C30)",
      descZh: "在 C15 / C30 高速预拍下录制 14-bit 高效率 RAW NEF（修复混入 JPG），并支持独立 2x / Max 预拍时长扩展（最高 45–60 张，RAW 关闭时对 JPG 同样生效）。",
      descEn: "Capture 14-bit HE TicoRAW NEF in C15/C30 pre-release modes (zero JPG bleed) plus independent 2x / Max pre-burst duration (up to 45–60 frames; also extends stock JPG when RAW is off).",
      cfg: "PRECAP.CFG"
    },
    {
      id: "h265rate",
      name: "h265_rate",
      category: "video",
      status: "tested",
      recommended: true,
      titleZh: "H.265 录像码率调节",
      titleEn: "H.265 Video Bitrate Scaling",
      descZh: "双向调节 H.265 10-bit / N-Log 录像码率（支持 50%–200% 及最高 400 Mbps 上限），提升高动态画面细节或省卡。",
      descEn: "Scale H.265 10-bit / N-Log video bitrate from 50% up to 200% (up to 400 Mbps cap).",
      cfg: "H265RATE.CFG"
    },
    {
      id: "grid",
      name: "grid",
      category: "assist",
      status: "tested",
      recommended: true,
      titleZh: "解锁更多构图网格",
      titleEn: "Unlock Framing Grids",
      descZh: "解锁照片与视频模式下的额外构图参考线选项，关闭后立即恢复原厂菜单。",
      descEn: "Unlock additional photo and video framing grid overlays; fully reversible when switched off.",
      cfg: "GRID.CFG"
    },
    {
      id: "hilight",
      name: "highlight",
      category: "photo",
      status: "tested",
      recommended: true,
      titleZh: "高光重点测光微调",
      titleEn: "Highlight-Weighted Metering Trim",
      descZh: "仅在使用高光重点测光时叠加额外曝光微调（最高额外 ±2 EV），不影响其他测光模式。",
      descEn: "Apply extra exposure trim specifically during highlight-weighted metering without altering other metering modes.",
      cfg: "HILIGHT.CFG"
    },
    {
      id: "orient",
      name: "orientation",
      category: "video",
      status: "tested",
      recommended: true,
      titleZh: "视频竖拍方向标记",
      titleEn: "Video Orientation Metadata",
      descZh: "为新录制的视频写入 90°/180°/自动显示方向标记（tkhd 旋转矩阵），方便竖拍导入剪辑软件直接竖屏显示。",
      descEn: "Write 90 CW / 90 CCW / 180 / Auto tkhd display rotation flags into newly recorded videos.",
      cfg: "ORIENT.CFG"
    },
    {
      id: "battery",
      name: "battery",
      category: "system",
      status: "tested",
      recommended: true,
      titleZh: "电池精确电量与电源状态",
      titleEn: "Battery Percentage & Power Info",
      descZh: "在系统菜单实时查看精确剩余电量百分比与外接供电状态（只读查询，不改机身电源阈值）。",
      descEn: "Read exact battery percentage and external power state in real time (read-only).",
      cfg: "BATTERY.CFG"
    },
    {
      id: "shutrcnt",
      name: "shutter_count",
      category: "system",
      status: "tested",
      recommended: true,
      titleZh: "快门次数实时查询（总/机）",
      titleEn: "Shutter Release Count (Total / Mech)",
      descZh: "在系统菜单实时读取总快门次数（EXIF 0x00A7 同源）与机械快门次数，每 2 秒自动更新，零固件 Hook、零额外内存。",
      descEn: "Read live total (EXIF 0x00A7) and mechanical shutter release counts in the System menu with zero firmware hooks.",
      cfg: "SHUTRCNT.CFG"
    },
    {
      id: "photofx",
      name: "photofx",
      category: "photo",
      status: "verified",
      recommended: false,
      titleZh: "照片特效 PhotoFX（Zf 颗粒/黑柔 HDF/日期）",
      titleEn: "PhotoFX (Zf Film Grain / Black Mist & HDF / Date)",
      descZh: "机内直出 JPEG 后期特效 v0.4.0：真尼康 Zf 银盐扭曲环面颗粒（3 大小 × 6 强度）、EL1 加速 16×16 黑柔/HDF 高光柔焦、姿态感知 RTC 石英日期水印，支持相册回放全屏/缩略图实时可见效果。",
      descEn: "In-camera JPEG finishing v0.4.0: Nikon Zf twisted-torus silver-halide grain (3 sizes x 6 levels), EL1-accelerated 16x16 Black Mist / HDF highlight diffusion, posture-aware RTC quartz date stamp, with full-screen & thumbnail playback preview.",
      cfg: "PHOTOFX.CFG"
    },
    {
      id: "isoauto",
      name: "iso_double",
      category: "photo",
      status: "tested",
      recommended: true,
      titleZh: "双击 ISO 切换自动 ISO",
      titleEn: "Double-Press ISO for Auto ISO",
      descZh: "在拍摄取景界面快速双击机身 ISO 按键，一键开关自动 ISO（支持照片 P/S/A/M 与视频 M 档；长按或配合拨盘保持原厂逻辑）。",
      descEn: "Quickly double-press the body ISO button on the shooting screen to toggle Auto ISO on/off (Photo P/S/A/M and Movie M; holding ISO + dial stays stock).",
      cfg: "ISOAUTO.CFG"
    },
    {
      id: "uitheme",
      name: "ui_theme",
      category: "system",
      status: "tested",
      recommended: false,
      titleZh: "机身界面配色主题",
      titleEn: "Camera UI Accent Theme",
      descZh: "切换相机原生菜单强调色主题（支持 Blue Hour / Ember / Jade 及自定义 .FTH 主题文件）。",
      descEn: "Switch camera UI accent themes (Blue Hour, Ember, Jade, or custom .FTH files in FENESTRA/THEMES/).",
      cfg: "UITHEME.CFG",
      assetDir: "THEMES",
      assetExt: ".fth",
      assetHintZh: "可选：将自定义 .FTH 主题文件放到 FENESTRA/THEMES/",
      assetHintEn: "Optional: place custom .FTH theme files in FENESTRA/THEMES/"
    },
    {
      id: "gyro",
      name: "gyro",
      category: "video",
      status: "experimental",
      recommended: false,
      titleZh: "200Hz 陀螺仪数据嵌入（Gyroflow）",
      titleEn: "200Hz Gyro Metadata (Gyroflow)",
      descZh: "录制视频时向 MOV/MP4 嵌入 200Hz 机身陀螺仪轨迹，便于后期导入 Gyroflow 做无裁切/低裁切防抖。",
      descEn: "Embed 200Hz camera gyro telemetry into MOV/MP4 recordings for Gyroflow post-stabilization.",
      cfg: "GYRO.CFG",
      cautionZh: "新功能（实验性）：建议先试拍短片验证 Gyroflow 同步效果。",
      cautionEn: "Experimental: test with short clips first to confirm Gyroflow sync."
    },
    {
      id: "facedpad",
      name: "face_dpad",
      category: "assist",
      status: "experimental",
      recommended: false,
      titleZh: "方向键四向选人脸（自动区域 AF）",
      titleEn: "4-Way D-Pad Face Select (Auto-area AF)",
      descZh: "仅在自动区域 AF 下接管上/下/左/右方向键按屏幕方位切选人脸并粘住追踪，按 OK 解除锁定恢复自动；单点/宽区域/3D 挪框零冲突。",
      descEn: "In Auto-area AF only, use Up/Down/Left/Right on the multi-selector to jump to the nearest face in that direction and keep it locked; press OK to unlock. Single-point, Wide-area, and 3D-tracking are untouched.",
      cfg: "FACEDPAD.CFG",
      cautionZh: "新功能（实验性）：仅在自动区域 AF 检测到 ≥2 张主体时生效，建议实拍验证多张人脸切换手感。",
      cautionEn: "Experimental: active in Auto-area AF when >=2 subjects are detected; test multi-face switching in real shooting."
    },
    {
      id: "spaf",
      name: "spaf",
      category: "assist",
      status: "tested",
      recommended: false,
      titleZh: "单点 AF 主体识别",
      titleEn: "Single-Point AF Subject Detection",
      descZh: "在单点 AF 下开启眼部/人脸/主体识别，支持 1×1 捕获 / 3×3 保持迟滞与双框共存显示；精点 AF、动态区域 AF 与触控追踪保持原厂行为。",
      descEn: "Enable eye/face/subject detection inside Single-point AF with 1x1 acquire / 3x3 retain hysteresis and dual-box display. Pinpoint AF, Dynamic-area AF, and touch-tracking remain stock.",
      cfg: "SPAF.CFG"
    },
    {
      id: "lensinfo",
      name: "lens_info",
      category: "assist",
      status: "tested",
      recommended: true,
      titleZh: "焦距与对焦距离 HUD",
      titleEn: "Focal Length & Focus Distance HUD",
      descZh: "在实时取景屏幕与 EVF 叠加显示当前焦距（可选 35mm 等效）与对焦距离（米/英尺/INF），零固件 Hook，菜单与纯净取景自动隐藏。",
      descEn: "Show live focal length (optional 35mm equivalent) and focus distance (m/ft/INF) on LCD and EVF with zero extra firmware hooks.",
      cfg: "LENSINFO.CFG"
    },
    {
      id: "afmodel",
      name: "af_models",
      category: "assist",
      status: "tested",
      recommended: false,
      titleZh: "对焦模型热切换（需自备模型）",
      titleEn: "AF Model Hot-Swap (BYO Model)",
      descZh: "从 FENESTRA/AI_MODELS/ 热切换用户自有对焦识别模型（如鸟类模型）；本工具不含任何原厂模型权重。",
      descEn: "Hot-swap user-supplied AF subject models from FENESTRA/AI_MODELS/. No Nikon model weights are included.",
      assetDir: "AI_MODELS",
      assetExt: "",
      assetHintZh: "需用户自行准备合法模型文件并放入 FENESTRA/AI_MODELS/",
      assetHintEn: "Requires user-supplied model files placed in FENESTRA/AI_MODELS/"
    },
    {
      id: "huddemo",
      name: "hud_demo",
      category: "assist",
      status: "tested",
      recommended: false,
      titleZh: "取景 HUD 叠加层",
      titleEn: "Live-View HUD Overlay",
      descZh: "在取景画面上叠加显示取景安全框与中心十字参考标记。",
      descEn: "Draw a framing safe-box and center crosshair overlay on live view.",
      cfg: "HUDDEMO.CFG"
    },
    {
      id: "language",
      name: "language",
      category: "system",
      status: "tested",
      recommended: false,
      titleZh: "解锁机身多国语言",
      titleEn: "Unlock Camera Languages",
      descZh: "临时放行机身语言选择列表，关闭后撤销放行；适合日版/锁语言机身按需切换。",
      descEn: "Unlock all camera menu languages for the current session without modifying NVM.",
      cfg: "LANG.CFG"
    },
    {
      id: "colorlut",
      name: "color_lut",
      category: "photo",
      status: "experimental",
      recommended: false,
      titleZh: "3D Color LUT 直出与取景预览",
      titleEn: "3D Color LUT & Live Preview",
      descZh: "在机内加载 .cube 3D LUT 色彩配方直出 JPEG 并支持实时取景预览与 i 菜单快捷入口。",
      descEn: "Apply .cube 3D LUT color recipes to in-camera JPEG output with live-view preview and i-menu integration.",
      cfg: "COLORLUT.CFG",
      assetDir: "LUTS",
      assetExt: ".cube",
      assetHintZh: "将标准 3D .cube LUT 文件放到 FENESTRA/LUTS/",
      assetHintEn: "Place standard 3D .cube LUT files in FENESTRA/LUTS/",
      cautionZh: "实验性：部分测试版本在真机存在偶发卡死排查项，日常重要拍摄请谨慎勾选。",
      cautionEn: "Experimental: freeze troubleshooting may still be in progress on real hardware; use with caution."
    },
    {
      id: "recbeep",
      name: "rec_beep",
      category: "video",
      status: "tested",
      recommended: false,
      titleZh: "录像启停提示音",
      titleEn: "Video Recording Beep",
      descZh: "开始/停止录像时播放内置或自定义 WAV 提示音（优先读取 FENESTRA/SND/RECSTART.WAV 与 RECSTOP.WAV，兼容根目录）。",
      descEn: "Play built-in chimes or custom WAV prompts when recording starts/stops (reads FENESTRA/SND/RECSTART.WAV & RECSTOP.WAV, root fallback).",
      cfg: "RECBEEP.CFG",
      assetDir: "SND",
      assetExt: ".wav"
    },
    {
      id: "memory",
      name: "memory",
      category: "system",
      status: "tested",
      recommended: false,
      titleZh: "内存池监控（开发者/调试）",
      titleEn: "Memory Pool Monitor (Debug)",
      descZh: "查询当前可用扩展内存总量与最大连续块大小（只读调试工具，普通用户一般无需勾选）。",
      descEn: "Inspect available extension heap and largest contiguous block (read-only developer diagnostic).",
      cfg: "MEMORY.CFG"
    }
  ];

  const PRESETS = [
    {
      id: "recommended",
      zh: "新手推荐",
      en: "Recommended",
      descZh: "日常拍照+视频最稳、最常用的 7 项功能",
      descEn: "7 stable everyday photo & video essentials",
      plugins: ["shuttr", "precap", "h265rate", "grid", "hilight", "orient", "battery"]
    },
    {
      id: "photo",
      zh: "纯照片党",
      en: "Photo Focus",
      descZh: "快门声、RAW 预拍、高光微调、构图线、主题与电量",
      descEn: "Shutter sound, RAW precapture, highlight trim, grids, theme & battery",
      plugins: ["shuttr", "precap", "grid", "hilight", "uitheme", "battery"]
    },
    {
      id: "video",
      zh: "视频创作者",
      en: "Video Creator",
      descZh: "H.265 码率、竖拍方向、陀螺仪防抖、构图线与电量",
      descEn: "H.265 bitrate, orientation, Gyroflow telemetry, grids & battery",
      plugins: ["h265rate", "orient", "gyro", "grid", "battery"]
    },
    {
      id: "minimal",
      zh: "极简极速",
      en: "Minimal",
      descZh: "只装最核心 3 项，冷启动最快、菜单最干净",
      descEn: "Only the 3 core upgrades for the fastest boot and cleanest menu",
      plugins: ["shuttr", "precap", "h265rate"]
    }
  ];

  // Z50II C 1.03 dual-pool & FXBPKG02 on-demand memory model (hardware-measured):
  // - FXBPKG02 (--static-gates --on-demand): disabled plugins use 0 B RAM at boot (~9 KiB directory read only).
  // - Pool 0 (General, 11 MiB): ~6.8 MiB free at idle; 5.70 MiB still free with 5 active plugins (incl. colorlut).
  // - Pool 1 (Heap, 4 MiB): 948.8 KiB free on Z50II hardware -> conservative 384 KiB session borrow with 512 KiB hard floor.
  // - SHUTTR & RECBEEP streamed WAV upload trims ~189 KiB EL0 session RAM each.
  // Gauge shows worst-case concurrent RAM if ALL selected plugins are enabled simultaneously. All values in KiB.
  const MEMORY_BUDGET = {
    poolKb: 11264,          // 11.0 MiB Pool 0 (General)
    pool1BorrowKb: 384,     // +384 KiB conservative Pool 1 (Heap) session borrow (512 KiB safety floor)
    pool1FloorKb: 512,      // 512 KiB hard floor reserved in Pool 1 for Nikon firmware & staging I/O
    reserveKb: 2048,        // 2.0 MiB hard firmware reserve in Pool 0 (PORT_MEMORY_RESERVE)
    onDemandBootKb: 10,     // ~9.1 KiB FXBPKG02 directory prefix read at boot (0 B per disabled plugin)
    recommendedKb: 3584,    // <= 3.5 MiB concurrent active: comfortable zone (green)
    cautionKb: 5120,        // 3.5 - 5.0 MiB concurrent active: tight zone (amber); > 5.0 MiB: red warning
    scaleKb: 6656,          // 6.5 MiB full gauge width
    fallbackSessionKb: 200
  };

  // Measured EL0 session RAM (preview fallback when no .WLM is loaded) and active service heap buffers (KiB).
  const RAM_PROFILES = {
    shuttr:   { sessionKb: 212, serviceKb: 384 }, // streamed WAV upload (44.7 KiB EL0 img) + 2x192 KiB ping-pong on custom WAV
    precap:   { sessionKb: 192, serviceKb: 0 },   // static ledger inside Port
    h265rate: { sessionKb: 188, serviceKb: 0 },
    grid:     { sessionKb: 192, serviceKb: 4 },
    hilight:  { sessionKb: 192, serviceKb: 0 },
    orient:   { sessionKb: 192, serviceKb: 0 },
    battery:  { sessionKb: 192, serviceKb: 0 },
    shutrcnt: { sessionKb: 192, serviceKb: 0 },   // zero-hook read-only DataService counters
    isoauto:  { sessionKb: 192, serviceKb: 0 },   // double-press ISO Auto-ISO toggle
    facedpad: { sessionKb: 192, serviceKb: 0 },   // Auto-area AF 4-way D-pad face selector
    spaf:     { sessionKb: 192, serviceKb: 0 },   // Single-point AF subject detection (static Port state)
    lensinfo: { sessionKb: 192, serviceKb: 0 },   // Focal length & focus distance HUD (zero extra hooks)
    photofx:  { sessionKb: 500, serviceKb: 0 },   // 8-row strip + EL1 Pass 2 accel (Zf 512x256 torus + 16x16 u8 grid + date stamp)
    uitheme:  { sessionKb: 212, serviceKb: 120 }, // 45.2 KiB EL0 image + palette/icon overrides when active
    gyro:     { sessionKb: 188, serviceKb: 24 },  // 512-sample GyroCtx ring buffer
    afmodel:  { sessionKb: 216, serviceKb: 64 },  // model runs in dedicated 19 MiB IPU pool; small staging
    huddemo:  { sessionKb: 188, serviceKb: 64 },  // live-view scene command/layer state
    language: { sessionKb: 192, serviceKb: 0 },
    colorlut: { sessionKb: 820, serviceKb: 450 }, // 636 KiB EL0 image + 33^3 LUT / preview tables
    recbeep:  { sessionKb: 196, serviceKb: 448 }, // streamed WAV upload (30.5 KiB EL0 img) + 64 KiB builtin / +384 KiB custom WAV
    memory:   { sessionKb: 192, serviceKb: 0 }
  };

  // Matches tools/z502_static_catalog.json for browser-side FXBPKG02 + FXMC02 generation.
  const STATIC_MENU_CATALOG = {
    afmodel:  { feature_id: "z502.af_models",    id: "z502_af_models", place: "cat_focus",  order: 10, title_zh: "主体识别模型",     title_en: "AF models",         help_zh: "热切换卡内主体识别模型",                 help_en: "Hot-swap AF models from card" },
    battery:  { feature_id: "z502.battery",      id: "z502_battery",   place: "cat_system", order: 20, title_zh: "电池状态",         title_en: "Battery",           help_zh: "实时读取电源类型与剩余电量",             help_en: "Read power source and available charge" },
    colorlut: { feature_id: "z502.color_lut",    id: "z502_color_lut", place: "cat_photo",  order: 15, title_zh: "色彩 LUT",         title_en: "Color LUT",         help_zh: "直出 JPEG 套用 LUTS/RECIPES.TXT 配方",   help_en: "JPEG photos: recipes of LUTS/RECIPES.TXT" },
    facedpad: { feature_id: "z502.face_dpad",    id: "z502_face_dpad", place: "cat_focus",  order: 20, title_zh: "方向按钮选人脸",   title_en: "D-pad face select", help_zh: "自动区域 AF：四向按钮切人脸，OK 解除锁定", help_en: "Auto-area AF: D-pad picks face, OK unlocks." },
    grid:     { feature_id: "z502.grid",         id: "z502_grid",      place: "cat_assist", order: 10, title_zh: "解锁构图网格",     title_en: "Unlock grids",      help_zh: "解锁照片与视频更多构图网格",             help_en: "Photo and video grids for this session" },
    gyro:     { feature_id: "z502.gyro",         id: "z502_gyro",      place: "cat_video",  order: 26, title_zh: "防震记录 Gyro",    title_en: "Gyroflow gyro",     help_zh: "嵌入200Hz动态数据供Gyroflow",           help_en: "Embed 200Hz gyro into MOV/MP4" },
    h265rate: { feature_id: "z502.h265_rate",    id: "z502_h265_rate", place: "cat_video",  order: 15, title_zh: "H.265 码率",       title_en: "H.265 bitrate",     help_zh: "双向调节 H.265 录像码率",                help_en: "Scale H.265 bitrate (50%-200%)" },
    hilight:  { feature_id: "z502.highlight",    id: "z502_highlight", place: "cat_photo",  order: 10, title_zh: "高光测光微调",     title_en: "Highlight trim",    help_zh: "仅在高光重点测光下增减曝光补偿",         help_en: "Adds EV only in highlight-weighted metering" },
    huddemo:  { feature_id: "z502.huddemo",      id: "z502_huddemo",   place: "cat_assist", order: 20, title_zh: "取景 HUD 叠加",    title_en: "HUD demo",          help_zh: "取景画面叠加显示自定义信息",             help_en: "Frame and crosshair; saved on card" },
    isoauto:  { feature_id: "z502.iso_double",   id: "z502_iso_double",place: "cat_photo",  order: 15, title_zh: "双按 ISO 切换自动",title_en: "Double-press ISO",  help_zh: "拍摄画面连按两次 ISO 快速切换自动 ISO",  help_en: "Double-press ISO button to toggle Auto ISO" },
    language: { feature_id: "z502.language",     id: "z502_language",  place: "cat_system", order: 10, title_zh: "解锁机身语言",     title_en: "Unlock languages",  help_zh: "解锁多国菜单语言，保持当前语言",         help_en: "Keep the current language. Session only" },
    lensinfo: { feature_id: "z502.lens_info",    id: "z502_lens_info", place: "cat_assist", order: 15, title_zh: "焦距与对焦距离",   title_en: "Focal & Distance",  help_zh: "取景画面实时叠加焦距与对焦距离",         help_en: "Live focal length and focus distance HUD" },
    memory:   { feature_id: "z502.memory",       id: "z502_memory",    place: "cat_system", order: 30, title_zh: "内存池状态 (KiB)", title_en: "Pool / max (KiB)",  help_zh: "查看可用内存总量与最大连续空间",         help_en: "Lendable total / largest block" },
    orient:   { feature_id: "z502.orientation",  id: "z502_orientation",place: "cat_video", order: 10, title_zh: "视频方向标记",     title_en: "Video orientation", help_zh: "仅对新录视频生效，关闭使用默认方向",     help_en: "New movies only. Off uses stock matrix" },
    photofx:  { feature_id: "z502.photofx",      id: "z502_photofx",   place: "cat_photo",  order: 95, title_zh: "照片特效 PhotoFX", title_en: "PhotoFX",           help_zh: "噪点质感、柔焦与日期水印",               help_en: "Film grain, mist and date stamp" },
    precap:   { feature_id: "z502.precapture",   id: "z502_precap",    place: "cat_photo",  order: 20, title_zh: "RAW 预拍摄",       title_en: "RAW precapture",    help_zh: "C15/C30 RAW预拍；时长2x/Max对JPG也生效", help_en: "C15/C30 RAW; 2x/Max also extends JPG" },
    recbeep:  { feature_id: "z502.rec_beep",     id: "z502_recbeep",   place: "cat_video",  order: 20, title_zh: "录像提示音",       title_en: "Video rec beep",    help_zh: "内置或自定义WAV提示音",                  help_en: "Rec chimes or RECSTART/STOP.WAV" },
    shuttr:   { feature_id: "z502.shutter",      id: "z502_shutter",   place: "cat_photo",  order: 25, title_zh: "自定义快门声",     title_en: "Shutter sound",     help_zh: "自动扫描 SND 下所有 WAV，关闭恢复默认",  help_en: "Auto-scans SND/*.WAV; volume cycles 1-5" },
    shutrcnt: { feature_id: "z502.shutter_count",id: "z502_shutrcnt",  place:"cat_system",order:25, title_zh: "快门次数 (总/机)", title_en: "Shutter (All/Mech)",help_zh: "实时查看总快门与机械快门次数",           help_en: "Read total and mechanical shutter count" },
    spaf:     { feature_id: "z502.spaf",         id: "z502_spaf",      place: "cat_focus",  order: 25, title_zh: "单点 AF 主体识别", title_en: "Single-pt subject AF", help_zh: "单点 AF 开启主体识别（1x1/3x3 保持与双框）", help_en: "Subject detection in Single-point AF" },
    uitheme:  { feature_id: "z502.ui_theme",     id: "z502_ui_theme",  place: "cat_system", order: 89, title_zh: "界面外观",         title_en: "UI Theme",          help_zh: "配色、背景、字体与拍摄图标",             help_en: "Palette, wallpaper, fonts and icons" }
  };

  const BY_ID = Object.create(null);
  for (const p of PLUGINS) {
    const prof = RAM_PROFILES[p.id] || { sessionKb: MEMORY_BUDGET.fallbackSessionKb, serviceKb: 0 };
    p.defaultSessionKb = prof.sessionKb;
    p.serviceRamKb = prof.serviceKb;
    BY_ID[p.id] = p;
  }

  const api = {
    CATEGORIES: CATEGORIES,
    PLUGINS: PLUGINS,
    PRESETS: PRESETS,
    BY_ID: BY_ID,
    MEMORY_BUDGET: MEMORY_BUDGET,
    STATIC_MENU_CATALOG: STATIC_MENU_CATALOG
  };

  if (typeof module !== "undefined" && module.exports) {
    module.exports = api;
  } else {
    root.Z502PluginCatalog = api;
  }
})(typeof globalThis !== "undefined" ? globalThis : this);
