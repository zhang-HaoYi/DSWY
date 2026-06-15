# RHI 后端渲染器整合方案 — 真正拉入 RHI 模块

> 2026-06-15 | 基于 `rhi_layer_review.md` 审查结论 + RHI 资源类型系统全量分析

## 一、核心结论

**`rhi::opengl` 后端已有所有所需功能，但 `rhi_ui_renderer` 的 RHI 路径不接入它们**。

问题不是"RHI 模块缺功能"，而是 UI 层绕过了已有的抽象：

| 已有 | 位置 | 当前 UI 层怎么做 |
|------|------|-----------------|
| `gl_shader::set_uniform_matrix4(name, mat)` | `gl_shader.h:306` | 裸 `glUniformMatrix4fv` |
| `gl_texture::bind(uint32_t unit)` | `gl_resources.h:215` | 裸 `glActiveTexture+glBindTexture` |
| `gl_command_buffer::bind_texture(unit, tex, samp)` | `gl_command.h:122` | 不用，走裸 GL |
| `gl_buffer::upload_data(data, size, offset)` | `gl_resources.h:93` | 裸 `glBufferSubData` |
| `gl_utils.h` 全套枚举转换（398行） | — | 不用，写死 GL 枚举值 |

## 二、方案总览 — 7 阶段

```
阶段 A (command_buffer 抽象补齐 6 方法, ~250行)
    │
    ├──→ 阶段 B (渲染器头去 GL, ~50行) ←──┐
    │         │                            │
    │         ├──→ 阶段 C (flush_batch_rhi 重写, ~150行)
    │         ├──→ 阶段 D (状态设置 RHI 化, ~100行)
    │         └──→ 阶段 E (字体 RHI 化, ~200行)
    │                  │
    │                  └──→ 阶段 F (字形图集, ~350行)
    │
    └──→ 阶段 G (上下文补齐, ~150行) ← 可并行
```

**总计**：~1250 行，8 个文件

---

## 三、详细设计

### 阶段 A：command_buffer 抽象补齐

**目标**：让 `rhi::command_buffer` 能表达 UI 渲染需要的全部 GPU 命令

**前提**：`rhi::opengl::gl_command_buffer` 已实现以下方法（仅限 GL 特化接口）：

| 方法 | 当前声明位置 | 要提升到哪 |
|------|-------------|-----------|
| `bind_texture(uint32_t unit, gl_texture*, gl_sampler*)` | `gl_command.h:122` | `resources.h` → 纯虚 |
| `clear_color(float r, float g, float b, float a)` | `gl_command.h:89` | `resources.h` → 纯虚 |

`gl_shader` 已有 uniform 方法但 `gl_command_buffer` 未包装：

| gl_shader 方法 | 行号 | 要在 gl_command_buffer 中新增的包装 |
|----------------|------|------------------------------------|
| `set_uniform(name, int)` | `gl_shader.h:296` | `set_push_constant(name, int value)` 或 `set_uniform_int` |
| `set_uniform_matrix4(name, mat)` | `gl_shader.h:306` | `set_uniform_matrix4f(name, mat)` |

#### A.1 修改 `rhi::command_buffer`（`include/rhi/resources.h`）

在 `command_buffer` 类末尾新增 6 个纯虚方法：

```cpp
// === UI 渲染专用（阶段 A） ===
virtual void set_uniform_matrix4f(const char* name, const float* matrix) = 0;
virtual void set_uniform_int(const char* name, int value) = 0;
virtual void bind_texture(uint32_t unit, texture* tex, sampler* samp = nullptr) = 0;
virtual void set_blend_state(bool enable,
    blend_factor src = blend_factor::src_alpha,
    blend_factor dst = blend_factor::one_minus_src_alpha) = 0;
virtual void set_blend_color(float r, float g, float b, float a) = 0;
virtual void clear_color(float r, float g, float b, float a) = 0;
```

#### A.2 实现 `gl_command_buffer` 新增方法（`include/rhi/opengl/gl_command.h`）

