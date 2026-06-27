# Window UI 开发记录

> **整合日期**: 2026-06-21
> **来源文件**: `window_ui_code_review_2026-06-16.md`, `test_window_ui_阻断性问题.md`, `window_multi_window_plan.md`, `window_titlebar_deps.md`, `sidebar_dock_design.md`, `ui_window_layout_stretch.md`, `html_ui_loader_design.md`
> **最后更新**: 2026-06-27 — 阶段 E+F 完成（markdown_renderer 优化 + 控件动画增强）

---

## 一、审查报告（已完成 🟢）

**来源**: `window_ui_code_review_2026-06-16.md`

### 模块规模
| 指标 | 数值 |
|------|------|
| 头文件数 | ~60 |
| 源文件数 | 4（多窗口系统）+ 后端实现 |
| 控件类型 | 20+ |
| 后端 | SDL2（完整）、RHI（部分） |
| 主题 | 4（Fluent Dark/Light, Material Dark/Light） |

### 已完成修复

**P0 阻断性（3项 ✅）**：Phase B 崩溃、clipboard Shell 注入、SDL_TEXTINPUT 路由缺失

**P1 高优先（4项 ✅）**：clipboard Unicode、text_editor 渲染顺序、font_manager 静态析构、set_borderless 渲染器悬垂

**P2（4/5 修复 ✅）**：image 裸指针→shared_ptr、device 计数、文档一致性 4 处、rhi_ui_texture 返回 unique_ptr

**P3 长期优化（6/7 完成 ✅）**：text_metrics 抽象、children 遍历、TAB 焦点导航、event_converter 解耦、mock_renderer、text_editor 6 功能

### 待完成项 🔴
- **P2-3**: model/control_base 职责分裂（架构重构，建议单独 PR）
- **RHI Phase 4d** 命令抽象
- **RHI 文本渲染缩放失真** + 临时方案 FIXME
- **RHI 文本对齐/自动换行**
- **主题动画代码被 HACK 禁用**
- **P3-6**: popup 多实例 / split_panel 完善（长期优化）

---

## 二、Phase B 崩溃分析（已解决 🟢）

**症状**: `test_window_ui.exe` Phase B 场景 2 按 T/B 键崩溃。
**根因**: `theme_manager::init()` 未调用 + `SDL_SetWindowBordered()` 悬垂渲染器 + Scene 5 事件类型错误。
**修复**: 三段保护均已实施。

---

## 三、多窗口系统设计（已完成 🟢）

**架构**: `window_manager` 单例 → `unordered_map<UID, unique_ptr<window_context>>`
**Phase 1~4**: 全部完成 ✅（窗口 ID / context 绑定 / 单事件泵 / 主题+标题栏）

---

## 四、标题栏隐藏依赖（已修复 🟢）

7 项隐藏依赖中 6 项已修复。剩余：
- **按钮图标用 draw_line 无法缩放** — 临时方案（暂缓 ⏭️）

---

## 五、Sidebar 与 Dock 停靠系统设计（进行中 🟡）

### 状态总结

| 阶段 | 内容 | 状态 |
|------|------|------|
| 1 | Panel 基础能力完善（add_child / collapsible） | ✅ 完成 |
| 2 | Sidebar 侧边栏控件（~750行 header-only） | ✅ 完成 |
| 3 | **TreeView 树形控件** | ⏳ 待实现 |
| 4 | **Dock 停靠系统（dock_manager + dock_zone + floating_panel）** | ⏳ 待实现 |

---

## 六、窗口自适应拉伸布局引擎（已完成 🟢）

`stretch_mode` + `on_parent_resize` + `container::layout_children` + `split_ratio_`
9 步实现全部完成，A7 组 11 项单元测试通过。

---

## 七、HTML UI Loader 设计（已完成 🟢）

`html_scene_loader`（load_from_file / reload / bind_event / get_form_data / set_variable）
9 步实现全部完成，A10 组 11 项单元测试通过。

---

## 八、后续开发方案（计划中 🟡）

> **制定日期**: 2026-06-27
> **前提**: 基于现有 24 个控件类型的代码审查与讨论

### 优先级总览

| 阶段 | 优先级 | 内容 | 文档更新 |
|------|--------|------|---------|
| A | P0 | `window_titlebar` 完善（9 项问题修复）✅ | `04_api` titlebar 章节 |
| B | P0 | 窗口创建默认无边框 + 自绘标题栏 ✅ | `02_lifecycle` + `04_api` |
| C | P1 | 动画引擎（`core/animation.h`）✅ | 新建 `06_animation_engine.md` |
| D | P1 | `console_output` 新控件 ✅ | 新建 `07_console_output.md` |
| E | P2 | `markdown_renderer` 优化 + 视觉效果 ✅ | 更新 `05_api` |
| F | P2 | 其他控件动画增强（button/checkbox/slider/progress_bar/popup/text_editor） ✅ | 更新 `05_api` |

---

### 阶段 A：window_titlebar 完善（P0）✅ 已完成

