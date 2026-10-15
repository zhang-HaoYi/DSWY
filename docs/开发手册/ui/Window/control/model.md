# model 开发手册

> 模块文件：`include/UI/Window/control/model.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：控件模型 `model`（控件的持有与代理）与控件工厂体系 `factory` / `factory_impl` / `factory_registry`。
> 交叉链接：[README.md](../README.md)、[base.md](./base.md)、[../scene.md](../scene.md)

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
| [base.md](./base.md) | 控件基类 | `model` 持有 `std::unique_ptr<control_base>` |
| [../scene.md](../scene.md) | 场景 | 持有 `std::unique_ptr<model>` 列表，经 `model` 访问控件 |

设计要点：

1. `model` 是纯代理：位置、尺寸、状态、样式都转发给内部 `control_base`，自身只留名称、父子指针与裁剪矩形。
2. 工厂体系把 `control_type` 映射到构造函数，`model::load(type)` 通过注册表创建控件。
3. 状态与可见/启用联动：`set_state(hidden)` 同步 `set_visible(false)`，`set_state(disabled)` 同步 `set_enabled(false)`。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/model.h"
```

头文件内部相对引入：

```text
model.h
├── base.h（控件基类）
├── ../core/ui_event.h（ui_event）
├── ../utils/geometry.h（point、size、rect）
├── ../../../message/print.hpp（日志）
└── <memory>、<string>、<vector>、<unordered_map>、<functional>、<algorithm>
```

链接目标：无独立编译单元，全部内联。

## 3. 类型定义

### 3.1 class factory（抽象工厂接口）

| 成员 | 签名 | 说明 |
|---|---|---|
| `create` | `virtual control_base* create() = 0` | 构造控件，调用方接管所有权 |
| `get_type` | `virtual control_type get_type() const = 0` | 返回工厂对应的控件类型 |

### 3.2 class factory_impl<T>（模板工厂）

| 成员 | 实现 |
|---|---|
| `create()` | `new T()` |
| `get_type()` | `T::get_static_type()` |

### 3.3 class factory_registry（注册表单例）

| 成员 | 签名 | 说明 |
|---|---|---|
| `instance` | `static factory_registry& instance()` | 函数内静态单例 |
| `register_factory` | `void register_factory(control_type type, factory* f)` | 接管 `f` 所有权；同类型覆盖旧工厂；`f` 为空忽略 |
| `create_control` | `control_base* create_control(control_type type)` | 命中返回新控件，未注册返回 `nullptr` |
| `get_registered_types` | `std::vector<control_type> get_registered_types() const` | 返回已注册类型，顺序由 `unordered_map` 决定 |

### 3.4 class model（控件模型）

| 成员 | 类型 | 说明 |
|---|---|---|
| `type_` | `control_type` | 当前类型，默认 `control_type::none` |
| `control_` | `std::unique_ptr<control_base>` | 拥有的控件 |
| `name_` | `std::string` | 名称（`get_control()->get_name()` 的同步副本） |
| `parent_` / `scene_` | `model*` / `scene*` | 关联指针，不持有所有权 |
| `clip_rect_` / `has_clip_` | `rect` / `bool` | 可选渲染裁剪矩形 |

## 4. API 参考

### 4.1 加载与卸载

```cpp
void load(control_type type);
void unload();
```

`load` 流程（与实现一致）：① 记录 `type_`；② `factory_registry::create_control(type)` 并持有结果；③ 创建失败打印 `<UI_Control_Model> 加载控件失败: 类型 N`，此时 `control_` 为空。`unload` 释放控件并把 `type_` 复位为 `control_type::none`。

### 4.2 更新与渲染

```cpp
virtual void update(float delta_time);
virtual void render(ui_renderer* renderer);
```

| 方法 | 跳过条件 | 行为 |
|---|---|---|
| `update` | 控件为空、状态为 `disabled` 或 `hidden` | `control_->update(delta_time)` |
| `render` | 控件为空、renderer 为空、状态为 `hidden` 或 `disabled` | 有裁剪矩形时 `push_scissor` / `pop_scissor` 包住 `control_->render` |

### 4.3 裁剪

```cpp
void set_clip_rect(const ui::rect& r);
void clear_clip_rect();
```

`set_clip_rect` 保存矩形并置脏标志；`clear_clip_rect` 只清标志。裁剪在渲染时生效，用于滚动区域内的控件不越界绘制。

### 4.4 类型访问

```cpp
template<typename T> T* get();
template<typename T> const T* get() const;
control_type get_type() const;
bool is_type(control_type type) const;
```

