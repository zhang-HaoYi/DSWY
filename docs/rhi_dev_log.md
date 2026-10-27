# RHI 开发记录

> **整合日期**: 2026-06-21
> **来源文件**: `RHI架构优化方案.md`, `rhi_layer_review.md`, `rhi_layer_plan.md`, `rhi_backend_leak_plan.md`

---

## 一、架构全面优化（已完成 🟢）

**来源**: `RHI架构优化方案.md`

### 审查范围
`include/rhi/` (87个头文件) + `src/` (5个源文件) + `include/UI/Window/backend/rhi/` (6个头文件)，总代码量约 68,000 行。

### 模块评分
| 模块 | 评分 | 主要问题 |
|------|------|---------|
| 核心接口 (types/context/device/resources) | 4/5 | unique_ptr参数设计不合理 |
| OpenGL 后端 | 4/5 | 基本完整 |
| DX12 后端 | 3/5 | supports_feature()虚报特性 |
| 窗口/上下文 | 3/5 | GLFW耦合、虚析构缺失 |
| 着色器加载 | 2/5 | 死锁、数据竞争、LRU失效 |
| UI 集成层 | 2/5 | 直接调用GL、重复纹理类 |

### Phase 完成状态

| Phase | 内容 | 状态 |
|-------|------|------|
| Phase 1 | 紧急稳定性修复（P0：5项） | ✅ 完成 |
| Phase 2 | API 简化 | ✅ 完成 |
| Phase 3 | 冗余逻辑清理 | ✅ 完成 |
| Phase 4a | 引入设备引用 | ✅ 完成 |
| Phase 4b | 纹理系统 RHI 化 | ✅ 完成 |
| Phase 4c | 着色器 RHI 化 | ✅ 完成 |
| Phase 4d | 绘制命令 RHI 化 | ✅ 完成 |
| Phase 5 | 代码注释完善 | ✅ 完成 |
| Phase 6 | 向后兼容性验证 | ✅ 完成 |

### 已完成修复摘要

**P0 致命问题（5项 ✅）**：
1. `shader_loader.h` 数据竞争 — `load_shader_sync()` 读锁→写锁
2. `shader_loader.h` 死锁 — `reload_all_shaders()` 先收集再逐个重载
3. `shader_loader.h` LRU 缓存失效 — `unordered_set` → `list + unordered_map`
4. `window/window.h` 缺少虚析构函数 — 添加 `virtual ~window()`
5. `rhi_ui_device.h` 统计Bug — `m_texture_count`/`m_font_objects` 修正

**P1 严重问题（8项 ✅）**：
1. command_buffer 方法 `unique_ptr<T>&` 参数 → 裸指针引用
2. device 接口参数简化
3. GLFW 耦合解耦 — 移至 `glfw/` 子目录
4. `rhi_ui_renderer` 直接调用 GL → Phase 4c/4d 已完成
5. 两个重复的 `ui_texture` 子类 → 已合并
6. `get_gl_texture_id()` RTTI → 虚方法
7. `draw_texture()` 忽略 src 参数 → 已修复
8. `event_manager.h` 排序不可靠 → 已注释限制

**P2 中等问题（12项 ✅）**：
- header-only 文件拆分（shader_loader/web_rhi_bridge/rhi_ui_renderer/rhi_ui_font_impl）
- GL 状态重复设置清理
- 字体发现逻辑去重
- UTF-8 解码函数提取
- 等

**P3 轻微问题（6项 ✅）**：
- 注释完善（doxygen风格）
- 已知限制文档

---

## 二、RHI 渲染层审查（已修复 🟢）

**来源**: `rhi_layer_review.md`

### 审查范围
`rhi_ui_renderer` / `rhi_ui_context` / `rhi_ui_device` / `rhi_ui_font_impl` / `rhi_ui_texture_impl`

### 缺陷汇总（13项）

| 优先级 | 缺陷 | 组件 | 状态 |
|--------|------|------|------|
| **P0** | `flush_batch_rhi()` 调裸 GL | renderer | ✅ Phase 4d 已修复 |
| **P0** | 白图纹理用裸 GL 创建 | renderer | ✅ 已修复 |
| **P0** | `present()` 不交换缓冲 | context | ✅ Phase G 已修复 |
| **P1** | 混合模式 RHI 未抽象 | renderer | ✅ 已修复 |
| **P1** | 裁切 RHI 未抽象 | renderer | ✅ 已修复 |
| **P1** | 无字形图集 | renderer/font | ⏭️ 优化项 |
| **P1** | 文本缩放失真 | font | ⏭️ FIXME 临时方案 |
| **P1** | 窗口属性存根 | context | ✅ Phase G 已修复 |
| **P1** | 无事件处理 | context | ✅ Phase G 已修复 |
| **P2** | 圆角矩形 9 drawcall | renderer | ⏭️ SDF 着色器优化 |
| **P2** | 无文本对齐/换行 | renderer | ❌ 未实现 |
| **P2** | 无字体回退 | font | ⏭️ 优化项 |
| **P2** | DX12 纹理不兼容 | texture | ⏭️ DX12 后端完善时 |

### 双路径模式
`rhi_ui_renderer` 内部维护两条渲染路径：
- 路径A：直接 OpenGL 调用（默认，稳定）
- 路径B：通过 `rhi::device` 的 RHI 抽象（Phase 4 完成后）

### RHI 后端当前状态
| 功能 | 状态 |
|------|------|
| rhi_ui_context | ✅ 完成 |
| rhi_ui_renderer | ✅ 基础完成 + Phase 4d 完成 |
| Phase 4d 命令抽象 | ✅ 完成 |
| 文本渲染缩放 | ⏭️ FIXME 临时方案 |
| 文本对齐/自动换行 | ❌ 未实现 |
| 测试覆盖 | ❌ Phase C 仅占位 |

---

## 三、RHI 后端渲染器整合方案（已完成 🟢）

**来源**: `rhi_layer_plan.md`

### 核心结论
`rhi::opengl` 后端已有所有所需功能，但 `rhi_ui_renderer` 的 RHI 路径不接入它们。问题不是"RHI 模块缺功能"，而是 UI 层绕过了已有的抽象。

### 7 阶段实施（全部完成 ✅）

