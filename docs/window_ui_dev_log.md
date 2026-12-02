# Window UI 开发记录

> **整合日期**: 2026-06-21
> **来源文件**: `window_ui_code_review_2026-06-16.md`, `test_window_ui_阻断性问题.md`, `window_multi_window_plan.md`, `window_titlebar_deps.md`, `sidebar_dock_design.md`, `ui_window_layout_stretch.md`, `html_ui_loader_design.md`
> **最后更新**: 2026-09-11 — 字体渲染修复（GL字形消失 + DX字体null + 文本Y坐标）+ GL自绘标题栏 + on_resize传播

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
- **主题动画代码已恢复（动画引擎与主题系统兼容性已验证）**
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
| 3 | **TreeView 树形控件** | ✅ 完成 |
| 4 | **Dock 停靠系统（dock_manager + dock_zone + floating_panel）** | ⏳ 待实现 |

---

## 六、窗口自适应拉伸布局引擎（已完成 🟢）

`stretch_mode` + `on_parent_resize` + `container::layout_children` + `split_ratio_`
9 步实现全部完成，A7 组 11 项单元测试通过。

---

## 七、HTML 文本化布局保存/加载器（旧坐标快照机制，已移除 🗑）

> **状态更新（2026-09-03）**：以下旧坐标快照机制已被 `ui::declarative::semantic`（`html_semantic`）
> + `js_binding` 取代并**全部删除**（源码/头文件/测试/CMake 注册），本节仅作历史记录保留。

**设计文档**: `docs/windo ui html文本化.txt`

实现 `ui::html` 命名空间下的双向桥接层（已删除）：
- `ui_html_mapping.h`：HTML 标签 ↔ `control_type` 映射、颜色/stretch/布尔值字符串转换、样式同步
- `ui_html_serializer.h/.cpp`：控件树 → HTML 字符串/文件
- `ui_html_loader.h/.cpp`：HTML 字符串/文件 → 控件树
- `ui_html_error.hpp`：统一错误码 `ui::html::error` + `ui_html_result<T>`

关键修复：
- `save_scene` 仅序列化顶层控件，容器子控件正确嵌套在父标签内，避免重复导出
- `sync_style_to_control` / `sync_style_from_control` 移除对 `panel` 的 `container*` 错误强转，消除未定义行为和加载崩溃
- button / container / panel / label 的 `style_mixin` 样式属性函数设为虚函数并正确 override

测试：
- `tests/test_ui_html_layout.cpp`：13/13 单元测试通过
- `tests/test_ui_html_visual.cpp`：`--visual` 模式启用自绘制标题栏（`custom_titlebar=true` + `borderless=true`），容器 `y="32"` 避开标题栏，运行时 `draw_calls=14`、控件正常渲染

---

## 八、后续开发方案（计划中 🟡）

> **制定日期**: 2026-06-27
> **前提**: 基于现有 25 个控件类型的代码审查与讨论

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
| TreeView | `control/model/tree_view.h` | `ui_types.h`（枚举）、`control.h`（入口注册）、`scene.h`（工厂注册）、`sidebar.h`（折叠/展开修复）、`test_window_ui.cpp`（+8项测试，导航界面） |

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
- ~~TreeView 树形控件（Sidebar 阶段 3）~~ ✅ 已完成
- Dock 停靠系统（Sidebar 阶段 4）
- ~~标题栏按钮图标 draw_line 替代方案~~ ✅ 已修复（粗线用多条平行细线实现）
- DX12 窗口适配器完善
- 控件序列化/反序列化
- 无障碍支持
- header-only → .cpp 拆分编译优化

---

## 九、my-cloud 重构暴露的 Window UI 问题（2026-07-02）

### 9.1 自定义控件无法通过 scene.add_control 添加

**症状**：自定义 FileListWidget（继承 control_base）通过 `scene.add_control<T>()` 和 `factory_registry` 注册后，在事件派发或首次渲染时崩溃（0xC0000005）。即使 `render()` 函数体为空也崩溃。

**根因**：`scene` 的 `model` 包装层对工厂注册的自定义控件存在兼容性问题。内置控件（label、button、sidebar）通过 `register_builtin_controls()` 注册，工作正常。但通过 `factory_impl<T>` 注册的自定义控件，在 `model::handle_event()` 或 `model::render()` 中触发访问违例。

