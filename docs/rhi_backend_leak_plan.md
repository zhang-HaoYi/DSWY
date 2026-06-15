# RHI 对外抽象去后端特有词汇 — 9-Step 改造方案

> 编写日期: 2026-06-15
> 关联文档: `docs/rhi_layer_plan.md`（UI RHI 集成阶段计划）

---

## 问题全景

### 各层扫描结果

| 模块 | 文件 | 泄漏等级 | 核心问题 |
|------|------|---------|---------|
| RHI 核心抽象 | `rhi/resources.h` | ✅ 干净 | 缺 `readback_data` / `readback_pixels` 方法 |
| RHI 核心抽象 | `rhi/device.h` | ✅ 干净 | 缺全局活跃设备访问器 |
| RHI 核心抽象 | `rhi/types.h` | ✅ 干净 | 所有 enum 跨后端 |
| UI 核心抽象 | `core/ui_renderer.h:174` | ⚠️ 轻微 | `ui_texture::get_gl_texture_id()` 在核心抽象中 |
| UI RHI 后端 | `backend/rhi/rhi_ui_renderer.h:9,103-110` | ❌ 严重 | 公有头含 `<GL/glew.h>`，成员全 `GLuint` |
| UI RHI 后端 | `backend/rhi/rhi_ui_font_impl.h:301` | ❌ 严重 | `glyph_data::GLuint texture_id` |
| UI RHI 后端 | `backend/rhi/rhi_ui_texture_impl.h` | ❌ 严重 | 全部操作裸 GL |
| UI RHI 后端 | `backend/rhi/rhi_ui_context.h:152` | ⚠️ 中等 | `present()` 直接 `glFlush()` |
| AI/network GPU | `gpu/gpu_backend.h` | ✅ 干净 | 只含 RHI 抽象头 |
| AI/network GPU 实现 | `src/ai_network_gpu/gpu_backend.cpp` | ✅ 干净 | 全部通过 `rhi::compute_shader_dispatcher` + `rhi::device` 抽象接口 |
| CV_frame GPU | `CV_frame/gpu/gpu_backend.h:30-35` | ❌ 严重 | 公有头含 `gl_context.h` + `dx12_*.h` |

### 关键发现

- **AI/network GPU 后端（657 行）已完全干净** — 最大的算子库调用方已在正确的抽象路径上，无需修改
- **CV_frame GPU 后端（848 行 header-only）是重灾区** — 公有头直接包含后端具体头，内部方法全备 _opengl / _dx12 分支
- **UI RHI 后端有 4 个文件的公共头暴露 GL** — 通过 `void*` + PIMPL 模式隔离
- **RHI 核心抽象缺两个方法** — 这是 CV_frame 必须绕过抽象的根本原因

---

## Step 1 — RHI 核心补齐（buffer::readback_data + texture::readback_pixels）

**文件**: `include/rhi/resources.h`

### 1a. `class buffer` 新增

```diff
+    /// GPU→CPU 读回缓冲区内容
+    /// @param dst  目标内存指针（由调用方分配）
+    /// @param size  读回字节数
+    /// @param offset 读回起始偏移
+    /// @return true 成功
+    /// OpenGL: glMapNamedBufferRange(GL_MAP_READ_BIT) → memcpy → glUnmapNamedBuffer
+    /// DX12:   Map READBACK heap → memcpy → Unmap
+    virtual bool readback_data(void* dst, size_t size, size_t offset = 0) = 0;
```

### 1b. `class texture` 新增

```diff
+    /// GPU→CPU 纹理像素读回
+    /// @param dst   目标内存
+    /// @param fmt   目标像素格式
+    /// @param x,y,w,h  区域（全范围传 0,0,extents.width,extents.height）
+    /// @param mip_level  多级渐进层级
+    /// @return true 成功
+    /// OpenGL: glGetTextureImage
+    /// DX12:   CopyTextureRegion → staging READBACK buffer → memcpy
+    virtual bool readback_pixels(
+        void* dst, texture_format fmt,
+        uint32_t x, uint32_t y,
+        uint32_t w, uint32_t h,
+        uint32_t mip_level = 0
+    ) = 0;
```

