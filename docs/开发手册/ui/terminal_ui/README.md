# Terminal UI 模块开发手册

> **版本**: v1.0.0 | **最后更新**: 2026-08-21 | **状态**: 生产就绪

## 概述

Terminal UI 是 My_lib 的**纯头文件终端界面子系统**，基于 Canvas 字符格渲染
（ANSI 转义序列），支持 UTF-8/CJK、差异渲染、主题、动画与交互式控件。

与 Window UI 的关系：
- **架构对齐**：终端控件体系采用与 Window `control_base` 一致的 **Mixin 组合 + CRTP**，
  属性 API 命名完全对齐（便于跨端控件迁移与统一认知）；
- **渲染异构**：终端 `render(canvas&)` 面向字符格画布，与窗口像素渲染（`render(ui_renderer*)`）
  本质不同，各自独立实现；
- **统一描述层**：`ui::widget` 统一控件树（控件文本）模块将同一份 HTML 控件文本翻译为
  窗口或终端两套构型（终端入口 `ui::terminal::html::load_terminal`）。

## 目录结构

```
include/UI/Terminal/
├── types.h            # point/size/rect/cell_flags/对齐/边框/填充等基础类型
├── text_utils.h       # UTF-8/32 编解码、宽度计算、截断
├── color.h            # terminal_color（16/256/RGB/Hex）+ 内置主题配色
├── canvas.h           # 字符格画布：单缓冲差异渲染、全局背景色、图形/文本原语
├── primitives.h       # 高级绘制：对齐/多行文本/进度条/表格/阴影/按钮/分隔线/复选框/单选框
├── i18n.h             # tr()/tr_format() 文本翻译
├── theme.h            # terminal_palette + terminal_theme_manager（运行时切主题）
├── animation.h        # easing 缓动 + tween 补间（帧驱动）
├── terminal_ui.h      # terminal_ui_manager 单例：初始化/原始模式/按键/终端尺寸
├── control/
│   ├── control.h          # 控件聚合入口
│   ├── mixin/             # Mixin 组合（对齐 Window control/mixin/）
│   │   ├── property_mixin.h   # 基础属性：text/name/bounds/visible/enabled/focused
│   │   ├── style_mixin.h      # 样式：背景色/文本色/边框
│   │   ├── layout_mixin.h     # 布局：stretch_mode/anchor/on_parent_resize
│   │   ├── event_handler.h    # 按键处理
│   │   ├── hierarchy_mixin.h  # 层级：children()（基类真实持有）
│   │   ├── animation_mixin.h  # 动画：tween 容器统一推进
│   │   └── mixin_entry.h      # 组合入口
│   ├── widget.h          # terminal_widget（Mixin+CRTP 基类）+ terminal_panel 容器
│   ├── widgets.h         # 控件集：label/button/checkbox/progress_bar/slider/dropdown/status_bar/text_input/list_view/tree_view
│   ├── text_input.h      # 独立文本输入（密码/验证器/光标，raw 模式）
│   ├── spinner.h         # 加载指示器（帧动画）
│   ├── list_view.h       # 列表视图（单选/多选/滚动）
│   ├── tree_view_terminal.h # 树形视图（展开折叠/键盘导航）
│   └── interactive_menu.h   # 交互式菜单（方向键/快捷键）
└── html/
    └── terminal_html.h   # HTML 控件文本 -> 终端控件树（渲染/焦点/按键）
```

## 核心架构：Mixin 组合 + CRTP

`terminal_widget` 组合六个 Mixin（CRTP），职责与 Window `control/mixin/` 一一对应：

```cpp
class terminal_widget
    : public mixin::property_mixin<terminal_widget>   // 基础属性
    , public mixin::style_mixin<terminal_widget>      // 样式管理
    , public mixin::layout_mixin<terminal_widget>     // 布局响应
    , public mixin::event_handler<terminal_widget>    // 按键处理
    , public mixin::hierarchy_mixin<terminal_widget>  // 层级结构
    , public mixin::animation_mixin<terminal_widget>  // 动画系统 {
public:
    virtual void update(int delta_ms);   // 驱动 animation_mixin 的 tween
    virtual void render(canvas& cvs) = 0;
    virtual bool handle_key(int key);
    virtual bool is_focusable() const;
    void add_child(const terminal_widget_ptr&);
    terminal_widget* find_by_name(const std::string&) const;
    void for_each(const std::function<void(terminal_widget&)>&);
    terminal_widget* focused_widget();
    void collect_focusable(std::vector<terminal_widget*>&);
    const terminal_palette& palette() const;
};
```

**属性 API 与 Window 对齐**：`set_text/get_text`、`set_name/get_name`、
`set_position/get_x/get_y`、`set_size/get_width/get_height`、`set_bounds/get_bounds`、
`set_visible/is_visible`、`set_enabled/is_enabled`、`set_focused/is_focused`、
`set_background_color/set_text_color`、`set_stretch_mode/get_stretch_mode`、
`is_focusable()`。

