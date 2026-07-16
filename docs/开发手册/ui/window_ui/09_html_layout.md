# Window UI 模块：HTML 文本化布局保存/加载器

> **版本**: v4.6.0 | **最后更新**: 2026-07-13 | **状态**: 生产就绪

---

## 1. 概述

Window UI 提供将控件树保存为 HTML 文件，并从 HTML 文件加载还原布局的能力。该机制使用纯文本描述界面结构，便于：

- 可视化设计器导出/导入界面
- 运行时动态加载界面配置
- 主题无关的布局持久化
- 版本控制友好的界面定义

---

## 2. 核心组件

| 文件 | 说明 |
|------|------|
| `include/UI/Window/html/ui_html_mapping.h` | HTML 标签 ↔ `control_type` 映射、属性解析、样式同步 |
| `include/UI/Window/html/ui_html_serializer.h` | 控件树 → HTML 字符串/文件 |
| `include/UI/Window/html/ui_html_loader.h` | HTML 字符串/文件 → 控件树 |
| `include/UI/Window/html/ui_html_error.hpp` | 统一错误码 `ui::html::error` + `ui_html_result<T>` |
| `src/ui_core/ui_html_serializer.cpp` | 序列化实现 |
| `src/ui_core/ui_html_loader.cpp` | 加载实现 |

---

## 3. 保存场景

```cpp
#include <UI/Window/html/ui_html_serializer.h>

ui::scene sc;
sc.set_size(900, 650);

// 添加控件...
auto* btn = sc.add_control_model<ui::control::button>();
btn->set_name("ok_btn");
btn->set_text("确定");
btn->set_position(30, 90);
btn->set_size(120, 40);

// 保存为字符串
auto result = ui::html::save_scene(sc);
if (result.ok()) {
    std::cout << result.value();
}

// 保存为文件
auto file_result = ui::html::save_to_file(sc, "layout.html");
if (!file_result.ok()) {
    std::cerr << ui::html::error_message(file_result.error()) << "\n";
}
```

---

## 4. 加载场景

```cpp
#include <UI/Window/html/ui_html_loader.h>

ui::scene sc;
auto result = ui::html::load_scene(sc, R"(
    <window width="900" height="650">
        <container id="root" x="0" y="32" width="900" height="618" bg-color="#F5F5F5">
            <label id="title" text="HTML 布局可视化" x="30" y="30" width="300" height="40"
                   text-color="#333333"/>
            <button id="ok_btn" text="确定" x="30" y="90" width="120" height="40"
                    bg-color="#4080FF" text-color="#FFFFFF"/>
        </container>
    </window>
)");

if (!result.ok()) {
    std::cerr << "加载失败: " << ui::html::error_message(result.error()) << "\n";
}
```

---

## 5. 支持的 HTML 标签

| 标签 | 对应控件 | 说明 |
|------|----------|------|
| `<window>` | 场景根节点 | 必须作为根标签，包含 `width`、`height` |
| `<container>` | `ui::control::container` | 通用容器，支持嵌套子控件 |
| `<panel>` | `ui::control::panel` | 可折叠面板，支持嵌套子控件 |
| `<button>` | `ui::control::button` | 按钮 |
| `<label>` | `ui::control::label` | 文本标签 |
| `<split-panel>` | `ui::control::split_panel` | 分割面板，支持 `split-ratio` |

---

## 6. 通用属性

| 属性 | 类型 | 说明 |
|------|------|------|
| `id` | string | 控件名称，加载后可通过 `scene::get_control(id)` 查找 |
| `text` | string | 控件文本 |
| `x` | int | 控件左上角 x 坐标 |
| `y` | int | 控件左上角 y 坐标 |
| `width` | int | 宽度 |
| `height` | int | 高度 |
| `visible` | bool | 是否可见，默认 `true` |
| `enabled` | bool | 是否启用，默认 `true` |
| `stretch` | enum | `manual` / `fill` / `fill-h` / `fill-v` / `anchor` |
| `anchor-x` | int | `stretch="anchor"` 时生效 |
| `anchor-y` | int | `stretch="anchor"` 时生效 |
| `bg-color` | color | 背景色，格式 `#RGB` / `#RGBA` / `#RRGGBB` / `#RRGGBBAA` |
| `text-color` | color | 文本色 |
| `border-color` | color | 边框色 |
| `border-width` | int | 边框宽度 |

---

## 7. 样式同步机制

