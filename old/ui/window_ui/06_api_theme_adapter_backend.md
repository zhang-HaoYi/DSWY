# Window UI 模块：主题、窗口适配器、后端实现文档

## 1. 主题系统（theme_manager）

**文件**：`theme.h`

### 设计目标

主题系统为 Window UI 提供统一的颜色和样式管理，支持运行时切换、明暗交替、多主题共存。遵循**主题分离**设计模式（MVC理念），控件颜色语义化，不直接依赖具体颜色值。

### 设计语言令牌体系

Window UI 采用双品牌设计语言（Fluent / Material），基于 **Material Design 3** 的语义化颜色令牌体系，支持深浅主题切换。

#### 调色板 (theme_palette) — 20 个颜色令牌

```text
├── primary                   # 主色（强调色）：#0078D4 Fluent / #6200EE Material
├── on_primary                # 主色上文字（一般为 white）
├── primary_container         # 主色容器浅色变体
├── on_primary_container
├── secondary                 # 次要色
├── on_secondary
├── secondary_container
├── on_secondary_container
├── background                # 窗口背景色
├── on_background             # 背景上文字
├── surface                   # 面板/卡片表面色
├── on_surface                # 表面上文字
├── surface_variant           # 表面变体（hover行/次要面板）
├── on_surface_variant
├── outline                   # 边框/分隔线
├── outline_variant           # 更淡边框
├── error                     # 错误色（#D32F2F Fluent / #B3261E Material）
├── on_error                  # 错误上文字
├── shadow                    # 阴影基色（带 alpha）
└── scrim                     # 遮罩层（带 alpha）
```

#### 排版 (theme_typography)

```text
├── headline_size = 20, headline_weight = 700 (Bold)
├── subtitle_size = 16, subtitle_weight = 600 (SemiBold)
├── body_size = 14, body_weight = 400 (Regular)
├── caption_size = 12, caption_weight = 400
└── button_size = 14, button_weight = 500 (Medium)
```

#### 度量 (theme_metrics)

```text
├── spacing_unit = 4            # 基础网格 4px
├── border_radius_sm = 4       # 小圆角 (Fluent: 2 / Material: 4)
├── border_radius_md = 8       # 中圆角
├── border_radius_lg = 12      # 大圆角
├── elevation_offset[6]        # Material 式阴影偏移量 {0,1,2,3,4,6}px
└── elevation_opacity[6]       # 各层级 alpha {0, 0.12, 0.16, 0.20, 0.24, 0.28}
```

### theme_manager API

```cpp
class theme_manager {
public:
    static theme_manager& get();
    
    // 初始化（有 early-return 保护，多次调用安全） ← P0 修复
    void init();
    
    // 主题注册
    void register_theme(const std::string& name, const theme& t);
    
    // 主题激活
    bool set_active(const std::string& name);
    const theme& active() const;
    const theme_palette& palette() const;          // 快捷: active().palette
    const theme_typography& typography() const;     // 快捷: active().typography
    const theme_metrics& metrics() const;           // 快捷: active().metrics
    
    // 明暗切换（同品牌内）
    void toggle_light_dark();
    bool is_dark() const;
    
    // 快捷品牌设置
    bool set_fluent_light();
    bool set_fluent_dark();
    bool set_material_light();
    bool set_material_dark();
    
    // 回调监听
    int on_changed(std::function<void()> fn);      // 返回 cookie
    void off_changed(int cookie);
    
    // 窗口主题同步
    const window_theme& active_window_theme();
    void set_window_theme(const window_theme& wt);
};
```

### 主题使用示例

```cpp
// 初始化（注册内置 Fluent Light/Dark + Material Light/Dark）
auto& tm = theme_manager::get();
tm.init();  // 安全初始化（多次调用 safe）
             // 内部调用 set_active("Fluent Light") → 初始化 m_window_theme

// 切换主题
tm.set_active("Fluent Light");       // 全局激活 Fluent 亮色
tm.set_active("Material Dark");      // 全局激活 Material 暗色

// 在同品牌内切换明暗
tm.toggle_light_dark();              // Fluent Light ↔ Fluent Dark

// 快捷品牌设置
tm.set_fluent_light();               // 等价 set_active("Fluent Light")
tm.set_material_dark();

// 控件内使用
void my_control::render(ui_renderer* r) {
    auto& pal = theme_manager::get().palette();
    r->draw_rect(pos_, size_, pal.background);
}
```

### 主题继承规则（⚠ 重要）

内置主题采用**继承派生**模式：`fluent_light()` 从 `fluent_dark()` 派生，未显式覆盖的字段继承暗色值。