**临时方案**：自定义控件不加入 scene 控制列表，作为独立对象手动管理渲染和事件：
```cpp
file_list_ = new FileListWidget();  // 不通过 scene.add_control
// 手动渲染：begin_frame() → scene.render() → file_list_->render() → end_frame()
// 手动事件：add_global_event_listener 中转发
```

### 9.2 font_manager::get_default_font() 可能返回 nullptr

**问题**：`font_manager::instance().get_default_font()` 在 `device_` 未设置时返回 `nullptr`。所有自定义控件的 `render()` 在使用 `draw_text` 前必须检查字体指针，否则访问违例。

**影响范围**：sidebar、FileListWidget 等控件在首次渲染时若字体不存在则崩溃。`test_window_ui.cpp` 已通过 `if (font)` 保护，但其他使用 `get_default_font()` 的控件可能未加保护。

### 9.3 http_client 连接池状态污染

**问题**：`network::api::http_client` 默认启用连接池复用（`keep_alive = true`）。服务端可能在两次请求之间关闭空闲连接。客户端复用已关闭的连接时抛出 `"HTTP: Failed to receive response"`，后续所有 API 请求均失败。

**修复**：每次 API 调用前重建 `http_client`（见 `reset_http_client()`），设置 `keep_alive = false`。

### 9.4 自定义控件工厂注册时机

`factory_registry` 的 `register_builtin_controls()` 有静态守卫（只执行一次）。自定义控件工厂必须在第一次 `add_control` 调用之前注册，否则在 `register_builtin_controls()` 已执行后注册无效。

**影响**：`control_type::list_view` 在内置注册表中不存在，需要手动注册 `factory_impl<FileListWidget>`。但即使注册成功，仍存在 9.1 的兼容性问题。

### 9.5 状态追踪

| 问题 | 状态 | 优先级 |
|------|------|--------|
| 9.1 自定义控件 model 包装兼容性 | 🔴 待修复 | P1 |
| 9.2 font_manager 返回 nullptr | 🟢 有临时保护 | P2 |
| 9.3 http_client 连接池状态污染 | 🟢 已规避（reset_http_client） | P2 |
| 9.4 自定义控件工厂注册时机 | 🟢 已记录 | P3 |

---

## 十、DX12 UI 出图链路接通 + demo 重构（2026-09-11，里程碑A，v1.14.17）

### DX12 UI 出图接通
此前 DX12 适配器走 RHI-only 模式但不出图（`rhi_output_ready()` 对 DX 返回 false、flush 丢弃顶点；空根签名 vs HLSL `b0` → 管线创建 E_INVALIDARG）。本次接通后 DX12 能真正渲染 UI：
- **渲染器**（`rhi_ui_renderer`）：RHI-only 模式下全面守卫裸 GL 调用；DX 批次纹理跟踪去 GL 化（ID3D12Resource* 句柄 + 注册表）；1x1 白纹理；`flush_batch_rhi` 接通 DX 录制全链路；字体图集纹理路径仅 DX12 启用（GL legacy per-glyph 路径行为不变）。
- **DX12 侧配套**：反射式图形根签名（b0 根常量 + t0 SRV 表 + s0 采样器）、输入布局按 VS 反射语义匹配、`dx12_texture` 懒建 SRV + 真实 `upload_data()`、回缓冲 COMMON→PRESENT 状态机、`begin/end_ui_render_pass`、`bind_graphics_texture` 描述符表绑定、`rhi::vertex_format::unorm8x4`。关键文件详 `docs/rhi_dev_log.md` 同名小节。
- **已知遗留**：SDF 圆角矩形/SDF 文本降级几何三角化；scissor 仅维护栈未下发；每批次 submit_and_wait（正确性优先）；图集增长旧句柄可能悬空（回退白纹理不崩溃）。

### demo 重构（`tests/ui/window_ui_demo.cpp`）
- 后端选择：std::cin 阻塞输入 → **命令行参数优先**（`1|2|3`、`--backend=N`、`--sdl2/--gl/--dx12`），无参数弹**非阻塞菜单**（`_kbhit`/`_getch` 轮询，5 秒超时默认 SDL2，ESC 取消）。
- **删除 SEH 兜底**（`__try/__except`、rhi_initialize_guard、excpt.h）：DX12 已走 RHI-only 原生 HLSL，初始化失败由适配器干净回退。
- RHI 主循环：有限 180 帧自动退出 → **交互循环 + ESC/关闭窗口退出**（事件经 window_manager 统一 SDL 路由）。

