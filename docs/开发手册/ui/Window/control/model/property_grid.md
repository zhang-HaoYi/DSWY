# property_grid 手册

> 模块文件：`include/UI/Window/control/model/property_grid.h`（声明）+ `src/UI/core/property_grid.cpp`（核心逻辑）+ `src/UI/core/property_grid_render.cpp`（绘制与编辑器布局）
> 职责：rviz Displays 风格的通用属性表格/属性树：分组行 + 展开折叠 + 六种值列行内控件 + 底部 Add/Duplicate/Remove/Rename 按钮组
> 交叉链接：[base.md](../base.md)、[tree_view.md](./tree_view.md)、[checkbox.md](./checkbox.md)、[dropdown.md](./dropdown.md)、[color_picker.md](./color_picker.md)、[text_input 文本输入](../../../../../../include/UI/Window/control/text_input.h)、[scene.md](../../scene.md)
> API 设计定稿：`%TEMP%/dsh-checkpoints/s-9d827f1287/T2-property-grid-api-design.md`（本页 §4 签名与头文件逐字一致）

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

`ui::control::property_grid` 是**通用**属性表格控件，外观/交互对齐 rviz 的 Displays 属性树：

- **左列**：按 `depth` 缩进的展开箭头（▸/▼）+ 前缀图标 + 属性名标签；
- **右列**：六种值列渲染方式（只读文本 / 可编辑文本 / 复选框 / 下拉 / 数值步进框 / 颜色）；
- **底部**：`Add / Duplicate / Remove / Rename` 四按钮组，使能随选中行联动；
- **层级**：扁平行数据（`id/parent_id`）+ DFS 可见列表，支持展开/折叠/展开全部/折叠全部。

适用场景：编辑器类属性面板（Displays 树、对象属性表、配置树）。**不承担**业务语义——机器人/场景业务字段一律由调用方（示例程序）装配。

## 2 引入方式与依赖

```cpp
#include "UI/Window/control/model/property_grid.h"   // 或经 scene.h 间接引入
```

- **依赖**：`control/base.h`、`core/ui_renderer.h`、`core/ui_event.h`、`core/font_manager.h`、`theme.h`、`utils/color.h`，以及库内既有控件 `checkbox.h` / `dropdown.h` / `button.h` / `color_picker.h` / `control/text_input.h`。
- **零新第三方依赖**：颜色选择器直接复用库内 `color_picker`；箭头/步进三角用 `draw_line` 拼（库内无 `draw_triangle` 原语）。
- **实现落位**：与既有控件（`scroll_list`/`tree_view` 等纯头文件实现）不同，本控件方法体在 `src/UI/core/*.cpp`，由 `mylib_ui_core` 编译（已登记进 `src/UI/core/CMakeLists.txt`）。
- **注册**：`control_type::property_grid` 枚举已加入 `core/ui_types.h`（位于 `custom` 前），`scene::ensure_builtin_controls()` 已注册工厂 → 可直接 `scene::add_control_model<property_grid>()`。
- `dropdown` 的工厂注册在 `scene.h` 中仍被注释（"暂时移除"），但本控件**直接构造 dropdown 实例**，不经 `factory_registry`，不受影响。
- **挂载方式**：必须作为**顶层 scene 控件**（见 §8 FAQ-2）。

## 3 类型定义

### 3.1 enum class property_row_kind（行类型 = 值列渲染方式）

| 枚举值 | 含义 | 典型用途 |
|---|---|---|
| `none` | 值列留空 | 纯分组头（如 rviz「Links」） |
| `label` | 只读文本 | `Status: ok`、`48; 48; 48`、`1.1843; 0.16394` |
| `text` | 可编辑单行文本 | `Fixed Frame`、`Robot Description` |
| `checkbox` | 复选框 | `Default Light`、各 Display 使能开关 |
| `dropdown` | 下拉选择 | `Topic`、`Color Scheme`、`Link Tree Style` |
| `spinbox` | 数值（文本框 + 上下步进三角） | `Frame Rate=30`、`Alpha=0.7`、`Plan Cell Size=10` |
| `color` | 颜色（色块 + 只读 `r; g; b[; a]` + 点击展开取色器） | `Background Color`、`Color` |

### 3.2 enum class property_value_kind（值的种类）

| 枚举值 | 对应字段 | 说明 |
|---|---|---|
| `none` | — | 无值 |
| `boolean` | `b` | checkbox |
| `integer` | `i` | 整数 spinbox（如 Frame Rate） |
| `real` | `d` | 浮点 spinbox（如 Alpha） |
| `string` | `s` | label / text / dropdown 当前项 |
| `color` | `c` | color 行 |
| `number_list` | `nums` | 多数值文本，如 `Position = 1.1843; 0.16394; 0.0116` |

