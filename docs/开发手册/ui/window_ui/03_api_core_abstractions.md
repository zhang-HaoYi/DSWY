# Window UI 模块：核心抽象公共 API 文档

本文档记录 Window UI 核心抽象层的公共 API，包括 `ui_renderer`, `ui_context`, `ui_device`, `ui_event`, `ui_backend_registry`, `font_manager`, `text_metrics`, `event_converter`, `mock_renderer`。

## 1. ui_renderer（渲染器抽象）

**文件**：`core/ui_renderer.h`

### 类定义

```cpp
class ui_renderer {
public:
    virtual ~ui_renderer() = default;

    // === 几何绘制 ===
    virtual void draw_rect(vec2 pos, vec2 size, color c) = 0;
    virtual void draw_rounded_rect(vec2 pos, vec2 size, color c, float radius) = 0;
    virtual void draw_border(vec2 pos, vec2 size, color c, float thickness = 1.0f) = 0;
    virtual void draw_line(vec2 from, vec2 to, color c, float thickness = 1.0f) = 0;
    virtual void draw_circle(vec2 center, float radius, color c) = 0;

    // === 纹理绘制 ===
    virtual void draw_texture(vec2 pos, vec2 size, ui_texture* tex, 
                              const rect* src_rect = nullptr) = 0;

    // === 文本绘制 ===
    virtual void draw_text(vec2 pos, const std::string& text, color c, ui_font* font) = 0;
    virtual vec2 measure_text(const std::string& text, ui_font* font) = 0;

    // === 裁剪 ===
    virtual void push_scissor(rect r) = 0;
    virtual void pop_scissor() = 0;
    virtual void clear_scissor() = 0;

    // === 状态管理 ===
    virtual void begin_frame() = 0;
    virtual void end_frame() = 0;
};
```

### 设计原则

- **纯虚接口**：不持有任何后端实现细节
- **纹理**：通过 `ui_texture*` 引用，不关心纹理来源
- **字体**：通过 `ui_font*` 引用，不关心字体实现
- **坐标系**：左上角原点（0,0），x 轴向右，y 轴向下
- **裁剪栈**：支持 push/pop，实现控件裁剪区域隔离

### 1.1 如何获取 ui_renderer 实例

`ui_renderer` 是纯虚接口，**不能直接实例化**。实际使用中，renderer 由框架创建并传入，用户不直接管它的生命周期。

#### 自动传入（推荐）

`wm.render_all()` 内部自动完成整个渲染链路，用户无需手动获取 renderer：

```
wm.render_all()
  └→ for each window:
       └→ window_context::render()
            ├→ adapter->begin_frame()
            ├→ renderer = adapter->get_ui_context()->get_renderer()
            │              ↑ 返回的是具体实现（sdl2_renderer 等）的指针
            ├→ scene->render(renderer)         ← 框架传入 scene
            │    ├→ m_titlebar->render(renderer)
            │    └→ for each control:
            │          control->render(renderer) ← 控件接收 renderer
            │            └→ renderer->draw_rect(...)  ← 调用具体实现的方法
            └→ adapter->end_frame()
```

> `scene::render(ui_renderer* renderer)` **不是空实现**！它内部遍历所有子控件，
> 将 `renderer` 指针转发给每个控件的 `render()` 方法。控件使用这个指针调用
> `draw_rect()`、`draw_text()` 等纯虚方法，由于指针实际指向具体实现类
>（如 `sdl2_renderer`），这些纯虚方法能找到实际代码执行。

#### 具体实现类

| 实现类 | 文件 | 后端 |
|--------|------|------|
| **sdl2_renderer** | `backend/sdl2/sdl2_renderer.h` | SDL2 |
| **rhi_ui_renderer** | `backend/rhi/rhi_ui_renderer.h` | RHI (OpenGL/DX12) |
| **mock_renderer** | `core/mock_renderer.h` | 测试（无窗口） |

每个实现类覆盖了 `ui_renderer` 的所有纯虚方法。`get_renderer()` 返回 `ui_renderer*`，
实际指向其中一个具体实例。

