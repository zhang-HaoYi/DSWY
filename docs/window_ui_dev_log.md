# Window UI 开发记录

> **整合日期**: 2026-06-21
> **来源文件**: `window_ui_code_review_2026-06-16.md`, `test_window_ui_阻断性问题.md`, `window_multi_window_plan.md`, `window_titlebar_deps.md`, `sidebar_dock_design.md`, `ui_window_layout_stretch.md`, `html_ui_loader_design.md`

---

## 一、审查报告（已完成 🟢）

**来源**: `window_ui_code_review_2026-06-16.md`

### 审查范围
代码审查 + 文档审查 + 资源生命周期分析，覆盖 `include/UI/Window/` 全部头文件、`src/ui_core/` 全部源文件。

### 模块规模
| 指标 | 数值 |
|------|------|
| 头文件数 | ~60 |
| 源文件数 | 4（多窗口系统）+ 后端实现 |
| 控件类型 | 20+ |
| 后端 | SDL2（完整）、RHI（部分） |
| 主题 | 4（Fluent Dark/Light, Material Dark/Light） |

### 已完成修复

**P0 阻断性（3项全部修复 ✅）**：
1. **Phase B 崩溃** — `theme_manager::init()` 保护 + `set_borderless()` 安全重建 + Scene 5 事件类型修正
2. **clipboard Shell 注入** — `system()` → `popen()` 安全管道写入
3. **SDL_TEXTINPUT 路由缺失** — 移除 early return，基于 `m_focused` 直接路由

**P1 高优先（4项全部修复 ✅）**：
1. clipboard Unicode — `CF_TEXT` → `CF_UNICODETEXT`
2. text_editor 渲染顺序 — 选择区域背景绘制提前到文本绘制之前
3. font_manager 静态析构 — `shutdown_all()` 中添加显式 `clear()`
4. set_borderless 渲染器悬垂 — 重建前先 `m_device.reset()`

**P2（4/5 修复，1项单独PR）**：
1. image 控件裸指针 → `shared_ptr<ui_texture>`
2. device 计数器递减 — 析构回调递减计数
3. 文档-代码一致性 4 处修复
4. rhi_ui_texture `create_texture` 返回 `unique_ptr`

**P3 长期优化（6/7 完成）**：
1. ✅ P3-7: 字符度量抽象层 `text_metrics.h`（消除 12 处硬编码字符宽度）
2. ✅ P3-5: 子控件遍历接口 `children()`/`for_each_child()`/`find_child()`
3. ✅ P3-4: TAB 焦点导航 `scene::navigate_focus()`
4. ✅ P3-2: SDL 耦合解耦 `event_converter.h` + `sdl2_event_converter.h`
5. ✅ P3-3: Mock 渲染器 `mock_renderer.h`（无窗口控件单元测试）
6. ✅ P3-1: text_editor 6 功能（查找替换/自动缩进/括号匹配/多光标/代码片段/小地图）
7. ⏭️ P3-6: popup 多实例 / split_panel 完善（长期优化）

### 待完成项
- **P2-3**: model/control_base 职责分裂（架构重构，建议单独 PR）
- **RHI Phase 4d** 命令抽象
- **RHI 文本渲染缩放失真** + 临时方案 FIXME
- **RHI 文本对齐/自动换行**
- **主题动画代码被 HACK 禁用**

### 资源生命周期改进方案
核心原则：资源所有者 = 唯一释放者，通过 RAII 链自动析构。
- 方案 A: RAII 链自动释放（已实施）
- 方案 B: `ui_texture`/`ui_font` 引用计数化（部分实施）
- 方案 C: `font_manager` 生命周期绑定 `window_manager`（已实施）
- 方案 D: `set_borderless()` 安全重建（已实施）

---

## 二、Phase B 崩溃分析（已解决 🟢）

**来源**: `test_window_ui_阻断性问题.md`

### 症状
`test_window_ui.exe` Phase B 场景 2 按 T 键（主题切换）或 B 键（无边框切换）崩溃。

### 根因（已修复）
1. `theme_manager::init()` 未在 Phase B 前调用 → `m_themes` 为空时越界
2. `SDL_SetWindowBordered()` 重建渲染器后 `m_device`/`m_ui_renderer` 悬垂
3. Scene 5 事件类型错误（`SDL_MOUSEMOTION` → `ui_event::mouse_down` 应为 `mouse_move`）

