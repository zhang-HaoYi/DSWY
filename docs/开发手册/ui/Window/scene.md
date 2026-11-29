# scene 开发手册

> 模块文件：`include/UI/Window/scene.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：场景容器，管理控件树、生命周期状态、事件分发、焦点导航、布局传播、自绘标题栏与内置控件工厂注册。
> 交叉链接：[README.md](README.md)、[control/model.md](./control/model.md)、[window_titlebar.md](./window_titlebar.md)、[window_context.md](./window_context.md)

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

## 1. 模块定位

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [control/model.md](./control/model.md) | 控件模型与工厂注册表 | 场景持有 `std::unique_ptr<control::model>` 列表 |
| [window_context.md](./window_context.md) | 单窗口容器 | 持有场景并转发 resize 与事件 |
| [window_titlebar.md](./window_titlebar.md) | 自绘标题栏 | 由 `init_titlebar` 创建，渲染与事件都排在控件之前 |

设计要点：

1. 场景是控件所有权的唯一持有者，控件增删通过 `add_control` / `remove_control` 完成。
2. 事件分发是顺序消费模型：按控件注册顺序问一遍，第一个返回 `true` 的控件拿走事件。
3. 内置控件工厂用 `std::call_once` 保证多线程首次注册安全，`add_control` 内部自动触发注册。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/scene.h"
```

头文件内部相对引入（要点）：

```text
scene.h
├── control/model.h 与 control/model/*.h（26 个内置控件头，含 canvas、text_input、property_grid）
├── core/ui_event.h、core/ui_renderer.h
├── window_id.h、window_theme.h、window_titlebar.h
├── ../../message/print.hpp → include/message/print.hpp（日志）
└── <memory>、<mutex>、<string>、<vector>、<algorithm>、<functional>、<unordered_map>
```

链接目标：无独立编译单元；工厂注册与控件实现全部内联，依赖控件头与 `mylib_message`。

## 3. 类型定义

### 3.1 enum class scene_state

| 枚举值 | 含义 | 典型触发场景 |
|---|---|---|
| `inactive` | 未激活 | 构造默认值、`on_exit()` 之后 |
| `active` | 活动 | `on_enter()` / `on_resume()` 之后，可更新与渲染 |
| `paused` | 暂停 | `on_pause()` 之后，只更新不渲染 |
| `transition` | 过渡 | 用户自定义状态，`update`/`render` 均不执行 |

### 3.2 内置控件工厂注册（namespace ui::control）

| 函数 | 签名 | 说明 |
|---|---|---|
| `ensure_builtin_controls()` | `inline void ensure_builtin_controls()` | `std::call_once` 一次性注册，线程安全 |
| `register_builtin_controls()` | `inline void register_builtin_controls()` | 向后兼容别名，转发到 `ensure_builtin_controls()` |

已注册工厂（`factory_registry`，与实现一致）：`label`、`button`、`panel`、`split_panel`、`popup`、`toolbar`、`status_bar`、`scroll_list`、`context_menu`、`checkbox`、`progress_bar`、`slider`、`color_picker`、`image_popup`、`container`、`text_input`、`text_display`、`text_editor`、`i18n_label`、`i18n_button`、`sidebar`、`markdown_renderer`、`code_renderer`、`console_output`、`tree_view`、`property_grid`、`canvas`。

> ⚠️ `image` 与 `dropdown` 的注册在源码中被注释（"暂时移除"），`layout` 与 dock 系列也未注册。这些控件需自行 `factory_registry::register_factory` 才能用 `add_control` 创建，否则 `model::load` 失败、`add_control` 返回 `nullptr`。

## 4. API 参考

### 4.1 窗口绑定与尺寸

```cpp
void bind_window(window_id id);
window_id bound_window() const;
void set_size(int w, int h);
int width() const;
int height() const;
void on_resize(int w, int h);
```

`on_resize` 流程（与实现一致）：① 更新 `m_width`/`m_height`；② 有标题栏时把其 bounds 设为 `rect(0, 0, w, height())`；③ `layout_all_controls()` 传播布局；④ `dispatch_declarative_relayout(w, h)` 触发声明式重排钩子。

### 4.2 声明式重排钩子

```cpp
void add_declarative_relayout(const void* key, std::function<void(int, int)> hook);
void remove_declarative_relayout(const void* key);
std::weak_ptr<void> lifetime_token() const;
```

钩子按 key 存入 `unordered_map`，同 key 覆盖。`lifetime_token` 返回场景存续令牌的弱引用，scene 析构后自动失效，供声明式视图判断场景是否还在。

> ⚠️ 钩子回调内不要增删钩子、不要抛异常。`dispatch_declarative_relayout` 直接遍历 map 且无异常防护，回调内增删同类钩子会让正在遍历的容器行为未定义。

### 4.3 标题栏

```cpp
void init_titlebar(const window_theme& wtheme, const std::string& title, window_context* ctx = nullptr);
window_titlebar* get_titlebar();
window_titlebar* get_titlebar() const;
```

`init_titlebar` 只在 `wtheme.titlebar.enabled` 为真时创建标题栏（覆盖旧实例），bounds 为 `rect(0, 0, m_width, wtheme.titlebar.height)`；`ctx` 非空时保存到 `m_window_context`。`get_titlebar` 可能返回 `nullptr`。

### 4.4 生命周期与帧

```cpp
virtual void on_enter();   // state_ = active，打日志
virtual void on_exit();    // state_ = inactive，打日志
virtual void on_pause();   // state_ = paused
virtual void on_resume();  // state_ = active
virtual void update(float delta_time);
virtual void render(ui_renderer* renderer);
```

