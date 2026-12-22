# v3/gpu_backend

> 模块文件：`v3/compile/gpu_device_plan.*`（T10.3 已落地）、`v3/run/gpu_executor.*`（T10.3 已落地）、`include/AI/neural_network/gpu/gpu_operator.h`（复用 v1 GPU 模板）、`include/rhi/device.h`（设备能力，T10.2 扩展）；验收探针 `tests/ai/neural_network/v3/probe/t10_3_gpu_exec.cpp`（目标 `t10_3_gpu_exec`），数据探针 `tests/ai/neural_network/v3/probe/t10_gpu_probe.cpp`
> 职责：V3 推理的 GPU 后端口径与承诺——**设备能力查询面、后端选择与回退语义、fp32/fp16 两档容差门（含良态 ULP 与双参考）、回退位级承诺、fp16 覆盖矩阵、显存口径、已知缺口**。T10.2 已回填设备能力与回退语义的实现细节（§2、§3.2）；T10.3 的单帧 GPU 执行器已落地（§11）。
> 交叉链接：[exec_plan.md](./exec_plan.md)、[executor.md](./executor.md)、[parity.md](./parity.md)、[memory_plan.md](./memory_plan.md)、[bitmap.md](./bitmap.md)
> 命名空间：`AI::neural_network::v3`（执行侧）/ `AI::neural_network::gpu`（算子 GPU 模板）/ `rhi`（能力与回退）
> 构建目标：`mylib_ai_neural_network_v3_executor`（+ T10.3 新增 GPU 执行器）；用例 `test_gpu_parity_*`（T10.4）；探针 `t10_gpu_probe`（`EXCLUDE_FROM_ALL`，不进 ctest）
> 依据：T10 方案 §1 G2/G5/G6/G7/G8 与 §4（`docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md`）；数据来自 2026-11-20 T10.0 探针实测（**19:48 最终批**，含 T10.0b 修复后 dense；日志 `build/t10_probe_logs/`）与用户 2026-11-20 裁定

## 目录

