# theme 开发手册

> 模块文件：`include/UI/Terminal/theme.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：定义终端调色板 `terminal_palette`（5 套内置主题）与全局主题管理器 `terminal_theme_manager`。
> 交叉链接：[README.md](README.md)、[color.md](./color.md)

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
| [color.md](./color.md) | 颜色值与 ANSI 生成 | 调色板字段类型全部是 `terminal_color` |
| 控件（`control/`） | 绘制 | 控件渲染时从 `terminal_theme_manager::palette()` 取色 |

设计要点：

1. 调色板字段命名与 `colors::opencode` 对齐（bg、fg、accent、error 等 13 项），控件按语义取色而不是写死色值。
2. 主题管理器是进程级单例，运行时整体替换调色板即可换肤。
3. 5 套内置主题用静态工厂函数返回值对象，调用方可基于预设改字段后整体设置。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/theme.h"
```

头文件内部相对引入：

```text
theme.h
└── color.h → include/UI/Terminal/color.h（terminal_color 与 colors:: 预设）
```

标准库依赖：`<string>`。链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 struct terminal_palette

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `"opencode"` | 主题名 |
| `bg` | `terminal_color` | 默认色 | 背景 |
| `fg` | `terminal_color` | 默认色 | 前景 |
| `accent` | `terminal_color` | 默认色 | 强调 |
| `success` | `terminal_color` | 默认色 | 成功 |
| `warning` | `terminal_color` | 默认色 | 警告 |
| `error` | `terminal_color` | 默认色 | 错误 |
| `info` | `terminal_color` | 默认色 | 信息 |
| `dim` | `terminal_color` | 默认色 | 暗淡文本 |
| `border` | `terminal_color` | 默认色 | 边框 |
| `input_bg` | `terminal_color` | 默认色 | 输入区背景 |
| `title` | `terminal_color` | 默认色 | 标题 |
| `link` | `terminal_color` | 默认色 | 链接 |
| `highlight` | `terminal_color` | 默认色 | 高亮 |

字段默认构造为 `terminal_color()`（`default_mode`），实际使用的是各预设工厂的返回值。

### 3.2 内置主题预设

静态工厂：`static terminal_palette opencode()` / `minimal()` / `light()` / `ocean()` / `monokai()`。

| 主题 | bg | fg | accent | success | warning | error | info | dim | border | input_bg | title | link | highlight |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| `opencode` | `#0a0a0a` | `#eeeeee` | `#fab283` | `#7fd88f` | `#f5a742` | `#e06c75` | `#56b6c2` | `#808080` | `#484848` | `#141414` | `#fab283` | `#5c9cf5` | `#9d7cd8` |
| `minimal` | 256(0) | 256(15) | 256(4) | 256(2) | 256(3) | 256(1) | =accent | 256(8) | =dim | =bg | =accent | =accent | =accent |
| `light` | `#ffffff` | `#1e1e2e` | `#1e66f5` | `#40a02b` | `#df8e1d` | `#d20f39` | =accent | `#9ca0b0` | =dim | =bg | =accent | =accent | =accent |
| `ocean` | `#0b1929` | `#d0e8ff` | `#38bdf8` | `#34d399` | `#fbbf24` | `#f87171` | `#22d3ee` | `#64748b` | `#1e3a5f` | `#112a45` | `#93c5fd` | `#7dd3fc` | `#f0abfc` |
| `monokai` | `#272822` | `#f8f8f2` | `#a6e22e` | `#a6e22e` | `#e6db74` | `#f92672` | `#66d9ef` | `#75715e` | `#49483e` | `#3e3d32` | `#ae81ff` | `#66d9ef` | `#f92672` |

表中 `256(n)` 表示 `terminal_color::from_256(n)`，`=x` 表示复用同列字段（与实现一致）。`opencode` 的 13 个色值同 [color.md §3.5](./color.md) 的 `colors::opencode`。

## 4. API 参考

### 4.1 terminal_theme_manager

```cpp
static terminal_theme_manager& instance();
void set_theme(const terminal_palette& p);
bool set_theme_by_name(const std::string& name);
const terminal_palette& palette() const;
terminal_palette& palette();
const std::string& name() const;
```

| 参数 | 说明 |
|---|---|
| `p` | 新调色板，整体替换当前值 |
| `name` | 内置主题名，取值 `opencode` / `minimal` / `light` / `ocean` / `monokai` |

| 返回值 | 含义 |
|---|---|
| `instance()` | 全局唯一实例（函数内静态对象） |
| `set_theme_by_name` | 命中内置名返回 `true` 并切换；未命中返回 `false` 且当前主题不变（与实现一致） |
| `palette()` | 当前调色板，const 与非 const 两个重载 |
| `name()` | 当前调色板的 `name` 字段引用 |

`set_theme_by_name` 处理流程（与实现一致）：按 `name` 逐个字符串比较 5 个内置名，命中即 `set_theme` 对应预设并返回 `true`；全部未命中返回 `false`。

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| 传入 `"OpenCode"` 或带空格的名称 | 返回 `false`，不切换 | 比较为精确字符串匹配，区分大小写 |
| 未命中名称 | 当前主题保持原值 | 未命中分支直接返回 |
| 通过非 const `palette()` 改字段 | 生效，但 `name()` 不会自动更新 | `name` 是普通字段 |
| 多线程同时 `set_theme` / `palette()` | 无同步保护 | 单例内部无锁（与实现一致） |

> ⚠️ `terminal_theme_manager` 不是线程安全的。多线程渲染时应在主线程统一换肤，或在调用侧加锁。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/theme.h"
#include <iostream>

using namespace ui::terminal;

int main() {
    auto& mgr = terminal_theme_manager::instance();

    std::cout << mgr.name() << "\n";                 // 默认 opencode
    std::cout << mgr.set_theme_by_name("ocean") << "\n";
    std::cout << mgr.name() << "\n";

    std::cout << mgr.set_theme_by_name("Ocean") << "\n";
    std::cout << mgr.name() << "\n";                 // 仍是 ocean

    auto p = terminal_palette::monokai();
    p.name = "monokai-custom";
    mgr.set_theme(p);
    std::cout << mgr.name() << "\n";
    return 0;
}
```

预期输出：

```text
opencode
1
ocean
0
ocean
monokai-custom
```

## 8. 常见问题

**改了 `palette()` 的颜色为什么还要手动改 `name`？** `name()` 直接返回 `name` 字段，管理器不维护"自定义主题"状态。改色后要么接受名称不变，要么自行写回 `mgr.palette().name = "..."`。

**预设主题能部分修改后使用吗？** 可以。预设返回值对象，取一份改字段后 `set_theme` 整体替换即可，不会影响其他调用方拿到的预设副本。
