# RHI 渲染层审查报告

> 撰写：2026-06-15 | 范围：`rhi_ui_renderer` / `rhi_ui_context` / `rhi_ui_device` / `rhi_ui_font_impl` / `rhi_ui_texture_impl`

## 一、总览

Window UI 有两个后端实现：

| 后端 | 类型 | 状态 | 窗口管理 | 事件 |
|------|------|------|----------|------|
| **SDL2** | `sdl2_backend` | ✅ 完整 | `SDL_CreateWindow` | `SDL_PollEvent` |
| **RHI (OpenGL)** | `rhi_backend` | ⚠️ 阶段4进行中 | 仅外部窗口（空存根） | `process_events()` 为空 |

`rhi_ui_renderer` 内部维护 **两条渲染路径**：

```
ui_renderer（抽象基类）
  └── rhi_ui_renderer
         ├── 路径A：直接 OpenGL 调用（默认，稳定）
         └── 路径B：通过 rhi::device 的 RHI 抽象（4a-4c 完成，4d 未完成）
```

路径 B 在 `m_rhi_device` 非空时激活。如果 RHI 初始化失败，优雅回退到路径 A。

## 二、逐组件审查

### 2.1 `rhi_ui_renderer` — 核心渲染器

**文件**：`include/UI/Window/backend/rhi/rhi_ui_renderer.h` / `src/ui_core/rhi_ui_renderer.cpp`

#### 顶点格式
```cpp
struct rhi_ui_vertex {
    float x, y;           // 位置
    float u, v;           // UV
    uint8_t r, g, b, a;   // 逐顶点颜色
};
```

#### 图元映射

| 绘制方法 | 实现方式 | DrawCall 数 | 问题 |
|----------|----------|-------------|------|
| `draw_rect(fill)` | 1 四边形 | 1 | — |
| `draw_rect(fill+border)` | 1 填充 + 4 边框四边形 | 5 | — |
| `draw_text()` | 每字符一纹理四边形 | N 个字符 | 无图集，大量纹理切换 |
| `draw_texture()` | `add_textured_quad()` | 1 | — |
| `draw_line()` | 法线粗矩形 | 1 | — |
| `draw_circle()` | 三角扇 | 1 | — |
| `draw_rounded_rect()` | 5 矩形 + 4 角弧 | **9** | 应改用 SDF 着色器 |
| `draw_shadow()` | 5 层级 × 3 子层 | **15** | alpha 衰减绘制 |
| `draw_gradient_rect()` | 逐顶点颜色 | 1 | — |

#### 批处理机制
- `m_vertices` / `m_indices` 向量累积
- `flush_batch()` 在纹理切换或帧结束时调用
- VBO/IBO 映射 → `glDrawElements` / RHI `draw_indexed`

#### 🚨 已知缺陷

| # | 缺陷 | 严重度 | 详述 |
|---|------|--------|------|
| 1 | **`flush_batch_rhi()` 绕过 RHI 抽象** | **P0** | 通过 `dynamic_cast<gl_graphics_pipeline>` 直接调用 `glUniformMatrix4fv` / `glBindTexture`，打破后端不可知性 |
| 2 | **白图纹理 RHI 不兼容** | **P0** | `create_white_texture()` 用裸 `glGenTextures` / `glTexImage2D`，RHI 路径下不可用 |
| 3 | **混合模式在 RHI 路径下未抽象** | **P1** | `set_blend_mode()` RHI 路径下为空 |
| 4 | **裁切在 RHI 路径下未抽象** | **P1** | `push_scissor()` 用裸 `glScissor` / `glEnable(GL_SCISSOR_TEST)` |
| 5 | **无字形图集** | **P1** | 每字符独立 OpenGL 纹理 → 大量纹理切换使批处理失效 |
| 6 | **圆角矩形 9 次 drawcall** | **P2** | 可一次 SDF 着色器完成 |
| 7 | **文本缩放失真** | **P1** | stb_truetype 栅格化分辨率与目标不匹配 |
| 8 | **无文本对齐/自动换行** | **P2** | 调用者必须自行计算位置 |