| 方法 | 状态门槛 | 行为 |
|---|---|---|
| `update` | `active` 或 `paused` | 逐个 `model->update(delta_time)` |
| `render` | 仅 `active`，且 renderer 非空 | 先 `m_titlebar->render`，再渲染 `control_state` 非 `hidden` 的控件 |

### 4.5 控件管理

```cpp
template<typename ControlType, typename... Args>
ControlType* add_control(Args&&... args);
template<typename ControlType>
ControlType* add_control_model();
control::model* add_control_model_ptr(std::unique_ptr<control::model> model);
void remove_control(control::model* model);
control::model* get_control(const std::string& name);
const std::vector<std::unique_ptr<control::model>>& get_controls() const;
```

| 方法 | 成功 | 失败 | 说明 |
|---|---|---|---|
| `add_control<T>(args...)` | 控件指针 | `nullptr` | 先确保工厂已注册，`model::load(T::get_static_type())` 后取控件，并把 `args...` 转发给 `set_text` |
| `add_control_model<T>()` | 控件指针 | `nullptr` | 同上，但不设置文本 |
| `add_control_model_ptr` | model 指针 | `nullptr`（传空） | 直接接管已有 model |
| `remove_control` | 无 | 未找到静默返回 | 从 `controls_` 中擦除，控件随之析构 |
| `get_control(name)` | model 指针 | `nullptr` | 按 `model->get_name()` 线性查找 |

### 4.6 事件与焦点

```cpp
virtual bool handle_event(ui_event& e);
bool dispatch_to_controls(ui_event& e);
std::function<bool(ui_event&)> on_wheel;
void navigate_focus(bool backward);
```

`handle_event` 流程（与实现一致）：

1. `state_ != active` 直接返回 `false`。
2. 有标题栏且 `m_titlebar->handle_event(e)` 消费则返回 `true`（含边缘缩放）。
3. `mouse_button_down` 时做焦点释放：遍历所有控件树，可聚焦且当前聚焦但未命中按下点的控件被 `set_focused(false)`。
4. `key_down` 且键码为 Tab：按 Shift 与否调 `navigate_focus(shift)`，返回 `true`。
5. `dispatch_to_controls(e)` 顺序分发，第一个消费者获胜；未消费的 `mouse_wheel` 交给 `on_wheel` 回调（返回 `true` 即视为消费）。

`navigate_focus` 流程：深度优先收集所有 `is_focusable()` 控件（每个模型的子树先遍历，根控件最后补入）；没有可聚焦控件则返回；当前无焦点时聚焦第一个，否则取消当前焦点并按 `backward` 前后环绕到下一个。

### 4.7 状态与关联

```cpp
scene_state get_state() const;  void set_state(scene_state s);
const std::string& get_name() const;  void set_name(const std::string& name);
scene_manager* get_manager() const;  void set_manager(scene_manager* manager);
void layout_all_controls();
```

`layout_all_controls` 对每个控件根调 `on_parent_resize(rect(0, 0, m_width, m_height))`，根控件为 `container` 时再调 `layout_children()`。`scene_manager` 是前向声明的关联指针，本模块不管理其生命周期。

## 5. 行为详解

| 行为 | 约定 |
|---|---|
| 控件所有权 | `controls_` 是 `unique_ptr` 容器，`remove_control` 触发析构，不要保存裸指针跨删除使用 |
| 事件顺序 | 标题栏 → 焦点释放 → Tab 导航 → 控件顺序分发 → 滚轮兜底 |
| 隐藏控件 | `control_state::hidden` 不渲染，但仍接收 `update` 与事件 |
| paused 状态 | `update` 继续执行，`render` 停止；适合暂停动画但仍需响应 |
| 渲染顺序 | 标题栏最先画，控件按 `controls_` 注册顺序后画（后画的覆盖先画的） |

> ⚠️ `add_control<T>(args...)` 把参数转发给 `set_text`。对没有 `set_text` 语义的控件（如 canvas）应使用 `add_control_model<T>()`，否则编译失败或设置出无意义文本。

## 6. 旧版兼容接口

| 接口 | 状态 | 等价替代 |
|---|---|---|
| `control::register_builtin_controls()` | 保留的兼容别名 | `control::ensure_builtin_controls()` |

## 7. 完整示例

```cpp
#include "UI/Window/scene.h"

using namespace ui;

int main() {
    scene sc;
    sc.set_name("main");

    // 1. 创建控件（工厂注册自动完成）
    auto* btn = sc.add_control<control::button>("OK");
    btn->set_position(10, 10);
    btn->set_size(120, 36);

    // 2. 事件分发
    sc.set_state(scene_state::active);
    ui_event e;
    e.type = ui_event_type::mouse_button_down;
    sc.handle_event(e);

    // 3. 焦点导航
    sc.navigate_focus(false);

    // 4. 渲染（渲染器来自适配器，见 core/ui_renderer.md）
    sc.render(nullptr);   // renderer 为空，直接返回
    return 0;
}
```

预期输出：无（`set_state`、事件分发与焦点切换都不产生输出）。

> 示例未编译运行。`control::button` 的接口见 [control/model/button.md](./control/model/button.md)。

## 8. 常见问题

**`add_control` 返回 `nullptr` 是什么原因？** 目标类型没在 `ensure_builtin_controls` 里注册（例如 `image`、`dropdown`、dock 系列），或 `model::load` 找不到工厂。先自行注册工厂，或改用已注册的控件。

**窗口 resize 后控件为什么没跟随？** 控件的 `stretch_mode` 是 `manual` 时不会被 `layout_all_controls` 重排。需要跟随窗口的控件设置 `fill` / `fill_h` / `fill_v` / `anchor`（见 [control/base.md](./control/base.md)）。