| 阶段 | 内容 | 状态 |
|------|------|------|
| A | command_buffer 抽象补齐 6 方法 | ✅ 完成 |
| B | 渲染器头去 GL | ✅ 完成 |
| C | flush_batch_rhi 重写 | ✅ 完成 |
| D | 状态设置 RHI 化 | ✅ 完成 |
| E | 字体纹理 RHI 化 | ✅ 完成 |
| F | 字形图集 | ⏭️ 优化项 |
| G | 上下文补齐 | ✅ 完成 |

### 验收标准（通过 ✅）
1. `rhi_ui_renderer.h` 无 `#include <GL/glew.h>`
2. `flush_batch_rhi()` 零裸 GL 调用
3. `get_gl_texture_id()` 被删除
4. `set_blend_mode()` 调用 `cmd_buffer->set_blend_state()`
5. `push_scissor()` 调用 `cmd_buffer->set_scissor()`
6. `clear()` 调用 `cmd_buffer->clear_color()`

---

## 四、RHI 对外抽象去后端特有词汇（已完成 🟢）

**来源**: `rhi_backend_leak_plan.md`

### 9-Step 改造方案

| Step | 内容 | 状态 |
|------|------|------|
| Step 1 | RHI 核心补齐（buffer::readback_data + texture::readback_pixels） | ✅ 完成 |
| Step 2 | UI 核心去 GL（移除 get_gl_texture_id） | ✅ 完成 |
| Step 3 | 全局活跃设备访问器 | ✅ 完成 |
| Step 4 | command_buffer 补齐 6 方法 | ✅ 完成 |
| Step 5 | UI RHI 头文件去 GL（4 个 .h 文件） | ✅ 完成 |
| Step 6 | flush_batch_rhi 改造 | ✅ 完成 |
| Step 7 | 字形纹理 RHI 化 | ✅ 完成 |
| Step 8 | 纹理实现整合 | ✅ 完成 |
| Step 9 | CV GPU 后端重构 | ✅ 完成 |
| Step 10 | 字形图集 + 公有头 GL 泄漏修复 | ✅ 完成 |

### 验收标准
```bash
# 公有头无 GL 泄漏
grep -r "#include.*GL/glew.h" include/UI/Window/backend/rhi/ → 无输出
grep -rn "GLuint" include/UI/Window/backend/rhi/ → 无输出

# CV 公有头无后端具体头
grep -rn "gl_context.h\|dx12_" include/CV/ → 无输出
```

### 双路径兼容策略
所有修改保持一致策略：
- **有 RHI 设备时**：走 RHI 抽象路径
- **无 RHI 设备时**：走 GL 遗留降级

---

## 五、待完成项

### P1 已完成
1. ✅ **字形图集** — `glyph_atlas.h/cpp` 实现 shelf packing 算法，CPU端像素缓冲 + 脏时上传GPU，`ui_glyph` 新增 `use_atlas_uv` 字段，`draw_text` 支持子区域绘制
2. ✅ **公有头 GL 泄漏修复** — `rhi_ui_font_impl.h` / `rhi_ui_texture_impl.h` 移除 `#include <GL/glew.h>` 和 `GLuint` 类型，GL 实现提取到 `.cpp`
3. ✅ **rhi_ui_context present() 提取** — 内联 `glFlush()` 调用移至 `rhi_ui_context.cpp`

### P1 已完成
1. ✅ **文本缩放失真** — `rhi_ui_font_impl` 新增 SDF 模式，`generate_sdf()` 从灰度位图生成有符号距离场，`rhi_ui_renderer` 新增 SDF 文本着色器（`smoothstep` 抗锯齿），支持无损缩放
2. ✅ **文本对齐/自动换行** — `text_metrics` 新增 `wrap_text()`（CJK 感知像素级换行）+ `align_x()`（左/中/右对齐）

### P2 已完成
1. ✅ **圆角矩形 SDF** — `rhi_ui_renderer` 新增 SDF 着色器（`sdRoundedBox` 距离场），`draw_rounded_rect()` 自动选择 SDF 路径（单 drawcall）或几何降级（9 drawcall）
2. ✅ **无字体回退** — `rhi_ui_font_impl` 新增 `m_fallback_fonts` 链，`get_glyph()` / `measure_text()` miss 时依次尝试备用字体

### P2 待完成
1. **DX12 后端完整集成** — 当前仅 OpenGL 后端通过 RHI 抽象路径

---

## 七、OpenGL Push Constants 修复（2026-07-07）

### 问题
`gl_command.h::set_compute_root_constants` 存在两个致命缺陷：
1. **类型错误**: `const float*` 强转 `const void*` 中的 `uint32_t` 数据，导致所有 push constant 值被重新解释为 IEEE 754 浮点数（如 `1024` → `1.435e-42`）
2. **命名不匹配**: 查找 uniform 名 `push_constant_1_N`，但所有 GLSL 计算着色器使用描述性名称（如 `uniform int batch;`），`glGetUniformLocation` 返回 `-1` 导致静默丢弃

### 后果
所有依赖 push constants 的 compute shader dispatch 全部使用无效值（零），包括卷积、池化、激活函数等 forward/backward 运算。

### 修复
- OpenGL backend 侧：`float*→uint32_t*` + `glProgramUniform1f→glProgramUniform1i`
- GLSL 着色器侧：uniform 重命名为 `push_constant_1_N` 匹配后端约定

---

## DX12 Compute 全零问题

**发现日期**: 2026-07-07
**最后诊断**: 2026-07-13 (commit 963880f)
**状态**: 🟡 已定位到命令执行层，待 PIX/NSight 验证

### 现象
通过 `rhi::context_factory::create(backend_type::directx12)` 创建 DX12 后端后，所有 compute shader dispatch 输出全零。OpenGL 后端通过同一 RHI 路径正常工作（5 项测试全部 PASS）。

### 日志证据
```
[LOG] DX12_Staging_Buffer: 上传数据到GPU        ← upload 成功
[LOG] DX12_Compute_Pipeline: 计算根签名创建成功   ← 编译成功
[LOG] DX12_Command_Buffer: 提交命令并等待GPU完成   ← 无 timeout
[LOG] DX12_Staging_Buffer: 从GPU下载数据          ← download 成功
```
D3D12 调试层无任何 validation error。

### 测试环境
- GPU: NVIDIA GeForce RTX 5060 Laptop GPU
- 驱动: 596.49
- D3D12 调试层: 已启用

### 已实施的诊断与修复 (commit 963880f)

