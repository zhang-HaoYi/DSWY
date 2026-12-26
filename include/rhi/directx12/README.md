# DirectX 12 RHI 模块

## 模块概述

DirectX 12 RHI（Render Hardware Interface）模块是 My_lib 渲染抽象层的 Windows 平台实现，封装了 Direct3D 12 API，提供跨平台的图形渲染接口。该模块实现了完整的 GPU 资源管理、管线状态管理、命令提交等功能。

### 版本信息

- 主版本：1.2.0
- 目标平台：Windows（仅限 `_WIN32`）
- 最后更新：2026-11-15（T1：dx12_submitter 桩→真实实现，见 §13）

### 支持的功能特性

| 特性 | 支持状态 |
|------|----------|
| 计算着色器 | ✅ 支持 |
| 曲面细分 | ✅ 支持 |
| 几何着色器 | ✅ 支持 |
| 光线追踪 | 🔧 可选支持 |
| 网格着色器 | 🔧 可选支持 |
| 可变速率着色 | 🔧 可选支持 |
| 采样器反馈 | 🔧 可选支持 |
| 保守光栅化 | ✅ 支持 |
| 平铺资源 | ✅ 支持 |
| 根签名 1.1 | ✅ 支持 |

---

## 文件结构

```
directx12/
├── dx12_backend.h          # 特性查询 + 内联注册入口 register_dx12_backend()（权威注册为 rhi::directx12::register_backend() 纯函数，实现随 src/rhi_dx12/dx12_backend_register.cpp；无静态自动注册实例）
├── dx12_context.h          # 设备上下文与初始化
├── dx12_device.h           # 设备抽象与资源创建
├── dx12_command.h          # 命令缓冲区与命令池
├── dx12_resources.h        # 缓冲区、纹理、采样器
├── dx12_pipeline.h         # 图形/计算管线
├── dx12_shader.h           # 着色器编译与管理
├── dx12_descriptor_set.h   # 描述符集与描述符池
├── dx12_utils.h            # 工具函数与格式转换
├── dx12_staging_buffer.h   # 暂存缓冲区（CPU-GPU 传输）
├── dx12_texture_staging.h  # 纹理暂存
├── dx12_multi_gpu.h        # 多 GPU 枚举与选择
└── dx12_shader_variant.h   # 着色器变体编译缓存
```

---

## 核心组件说明

### 1. dx12_context - 设备上下文

`dx12_context` 是 DirectX 12 渲染的核心入口，负责：
- 创建和管理 `ID3D12Device`
- 管理命令队列
- 创建交换链
- GPU 同步（Fence 机制）
- 自动 GPU 选择

```cpp
class dx12_context : public context {
    bool initialize();                          // 默认初始化
    bool initialize_with_window(HWND, int, int); // 窗口绑定初始化
    bool initialize_with_device(ComPtr<ID3D12Device>); // 外部设备初始化
    bool initialize_with_adapter(ComPtr<IDXGIAdapter1>, D3D_FEATURE_LEVEL); // 指定适配器初始化
    bool initialize_with_gpu_selection();       // GPU 自动选择初始化
};
```

### 2. dx12_device - 设备抽象

`dx12_device` 提供资源创建的统一接口：

```cpp
class dx12_device : public device {
    std::unique_ptr<buffer> create_buffer(...);
    std::unique_ptr<texture> create_texture(...);
    std::unique_ptr<sampler> create_sampler(...);
    std::unique_ptr<shader> create_shader(...);
    std::unique_ptr<graphics_pipeline> create_graphics_pipeline(...);
    std::unique_ptr<compute_pipeline> create_compute_pipeline(...);
    std::unique_ptr<command_pool> create_command_pool();
    std::unique_ptr<descriptor_pool> create_descriptor_pool(...);
};
```

### 3. dx12_command_buffer - 命令缓冲区

支持完整的渲染命令：

```cpp
class dx12_command_buffer : public command_buffer {
    void begin();                              // 开始记录
    void end();                                // 结束记录
    void draw(uint32_t vertex_count, ...);     // 绘制
    void draw_indexed(uint32_t index_count, ...); // 索引绘制
    void dispatch(uint32_t x, uint32_t y, uint32_t z); // 计算分发
    void transition_resource(...);             // 资源状态转换
    void copy_buffer(...);                     // 缓冲区复制
    void copy_buffer_to_texture(...);          // 缓冲区到纹理复制
    void clear_color(...);                     // 清除颜色
    void clear_depth_stencil(...);             // 清除深度模板
};
```

### 4. dx12_shader - 着色器管理

支持 HLSL 和 GLSL（自动转换）：

```cpp
class dx12_shader : public shader {
    // 支持 GLSL 到 HLSL 的自动转换
    // 支持顶点、像素、几何、计算着色器
    D3D12_SHADER_BYTECODE get_vertex_bytecode() const;
    D3D12_SHADER_BYTECODE get_pixel_bytecode() const;
    D3D12_SHADER_BYTECODE get_compute_bytecode() const;
};
```

### 5. dx12_staging_buffer - 暂存缓冲区

用于 CPU 与 GPU 之间的数据传输：

```cpp
class dx12_staging_buffer : public buffer {
    void* map();                               // 映射到 CPU 内存
    void unmap();                              // 解除映射
    void upload_to_gpu(ID3D12GraphicsCommandList*); // 上传到 GPU
    void download_from_gpu(ID3D12GraphicsCommandList*); // 从 GPU 下载
};
```

### 6. dx12_buffer_pool - 显存缓冲池（rhi::buffer_pool 实现）

实现统一 `rhi::buffer_pool` 接口（`buffer_pool.h`），用 DX12 原生机制：

- **2 幂分桶 + LRU 驻留上限 + OOM 跨桶救援 + 拷贝夹取**（T7 对齐 GL 已验证的分桶/LRU 机制、按 DX12 自身语义落地）：
  - **2 幂分桶**：空闲表按「≥ 请求字节数的最小 2 幂（最小桶 1KB）」分组，同桶任何 ≤ 桶大小的请求均可复用（消除精确尺寸分组在高形状多样性工况下的大量唯一尺寸桶）
  - **LRU 驻留上限**：每桶空闲驻留字节预算（默认 64MB，`set_bucket_vram_budget` 可调）超限按 LRU 物理驱逐（`delete` 释放 `ID3D12Resource`）；空闲对象总数上限 2048，超限按【全局 LRU】跨桶补驱逐
  - **OOM 跨桶救援**：`obtain_raw` 新建失败（如 E_OUTOFMEMORY）时按全局 LRU 从【全部桶】的 free 驱逐空闲缓冲，直到累计释放 ≥ 请求桶大小（或 free 全空），打印 `_war` 后重试一次，仍失败转空 buffer 告警（不抛穿公共 API）
  - **拷贝夹取**：`copy_from_upload` / `copy_to_readback` 把拷贝范围夹到两侧资源实际宽度（桶大小 ≥ 逻辑尺寸），防 `CopyBufferRegion` 源越界 → GPU 页错误 → `DEVICE_REMOVED`
  - **池纪元（generation）**：每次物理驱逐递增（`rhi::buffer_pool::generation()` 非虚访问），描述符缓存完整键混入该值——跨调度器共池时驱逐后兄弟调度器缓存一律 miss 重建，消除悬垂资源地址假命中