HTML 属性通过 Mixin 接口设置到控件，再通过 `sync_style_to_control` 同步到控件真实 `style_` 结构，确保渲染可见。序列化时通过 `sync_style_from_control` 从真实 `style_` 读回 Mixin 属性。

> **注意**: `panel` 通过 override `set_background_color` / `get_background_color` 等直接映射到私有成员，不再通过 `container*` 强转，避免未定义行为。

---

## 8. 自绘制标题栏注意事项

当 `ui_config.custom_titlebar = true` 且 `ui_config.borderless = true` 时，窗口使用自绘制标题栏，默认高度 32。顶层容器应设置 `y="32"`，避免控件被标题栏遮挡。

```cpp
ui::ui_config cfg;
cfg.title = "HTML 布局可视化";
cfg.width = 900;
cfg.height = 650;
cfg.custom_titlebar = true;  // 启用自绘制标题栏
cfg.borderless = true;       // 无边框窗口

auto win_id = wm.create_window(cfg);
```

对应 HTML：

```html
<window width="900" height="650">
    <container id="root" x="0" y="32" width="900" height="618" bg-color="#F5F5F5">
        <!-- 控件内容 -->
    </container>
</window>
```

---

## 9. JS 动画桥接器

### 概述

`js_animation_bridge` 将 JavaScript 动画指令转换为 Window UI 补间动画，实现 JS 脚本驱动 UI 动画。

### 核心组件

| 文件 | 说明 |
|------|------|
| `include/UI/Window/html/js_animation_bridge.h` | JS 动画桥接器接口 |
| `src/ui_core/js_animation_bridge.cpp` | 桥接器实现 |

### JS API

```javascript
// 设置控件样式
set_style(selector, property, value)
// selector: CSS选择器（如 "#btn1", ".panel"）
// property: "background_color", "text_color", "x", "y"
// value: 颜色值（"#FF0000"）或坐标值

// 创建补间动画
animate(selector, target_x, target_y, duration_ms)
// duration_ms: 动画持续时间（毫秒）

// 绑定按钮点击到JS函数
on_click(selector, js_func_name)
```

### C++ 使用示例

```cpp
#include <UI/Window/html/js_animation_bridge.h>
#include <parser/html/js_bridge.h>

// 创建JS上下文和动画桥接器
auto js_ctx = parser::html::create_js_context();
ui::html::js_animation_bridge bridge(scene, *js_ctx);
bridge.register_animation_api();

// 注册JS函数
js_ctx->evaluate_script(R"(
    function change_color() {
        __set_style_selector = '#btn1';
        __set_style_property = 'background_color';
        __set_style_value = '#FF0000';
        set_style();
    }
)");

// 绑定按钮点击
js_ctx->evaluate_script(R"(
    __on_click_selector = '#btn1';
    __on_click_func = 'change_color';
    on_click();
)");

// 在渲染循环中推进动画
while (running) {
    wm.process_events();
    wm.update(dt);
    js_ctx->evaluate_script("update_animations()");
    wm.render_all();
}
```

### 已知限制

- QuickJS-ng 无内置 `setTimeout`/`setInterval`，需自行实现
- `on_click` 绑定可能与 JSClassDef 注册有关，待排查
- 补间动画使用 ease_out 缓动曲线

---

## 10. 生命周期与所有权

- 加载后，**场景只持有顶层控件**的 `model`。
- 容器/面板的子控件 `model` 通过 `adopt_child_model()` 转移给父容器持有。
- 销毁场景时，顶层 `model` 析构会连带销毁其下所有子控件 `model`。

---

## 10. 测试

| 测试文件 | 说明 | 状态 |
|----------|------|------|
| `tests/test_ui_html_layout.cpp` | 序列化/反序列化单元测试（颜色、容器、文件 IO、错误处理、split_panel） | 13/13 通过 |
| `tests/test_ui_html_visual.cpp` | 真实窗口可视化测试，验证自绘制标题栏下控件加载与渲染 | 1/1 通过，`--visual` 模式 draw_calls=14 |

---

## 11. 常见错误

| 错误码 | 含义 | 常见原因 |
|--------|------|----------|
| `parse_failed` | HTML 解析失败 | 标签未闭合、非法字符 |
| `unknown_tag` | 未知标签 | 使用了未映射的 HTML 标签 |
| `invalid_attribute` | 属性非法 | 颜色格式错误、数字解析失败 |
| `invalid_hierarchy` | 层级非法 | 根节点不是 `<window>` |
| `factory_create_failed` | 工厂创建失败 | 控件类型未注册 |
| `file_io_error` | 文件 IO 失败 | 文件无法打开或写入失败 |