### 1c. 后端实现

| 后端 | buffer readback | texture readback |
|------|----------------|-----------------|
| OpenGL | `glGetNamedBufferSubData(m_id, offset, size, dst)` 或 `glMapNamedBufferRange(READ_BIT)` | `glGetTextureImage(m_id, level, format, type, w*h*bpp, dst)` |
| DX12 | `Map(0, &range, &mapped) → memcpy → Unmap` | `CopyTextureRegion → m_readback_buffer → Map → memcpy → Unmap` |

**文件**: 
- `src/rhi/opengl/gl_buffer.cpp` + `gl_texture.cpp`
- `src/rhi/directx12/dx12_buffer.cpp` + `dx12_texture.cpp`

---

## Step 2 — UI 核心去 GL

**文件**: `include/UI/Window/core/ui_renderer.h`

```diff
-    // 获取 OpenGL 纹理 ID（后端无关接口提供默认实现返回 0）
-    virtual unsigned int get_gl_texture_id() const { return 0; }
```

**替代方案**:
- 所有调用方改用 `texture->get_native_handle()`（已存在于基类）
- 具体后端在 `.cpp` 内做 `static_cast<GLuint>(reinterpret_cast<uintptr_t>(handle))`

**影响文件**:

| 文件 | 行(约) | 现状 | 改后 |
|------|--------|------|------|
| `rhi_ui_renderer.h` | 129 | `GLuint get_gl_texture_id(ui_texture* tex)` | 删除此辅助 |
| `rhi_ui_renderer.cpp` | 多处 | `get_gl_texture_id(...)` | `static_cast<GLuint>((uintptr_t)get_native_handle())` |
| 测试文件 | — | `.get_gl_texture_id()` | `.get_native_handle()` |

---

## Step 3 — 全局活跃设备访问器

**新增文件**: `include/rhi/active_device.h` + `src/rhi/active_device.cpp`

### 3a. 声明

```cpp
// include/rhi/active_device.h
#pragma once
#include "device.h"

namespace rhi {

/// 全局活跃 RHI 设备指针
/// 服务定位器模式：解决字体、纹理等内部组件无法通过构造函数接收 device* 的问题
/// 设置时机：每个 RHI context 初始化完毕后调用 set_active_device()
device* get_active_device();
void set_active_device(device* dev);

/// 便捷查询当前后端类型
inline backend_type get_active_backend_type() {
    auto* dev = get_active_device();
    return dev ? dev->get_backend_type() : backend_type::none;
}

} // namespace rhi
```

### 3b. 实现

```cpp
// src/rhi/active_device.cpp
#include "rhi/active_device.h"

namespace rhi {
namespace {
    device* s_active_device = nullptr;
}

device* get_active_device() { return s_active_device; }
void set_active_device(device* dev) { s_active_device = dev; }
}
```

### 3c. 设置时机

| 初始化入口 | 代码 |
|-----------|------|
| `rhi_ui_renderer::initialize()` 末尾 | `rhi::set_active_device(m_rhi_device)` |
| `CV_frame::gpu_backend::initialize()` 行 98 | `rhi::set_active_device(m_device.get())` |

### 3d. CMake 改动

在 `src/rhi/CMakeLists.txt` 增加 `active_device.cpp`

---

## Step 4 — command_buffer 补齐 6 方法

**文件**: `include/rhi/resources.h` + 各后端 `*_command.h`

对应 `docs/rhi_layer_plan.md` Phase A。这是 `flush_batch_rhi` 去 GL 的前置条件。

### 4a. `resources.h` 新增 6 纯虚