**文件**: `include/UI/Window/window_titlebar.h`, `src/ui_core/window_titlebar.cpp`

修复以下 9 项问题 + 2 项渲染根因修复：

| # | 问题 | 说明 | 状态 |
|---|------|------|------|
| A1 | **窗口操作与适配器交互不畅** | `on_minimize/maximize/close` 需要 `window_context*` 指针调用适配器 | ✅ |
| A2 | **缺少鼠标双击最大化** | `handle_event` 未响应 `mouse_double_click` | ✅ |
| A3 | **无右键系统菜单** | 右击标题栏无弹出菜单（还原/移动/大小/最小化/最大化/关闭） | ✅ |
| A4 | **无应用图标渲染** | 标题栏左侧无图标区域 | ✅ |
| A5 | **硬编码颜色** | 直接 RGB 字面量，不跟随主题 | ✅ 已满足 |
| A6 | **无窗口缩放提示条** | borderless 模式缺少四边 resize handle | ✅ |
| A7 | **标题溢出保护** | 窗口过小时标题与按钮重叠 | ✅ |
| A8 | **未完全使用 `window_titlebar_theme`** | 部分硬编码未走主题配置 | ✅ 已满足 |
| A9 | **按钮区域误触发拖动** | `hit_test` 未将关闭/最小化/最大化区域排除在拖动之外 | ✅ 已满足 |

**渲染根因修复**（标题栏不可见问题）：

| # | 问题 | 根因 | 修复 |
|---|------|------|------|
| R1 | **整个屏幕被填充纯色** | `sdl2_renderer::draw_line` 粗线实现 bug：`SDL_RenderFillRect(nullptr)` 填充整个渲染目标 | 改为多条平行细线模拟粗线 |
| R2 | **标题文字不可见** | `window_titlebar::get_font()` 返回 `nullptr`（基类默认），`draw_text` 检测 null 直接跳过 | 覆盖 `get_font()` 使用 `font_manager::get_default_font()` |
| R3 | **关闭按钮 X 符号不可见** | Fluent Light 主题 `close_text` 继承了 Fluent Dark 的白色 `0xFFFFFF`，浅色背景上不可见 | 在 `fluent_light()` 中显式设置 `close_text = 0x1B1B1B` |

**功能修复**（标题栏交互问题）：

| # | 问题 | 根因 | 修复 |
|---|------|------|------|
| F1 | **最小化按钮无效** | `on_minimize()` 发送 custom 事件但无人处理 | 新增 `ui_context::minimize()` 虚方法，sdl2_context 调用 `SDL_MinimizeWindow` |
| F2 | **缩放果冻效应** | `SDL_GetMouseState` 返回窗口相对坐标，`set_position` 移动窗口后坐标自动偏移形成正反馈 | 改用 `SDL_GetGlobalMouseState` 屏幕绝对坐标 |
| F3 | **右边缘无法缩放** | 边缘检测混用窗口相对坐标和屏幕坐标（`mx < wx + hs`） | 统一用窗口相对坐标检测边缘（`mx < hs`） |
| F4 | **标题栏拖拽变缩放** | 边缘检测优先级高于拖拽，在标题栏区域内也触发缩放 | 标题栏区域内优先拖拽，不检测上边缘 |
| F5 | **鼠标松开后缩放不停** | 鼠标在窗口外释放时 `mouse_button_up` 未送达 | 缩放状态在 `mouse_button_up` 时重置 |

---

### 阶段 B：窗口创建默认无边框 + 自绘标题栏（P0）✅ 已完成

**涉及文件**: `include/UI/Window/core/ui_types.h`, `src/ui_core/window_manager.cpp`

**改动**:
- `ui_config` 默认值：`borderless = true`, `custom_titlebar = true`
- `create_window()` 自动调用 `scene::init_titlebar(wtheme, cfg.title, ctx.get())`
- 用户可通过 `cfg.borderless = false` opt-out

---

### 阶段 C：动画引擎（P1）✅ 已完成

**新建**: `include/UI/Window/core/animation.h` (~300 行 header-only)

```
namespace ui::animation {
    enum class easing { linear, ease_in, ease_out, ease_in_out, bounce, back };
    class tween;                // 补间：from→to, duration, easing, 回调
    class animation_manager;    // 管理 active_tweens，由 scene/控件 update() 驱动
}
```

**特性**:
- 6 种缓动函数（linear, ease_in, ease_out, ease_in_out, bounce, back）
- 4 种补间类型（float, color, point, rect）
- 链式配置（set_delay, set_loop, set_ping_pong, set_update_callback）
- 循环支持（有限/无限循环、ping-pong 模式）
- 延迟支持
- animation_manager 管理多个补间，自动清理已完成项

**集成**: `control_base` 可选持有 `animation_manager`，按需创建不增加无动画控件开销

**测试**: 阶段 C 新增 6 项引导式测试（Float/Color/循环/按钮/延迟/暂停恢复）

---

### 阶段 D：console_output 新控件（P1）✅ 已完成

