# screen_capture 模块手册

> 模块文件：`include/CV/capture/screen_capture.h` + `src/CV/capture/screen_capture.cpp`
> 职责：`CV::capture::ScreenCapture` —— Windows 屏幕捕获。用 DXGI Desktop Duplication API 抓取指定显示器的桌面帧，转 `CV_8UC3` BGR 存入缓存，独立捕获线程驱动。
> 交叉链接：[com_ptr.md](./com_ptr.md)、[window_manager.md](./window_manager.md)、[../io/stb_image.md](../io/stb_image.md)、[../README.md](../README.md)

> ⚠️ 实现文件整体被 `#ifdef _WIN32` 包裹，非 Windows 下该 `.cpp` 编译为空翻译单元，所有成员函数无定义。声明文件里的 D3D/COM 成员与 `com_ptr.h` 同样有 `#ifdef _WIN32` 保护。`init` / `start` / `stop` / `get_image` 等函数在任何平台都可编译通过（头里是声明），但非 Windows 下链接会缺定义，除非该翻译单元整体不参与编译。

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
| 职责边界 | 抓屏、返回最新帧、显示器列表与切换、可选预览窗。不做窗口裁剪、不做区域裁剪、不做编码推流、不记录时间戳 |
| 输出格式 | `CV_8UC3` BGR，整屏尺寸 = 所选显示器的 `DesktopCoordinates` 宽高 |
| 与 `WindowManager` 的关系 | 无代码依赖。窗口级裁剪需调用方用 `get_client_rect` 的屏幕坐标减去 `MonitorInfo::x/y` 自行换算 |
| 与 GPU 模块的关系 | 无依赖。本模块用的是 D3D11 与 DXGI，`gpu/` 用的是 RHI 抽象，两条路径不共享设备 |
| 设计要点 1 | 声明与实现分离。D3D11/COM 资源用 RAII `ComPtr` 管理，不再依赖手写 `Release`（文件头注释说明迁移自 header-only 659 行的 `CV_frame/screen_capture.h`） |
| 设计要点 2 | 帧数据经 `Map` 到 CPU，`cvtColor` 在 CPU 做 `BGRA2BGR`，每次捕获新建一张 staging 纹理。走的是兼容性优先而非零拷贝路径 |
| 设计要点 3 | 捕获线程独立于调用线程，`get_image` 加锁取 `clone()`，可安全跨线程调用 |
| 迁移来源 | `CV_frame/screen_capture.h`（header-only）拆为 h + cpp，归入 `CV::capture` 命名空间 |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/capture/screen_capture.h"    // 必须直接包含：CV/cv.h 不含本头
```

```text
screen_capture.h
├── <thread> / <mutex> / <vector> / <memory> / <string>
├── <opencv2/core.hpp>            cv::Mat
└── #ifdef _WIN32
    └── #include "com_ptr.h"       传递引入 <d3d11.h>、<dxgi1_2.h>

screen_capture.cpp（整文件 #ifdef _WIN32）
├── #define WIN32_LEAN_AND_MEAN / NOMINMAX   在包含本头之前定义，避免 windows.h 引入 max/min 宏
├── <windows.h> / <d3d11_1.h>
├── <opencv2/highgui.hpp>          imshow / waitKey / destroyWindow（预览用）
├── <opencv2/imgproc.hpp>          cvtColor
├── "message/print.hpp"            日志
├── #pragma comment(lib, "d3d11.lib")
└── #pragma comment(lib, "dxgi.lib")
```

链接：`.cpp` 内 `#pragma comment` 已带 `d3d11` 与 `dxgi`；`src/CV/CMakeLists.txt` 在 WIN32 分支另外链接 `d3d11 dxgi mfplat mfuuid mf`，与 pragma 重复但无害。`opencv_world` 需由上层提供（工程用 `find_package(OpenCV ... QUIET)` 探测，未找到时相关目标不参与编译）。

<a id="3"></a>
## 3. 类型定义

### 3.1 `struct MonitorInfo`

```cpp
struct MonitorInfo {
    int index = 0;
    std::string device_name;
    int x = 0, y = 0;
    int width = 0, height = 0;
    bool is_primary = false;
};
```

| 字段 | 来源 | 说明 |
|---|---|---|
| `index` | 收录序号，从 0 递增 | 是"已连接显示器的序号"，不是 DXGI 输出序号。`AttachedToDesktop` 为假的输出被跳过且不占号 |
| `device_name` | `DXGI_OUTPUT_DESC::DeviceName`（`WCHAR[32]`）经 `convert_wstring_to_string` 转 UTF-8 | 形如 `\\.\DISPLAY1` |
| `x` / `y` | `DesktopCoordinates.left/top` | 虚拟屏幕坐标。副显示器在主屏左侧或上方时为负 |
| `width` / `height` | `right-left` / `bottom-top` | 桌面分辨率，非物理分辨率 |
| `is_primary` | `desc.Monitor != nullptr && index == 0` | 判据是"该输出已接桌面且是第一个被收录的"，不是 `EnumDisplayMonitors` 意义上的主显示器 |