```cpp
void gl_command_buffer::set_uniform_matrix4f(const char* name, const float* matrix) override {
    if (m_current_pipeline) {
        auto* vs = m_current_pipeline->get_vertex_shader();
        if (vs) vs->set_uniform_matrix4(name, matrix);
    }
}

void gl_command_buffer::set_uniform_int(const char* name, int value) override {
    if (m_current_pipeline) {
        auto* vs = m_current_pipeline->get_vertex_shader();
        if (vs) vs->set_uniform(name, value);
    }
}

void gl_command_buffer::bind_texture(uint32_t unit, texture* tex, sampler* samp) override {
    auto* gl_tex = dynamic_cast<gl_texture*>(tex);
    if (gl_tex) gl_tex->bind(unit);
    if (samp) {
        auto* gl_samp = dynamic_cast<gl_sampler*>(samp);
        if (gl_samp) gl_samp->bind(unit);
    }
}

void gl_command_buffer::set_blend_state(bool enable, blend_factor src, blend_factor dst) override {
    if (enable) {
        glEnable(GL_BLEND);
        glBlendFunc(to_gl_blend_factor(src), to_gl_blend_factor(dst)); // gl_utils.h
    } else {
        glDisable(GL_BLEND);
    }
}

void gl_command_buffer::set_blend_color(float r, float g, float b, float a) override {
    glBlendColor(r, g, b, a);
}

void gl_command_buffer::clear_color(float r, float g, float b, float a) override {
    glClearColor(r, g, b, a);
    glClear(GL_COLOR_BUFFER_BIT);
}
```

**依赖**：`gl_command.h` 需要 `#include "gl_shader.h"` 和 `#include "gl_resources.h"`（可能已有）。

---

### 阶段 B：渲染器头文件去 GL 化

**目标**：`rhi_ui_renderer.h` 不再 `#include <GL/glew.h>`

#### B.1 移除头文件中的 GL 类型

```diff
- #include <GL/glew.h>
- #include <SDL_opengl.h>
+ #include "rhi/resources.h"
+ #include "rhi/device.h"
```

将所有 `GLuint` 成员替换为不透明指针或抽线类型：

```cpp
private:
    // 旧：GL 耦合
    // GLuint m_vao, m_vbo, m_ibo;
    // GLuint m_white_texture;
    // GLuint m_current_texture;
    // GLuint m_shader_program;
    
    // 新：不透明句柄（.cpp 中 cast 使用）
    void* m_gl_vao = nullptr;
    void* m_gl_vbo = nullptr;
    void* m_gl_ibo = nullptr;
    void* m_gl_program = nullptr;
    ui_texture* m_white_texture = nullptr;      // 抽象纹理
    ui_texture* m_current_texture = nullptr;    // 抽象纹理
```

`#include <GL/glew.h>` 移到 `.cpp` 文件中。

#### B.2 新增 `get_rhi_texture()` 替代 `get_gl_texture_id()`

```diff
- GLuint get_gl_texture_id(ui_texture* tex);
+ rhi::texture* get_rhi_texture(ui_texture* tex);
```

实现：
```cpp
rhi::texture* rhi_ui_renderer::get_rhi_texture(ui_texture* tex) {
    if (!tex) return nullptr;
    // 如果是 RHI 包装纹理，提取底层 rhi::texture*
    auto* backed = dynamic_cast<rhi_backed_ui_texture*>(tex);
    if (backed) return backed->get_rhi_texture();
    // 否则 nullptr（GL 纹理在 RHI 路径下不可用）
    return nullptr;
}
```

**依赖**：`rhi_backed_ui_texture` 需要暴露 `get_rhi_texture()`。当前已有 `get_native_handle()` 但返回 `void*`，需新增类型安全的访问方法。

#### B.3 `add_textured_quad()` 签名更新

```diff
- void add_textured_quad(float x, float y, float w, float h, 
-                        GLuint texture_id, const color& c,
-                        float u0, float v0, float u1, float v1);
+ void add_textured_quad(float x, float y, float w, float h, 
+                        ui_texture* texture, const color& c,
+                        float u0, float v0, float u1, float v1);
```

内部实现改为：在 `flush_batch_rhi()` 中调用 `cmd->bind_texture(0, get_rhi_texture(tex), nullptr)`，而不是把 `GLuint` 存在顶点数据里。

---

### 阶段 C：`flush_batch_rhi()` 重写

**目标**：RHI 路径零裸 GL 调用