`get<T>` 先比 `control_->get_type() == T::get_static_type()`，相等走 `static_cast`，否则 `dynamic_cast`（可用于跨类型转换，如取基类）。控件为空返回 `nullptr`。

### 4.5 状态与事件

```cpp
control_state get_state() const;
void set_state(control_state s);
bool has_state(control_state s) const;
virtual bool handle_event(ui_event& e);
```

`set_state(s)` 同步三个开关（与实现一致）：`set_visible(s != hidden)`、`set_enabled(s != disabled)`、`control_->set_state(s)`。控件为空时 `get_state()` 返回 `control_state::normal`。

`handle_event` 流程（与实现一致）：

1. 控件为空或状态为 `disabled`/`hidden` 返回 `false`。
2. 鼠标三类事件先 `hit_test`；`mouse_motion` 处理进入/离开：移入置 `hovered` 并回调 `on_mouse_enter()`，移出置 `normal` 并回调 `on_mouse_leave()`（`hovered` 与 `pressed` 都算"此前在内部"）。
3. 命中时 `mouse_button_down` 置 `pressed`；`pressed` 状态下收到 `mouse_button_up` 置回 `hovered`。
4. 最后把事件交给 `control_->handle_event(e)`。

### 4.6 位置、尺寸与样式代理

```cpp
void set_position(int x, int y);       point get_position() const;
void set_size(int w, int h);           size get_size() const;
rect get_bounds() const;
void set_background_color(const color& c);  color get_background_color() const;
void set_text_color(const color& c);
void set_name(const std::string& name);     const std::string& get_name() const;
void set_parent(model* parent);        model* get_parent() const;
void set_scene(class scene* s);        class scene* get_scene() const;
control_base* get_control();
const control_base* get_control() const;
```

控件为空时的回退值：`get_position()` 为 `point{0, 0}`，`get_size()` 为 `size{100, 30}`，`get_bounds()` 为 `rect{0, 0, 100, 30}`，`get_background_color()` 为 `color::white()`。`set_name` 同时写 `name_` 与 `control_->set_name(name)`。

## 5. 行为详解

| 行为 | 约定 |
|---|---|
| 工厂所有权 | `register_factory` 用 `unique_ptr` 接管传入指针，必须 `new` 出来传入，栈对象会被错误析构 |
| 同类型注册 | 后注册的工厂覆盖先注册的，旧工厂被析构 |
| 状态门槛 | `hidden`/`disabled` 的控件既不 update 也不渲染，也不响应事件 |
| 裁剪范围 | `clip_rect` 是逻辑像素坐标，与 `ui_renderer` 同坐标系 |

> ⚠️ `load()` 失败后 `type_` 仍是传入类型而 `control_` 为空，`is_type()` 会返回 `true` 但 `get<T>()` 返回 `nullptr`。判断加载是否成功用 `get_control() != nullptr`。

> ⚠️ `set_state(control_state::hovered)` 这类由交互驱动的状态会连带改 `visible`/`enabled` 吗？不会，只有 `hidden`/`disabled` 两个取值会改这两个开关。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/model.h"
#include "UI/Window/control/model/button.h"

using namespace ui;
using namespace ui::control;

int main() {
    // 1. 注册工厂（真实工程由 scene::ensure_builtin_controls 完成）
    factory_registry::instance().register_factory(
        button::get_static_type(), new factory_impl<button>());

    // 2. 通过模型加载控件
    model m;
    m.load(button::get_static_type());
    if (!m.get_control()) return 1;

    // 3. 代理设置与类型转换
    m.set_name("ok");
    m.set_position(0, 0);
    m.set_size(120, 36);
    auto* btn = m.get<button>();
    btn->set_text("OK");

    // 4. 事件：进入/离开与按下状态由 model 维护
    ui_event e;
    e.type = ui_event_type::mouse_motion;
    m.handle_event(e);
    return 0;
}
```

预期输出：加载失败时控制台打印 `<UI_Control_Model> 加载控件失败`；正常路径无输出。

> 示例未编译运行。`ui_event` 的鼠标字段设置见 [../core/ui_event.md](../core/ui_event.md)。

## 8. 常见问题

**`register_factory` 能传栈上工厂对象吗？** 不能。注册表用 `unique_ptr` 接管所有权，栈对象析构时会重复释放。写 `new factory_impl<button>()`。

**为什么控件鼠标"进入/离开"回调不触发？** 这套回调由 `model::handle_event` 的 hover 检测驱动。直接调 `control_->handle_event` 绕过 model 时不会触发 `on_mouse_enter`/`on_mouse_leave`。统一走 model 或场景分发。