> ⚠️ `is_primary` 不可靠。DXGI 输出顺序与系统主显示器无必然关系；主屏未接在适配器 0 或输出顺序不同都会让真正的副屏被判成 primary。要准确取主显示器，用 Win32 的 `GetSystemMetrics(SM_...)` 或 `EnumDisplayDevices` 的 `DISPLAY_DEVICE_PRIMARY_DEVICE` 标志，本模块不提供。

### 3.2 私有 `struct MonitorData`

```cpp
struct MonitorData {
    MonitorInfo info;
#ifdef _WIN32
    IDXGIOutput* output = nullptr;
    IDXGIOutputDuplication* duplication = nullptr;
#endif
};
```

裸指针而非 `ComPtr`，生命周期由本类手工管理（`output` 在 `cleanup()` 统一 `Release`，`duplication` 在重初始化、切换显示器、`cleanup` 三处释放）。原因是 `duplication` 会被反复释放重建，`ComPtr` 的 `operator&` 不具备"取址前先释放"的语义，容易写成泄漏（见 [com_ptr.md](./com_ptr.md) §5.1）。

### 3.3 成员状态一览

| 成员 | 保护锁 | 说明 |
|---|---|---|
| `m_monitor_index` | 无 | `init` 入参记录，后续未被任何函数读取（无 getter） |
| `m_is_init` | 无 | `init` 一进入就置 `true`，失败路径不清回，见 §4.1 告警 |
| `m_fps_time` | 无 | 毫秒数，`static_cast<int64_t>(1.0 / fps * 1000)` |
| `m_capture_thread` | 无 | 捕获线程 |
| `m_running` | `m_mtx_run` | 循环退出标志 |
| `m_is_show` | `m_mtx_show` | 预览开关 |
| `m_image` | `m_mtx_image` | 最新帧（BGR） |
| `m_monitors` | `m_mtx_monitors` | `vector<unique_ptr<MonitorData>>` |
| `m_selected_monitor` | `m_mtx_monitors`（仅写入侧持锁） | 裸指针指向 `m_monitors` 元素，捕获线程读取时不持锁，见 §5.6 |
| 4 个 `ComPtr` | 无 | `ID3D11Device`、`ID3D11DeviceContext`、`IDXGIDevice`、`IDXGIAdapter` |

<a id="4"></a>
## 4. API 参考

### 4.1 `void init(int monitor_index = 0, int fps = 30, bool show = false)`

返回 `void`，成败只能靠日志或后续 `is_run`/`get_image` 间接判断。

| 步 | 动作 |
|---|---|
| 1 | `m_is_init` 已为 `true` 时打 err"已经初始化"并 `return` |
| 2 | `m_is_init = true`；记录 `m_monitor_index`；`m_fps_time = (int64_t)(1.0 / fps * 1000)`；`m_is_show = show` |
| 3 | `init_d3d11()`，失败：err + `cleanup()` + `return` |
| 4 | `enumerate_monitors()`，失败：err + `cleanup()` + `return` |
| 5 | `select_monitor(monitor_index)`，失败：err + `cleanup()` + `return` |
| 6 | `init_desktop_duplication()`，失败：err + `cleanup()` + `return` |
| 7 | inf"初始化成功"加三行 log：显示器名、分辨率、`1000.0 / m_fps_time` FPS |

> ⚠️ 第 2 步在第 3 步之前置 `m_is_init = true`，四条失败路径都只调 `cleanup()`，不清 `m_is_init`。后果有三条：
> 1. `init` 失败后同一对象再调 `init` 会直接走"已经初始化"分支返回，无法重试；
> 2. 失败后调 `start()` 会返回 `false`（`!m_is_init` 判据不成立，但 `m_monitors` 已清空、`m_selected_monitor` 为 `nullptr`，线程创建后立刻在 `capture_frame` 里失败并无限重试初始化）；
> 3. 析构函数会认为已初始化，执行 `stop()` + `cleanup()`（`cleanup()` 对空状态安全，无双重释放）。
>
> 正确用法是 `init` 失败后放弃该对象，新建一个。

`fps` 参数无校验：

| 传入 `fps` | `m_fps_time` | 实际行为 |
|---|---|---|
| 30 | 33 | 每帧至少间隔 33ms |
| 60 | 16 | 16ms（浮点 16.67 截断） |
| 15 | 66 | 正常 |
| 0 | `1.0/0` 为 `inf`，`static_cast<int64_t>(inf)` 是未定义行为 | 实践常见结果为 `INT64_MIN` 或极大值，随后 `elapsed < m_fps_time` 判据结果不可预期 |
| 负数 | 负值 | `elapsed < m_fps_time` 恒假，不 sleep，全速抓帧 |
| `> 1000` | 0 | 不 sleep，帧率由 `AcquireNextFrame` 的 100ms 等待与桌面更新频率决定 |

第 7 步的日志 `1000.0 / m_fps_time` 在 `m_fps_time == 0` 时打印 `inf`，`m_fps_time` 为负时打印负值。

### 4.2 `ScreenCapture(int monitor_index, int fps, bool show)`