#### C.1 `rhi_rendering_resources` 结构体补充

当前结构体：
```cpp
struct rhi_rendering_resources {
    std::unique_ptr<rhi::graphics_pipeline> pipeline;
    std::unique_ptr<rhi::pipeline_layout> pipeline_layout;
    std::unique_ptr<rhi::buffer> vertex_buffer;
    std::unique_ptr<rhi::buffer> index_buffer;
    std::unique_ptr<rhi::command_pool> cmd_pool;
    std::unique_ptr<rhi::command_buffer> cmd_buffer;
    std::unique_ptr<rhi::render_pass> render_pass;
    bool valid = false;
};
```

需要新增：
```cpp
    std::unique_ptr<rhi::framebuffer> framebuffer;  // ← 缺失
```

`initialize_rhi_resources()` 中需创建 `framebuffer`：
```cpp
auto fb = m_rhi_device->create_framebuffer(
    m_rhi_res.render_pass.get(), 
    { (uint32_t)m_width, (uint32_t)m_height }
);
```

#### C.2 重写 `flush_batch_rhi()`

当前（约 70 行裸 GL）：

```cpp
void rhi_ui_renderer::flush_batch_rhi() {
    // ... 映射 VBO/IBO ...
    
    // 裸 GL uniform 设置
    auto* gl_pipe = dynamic_cast<gl_graphics_pipeline*>(m_rhi_res.pipeline.get());
    if (gl_pipe) {
        GLuint program = gl_pipe->get_vertex_shader()->get_gl_program();
        GLint loc = glGetUniformLocation(program, "u_projection");
        if (loc >= 0) glUniformMatrix4fv(loc, 1, GL_FALSE, m_projection);
        loc = glGetUniformLocation(program, "u_texture");
        if (loc >= 0) glUniform1i(loc, 0);
    }
    
    // 裸 GL 纹理绑定
    glActiveTexture(GL_TEXTURE0);
    if (m_current_texture != 0) glBindTexture(GL_TEXTURE_2D, m_current_texture);
    else glBindTexture(GL_TEXTURE_2D, m_white_texture);
    
    // 裸 GL 绘制
    glBindVertexArray(m_vao);
    glDrawElements(...);
}
```

改为（约 40 行纯抽象）：

```cpp
void rhi_ui_renderer::flush_batch_rhi() {
    if (batch_index_count == 0) return;
    
    // 上传顶点/索引数据
    m_rhi_res.vertex_buffer->upload_data(m_vertices.data(), 
        batch_vertex_count * sizeof(rhi_ui_vertex), 0);
    m_rhi_res.index_buffer->upload_data(m_indices.data(),
        batch_index_count * sizeof(uint32_t), 0);
    
    // 通过 command_buffer 提交
    auto& cmd = *m_rhi_res.cmd_buffer;
    cmd.begin();
    cmd.begin_render_pass(*m_rhi_res.render_pass, *m_rhi_res.framebuffer);
    cmd.bind_graphics_pipeline(m_rhi_res.pipeline.get(), m_rhi_res.pipeline_layout.get());
    
    // uniform —— 经过抽象
    cmd.set_uniform_matrix4f("u_projection", m_projection);
    cmd.set_uniform_int("u_texture", 0);
    
    // 纹理绑定 —— 经过抽象
    if (m_current_texture) {
        auto* rhi_tex = get_rhi_texture(m_current_texture);
        cmd.bind_texture(0, rhi_tex, nullptr);
    }
    
    // 混合状态 —— 经过抽象
    cmd.set_blend_state(true, rhi::blend_factor::src_alpha, 
                        rhi::blend_factor::one_minus_src_alpha);
    
    // 视口 + 裁剪
    cmd.set_viewport(0, 0, (float)m_width, (float)m_height);
    
    // 绑定缓冲
    cmd.bind_vertex_buffer(0, *m_rhi_res.vertex_buffer, 0, sizeof(rhi_ui_vertex));
    cmd.bind_index_buffer(*m_rhi_res.index_buffer, 0, rhi::index_type::uint32);
    
    // 绘制
    cmd.draw_indexed(batch_index_count, 1);
    
    cmd.end_render_pass();
    cmd.end();
    cmd.submit_and_wait();
}
```

