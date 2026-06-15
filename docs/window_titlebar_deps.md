# window_titlebar 隐藏依赖与修复计划

> 文档版本：v1.0 | 日期：2026-06-15
> 范围：`src/ui_core/window_titlebar.cpp` + `include/UI/Window/window_titlebar.h`

## 一、问题背景

`window_titlebar` 类继承自 `control_base`，设计上应能独立渲染自绘标题栏并处理交互。
然而实际使用中发现多项隐藏依赖，直接构造后调用 `render()` 或 `handle_event()` 会导致崩溃或无响应。

`test_window_ui.cpp` 场景4已弃用 `window_titlebar` 类，改为手动 `draw_rect`/`draw_text` 绘制 +
手动事件处理。此为临时方案，建议后期修复 `window_titlebar` 类并回归使用。

## 二、隐藏依赖清单

### 2.1 get_font() 返回 nullptr

- **文件位置**：`window_titlebar::render_title()` → `include/UI/Window/control/base.h:112`
- **问题**：`render_title()` 调用 `get_font()` 获取字体传给 `r->draw_text()`。但 `control_base::get_font()` 默认返回 `nullptr`。
- **表现**：`draw_text()` 收到 nullptr 字体 → 访问空指针 → 崩溃
- **条件**：必须先调用 `set_font(ui_font*)`，否则渲染即崩溃

### 2.2 bounds_ 未设置

- **文件位置**：`window_titlebar::update_button_rects()` → `window_titlebar.cpp:19`
- **问题**：`update_button_rects()` 依赖 `bounds_.x/y/width/height` 计算关闭/最大化/最小化按钮区域。若 `bounds_` 未设置（全为 0），则：
  - 按钮区域不可见（全部位于 0,0,0,0）
  - 标题栏文字可能溢出
  - 交互命中检测无效
- **条件**：必须先调用 `set_bounds(rect)` 设置尺寸和位置

### 2.3 默认主题色几乎不可见

- **文件位置**：`window_titlebar_theme` 默认构造函数（`window_titlebar.h`）
- **问题**：`m_theme.background` 默认值为 `#2D2D2D`，与 `style::default_bg()`（深色主题）几乎一致 → 标题栏背景完全融入窗口背景，用户看不见标题栏
- **条件**：未显式调用 `set_theme()` 时使用默认值

### 2.4 handle_event() 依赖 window_manager + window_id

- **文件位置**：`window_titlebar.cpp:136-146, 187-217`
- **问题**：
  - `on_minimize()` / `on_maximize_toggle()` / `on_close()` 全部调用 `window_manager::get()` 获取窗口上下文
  - 拖拽逻辑同样依赖 `window_manager::get().get_window_ptr(m_window_id)`
  - 若 `window_manager` 未初始化或 `m_window_id` 未设置 → 空指针 → 崩溃
- **条件**：
  - `window_manager` 单例必须已初始化（`window_manager::get()` 可正常返回）
  - 必须调用 `set_window_id(id)` 设置有效窗口 ID
  - 窗口上下文必须在 `window_manager` 中注册

### 2.5 is_dragging 与 hover 状态未重置

- **文件位置**：`window_titlebar.cpp:116-184`
- **问题**：切换场景或隐藏标题栏时，`m_dragging`、`m_hover_close` 等状态不重置。重新显示后可能保持旧状态，导致假性悬停或拖拽
- **条件**：仅影响频繁切换场景时

### 2.6 按钮图标用 draw_line 无法缩放

- **文件位置**：`window_titlebar.cpp:82, 97, 110-113`
- **问题**：最小化按钮用 `draw_line` 绘制 `—`，最大化用 `draw_rect` 空心，关闭用交叉线。这些图标在不同 DPI 或按钮尺寸下不可缩放
- **条件**：窗口缩放或标题栏高度变化时图标尺寸固定

### 2.7 字体大小硬编码

- **文件位置**：`window_titlebar.cpp:61`
- **问题**：`render_title()` 中文字 Y 坐标硬编码假设字号 14：`(bounds_.height - 14) / 2`。使用其他字号时文字垂直偏移
- **条件**：使用非 14px 字体时

## 三、修复计划

### 阶段 1：必要条件修复（崩溃阻断）

| # | 修复项 | 预计改动量 |
|---|--------|-----------|
| 1 | `render_title()` 增加 `get_font()` nullptr 检查，跳过渲染 | 1 行 |
| 2 | `update_button_rects()` 增加 `bounds_` 有效性检查 | 3 行 |
| 3 | 默认主题色改为 `#3D4F6B`（明显区别于深色背景） | 1 行 |
| 4 | `handle_event()` 前置检查 `window_manager` 是否可用 | 3 行 |

### 阶段 2：功能修复

| # | 修复项 | 预计改动量 |
|---|--------|-----------|
| 5 | 添加 `reset_state()` 方法重置拖拽/悬停状态 | 5 行 |
| 6 | 绘制 SVG 或 unicode 字符代替 draw_line 图标 | 10 行 |
| 7 | 动态计算字体垂直居中 (bounds_.height - font_metrics.height) / 2 | 2 行 |

### 阶段 3：回归集成

- `test_window_ui.cpp` 场景4 从手动绘制切回 `window_titlebar` 类
- 验证所有隐藏依赖场景通过
- 兼容现有测试

## 四、相关文件

- `include/UI/Window/window_titlebar.h` — 声明
- `include/UI/Window/control/base.h` — `control_base::get_font()` nullptr 实现
- `src/ui_core/window_titlebar.cpp` — 完整实现
- `src/ui_core/window_manager.cpp` — `window_manager` 单例
- `include/UI/Window/window_manager.h` — `get_window_ptr()`
- `examples/test_window_ui.cpp` — 场景4 临时手动绘制调用方