### 修复方案
- Phase B 开头加 `theme_manager::get().init()` 保护
- `set_borderless()` 重建前先 `m_device.reset()`，重建后重新创建 device
- 修正 Scene 5 事件类型

---

## 三、多窗口系统设计（已完成 🟢）

**来源**: `window_multi_window_plan.md`

### 架构设计
```
window_manager (全局单例)
    ├─ unordered_map<uint64_t, unique_ptr<window_context>>
    ├─ process_events()     ← 单事件泵 SDL_PollEvent
    ├─ update(dt)           ← 遍历 window_context drain_events
    ├─ render_all()         ← 遍历 window_context render
    └─ shutdown_all()       ← 逆序关闭
```

### 实施进度
| Phase | 内容 | 状态 |
|-------|------|------|
| Phase 1 | 窗口 ID + 窗口属性扩展 | ✅ 完成 |
| Phase 2 | window_context + 场景绑定 + 事件路由 | ✅ 完成 |
| Phase 3 | window_manager 单例 + 单事件泵 | ✅ 完成 |
| Phase 4 | 窗口主题 + 跨平台自绘标题栏 | ✅ 完成 |

### 关键设计决策
| 决策项 | 结论 |
|--------|------|
| Window ID | 复用 `uid::UID`，薄封装 |
| 事件泵架构 | 单事件泵 + window_context 事件队列（逻辑独立） |
| 自绘标题栏 | 不使用系统标题栏时，跨平台统一外观风格 |
| 窗口主题 | 与 `theme_manager` 互补：theme_manager 管控件，window_theme 管窗口壳 |
| 优先后端 | SDL2 优先，RHI 跟进 |

---

## 四、标题栏隐藏依赖（已修复 🟢）

**来源**: `window_titlebar_deps.md`

### 隐藏依赖清单（7项）

| # | 依赖 | 严重度 | 状态 |
|---|------|--------|------|
| 1 | `get_font()` 返回 nullptr | 崩溃阻断 | ✅ 已修复 |
| 2 | `bounds_` 未设置 | 功能失效 | ✅ 已修复 |
| 3 | 默认主题色几乎不可见 | 可用性 | ✅ 已修复 |
| 4 | `handle_event()` 依赖 window_manager + window_id | 崩溃阻断 | ✅ 已修复 |
| 5 | is_dragging 与 hover 状态未重置 | 功能异常 | ✅ 已修复 |
| 6 | 按钮图标用 draw_line 无法缩放 | 体验 | ⏭️ 临时方案 |
| 7 | 字体大小硬编码 | 体验 | ✅ 已修复（text_metrics） |

### 当前状态
`test_window_ui.cpp` 场景4 已弃用 `window_titlebar` 类，改为手动 `draw_rect`/`draw_text` 绘制 + 手动事件处理（临时方案）。

---

## 五、Sidebar 与 Dock 停靠系统设计（进行中 🟡）

**来源**: `sidebar_dock_design.md`

### 设计方向
- 扩展 `panel`：实现文档承诺但代码未实现的功能（`set_collapsible()` / `add_child()`）
- 多级嵌套：sidebar 支持多级分组，类似 VS Code 资源管理器
- Dock/停靠支持：面板可停靠到窗口四边，支持拖拽脱离浮动
- 双边缘拖拽：sidebar 左右两侧都可拖拽调整宽度

### 四阶段路线图

#### 阶段 1：Panel 基础能力完善 ✅ 已完成
- `add_child()` / `remove_child()` / `clear_children()` / `children()` 重写
- `set_collapsible()` / `set_collapsed()` / `toggle_collapsed()`
- 折叠模式只渲染标题栏 + 折叠指示器

#### 阶段 2：Sidebar 侧边栏控件 ✅ 已完成
- `sidebar.h` 新增：现代化侧边栏控件（~750行 header-only）
- `sidebar_section` 递归嵌套结构 + `sidebar_item` 导航项 + `sidebar_tab` Tab 页
- 双边缘拖拽（左/右均可调整宽度）+ 滚动条 + 搜索过滤 + 键盘导航
- 折叠为图标模式（`collapse_to_icons()`）+ Tab 栏切换 + 单选激活回调
- `sidebar_style` 内嵌结构，20 个颜色字段，`apply_theme()` 从 `theme_palette` 解析

#### 阶段 3：TreeView 树形控件 ⏳ 待实现
- 通用树形视图控件，适用于文件树、大纲视图等场景
- 独立于 sidebar，保持通用性