| # | 措施 | 结果 |
|---|------|------|
| 1 | **fence 同步修复**：`wait_for_gpu` 使用 `fetch_add` + 双重检查 | fence 竞争条件已修复，但全零未解决 |
| 2 | **诊断日志**：push_constants、UAV 反射、描述符创建状态全链路输出 | 确认所有参数正确 |
| 3 | **UAV 跳过检测**：`update_descriptor_heaps` 添加 `storage_buf_skipped` 计数器 | **所有 UAV 创建成功，0 跳过** |
| 4 | **shader 常量写测试**：sigmoid shader 改为直接写 `data_out[idx] = 42.0f` | **输出仍为 0** 排除了 push_constants/逻辑错误 |
| 5 | **最小化 MatMul 测试**：绕过 gpu_dispatcher，直接使用 gpu_backend::run_matmul | **矩阵乘法同样全零** 排除 gpu_dispatch.h 层问题 |

### 已排除的假说

#### ❌ 假说 1: Descriptor heap 跨度 < 根签名 register 跨度
- 经诊断：根签名反射出 N 个 UAV，descriptor heap 也分配了 N 个 slot，**数量匹配**
- 唯一例外：`max_pool2d_same` HLSL 有 3 个 UAV(u0,u1,u2) 但 dispatcher 只绑定了 2 个 buffer。**但这不影响其他所有操作**，且即使 max_pool2d_same 修复后其他操作仍然全零

#### ❌ 假说 2: UAV 描述符排列顺序不确定
- `m_bindings` 已从 `std::unordered_map` 改为 `std::map`（commit 7c8f80d），迭代顺序按 binding index 升序，**与 shader register 顺序一致**

#### ❌ 假说 3: Root constant 数量不匹配
- 已验证：即使 padding 字段值为 0（未传入），shader 使用的字段值均正确
- 常量写测试（42.0f）也排除了 push_constants 的影响

### 最终根因（2026-07-15 已修复 ✅）

**问题不在 API 层或 GPU 执行层，而是 readback 数据流错误：**

1. **根本原因：`download_buffer_from_gpu` 从 upload buffer 而非 readback buffer 读取**
   - `bidirectional` 类型 staging buffer 的 `map()` 方法映射 upload buffer（`D3D12_HEAP_TYPE_UPLOAD`），而非 readback buffer（`D3D12_HEAP_TYPE_READBACK`）
   - `download_from_gpu()` 正确执行了：`transition(UA→COPY_SOURCE) → CopyBufferRegion(gpu→readback) → transition(COPY_SOURCE→UA)`
   - 但后续 `map()` + `memcpy()` 从 upload buffer 读回，upload buffer 始终保存的是上次上传的原始数据
   - **`upload_download_roundtrip` 测试通过**正是因为这个假象：upload 写入 upload buffer → copy 到 gpu buffer → download 从 upload buffer 读回，数据匹配但不代表 gpu buffer 被正确读取
   - **所有 compute shader 写入效果均被忽略**：shader 正确写入 gpu buffer，readback buffer 也有正确数据，但读回时取了错误的缓冲区
   - **常值写测试（42.0f）也显示为零**：shader 确实执行了 `Output[idx]=42.0f`，gpu buffer 和 readback buffer 中均有 42.0f，但读回的是 upload buffer（仍为初始化时的零值）
   - 修复：将 `map()+memcpy` 替换为 `readback_data()`，后者直接映射 readback buffer

2. **次要问题：根常量数量不匹配**
   - HLSL `cbuffer Constants { uint element_count; }` 反射大小为 16 字节（4 个 32-bit 值），但 `set_push_constants({count})` 只传 1 个
   - 当 `Num32BitValues=4` 时 `SetComputeRoot32BitConstants` 只设置 1 个值，剩余 3 个未定义
   - 无 cbuffer 的 shader 也不应调用 `SetComputeRoot32BitConstants(1, ...)` 访问不存在的 Param 1

### 经验教训
- **`map()` 对 `bidirectional` 类型返回 upload buffer 指针** — 这是语义问题：`map()` 设计用于 CPU→GPU 上传，`readback_data()` 才是 GPU→CPU 读取的正确接口
- **`upload_download_roundtrip` 通过不代表下载路径正确** — 它只验证了 upload→gpu→readback→memcpy 链中 upload→gpu 方向和 readback←memcpy 方向的独立性，未发现 map() 返回错误缓冲区的问题
- **跨后端抽象层的 bug 最难定位** — 根本问题在抽象层（`buffer::map()` 语义不区分上传/下载方向），但表现为 GPU 输出异常，导致大量时间浪费在 GPU 执行层排查

### 建议后续步骤

1. **审查所有 `download_buffer_from_gpu` 调用点**：确保所有读回操作使用 `readback_data()` 而非 `map()+memcpy`
2. **考虑 API 层面修复**：`buffer::map()` 对 `bidirectional` 类型应返回 readback buffer 或提供明确的方向参数
3. **GLSL→HLSL 转换修复**：当前 `vector_add` / `grayscale_conversion` 测试因转换 bug 无法编译

### 相关代码位置
- `include/rhi/directx12/dx12_descriptor_set.h:313-345` — `update_descriptor_heaps()` storage_buffer UAV 创建
- `include/rhi/directx12/dx12_pipeline.h:336-446` — `create_compute_root_signature()` 根签名创建
- `include/rhi/directx12/dx12_command.h:414-488` — compute pipeline binding + dispatch
- `include/rhi/compute_shader.h:309-355` — compute dispatcher dispatch() 流程

---

## GL 缓冲池显存管理（2026-08-21，6f07a7c / 6bab33a）

### 1. RHI 显存溢出机制（VRAM 卸载）

**背景**：GL 训练 batch=8/16 因显存工作集超 8GB 崩溃（全尺度模型）。

**实现**：
- `gl_vram_monitor`（新头）：真实 VRAM 查询——NVIDIA `GL_NVX_gpu_memory_info`（glewIsSupported 运行时检测，KB）→ DXGI `IDXGIAdapter3::QueryVideoMemoryInfo` 回退（选显存最大的非软件适配器）→ 均不可用整体退化。实测 total=8151MB，不硬编码
- `gl_buffer_pool` 溢出模式：acquire 时查询使用率，**≥85% 进入**（<80% 退出，带滞回）；溢出 buffer 构造后 `release_storage()`（glBufferData(0) 释放 VRAM 保留句柄），upload/download 路径 `ensure_storage()` 按需重分配（GL_OUT_OF_MEMORY 显式检测）
- **关键约束**：释放点必须在 `retire_until`（GPU 确认完成）而非 `retire_raw`——pending 期间缓冲仍可能被「已录制未执行」的批命令引用
- 告警：`<rhi_buffer> vram已使用{xx}%`，进入/退出/进行中（变化≥5%）节流

