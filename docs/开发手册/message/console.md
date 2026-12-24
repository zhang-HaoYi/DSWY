# console 模块手册

> 模块文件：`include/message/console.hpp`（声明）+ `src/message/console.cpp`（实现）
> 职责：控制台管理单例——UTF-8/VT 设置、TTY 检测、颜色与光标控制，并为打印层提供全局互斥锁。
> 相关：[README.md](./README.md) · [ansi.md](./ansi.md)（转义序列来源）· [print.md](./print.md)（主要消费方）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：只操作终端状态（编码、颜色、光标）；ANSI 序列内容由 [ansi.md](./ansi.md) 提供，格式化/落盘由 [print.md](./print.md) 负责。
- 设计要点：
  1. 进程级单例（`get_instance()` 内静态对象），首次获取时执行 `check_TTY()` + `set_console_utf8()` 一次性初始化。
  2. 所有输出动作都可带 `is_internal` 参数：`false` 时自己加锁，`true` 时假定调用方已持锁（供 `print` 内部复用，避免递归死锁）。
  3. `get_mutex()` 暴露内部互斥锁，是打印/进度条组件的统一输出临界区。

## 2. 引入方式与依赖

```cpp
#include "message/console.hpp"
```

内部引入：`ansi.hpp`、`../config.hpp`（`MYLIB_API`）、`<iostream>/<mutex>/<string>/<string_view>/<locale>`；平台头 Windows `<windows.h>`（定义 `NOMINMAX`、`_WINSOCKAPI_` 防污染），非 Windows `<unistd.h>`。实现文件 `src/message/console.cpp` 另含 `<locale.h>`。

链接目标：`message` 基础库。

## 3. 类型定义

### `class MES::console_manager`（`MYLIB_API`）

公开数据成员：

| 字段 | 类型 | 初值（构造函数） | 说明 |
|---|---|---|---|
| `now_bg_color` | `std::string_view` | `ansi::bg_black` | 当前背景色（随 `set_bg_color` 更新） |
| `now_color` | `std::string_view` | `ansi::white` | 当前前景色（随 `set_color` 更新） |

## 4. API 参考

### 4.1 单例与锁

```cpp
static console_manager& get_instance();
std::mutex& get_mutex();
MYLIB_API console_manager& get_console();   // 全局便捷函数，等价 get_instance()
```

`get_instance()` 流程（与实现一致）：
1. 返回函数内静态实例。
2. 首次（`is_init == false`）依次调 `check_TTY()`、`set_console_utf8()`，置 `is_init = true`。

### 4.2 编码与 TTY

```cpp
void set_console_utf8();
void check_TTY();
[[nodiscard]] bool is_TTY_available() const;
```

| 函数 | 行为 |
|---|---|
| `set_console_utf8()` | Windows：`SetConsoleCP/SetConsoleOutputCP(CP_UTF8)`、给标准输出开 `ENABLE_VIRTUAL_TERMINAL_PROCESSING`、`setlocale(LC_ALL,"zh_CN.UTF-8")`；非 Windows：无操作 |
| `check_TTY()` | 仅在 `!is_init` 时生效：Windows 恒 `is_TTY=true`；非 Windows 用 `isatty(STDOUT_FILENO)` |
| `is_TTY_available()` | 返回 `is_TTY` |

### 4.3 颜色 / 光标（所有函数签名一致地带 `bool is_internal = false`）

```cpp
void set_color(std::string_view color = ansi::reset, bool is_internal = false);
void set_bg_color(std::string_view color = ansi::reset, bool is_internal = false);
void clear_screen(bool is_internal = false);
void set_cursor_pos(int x, int y = 0, bool is_internal = false);
void move_cursor(int x, int y = 0, bool is_internal = false);
void cursor_back_to_line_head(bool is_internal = false);
void save_cursor_pos(bool is_internal = false);
void restore_cursor_pos(bool is_internal = false);
```

| 函数 | 输出动作 | 状态更新 |
|---|---|---|
| `set_color` | `std::cout << color` | `now_color = color` |
| `set_bg_color` | `std::cout << color` | `now_bg_color = color` |
| `clear_screen` | `ansi::clear_screen` 后 `set_cursor_pos(0,0,true)` | — |
| `set_cursor_pos(x,y)` | `ansi::cursor_position(x,y)`（**x=行、y=列，直接转给 `ESC[x;yH`**） | — |
| `move_cursor(x,y)` | `ansi::cursor_move(x,y)`（x=行分量、y=列分量） | — |
| `cursor_back_to_line_head` | `"\r"` | — |
| `save_cursor_pos` / `restore_cursor_pos` | `ansi::cursor_save` / `ansi::cursor_restore` | — |

### 4.4 析构

`~console_manager()` 输出 `ansi::reset`（进程退出时恢复终端样式）。

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| `is_internal` 语义 | `false`：函数内 `std::lock_guard` 加 `mtx_`；`true`：跳过加锁。⚠️ 传 `true` 而未持锁会产生数据竞争 |
| `clear_screen` 的锁 | 自身**不加锁**，但内部调 `set_cursor_pos(0,0,true)`；并发调用需调用方自己持 `get_mutex()` |
| `set_cursor_pos` 参数顺序 | ⚠️ 是 `(行, 列)`；默认 `y=0` 即 `ESC[x;0H`，终端按 1 起解释行列，0 通常被当作 1 |
| 初始化时机 | 首次 `get_instance()` 时；`check_TTY` 的 `!is_init` 判断意味着只有第一次调用会检测 TTY |
| 线程安全 | 数据成员读写与输出在 `mtx_` 保护下（`is_internal=false` 时）；`now_color/now_bg_color` 为公开可写字段，外部直接改写不受锁保护 |

## 6. 完整示例

```cpp
#include "message/console.hpp"
#include <iostream>

int main() {
    auto& con = MES::get_console();          // ① 获取单例（顺带 UTF-8/TTY 初始化）
    std::cout << "TTY: " << con.is_TTY_available() << "\n";
    {
        std::lock_guard<std::mutex> lock(con.get_mutex());  // ② 一批操作持锁
        con.set_color(ansi::cyan, true);                     // ③ is_internal=true，复用外层锁
        std::cout << "cyan line\n";
        con.set_color(ansi::reset, true);
    }
}
```

预期输出：

```text
TTY: 1
cyan line
```

## 7. 常见问题

**进度条为什么用 `try_lock` 而不是直接加锁？**
结论：`ProgressBar` 的构造/更新与普通 `print` 共用 `get_console().get_mutex()`，但进度条绘制要覆盖当前行、不允许长时间阻塞业务线程，因此拿不到锁就跳过本次绘制（见 [progress_bar.md](./progress_bar.md)）。

**Windows 下颜色不生效？**
结论：`set_console_utf8` 已尝试开 `ENABLE_VIRTUAL_TERMINAL_PROCESSING`；若控制台宿主不支持 VT（如旧 conhost 配置），ANSI 序列会原样显示。可用 `is_TTY_available()` 判断（Windows 恒 true，探测不了宿主能力）。