- **延迟退役**：release/gpu_tensor 析构 → 自定义删除器 → 入 pending 队列标记提交序号；`retire_until(submit_seq)` 由调用方（compute dispatcher 联动）在 GPU 提交确认完成后调用，把 `release_seq <= submit_seq` 的缓冲退回空闲表可复用
- **COM 生命周期**：池以裸指针持有 `dx12_staging_buffer`，销毁时由析构释放 `ID3D12Resource`
- `stats_summary()`：`created/reused/pending/free/bytes/evicted` 摘要串
- 接入：`gpu_backend::initialize` directx12 分支创建池并 `set_pool_linkage`（advance / retire_all / retire_batch / generation 四回调，与 GL 分支对称）

### 7. dx12_shader_reflection - 着色器反射独立封装

对齐 `gl_shader_reflector` 的职责，用 D3DReflect + ID3D11ShaderReflection 反射 HLSL 字节码，
产出统一 `shader_reflection_data`（cbuffer → uniform_buffer、Texture → texture、RW* → storage buffer、
SV_* 签名 → vertex/fragment 输入输出、push_constant_size）。

`dx12_shader` 提供 `get_reflection()`（全阶段合并）与 `get_compute_reflection()`（仅计算阶段）。

### 8. dx12_vram_monitor - 显存监视器

对齐 `gl_vram_monitor` 的接口，用 DXGI 1.4 `IDXGIAdapter3::QueryVideoMemoryInfo`（LOCAL 段）
查询显存总量/当前使用量；适配器选显存最大的非软件卡。供训练健康输出、显存告警独立使用。

### 9. dx12_command_pool - 多分配器命令池

命令池持有空闲 `ID3D12CommandAllocator` 池：每个 command_buffer 独占一个 allocator（避免多帧
并行录制时共享 allocator 的 Reset 冲突），析构时归还池内复用；提供 `preallocate(n)` 预分配与
`free_allocator_count()` 诊断。

### 10. dx12 异构交火（multi-GPU crossfire）

`dx12_explicit_multi_gpu` 提供异构设备交火能力：
- `detect_linked_groups()`：按「厂商 + 设备 ID」分组，每组异构设备各自创建 device/command_queue/
  共享 fence，并分配 node mask（单设备退化为单卡组）
- 跨 GPU 共享：`create_shared_resource/open_shared_resource`（共享堆 + 共享句柄）、
  `create_shared_fence/open_shared_fence`（跨设备 fence 同步）
- 跨设备依赖：`wait_device_fence/signal_device_fence/wait_for_other_device`
- 负载分配：`distribute_work_by_vram`（按显存占比切分工作单元）
- GL 端（`gl_explicit_multi_gpu`）维持单显卡占位（不支持跨 GPU 共享，明确告警）

### 11. DX12 三硬件队列重叠（RHI v1.4.0, 2026-08-24）

- **`dx12_context` 三硬件队列**：创建 `DIRECT/COMPUTE/COPY` 三条 `ID3D12CommandQueue` +
  各自独立 `ID3D12Fence`/事件，暴露 `get_command_queue()`(DIRECT)/`get_compute_command_queue()`/
  `get_copy_command_queue()`；`wait_for_gpu`/`wait_for_compute_gpu`/`wait_for_copy_gpu` 按队列等待。
- **命令列表类型参数化**（`dx12_command.h`）：`dx12_command_buffer`/`dx12_command_pool` 支持
  `D3D12_COMMAND_LIST_TYPE_DIRECT/COMPUTE/COPY`，新增 `create_command_buffer_of_type()`。
- **上传/读回走 COPY 队列**（`dx12_device.h`）：`upload_buffer_to_gpu`/`download_buffer_from_gpu`
  两段式传输——DIRECT 队列做 `UA→COPY_DEST/COPY_SOURCE→UA` 状态转换，COPY 队列仅 `CopyBufferRegion`
  （COPY 命令列表禁止录制 `TRANSITION` 屏障，见下方坑）。
- **`dx12_command_queue.h`（新增）**：`dx12_submitter` 封装三队列，提供 `submit_transfer_compute_readback`
  （COPY signal → COMPUTE wait → 计算 signal → COPY wait 的跨队列 fence 衔接）。
  **T1（2026-11-15）起为真实实现**：submit 真提交到硬件队列、submit_recorder 真翻译、
  try_dequeue/wait_dequeue 真出队——语义与 command_type 对照表见 **§13**。
- ⚠️ **坑：COPY 列表内排列 TRANSITION 屏障非法**——`D3D12_COMMAND_LIST_TYPE_COPY` 禁止录制
  `D3D12_RESOURCE_BARRIER_TYPE_TRANSITION`（仅 ALIASING/UAV），否则 `DEVICE_REMOVED`。状态转换必须
  由 DIRECT/COMPUTE 队列负责；COPY 列表只做 `CopyBufferRegion`。
- RHI 侧 `command_queue` 已抽象接口化（`command_queue.h`）+ `submitter` 提交通道按 active backend 自动路由，
  纯 CPU 排队逻辑沉入 `gl_submitter` 软实现（就繁原则：DX 直接实现，GL 软映射）。

### 12. 回缓冲深度附件（T9，2026-10-27）

**归属（E1，与 GL「默认帧缓冲自带深度」对称）**：深度资源**只由 `dx12_context` 持有**，
调用方/example 不建、不持有、**不 new/delete 任何 `ID3D12Resource`**（example 只借回缓冲裸指针）。

**成员与创建**（`dx12_context.h`）：

| 项 | 取证位置 | 口径 |
|---|---|---|
| `m_depth_stencil` / `m_depth_state` / `m_depth_width/height` / `m_depth_descriptor_size` | `:1161-1165` | 深度资源与状态跟踪，均在 context 私有区 |
| `create_backbuffer_depth(w, h)`（私有） | `:1051-1105` | `DXGI_FORMAT_D32_FLOAT` + `ALLOW_DEPTH_STENCIL`（`:1069`、`:1073`），**初态 `COMMON`**（`:1082`），clear value Depth=`1.0f`/Stencil=`0`（`:1075-1078`）；DSV 写入**既有 `m_dsv_heap` 的唯一槽**（堆 `NumDescriptors = 1`，`:1035-1040`；视图 `:1091-1093`）——**未新建堆** |
| `ensure_backbuffer_depth()` | `:640-649` | **幂等**：已存在且尺寸一致直接返回 true；尺寸变化才重建（先 `Reset` 旧资源 `:1055`，状态随之复位 `COMMON` `:1097`） |
| 挂载点 | `:1130`（`create_render_targets()` 末尾） | 首建与 resize 共用同一路径 ⇒ **resize 自动跟随**；失败**不阻断渲染**，由调用方按 `has_backbuffer_depth()` 降级（`:1129-1130`；`dx12_device.h:728` 透传） |
| 释放 | `shutdown()`（`dx12_context.h:287`）内 `m_depth_stencil.Reset()` + 状态/尺寸复位（`:303-305`） | — |