**已知限制**：NVIDIA 驱动把 host-visible GL 缓冲放系统内存——NVX 当前使用率不反映池缓冲占用，85% 阈值在真实训练（dispatch 绑定工作集）才触发，保守降级。

### 2. 缓冲池 churn 泄漏修复（40MB/轮）

**根因**：`max_free_per_bucket=8` 远小于每批同尺寸峰值需求（1K 桶 held=174），`retire_until` 超限即物理 `delete` → 每轮新建+销毁 ~654 个 GL buffer，NVIDIA 驱动未完全回收 delete 显存 → 净增 40MB/轮。`held`（池外存活）分桶直方图每轮一致证明是 churn 而非引用滞留。

**修复**：超限不再 delete，改 `release_storage()`（释放 VRAM 保留对象复用）+ 对象总数上限（2048）超限才 delete（此时无 VRAM 挂账）；`obtain_raw` 复用 storage_released 对象时 `ensure_storage()` 重分配。created 增量归零（+654→0）、reused 每轮 ~1554 次。**教训**：单纯放大 cap 会把「线性泄漏」转成「一次性 +1~2GB 驻留」（8GB 卡 epoch5 就 bad_alloc），必须结合 release_storage。

### 3. 健康统计融合（后端无关）

`rhi::buffer_pool` 新增虚接口 `stats_summary()`（默认空串，DX12/无池后端省略）；GL 训练每 batch 输出追加 `| pool[created=.. reused=.. pending=.. free=.. vram=..%]`。命名 `rhi_pool_stats_summary()`（API 层不暴露 GL 后端）。

### 排查方法论

- **created_count 增长 ≠ 引用泄漏**：配合 held（池外存活）/pending/free 分桶区分 churn 与滞留——held 恒定证明是 churn
- **GL 显存增长三来源**：① 对象 churn（gen/delete 往返）② 存储替换残留（release→ensure 的 glBufferData 重分配）③ 真实工作集（随 batch 线性，需减 batch/缩放模型/溢出卸载）
- **诊断**：`dump_stats(label)` + held 分桶计数（gl_buffer_pool.h，临时诊断保留）

---

## DX12 基础组件补齐 + 异构交火（2026-08-24，RHI v1.3.0）

### 背景

以 DX12 为完整参考模板盘点 GL/DX 两端基础组件：DX 缺「独立着色器反射」「显存监视器」（GL 有而 DX 无）；命令池为单一 allocator 全局共享（多帧并行录制冲突）；多 GPU 交火仅有共享资源骨架（无真异构分组/node mask/跨设备同步/负载分配）。按用户要求「DX 用 DX 写法完成、差异用 RHI 抽象接口抹平」。

### 1. dx12_shader_reflection.h（新增）

- 对齐 `gl_shader_reflector`：D3DReflect + ID3D11ShaderReflection 反射 HLSL 字节码，产出统一 `shader_reflection_data`
- CBV（cbuffer）→ uniform_buffer_info（含成员 offset/type/array_size）；SRV（Texture）→ texture_info；UAV（RWStructuredBuffer/RWByteAddressBuffer）→ storage_buffer_info；RWTexture → images；SV_* 签名 → vertex_inputs/fragment_outputs（跳过系统值，对齐 GL 的 gl_ 过滤）；单 cbuffer 大小作为 push_constant_size
- `dx12_shader` 接入 `get_reflection()`（全阶段合并）/ `get_compute_reflection()`（仅计算阶段）
- 测试：`test_rhi_dx12` 新增 `shader_reflection` 用例（cbuffer 成员/绑定/大小、storage buffer 绑定、find_storage_buffer），通过

### 2. dx12_vram_monitor.h（新增）

- 对齐 `gl_vram_monitor` 接口：`query_usage(total, used)` / `total_bytes()` / `used_bytes()` / `available()`
- DXGI 1.6 `IDXGIAdapter3::QueryVideoMemoryInfo`（LOCAL 段），适配器选显存最大的非软件卡（与 GL 回退路径选择一致）；header-only 惰性初始化

### 3. dx12_command_pool 多分配器改造

- 原：池持单个 `ID3D12CommandAllocator`，所有 command_buffer 共享 → 多帧并行录制时 allocator Reset 与未完成 command list 冲突
- 现：池持空闲 allocator 池，每 buffer 独占一个（`create_command_buffer` 从池取/新建），buffer 析构经 `on_destroy` 回调归还池内复用；新增 `preallocate(n)` / `free_allocator_count()`
- 生命周期：池必须比其创建的 buffer 存活更久（device 生命周期约束保证）

### 4. DX12 异构交火增强（dx12_explicit_multi_gpu）

- `linked_gpu_group` 扩展：每设备 node_masks/fences/fence_values/device_names，`device_count()`/`is_single()`
- `detect_linked_groups()`：按「厂商 + 设备ID」分组（同型号可交火），每组异构设备各自创建 device/command_queue/共享 fence，分配 node mask（位索引=组内设备序）；单设备退化为单卡组
- 跨设备共享：`create_shared_resource/open_shared_resource`（共享堆 + 共享句柄）、`create_shared_fence/open_shared_fence`
- 跨设备同步：`wait_device_fence/signal_device_fence/wait_for_other_device`（从设备队列 Wait 主设备 fence）
- 负载分配：`distribute_work_by_vram(total_units)` 按显存占比切分（未知显存均分，最后设备承接余量）
- `initialize_dx12_for_crossfire` 接入分组统计输出
- GL 端（gl_explicit_multi_gpu）维持单显卡占位：跨 GPU 共享/交火明确告警不支持

### 验证

- `test_rhi_dx12`：反射用例通过；4/6（另 2 例 vector_add/grayscale 为既有 GLSL→HLSL 翻译器缺陷 X3000，与本次无关）
- `test_dx12_buffer_pool`：4/4 通过（命令池改造未破坏缓冲池路径）
- `test_rhi_opengl` / `test_rhi`：编译通过（DX 改动不引入 GL 回归）

---

## DX12 显存缓冲池落地（2026-08-21，T14）

GL 侧 `gl_buffer_pool` 已完整实现 `rhi::buffer_pool` 统一接口（分桶/LRU/溢出卸载），AI 训练 GL 路径受益。DX12 侧此前是占位（acquire 返回空缓冲并告警，回退直接创建）。AI 模块最终接入 DX12，需要 DX12 侧真正实现同一接口。