#### C.3 `rhi_vertex_buffer` / `rhi_index_buffer` 更新

当前 VBO/IBO 是 GL 原生的。RHI 路径下使用 `m_rhi_res.vertex_buffer` / `m_rhi_res.index_buffer`（已有），映射方式改为 RHI 的 `upload_data`。

```cpp
// RHI 路径下代替 glMapBuffer
m_rhi_res.vertex_buffer->upload_data(m_vertices.data(), 
    m_vertices.size() * sizeof(rhi_ui_vertex), 0);
```

---

### 阶段 D：渲染状态设置 RHI 化

#### D.1 `begin_frame()` 状态设置

当前：
```cpp
void rhi_ui_renderer::begin_frame() {
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    // ...
}
```

RHI 路径下这些状态已编码在 `graphics_pipeline_create_info` 的 `rasterization_state` 和 `depth_stencil_state` 中，创建管线时已设置好，不需要在 `begin_frame()` 中重复设置。

但为了兼容双路径：
```cpp
void rhi_ui_renderer::begin_frame() {
    if (m_rhi_res.valid) {
        // RHI 路径：管线创建时已设置状态，不需要重复
        m_rhi_res.cmd_buffer->begin();
        m_rhi_res.cmd_buffer->begin_render_pass(*m_rhi_res.render_pass, *m_rhi_res.framebuffer);
    } else {
        // GL 降级路径
        glDisable(GL_DEPTH_TEST);
        // ...
    }
}
```

#### D.2 `clear()` RHI 化

当前：
```cpp
void rhi_ui_renderer::clear(const color& c) {
    if (m_rhi_res.valid) {
        m_rhi_res.cmd_buffer->clear_color(c.r/255.f, c.g/255.f, c.b/255.f, c.a/255.f);
    } else {
        glClearColor(...);
        glClear(GL_COLOR_BUFFER_BIT);
    }
}
```

#### D.3 `set_blend_mode()` RHI 化

当前：
```cpp
void rhi_ui_renderer::set_blend_mode(blend_mode mode) {
    if (m_rhi_res.valid) {
        switch (mode) {
        case blend_mode::alpha_blend:
            m_rhi_res.cmd_buffer->set_blend_state(true,
                rhi::blend_factor::src_alpha,
                rhi::blend_factor::one_minus_src_alpha);
            break;
        case blend_mode::additive:
            m_rhi_res.cmd_buffer->set_blend_state(true,
                rhi::blend_factor::src_alpha,
                rhi::blend_factor::one);
            break;
        case blend_mode::none:
            m_rhi_res.cmd_buffer->set_blend_state(false);
            break;
        }
    } else {
        // GL 降级 ...
    }
}
```

#### D.4 `push_scissor()` / `apply_scissor()` RHI 化

当前：
```cpp
void rhi_ui_renderer::apply_scissor(const rect& r) {
    if (m_rhi_res.valid) {
        m_rhi_res.cmd_buffer->set_scissor(r.x, m_height - r.y - r.height, r.width, r.height);
    } else {
        glEnable(GL_SCISSOR_TEST);
        glScissor(...);
    }
}
```

---

### 阶段 E：字体纹理 RHI 化

**目标**：`rhi_ui_font_impl::rasterize_glyph()` 在 RHI 路径下用 `rhi::device::create_texture()` + `upload_data()`

**前提**：`rhi_ui_font_impl` 需要能访问 `rhi::device*`。

#### E.1 让 `rhi_ui_device` 暴露 RHI device

```cpp
// include/UI/Window/backend/rhi/rhi_ui_device.h
class rhi_ui_device : public ui_device {
public:
    rhi::device* get_rhi_device() const { return m_rhi_device; }
    void set_rhi_device(rhi::device* dev) { m_rhi_device = dev; }
private:
    rhi::device* m_rhi_device = nullptr;
};
```

#### E.2 在 `rhi_ui_device::create_font()` 中传递 RHI device

```cpp
std::unique_ptr<ui_font> rhi_ui_device::create_font(const std::string& path, int size) {
    auto font = std::make_unique<rhi_ui_font_impl>(path, size);
    font->set_rhi_device(m_rhi_device);  // 新增
    return font;
}
```