### 3.3 enum class property_grid_button（底部按钮组）

| 枚举值 | 按钮文案 | 使能条件（`set_auto_disable_buttons(true)` 时） |
|---|---|---|
| `add` | Add | 恒为 `true`（无选中 = 加到根级 `-1`） |
| `duplicate` | Duplicate | 有选中行 |
| `remove` | Remove | 有选中行 |
| `rename` | Rename | 有选中行 |

### 3.4 struct property_value（带标签的值）

| 字段 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `kind` | `property_value_kind` | `none` | 标签，决定取哪个字段 |
| `b` | `bool` | `false` | `kind == boolean` |
| `i` | `long long` | `0` | `kind == integer` |
| `d` | `double` | `0.0` | `kind == real` |
| `s` | `std::string` | 空 | `kind == string` |
| `c` | `color` | 全 0 | `kind == color` |
| `nums` | `std::vector<double>` | 空 | `kind == number_list` |

工厂与安全访问（均 `inline` 于头文件）：

| 签名 | 说明 |
|---|---|
| `static property_value make_none()` | 空值 |
| `static property_value make_boolean(bool v)` | 构造 boolean |
| `static property_value make_integer(long long v)` | 构造 integer |
| `static property_value make_real(double v)` | 构造 real |
| `static property_value make_string(std::string v)` | 构造 string |
| `static property_value make_color(color v)` | 构造 color |
| `static property_value make_number_list(std::vector<double> v)` | 构造 number_list |
| `bool is_none() const` | `kind == none` |
| `bool as_boolean(bool def = false) const` | 非 boolean 返回 `def` |
| `long long as_integer(long long def = 0) const` | **仅 integer 返回**；real 不回落为整数，否则 `def` |
| `double as_real(double def = 0.0) const` | integer 返回 `(double)i`，real 返回 `d`，否则 `def` |
| `const std::string& as_string() const` | 非 string 返回静态空串 |
| `color as_color(color def = color::transparent()) const` | 非 color 返回 `def` |
| `const std::vector<double>& as_number_list() const` | 非 number_list 返回静态空 vector |
| `bool operator==(const property_value& other) const` | 按 `kind` + 对应字段比较 |
| `bool operator!=(const property_value& other) const` | 取反 |

**取值约定**：`kind` 决定画什么控件，`value` 决定显示/编辑什么值；二者由调用方保持一致（`spinbox` ↔ `integer|real`、`dropdown/label/text` ↔ `string`、`checkbox` ↔ `boolean`、`color` ↔ `color`）。网格**不做强校验**，取值一律走 `as_xxx(def)`，错配时安全回落。

### 3.5 struct property_row（纯数据行，可拷贝）

| 字段 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `id` | `int` | `-1` | 网格内唯一；`<0` 时 `add_row` 自动分配并回写 |
| `parent_id` | `int` | `-1` | 父行 id；`-1` = 根。父行不存在时 `add_row` 返回 `-1` |
| `depth` | `int` | `0` | 层级深度，`add_row` 按 parent 链自动维护（调用方通常不填） |
| `sort_order` | `int` | `0` | 同级排序（升序）；相同则保持插入顺序（稳定排序） |
| `label` | `std::string` | 空 | 属性名 / 节点名 |
| `icon` | `std::string` | 空 | 前缀图标文本（`✓`/`◈`/`🗺`），空 = 不画 |
| `icon_color` | `color` | 透明 | 图标色；透明 = 用主题 `on_surface_variant` |
| `kind` | `property_row_kind` | `label` | 值列类型 |
| `is_group` | `bool` | `false` | 分组节点：左列可画展开箭头（无子行时不画箭头） |
| `expanded` | `bool` | `false` | 展开状态（随行保存，`Duplicate` 会连同复制） |
| `enabled` | `bool` | `true` | `false` = 整行灰显、不响应点击、值列控件 `set_enabled(false)` |
| `readonly` | `bool` | `false` | `true` = 值列只读（**不创建编辑器**，按文本渲染） |
| `value` | `property_value` | 空 | 当前值 |
| `options` | `std::vector<std::string>` | 空 | dropdown 候选项（顺序即显示顺序） |
| `spin_min` / `spin_max` / `spin_step` | `double` | `0.0 / 100.0 / 1.0` | spinbox 下限 / 上限 / 步进 |
| `spin_decimals` | `int` | `2` | spinbox 显示小数位；`value.kind==integer` 时按整数格式 |
| `color_allow_alpha` | `bool` | `false` | color 行是否显示 alpha（`r; g; b; a`） |
| `description` | `std::string` | 空 | 行说明——**⚠️ 本轮只存不画**（帮助描述区属 P2，见 §8 FAQ-5） |
| `user_data` | `void*` | `nullptr` | 网格不解释、不释放 |

