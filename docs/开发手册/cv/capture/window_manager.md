# window_manager 模块手册

> 模块文件：`include/CV/capture/window_manager.h`（header-only，无对应 `.cpp`；全部成员为 `static` 内联实现）
> 职责：`CV::capture::WindowManager` 加 `CV::capture::WindowInfo` —— 基于 Win32 API 枚举可见窗口、按标题/类名/进程查找窗口、取窗口矩形、置前。
> 交叉链接：[screen_capture.md](./screen_capture.md)、[com_ptr.md](./com_ptr.md)、[../README.md](../README.md)

> ⚠️ 本头没有平台条件编译保护，直接 `#include <windows.h>`。在非 Windows 平台包含本头会因找不到 `windows.h` 而编译失败（与 `screen_capture.h` 不同，后者有 `#ifdef _WIN32` 保护）。跨平台构建需在调用侧自行加条件。

目录：
1. [模块定位](#1)
2. [引入方式与依赖](#2)
3. [类型定义](#3)
4. [API 参考](#4)
5. [行为详解](#5)
6. [完整示例](#6)
7. [常见问题](#7)

<a id="1"></a>
## 1. 模块定位

| 项 | 说明 |
|---|---|
| 职责边界 | 只做窗口"信息查询与置前"。不捕获窗口内容、不做窗口事件监听、不创建窗口 |
| 与 `ScreenCapture` 的关系 | 相互独立，无代码依赖。`ScreenCapture` 抓整屏（Desktop Duplication），窗口区域裁剪需调用方自己结合 `get_client_rect` 结果做 |
| 设计要点 1 | 全 `static` 无状态类，不需要实例化，也没有实例可锁。每次调用都实时枚举，结果不缓存 |
| 设计要点 2 | 三个查询函数（`find_windows_by_pid`、`print_all_windows`、`search_windows`）都建立在 `enum_visible_windows()` 之上，即每次调用是一次全量窗口扫描 |
| 设计要点 3 | 标题与类名用 `GetWindowTextA`/`GetClassNameA`，返回 ANSI 字节串存进 `std::string`，不是 UTF-8 |
| 迁移来源 | 文件头注释：从 `CV_frame/window_manager.h` 迁移，归入 `CV::capture` 命名空间 |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/capture/window_manager.h"    // 必须直接包含：CV/cv.h 不含本头
```

```text
window_manager.h
├── <string> / <vector> / <algorithm>     （std::transform 用于 search_windows 的小写化）
├── <windows.h>                            HWND / RECT / POINT / DWORD / EnumWindows / FindWindowA
└── #include "../../message/print.hpp"     print(MES::_log/...) 与 std::to_string
```

> ⚠️ 对 `message/print.hpp` 用的是相对路径 `../../message/print.hpp`，从 `include/CV/capture/` 上溯两级到 `include/`。这一写法依赖 `include/CV/capture/` 的实际层级位置：把头文件移到别的目录深度就会断。同目录之外的 `camera/*.h` 等用的是 `#include "message/print.hpp"`（走 include 搜索路径），两种风格在本仓库不一致。

链接：需要 `user32.lib`（用到 `EnumWindows`、`FindWindowA`、`GetWindowTextA`、`GetClassNameA`、`GetWindowThreadProcessId`、`GetWindowRect`、`GetClientRect`、`ClientToScreen`、`IsWindow`、`IsWindowVisible`、`IsIconic`、`ShowWindow`、`SetForegroundWindow`）。`src/CV/CMakeLists.txt` 在 WIN32 下额外链接的是 `d3d11 dxgi mfplat mfuuid mf`，未显式列 `user32`；当前工程能编译说明该库由其他目标或默认链接库带入。独立使用本头且出现未解析符号时需自行补。

<a id="3"></a>
## 3. 类型定义

```cpp
struct WindowInfo {
    HWND hwnd = nullptr;
    std::string title;
    std::string class_name;
    DWORD pid = 0;
    RECT rect{};
    bool is_visible = false;
};
```

| 字段 | 实际来源 | 注意 |
|---|---|---|
| `hwnd` | `EnumWindows` 回调参数 | 调用返回后句柄可能已失效，本模块不校验有效性 |
| `title` | `GetWindowTextA`，栈上 256 字节缓冲 | 超长标题被截断；空标题的窗口被过滤掉，不出现在结果中 |
| `class_name` | `GetClassNameA`，栈上 256 字节缓冲 | 超长截断；未检查返回值，失败时缓冲内容未定义 |
| `pid` | `GetWindowThreadProcessId(hwnd, nullptr)` 的返回值 | 见下方告警 |
| `rect` | `GetWindowRect`，屏幕坐标 | 成员有 `{}` 初始化器；API 失败时保持零值 |
| `is_visible` | 硬编码 `true` | 只有可见窗口会被收入，所以本模块返回的该字段恒为 `true`，无信息量 |

> ⚠️ `pid` 字段存的不是进程 ID。`GetWindowThreadProcessId` 的返回值是窗口所在线程的线程 ID，进程 ID 需通过第二个出参取回，本实现传的是 `nullptr`：
>
> ```cpp
> info.pid = GetWindowThreadProcessId(hwnd, nullptr);   // 拿到的是 tid
> ```
>
> 后果：`find_windows_by_pid(DWORD pid)` 把 `window.pid == pid` 作比较，实际含义是"窗口线程 ID 等于传入的进程 ID"。传 `GetCurrentProcessId()` 也筛不出本进程的窗口（线程 ID 与进程 ID 数值不同）。修复需改源码（把出参传进去），本模块只读，未作修改，已登记到 §8。

<a id="4"></a>
## 4. API 参考

### 4.1 `static std::vector<WindowInfo> enum_visible_windows()`

枚举当前可见窗口。回调内过滤规则按顺序：

| 步 | 判定 | 为真时的处理 |
|---|---|---|
| 1 | `!IsWindowVisible(hwnd)` | 跳过（`return TRUE` 继续枚举） |
| 2 | `IsIconic(hwnd)` | 跳过（最小化窗口） |
| 3 | 读标题与类名到两个 256 字节栈缓冲 | 无失败检查 |
| 4 | `strlen(title_buf) == 0` | 跳过（无标题窗口） |
| 5 | 填 `WindowInfo` 并 `push_back` | `return TRUE` |

`EnumWindows` 的 `lParam` 传的是 `reinterpret_cast<LPARAM>(&windows)`，回调内转回 `std::vector<WindowInfo>*`。`windows` 是调用栈上的局部变量，回调期间有效。

返回顺序即 `EnumWindows` 的枚举顺序，不是按标题或 PID 排序。

> 💡 结果包含子窗口。`IsWindowVisible` 只判断可见标志，不判断是否顶层窗口，实现里也没有 `GetParent(hwnd) == nullptr` 这类过滤。同一程序对话框上的按钮、编辑框若本身带标题文本，都会进入结果。需要"任务栏级窗口"时调用方自行加条件（常见做法是判 `WS_EX_TOOLWINDOW` 扩展样式或父窗口为空，本头未提供这些查询）。

### 4.2 `static HWND find_window_by_title(const std::string& title)`

```cpp
HWND hwnd = FindWindowA(nullptr, title.c_str());
if (hwnd && IsWindow(hwnd)) return hwnd;
return nullptr;
```

| 特性 | 结果 |
|---|---|
| 匹配方式 | 标题全等，不是子串 |
| 大小写 | 由 `FindWindowA` 决定，不区分 |
| 多窗口同名 | 只返回第一个 |
| 范围 | 从桌面根窗口搜索顶层窗口，不含子窗口 |
| 返回 `nullptr` | 未找到，或找到后 `IsWindow` 判失效 |

### 4.3 `static HWND find_window_by_class(const std::string& class_name)`

同 4.2，但第一个参数传类名、标题参数传 `nullptr`。OpenCV HighGUI 创建的窗口类名可用此函数定位。

### 4.4 `static std::vector<WindowInfo> find_windows_by_pid(DWORD pid)`

先 `enum_visible_windows()`，再筛 `window.pid == pid`。受 §3 的 `pid` 语义影响实际筛不出结果，用法见 §6 示例第 5 段。

### 4.5 `static RECT get_window_rect(HWND hwnd)`

```cpp
RECT rect;
GetWindowRect(hwnd, &rect);
return rect;
```

| 项 | 说明 |
|---|---|
| 矩形含义 | 窗口外沿（含标题栏与边框）的屏幕坐标 |
| 局部 `RECT rect;` | 无初始化器，与 `WindowInfo::rect` 不同 |
| 失败表现 | `GetWindowRect` 返回 0 时不写 `rect`，函数返回未初始化的栈值，且调用方无法区分"失败"与"窗口恰在原点" |

### 4.6 `static RECT get_client_rect(HWND hwnd)`

```cpp
RECT rect;
GetClientRect(hwnd, &rect);
POINT point = { 0, 0 };
ClientToScreen(hwnd, &point);
rect.left += point.x;  rect.top += point.y;
rect.right += point.x;  rect.bottom += point.y;
return rect;
```

`GetClientRect` 返回的 `left`/`top` 通常为 0，`right`/`bottom` 是客户区宽高；本函数把四点整体平移到屏幕坐标，返回"客户区的屏幕矩形"。

| 失败点 | 后果 |
|---|---|
| `GetClientRect` 失败 | `rect` 保持未初始化，后续偏移后仍是垃圾值 |
| `ClientToScreen` 失败（句柄无效） | `point` 保持 `{0,0}`，结果退化为"把客户区宽高当作屏幕坐标"，即 `left/top` 为 0 |

同 4.5，无返回值可用于判断成败。

### 4.7 `static bool bring_to_front(HWND hwnd)`

| 步 | 动作 | 说明 |
|---|---|---|
| 1 | `!IsWindow(hwnd)` 返回 `false` | 唯一的有效性检查 |
| 2 | `ShowWindow(hwnd, SW_RESTORE)` | 最小化窗口被还原；返回值不检查 |
| 3 | `return SetForegroundWindow(hwnd) != 0;` | 失败返回 `false` |

> ⚠️ 两点副作用与限制：`SW_RESTORE` 会改变窗口状态（还原最小化/最大化窗口），不只是置前，只想激活不想改状态时应避免；`SetForegroundWindow` 受系统前台锁定策略限制，调用进程不是当前前台且无刚发生的用户输入时返回 0，只在任务栏闪烁。本函数不含 `AttachThreadInput` 等绕过手段，从后台服务或定时器线程调用成功率低。

### 4.8 `static void print_window_info(const WindowInfo& info)`

5 行 `MES::_log` 输出：标题、类名、位置（`left`, `top`）、大小（`right-left` × `bottom-top`）、PID。无返回值，无有效性检查。

### 4.9 `static void print_all_windows()`

调 `enum_visible_windows()` 后输出：表头 `========== 可见窗口列表 ==========`、总数、一条空行，再对每个窗口输出 `[i] 标题`（`MES::_inf`）与类名、大小（`MES::_log`）加空行。

| 项 | 说明 |
|---|---|
| 序号 | 即返回向量的下标 |
| 不含字段 | `hwnd`、`pid`、位置（只给大小），与 `print_window_info` 输出的字段集合不一致 |
| 空列表 | 仍输出表头与"共找到 0 个可见窗口" |

### 4.10 `static std::vector<WindowInfo> search_windows(const std::string& keyword)`

对 `keyword` 与每个 `title` 各做一次 `std::transform(..., ::tolower)`，再用 `find` 判子串包含。

| 特性 | 结果 |
|---|---|
| 匹配方式 | 子串包含，不区分大小写 |
| 匹配字段 | 仅 `title`，不匹配 `class_name`、`pid` |
| 空关键字 | `find("")` 恒命中，返回全部窗口 |
| 非 ASCII | `::tolower` 参数是 `int`，实参为 `char`。x86 上 `char` 默认带符号，字节值 `>= 128` 会转成负数传入，按标准属未定义行为。中文标题以系统 ANSI 码页字节序列存于 `std::string`，小写化后仍是字节级比较，可能因 GBK 第二字节含 `0x5C`（反斜杠）导致匹配偏差 |

<a id="5"></a>
## 5. 行为详解

### 5.1 三个"便利函数"的代价

`find_windows_by_pid`、`print_all_windows`、`search_windows` 每次调用都执行一次完整桌面窗口扫描。`EnumWindows` 对每个窗口同步回调，回调内做 4 次 Win32 调用加若干字符串构造；桌面窗口数常在数百量级。批量筛选时应先调一次 `enum_visible_windows()` 再自行遍历，不要在循环里调 `search_windows`。

### 5.2 无状态、无同步

类内没有成员，函数不持锁，`WindowInfo` 按值拷贝返回。多线程同时枚举不会破坏本模块自身状态，但枚举结果与后续实际窗口状态之间没有一致性保证：枚举后窗口可能已销毁，`hwnd` 失效。`GetWindowRect` 跨线程调用时若目标窗口正被移动，可能拿到旧值。这两点都是 Win32 固有行为。

### 5.3 ANSI 与字符集

`GetWindowTextA` 与 `GetClassNameA` 是显式的 ANSI 版本函数（未走 `UNICODE` 宏路由）。返回串按系统 ANSI 码页编码（简体中文 Windows 为 GBK）。

| 目标 | 需要的处理 |
|---|---|
| 输出到 UTF-8 日志 | 需 `MultiByteToWideChar(CP_ACP, ...)` 再转 UTF-8，本模块未做 |
| 与 UTF-8 字面量比较 | 直接比较必失败，先统一编码 |
| 传给 `cv::putText` 等渲染 | 需自行解码后再编码 |

`ScreenCapture::convert_wstring_to_string` 是 `private static`，本头无法复用。造成该不对称的原因是 `ScreenCapture` 面对的是宽字符来源（`DXGI_OUTPUT_DESC::DeviceName` 为 `WCHAR[32]`），本头面对的是 ANSI API。

<a id="6"></a>
## 6. 完整示例

以下示例含全部所需 `#include`，可直接编译（需 Windows 与 `user32.lib`）。运行结果依赖真实桌面环境，未在本环境运行验证。

```cpp
#include "CV/capture/window_manager.h"
#include "message/print.hpp"
#include <cstdio>
#include <string>

int main() {
    // 1. 枚举
    auto windows = CV::capture::WindowManager::enum_visible_windows();
    print(MES::_inf, "可见窗口数: {}", static_cast<int>(windows.size()));

    // 2. 逐个取矩形（使用前判活）
    for (const auto& w : windows) {
        if (!IsWindow(w.hwnd)) continue;            // 枚举后句柄可能已失效
        RECT rc = CV::capture::WindowManager::get_window_rect(w.hwnd);
        RECT cl = CV::capture::WindowManager::get_client_rect(w.hwnd);
        print(MES::_log, "{}: 窗口 {}x{}，客户区 {}x{}，客户区左上 ({}, {})",
              w.title,
              rc.right - rc.left, rc.bottom - rc.top,
              cl.right - cl.left, cl.bottom - cl.top,
              cl.left, cl.top);
    }

    // 3. 按标题子串搜索（不区分大小写）
    auto hits = CV::capture::WindowManager::search_windows("notepad");
    print(MES::_inf, "匹配 notepad 的窗口数: {}", static_cast<int>(hits.size()));
    if (!hits.empty()) {
        CV::capture::WindowManager::print_window_info(hits[0]);
    }

    // 4. 精确标题查找并置前
    HWND hwnd = CV::capture::WindowManager::find_window_by_title("无标题 - 记事本");
    if (hwnd) {
        bool ok = CV::capture::WindowManager::bring_to_front(hwnd);
        std::printf("bring_to_front: %d\n", ok ? 1 : 0);   // 非前台进程调用可能返回 0
    }

    // 5. 按真实 PID 过滤（不要用 find_windows_by_pid，见 §3 告警）
    DWORD my_pid = GetCurrentProcessId();
    int same_process = 0;
    for (const auto& w : windows) {
        DWORD real_pid = 0;
        GetWindowThreadProcessId(w.hwnd, &real_pid);
        if (real_pid == my_pid) ++same_process;
    }
    print(MES::_inf, "属于本进程的可见窗口数（自行取 PID）: {}", same_process);

    return 0;
}
```

要点：

| 要点 | 说明 |
|---|---|
| 枚举后使用前先 `IsWindow` | 结果里的 `hwnd` 不保证仍有效 |
| `get_window_rect` / `get_client_rect` 不报告失败 | 只能靠调用前判活规避 |
| 按 PID 过滤自行实现 | `find_windows_by_pid` 字段语义有问题 |
| 标题是 ANSI 码页字节 | 与 UTF-8 串比较前先转码 |

<a id="7"></a>
## 7. 常见问题

**Q1：`find_windows_by_pid(GetCurrentProcessId())` 返回空。**
`WindowInfo::pid` 存的是线程 ID（`GetWindowThreadProcessId` 的返回值），不是进程 ID（第二个出参传了 `nullptr`）。改用 §6 示例第 5 段的做法自行取 PID。

**Q2：`search_windows` 搜不到中文标题。**
两个原因之一：关键字与被搜串编码不同（源串是 GBK，你的字面量可能是 UTF-8 执行字符集）；或关键字/标题含 `0x5C` 字节导致 `std::string` 层面出现偏差。先确认两边编码一致。

**Q3：结果里有几十个同一程序的窗口（按钮、编辑框）。**
`IsWindowVisible` 不区分顶层与子窗口，实现无父窗口过滤。自行加条件，例如用 `GetParent`/`GW_OWNER` 或检查 `WS_EX_TOOLWINDOW` 扩展样式（需 `GetWindowLongPtrW`，本头未提供）。

**Q4：`bring_to_front` 返回 `false` 但窗口确实存在。**
`SetForegroundWindow` 受前台锁定限制。你的进程不是当前前台时调用被拒绝，只让任务栏按钮闪烁。更稳妥的做法是由刚收到用户输入的进程调用。本头未实现 `AttachThreadInput` 一类绕过。

**Q5：窗口在副显示器（负坐标）上，`rect` 看着不对。**
`GetWindowRect` 与 `ClientToScreen` 返回的都是虚拟屏幕坐标，副显示器在左侧或上方时坐标为负，属正常。按 `left/top/right/bottom` 直接计算，不要假设从原点起算。

**Q6：DPI 缩放后尺寸与实际不符。**
Win32 返回坐标的含义取决于进程 DPI 感知级别，本头不做 DPI 转换。进程未声明 DPI 感知时返回的是系统虚拟化后的逻辑坐标，需要在应用清单或 `SetProcessDpiAwarenessContext` 层面处理。

**Q7：`print_all_windows` 的序号与 `enum_visible_windows` 的下标一致吗？**
单次调用内一致（序号就是下标）。但两者是两次独立枚举，中间窗口状态可能变化，跨调用不保证对应。

**Q8：能不能用本模块做窗口级截图？**
本头不提供捕获。配合 `ScreenCapture` 的做法：`get_client_rect` 得到的是虚拟屏幕坐标，减去所选显示器的 `MonitorInfo::x/y` 得到帧内偏移，再在抓到的帧图上裁 ROI。窗口跨屏时矩形会部分落在帧外，需自行 clip 到帧尺寸。

**Q9：`WindowInfo::is_visible` 什么时候是 `false`？**
通过本模块 API 得到的对象永远是 `true`（不可见窗口在回调里已被跳过）。该字段的存在只对"调用方自行构造 `WindowInfo`"有意义。

<a id="8"></a>
## 8. 待确认

| 项 | 说明 |
|---|---|
| `pid` 字段语义与命名不符 | 源码事实：`info.pid = GetWindowThreadProcessId(hwnd, nullptr)` 取的是 tid，导致 `find_windows_by_pid` 基本筛不出结果。修复属修改源码，源码区只读，未改，已登记 |
| `get_window_rect` / `get_client_rect` 失败时返回未初始化 `RECT` | 两个局部 `RECT` 无初始化且未检查 API 返回值（`window_manager.h` 第 108-109、115-116 行） |
| `enum_visible_windows` 不过滤子窗口 | 源码未表达意图，是否属预期需产品口径确认。手册按事实描述并给出调用侧过滤办法 |
| `GetWindowTextA` / `GetClassNameA` 返回值未检查 | 缓冲为裸数组，失败时内容未定义，`strlen(title_buf) == 0` 的判据在 API 失败时不可靠 |
| `user32.lib` 未在本模块 CMake 中显式声明 | 当前工程可编译说明由其他目标带入，独立使用时需自行确认 |
| `search_windows` 对 `char >= 128` 调 `::tolower` | 带符号 `char` 转负实参属未定义行为，中文标题搜索可能不稳定。未运行验证 |
