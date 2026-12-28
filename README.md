# Fenestra for Nikon Z50II (C 1.03)

基于上游 [WonderLantern/Fenestra](https://github.com/WonderLantern/Fenestra)（ABI v3 PIE 架构）与 [Make-Z63-Great-Again/M6GA-Fenestra](https://github.com/Make-Z63-Great-Again/M6GA-Fenestra) 移植的 **Nikon Z50II (C 1.03)** Fenestra 运行时平台。

本仓负责共享相机无关 Core（`FENESTRA/BOOT.BIN`）、Z50II C 1.03 平台 Port（`FENESTRA/PORTS/P_824B1C.BIN`）、单包冷启动打包工具（`FENESTRA/BOOTPKG.BIN`）、便携 `.wlm` 模块 SDK、离线宿主构建/校验工具与单元测试。

> [!WARNING]
> **重要风险提示与免责声明 / Important Risk Notice & Disclaimer**
> - 本项目为**非官方开源测试版软件（Pre-release）**，**仅支持 Nikon Z50II 固件 C 1.03**，严禁用于其他机型或其他固件版本。
> - 配套的 `z502-loader` 会修改相机 NOR 闪存中的一小段引导代码（约 8 KiB）；刷写或运行第三方固件扩展存在死机、数据丢失、设备异常、丧失官方保修甚至变砖的潜在风险。**请勿用于重要商业拍摄或不可重拍任务**，操作前请务必完整备份 SD 卡资料并保持电池电量充足。
> - 本项目按**「现状」（AS IS）**提供，不附带任何明示或暗示的担保。一切刷写、运行、修改与使用行为均由使用者自行承担全部风险，项目作者及所有贡献者不对任何直接或间接损失承担责任。详情见文末 [免责声明与合规边界](#免责声明与合规边界--disclaimer--compliance)。

> [!TIP]
> **普通用户请直接看 [安装与使用教程](docs/INSTALL-zh.md)**，在 [Releases](https://github.com/BCLWC/z502-fenestra/releases) 下载打包好的卡文件和 Loader，无需自行编译。

## 四仓协作架构

| 仓库 | 职责 |
| --- | --- |
| [BCLWC/z50ii-qemu](https://github.com/BCLWC/z50ii-qemu) | Nikon Z50II C 1.03 EXPEED 7 QEMU 仿真环境（离线开发与实机级 UI 回归验收） |
| [BCLWC/z502-loader](https://github.com/BCLWC/z502-loader) | NOR 极简常驻卡引导 Loader（`.zplugin` 补丁，负责 SD 卡 A 槽挂载后拉起 `FENESTRA/BOOT.BIN`） |
| **BCLWC/z502-fenestra（本仓）** | 共享 Core（`FENESTRA/BOOT.BIN`）+ Z50II C 1.03 PIE Port（`FENESTRA/PORTS/P_824B1C.BIN`）+ `BOOTPKG.BIN` 打包器 + SDK / 工具 / 测试 |
| [BCLWC/z502-plugins](https://github.com/BCLWC/z502-plugins) | 面向 Z50II C 1.03 的独立 EL0 `.wlm` 功能插件集合（含持久化 `.CFG` 与各插件单测） |

> 本仓同时保留上游已有目标描述（`zr-c110`、`zr-c200`、`z9-c532`、`z9-c533`、`z63-c201`）与完整边界测试；Z50II C 1.03 为本仓默认目标（`TARGET=z50ii-c103`）。

## Z50II C 1.03 移植特性（`v1.0.0-beta.2`）

- **声明式目标描述与极薄 HAL 端口**：
  - [`targets/z50ii-c103.json`](targets/z50ii-c103.json)：完整 `fenestra.target-profile/v1` 符号与前像描述（`firmware_tag = 824B1C`，`bytes = 80,017,781`，单 SD 槽 `boot_drive = "A"`）。
  - [`src/platform/z50ii_c103/`](src/platform/z50ii_c103/)：极薄平台适配层，通过全部 12 条架构边界规则（`R-ARCH-01`–`R-ARCH-12`）零违规、零豁免。
- **冷启动加速与稳定性优化（借鉴上游 `M6GA-Fenestra v0.5.0-beta.1`）**：
  - **`BOOTPKG.BIN` 单包顺序加载 + 零拷贝 512 B 对齐单次 DMA 直读**：冷启动时以 512 B 对齐缓冲一次性 DMA 读取全部已打包插件，避免逐个 `.WLM` 打开/查找与 bounce 拷贝；不存在或校验失败时自动回退至 `FENESTRA/PLUGINS/` 目录扫描。
  - **多核并行启动插件 Worker**：先在 CPU 0–2 上并发拉起所有插件任务，再统一等待就绪，大幅降低冷启动延迟。
  - **工作线程菜单安全与双缓冲**：移除插件后台线程直接调用 `fx_port_refresh_page()` 的路径，仅通过原子脏标记驱动 UI 刷新，解决切换「系统设置」等菜单时争抢非递归 `GUI_MUTEX` 导致的随机卡死。
  - **exFAT 持久化修复与 8 KiB 读卡宽读**：针对 Z50II C 1.03 原厂 exFAT 驱动拒绝 `0x301` 截断打开的问题，自动转换为 `unlink + 0x101` 写入，使 FAT32 与 exFAT（128 GB SDXC 等）均可稳定写入 32 字节 `.CFG` 配置；读卡 bounce 缓冲拓宽至 8 KiB。
  - **启动失败内存回收与关机早期刷盘**：loader 栈或 worker 初始化失败自动回滚释放内存；关机前优先刷写 `GATE.CFG`，避免慢插件退出耗尽写卡窗口。
  - **冷启动耗时观测**：`扩展功能 → 关于 Fenestra` 与 `About → Version` 显示实测冷启动毫秒数与加载模式（`PKG` / `DIR`）。
- **核心基础设施与跨机型业务服务**：
  - 原生设定菜单（`SETUP MENU`, page `0x297`）顶部挂载统一 `Fenestra（扩展功能）` 入口，内置 **Photo / Video / Shooting Assist / Focus & AF / System / Debug / About Fenestra** 分类菜单，支持中文（简/繁 + 外置 `FONTS/ZH_CN.HIF` 运行时）与英文自动回落。
  - 暴露与 M6GA ABI 对齐的核心扩展服务（`z63.menu`、`z63.gate`、`camera.assets.font`、`z63.file`、`z63.card_config`、`z63.callback`、`card.files`）。
  - 业务服务覆盖：
    - `camera.photo.wav_shutter` v2：自定义快门声（最多 8 个 WAV、1–5 档音量）+ 静音模式电子快门声音（类 Z8），详见 [`docs/z50ii-wav-shutter.md`](docs/z50ii-wav-shutter.md)。
    - `camera.color.lut` v1（由 [@JackyHii](https://github.com/JackyHii) 协作实现）：直出 JPEG 3D LUT 配方与可选取景预览，详见 [`docs/z50ii-lut-architecture.md`](docs/z50ii-lut-architecture.md)。
    - `camera.video.rec_beep` v2（实验性）：录像启停提示音与自定义 WAV 播放，详见 [`docs/z50ii-rec-beep.md`](docs/z50ii-rec-beep.md)。
    - `camera.display.grid` v1（构图线解锁）、`camera.exposure.highlight` v1（高光重点测光微调）、`camera.video.orientation` v1（视频显示方向 `tkhd` 矩阵）、`camera.system.language` v1（语言列表解锁）、`camera.power.status` v1（电源与电量百分比）、`module.memory` v1（可用内存查询）及取景 HUD 叠加服务。
  - Z50II 服务路由由 [`targets/z50ii-c103-module-services.json`](targets/z50ii-c103-module-services.json) 声明，并在出包时逐条校验原厂指令前像。
- **全套底层安全保护默认启用**：
  - `safe_format_protection = true`、`nvm_persistence_guard = true`、`nvm_virtual_persistence = true`、`nor_pointer_redirect = true`、`nor_copy_redirect = true`、`nor_cpu_xip = true`、`nor_global_solid = true`。
  - `92` 条 PIE 安全路由 + `2,208 B` veneer island + `624` 条重定位 + `238` 项 Core 导入。
  - **异常断电/死机自保**：未正常关机残留 `B_824B1C.FLG` 时，下次开机自动跳过插件加载回退原厂，避免循环死机。

## 验证状态与证据分层

本项目严格区分 **宿主单测（Host）**、**离线仿真（QEMU）** 与 **物理相机（Real Camera）** 三层验证结论，不混用、不夸大：

| 模块 / 能力 | Host 单测 | `z50ii-qemu` 仿真 | 物理 Z50II C1.03 实机 | 备注 |
| --- | :---: | :---: | :---: | --- |
| `z502-loader` + `BOOT.BIN` + `P_824B1C.BIN` 启动与菜单 | 通过 | 通过 | **已实机验证** | 支持 FAT32 与 128 GB exFAT SDXC |
| exFAT 32 字节 `.CFG` 持久化（`GRID`/`HILIGHT`/`HUDDEMO`/`ORIENT`/`RECBEEP`/`SHUTTR`） | 通过 | 通过 | **已实机验证** | 已验证完整写入 32 字节非零记录 |
| 自定义快门声 + 静音模式电子快门声音（`camera.photo.wav_shutter` v2） | 通过 | 通过 | **已实机验证** | 声音播放、音量调节与静音模式发声正常 |
| `BOOTPKG.BIN` 零拷贝 DMA 加载 / 并行启动 / 菜单死锁修复（`v1.0.0-beta.2`） | 通过（31/31） | 通过 | **待持续回归** | 欢迎在 Issues 反馈冷启动 ms 与稳定性 |
| 3D Color LUT 直出与取景预览（`camera.color.lut` v1，@JackyHii） | 通过 | 通过 | **实验性 / 待充分实测** | 仅处理直出 JPEG，不写 Flash/NVM |
| 构图线 / 高光测光 / 视频方向 / 语言 / 电量 / 内存 / HUD | 通过 | 通过 | **部分实测 / 持续验证** | 曝光与视频方向效果请实机核对 |
| 录像提示音（`camera.video.rec_beep` v2） | 通过 | 通过 | **实验性（真机发声排查中）** | 默认关闭，不影响其他功能 |
| USB/PTP 调试桥（FDBG）、原生 v3 滑块、拔卡/格卡事件钩子 | — | — | **尚未移植** | 需独立完成 Z50II 固件逆向与仿真验证 |

## 从源码构建

需要用户**自行合法获取**的本地未加密 Nikon Z50II C 1.03 原厂 EG 镜像（请勿提交到任何公开仓库），以及 Python 3.11+（含 `capstone`）和 LLVM 工具链（`clang`、`ld.lld`、`llvm-objcopy`、`llvm-nm`）。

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

### 构建 `BOOTPKG.BIN` 单包镜像

```sh
python3 -B tools/make-boot-package.py \
  --port build/port-z50ii/FENESTRA/PORTS/P_824B1C.BIN \
  --plugins-dir /path/to/z502-plugins-wlm \
  --output card_file/FENESTRA/BOOTPKG.BIN
```

将 `FENESTRA/BOOT.BIN`、`FENESTRA/PORTS/P_824B1C.BIN`、`FENESTRA/BOOTPKG.BIN` 以及 `FENESTRA/PLUGINS/*.WLM` 复制到 SD 卡根目录的 `FENESTRA/` 即可配合 `z502-loader` 启动。

## 回归测试与脱敏门禁

```sh
# 架构边界检查（含 SLOC 棘轮）与公开脱敏扫描
python3 -B host/verify_architecture_boundaries.py --ratchet-check
make check

# Z50II 端口契约、服务路由前像与主机单测
FENESTRA_TEST_Z50II_FW=/path/to/stock_z50ii_c103_eg.bi \
  python3 -B -m unittest \
  tests.test_architecture_boundaries \
  tests.test_z50ii_port \
  tests.test_z63_port \
  tests.test_z63_milestone2_host \
  tests.test_z63_milestone2b_host \
  tests.test_profile_registry \
  tests.test_zplugin -v
```

## 致谢（Acknowledgments）

本项目的完成离不开以下上游开源项目与社区贡献者的无私工作，特此致谢：

- **[WonderLantern/Fenestra](https://github.com/WonderLantern/Fenestra)** 及其全体贡献者：设计并开源了跨机型 ABI v3 PIE Core/Port 架构、EL0 模块沙箱、安全保护体系与插件 SDK 规范。
- **[Make-Z63-Great-Again/M6GA-Fenestra](https://github.com/Make-Z63-Great-Again/M6GA-Fenestra)** 及其全体贡献者：开源了 Z6III 平台实现、六大分类菜单与基础设施服务；本仓 `v1.0.0-beta.2` 中的 `BOOTPKG.BIN` 单包顺序读取、零拷贝 512 B 对齐 DMA 读取、多核并行启动 worker、工作线程菜单刷新安全修复、启动失败资源回收及关机早期刷盘等设计均直接参考并移植自上游 `v0.5.0-beta.1`。
- **[Make-Z63-Great-Again/M6GA-Loader](https://github.com/Make-Z63-Great-Again/M6GA-Loader)**：提供了极简 8 KiB 一次性 NOR SD 卡引导器原型。
- **[emf37/z5ii-qemu](https://github.com/emf37/z5ii-qemu)**、**QEMU 社区**与 **EXPEED 7 / Nikon 逆向研究社区**：提供了离线 QEMU 仿真模型与 AnyZCam SAPLUGIN（`.zplugin`）公开封装规范。
- **[@JackyHii](https://github.com/JackyHii)**：协作开发并维护 Z50II `camera.color.lut` 3D LUT 服务、直出套色与实时取景预览功能（`colorlut.wlm`）。

## 免责声明与合规边界 / Disclaimer & Compliance

### 合规边界（Legal & IP Boundaries）

1. **零原厂固件与密钥分发**：本仓库及 Release 产物**不包含**任何 Nikon 原厂固件（`.bi`/`.bin`）、ROM、NAND/NOR 转储、解密密钥、反规避工具或专有音视频素材。从源码构建时，用户必须使用自己合法拥有的原厂固件。
2. **非官方与商标声明**：Nikon®、Z50II、EXPEED、RED® 及其他提及的品牌名称均为各自权利人的注册商标或商标。本项目为独立、非官方的开源社区技术研究与个人爱好项目，与尼康公司（Nikon Corporation）或 RED 无任何隶属、授权、合作或背书关系。
3. **开源许可证与商业红线**：
   - 本项目沿用上游 [PolyForm Noncommercial 1.0.0](LICENSE) 许可证，并附带 [商业摄影例外](EXCEPTIONS.md)；完整版权与必留署名声明见 [NOTICE](NOTICE)。
   - 根据 [EXCEPTIONS.md](EXCEPTIONS.md)，摄影师和创作者可合法使用本软件进行个人或商业摄影、视频创作；但**严禁**出售、出租本软件，**严禁**收费提供代刷、代装、激活或更新服务，亦不得去除或篡改许可证与署名声明。

### 免责声明（Disclaimer）

- **中文**：本软件及配套文档均按「现状」（AS IS）提供，不附带任何形式的明示或暗示担保（包括但不限于适销性、特定用途适用性、稳定性、准确性或不侵权担保）。修改相机引导区或运行非官方固件扩展可能导致相机死机、功能异常、存储卡数据/照片/视频丢失、硬件损坏或丧失厂商保修。**任何下载、编译、刷写、安装或使用本项目的行为，即表示您已充分理解上述风险并自愿承担全部后果。**在任何情况下，本项目作者及贡献者均不对因使用或无法使用本项目而产生的任何直接、间接、偶然、特殊、惩罚性或后果性损害承担任何法律或经济责任。本项目仅供技术研究、学习交流与个人合法设备实验使用，请遵守您所在司法管辖区的法律法规。
- **English**: THIS SOFTWARE AND DOCUMENTATION ARE PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE, STABILITY, AND NONINFRINGEMENT. Flashing unofficial bootloader patches or running experimental camera runtime extensions carries inherent risks, including crashes, data/photo/video loss, voided warranty, or hardware damage. YOU USE THIS SOFTWARE ENTIRELY AT YOUR OWN RISK. IN NO EVENT SHALL THE AUTHORS OR CONTRIBUTORS BE LIABLE FOR ANY CLAIM, DAMAGES, OR OTHER LIABILITY ARISING FROM OR IN CONNECTION WITH THE SOFTWARE OR ITS USE. This project is an independent, unofficial open-source effort for educational, research, and personal use, and is not affiliated with or endorsed by Nikon Corporation or RED.