**`begin_ui_render_pass(..., bool use_depth = false)` 新形参（`dx12_command.h:779-780`）**：

- 形参**带默认值** ⇒ 既有调用方（`src/engine/ui_canvas_bridge.cpp:433`、`src/UI/rhi/rhi_ui_renderer.cpp:1750`）
  零改动、行为逐位不变。
- `use_depth = true` 分支（`:803-823`）：① `ensure_backbuffer_depth()` → ② 按上下文跟踪状态发起
  **一次** `COMMON → DEPTH_WRITE`（`:811-815`，已处于 DEPTH_WRITE 则不发）→ ③
  `ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr)`（`:818-820`，
  D32 纯深度无模板 ⇒ 只清深度位）→ ④ `set_render_targets(1, &rtv, FALSE, &dsv)`（`:822`）。
- 附件不可用 ⇒ `_war` 提示后按**无深度**渲染降级，不崩（`:804-808`）。
- `end_ui_render_pass` **不动深度状态**（`:778`）。

**深度资源状态纪律（跨帧保持 DEPTH_WRITE）**：

- 初态 `COMMON`；**每帧只清深度、不重建资源**；首次开深度后状态跨帧保持 `DEPTH_WRITE`。
- **`present()` 明确不重置深度状态**（`dx12_context.h:449-452`）：D3D12 允许同一资源跨帧保持
  `DEPTH_WRITE`（前提每帧清深度）；若 present 重置，下一帧会对**实际已处于 DEPTH_WRITE** 的资源
  再发 `COMMON → DEPTH_WRITE` ⇒ **非法屏障**（debug layer 报错甚至设备移除）。
- resize ⇒ 资源重建 ⇒ 状态复位 `COMMON`，下趟重新转换。
- 状态纪律与格式纪律的完整注释见 `dx12_context.h:624-637`（**格式恒 `D32_FLOAT`**，
  必须与 PSO 的 `rendering.depth_attachment_format` 严格一致）。

**`end_ui_render_pass` 的 DSV 解绑段（交接 §8b.2「未验证改动」，本轮以代码现状为准）**：

- **现状：保留，在位**（`dx12_command.h:836-844`）——开过深度的那一趟，先把 OM 上的 DSV 解绑
  （`set_render_targets(1, &rtv, FALSE, nullptr)`，颜色附件保持绑定），再做
  `RENDER_TARGET → PRESENT` 屏障。
- **理由（写在 `:831-835` 注释）**：D3D12 规定回缓冲转 `PRESENT` 前 OM 上不应仍绑着 DSV，
  交换链 Present 会对回缓冲做内部拷贝，DSV 仍绑定 ⇒ 驱动侧状态不一致。
- **实测状态：既未被证实必要、也未被证实有害**（交接 §8b.2 记录「无深度时崩溃率反而更高 7/10 vs 2/10」，
  该崩溃后续已定性为环境完整性问题，见 `docs/rhi_dev_log.md` T9 段）⇒ 如实标注为
  **「已保留 + 合规理由 + 未被实测证实必要」**，回退与否留给后续裁决。

**z 口径（配套，落在 example 而非本模块）**：D3D12 裁剪空间 `z ∈ [0, w]`（NDC `z ∈ [-1,1]` ⇒ 映射
`[0,1]`），故 HLSL VS 输出 `float4(pos.xy, pos.z*0.5+0.5, 1.0)`
（`examples/云杼/模型预览/preview_app.cpp:244`）；**GLSL 不动**（GL 已是 `[-1,1]`）。
不改这条会把 `z<0` 的那半几何裁掉。

**已知限制**：`m_dsv_heap` 仅 1 个描述符（单张深度够用）；`m_frame_count = 2` 但示例每帧
`submit_and_wait` ⇒ 单张深度安全；将来改异步双帧需每回缓冲一张（`dx12_context.h:636-637`）。

**⚠️ 与适配器配置项的关系**：UI 适配器配置的 `enable_depth_test` **在 DX12 适配器空转**
（`include/UI/Window/adapter/dx12_window_adapter.h:40` 存 `m_config` 后本文件无任何引用；
GL 适配器 `opengl_window_adapter.h:131`、`:160` 才真正读取）⇒ **该配置项对 DX12 无效**，
DX12 深度只由调用方在命令侧 `begin_ui_render_pass(..., true)` 开启。本轮不修适配器（计划 §3 明确不做）。

---

### 12b. 多贴图绑定与设备级共享 SRV 表堆（T2b，2026-12-19）

> 范围：`include/rhi/resources.h` 新增一个带默认实现的非纯虚函数；
> DX12 侧新增设备级共享 shader-visible SRV 表堆与表绑定覆写。
> 权威范围见 `docs/compose/plans/2026-10-27-pmx-loading-and-preview-enhance.md` §6 的 T2。

**抽象面（只增不改）**：`include/rhi/resources.h:300-328` 新增

| 项 | 口径 |
|---|---|
| 声明 | `virtual void bind_graphics_texture_table(uint32_t first_slot, texture* const* textures, uint32_t count)` |
| 纯虚性 | **非纯虚**（带默认实现）。既有三个调用方（`src/UI/rhi/rhi_ui_renderer.cpp`、`examples/云杼/模型预览/preview_app.cpp`、`include/rhi/debug/debug_resource.h`）零改动、行为逐位不变 |
| 默认体 | 循环 `count` 次调用既有 `bind_graphics_texture(first_slot + i, textures[i])`；`textures == nullptr` 或 `count == 0` 直接返回 |
| 槽位契约 | `textures[i]` 落到 `first_slot + i` 槽；**非零 `first_slot` 是受支持用法**，DX12 覆写按同一偏移落槽（见下「槽位契约」小节） |
| 未覆写后端 | GL / WebUI / 调试包装一律走默认实现 ⇒ 等价于逐槽旧接口调用，无需任何改动 |

**设备级共享 SRV 表堆（`include/rhi/directx12/dx12_context.h`）**：

