# UI 统一控件树：控件体系结构评审与统一方案

> **日期**: 2026-08-21 | **类型**: 设计评审（未实施） | **状态**: 待审阅
> **背景**: 上一轮实现了 `ui::widget` 统一控件树（控件文本）模块，Window 与 Terminal
> 两套 UI 均可把同一份 HTML 控件文本翻译为各自的控件树。评审确认：**统一目前只体现在
> "描述层"（HTML 文本 -> 统一树），未体现在"控件类/接口层"** —— 终端控件是独立新写的
> 一套类，与 Window 控件没有共享基类或公共接口。本文评审两套体系差异并给出统一方案。

> **决策更新（2026-08-21）**: 用户采纳"各自翻译 + 终端控件属性向 Window 靠拢，直至
> 转到 Mixin 组合 + CRTP"方向（不引入公共接口 `widget_iface`）。已完成：
> - 终端 `terminal_widget` 重构为 **Mixin 组合 + CRTP**（`control/mixin/`，
>   对齐 Window `control/mixin/` 六 Mixin 职责拆分）；
> - 属性 API 命名与 Window 完全对齐（`set_position/get_x/get_y`、`set_size/get_width/get_height`、
>   `set_background_color/set_text_color`、`is_focusable` 等）；
> - 翻译逻辑仍各自独立（Window `ui::html` / Terminal `ui::terminal::html`）。
> 本评审中"公共接口"方案不再实施，其余差异分析（§3、§5）保留作为后续参考。

---

## 1. 现状：两套控件体系的结构

### 1.1 Window UI 控件体系（`include/UI/Window/control/`）

- 基类 `control_base`（`base.h`）为 **Mixin 组合 + CRTP**：

  ```
  control_base
    : property_mixin<control_base>   // text/name/bounds(x,y,w,h)/visible/enabled/state
    : style_mixin<control_base>      // 颜色/边框（CSS-like style）
    : layout_mixin<control_base>     // stretch/anchor/on_parent_resize
    : event_handler<control_base>    // mouse/key/text + hit_test
    : hierarchy_mixin<control_base>  // children()
    : animation_mixin<control_base>  // animation_manager（按需）
  ```

- 类型系统：`control_type` 枚举（`core/ui_types.h`，27 项）+ `factory_registry`
  （`model.h`）+ `model` 代理（生命周期/所有权）+ 静态工厂 `get_static_type()/create()`。
- 渲染：`virtual void render(ui_renderer*)`，面向**像素**渲染器（draw_rect/draw_text…）。
- 事件：`virtual bool handle_event(ui_event&)`，鼠标 + 键盘 + 文本输入。
- 子控件：`children()` 返回 `std::vector<control_base*>` **裸指针**，所有权由父
  `model`（`adopt_child_model`）持有。
- 遍历/查找：`for_each_child` / `find_child` / `find_child_by_name`（深度优先）。
- 焦点：`is_focusable()` / `set_focused()` / `is_focused()`，`scene::navigate_focus()` 统一导航。
- 场景：`scene`（model 生命周期、布局引擎、渲染、标题栏、事件路由）。
- 样式：`style` 结构 + `theme_manager`（Fluent/Material 等）运行时主题化。

### 1.2 Terminal UI 控件体系（`include/UI/Terminal/control/`，上一轮新增）

- 基类 `terminal_widget`（`widget.h`）为**单一继承**（`enable_shared_from_this`）：

  ```
  terminal_widget
    ├─ 属性内联于基类：name/text/bounds/visible/enabled/focused + palette 覆盖
    ├─ update(int delta_ms) / render(canvas&) / handle_key(int)
    └─ 子控件：children() 返回 std::vector<std::shared_ptr<terminal_widget>>
  ```

- 类型系统：**无枚举/无工厂** —— HTML 翻译层（`terminal_html.h`）按 `tag` 字符串
  switch 创建控件。
- 渲染：`virtual void render(canvas&)`，面向**字符格**画布（set_cell + ANSI 转义）。
- 事件：`handle_key(int)`，**仅键盘**（终端无鼠标）。
- 遍历/查找：`for_each` / `find_by_name` / `collect_focusable`（深度优先）。
- 焦点：`focusable()` / `set_focused()` / `is_focused()`，`terminal_document::next_focus()` 统一导航。
- 文档：`terminal_document`（根控件、渲染、按键转发、焦点、按名查找）。
- 样式：`terminal_theme_manager` 调色板（opencode/ocean/monokai 等），控件可覆盖。

---

## 2. 逐维度差异对比

