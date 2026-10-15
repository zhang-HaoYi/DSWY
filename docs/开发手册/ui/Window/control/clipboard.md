# clipboard 开发手册

> 模块文件：`include/UI/Window/control/clipboard.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：跨平台剪贴板操作（复制、粘贴、清空、文本检测）与剪贴板变化轮询监听。
> 交叉链接：[README.md](../README.md)、[text_input.md](./text_input.md)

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
| [text_input.md](./text_input.md) | 输入框 | Ctrl+V 走 SDL 剪贴板 API，不经本类 |

设计要点：两个静态工具类，无状态（`clipboard`）加一个轮询式监听器（`clipboard_watcher`）；Windows 用 Win32 剪贴板 API，Linux/macOS 通过 `xclip` 管道。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/clipboard.h"
```

平台分支：`_WIN32` 引入 `<windows.h>`；其他平台用 `<cstdio>` + `popen` 调 `xclip`。标准库依赖：`<string>`、`<functional>`。链接目标：无独立编译单元；Windows 需链接 user32，Linux 需安装 `xclip`。

## 3. 类型定义

### 3.1 class clipboard（全静态方法）

### 3.2 class clipboard_watcher

| 成员 | 类型 | 说明 |
|---|---|---|
| `callback` | `std::function<void(const std::string&)>` | 剪贴板变化回调 |
| `on_change_` | `callback` | 回调存储 |
| 内容缓存 | `std::string` | 上次轮询结果，由 `get_content()` 返回 |

## 4. API 参考

### 4.1 clipboard

```cpp
static bool copy(const std::string& text);
static std::string paste();
static bool copy_wide(const std::wstring& text);
static bool has_text();
static bool clear();
```

| 方法 | 成功 | 失败 | 说明 |
|---|---|---|---|
| `copy` | `true` | `false` | 空文本直接 `false`；Windows 打开剪贴板失败、分配失败也 `false` |
| `paste` | 剪贴板文本 | 空字符串 | Windows 读 `CF_UNICODETEXT`/`CF_TEXT`；其他平台 `xclip -o` |
| `copy_wide` | `true` | `false` | Windows 写 `CF_UNICODETEXT`；其他平台手工转 UTF-8 后走 `copy` |
| `has_text` | 有文本 `true` | `false` | Windows 查 `CF_UNICODETEXT`/`CF_TEXT`；其他平台看 `paste()` 是否为空 |
| `clear` | `true` | `false` | Windows `EmptyClipboard`；其他平台 `copy("")` |

### 4.2 clipboard_watcher

```cpp
void set_on_change(callback cb);
void poll();
const std::string& get_content() const;
```

`poll()` 每帧调用：取一次 `clipboard::paste()`，与缓存比较，变化则更新缓存并触发 `on_change`。

## 5. 行为详解

| 平台 | 实现方式 | 限制 |
|---|---|---|
| Windows | Win32 API（`OpenClipboard`/`SetClipboardData`/`GetClipboardData`） | 需要窗口消息环境 |
| Linux/macOS | `popen("xclip -selection clipboard", ...)` | 需要 `xclip` 在 PATH 中；`xclip` 不存在时 `copy` 返回 `false`、`paste` 返回空 |

非 Windows 分支的命令行固定为 `xclip`，文本经管道写入，不拼接进命令行（避免 Shell 注入）。

> ⚠️ `clipboard::clear()` 在非 Windows 平台是 `copy("")`，而 `copy("")` 对空文本返回 `false`。该路径上"清空"实际不会清空剪贴板，返回值也不是成功。

> ⚠️ `has_text()` 在非 Windows 平台等价于 `!paste().empty()`：剪贴板里是空字符串时返回 `false`，与 Windows 的格式检测语义不同。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/clipboard.h"
#include <iostream>

using namespace ui;

int main() {
    clipboard_watcher watcher;
    watcher.set_on_change([](const std::string& s) { /* 处理新内容 */ });

    if (clipboard::copy("hello")) {
        std::cout << clipboard::paste() << "\n";   // hello
    }
    watcher.poll();
    std::cout << clipboard::has_text() << "\n";    // 1
    return 0;
}
```

预期输出（Windows 或装有 xclip 的 Linux）：

```text
hello
1
```

> 示例未编译运行，输出依赖系统剪贴板环境。

## 8. 常见问题

**Linux 上 `copy` 一直返回 `false`？** 检查 `xclip` 是否安装并可在 PATH 找到。本实现固定调用 `xclip -selection clipboard`，不支持 `wl-copy`。

**`paste` 返回空就是剪贴板为空吗？** 不一定。非 Windows 平台上 `xclip` 缺失、无图形会话或剪贴板里是非文本，都会得到空字符串。判断"是否有文本"用 `has_text()` 并结合平台差异表理解语义。