| 项 | 取证位置 | 口径 |
|---|---|---|
| 容量常量 | `k_srv_table_capacity = 256`（T2c-a 由 64 扩到 256） | 与既有 `m_dsv_heap` 同构的「上下文持有、命令侧只写槽」归属；扩容依据见下「容量复算」小节 |
| `ensure_srv_table_heap()` | 公共区 | **幂等**懒建：`CBV_SRV_UAV` + `SHADER_VISIBLE`，失败打 `_err` 并保持空 |
| 建堆时机 | `create_descriptor_heaps()` 末尾（有窗口路径）+ 命令侧按需（无窗口路径） | 失败**不阻断**建堆流程（`_war` 后由命令侧退回单贴图旧路径） |
| 槽位句柄 | `get_srv_table_cpu_handle(slot)` / `get_srv_table_gpu_handle()` | 越界（`slot >= 256`）或未建堆返回空句柄（`ptr == 0`） |
| 释放 | `shutdown()` 内 `m_srv_table_heap.Reset()` + 步长归零 | 命令侧**不得**跨 `shutdown` 持有该堆裸指针 |

**表绑定覆写（`include/rhi/directx12/dx12_command.h`）**：

1. 逐槽 `ID3D12Device::CopyDescriptorsSimple(1, 表堆第 base+i 槽, 该纹理自己的 SRV, CBV_SRV_UAV)`
   —— 注意该 API 在**设备**上而非命令列表上。
2. `SetDescriptorHeaps(1, &heap)` 一次（整段录制只需要一个 shader-visible 堆）。
3. `SetGraphicsRootDescriptorTable(m_srv_table_root_index, 表堆起始 + base × 步长)` ⇒ t0 起连续 N 槽。

**槽位契约（两后端一致，修复轮 2026-12-19）**：`textures[i]` 落到 `first_slot + i` 槽，
与基类默认实现同一口径。DX12 的描述符表把 t0 起连续 `srv_count` 个槽整体映射到表堆的
一段，故要落到 `first_slot` 就必须从段起点 `base` 起先把 t0..t(first_slot-1) 填成占位
描述符，再把本批纹理写进 `base + first_slot + i`，一次占用 `first_slot + n` 个连续槽
（该占用量记作 span，与槽数 n 不是同一个量）。`first_slot + n > capacity` 时退回默认
实现逐槽绑（不静默错位）。差异边界：默认实现完全不触碰 `first_slot` 之前的槽位，DX12
覆写会把它们填成本批第一个有效 SRV 的占位描述符——故需要保留低位既有绑定时**必须从 t0
起一次绑全**，分批绑定在 DX12 上会让第二批的低位占位覆盖第一批。

**槽位分配（环形游标 + 三元组缓存，T2c-a 定案）**：`CopyDescriptorsSimple` 是设备侧
CPU 立即拷贝，而 GPU 在 `ExecuteCommandLists` 之后才读堆 ⇒ 同一段录制里第二次写同一槽会
覆盖第一次的内容，先录的 draw 会读到后绑的贴图。故每次绑定从 `m_srv_table_cursor` 取一段
连续 span 槽并前移，`begin()` 复位为 0，录满 capacity 槽才回绕并打 `RHI_TRACE` 告警。

**容量复算（按 span 口径，T2c-a）**：三槽材质逐 draw 从 t0 起一次绑全 ⇒ 每次占 span = 3。
实测 PMX 资产（`tests/engine/res/models` 全部 20 个 .pmx）：

| 资产 | 材质数 | span=3 逐材质占用 | 唯一 (base, sphere, toon) 三元组 | 缓存后占用 |
|---|---|---|---|---|
| `茜特拉莉_夏日/茜特拉莉_夏日.pmx` | 24 | 72 | 13 | 39 |
| `芙宁娜/【芙宁娜】.pmx` | 32 | 96 | 11 | 33 |
| `明日方舟：终末地_祀/祀.pmx` | 34 | 102 | 18 | 54 |
| 目录组 `芙宁娜`（15 个 .pmx） | 80 | 240 | 32 | 96 |
| 目录组 `明日方舟：终末地_祀`（2 个 .pmx） | 64 | 192 | 32 | 96 |
| 目录组 `茜特拉莉_夏日`（5 个 .pmx） | 31 | 93 | 18 | 54 |

结论：64 槽在「34 材质单模型」（102 槽）与全部三个目录组（93 / 192 / 240 槽）上都会回绕，
故容量扩到 **256**；三元组缓存把实际占用降到最多 96 槽（利用率 37.5%），256 留足余量。
单次绑定占 span 最多 3，256 也仍远低于 D3D12 单堆 100 万描述符上限。

**三元组缓存表槽**（2026-10-27 方案 §5 登记的退路，T2c-a 落地）：同一段录制内，多个材质
常共用同一组 (first_slot, n, 纹理指针序列)。命中缓存时直接复用已拷好的那一段槽位并重发
`SetGraphicsRootDescriptorTable`，既不重复拷贝也不消耗新 span ⇒ 实际占用槽数 = 该段内不同
贴图组合数，而非材质数。缓存键为 FNV-1a 64 位哈希（`first_slot`、`n`、各槽纹理指针），
**按录制段失效**（`begin()` 与 `end()` 都清空），不会跨段引用被覆写的槽位。

**已知限制（deferred 提交与 begin() 复位）**：`begin()` 无条件把游标复位为 0，其前提是
「上一段录制提交的 GPU 工作已完成」——即上一段走 `submit_and_wait()`，或走
`submit_deferred()` 后调用方已 `wait_deferred()` 等到对应 fence 值。`begin()` 本身不查询
fence 状态，故该前提对 deferred 提交路径**不成立**：上一段 `submit_deferred()` 后未等待就
`begin()`，游标回 0 会重写仍在途 GPU 读取的槽位。使用 deferred 提交时必须先
`wait_deferred()` 再 `begin()`。详见 `docs/rhi_dev_log.md` 的 T2b 已知限制节。

**已知限制（count 超容量静默截断）**：`count > capacity` 时取 `n = min(count, capacity)`
（约 `dx12_command.h:807`），超出的纹理不绑、不报错。三槽调用（`count == 3`）不触发；
若将来有调用方一次传超过 capacity 张纹理，须自行分批或改用非零 `first_slot`。已登记在
`docs/rhi_dev_log.md`，无用例覆盖。

**空指针槽位**：拷「本批第一个有效 SRV」占位（不得留未初始化槽，否则着色器采样到非法
描述符）。整批无一有效 SRV（全空或全部未就绪）⇒ 退回默认实现（逐槽旧接口）。

**退化路径**（三处，行为与旧路径逐位一致）：无 context/device、表堆不可用、
整批无有效 SRV —— 一律调 `command_buffer::bind_graphics_texture_table(...)` 走默认体。

**根签名 srv_count 不动**：仍由 `dx12_pipeline.h` 的反射循环
（`for (const auto& tex : refl->textures) srv_count += ...`）自动决定，**未改任何构建逻辑**。
HLSL 声明 t0/t1/t2 ⇒ 反射 3 槽 ⇒ `NumDescriptors = 3`。新增只读查询
`dx12_pipeline_layout::get_srv_table_descriptor_count()` 供测试断言该反射结果。

**采样器**：三张贴图共用既有静态采样器 s0，**未新增采样器**。

**测试取证**（`tests/rhi/test_rhi_dx12.cpp`，均在既有目标内，未新增目标）：