#### 手动获取 renderer

在极少数需要直接使用 renderer 的场景（如离屏渲染、调试绘制）：

```cpp
auto& ctx = wm.get_window(wid);
auto* renderer = ctx.adapter()->get_ui_context()->get_renderer();
// renderer 是 ui_renderer*，指向具体实现
// renderer->draw_rect(...)
```

#### 在 scene 重写中使用

```cpp
class MyScene : public scene {
    void render(ui_renderer* renderer) override {
        // renderer 由框架传入，指向具体实现（sdl2_renderer 等）
        // 可在此处做自定义绘制
        renderer->draw_rect({10, 10, 100, 30}, color::white());

        // 然后调用基类渲染所有控件
        scene::render(renderer);
    }
};
```

#### 常见误区

| 错误理解 | 事实 |
|---------|------|
| "`scene::render(ui_renderer*)` 是空实现" | 内部遍历控件并传递 renderer，控件用 renderer 绘制 |
| "需要自己创建 `ui_renderer` 对象" | `ui_renderer` 是纯虚类，不能实例化；实际由框架创建具体实现 |
| "`ui_renderer*` 是空指针" | 由框架从 `get_renderer()` 传入，指向有效的具体实现 |
| "不调用 `scene::render()` 就不会绘制" | 正确——但用户不需要手动调用，`wm.render_all()` 自动完成 |

## 2. ui_context（窗口与帧控制）

**文件**：`core/ui_context.h`

### 类定义

```cpp
class ui_context {
public:
    virtual ~ui_context() = default;
    virtual std::unique_ptr<ui_renderer> create_renderer() = 0;
    virtual vec2 get_window_size() const = 0;
    virtual float get_dpi_scale() const = 0;
    virtual void swap_buffers() = 0;
    virtual void set_title(const std::string& title) = 0;
    virtual void set_window_size(vec2 size) = 0;
    virtual void set_borderless(bool borderless) = 0;
    virtual bool is_borderless() const = 0;
    virtual void set_minimum_size(vec2 size) = 0;
};
```

### 功能说明

- **create_renderer**：创建关联渲染实例
- **get_window_size**：获取实际窗口大小（像素）
- **get_dpi_scale**：获取 DPI 缩放比
- **swap_buffers**：帧缓冲区交换（双缓冲）
- **set_title**：修改窗口标题
- **set_window_size**：调整窗口大小
- **set_borderless**：切换无边框模式（P1 修复：先释放设备资源再重建窗口）

## 3. ui_device（资源创建抽象）

**文件**：`core/ui_device.h`

### 类定义

```cpp
class ui_device {
public:
    virtual ~ui_device() = default;
    virtual std::unique_ptr<ui_texture> create_texture(const void* data, vec2 size, 
                                                       texture_format fmt = texture_format::rgba) = 0;
    virtual std::unique_ptr<ui_texture> create_empty_texture(vec2 size, 
                                                             texture_format fmt = texture_format::rgba) = 0;
    virtual std::unique_ptr<ui_font> create_font(const std::string& path, float size) = 0;
    virtual void destroy_texture(ui_texture* tex) = 0;
    virtual void destroy_font(ui_font* font) = 0;
};
```

### API 变更（P2 修复 → v4.0）

- `create_texture` 返回 `std::unique_ptr`（替代裸指针）
- `create_font` 返回 `std::unique_ptr`（替代裸指针）
- 所有权通过 `unique_ptr` 显式表达，资源生命周期安全
- 控件内部使用 `shared_ptr<ui_texture>` 持有纹理引用

## 4. ui_event（事件系统）

**文件**：`core/ui_event.h`

### 4.1 事件数据（variant-based，v4.0 重构）

```cpp
enum class ui_event_type : uint8_t {
    none,
    mouse_down, mouse_up, mouse_move, mouse_wheel,
    key_down, key_up, text_input,
    window_resize, window_close, window_focus_gain, window_focus_loss
};

// 类型安全事件数据（替代 union）
using ui_event_data = std::variant<
    std::monostate,
    ui_mouse_data,
    ui_key_data,
    ui_text_input_data,
    ui_window_data
>;
```