| 维度 | Window | Terminal | 是否可以统一 |
|------|--------|----------|--------------|
| 基类形态 | Mixin 组合 + CRTP | 单一继承 | 可抽象**公共接口**，两套各自实现 |
| 控件类型标识 | `control_type` 枚举 + `factory_registry` | 无（tag 字符串） | 可统一为 `control_type`（增枚举值）或保留 tag |
| 基础属性 | text/name/bounds/visible/enabled/**state** | text/name/bounds/visible/enabled/**focused** | 几乎一致，`state` vs `focused` 语义需对齐 |
| 渲染入口 | `render(ui_renderer*)`（像素） | `render(canvas&)`（字符格） | **后端异构，签名不可强统一**，仅保留"有 render"契约 |
| 事件 | `handle_event(ui_event&)`（鼠标+键盘） | `handle_key(int)`（仅键盘） | 键盘子集可统一；鼠标为 Window 独有 |
| 子控件所有权 | 裸指针 + 父 model 持有 | `shared_ptr` | 语义可统一（接口返回只读视图） |
| 遍历/查找 | `find_child`/`for_each_child` | `find_by_name`/`for_each` | 可统一命名与行为 |
| 焦点导航 | `scene::navigate_focus` | `terminal_document::next_focus` | 可统一接口 |
| 几何/颜色类型 | `ui::rect`/`ui::color`（ui_types.h） | `ui::terminal::rect`/`terminal_color`（types.h/color.h） | **两套类型不兼容，是接口统一的**最大障碍** |
| 场景/文档 | `scene` | `terminal_document` | 概念对应，可统一"文档"抽象 |
| 样式/主题 | `style` + `theme_manager` | palette + `terminal_theme_manager` | 各持其道，可仅在语义上对齐 |

---

## 3. 关键结论

1. **渲染后端（像素 vs 字符格）与输入（鼠标 vs 键盘）本质异构**，这两块**不应**强统一，
   保持各自实现——这是合理的架构事实，不是缺口。
2. **真正可统一、且当前缺失的，是"控件行为契约"层**：基础属性、子控件遍历/查找、
   焦点导航、渲染/更新入口、按名定位。用一个 UI 模块级抽象接口表达该契约，
   Window 控件与终端控件都实现它，即可让 `ui::widget` 翻译层/文档对象面向接口编程。
3. **最大障碍是几何/颜色类型双轨**：`ui::rect`/`ui::color` 与
   `ui::terminal::rect`/`terminal_color` 互不兼容。若接口方法签名直接使用某一套类型，
   另一套就无法实现。需用**通用类型**（int/uint32 RGBA/字符串）或新增
   `ui::widget::widget_rect/widget_color` 作中立类型并各自适配。

---

## 4. 统一方案（推荐路径）

### 阶段 1：新增控件行为接口（纯新增，不影响现有行为）

- 在 `include/UI/Widget/` 下新增 `widget_iface.h`，定义 UI 模块级控件契约
  `ui::widget::widget_iface`（抽象接口）：
  - 属性：`set_name/get_name`、`set_text/get_text`、`set_bounds(int x,y,w,h)/get_bounds(int&…)`
    （**避免使用任一端的 rect 类型**）、`set_visible/is_visible`、`set_enabled/is_enabled`、
    `set_focused/is_focused`。
  - 行为：`update(float delta_ms)`、`render_into(canvas&)` 与 `render_into(ui_renderer*)`
    **分开放入**（或仅保留"标记"层，真实渲染仍走各端虚函数）。
  - 层级：`child_count()` / `child_at(int)`（只读视图，返回 `widget_iface*`）、
    `find_by_name(const char*)`、`for_each(const std::function<void(widget_iface&, int)>&)`。
  - 焦点：`focusable()`。
- 接入方式：
  - Window：`control_base` 继承 `widget_iface`（已有 `virtual get_type/render/handle_event`，
    补齐 `widget_iface` 的纯虚即可；`ui::rect`/`ui::color` 与 `int/uint32` 之间做转换）。
  - Terminal：`terminal_widget` 继承 `widget_iface`（`ui::terminal::rect`/`terminal_color`
    与 `int/uint32` 之间做转换）。
- 验收：现有 Window 13 项回归 + Terminal 7+3 项测试全通过（本阶段零行为变化）。

### 阶段 2：翻译层/文档对象面向接口

- `ui::widget` 的窗口/终端翻译器、`scene`/`terminal_document` 提供
  `widget_iface*` 视图与统一遍历。
- `ui_target` 路由之上新增统一的"文档对象"封装：`ui::widget::widget_document`
  持有 `widget_iface*` 根，屏蔽窗口/终端差异。

### 阶段 3（可选）：类型系统打通

- 将 `control_type` 枚举与终端 tag 建立映射表（`tag <-> control_type`），
  终端也可经 `factory_registry` 创建（或保留 switch，仅统一枚举语义）。
- 若后续需要"一次编写控件，双端渲染"，再考虑 `ui::widget::widget_rect/widget_color`
  中立类型 + 双端适配器。

---

## 5. 风险与影响面

| 项 | 影响 | 缓解 |
|----|------|------|
| `control_base` 增加接口继承 | 影响所有 Window 控件（继承链顶层变更） | 接口为纯新增虚函数，默认实现，不改变现有方法行为；回归测试兜底 |
| 双轨几何/颜色类型 | 接口签名需避免直接暴露任一端类型 | 阶段 1 用 int/uint32/字符串，转换放各端实现 |
| `state` vs `focused` 语义 | Window `control_state`（normal/hovered/pressed/focused/disabled）与终端 `focused` 位语义不同 | 接口只暴露最小公共集（visible/enabled/focused），状态机保留在各端 |
| 改动面大 | 触及 Window 控件体系（20+ 控件继承链） | 分阶段推进，阶段 1 纯新增、阶段 2 再接线 |

---

## 6. 决策点（待确认）

1. 是否接受"渲染/输入后端不统一、仅统一行为契约层"的边界？
2. 接口命名：`ui::widget::widget_iface`（推荐，属 UI 统一模块）vs
   `ui::control::control_interface`（沿用 window 命名空间）？
3. 阶段 1（纯新增接口）是否值得投入（收益：翻译层面向接口、双端行为契约可测试、
   为"一次编写双端渲染"铺路；成本：Window 继承链顶层加一个接口基类）？