### 验证
window_ui_demo 与 test_rhi_dx12 编译通过；声明式/主题/无边框/dock 等非交互回归通过；GL 路径行为逐行等价（仅加守卫分支）。

## 十一、字体渲染修复 + GL自绘标题栏 + 文本坐标对齐（2026-09-11）

### 字体渲染根因排查与修复

**GL 字形消失**：`rasterize_glyph` 中 `pack_glyph` 在 GL 下也成功（纯 CPU 操作），但 `fill_glyph_from_data` 中 `is_dx=false` 跳过图集路径，`legacy_gl_texture_id` 也为空 → `glyph.texture=nullptr` → 字形不绘制。
- **修复**：`rasterize_glyph` 中先判断后端类型。GL 下跳过 atlas 打包，直接创建 per-glyph GL 纹理；DX12 下走图集路径。

**DX 字体 null（font=0）**：`font_manager` 是全局单例，`get_default_font()` 在 `device_` 未就绪时缓存了 null 结果，后续即使 device 已设置也永远返回 null。同时 `create_default_font` 在 `load()` 失败时仍返回非 null 的空壳对象。
- **修复**：`get_font()`/`get_default_font()` 检测缓存中的 null 条目并清除重试；`create_default_font` 在 `load()` 失败时返回 `nullptr`。

**DX12 GL UB**：`cleanup()` 无条件调用 `glDeleteTextures`（DX12 无 GL 上下文，属未定义行为）；`rasterize_glyph` preload 阶段（无设备）创建 GL 纹理（DX12 无法使用）。
- **修复**：`cleanup()` 增加 `gl_available` 检查；`rasterize_glyph` else 分支增加 `gl_available` 检查，无设备时不创建 GL 纹理。

**on_resize 未传播**：`window_context::on_resize()` 仅更新 scene，未更新 adapter → 渲染器 viewport/projection 不更新。对比 SDL2 路径有双路径更新（adapter + scene）。
- **修复**：`on_resize` 先传播到 adapter（`m_adapter->on_resize(w, h)`），再更新 scene。

### GL 自绘标题栏
GL/RHI demo 原无标题栏（`SDL_WINDOW_BORDERLESS` 无 OS 标题栏，也未调用 `init_titlebar`）。
- **修复**：在 `register_window` 后调用 `scene::init_titlebar()` 设置标题栏主题，复用 `window_titlebar` + `ui_renderer` 接口，零新增维护成本。`content_viewport()` 自动扣除标题栏高度。

### 文本 Y 坐标对齐
label/button/checkbox/dropdown/text_display 的 `draw_text` 使用 `font_size` 估算文本高度居中，但实际字形渲染还叠加 stb_truetype 的 `y_offset`，导致文本偏上。
- **修复**：用 `get_ascent() + get_descent()` 计算真实文本高度，替代 `font_size` 估算。与 SDL2 的 `TTF_SizeText` + ascent 对齐行为一致。

### 涉及文件
| 文件 | 改动 |
|------|------|
| `rhi_ui_font_impl.cpp` | GL/DX 分支逻辑 + cleanup UB 修复 + preload GL 检查 |
| `font_manager.h` | 缓存 null 检测 + 重试 |
| `rhi_ui_device.h` | `create_default_font` 失败返回 nullptr |
| `window_context.cpp` | `on_resize` 传播到 adapter |
| `window_ui_demo.cpp` | label height 声明 + 自绘标题栏 |
| `label.h` / `button.h` / `checkbox.h` / `dropdown.h` / `text_display.h` | 文本 Y 坐标用 ascent+descent 居中 |

## 十二、声明式 T3：主题切换失效刷新（${pal} 令牌重算回填）（2026-11-30）

### 背景

`theme_resolver.cpp` 的 `add_theme_listener` / `remove_theme_listener` 在 S0 已实现且被
`test_theme_tokens` 验证（切换时 palette 已最新、回调被通知），但**零消费者**：已挂载的
声明式树上以 `${pal.*}` 取色的控件停留在旧颜色，直到重新 mount。