转发调用 `init(monitor_index, fps, show)`。`init` 返回 `void`，此构造函数无法报告失败。

默认构造 `ScreenCapture() = default` 不调 `init`，需随后显式 `init`。

### 4.3 `bool start()`

| 步 | 动作 | 返回 |
|---|---|---|
| 1 | `!m_is_init` 打 err"未初始化" | `false` |
| 2 | `is_run()` 为真时打 war"无需重复运行" | `true` |
| 3 | `m_capture_thread = std::thread(&ScreenCapture::capture_thread_func, this)` | 继续 |
| 4 | 锁内置 `m_running = true` | `true` |

> ⚠️ 第 3 步与第 4 步的顺序有问题：线程在 `m_running` 置 `true` 之前就已开始运行。`capture_thread_func` 的循环首行判 `if (!is_run()) break;`，若线程在父线程执行到第 4 步之前就被调度，`m_running` 仍为 `false`，线程打印"收到退出信息"后立即退出，`start()` 却返回 `true`。表现是 `get_image()` 永远拿到空 `Mat`。
>
> 规避办法（不改源码）：`start()` 返回后先 `sleep` 一小段时间再判 `get_image()`；或在外部确保 `m_running` 先置位。根治需把置位移到线程创建之前，属源码修改，本模块只读，已登记 §7。

重复 `start()` 安全（返回 `true` 且不再建线程）。注意若第一次 `start()` 已让线程退出（上述竞态），第二次 `start()` 会走 `is_run()` 为 `false` 的分支，创建新 `std::thread` 覆盖 `m_capture_thread`，此时旧线程若已 `join` 完毕则无问题；若旧线程仍在运行则覆盖一个 joinable 的 `std::thread` 会直接 `std::terminate`。因此不要在 `start()` 后立即 `stop()` 又 `start()` 的高频循环里依赖此行为。

### 4.4 `void stop()`

| 步 | 动作 |
|---|---|
| 1 | `!is_run()` 打 inf"未运行，不需要停止"并 `return` |
| 2 | 锁内置 `m_running = false` |
| 3 | `m_capture_thread.joinable()` 则 `join()` |
| 4 | inf"捕获线程已停止" |

线程退出延迟上界：一轮循环最坏耗时约 `100ms`（`AcquireNextFrame` 超时）+ `100ms`（重初始化后再等一帧）+ `imshow/waitKey` 开销。判 `is_run()` 在循环顶端，故 `stop()` 通常在一轮结束时返回。

`stop()` 后 `m_image` 保留最后一帧，`get_image()` 仍可取到旧图。

### 4.5 状态查询与开关

| 函数 | 锁 | 说明 |
|---|---|---|
| `bool is_run()` | `m_mtx_run` | 返回 `m_running` |
| `bool is_show()` | `m_mtx_show` | 返回 `m_is_show` |
| `void set_show(bool show = false)` | `m_mtx_show` | 置 `m_is_show`。运行中可切换；预览窗内按 ESC 会让捕获线程自己调 `set_show(false)` |

`set_show` 的默认实参是 `false`，写 `set_show()` 是关闭而非打开。

### 4.6 `cv::Mat get_image()`

锁 `m_mtx_image`；`m_image.empty()` 时返回默认构造的空 `Mat`；否则返回 `m_image.clone()`。

返回 `CV_8UC3`。判成功方式只有 `!img.empty()`，没有错误码或时间戳。

### 4.7 `std::vector<MonitorInfo> get_monitors()`

锁 `m_mtx_monitors`，把每个 `MonitorData::info` 拷出。`init` 未成功或已 `cleanup()` 时返回空向量。

### 4.8 `bool switch_monitor(int monitor_index)`

```cpp
std::lock_guard<std::mutex> lock(m_mtx_monitors);
if (m_selected_monitor && m_selected_monitor->duplication) { Release; = nullptr; }
for (auto& monitor : m_monitors) {
    if (monitor->info.index == monitor_index) {
        m_selected_monitor = monitor.get();
        if (!init_desktop_duplication()) { err; return false; }
        inf("已切换到显示器 N"); return true;
    }
}
err("未找到显示器 N"); return false;
```

| 情况 | 结果 |
|---|---|
| 找到且新 duplication 创建成功 | `true`，捕获继续 |
| 找到但创建失败 | `false`，且原显示器的 `duplication` 已被释放置空。`m_selected_monitor` 仍指向新显示器。捕获线程下一轮 `capture_frame` 返回 `false`，走重初始化路径，可能自愈 |
| `monitor_index` 不在列表中 | `false`，同样已释放原 `duplication`。`m_selected_monitor` 保持原值，靠捕获线程重初始化恢复 |
| 未 `init` | `m_monitors` 为空，走"未找到"分支返回 `false` |

> ⚠️ 匹配用的是 `info.index`（跳过未接桌面后的连续编号），不是 DXGI 输出序号，也不是显示器物理顺序。二者在多适配器场景不同。先 `get_monitors()` 拿 `index` 再传。

<a id="5"></a>
## 5. 行为详解