## 4 API 参考

### class ui::control::property_grid

> 以下签名与 `include/UI/Window/control/model/property_grid.h` 逐字一致。

#### 4.1 工厂注册

| 签名 | 说明 |
|---|---|
| `static constexpr control_type get_static_type()` | 返回 `control_type::property_grid` |
| `static control_base* create()` | 工厂入口（`factory_impl<property_grid>` 使用） |
| `property_grid();` | 构造：默认 `bounds(0,0,320,240)`，建四个按钮并绑定 `invoke_action` |
| `~property_grid() override;` | 析构（`src/UI/core/property_grid.cpp`） |
| `control_type get_type() const override` | 返回 `control_type::property_grid` |

#### 4.2 行数据管理

| 签名 | 说明 |
|---|---|
| `int add_row(property_row row);` | `id<0` 自动分配并回写；返回最终 id；**父行不存在返回 `-1`**；同步重建可见列表 |
| `void add_rows(const std::vector<property_row>& rows);` | 批量添加，只重建一次可见列表；父行不存在的行被跳过 |
| `bool remove_row(int row_id);` | **递归**删除该行及全部子孙行；选中行被删则清选中；无此行返回 `false` |
| `void clear_rows();` | 清空全部行 + 选中 + 滚动 + 编辑态 + 弹层 |
| `property_row* find_row(int row_id);` | 不存在返回 `nullptr` |
| `const property_row* find_row(int row_id) const;` | 同上（const 版） |
| `size_t row_count() const;` | 行总数（含不可见） |
| `const std::vector<property_row>& rows() const;` | 扁平原序（**非**可见序） |
| `std::vector<int> child_ids(int row_id) const;` | 直接子行 id，按 `sort_order` 稳定升序 |
| `int parent_of(int row_id) const;` | 不存在返回 `-1` |
| `int depth_of(int row_id) const;` | 不存在返回 `-1` |
| `std::vector<int> visible_row_ids() const;` | 展开后自上而下（逻辑可见，不含滚动裁剪） |

#### 4.3 值 / 属性写读（程序化，**不触发** `on_value_*`）

| 签名 | 说明 |
|---|---|
| `bool set_row_value(int row_id, const property_value& v);` | 值相同返回 `false`（no-op）；**回声安全**，不触发任何回调 |
| `property_value get_row_value(int row_id) const;` | 不存在返回 `make_none()` |
| `bool set_row_label(int row_id, const std::string& label);` | 改属性名（内联改名中则同步改名框文本） |
| `bool set_row_kind(int row_id, property_row_kind kind);` | 变更值列类型，**销毁并按新类型重建该行编辑器** |
| `bool set_row_options(int row_id, std::vector<std::string> options);` | 重设 dropdown 候选并按当前值回选 |
| `bool set_row_enabled(int row_id, bool enabled);` | 行使能；联动值列控件 `set_enabled` 与配色 |
| `bool set_row_readonly(int row_id, bool readonly);` | 只读；只读行不创建编辑器 |
| `bool set_row_icon(int row_id, const std::string& icon, color icon_color);` | 前缀图标 |
| `bool set_row_description(int row_id, const std::string& desc);` | ⚠️ 只存不画（P2） |
| `bool set_row_spin_range(int row_id, double min_v, double max_v, double step, int decimals);` | spinbox 元数据一次给全，避免四次重建 |

> 上列 `set_row_*` 行不存在时返回 `false`；成功返回 `true`（`set_row_icon`/`set_row_description` 除外——只要行存在即返回 `true`）。

#### 4.4 选中（程序化不触发 `on_select`）

| 签名 | 说明 |
|---|---|
| `void select_row(int row_id);` | 行不存在 = 忽略；**不触发** `on_select` |
| `void clear_selection();` | **不触发** `on_select` |
| `int selected_row_id() const;` | 无选中 / 行已删 = `-1` |

#### 4.5 层级展开（程序化不触发 `on_expand_changed`）

| 签名 | 说明 |
|---|---|
| `void expand_row(int row_id);` | 无子行 / 行不存在 = no-op |
| `void collapse_row(int row_id);` | 行不存在 = no-op |
| `void toggle_row(int row_id);` | 翻转；无子行 no-op |
| `void expand_all();` | 所有有子行的行 `expanded = true`，无条件重建可见列表 |
| `void collapse_all();` | 所有行 `expanded = false`，无条件重建可见列表 |
| `bool is_expanded(int row_id) const;` | 行不存在或**非分组** = `false` |
| `bool has_children(int row_id) const;` | 存在 `parent_id == row_id` 的行 |

#### 4.6 布局 / 滚动 / 外观