### 4.2 事件结构

```cpp
struct ui_event {
    ui_event_type     type;               // 事件类型
    window_id         source_window_id;   // 来源窗口（多窗口路由）
    ui_event_data     data;               // 变体事件数据
    uint64_t          timestamp;          // 时间戳（ms）
    
    // 类型安全访问器
    const ui_mouse_data*      mouse() const;
    const ui_key_data*        key() const;
    const ui_text_input_data* text() const;
    const ui_window_data*     window() const;
    
    // 工厂方法
    static ui_event mouse_down(vec2 pos, mouse_button btn = mouse_button::left);
    static ui_event mouse_up(vec2 pos, mouse_button btn = mouse_button::left);
    static ui_event mouse_move(vec2 pos);
    static ui_event mouse_wheel(vec2 pos, vec2 delta);
    static ui_event key_down(uint32_t key, key_mod mod = key_mod::none);
    static ui_event key_up(uint32_t key, key_mod mod = key_mod::none);
    static ui_event text_input(const std::string& text);
    static ui_event window_resize(vec2 size);
    static ui_event focus_gain();
    static ui_event focus_loss();
    static ui_event window_close();
};
```

### 4.3 事件分发

| 步骤 | 操作 |
|------|------|
| 1 | `event_converter::convert()` 将平台事件（`SDL_Event`）转换为 `ui_event` |
| 2 | 根据 `source_window_id` 路由到对应 `window_context` |
| 3 | `window_context::push_event()` 入队 |
| 4 | `scene::dispatch_to_controls(event)` 按正序分发 |
| 5 | Tab/Shift+Tab → `scene::navigate_focus()`（焦点导航，终止分发） |
| 6 | 容器控件（panel/container）逆序分发子控件 |
| 7 | 未被消费的 `mouse_wheel` → `scene::on_wheel` 兜底回调（v3.11.7 新增，返回 `true` 表示已消费） |

### 4.4 变体事件处理指南（v4.0 新增）

```cpp
void handle_button_event(const ui_event& event) {
    if (auto* m = event.mouse()) {
        // 类型安全访问鼠标数据
        if (m->button == mouse_button::left && in_bounds(m->pos)) {
            pressed_ = true;
        }
    }
    if (auto* k = event.key()) {
        if (k->key == VK_SPACE && focused_) {
            activate();
        }
    }
}
```

## 5. ui_backend_registry（后端注册中心）

**文件**：`backend/backend_registry.h`

### 类定义

```cpp
struct ui_backend_registry {
    // 注册所有可用后端
    static void register_all_backends();
    
    // 注册后端
    template<typename Backend>
    static void register_backend(const std::string& name);
    
    // 创建后端上下文
    static std::unique_ptr<ui_context> create_context(const std::string& name,
                                                      const std::string& title,
                                                      vec2 size);
};
```

### 注册状态

| 后端 | 状态 | 备注 |
|------|------|------|
| SDL2 | ✅ 生产就绪 | 默认后端，完善的多窗口支持 |
| RHI (DX12) | ⚠️ 实验 | 文本渲染部分缩放失真（有临时修复方案） |
| RHI (OpenGL) | ⚠️ 实验 | 兼容 OpenGL 3.3+ |

## 6. font_manager（字体管理器）

**文件**：`core/font_manager.h`

### 关键 API

```cpp
struct ui_font_info {
    std::string path;
    float       size;
    bool        bold{false};
    bool        italic{false};
};

class font_manager {
public:
    static font_manager& instance();
    
    // 字体注册（不接管所有权）
    ui_font_id register_font(const ui_font_info& info);
    
    // 获取默认字体
    ui_font_id default_font() const;
    
    // 清理（P1 修复：静态析构保护）
    void clear();
    
    // 获取字体路径
    std::string get_font_path(ui_font_id id) const;
    
    // 字体信息
    const ui_font_info* get_font_info(ui_font_id id) const;
};
```

### 设计变更（v4.0）