### 5.1 `init_d3d11`

| 步 | 动作 | 失败处理 |
|---|---|---|
| 1 | 构造 7 级 feature level 候选数组：`11_1, 11_0, 10_1, 10_0, 9_3, 9_2, 9_1` | 无 |
| 2 | `_DEBUG` 下附加 `D3D11_CREATE_DEVICE_DEBUG` 标志 | 无 |
| 3 | `D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, 0, flags, levels, ARRAYSIZE, D3D11_SDK_VERSION, &m_d3d_device, &feature_level, &m_d3d_context)` | err 打印 HRESULT 数值，`return false` |
| 4 | `m_d3d_device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&m_dxgi_device))` | err，`return false` |
| 5 | `m_dxgi_device->GetAdapter(&m_dxgi_adapter)` | err，`return false` |
| 6 | log 打印实际使用的 feature level 数值 | `return true` |

`D3D_DRIVER_TYPE_HARDWARE` 且适配器为 `nullptr`：使用系统默认显示适配器。桌面复制必须在实际输出画面的适配器上创建设备，多显卡（核显输出、独显计算）时本实现拿到的可能是"非输出侧"适配器，导致 `DuplicateOutput` 失败或拿到黑屏。本实现不提供按显示器选择适配器的路径（只枚举 `m_dxgi_adapter` 的输出）。

`D3D11_CREATE_DEVICE_DEBUG` 需要系统安装 DX 调试层，未安装时 `D3D11CreateDevice` 直接失败。只在 `_DEBUG` 配置生效，Release 不受影响。

feature level 打印的是枚举数值（如 `0xB000` 对应 11_0），不是可读字符串。

### 5.2 `enumerate_monitors`

| 步 | 动作 | 处理 |
|---|---|---|
| 1 | `for (UINT i = 0; i < 10; ++i)`，上限 `MAX_OUTPUTS = 10` | 超过 10 个输出的适配器不被枚举 |
| 2 | `m_dxgi_adapter->EnumOutputs(i, &output)` | `DXGI_ERROR_NOT_FOUND` 则 `break`（正常结束）；其他失败：`i == 0` 时 err + `return false`，`i > 0` 时 `continue` |
| 3 | `output->GetDesc(&desc)` | 失败打 war，`output->Release()`，`continue` |
| 4 | `if (!desc.AttachedToDesktop)` | `output->Release()`，`continue`，不占 `index` 号 |
| 5 | 建 `MonitorData`，填 `info`（`index` 用自增计数器），保存 `output` 裸指针，`duplication = nullptr` | `push_back` 后 `index++`，log 打印名称、分辨率、是否 primary |
| 6 | 循环后判 `m_monitors.empty()` | err"未找到已连接的显示器"，`return false` |
| 7 | log 总数 | `return true` |

`output` 指针存入 `MonitorData` 后不再 `Release`，由 `cleanup()` 统一释放。`index` 与 `i` 不等价：有未接桌面的输出被跳过时，`index` 连续而 `i` 有空洞。

第 2 步 `continue` 时未 `Release(output)`：`EnumOutputs` 失败时不写出有效指针，通常 `output` 仍为 `nullptr`，无泄漏；但若驱动返回失败同时写入了接口指针，会泄漏一个引用。属实现未防御的边界。

### 5.3 `select_monitor` / `init_desktop_duplication`

`select_monitor(int)` 逻辑：

| 条件 | 处理 |
|---|---|
| `m_monitors.empty()` | err"没有可用的显示器"，`return false` |
| `monitor_index < 0 \|\| >= size` | war"超出范围，使用显示器 0"，把局部 `monitor_index` 改成 0（不改调用方入参，`init` 里记录的 `m_monitor_index` 仍是原值） |
| 正常 | `m_selected_monitor = m_monitors[i].get()`，`return true` |

注意越界不返回 `false` 而是回落到 0。所以 `init(5, ...)` 在单显示器环境下会成功并静默抓主屏。

`init_desktop_duplication()` 逻辑：

| 步 | 动作 | 失败处理 |
|---|---|---|
| 1 | `!m_selected_monitor` | err"未选择显示器"，`return false` |
| 2 | `m_selected_monitor->output->QueryInterface(__uuidof(IDXGIOutput1), (void**)&output1)` | err，`return false` |
| 3 | `output1->DuplicateOutput(m_d3d_device.get(), &m_selected_monitor->duplication)` | 之后无论成败都 `output1->Release()` |
| 4 | 失败且 `hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE` | 额外 err 提示"可能已被其他应用程序占用" |
| 5 | 成功 | log"Desktop Duplication 初始化成功" |

`DuplicateOutput` 的系统级限制（决定这些失败码的含义）：

| 限制 | 表现 |
|---|---|
| 每显示器最多 4 个并发复制会话 | 超出返回 `DXGI_ERROR_NOT_CURRENTLY_AVAILABLE`。同进程两个 `ScreenCapture` 抓同一屏可以，四个以上失败 |
| 要求桌面合成开启（DWM） | Windows 7 基本主题下不可用 |
| 安全桌面（UAC 提示、Ctrl+Alt+Del）、部分全屏独占游戏 | 拿不到帧或持续 `WAIT_TIMEOUT` |
| 分辨率/旋转变化、显示器切换 | 现有会话失效，`AcquireNextFrame` 返回 `DXGI_ERROR_ACCESS_LOST` |

