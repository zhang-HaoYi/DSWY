# RHI command_queue 抽象化 + DX12 三队列重叠设计（L2-A）

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将 `rhi::command_queue` 升级为 RHI 抽象接口（承载「提交一批命令并交由后端执行」能力），
GL/DX 各自实现，DX 端实现 DIRECT/COMPUTE/COPY 三硬件队列重叠（上传/计算/读回），遵循「就繁原则」。

**Architecture:**
- `command_queue` 保留同名，改为抽象接口；纯 CPU 排队实现沉入 GL submitter
- 新增加 `submitter` 概念：command_queue 链式持有 submitter，按 active backend 自动路由
- `dx12_command_queue`：DIRECT(渲染/计算) + COMPUTE(纯计算) + COPY(上传/读回) 三硬件队列 + 各自独立 fence
- dispatcher 走 rhi 路径，不后端化；AI 层用户无感知

**Tech Stack:** C++20, RHI, DirectX 12（三硬件队列）, OpenGL（软实现）, Command Allocator/Buffer

---

## Global Constraints

- **就繁原则**：DX 存在而 GL 不存在的特性，DX 直接实现、GL 软实现或空位实现；反之亦然。后端各自最优，RHI 抹平差异。
- **dispatcher 不后端化**：`compute_shader_dispatcher` 的 batch 调度机制（recorder / 批尾提交）保持后端无关，仅通过 `command_queue` 抽象接口提交，不让 dispatcher 感知 GL/DX。
- **AI 层无感**：`gpu_forward/backward_dispatcher` 与 `yolov8_network` 继续调 `execute_shader`/`upload_to_gpu`，不引入三队列概念。
- **不撞名**：保留 `rhi::command_queue` 作为抽象接口；现有纯 CPU 优先级队列实现改为 GL 软实现（或 default 基类实现），不新建同名类。
- **DX 命令缓冲类型参数化**：`dx12_command_buffer` / `dx12_command_pool` 当前硬编码 `D3D12_COMMAND_LIST_TYPE_DIRECT`，需按目标队列类型（DIRECT/COMPUTE/COPY）参数化——COPY 列表不能进 DIRECT/COMPUTE 队列，反之亦然。
- 三队列 fence：每条硬件独立 `ID3D12Fence`（复用现有 `dx12_fence` 类），支持 COPY 上传完成→COMPUTE 计算→COPY 读回的流水衔接。
- 保持向后兼容：现有调用方无修改。

### 日志规范
- **格式**: `<ModuleName> 日志内容`，允许 `{}` 格式化
- **日志级别**: `MES::_log` 详细、`MES::_inf` 一次性、`MES::_war` 告警、`MES::_err` 错误
- **模块名称**: `<RHI_CommandQueue>` 接口抽象、`<DX12_CommandQueue>` 三队列、`<GL_CommandQueue>` 软实现

---

## 背景与现状（已核实）

### 为什么需要
- RHI `device`/`context` 无任何多队列/queue-type 接口；`types.h` 无 `command_queue_type` 枚举。
- `dx12_context` 只建 1 条 DIRECT 队列 + 1 共享 fence（`dx12_context.h:532-562` / `:539` / `:549`）。
- `dx12_command_buffer`（`dx12_command.h:34`）与 `dx12_command_pool`（`:698` `:720`）硬编码 DIRECT。
- 上传/读回（`dx12_device.h:408-467`）每次独立 submit + `wait_for_gpu`，不经过 dispatcher 批次，是重叠收益最大的切入。
- 全 `include/rhi` 无任何同设备三队列/异步重叠实现（仅有跨设备 multi-gpu）。

### 现有 rhi::command_queue 语义（不能丢失）
`command_queue.h` 的 `rhi::command_queue` 当前是**纯软件异步命令队列**（CPU 侧优先级队列，线程安全提交）：
- `command_recorder` 录制 → `command_batch` 打包 → `command_queue::submit` → `try_dequeue`/`wait_dequeue` → `command_executor::execute_batch` 翻译到 command_buffer 执行。
- compute_shader_dispatcher 的 Task 10 批处理用 `batch_queue_`（`command_queue` 值类型，`compute_shader.h:828`）做「批内命令快照入队 → 调用线程即消费线程 → 批尾 submit_and_wait」。

**关键**：dispatcher 只用 `submit(batch)` / `try_dequeue()` / `set_batch_submit_callback` / `wait_all` 这些后端无关 API。这是「保留 command_queue 接口 + submitter 路由」的基础。

