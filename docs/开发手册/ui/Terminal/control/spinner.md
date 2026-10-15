# spinner 开发手册

> 模块文件：`include/UI/Terminal/control/spinner.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：加载指示器 `spinner`，按帧序列播放旋转动画，支持 5 种风格、3 种尺寸、非阻塞单步与阻塞循环两种驱动方式。
> 交叉链接：[../README.md](../README.md)、[widget.md](./widget.md)、[../../animation.md](../../animation.md)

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

`spinner` 是独立类，不继承 `terminal_widget`，不能直接挂进控件树（与实现一致）。分工：

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [widget.md](./widget.md) | 控件树基类 | 需要入树时由控件持有 `spinner` 并在 `render` 中转画 |
| [../../terminal_ui.md](../../terminal_ui.md) | 终端管理器 | `animate()` 用它取配置并渲染到屏幕坐标 |

设计要点：

1. 动画是预生成的字符串帧列表，推进只是帧下标取模，无实时计算。
2. `animate()` 复用同一画布做差异渲染，每帧只重绘变化字符。
3. 头文件用 `push_macro("small")` / `pop_macro` 保护 `spinner_size::small` 不被 Windows RPC 的 `small` 宏污染。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/control/spinner.h"
```

头文件内部相对引入：

```text
spinner.h
├── ../terminal_ui.h → Terminal/terminal_ui.h（终端管理器）
└── ../text_utils.h  → Terminal/text_utils.h（显示宽度）
```

标准库依赖：`<string>`、`<vector>`、`<functional>`、`<chrono>`、`<thread>`（`animate` 用 `std::this_thread::sleep_for`）。链接目标：`mylib_ui_terminal`；MSVC 下 `animate` 需要多线程运行库（`std::thread` 只用于 sleep）。

## 3. 类型定义

### 3.1 enum class spinner_style

| 枚举值 | 含义 | 帧序列（小 / 中 / 大） |
|---|---|---|
| `dots` | 点阵旋转 | `⣷⣯⣟⡿⢿⣻⣽⣾`（小中相同，大顺序相反） |
| `line` | 线条旋转 | `◴◷◶◵`（小中）／`◰◳◲◱`（大） |
| `braille` | 盲文点阵（默认） | `⠋⠙⠹⠸⠼⠴⠦⠧⠇⠏`（小中）／`⢎⡰⢎⡡⢎⢑⢎⢒⢎⢂⢎⢁⢎⢐⢎⢠`（大） |
| `arc` | 圆弧 | `◜◝◞◟`（三种尺寸相同） |
| `simple` | 简单线条 | `\| / - \`（小中）／`█▓▒░`（大） |

### 3.2 enum class spinner_size

| 枚举值 | 含义 |
|---|---|
| `small` | 小 |
| `medium` | 中（默认） |
| `large` | 大（部分风格帧字符不同，见 §3.1） |

### 3.3 struct spinner_config

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `style` | `spinner_style` | `braille` | 动画风格 |
| `size` | `spinner_size` | `medium` | 尺寸 |
| `frame_interval_ms` | `int` | `80` | 帧间隔毫秒 |
| `color` | `terminal_color` | `colors::opencode::accent` | 帧与文本颜色 |
| `text` | `std::string` | 空 | 伴随文本 |
| `show_text` | `bool` | `true` | 是否显示伴随文本 |

### 3.4 class spinner（私有成员）

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `config_` | `spinner_config` | 见 §3.3 | 配置 |
| `frames_` | `std::vector<std::string>` | 由 `build_frames()` 生成 | 帧序列 |
| `frame_index_` | `int` | `0` | 当前帧下标 |
| `running_` | `bool` | `false` | 运行标志 |

## 4. API 参考

### 4.1 配置

```cpp
spinner();
explicit spinner(const spinner_config& config);
spinner(const spinner&) = default;             // 可拷贝、可移动
void set_style(spinner_style style);           // 重建帧序列
spinner_style get_style() const;
void set_size(spinner_size size);              // 重建帧序列
spinner_size get_size() const;
void set_color(const terminal_color& color);
terminal_color get_color() const;
void set_speed(int interval_ms);               // 下限 16ms（std::max(16, ...)）
int get_speed() const;
void set_text(const std::string& text);
std::string get_text() const;
void set_show_text(bool show);
bool get_show_text() const;
```

### 4.2 动画控制

```cpp
void start();
void stop();
bool is_running() const;
void reset();                       // 回到第 0 帧
void next_frame();                  // (index + 1) % frames.size()
std::string current_frame() const;  // 帧序列为空返回 ""
int current_frame_index() const;
int frame_count() const;
void build_frames();                // 按 style/size 重建帧，空列表回退 {"|","/","-","\\"}
```

### 4.3 渲染与驱动

```cpp
void render(canvas& cvs, int x, int y) const;
void render_centered(canvas& cvs, const rect& area) const;
void step(canvas& cvs, int x, int y);
void animate(int screen_x, int screen_y,
             std::function<bool()> stop_condition = nullptr);
