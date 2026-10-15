# interactive_menu 开发手册

> 模块文件：`include/UI/Terminal/control/interactive_menu.h`（全部实现内联在头文件中，无对应 `.cpp`）
> 职责：全屏交互菜单 `interactive_menu`：键盘导航、数字快捷键、鼠标选择、回退文本模式。
> 交叉链接：[../README.md](../README.md)、[popup_menu.md](./popup_menu.md)、[../../terminal_ui.md](../../terminal_ui.md)

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

---

## 1. 模块定位

`interactive_menu.h` 提供终端全屏交互菜单 `ui::interactive_menu`，支持方向键与翻页键导航、数字快捷键选择、鼠标悬停高亮、左键选择、右键取消、滚轮滚动。菜单全屏渲染于屏幕 `(0, 0)`，标题区占顶部 3 行，页脚区占底部 3 行。终端原始模式与事件读取委托给 `terminal_ui_manager`。

本模块是独立类，不继承 `terminal_widget`，不属于控件树。内部复用一张全屏画布做跨帧差异渲染。

> ⚠️ `menu_item`、`menu_action`、`menu_result`、`interactive_menu` 都在命名空间 `ui` 下，不在 `ui::terminal` 下。只有 `terminal_ui_manager`、`canvas` 等来自 `ui::terminal`。

全部实现内联在头文件中，无对应 `.cpp` 文件。

## 2. 引入方式与依赖

```cpp
#include <UI/Terminal/control/interactive_menu.h>
```

| 依赖 | 用途 |
|---|---|
| `../terminal_ui.h` | `terminal_ui_manager`、`input_event`、`terminal_mouse_event`、`tr()`、`terminal_theme_manager` |
| `../text_utils.h` | `truncate_utf8` |
| `<vector>` `<string>` `<functional>` `<iostream>` `<thread>` `<chrono>` | 标准库 |

构建归属：`mylib_UI`（INTERFACE 库）。绘制走 `terminal::primitives` 与 `terminal::canvas`（经 `../terminal_ui.h` 传递引入）。

## 3. 类型定义

### 3.1 `menu_item`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `id` | `int` | `-1` | 业务编号，选中时作为 `menu_result::selected_id` 返回 |
| `label` | `std::string` | 空 | 显示名，渲染与回退模式都经 `tr()` 翻译 |
| `description` | `std::string` | 空 | 描述，非空时替代页脚显示 |
| `enabled` | `bool` | `true` | 是否可选 |

构造：`menu_item()`；`menu_item(id, label, desc = "")`（`enabled` 恒 true）；`menu_item(id, label, desc, enabled_val)`。

### 3.2 `menu_action` 与 `menu_result`

```cpp
enum class menu_action { selected, cancelled, none };

struct menu_result {
    menu_action action = menu_action::none;
    int selected_id = -1;
};
```

## 4. API 参考

### 4.1 构造与生命周期

```cpp
interactive_menu();
~interactive_menu();                              // 调用 restore()
interactive_menu(const interactive_menu&) = delete;
interactive_menu& operator=(const interactive_menu&) = delete;
interactive_menu(interactive_menu&&) = default;
interactive_menu& operator=(interactive_menu&&) = default;
```

### 4.2 菜单配置

| 签名 | 说明 |
|---|---|
| `void set_title(const std::string& title)` | 标题，默认 `"Menu"` |
| `void set_subtitle(const std::string& subtitle)` | 副标题，默认空 |
| `void set_footer(const std::string& footer)` | 页脚提示，默认 `"Up/Down: Navigate  Enter: Select  Esc: Back"` |
| `void add_item(const menu_item& item)` | 追加菜单项 |
| `void clear_items()` | 清空菜单项，选中与滚动归零 |
| `void set_selected_index(int index)` | 设置选中下标，越界忽略 |
| `void set_background_color(const terminal::terminal_color& bg)` | 背景色，默认取 `terminal_theme_manager` 当前调色板的 `bg`（构造时取值） |

### 4.3 运行

```cpp
menu_result run();
```

- 菜单项为空时直接返回 `{cancelled, -1}`。
- 原始模式开启失败时走 `fallback_run()`（文本菜单）。
- 成功进入交互循环后，选中返回 `{selected, 选中项的 id}`，取消返回 `{cancelled, -1}`。两种出口都会调用 `restore()` 退出原始模式并恢复光标。

### 4.4 事件与查询