| 用例 | 断言 |
|---|---|
| `rhi_multi_texture.default_table_bind_equals_sequential_single_binds` | 默认实现与 N 次旧接口调用的槽号/指针序列逐项相同；非零 `first_slot` 递增正确；`count=0` 与 `nullptr` 不产生调用 |
| `dx12_compute_fixture.shared_srv_table_heap_lifecycle` | 容量 = 256；懒建幂等；槽 0 句柄非空、槽 1 > 槽 0；越界返回空句柄 |
| `dx12_compute_fixture.three_slot_reflection_sets_srv_count_three` | HLSL 三槽 ⇒ 反射 `textures.size()==3`、`srv_count==3`、根参数索引 == 1（根常量在前） |
| `dx12_compute_fixture.three_slot_bind_and_sample_end_to_end` | 三张纯色纹理经表绑定真被采样：主路径读回 `(255,255,255)`；**判别力对照**把 t0 换黑后读回 `(0,255,255)` |
| `dx12_compute_fixture.three_slot_bind_respects_nonzero_first_slot` | `bind_graphics_texture_table(1, {绿, 蓝}, 2)` ⇒ t1 拿到绿（绿通道 255）、t2 拿到蓝（蓝通道 255）、t0 为低位占位（红 0）；读回 `(0,255,255)`。旧实现忽略 `first_slot` 时 t1 会拿到蓝纹理的绿 0 ⇒ 绿通道归零，即判别力所在 |

---

### 13. dx12_submitter 真实实现与 command_type 对照表（T1，2026-11-15）

> 范围：`dx12_command_queue.h` 由桩修成真实实现（计划 C13「submitter 双侧真实化」）。
> **本节 §13.3 的 command_type 对照表是 T5（vk_submitter 真翻译）的基准口径**：
> vk 侧必须逐项覆盖同一集合，每项给出 VK 翻译实现位置，或「不适用 + 理由」，
> 不得留下未解释项。

#### 13.1 接口语义（DX12 与 gl_submitter 的差异，逐接口）

| 接口 | gl_submitter（软实现） | dx12_submitter（T1 真实实现） | 取证位置（`include/rhi/directx12/dx12_command_queue.h`） |
|---|---|---|---|
| `submit(batch)` | 入 CPU 优先级队列；满则丢弃返回 false | **真提交**：录制为 `ID3D12GraphicsCommandList` → 路由队列 `ExecuteCommandLists` → `Signal(自持 fence, 单调值)`；上下文/设备/fence 缺失或在飞容量满 → **false**（真失败路径，不再是「只计数恒真」） | `:175-265`（容量/失败 `:176-193`，录制 `:195-218`，执行+Signal `:220-245`，登记 `:247-264`） |
| `submit_recorder` | extract → submit | 同左，走真翻译路径（**旧桩恒 false 已移除**） | `:271-281` |
| `try_dequeue()` | 取全序最小待执行批 | 取**第一个 fence 已确认完成**的在飞批次；空 / 全部未完成 → nullopt（**旧桩恒空已移除**） | `:284-293` |
| `wait_dequeue(timeout)` | cv 等新批次 | 等待已完成批次；GPU 完成无 cv 通知 ⇒ 2ms 切片轮询 fence，`submit` 会立即唤醒；超时 → nullopt | `:300-316` |
| `get_pending_count()` | 待执行批次数 | **在飞登记数**（已提交、未取回归档）——DX 硬件队列无「取回再执行」语义，批次在 submit 时已执行 | `:335-338` |
| `get_statistics()` | 队列统计 | `{在飞登记, total_submitted, total_executed, next_batch_id}`；`total_executed` 在出队归档时递增 | `:340-348` |
| `wait_all()` | 等消费者把队列排空 | 等自持 fence **全部已 Signal 值完成**（GPU 侧）+ 回收 zombie 分配器；**不消费 pending 登记**（与 gl 的后置条件差异，登记由 dequeue/clear 归档） | `:356-375` |
| `clear()` | 丢弃待执行批 | 丢弃登记；**未确认完成**的批次转 zombie（其命令分配器仍被 GPU 使用，延迟回池），已完成的直接释放；GPU 已提交工作不受影响 | `:323-332` |
| `set_batch_submit_callback()` | 旧桩忽略 | 每**成功提交**一批调用一次（锁外执行，供缓冲池 advance 联动） | `:378-381`（调用点 `:262-263`） |

**并发与 fence 单调性**：全部 `Signal` 在 `m_signal_mutex` 内「分配值 + 发射」串行
（`signal_on` `:695-707`）⇒ 值序 == 发射序 ⇒ `completed ≥ v` 蕴含所有 ≤v 的 Signal 已发射，
跨队列 `Wait(v)` 不会被其它队列的更高值 Signal 提前满足（否则「等上传完成」可能被无关信号放行）。
`submit_transfer_compute_readback`（`:419-472`）与 `submit()` 共用同一单调计数器。

#### 13.2 三队列路由（route_batch，`:530-544`）

| 批内容 | 目标硬件队列 | 说明 |
|---|---|---|
| 含 `draw` / `draw_indexed` | DIRECT（graphics） | 图形命令只能在 DIRECT 列表录制 |
| 否则含 `dispatch` | COMPUTE | 纯计算走计算队列，可与图形/拷贝并行 |
| 否则（barrier / custom / 空批） | `set_default_queue()` 指定队列（`:133`，默认 DIRECT，可切 COPY） | COPY 列表只发 0 条 `ResourceBarrier`（合法，禁止 TRANSITION 的坑不触及） |

三队列执行计数可断言：`submit_count_to(graphics/compute/copy)`（`:395-398`）。

#### 13.3 command_type → DX12 对照表（T5 基准口径，逐项无未解释项）

**覆盖口径**：
- `command_recorder` 的生产入口只有 5 个：`record_draw`(command_queue.h:169)、`record_draw_indexed`(:186)、`record_dispatch`(:204)、`record_barrier`(:223)、`record_custom`(:240)。
- GL 侧可执行集合 = `command_executor::execute_command` 的 switch（command_queue.h:808-836）：**draw / draw_indexed / dispatch / resource_barrier / custom**，其余 10 项走 `default:` 打印「未知命令类型」告警、**不执行**。
- DX12 侧 `translate_command`（dx12_command_queue.h:614-659）**覆盖同一 5 项集合 = 5/5**；其余 10 项同样不可执行，逐项理由如下。

