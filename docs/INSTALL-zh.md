# Z50II Fenestra 安装与使用教程（v1.0.0-beta.4）

> [!WARNING]
> **风险提示与免责声明（请先阅读）**
> - 本软件为**非官方开源测试版（Pre-release）**，**仅支持 Nikon Z50II 固件 C 1.03**，严禁用于其他机型或其他固件版本！
> - 刷入 `z502-loader` 会写入相机 NOR 闪存中的约 8 KiB 引导补丁（一次性）。任何第三方固件刷写均存在设备异常、死机、照片/视频丢失、丧失官方保修甚至变砖的潜在风险。
> - **请勿用于重要商业拍摄、婚礼、新闻等不可重拍任务**；操作前请务必备份 SD 卡全部照片与个人设定，并保证电池电量充足（建议 >50%）。
> - 本项目与尼康公司（Nikon）或 RED 无任何关联，按「现状」提供，**使用即代表您已充分了解风险并自愿承担全部后果**，作者及贡献者不承担任何直接或间接责任。

## 一、准备

| 项目 | 说明 |
| --- | --- |
| 相机 | Nikon Z50II，固件 **C 1.03**（菜单 → 设定 → 固件版本 查看，必须完全一致） |
| 存储卡 | SD / SDXC 卡，**建议先备份数据并在相机内格式化一次**（FAT32 与 exFAT 均已支持启动与配置持久化） |
| 电池 | 电量建议 >50%，刷写 Loader 过程中切勿关机、拔电池或拔卡 |
| 下载 | 本 Release 的 `z502-fenestra-v1.0.0-beta.4-card.zip` 和 `z502-c103-loader.zplugin` |

> 如果你之前已经刷过 `v1.0.0-beta.1` / `beta.2` / `beta.3` 的 `z502-c103-loader.zplugin`，**不需要重刷 Loader**，直接跳到「三、拷贝卡文件」更新卡内文件即可。

## 二、刷入 Loader（仅首次需要，只需一次）

Loader 是一个约 8 KiB 的引导补丁，开机时自动从 SD 卡读取 `FENESTRA/BOOT.BIN`。当 SD 卡里没有 `FENESTRA` 目录（或拔卡）时，相机完全按原厂固件运行。