| 签名 | 说明 |
|---|---|
| `[[nodiscard]] int get_selected_index() const` | 当前选中下标 |
| `menu_action handle_key(int key)` | 处理按键（也可脱离 `run()` 单独调用） |
| `menu_action handle_mouse(const terminal::terminal_mouse_event& m)` | 处理鼠标事件 |

`handle_key` 键位（类内静态常量，注释声明与 `terminal_ui_manager` 一致）：

| 常量 | 值 | 行为 |
|---|---|---|
| `KEY_UP` / `KEY_LEFT` | `0x0100` / `0x0102` | 上移一项（跳过禁用项，循环绕回） |
| `KEY_DOWN` / `KEY_RIGHT` | `0x0101` / `0x0103` | 下移一项 |
| `KEY_PAGE_UP` / `KEY_PAGE_DOWN` | `0x0107` / `0x0108` | 上下移 5 项 |
| `KEY_HOME` / `KEY_END` | `0x0105` / `0x0106` | 第一个 / 最后一个可用项 |
| `KEY_ENTER` | `'\r'`（13） | 选中当前项（须为可用项），返回 `selected` |
| `KEY_ESC` / `'q'` / `'Q'` | `27` / 字符 | 返回 `cancelled` |
| `'1'`～`'9'` | 字符 | 直接选中第 N 项（可用时返回 `selected`） |
| `KEY_NONE` | `-1` | 无 |

## 5. 行为详解

### 5.1 交互循环

`run()` 先 `enable_raw_mode()`，成功后 `initialize({})`（默认 `terminal_config`），随后循环：检测终端 resize、渲染、`poll_event_nowait()` 非阻塞取事件、分发给 `handle_key` / `handle_mouse`、按返回值决定退出，每轮 `sleep_for(20ms)`。轮询而非阻塞读键是为了及时感知 resize 并重建画布。

### 5.2 渲染布局

- 首帧或终端尺寸变化时重建全屏画布（背景 `bg_color_`）并输出一次 `\033[2J\033[H` 清屏，之后靠画布差异渲染增量更新。
- 全屏圆角边框。标题（加粗、`title` 色）居中于第 0 行，副标题（`dim`）居中于第 1 行，第 2 行是横线分隔。
- 菜单项从第 3 行开始，左起第 3 列，最大宽度 `终端宽 - 6`，超长用 `truncate_utf8` 截断。每行前缀：选中项 `" > "`，第 1～9 项 `" N. "`，第 10 项起 `"N. "`。选中项反色加粗（`accent` 背景），禁用项 `dim`，普通项 `fg`。
- 可见行数 `max(1, 终端高 - 6)`。项数超过可见行数时，右缘画竖向进度条（按选中位置比例）。
- 底部倒数第 3 行是横线分隔，倒数第 2 行是页脚：默认显示 `footer_`，选中项的 `description` 非空时改显该描述。标题、副标题、页脚、菜单项文本都经 `tr()` 翻译。

### 5.3 导航与选中

`move_selection(delta)` 从当前位置按 `delta` 步进，走出边界时循环绕回，跳过 `enabled == false` 的项，最多尝试 `items_.size()` 次。`KEY_HOME` / `KEY_END` 跳到第一个 / 最后一个可用项。选中变化后 `adjust_scroll()` 保证选中项落在可见窗口内（滚动量按“顶部第 3 行起的窗口”计算）。

数字键 `1`～`9` 直接把 `selected_index_` 设为 `数字 - 1` 并立即返回 `selected`（该项须可用，否则返回 `none` 但选中位置已移动）。

### 5.4 鼠标行为

| 事件 | 行为 |
|---|---|
| 移动（`move`） | 悬停行若命中可用项，选中高亮跟随，返回 `none` |
| 滚轮（`wheel`） | `wheel_delta > 0` 上移一项，`< 0` 下移一项 |
| 左键按下（`button == 1`） | 命中可用项则选中并返回 `selected` |
| 右键按下（`button == 2`） | 返回 `cancelled` |
| 其他 | 忽略（双击事件不处理，注释说明双击前必有 press） |

命中换算：`行 = m.y - 3`，`项 = scroll_offset_ + 行`。

> ⚠️ 命中判断只检查“行不小于 0”和“项不越 `items_` 上界”，没有可见窗口的行数上界，也不检查 x 坐标。点击页脚、分隔线甚至底边框所在的行，若换算出的项号仍在 `items_` 范围内，会被当作点击了未显示在窗口内的菜单项。x 方向任意列都命中同行。