| 签名 | 说明 |
|---|---|
| `void set_row_height(int px);` | 默认 `26`；变更会重建可见列表（设计 §2.5） |
| `int row_height() const;` | 读行高 |
| `void set_label_width(int px);` | 左列像素宽；`<=0` = 自动 `max(96, bounds.width/2)` |
| `int label_width() const;` | 读设定值（`0` 表示自动） |
| `void set_indent_size(int px);` | 每层缩进，默认 `16` |
| `int indent_size() const;` | 读缩进 |
| `void set_toolbar_visible(bool visible);` | 默认 `true` |
| `bool toolbar_visible() const;` | 读工具栏可见性 |
| `void set_auto_disable_buttons(bool on);` | 默认 `true`：无选中自动禁用 Duplicate/Remove/Rename |
| `void set_scroll_offset(int px);` | clamp 到 `[0, 可见行数*行高 - 内容高]` |
| `int scroll_offset() const;` | 读滚动偏移 |
| `void scroll_to_row(int row_id);` | 仅在行**完全不可见**时滚动 |
| `rect content_rect() const;` | 行区可视矩形（扣除底部工具栏与右侧滚动条槽） |
| `int visible_row_count() const;` | 逻辑可见行数 |
| `int row_at(int x, int y) const;` | 命中行 id；命中工具栏/空白/滚动条 = `-1` |

#### 4.7 底部按钮组

| 签名 | 说明 |
|---|---|
| `void set_button_enabled(property_grid_button b, bool enabled);` | 手动覆盖（`auto_disable` 关闭时用；开启时下次选中变化会重算） |
| `bool button_enabled(property_grid_button b) const;` | 读使能 |
| `void set_button_visible(property_grid_button b, bool visible);` | **逐按钮显隐**（默认四键全显；目标图 195332 只画 Add/Remove/Rename 时对 `duplicate` 传 `false`）。隐藏按钮不参与布局均分、不绘制、不响应命中、不参与 auto_disable |
| `bool button_visible(property_grid_button b) const;` | 读显隐（越界返回 `false`） |
| `void invoke_action(property_grid_button b);` | 与内建按钮**完全相同**的逻辑（使能判断 → 回调），供应用外置按钮复用；禁用时直接返回不回调 |

按钮几何：`rect button_rect(int idx) const`（私有）在**可见按钮**之间均分工具栏宽度 —— `bw = (toolbar 宽 - gap×(n-1)) / n`，`gap = 4`；隐藏按钮返回空 `rect`，`button_index_at()` 据此跳过命中。

#### 4.8 内联改名

| 签名 | 说明 |
|---|---|
| `void begin_rename();` | 对 `selected_row_id()` 进入内联改名（左列变 `text_input` 并获焦）；无选中 no-op |
| `void cancel_rename();` | 放弃并还原 label，**不触发** `on_rename` |
| `bool is_renaming() const;` | 是否处于内联改名 |

#### 4.9 回调类型与注册（触发时机见 §5.4）

| 签名 | 回调类型 |
|---|---|
| `using value_handler = std::function<void(int row_id, const property_value& value)>;` | 值回调 |
| `using select_handler = std::function<void(int row_id)>;` | 选中回调 |
| `using expand_handler = std::function<void(int row_id, bool expanded)>;` | 展开回调 |
| `using add_handler = std::function<void(int selected_row_id)>;` | Add（无选中 = `-1`） |
| `using row_handler = std::function<void(int row_id)>;` | Duplicate / Remove |
| `using rename_handler = std::function<void(int row_id, const std::string& new_name)>;` | 内联改名提交 |
| `using rename_request_handler = std::function<void(int row_id)>;` | 改名请求（逃生口） |
| `void set_on_value_changed(value_handler h);` | 注册值变更 |
| `void set_on_value_commit(value_handler h);` | 注册编辑会话提交 |
| `void set_on_select(select_handler h);` | 注册选中变更 |
| `void set_on_expand_changed(expand_handler h);` | 注册展开变更 |
| `void set_on_add(add_handler h);` | 注册 Add |
| `void set_on_duplicate(row_handler h);` | 注册 Duplicate |
| `void set_on_remove(row_handler h);` | 注册 Remove |
| `void set_on_rename(rename_handler h);` | 注册内联改名提交 |
| `void set_on_rename_request(rename_request_handler h);` | **逃生口**：注册后 Rename 不再内联改名，改交应用 |

#### 4.10 control_base 标准接口