| # | command_type | 生产入口 | GL 侧行为 | DX12 翻译实现位置 | 结论 |
|---|---|---|---|---|---|
| 1 | `draw` | `record_draw`（command_queue.h:169） | `cmd_buffer_->draw()`（command_queue.h:810-812） | `translate_command` case `draw`（dx12_command_queue.h:618-631）→ `command_buffer::draw` → **`ID3D12GraphicsCommandList::DrawInstanced`**（dx12_command.h:210-213）。**前置条件**：`bind_graphics_state_for_translation`（:153）预绑定 PSO；未绑定 → 不发射、计 `skipped` + 每类型告警一次（:620-624、:681-692） | ✅ 覆盖（含状态前置条件，见 §13.4 限制） |
| 2 | `draw_indexed` | `record_draw_indexed`（:186） | `cmd_buffer_->draw_indexed()`（command_queue.h:813-815） | case `draw_indexed`（:618-631）→ **`DrawIndexedInstanced`**（dx12_command.h:215-228）；同上状态前置条件 | ✅ 覆盖（同上） |
| 3 | `dispatch` | `record_dispatch`（:204） | `cmd_buffer_->dispatch()`（command_queue.h:816-818） | case `dispatch`（:633-641）→ **`ID3D12GraphicsCommandList::Dispatch`**（dx12_command.h:230-237）。**前置条件**：`bind_compute_state_for_translation`（:161）；未绑定 → `skipped` + 告警（:634-638）。路由到 COMPUTE 队列（§13.2） | ✅ 覆盖（含状态前置条件；test 用例 6 两条分支均有断言） |
| 4 | `bind_pipeline` | **无**（command_recorder 无对应 record_*） | `default:` 告警不执行（command_queue.h:827-834） | `default:` → `skipped` 计数 + 每类型告警一次（:654-657、:667-678）。理由：`recorded_command` 快照**无 pipeline 载荷**（command_queue.h:93-107 只有计数字段 + custom 回调），无法从批次恢复 PSO 指针；GL 侧同样不可执行 | ⛔ 不适用（双方同缺口：快照无载荷） |
| 5 | `bind_vertex_buffer` | **无** | `default:` 告警不执行 | 同 #4。理由：无 buffer/offset/stride 载荷 | ⛔ 不适用（同上） |
| 6 | `bind_index_buffer` | **无** | `default:` 告警不执行 | 同 #4。理由：无 buffer/offset/index_type 载荷 | ⛔ 不适用（同上） |
| 7 | `set_viewport` | **无** | `default:` 告警不执行 | 同 #4。理由：无 x/y/w/h/min_depth/max_depth 载荷 | ⛔ 不适用（同上） |
| 8 | `set_scissor` | **无** | `default:` 告警不执行 | 同 #4。理由：无 x/y/w/h 载荷 | ⛔ 不适用（同上） |
| 9 | `push_constants` | **无** | `default:` 告警不执行 | 同 #4。理由：无 stage/offset/data 载荷 | ⛔ 不适用（同上） |
| 10 | `resource_barrier` | `record_barrier`（:223） | `cmd_buffer_->resource_barrier()`（command_queue.h:819-821） | case `resource_barrier`（:642-645）→ `command_buffer::resource_barrier` → **`ResourceBarrier(0, nullptr)`**（dx12_command.h:117-120）。0 条屏障在 DIRECT/COMPUTE/COPY 列表**均合法**（不触发「COPY 列表禁 TRANSITION」的坑，见 §11） | ✅ 覆盖 |
| 11 | `copy_buffer` | **无** | `default:` 告警不执行 | 同 #4。理由：无 src/dst/size 载荷（DX12 侧 `command_buffer::copy_buffer` 需要两个 `buffer&`，无法从快照恢复） | ⛔ 不适用（同上） |
| 12 | `clear_color` | **无** | `default:` 告警不执行 | 同 #4。理由：无 texture/clear_value 载荷 | ⛔ 不适用（同上） |
| 13 | `begin_render_pass` | **无** | `default:` 告警不执行 | 同 #4。理由：无 render_pass/framebuffer 载荷（`recorded_command` 无引用字段） | ⛔ 不适用（同上） |
| 14 | `end_render_pass` | **无** | `default:` 告警不执行 | 同 #4。理由：无载荷；即便有载荷，DX12 侧 `end_render_pass` 只是 flush 聚合屏障（dx12_command.h:332-335），无批次内配对信息 | ⛔ 不适用（同上） |
| 15 | `custom` | `record_custom`（:240） | 执行 `custom_executor` 回调（command_queue.h:822-826） | case `custom`（:646-653）→ **立即调用 `cmd.custom_executor()`**（与 GL 相同的立即执行语义，在不持锁状态下调用，允许回调重入 `submit`）；回调为空 → 计 `skipped`（与 GL 空回调等价，不告警） | ✅ 覆盖 |

**汇总**：可执行集合 5/5 全覆盖（#1 #2 #3 #10 #15）；其余 10 项为「recorder 无生产入口 + 快照无载荷」的**双方共同缺口**（GL `command_executor` 同样不执行），逐项给出理由，无未解释项。

#### 13.4 观测面（测试可断言的证据，`dx12_command_queue.h`）

| 方法 | 含义 | 位置 |
|---|---|---|
| `translated_count(command_type)` | 该类型被真翻译为 DX12 命令（或 custom 回调被调用）的次数 | `:385-388` |
| `skipped_count(command_type)` | 该类型因「无载荷」或「未绑定状态」被跳过的次数 | `:390-393` |
| `submit_count_to(command_queue_type)` | 提交到 DIRECT/COMPUTE/COPY 三队列的批次数 | `:395-398` |
| `last_signal_value()` / `completed_fence_value()` | 自持 fence 最近 Signal 值 / 当前完成值（≥ 即 GPU 已消化全部已提交批次） | `:400-405` |

断言用例：`tests/rhi/test_command_queue_triple.cpp` 的
`submitter_translates_and_executes`、`queue_routing_and_pending_semantics`、
`dispatch_translation_state_guard`（6 用例全绿）。

#### 13.5 已知限制（如实标注）

1. **draw/dispatch 需预绑定状态**：`recorded_command` 快照只有计数字段，不含 PSO/顶点缓冲/描述符；
   无 PSO 的 `DrawInstanced`/`Dispatch` 在 D3D12 是非法调用（调试层报错、驱动侧可能设备移除），
   故未绑定状态时**跳过并计数 + 告警**，而不是原样发射。vk 侧（T5）同样受快照格式约束，
   对照表须沿用同一前置条件口径。
2. **pending = 在飞登记**：不接入 `command_executor` 的 CPU 二次执行路径（那会把已上 GPU 的批次再执行一遍）；
   生产批处理路径（compute_shader 的 `batch_queue_`）仍走 `gl_submitter`，本类面向三队列真提交与 fence 衔接。
3. **在飞容量默认 64**（构造参数 `max_pending` 可调），满了 `submit` 返回 false；
   消费方需 `try_dequeue`/`wait_dequeue`/`clear` 归档，或由 `wait_all` 等 GPU 完成后再归档。

---

## 使用示例

### 示例 1：初始化 DirectX 12 设备

