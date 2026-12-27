# Z50II Fenestra 安装与使用教程（v1.0.0-beta.1）

> [!WARNING]
> 这是**测试版**。会修改相机 NOR 中的一小段引导代码（约 8 KiB），存在风险。只支持 **Nikon Z50II 固件 C 1.03**，其他机型和固件版本请勿使用。本项目与尼康无关，后果自负。

## 一、准备

| 项目 | 说明 |
| --- | --- |
| 相机 | Nikon Z50II，固件 **C 1.03**（菜单 → 设定 → 固件版本 查看） |
| 存储卡 | SD 卡，**建议在相机里格式化一次**（FAT32 或 exFAT 都可以启动） |
| 电池 | 电量充足，刷写过程中不要关机或拔电池 |
| 下载 | 本 Release 的 `z502-fenestra-v1.0.0-beta.1-card.zip` 和 `z502-c103-loader.zplugin` |

## 二、刷入 Loader（只需一次）

Loader 是一个约 8 KiB 的引导补丁，开机时从 SD 卡加载 `FENESTRA/BOOT.BIN`。卡上没有 `FENESTRA` 时相机按原厂方式运行。

1. 使用 `z502-c103-loader.zplugin` 按 SAPLUGIN 补丁工具的流程刷入（与 [Z502-Patch](https://github.com/BCLWC/Z502-Patch) 的 `.zplugin` 用法相同）。
2. 刷完后正常开机，确认相机功能正常。

`z502-c103-loader.zplugin` SHA-256：
`444af46e907f0a68c99a151e78c26fb71a44cb4917ce79c3b3e48f3cde2da383`

## 三、拷贝卡文件

1. 解压 `z502-fenestra-v1.0.0-beta.1-card.zip`。
2. 把里面的 `FENESTRA` 文件夹整个拷到 SD 卡**根目录**，结构如下：

```text
SD卡根目录/
└── FENESTRA/
    ├── BOOT.BIN            Core（共享运行时）
    ├── PORTS/P_824B1C.BIN  Z50II C1.03 平台层
    ├── PLUGINS/*.WLM       功能插件（不想要的可以删）
    ├── SND/                放自定义快门声 WAV
    └── LUTS/               放 .cube 和 RECIPES.TXT
```

3. Mac 用户拷完后请在访达里**推出**再拔卡，避免生成残缺文件。

## 四、首次启用

1. 插卡开机，进入 **菜单 → 设定菜单**，顶部会出现 **Fenestra（扩展功能）**。
2. 进入后选 **Enable / 启用**，显示 `Next On` 后重启相机。
3. 再次开机后插件会自动加载，在 Fenestra 的各分类（照片 / 视频 / 拍摄辅助 / 系统）里就能看到功能。

## 五、插件说明

| 文件 | 菜单位置 | 功能 |
| --- | --- | --- |
| `SHUTTR.WLM` | 照片 → 自定义快门声 / 电子快门声音 | 用 SD 卡里的 WAV 替换快门声，1–5 档音量；「电子快门声音」开启后在静音模式下也发声（类 Z8） |
| `HUDDEMO.WLM` | 拍摄辅助 → HUD demo | 取景安全框 + 中心十字 |
| `COLORLUT.WLM` | 照片 → Color LUT | 直出 JPEG 套 3D LUT 配方，可选取景预览（作者 @JackyHii） |
| `GRID.WLM` | 拍摄辅助 → Unlock grids | 解锁更多构图线 |
| `HILIGHT.WLM` | 照片 → Highlight trim | 高光重点测光额外微调 |
| `ORIENT.WLM` | 视频 → Video orientation | 设置视频显示方向（竖拍等） |
| `LANGUAGE.WLM` | 系统 → Unlock languages | 放行语言列表 |
| `BATTERY.WLM` | 系统 → Battery | 显示电量百分比 |
| `MEMORY.WLM` | 系统 → Pool / max | 查看可用内存（调试用） |

### 自定义快门声

把 16-bit PCM WAV 放到 `FENESTRA/SND/`，命名为 `SHUT1.WAV` … `SHUT8.WAV`；或在同目录写 `PLAYLIST.TXT`，每行一个文件名（最多 8 个）。

### Color LUT

把 `.cube` 和 `RECIPES.TXT` 放进 `FENESTRA/LUTS/`，菜单里先选 `Load list` 再选配方。写法见 [color_lut README](https://github.com/BCLWC/z502-plugins/blob/main/plugins/color_lut/README.md)。

## 六、已知问题（beta.1）

- **设置暂不能保存**：在 exFAT 卡上，插件写 `.CFG` 时尼康原厂文件系统会拒绝「截断写入」，只留下 0 字节文件，所以每次开机插件需要重新选择。已定位原因，下个版本修复。
- **录像提示音（RECBEEP）暂未包含**：真机上不出声，修好后再加入。
- **Color LUT 与菜单偶发卡顿**：已在 Port 层加 DMA 对齐与菜单双缓冲修复，仍请留意反馈。
- 物理相机验证范围：启动、菜单、自定义快门声、电子快门声音已实测；其余功能为宿主 / QEMU 验证。

## 七、出问题怎么办

- **开机后看不到具体功能、只剩菜单**：通常是上次死机或拔电池触发了安全模式。进入 Fenestra 重新选 **Enable** 即可；或在电脑上删除卡里的 `FENESTRA/B_824B1C.FLG`。
- **想暂时恢复原厂**：拔掉卡，或把卡里的 `FENESTRA` 文件夹改名。Loader 找不到 `BOOT.BIN` 时完全按原厂运行。
- **某个插件有问题**：删掉 `FENESTRA/PLUGINS/` 里对应的 `.WLM`。
- **清空插件设置**：删掉 `FENESTRA/` 下对应的 `.CFG` 文件。

反馈请在 [Issues](https://github.com/BCLWC/z502-fenestra/issues) 里附上：相机固件版本、卡的容量与格式、操作步骤、卡里 `FENESTRA/` 的文件列表。