```cpp
/// ==== Phase A: UI 渲染需要的方法 ====

/// 设置图形管线 uniform 4x4 矩阵
/// OpenGL: glProgramUniformMatrix4fv
/// DX12:   SetGraphicsRoot32BitConstants
virtual void set_graphics_uniform_matrix4f(
    uint32_t location, const float* matrix
) = 0;

/// 设置图形管线 uniform int
/// OpenGL: glProgramUniform1i
/// DX12:   SetGraphicsRoot32BitConstant
virtual void set_graphics_uniform_int(
    uint32_t location, int value
) = 0;

/// 绑定纹理到指定槽位
/// OpenGL: glActiveTexture(GL_TEXTURE0 + slot) + glBindTexture
/// DX12:   SetGraphicsRootDescriptorTable
virtual void bind_graphics_texture(
    uint32_t slot, texture* tex
) = 0;

/// 启用/禁用混合，设置混合因子
/// OpenGL: glEnable(GL_BLEND) + glBlendFuncSeparate
/// DX12:   在 PSO 中预设，此处仅开关
virtual void set_blend_state(
    bool enabled,
    blend_factor src_color = blend_factor::src_alpha,
    blend_factor dst_color = blend_factor::one_minus_src_alpha,
    blend_factor src_alpha = blend_factor::one,
    blend_factor dst_alpha = blend_factor::one_minus_src_alpha
) = 0;

/// 设置混合常量色
/// OpenGL: glBlendColor
/// DX12:   OMSetBlendFactor
virtual void set_blend_color(
    float r, float g, float b, float a
) = 0;

/// 提交并等待完成（同步 fence）
virtual void submit_and_wait() = 0;
```

### 4b. OpenGL 实现

| 方法 | 实现 |
|------|------|
| `set_graphics_uniform_matrix4f` | `glProgramUniformMatrix4fv(prog, loc, 1, GL_FALSE, mat)` |
| `set_graphics_uniform_int` | `glProgramUniform1i(prog, loc, val)` |
| `bind_graphics_texture` | `glActiveTexture(GL_TEXTURE0 + slot); glBindTexture(GL_TEXTURE_2D, native_handle_to_gluint(tex))` |
| `set_blend_state` | `if(e) glEnable(GL_BLEND) else glDisable; glBlendFuncSeparate(src_c, dst_c, src_a, dst_a)` |
| `set_blend_color` | `glBlendColor(r, g, b, a)` |
| `submit_and_wait` | `glFinish()` 或 fence-based |

### 4c. DX12 实现

| 方法 | 实现 |
|------|------|
| `set_graphics_uniform_matrix4f` | `m_list->SetGraphicsRoot32BitConstants(root_idx, 4, mat, offset)` |
| `set_graphics_uniform_int` | `m_list->SetGraphicsRoot32BitConstant(root_idx, val, offset)` |
| `bind_graphics_texture` | `m_list->SetGraphicsRootDescriptorTable(slot, tex_srv_gpu_handle)` |
| `set_blend_state` | 在 PSO 创建时预设，此方法存状态供后续 PSO 切换用 |
| `set_blend_color` | `m_list->OMSetBlendFactor({r,g,b,a})` |
| `submit_and_wait` | `m_cmd_list->Close(); m_queue->ExecuteCommandLists; m_fence->Signal; m_fence->SetEventOnCompletion; WaitForSingleObject` |

### 4d. 后端命令类文件

- `src/rhi/opengl/gl_command.h` / `gl_command.cpp`
- `src/rhi/directx12/dx12_command.h` / `dx12_command.cpp`

---

## Step 5 — UI RHI 头文件去 GL（4 个 .h 文件）

### 5a. `rhi_ui_renderer.h` 头文件

```diff
- #include <GL/glew.h>                       // ← 公有头不允许包含 GL
+ #include <memory>                          // 前向声明
+ struct ui_renderer_opengl_state;           // 在 .cpp 定义以减少 GL 暴露

 class rhi_ui_renderer : public ui_renderer {
     // ... 公共接口不变 ...
 private:
-    GLuint m_vao;                            // ← 替换
-    GLuint m_vbo;
-    GLuint m_ibo;
-    GLuint m_shader_program;
-    GLint  m_projection_location;
-    GLint  m_texture_location;
-    GLuint m_current_texture;
-    GLuint m_white_texture;
+    std::unique_ptr<ui_renderer_opengl_state> m_gl_state;
+    void* m_current_texture_handle = nullptr;
+    void* m_white_texture_handle = nullptr;
+    uint32_t m_projection_location = 0;
+    uint32_t m_texture_location = 0;
 
     // 辅助方法
-    GLuint get_gl_texture_id(ui_texture* tex);  // ← 删除
-    void add_textured_quad(const rect& r,
-        GLuint texture_id, const color& tint,   // ← GLuint → void*
-        float u0, float v0, float u1, float v1);
+    void* get_texture_native_handle(ui_texture* tex);
+    void add_textured_quad(const rect& r,
+        void* texture_handle, const color& tint,
+        float u0, float v0, float u1, float v1);
 };

// 在 .cpp 中定义具体结构体
```