`output1` 是裸 `IDXGIOutput1*`，`QueryInterface` 成功后必须 `Release`，本实现在 `DuplicateOutput` 之后统一释放，两条路径都覆盖（`QueryInterface` 失败时尚未获得指针，不释放）。

### 5.4 `capture_thread_func`

| 步 | 动作 |
|---|---|
| 0 | inf"捕获线程启动" |
| 1 | `int64_t start_time = cv::getTickCount()` |
| 2 | `!is_run()` → inf"收到退出信息" + `break` |
| 3 | `!capture_frame()` → war"捕获失败，尝试重新初始化"；先释放 `duplication`（判空）并置 `nullptr`，再 `init_desktop_duplication()`；仍失败则 err + `sleep_for(1s)` + `continue` |
| 4 | `is_show()` 时锁 `m_mtx_image`，`!m_image.empty()` 则 `imshow("Screen Capture - <index>", m_image)`；`waitKey(1) == 27` 时 `destroyWindow` 并 `set_show(false)` |
| 5 | `end_time = getTickCount()`；`elapsed = (end - start) / getTickFrequency() * 1000`；`elapsed < m_fps_time` 则 `sleep_for(m_fps_time - elapsed)` |
| 退出 | inf"捕获线程退出" |

要点：

| 要点 | 说明 |
|---|---|
| 判退在循环顶端 | 一轮内不响应停止请求，`stop()` 的等待时间等于一轮耗时 |
| 重初始化后 `continue` 不 sleep | 下一轮重新计时；`init_desktop_duplication` 本身耗时极短 |
| `m_selected_monitor->info.index` 在预览窗标题里被解引用 | 能进入第 4 步说明 `m_image` 非空，此前至少成功抓过一帧，`m_selected_monitor` 已非空。`switch_monitor` 把 selected 换成另一元素时不会让它为空，安全 |
| 帧率控制是"补差值" | 只在耗时小于目标间隔时补 sleep；抓帧慢于目标间隔时不做丢弃，实际帧率由桌面更新与 `AcquireNextFrame` 决定 |
| `elapsed` 计算 | `getTickCount()` 返回 `int64`，`getTickFrequency()` 返回 `double`，除法结果是 `double` 再乘 1000，赋值回 `int64` 时截断小数 |

> ⚠️ 第 4 步在捕获线程调用 `cv::imshow` / `cv::waitKey` / `cv::destroyWindow`。HighGUI 的事件泵与窗口归属在多数构建下依赖调用线程的消息循环，跨线程操作 OpenCV 窗口可能出现窗口无响应、不刷新或 `waitKey` 不返回键值。预览功能定位为调试用途，产品路径建议关掉 `show`，由调用方在自己的主线程用 `get_image()` 显示。

### 5.5 `capture_frame`

| 步 | 动作 | 失败处理 |
|---|---|---|
| 1 | `!m_selected_monitor \|\| !m_selected_monitor->duplication` | log"Duplication 未初始化"，`return false` |
| 2 | `AcquireNextFrame(100, &frame_info, &resource)` | 分支表见下 |
| 3 | `resource->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&texture)`；随后 `resource->Release()` | 失败：err + `ReleaseFrame()` + `return false` |
| 4 | `texture->GetDesc(&texture_desc)` | 无检查 |
| 5 | 以 `texture_desc` 为模板建 staging 描述：`Usage = D3D11_USAGE_STAGING`、`CPUAccessFlags = D3D11_CPU_ACCESS_READ`、`BindFlags = 0`、`MiscFlags = 0` | `CreateTexture2D` 失败：err + `texture->Release()` + `ReleaseFrame()` + `return false` |
| 6 | `m_d3d_context->CopyResource(cpu_texture, texture)`；`texture->Release()` | 无检查 |
| 7 | `m_d3d_context->Map(cpu_texture, 0, D3D11_MAP_READ, 0, &mapped_resource)` | 失败：err + `cpu_texture->Release()` + `ReleaseFrame()` + `return false` |
| 8 | `cv::Mat mat(texture_desc.Height, texture_desc.Width, CV_8UC4, mapped_resource.pData, mapped_resource.RowPitch)`；`cvtColor(mat, bgr_mat, COLOR_BGRA2BGR)` | 无检查 |
| 9 | 锁 `m_mtx_image`，`m_image = bgr_mat.clone()` | 无 |
| 10 | `Unmap(cpu_texture, 0)`；`cpu_texture->Release()`；`ReleaseFrame()` | 无 |
| 11 | `return true` | |

第 2 步的分支表：