| 签名 | 说明 |
|---|---|
| `void update(float delta_time) override;` | 转发行内 `text_input`（光标闪烁）/`checkbox`（勾选动画）/按钮/取色器；检测失焦提交；获焦行滚动联动 |
| `void render(ui_renderer* renderer) override;` | 绘制契约见 §5.2 |
| `bool handle_event(ui_event& e) override;` | **整体覆盖** `control_base::handle_event`（基类 switch 无 `mouse_wheel` 分支）；事件契约见 §5.3 |
| `const std::vector<control_base*>& children() const override;` | 暴露行内控件平铺表给 scene 焦点释放 / TAB 导航 |
| `std::vector<control_base*>& children() override;` | 同上（非 const） |
| `bool is_focusable() const override` | 恒为 `true`（点击行即获焦，↑↓/←→ 导航可用） |
| `void set_focused(bool focused) override;` | `false` 时**主动提交**内联改名与获焦输入框（失焦提交） |
| `bool is_focused() const override` | 网格自身焦点状态 |

## 5 行为详解

### 5.1 可见列表 DFS 重建

- 存储：`visible_rows_`（`std::vector<int>`），按「根行 + 同级 `sort_order` 稳定升序 + 父在前 DFS + 父未展开则跳过子树」重建。
- 重建时机：`add_row` / `add_rows` / `remove_row` / `clear_rows` / `expand_*` / `collapse_*` / `expand_all` / `collapse_all` / `set_row_kind` / `set_row_height`。
- 几何：`visible_rows_[k]` 行顶 `y = content_rect().y + k * row_height_ - scroll_offset_`；`scroll_offset_` 始终 clamp 到合法范围。
- 折叠父行时子树整体不可见，但各行 `expanded` 状态**保留**（与 `tree_view::collapse_node` 一致）。

### 5.2 绘制契约 `render(ui_renderer*)`

顺序（**弹层必须在 `pop_scissor` 之后画**，否则被自身滚动裁剪切掉）：

1. 背景 `draw_rect(bounds_, pal.surface, pal.outline_variant, 1)`。**（2026-11-28 根因修复：此处原有的 `renderer->flush()` 补丁已移除）** 历史成因：该后端把顶点攒批、**flush 时**才套用当时的 scissor，于是背景 quad 会拖到第 3 步行区 `push_scissor(content)` 之后才随 `draw_text` 冲刷、被裁到 `content` 底边（实测 grid bounds 底 770 / content 底 736，背景只画到 736），工具栏条 (736..770) 落在未绘制的窗口清屏色上。根因已改在渲染器侧（裁剪改为**记录期**生效，切换裁剪前先冲刷在途顶点），见 [../../backend/rhi/rhi_ui_renderer.md §5.1](../../backend/rhi/rhi_ui_renderer.md)。**控件不再需要为渲染器的批处理时机做任何规避。**
2. `layout_editors()`：按可见列表摆放各编辑器 bounds（懒创建）、按 `enabled/readonly` 改编辑器配色。**`dropdown` 配色口径：暗底浅字**（人工验收 ⑥，任何状态都清晰可见）——

   | 状态 | bg | text / arrow | border | 弹层 popup / border | 弹层 hover / selected / selected_text |
   |---|---|---|---|---|---|
   | 可用 | `#25313D` | `#EAF1F7` | `#4A5763` | `#2B3540` / `#4A5763` | `#37444F` / `#2F6FB2` / `#FFFFFF` |
   | 禁用 | `#222930` | `#8593A0` | `#333C45` | `#222930` / `#333C45` | `#2B3540` / `#333C45` / `#8593A0` |

   这些颜色 alpha 均非 0，**不会被 `dropdown_style::apply_dropdown_theme()` 的主题回填覆盖**（该函数只在 `a == 0` 时回填）。
3. `push_scissor(content_rect())` → 逐可见行 `draw_row(...)`：
   - 行底色：选中 `pal.primary_container`、hover `pal.surface_variant.with_alpha(80)`、否则透明；`!enabled` 时标签用 `pal.on_surface_variant`；
   - **树枝分隔（人工验收 ①）**：每行底边画 1px 行间分隔线 `draw_rect(content.x, bottom-1, content.w, 1)`，颜色 `pal.outline`；`depth ≥ 1` 的行再对每个父层级 `lvl ∈ [0, depth)` 画 1px 竖向缩进导引线 `x = content.x + lvl×indent_size_ + arrow_width_ − 2`、高度 = 行高，颜色 `pal.outline_variant`。**必须用 `draw_rect` 而非 `draw_line`**：`draw_line` 的 1px 线落在半像素上被 50% 混合，浅色树底上几乎看不见（实测 #E0E0E0 只出 #F0F0F0）。颜色取自调色板 → 浅色树底上是浅灰、暗色主题下自动转深，清晰但不喧宾夺主；
   - 左列：`depth * indent_size_` 缩进 → 有子行画 ASCII 折叠标记 `v`（展开）/ `>`（折叠，SDL2 字体无 ▼/▸ 字形，画出来是方框）→ `icon` → **`label` 按 `sep_x - text_x - 6` 截断并追加 ASCII 省略号 `...`**（参考图 195332 即省略号截断；不截断会越过 `sep_x` 与值列重叠）；文本垂直居中算法**照 `scroll_list.h:177-183`**：`text_top_y = rect.y + max(0, (h - (ascent - descent)) / 2)`（`get_ascent()` 正、`get_descent()` 负）；
   - 分隔线：`x = label 右界`（`sep_x = content.x + effective_label_width()`）处 `draw_line` 1px `pal.outline_variant`；
   - 右列：`label`/`readonly`/`none` 直接 `draw_text`（布尔显示文本为 ASCII `true`/`false`，不再用 ✓/✗）；其余按 `kind` 渲染编辑器；`dropdown` 行直接用该行 dropdown 自身的圆角填充与边框绘制（**2026-11-29 修复轮落实：此处的 `draw_rect` 暗底底衬已从 `property_grid_render.cpp` 移除**——它是 T4 时期「圆角矩形路径不保证出填充」的绕过，该根因已在渲染器侧修复（SDF 覆盖率方向 + 圆角填充几何）后不再需要；移除前后 A/B 像素取证与证据耐久路径见 [../../backend/rhi/rhi_ui_renderer.md §6](../../backend/rhi/rhi_ui_renderer.md) 与 `examples/Robot Control/logs/uirhi/`）；`color` 行画 16×16 色块 + 只读 `"r; g; b[; a]"`；`spinbox` 行在值格右侧画 14px 上下步进三角热区。
