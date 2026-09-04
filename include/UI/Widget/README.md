# 统一控件树（控件文本）模块 — Widget

> **版本**: v1.0.0 | **状态**: 生产就绪

## 概述

`ui::widget` 是 UI 模块下的**统一控件树（控件文本）模块**，独立于 终端(Terminal)
与 窗口(Window) 两套 UI 构型。它将界面布局以纯文本（HTML 风格）形式描述为
一棵后端无关的控件树，供 Window / Terminal 各自翻译为不同的控件构型——
即"同空间树解析为终端与 window 两套不同的 ui 构型"。

```
HTML 控件文本 ──parse_html──▶ widget_tree（统一控件树）
                                  │
                  ┌───────────────┴───────────────┐
                  ▼                               ▼
         window 映射逻辑                   terminal 映射逻辑
        ui::html::load_scene            ui::terminal::html::load_terminal
        （窗口控件树）                     （终端控件树，渲染到 canvas）
```

## 文件结构

```
include/UI/Widget/
├── widget_tree.h        # 统一控件节点 widget_node / 文档 widget_tree
│                        #   属性解析（int/float/bool/color）、HTML 序列化、目标推断
├── widget_factory.h     # 目标路由辅助：ui_target 解析 / resolve_target
└── widget_parser.h      # 声明 parse_html（实现在 src/ui_core/widget_parser.cpp）
```

## 核心类型

### widget_node — 统一控件节点

```cpp
struct widget_node {
    std::string tag;                            // 标签（如 "button"）
    std::map<std::string, std::string> attrs;   // 属性表
    std::string text;                           // 内联文本
    std::vector<widget_node_ptr> children;      // 子节点

    // 属性访问
    std::optional<std::string> attr("id");
    std::optional<int>    attr_int("width");
    std::optional<float>  attr_float("ratio");
    std::optional<bool>   attr_bool("visible");
    std::optional<uint32_t> attr_color("bg-color");  // 0xRRGGBBAA

    // 树操作
    widget_node_ptr add_child("label");
    widget_node_ptr find_by_id("ok");
    void walk(fn);                              // 深度优先遍历
    std::string to_html();                      // 序列化为 HTML 控件文本
};
```

### widget_tree — 统一控件树文档

```cpp
struct widget_tree {
    std::vector<widget_node_ptr> roots;
    widget_node_ptr root();               // 顶层根节点
    ui_target infer_target();             // 目标推断
    std::string to_html();                // 序列化为 HTML 文本
    size_t node_count();
};
```

### ui_target — 目标 UI 类型

```cpp
enum class ui_target { auto_, window, terminal };
```

路由规则（`widget_factory.h::resolve_target`）：
1. 调用方显式传入 `ui_target` 覆盖优先；
2. 其次读取根节点 `target="window"/"terminal"` 属性；
3. 最后依据根标签推断：`<window>` -> 窗口，`<terminal>` -> 终端。

### 解析与错误

```cpp
// HTML 控件文本 -> 统一控件树（实现在 src/ui_core/widget_parser.cpp）
widget_result<widget_tree> parse_html(std::string_view html);
// 错误枚举：widget_error{parse_failed, invalid_hierarchy, unknown_target}
```

## 使用示例

### 解析 + 推断目标

```cpp
#include <UI/Widget/widget_tree.h>
#include <UI/Widget/widget_factory.h>

auto tree = ui::widget::parse_html(R"(
    <window width="800" height="600">
        <button id="ok" text="确定" x="10" y="10" width="120" height="40"/>
    </window>
)");
if (tree.ok()) {
    auto target = ui::widget::resolve_target(tree.value());  // window
    // 也可强制覆盖：
    auto target2 = ui::widget::resolve_target(tree.value(), ui::widget::ui_target::terminal);
}
```

### 序列化为 HTML 控件文本

```cpp
ui::widget::widget_tree doc;
auto root = std::make_shared<ui::widget::widget_node>("terminal");
root->set_attr("width", "80");
root->add_child("button")->set_attr("text", "开始");
doc.roots.push_back(root);
std::string text = doc.to_html();   // 控件文本保存
```

## 与 Window / Terminal 的接入

| 后端 | 入口 | 说明 |
|------|------|------|
| Window | `ui::html::load_scene(sc, html)` / `load_control(html)` | 经统一控件树构建窗口控件树 |
| Window | `ui::html::save_scene(sc)` / `save_control(ctrl)` | 控件树 -> 统一控件树 -> HTML 文本 |
| Terminal | `ui::terminal::html::load_terminal(html, target)` | 经统一控件树构建终端控件树（含渲染/焦点/按键） |

两者均复用 `ui::widget` 模块解析 HTML 控件文本，各自的控件映射逻辑
（标签映射 / 属性应用 / 层级挂载）分别实现在 `UI/Window/html/` 与
`UI/Terminal/html/` 下。翻译各自独立，但终端控件体系已向 Window 靠拢：
终端 `terminal_widget` 采用与 Window `control_base` 一致的 **Mixin 组合 + CRTP**
架构（`UI/Terminal/control/mixin/`），属性 API 命名完全对齐，便于两套构型的
控件迁移与统一认知。

## 测试

- `tests/ui/test_ui_widget_tree.cpp`：统一控件树解析 / 序列化 / 目标推断（6 项）
- `tests/ui/test_terminal_html.cpp`：window 布局 -> 终端解析 / 渲染 / 焦点 / 按键（7 项）
- `tests/ui/test_terminal_html_visual.cpp`：可视化（文本快照）验证——渲染到离屏 canvas 并输出
  文本快照，断言关键内容 / 主题切换 / 布局一致（3 项）
- `tests/ui/test_ui_html_layout.cpp`：~~Window HTML 布局回归（13 项）~~（旧坐标快照机制已移除，测试已删，由 `tests/ui/test_html_semantic.cpp` 取代）

## 可视化验证

终端为文本渲染，可视化验证以文本快照形式提供（`test_terminal_html_visual`），
另有非交互验证程序 `examples/visual_terminal_html.cpp`（ANSI 真彩渲染 + 快照 +
`--theme` 主题切换），详见 [Terminal/README.md](../Terminal/README.md)。