```cpp
#include "rhi/directx12/dx12_backend.h"
#include "rhi/force_register_all.h"

int main() {
    // 方式一：自动初始化（推荐）
    auto context = rhi::create_dx12_context();
    if (!context->initialize()) {
        return -1;
    }
    auto device = context->get_device();

    // 方式二：使用 GPU 选择器
    auto context2 = rhi::create_dx12_context();
    if (!context2->initialize_with_gpu_selection()) {
        return -1;
    }

    // 方式三：显式注册全部已构建后端到全局注册表（推荐入口，幂等）
    rhi::force_register_all();   // 内部调用 rhi::directx12::register_backend()
    // 头文件场景的内联等价入口（登记同一注册表）：
    rhi::directx12::register_dx12_backend();

    // 说明：DX12 后端无静态自动注册实例（静态对象可能被链接器剥离）；
    // 即使不调用注册，backend_registry::instance() 首次使用时也会经
    // ensure_backends_registered() 防御性补齐本构建包含的全部后端。
    // 权威注册实现：rhi::directx12::register_backend()
    // （src/rhi_dx12/dx12_backend_register.cpp），force_register() 为兼容转发。

    return 0;
}
```

### 示例 2：创建缓冲区和纹理

```cpp
#include "rhi/directx12/dx12_device.h"
#include "rhi/directx12/dx12_resources.h"

void create_resources(rhi::device* device) {
    // 创建顶点缓冲区
    auto vertex_buffer = device->create_buffer(
        sizeof(Vertex) * vertex_count,
        rhi::buffer_type::vertex,
        rhi::buffer_usage::vertex_buffer,
        rhi::memory_property::device_local
    );

    // 创建 2D 纹理
    auto texture = device->create_texture(
        rhi::texture_type::texture_2d,
        rhi::texture_format::r8g8b8a8_unorm,
        rhi::extents3d{1024, 1024, 1},
        1,  // mip_levels
        1,  // array_layers
        rhi::texture_usage::sampled | rhi::texture_usage::color_attachment
    );

    // 创建采样器
    auto sampler = device->create_sampler(
        rhi::filter_mode::linear,
        rhi::filter_mode::linear,
        rhi::address_mode::repeat,
        rhi::address_mode::repeat,
        rhi::address_mode::repeat
    );
}
```

### 示例 3：创建图形管线

```cpp
#include "rhi/directx12/dx12_pipeline.h"
#include "rhi/directx12/dx12_shader.h"

void create_pipeline(rhi::device* device) {
    // HLSL 着色器代码
    std::string hlsl_code = R"(
        struct VSOutput {
            float4 position : SV_POSITION;
            float2 texcoord : TEXCOORD0;
        };

        VSOutput VSMain(float3 pos : ATTRIBUTE0, float2 uv : ATTRIBUTE1) {
            VSOutput output;
            output.position = float4(pos, 1.0);
            output.texcoord = uv;
            return output;
        }

        float4 PSMain(VSOutput input) : SV_TARGET {
            return float4(1.0, 0.0, 0.0, 1.0);
        }
    )";

    auto vertex_shader = device->create_shader(hlsl_code, "VSMain");
    auto fragment_shader = device->create_shader(hlsl_code, "PSMain");

    // 管线布局
    auto pipeline_layout = device->create_pipeline_layout();

    // 图形管线创建信息
    rhi::graphics_pipeline_create_info create_info;
    create_info.name = "BasicPipeline";
    create_info.input_assembly.topology = rhi::primitive_topology::triangle_list;
    create_info.rasterization.cull_mode_ = rhi::cull_mode::back;
    create_info.depth_stencil.depth_test_enable = true;

    auto pipeline = device->create_graphics_pipeline(
        create_info,
        vertex_shader.get(),
        fragment_shader.get(),
        pipeline_layout,
        nullptr  // render_pass
    );
}
```

### 示例 4：命令录制与提交

```cpp
#include "rhi/directx12/dx12_command.h"

void render_frame(rhi::device* device, rhi::context* ctx) {
    auto cmd_pool = device->create_command_pool();
    auto cmd_buffer = cmd_pool->create_command_buffer();

    cmd_buffer->begin();

    // 设置视口
    auto* dx12_cmd = dynamic_cast<rhi::directx12::dx12_command_buffer*>(cmd_buffer.get());
    dx12_cmd->set_viewport(0.0f, 0.0f, 800.0f, 600.0f);
    dx12_cmd->set_scissor(0, 0, 800, 600);

    // 清除渲染目标
    float clear_color[4] = {0.1f, 0.2f, 0.3f, 1.0f};
    // ... 清除操作

    // 绘制
    cmd_buffer->draw(3, 1);

    cmd_buffer->end();

    // 提交命令
    dx12_cmd->submit_and_wait();
}
```

### 示例 5：计算着色器

```cpp
#include "rhi/directx12/dx12_pipeline.h"

void run_compute(rhi::device* device) {
    std::string compute_shader = R"(
        RWByteAddressBuffer outputBuffer : register(u0);

        [numthreads(256, 1, 1)]
        void main(uint3 DTid : SV_DispatchThreadID) {
            outputBuffer.Store(DTid.x * 4, DTid.x);
        }
    )";

    auto shader = device->create_shader(compute_shader, "main");
    auto layout = device->create_pipeline_layout();
    auto pipeline = device->create_compute_pipeline(shader.get(), layout);

    auto cmd_pool = device->create_command_pool();
    auto cmd_buffer = cmd_pool->create_command_buffer();

    cmd_buffer->begin();
    cmd_buffer->dispatch(4, 1, 1);  // 4 * 256 = 1024 线程
    cmd_buffer->end();

    auto* dx12_cmd = dynamic_cast<rhi::directx12::dx12_command_buffer*>(cmd_buffer.get());
    dx12_cmd->submit_and_wait();
}
```

### 示例 6：数据上传与下载

```cpp
#include "rhi/directx12/dx12_staging_buffer.h"

void transfer_data(rhi::device* device) {
    // 创建暂存缓冲区
    auto staging = device->create_staging_buffer(
        1024 * 1024,  // 1 MB
        rhi::buffer_type::storage,
        rhi::staging_direction::bidirectional
    );

    // 上传数据
    std::vector<float> data(256 * 1024, 1.0f);
    device->upload_buffer_to_gpu(staging.get(), data.data(), data.size() * sizeof(float));

    // 下载数据
    std::vector<float> result(256 * 1024);
    device->download_buffer_from_gpu(staging.get(), result.data(), result.size() * sizeof(float));
}
```

### 示例 7：多 GPU 选择

```cpp
#include "rhi/directx12/dx12_multi_gpu.h"

void select_gpu() {
    // 打印所有可用 GPU
    rhi::directx12::dx12_gpu_selector::print_gpu_list();

    // 获取所有 GPU 信息
    auto gpu_infos = rhi::directx12::dx12_gpu_selector::get_all_gpu_info();
    for (const auto& info : gpu_infos) {
        std::cout << "GPU: " << info.name << std::endl;
        std::cout << "VRAM: " << info.dedicated_video_memory / (1024 * 1024) << " MB" << std::endl;
    }

    // 初始化多 GPU 环境
    rhi::directx12::initialize_dx12_multi_gpu();

    // 或使用 GPU 选择初始化
    rhi::directx12::initialize_dx12_with_gpu_selection();
}
```