4. `pop_scissor()`。
5. 纵向滚动条（照 `scroll_list.h:292-307`：右缘内侧 8px 槽、轨道 4px、滑块高 ≥20）。**横向滚动条本轮不做**（P2）。
6. **弹层**：取色器面板（行下方，空间不足翻到上方）与展开中的 `dropdown` 弹出列表，均在 `pop_scissor` **之后**绘制。
7. 底部工具栏：**只绘制 `button_visible_` 为真的按钮**（几何按可见按钮均分），bounds / 使能 / 配色统一在 `layout_editors()` 设置（`button::render` 对 `disabled` 不换色，R4，故由网格改）。**配色口径：暗底浅字**（人工测试修正）——可用 `normal #2B3540 / hover #37444F / press #41525F / text #E9F0F6 / border #4A5763`，禁用 `normal/hover/press #222930 / text #8593A0 / border #333C45`，变体固定 `outlined` 带 1px 边框；这样在任何底色（含深色清屏底）上文字都清晰可读。**（2026-11-28 根因修复：此处原有的「每个按钮绘制前先 `draw_rect` 画同色底衬」双保险已移除）** 历史成因：`button` 的圆角填充路径在本后端大面积缺墨（SDF 片元覆盖率方向写反），工具栏条改归网格白底后无底衬则浅字压白底不可读。根因已改在渲染器侧（圆角填充几何重写 + 覆盖率修正），见 [../../backend/rhi/rhi_ui_renderer.md §5.2](../../backend/rhi/rhi_ui_renderer.md)。实测按钮底色 `#2B3540` 占按钮矩形 94.2%，文字 `#E9F0F6` 对比度 **10.83:1**。

### 5.3 事件契约 `handle_event(ui_event&)`

1. `!enabled_ || !visible_` → `false`。
2. **滚轮**：指针在 `bounds_` 内 → 若落在某 `spinbox` 行的**值列**则按 `spin_step` 步进；否则按 `wheel_y * row_height_` 滚动行区并 clamp → `true`。（基类 switch 无 `mouse_wheel` 分支，必须整体覆盖。）
3. **弹层优先转发**：取色器已展开或某行 `dropdown::is_open()` 时，先把 `mouse_button_down/up/motion`（及展开中下拉的 `key_down`/`text_input`）转给该控件——**即使坐标在 `bounds_` 外**（弹层可能画在网格外）；其返回 `true` 即结束。取色器松手时提交 `on_value_commit`。
4. **键盘/文本**：内联改名框优先（Enter 提交 / Esc 取消）→ 其次当前获焦的行内 `text_input`（转发 `key_down`/`text_input`，Enter 走 `set_on_submit`）→ 否则网格级导航：`↑/↓` 移动选中（变化时触发 `on_select`）、`←/→` 折叠/展开、`空格` 翻转、`Enter` 消费、`Esc` 关取色器或释放焦点。仅在网格自身获焦时才做网格级导航。
5. **鼠标**：
   - `mouse_motion`：维护 `hovered_id_`、工具栏按钮与行内编辑器 hover 态；滚动条拖拽中按指针位置跳转；
   - `mouse_button_down`：先关掉「点在别处」的取色器 → 工具栏按钮 → 滚动条 → `row_at` 命中行：**先选中**（仅当选中变化时触发 `on_select_`）并让网格获焦 → 左列箭头热区 / 分组行标签区 `toggle_row` + `on_expand_changed_` → 值列：`color` 展开取色器、`spinbox` 点步进三角、其余**转发给该行编辑器** → 未命中任何行返回 `false`（交给 `scene::on_wheel` 兜底）；
   - `mouse_button_up`：滚动条拖拽收尾 → 工具栏按钮 `do_click` → 值列编辑器转发（checkbox 在此完成切换）。