### 5.5 已知实现缺陷

> ⚠️ 按数字键 `'0'` 会越界。按键处理里 `num <= items_.size()` 对 `num == 0` 恒成立，随后 `selected_index_` 被置为 `-1` 并直接读取 `items_[-1]`，属未定义行为。调用 `handle_key` 或 `run()` 时不要按 `'0'`。

> ⚠️ 全部菜单项禁用时键盘无法退出。`process_key()` 在可用项计数为 0 时一律返回 `none`，ESC 和 `q` 也被拦截。此时 `run()` 只能靠鼠标右键取消，否则循环不止。建议确保至少一个可用项，或避免整菜单禁用。

> ⚠️ 同一个 `interactive_menu` 对象第二次调用 `run()`，结束后不会退出原始模式。`restore()` 用 `restored_` 保证只执行一次，但该标志在再次 `run()` 之前不复位，第二次的 `restore()` 直接跳过，终端保持 raw 状态。一对象一次 `run()`，或在第二次运行前自行 `disable_raw_mode()`。

> ⚠️ 滚轮路径不检查可用项计数。全部禁用时滚轮最终会把选中停在某个禁用项上（步进循环达到尝试上限后放弃跳过）。

### 5.6 回退文本模式

原始模式开启失败时 `fallback_run()` 用 `std::cout` 打印编号列表（禁用项带 `[禁用]` 标记），提示 `请输入编号 (0 返回):`，`std::getline` 读一行并 `std::stoi` 解析：`0` 或解析失败或越界或选到禁用项都返回 `{cancelled, -1}`；合法且可用返回 `{selected, id}`。异常被 `catch (...)` 吞掉。该路径没有循环，一次输入即返回。

## 6. 旧版兼容接口

无。

## 7. 完整示例

演示菜单构建、快捷键与导航跳过禁用项。未运行验证，预期输出按源码推导。

```cpp
#include <UI/Terminal/control/interactive_menu.h>
#include <iostream>

int main() {
    ui::interactive_menu menu;
    menu.set_title("File");
    menu.add_item({10, "Open", "打开文件"});
    menu.add_item({20, "Save", "保存", false});   // 禁用
    menu.add_item({30, "Quit", "退出"});

    std::cout << (menu.handle_key('1') == ui::menu_action::selected) << "\n"; // 1
    std::cout << (menu.get_selected_index() == 0) << "\n";                    // 1

    menu.handle_key(interactive_menu::KEY_DOWN);   // 跳过禁用的第 2 项
    std::cout << (menu.get_selected_index() == 2) << "\n";                    // 1

    std::cout << (menu.handle_key('q') == ui::menu_action::cancelled) << "\n"; // 1

    menu.set_selected_index(99);                   // 越界忽略
    std::cout << (menu.get_selected_index() == 2) << "\n";                    // 1

    menu.clear_items();
    std::cout << (menu.get_selected_index() == 0) << "\n";                    // 1
    return 0;
}
```

预期输出（未运行验证）：

```
1
1
1
1
1
1
```

## 8. 常见问题

**Q：菜单返回的 `selected_id` 是什么？**

`menu_item::id`，即 `add_item` 时传入的业务编号，与显示序号无关。回退文本模式同样返回 `id`。

**Q：为什么选中项的描述盖住了页脚提示？**

渲染时若选中项 `description` 非空，页脚区域改显该描述。需要固定页脚时保持 `description` 为空。

**Q：能在一个对象上反复 `run()` 吗？**

不建议。第二次运行结束后终端不会退出原始模式（见 5.5 节）。每次交互新建对象最稳妥。

**Q：`handle_key` / `handle_mouse` 能脱离 `run()` 使用吗？**

可以。两者是公开接口，不做任何终端模式切换，适合接到自有的事件循环里。注意此时渲染、`restore()` 都由调用方负责。

**Q：数字键选到禁用项为什么没反应？**

`selected_index_` 已移动到该项，但因 `enabled == false` 返回 `none`，不触发选中。用方向键或 `KEY_HOME` / `KEY_END` 可移动到可用项。

---

> 待确认清单：
> 1. `include/config/language.h`（`tr()` 翻译表来源）不在授权读取范围，翻译键与词条未核对。
> 2. `include/message/ansi.hpp` 不在授权读取范围，与 `terminal_ui_manager` 事件层的交叉行为未核对。
> 3. 本手册示例未编译运行，输出按源码推导。