- `register_font()` **不接管所有权**（P1 风险修复：UAF 修复）
- `clear()` 在 `shutdown_all()` 中显式调用，在 `TTF_Quit()/SDL_Quit()` 之前清理
- `sdl2_font_cache::instance().clear()` 同步清理，避免静态析构顺序问题

## 7. text_metrics（字符度量抽象层，v4.0 新增）

**文件**：`core/text_metrics.h`

### 概述

字符度量抽象层，消除 12 处硬编码字符宽度。零分配、降级安全、CJK 感知。v4.0 新增文本布局工具（自动换行、文本对齐）。

```cpp
class text_metrics {
public:
    // === 单字符度量 ===
    static int char_width(ui_font* font, char ch, int font_size = 16);
    static int char_width_utf8(ui_font* font, const char* utf8_char, int font_size = 16);

    // === 文本度量 ===
    static int text_width(ui_font* font, const std::string& text, int font_size = 16);
    static int line_height(ui_font* font);

    // === 字符分类 ===
    static bool is_cjk(uint32_t codepoint);
    static bool is_cjk_utf8(const char* utf8_char);
    static uint32_t decode_utf8(const char* s);
    static int utf8_char_len(const char* s);

    // === 文本布局（v4.0 新增）===
    // 自动换行：CJK 感知像素级断行，支持显式 \n 换行
    static std::vector<std::string> wrap_text(
        ui_font* font, const std::string& text, int max_width, int font_size = 16);

    // 文本对齐：返回行文本在容器中的起始 x 坐标
    // align: 0=左对齐, 1=居中, 2=右对齐
    static int align_x(
        ui_font* font, const std::string& line, int container_width,
        int font_size = 16, int align = 0);
};
```

### 降级安全

- 无法获取字体度量时，使用 `font_size * 3/5` 作为 fallback 字符宽度
- `is_cjk()` 使用 Unicode 区间判断（CJK 统一表意文字 + Fullwidth + 假名）
- font 为 nullptr 时所有度量方法返回合理默认值

### 自动换行算法

`wrap_text()` 执行像素级换行：
- 按字符遍历（UTF-8 解码），累计像素宽度
- 超过 `max_width` 时在最近可断点处换行
- 可断点：空格后、CJK 字符后
- 无合适断点时强制在当前字符处断行
- 支持显式 `\n` 换行符

## 8. event_converter（事件转换器抽象，v4.0 新增）

**文件**：`core/event_converter.h`

### 概述

平台事件 → `ui_event` 转换器接口。核心路由不再直接访问 `SDL_Event`，支持多种窗口后端。

```cpp
class event_converter {
public:
    virtual ~event_converter() = default;
    
    // 转换平台事件为 ui_event
    virtual std::optional<ui_event> convert(const void* platform_event) = 0;
    
    // 获取事件类型（用于快速分类）
    virtual ui_event_type get_event_type(const void* platform_event) = 0;
    
    // 检查事件是否有窗口 ID 信息
    virtual bool has_window_id(const void* platform_event) const = 0;
    
    // 提取窗口 ID
    virtual window_id extract_window_id(const void* platform_event) const = 0;
    
    // 检查是否退出事件
    virtual bool is_quit_event(const void* platform_event) const = 0;
    
    // 检查是否文本输入事件
    virtual bool is_text_input_event(const void* platform_event) const = 0;
    
    // 特殊路由需求
    virtual bool needs_special_routing(const void* platform_event) const = 0;
    
    // 处理特殊路由事件（如系统菜单）
    virtual bool handle_special_event(const void* platform_event, window_context* ctx) = 0;
    
    // 获取名称（用于调试）
    virtual const char* name() const = 0;
};
```

### SDL2 实现

`sdl2_event_converter` 在 `backend/sdl2/` 实现，支持：
- 完整 `SDL_EventType` → `ui_event_type` 映射
- 鼠标按键/位置/滚轮转换
- 键盘按键/修饰键转换
- 窗口事件（resize/close/focus）转换
- 多窗口 ID 正确路由

## 9. mock_renderer（Mock 渲染器，v4.0 新增）

**文件**：`core/mock_renderer.h`

