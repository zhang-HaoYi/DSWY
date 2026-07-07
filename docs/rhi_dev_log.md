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
| Step 9 | CV_frame GPU 后端重构 | ✅ 完成 |
| Step 10 | 字形图集 + 公有头 GL 泄漏修复 | ✅ 完成 |

### 验收标准
```bash
# 公有头无 GL 泄漏
grep -r "#include.*GL/glew.h" include/UI/Window/backend/rhi/ → 无输出
grep -rn "GLuint" include/UI/Window/backend/rhi/ → 无输出

# CV_frame 公有头无后端具体头
grep -rn "gl_context.h\|dx12_" include/CV_frame/ → 无输出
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
**状态**: 🔴 未修复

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

### 疑似根因

#### 1. Descriptor heap 跨度 < 根签名 register 跨度
- `compute_shader_dispatcher` 的 descriptor set layout 只包含 dispatcher 实际绑定的 buffer 数量（如 2 个 storage_buffer）
- Shader 反射出的 UAV register 可能更多（如 max_pool2d_same HLSL 反射出 u0/u1/u2，但只绑定了 binding 0/1）
- 根签名的 UAV descriptor table 覆盖 u0-u2，但 descriptor heap 只分配了 2 个 slot，heap[2] 越界访问

#### 2. UAV 描述符排列顺序不确定
- `dx12_descriptor_set::update_descriptor_heaps()` 遍历 `std::unordered_map<uint32_t, binding_data>` 按 binding index 顺序创建 UAV 描述符
- 根签名的 register 映射（u0/u1/u2）依赖 heap 中固定偏移，但 `unordered_map` 迭代顺序无法保证与 binding index 一致

#### 3. Root constant 数量不匹配
- Shader 反射出 cbuffer `PoolParams` size=32（8 个 int），根签名设置为 `Num32BitValues=8`
- Dispatcher 只传 5 个 push constants → `SetComputeRoot32BitConstants(1, 5, ...)`，剩余 3 个值为 undefined

### 相关代码位置
- `include/rhi/directx12/dx12_descriptor_set.h:313-345` — `update_descriptor_heaps()` storage_buffer UAV 创建
- `include/rhi/directx12/dx12_pipeline.h:336-446` — `create_compute_root_signature()` 根签名创建
- `include/rhi/directx12/dx12_command.h:414-488` — compute pipeline binding + dispatch
- `include/rhi/compute_shader.h:309-355` — compute dispatcher dispatch() 流程