```cpp
// fluent_light() 内部实现
window_theme window_theme_manager::fluent_light() {
    auto t = fluent_dark();     // ← 先复制暗色主题所有字段
    t.titlebar.background = color::from_hex(0xF3F3F3);  // 覆盖
    t.titlebar.text_color = color::from_hex(0x1B1B1B);  // 覆盖
    t.titlebar.close_text = color::from_hex(0x1B1B1B);  // ⚠ 必须显式覆盖！
    // ... 其他字段继承 dark 的值
    return t;
}
```

> **必须显式覆盖的字段**：
> - `close_text`：暗色主题默认白色 `0xFFFFFF`，在浅色背景上几乎不可见
> - `close_hover` / `close_pressed`：如果需要不同的悬停/按下颜色
> - 任何与明暗语义相关的颜色字段

### 初始化流程

```
theme_manager::init()
  ├─ 注册 4 个内置主题（Fluent Light/Dark, Material Light/Dark）
  └─ 调用 set_active("Fluent Light")  ← 关键：初始化 m_window_theme
       └─ m_window_theme = window_theme_manager::fluent_light()

window_manager::create_window(cfg)
  ├─ 创建 sdl2::window（原生 SDL 窗口 + 渲染器）
  ├─ 创建 sdl2_window_adapter（复用 sdl2::window 的渲染器）
  ├─ 创建 window_context（绑定 adapter + scene）
  └─ if (cfg.custom_titlebar)
       ├─ theme_manager::get().init()     // 懒初始化保护
       ├─ tm.active_window_theme()        // 获取当前窗口主题
       └─ ctx.get_scene().init_titlebar(wtheme, cfg.title, &ctx)

scene.on_enter()
  └─ state_ = scene_state::active         // 必须！否则 render() 跳过
```

### 内置主题

| 主题 | 配色 | 明暗 |
|------|------|------|
| Fluent | Windows 11 Fluent Design | 明暗 |
| Material | Google Material Design | 明暗 |
| Catppuccin | Catppuccin Mocha | 暗色 |
| Solarized | Solarized Dark/Light | 明暗 |

## 2. 窗口适配器（Window Adapter）

**文件**：`adapter/ui_window_adapter.h`

### CRTP 基类

```cpp
template<typename T>
class ui_window_adapter_base : public ui_window_adapter {
public:
    // 窗口属性
    void set_title(const std::string& title) override;
    void set_borderless(bool borderless) override;
    bool is_borderless() const override;
    vec2 window_size() const override;
    void set_minimum_size(vec2 size) override;
    
    // 事件处理（P3-2：用户 event_converter）
    std::optional<ui_event> convert_event(const void* platform_event) override;
    window_id extract_window_id(const void* platform_event) override;
    bool is_quit(const void* platform_event) override;
};
```

### SDL2 适配器

```cpp
class sdl2_window_adapter : public ui_window_adapter_base<sdl2_window_adapter> {
public:
    // 构造：需要已创建的 sdl2::window*，可接管所有权
    sdl2_window_adapter(sdl2::window* window, bool owns_window = false);
    ~sdl2_window_adapter() override;

    // 初始化（由 create_window / 用户手动调用）
    bool initialize(const ui_window_adapter_config& cfg = {}) override;

    SDL_Window* native_window();
    const SDL_Window* native_window() const;
};
```

### DX12 适配器

```cpp
class dx12_window_adapter : public ui_window_adapter_base<dx12_window_adapter> {
public:
    dx12_window_adapter(const std::string& title, vec2 size);
    ~dx12_window_adapter();
    
    // DX12 原生资源
    ID3D12Device* device() { return device_.Get(); }
    ID3D12CommandQueue* command_queue() { return queue_.Get(); }
};
```

## 3. 后端实现

### SDL2 后端

**后端内容**（8个头文件）：`backend_registry.h` → `sdl2_backend.h / sdl2_device.h / sdl2_context.h / sdl2_renderer.h / sdl2_font.h / sdl2_texture.h / sdl2_event_converter.h`

**sdl2_backend**：
- 注册 SDL2 后端到 `ui_backend_registry`
- 初始化 `SDL_Init()`, `TTF_Init()`
- 编码转换（UTF-8 到系统编码）

**sdl2_device**：
- 纹理创建：`SDL_CreateTexture()` → `unique_ptr<sdl2_texture>`
- 字体创建：`TTF_OpenFont()` → `unique_ptr<sdl2_font>`
- 资源销毁：递减引用计数 + `m_on_destroy` 回调

**sdl2_renderer**：
- `draw_rect`: `SDL_RenderFillRect()`
- `draw_line`: `SDL_RenderDrawLine()`（单像素）或多条平行细线模拟粗线（`width > 1`）
- `draw_rounded_rect`: 使用 SDL2 渲染到纹理模拟圆角
- `draw_text`: 使用 `TTF_RenderUTF8_Blended()` 渲染文本到纹理

