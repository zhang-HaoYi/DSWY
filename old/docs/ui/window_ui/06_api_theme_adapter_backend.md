# Window UI 模块：主题、窗口适配器、后端实现文档

## 1. 主题系统（theme_manager）

**文件**：`theme.h`

### 设计目标

主题系统为 Window UI 提供统一的颜色和样式管理，支持运行时切换、明暗交替、多主题共存。遵循**主题分离**设计模式（MVC理念），控件颜色语义化，不直接依赖具体颜色值。

### 颜色令牌

```text
调色板 (theme_palette)：
├── background          # 窗口背景
├── surface             # 控件表面
├── surface_variant     # 控件表面（变体）
├── primary             # 主色（强调色）
├── primary_variant     # 主色变体
├── secondary           # 次要色
├── secondary_variant   # 次要色变体
├── text                # 文本色
├── text_variant        # 文本色（变体）
├── border              # 边框色
├── border_focused      # 焦点边框色
├── error               # 错误色
├── success             # 成功色
├── warning             # 警告色
├── info                # 信息色
├── hover               # 悬停覆盖色
├── pressed             # 按下覆盖色
├── disabled            # 禁用色（灰）
├── shadow              # 阴影色
├── scrollbar           # 滚动条色
└── scrollbar_hover     # 滚动条悬停色
```

### theme_manager API

```cpp
class theme_manager {
public:
    static theme_manager& get();
    
    // 初始化（有 early-return 保护，多次调用安全） ← P0 修复
    void init();
    
    // 主题管理
    void register_theme(const std::string& name, const theme_palette& pal);
    bool set_active(const std::string& name, window_id target = invalid_window_id);
    const theme_palette* get_active(window_id id = invalid_window_id) const;
    
    // 明暗切换 ← v3.4 新增
    void toggle_light_dark();
    bool is_dark() const;
    
    // 主题列表
    std::vector<std::string> available_themes() const;
    
    // 窗口主题同步
    // set_active() 自动调用 set_window_theme() 同步窗口主题
};
```

### 主题使用示例

```cpp
// 注册主题
auto& tm = theme_manager::get();
tm.init();  // 安全初始化（多次调用 safe）
tm.register_theme("Fluent", create_fluent_palette());
tm.register_theme("Material", create_material_palette());
tm.register_theme("Catppuccin", create_catppuccin_palette());
tm.register_theme("Solarized", create_solarized_palette());

// 切换主题
tm.set_active("Catppuccin");        // 全局
tm.set_active("Fluent", window_id); // 单窗口

// 控件内使用
void my_control::render(ui_renderer* r) {
    auto* pal = theme_manager::get().get_active(get_window_id());
    if (!pal) return;
    r->draw_rect(pos_, size_, pal->background);
    r->draw_text(text_pos_, text_, pal->text, font_);
}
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
    sdl2_window_adapter(const std::string& title, vec2 size);
    ~sdl2_window_adapter();
    
    SDL_Window* native_window() { return window_; }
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
- `draw_rounded_rect`: 使用 SDL2 渲染到纹理模拟圆角
- `draw_text`: 使用 `TTF_RenderUTF8_Blended()` 渲染文本到纹理

**sdl2_context**：
- 窗口创建与销毁
- 窗口属性（标题、大小、无边框）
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

**已知问题**：
- 文本渲染在高 DPI 窗口部分缩放失真（有临时修复方案 SDF / bitmap 缩放混合）
- RHI Phase 4d 命令抽象未完成
- RHI 文本对齐/自动换行待实现
- 主题动画代码被 HACK 禁用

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

**下一节**：进入 **Phase 7**：高级使用指南（Mock 测试、Event Converter 自定义、焦点导航集成）。