---

## 依赖关系

### 外部依赖

| 库 | 说明 |
|----|------|
| `d3d12.h` | Direct3D 12 核心接口 |
| `dxgi1_6.h` | DirectX 图形基础设施 |
| `d3dcompiler.h` | HLSL 编译器 |
| `d3d11shader.h` | 着色器反射 |

### 内部依赖

```
dx12_backend.h
    └── dx12_context.h
    └── dx12_device.h
    └── dx12_resources.h
    └── dx12_shader.h
    └── dx12_pipeline.h
    └── dx12_command.h
    └── dx12_utils.h
    └── ../backend_registry.h

dx12_context.h
    └── ../context.h
    └── ../types.h
    └── ../multi_gpu.h
    └── dx12_utils.h

dx12_device.h
    └── ../device.h
    └── dx12_context.h
    └── dx12_resources.h
    └── dx12_shader.h
    └── dx12_pipeline.h
    └── dx12_command.h
    └── dx12_descriptor_set.h
    └── dx12_staging_buffer.h

dx12_pipeline.h
    └── dx12_shader.h
    └── dx12_resources.h
    └── dx12_descriptor_set.h

dx12_command.h
    └── dx12_resources.h
    └── dx12_pipeline.h
    └── dx12_staging_buffer.h
    └── dx12_texture_staging.h
```

### 链接库

```cpp
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
```

---

## 平台兼容性

### Windows 平台（`_WIN32` 定义时）

- 完整功能支持
- 自动启用调试层（Debug 模式）
- 支持 WARP 软件渲染器回退

### 非 Windows 平台

- 提供空实现以保持编译兼容
- 所有功能返回 `nullptr` 或 `false`
- 版本号返回 `0.0.0`

---

## 调试支持

在 Debug 构建模式下，模块会自动：

1. 启用 D3D12 调试层
2. 输出详细的日志信息（通过 `print` 宏）
3. 着色器编译跳过优化

```cpp
#ifdef _DEBUG
    // 自动启用调试层
    ComPtr<ID3D12Debug> debug_controller;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug_controller)))) {
        debug_controller->EnableDebugLayer();
    }
#endif
```

> **⚠️ 计划 vs 实际偏差 1（如实标注，交接 §9 第 1 条）**：计划 §八 风险 1 曾写「DX12 **恒置**
> `m_enable_debug_layer = true`」，**实际代码是 `#ifdef _DEBUG` 包裹**——构造初值
> `dx12_context.h:45` 为 `false`，三处置 `true`（`:63-64`、`:188-189`、`:227-228`）全在
> `#ifdef _DEBUG` 内 ⇒ **Release 构建不开 debug layer**，上面的示例即实际形态。
> 同源的还有着色器编译 flags（`dx12_shader.h:845-846`、`dx12_shader_variant.h:147-148`）、
> `dx12_multi_gpu.h:157`。**以本节为准，别按「恒置 true」理解。**

---

## 注意事项

1. **资源状态管理**：DirectX 12 要求显式管理资源状态转换，使用 `transition_resource` 方法
2. **描述符堆**：描述符集会自动创建和管理 CBV/SRV/UAV 和 Sampler 描述符堆
3. **着色器编译**：支持 GLSL 到 HLSL 的自动转换，但建议直接使用 HLSL 以获得最佳兼容性
4. **GPU 选择**：初始化时会自动选择性能最优的 GPU，可通过 `gpu_selector` 自定义选择策略
5. **同步**：使用 Fence 机制进行 GPU 同步，`wait_for_gpu` 提供超时保护
6. **staging buffer 读写方向**：`bidirectional` 类型 staging buffer 的 `map()` 返回 upload buffer 指针，仅适用于 CPU→GPU 上传。GPU→CPU 读回必须使用 `readback_data()` 方法。`download_buffer_from_gpu()` 内部已使用 `readback_data()`（见 `dx12_device.h`）。
7. **根常量对齐**：HLSL `cbuffer` 按 16 字节对齐（4 × 32-bit），`SetComputeRoot32BitConstants` 必须传入完整 4 个值。无 cbuffer 的着色器不应调用 `SetComputeRoot32BitConstants`。
8. **GLSL→HLSL 自动翻译器不完善**（2026-08-21 确认）：`uniform` / `layout(std430...)` 等行翻译报 DXC error X3000（`test_rhi_dx12` 的 `vector_add`/`grayscale_conversion` 因比失败）。DX12 计算着色器**直接写 HLSL**（`RWStructuredBuffer` + `[numthreads(...)]` + `SV_DispatchThreadID`，参照 `tests/rhi/test_rhi_dx12.cpp` 的 `direct_hlsl` / `write_constant_only`）。
9. **计算 buffer 为 DX 原生形态（`device` 角色）**（2026-08-24）：`staging_buffer_type::device` 仅建 DEFAULT-heap 显存一份，**不内建 UPLOAD/READBACK**。上传/读回由 `dx12_transfer_staging_pool`（独立有界暂存池，UPLOAD/READBACK 单角色、常驻映射、按尺寸复用、软上限 256MB 驱逐释放）承接，见 `dx12_device.h` 的 `upload/download_buffer_from_gpu`。（旧 `bidirectional` 每个计算 buffer 白搭 2 倍系统内存，训练伊始触发 READBACK E_OUTOFMEMORY。）
10. **回缓冲深度（T9）**：深度资源由 `dx12_context` 持有（`D32_FLOAT` + 复用既有 `m_dsv_heap` 唯一槽，**未新建堆**），调用方/example **不得 new/delete 任何 `ID3D12Resource`**；开深度只经 `begin_ui_render_pass(..., use_depth = true)`，详见 §12。
11. **`enable_depth_test` 配置项对 DX12 无效（计划 vs 实际偏差 3）**：`include/UI/Window/adapter/dx12_window_adapter.h:40` 存下 `m_config` 后**本文件再无任何引用**（GL 适配器才在 `:131`、`:160` 读取）⇒ 该开关在 DX12 适配器**空转**，DX12 深度只看命令侧 `use_depth` 形参。本轮只如实标注，不修适配器（计划 §3 明确不做）。
12. **深度资源状态跨帧保持 `DEPTH_WRITE`（计划 vs 实际偏差 4）**：每帧只 `ClearDepthStencilView(1.0f, 0)`，**不重建、不重置**；`present()` 不重置深度状态——重置会让下一帧对已处于 `DEPTH_WRITE` 的资源再发 `COMMON→DEPTH_WRITE` = **非法屏障**。取证见 §12 与 `dx12_context.h:449-452`。

---

## 相关文档

- [RHI 抽象层文档](../README.md)
- [多 GPU 支持](../multi_gpu.h)
- [类型定义](../types.h)
