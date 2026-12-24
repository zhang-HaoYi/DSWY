# ansi 模块手册

> 模块文件：`include/message/ansi.hpp`（声明 + 全部实现内联在头文件中，无对应 `.cpp`）
> 职责：ANSI 转义码常量定义与颜色/光标控制字符串生成，供控制台输出层拼装控制序列。
> 相关：[README.md](./README.md) · [console.md](./console.md)（唯一主要消费方）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [常量与类型定义](#3-常量与类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：只产出"转义序列字符串"，不直接写 `std::cout`；写终端的动作由 [console.md](./console.md) 与 [print.md](./print.md) 完成。
- 设计要点：
  1. 绝大多数常量是 `inline constexpr std::string_view`，零开销；仅 `reset` 是 `inline std::string`（**可变**，非 constexpr）。
  2. 动态颜色（256 色 / RGB / 光标位置）以 `[[nodiscard]]` 内联函数返回 `std::string`。
  3. 提供一组 `RESET`/`RED` 等宏做向后兼容，宏展开为 `ansi::xxx.data()`。

## 2. 引入方式与依赖

```cpp
#include "message/ansi.hpp"
```

头文件内部相对引入：`<string_view>`、`<string>`。无平台头、无链接目标（header-only）。

## 3. 常量与类型定义

### 3.1 可变变量

| 名称 | 类型 | 值 | 说明 |
|---|---|---|---|
| `ansi::reset` | `inline std::string`（可变） | `"\033[0m"` | 全部样式重置；可被用户改写（非常规用法） |

### 3.2 常量表（`inline constexpr std::string_view`）

| 分组 | 名称 | 转义序列 |
|---|---|---|
| 前景色（16 色） | `black red green yellow blue magenta cyan white` | `\033[30m` ～ `\033[37m` |
| 背景色（16 色） | `bg_black bg_red bg_green bg_yellow bg_blue bg_magenta bg_cyan bg_white` | `\033[40m` ～ `\033[47m` |
| 文本样式 | `bold dim italic underline blink reverse hidden strikethrough` | `\033[1m` ～ `\033[9m` |
| 高亮前景 | `bright_black … bright_white` | `\033[90m` ～ `\033[97m` |
| 高亮背景 | `bg_bright_black … bg_bright_white` | `\033[100m` ～ `\033[107m` |
| 光标/清屏 | `cursor_hide cursor_show cursor_home cursor_save cursor_restore clear_screen clear_line clear_line_to_end clear_line_to_begin` | `\033[?25l`、`\033[?25h`、`\033[H`、`\033[s`、`\033[u`、`\033[2J`、`\033[K`、`\033[0K`、`\033[1K` |

### 3.3 兼容宏

| 宏 | 展开 |
|---|---|
| `RESET` | `ansi::reset.data()` |
| `BLACK` … `WHITE` | `ansi::black.data()` … `ansi::white.data()` |
| `BOLD` | `ansi::bold.data()` |
| `BG_BLACK` … `BG_WHITE` | `ansi::bg_black.data()` … `ansi::bg_white.data()` |

> ⚠️ 宏在头文件里**无条件定义**（无 `#ifndef` 保护），与用户代码同名宏冲突时以定义顺序为准；新代码建议直接用 `ansi::` 常量。

## 4. API 参考

### 4.1 256 色

```cpp
[[nodiscard]] inline std::string color_256(unsigned int color_index);
[[nodiscard]] inline std::string bg_color_256(unsigned int color_index);
```

| 参数 | 说明 |
|---|---|
| `color_index` | 0–255；**> 255 时钳到 255**（不报错） |

返回：`"\033[38;5;<n>m"`（前景）/ `"\033[48;5;<n>m"`（背景）。

### 4.2 True Color（RGB）

```cpp
[[nodiscard]] inline std::string true_color(unsigned char r, unsigned char g, unsigned char b);
[[nodiscard]] inline std::string bg_true_color(unsigned char r, unsigned char g, unsigned char b);
```

返回：`"\033[38;2;R;G;Bm"` / `"\033[48;2;R;G;Bm"`，无失败分支。

### 4.3 光标定位

```cpp
[[nodiscard]] inline std::string cursor_position(unsigned int row, unsigned int col);
[[nodiscard]] inline std::string cursor_move(int rows, int cols);
```

| 函数 | 行为 |
|---|---|
| `cursor_position(row, col)` | 返回 `"\033[<row>;<col>H"`（绝对定位，行列都从 1 起为终端惯例，函数不校验） |
| `cursor_move(rows, cols)` | 分量相对移动：`rows>0`→`B`（下移）、`rows<0`→`A`（上移，取 `-rows`）；`cols>0`→`C`（右移）、`cols<0`→`D`（左移）；为 0 的分量不产生序列 |

## 5. 行为详解

| 场景 | 结果 |
|---|---|
| `color_256(300)` | 返回 255 号色序列（钳位），无错误信号 |
| `cursor_move(0, 0)` | 返回空字符串 |
| 终端不支持 ANSI | 不做探测；序列会原样显示为乱码，是否可用由调用方（`console_manager::is_TTY_available`）判断 |

## 6. 完整示例

```cpp
#include "message/ansi.hpp"
#include <iostream>

int main() {
    // ① 基础颜色
    std::cout << ansi::red << "red text" << ansi::reset << "\n";
    // ② 256 色（钳位安全）
    std::cout << ansi::color_256(196) << "orange-ish" << ansi::reset << "\n";
    // ③ 相对光标：下移 2 行、右移 3 列
    std::cout << ansi::cursor_move(2, 3) << "<- moved\n";
}
```

预期输出（颜色显示因终端而异）：

```text
red text
orange-ish
   <- moved
```

## 7. 常见问题

**为什么 `ansi::reset` 不能是 `constexpr`？**
结论：它被声明为可写的 `inline std::string`（头文件注释标注"可变变量"）。依据：`include/message/ansi.hpp` 中 `inline std::string reset = "\033[0m";`，其余才是 `inline constexpr std::string_view`。需要编译期常量时用字面量 `"\033[0m"` 或只读常量。

**`RESET` 宏和 `ansi::reset` 怎么选？**
结论：新代码用 `ansi::reset`。`RESET` 等宏是向后兼容层且无 `#ifndef` 保护，存在污染全局宏空间的风险（见 §3.3 提醒）。
