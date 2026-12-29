# Z50II C 1.03 色彩 LUT 与自定义 Picture Control 协作架构指南

本文档面向参与 **Nikon Z50II (C 1.03)** **照片/视频机内直出色彩 LUT / 自定义 Picture Control（`.NP3` / 实时调色）** 开发的协作者与 Port 维护者，明确 EL1（Port）与 EL0（插件）的职责边界、已就绪底层能力、预留服务槽位以及安全红线，让“固件逆向挂载”与“LUT 解析/调色/菜单插件”可以完全并行推进。

---

## 1. 架构分层：谁做什么

Fenestra 严禁 EL0 插件直接访问固件地址或写机身存储。所有 LUT 功能按两层解耦：

| 层级 | 所在仓库 | 负责内容 | 不负责内容 |
|---|---|---|---|
| **EL0 插件层**（`lut.wlm`） | `BCLWC/z502-plugins` | SD 卡受限读取（`.cube` / `.np3` / 清单）、格式解析、3D LUT / 1D 曲线 / Picture Control 参数校验与转换、Fenestra 菜单展示、切档/关闭与状态回读、宿主模拟全覆盖测试 | 不包含任何 Z50II 固件地址、不做内存打补丁、不碰硬件寄存器 |
| **EL1 Port 服务层**（`camera.color.lut`） | `BCLWC/z502-fenestra` | 接收并校验插件暂存的参数/表数据、双缓冲提交到本次会话的运行时色彩/Picture Control 槽位、执行拍摄/录像忙态互锁、在关闭/解绑/异常/关机时自动恢复原厂状态 | 不在 EL1 解析文本 `.cube`、不在开机自动扫卡、不写机身 NVM/Flash |

---

## 2. Z50II 当前已就绪的底层能力

协作者今天即可直接复用以下已验证的基础设施：