### 设计原则（用户明确要求）

**不照搬 GL 机制**。DX12 与 GL 天生不一致，RHI 的作用是抹除差异、提供统一 API；后端内部实现由后端自己决定。GL 的 2 幂分桶/LRU 驻留预算/release_storage 溢出模式/代次标记是 GL 特有的，DX12 不复制。保留的只是接口语义：release 后缓冲不可立即复用，GPU 确认完成（提交序号门控）后才回空闲表。

### 实现（dx12_buffer_pool，dx12_staging_buffer.h）

- **精确尺寸分组**：空闲表按「4 字节对齐后的缓冲字节数」分组（D3D12 缓冲宽度要求 4 字节对齐），同尺寸复用、跨尺寸不互借
- **延迟退役**：release/gpu_tensor 析构 → 自定义删除器（捕获池 shared_ptr，池寿命不短于在途缓冲）→ 入 pending 队列标记 release_seq；`retire_until(submit_seq)` 把 `release_seq <= submit_seq` 的退回空闲表。GPU 完成确认由调用方（dispatcher 联动）保证，池不持有 fence（避免过度设计）
- **COM 生命周期**：池以裸指针持有 dx12_staging_buffer（GPU DEFAULT + UPLOAD + READBACK），销毁由析构释放 ID3D12Resource
- `stats_summary()`：created/reused/pending/free/bytes 摘要串

### 接入（gpu_backend.cpp）

`#ifdef _WIN32` directx12 分支（与 GL 分支对称）：`dynamic_cast<dx12_context*>` 取 `ID3D12Device*` 建池 + `set_pool_linkage`（advance / retire_until(current) / retire_until(seq-1) 三回调）；上下文无设备时告警回退直接创建。

### 测试与验证

- `tests/test_dx12_buffer_pool.cpp`：3 用例（acquire→release→retire→acquire 命中同指针 / 未 retire 不复用 / 多尺寸各归各组）；无窗口初始化（GPU 失败回退 WARP），初始化失败 SKIP 而非失败
- `ctest -C Release -R test_dx12_buffer_pool`：1/1 Passed（3/3 用例，NVIDIA RTX 5060 Laptop GPU）
- `test_all_gpu --dx12` matmul/elementwise_add/conv2d 经池化路径 PASS
- GL 侧零改动：test_rhi_buffer_pool 3/3、`test_all_gpu --opengl` 回归通过

### 已知 / 坑

- **DX12 GLSL→HLSL 翻译器不完善**：`uniform`/`layout(std430...)` 行报 DXC error X3000（test_rhi_dx12 的 vector_add/grayscale 两个既有用例因比失败）。DX12 计算着色器测试应直接写 HLSL（RWStructuredBuffer + [numthreads] + SV_DispatchThreadID，参照 test_rhi_dx12 的 direct_hlsl/write_constant_only）
- **静态库改动需显式重建消费目标**：只重建 test_dx12_buffer_pool 后 test_all_gpu.exe 仍链接旧 lib，看不到池创建日志——验证前显式重建消费目标
- **acquire OOM 分支修复**：`new dx12_staging_buffer` 资源创建失败时 `check_hresult` 抛 `rhi_error` 异常直接穿出（obtain_raw 原不返回 nullptr，acquire 告警分支为死代码）——已包 try/catch 转成返回 nullptr，显存耗尽时走可诊断的空 buffer 告警路径而非未处理异常终止；池设备句柄改 `ComPtr<ID3D12Device>` 自持（不再依赖成员声明顺序）；新增显式 release + 统计口径测试用例（4/4 通过）
- **析构顺序约定**：池持有裸 `ID3D12Device*`，当前所有销毁路径安全（gpu_backend 成员声明顺序 m_buffer_pool 最后→最先析构；shutdown 先 reset 池再释放上下文；测试 teardown 先 pool 后 context）。若未来把池成员提到 context 之前声明会悬垂，注意保持

---

## command_queue 抽象化 + DX12 三硬件队列重叠（2026-08-24，RHI v1.4.0）

### 动机
`rhi::command_queue` 原是纯 CPU 软件优先级队列，承载 dispatcher 的 Task10 批处理。DX12 硬件原生支持 DIRECT/COMPUTE/COPY 三队列并行，但本库仅用了 1 条 DIRECT 队列，上传/读回每次独立 submit+wait，闲置了多队列重叠优势。

### 设计（就繁原则）
- **`command_queue` 抽象接口化**：语义 = 「提交一批命令并交由后端执行」；新增 `submitter` 提交通道，`command_queue` 链式持有并按 active backend（`get_active_backend_type()`）自动路由；纯 CPU 排队逻辑沉入 `gl_submitter` 软实现。
- **`command_queue_type{graphics,compute,copy}`**：描述后端能力最大值（DX 主形态）。GL 端三枚举值多对一软映射到单一软队列，按序执行无并行。
- **DX12 三硬件队列**：`dx12_context` 创建 DIRECT/COMPUTE/COPY 三条队列 + 各自独立 `ID3D12Fence`；`dx12_command_buffer/pool` 命令列表类型参数化。
- **上传/读回走 COPY 队列**（两段式）：DIRECT 队列做 `UA→COPY_DEST(SOURCE)→UA` 状态转换，COPY 队列仅 `CopyBufferRegion`。
- **`dx12_submitter::submit_transfer_compute_readback`**：COPY signal → COMPUTE wait → 计算 signal → COPY wait 的 fence 跨队列衔接。

### 根因修复：COPY 列表内 TRANSITION 屏障非法
- **症状**：改走 COPY 队列后，上传/读回在真实 GPU（RTX 5060）触发 `DXGI_ERROR_DEVICE_REMOVED`（`test_command_queue_triple` 用例2/3、`test_rhi_dx12` 上传/HLSL 用例）。
- **排查**：`test_copy_isolate` 三种模式对照——`direct`（DIRECT 队列，同样录 TRANSITION）**PASS**、`copy_hand`（COPY 队列，同样代码）**崩溃 0xC0000409**、`copy`（device COPY 路径）上传返回 true 但 `DeviceRemovedReason≠0`。铁证 COPY 列表触发问题。
- **根因**：DX12 规范 `D3D12_COMMAND_LIST_TYPE_COPY` 禁止录制 `D3D12_RESOURCE_BARRIER_TYPE_TRANSITION` 状态转换屏障（仅允许 ALIASING/UAV）。原 `dx12_staging_buffer::upload_to_gpu/download_from_gpu` 内部录制 `UA→COPY_DEST/COPY_SOURCE→UA` TRANSITION，进入 COPY 列表即设备移除。
- **修复**：新增无屏障 COPY 变体 `upload_to_gpu_copy_only/download_from_gpu_copy_only`（仅 `CopyBufferRegion`）+ 显式状态转换 `transition_upload/transition_readback/transition_back_*`；`dx12_device` 的 upload/download 改为两段式（DIRECT 转状态 → COPY 搬运 → DIRECT 转回）。
- **坑**：纯移除 TRANSITION 不解决状态不匹配问题——GPU buffer 初始为 UA（staging_buffer.h:262），COPY 队列不能转换它，须由 DIRECT/COMPUTE 队列先转 COPY 状态再 COPY 搬运。