**`.cpp` 中的定义**:

```cpp
// rhi_ui_renderer.cpp
struct ui_renderer_opengl_state {
    GLuint vao = 0;
    GLuint vbo = 0;
    GLuint ibo = 0;
    GLuint shader_program = 0;
};
```

### 5b. `rhi_ui_context.h` — present() 去 GL

```diff
     void present() override {
-        glFlush();                              // ← 直接 GL 调用
+        auto* dev = rhi::get_active_device();
+        if (dev) {
+            // 通过 command_buffer 统一提交流程
+            auto cmd = dev->create_command_pool()->create_command_buffer();
+            // ... fence-based presentation ...
+            cmd->submit_and_wait();
+        } else {
+            present_legacy();                   // 降级到 glFlush（在 .cpp）
+        }
     }
```

### 5c. `rhi_ui_device.h` — 设备名去 GL

```diff
-    const std::string& get_device_name() const override {
-        static std::string name = "RHI OpenGL UI Device";
-        return name;
-    }
+    const std::string& get_device_name() const override { return m_device_name; }
```

### 5d. `rhi_backend.h` — 创建时支持后端选择

```diff
-    return std::make_unique<rhi_ui_device>(/*仅 GL 参数*/);
+    auto rhi_ctx = rhi::create_context(backend_type);
+    auto rhi_dev = rhi_ctx->create_device();
+    rhi::set_active_device(rhi_dev.get());
+    return std::make_unique<rhi_ui_device>(std::move(rhi_dev));
```

---

## Step 6 — flush_batch_rhi 改造

**文件**: `src/ui_rhi/rhi_ui_renderer.cpp`（~1105-1155 行）

### 现状

```cpp
void rhi_ui_renderer::flush_batch_rhi() {
    // 1. dynamic_cast → 裸 GL 调用
    auto* gl_pipeline = dynamic_cast<gl_graphics_pipeline*>(m_rhi_res.pipeline.get());
    if (gl_pipeline) {
        GLuint program = gl_pipeline->get_gl_program();
        glUseProgram(program);
        glUniformMatrix4fv(m_projection_location, 1, GL_FALSE, m_projection);
        glUniform1i(m_texture_location, 0);
        // ...
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, m_current_texture);
        // ...
        glDrawElements(GL_TRIANGLES, index_count, GL_UNSIGNED_INT, nullptr);
    }
}
```

### 改后

```cpp
void rhi_ui_renderer::flush_batch_rhi() {
    if (m_vertices.empty() || !m_rhi_device) return;

    auto cmd = m_rhi_device->create_command_pool()->create_command_buffer();
    cmd->begin();

    cmd->bind_graphics_pipeline(m_rhi_res.pipeline.get(), m_rhi_res.layout.get());
    cmd->bind_vertex_buffer(0, *m_rhi_res.vertex_buffer);
    cmd->bind_index_buffer(*m_rhi_res.index_buffer);
    cmd->set_viewport(0, 0, m_current_width, m_current_height);

    cmd->set_graphics_uniform_matrix4f(m_projection_location, m_projection);
    cmd->set_graphics_uniform_int(m_texture_location, 0);

    cmd->set_blend_state(true);
    cmd->set_blend_color(0, 0, 0, 0);

    // 遍历所有批次
    uint32_t index_offset = 0;
    for (const auto& batch : m_batches) {
        if (batch.texture) {
            cmd->bind_graphics_texture(0, batch.texture);
        }
        cmd->draw_indexed(batch.index_count, 1, index_offset, 0, 0);
        index_offset += batch.index_count;
    }

    cmd->end();
    cmd->submit_and_wait();

    // 清空
    m_vertices.clear();
    m_indices.clear();
    m_batches.clear();
}
```