> **⚠ `draw_line` 粗线实现**：SDL2 没有原生粗线 API，`width > 1` 时使用多条平行细线模拟。每条平行线偏移 `(nx * i, ny * i)` 其中 `(nx, ny)` 为单位法向量。**已修复旧实现中 `SDL_RenderFillRect(nullptr)` 填充整个渲染目标的 bug**。

**sdl2_context**：
- 窗口创建与销毁
- 窗口属性（标题、大小、无边框）
- `minimize()` → `SDL_MinimizeWindow()` 最小化到任务栏
- 帧缓冲区交换

**sdl2_event_converter（P3-2 新增）**：
- `SDL_EventType` → `ui_event_type` 映射
- 鼠标按键/位置/滚轮转换
- 键盘按键/修饰键转换
- 窗口事件（resize/close/focus）转换
- 多窗口 ID 正确提取和路由

**sdl2_font**：
- 字体度量获取：`TTF_FontHeight()`, `TTF_GlyphMetrics()`
- 文本渲染：`TTF_RenderUTF8_Blended()`
- 缓存管理：`sdl2_font_cache` 单例（P1 修复：显式 `clear()`）

### RHI 后端

**后端内容**（5个头文件）：`rhi_backend.h / rhi_ui_device.h / rhi_ui_renderer.h / rhi_ui_context.h / rhi_ui_texture_impl.h / rhi_ui_font_impl.h`

**rhi_ui_renderer**（OpenGL实现）：
- 批处理渲染：顶点缓冲（VBO）批量四边形
- `draw_rounded_rect`：片元着色器实现 SDF 圆角矩形（2D SDF，基于片段着色器的 signed distance field）
- 文本渲染：纹理图集 (bitmap glyph cache) → 四边形批处理
- 裁剪：`glScissor` / `glEnable(GL_SCISSOR_TEST)`

> **⚠ `draw_text` 基线定位约定（2026-09-12 修复）**：标准与 SDF 两条路径均按 `y = p.y + font->get_ascent()` 定位——参数 `p` 为文本**顶部**坐标，绘制基线 = `p.y + ascent`。stbtt 的 `glyph.y_offset` 为基线相对偏移（负值 = 基线上方）。此前实现未加 ascent，导致文本整体上飘约一个 ascent。

**rhi_ui_context**（窗口上下文，2026-09-12 更新）：
- `set_size`：由头文件内联改为 cpp 实现（`src/ui_rhi/rhi_ui_context.cpp`）。存在外部 SDL 窗口时**同步调用 `SDL_SetWindowSize`** 同步 OS 窗口尺寸；尺寸实际变化时回投 `SDL_WINDOWEVENT_RESIZED`，经 window_manager 路由 → `window_context::on_resize` → 场景重排，**与 SDL2 后端行为对齐**（此前自绘标题栏边缘拖拽缩放只更新投影矩阵、OS 窗口不动）

**已知问题**：
- 文本渲染在高 DPI 窗口部分缩放失真（有临时修复方案 SDF / bitmap 缩放混合）
- RHI Phase 4d 命令抽象未完成
- RHI 文本对齐/自动换行待实现
- 主题动画代码已恢复（动画引擎与主题系统兼容性已验证）

### 后端注册中心

```cpp
// backend_registry.h

// 注册所有可用后端（自动检测编译时的后端支持）
void register_all_backends();

// 按名注册
template<typename Backend>
void register_backend(const std::string& name);

// 创建上下文
std::unique_ptr<ui_context> create_context(const std::string& name,
                                            const std::string& title,
                                            vec2 size);
```

**示例**：

```cpp
// 初始化
register_all_backends();

// 创建 SDL2 窗口
auto ctx = create_context("SDL2", "Window", {1280, 720});

// 创建 RHI 窗口
auto ctx = create_context("RHI", "Window", {1280, 720});
```

### render_backend 分发与平台适配器工厂钩子（2026-09-12 新增）

`window_manager::create_window` 按 `ui_config.render_backend` 分发创建平台适配器：SDL2 为内置缺省路径，opengl/directx12 等由各后端模块注册工厂后启用，解耦 ui_core 与 GLEW/HLSL 实现。

**配置字段**：

```cpp
// core/ui_types.h —— ui_config 新增字段（make_ui_config 直映）
ui_backend_type render_backend = ui_backend_type::sdl2;

// declarative/frameless_window.h —— frameless_spec 新增字段（直映 ui_config.render_backend）
ui::ui_backend_type render_backend = ui::ui_backend_type::sdl2;
```

**工厂钩子 API**（`window_manager`）：

