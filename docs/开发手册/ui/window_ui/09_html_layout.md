# Window UI 模块：旧坐标快照 HTML 机制（已废弃）

> **已废弃（2026-09-03）**：旧「坐标快照」型 HTML 文本化布局保存/加载器及 JS 动画桥已被
> 声明式机制取代，相关源码、头文件与测试已全部删除。本页仅作历史记录与迁移指引。

---

## 1. 状态

旧「坐标快照」HTML 机制已被 **`ui::declarative::semantic`（`html_semantic`）+ `js_binding`**
取代，并已完成删除，**不再提供任何构建产物/头文件/编译接口**：

- 删除源码：`src/ui_core/ui_html_loader.cpp`、`ui_html_serializer.cpp`、`js_animation_bridge.cpp`
- 删除头文件：`include/UI/Window/html/` 下 `ui_html_loader.h`、`ui_html_serializer.h`、
  `ui_html_error.hpp`、`ui_html_mapping.h`、`js_animation_bridge.h`
- 删除测试：`tests/ui/test_ui_html_layout.cpp`、`test_ui_html_visual.cpp`、`test_ui_html_js_animation.cpp`

## 2. 迁移指引

旧机制基于「硬编码坐标快照」（`<window>` 内 `x/y/width/height` 属性），布局僵硬且依赖命令式
控件组装。请改用声明式入口：

| 旧能力 | 新机制 |
|--------|--------|
| HTML 文本化布局保存/加载（`ui::html::load_scene/save_scene`） | `ui::declarative::semantic`（`include/UI/declarative/html_semantic.h`）：语义 HTML（`<column>/<row>/<button>/<label>/...`，含 `gap/padding/flex/align/margin` 布局属性与 `${pal.xxx}` 主题令牌）→ `ui_node` 声明树 → 同一 `compiler` + `box_solver` 布局求解 |
| JS 动画桥（`js_animation_bridge`：`set_style/animate/on_click`） | `ui::declarative::js_binding`（`include/UI/declarative/js_binding.h`）：`js:expr` 声明式 JS 绑定（`bind` / `bind_shared`） |

详细用法见 **[`10_declarative.md`](10_declarative.md)**（S4：HTML 语义声明 + JS 声明式绑定）。

---

## 3. 历史（旧机制归档前版本快照）

旧版本（v3.10.0 / v4.6.0）曾提供将控件树保存为 HTML 并回读的「坐标快照」能力：

- `ui_html_mapping.h`：HTML 标签 ↔ `control_type` 映射、Mixin 属性 ↔ 控件风格同步
- `ui_html_serializer.h/.cpp`：控件树 → HTML 字符串/文件
- `ui_html_loader.h/.cpp`：HTML 字符串/文件 → 控件树
- `ui_html_error.hpp`：统一错误码 `ui::html::error` + `ui_html_result<T>`
- `js_animation_bridge.h/.cpp`：JS 指令 → Window UI 补间动画

该机制存在硬编码坐标、依赖旧命令式控件组装、双重实现维护成本等缺陷，现已被
`html_semantic` + `js_binding` 的**语义声明/绑定** 架构完全取代并删除。

> 统一控件树（`ui::widget`，`include/UI/Widget/`）仍保留：它是与窗口/终端两套构型解耦的
> 「控件文本」模块，Window 的 HTML 语义入口与终端的 `load_terminal` 仍共用其解析基础。