### 概述

无窗口控件单元测试基础设施。记录所有绘制命令，支持裁剪状态追踪。

```cpp
class mock_font : public ui_font { /* 固定度量 */ };
class mock_texture : public ui_texture { /* 固定大小 */ };

class mock_renderer : public ui_renderer {
public:
    // 检查绘图命令
    bool was_draw_rect_called() const;
    bool was_draw_text_called() const;
    size_t draw_call_count() const;
    
    // 裁剪栈追踪
    int scissor_stack_depth() const;
    bool has_scissor(const rect& r) const;
    
    // 清除记录
    void reset();
};
```

### 测试示例

```cpp
auto renderer = std::make_unique<mock_renderer>();
auto btn = model::create<button>();
btn->set_bounds({10, 10, 100, 30});

btn->render(renderer.get());
assert(renderer->was_draw_rect_called());
assert(renderer->draw_call_count() >= 2); // 背景 + 文本
```

## 10. 布局拉伸引擎（v4.2.0 新增）

### 10.1 stretch_mode 枚举

**文件**：`core/ui_types.h`

```cpp
// 窗口 resize 时控件如何响应可用空间变化
enum class stretch_mode : uint8_t {
    manual,     // 手动定位（默认，resize 时不变）
    fill,       // 填满可用区域（宽高均拉伸）
    fill_h,     // 仅水平填充（宽度拉伸，高度不变）
    fill_v,     // 仅垂直填充（高度拉伸，宽度不变）
    anchor      // 锚点定位（保持相对偏移，不改变尺寸）
};
```

### 10.2 control_base 布局 API

```cpp
// 设置/获取拉伸模式
void set_stretch_mode(stretch_mode mode);
stretch_mode get_stretch_mode() const;

// 父容器通知子控件可用空间已变化（虚方法，默认按 stretch_mode 自动调整 bounds）
virtual void on_parent_resize(const rect& available);

// 锚点模式：记录参考原点
void set_anchor(int x, int y);
```

### 10.3 container 布局传播

```cpp
// 返回内容区边界（子控件可用区域），默认等于 bounds_
virtual rect get_content_rect() const;

// 通知所有子控件可用空间变化，触发布局重算（递归，深度保护 32 层）
void layout_children(int depth = 0);
```

### 10.4 scene 布局触发

```cpp
// 窗口 resize 时触发：更新场景尺寸 + 传播布局给所有 stretch 控件
void on_resize(int w, int h);

// 遍历所有根控件，对 stretch!=manual 的控件调用 on_parent_resize
void layout_all_controls();
```

### 10.5 事件路由

`window_context::drain_events()` 拦截 `window_resize` 事件 → 调用 `scene::on_resize()` → 触发布局传播。

### 10.6 split_panel 比例模式

```cpp
void set_split_ratio(float ratio);  // >0 时使用比例模式（resize 时自动重算）
float get_split_ratio() const;
// 手动 set_split_position(int) 清除比例
```

---

## 11. factory_registry（控件工厂注册中心）

**文件**：`control/model.h`

### 概述

字符串注册式工厂，替代旧的 enum switch 模式。

```cpp
class factory_registry {
public:
    static factory_registry& instance();
    
    // 注册控件工厂
    template<typename T>
    void register_factory(const std::string& type_name);
    
    // 创建控件实例
    std::shared_ptr<control::model> create_control(const std::string& type_name);
};
```

### 已注册控件（21 个）

`button`, `label`, `text_display`, `text_editor`, `text_input`, `panel`, `sidebar`, `context_menu`, `popup`, `toolbar`, `status_bar`, `checkbox`, `radio_button`, `slider`, `progress_bar`, `dropdown`, `image`, `scroll_list`, `container`, `i18n_label`, `i18n_button`

### 注册示例

```cpp
// scene.h 构造函数中批量注册
factory_registry::instance()
    .register_factory<button>("button")
    .register_factory<text_editor>("text_editor")
    .register_factory<sidebar>("sidebar");
```

---

**下一步**：进入 **多窗口/场景/控件 API 文档** 部分。