### 验证
- `test_command_queue_triple` 3/3（三队列创建/COPY 上传读回/fence 衔接）✅
- `test_copy_isolate`（最小隔离实验，手工运行）direct/copy 对照 ✅
- `test_all_gpu --dx12` 16/16、`--opengl` 16/16 双臂回归 ✅
- `test_rhi_dx12` 4/6（剩 2 = 历史 GLSL→HLSL 翻译器 X3000，与本次无关）✅

### 记录：X3000 范围确认（2026-08-24，**不修复**，忠实记录）
- **来源**：`test_rhi_dx12` 的 `vector_add`/`grayscale_conversion` 两个测试**内联 GLSL**（`#version 430` + `layout(local_size_x...)` + `layout(std430, binding = N)`），经 `dx12_shader::convert_glsl_to_hlsl` 内置翻译器转 HLSL。翻译器未覆盖 `layout(std430, binding = N)`，整行保留进 HLSL → DXC 报 `error X3000: unexpected token ':'`。D3DCompile 第 6 参（pSourceName）传 `nullptr`，编译器回退默认源名 "Shader"（`@0x...` 为 `&source` 内存地址），故错误路径形如 `...\My_lib\Shader@0x...`。
- **不属回归**：历史已知、范围明确，仅限这两个 GLSL 源测试用例；rhi_dev_log 已多次记载。DX 计算着色器规范已定为「直接写 HLSL」，故**不修**（补翻译器投入产出比低，且 DX 路径已弃用翻译器）。
- **生产 DX 着色器来源核实**：AI GPU 算子着色器为**内嵌 C++ 头文件字符串常量**（非磁盘 .hlsl 文件）——GLSL 版 `include/AI/network/gpu/shaders/*_gl.h`、HLSL 版同名单 `*_dx.h`，经 `shaders::pick_shader(glsl, hlsl, backend)` 按 `backend==directx12` 选 HLSL。`*_dx.h` 为纯 HLSL（`RWStructuredBuffer...register(uN)`/`cbuffer...register(b0)`/`SV_DispatchThreadID`），无 `#version`/`layout(...)`，`dx12_shader::parse_shader_code` 判定为 HLSL 直接编译、**不经翻译器**，生产 DX 链路不会触发 X3000。
- **无 `res/shader` 磁盘目录**：`shader_loader` 默认目录为 `res/shader`，但仓库 `res/` 下无 `shader/` 子目录（仅 bin/dataset/README.txt/apple_1.jpg/config.json），且 AI GPU 调度不走盘面加载。

---

## DX12 计算 buffer 原生化 + 独立有界暂存池 + 反向路径 X3000 修复（2026-08-24，v1.14.11）

### 生产 X3000 真源定位（非历史测试翻译器问题）
- **症状**：test_yolov8（rhi-dx12）训练前向 10 个着色器编译成功后，`DX12_Shader` 编译失败 `X3000: unexpected token ':' (4,35)`。
- **排查**：`_log` 日志打印崩溃前那条 HLSL 源码——是**残缺 HLSL**（`Weights/GradOut/GradInput` 声明对不上 `W/G/C` 使用、`GTid/WGid` 未声明、`#define TILE 16` + `push_constant_1_N`），即 GLSL 过翻译器的产物。
- **根因**：`gpu_backward_dispatcher.h` batched 反向路径 3 处 `get_conv2d_backward_{input,weights,bias}_shader()` **漏传 `backend_type_`**，getter 默认回落 `opengl`，DX12 下拿回 `*_GL`（GLSL）→ `dx12_shader` 翻译器产出残缺 HLSL → X3000。同文件 tiled 路径（550-768 行）传了 `backend_type_`，两路径不一致。
- **修复**：3 处补 `(backend_type_)`，DX12 改走健全 `*_dx.h`。

### DX12 计算 buffer 原生化（DX 写法，差异 RHI 抹平）
- **动机**：`dx12_buffer_pool` 给计算 buffer 用 `bidirectional`，每个计算 buffer 一次性提交 DEFAULT+UPLOAD+READBACK 三份资源（其中 2 份系统内存），训练伊始多个 buffer 同时物化 → 系统提交配额先顶爆 → `创建READBACK缓冲区 E_OUTOFMEMORY`（GL 仅 1 份显存，故富足）。
- **改动**（`dx12_staging_buffer.h`）：
  - 新增 `staging_buffer_type::device`（仅 DEFAULT-heap，不建 upload/readback）；`map()` 对 device 角色返回空。
  - `dx12_buffer_pool::obtain_raw` 建计算 buffer 改用 `device`。
  - 新增 `dx12_transfer_staging_pool`（独立有界暂存池）：UPLOAD/READBACK 单角色、**常驻映射**、按尺寸分桶（512 对齐）最小适配复用；**池满**：软上限 256MB，超限逐驱最大空闲桶释放内存，空闲全在途返空（调用方优雅降级）；**并发**：互斥锁保护 acquire/release/驱逐/析构。
- **传输**（`dx12_device.h`）：`upload/download_buffer_from_gpu` 惰性取/还池暂存（`call_once` 初始化两池），保持三队列两段式（DIRECT 转状态 → COPY 搬运 → DIRECT 转回）；计算 buffer 上新增 `copy_from_upload/copy_to_readback`（外部暂存搬运）。
- **并发安全**：暂存池传输同步 wait 后归还，杜绝"GPU 未读完即复用"；独立池与计算缓冲池解耦，避免跨池锁竞争。
- ✅ **验证**：编译通过；`test_dx12_buffer_pool`/`test_all_gpu --dx12` 通过；`test_yolov8`（rhi-dx12）训练启动不再 OOM、反向正常，真机（RTX 5060）验证通过。