| `hr` | 处理 | 返回 |
|---|---|---|
| `DXGI_ERROR_WAIT_TIMEOUT` | 视为正常（100ms 内桌面无更新），不打日志 | `true` |
| `DXGI_ERROR_ACCESS_LOST` | war"访问丢失"，先 `ReleaseFrame()` 再返回 | `false`，调用方走重初始化 |
| `DXGI_ERROR_INVALID_CALL` | err"无效调用"，先 `ReleaseFrame()` | `false` |
| 其他 `FAILED(hr)` | err 带 HRESULT 数值，先 `ReleaseFrame()` | `false` |
| `S_OK` | 继续 | |

> ⚠️ `DXGI_ERROR_ACCESS_LOST` 与 `DXGI_ERROR_INVALID_CALL` 分支调用 `ReleaseFrame()` 不符合 DXGI 约定：`AcquireNextFrame` 未成功时没有帧被持有，此时 `ReleaseFrame` 本身返回 `DXGI_ERROR_INVALID_CALL`，不造成崩溃但也无清理作用。真正的恢复动作是第 10 步之外由调用方释放并重建 duplication（`capture_thread_func` 第 3 步已做）。该实现行为不影响功能，读日志时不要因这条 `ReleaseFrame` 的失败而误判。

第 8 步的两个隐含事实：

| 事实 | 说明 |
|---|---|
| `mat` 是 `mapped_resource.pData` 的包装，不拥有内存 | 必须在 `Unmap` 之前完成 `cvtColor`（当前顺序正确：`cvtColor` 在第 8 步，`Unmap` 在第 10 步） |
| 行距用 `RowPitch` 而非 `width * 4` | 正确，处理了 GPU 纹理的行对齐填充 |

性能特征：每帧一次 `CreateTexture2D` 与一次全幅 CPU 拷贝（`CopyResource` 到 staging，再 `cvtColor` 到 `bgr_mat`，再 `clone()` 到 `m_image`）。2560×1440 BGRA 一帧约 14.7MB，30fps 下每秒约 1.3GB 内存带宽用于三次拷贝。staging 纹理未做缓存复用，是可优化点（本模块只读，未改）。

色彩约定：DXGI 桌面帧是 BGRA，输出是 BGR，与 OpenCV 默认一致。若上层要转 RGB（例如交给 `CV::io::save_image` 或 GPU 着色器）需再 `cvtColor`，见 [../io/stb_image.md](../io/stb_image.md) 的 BGR/RGB 边界说明。

`frame_info` 被读取但未被使用（除传给 `AcquireNextFrame`），因此不区分"鼠标更新帧"与"画面更新帧"。桌面只有鼠标移动时也会走一次完整拷贝。

### 5.6 `cleanup`

| 步 | 动作 |
|---|---|
| 1 | `m_selected_monitor && m_selected_monitor->duplication` 时 `Release()` 并置空 |
| 2 | 遍历 `m_monitors`，逐个 `monitor->output->Release()` 并置空 |
| 3 | `m_monitors.clear()`；`m_selected_monitor = nullptr` |
| 4 | `m_dxgi_adapter.reset()` → `m_dxgi_device.reset()` → `m_d3d_context.reset()` → `m_d3d_device.reset()` |
| 5 | log"资源已清理" |

顺序说明：注释指出 `ComPtr` 会自动 `Release`，这里手动 `reset` 是为确保释放次序（适配器先于设备、设备上下文先于设备）。`m_image`、`m_running`、`m_is_show`、`m_fps_time`、`m_is_init` 均不重置，`cleanup()` 后对象不可再用（`m_is_init` 仍为 `true`，同 §4.1 告警）。

非 selected 显示器的 `duplication` 恒为 `nullptr`（只对 selected 创建），第 1 步只处理 selected 是完备的。`switch_monitor` 切换后旧显示器的 `duplication` 已在切换开头释放，也不残留。

### 5.7 并发保护的实际范围

| 资源 | 写方 | 读方 | 是否持锁 |
|---|---|---|---|
| `m_image` | 捕获线程 | `get_image()` | 双方都持 `m_mtx_image`，正确 |
| `m_running` | `start`/`stop` | 捕获线程 | `m_mtx_run`，正确 |
| `m_is_show` | `set_show`/`init`/捕获线程（ESC 关闭） | 捕获线程 | `m_mtx_show`，正确 |
| `m_monitors`、`m_selected_monitor` | `select_monitor`/`switch_monitor`/`cleanup` | 捕获线程（`capture_frame`、预览标题、重初始化） | 写方持 `m_mtx_monitors`，读方不持锁 |
| D3D11 device/context | 仅捕获线程 | 同 | 无锁 |

> ⚠️ `m_selected_monitor` 与 `duplication` 是实际缺口：运行中调用 `switch_monitor` 会让捕获线程正在使用的裸指针被替换、`duplication` 被 `Release`。后果取决于时序，最坏情况是对已释放的 COM 接口调用 `AcquireNextFrame`。规避办法是切换前先 `stop()`，切完再 `start()`。本模块只读，未在 `capture_frame` 加锁，已登记 §7。

D3D11 immediate context 不是线程安全的。当前所有 `Map`/`CopyResource`/`CreateTexture2D` 都只在捕获线程调用，成立的前提是"调用方不持有这些接口"，`ComPtr` 成员是 private 且无 getter，约束满足。