**新建**: `include/UI/Window/control/model/console_output.h` (~510 行 header-only)

```cpp
class console_output : public control_base {
    void append(text, log_level = info);      // 追加日志（支持 ANSI 转义）
    void append_line(line, log_level = info);
    void clear();
    void set_max_lines(n);                    // 默认 10000（环形缓冲）
    void set_auto_scroll(bool);               // 默认 true
    void set_show_timestamp(bool);
    void set_show_line_numbers(bool);         // 默认 true
    void set_log_level_filter(level);
    void search(query);                       // 搜索高亮（亮橙色 0xFF8C00）
    void set_search_query(query);
};
```

**特性**:
- 环形缓冲区（`std::deque<log_line>`，超出 `max_lines_` 自动淘汰旧行）
- ANSI SGR 16 色解析（30-37/90-97 前景色，0/1/22 属性）
- 新行淡入动画（alpha 0→1，0.125s）+ 滑入动画（slide_offset 20px→0）
- 平滑自动滚动（`pending_scroll_` 延迟到渲染时计算）
- **精确搜索高亮**（逐字符匹配，亮橙色背景 `0xFF8C00`）
- 滚动条 2s 无操作自动淡出隐藏
- 暗色终端风格主题（`console_theme` 结构体）

**文件变更**:
| 文件 | 变更 |
|------|------|
| `core/ui_types.h` | 新增 `console_output` 枚举值 |
| `control/model/console_output.h` | **新建** ~510 行 |
| `control.h` | 注册 console_output 头文件 |
| `scene.h:72` | 工厂注册 `console_output` |
| `test_window_ui.cpp` | 新增 3 项阶段 D 验收测试（日志追加、滚动、搜索高亮） |

---

### 阶段 E：markdown_renderer 优化（P2）✅ 已完成

**文件**: `markdown_renderer.h`, `code_renderer.h`, `test_window_ui.cpp`

- 代码块渲染：从"每次创建临时 `code_renderer` 对象"改为调用 `code_renderer::render_block()` 静态方法 ✅
- 块展开动画：标题/代码块/列表出现时淡入+上滑（ease_out_cubic 缓动）✅
- 视觉效果：标题装饰线（H1 蓝色/H2 绿色/H3 紫色）、代码块阴影+圆角、引用块左竖线（蓝色 3px）✅
- 验收测试：新增 3 项阶段E测试（基本渲染、代码块、引用块）✅

---

### 阶段 F：其他控件动画增强（P2）✅ 已完成

| 控件 | 效果 | 状态 |
|------|------|------|
| **button** | hover 背景色过渡、按下缩放到 0.97（animation_speed=8） | ✅ |
| **checkbox** | checked 勾号旋转 0→90° 出现（animation_speed=6） | ✅ |
| **slider** | drag 时 thumb 弹性缩放 1.0→1.2→1.0（animation_speed=10） | ✅ |
| **progress_bar** | 值变化时填充色平滑过渡（animation_speed=3） | ✅ |
| **popup** | 打开遮罩淡入+scale(0.9→1.0)，关闭逆动画（animation_speed=5） | ✅ |
| **text_editor** | 滚动条 2s 无操作自动半透明隐藏（animation_speed=3） | ✅ |

---

### 各阶段文件变更清单

| 阶段 | 新建文件 | 修改文件 |
|------|---------|---------|
| A | — | `window_titlebar.h` |
| B | — | `window_manager.h`, `scene.h`, `sdl2_window_adapter.h`, `window_titlebar.h` |
| C | `core/animation.h` | `control/base.h`（可选成员）、`scene.h`（update 驱动） |
| D | `control/model/console_output.h` | `control.h`（入口注册）、`scene.h`（工厂注册）、`ui_types.h`（枚举）、`test_window_ui.cpp`（3项测试） |
| E | — | `markdown_renderer.h`, `code_renderer.h`, `test_window_ui.cpp`（3项测试） |
| F | — | `button.h`, `checkbox.h`, `slider.h`, `progress_bar.h`, `popup.h`, `text_editor.h` |

---

### 阶段依赖关系

```
阶段 A ──→ 阶段 B ──→ 阶段 C ──→ 阶段 D
                                    │
                                    └──→ 阶段 E ──→ 阶段 F
```

C 是 D/E/F 的基础（动画引擎），B 依赖 A（titlebar 完善后才能默认启用）。

---

### 未纳入本次方案的长期任务（保留追踪）

- P2-3: model/control_base 职责分裂重构
- RHI Phase 4d 命令抽象
- RHI 文本渲染缩放失真修复
- RHI 文本对齐/自动换行
- 主题动画恢复
- P3-6: popup 多实例 / split_panel 完善
- TreeView 树形控件（Sidebar 阶段 3）
- Dock 停靠系统（Sidebar 阶段 4）
- ~~标题栏按钮图标 draw_line 替代方案~~ ✅ 已修复（粗线用多条平行细线实现）
- DX12 窗口适配器完善
- 控件序列化/反序列化
- 无障碍支持
- header-only → .cpp 拆分编译优化