#### E.3 修改 `rasterize_glyph()`

当前：
```cpp
void rhi_ui_font_impl::rasterize_glyph(uint32_t cp, glyph_data& gd) {
    // ... stb_truetype 栅格化 ...
    glGenTextures(1, &gd.texture_id);
    glBindTexture(GL_TEXTURE_2D, gd.texture_id);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RED, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, bitmap);
}
```

改为：
```cpp
void rhi_ui_font_impl::rasterize_glyph(uint32_t cp, glyph_data& gd) {
    // ... stb_truetype 栅格化（不变） ...
    
    if (m_rhi_device) {
        // RHI 路径
        auto rhi_tex = m_rhi_device->create_texture(
            rhi::texture_type::texture_2d,
            rhi::texture_format::r8_unorm,
            { (uint32_t)w, (uint32_t)h, 1 },
            1, 1,
            rhi::texture_usage::sampled | rhi::texture_usage::transfer_dst
        );
        rhi_tex->upload_data(bitmap);
        gd.texture_id = 0;  // 不再用 GL 纹理 ID
        // gd 需要能持有 rhi::texture*
        gd.rhi_texture = std::move(rhi_tex);
    } else {
        // GL 降级路径（保留）
        glGenTextures(1, &gd.texture_id);
        // ...
    }
}
```

**注意**：`glyph_data` 结构体需要扩展以持有 `std::unique_ptr<rhi::texture>`。且 `draw_text()` 中获取字形纹理的方式也需要改为优先用 RHI texture。

---

### 阶段 F：字形图集

**目标**：消除每字符独立纹理，用单张图集 + UV 坐标替代

#### F.1 新文件：`rhi_ui_font_atlas.h`

```cpp
// include/UI/Window/backend/rhi/rhi_ui_font_atlas.h
class rhi_ui_font_atlas {
public:
    rhi_ui_font_atlas(rhi::device* dev, int size = 1024);
    ~rhi_ui_font_atlas();
    
    // 获取或栅格化字形，返回 UV 坐标
    struct glyph_uv {
        float u0, v0, u1, v1;
        int advance_x, bearing_x, bearing_y, width, height;
    };
    const glyph_uv* get_or_create(codepoint cp, ui_font* font);
    
    // 获取图集纹理用于绑定
    rhi::texture* get_atlas_texture() const { return m_atlas.get(); }
    
private:
    struct slot { int x, y, w, h; };
    
    int m_size;                         // 图集尺寸
    int m_cursor_x = 0, m_cursor_y = 0;
    int m_row_height = 0;
    rhi::device* m_rhi_device;
    std::unique_ptr<rhi::texture> m_atlas;
    std::unordered_map<uint64_t, glyph_uv> m_cache;  // font_id<<32|cp → uv
    std::vector<uint8_t> m_pixels;      // CPU 端缓冲
};
```

核心算法：**行打包**（row packing）

```
初始：m_cursor_x = 0, m_cursor_y = 0, m_row_height = 0

放入字形 (32x48)：
  if m_cursor_x + 32 > m_size:   // 换行
    m_cursor_x = 0
    m_cursor_y += m_row_height
    m_row_height = 0
  slot = { m_cursor_x, m_cursor_y, 32, 48 }
  m_cursor_x += 32 + 1          // +1 间隙防止 bleeding
  m_row_height = max(m_row_height, 48)
```

`flush()` 时调用 `m_atlas->upload_data(m_pixels.data())` 整张上传。

#### F.2 修改 `draw_text()` 使用图集

当前（逐字符独立纹理）：
```cpp
for (auto cp : text) {
    auto& gd = font->get_glyph(cp);
    bind_texture(gd.texture_id);          // 切换纹理！
    draw_quad(...);                       // 1 drawcall
}
```

改为（图集）：
```cpp
auto* atlas = get_or_create_atlas(font);
bind_texture(atlas->get_atlas_texture()); // 只绑一次
for (auto cp : text) {
    auto* uv = atlas->get_or_create(cp, font);
    draw_quad_with_uv(..., uv);           // N 个 quad 一次 flush
}
// flush_batch() — 一次提交所有字符
```

---

### 阶段 G：`rhi_ui_context` 补齐

**目标**：窗口属性不再为空存根