<a id="6"></a>
## 6. 完整示例

以下示例含全部所需 `#include`，可直接编译（需 Windows、OpenCV 与 `d3d11/dxgi`，后者由 `.cpp` 内 `#pragma comment` 带入）。运行结果依赖真实桌面，未在本环境运行验证。

```cpp
#include "CV/capture/screen_capture.h"
#include "CV/io/stb_image.h"
#include "message/print.hpp"
#include <opencv2/imgproc.hpp>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <thread>

int main() {
    CV::capture::ScreenCapture cap;
    cap.init(0, 30, false);            // show 传 false：预览交给主线程做，避开跨线程 HighGUI

    if (!cap.start()) {                // 注意 start 只判 m_is_init，init 失败时它返回 false
        print(MES::_err, "启动捕获失败");
        return 1;
    }

    // 列出可用显示器
    for (const auto& m : cap.get_monitors()) {
        print(MES::_inf, "index={} name={} {}x{} at ({},{}) primary={}",
              m.index, m.device_name, m.width, m.height, m.x, m.y, m.is_primary ? 1 : 0);
    }

    cv::Mat frame;
    int saved = 0;
    for (int i = 0; i < 300; ++i) {
        frame = cap.get_image();
        if (frame.empty()) {                       // 首帧未就绪或桌面长时间无更新
            std::this_thread::sleep_for(std::chrono::milliseconds(33));
            continue;
        }

        // 客户区裁剪示例：抓记事本窗口内容
        // CV::capture::WindowManager 在 window_manager.h，需单独包含
        //
        // HWND hwnd = CV::capture::WindowManager::find_window_by_class("Notepad");
        // if (hwnd) {
        //     RECT cl = CV::capture::WindowManager::get_client_rect(hwnd);
        //     auto mons = cap.get_monitors();
        //     if (!mons.empty()) {
        //         const auto& mon = mons[0];
        //         int x0 = std::max(0, cl.left - mon.x);
        //         int y0 = std::max(0, cl.top  - mon.y);
        //         int x1 = std::min(mon.width, cl.right - mon.x);
        //         int y1 = std::min(mon.height, cl.bottom - mon.y);
        //         if (x1 > x0 && y1 > y0) {
        //             cv::Mat roi = frame(cv::Rect(x0, y0, x1 - x0, y1 - y0)).clone();
        //             // ... 送识别或保存
        //         }
        //     }
        // }

        if (saved < 3) {
            cv::Mat rgb;
            cv::cvtColor(frame, rgb, cv::COLOR_BGR2RGB);        // stb 期望 RGB
            char name[32];
            std::snprintf(name, sizeof(name), "cap_%d.png", saved);
            // save_image(image, path)，返回 result<bool, cv_error>
            auto r = CV::io::save_image(rgb, std::filesystem::path(name));
            if (r.ok()) {
                ++saved;
            } else {
                print(MES::_err, "保存失败: {}", r.message());   // 失败表见 ../io/stb_image.md
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }

    cap.stop();

    // 切显示器需先停后切再启（见 §5.6 并发缺口）
    if (cap.get_monitors().size() > 1) {
        int next = cap.get_monitors()[1].index;
        if (cap.switch_monitor(next)) {
            cap.start();
            auto f2 = cap.get_image();
            print(MES::_inf, "切换后取到帧: {}x{}", f2.cols, f2.rows);
        }
        cap.stop();
    }
    return 0;                                     // 析构内部判 m_is_init 后 stop + cleanup
}
```

要点：

| 要点 | 说明 |
|---|---|
| `init` 无返回值 | 用 `get_monitors().empty()` 或首次 `get_image()` 间接判断是否可用 |
| 帧是 BGR | 交给期望 RGB 的接口（`CV::io::save_image`、GPU 着色器）前必须 `cvtColor` |
| `get_image()` 返回拷贝 | 可安全持有；但连续调用会不断分配，热路径建议复用外部 `cv::Mat` 接收 |
| 桌面静止时 `get_image()` 返回旧帧 | `WAIT_TIMEOUT` 被视为成功，`m_image` 不更新，不是"取帧失败"。不要用它做变化检测，需自行比对 |
| 切显示器先 `stop()` | 避免与捕获线程竞争 `duplication` 指针 |

<a id="7"></a>
## 7. 常见问题

**Q1：`init` 之后 `get_image()` 一直是空。**
排查顺序：看日志里 `init` 是否在某步失败（四条 err 之一）；`start()` 是否真的启动了线程（§4.3 的竞态会让线程立刻退出，日志特征是"捕获线程启动"后紧跟"收到退出信息"）；桌面是否长时间无更新且已过 `AcquireNextFrame` 超时（正常静止画面第一帧仍会返回，若始终空说明 duplication 未建立）。

**Q2：`DuplicateOutput` 返回 `DXGI_ERROR_NOT_CURRENTLY_AVAILABLE`。**
该显示器的复制会话已被占满（每显示器上限 4 个），或系统策略禁用桌面重复。日志里有专门的第二行 err 提示。关掉其他抓屏软件（OBS、远程桌面工具）再试；远程会话（RDP）下该 API 通常不可用。