6. **焦点与子控件**：`children()` 返回行内控件平铺表，`scene::handle_event` 的焦点释放（按下时把「获焦但不在指针下」的子控件 `set_focused(false)`）与 TAB 导航自动生效；网格根 `is_focusable() == true`。

### 5.4 回调触发时机（设计定稿 §4 表格）

| 回调 | 触发 | **不**触发 |
|---|---|---|
| `on_value_changed` | checkbox 点按切换、dropdown 选定、spinbox 步进三角/滚轮步进/键入解析合法、text 键入/粘贴、color 取色器拖动**每一步** | 程序化 `set_row_value`（含回填）；值与旧值 `==` 相等；`readonly` 行；解析失败的键入 |
| `on_value_commit` | 一次**编辑会话结束**：checkbox/dropdown/spinbox 步进 = 与 changed 同一次（各触发一次，参数相同）；text = **Enter** 或**失焦**；color = **松开鼠标** | 键入过程中（text/spinbox 中间态）；程序化写值 |
| `on_select` | **用户交互**：点击行任意位置（含先点行内控件）、键盘 `↑/↓` 移动选中 | 程序化 `select_row()`/`clear_selection()`；`remove_row` 导致的选中丢失；装配期批量操作 |
| `on_expand_changed` | **用户交互**：点击展开箭头、点击分组行标签区、键盘 `←/→`/空格 | 程序化 `expand_row/collapse_row/toggle_row/expand_all/collapse_all`；无子行的行 |
| `on_add` | 点击 **Add** 或 `invoke_action(add)`，且该按钮使能 | 按钮禁用时 |
| `on_duplicate` / `on_remove` | 点击对应按钮或 `invoke_action(...)`，参数 = 当前选中行 | 无选中（自动禁用） |
| `on_rename` | **内联改名提交**（Enter 或失焦）：网格先把 `label` 改为 `new_name` 再回调（应用可在回调内 `set_row_label` 改回以拒绝） | `cancel_rename()`（Esc）；已注册 `on_rename_request` 时 |
| `on_rename_request` | 点击 **Rename** 或 `invoke_action(rename)` 且**已注册**此回调 | 未注册时（走内联改名） |

**按钮使能规则**（`set_auto_disable_buttons(true)`，默认，每次选中变化自动刷新）：Add 恒 `true`；Duplicate/Remove/Rename = 有选中行。`set_auto_disable_buttons(false)` 后由 `set_button_enabled` 全权控制；`invoke_action(b)` 始终先查使能。

**回声安全**：`set_row_value` / `set_row_label` / `set_row_kind` / `set_row_options` / `set_row_enabled` / `set_row_readonly` 等程序化写入一律置 `suppress_callbacks_ = true` 再调行内控件的 `set_checked/set_selected_index/set_text`（这些**都会**触发控件自身回调），完成后复位；所有行内回调入口首行检查该标志。程序化 `select_row`/`expand_*` 同样不触发回调（与 `tree_view::select_node/expand_node` 一致）。

**失焦提交**：`text_input::set_focused(false)` **不会**触发 `on_submit`，因此网格在 `update()` 中跟踪行内输入框焦点、并在 `set_focused(false)` 时主动提交（把当前文本写值 + 触发 `on_value_commit`）；解析失败（spinbox 非法文本）则还原显示、不改值、不回调。

## 6 旧版兼容接口

本控件为新增，无旧版接口。

- `set_text` / `get_text` 继承自 `property_mixin`，**不绘制、仅存 `text_`**；装配请用 `scene::add_control_model<property_grid>()`，不要用 `scene::add_control<property_grid>(...)`（它会把参数转发给 `set_text`）。
- `control_type::custom` 槽位**未被占用**（`window_titlebar.h` 已占用），本控件走独立枚举 `property_grid`。

## 7 完整示例

> 示例未编译运行（与既有手册页一致的标注口径）；代码取自 API 设计定稿 §6.6 装配示例，已按本页 §4 签名核对。