### 实现

**「属性 ← 令牌」反向索引**（`include/UI/declarative/data_binding.h`，与 T2 的
`binding_index` 对称）：

- `token_binding_entry{node, property, raw_value}` + `token_binding_index`（令牌名 → 条目）；
- `build_token_binding_index`：纯函数只读遍历，仅登记「颜色属性键（bg/fg 两组）且值确为
  令牌（`${pal.xxx}` 或裸令牌名）」的条目；`#RRGGBB` 等字面量**不登记**，保证硬编码
  颜色不受主题切换影响；
- `token_index_detail`：颜色属性键集合的唯一定义处，`set_state` 与 `refresh_theme` 共用，
  消除 `"bg"`/`"color"` 字面量多 TU 漂移（语义与 compiler 的 `k_bg`/`k_fg` 一致）。

**view 侧**（`include/UI/declarative/view.h` / `src/ui_core/declarative/view.cpp`）：

- 新增公开方法 `refresh_theme()`：遍历令牌索引 → `resolve_property_color(raw_value)` 对最新
  palette 重算 → 与 `get_background_color()`/`get_text_color()` 比对 → **有变化才 setter
  回填**（幂等）；`root_model()==nullptr` 静默无操作；
- `mount()` 构建索引并 `add_theme_listener` 订阅，回调捕获 `m_reg` 的 **`weak_ptr`**，
  `lock()` 成功后调 `live->refresh_theme()`；
- `detach()` 统一退订（`~view` 与 `unmount` 共用，id 置 0 幂等）；移动构造/移动赋值把
  `m_token_bindings`/`m_theme_listener` 一并搬迁、`m_reg->live` 重定向到新地址、旧对象
  订阅 id 置 0（不重复退订）。

**顺手修掉的隐患**：`scene` 先于 `view` 析构（多窗口）时 `m_root_model` 已悬垂，此前
只有 `detach`/`unmount` 经存续令牌防护；T3 的 `refresh_theme` 新增同源防护
（`if (m_scene && m_reg && !m_reg->scene_token.lock()) return;`），避免主题切换回调
解引用已销毁 scene 的控件。此为**静默 UB 修复**（释放块仍可读，不加防护不崩溃，
故新增用例只能作为无崩溃回归护栏，与既有测试 16 同约定）。

**重绘**：引擎为每帧 `render_all()` 即时模式，改颜色属性即生效，无需 invalidate /
dirty 接口（`control_base` 与 `scene` 均无此类 API）——未触碰控件库与 backend。

### 测试与验证

`test_window_ui_declarative` 22 → **32** 全绿；`test_theme_tokens` 7/7、
`test_declarative_basic` 11/11、`test_declarative_layout` 24/24、
`test_declarative_async` 8/8、`test_frameless_window` 8/8 均无回归。

构建需 `CL=/DSDL_MAIN_HANDLED`（`text_input.h:14` 在 `#include <SDL2/SDL.h>` 前未
`#define SDL_MAIN_HANDLED`，既有缺陷，非本次引入）。

### 涉及文件

| 文件 | 改动 |
|------|------|
| `include/UI/declarative/data_binding.h` | 新增 `token_binding_entry` / `token_binding_index` / `build_token_binding_index` / `token_index_detail` |
| `include/UI/declarative/view.h` | 新增 `refresh_theme()` 公开方法与 `m_token_bindings` / `m_theme_listener` 私有成员 |
| `src/ui_core/declarative/view.cpp` | `mount` 构建索引 + 订阅；`refresh_theme` 实现；`detach`/`unmount`/移动语义退订与搬迁 |
| `tests/ui/test_window_ui_declarative.cpp` | 新增 10 例（令牌索引 1、颜色通道 3 例、主题切换 4 例、手动刷新/生命周期 1 例、移动赋值 1 例） |
| `docs/开发手册/ui/Window/declarative/theme_tokens.md` | **新建**（模块定位/令牌解析/失效订阅/失效刷新/行为约定/非目标） |
| `docs/开发手册/ui/Window/declarative/view.md` | 新增 §4 主题失效刷新；§5/§6 补令牌刷新限制 |
| `docs/开发手册/ui/Window/declarative/data_binding.md` | 新增 §4 令牌反向索引；目录与定位表同步 |