### 2.2 `rhi_ui_context` — 上下文

**文件**：`include/UI/Window/backend/rhi/rhi_ui_context.h`

| 方法 | 状态 | 问题 |
|------|------|------|
| `initialize(config)` | ✅ | 创建渲染器/设备/定时器 |
| `initialize_from_native(win, ctx)` | ✅ | 外部窗口初始化 |
| `begin_frame()` | ✅ | 清除颜色 + 渲染器 begin_frame |
| `end_frame()` | ✅ | 刷新批处理 |
| `present()` | ⚠️ | 仅 `glFlush()` — 没有 `SwapBuffers` |
| `process_events()` | ❌ | 空实现 — 不处理任何输入 |
| `set_position/set_min_size/...` | ❌ | 所有窗口属性方法为空存根 |

#### 🚨 缺陷

| # | 缺陷 | 严重度 | 详述 |
|---|------|--------|------|
| 9 | **`present()` 不交换缓冲** | **P0** | `glFlush()` 不等同于 `SwapBuffers` — 多缓冲场景下不可用 |
| 10 | **窗口属性全部为空** | **P1** | set_position/set_opacity/set_borderless 等不生效 |
| 11 | **无事件处理** | **P1** | process_events() 为空 → 无法在 RHI 上下文内部处理输入 |

### 2.3 `rhi_ui_device` — 设备抽象

**文件**：`include/UI/Window/backend/rhi/rhi_ui_device.h`

| 方法 | 状态 | 问题 |
|------|------|------|
| `create_texture(w, h, fmt)` | ✅ | 返回 `rhi_ui_texture` |
| `load_texture(path)` | ✅ | 用 stb_image 加载 |
| `create_font(path, size)` | ✅ | 返回 `rhi_ui_font_impl` |
| `create_default_font(size)` | ✅ | lazy 加载 16px 默认字体 |
| `get_default_font()` | ✅ | 线程安全 |

- 设备名：`"RHI OpenGL UI Device"`
- Capabilities：支持 `texture_2d`、`font_rendering`、`image_loading`、`alpha_blending`
- 需要 `set_renderer(ui_renderer*)` 在 init 后调用以链接

### 2.4 `rhi_ui_font_impl` — 字体实现

**文件**：`include/UI/Window/backend/rhi/rhi_ui_font_impl.h`

- 基于 `stb_truetype`（不支持 .ttc 集合 / WOFF / 可变字体）
- 字形按需从 codepoint 栅格化为独立 OpenGL 纹理
- `measure_text()`：累加字形步进宽度
- `get_line_height()`：`font_size * 1.2`
- Windows 系统字体扫描：`SHGetFolderPathA(CSIDL_FONTS)`

#### 🚨 缺陷

| # | 缺陷 | 严重度 | 详述 |
|---|------|--------|------|
| 12 | **无字形图集** | **P1** | 每字形独立 GL 纹理 → 绘字时每字符切换纹理 → 批处理节流 |
| 13 | **缩放失真** | **P1** | 字形栅格化依赖于请求尺寸，缩放时无 SDF/LCD 子像素支持 |
| 14 | **无字体回退** | **P2** | 缺失字形时仅绘制 8×16 占位矩形 |

### 2.5 `rhi_ui_texture_impl` — 纹理实现

**文件**：`include/UI/Window/backend/rhi/rhi_ui_texture_impl.h`

两个纹理类：

| 类 | 用途 | 特点 |
|----|------|------|
| `rhi_ui_texture` | 直接 OpenGL 纹理 | 5个构造器（文件/像素/空白/包装/移动），RAII，支持 update_data |
| `rhi_backed_ui_texture` | RHI 抽象纹理 | 包装 `rhi::texture*`，委托 `get_native_handle()` |

#### 🚨 缺陷

| # | 缺陷 | 严重度 | 详述 |
|---|------|--------|------|
| 15 | **`rhi_backed_ui_texture::get_gl_texture_id()`** | **P2** | 从 `rhi::texture*` 强制转成 GL uint — DX12 下不可用 |