**关键变化**:
- 零 `dynamic_cast` → `bind_graphics_pipeline` 统一处理
- 零 `glUseProgram/glUniform*` → `set_graphics_uniform_*`
- 零 `glActiveTexture/glBindTexture` → `bind_graphics_texture`
- 零 `glDrawElements` → `draw_indexed`
- 新增 `submit_and_wait()`（GL: `glFinish`, DX12: fence）

---

## Step 7 — 字形纹理 RHI 化

**文件**: `include/UI/Window/backend/rhi/rhi_ui_font_impl.h`（行 300-308）

### 7a. `glyph_data` 改造

```diff
 struct glyph_data {
     int width = 0;
     int height = 0;
     int x_offset = 0;
     int y_offset = 0;
     int advance_x = 0;
     int advance_y = 0;
 
-    GLuint texture_id = 0;                    // ← 全 GL 类型
+    std::unique_ptr<rhi::texture> rhi_texture; // RHI 纹理（优先路径）
+    void* legacy_gl_texture_id = nullptr;      // 无 RHI 设备时的 GL 降级
 };
```

### 7b. `rasterize_glyph()` 改造

```cpp
bool rhi_ui_font_impl::rasterize_glyph(char32_t cp) {
    // 1. stbtt_GetCodepointBitmap（不变）
    // 2. 优先通过全局 device 创建 RHI 纹理
    auto* dev = rhi::get_active_device();
    if (dev) {
        auto tex = dev->create_texture(
            texture_type::_2d, texture_format::r8_unorm,
            extents3d{static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1},
            1, 1, texture_usage::sampled
        );
        if (tex) {
            tex->upload_data(bitmap);
            gd.rhi_texture = std::move(tex);
        } else {
            gd.legacy_gl_texture_id = create_legacy_gl_texture(bitmap, width, height);
        }
    } else {
        gd.legacy_gl_texture_id = create_legacy_gl_texture(bitmap, width, height);
    }
    stbtt_FreeBitmap(bitmap, m_font_info);
    return true;
}
```

### 7c. `get_glyph()` 改造

```cpp
bool rhi_ui_font_impl::get_glyph(char32_t codepoint, ui_glyph& glyph) {
    // ... 查表逻辑 ...
    auto& gd = m_glyph_data[codepoint];
    if (!gd.rhi_texture && !gd.legacy_gl_texture_id)
        if (!rasterize_glyph(codepoint)) return false;

    glyph.width  = gd.width;
    glyph.height = gd.height;
    // ...

    // 纹理通过 RHI 纹理包装（或 legacy 降级）
    if (gd.rhi_texture) {
        glyph.texture = std::make_shared<rhi_backed_ui_texture>(gd.rhi_texture.get());
    } else {
        // legacy_gl 路径：通过 rhi_ui_texture 包装
        // ...
    }
    return true;
}
```

### 7d. 遗留 GL 降级函数

```cpp
// 降级函数（在 .cpp 中，仅当无 RHI 设备时使用）
static void* create_legacy_gl_texture(const unsigned char* bitmap, int w, int h) {
    GLuint tex_id;
    glGenTextures(1, &tex_id);
    glBindTexture(GL_TEXTURE_2D, tex_id);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, bitmap);
    return reinterpret_cast<void*>(static_cast<uintptr_t>(tex_id));
}
```

---

## Step 8 — 纹理实现整合

**文件**: `include/UI/Window/backend/rhi/rhi_ui_texture_impl.h`

### 8a. 合并 `rhi_ui_texture` + `rhi_backed_ui_texture`

现状：两个类并行存在——`rhi_ui_texture`（纯 GL 实现）和 `rhi_backed_ui_texture`（RHI 包装）。

合并为一个类，内部双路径：