#### G.1 获取原生窗口句柄

`rhi_ui_context` 在 `initialize_from_native()` 中已接收 `void* window` 和 `void* context`。需要将其保存并用于后续窗口操作：

```cpp
class rhi_ui_context : public ui_context {
    void* m_native_window = nullptr;
    void* m_native_context = nullptr;
    bool m_owns_context = false;
};
```

#### G.2 窗口属性补齐

```cpp
void set_position(int x, int y) override {
#ifdef SDL_SUPPORT
    if (m_native_window) 
        SDL_SetWindowPosition((SDL_Window*)m_native_window, x, y);
#endif
#ifdef GLFW_SUPPORT
    if (m_native_window)
        glfwSetWindowPos((GLFWwindow*)m_native_window, x, y);
#endif
}
```

同理：`set_borderless()` → `SDL_SetWindowBordered()` / `glfwSetWindowAttrib()`；`set_fullscreen()` → `SDL_SetWindowFullscreen()` / `glfwSetWindowMonitor()`。

#### G.3 事件处理

```cpp
void process_events() override {
#ifdef SDL_SUPPORT
    if (m_native_window && m_owns_context) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            // 转换成 ui_event 并 dispatch
            dispatch_event(convert_sdl_event(e));
        }
    }
#endif
}
```

#### G.4 `present()` 真 SwapBuffers

```cpp
void present() override {
    if (m_rhi_device && m_rhi_res.valid) {
        // RHI 路径
        m_rhi_res.cmd_buffer->end();
        m_rhi_res.cmd_buffer->submit_and_wait();
        // 交换缓冲由 swapchain 管理
    } else {
#ifdef SDL_SUPPORT
        SDL_GL_SwapWindow((SDL_Window*)m_native_window);
#else
        glFlush();
#endif
    }
}
```

---

## 四、依赖关系与执行顺序

```
阶段 A (command_buffer 补齐) ─── 无外部依赖，可最先做
     │
     ├──→ 阶段 B (渲染器头去 GL)
     │         │
     │         ├──→ 阶段 C (flush 重写)  ← 依赖 A、B
     │         └──→ 阶段 D (状态 RHI 化) ← 依赖 A、B
     │
阶段 G (上下文补齐) ─────────── 无依赖，可并行于 B/C/D
     │
阶段 E (字体 RHI 化) ────────── 依赖 B（需要 device 引用）
     │
     └──→ 阶段 F (字形图集)     ← 依赖 E
```

### 建议顺序

| 顺序 | 阶段 | 文件 | 行数 | 独立可测？ |
|------|------|------|------|-----------|
| 1 | A | `resources.h`, `gl_command.h` | 250 | 是（不涉及 UI 层） |
| 2 | G | `rhi_ui_context.h/cpp` | 150 | 是（独立功能） |
| 3 | B | `rhi_ui_renderer.h` | 50 | 否（需要 C/D/E 才能验证） |
| 4 | D | `rhi_ui_renderer.cpp` | 100 | 否（需要 B） |
| 5 | C | `rhi_ui_renderer.cpp` | 150 | 否（需要 B+D） |
| 6 | E | `rhi_ui_font_impl.h` | 200 | 是（可独立编译） |
| 7 | F | `rhi_ui_font_atlas.h/cpp` | 350 | 否（需要 E） |

**建议每周交付顺序**：

```
第1天：阶段 A（command_buffer 6 方法 → 影响 RHI 层，需跨层审批）
第2天：阶段 G（上下文补齐，纯 UI 层改动，无风险）
第3天：阶段 B + D（渲染器解耦 + 状态 RHI 化）
第4天：阶段 C（flush 重写，核心改动，需要 A+B+D 都完成）
第5天：阶段 E（字体 RHI 化）
第6天：阶段 F（字形图集，性能优化）
```

---

## 五、验收标准

完成前 5 个阶段（A+B+C+D+E）后：

