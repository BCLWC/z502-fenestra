# AGENTS.md — z502-fenestra (Nikon Z50II C 1.03)

本文件适用于 `BCLWC/z502-fenestra` 仓库全部目录。中文沟通为主；Git 提交说明使用英文 `<type>(<scope>): <imperative summary>`。

## 仓库定位与生态分工

本项目将 Fenestra（冻结 Core + 轻薄 Z50II Port + 独立 SDK）移植到 **Nikon Z50II（固件 C 1.03）**，实现卡侧可恢复、默认关闭、仅本次会话生效的 EL0 插件生态。

| 仓库 | 职责 |
|---|---|
| `BCLWC/z502-fenestra`（本仓） | 通用 Core、Z50II C 1.03 Port、模块服务（EL1）、独立 SDK 导出、宿主测试与架构门禁 |
| `BCLWC/z502-plugins` | 面向 Z50II 的独立 EL0 `.wlm` 插件源码、宿主测试与离线打包（仅依赖本仓导出的 SDK，不需固件） |
| `BCLWC/z502-loader` | 一次性 NOR 引导加载器（已冻结，禁止随意改动） |
| `BCLWC/z50ii-qemu` | 离线全系统 QEMU 模拟器与虚拟 FAT32 SD 卡启动脚本 |

> 注意：`z502` 指 **Nikon Z50II**；参考资料中的 `z52` 指 Nikon Z5II，`z63` 指 Nikon Z6III，切勿混用机型地址或结构体布局。

## 核心目录结构

| 目录 | 内容 |
|---|---|
| `src/platform/z50ii_c103/` | Z50II 轻薄平台层（HAL/RTOS/显示/UI 分发/服务分发槽表 `z50ii_ms_stubs.c` 与路由门） |
| `src/platform/z63_c201/module_services/` | 共享模块服务实现与公开无指针线协议头 `port_abi/port_*.h` |
| `targets/z50ii-c103-service-registry.json` | **Z50II 服务槽位总登记表**（槽位 1–32，新增任何服务前必须先在此占位） |
| `targets/z50ii_c103/services/*.json` | 按服务拆分的 Z50II 路由与地址片段（避免多人修改同一大 JSON 产生合并冲突） |
| `host/` | 构建器（`build_card_fenestra.py`、`export_sdk.py`、`z50ii_service_specs.py`、`toolchain.py`）与架构检查 |
| `scripts/doctor.py` | 跨平台环境与服务配置一键体检 |
| `tests/` | 宿主 C 单测、架构 12 条边界门禁、SDK 独立性校验与固件前像检查 |

## 本机环境变量契约（不写入仓库）

本机路径与私钥一律放在 gitignore 的 `AGENTS.host.md` 或 shell 环境中，禁止提交进仓库：

| 变量 | 用途 | 是否必需 |
|---|---|---|
| `FENESTRA_HOST_CC` | 宿主 C 测试编译器（macOS 默认自动优先 `/usr/bin/clang`，避免被交叉 LLVM 遮蔽 `<assert.h>`） | 可选 |
| `FENESTRA_LLVM_BIN` | AArch64 交叉编译 LLVM `bin` 目录（含 `clang`、`ld.lld`、`llvm-nm`、`llvm-objcopy`） | 构建 Core/Port/WLM 时必需 |
| `FENESTRA_CLANG` / `FENESTRA_LLD` | 单独覆盖交叉编译器或链接器路径 | 可选 |
| `FENESTRA_TEST_Z50II_FW`（或 `Z50II_STOCK_EG_103`） | 本机合法持有的 Z50II C 1.03 原厂 EG 固件镜像路径，仅用于前像校验与 Port 构建 | 仅 Port 构建与固件前像测试必需；导出 SDK 与普通宿主测试不需要 |

## 常用命令（macOS / Linux / WSL）

```sh
# 1. 环境与服务配置一键体检
make doctor

# 2. 导出独立 SDK（供 z502-plugins 开发，不需要原厂固件）
make sdk

# 3. 修改 targets/z50ii_c103/services/*.json 后同步汇总清单并校验
make sync-specs
python3 -B host/z50ii_service_specs.py --check

# 4. 运行核心门禁与宿主回归（macOS 下不会因 LLVM 遮蔽 <assert.h>）
python3 -B -m unittest -v tests.test_architecture_boundaries tests.test_z50ii_port tests.test_sdk_port_headers

# 5. 公开仓库脱敏检查（每次提交前必须 0 违规）
make check
```

## 硬红线（不可违背）

1. **绝不写相机 Flash / NOR / NAND / NVM，不刷机。** 所有功能必须为卡侧内存态（RAM-only），关机或拔卡即恢复原厂。
2. **新功能默认关闭（default-off）。** 模块冷启动仅注册菜单，显式操作后才绑定服务；关闭、解绑、异常（`DETACH`/`PANIC`）或关机时由 Port 自动完整回滚原厂状态。
3. **开机 `APP_READY` 之前禁止任何存储卡 I/O。** 开机不自动扫描、不自动加载用户素材（WAV / LUT / 模型）。
4. **保持 Frozen Card Loader 与 12 条架构边界全绿。** 禁止修改 `host/architecture_baseline.json` 中登记的冻结 Loader 文件或扩大 god-file 复杂度。
5. **严守证据边界。** 宿主测试、合成 QEMU、标准 QEMU、物理真机四级证据必须分开表述；未在物理 Z50II 上实测的禁止声称真机通过。
6. **公开仓库零泄漏。** 每次提交前必须通过 `python3 -B tools/check_public_export.py`（0 违规）：禁止提交原厂固件、密钥、本机绝对路径、邮箱、二进制产物、私有日志或临时输出目录。
7. **分支与推送纪律。** 从 `main` 切主题分支 `<topic>-<yyyymmdd>` 开发，小步独立提交；不直接 push `main`，不强推他人分支，合并由维护者验收后执行。

## 多人协作新增服务流程

1. 先在 `targets/z50ii-c103-service-registry.json` 确认或登记独占槽位号（例如 Slot 20 已预留给 `camera.color.lut`）。
2. 在 `targets/z50ii_c103/services/<feature>.json` 新增独立路由/地址片段并执行 `make sync-specs`。
3. 在 `src/platform/z63_c201/module_services/port_abi/port_<feature>.h` 定义无指针纯标量线协议头，并加入 `host/export_sdk.py` 的 `PUBLIC_PORT_HEADERS`。
4. 在 `src/platform/z50ii_c103/z50ii_ms_stubs.c` 的 `k_z502_slots[]` 声明表登记槽位（以及可选的 `tick` 回调）。
5. 补齐宿主 C 夹具、前像校验测试、`tests.test_architecture_boundaries`、`tests.test_sdk_port_headers` 与 `make check`。

完整协作指南见 [CONTRIBUTING.md](CONTRIBUTING.md)；面向色彩 LUT / 自定义 Picture Control 的专项架构设计见 [docs/z50ii-lut-architecture.md](docs/z50ii-lut-architecture.md)。