```cpp
class rhi_ui_texture : public ui_texture {
public:
    bool create(int w, int h, const void* data = nullptr) {
        auto* dev = rhi::get_active_device();
        if (dev) {
            m_rhi_tex = dev->create_texture(
                texture_type::_2d, texture_format::r8g8b8a8_unorm,
                extents3d{static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1},
                1, 1, texture_usage::sampled | texture_usage::copy_dst
            );
            if (m_rhi_tex && data) {
                m_rhi_tex->upload_data(data);
            }
            return m_rhi_tex != nullptr;
        }
        // 遗留 GL 降级
        return create_legacy_gl(w, h, data);
    }

    bool create_from_rhi_texture(rhi::texture* tex) {
        if (!tex) return false;
        m_rhi_tex = /* 克隆或共享 */;
        return true;
    }

    void* get_native_handle() const override {
        if (m_rhi_tex) return m_rhi_tex->get_native_handle();
        return reinterpret_cast<void*>(static_cast<uintptr_t>(m_legacy_gl_id));
    }

protected:
    std::unique_ptr<rhi::texture> m_rhi_tex;
    GLuint m_legacy_gl_id = 0;  // .h 不暴露，移到 .cpp 定义的结构体中
};
```

### 8b. `rhi_ui_renderer::create_texture()` 简化

```cpp
ui_texture* rhi_ui_renderer::create_texture(int w, int h, const void* data) {
    auto tex = std::make_unique<rhi_ui_texture>();
    if (!tex->create(w, h, data)) return nullptr;
    return tex.release();
}
```

---

## Step 9 — CV_frame GPU 后端重构（9a → 9b → 9c → 9d）

**核心文件**: `include/CV_frame/gpu/gpu_backend.h`（848 行 header-only）

### 9a. 头文件裁剪

```diff
- // 在编译模式下，只包含声明
- #ifdef CV_FRAME_GPU_COMPILATION
- #include "gpu_backend_decl.h"
- #else
- // Header-only 模式，包含完整实现
 #include "compute_shaders.h"
-#include "../../rhi/opengl/gl_context.h"          // ← 删除：公有头不可暴露后端具体头
-
- #ifdef _WIN32
- #include "../../rhi/directx12/dx12_device.h"      // ← 删除
- #include "../../rhi/directx12/dx12_command.h"     // ← 删除
- #include "../../rhi/directx12/dx12_texture_staging.h" // ← 删除
- #endif
+#include "../../rhi/rhi.h"                          // 只依赖抽象层
+#include "../../rhi/compute_shader.h"
+#include "../../rhi/active_device.h"
```

### 9b. 类声明去后端私有方法

```diff
 private:
-    cv::Mat upscale_opengl(...);
-    cv::Mat upscale_dx12(...);
-    cv::Mat compute_optical_flow_opengl(...);
-    cv::Mat motion_compensate_opengl(...);
-    cv::Mat blend_frames_opengl(...);
+    // 所有 _opengl / _dx12 私有方法移到 .cpp
+    // 主入口改为统一 RHI 实现
```

### 9c. 核心方法改为 RHI 抽象实现

以 `upscale()` 为例：

```cpp
// gpu_backend.h — 新版本
cv::Mat gpu_backend::upscale(const cv::Mat& input, int dW, int dH,
                              const scaling_config& config) {
    if (!m_initialized || input.empty()) return {};

    // 1. cv::Mat → rhi::texture
    auto src_tex = create_texture_from_cvmat(input);
    if (!src_tex) return {};

    // 2. 创建输出纹理
    auto dst_tex = m_device->create_texture(
        texture_type::_2d, texture_format::r8g8b8a8_unorm,
        extents3d{static_cast<uint32_t>(dW), static_cast<uint32_t>(dH), 1},
        1, 1, texture_usage::storage
    );

    // 3. 通过 compute_shader_dispatcher 调度（已跨后端抽象）
    m_lanczos_dispatcher->bind_storage_image(0, src_tex.get());
    m_lanczos_dispatcher->bind_storage_image(1, dst_tex.get());
    m_lanczos_dispatcher->dispatch(dW, dH, 1);
    m_device->wait_idle();

    // 4. 读回结果（新增 readback_pixels）
    cv::Mat output(dH, dW, CV_8UC4);
    if (!dst_tex->readback_pixels(
            output.data, texture_format::r8g8b8a8_unorm,
            0, 0, dW, dH)) {
        return {};
    }
    return output;
}
```