| # | 检查项 | 验证方式 |
|---|--------|----------|
| 1 | `rhi_ui_renderer.h` 无 `#include <GL/glew.h>` | grep 头文件 |
| 2 | `flush_batch_rhi()` 零裸 GL 调用 | grep `gl.*\(` |
| 3 | `get_gl_texture_id()` 被删除 | 编译确认 |
| 4 | `set_blend_mode()` 在 RHI 路径下调用 `cmd_buffer->set_blend_state()` | 代码审查 |
| 5 | `push_scissor()` 在 RHI 路径下调用 `cmd_buffer->set_scissor()` | 代码审查 |
| 6 | `clear()` 在 RHI 路径下调用 `cmd_buffer->clear_color()` | 代码审查 |
| 7 | 字形纹理通过 `rhi::device::create_texture()` 创建 | 代码审查 |
| 8 | SDL2 后端回归测试通过 | `test_window_ui` Phase A 80/80 |
| 9 | RHI 后端能启动不崩溃 | `test_window_ui` Phase C |

## 六、风险与注意事项

1. **阶段 A 影响 RHI 底层**：`resources.h` 新增 6 个纯虚方法，所有 `command_buffer` 实现（包括 `gl_command_buffer` 和未来 `dx12_command_buffer`）都必须实现它们。需要 RHI 层审批。

2. **`rhi_rendering_resources` 缺少 `framebuffer`**：当前结构体有 `render_pass` 但没有 `framebuffer`。`begin_render_pass()` 必须同时传入两者。需要新增成员并在 `initialize_rhi_resources()` 中创建。

3. **双路径模式**：所有改动必须保持 "RHI 路径活跃时走 RHI，否则降级到 GL" 的双路径模式。任何阶段都不能破坏 SDL2 后端的正常运行。

4. **字形帧间追踪**：`rhi_ui_font_impl::glyph_data` 结构体需要扩展。当前只有 `GLuint texture_id`，需要同时持有 `std::unique_ptr<rhi::texture>` 才能兼容 RHI 路径。这涉及内存储存和生命周期管理。

5. **图集失效**：当 fontSize 变化时，图集中的字形尺寸会变，需要重建图集。需要考虑 `font_size` 作为 cache key 的一部分。

---

## 七、涉及文件全清单

| 文件 | 阶段 | 改动类型 | 行数 |
|------|------|----------|------|
| `include/rhi/resources.h` | A | 新增 6 个纯虚方法 | +20 |
| `include/rhi/opengl/gl_command.h` | A | 新增 6 个实现 | +60 |
| `include/UI/Window/backend/rhi/rhi_ui_renderer.h` | B | 去 GL 化，类型替换 | -15 |
| `src/ui_rhi/rhi_ui_renderer.cpp` | C+D | flush/状态重写 | +250/-200 |
| `include/UI/Window/backend/rhi/rhi_ui_device.h` | E | 暴露 `get_rhi_device()` | +5 |
| `include/UI/Window/backend/rhi/rhi_ui_texture_impl.h` | C | 新增 `get_rhi_texture()` | +5 |
| `include/UI/Window/backend/rhi/rhi_ui_font_impl.h` | E | 字形纹理 RHI 化 | +80 |
| `include/UI/Window/backend/rhi/rhi_ui_font_atlas.h` | F | 新文件 | +100 |
| `src/ui_rhi/rhi_ui_font_atlas.cpp` | F | 新文件 | +250 |
| `src/ui_rhi/rhi_ui_context.cpp` | G | 窗口属性补齐 | +150 |
| `include/UI/Window/backend/rhi/rhi_ui_context.h` | G | 保存原生窗口句柄 | +5 |

**总计**：~925 行修改 + 350 行新文件 = **~1275 行**

---

## 八、与旧方案的区别

原 4 阶段方案（4d→4e→4f→4g）被此 7 阶段方案替代的理由：

| 旧方案问题 | 新方案改进 |
|-----------|-----------|
| 抽象层为 "临时扩展"，没有 RHI 类型系统分析 | 基于完整 RHI 类型系统审计（`gl_shader::set_uniform` 等已有功能） |
| `flush_batch_rhi` 重写方案模糊 | 给出完整替换代码，含 `framebuffer` 缺失发现 |
| 字体 RHI 化方案不详细 | 给出 `get_rhi_texture()` 替代链 + 图集实现 |
| 无验收标准 | 9 项可验证验收标准 |
| 未发现命令提交中的 `rhi_rendering_resources` 缺失 | 识别并修复 `framebuffer` 缺失 |