## 三、缺陷汇总

| 优先级 | 缺陷编号 | 简要 | 组件 |
|--------|---------|------|------|
| **P0** | 1 | `flush_batch_rhi()` 调裸 GL | renderer |
| **P0** | 2 | 白图纹理用裸 GL 创建 | renderer |
| **P0** | 9 | `present()` 不交换缓冲 | context |
| **P1** | 3 | 混合模式 RHI 未抽象 | renderer |
| **P1** | 4 | 裁切 RHI 未抽象 | renderer |
| **P1** | 5 | 无字形图集 | renderer/font |
| **P1** | 7 | 文本缩放失真 | font |
| **P1** | 10 | 窗口属性存根 | context |
| **P1** | 11 | 无事件处理 | context |
| **P2** | 6 | 圆角矩形 9 drawcall | renderer |
| **P2** | 8 | 无文本对齐/换行 | renderer |
| **P2** | 14 | 无字体回退 | font |
| **P2** | 15 | DX12 纹理不兼容 | texture |

**总计**：13 项已知缺陷（P0: 3, P1: 7, P2: 3）

## 四、与 SDL2 后端的关键差距

| 方面 | SDL2 | RHI | 差距 |
|------|------|-----|------|
| 窗口创建 | `SDL_CreateWindow` | 仅外部窗口 | 无法独立运行 |
| 事件轮询 | 完整（鼠标/键盘/文本/窗口事件） | 空实现 | 不能处理输入 |
| 字体渲染 | `SDL_ttf` 每字符串渲染 | stb_truetype 逐字形 | 速度劣但 GPU 友好 |
| 混色 | 系统自动 | 需要手动 GL blend | 功能等价 |
| 交换缓冲 | `SDL_RenderPresent` | `glFlush()` 非真交换 | 多缓冲不可用 |
| 后端无关性 | SDL2 固定 | 设计支持 GL + DX12 | 4d 未完成 |

## 五、与低层 RHI 的关系

```
rhi::backend_registry
  ├── opengl_backend（自动注册）
  └── directx12_backend（自动注册，#ifdef _WIN32）

ui_backend_registry
  ├── sdl2_backend（自动注册）
  └── rhi_backend（自动注册 → ui_backend_type::opengl）
```

UI 的 RHI 后端目前仅与 OpenGL 后端交互。DX12 尚未集成到 UI 层。

## 六、结论

`rhi_ui_renderer` 的架构设计合理（双路径 + 批处理 + 逐顶点颜色），但处于 **过渡未完成** 状态：

1. **P0 缺陷（3项）**：在不违反后端不可知性的前提下，RHI 路径无法完整运行
2. **P1 缺陷（7项）**：功能缺失直接影响可用性（文本、事件、窗口管理）
3. **P2 缺陷（3项）**：优化项

**当前阶段**：SDL2 后端是唯一可用的 UI 后端。RHI 后端至少需要完成 4d（命令抽象）和 4e（白图/混合）才能进入最小可用状态。

## 七、相关文件清单

- `include/UI/Window/core/ui_renderer.h` — 渲染器抽象基类
- `include/UI/Window/backend/rhi/rhi_ui_renderer.h` — RHI 渲染器声明
- `src/ui_core/rhi_ui_renderer.cpp` — RHI 渲染器实现
- `include/UI/Window/backend/rhi/rhi_ui_context.h` — RHI 上下文
- `src/ui_core/rhi_ui_context.cpp` — RHI 上下文实现
- `include/UI/Window/backend/rhi/rhi_ui_device.h` — RHI 设备
- `include/UI/Window/backend/rhi/rhi_ui_font_impl.h` — RHI 字体
- `include/UI/Window/backend/rhi/rhi_ui_texture_impl.h` — RHI 纹理
- `include/rhi/backend_registry.h` — 底层 RHI 注册中心
- `include/UI/Window/backend/rhi/rhi_backend.h` — UI RHI 后端注册