**不再需要 `if(backend=="opengl") else if(backend=="dx12")` 分支**。一次实现全后端通用。

### 9d. inline 实现移到 .cpp

**新增文件**: `src/CV_frame/gpu/gpu_backend.cpp`

```cpp
// 编译单元中可安全包含后端具体头
#include "../../include/CV_frame/gpu/gpu_backend.h"

// 仅在编译单元中包含后端具体头
#include "../../include/rhi/opengl/gl_context.h"
#ifdef _WIN32
#include "../../include/rhi/directx12/dx12_device.h"
#include "../../include/rhi/directx12/dx12_command.h"
#include "../../include/rhi/directx12/dx12_texture_staging.h"
#endif

// 所有 _opengl / _dx12 实现从此处编译
```

如果代码量大，可进一步拆分为 `gpu_backend_gl.cpp` + `gpu_backend_dx12.cpp`。

**CMake 改动**: `src/CV_frame/CMakeLists.txt` 从 `INTERFACE` 改为 `STATIC`，链接 `mylib_rhi`。
**测试**: `examples/test_image_hash.cpp` 增加 GPU 路径测试。

---

## 执行顺序

```
Step 1 (RHI补齐)
    ↓
Step 2 (UI核心去GL)
    ↓
Step 3 (全局device)
    ↓
Step 4 (cmd补6法) ─── 需要各后端同时实现
    ↓
Step 5 (头文件去GL) ── 4 个 .h 文件可并行改
    ↓
Step 6 (flush_batch) ─ 依赖于 Step 4+5
    ↓
Step 7 (字形) ────── 依赖于 Step 3+5
    ↓
Step 8 (纹理) ────── 依赖于 Step 3+5
    ↓
Step 9a → 9b → 9c → 9d (CV_frame)  **✅ 已完成**
```

**可并行执行**:
- Step 1 + Step 2 无依赖关系
- Step 3 独立
- Step 7 + Step 8 无依赖关系
- Step 9a 可先做（只删 include），不必等前面完成

---

## 跨阶段注意点

### 1. CMake 新增文件

| 阶段 | 新增文件 | CMakeLists.txt |
|------|---------|---------------|
| Step 3 | `src/rhi/active_device.cpp` | `src/rhi/CMakeLists.txt` |
| Step 9d | `src/CV_frame/gpu/gpu_backend.cpp` | `src/CV_frame/CMakeLists.txt` |

### 2. `rhi.h` 入口更新

Step 3 后，`include/rhi/rhi.h` 应导出 `active_device.h`:

```cpp
#include "active_device.h"
```

### 3. 双路径兼容策略

所有修改保持一致策略：
- **有 RHI 设备时**：走 RHI 抽象路径（`command_buffer`, `texture::readback_pixels` 等）
- **无 RHI 设备时**：走 GL 遗留降级（保持现有功能不变）

这确保了改造过程中测试不中断。

---

## 验收标准

```bash
# 1. 公有头无 GL 泄漏
grep -r "#include.*GL/glew.h" include/UI/Window/backend/rhi/
# → 无输出（.cpp 可以保留）

grep -rn "GLuint" include/UI/Window/backend/rhi/
# → 无输出

grep -rn "gl[A-Z]" include/UI/Window/backend/rhi/
# → 无输出

# 2. CV_frame 公有头无后端具体头
grep -rn "gl_context.h\|dx12_" include/CV_frame/
# → 无输出

# 3. 核心抽象无 get_gl_texture_id
grep -rn "get_gl_texture_id" include/UI/Window/core/
# → 无输出

# 4. flush_batch_rhi 零裸 GL
grep -n "gl[A-Z]" src/ui_rhi/rhi_ui_renderer.cpp | grep -i "flush_batch"
# → 无输出

# 5. 编译 + 测试通过
cd build && cmake --build .
ctest --output-on-failure
# → 全部通过
```