### 就繁原则映射
| 能力 | DX（直接实现） | GL（软/空位实现） |
|------|----------------|------------------|
| 三硬件队列 DIRECT/COMPUTE/COPY | ✅ 每条硬件队列 + 独立 fence | ❌ 单队列，退化为现行批处理 |
| 上传/读回走 COPY 队列异步重叠 | ✅ COPY 队列独立提交，可用 fence 不等 | ❌ map/memcpy 同步，走现行 |
| 批处理 | 三队列上按阶段分发 | 现行 CPU 排队 + 批尾 glFinish |

---

## 设计

### 核心分层

```
command_queue（RHI 抽象接口，保留同名）
  ├─ 后端无关提交语义：submit(batch) / try_dequeue() / wait_all() / 批尾回调
  └─ 内部持有 submitter（实际提交通道，按 active backend 自动路由）
        ├─ gl_submitter（软实现）：现行 CPU 优先级队列 + 批尾同步（GL=glFinish）
        └─ dx12_submitter（硬实现）：DIRECT/COMPUTE/COPY 三硬件队列 + 各自 fence
```

- `command_queue` 接口语义 = 「提交一批命令并交由后端执行」。
- `submitter` = command_queue 链式持有/关联的提交通道，按 [active_device.h](include/rhi/active_device.h) 的 `get_active_backend_type()` + [backend_registry.h](include/rhi/backend_registry.h) 自动路由。
- dispatcher 的 `batch_queue_` 继续用 `command_queue` 接口（自动路由到 GL/DX），零后端化。

### command_queue_type 枚举

`types.h` 新增（描述后端能力的**最大值**，即 DX 的主形态）：

```cpp
enum class command_queue_type {
    graphics,  // DIRECT：图形 + 计算（DX）
    compute,   // COMPUTE：纯计算，可与 graphics/copy 并行（DX）
    copy       // COPY：上传/读回（DX 原生 COPY 队列）
};
```

**GL 端多对一软映射**：GL 是单上下文单队列，无独立 compute/copy 硬件队列。
三个枚举值在 GL 端**全部路由到同一个软实现队列 `gl_submitter`**（单实例），
按提交先后顺序执行，无并行。即 GL 用「多枚举值 → 单一软队列」抹平差异，
符合就繁原则（DX 直接实现，GL 软实现/空位）。

---

## 文件结构

| 操作 | 文件路径 | 职责 |
|------|----------|------|
| Modify | `include/rhi/types.h` | 新增 `command_queue_type` 枚举 |
| Modify | `include/rhi/command_queue.h` | `command_queue` 改为抽象接口，新增 `submitter` 基类；CPU 实现沉入 GL |
| Modify | `include/rhi/opengl/gl_command_queue.h` (或保持 header-only) | GL 软实现：CPU 排队 + 批尾同步 |
| Create | `include/rhi/directx12/dx12_command_queue.h` | DX12 三硬件队列 + 独立 fence |
| Modify | `include/rhi/directx12/dx12_context.h` | 创建三队列（direct/compute/copy）+ 各自 fence，暴露 getter |
| Modify | `include/rhi/directx12/dx12_command.h` | `dx12_command_buffer`/`dx12_command_pool` 命令列表类型参数化 |
| Modify | `include/rhi/directx12/dx12_device.h` | `upload_buffer_to_gpu`/`download_buffer_from_gpu` 走 COPY 队列 |
| Modify | `include/rhi/active_device.h` | 提供 submitter 自动路由入口（或复用 `get_active_backend_type()`） |
| Modify | `include/rhi/compute_shader.h` | `batch_queue_` 适配接口（最小改动，不后端化） |
| Create | `tests/rhi/test_command_queue_triple.cpp` | 三队列专项测试 |

---

## Task 列表

### Task 1: `types.h` 新增 `command_queue_type`

- [ ] 在 `include/rhi/types.h` 新增 `enum class command_queue_type { graphics, compute, copy };`
- [ ] 补充中文注释说明各自用途（graphics=渲染/计算默认，compute=纯计算，copy=上传/读回）

**Covers:** [L2-A-1] 类型基座

### Task 2: `command_queue` 抽象接口化 + `submitter` 基类

- [ ] `command_queue.h` 的 `command_queue` 类改为抽象接口：保留 `submit/set_batch_submit_callback/wait_all/get_pending_count/get_statistics` 等后端无关语义为虚方法
- [ ] 新增 `submitter` 抽象基类（或接口），声明「提交后端的提交通道」；`command_queue` 持有一个 submitter（默认按 active backend 构造）
- [ ] 现有纯 CPU 优先级队列实现提取为 `gl_submitter`（或 default 基类实现），保留线程安全排队 + 优先级队列 + batch_id 逻辑
- [ ] 确认 `compute_shader.h` 的 `batch_queue_`（值类型 `command_queue`）在新抽象下如何持有看手（若接口不能值持有，改为智能指针或保 default 实现）

