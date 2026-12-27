# Contributing to z502-fenestra

欢迎参与 **Nikon Z50II (C 1.03) Fenestra** 开发。为了降低上手门槛并避免多人并行冲突，本仓库将协作拆成**两条完全解耦的轨道**。

## 轨道选择

### 轨道 A：EL0 插件开发者（推荐起点，无需固件逆向）

如果你主要做用户侧功能——例如 **LUT 文件解析（`.cube` / `.np3`）、色彩算法、菜单交互、素材管理**——你不需要原厂固件镜像，也不需要改本仓库的 Core/Loader：

1. 在本仓库执行 `make doctor` 确认宿主编译器健康。
2. 执行 `make sdk` 导出独立 SDK 到 `build/sdk/`。
3. 前往插件仓库 `BCLWC/z502-plugins`，设置 `FENESTRA_SDK=<path-to-build-sdk>`，用脚手架 `python3 -B tools/new_plugin.py` 生成插件骨架并在宿主模拟环境下开发和测试。
4. 涉及新的相机底层能力（如 `camera.color.lut`）时，先和 Port 维护者对齐 `port_abi/port_<feature>.h` 线协议头文件即可并行开发。

### 轨道 B：Z50II Port / 模块服务开发者（EL1 固件适配）

如果你需要把新服务接入 Z50II C 1.03 Port：

1. **先登记槽位**：打开 `targets/z50ii-c103-service-registry.json`，查看已占用/预留槽位（1–17 对齐 Z6III，18–32 为 Z50II 扩展槽；Slot 20 已预留给 `camera.color.lut`）。先在一个独立小提交中占位，再开工。
2. **新增独立服务配置片段**：不要直接手改巨大的汇总 JSON。请新建 `targets/z50ii_c103/services/<feature>.json`：
   ```json
   {
     "schema": "fenestra.module-service-fragment/v1",
     "target": "z50ii-c103",
     "service": "<feature>",
     "routes": [
       {"site": "0x40xxxxxx", "before": "0x........", "link": true, "symbol": "fx_z502_<feature>_gate"}
     ],
     "section": {
       "<feature>": {}
     }
   }
   ```
   然后运行 `make sync-specs` 自动同步 `targets/z50ii-c103-module-services.json` 并检测位点冲突。
3. **定义公开无指针 ABI 头文件**：
   - 在 `src/platform/z63_c201/module_services/port_abi/port_<feature>.h` 定义纯标量/定长结构体和 opcode（禁止暴露任何固件地址、内核指针或内部结构）。
   - 在 `host/export_sdk.py` 的 `PUBLIC_PORT_HEADERS` 中加入该头文件。
4. **登记服务分发槽**：
   - 在 `src/platform/z50ii_c103/z50ii_ms_stubs.c` 的 `k_z502_slots[]` 中新增一行 `{ &fx_z502_<feature>_service, <optional_tick_or_0> }`。
   - 请保持 `src/platform/z50ii_c103/` 目录精简，不复制 Z6III 业务代码；优先通过宏和共享 `core/` 纯逻辑复用。
5. **实现回滚与互锁**：
   - 必须在 `stop()` / `DETACH` / `PANIC` / 关机回调中完整恢复原厂状态。
   - 不写入机身 Flash / NOR / NAND / NVM。

## 环境配置提示（macOS / Linux / WSL）

- **macOS 常见问题**：如果安装了 Homebrew LLVM，请**只设置** `FENESTRA_LLVM_BIN`，**不要**把 Homebrew LLVM 的 `clang` 放到 `PATH` 最前面，否则宿主 C 测试可能找不到 Apple SDK 的 `<assert.h>`。本仓库的 `host/toolchain.py` 会自动把宿主编译器（`/usr/bin/clang`）与交叉编译器（`FENESTRA_LLVM_BIN`）隔离。
- 随时运行 `make doctor` 验证当前环境。

## PR 提交前检查清单

```sh
make doctor
python3 -B host/z50ii_service_specs.py --check
python3 -B -m unittest -v tests.test_architecture_boundaries tests.test_z50ii_port tests.test_sdk_port_headers
make check
```

提交 PR 时请写清：
- 改动背景与涉及的槽位/服务名；
- 修改文件与默认关闭/回滚语义；
- **分层验证结果**（分别注明：宿主测试 / 合成 QEMU / 标准 QEMU / 物理真机，未测项直接写“未测”）；
- 已知限制与后续待办。
