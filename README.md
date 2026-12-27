# Fenestra for Nikon Z50II (C 1.03)

基于上游 [WonderLantern/Fenestra](https://github.com/WonderLantern/Fenestra)（ABI v3 PIE 架构）与 [Make-Z63-Great-Again/M6GA-Fenestra](https://github.com/Make-Z63-Great-Again/M6GA-Fenestra) 移植的 **Nikon Z50II (C 1.03)** Fenestra 运行时平台。

本仓负责共享相机无关 Core（`FENESTRA/BOOT.BIN`）、Z50II C 1.03 平台 Port（`FENESTRA/PORTS/P_824B1C.BIN`）、便携 `.wlm` 模块 SDK、离线宿主构建/校验工具与单元测试。

> [!TIP]
> **普通用户请直接看 [安装与使用教程](docs/INSTALL-zh.md)**，在 [Releases](https://github.com/BCLWC/z502-fenestra/releases) 下载打包好的卡文件和 Loader，无需自己编译。

## 三仓协作架构

| 仓库 | 职责 |
| --- | --- |
| [BCLWC/z50ii-qemu](https://github.com/BCLWC/z50ii-qemu) | Nikon Z50II C 1.03 EXPEED 7 QEMU 仿真环境（离线开发与实机级 UI 回归验收） |
| [BCLWC/z502-loader](https://github.com/BCLWC/z502-loader) | NOR 极简常驻卡引导 Loader（`.zplugin` 补丁，负责 SD 卡 A 槽挂载后拉起 `FENESTRA/BOOT.BIN`） |
| **BCLWC/z502-fenestra（本仓）** | 共享 Core（`FENESTRA/BOOT.BIN`）+ Z50II C 1.03 PIE Port（`FENESTRA/PORTS/P_824B1C.BIN`）+ SDK / 工具 / 测试 |

> 本仓同时保留上游已有目标描述（`zr-c110`、`zr-c200`、`z9-c532`、`z9-c533`、`z63-c201`）与完整边界测试；Z50II C 1.03 为本仓默认目标（`TARGET=z50ii-c103`）。

## Z50II C 1.03 移植特性（`v0.3.4-p5`）

- **声明式目标描述与极薄 HAL 端口**：
  - [`targets/z50ii-c103.json`](targets/z50ii-c103.json)：完整 `fenestra.target-profile/v1` 符号与前像描述（`firmware_tag = 824B1C`，`bytes = 80,017,781`，单 SD 槽 `boot_drive = "A"`）。
  - [`src/platform/z50ii_c103/`](src/platform/z50ii_c103/)：仅 9 个极薄平台适配文件，通过全部 12 条架构边界规则（`R-ARCH-01`–`R-ARCH-12`）零违规、零豁免。
- **Milestone 1.5 关机清理与热恢复**：
  - 启用 `FX_Z63_SHUTDOWN_CLEANUP` 与无缺口代码页/路由/菜单根回滚，关机时有序还原原厂代码页与菜单根并排空 boot-flag。
- **Milestone 2A 6 大分类菜单、中文字体运行时与 6 项核心基础设施服务**：
  - 原生设定菜单（`SETUP MENU`, page `0x297`）顶部挂载统一 `Fenestra` 入口，内置 **Photo / Video / Shooting Assist / Focus & AF / System / Debug / About Fenestra** 6 大分类菜单，支持中文（简/繁 + 外置 `FONTS/ZH_CN.HIF` 运行时）与非中文系统自动英文回落。
  - 统一 `FENESTRA/PLUGINS/` 目录探测与首启自动激活同步。
  - 暴露与 M6GA ABI 完全对齐的 **6 项核心扩展服务**（`z63.menu`、`z63.gate`、`camera.assets.font`、`z63.file`、`z63.card_config`、`z63.callback`），以及 `z63.menu` v2 的插件自声明菜单行注册能力。
- **Milestone 2B 跨机型业务服务**：
  - `camera.system.language` v1：默认保持原厂行为。模块显式请求 `LANG_PRESET_UNLOCK_ONLY` 后，3 条语言路由在 RAM 中放行 `SETUP MENU → Language`，不切换当前语言。模块退出或故障清理时撤销解锁。
  - `camera.display.grid` v1：默认关闭。`GRID_SET` 可独立设置照片和视频的会话构图线；`GRID_OFF` 表示跟随原厂设置。`GRID_SET_UNLOCK` 显式启用时，将两份原厂菜单从 5 / 7 行临时扩展到 9 行。菜单选择仅在本次会话生效；关闭解锁或释放服务后恢复原菜单和原厂属性读取。
  - `camera.video.orientation` v1 默认关闭。显式选择顺时针 90°、逆时针 90°、180° 或 Auto 后，服务按写入器锁定首帧方向，仅替换视频轨 `tkhd` 的单位显示矩阵，保留原始图像数据。Auto 无有效姿态时沿用原厂矩阵。关闭、解绑或插件故障清理后恢复原厂处理。
  - `camera.exposure.highlight` v1：高光重点测光微调，默认 0。以 1/6 EV 为单位，额外范围 ±2 EV，正常范围内的合计值限制在 ±3 EV。只处理计算副本，不切换测光模式、不保存设置。关闭、解绑或故障清理后恢复原厂微调。
  - `camera.photo.wav_shutter` v2：自定义快门声（本次会话；独立插件可选最多 8 个实名 WAV 与 1–5 档音量）。Port 把 Z50II 的 8 个动态音效槽描述符临时指向双缓冲 PCM，并临时启用原厂快门声（Type 0、会话音量档位 1–5，默认 5）；静音摄影仍静默，取消静音后恢复目标档位。`CLEAR`、解绑、故障或关机时还原原厂槽位、启用、类型与音量。详见 [`docs/z50ii-wav-shutter.md`](docs/z50ii-wav-shutter.md)。
  - `camera.power.status` v1：读取电源类型、可用的电量百分比及模块的临时阈值。外接电源不返回电池百分比。
  - `module.memory` v1：查询 General 池扣除保留量后的可借空间和最大连续块。当前 EL0 模块不支持实际借用，`BORROW` 返回 `FX_CAPABILITY`；未移植的业务服务也返回 `FX_CAPABILITY`。
  - Z50II 服务路由由 [`targets/z50ii-c103-module-services.json`](targets/z50ii-c103-module-services.json) 声明，并在出包时逐条校验原厂指令前像。
- **全套底层安全保护默认启用**：
  - `safe_format_protection = true`、`nvm_persistence_guard = true`、`nvm_virtual_persistence = true`、`nor_pointer_redirect = true`、`nor_copy_redirect = true`、`nor_cpu_xip = true`、`nor_global_solid = true`。
  - `80` 条 PIE 安全路由 + `1,920 B` veneer island + `594` 条重定位 + `236` 项 Core 导入。

## 验证状态与边界

> [!IMPORTANT]
> **当前所有运行时验证均在 [BCLWC/z50ii-qemu](https://github.com/BCLWC/z50ii-qemu) 仿真环境中完成，尚未在物理 Z50II 实机上刷写验证。** 在物理相机上测试前，请务必做好备份并自行承担风险。

已在 `z50ii-qemu` + `z502-loader` + 虚拟 FAT32 SD 卡完成的两轮冷启动端到端实测：
- **Boot 1**：`z502-loader` 成功加载 `FENESTRA/BOOT.BIN` + `FENESTRA/PORTS/P_824B1C.BIN`（控制页 `phase=4 READY, stage=8 COMPLETE, result=0 OK, abi=3`）；`SETUP MENU` 正常显示 `Fenestra` 与 `WonderLantern`；点击 `Enable` 切换为 `Next On` 并持久化 `STARTUP.CFG`；`Modules` 成功扫描列出 `hello On>`；原生键盘搜索器与 `About -> Overview`（`Target: Nikon Z50II C 1.03`）完整渲染无异常。
- **Boot 2**（复用已持久化 `STARTUP.CFG` 的 SD 卡重启）：Fenestra 自动激活（`activation=1, phase=2, err=0`），EL0 便携模块 `HELLO.WLM` 自动加载并就绪。
- **Milestone 2B（独立 QEMU 夹具）**：只在虚拟卡上加载测试插件；该多服务启动夹具以 `--budget-ms 2000` 构建，Port 的生产默认超时不变。QMP 确认 module worker 保持 ACTIVE，`menu2.slots` 三行均启用，页面切换后 RAM 解锁仍生效；实际画面显示 Fenestra → Photo 的 Language / Power / Memory 三条状态、About 中的 `Port: v0.3.0-m2b` 以及 `SETUP MENU → Language` 语言列表。以版本 1 打开 `z63.menu`，以 `(2u << 8) | FX_Z63_MENU2_REGISTER` 注册 v2 状态行；插件行不随 Port 默认安装。
- **高光重点测光**：宿主测试检查服务参数、边界和回收；全系统 QEMU 检查界面、绑定与内存状态。实际曝光效果须用物理相机单独验收。
- **自定义快门声（`camera.photo.wav_shutter` v2）**：宿主测试检查状态机/ping-pong/静音/音量回读与恢复；`z50ii-qemu` 全系统真实菜单路径验收通过；物理 Z50II 实机试听声音效果验收通过。
- **尚未验证项**：物理 Z50II 实机刷写与真机冷启/关机恢复、真实 USB/PTP 联机调试会话、Linux Bridge（Z50II 暂未启用 `FX_PTP_LINUX_BRIDGE`）。

## 从源码构建

需要本地未加密的 Nikon Z50II C 1.03 原厂 EG 镜像（请勿提交到仓库），以及 Python 3.11+（含 `capstone`）和 LLVM 工具链（`clang`、`ld.lld`、`llvm-objcopy`、`llvm-nm`）。

### 使用 `Makefile` 一键构建（macOS / Linux）

```sh
# 仅构建共享 Core（FENESTRA/BOOT.BIN，无需原厂固件）
make boot

# 构建 Z50II C 1.03 Port（FENESTRA/PORTS/P_824B1C.BIN）
make port FIRMWARE=/path/to/stock_z50ii_c103_eg.bi

# 构建完整 SD 卡目录（card_file/FENESTRA/ 与 SHA256SUMS.txt）
make card FIRMWARE=/path/to/stock_z50ii_c103_eg.bi

# 导出独立 C SDK / 脱敏检查 / 回归测试 / 清理
make sdk
make check
make test FIRMWARE=/path/to/stock_z50ii_c103_eg.bi
make clean
```

独立 SDK 的 `include/` 已包含公开服务消息头。Z50II C 1.03 可使用 `port_menu.h`、`port_orientation.h`、`port_highlight_metering.h`、`port_grid.h`、`port_language.h`、`port_power_status.h` 和 `port_module_memory.h`（仅查询）。其余声明供兼容开发，运行时需要检查服务是否可用。外部模块不需要平台源码或额外的包含目录。

### 直接调用 `fenestra.py` 与构建示例 `.wlm` 模块

```sh
# 1. 构建共享 Core（FENESTRA/BOOT.BIN）
python3 -B fenestra.py card-core --output build/core --overwrite

# 2. 构建 Z50II C 1.03 Port（FENESTRA/PORTS/P_824B1C.BIN）
python3 -B fenestra.py card-port \
  --target z50ii-c103 \
  --firmware /path/to/stock_z50ii_c103_eg.bi \
  --core build/core \
  --port-version v0.3.3-p4 \
  --output build/port-z50ii \
  --overwrite

# 3. 构建跨机型可移植 EL0 示例模块（hello.wlm）
python3 -B host/build_sdk_module.py examples/hello/module.c \
  --id hello --portable \
  --output-dir build/hello --overwrite
```

将 `FENESTRA/BOOT.BIN`、`FENESTRA/PORTS/P_824B1C.BIN` 以及 `.wlm` 模块（如 `FENESTRA/HELLO.WLM`）复制到 SD 卡根目录的 `FENESTRA/` 目录即可配合 `z502-loader` 启动。

## 回归测试与脱敏门禁

```sh
# 脱敏扫描（禁止私人路径、原厂固件、密钥、大二进制文件）
make check

# 架构边界、Z50II 端口契约与原厂镜像前像检验
FENESTRA_TEST_Z50II_FW=/path/to/stock_z50ii_c103_eg.bi \
  python3 -B -m unittest \
  tests.test_architecture_boundaries \
  tests.test_z50ii_port \
  tests.test_z63_port \
  tests.test_z63_milestone2_host \
  tests.test_z63_milestone2b_host \
  tests.test_profile_registry \
  tests.test_zplugin -v

# 仅用于 QEMU 的 Grid 会话测试插件，独立于默认安装包
make sdk
python3 -B build/sdk/build_module.py tests/z50ii_grid_smoke.c \
  --id gridtest --portable --budget-ms 2000 --output-dir build/grid-test --overwrite

# 全量单元测试
FENESTRA_TEST_Z50II_FW=/path/to/stock_z50ii_c103_eg.bi \
  python3 -B -m unittest discover -s tests -v
```

## 脱敏与合规边界

- 本仓库仅包含 UTF-8 文本源码、目标描述 JSON、文档与合成测试夹具；**不包含**任何 Nikon 原厂固件、ROM、镜像、解密密钥、本机绝对路径或大体积二进制产物。
- 本项目与 Nikon 或 RED 无任何关联，亦未获得其背书。

## 许可证与致谢

- 感谢上游 [WonderLantern/Fenestra](https://github.com/WonderLantern/Fenestra) 与 [Make-Z63-Great-Again/M6GA-Fenestra](https://github.com/Make-Z63-Great-Again/M6GA-Fenestra) 贡献者。
- 本项目沿用上游 [PolyForm Noncommercial 1.0.0](LICENSE) 许可证，并附带 [商业摄影例外](EXCEPTIONS.md)；版权与必留署名声明见 [NOTICE](NOTICE)。