## DX12 UI 出图链路接通（2026-09-11，v1.14.17，里程碑A）

### 背景
DX12 适配器此前走 RHI-only 模式但**不出图**：`rhi_output_ready()` 对 DX 返回 false、flush 时丢弃顶点（安全短路）；根签名硬编码为空（NumParameters=0），而 HLSL VS 引用 `cbuffer : register(b0)` → 图形管线创建 E_INVALIDARG。

### 关键实现（RHI DX12 侧）
- **反射式图形根签名**（`dx12_pipeline_layout::create_root_signature()`）：接收 VS+PS 合并着色器反射数据，生成「根常量(b0 投影矩阵 16×32bit) + SRV 描述符表(t0) + 静态采样器(s0)」；无反射数据时保持旧空根签名（兼容其他调用方）。
- **输入布局语义匹配**（`dx12_graphics_pipeline`）：SemanticName 由硬编码 `"ATTRIBUTE"` 改为按 VS 反射语义（POSITION/TEXCOORD/COLOR）顺序匹配；顶点色格式新增 `rhi::vertex_format::unorm8x4`（R8G8B8A8_UNORM）。
- **纹理 SRV + 上传**（`dx12_texture`）：懒建 SRV（shader-visible CBV_SRV_UAV 堆）+ `get_srv_gpu_handle()` + 资源状态跟踪；`upload_data()` 从空操作改真实实现（UPLOAD 堆线性 buffer、256B 行对齐、CopyTextureRegion + 屏障 + 同步）；构造函数增 `dx12_context*` 取命令队列。
- **回缓冲状态机**（`dx12_context::create_render_targets()`）：建 RTV 后一次性 COMMON→PRESENT，与 Present 循环一致。
- **命令缓冲**：`bind_graphics_texture` 由存根改描述符表绑定；`set_graphics_uniform_int` 改空操作（避免覆写投影根常量）；新增 `begin_ui_render_pass`/`end_ui_render_pass`（封装回缓冲 PRESENT↔RENDER_TARGET 屏障 + RTV 绑定 + 清色）。

### 渲染器侧（`rhi_ui_renderer`，UI 集成层）
RHI-only 模式下全面守卫裸 GL 调用（clear/blend/scissor/SDF 文本分支/shutdown 的 glDeleteProgram 等）；DX 批次纹理跟踪去 GL 化（ID3D12Resource* 句柄 + 注册表）；创建 1x1 白纹理；`flush_batch_rhi` 接通 DX 录制（上传→begin→pipeline→根常量→RTV→SRV barrier→绑定→draw→end→submit）；字体图集纹理路径仅 DX12 启用（GL 保持 legacy per-glyph 路径，行为逐行等价）。

### 已知遗留
- SDF 圆角矩形/SDF 文本在 DX12 未实现，降级几何三角化；DX 裁剪（push_scissor）仅维护栈未下发生效；每批次一次 submit_and_wait（正确性优先，非性能最优）；图集增长后注册表旧句柄可能悬空（命中失败回退白纹理不崩溃）。

### 验证
window_ui_demo 与 test_rhi_dx12 编译通过；非交互回归（声明式/主题/无边框/dock）通过；GL 路径逐行等价。test_rhi_dx12 的 2 个 dx12_compute_fixture 失败为既有 GLSL→HLSL 翻译器问题（X3000，已挂起），与本次无关。

## T9：DX12 回缓冲深度 + PMX 贴图 + 交互（2026-10-27 记录，T3 手册同步）

> 范围：T9 三项功能已实现并通过 8 条 `--list`/`--smoke` 冒烟（交接
> `docs/compose/plans/2026-10-25-t9-handoff-prompt.md` §3/§6）。本节只做**如实记录**，
> 不新增代码；行号为 2026-10-27 工作区现状。

### 1. DX12 回缓冲深度（rhi 侧，裁决 E1：深度归 `dx12_context` 持有）

- **资源与成员**：`dx12_context.h:1161-1165` 持有 `m_depth_stencil`（`DXGI_FORMAT_D32_FLOAT`，
  `ALLOW_DEPTH_STENCIL`）、`m_depth_state`、`m_depth_width/height`、`m_depth_descriptor_size`。
  创建在私有 `create_backbuffer_depth(w,h)`（`:1051-1105`）：DEFAULT heap、初态 `COMMON`
  （`:1082`）、clear value `Depth=1.0f/Stencil=0`、**DSV 写入既有 `m_dsv_heap` 的唯一槽**
  （堆 `NumDescriptors=1`，`:1035-1040`；视图 `:1091-1093`）⇒ **未新建描述符堆**。
- **幂等与 resize**：`ensure_backbuffer_depth()`（`:640-649`）已存在且尺寸一致直接返回 true；
  尺寸变化才重建（重建先 `Reset` 旧资源，状态复位 `COMMON`）。挂载点为
  `create_render_targets()` 末尾（`:1130`）⇒ **首建与 resize 共用同一路径、跟随回缓冲尺寸**；
  失败不阻断渲染，调用方按 `has_backbuffer_depth()` 降级（`dx12_device.h:728` 透传）。
- **命令侧**：`begin_ui_render_pass(backbuffer, rtv, clear_color[4], bool use_depth = false)`
  （`dx12_command.h:779-780`）——**新形参带默认值**，既有调用方
  （`src/engine/ui_canvas_bridge.cpp:433`、`src/ui_rhi/rhi_ui_renderer.cpp:1750`）零改动。
  `use_depth` 分支（`:803-823`）：ensure → **按跟踪状态发起一次** `COMMON→DEPTH_WRITE`
  （`:811-815`）→ `ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr)`
  （`:818-820`）→ `set_render_targets(1, &rtv, FALSE, &dsv)`（`:822`）；附件不可用降级为
  无深度渲染并打 `_war`（`:804-808`）。
- **状态纪律（跨帧保持 DEPTH_WRITE）**：`present()` **不重置深度状态**（`dx12_context.h:449-452`）；
  完整纪律注释在 `:624-637`。**每帧只清深度、不重建、不重置**；重置会让下一帧对实际已处于
  `DEPTH_WRITE` 的资源再发 `COMMON→DEPTH_WRITE` = **非法屏障**。格式恒 `D32_FLOAT`，必须与 PSO
  `rendering.depth_attachment_format` 严格一致（`preview_app.cpp:812`）。
- **资源归属**：example **不 new/delete 任何 `ID3D12Resource`**（`preview_app.cpp:1134` 只借
  回缓冲裸指针）；深度生命周期完全在 rhi（`shutdown()` 内 Reset）。