**Covers:** [L2-A-2] 接口化

### Task 3: DX12 三硬件队列创建（dx12_context）

- [ ] `dx12_context::create_command_queue()` 扩展为创建三队列：`m_direct_queue`(DIRECT) / `m_compute_queue`(COMPUTE) / `m_copy_queue`(COPY)
- [ ] 每条队列配独立 `ID3D12Fence` + fence_value + 事件（复用现有 `dx12_fence` 类，`dx12_device.h:20-78`）
- [ ] 暴露 getter：`get_compute_command_queue()` / `get_copy_command_queue()`；保留原 `get_command_queue()` 指向 DIRECT
- [ ] `wait_for_gpu` 泛化为按队列等待（或新增按队列 wait 方法）

**Covers:** [L2-A-3] 三队列基座

### Task 4: DX12 命令缓冲类型参数化（dx12_command）

- [ ] `dx12_command_buffer` 构造函数新增命令列表类型参数（默认 DIRECT），`CreateCommandList` 用该类型
- [ ] `dx12_command_pool` 新增类型成员，`CreateCommandAllocator` 用该类型；新增 `create_command_buffer(type)`
- [ ] 确保 COPY 类型列表只承载 `CopyBufferRegion`/barrier，不执行 graphics/compute 命令

**Covers:** [L2-A-4] 命令列表类型化

### Task 5: 上传/读回切 COPY 队列（dx12_device）

- [ ] `upload_buffer_to_gpu`：`ExecuteCommandLists` 从 `m_command_queue(DIRECT)` 改为 `m_copy_queue`
- [ ] `download_buffer_from_gpu`：同样提交 COPY 队列，`readback_data` 在 COPY 完成 fence 后执行
- [ ] 评估是否保留每次 wait（正确性优先）或提供异步 fence 变体（用于重叠）；本阶段至少保证 COPY 队列独立提交

**Covers:** [L2-A-5] 传输重叠切入（收益最大）

### Task 6: dx12_command_queue（三队列提交封装）

- [ ] `dx12_command_queue`（或 dx12_submitter）封装三队列：按 batch 内容路由到 compute/copy 队列
- [ ] 上传→计算→读回 fence 衔接：COPY 完成 signal → COMPUTE wait → 计算 signal → COPY wait
- [ ] 无需要多队列时退化为 DIRECT 单队列（兼容现有 dispatch 路径）

**Covers:** [L2-A-6] 三队列调度封装

### Task 7: compute_shader 适配 + 自动路由

- [ ] `compute_shader.h` 使用 `command_queue` 抽象（持 submitter），不后端化
- [ ] 确认 AI 层 `execute_shader`/`upload_to_gpu` 调用零改动

**Covers:** [L2-A-7] dispatcher 兼容

### Task 8: 新测试 + 双臂回归

- [ ] `tests/rhi/test_command_queue_triple.cpp`：验证 DX 三队列创建、上传走 COPY、计算正确、读回正确、fence 衔接
- [ ] GL：`test_all_gpu --opengl` 回归全过
- [ ] DX：`test_all_gpu --dx12` 回归全过
- [ ] `test_rhi_opengl` / `test_rhi_dx12` 编译链接通过

**Covers:** [L2-A-8] 验证

---

## 待确认实现细节（子代理实施前需敲定）

1. `command_queue` 无法被值持有（抽象接口）后，`compute_shader.h` 的 `batch_queue_` 是改 `std::unique_ptr<command_queue>` 还是保留 default 软实现基类。倾向后者（改动最小、不后端化）。
2. submitter 自动路由入口：新建 `active_device` 的 `make_submitter()`，还是 `command_queue` 内部按 `get_active_backend_type()` 自行构造。倾向后者（command_queue 自持）。
3. 上传/读回本阶段「保持每次 submit_and_wait」还是「返回后不等」：为保证正确性，本阶段先保持等（COPY 队列独立提交已获得与计算的重叠机会），异步 fence 变体作后续优化。

---

## 验收标准

1. `command_queue` 为抽象接口，`gl_submitter` / `dx12...submitter` 为其实现，语义不与纯 CPU 队列冲突。
2. `dx12_context` 创建 direct/compute/copy 三队列，各配独立 fence；`dx12_command_buffer/pool` 支持 COPY 列表类型。
3. 上传/读回走 COPY 队列，与 compute dispatch 有重叠可能。
4. `test_all_gpu --opengl` 16/16，`test_all_gpu --dx12` 全过，`test_command_queue_triple` 通过。
5. AI 层（gpu_forward/backward_dispatcher、yolov8_network）零改动、零后端感知。