**注意**：`hierarchy_mixin` 的 `children()` 默认返回 static-empty 占位（Window 叶节点
技巧）；`terminal_widget` 作为所有控件的唯一基类，必须**真实持有子控件列表**并
override `children()`，否则所有子控件会写入同一静态向量导致无限递归/栈溢出。

## 控件体系

| 控件 | 类 | 说明 |
|------|----|------|
| 面板/容器 | `terminal_panel` | 可选边框+标题，absolute/vertical/horizontal 布局 |
| 标签 | `terminal_label` | 单行/多行、对齐 |
| 按钮 | `terminal_button` | 按下动画 + `on_click` |
| 复选框 | `terminal_checkbox` | 勾选动画 + `on_change` |
| 进度条 | `terminal_progress_bar` | 数值平滑过渡动画 |
| 滑块 | `terminal_slider` | 左右调节 + 数值动画 |
| 下拉 | `terminal_dropdown` | 选项列表 + 展开动画 |
| 状态栏 | `terminal_status_bar` | 底部文本 |
| 文本输入 | `terminal_text_input` | 光标/编辑键/placeholder/password |
| 列表 | `terminal_list_view` | 包装 `list_view` |
| 树 | `terminal_tree_view` | 包装 `tree_view_terminal` |

独立控件（不依赖 `terminal_widget`）：`interactive_menu`、`text_input`（raw 模式）、
`spinner`、`list_view`、`tree_view_terminal`。ai_cli 等既有使用者基于这些独立控件，
**不受 `widget`/`widgets` 重构影响**。

## 主题系统

```cpp
terminal_theme_manager::instance().set_theme(terminal_palette::ocean());
terminal_theme_manager::instance().set_theme_by_name("monokai");
```

内置：`opencode`（默认）/ `minimal` / `light` / `ocean` / `monokai`。
控件默认从 `palette()` 取色，可用 `set_theme_override()` 覆盖单个控件。

## 动画系统

```cpp
float v = apply_easing(easing::ease_out_back, t);   // 缓动
tween tw; tw.start(0, 1, 200, easing::ease_in_out);  // 补间
if (tw.update(16)) { ... }
```

内置缓动：`linear/ease_in/ease_out/ease_in_out/ease_out_back/bounce`。
按钮按下、勾选、进度/滑块平滑、下拉展开均已接入帧动画。

## HTML 控件文本解析

```cpp
#include <UI/Terminal/html/terminal_html.h>
using namespace ui::terminal::html;

auto result = load_terminal(R"(
    <window width="80" height="24" theme="ocean">
        <panel id="main" title="主面板">
            <button id="ok" text="确定" x="2" y="2" width="10" height="3"/>
        </panel>
    </window>
)", ui::widget::ui_target::terminal);

if (result.ok()) {
    terminal_document doc = std::move(result.value());
    canvas cvs(doc.width, doc.height);
    doc.render(cvs);
    doc.handle_key('\t');            // Tab 焦点切换
    doc.find_as<terminal_button>("ok")->set_on_click(...);
}
```

- 根标签 `<window>`/`<terminal>`/`<panel>`/`<container>` 均可；`<window>` 写法的布局
  也可显式解析为终端 UI（目标覆盖）；
- `terminal_document`：渲染/焦点导航（Tab）/按键转发/按名查找/按类型查找（`find_as`）；
- 使用需链接 `mylib_parser`（HTML -> DOM -> 统一控件树，通常经 `mylib_ui_core`）。

## 可视化验证

终端为文本渲染，可视化验证以**文本快照**提供：
- `tests/ui/test_terminal_html_visual.cpp`：渲染到离屏 canvas 序列化为文本快照
  （跳过宽字符第二格 `U'\0'` 占位），断言关键内容/主题/布局（3 项）；
- `examples/visual_terminal_html.cpp`：非交互 ANSI 真彩渲染 + 快照 + `--theme` 切换。

## 测试

| 测试文件 | 说明 |
|----------|------|
| `test_terminal_ui.cpp` | canvas/primitives/管理器（8 项） |
| `test_terminal_spinner.cpp` / `test_terminal_list_view.cpp` / `test_terminal_tree_view.cpp` | 独立控件（11/17/18 项） |
| `test_ui_widget_tree.cpp` | 统一控件树模块（6 项） |
| `test_terminal_html.cpp` | HTML 解析/渲染/焦点/按键（7 项） |
| `test_terminal_html_visual.cpp` | 文本快照可视化验证（3 项） |

## 版本历史

| 版本 | 日期 | 主要变更 |
|------|------|----------|
| **v1.0.0** | 2026-08-21 | 终端控件体系重构为 **Mixin 组合 + CRTP**（对齐 Window `control_base`）；属性命名完全对齐；HTML 控件文本解析（`ui::terminal::html::load_terminal`）；主题（5 套）+ 动画（easing+tween）+ 控件集（11 种）+ 文本快照可视化验证；ai_cli 兼容确认 |