**Q3：反复出现"访问丢失"和重初始化循环。**
`DXGI_ERROR_ACCESS_LOST` 的常见触发：分辨率改变、显示模式改变（全屏独占游戏切换）、显示器拔出、DWM 重启。代码会自动释放并重建，日志会 war 加 err。若每 1 秒重复一次 err"重新初始化失败"，说明显示器被拔走或该适配器已无有效输出，需重新 `init`（本对象 `init` 不能重入，见 Q4）。

**Q4：`init` 失败了，能不能再调一次 `init`？**
不能。`m_is_init` 在失败路径不被清除，第二次 `init` 会打 err"已经初始化"直接返回。要重试必须新建 `ScreenCapture` 对象（栈上换对象或 `reset` 一个 `unique_ptr`）。

**Q5：帧率达不到设定的 30fps。**
本模块是"有新帧才更新"的模型。桌面静止时 `m_image` 不变化，若你用"帧数除以时间"统计会偏低。目标帧率只控制上限（补 sleep），不保证下限。另外每帧一次 staging 创建与三次全幅拷贝在高分辨率下会显著增加耗时，实测低于目标属正常。

**Q6：画面是黑的。**
常见原因：`D3D11CreateDevice` 选到了非输出侧适配器（多显卡）；目标区域被 DRM 保护（受保护内容在复制中呈黑）；UAC 安全桌面或 Ctrl+Alt+Del 界面。本实现只使用默认适配器，无按屏选适配器接口。

**Q7：`show = true` 的预览窗卡住或不响应键盘。**
预览在捕获线程调用 HighGUI，属已知跨线程用法风险（§5.4）。ESC 关闭依赖 `waitKey(1)` 返回 27，需要窗口获得焦点且消息被泵到。产品路径建议 `show = false`，自己用 `get_image()` 在主线程显示。

**Q8：多显示器时如何选屏。**
`get_monitors()` 拿 `index`，传给 `init(monitor_index, ...)` 或 `switch_monitor(index)`。注意 `index` 是"已接桌面的输出"的连续编号，与 Win32 的显示器枚举顺序、DXGI 输出顺序都可能不同。越界不报错而回落到 0（§5.3）。

**Q9：`is_primary` 判据是什么。**
`desc.Monitor != nullptr && index == 0`，即"第一个已接桌面的输出"。不等于系统主显示器，见 §3.1 告警。

**Q10：能否抓指定窗口。**
本模块只抓整屏。窗口级做法见 §6 注释段：`WindowManager::get_client_rect` 得屏幕坐标矩形，减去显示器原点 `x/y` 得帧内偏移，clip 到帧尺寸后裁 ROI。窗口在其他显示器上时必须用那块屏的 `x/y`，且窗口超出帧范围时要处理负值。

**Q11：与 `CV::gpu` 的 RHI 设备能否共用。**
不能直接共用。本模块的 `ID3D11Device` 是 private 且无 getter，`gpu/gpu_backend` 走 RHI 自行创建设备。若要做"抓屏后 GPU 处理"，当前路径是 CPU 取回 BGR 再上传，见 [../gpu/gpu.md](../gpu/gpu.md)。

**Q12：为什么析构日志是"未初始化，不执行析构函数"。**
只有从不调 `init`（默认构造且未调用）的对象会打这句。`init` 失败的对象 `m_is_init` 为 `true`，析构仍会走 `stop()` + `cleanup()`，此时 `stop()` 因 `is_run()` 为 `false` 打"未运行，不需要停止"。

<a id="8"></a>
## 8. 待确认

| 项 | 说明 |
|---|---|
| `start()` 线程创建与 `m_running` 置位的顺序 | 源码事实：先 `std::thread(...)` 后置 `true`，`capture_thread_func` 首行判 `!is_run()` 即退出。是否已在新平台复现需真机验证。修复属源码修改，本模块只读 |
| `switch_monitor` 与捕获线程竞争 `m_selected_monitor` / `duplication` | 写方持锁、读方不持锁，运行中切屏存在访问已释放 COM 接口的风险。手册给出"先 stop 再切"的规避路径 |
| `init` 失败不清 `m_is_init` | 四条失败路径都只调 `cleanup()`，导致对象不可重入。源码事实，已在 §4.1 与 Q4 说明 |
| `fps = 0` 时 `static_cast<int64_t>(inf)` | 未定义行为，实际值依赖编译器。源码未校验入参 |
| `AcquireNextFrame` 失败分支调用 `ReleaseFrame` | 与 DXGI 约定不符（未持有帧时释放）。不致命，已说明 |
| 每帧新建 staging 纹理 | 性能问题，非功能缺陷。未做缓存复用 |
| `is_primary` 判据 | 语义弱（第一个已连接输出），无更准确判据可用 |
| 非 Windows 下的链接可达性 | `.cpp` 整体 `#ifdef _WIN32`，头文件里的函数声明无平台保护。跨平台工程需确认本目标不参与非 Windows 构建 |