```cpp
// 工厂签名：platform_window 为 sdl2::window*（create_window 内创建，所有权随 owns_window 转移）
using platform_adapter_factory =
    std::function<std::unique_ptr<ui_window_adapter>(void* platform_window, bool owns_window)>;

// 注册/查询（解耦 ui_core 与 GL/DX 后端实现）
void window_manager::set_platform_adapter_factory(ui_backend_type type, platform_adapter_factory factory);
bool window_manager::has_platform_adapter_factory(ui_backend_type type) const;
```

**分发与回退行为**：

1. `render_backend == sdl2`（缺省）：走内置 SDL2 路径，与历史版本行为一致
2. 其他后端（如 opengl）：若已注册工厂则调用工厂创建适配器——`mylib_ui_rhi` 通过静态注册器（`src/ui_rhi/rhi_backend_register.cpp`）注册 opengl → `create_opengl_adapter`
3. **未注册时告警并回退 SDL2**（例如未链接对应后端模块时），不会创建失败

**用法示例**（frameless_spec + 命令行 `--gl`，见 examples/大庚剑阵）：

```cpp
ui::declarative::frameless_spec spec;
// 命令行 --gl / --opengl 切 GL 后端
for (int i = 1; i < argc; ++i) {
    if (std::string(argv[i]) == "--gl" || std::string(argv[i]) == "--opengl") {
        spec.render_backend = ui_backend_type::opengl;  // 直映 ui_config，create_window 分发到 GL 适配器
        spec.title += " [OpenGL]";
    }
}
```

> **注意**：非 SDL2 后端依赖对应模块链接——GL 需 `mylib_ui_rhi` 且 CMake 中以 `WHOLE_ARCHIVE` 链接，否则静态注册器对象被链接器裁剪、工厂未注册而回退 SDL2。画布渲染走 `ui_device`/`ui_texture`/`ui_renderer` 抽象，本就后端无关，切换仅影响窗口适配器。

## 4. 剪贴板（Clipboard）

**文件**：`control/clipboard.h`

### 设计变更（P1 修复 → v4.0）

```cpp
class clipboard {
public:
    // 复制文本（Unicode 安全）
    static void copy(const std::string& text);
    
    // 特殊粘贴（通过临时文件 + popen，消除 Shell 注入风险）← P0 修复
    static void paste_special(const std::string& text);
    
    // 获取剪贴板文本
    static std::string get_text();
    
    // 检查是否有文本
    static bool has_text();
    
    // 清理临时文件
    static void cleanup();
};
```

**安全修复**：
- `copy()`：`CF_UNICODETEXT`（替代 `CF_TEXT`），完整 Unicode 支持
- `paste_special()`：使用 `popen()` 安全管道写入临时文件（替代 `system()` 调用，消除 Shell 注入风险）
- `has_text()`：检查是否为 `CF_UNICODETEXT` 格式
- Linux：使用 `xclip` 实现，安全性通过 `popen()` 确保

## 5. 文件对话框（file_dialog）

**文件**：`control/file_dialog.h`

```cpp
struct file_dialog {
    // 打开文件
    static std::optional<std::string> open_file(
        const std::string& title,
        const std::vector<std::pair<std::string, std::string>>& filters
    );
    
    // 保存文件
    static std::optional<std::string> save_file(
        const std::string& title,
        const std::string& default_name,
        const std::vector<std::pair<std::string, std::string>>& filters
    );
    
    // 选择目录
    static std::optional<std::string> open_directory(
        const std::string& title
    );
};
```

**平台实现**：
- Windows：COM + IFileDialog（原生对话框）
- Linux：zenity（GTK 对话框）
- macOS：NSOpenPanel/NSSavePanel（原生对话框）

## 6. 引用计数机制（P2 修复）

设备资源引用计数，确保资源正确释放：

```cpp
// sdl2_device 内部
class sdl2_device : public ui_device {
    size_t m_texture_count{0};  // 当前活跃纹理数
    size_t m_font_count{0};     // 当前活跃字体数
    
    // m_on_destroy 回调
    // 纹理/字体析构时 → 递减对应计数
};
```

**释放时序**（shutdown_all）：
1. 释放所有 `shared_ptr<ui_texture>`（引用计数归零，析构回调递减 m_texture_count）
2. 释放所有 `shared_ptr<ui_font>`（引用计数归零，析构回调递减 m_font_count）
3. `font_manager::instance().clear()`（清理字体注册表）
4. `sdl2_font_cache::instance().clear()`（清理字体缓存）
5. `TTF_Quit()`, `SDL_Quit()`（安全退出）

---

**下一节**：[高级使用指南](07_advanced_guides.md)（Mock 测试、Event Converter 自定义、焦点导航集成）。
