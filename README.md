# Fenestra for Nikon Z50II (C 1.03)

基于上游 [WonderLantern/Fenestra](https://github.com/WonderLantern/Fenestra)（ABI v3 PIE 架构）与 [Make-Z63-Great-Again/M6GA-Fenestra](https://github.com/Make-Z63-Great-Again/M6GA-Fenestra) 移植的 **Nikon Z50II (C 1.03)** Fenestra 运行时平台。

本仓负责共享相机无关 Core（`FENESTRA/BOOT.BIN`）、Z50II C 1.03 平台 Port（`FENESTRA/PORTS/P_824B1C.BIN`）、便携 `.wlm` 模块 SDK、离线宿主构建/校验工具与单元测试。

## 三仓协作架构

| 仓库 | 职责 |
| --- | --- |
| [BCLWC/z50ii-qemu](https://github.com/BCLWC/z50ii-qemu) | Nikon Z50II C 1.03 EXPEED 7 QEMU 仿真环境（离线开发与实机级 UI 回归验收） |
| [BCLWC/z502-loader](https://github.com/BCLWC/z502-loader) | NOR 极简常驻卡引导 Loader（`.zplugin` 补丁，负责 SD 卡 A 槽挂载后拉起 `FENESTRA/BOOT.BIN`） |
| **BCLWC/z502-fenestra（本仓）** | 共享 Core（`FENESTRA/BOOT.BIN`）+ Z50II C 1.03 PIE Port（`FENESTRA/PORTS/P_824B1C.BIN`）+ SDK / 工具 / 测试 |

> 本仓同时保留上游已有目标描述（`zr-c110`、`zr-c200`、`z9-c532`、`z9-c533`、`z63-c201`）与完整边界测试；Z50II C 1.03 为本仓默认目标（`TARGET=z50ii-c103`）。

## Z50II C 1.03 移植特性（`v0.1.0`）

- **声明式目标描述与极薄 HAL 端口**：
  - [`targets/z50ii-c103.json`](targets/z50ii-c103.json)：完整 `fenestra.target-profile/v1` 符号与前像描述（`firmware_tag = 824B1C`，`bytes = 80,017,781`，单 SD 槽 `boot_drive = "A"`）。
  - [`src/platform/z50ii_c103/`](src/platform/z50ii_c103/)：仅 7 个极薄平台适配文件（`hal_profile.c`、`display_profile.c`、`rtos_profile.c`、`ui_dispatch_profile.c`、`startup_trampoline.S`、`ptp_trampoline.S`、`rtos_printf.S`），通过全部 12 条架构边界规则（`R-ARCH-01`–`R-ARCH-12`）零违规、零豁免。
- **全套安全保护默认启用**：
  - `safe_format_protection = true`：相机格式化记忆卡时自动保护 `FENESTRA/`。
  - `nvm_persistence_guard = true` & `nvm_virtual_persistence = true`：虚拟 NVM 持久化隔离，禁止未受控写内部 NVM / NOR / Flash。
  - `nor_pointer_redirect = true`、`nor_copy_redirect = true`、`nor_cpu_xip = true`、`nor_global_solid = true`：完整 NOR 重定向与多跳 CFG 闭合保护（3 路传感器 latched 槽位 `0x65` / `0x0b` / `0x63`）。
  - `52` 条 PIE 安全路由 + `1,248 B` veneer island + `358` 条重定位 + `236` 项 Core 导入。
- **原生菜单与 EL0 便携模块运行**：
  - 原生设定菜单（`SETUP MENU`, page `0x297`）顶部挂载 `Fenestra`（`0x7000`）与 `WonderLantern`（应用列表）两项入口。
  - 完整支持 `Enable` 持久化开关（`Off -> Next On -> On`）、`Modules` 模块管理器（扫描并校验 `A:\FENESTRA\*.WLM`）、原生键盘搜索器、`About` 信息阅读器，以及运行可移植 EL0 `.wlm` 模块（如 `examples/hello/module.c`）。

## 验证状态与边界

> [!IMPORTANT]
> **当前所有运行时验证均在 [BCLWC/z50ii-qemu](https://github.com/BCLWC/z50ii-qemu) 仿真环境中完成，尚未在物理 Z50II 实机上刷写验证。** 在物理相机上测试前，请务必做好备份并自行承担风险。

已在 `z50ii-qemu` + `z502-loader` + 虚拟 FAT32 SD 卡完成的两轮冷启动端到端实测：
- **Boot 1**：`z502-loader` 成功加载 `FENESTRA/BOOT.BIN` + `FENESTRA/PORTS/P_824B1C.BIN`（控制页 `phase=4 READY, stage=8 COMPLETE, result=0 OK, abi=3`）；`SETUP MENU` 正常显示 `Fenestra` 与 `WonderLantern`；点击 `Enable` 切换为 `Next On` 并持久化 `STARTUP.CFG`；`Modules` 成功扫描列出 `hello On>`；原生键盘搜索器与 `About -> Overview`（`Target: Nikon Z50II C 1.03`）完整渲染无异常。
- **Boot 2**（复用已持久化 `STARTUP.CFG` 的 SD 卡重启）：Fenestra 自动激活（`activation=1, phase=2, err=0`），EL0 便携模块 `HELLO.WLM` 自动加载并就绪。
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

### 直接调用 `fenestra.py` 与构建示例 `.wlm` 模块

```sh
# 1. 构建共享 Core（FENESTRA/BOOT.BIN）
python3 -B fenestra.py card-core --output build/core --overwrite

# 2. 构建 Z50II C 1.03 Port（FENESTRA/PORTS/P_824B1C.BIN）
python3 -B fenestra.py card-port \
  --target z50ii-c103 \
  --firmware /path/to/stock_z50ii_c103_eg.bi \
  --core build/core \
  --port-version v0.1.0 \
  --output build/port-z50ii \
  --overwrite

# 3. 构建跨机型可移植 EL0 示例模块（hello.wlm）
python3 -B host/build_sdk_module.py examples/hello/module.c \
  --id hello --portable \
  --output build/hello --overwrite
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
  tests.test_profile_registry \
  tests.test_zplugin -v
```

## 脱敏与合规边界

- 本仓库仅包含 UTF-8 文本源码、目标描述 JSON、文档与合成测试夹具；**不包含**任何 Nikon 原厂固件、ROM、镜像、解密密钥、本机绝对路径或大体积二进制产物。
- 本项目与 Nikon 或 RED 无任何关联，亦未获得其背书。

## 许可证与致谢

- 感谢上游 [WonderLantern/Fenestra](https://github.com/WonderLantern/Fenestra) 与 [Make-Z63-Great-Again/M6GA-Fenestra](https://github.com/Make-Z63-Great-Again/M6GA-Fenestra) 贡献者。
- 本项目沿用上游 [PolyForm Noncommercial 1.0.0](LICENSE) 许可证，并附带 [商业摄影例外](EXCEPTIONS.md)；版权与必留署名声明见 [NOTICE](NOTICE)。