```

| 参数 | 说明 |
|---|---|
| `x, y` | 帧字符串左上角的画布坐标 |
| `area` | 居中区域，`is_empty()` 直接返回 |
| `screen_x, screen_y` | `animate` 的屏幕偏移 |
| `stop_condition` | 回调返回 `true` 时停循环；可空 |

处理流程（`animate`，与实现一致）：

1. 取 `terminal_ui_manager::instance()`，置 `running_ = true`，创建 20×1 的画布，背景取 `ui.config().default_background`。
2. 循环内：先查 `stop_condition`，再 `render(cvs, 0, 0)`、`cvs.render_at(screen_x, screen_y)`、`next_frame()`，最后 sleep `frame_interval_ms` 毫秒。
3. `running_` 变为假或条件满足时退出。

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| `set_speed(5)` | 实际间隔 16ms | `std::max(16, interval_ms)` |
| `current_frame()` 在空帧表 | 返回 `""` | 判空 |
| `animate` 中帧加文本超过 20 列 | 超出部分不显示 | 内部画布固定宽 20（与实现一致） |
| 其他线程调 `stop()` | 无同步保证 | `running_` 是普通 `bool`（与实现一致） |
| `render_centered` 文本超宽 | 起点 x 小于 `area.x`，画出区域 | 按完整宽度居中，不截断 |
| 改 `config_.style` 后 | 必须 `build_frames()` | `set_style` / `set_size` 内部已调用 |

> ⚠️ `animate()` 是阻塞循环，调用线程会一直 sleep 到停止。要用 `stop()` 从别的线程停，得自己把 `running_` 的读写包装进原子或加锁；当前实现没有这个保护。更稳妥的做法是用 `stop_condition` 轮询外部标志。

> ⚠️ `spinner` 不是 `terminal_widget`，`add_child` 不接受它。挂进控件树时用一个 `terminal_label` 类的控件持有并在 `render` 里调 `spinner::render`。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/control/spinner.h"
#include <iostream>

using namespace ui::terminal;

int main() {
    spinner_config cfg;
    cfg.style = spinner_style::simple;
    cfg.size = spinner_size::small;
    cfg.text = "loading";

    spinner sp(cfg);
    std::cout << sp.frame_count() << "\n";      // 4
    std::cout << sp.current_frame() << "\n";    // |

    sp.next_frame();
    std::cout << sp.current_frame() << "\n";    // /

    sp.set_speed(5);
    std::cout << sp.get_speed() << "\n";        // 16

    std::cout << sp.is_running() << "\n";       // 0
    return 0;
}
```

预期输出：

```text
4
|
/
16
0
```

## 8. 常见问题

**怎么让动画跟业务循环走？** 用 `step(cvs, x, y)` 或自己按 `frame_interval_ms` 调 `next_frame()` 加 `render()`，把推进挂在业务的帧循环上，不要用阻塞的 `animate()`。

**帧字符在 Windows 老终端显示成方块？** `braille` 与 `dots` 需要终端字体覆盖盲文点阵。显示不了就换 `simple` / `arc` 风格。