1. **菜单系统（`z63.menu` v1 / v2）**：已在 Z50II Port 与 6 个独立插件中跑通，支持分类菜单（Photo / Video / Shooting Assist / System）、选项列表与确认后刷新。
2. **受限卡侧只读文件访问（`z63.file`）**：
   - Z50II 轮廓已验证底层 `CARD_OPEN` / `CARD_READ` / `CARD_CLOSE` / `CARD_DIR_OPEN` / `CARD_DIR_NEXT` / `CARD_DIR_CLOSE` / `camera.card.seek64` 接口。
   - 插件可在 `APP_READY` 之后，以只读方式访问 `A:\FENESTRA\<subdir>\` 下的用户资产（例如 `A:\FENESTRA\LUTS\` 或 `A:\FENESTRA\NP3\`）。
   - 禁止开机自动扫卡；必须等待用户打开菜单或显式触发后再枚举/读取。
3. **服务槽位已预留**：
   - `targets/z50ii-c103-service-registry.json` 已将 **Slot 20** 正式预留给 **`camera.color.lut` v1**（头文件 `port_color_lut.h`）；
   - Z6III 同源槽位 **Slot 11（`camera.photo.finish`）** 与 **Slot 12（`camera.photo.log`）** 也保持预留，互不冲突。
   - `src/platform/z50ii_c103/z50ii_ms_stubs.c` 已扩展到 32 槽并支持声明式 `tick` 登记。
4. **独立 SDK 与宿主 Mock 测试**：
   - 运行 `make sdk` 即可导出零固件依赖的独立 SDK；插件侧可在不依赖固件镜像的情况下编译宿主测试并验证全部交互与回滚路径。

---

## 3. 两种 EXPEED 7 实现路径与参考基线

同仓库已收录 Z6III 的两套色彩相关研究，可作为 Z50II 逆向与 ABI 设计的直接参考（注意：所有地址必须在 Z50II C 1.03 上独立重核，严禁照抄 Z6III 地址）：

1. **Picture Control / 照片色彩与预设路径**（参考 `docs/z63-c201-photo-color.md`、`src/platform/z63_c201/module_services/photo_finish.c`）：
   - 关注点：Picture Control 设置键、自定义 Picture Control / `.NP3` 运行时载入槽（RAM 缓存而非写入 NVM 永久槽）、照片与视频共享/独立 Picture Control 键的上下文切换。
   - 关键约束：绝不覆写机身 NVM 中的原厂/用户永久 Picture Control 槽；所有替换只在 RAM 会话缓冲中生效，并确保选回 Off 或重启后完全还原。
2. **事务型色彩/曲线/View Assist 通道**（参考 `docs/z63-sdk-services.md` 中的 `camera.video.color` v2、`docs/z63-log-view-assist.md`）：
   - 采用单一所有者的事务壳模型：**暂存（STAGE）→ 原子提交（COMMIT）→ 一键还原（RESTORE）**，配合双缓冲 RW 缓存和提交前快照。
   - 当格式/色彩模式不匹配（如非支持的 Tone 模式）、主开关关闭、录像/拍照忙态或任何校验失败时，严格 **fail-closed** 回退原厂路径。

---

## 4. `camera.color.lut` v1 推荐线协议草案（供双方对齐）

Fenestra 单条服务消息上限为 **768 字节**（`FX_SERVICE_BYTES`）。3D LUT（例如 17³ 或 33³）与完整 `.NP3` 块都大于 768 字节，因此建议 `port_color_lut.h` 从第一版起就采用**分片暂存 + 事务提交**协议（零指针、纯定长标量结构）：

| Opcode | 方向 | 语义 |
|---|---|---|
| `COLOR_LUT_QUERY` | Plugin → Port | 查询 Port 支持的载荷类型（`1D_CURVE` / `MATRIX_3X3` / `LUT_3D_17` / `NP3_BLOB`）、最大字节数、当前状态、活动 generation 与回滚原因码 |
| `COLOR_LUT_STAGE_BEGIN` | Plugin → Port | 声明本次载荷类型、总字节数、CRC-32/SHA-256 摘要与目标域（Photo / Video / Both），申请写入后台非活动缓冲 |
| `COLOR_LUT_STAGE_CHUNK` | Plugin → Port | 按 `(offset, length, bytes[<=640])` 顺序写入分片；越界、乱序或超限立即拒绝 |
| `COLOR_LUT_COMMIT` | Plugin → Port | 校验完整摘要与忙态互锁（拍照/录像/连拍/AF 忙时返回 `FX_BUSY`），保存原厂快照后原子切换活动指针/参数 |
| `COLOR_LUT_RESTORE` | Plugin → Port | 立即撤回会话覆盖并恢复提交前原厂快照，释放所有暂存态 |

> 如果后续需要高频实时流式更新（例如每帧动态调色），可在不破坏控制面协议的前提下结合 `core.streams` 共享环缓冲扩展。

### 当前实现（仅宿主测试和模拟器）

线协议以 `port_abi/port_color_lut.h` 为准，与上面的草案有以下出入：

- `COLOR_LUT_KIND_3D_YCC`（逐像素，精确）：2–33 格、每节点 Y/Cb/Cr 三个 int16。格式解析、配方和色彩空间换算全部在插件完成，EL1 只检查范围。
- CRC-32 在 `COMMIT` 时提交，插件可以边算边发，不需要保存整张表。
- `COLOR_LUT_KIND_GRADE`（硬件调色，见下文）：固定 800 字节，`grid` 写 1。
- 目标域目前只有 Photo；请求 Video 返回 `FX_CAPABILITY`。
- 分片最大 636 字节（106 个完整节点）。

照片路径不使用 Picture Control，而是接管 5 处静态 JPEG 编码调用（`targets/z50ii_c103/services/color_lut.json`）：编码前在 YCbCr 4:2:2 缓冲上原地套表，再调用原厂编码器。NEF 内嵌预览和 160×120 缩略图不处理。任何描述符字段、地址映射或内存检查不通过时，原样交给原厂编码器并记录原因（`COLOR_LUT_QUERY` 可读）。

未验证，需要在物理机上依次确认：

1. 描述符字段和 `+0x400000000` 缓存别名（代码会先用 MMU 核对，不符则跳过）。
2. 色度字节顺序。目前按 Cb,Cr 处理；若红蓝颠倒，用 `COLOR_LUT_SWAP_CHROMA`。
3. 每张耗时（`last_us`）、连拍速度和机内内存余量。
4. 同一缓冲多次编码时只套一次表。

#### 取景预览（`COLOR_LUT_LIVE`）

`color_lut` 插件 0.7.0 起不再使用这种逐像素预览，改用下文的硬件调色；旧插件仍可用。

默认关闭。模块在 `COMMIT` 后反复发 `COLOR_LUT_LIVE`，每次做一部分预览表，做完后取景才换颜色。旧消息不变，旧 Port 对它返回 `FX_ARGUMENT`。

- 接管取景函数 `0x40cda250` 里两处送显调用（`0x40cda72c`、`0x40cda7b8` → 原厂 `0x402bf29c`）。屏幕编号 0 是 LCD，2 是 EVF；1 不处理。
- 原画面只读。结果写到自己的 2–3 块缓冲，送显时临时替换描述符 `+0x110/+0x118` 两个地址，返回后还原。
- 只处理 NV12（格式 4）、宽高比不超过 5:3 的画面。录像取景是 16:9，录像不套表，所以不预览；16:9 照片因此也没有预览。
- 不等锁、不等照片。任何检查不通过就显示原画面。一秒内超过 40% 的时间花在预览上时自动关闭、归还内存并报告 `COLOR_LUT_SKIP_SLOW`，直到下次 `COMMIT` 或重新开关。40% 是暂定值，需按真机数据调整。
- 原厂函数只记下画面地址，稍后才显示。所以关闭后缓冲不立即归还：相机自己的画面接上并过 100 ms，或 300 ms 没有新画面后，由 tick 或下一次取景调用归还。
- 内存：表 1.14 MiB，每块缓冲约 1.01 MiB。换照片表而内存不够时，先让出预览的内存；内存还没归还时 `BEGIN` 返回 `FX_BUSY`，重发即可。
- 不看画质设置。只拍 RAW 或 HEIF 时，取景仍显示表的效果，成片没有。
- 颜色是近似值，见 `core/lut_preview.h`。

模拟器的后背屏模式（屏幕编号 0，736×480，裁切为 720×480）：精确模式的画面被替换，颜色正确；硬件调色的取景挂钩每帧都经过。

模拟器（原厂 C1.03，1024×682，EVF）：两张表的画面与电脑参考实现逐字节一致，原画面和地址还原，反复切换后内存归还。关闭菜单后模拟器无法重启取景（原厂固件也一样），所以测试时由改过的插件自动选表。

#### 硬件调色（`COLOR_LUT_KIND_GRADE`）

由相机的色彩硬件上色，不占用 CPU 处理像素，也不需要额外内存。做法移植自 Wayne-u 的 z52-fxcore（见 `NOTICE`），地址和布局按 Z50II C1.03 重新核对。

- 载荷 `ColorLutGrade`：3×3 矩阵（Q10，每行和为 1024）、三条 65 点曲线、六组 32 点的色相分区系数。插件负责把配方拟合成这些参数，EL1 检查范围。
- 范围按寄存器的位数定：矩阵 13 位有符号（±4095，写入函数 `0x40c11130`），色相分区系数 10 位有符号（±511，`0x40c116b0`–`0x40c11850` 和照片用的 `0x40c11938` 等）。超出一格就会变成负数。z52-fxcore 用的是 ±1024 和 ±512。
- 相机每次算完自己的参数后，再把这组参数叠加上去，所以效果叠加在用户当前的 Picture Control 之上。
- 接管 8 处调用：取景第一、二步的单路和双路输出，照片第一、二步的前级和后级（`targets/z50ii_c103/services/color_lut.json`）。
- 取景的参数表平时不重写。换配方或关闭后，置位相机自己的“全部重写”标志，直到两组表都写过，最多 32 帧。
- 照片在第一步决定用哪组参数，第二步沿用，避免连拍中换配方时一张照片混用两组。
- `COLOR_LUT_LIVE` 对它只是开关，立即生效，换配方后保持。
- `BEGIN` 的 `domain` 用 `COLOR_LUT_DOMAIN_LIVE` 时，这组参数只给取景用，照片不变（照片可以是 3D 表、另一组参数或原色）。`QUERY` 的 `domains` 含此位表示支持；旧 Port 返回 `FX_CAPABILITY`。它一直有效，直到 `RESTORE`，或直到下一组照片参数 `COMMIT`（取景随之改用照片的参数）。
- 插件的精确模式这样预览：先发只给取景的参数，再发照片的 3D 表。取景不需要逐像素预览的内存，照片不经过硬件调色，所以不会叠加两次。两种预览不会同时生效。
- 3D 表和硬件调色不会同时生效。切换两种方式时，已经在处理中的那一张照片可能两种都没有或都有。
- HEIF 照片和录像模式不处理。机内 RAW 处理走同样的步骤，可能也会带上效果。
- 静态照片的矩阵在 `+0x39c`（z52-fxcore 用 `+0x1d8`）。在 Z50II 原厂函数上实测，`+0x1d8` 是另一个块。

模拟器（原厂 C1.03）：以相机自己的函数算出的参数为基准，8 个挂钩中的照片后级和取景单、双路，输出与宿主代码逐字节一致。模拟器的画面不经过这些步骤，所以看不到颜色；照片前级和真实颜色只能在物理机上确认。

#### 日志（`COLOR_LUT_LOG`）

记录每次 JPEG 编码，供插件写成文件，用来比较三种方式（原色、3D 表、硬件调色）。默认关闭，关闭时编码路径与原来相同。

- 请求 `ColorLutLog{on, from}`，返回 `ColorLutLogPage`：最多 16 条，`next` 是下次的 `from`，`lost` 是已被覆盖的条数。`from = 0` 表示从现在开始。
- 相机端保留最近 128 条，写入不加锁、不分配内存、不碰存储卡。这个请求不返回 `FX_BUSY`。
- 每条 40 字节：编号、开始时间、表的耗时、编码耗时、尺寸、格式、表的 CRC、缓冲地址、硬件调色计数、位置、方式和结果。
- 位置（主图、预览图、中图、小图等）由返回地址判断，对应 `color_lut.json` 里的 5 处编码调用。
- 模块停止、故障或关闭服务时停止记录。

写文件由插件负责。注意 `card.files` 的 `FX_FILE_READ_WRITE` 在 Z50II C1.03 上只能新建：文件已存在时，原厂 `open(0x102)` 返回 `0x80000002`（模拟器实测）。插件因此每次都用 `FX_FILE_CREATE_EXCLUSIVE` 新建文件。

逐像素预览需要物理机确认：每帧耗时（`last_us`）和对焦、连拍是否受影响；只有 2 块缓冲时有无撕裂；缓存维护；录像取景确实是 16:9；放大对焦和 HDMI 输出时的表现。

---

## 5. 安全红线与验收阶梯

1. **红线**：
   - 默认 Off，不修改机身 NVM / Flash / 永久 Picture Control 槽。
   - 任意错误（文件损坏、`.cube` 维度超限、校验失败、服务 `FX_BUSY`）必须保持原厂画面或回到上一次已验证状态，不得让 ISP/DSP 读到半成品缓冲（必须双缓冲 + 校验通过后再切换）。
   - `DETACH`、`PANIC`、关机回调必须自动执行 `RESTORE`。
   - `.cube`、`.np3` 测试素材与原厂固件镜像严禁提交到公开仓库（`tools/check_public_export.py` 已拦截 `.cube` 等二进制后缀）。
2. **建议并行推进顺序**：
   - **Step 1（对齐 ABI）**：双方定稿 `port_abi/port_color_lut.h`，先在 `z502-fenestra` 合入纯标量头文件 + 双缓冲事务壳（宿主可测，硬件写入钩子可先留 stub 返回 `FX_CAPABILITY` 或 mock 模式）。
   - **Step 2（并行开发）**：
     - 协作者在 `z502-plugins` 用独立 SDK 开发 `lut` 插件（`.cube`/`.np3` 解析、数值量化、菜单选单、分片发送、异常回滚），跑通宿主 100% 单元测试。
     - Port 维护者在 Z50II C 1.03 固件中定位 Picture Control / 色彩管线运行时表与安全互锁位点，写入 `targets/z50ii_c103/services/color_lut.json` 并补齐前像校验。
   - **Step 3（仿真与真机分级验收）**：先在 `z50ii-qemu` 验证冷启、菜单切换、内存槽位写入与回滚（不代表实拍色彩），最后再单独在物理 Z50II 上验收直出 JPG/NEF/视频色彩与断电恢复。