#### 阶段 4：Dock 停靠系统 ⏳ 待实现
- `dock_manager`（场景级管理器）
- `dock_zone`（停靠区域检测）+ `dock_preview`（停靠预览渲染）
- `floating_panel`（浮动面板）+ 布局保存/加载（JSON）

### 测试计划
- Panel 扩展：8 项单元测试
- Sidebar 基础：20 项单元测试
- TreeView：6 项单元测试
- 可视化测试：场景 11-19

---

## 六、窗口自适应拉伸布局引擎（已完成 🟢）

**来源**: `ui_window_layout_stretch.md`

### 问题
当前窗口 resize 后事件被丢弃，所有控件保持绝对像素位置不变。

### 方案选择
- ❌ 放弃 Canvas 缩放方案（文字位图模糊，控件不重排）
- ✅ 采用布局重算引擎方案（原生渲染质量，控件正确重排）

### 核心设计

#### 布局模式
```cpp
enum class stretch_mode : uint8_t {
    manual,      // 手动定位（默认）
    fill,        // 填满可用区域
    fill_h,      // 水平填充
    fill_v,      // 垂直填充
    anchor,      // 锚点定位
};
```

#### 新增 API
- `control_base::on_parent_resize(rect)` — 父容器通知子控件可用空间变化
- `container::layout_children(depth)` — 遍历 children 调用 `on_parent_resize`
- `container::get_content_rect()` — 返回内容区边界（panel 重写减标题栏）
- `scene::on_resize(w, h)` — 窗口 resize 时触发布局传播

#### split_panel 比例化改造
- 底层存储从 `int split_position_` 改为 `float split_ratio_`
- 旧接口 `get_split_position()`/`set_split_position(int)` 透明转换，兼容旧代码

### 文件变更清单
| 文件 | 操作 | 预估代码量 |
|------|------|-----------|
| `control/base.h` | 修改 | ~40 行新增 |
| `scene.h` | 修改 | ~18 行新增 |
| `container.h` | 修改 | ~30 行新增 |
| `panel.h` | 修改 | ~20 行新增 + ~15 行修改 |
| `sidebar.h` | 修改 | ~12 行新增 |
| `scroll_list.h` | 修改 | ~10 行新增 |
| `toolbar.h` | 修改 | ~18 行新增 |
| `window_context.cpp` | 修改 | ~2 行修改 |
| `window_manager.cpp` | 修改 | ~5 行修改 |
| `test_window_ui.cpp` | 修改 | ~70 行新增 |
| **合计** | | **~220 行新增 + ~35 行修改** |

### 测试计划（A7 组 — 11 项）
验证 fill/manual/container递归/panel内容区/比例保持/API兼容/锚点/边距/深度保护等。

### 实现步骤（9步）
1. 基础类型 + control_base 扩展
2. scene 事件修复
3. window_context + window_manager 路由
4. container 布局传播
5. panel 适配
6. split_panel 比例化改造
7. sidebar/scroll_list/toolbar 适配
8. 单元测试 (A7 组)
9. 集成手动验证

---

## 七、HTML UI Loader 设计（设计阶段 🟡）

**来源**: `html_ui_loader_design.md`

### 目标
为 Window UI 框架添加 HTML 文件解析功能，支持声明式 UI 布局。

### 核心价值
- 声明式 UI：用 HTML 描述界面结构
- 前后端分离：UI 结构在 HTML 中维护，逻辑在 C++ 中处理
- 快速迭代：热重载支持开发时即时预览

### 架构
```
html_scene_loader
  ├─ load_from_file / load_from_string
  ├─ reload() → 重建控件树 + 自动重绑事件
  ├─ bind_event → set_event_callback()
  ├─ get_form_data()
  └─ set_variable()
```

### 实施状态
方案设计 + 实现全部完成 ✅

### 实施步骤（9步）— 已全部完成 ✅
1. ✅ 基础类型 `stretch_mode` + control_base 扩展
2. ✅ scene 事件修复（`on_resize` + `layout_all_controls`）
3. ✅ window_context + window_manager 路由（`drain_events` 拦截 `window_resize`）
4. ✅ container 布局传播（`get_content_rect` + `layout_children`）
5. ✅ panel 适配（`on_parent_resize` 覆写）
6. ✅ split_panel 比例化改造（`split_ratio_` + 向后兼容）
7. ✅ sidebar/scroll_list/toolbar 适配（基类默认实现足够）
8. ✅ 单元测试 (A10 组 — 11 项)
9. ✅ 集成编译验证（mylib_ui_core + mylib_ui_rhi + test_window_ui）