1. 使用 `z502-c103-loader.zplugin` 按 SAPLUGIN 补丁工具的流程刷入（与 [Z502-Patch](https://github.com/BCLWC/Z502-Patch) 的 `.zplugin` 用法相同）。
2. 刷完后正常开机，确认相机基础拍照/菜单功能正常。

`z502-c103-loader.zplugin` SHA-256：
`444af46e907f0a68c99a151e78c26fb71a44cb4917ce79c3b3e48f3cde2da383`

## 三、拷贝卡文件

1. 解压 `z502-fenestra-v1.0.0-beta.4-card.zip`。
2. 把里面的 `FENESTRA` 文件夹拷到 SD 卡**根目录**（若升级旧版，直接覆盖 `BOOT.BIN`、`PORTS/P_824B1C.BIN`、`BOOTPKG.BIN` 和 `PLUGINS/`，你原有的 `SND/`、`LUTS/`、`AI_MODELS/` 与 `.CFG` 设置可保留）：

```text
SD卡根目录/
└── FENESTRA/
    ├── BOOT.BIN            Core（共享运行时）
    ├── BOOTPKG.BIN         单包冷启动插件镜像（加速冷启动）
    ├── PORTS/P_824B1C.BIN  Z50II C1.03 平台层
    ├── PLUGINS/*.WLM       独立插件副本（删掉 BOOTPKG.BIN 时回退读此目录）
    ├── SND/                放自定义快门声 / 录像提示音 WAV
    ├── LUTS/               放 .cube 和 RECIPES.TXT
    └── AI_MODELS/          放用户自行准备的对焦模型文件（默认空目录，不含任何原厂模型）
```

3. **重要**：如果只想要某几个插件、打算删除 `PLUGINS/` 里的个别 `.WLM`，请同时删掉 `FENESTRA/BOOTPKG.BIN`（存在 `BOOTPKG.BIN` 时启动优先按单包加载）。
4. macOS / Windows 用户拷完后请务必**安全推出**再拔卡，避免文件系统未刷盘或生成残缺文件。

## 四、首次启用

1. 插卡开机，进入 **菜单 → 设定菜单**，顶部会出现 **Fenestra（扩展功能）**。
2. 进入后选 **Enable / 启用**，显示 `Next On` 后正常关机再开机。
3. 再次开机后插件会自动并行加载，在 Fenestra 的各分类（照片 / 视频 / 拍摄辅助 / 系统）里即可开关功能；进入 **扩展功能 → 关于 Fenestra** 可查看 Port 版本与冷启动耗时（`xxxms PKG/DIR`）。

## 五、插件说明与验证状态（共 13 个）

| 文件 | 菜单位置 | 功能 | 当前验证状态 |
| --- | --- | --- | --- |
| `SHUTTR.WLM` | 照片 → 自定义快门声 / 电子快门声音 | 用 SD 卡 WAV 替换快门声（1–5 档音量）；「电子快门声音」开启后在静音模式下也发声（类 Z8） | **真机已实测** |
| `COLORLUT.WLM` | 照片 → Color LUT（v0.2.0） | 直出 JPEG 套 3D LUT 配方，新增**相机色彩硬件快速模式**（同时保留精确逐像素模式），作者 [@JackyHii](https://github.com/JackyHii) | Host / QEMU 验证（硬件快速模式待真机广泛反馈） |
| `H265RATE.WLM` | 视频 → H.265 码率（v0.2.0） | 解锁 H.265 10-bit 4:2:0 / N-Log 更高视频码率档位（支持 1x–2.5x 与上限选择） | Host / QEMU 验证（待更多真机实测） |
| `PRECAP.WLM` | 照片 → RAW 预拍摄（v0.2.0） | C30 / C15 预拍摄模式下支持切回 RAW/NEF 录制 | Host / QEMU 验证（待更多真机实测） |
| `AFMODEL.WLM` | 拍摄辅助 → 对焦模型（v0.2.0） | 从 `FENESTRA/AI_MODELS/` 热切换用户自有对焦模型文件（本包不含任何原厂模型权重） | Host / QEMU 验证（待更多真机实测） |
| `HUDDEMO.WLM` | 拍摄辅助 → HUD 叠加层（v0.2.0） | 取景安全框 + 中心十字 | Host / QEMU 验证，`.CFG` 真机写入验证 |
| `GRID.WLM` | 拍摄辅助 → 解锁构图网格 | 解锁更多构图线 | Host / QEMU 验证，`.CFG` 真机写入验证 |
| `HILIGHT.WLM` | 照片 → 高光测光微调 | 高光重点测光额外微调（不切换原厂模式） | Host / QEMU 验证，`.CFG` 真机写入验证 |
| `ORIENT.WLM` | 视频 → 视频方向 | 设置新视频 `tkhd` 显示方向（竖拍等） | Host / QEMU 验证，`.CFG` 真机写入验证 |
| `LANGUAGE.WLM` | 系统 → 解锁语言 | 临时放行语言列表 | Host / QEMU 验证 |
| `BATTERY.WLM` | 系统 → 电池信息 | 显示电量百分比 / 外接电源状态 | Host / QEMU 验证 |
| `MEMORY.WLM` | 系统 → 内存状态 | 查看可用内存（调试用） | Host / QEMU 验证 |
| `RECBEEP.WLM` | 视频 → 录像提示音（v0.2.0） | 录像启停提示音与自定义 WAV（默认关闭） | **实验性**（Host / QEMU 验证，真机发声仍在排查） |

### 自定义快门声

把 16-bit PCM WAV 放到 `FENESTRA/SND/`，命名为 `SHUT1.WAV` … `SHUT8.WAV`；或在同目录写 `PLAYLIST.TXT`，每行一个文件名（最多 8 个）。

### Color LUT（@JackyHii）

把 `.cube` 和 `RECIPES.TXT` 放进 `FENESTRA/LUTS/`，菜单里先选 `Load list` 再选配方。`v0.2.0` 默认在支持硬件调色的机型上走快速硬件模式（`Mode: fast`），也可切回逐像素精确模式（`Mode: exact`）。详细写法见 [color_lut README](https://github.com/BCLWC/z502-plugins/blob/main/plugins/color_lut/README.md)。

### 对焦模型热切换（`AFMODEL.WLM`）

本仓库与 Release **不提供**任何 Nikon 原厂 AI 模型权重文件。如需测试，请将您合法提取并有权使用的模型放入 `FENESTRA/AI_MODELS/` 后在菜单中扫描选择。

## 六、出问题怎么办（自救方法）

- **开机后看不到具体功能、只剩菜单**：进入 Fenestra 菜单重新选 **Enable** 并重启即可（`v1.0.0-beta.4` 起已对齐 Z6III 取消卡上 `B_824B1C.FLG` 崩溃锁死机制，正常拔卡拷 LUT/WAV 或断电不再锁死插件；若从旧版升级，可顺手删掉卡上旧残留的 `FENESTRA/B_824B1C.FLG`）。
- **想暂时完全恢复原厂**：拔掉 SD 卡，或把卡里的 `FENESTRA` 文件夹改名。Loader 找不到 `BOOT.BIN` 时完全按原厂固件运行。
- **只想禁用某个插件**：删掉 `FENESTRA/BOOTPKG.BIN` 以及 `FENESTRA/PLUGINS/` 里对应的 `.WLM`。
- **清空某个插件的持久化设置**：删掉 `FENESTRA/` 下对应的 `.CFG` 文件（如 `SHUTTR.CFG`）。

## 七、反馈与致谢

- 反馈问题请在 [Issues](https://github.com/BCLWC/z502-fenestra/issues) 附上：相机固件版本、SD 卡容量与格式、操作步骤、`关于 Fenestra` 显示的版本与毫秒数、卡内 `FENESTRA/` 文件列表。
- 致谢上游 [WonderLantern/Fenestra](https://github.com/WonderLantern/Fenestra)、[Make-Z63-Great-Again/M6GA-Fenestra](https://github.com/Make-Z63-Great-Again/M6GA-Fenestra)（含 `v0.5.0-beta.1` 冷启动与并发优化）、[M6GA-Loader](https://github.com/Make-Z63-Great-Again/M6GA-Loader)、[emf37/z5ii-qemu](https://github.com/emf37/z5ii-qemu)、[Wayne-u/z52-fxcore](https://github.com/Wayne-u/z52-fxcore)（色彩硬件拟合实现，经许可使用）以及 3D Color LUT 贡献者 [@JackyHii](https://github.com/JackyHii)。
- 许可证：PolyForm Noncommercial 1.0.0（[LICENSE](../LICENSE)）+ 商业摄影例外（[EXCEPTIONS.md](../EXCEPTIONS.md)）。禁止收费售卖软件或提供有偿代刷/代装服务。