- **z 口径**：D3D12 裁剪空间 `z ∈ [0,w]` ⇒ HLSL VS 输出
  `float4(pos.xy, pos.z*0.5+0.5, 1.0)`（`preview_app.cpp:244`）；**GLSL 不动**（GL 已是 `[-1,1]`）。
  不改这条会把 `z<0` 的半边几何裁掉。
- **`end_ui_render_pass` 的 DSV 解绑段（交接 §8b.2「未验证改动」，以代码现状为准）**：
  **当前仍在位**（`dx12_command.h:836-844`）：开过深度的那一趟先 `set_render_targets(1, &rtv, FALSE, nullptr)`
  解绑 DSV（颜色附件保持），再做 `RENDER_TARGET→PRESENT` 屏障。**保留理由**（`:831-835` 注释）：
  D3D12 规定回缓冲转 `PRESENT` 前 OM 上不应仍绑 DSV，交换链 Present 会拷贝回缓冲、DSV 仍绑 ⇒
  驱动侧状态不一致。**实测状态：既未证明必要、也未证明有害**（交接记录的「无深度时崩溃率反而更高
  7/10 vs 2/10」后续已定性为环境完整性问题，见 §4）⇒ 结论：**如实记录为「已保留 + 合规理由 +
  未被实测证实必要」**，是否回退留给后续裁决。

### 2. PMX 贴图与交互（rhi 之外，仅列与本日志相关的边界）

贴图路径解析 + 图像解码归 engine（`src/engine/asset/model/pmx_texture.cpp`，`STB_IMAGE_STATIC`
隔离；`file::read_bytes` + `stbi_load_from_memory`，**禁 `stbi_load(filename)`**），example 只做
上传/绑定/采样；鼠标操控与目录组横向排布归 example 层（不改 rhi 事件头、不引 MVP uniform）。
完整口径见 `docs/开发手册/engine/asset/model/pmx_model.md` §5.8 与
`docs/开发手册/examples/云杼/模型预览.md` §9–§11。

### 3. 计划 vs 实际偏差（交接 §9 四条，逐条如实标注）

| # | 计划 | 实际（代码为准） | 落点 |
|---|---|---|---|
| 1 | §八 风险 1：「DX12 **恒置** `m_enable_debug_layer = true`」 | 实际由 **`#ifdef _DEBUG` 包裹**：初值 `dx12_context.h:45 = false`，三处置 true（`:63-64`、`:188-189`、`:227-228`）全在 `#ifdef _DEBUG` 内 ⇒ **Release 不开 debug layer**（着色器 flags 同款：`dx12_shader.h:845`、`dx12_shader_variant.h:147`） | `include/rhi/directx12/README.md` §12 + 「调试支持」；本节表 |
| 2 | 「24 材质 / 11 纹理」易被读成「贴图 24 张」 | **「贴图就绪 24 张」= 按材质槽展开的上传张数**：收集循环的按路径去重检查在该表回填前执行 ⇒ 去重不生效，多材质共用 `texture_index` 会重复上传；≠ 纹理表 11 条。实测 24 / 32 / 31 | `docs/开发手册/examples/云杼/模型预览.md` §8（口径「一」+ 四张核对表）与 §9、§12 |
| 3 | 把 `enable_depth_test` 当作深度开关 | **在 DX12 适配器空转**：`include/UI/Window/adapter/dx12_window_adapter.h:40` 存 `m_config` 后**该文件再无引用**（GL 适配器 `opengl_window_adapter.h:131`、`:160` 才读）⇒ **对 DX12 无效**；example 侧 `cfg.enable_depth_test = false`（`preview_app.cpp:667`），深度由命令侧 `use_depth` 自管。**本轮不修适配器**（方案 §3 明确不做） | DX12 README 注意事项 11；`模型预览.md` §6 第 1 条与 §12 |
| 4 | 深度状态跨帧保持需如实说明 | **跨帧保持 `DEPTH_WRITE`，每帧只清不重建**；`present()` 不重置（`dx12_context.h:449-452`），重置 = 下一帧非法屏障。手工核对 D3D12 允许同资源跨帧 `DEPTH_WRITE`（前提每帧清深度） | DX12 README §12 + 注意事项 12；本节 §1 |

### 4. 环境教训：交接 §5.7 的旧 `icacls` 建议**作废**（2026-10-27 用户裁决）

- **作废的旧表述**（`docs/compose/plans/2026-10-25-t9-handoff-prompt.md` §5.7，历史交接稿**保持原样不改**，
  仅在此声明作废）：原文称「`build/` 目录若缺 Low 完整性标签 ⇒ CMake configure 会失败」，并给出
  用 `icacls … /setintegritylevel` 给 build 目录**打 Low 完整性标签**的具体命令——
  **该建议作废，禁止执行，本日志不复述可执行的命令行**。
- **为什么作废（实测根因）**：**build 目录被误改成低完整性，正是本次「鼠标事件一传入即 0xC0000005」
  的根因**——低完整性 ⇒ 覆盖层 `GPP64.dll`（GamePP SDK）在空帧挂载时崩溃；完整性改回正常后
  该崩溃**不再复现**（用户确认）。也就是说这条旧建议不是「避免失败的技巧」，而是**制造崩溃的
  操作**。VEH 精确栈（`ep->ContextRecord`）显示故障指令地址 `0x0`、栈上 0 帧属本项目、
  `#0–#5` 全在 `GPP64.dll`、`#15` 落在 `USER32` 窗口消息路径，与「低完整性覆盖层挂载崩」自洽。
- **现行硬约束**（与全局 AGENTS 硬性约束一致，优先于任何历史交接稿的规避写法）：
  1. **构建 / 输出 / 运行目录不得设为低完整性**（不得 `setintegritylevel`、不得降级标签）；
  2. 程序因权限或完整性被拒时，**只能向用户申请提权**（说明被拒的程序、目录、错误信息，由用户决定）；
  3. **禁止** `icacls`/`setintegritylevel`、**禁止**改 ACL 或取得所有权、**禁止**改用其他构建目录
     规避、**禁止**关闭防病毒或安全策略。
- **同类退出期崩溃的定性（不修）**：另一类**进程退出阶段**的 0xC0000005 已定性为
  **线程池与日志模块的退出竞态**，属**良性**，与深度/贴图链路无关，按方案 §3「明确不做」处理，
  后续轮次见退出期异常勿误判为回归。