```cpp
#include "UI/Window/scene.h"

// 顶层挂载：必须用 add_control_model（勿挂 container/panel 下，见 FAQ-2）
auto* grid = wctx.get_scene().add_control_model<ui::control::property_grid>();
grid->set_bounds(ui::rect(x, y, w, h));
grid->set_label_width(150);

// ---- Global Options 分组 ----
ui::control::property_row global_opts;
global_opts.label = "Global Options";
global_opts.icon  = "◈";
global_opts.is_group = true;
global_opts.expanded = true;
global_opts.kind = ui::control::property_row_kind::none;
int r_global = grid->add_row(global_opts);

// ---- Fixed Frame 下拉 ----
ui::control::property_row fixed;
fixed.parent_id = r_global;
fixed.label = "Fixed Frame";
fixed.kind = ui::control::property_row_kind::dropdown;
fixed.options = {"map", "odom", "base_link"};
fixed.value = ui::control::property_value::make_string("map");
grid->add_row(fixed);

// ---- Alpha 数值步进 ----
ui::control::property_row alpha;
alpha.parent_id = r_global;
alpha.label = "Alpha";
alpha.kind = ui::control::property_row_kind::spinbox;
alpha.spin_min = 0.0; alpha.spin_max = 1.0;
alpha.spin_step = 0.1; alpha.spin_decimals = 2;
alpha.value = ui::control::property_value::make_real(0.7);
grid->add_row(alpha);

// ---- 回调接线 ----
grid->set_on_value_changed([](int id, const ui::control::property_value& v) {
    // mock：打印 id + v.as_real()；T5 换成真实订阅回填（用 set_row_value 回填，不回声）
});
grid->set_on_add([](int selected) {
    // 新建 display 行：selected == -1 表示加到根级
});
grid->set_on_remove([grid](int id) {
    grid->remove_row(id);          // 回调内删除是合法路径
});
grid->set_on_rename([](int id, const std::string& n) {
    // 可拒绝：在回调内 grid->set_row_label(id, 旧名)
});
// 逃生口：改用应用自己的对话框（注册后不再内联改名）
// grid->set_on_rename_request([](int id) { open_rename_dialog(id); });

grid->expand_all();
```

## 8 常见问题

**FAQ-1：程序化 `set_row_value` 为什么不触发 `on_value_changed`？**
回声安全是硬规则：T5 的数据回填路径是 `on_value_changed → set_row_value`，若程序化写值也回调就会自激死循环。网格在程序化回填期间置 `suppress_callbacks_ = true`，抑制行内控件 `set_checked/set_selected_index/set_text` 自身的回调转发；同时值与旧值 `operator==` 相等时 changed 也不触发。**用户交互路径**（点击复选框、下拉选定、步进三角、取色器拖动）不受影响，正常触发。

**FAQ-2：为什么不建议把 property_grid 挂在 container/panel 下？**
`container`/`panel` 只向子控件转发 `mouse_down/up/move`（`container.h:181-241`），**不转发 `mouse_wheel` / `key_down` / `text_input`**，而 `control_base::handle_event` 的 switch 也没有 `mouse_wheel` 分支——挂成子控件会丢滚轮、键盘与内联文本输入。因此**必须作为顶层 scene 控件**（`scene::add_control_model<property_grid>()`），由 `scene::handle_event → dispatch_to_controls` 直达本控件。

**FAQ-3：dropdown 为什么需要 `set_container_bounds`？**
`dropdown` 依据容器边界判断「下方空间不足则上翻」（`dropdown.h:134/153`）。网格在 `layout_editors()` 中对每个下拉调用 `set_container_bounds(content_rect())`，使弹出列表在接近行区底边时自动上翻；取色器同理——行下方空间不足时翻到行上方绘制。

**FAQ-4：禁用行怎么灰显？**
`property_row::enabled = false` 时：标签/值列文本改用 `pal.on_surface_variant`，值列编辑器 `set_enabled(false)`（拦截交互），且**配色由网格自己改**——`checkbox`/`dropdown`/`button` 的 disabled 状态在库内控件里不换色（R4），网格在 `layout_editors()`/`draw_toolbar()` 中直接改其 style 颜色。`readonly = true` 则更进一步：**不创建编辑器**，值列按文本渲染。

**FAQ-5：`description` 字段为什么界面上看不到？**
帮助描述区属 P2，本轮 `description` **只存不画**（`set_row_description` 写入后无绘制路径，⚠️ 诚实标注）。本轮一并不做：水平滚动条（文本超宽直接被 scissor 裁剪）、可编辑颜色文本（颜色文本只读）、右键菜单、拖拽排序、多选、列宽拖拽、撤销/重做、持久化。

**FAQ-6：测试目标报 `unresolved external symbol main` 怎么办？**
`control/text_input.h` 会引入 `<SDL2/SDL.h>`，后者在 Windows 下把 `main` 重命名为 `SDL_main`；测试未链接 `SDL2main` 时会缺入口。解决办法是在测试源文件最顶部、包含控件头之前 `#define SDL_MAIN_HANDLED`（见 `tests/ui/test_property_grid.cpp` 头部注释）。库内 `scene.h` 的既有使用者若同样自带 `main`，需同样处理。