- [1. 定位与生效范围](#1-定位与生效范围)
- [2. 设备能力查询 API](#2-设备能力查询-api)
- [3. 后端选择与回退语义](#3-后端选择与回退语义)
- [4. 容差门（fp32 / fp16 两档）](#4-容差门fp32--fp16-两档)
- [5. 回退位级承诺](#5-回退位级承诺)
- [6. fp16 覆盖矩阵](#6-fp16-覆盖矩阵)
- [7. 显存口径](#7-显存口径)
- [8. 已知缺口](#8-已知缺口)
- [9. 运行与取证](#9-运行与取证)
- [10. 残余风险与待裁定](#10-残余风险与待裁定)
- [11. T10.3 单帧 GPU 执行器（已落地）](#11-t103-单帧-gpu-执行器已落地)

## 1. 定位与生效范围

| 项 | 口径 |
|---|---|
| 覆盖范围 | **只做推理**（`PlanVariant::infer`）。训练 GPU（反向/梯度缓冲/训练→保存→推理闭环）为三期，不属本章承诺 |
| 后端范围 | **DX12 单后端**。GL 记「能力不足、暂不接」（§8.2）；VK 保留注册但不是 AI compute 的候选（§8.3） |
| 输入契约 | 只消费 `const ExecPlan&`：节点序 / 块数 / 槽位 / 输出全部来自 plan，GPU 路径不改变计划的数值语义 |
| 位级口径 | CPU 通道仍**位级**（T9 铁律：`memcmp==0`）；GPU 通道按 §4 容差门；**回退到 CPU 的节点与「全 CPU」逐字节一致**（§5） |
| 验收真源 | 13 个注册表算子键（`registry::Registry::operator_keys()`），与 [parity.md](./parity.md) 的覆盖集合同源 |

## 2. 设备能力查询 API

**T10.2 已落地（2026-11-20）**：新增「结构化能力字段 + 可扩展能力键 + 后端可用性探测」三层查询面，与既有 `supports_feature`（图形特性表）互补。`device_info` 既有字段（name/workgroup/SSBO/显存）语义与位置不变（仅追加，向后兼容）。

### 2.1 API 面

| 能力项 | API / 实现 | 语义 | 无 DX12 机器 |
|---|---|---|---|
| 后端可用性（注册≠可用） | `rhi::context_factory::probe_backend(type)`（`include/rhi/context.h:317`）/ `probe_backends()`（`:374`）→ `rhi::backend_attempt`（`:215`） | 真实走 create → initialize → shutdown；`available() == registered && created && initialized`，`reason` 为失败原因 | `available()==false` + reason（未注册 / 创建失败 / initialize 失败） |
| 结构化能力 | `device::get_device_info()` → `rhi::device_info`（`include/rhi/device.h:35`） | 新字段 `backend`（`:55`）、`feature_level`（`:58`）、`feature_level_name`、`fp16_device_support`、`fp16_shader_compiler_available`、`fp16_native_available`（`:68`）、`compute_queue_count` | 缺省 0/false = 未知（不虚报） |
| `feature_level` | DX12 `D3D12_FEATURE_FEATURE_LEVELS` 显式候选数组（`include/rhi/directx12/dx12_device.h:472`）；编码 `major*10+minor`（12_2 ⇒ 122，0=未知） | 低于 12_0 的平台不得进 GPU 计划 | 0 |
| adapter 真名 | `dx12_context::get_selected_gpu_name()`（DXGI `GetDesc1` 选择名），空则按 `ID3D12Device::GetAdapterLuid` 枚举 DXGI 适配器匹配（`include/rhi/directx12/dx12_device.h:447`） | 设备自证、性能取证的机型记录 | 空串 |
| fp16 三层 | `fp16_device_support` = `D3D12_FEATURE_D3D12_OPTIONS4.Native16BitShaderOpsSupported`（`include/rhi/directx12/dx12_device.h:493`）；`fp16_shader_compiler_available` = DXC cs_6_2 预检 `probe_dx12_native_fp16`（`include/rhi/directx12/dx12_device.h:496`）；`fp16_native_available` = 两者交集 | 区分「设备/驱动支持」与「DXC 可用」，避免把编译链可用误当设备可跑（§6） | false |
| compute queue | `compute_queue_count`（DX12 三队列实现取 `dx12_context::get_compute_command_queue()`，`include/rhi/directx12/dx12_device.h:501`） | 独立 compute 队列数（0=无/未知） | 0 |
| `max_storage_buffer_size` | GL `GL_MAX_SHADER_STORAGE_BLOCK_SIZE`；DX12 无 GL 式 SSBO 上限，上报硬件单资源地址上限 `2^MaxGPUVirtualAddressBitsPerResource - 1`（`include/rhi/directx12/dx12_device.h:510`；本机 40 bit ⇒ 1099511627775） | 大图切分预算（消费方 `compute_context::max_tile_elements` 仍以 16M 元素兜底封顶） | 0 |
| `dedicated_video_memory` | DXGI adapter desc（按 LUID；`include/rhi/directx12/dx12_device.h:459`），GL 走 NVX/monitor | 显存预算 | 0 |

### 2.2 可扩展能力键（与 `supports_feature` 的分工）

`device::supports_capability(key)`（`include/rhi/device.h:237`，非纯虚、默认按 `get_device_info()` 派生，后端可覆写）：

| key | 判定 |
|---|---|
| `fp16_native` / `fp16_device` / `fp16_compiler` | 对应 `device_info` 的三个 fp16 字段 |
| `compute_queue` | `compute_queue_count > 0` |
| `feature_level_12_0` / `feature_level_12_1` / `feature_level_12_2` | `feature_level >= 120 / 121 / 122` |
| `ssbo_size_reported` / `vram_reported` | 对应字段已上报（> 0） |
| 其它（含空串） | false（不虚报） |

**分工纪律**：`supports_feature(key)` 仍是**图形特性表**（固定 10 项，`dx12_features` 为唯一基准、表外 false；防漂移守卫 `tests/rhi/test_rhi_dx12.cpp` 的 `supports_feature_matches_dx12_features_table`）；fp16 / feature level / compute queue **不是**图形键，走 `supports_capability` / `device_info`，不得混入图形表。

### 2.3 实测（2026-11-20 本机）与门

`test_device_caps` 打印的 `[CAP]` 行：

```
[CAP] device_info: backend=3 name="NVIDIA GeForce RTX 5060 Laptop GPU" feature_level=122 (12_2) fp16_native=1(dev=1,compiler=1) compute_queue=1 ssbo=1099511627775 vram=8281653248 sysmem=0
```

RHI 设备选择日志同步打印 `caps=adapter="…" feature_level=12_2 fp16_native=1(dev=1,compiler=1) compute_queue=1 ssbo=… vram=…`（§3.2）。

**用例**（`tests/rhi/test_device_caps.cpp`，目标 `test_device_caps`，`tests/rhi/CMakeLists.txt:78`）：

| 用例 | 断言 |
|---|---|
| `device_info_fields_present_and_in_range`（`:50`） | backend==dx12；adapter 名非空且 ≠ 旧占位串；`feature_level >= 120` 且编码/名字合法；fp16 三层自洽（真机全 1）；`compute_queue_count >= 1`；SSBO/显存 > 0；既有字段仍合理 |
| `supports_capability_matches_device_info`（`:102`） | 每个能力键与 `device_info` 逐项一致；未知键 false；图形表 `supports_feature("fp16_native"/"feature_level_12_0"/"compute_queue")` 仍 false |
| `probe_backend_reports_availability`（`:133`） | `probe_backend(dx12).available()`；未注册后端 available()==false 且 reason 非空；`probe_backends()` 含 dx12 且可用 |
| `buffer_handle_shape`（`:171`） | G3 通用句柄：空句柄 / `element_count` / `size_bytes()` 语义 |

**无 DX12 机器**：`test_device_caps` 打印 `[SKIP] no dx12 (feature_level unavailable)` 并 **exit 77**（CMake `SKIP_RETURN_CODE 77`，`tests/rhi/CMakeLists.txt:79`），不静默、不算失败。**2026-11-20 裁定 d** 的分级：**对拍/bench 类硬失败**（非 0 退出）、**普通单测 skip(77) 并打印原因**（§10 第 2 行）。该分支未在无 GPU 机器实测（本机为 DX12 真机）。

## 3. 后端选择与回退语义

### 3.1 T10.2 前的事实（C9）与修复落点

| 事实 | 锚点/来源（HEAD = 提交基线 `d9425474`；标「工作树」者仅存在于未提交开发态） | T10.2 现状 |
|---|---|---|
| 平台优先级（只看注册表、不试 initialize）：HEAD Win `directx12 → opengl`，**无 vk 位**；`vulkan` 位是并行 C8 会话在工作树新增，不属于 T10.2 | HEAD 版 `include/rhi/context.h`（`select_backend`，priority = `{dx12, opengl}`） | 工作树现状 Win `directx12 → vulkan → opengl`（`include/rhi/context.h:296`）；vk 位归属并行 C8 会话，不随 T10.2 变化 |
| `auto` 候选：HEAD Win `{dx12, gl}` + 已注册后端尾部追加 | HEAD 版 `create_with_fallback`（candidates = `{dx12, opengl}`） | 工作树现状 `{dx12, vulkan, gl}` + 尾部追加（`include/rhi/context.h:537`）；**auto 的 vk 位随并行 C8 会话变化，AI compute 恒 `excluded={vulkan}` 不受影响** |
| `preferred=directx12` 候选只有 `{directx12, opengl}`（**天然不含 vk**） | `include/rhi/context.h:552` | 不变 |
| **C9 开发期语义**：已注册 `vulkan` 创建/initialize 失败 ⇒ **不回退、直接抛 `rhi_error`** | **仅存在于未提交的工作树开发态**（`git log -S vk_no_fallback` 零提交；T10.1 审计时位于候选循环内），不属于 HEAD 基线 | **已删除**：**代码树**（`include/`、`src/`、`tests/`）零命中（`git grep -n "vk_no_fallback" -- include/ src/ tests/` 无输出；文档自身提及该 token 不计）；逐候选 `create`/`initialize` 均 try/catch，失败记 reason 后 `continue`（`include/rhi/context.h:466` 起），不再有按后端的特判 |
| `set_frame_count` 基类默认 false；仅 DX12 override | `include/rhi/context.h:146` | 不变（G5 不扩 GL） |

⇒ 修复前（并行 C8 会话已把 vk 位插到 gl 前）：auto 链为 `{dx12, vulkan, gl}`，已注册的 vk create/initialize 失败会抛 `rhi_error` 且**不回退**，GL 次选被挡路，且该异常会穿出 `compute_context::initialize`（旧调用点不在任何 try/catch 内）。修复后：vk 失败只记一行原因、后续候选照常尝试、异常不穿出边界；AI compute 仍显式 `excluded={vulkan}`。

### 3.2 T10.2 落地行为（已实现）

1. **AI compute 显式排除 vk**：`compute_context::initialize` 传 `excluded={vulkan}`（`include/AI/neural_network/compute/compute_context.h:78`），日志打 `vk=placeholder(excluded)`；失败路径仍固定追加 `gl=deferred(capability)`（`:105`），成功路径**仅在最终后端不是 OpenGL 时**追加 `gl=deferred(capability)`（`:118`，避免无 DX12 机器实际选中 GL 时自相矛盾）；vk 仍保留图形能力与注册。
2. **候选链与回退（单一实现）**：`create_with_fallback(preferred, excluded)` / `create_with_fallback_or_throw(...)` / `select_with_report(...)` 共用 `select_with_report`（`include/rhi/context.h:435`）：
   - 逐候选：excluded ⇒ 记 `excluded by caller` 跳过 → 未注册 ⇒ 记「未注册」跳过 → `create` try/catch → `initialize` try/catch（失败 `shutdown` 后**继续下一候选**）；
   - 成功：返回已 initialize 的上下文（不再有「已注册 vk 失败即抛」分支）；
   - 全部失败：`create_with_fallback` 返回 nullptr（保持旧「不抛」契约）；`create_with_fallback_or_throw` 抛 `rhi_error`，文案含候选链与逐候选原因（`include/rhi/context.h:425`）。
3. **异常边界**：`compute_context::initialize` 对选择期异常 try/catch，降级 `available()==false`（不穿出到 AI 调用方）；`last_error_` 带逐候选原因。
4. **设备选择日志（一行；成功与失败都有）**：`<RHI> 设备选择: backend=… candidates=[…] failures=[…] caps=adapter="…" feature_level=… fp16_native=1(dev=1,compiler=1) compute_queue=1 ssbo=… vram=…`（`include/rhi/context.h:579` 的 `log_selection` / `:603` 的 `capability_summary`）；全部失败为 `<RHI> 设备选择失败: backend=none candidates=[…] failures=[…]`。
5. **用例**（`tests/rhi/test_rhi_fallback_matrix.cpp`；目标 `test_rhi_fallback_matrix`，`tests/rhi/CMakeLists.txt:70`；假后端模拟，不建真实设备）：

| 用例 | 覆盖 |
|---|---|
| `fallback_no_vk_throw`（`:121`） | dx12 初始化失败 + vk 已注册但 initialize 失败 + gl 可用 ⇒ **不抛、不选 vk、回退 gl**；报告逐候选原因可读 |
| `vk_excluded`（`:181`） | 不排除时 vk 会被选中（证明排除开关必要）；排除后绝不选 vk、报告记 `excluded` |
| `dx12_preferred_excludes_vk`（`:209`） | 候选链 = `{dx12, gl}`（无 vk）；dx12 失败回退 gl、可用则选 dx12 |
| `all_fail_throws_with_reasons`（`:242`） | 全失败：no-throw 版 nullptr；`or_throw` 抛错且文案含候选链/名称/原因 |
| `unregistered_recorded`（`:278`） | 未注册候选记录原因并继续 |

6. **既有 vk 用例同步**：`tests/rhi/test_rhi_register_fallback.cpp` 第 ⑤ 段由「vk 失败必须抛」改为「vk 失败不抛、报告可读、全失败才抛」；本机 vk `initialize()` 实际成功（Vulkan 设备可建），因此该段走成功分支并断言「只注册 vk 时选中 vk」——AI 侧排除由 `test_rhi_fallback_matrix` 的 `vk_excluded` 覆盖。

### 3.3 回退链（目标行为）

```
preferred=directx12
  → initialize 成功            ⇒ GPU 计划可用（backend=directx12）
  → DX12 不可用（未注册/初始化失败）
       → 不进入 GPU 计划 ⇒ 整计划走 CPU（backend=cpu），并计数 gpu_plan_fallback=1
  → 单节点 GPU 失败（无核/抛异常）⇒ 该节点回退 CPU + 计数（§5），计划其余节点不受影响
```

不引入「DX12 失败再试 GL」的二级回退：GL 能力不足（§8.2），回退目标就是 CPU。

**与 RHI 通用工厂的区别（避免误读）**：RHI 的 `preferred=directx12` 候选链仍含 opengl（`{dx12, gl}`，历史语义），因此 `create_with_fallback(directx12)` 在 DX12 不可用时会**返回一个 gl 上下文**（`available()==true`、`backend=opengl`）。T10 的 GPU 计划**只认 `backend == directx12`**：T10.3 执行器在 `compute_context::backend() != directx12` 时整计划走 CPU（`gpu_plan_fallback=1`），GL 一律记 `gl=deferred(capability)`。

## 4. 容差门（fp32 / fp16 两档）

### 4.1 度量定义（避免口径歧义）

| 量 | 定义 |
|---|---|
| `max_abs` | 全元素 `|got − ref|` 最大值 |
| `max_ulp` | **朴素** ULP 距离：`|map(ref) − map(got)|`，`map` 为 fp32 位型的单调映射（跨 0/负数正确；实现 `tests/ai/neural_network/v3/test_op_parity_common.h:39`）。**全元素**取最大 |
| `ulp@X` | 只在 `|ref| ≥ X` 的元素上取最大 ULP（分档 `1e-3 / 5e-2 / 5e-1`） |
| `max_rel` | 全元素 `|got − ref| / max(|ref|, ε)` 最大值（诊断，恒不设门） |
| 良态 | `|ref| ≥ 5e-2`（近零元素跨 0 时 ULP 指数差可达 2^24 级，无统计意义） |

### 4.2 门（用户 2026-11-20 裁定，不得调整）

**验收层级（用户 2026-11-20 22:50 裁定 a：容差门只卡算子级）**：**官方门 = T10.4 的 13 键逐算子对拍**；链级（整网 37 层）只在 `max_abs` 上延续同一门，ULP 子门不下放到链级。

| 层级 | 档 | `max_abs` | ULP | 实测 |
|---|---|---|---|---|
| **算子级**（官方门，T10.4 13 键） | **fp32** | `≤ 1e-4` | **良态 `max_ulp ≤ 256`**（`|ref| ≥ 5e-2`）；**朴素 `max_ulp` 只打印不设门** | 最差 `max_abs` **8.34e-7**（`dense@(4,256)`，余量约 **120×**）；良态 `max_ulp` **92**；朴素 `max_ulp` **6,017,893**（全部来自近零元素） |
| **算子级** | **fp16** | `≤ 5e-3` | **ULP 只打印不设门**（同批 `ulp@5e-2` 1.77e5~2.36e5、`ulp@5e-1` 1.87e4~2.48e4；`max_rel` 到 0.52） | 最差 `max_abs` 2.36e-3（`conv2d` fp16-B）；`max_rel` 0.51(fp16-A) / 0.52(fp16-B) |
| **链级**（整网 37 层，T10.3） | **fp32** | **仍设门 `≤ 1e-4`** | **`max_ulp` 只作诊断、不设门** | `max_abs` 4.959e-05(ONNX) / 5.7e-05(JSON) ⇒ PASS；链级良态 `max_ulp` 2848/2176 ⇒ 只记录 |
| **链级** | **fp16** | **不设链级门、不承诺**（只记录 + 计数） | 只打印 | 全链累积 **0.25** ≫ 5e-3 ⇒ 记录，**不作门** |

**为什么链级不设 ULP 门（用户 2026-11-20 22:50 裁定 a）**：在 `|ref| = 5e-2` 处 256 ULP ≈ **9.5e-7** 绝对误差，比 `max_abs ≤ 1e-4` 这条门**紧约 100×**——两条子门在链级彼此不自洽（T10.3 首次把算子级门套到链级时暴露）。链级 `max_abs` 仍设门（fp32 `≤1e-4`）；fp16 按算子级口径不走链级门。若日后要链级 ULP 门，须改 ULP 定义/阈值（口径变更，另立裁定），不在 T10.3 内做。

**为什么 fp16 只按算子级验收（用户 2026-11-20 22:50 裁定 b）**：fp16 的**算子级** `max_abs ≤ 5e-3` 是唯一稳定可判的量（探针实测最差 2.36e-3），ULP 只打印、双参考以 CPU fp32 判定（§4.3）；**链级 fp16 不承诺**——实测全链累积到 **0.25**，只记录 + 计数，不当门；要链级 fp16 需先有混合精度策略（哪些层留 fp32），**另立任务**。

> **批次标签与文件时间戳的差异**：`build/t10_probe_logs/t10_gpu_probe.log` 的 mtime 为 **2026-11-20 20:06:48**——dense 质量轮以同值复跑覆盖了 19:48 批写出的文件，其 `[THRESH]`/`[SUM]` 数值与 19:48 批**逐字一致**；本章继续按「19:48 批」标注取数批次，不因文件时间戳改变。

### 4.3 双参考（已定）

- **fp16 档同时打印两个参考**：`ref_cpu_fp32`（CPU fp32 全链）与 `ref_gpu_fp32`（同一输入走 GPU fp32 轨）。
- **判定以 `ref_cpu_fp32` 为准**（`max_abs ≤ 5e-3`）。
- `ref_gpu_fp32` 只作诊断：两者差值用于把误差归因到「fp16 存储/计算」还是「GPU fp32 基线本身」。

### 4.4 报告表列（T10.4 必须逐行打印）

`op_key | track(fp32/fp16-A/fp16-B) | backend | max_abs | max_ulp | ulp@5e-2 | max_rel | ref_cpu_fp32_max_abs | ref_gpu_fp32_max_abs | 判定(PASS/FAIL/SKIP)`

任一 `FAIL` 行 ⇒ 进程非 0。`SKIP` 行必须带原因串（例：`fp32 GPU 档未成立 ⇒ fp16 档不可测`）；自 T6 起 cbs 有 fp16 存储核，13 键不再有「显式拒绝 fp16」的 SKIP。

## 5. 回退位级承诺

**承诺**：某个节点回退到 CPU 时，其计算走的就是 V3 现 CPU 路径（同一 `op->forward` / `op->forward_multi`），因此**同一输入下「回退档」与「全 CPU 档」逐字节相等**。

| 场景 | 承诺 | 取证 |
|---|---|---|
| 节点无 GPU 核/不支持该 dtype | 回退 CPU，`memcmp==0` vs 全 CPU | 回退档报告行 `memcmp_fail=0` |
| GPU 调用**抛异常**（如着色器编译失败） | **降级为「该节点回退 CPU + 计数」**，不崩、不把整帧判失败 | 计数列 `gpu_exception_fallback_nodes` + 该节点 `memcmp==0` |
| GPU 返回 `failure`（显存不足/核内自检失败） | 同上，回退 + 计数（`gpu_fail_fallback_nodes`） | 同上 |
| 整计划进不了 GPU | 计划整体走 CPU，`gpu_plan_fallback=1` | 报告行与 plan 头 |

**禁止事项**：不得把 GPU 容差（`1e-4` / `5e-3`）作为缺省参数带进 CPU 路径；CPU 路径的位级断言不因 GPU 引入而放宽。

## 6. fp16 覆盖矩阵

native fp16 源全仓只有 `conv2d`（含 gemm 路径）与 `dense`；其余键没有 native 变体。

| op_key | native fp16 源 | fp16 档处理 | 探针实测（2026-11-20 19:48 批） |
|---|---|---|---|
| `conv2d` | 有（GLSL + HLSL native） | 双轨（A/B） | fp16-A `max_abs` 2.32e-3 / fp16-B 2.36e-3 |
| `dense` | 有（GLSL native + T10.0b 补的 9 个手写 HLSL；native fp16 只有 forward） | 双轨（A/B） | 六行（2 shape × 3 轨）全 `OK`：fp32 `max_abs` 2.38e-7/8.34e-7、fp16-A 1.10e-3/2.01e-3、fp16-B 9.62e-4/2.13e-3 |
| `conv_bn_silu` | 无 native 源；**有 fp16 存储变体**（路线 A，`include/AI/neural_network/gpu/shaders/cbs_shader.h`） | 单轨 fp16-A（无 native 源 ⇒ B 与 A 同源）；计数 `fp16_nodes` | 探针 3 档 fp16-A `max_abs` 2.37e-5 / 1.50e-4 / 5.23e-4（worst @640，≤5e-3）；`test_gpu_parity_fp16` 档 `A_vs_B bit_equal=1`、`max_abs` 2.369e-5 |
| 其余 10 键 | 无 | 走 fp32 + 计数（其中 `dfl_anchor` 编译期折叠、无算子执行 ⇒ `N/A`） | fp16-A 其余键全部 `OK`（无 native 源 ⇒ A 轨 = fp32 算 + fp16 存）；`dfl_anchor` 为 `N/A` |

**注（T6 后）**：`conv_bn_silu` 的 fp16 支持是**存储路线 A**（半字存取 + fp32 计算），**不是** native 路线 B；执行器侧 `fp16_here` 已对 13 键同口径（不再排除 cbs），`fp16_unsupported_nodes` 恒 0。回退该代码时本节 §6/§11.5 与 [parity.md](./parity.md) §12.2 须同步回改。依据：`src/AI/neural_network/v3/run/gpu_executor.cpp:654-665`、`include/AI/neural_network/gpu/shaders/cbs_shader.h:154-159`、`:241-244`。

**两轨必须显式钉住**（否则 DXC 可用时 A 轨自动选 native，A/B 同值）：

| 轨 | 钉法 | 含义 |
|---|---|---|
| fp16-A | `rhi::fp16_legacy_fp32 = true`（或 env `RHI_FP16_LEGACY_FP32=1`） | fp32 算 + fp16 存（路线 A） |
| fp16-B | `rhi::g_dx12_native_fp16_avail_override = 1` | 强制 DXC native（路线 B） |

**断言**：同一键的 A/B 两行 `max_abs` 不得恒等（恒等 ⇒ 轨道未生效，FAIL）；`fp16_native_keys == {conv2d, dense}`；`fp16_unsupported_keys == ∅`（13 键全部支持 fp16，cbs 走路线 A 存储核）。

## 7. 显存口径

`plan.memory` 对 office **恒为 0**：两个前端不传 shape（`src/AI/neural_network/v3/compile/lower.cpp:527` 的图输入 value、`:545` 的节点输出 value 都不带 shape）⇒ 槽全 `dynamic`、`peak_bytes=0`、`arena_bytes=0`；[memory_plan.md](./memory_plan.md) §5 已承认「lowering 未做形状传播时全部按动态登记」。

⇒ 显存验收**三路并列**，任何单路都不作结论：

| 路 | 取法 | 已知偏差 |
|---|---|---|
| 实测 | `compute_context::query_vram()` 前后差（`include/AI/neural_network/compute/compute_context.h:256`） | 含 DX12 池的 2 幂分桶与暂存池开销 |
| 池 | `compute_context::buffer_pool()`（`include/AI/neural_network/compute/compute_context.h:199`）→ `stats_summary()`（`include/rhi/buffer_pool.h:162`） | **`bytes` 只含 free+pending，不含活跃缓冲** ⇒ 不能当峰值 |
| 几何 | 按 config/connections 推算输入 + 输出 + 权重 | 单帧 ≈7.8 MB、两帧 ≈15.6 MB（1×3×640×640 conv2d 用例：输入 4.7 MB + 输出 3.1 MB + 权重 896 B） |

> **T6 增补（2026-11-22）**：三路之外 T6 又用了一个**只看相对差**的第四种取法——`compute_context::query_vram()` → DXGI `IDXGIAdapter3::QueryVideoMemoryInfo(Node 0, LOCAL)` 的 `CurrentUsage`，在**帧边界**（`run_frame` 计时窗口之外）单点采样。它**只适合同位置/同窗的两臂对比**，**不是帧内峰值**，也不能加进上面三路（`CurrentUsage` 是 OS 记账的本应用用量，`Budget` 是给本应用的预算而非设备容量）。T6 用它做的 eager/lazy 对照见 §11.6。

### 7.1 显存三路实测落盘（2026-11-21，T10.4 第 3 部分）

探针：`build\tests\Release\neural_network\t10_gpu_probe.exe --child=vram`（exit=0、3.1 s；输入 conv2d 1×3×640×640，**探针自身口径、不是 office bench 单帧**）。原行：

```
[VRAM] plan.memory.peak_bytes=0 arena_bytes=0 slots=2 （两前端不传播 shape ⇒ peak 不可用于显存口径）
[VRAM] 几何: 输入=4.7 MB 输出=3.1 MB 权重=896 B ⇒ 单帧≈7.8 MB 两帧≈15.6 MB
[VRAM] 参考（方案审计值，office 640 输入）: 输入 1×3×640×640=4,915,200 B；单帧 plan 值级峰值≈13,107,200 B；两帧≈26,214,400 B；权重 12,677,104 B
[VRAM] before                 total=7476346880 used=17256448 (16.46 MB) pct=0   pool: created=0 reused=0 pending=0 free=0 bytes=0
[VRAM] after-frame1           used=51736576 (49.34 MB)                          pool: created=5 pending=1 bytes=16777216
[VRAM] after-frame2           used=81162240 (77.40 MB)                          pool: created=8 pending=1 free=2 bytes=41943040
[VRAM] after-release          used=81162240 (77.40 MB) 不回落                   pool: created=8 pending=2 free=2 bytes=46137344
```

> **摘录与口径注**：①上块为**摘录**——探针对每条 `before/after-frame1/after-frame2/after-release` 状态分 `used` 与 `pool` 两行打印（此处并作一行），`参考` 行是方案审计值（`13,107,200 B ≈ 13.1 MB`、`26,214,400 B ≈ 26.2 MB`，十进制 MB）。②★ 本节的 **4.2× / 3.9× 是探针 `conv2d 1×3×640×640` 的几何口径**（几何单帧 7.8 MB / 两帧 15.6 MB），**不要直接套 office plan 的 13.1 MB / 26.2 MB 参考值**（那是方案审计的 plan 值级峰值，不是本次实测量；`plan.memory.peak_bytes=0` 仍不可作口径）。

| 路 | 实测（`before → frame1 → frame2 → release`） | 读法 |
|---|---|---|
| 实测（`query_vram` used） | **16.46 → 49.34（+32.88）→ 77.40（+28.06）→ 77.40 MB（释放后不回落）** | 含池的 2 幂分桶与暂存开销；**不回落**＝驻留到池上限 |
| 池（`stats_summary().bytes`） | **0 → 16.78 → 41.94 → 46.14 MB**；`created=8 pending=2 free=2` | `bytes` 只含 free+pending、不含活跃缓冲 ⇒ **不能当峰值**；`46.14 MB` 是释放后驻留 |
| 几何 | 单帧 ≈**7.8 MB**、两帧 ≈**15.6 MB** | 输入 4.7 + 输出 3.1 + 权重 896 B |

**倍率**：实测单帧 `+32.88 / 7.8 = ` **4.2×**；两帧累计 `+60.94 / 15.6 = ` **3.9×**。

**口径红线**：`plan.memory.peak_bytes=0`（office 两前端不传 shape）⇒ **不得用 plan 值验收或做预算**。**预算口径**：显存预算按「几何推算 × 4」估，并接受「释放后驻留至池上限」（上一版记的「≈几何 4× / 池驻留 46 MB」即本表的取整表述，数值以本表为准：单帧 **4.2×**、两帧 **3.9×**、释放后 `used` 77.40 MB 不回落、池 `bytes` 46.14 MB）。

## 8. 已知缺口

### 8.1 dense（T10.0b 已修复；余三类遗留）

**已修复（2026-11-20 19:45–19:46）**：`dense` 现走**手写 HLSL**，不再经 GLSL→HLSL 翻译。`include/AI/neural_network/gpu/shaders/dense_shader.h:409` 起新增 **9** 个 `k_dense_*_hlsl`——fp32 forward 在 `:409`，反向三核 bwd_input/bwd_weight/bwd_bias 在 `:443`/`:476`/`:509`，fp16-A 同四核在 `:537`/`:589`/`:636`/`:677`，native forward 在 `:711`；四个 `pick_shader` 调用点改按 `ctx.backend() == rhi::backend_type::directx12` 选源（`src/AI/neural_network/operators/dense_operator.cpp:401-409`/`:574-580`/`:625-631`/`:675-681`，判后端在 `:407`/`:580`/`:631`/`:681`）。19:48 探针批复跑：`dense` 六行（2 shape × 3 轨）全 `OK`。

**修复前症状（保留作根因记录）**：四调用点都传 `/*dx12=*/false`、`dense_shader.h` 无 HLSL，DX12 收到 GLSL ⇒ 翻译把 `[numthreads]` 挂到**首个资源声明**上（`layout(local_size_x = 256) in;` 被就地改写成 `[numthreads(256, 1, 1)]`，而该行位于 buffer 声明之前；翻译器实现见 `include/rhi/directx12/dx12_shader.h:587` 的就地 `replace` + 删尾随 `in;`）⇒ fxc 报 `(3,33) error X3000: syntax error: unexpected token ':'`；`GpuOperator` 不捕获该异常 ⇒ 生产路径同样 `0xC0000409` 终止进程（探针 19:06 批被整进程终止）。

| 遗留 | 内容 | 处置 |
|---|---|---|
| ① 反向无长期回归 | DX12 的 `dense` 反向三核只做了 `pick_shader` 改判与源码核对；`test_gpu_dense` 的 DX12 反向回归**未纳入长期门**（T10.1 文档轮未构建、未跑 ctest） | T10.3 开工前跑 `ctest -R "^test_gpu_dense"`；T10.4 把 dense 反向纳入 GPU 对拍报告 |
| ② fp16 native 只有 forward | `k_dense_forward_fp16_native_hlsl` 存在；反向三核只有 fp16-A（fp16 存 + fp32 算），**无 native 反向** | 记「部分覆盖」；反向 fp16 native 不在 T10 范围 |
| ③ 翻译器未修 | 未改 GLSL→HLSL 翻译器 ⇒ 其它算子若把 `layout` 写在首个资源声明前仍可能踩 | `attention` 的 4 个 dense-着色器调用点即同型（`src/AI/neural_network/operators/attention_operator.cpp:108`/`:162`/`:209`/`:257` 仍传 `/*dx12=*/false` 且 hlsl 实参是 GLSL）；另有既有失败 `test_rhi_dx12` 2 例（`(3,34)`/`(3,37)`）同根因，2026-11-20 裁定 c 已列为**既有失败豁免**（方案 §1.2）；是否单开一轮修翻译器仍是开放项（见方案 §10-2） |

### 8.2 GL：能力不足、暂不接

T10 **不做 GL**。三条缺口（审计结论）：

1. **`set_frame_count` 未实现**：基类返回 false（`include/rhi/context.h:146`），只有 DX12 override（`include/rhi/directx12/dx12_context.h:626`）。
2. **无三队列 / 无跨队列按帧在飞衔接**：GL 队列层没有 DIRECT/COMPUTE/COPY 的按帧登记。
3. **多帧在途未验证**：单帧 compute+fence 已具备（`begin_batch` `include/rhi/compute_shader.h:245`、`end_batch_submit` `:297`、`deferred` `:316`、`wait_deferred` `:332`，8 帧槽），但「多帧并发正确性」无实测。

后续补 GL 能力时，必须先补上面三条再谈纳入。

### 8.3 VK：占位，不进 AI compute

工厂已返回真实 `vk_context`（`include/rhi/vulkan/vk_backend.h:114`，`vkGetPhysicalDeviceFeatures2` 填 features），但设备接口仍有 **9 处 `not_implemented`**：`create_shader` / `create_pipeline_layout` / `create_graphics_pipeline` / `create_compute_pipeline` / `create_command_pool` / `create_descriptor_pool` / `create_swapchain` / `create_render_pass` / `create_framebuffer`（`include/rhi/vulkan/vk_device.h:187` 至 `:238`）⇒ AI compute 跑不了。T10.2 已修 C9（§3.2）：vk 失败不再挡路、不抛穿；AI compute 仍显式排除 vk（`vk=placeholder(excluded)`，§3.2），通用图形工厂的 auto 顺序保持 vk 位。

### 8.4 AI 路径整体未接三队列（不是 GL 独有问题）

所有后端上，AI 批处理都走软实现 `gl_submitter`：`compute_shader` 的帧槽 `frame_slot` 内队列是默认构造（`include/rhi/compute_shader.h:1750` → `include/rhi/command_queue.h:609` 的 `gl_submitter`）；`dx12_submitter` **只在 tests 构造**；DX12 侧文档明示「生产批处理路径（compute_shader 的 `batch_queue_`）仍走 `gl_submitter`」（`include/rhi/directx12/README.md:345`）。

⇒ 表述纪律：这是 **AI 路径**的缺口，不得写成「GL 与 DX12 三队列的差距」。T10 不改队列层。

## 9. 运行与取证

```
# ① 探针（设备矩阵 + 13 键 × 3 轨 + inflight + 显存；不进 ctest）
cmake --build build --config Release --target t10_gpu_probe
build\tests\Release\neural_network\t10_gpu_probe.exe
#   子进程日志：build/t10_probe_logs/child_*.log；汇总行 [SUM] rows=… child_fail=…

# ② 13 键对拍（T10.4 已落地；13 键双向集合断言）——一次跑 4 个 target：
cmake --build build --config Release --target test_gpu_parity_ops test_gpu_parity_fp16 test_gpu_parity_fallback test_gpu_dense_backward_dx12
ctest --test-dir build -C Release -R "^test_gpu_parity|^test_gpu_dense_backward_dx12" --output-on-failure
#   4/4 Passed、13.45 s（首跑）/ 13.71 s（修复后复跑，2026-11-21 13:46 批次）；无 DX12 ⇒ [SKIP] 无可用 GPU 上下文 + exit 77

# ②a T10.3 单帧 GPU 执行器（已落地；EXCLUDE_FROM_ALL，不进 ctest）
cmake --build build --config Release --target t10_3_gpu_exec
build\tests\Release\neural_network\t10_3_gpu_exec.exe both     # office ONNX+JSON + 13 键分流
build\tests\Release\neural_network\t10_3_gpu_exec.exe keys     # 13 键分流矩阵
build\tests\Release\neural_network\t10_3_gpu_exec.exe fp16     # fp16-A / fp16-B 两轨
build\tests\Release\neural_network\t10_3_gpu_exec.exe inflight # 顺序两帧
build\tests\Release\neural_network\t10_3_gpu_exec.exe syn      # 合成权重诊断档（ULP 归因）

# ②b T10.2 设备能力 / 回退语义用例（已落地）cmake --build build --config Release --target test_device_caps test_rhi_fallback_matrix
build\tests\Release\rhi\test_device_caps.exe          # CAP 行 + 能力键/探测断言；无 DX12 ⇒ [SKIP] exit 77
build\tests\Release\rhi\test_rhi_fallback_matrix.exe  # fallback_no_vk_throw 等 5 个回退矩阵用例
build\tests\Release\rhi\test_rhi_register_fallback.exe # C9 段已改：vk 失败不抛、全失败才抛

# ③ 性能（两干净窗；--device rhi vs --device cpu）
build\bin\Release\...\bench_inference_v1v2.exe --device rhi
#   取证：[BENCH-ENV] backend=… adapter=… driver=… ；powercfg /getactivescheme 窗前后各一次
```

### 9.1 `test_gpu_*` 测试矩阵、全量 ctest 与第 3 部分性能取证（2026-11-21，T10.4 第 1/2/3 部分）

**第 1 部分现状（31 条批次）**：31 个 `test_gpu_*` target **全部构建**（构建前 30 target/17 exe；T10.4 第 1 部分**补齐 13 个未构建 target 的 Release 构建**——HEAD 上这 13 个 target 均已定义，缺的是 exe（**17 exe → 31 exe**）——+ **1 个新增孤儿 target** `test_gpu_backward_routing`（HEAD 无 target，补后 **30 → 31 target**）⇒ **31 target/31 exe**；三条测试缺陷与 CMake 配方修复见方案 §6 T10.4），第 1 部分全量 `ctest -R "^test_gpu_"` 登记 31 条（第 2 部分新增 4 个 parity target 后现为 35 条，见下）。全量结果（31 条批次）：

| 项 | 结果 |
|---|---|
| `ctest -R "^test_gpu_" --output-on-failure` | **29 Passed / 2 Failed**（Total **920.12 s**，= 2026-11-21 **12:13 批次**；12:45 复核批次为 908.61 s，批次相关、属环境波动，只作诊断） |
| DX12 臂 | **全绿**（含 13 键 GPU 用例与 `test_gpu_cpu_benchmark_dx12`） |
| GL 侧失败 ①（2026-11-21 首现、未定性）：`test_gpu_batch_norm_fp16` 的 `bn_inference_on_vs_cpu_gl` | `n=8192 max_ratio=1.39491 超限=500/8192`——bound≈8.7e-5，实际误差≈**1 个 half ulp**；同 target 其余 8 例（含 DX12 原生 fp16）全过 |
| GL 侧失败 ②（2026-11-21 首现、未定性）：`test_gpu_cpu_benchmark`（GL **训练**臂） | loss 第 0 轮 28.879 → **245.57** 平台化，`rel<0.5` / `gpu.last<gpu.first-1.0` 失败；**同断言**在 `test_gpu_cpu_benchmark_dx12` 通过（367 s）。GL 设备实测 `AMD Radeon(TM) 610M` |
| 豁免依据 | 两例均按方案 §1 G5「GL 能力不足、暂不接」+ T10 **不含 GL 训练**（训练 GPU 属 T10.5 三期）豁免；方案 §1.2 已登记证据行（**2026-11-21 全量 ctest 首现、根因未定性**：9/9 台账未区分 Release/Debug，不能排除并行会话 GL/rhi 未提交改动或 GL 设备差异）；**仍须在 ctest 汇总里如实列出**（29/2 全照登） |

**第 2 部分（13 键对拍）已落地（2026-11-21）**：新增 **4 个 ctest target**——`test_gpu_parity_ops`（13 键 × {fp32, fp16-A, fp16-B} + 12 行回退档 + 13 键双向集合断言）、`test_gpu_parity_fp16`（A/B 钉轨 + `fp16_native_keys`/`fp16_unsupported_keys` 计数断言）、`test_gpu_parity_fallback`（混合计划真实回退 / 失败回退计数 / DXC 不可用）、`test_gpu_dense_backward_dx12`（dense 反向 64 轮无漂移）。`ctest -C Release -R "^test_gpu_parity|^test_gpu_dense_backward_dx12"` ⇒ **4/4 Passed、13.45 s（首跑）/ 13.71 s（修复后复跑）**（13.45 s = 实现轮批次，13.71 s = 修复轮 13:46 复跑批次 `build/t10_4_fixp_ctest_final.log`；断言强度修复见 §11.5）；`ctest -N -R "^test_gpu_"` 现登记 **35** 条（= 第 1 部分 31 + 本轮 4）。实测摘要：13 键 `probe_key_set=13 tested=12 skipped=0 na=1 union=13`（双向集合断言 PASS）；表行 `PASS=44 FAIL=0 SKIP=0 N/A=1`（2026-11-21 批次为 43/0/1——cbs 的 fp16-A 行当时 SKIP；自 T6 起 cbs 有 fp16 存储核，该行改实跑 ⇒ 44/0/0）、回退档 **12 行全 `memcmp=0`**；fp32 worst `max_abs=8.345e-7`（`dense@(4,256)`）/良态 ULP **92**；fp16-A worst **2.096e-3**、fp16-B worst **2.135e-3**（均 ≤5e-3）；`PINNED_OK`、`fp16_native_keys={conv2d,dense}`、`fp16_unsupported_keys=∅`。dense 反向 64 轮：`|last-first|=0`、`span=0`、`increasing_steps=0/63`、`∇x bit_same_as_first=64/64`、前向 worst `9.53674e-7`。细节与 13 键逐行表见 [parity.md](./parity.md) §12。

**bench 只作诊断、不作性能门证据**：两个 bench 合计占全量 **≈876 s**（`test_gpu_cpu_benchmark` 509 s + `test_gpu_cpu_benchmark_dx12` **367.44 s**，与总耗时 920.12 s 同批读数）；**批次说明**：`920.12 s / 509 s / 367.44 s` = **2026-11-21 12:13 批次**，`908.61 s / 494.75 s / 369.92 s` = **12:45 复核批次** ⇒ **批次相关、属环境波动，只作诊断，不作 §8 性能门证据**；其中 dx12 臂单跑 367 s，且测量窗口不干净 ⇒ 性能证据按方案 §8 的「两干净窗 + `[BENCH-ENV]` 取证」另做，**`test_gpu_cpu_benchmark_dx12` 的耗时不作性能门证据**。

**bench 的运行目录**：两个 bench 用仓库根相对路径加载 `examples/ai_cli/tools/res/datasets/123.ndjson`，`add_test` 必须带 `WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}`（`tests/ai/neural_network/CMakeLists.txt`，另有 `TIMEOUT 1800`）；缺省 cwd 下会以 `NDJSON 文件不存在` 硬失败。**同一约束适用于第 3 部分的 `bench_inference_v1v2`**：它同样以仓库根相对路径取资产 ⇒ 手工跑时 `WORKING_DIRECTORY=仓库根`，否则硬失败。

**第 3 部分（性能取证）已落地（2026-11-21）**：两干净窗 office bench（W2/W3）+ 显存三路（§7.1）。证据 = `build/t10_4_bench_env.txt`（电源/常驻进程/逐窗臂时长与退出码/口径限制/显存原行）、`build/t10_4_bench_summary.txt`（逐臂 fps/e2e/比值/VERDICT 原行解析）；逐臂表与相对值全表在方案 `docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md` §6 T10.4「第 3 部分已完成」块。

**命令**：`bench_inference_v1v2.exe --graphs office --tiers real,latency --frames 30 --latency-frames 200 --rounds 1 --warmup 10 --round-warmup 2 --input-hw 160 --assert`（RHI 臂仅追加 `--device rhi`；每窗 4 臂交替 `cpu_1 → rhi_1 → cpu_2 → rhi_2`）。开窗前做过陈旧 exe 定向重建（只重建该 target、未改源码/CMake）。

**作废窗与作废理由（重做 2 次才拿到两干净窗）**：

| 窗 | 时间 | 结果 |
|---|---|---|
| W1 | 13:52:33–14:07:24 | **作废：厂商软件自切电源方案**——Turbo→Silent 自切 3 次（13:56:46 / 14:00:23 / 14:04:01），且 14:00:27 的 cpu2 起点实测 Silent ⇒ 按方案 §8 作废 |
| W1b（重做 #1） | 14:08:03–14:29:24 | **作废：热漂移**——同窗两组相差 1.8–2.1×（latency V1 `e2e_p50` 235.7→312.6 ms、real V1 6.94→3.28 fps） |
| W2（重做 #2） | 14:29:58–14:46:26 | **干净窗 A**：300 s 冷却、每臂前后 `build_procs=none`、电源采样全 Turbo（1 次回钉） |
| W3 | 14:47:09–15:02:57 | **干净窗 B**：与 W2 同协议（1 次回钉） |

**两干净窗结论**（同窗相对值）：
- **V1 走 GPU＝正收益**：RHI/CPU real **1.52–1.82×**、latency `e2e_p50` **0.50–0.63×**（延迟更低）；
- **V2 走 GPU＝负收益**：RHI/CPU real **0.54–0.70×**，且 RHI 臂内 `V2/V1` 的 latency `e2e_p50` **1.60–2.12×**（更差）⇒ RHI 臂 `throughput_v2_over_v1` 仍 FAIL（既有现象，本轮不改阈值）；
- **V3 臂恒 CPU**：`run_v3_round` 的执行体是 `v3run::Session`、bench 内无 `GpuExecSession`，`tests/ai/neural_network/bench_inference_v1v2.cpp:1411` 的 `[BENCH-ARM-STATE]` 硬编码 `device="CPU"` ⇒ V3 的 RHI/CPU ≈0.94–1.01 只是同一 CPU 路径的重复测量，**本 bench 给不出 V3 的 GPU 相对值**（缺 V3 GPU 臂，转方案 §10 挂账第 10 条；**2026-11-22 已关闭**——T3 补上 V3 GPU 臂，`--device rhi` 时两臂走 `GpuExecSession`，见 §9.3；本行保留为 2026-11-21 批次实测记录）；
- **退出码**：W2 CPU 臂 exit 2（`throughput_v2_over_v1=2.327 / 2.294 需 ≥2.5`）、W3 CPU 臂 exit 0（`2.565 / 2.544` PASS）；四窗 RHI 臂全 exit 2（V2 两项 FAIL）。

**`[BENCH-ENV]` 原行（`tests/ai/neural_network/bench_inference_v1v2.cpp:375` RHI 档 / 同文件第 394 行 CPU 档）**：

```
[BENCH-ENV] backend=CPU cpu_brand="AMD Ryzen 9 9955HX 16-Core Processor" hw_threads=32 physical_cores=16 pool_core_threads=32 simd_gemm=AVX-512 avx512=1
[BENCH-ENV] backend=RHI(DX12) available=1 adapter="NVIDIA GeForce RTX 5060 Laptop GPU" driver="unknown(AMD Radeon(TM) 610M)" hw_concurrency=32 debug_layer="OFF"
```

**口径缺口**：①`[BENCH-ENV]` **不含电源方案字段** ⇒ 电源证据以 `build/t10_4_bench_env.txt` 的 `powercfg /getactivescheme` 逐窗记录为准（开窗前显式切 Turbo `6fecc5ae`、收尾恢复 Silent）；②`driver` 取到的是 `unknown(AMD Radeon(TM) 610M)`——DXGI 版本匹配未按名字命中即回退**首适配器**（同文件第 355–357 行），而实际 DX12 适配器是索引 1 的 RTX 5060 ⇒ **该字段不可信、不得作驱动版本证据**；③bench 不输出显存（源码无 vram / `query_vram` / `stats_summary`）⇒ 显存走 §7.1 的既有探针。

### 9.2 性能：已知负结果（不是门，2026-11-21）

**demo 编译预算 `budget` 4 → 32 的负结果**：单帧 **3158 → 3055.5 ms（≈1.03×，tests 同目标同输入差值法）⇒ 实质无提速**；线程扫描 8/16/32 全平；CPU 单帧 3.08 s ≈ **2.8 GFLOPS**（yolov8n 单帧 ≈8.7 GFLOP ÷ 3.08 s；R9 9955HX fp32 140 GFLOPS 口径 ≈2%）、DX12 单帧 0.42 s ≈ **21 GFLOPS**（同口径 ≈0.2%；该 0.42 s 为 demo GPU 臂观测值，**非 bench 口径**——同目录 bench 臂 4.47 s/帧含 111 次逐节点对拍开销）。**来源补注**：`140 GFLOPS` = **用户提供的 R9 9955HX fp32 理论值，仓内无源码出处**；`0.42 s/帧`（DX12）= **demo GPU 臂观测（质量轮临时检查点，非 bench 口径）**。⇒ 瓶颈不在 bitmap 列块并行上限，须先 per-node 剖析（CPU wall + DX12 timestamp）再定优化面。**该结论登记为已知事实**，方向与范围见方案 §10「下一专项：执行器性能（未立项，T10 之后另开会话）」；本手册不据此改任何门。

**skip 约定**：无可用的 GPU 上下文时，**实际输出**为 `[SKIP] 无可用 GPU 上下文: <last_error>` 并以 **exit 77** 结束（探针 `tests/ai/neural_network/v3/probe/t10_gpu_probe.cpp:1664-1666`；汇总处再打印 `[SKIP] 无可用 GPU 上下文（DX12/GL 均不可用）⇒ 退出码 77`，`:1838-1841`）。T10.4 的 GPU 用例**沿用同一串与同一退出码**（新约定，替换早先草案里的 `[SKIP] no dx12`）。T10.2 的 `test_device_caps` 按自身口径打印 `[SKIP] no dx12 (feature_level unavailable)` 并 exit 77（CMake `SKIP_RETURN_CODE=77`，见 §2.3）。该分支已实现，但**未在无 GPU 机器上验证**（见 §10 第 2 行）。

### 9.3 bench 的 V3 GPU 臂（T3 接线）与单帧取证（T5）（2026-11-22，第 3 棒）

> **轮次读法（S4 修正）**：本节把**两件不同轮次的事**放在同一节：**T3** = 给 bench 补 V3 GPU 臂的**代码接线**（`run_v3_round_gpu`）；**T5** = 2026-11-22 的**单帧取证**（`old/t5_logs`）。两者同批落地但轮次不同——**不得**把 T3 的接线记录当成 T5 的性能结论，也**不得**把 T5 的绝对秒数当作 T3 的验收数。T6 的惰性镜像结果不在此节，见 **§11.6**。
>
> 依据：方案 `docs/compose/plans/2026-11-21-v3-executor-perf-profiling.md` §4.1（裁定 C/D）、§6 T3/T5；数字全部取自 T5 报告 `old/t5_logs/T5_evidence.md`（已 PASS）与 `build/d1v3_logs/`、`old/t5_logs/runs/` 控制台原文。判读口径：时序只用**交替 A/B 比值**，绝对秒数仅参考并标注窗口质量（C11）。

**T3 接线（bench 补 V3 GPU 臂，已落地）**：`bench_inference_v1v2 --device rhi` 时 V3 两臂改走 **`GpuExecSession`**（`run_v3_round_gpu`，顺序单帧，`effective_inflight=1`）；`--device cpu` 时仍走 `v3run::Session`，读数与改动前逐字一致。**臂名保持 `V3-manual` / `V3-ONNX` 不变**，设备事实由三行自证（原文见 `old/t5_logs/runs/on_gpu_1/console.log` 第 64/65/71 行）：

| 项 | 原行（`on_gpu_1`） |
|---|---|
| 臂名 + 设备自证 | `[BENCH-ARM-STATE] … arm=V3-manual device="dx12"`（`arm=V3-ONNX device="dx12"` 同） |
| 执行体 + 选项 | `[BENCH-V3-GPU-CFG] … exec=GpuExecSession(sequential,single-frame) compare_per_node=0 fp16=0 fp16_track="A" available=1` |
| 计数合计 | `[BENCH-V3-GPU-COUNT] … frames=3 measured=3 failed=0 gpu_nodes=111 cpu_nodes=0 fallback_nodes=0 single_device_calls=96 multi_device_calls=15 downloads=111 frame_uploads=0 zero_gpu_frames=0 compare_per_node=0` |

`compare_per_node=false` 是**硬编码**（不可配）：缺省 `true` 会在同一帧再跑一遍纯 CPU 参考，把读数污染成「GPU 帧 + 全 CPU 帧」（T10.4 的 4.47 s/帧教训，方案 §5）。无可用 GPU ⇒ `[SKIP]` + **exit 77**，**不静默退化**成 CPU 臂（`gpu_nodes==0` 另置 abort，不冒充 GPU 读数）；该分支为代码走查，本机是 DX12 真机、未触发（同 §10 第 2 行）。

**T5 实测（office@640、`--tiers latency`、3 帧）**：640 下 DX12 可用（`available=1`），**未触发 `[SKIP]` / exit 77**。

| 项 | 实测（`on_gpu_1`，ON profile） |
|---|---|
| `gpu_nodes` / `cpu_nodes` / `fallback_nodes` | **37 / 0 / 0** 每帧（3 帧累计 111 / 0 / 0） |
| `single_device_calls` / `multi_device_calls` | **32 / 5** 每帧（累计 96 / 15） |
| `downloads` / `frame_uploads` | **37 / 0** 每帧（**T5 时的行为 = 改前 eager 口径**；T6 惰性镜像后已降到 **1 / 0**，见 §11.6） |
| 每帧传输（帧级恒定，T5 = eager 口径） | H2D **8,410,112 B（8.0 MB）** / D2H **69,145,600 B（65.9 MB）**（T6 惰性后 D2H **4,838,400 B/帧**，§11.6） |
| V3-manual 单帧 frame p50 | **195.688 ms**（干净窗 `on_gpu_1`，**T5 历史读数**）/ **592.134 ms**（污染窗 `on_gpu_2`） |
| V3-manual 单帧 frame p50（**当前口径**） | 融合 arm **148.544 ms**（`old/t6_fusion_arm/runs/gpu_f1_1/console.log`）；未融合对照 **188.420 ms**（`gpu_f0_2`，同批）。195.688 ms 为 **T5 历史值**，只作锚点、**不得相减** |

**同窗比值（口径必须先读）**：`[BENCH-V3-GPU-RATIO]` 的 `v3manual_lat_over_v1` = **0.646**（`on_gpu_1`）/ **0.666**（`on_gpu_2`），OFF 臂 **0.914**（`off_gpu_1`）。该比值的公式是 **`v3.e2e_p50 / v1.e2e_p50`**（V3 顺序执行 ⇒ `e2e == frame`），分母是 V1 的 **e2e**（`on_gpu_1` = 302.866 ms），**不是** V1 frame（272.399 ms，相除得 0.718）⇒ **`e2e` 与 `frame` 两种口径不得混比**：比值一律取 e2e 口径，frame 口径只用于与 `[BENCH-MED]` / `[BENCH-V3-GPU-FRAME]` 对行。

**与 V2 的关系（不足以定论）**：同窗 `[BENCH-MED]` 的 **frame** p50 —— `on_gpu_1`：V2 **293.258 ms** vs V3-manual **195.688 ms**（V3 更快）；`off_gpu_1`：V2 **261.379 ms** vs V3-manual **272.539 ms**（V3 更慢）。**两个方向都出现** ⇒ 同窗数据**不重现**「V3 GPU 明显慢于 V2 GPU」。但每臂只有 3 帧、`off_gpu_1` 无 profile、`on_gpu_2` 全程 20–48% 背景负载（窗口质量见 T5 报告 §1）⇒ **不足以定论**，需**同窗更大样本的交错 A/B**。

**与 CPU 的对比（0.085× 是跨设备比值，不是同设备加速）**：195.688 / 2309.5 = **0.085×**（DX12 约为同阶段 CPU 单帧的 1/11.8），方向满足方案 §2 的「DX12 不慢于同阶段 CPU」。⚠ 三点限定：①这是**跨设备**比值，不是同设备加速比，也不是同窗 A/B（CPU 的 2309.5 ms 是 4 次 ON 的均值、GPU 的 195.688 ms 来自 `on_gpu_1`）；②`1.5–1.0 s` 是 **CPU 阶段带**，不适用于 DX12；③`3.08 s` 也不是 DX12 的基线。**④（2026-11-22 补）两个数都是 T5 历史读数**：CPU 侧在 T6 的 BN 修复后已降到 276 ms 量级 ⇒ 该 0.085× **不能与 T6 之后的 CPU 数重算**（见 [executor.md](./executor.md) §10.3 ⑤）；GPU 侧 T6 惰性镜像后的同窗比值另见 §11.6。**⑤（本轮补）GPU 侧也已换代**：当前 GPU 单帧 **≈150 ms**（融合 arm `frame_p50_ms=148.544`，未融合同批对照 188.420 ms，`old/t6_fusion_arm/runs/`）⇒ 0.085× 这个比值**两端的分子分母都是历史值**，本页不再用它做任何结论；如需跨设备比值，须在**同一窗口**重测 CPU 与 GPU 两臂。

**证据边界（裁定 D，T4 修正过期证据）**：旧表述「`v3_profile.json` 的 `timeline` 恒 `[]`、`attach_rhi_timeline()` 全仓无调用者」已过期——惰性挂接已存在：`timeline_begin_frame()` 每帧起点尝试 `attach_rhi_timeline()`，经 `set_timeline_sink()` 装 sink（`src/AI/neural_network/v3/run/profile_layer.cpp:578-586,660-670`），执行器帧起点经 `V3PROF_TL_BEGIN_FRAME()` 驱动。时间轴是否非空取决于 `rhi::debug::get_perf_timeline()` 的 resolver 是否可用及是否有 active layer：DX12 + 开态可产出，否则保持空数组、不假装可用。GPU 侧证据仍以 `frame_ms`、`downloads`、上传/下载字节数为主；用时间轴前先确认 resolver/layer 两态（两层同开不变量见 `tests/debug/test_joint_debug_layer.cpp`）。已能读出的：

- 帧时间 **99.6%** 落在逐节点 wall 上（未计入部分 <0.4%，T5 报告 §6）；
- **65.9 MB / 196 ms ≈ 0.35 GB/s**，远低于 PCIe 上限 ⇒ **字节量不是时间主项**；
- ⇒ 可疑点是 **37 次节点级 `submit→wait` 的固定开销**（证据强度：**中**；要升级成「GPU 在等」必须补时间轴）。
- **T6 后仍成立**：惰性镜像只把「每次 submit 之后的那次 D2H」从 37 次压到 1 次，**节点级 `submit→wait` 的次数仍是 37 次/帧**——所以这条推断的时间轴缺口没有因 T6 消失；反过来，T6 的同窗收益（0.62–0.73，§11.6）**部分**证明了「逐节点下载确实占时间」，但**仍不能**把它拆成「固定开销 vs 数据搬运」两半。

**下一步建议（2026-11-22 已由 T6 落地，本行保留为目标记录）**：先让**中间张量驻留、帧末一次取回**（把 `downloads` 从 37/帧压到 1/帧量级），用 `downloads` 计数 + `frame_ms` 比值验证收益，**再**谈命令批。**T6 M1（惰性 CPU 镜像）已完成这一步**：最终二进制同窗交错 A/B（eager→lazy，4 跑 2 对）manual 比值 **0.663 / 0.617**、ONNX **0.729 / 0.656** ⇒ **0.62–0.73**，`downloads` 37→**1**/帧、D2H 69,145,600→**4,838,400 B/帧**、输出 `memcmp=0`、`plan_hash` 不变。**命令批（T6 M2）已试验、整帧负结果、默认关闭**（同窗 on/off 约 **2×**、fp32 帧内 `flushes=0` 位级通过；根因与子批探索见 **§11.7**）。全部口径与证据见 §11.6 / §11.7。

**160 / 640 的关系**：T5 的可用性结论在 **640** 取得（`available=1`、exit 0，未出 `[SKIP]`/77）；T3 的历史验收批次用的是 **`--input-hw 160`**（`build/d1v3_logs/t3_final_gpu*.out`：`arm=V3-manual device="dx12"`、`compare_per_node=0`、`gpu_nodes=111`/3 帧、`cpu_nodes=0`、`fallback_nodes=0`），质量轮另做过独立的 **200 帧**长跑（`gpu_nodes=7400 = 200 × 37`、`cpu_nodes=0`、`fallback=0`）。两批输入边长不同、**数据不可互相换算**，只作「V3 GPU 臂在两种边长下都可用」的存在性证据；绝对秒数跨窗不可比。

## 10. 残余风险与待裁定

| # | 项 | 状态 |
|---|---|---|
| 1 | 显存实测约为几何 4×、释放后池驻留 | 已计入预算口径（§7），不接受「按 plan 值验收」；**实测值已精确落盘**（§7.1：单帧 4.2×、两帧 3.9×、释放后 `used` 77.40 MB 不回落、池 `bytes=46.14 MB`） |
| 2 | 无 DX12 机器的行为 | **已裁定（2026-11-20 d）**：对拍/bench 类**硬失败**（非 0 退出、不产出报告行）；普通单测 **skip(77)** 并打印原因。T10.2/T10.0 的 skip 分支已按此实现（`test_device_caps` 打印 `[SKIP] …` + `return 77`，CMake `SKIP_RETURN_CODE=77`；探针沿用 `[SKIP] 无可用 GPU 上下文: <last_error>` + exit 77，§9）。**仍缺**：无 GPU 机器的真机验证（本机为 DX12 真机） |
| 3 | 验收机型/驱动固定 | **已裁定（2026-11-20 e）**：固定本机 `NVIDIA GeForce RTX 5060 Laptop GPU` + 当前驱动；每轮 bench/对拍必须落 `[BENCH-ENV]`（adapter/driver）取证；**换机则旧数据作废重测**。仅「驱动版本登记到哪份台账」未定 |
| 4 | 性能两干净窗的时长/重复次数/进程黑名单 | 协议细目**仍未裁定**；**2026-11-21 已按临时协议取到两干净窗**（每窗静置 300 s ≥ 60 s 下限、4 臂交替、1.5 s 电源采样 + 回钉、`build_procs=none` + 电源全 Turbo 为干净判据），见 §9.1 第 3 部分与方案 §6 T10.4 |
| 5 | `attention` 同型缺口 | 记录在案（§8.1），不在 T10 范围；dense 的 HLSL 已可直接复用（只需把 4 个调用点的 `dx12` 实参与 hlsl 实参改对） |
| 6 | **链级 ULP 是否设门、链级 fp16 是否设门** | **已裁定（2026-11-20 22:50）**：①容差门**只卡算子级**——官方门 = T10.4 的 13 键逐算子对拍；链级（整网 37 层）`max_abs` 仍设门（fp32 ≤1e-4；fp16 按算子级口径不设链级门），**链级 `max_ulp` 只作诊断、不设门**（理由：5e-2 处 256 ULP ≈ 9.5e-7，比 1e-4 门紧约 100×，两条子门在链级不自洽）。②**fp16 只按算子级验收**（`max_abs ≤5e-3`、ULP 只打印、双参考以 CPU fp32 判定）；**链级 fp16 不承诺**（实测累积到 0.25），只记录 + 计数，不当门；混合精度策略**另立任务**。落点：§4.2 层级表、§11.4 |
| 7 | 链级 fp16 混合精度策略（哪些层留 fp32） | **未立项**；须先补 T10.4 的算子级门再谈（§4.2 裁定 b） |
| 8 | GPU **逐节点同步/下载的固定开销未用时间轴证实** | 裁定 D 的余留（§9.3）：旧表述「`timeline` 恒 `[]`、`attach_rhi_timeline()` 无调用者」已过期（T4 修正：惰性挂接已存在，见 `src/AI/neural_network/v3/run/profile_layer.cpp:578-586,660-670`），时间轴仅在 resolver + active layer 两态齐备时非空；「每帧 37 次节点级 `submit→wait` 是时间主项」此前只是**中强度推断**；带宽一侧已排除（65.9 MB / 196 ms ≈ 0.35 GB/s）。**另需确认 `downloads` 的语义**——它是否确实「每节点取回中间张量」要与 T2 的字段定义、§7 的显存口径对齐，这同时决定「中间张量驻留 / 帧末一次取回」能省掉多少 D2H。**2026-11-22 T6 部分关闭**：①`downloads` 语义已定死 = 「帧内**真实发生**的执行器层 D2H 次数」（改前 ≡ `gpu_nodes` = 37/帧；T6 惰性后 = `plan.outputs` 数 + 回退前/回退时补的镜像数 + `compare_per_node` 轨道，office@640 为 **1/帧**），T5 台账与 bench 硬门继续用它；②「中间张量驻留 / 帧末一次取回」**已落地并实测**（§11.6：同窗 0.62–0.73、输出 `memcmp=0`）；③**仍未关闭**的是**时间轴本身的实测取证**——需在 DX12 + 开态确认 resolver/layer 两态齐备后再据时间轴判断 GPU 在算还是在等 |
| 9 | **V3 GPU 与 V2 GPU 的相对快慢不可判定** | 同窗 `[BENCH-MED]` 的 frame p50 出现**两个方向**（`on_gpu_1` V2 293.258 / V3 195.688；`off_gpu_1` V2 261.379 / V3 272.539），每臂仅 3 帧、`off_gpu_1` 无 profile、`on_gpu_2` 全程 20–48% 背景负载（§9.3）⇒ 需**同窗更大样本交错 A/B**；在此之前不得据此排 V2/V3 优劣 |

> 原第 5 行「`dense` 补不上时的 GPU 占比措辞」已随 T10.0b 落地**关闭**（§8.1：dense 六行全 `OK`，不存在「补不上」分支）。

## 11. T10.3 单帧 GPU 执行器（已落地）

> 落地时间：2026-11-20（实现轮）。代码：`include/AI/neural_network/v3/{compile/gpu_device_plan.h,run/gpu_executor.h}` + `src/AI/neural_network/v3/{compile/gpu_device_plan.cpp,run/gpu_executor.cpp}`；验收探针 `tests/ai/neural_network/v3/probe/t10_3_gpu_exec.cpp`（目标 `t10_3_gpu_exec`，`EXCLUDE_FROM_ALL`、不进 ctest）。方案 §6 T10.3 的质量门逐条取证见本节末表。

### 11.1 后端字段：进 plan、不进 hash

| 项 | 实现 | 为什么不直接扩 `OperatorDesc::backends` |
|---|---|---|
| `PlanNode::backend` | `include/AI/neural_network/v3/compile/exec_plan.h`（`"cpu"`/`"dx12"`，空 = cpu） | — |
| 编译期判定 | `src/AI/neural_network/v3/compile/compile.cpp`：`gpu_backends` 含 `dx12` **且** 该节点位图整数 `cost > 0` ⇒ `dx12`，否则 `cpu`（成本模型纯整数，跨进程确定） | — |
| 能力声明 | `registry.h` 新增 `OperatorDesc::gpu_backends`；`lower.cpp` 的 `gpu_capable_key()` 登记 v1 有 GPU 入口的 **12** 键（`activation/batch_norm/c2f/concat/conv2d/conv_bn_silu/dense/detect_head/max_pool2d/silu/sppf/upsample`；`dfl_anchor` 无入口） | `backends` 进 `RuleSetVersion` 快照（`src/AI/neural_network/v3/registry/registry.cpp:247-249`），而 `rule_set_version` 进 `canonical_json` ⇒ **扩 `backends` 会改所有 plan_hash**，直接违反 G7。故与 `block_kernel_kind`/`shared_state` 同口径：新字段不入快照，`backends` 原样保留 `{"cpu"}`；`registry.cpp` **零改动** |

**实测（2026-11-20，本机 RTX 5060 Laptop / DX12 12_2）**：

- `test_plan_repro` **4/4 PASSED**，`[repro] plan_hash=dc1972e3b1876bbb`（合成图基线不变）；
- office ONNX 与 JSON 同一注册表 + `thread_budget=4`：两臂 `plan_hash=bb0067336ec62d80`（= 方案台账 parity 注册表值）；
- 字段级不变性：同一 plan 把全部节点 `backend` 改成 `"cpu"` → `bb0067336ec62d80`、全改 `"dx12"` → `bb0067336ec62d80`，且 `canonical_json()` 中**不含** `"backend"` 键 ⇒ `INVARIANT_OK`；
- 另两值复核（**改动后重新链接**的 `run_yolov8.exe`，mtime 22:09:48）：demo `--v3 --entry onnx --model yolov8n-office --threads 4` 与 `--entry json --model yolov8n-office-old` 均 `plan_hash=041c8bda42cf7007`（`rule_set_version=680b0be2f26cef6b`，未变）；`test_frontend_json` 的 `[json] plan_hash(nofuse)=9e329b572655bcbb`（既有 exe 复核）。加上 `registry.cpp` **零改动** + 新字段不进快照，RuleSetVersion 逐字节不变 ⇒ 三值均不受本改动影响。

> **T9 台账换代（融合缺省开）**：上面这段的 `041c8bda42cf7007` / `680b0be2f26cef6b` 是 **T9 之前**的生产装配口径（注册表无融合规则）。T9 起 demo/acceptance 装配点显式注册 `ensure_builtin_fusion_rules` ⇒ office 37→23，同两条命令实测为 **demo（budget=32）`994217e5d4df800d` / `rule_set_version=a2065fe544f6ef8f` / `bitmap_version=8a4c6bbd819af8ed`**、**acceptance（`--threads 4`）`f8efbc7059e7284a` / `bitmap_version=35fc1a0fc5b372a8`**、`nodes=23`。**未变**：`dc1972e3b1876bbb`（`test_plan_repro` 4/4）、`bb0067336ec62d80` + `00d2fec441a14819`（office onnx-parity 臂，其注册表不含融合规则）、`9e329b572655bcbb`（frontend_json nofuse）、bench 两档 `5952f002b21f1ab6`/`1d023c569bc19417` 与 `bb0067336ec62d80`/`00d2fec441a14819`（bench 侧 `opts.enable_fusion = fusion_arm` 是显式赋值，缺省翻转对它无影响）。

### 11.2 后端计划与帧结构

| 项 | 口径 |
|---|---|
| `build_gpu_device_plan(plan)` | 只认 `compute_context::backend() == directx12`；否则整计划 CPU（`gpu_plan_fallback=1`）。逐节点路由：`plan_backend` / `exec_backend` / `arity` / `multi_entry`（arity>1）/ `gpu_entry`（`GpuOperator` 且 `supports_gpu()`）/ `reason`（`gpu_plan_fallback(...)`、`plan_backend=cpu`、`no_gpu_entry`） |
| 设备自证 | `GpuDevicePlan::device_summary` 一行：`backend=directx12 adapter="NVIDIA GeForce RTX 5060 Laptop GPU" feature_level=12_2 fp16_native=1(dev=1,compiler=1) compute_queue=1 ssbo=1099511627775 vram=8281653248` |
| 帧结构 | **GPU 槽 = `plan.memory` 槽号**：每槽一份 `Tensor`（CPU）+ 一份 `GpuTensor`（GPU），`slot_of_value_` 由 `plan.memory.slots` 建，别名复用沿用计划；无第二套编号 |
| 权重 | `upload_weights()` 在 `bind_weights` 之后调用一次：逐节点 `set_compute_device(RHI)` + `warm_prologue_params(LayoutKind::image)`；帧内不再上传、跨帧共享（office 实测 `weight_resident_nodes=37`，帧内 0 次权重上传） |
| 帧数据承载 | GPU 节点成功后把 `ComputeOutput::gpu`（**返回值**）`share_buffer()` 写进该槽，并下载一份 CPU 镜像（逐节点对拍/回退消费者/最终输出用）。**T6 起 CPU 镜像改为按需物化**：只有 `value ∈ plan.outputs`、回退前给输入槽补镜像、`compare_per_node`、以及白名单外算子调 GPU 前保守物化输入镜像四种时刻才下载（§11.6），其余中间张量只驻留 `gpu_slots`。**不读 `gpu_output_cache_`**：证据命令必须含未跟踪文件——`git grep -n --untracked "gpu_output_cache" -- src/AI/neural_network/v3 include/AI/neural_network/v3`（等价 `rg -uu`）只回 **3 条注释**（`include/AI/neural_network/v3/run/gpu_executor.h:13`、`src/AI/neural_network/v3/run/gpu_executor.cpp:9`、`src/AI/neural_network/v3/run/gpu_executor.cpp:355`，均为「禁止读/不读」的注释），**v3 树内仅注释提及、无代码读取**。旧的 `git grep`（不带 `--untracked`）对本轮 4 个未跟踪新文件是盲区，零命中不构成证据 |

### 11.3 分流、回退与异常降级（可证计数）

`GpuFrameStats` 逐项计数（`run::GpuExecSession::run_frame` 返回值）：

| 计数 | 含义 | office ONNX 实测 | office JSON 实测 |
|---|---|---|---|
| `single_device_calls` | 走 `forward_device` 的节点调用数 | 32 | 32 |
| `multi_device_calls` | 走 `forward_multi_device` 的节点调用数 | **5**（4×`concat` + 1×`detect_head`，与 plan 中 arity>1 节点数一致） | **5** |
| `gpu_nodes` / `cpu_nodes` | 结果由 GPU 产出 / 实际走 CPU 路径 | 37 / 0 | 37 / 0 |
| `gpu_plan_fallback` | 整计划未进 GPU | 0 | 0 |
| `no_gpu_entry_nodes` | 计划级 CPU 节点（无入口/未选 dx12） | 0 | 0 |
| `gpu_exception_fallback_nodes` | GPU 调用**抛异常** ⇒ 该节点回退 CPU | 0 | 0 |
| `gpu_fail_fallback_nodes` | GPU 返回 `failure`/空输出/下载失败 ⇒ 回退 CPU | 0 | 0 |
| `gpu_internal_cpu_nodes` | 算子内部返回 CPU 结果（自身回退） | 0 | 0 |
| `weight_resident_nodes` / `downloads` | 权重驻留节点数 / 帧内激活下载（**本表是 T10.3 改前 = eager 口径**；T6 惰性镜像后 `downloads` 为 **1/帧**、`deferred_nodes=36`，见 §11.6） | 37 / 37 | 37 / 37 |

**13 键分流自证**（`t10_3_gpu_exec keys`，逐键最小计划）：`concat`、`detect_head` 走 `multi_device`，其余 10 个可执行单输入键走 `single_device`；按键分类为 **11 单输入 + 2 多输入**，运行期计数 **single=10 / multi=2**——差额 1 为 `dfl_anchor`（编译期常量折叠、无算子实例与节点，**0 次派发**，记 N/A）。任务书写的 `single==11` 只在「按键分类」口径成立；运行期不可能为 11（dfl_anchor 不执行）。

**回退位级承诺（实测）**：`[MEMCMP] 回退档(整计划 CPU，backend 全 cpu) vs 全 CPU Interpreter: outputs=1 bytes=4838400 memcmp=0`（ONNX 与 JSON 两臂同值）；`fallback_rows=0 fallback_not_bitwise=0`。

**异常降级（R5）**：GPU 分支 `try/catch` 覆盖 `std::exception` 与 `...`；抛异常 / `failure` / 空输出 / 下载失败四类统一落到同一 CPU 回退（同一 `Tensor&` 调 `op->forward` / `forward_multi`）并按类计数，**绝不崩**；回退路径自身再抛异常才是帧失败（`V3R1003`，回退没有下一档）。

### 11.4 实测：office 两前端（2026-11-20，`t10_3_gpu_exec`）

```
build\tests\Release\neural_network\t10_3_gpu_exec.exe [onnx|json|both|keys|syn|fp16|inflight]
```

| 项 | ONNX | JSON |
|---|---|---|
| `[PLAN]` | `plan_hash=bb0067336ec62d80` nodes=37 `peak_bytes=0` | 同值（两前端同 IR 同计划）。**注**：本档用 parity 注册表（**不含**融合规则）⇒ T9 融合缺省开对它无影响，`nodes=37` 与 `bb0067336ec62d80` 逐字不变 |
| 设备自证 | `[CAP] backend=3 adapter="NVIDIA GeForce RTX 5060 Laptop GPU" feature_level=122 (12_2) fp16_native=1(dev=1,compiler=1) compute_queue=1` | 同 |
| 逐节点 fp32（max_abs） | 最差 **4.959e-05**（`detect_head`），门 ≤1e-4 ⇒ **PASS**（约 2× 余量） | 最差 **5.7e-05** ⇒ **PASS** |
| **终输出** GPU vs CPU | `max_abs=4.959e-05` ⇒ **PASS**（`memcmp≠0`，GPU 档不承诺位级） | `max_abs=5.7e-05` ⇒ **PASS** |
| 逐节点 fp32（良态 `ulp@5e-2`） | 最差 **2848**（`conv2d` n03；其后 `batch_norm` n04 2847、`detect_head` n36 2688），门 ≤256 ⇒ 超门 **37/37** 行（整网全超） | 最差 **2176**（`detect_head`），超门 **34/37** 行 |
| 逐节点 `max_ulp`（朴素） | 只打印（1.7e9 级，全部来自近零元素） | 同 |
| 回退 vs 全 CPU | `memcmp=0`（4,838,400 B） | 同 |
| 单帧 inflight=2（顺序两帧） | 帧 1 `max_abs=5.0e-5`、帧 2 `4.2e-5`；帧 1 结果在帧 2 之后仍同值（e1 不变）；帧 1 vs 帧 2 参考 `max_abs=7.94`（两帧确实不同） | — |
| fp16-A / fp16-B | 两轨**不恒等**（`0.251915` vs `0.257774`）⇒ 钉轨 OK；全链 `max_abs` **0.25**（链级 fp16 **不设门、不承诺**，只记录 + 计数，见下）；两轨各 1 个节点 GPU 失败回退 | — |
| 合成权重诊断档（`syn`，±0.245） | 最差 max_abs **4.0e-6**、ULP@5e-2 最差 **446**（仅 `detect_head` 一行超 256；其余 ≤112） | — |

**行数台账（实测复核）**：链级良态 ULP 超 256 的行共 **71** 条 ROW-FAIL = **37（ONNX，整网 37/37 全超）+ 34（JSON，34/37）**；JSON 未超的 3 行均在 ULP ≤256 内。

**两条未达门：已由用户 2026-11-20 22:50 裁定为「诊断项」，不是门（原样落盘）**：

> **裁定 a（容差门只卡算子级）**：官方门 = T10.4 的 13 键逐算子对拍；**链级（整网 37 层）`max_abs` 仍设门**（fp32 ≤1e-4；fp16 按算子级口径不设链级门），**链级 `max_ulp` 只作诊断、不设门**。理由：5e-2 处 256 ULP ≈ 9.5e-7，比 1e-4 门紧约 100×，两条子门在链级不自洽（T10.3 首次链级套用暴露）。
>
> **裁定 b（fp16 只按算子级验收）**：`max_abs ≤5e-3`、ULP 只打印、双参考以 CPU fp32 判定；**链级 fp16 不承诺**（实测累积到 0.25），只记录 + 计数，不当门；混合精度策略另立任务。

⇒ 本节上面两行「良态 ULP 2848/2176」「链级 fp16 0.25」按裁定**改为诊断记录**；`max_abs` 两臂（4.959e-05 / 5.7e-05 ≤1e-4）与 fp16 算子级 2.36e-3（≤5e-3）仍是门且 **PASS**。留存的口径分析（不改数值）：

1. **良态 ULP（诊断）**：探针的 92 是在 T10.0 的合成权重 + 该批数据上取的；office **真实权重**下绝对误差 ~1e-5（37 层链累积；首层 `conv2d` 单点已 832——输入与权重逐位相同，纯算子级），在 `|ref|≈5e-2` 的小幅值元素上换算即 800~2800 ULP。合成权重档把同一链条压到 ≤446（仅最后 `detect_head` 超门）⇒ 该量对**数据幅度/相消**高度敏感，不是实现缺陷指标（`max_abs` 有 2× 余量、回退档位级一致）。
2. **链级 fp16（诊断）**：探针是**单算子**档（最差 2.36e-3）；office 全链 fp16 存储经 37 层累积到 0.25 ⇒ 按 §6 的「部分覆盖 + 算子级双参考」验收；链级 fp16 若要可用，须先有「混合精度策略（哪些层留 fp32）」，另立任务。

### 11.5 T10.3 质量门逐条状态

| 门 | 状态 | 证据 |
|---|---|---|
| office ONNX/JSON 在 DX12 跑通 + 设备自证 | **PASS** | 两臂 `[PLAN] plan_hash=bb0067336ec62d80`、`[DEV] available=1 backend=directx12`、`[CAP]` 行、`gpu_nodes=37/37`（该档 parity 注册表不含融合规则 ⇒ T9 后仍 37/37） |
| 按输入数分流有断言 | **PASS（口径修正）** | office：`multi_device_calls=5`（= arity>1 节点数）、`single_device_calls=32`；13 键：分类 11/2、运行期 10/2，`dfl_anchor` 折叠 N/A |
| 逐节点 max_abs/max_ulp 打印并按 G2 判定 | **PASS（口径已裁定）**：`max_abs` 门 PASS（含终输出）；**链级良态 ULP 改为诊断**（2848/2176，只记录，不当门——裁定 a） | 见 §4.2 层级表与 §11.4 裁定；终输出 `max_abs=4.959e-05`(ONNX) / `5.7e-05`(JSON) |
| 无 GPU 实现节点显式回退 + 计数；回退 vs 全 CPU `memcmp=0` | **PASS** | `memcmp=0`（4,838,400 B）；计数器四类齐备；office 全 GPU ⇒ 回退行 0（异常/无入口路径由 `keys` 档与 `[LAZY-D4]` 注入档实证计数；T6 cbs-fp16 后 fp16 档不再产生回退，见本节第 2 条） |
| 不读 `gpu_output_cache_` | **PASS（证据命令已修正）** | `git grep -n --untracked "gpu_output_cache" -- src/AI/neural_network/v3 include/AI/neural_network/v3` 只回 3 条注释（`include/AI/neural_network/v3/run/gpu_executor.h:13`、`src/AI/neural_network/v3/run/gpu_executor.cpp:9`、`src/AI/neural_network/v3/run/gpu_executor.cpp:355`）⇒ 仅注释提及、无代码读取（见 §11.2） |
| `plan_hash` 不变 | **PASS**（`dc1972e3b1876bbb` 4/4 + `bb0067336ec62d80` 两臂 + `9e329b572655bcbb` + 字段级不变性；**T9 起**生产装配点的 demo/acceptance 口径已换为 `994217e5d4df800d` / `f8efbc7059e7284a`，见 §11.1 台账换代注） | 见 §11.1 |
| `max_inflight=2` 有确定性结论 | **PASS**（顺序两帧各自正确、帧 1 不因帧 2 改变） | 见 §11.4 inflight 行 |
| `git diff` 证明 `runtime/`、`thread_pool.*`、v1/v2 零改动 | **PASS** | `git diff --stat -- include/runtime src/runtime **/thread_pool*` 为空；本次改动仅列于 §11.1/§11.2 的 v3 文件 + 新增探针 + `src/AI/neural_network/CMakeLists.txt` 纯追加 |

**T10.4 第 2 部分已补齐（2026-11-21）**：13 键逐节点报告迁入 `test_gpu_parity_ops`（官方门，见 [parity.md](./parity.md) §12）；T10.3 的三条未实测遗留**已全部补成用例并实测**（`test_gpu_parity_fallback`；`ctest -C Release -R "^test_gpu_parity|^test_gpu_dense_backward_dx12"` 4/4、13.45 s（首跑）/ 13.71 s（修复后复跑，13:46 批次））：

1. **混合计划真实回退节点逐字节对拍**：A1（2 个 GPU `max_pool2d` + 1 个 `plan_backend=cpu` 的 `upsample`）整帧 vs 全 CPU `bytes=2048 memcmp=0`；A2（`concat` 有 CPU 输入 ⇒ GPU 入口本次不可执行 ⇒ `operator_internal_cpu`，回退节点在输出链上，另有 2 个 GPU 成功节点）整帧 `bytes=65536 memcmp=0`。
2. **失败/异常降级计数（双分支，T6 cbs-fp16 修复轮）**：B 档 office ONNX 37 节点 DX12+fp16 逐轨（fp16-A/B）判定，两支均有显式判据与打印、不静默降级：①有 GPU 失败/异常回退 ⇒ 旧断言保持（计数 ≥ 1、reason 非空、`detect_head` = node[36] 在回退列表内）；②零回退（分流条件 `fallback_total==0 && saw_count==0`）⇒ 断言 fp16 链全程一致，**按代码逐项 6 项**：`gpu_nodes==node_count`、`cpu_nodes==0`、`gpu_plan_fallback==0`、`no_gpu_entry==0`、`internal_cpu==0`、`fp16_nodes==node_count`。**当前实测走分支②**：T6 给 `conv_bn_silu` 补 fp16 存储核后 office fp16 链全程一致 fp16，`detect_head` 不再失败/回退（`fp16-A/B: gpu_nodes=37/37 cpu_nodes=0 fallback_total=0 fp16_nodes=37/37 => PASS(no-fallback: fp16 chain consistent)`）；旧「`detect_head` 必回退」表述已随 cbs-fp16 关闭。**回退计数覆盖不丢失**：由注入用例 `[LAZY-D4]` 承担（GPU 异常注入 ⇒ `exc_fb=1 fallback_total=1`、`memcmp=0`，见 §11.6 ③ D4 行）。
3. **DXC 不可用路径**：C 档 `g_dx12_native_fp16_avail_override=0` ⇒ `dx12_native_fp16_available()==0`（`native_query=0`），输出与 legacy A 轨逐字节一致（`L_vs_A bit_equal=1`，`conv2d bytes=8192`/`dense bytes=2048`），与 native 轨不同（`L_vs_NAT bit_equal=0`）。

**断言强度修复（2026-11-21 修复轮；只改 `tests/**`，修复轮检查点 `%TEMP%/dsh-checkpoints/s-9d0c736af4/T10-t10-4-parity-修复轮.md`，复跑取证 `build/tmp_logseg/_fixpr_ops.log`、`build/tmp_logseg/_fixpr_dense.log`）**：

1. **`skipped` 分区改用唯一写入口 + 纯集合代数判据 + 负向自检**：整键 SKIP 只经 `mark_key_skipped()` 写入（旧 `g_skipped_keys` 声明后无人写入的死变量已消除）；覆盖判据去掉硬编码 `12` / `1`，改为 `tested ∪ skipped ∪ na == probe_key_set` + 三者两两互斥 + `|tested| + |skipped| + |na| == |probe_key_set|`；负向自检实测 `[COV-SELFTEST] full-set(期望PASS)=PASS missing-one(期望FAIL)=FAIL-detected overlap(期望FAIL)=FAIL-detected skip-move(期望PASS)=PASS skipped-store(期望PUSH)=PUSH => PASS`（`skipped-store=PUSH` = 真实调用写入口后集合增长、随即复原 ⇒ 通路可用；本套件当前无整键 SKIP 分支，`skipped=0` 是事实而非变量失效）。
2. **13 键清单与探针代码绑定**：共享头文件 `tests/ai/neural_network/v3/t10_parity_keys.h` 为清单唯一真源——对拍侧 `kExpected` 与探针侧 `kKeys` 同源（`probe_key_set()` / `probe_key_vector()`），运行期打印 `[KEYS] bind=header kExpected=13 probe_key_set=13 dup=0 missing=0 extra=0 => SAME` 与 `[KEYS] bind=registry registry_operator_keys=13 kExpected=13 missing=0 extra=0 => SAME`，任一不符硬失败（人工同集核对取消）。
3. **dense 长期回归把确定性变成门**：`bit_same_as_first` 由「只打印」升级为**门**（必须 64/64 逐字节相同，不稳定即 FAIL）；前向由抽样改为**每轮核对**（门覆盖 64/64，worst `9.53674e-07` ≤ `1e-4`）；`increasing_steps` 降为**诊断项**（其判定作用已被 `drift_ok` 覆盖，冗余 `mono_drift` 死判据删除）。实测汇总：`[DENSE-BWD-SUM] 前向核对次数=64/64 worst_max_abs=9.53674e-07 判定(max_abs<=1e-4 且 64/64 全覆盖)=PASS`、`∇x 逐字节稳定性: bit_same_as_first=64/64 => STABLE`。

**fp16 计数口径的已知偏差（如实登记）**：`fp16_native_nodes` 是**按键分类**（`conv2d`/`dense` 命中即计），**不反映 native 实际使用**；库无「实际 native 使用」计数器（本轮禁改库）。因此 C 档不强行断言该计数 `==0`，硬判据 = `dx12_native_fp16_available()==0` + 与 legacy A 轨逐字节一致；`fp16_native_keys == {conv2d, dense}`、`fp16_unsupported_keys == ∅` 是**分类集合**断言，不是「实际使用」计数。

**原待办（已关闭）**：~~fp16 失败节点（`detect_head` #36）的库侧根因归因~~（**2026-11-22 T6 cbs-fp16 已关闭**：给 `conv_bn_silu` 补 fp16 存储核 + 执行器统一 fp16 相关 13 键后，office fp16 链全程一致 ⇒ `detect_head` 不再失败/回退，问题随一致性修复消失；见本节第 2 条）。**2026-11-21 第 3 部分已关闭**：①显存三路口径落盘（§7.1）；②两干净窗 GPU bench 已取（§9.1：V1/V2 的 GPU 相对值已落盘，**V3 GPU 臂缺** ⇒ 转方案 §10 挂账第 10 条，**2026-11-22 已由 T3 关闭，见 §9.3**；`[BENCH-ENV]` 无电源字段、`driver` 不可信 ⇒ 挂账第 11 条）。链级 ULP / 链级 fp16 已裁定为诊断（§4.2），不再是待办。

**用例局限（逐条）**：见 [parity.md](./parity.md) §12.6——fp16 分类计数与库同源（非 native 实际使用证据）、A1/A2 只验路由/CPU 镜像管线、回退档同内核（承诺定义非独立对照）、`#36` 依赖 37 节点资产、A/B「至少一档」硬化、无 DX12 `skip(77)` 未真机；第 7 条「13 键清单人工同集核对」已由共享头文件 `t10_parity_keys.h` 绑定关闭（见本节上文「断言强度修复」第 2 条）。

### 11.6 惰性 CPU 镜像（T6 M1，2026-11-22）

> 落地轮次：**T6 实现轮 + 修复轮**（子代理 `gpu-lazy`，会话 `s-988d25d5b8`）。改动面：`src/AI/neural_network/v3/run/gpu_executor.cpp`、`include/AI/neural_network/v3/run/gpu_executor.h`、`tests/ai/neural_network/v3/test_gpu_parity_fallback.cpp`（**纯追加** `[LAZY-D4]`）、`tests/ai/neural_network/bench_inference_v1v2.cpp`（**纯追加** `[BENCH-V3-GPU-LAZY]` / `-LAZY-FAIL` 行与帧边界显存采样，既有 COUNT/FRAME 行一字未动）。设计依据 `old/t6_gpu_design/GPU_FUSION_DESIGN.md` §2.4（最小切片 M1）；证据 `old/t6_gpu_lazy/REPORT.md`（实现轮）与修复轮检查点；错误码 `V3R1015` 已登记在 [executor.md](./executor.md) §9。
>
> **硬承诺**：本条只减少 D2H 次数，**不改任何 kernel / 执行顺序 / 数据** ⇒ 两条轨道（eager / lazy）的 `outputs` **逐字节相同**（`memcmp=0`），`plan_hash` **不变**。
>
> **注（T7 起）**：GPU 路径的**跨会话**正确性另有一条硬约束——`ConvBnSiLUOperator` 的折权缓存键**最先混入** `compute_context::generation()`（`shutdown()` / 成功 `initialize()` 各 +1）⇒ 同后端 `shutdown`→`initialize` 后上一世代驻留的 `W'/b'` 必然 miss 并重折 + 重传，**杜绝命中已销毁设备的 buffer**。故「同后端重建后第一帧 GPU 会多一次折权上传」是**预期行为**，不是回归；同世代内仍 `memcmp==0` 命中。依据：`src/AI/neural_network/operators/conv_bn_silu_operator.cpp:422-432`、`:450-457`、`include/AI/neural_network/compute/compute_context.h:150-168`。

**① 病根与改法**

改前：每个 GPU 节点成功后**立刻**把结果下载一份 CPU 镜像。而中间张量的 GPU 缓冲本来就驻留在 `gpu_slots` 里（持有 `ComputeOutput::gpu.shared_ptr`），逐节点下载只有三个真实用途：①帧末要交出的输出；②消费者要回退 CPU 时的输入镜像；③`compare_per_node` 逐节点对拍。⇒ 其余下载是纯浪费（office@640：37 次/帧，其中 **36 次是中间张量**——它们的消费者都在 GPU 上，不经 CPU）。

改后（缺省惰性）：

| 机制 | 位置 | 语义 |
|---|---|---|
| **双态就绪** | `gpu_executor.cpp` 的 `FrameSlots` | `ready`（值就绪，改前语义）/ `cpu_ready`（**CPU 镜像已物化**）/ `gpu_ready` ≡ `gpu_slots[s].has_gpu_buffer()`（不另立数组）。另加按 **value 名** 的 `owner[]` + `mirror_done`，防槽别名覆盖 |
| `ensure_cpu_mirror` | 替换原 `download_to_slot` | 幂等（按 value 名）；**owner 校验前移**（`owner[slot] != value` ⇒ 响亮失败，绝不静默交出错值）；只有**成功物化**才 `++downloads` / `+=download_bytes` |
| 成功分支 | 原 `:430-437` | GPU 成功后**只置 gpu_ready**；仅当 `value ∈ plan.outputs` **或** eager 轨道才立刻物化，否则 `++deferred_nodes` |
| 调 GPU 前保守物化 | `dx12` 分支、白名单外算子 | 未审计算子的成功路径可能读 `in.cpu` ⇒ 调 GPU **前**先把该节点每个输入槽的镜像物化（等价改前行为）；失败 ⇒ `V3R1015` + `mirror_failure_nodes` |
| 回退前物化 | `!gpu_done` 分支 | 先 `ensure_input_mirrors`（回退是「同一 `Tensor&` 调 `op->forward`」语义，惰性下中间槽没有镜像 ⇒ 不物化就会把别名覆盖后的旧字节喂给 CPU）；失败 ⇒ **独立错误码 `V3R1015`** + `mirror_failure_nodes`，**不混入** `gpu_fail_fallback_nodes` |
| 收输出物化 | ⑤ 收输出（帧末兜底） | `plan.outputs` 本应在成功分支物化；该兜底只为「同一 value 名多处产出/计划形状异常」等意外留一条**正确**的路——失败同样是 `V3R1015` + `mirror_failure_nodes`，绝不把未物化的空张量当输出交出去 |
| 算子审计闸 | `op_gpu_path_never_needs_cpu_input` | 显式**白名单**（13 键，见下），白名单外一律 eager（宁可少省） |
| eager 轨道 | `GpuExecOptions::eager_downloads` + env `MYLIB_V3_GPU_EAGER` | **有效值** = `eager_downloads \|\| compare_per_node`；env 优先级 `compare_per_node` > env > 选项，env **只认 `0`/`1`**（拼错不静默换档） |
| 别名×回退加固 | 回退分支 | CPU 产出写入换了主人的槽时清掉该槽残留 GPU 缓冲（否则下一消费者会读上一任 value 的显存）；非别名场景一行不动 |

**白名单（13 键，`kAudited`）**：`conv2d`、`batch_norm`、`silu`、`dense`、`concat`、`upsample`、`max_pool2d`、`c2f`、`sppf`、`detect_head`、`_channel_slice`、`_elementwise_add`、`conv_bn_silu`。**故意不进**（保持每节点下载）：`activation`（v3 键，relu/sigmoid/tanh/leaky_relu 同一入口，**本轮未逐行审计**）、`avg_pool2d`/`attention`/`_layout_adaptor_*`（v3 未注册或未独立审计）。office@640 的 37 个节点（7 conv2d + 7 batch_norm + 7 silu + 8 c2f + sppf + detect_head + 4 concat + 2 upsample）**全部命中**白名单；**白名单外算子仍 eager ⇒ 新图会少省**（如 `[LAZY-D3]` 的 `activation` 档与 D2 的 `upsample` 计划级回退档都走保守分支，`lazy_mirror_downloads≥1`）。

**② `downloads` 语义：定义不变，数值随实现改进**

`GpuFrameStats::downloads` 是「帧内**真实发生**的执行器层 D2H 次数」（成功才计），**定义与 T5 台账逐字相同**，变的是数值：

| 轨道 | office@640 `downloads`/帧 | `download_bytes`/帧 | `deferred_nodes` | `lazy_mirror_downloads` |
|---|---|---|---|---|
| **eager（改前语义）** | **37** | **69,145,600 B**（65.9 MB，与 T5 台账逐字节一致） | 0 | 0 |
| **lazy（T6 缺省）** | **1** | **4,838,400 B**（4.62 MB） | **36** | 0（office 全命中白名单） |

`download_bytes` 的口径与 `downloads` 同源（`GpuTensor::size_bytes()`，fp16 自动减半），**不含**算子内部自行发起的下载（concat/elementwise_add 的 CPU 回退、复合算子子链）——与历史口径一致，**不是「全帧 D2H 总量」**。

**新计数（`GpuFrameStats`）**：`downloads`（定义不变）、`download_bytes`、`lazy_mirror_downloads`（惰性按需物化次数：**调 GPU 前保守物化 + 回退前补镜像 + 收输出兜底**三处，eager 恒 0）、`deferred_nodes`（GPU 成功但未物化镜像的节点数 = 省掉的下载数；eager 恒 0；office 预期 `gpu_nodes − outputs` = 37 − 1 = 36）、`mirror_failure_nodes`（**三处**物化失败 `V3R1015` 之和：调 GPU 前保守物化（白名单外算子）/ 回退前物化 / 收输出物化；**成功帧恒 0**，失败帧的 report 按 result 契约不返回 ⇒ 唯一可读通道是 `GpuExecSession::last_frame_mirror_failure_nodes()`，每次 `run_frame` 入口清零）。bench 新增独立行 `[BENCH-V3-GPU-LAZY]`（downloads / download_bytes / deferred_nodes / lazy_mirror_downloads / mirror_failure_nodes / vram_peak_used_bytes / vram_total_bytes）与 `[BENCH-V3-GPU-LAZY-FAIL]`（仅 `mirror_failure_nodes>0` 时打印，把被丢弃 report 的计数落盘）。

**新选项与环境变量**：`GpuExecOptions::eager_downloads`（缺省 `false` = 惰性）；env `MYLIB_V3_GPU_EAGER=0/1` 在**会话构造时**覆盖该字段（同二进制 A/B 零重建）；`GpuExecSession::effective_eager_downloads()` 返回**实际生效档**（避免调用方自己重算 env 优先级而与执行器不一致）。

**③ 位级（最强验收杠杆）**：`test_gpu_parity_fallback` 新增 `[LAZY-D1/D2/D3/D4]`，exit 0 / ALL PASSED：

| 档 | 内容 | 结果 |
|---|---|---|
| D1 | office@640（37 节点）同一 plan 同一帧，eager vs 惰性 | **`memcmp=0`**；eager `downloads=37`、`download_bytes=69,145,600`（= T5 台账）、`deferred=0`；惰性 `downloads=1`、`4,838,400`、`deferred=36`、`lazy_mirror=0` |
| D2 | pool×2(GPU) + upsample（计划级 CPU 回退） | lazy `downloads=1`、`lazy_mirror=1`、`deferred=2`、`cpu_nodes=1`；与「全 CPU」及 eager 均 **`memcmp=0`** |
| D3 | pool(GPU) + `activation`（**白名单外**） | routes pool=dx12 / activation=dx12；lazy `lazy_mirror=1`、`deferred=1`；**`memcmp=0`**（保守分支真的生效） |
| D4（修复轮追加） | 注入 `InjectedGpuFailureOp`（多继承 `OperatorBase`+`GpuOperator`，`forward_device`/`forward_multi_device` 必抛）替换 conv2d ⇒ 惰性轨道真实走 gpu_exception 分支 | lazy/eager outputs `memcmp=0`、vs 全 CPU `memcmp=0`；`mirror_failure_nodes==0`（含会话出口）、`fallback>0`、`lazy_mirror_downloads≥1`、`deferred_nodes≥1`、lazy `downloads==1`、eager `downloads==gpu_nodes` |

`plan_hash`：bench 两臂 `5952f002b21f1ab6`（`[BENCH-V3-PLAN-EQ] equal=1`，**T9 后仍为此值**——bench 侧 `opts.enable_fusion = fusion_arm` 是显式赋值，不受缺省翻转影响）、acceptance `f8efbc7059e7284a`（**T9 起**；T9 前为 `041c8bda42cf7007`）⇒ **本改造不碰编译**（上述 hash 差异只由「注册表是否含融合规则」决定，与本改造无关）。

**④ 性能（同窗交错 A/B，env 切档、零重建）**：命令 `bench_inference_v1v2 --device rhi --graphs office --tiers latency --latency-frames N --frames N --rounds 1 --warmup 10 --round-warmup 2`，顺序 `eager→lazy→eager→lazy`，每跑独立 cwd。

| 批 | eager p50（V3-manual / V3-ONNX） | lazy p50 | 比值 lazy/eager |
|---|---|---|---|
| 实现轮 3 帧（`old/t6_gpu_lazy/REPORT.md` §4） | 355.420 / 311.466 | 166.928 / 128.217 | 0.470 / 0.412 |
| 实现轮 10 帧（稳态） | 335.293 / 339.797 | 189.758 / 188.408 | 0.566 / 0.554 |
| **修复轮最终二进制**（`fix_eager1/2` vs `fix_lazy1/2`，10 帧） | 227.813 / 221.662；244.538 / 213.996 | 151.074 / 161.504；150.759 / 140.334 | **0.663 / 0.617**（manual）、**0.729 / 0.656**（ONNX） |

- **只报比值**：四个窗口的 CPU 占用均值 5.7–25.2%、峰值到 37.9%（机器非静默，含并行会话/厂商软件）⇒ **绝对秒数跨窗不可比**（`189.8 / 335.3 ms` 不是跨窗基线）。
- 实现轮 10 帧档 0.566/0.554 比设计预测（135–155 / 195.7 = 0.69–0.79）**更省**：本窗 CPU 争用放大了 D2H 三段 fence + host 双拷贝的 CPU 侧成本（下载路径是 CPU 驱动的）；修复轮最终二进制落回 **0.62–0.73**，与预测区间同量级。
- **计数门**（每臂 10 帧）：惰性 `gpu_nodes=370/10 帧`（37/帧）、`cpu_nodes=0`、`fallback=0`、`downloads=10`（1/帧）、`deferred=360`（36/帧）；eager `downloads=370`（37/帧）、`deferred=0`；两臂 `plan_hash` 同值、`zero_gpu_frames=0`。

**⑤ 显存口径勘误（帧边界采样）**：修复轮在 `run_frame` **计时窗口之外**每帧采一次 `compute_context::query_vram()`（DX12 走 DXGI `IDXGIAdapter3::QueryVideoMemoryInfo(Node 0, LOCAL)`）。

| 对 | eager `CurrentUsage` | lazy | 差 |
|---|---|---|---|
| 1（manual） | **507.15 MB** | **503.47 MB** | −0.72% |
| 2（manual） | **503.52 MB** | **503.12 MB** | −0.08% |

⇒ 惰性**没有增加**显存持有（差 <1%，噪声内），与「中间张量本来已驻留、惰性不新增持有」一致。**三条口径限制（勘误，写死不得越界）**：①这是**帧边界单点采样**，**不是帧内峰值**；②`CurrentUsage` 是 OS 记账的**本应用用量**（`Budget` 是给本应用的预算，不是设备容量——logs 里 `vram_total_bytes=7,476,346,880` < 设备 `8,281,653,248`）；③onnx 臂在同一进程内**后跑**（含前臂残留，735.1/734.7 MB）⇒ **跨臂绝对不可比**，只做同位置/同窗对照。本节与 §7 的三路口径**不可混用**。

**⑥ 已知局限 / 未关闭项（如实登记）**

1. **`mirror_failure_nodes>0` 的失败帧没有常驻用例**：制造它需要真实的 D2H 失败或别名覆盖，当前**无（也不宜为测试引入）注入点**；本轮只证明出口接线正确（成功帧恒 0、D4 失败路径取到 0）。**待评估**：需要更强的镜像失败证据时，先设计**不侵入库**的 D2H 失败注入。
2. **白名单外算子仍 eager**（`activation` 等）：不影响 office（37 节点全命中），但新图少省；扩白名单必须逐行审计其成功路径是否依赖 `in.cpu`。
3. **同进程双会话并存时的帧时不可作性能证据**：首版 D1 交错测量得 lazy/eager=1.068（惰性反而慢），改成两臂**顺序**（各自建/销毁会话）后 0.602、与 bench 同向 ⇒ 已明确标注「并存口径不作为性能证据」。
4. **命令批已试验、整帧负结果、默认关闭**：M2 整帧一批位级通过（fp32 帧内 `flushes=0`）但**慢约 2×** ⇒ `batch_kernels` 缺省 `false`、默认路径零行为变化；`submit→wait` 固定次数在**关闭档**仍是 37 次/帧（开批档是批尾一次提交 + 一次等待），`timeline` 在 resolver + active layer 两态齐备时可非空（T4 修正，见 §10 裁定 D 余留）⇒ 需按实测两态判断 GPU 在算还是在等（§9.3、§10 第 8 行、§11.7）。
5. **注释里的行号是本次时点**（如 `src/AI/neural_network/operators/activation_operator.cpp:165-178`），后续改动需重新核对。

### 11.7 命令批（T6 M2，2026-11-22）：整帧负结果、默认关闭

> 落地轮次：**T6 实现轮**（子代理 `gpu-batch`，会话 `s-988d25d5b8`）。代码：`include/AI/neural_network/v3/run/gpu_executor.h`、`src/AI/neural_network/v3/run/gpu_executor.cpp`（`frame_batch` RAII + `batch_flush_probe` + 帧末 ④ 关批）；测试 `tests/ai/neural_network/v3/test_gpu_parity_fallback.cpp`（`[BATCH-D1]`）；bench `tests/ai/neural_network/bench_inference_v1v2.cpp`（纯追加 `[BENCH-V3-GPU-BATCH]` 行）。证据 `old/t6_gpu_batch/REPORT.md`；设计依据 `old/t6_gpu_design/GPU_FUSION_DESIGN.md` §4 M2。错误码 **`V3R1016`** 已登记在 [executor.md](./executor.md) §9 与 `executor.h` 注释表。
>
> **一句话**：**语义通了、性能证伪**——整帧一个批位级正确（fp32 帧内 `flushes=0`），但比逐节点提交**慢约 2×**；故 `batch_kernels` **保持缺省 `false`**，只留 env 作 A/B 与后续实验入口。

**① 开关与语义**：`GpuExecOptions::batch_kernels`（缺省 `false`）+ env **`MYLIB_V3_GPU_BATCH=0/1`**（**构造期**覆盖选项，只认 `0`/`1`，拼错不静默换档；`GpuExecSession::effective_batch_kernels()` 返回实际生效档）。开 ⇒ **每帧一次批**：帧初 `begin_batch()`，帧末（**下载 outputs 之前**）`end_batch_submit()`；帧内 100+ 次 dispatch 只录制，批尾一次提交 + 一次 fence 等待。与 `eager_downloads` / `compare_per_node` **正交**（这两档的逐节点下载会在批内强制 flush：结果仍正确、收益消失，由 `batch.flushes` 自证）。批模式下一律**不逐节点物化**（含 `plan.outputs`，否则首个输出节点就会把批拆了），输出统一在 ④ 关批之后物化。

**② 取证字段**：`GpuFrameStats::batch` = `GpuBatchFrameStats{calls, submits, flushes}`（每帧从 0 起算）：`calls` = 成功开批次数（批模式恒 1，`begin_batch` 被拒/计划未进 GPU 为 0）；`submits` = 显式关批 1 次 + 早退兜底 1 次；`flushes` = 帧内 `diagnostics::gpu_flush_count()` 增量 = 批内被 `download_from_gpu` 的 `flush_batch_if_active` 强制同步的次数，**目标 0**（>0 只说明该帧有节点把批拆了，结果仍正确）。bench 新增独立行 `[BENCH-V3-GPU-BATCH] graph=… tier=… arm=… mode={off|batch} batch_frames=… batch_calls=… batch_submits=… flushes=… measured=…`（`mode` 取会话**实际生效**档；既有 COUNT/LAZY/CFG/FRAME 行一字未改）。

**③ 位级（硬门，`[BATCH-D1]`，office ONNX 37 节点、惰性档固定）**：`test_gpu_parity_fallback` exit 0 / `ALL PASSED hard_failures=0`：

| 档 | 关臂（逐节点提交） | 开臂（整帧一批） | 输出 |
|---|---|---|---|
| fp32 | `gpu_nodes=37`、`downloads=1`、`batch_calls=0`、`submits=0`、`flushes=0` | `gpu_nodes=37`、`downloads=1`、`batch_calls=1`、`submits=1`、**`flushes=0`** | `outputs=1 bytes=4838400` **`memcmp=0`** |
| fp16 | `gpu_nodes=37`、`downloads=1`、`batch_calls=0`、`submits=0`、`flushes=0` | `gpu_nodes=37`、`downloads=1`、`batch_calls=1`、`submits=1`、**`flushes=0`** | `outputs=1 bytes=4838400` **`memcmp=0`**（T6 cbs-fp16 后 fp16 链一致、`detect_head` 不再回退 ⇒ 与 fp32 同口径；本档**只记录、不设 flush 门**，核心门仍是 fp32） |

`plan_hash=bb0067336ec62d80`（与 M1 台账同）⇒ 批只改提交时机，不碰编译/hash。**`flushes==0` 才是核心门**：`memcmp==0` 只证明「结果对」——批没合上时结果**也**会是对的（`download_from_gpu` 先 `flush_batch_if_active` 再读），只有 flush 计数能区分「一批到底」和「每节点被拆」。

**④ 性能（整帧负结果）**：同窗交错两对（惰性档固定 `MYLIB_V3_GPU_EAGER=0`，10 帧/跑，顺序 off→on→off→on，每跑独立 cwd），**on/off 的 p50 比值**：

| 窗口 | manual（V3-manual） | ONNX | 说明 |
|---|---|---|---|
| A（`off1`/`on1`） | **2.034** | **2.319** | off 213.673/182.934 ms、on 434.740/424.192 ms |
| B（`off2`/`on2`） | **1.908** | **2.046** | off 387.223/389.296 ms、on 738.880/796.668 ms；**窗口 B 干扰强**（`off2` p95 2.1–2.6 s、跨窗 off p50 213→387 ms）⇒ **只支持方向，不支持「2×」精确倍数** |

⇒ **整帧一批 ≈ 慢 2 倍**，两窗口方向一致。四跑计数门全过：`gpu_nodes=370`/10 帧、`cpu_nodes=0`、`fallback_nodes=0`、`downloads=10`（1/帧）；`deferred_nodes` off=360 / on=370（输出也推迟）；`lazy_mirror_downloads` off=0 / on=10；`[BENCH-V3-GPU-BATCH]` off `mode=off batch_frames=0`、on `mode=batch batch_frames=10 calls=10 submits=10 flushes=0`。设计文档预期的「−30 ~ −70 ms」在本仓当前状态下**不成立**。

**⑤ 根因（实验证据，探针已删除）**：增量几乎全在**复合算子内部**（c2f 93 → 163–182 ms、detect_head 29 → 39 ms、sppf 6.5 → 8–12 ms；conv2d/bn/silu/concat 基本不变），批尾一次等待 132–163 ms。机理（读码 + 量级核对）：①非批路径每次 dispatch 的 `submit_and_wait` 末尾 `on_pool_advance_` + `on_pool_retire_all_`（`include/rhi/compute_shader.h:837-839`）⇒ **帧内缓冲立刻可复用**；②批路径只在批尾 `on_pool_retire_batch_`（`include/rhi/compute_shader.h:1213`）且池联动是 `retire_until(watermark - 1)`（`src/AI/neural_network/compute/compute_context_vram.cpp:116-120`）、**批内复用明文禁止**（`include/rhi/compute_shader.h:1017-1018`、`include/rhi/buffer_pool.h:71-77`）⇒ 整帧一个批时本帧 **150–170 个**中间缓冲一个都不能复用，只能新建 DX12 committed resource；显存峰值随之 **506.5 → 951.2 MB（manual）/ 1228.4 MB（ONNX）**，与根因一致。

**⑥ 子批 K=4 属探索性推断（不得当验收数据）**：临时探针（`[DBG-BATCH]`，**未合入**、代码已删）曾见「按节点边界每 4 个节点 `flush_batch_if_active()` ⇒ 157–168 ms/帧、≈0.85–0.93× 逐节点、`flushes` 仍 0」。**这不是验收数据**：`old/t6_gpu_batch/runs/dbg*` 目录为空、无原始控制台日志，且该读数与 on/off 窗口不同批、窗口干扰未控。要立此方向须独立设计轮重取（同窗 A/B + 位级 + 探针日志留档 + `flushes` 自证）。

**⑦ 已知局限 / 未关闭项**：①**`V3R1016`（帧末显式 `end_batch_submit` 失败）无失败注入用例**——RAII 走查：`frame_batch` 析构兜底关批，正常路径显式关批先清 `active`（析构不重复提交），`begin_batch` 被拒则不抢批（`calls=0`、静默逐节点）；兜底失败的返回值被丢弃（早退帧已有自己的错误码）。②**批内上传告警**：`note_batch_io("upload")` 会打 `<NN_GPU> [批内IO可见化] kind=upload`，日志出现「Compute 段违规传输」字样（推理期上传先于批执行、顺序正确），若开批需给推理路径单独 site 标注。③**含真实回退节点的图拿不到 `flushes=0`**（历史 fp16 office 回退档即 `flushes=3`；T6 cbs-fp16 后 office fp16 链一致 ⇒ 本档实测 `flushes=0`，如③表）⇒ 回退仍会使批收益缩水。④**20+ 帧长跑的显存峰值收敛性未测**。⑤**测试隔离（2026-11-22 修复轮）**：`test_gpu_parity_fallback` 在 `main` 入口**清除** `MYLIB_V3_GPU_BATCH`（进程级测试隔离），批档只由 `GpuExecOptions::batch_kernels` 显式驱动 ⇒ 外部设 `MYLIB_V3_GPU_BATCH=1` 不再让 LAZY-D1/D3 误走整帧批，`[BATCH-D1]` 两臂也不再被 env 覆盖成同档。

## 12. 训练侧 DX12（T8-2/A2，2026-12-14；与本章推理承诺分开）

> 本章 §1 的承诺只覆盖推理（`PlanVariant::infer`）。训练执行体的 DX12 在 T8 一期与 A2
> 有独立口径，见 [train.md](./train.md) §13.13 / §13.15；此处只登记与 GPU 后端语义相关的
> 七条裁定，避免把推理的容差门/回退位级承诺误套到训练。

1. **批维栈化 + RHI 显式拒绝（历史口径）**：训练侧 `forward_batch` 在 device=RHI 且 n>1 时曾返回
   `V3TR1030`（T8 修复轮自原 V3TR1022 重编号，避开 Trainer 的 kErrTrainerRuntime），当时 GPU 训练请用 `MYLIB_V3_TRAIN_BATCH=0` 逐样本档。理由：批化驱动只调
   CPU 算子入口，放行就是静默全 CPU 且 GPU 计数陈旧（详见 train.md §13.15.1）。T3（2026-12-18）两道门已解除、V3TR1030 不再产出；T5（2026-12-19）缺省 RHI 批路径接入 GPU 批前向/批反向（见本条第 7 项）。
2. **复合算子 CPU 边界（A2 历史口径；T8-3 已撤销）**：A2 曾把 c2f/sppf/detect_head 从训练 GPU 前向路由排除（`composite_cpu_boundary`，plan_gpu=27/plan_cpu=10），理由是没有 `backward_gpu_impl` 导致 T8 一期的 NaN 病根。**T8-3（2026-12-16 用户裁定 B）已移除该排除**：复合算子与多输入 concat 重新路由 dx12，改用 GPU 常驻反向（`backward_gpu_tensor` / `backward_gpu_multi_tensor`），实测 plan_gpu=37/plan_cpu=0、fwd_gpu=37、bwd_gpu=32 + bwd_gpu_multi=5、bwd_cpu=0。以下两段「A2」读数保留为历史。
3. **惰性镜像（A2 历史口径；T8-3 继续沿用）**：训练侧 CPU 镜像只在 plan.outputs / CPU 消费者 / 回退算子输入需要时下载（`lazy_mirror_downloads` 计数），替代 T8 一期逐节点 eager 镜像。白名单与本章 §11 推理 `op_gpu_path_never_needs_cpu_input` 同源。T8-3 后数据集 123 单图 `lazy_mirror_downloads` 从 23 降到 1（只剩 plan.outputs），down_bytes 从 100,213,888 降到 14,290,508（详见 train.md §13.16）。
4. **修复轮根因（2026-12-15，train.md §13.15.8）**：`Trainer::init` 第 8 步
   `set_device(RHI)` 把初始化前权重传到 GPU 并绑定 Parameter 版本，第 9 步
   `init_params` 只写 `value()` 不 `touch()`，导致首次 GPU 前向用旧权重（激活全零、
   反向量级爆炸成 NaN）。修法：初始化循环后对全部参数 `touch()`，按 Parameter 版本
   契约让首次前向重传。根因锁定用例 =
   `test_v3_trainer.first_forward_uses_initialized_weights_on_rhi`（装配后首步 GPU
   前向与 CPU 参考会话对拍，无 NaN、max_rel <= 5e-2；DX12 不可用时降级为 CPU 白盒
   版本断言，不再静默跳过，见 train.md §13.15.9）。
5. **修复轮二（2026-12-16，train.md §13.15.9）**：`load_checkpoint` 写完参数后对全部
   参数 `touch()`（防 GPU 续训首步命中旧权重）；`test_v3_trainer` 的 checkpoint 用例
   增加载入前后 version 递增断言（实测 params=20 bumped=20）。DX12 逐样本 arm 与
   v3 CPU 同协议 epoch train_loss 的登记容差为相对 2%（依据：v3 默认臂 +0.524%、
   GPU_BWD=0 诊断臂 -1.774%、v1 自身先例 +0.654%；来源为 fp32 累加/算子序的训练
   轨迹漂移，非语义/缓存错误）；NaN=0 硬门不变。`test_v3_train_gpu` 进程级
   Access violation（no RTTI data，落在 rhi_batch_rejected 或 dx12_forward_parity 入口，
   实测各若干次；均为进程级崩溃、非断言失败，单次重跑 4/4）实测频率 4/12（约 1/3），
   bench v3dx12 偶发启动期 exit -1073740791；**该 flake 根因已于 T3.5 定位并修复**
   （train.md §13.17：route_device 逐算子循环按 nodes.size() 索引 operators 越界读，
   损失节点无算子实例 ⇒ nodes=38/ops=37），历史频率读数保留为修复前状态。
6. **GPU 常驻前向+反向（T8-3，2026-12-16 用户裁定 B）**：训练反向改接
   `backward_gpu_tensor`（单输入）/ `backward_gpu_multi_tensor`（多输入），前向输出与值梯度
   留在 GPU：`gpu_slots_`（激活）+ `gpu_grads_`（值梯度，权威位 `gpu_grad_ready_` /
   `cpu_grad_ready_` 互斥，形制同 v1 TensorRouter 但不改 v1）；输入梯度在 GPU 侧由
   `ElementwiseAdd::add_gpu` 累加（计数 `gpu_grad_add`），GPU 反向节点需要 CPU 权威梯度时
   上传一次（`gpu_grad_ul`），CPU 反向节点需要 GPU 权威梯度时下载一次（`gpu_grad_dl`）；
   参数梯度在每轮反向末尾对全部 GPU 前向节点统一 `flush_param_grads_to_parameters`
   （计数 `param_flush`）。`MYLIB_V3_TRAIN_GPU_BWD=0` 保留为 T8 一期「算子级 GPU 反向 +
   CPU 边界」A/B 对照档。数据集 123 单图实测：plan_gpu=37/plan_cpu=0、fwd_gpu=37、
   bwd_gpu=32 + bwd_gpu_multi=5、bwd_cpu=0、bwd_gpu_failed=0、bwd_sync_failed=0、
   lazy_mirror_downloads=1、gpu_grad_add=6/gpu_grad_dl=0/gpu_grad_ul=1/param_flush=37；
   反向回退仍逐节点记 `bwd_reason` 并 `note_gpu_fallback`，不静默。V3TR1030（device=RHI
   且批化 n>1 拒绝）为 T8 修复轮当时口径，T3 起已解除（见 train.md §13.16），T5 起缺省 GPU 批见本条第 7 项。`gpu_stats().summary()` 与 `v3_train_gpu.csv` 新增
   `bwd_gpu_multi`、`bwd_fwd_cpu`、`gpu_grad_add/dl/ul`、`param_flush` 字段。
7. **GPU 批训练接线（T5 C2，2026-12-19 用户裁定 C）**：`forward_batch` 的 RHI 批驱动不再只调
   算子 CPU 入口——`run_forward_node_batched_gpu` 把整批 `[n,...]` 交算子 `forward_device` /
   `forward_multi_device`（B=n 一次算完），`backward_batched` 对前向 GPU 完成的节点调
   `backward_gpu_tensor` / `backward_gpu_multi_tensor`（输入梯度 GPU 累加、参数梯度 pending
   批尾统一 `finish_gpu_pending` 读回）；GPU 未接住的节点逐节点回落 CPU 批/回放并记
   `backend=cpu, reason=batch_rhi`（GPU 节点记 `backend=dx12`），两种计数之和覆盖全部节点。
   开关 `MYLIB_V3_TRAIN_BATCH_GPU`（缺省开；"0" 回 T3 的批化全 CPU 形态）。语义：含 BN 的节点
   按整批 n 样本统计（标准 mini-batch BN，用户裁定原文选项「接受标准 mini-batch BN（推荐）」；
   不采用逐样本 BN 回放），batch 与逐样本 loss 不要求逐位相同、按既有跨设备容差（相对 5e-2）
   对拍。实测（zhizhiworkroom 8/640/DX12/batch=10，epochs=5，调试层 OFF；T5 实现轮三个窗口 +
   质量轮独立复跑两个窗口）：缺省 batch 档 median 180.10–187.12 ms/图（冷启 265–282）= 相对 T1
   基线 462–478ms/图 ≈2.47–2.65×（达 ≥2× 硬线、未达 3× 预期 157ms/图；质量轮 180.10/180.50 ⇒
   2.56–2.65×）；persample GPU 档 339–360 ms/图；CPU 批档
   （GPU 批接入前）980–1160 ms/图，回退档 `MYLIB_V3_TRAIN_BATCH_GPU=0` 终验窗冒烟可用
   （2471 ms/图，质量轮 1391 ms/图，受窗口负载影响不作定论）。电源方案 T5 实现轮 Silent、质量轮 Turbo，
   按用户裁定（电源策略改变造成的同频次时间膨胀不计为性能退化）以同一次运行内相对值判定。（历史口径：以上 batch=10 是 T5 时期测量协议；T2 起 examples/model 与 bench_train_perf 缺省已改 batch=8，当前缺省见 train.md §13.20。）T5 其它 GPU 口径：节点级命令批 `MYLIB_V3_TRAIN_CMD_BATCH`（缺省开；整段
   跨节点命令批为负结果不采用，同 §11.7 缓冲池不回池）、批尾合并读回
   `MYLIB_V3_TRAIN_GRAD_EPILOGUE`（缺省开）、conv2d 反向 dW/db 并行
   `MYLIB_V3_CONV_BWD_PARALLEL`（缺省开，dW 仅 WN≤1024 走 256 线程组归约，db 恒并行；空间分段+
   二段归约版已弃用）、fp32
   前向 GEMM 32×32 分块（旧 8×8 经 `MYLIB_V3_CONV_GEMM8=1` 可 A/B，配对 A/B 116.0 vs
   124.3 ms）、BN 训练态空间并行版（开关 `MYLIB_V3_BN_FAST` 缺省开，仅 fp32 且每通道元素数
   T=EC/C≥4096 生效，"0"=旧单通道核；fp16 恒走旧路径）、节点计时诊断 `MYLIB_V3_TRAIN_NODE_TIMING`（缺省关）。
   测试：`test_v3_batch_parity`（RHI 批化 GPU vs 逐样本，loss |diff|=0、梯度 max_abs=1.86e-4；
   RHI 批化 vs CPU 批化跨设备容差）、`test_v3_train_gpu`（`rhi_batch_allowed`：fwd_gpu=37、
   fwd_batch_cpu=0、bwd_gpu=32+5、bwd_batch_cpu=0）等 14 项全绿（实现轮与质量轮独立复跑；明细见 train.md §13.19）。
8. **训练 fp16 路线 A（T13，2026-12-20）**：`TrainOptions.autocast` 显式开启后，`Trainer` 在 `set_device` 前建立整 run `compute::precision_scope`，并钉 `rhi::fp16_legacy_fp32=true`（与推理 `GpuExecSession` track="A" 同义，避免 DXC native `_fp16_native`/路线 B 被选中）；析构恢复进入前状态，不改变 v1/推理既有行为。GPU 激活与梯度缓冲走 fp16 存储（`upload_grad` 按 `active_dtype()` 分配），计算核仍为路线 A（fp32 算）；主权重/优化器状态/BN 统计/loss 仍 fp32。GPU 梯度上传/累加/下载边界按 GpuTensor dtype 自动转换，`SKIPPED` 丢步由 GradScaler 在 step 前处理。实测（train.md §13.23）：干净 batch8 fp32 3 次中位 121.883、fp16 341.942 ms/图（2.81× 慢，现有 fp32-only 快路回退旧核）；`skipped_steps=0`、`loss_scale=65536`、`fwd_gpu=37 bwd_gpu=32+5`、0 CPU 回退。CPU/非 DX12 下 autocast no-op/拒绝；T13 只做路线 A，E1 ≤100 未达，native half 与 fp16 快路属 T14。


