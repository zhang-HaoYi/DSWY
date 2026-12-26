# camera_base 模块手册

> 模块文件：`include/CV/camera/camera_base.h`（header-only：`CameraBase` 类内联实现 + 设备枚举全部 inline，无对应 `.cpp`）
> 职责：相机采集框架（初始化/启停/取帧/预览/帧率控制）与系统相机枚举 `enumerate_cameras`；并定义两个深度相机共用的公共类型 `CameraIntrinsics` 与 `DepthUnit`。
> 交叉链接：[camera_backend_utils.md](./camera_backend_utils.md)、[rgb_camera.md](./rgb_camera.md)、[stereo_camera.md](./stereo_camera.md)（双目：已改米制，`stereo_calibration` 与 `depth_unit()`）、[realsense_camera.md](./realsense_camera.md)（RealSense：恒米制）、[../README.md](../README.md) §7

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
| 职责边界 | 采集循环与缓存管理在基类；设备打开由派生类的 `init` 负责；单帧抓取由派生类的 `cap_ture_frame` 负责 |
| 派生类必须实现 | `init(int, int, bool)`、`cap_ture_frame(cv::Mat&, cv::Mat&)`（均纯虚）；可选重写 `get_depth_image` 与 `on_preview` |
| 设计要点 1 | 采集任务提交给 `thread::get_pool()`，不是自建线程 |
| 设计要点 2 | `stop()` 按 `k_stop_timeout_ms` 有界等待采集循环退出（轮询 `m_loop_active`），超时打 `[ERR]` 且禁止 detach / 析构仍访问 this 的采集线程，防 UAF |
| 设计要点 3 | 帧缓存交换用 `std::swap`（非拷贝）；读取侧 `get_color_image` 返回的是缓存浅拷贝（`Mat` 引用计数共享） |
| 设计要点 4 | 枚举采用 MF 预筛 + DSHOW 优先 + 单索引 detach 线程 3 秒超时，并有运行时回滚开关 |
| 设计要点 5 | 预览抽成 protected virtual `on_preview()`，默认实现逐字等于改造前的单窗 imshow 块，派生类可换显示内容而不动采集循环 |
| 公共类型 | `CameraIntrinsics`（内参 POD）与 `DepthUnit`（深度单位枚举）定义在本头，供 `StereoCamera` / `RealSenseCamera` 共用（见 §3.4、§3.5） |
| 深度单位口径 | 双目默认内置标定**已改米制**（无效 `0.0f`，判据 `z > 0`），`set_calibration` 传全 0 退回视差（无效 `-1000.0f`）；RealSense 恒米制。详见 §3.5 与 [stereo_camera.md](./stereo_camera.md) §3.3 |

命名 `cap_ture_frame` / `cap_ture_loop` 的拼写（`cap_ture`）是源码原样，本手册不改写。

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/camera/camera_base.h"    // 一般经 rgb_camera.h 或 stereo_camera.h 引入
```

```text
camera_base.h
├── <string> <vector> <thread> <mutex> <atomic> <chrono>
├── <future>      （probe_index_with_timeout：promise/future 超时保险）
├── <algorithm>   （std::min / std::sort）
├── <memory>      （shared_ptr：detach 线程与主线程共享 probe_out/promise）
├── <opencv2/opencv.hpp>
├── #include "message/print.hpp"
├── #include "thread/pool.hpp"
├── #include "CV/camera/camera_backend_utils.h"
└── #ifdef _WIN32 → <windows.h> <mfapi.h> <mfidl.h>
        NOMINMAX / WIN32_LEAN_AND_MEAN 在本头内定义（外部未定义时）
        #pragma comment(lib, "mfplat.lib" / "mfuuid.lib" / "mf.lib")
```

> ⚠️ `#pragma comment(lib, "mf.lib")` 处有源码注释：`MFEnumDeviceSources` 实测在 `Mf.lib`（SDK 10.0.26100 无独立 `mfidl.lib`，直接写 `mfidl.lib` 会 `LNK1181`）。CMake 侧 `src/CV/CMakeLists.txt` 同步链接 `d3d11 dxgi mfplat mfuuid mf`。

> 💡 `CameraIntrinsics` 与 `DepthUnit` 只用到 `float` / `int` / `bool`，**不引入任何新 include**。`DepthUnit` 是 `enum class`，不做隐式转换，比较需写全 `DepthUnit::meters`。

<a id="3"></a>
## 3. 类型定义

### 3.1 `class CameraBase`

| 成员（public） | 签名 | 说明 |
|---|---|---|
| 析构 | `virtual ~CameraBase()` | 调 `stop()` |
| `init` | `virtual bool init(int device_id, int fps = 30, bool show = false) = 0` | 派生类打开设备 |
| `start` | `bool start()` | 提交采集循环到线程池 |
| `stop` | `void stop()` | 置停 + 等待循环退出 |
| `get_color_image` | `bool get_color_image(cv::Mat& output)` | 运行时取缓存，未运行时单次采集 |
| `get_depth_image` | `virtual bool get_depth_image(cv::Mat& output)` | 基类恒返回 `false` |
| `is_running` / `is_show` / `set_show` | `bool` / `bool` / `void(bool)` | 状态读写 |
| （protected）`cap_ture_frame` | `virtual bool cap_ture_frame(cv::Mat& color, cv::Mat& depth) = 0` | 派生类实现单帧抓取 |
| （protected）`on_preview` | `virtual void on_preview()` | 预览扩展点，默认单窗显示彩色图 |
| （protected）`cap_ture_loop` | `void` | 采集主循环 |

protected 成员：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `m_is_initialized` | `bool` | `false` | 派生类 `init` 成功后置位 |
| `m_window_name` | `std::string` | "" | 预览窗口名 |
| `m_frame_interval` | `std::chrono::milliseconds` | 未初始化 | 帧间隔，由派生类 `init` 写入 |
| `m_running` | `std::atomic<bool>` | `false` | 循环开关 |
| `m_loop_active` | `std::atomic<bool>` | `false` | 循环是否仍在执行（`stop` 等待用） |
| `m_capture_token_` | `std::unique_ptr<thread::task_token<void>>` | 空 | 采集任务令牌（`stop` 有界收尾用；超时不释放） |
| `m_show_flag` | `std::atomic<bool>` | `false` | 预览开关 |
| `m_color_image` / `m_depth_image` | `cv::Mat` | 空 | 缓存 |
| `m_color_mutex` / `m_depth_mutex` | `std::mutex` | — | 分别保护两个缓存 |

### 3.2 枚举相关

| 名称 | 类型 | 值/说明 |
|---|---|---|
| `k_use_fast_probe` | `inline bool` | `true`。回滚开关：置 `false` 关闭 MF 预筛（探测上界回到 `max_probe`），MSMF 提速、读帧异常接、超时保险仍生效。刻意做成非 constexpr 全局变量，便于调试器/运行时翻转 |
| `k_probe_timeout_ms` | `inline constexpr int` | `3000`。单索引探测超时 |
| `k_stop_timeout_ms` | `inline int` | `5000`。`stop()` 有界等待总超时（可调运行时变量，单测可缩短） |
| `struct probe_out` | `{ bool exists; bool has_frame; }` | 均默认 `false` |

### 3.3 枚举辅助函数

| 函数 | 签名 |
|---|---|
| `count_video_inputs_win_mf` | `inline int count_video_inputs_win_mf()` |
| `probe_camera_index` | `inline bool probe_camera_index(int index, bool& has_frame_out)` |
| `probe_index_with_timeout` | `inline bool probe_index_with_timeout(int index, std::chrono::milliseconds timeout, probe_out& out)` |
| `enumerate_cameras` | `inline const std::vector<int>& enumerate_cameras(int max_probe = 10, bool refresh = false)` |

### 3.4 `struct CameraIntrinsics`

相机内参（针孔模型，像素单位）。定义在 `include/CV/camera/camera_base.h` 的 `namespace CV` 内，`CameraBase` 类定义之前；两个深度相机（`StereoCamera` / `RealSenseCamera`）共用，因此落位基类头而不是任一相机的头，避免两个相机头互相 include。

| 字段 | 类型 | 默认值 | 含义 |
|---|---|---|---|
| `fx` | `float` | `0.0f` | 焦距 x（像素） |
| `fy` | `float` | `0.0f` | 焦距 y（像素） |
| `cx` | `float` | `0.0f` | 主点 x（像素） |
| `cy` | `float` | `0.0f` | 主点 y（像素） |
| `width` | `int` | `0` | 图像宽（像素） |
| `height` | `int` | `0` | 图像高（像素） |

成员函数：

```cpp
bool valid() const;   // width > 0 && height > 0 && fx > 0.0f && fy > 0.0f
```

全 0 构造即"无效内参"，这是 `StereoCamera` 退回视差模式的判据。

> ⚠️ `include/engine/core/depth_backproject.h` 里有同构的 `engine::core::camera_intrinsics`（字段顺序、类型、默认值、`valid()` 语义逐字一致）。二者由 engine 侧适配头 `include/engine/core/depth_backproject_cv.h` 的**具名转换函数** `engine::core::to_engine_intrinsics` / `to_cv_intrinsics` 互转（逐字段拷贝）。**改动任一侧的字段顺序或类型都必须同步另一侧**——逐字段拷贝保证字段错位会编译失败而不是静默错值。

> 💡 为什么不是 `operator=`：非成员 `operator=` 在 C++ 中非法（[over.ass]/1 要求必须是非静态成员函数，MSVC 报 C2801、GCC 同样拒绝），而给已闭合的类补成员 `operator=` 会报 C2511。方案原稿写的双向 `operator=` 已改为具名函数，调用方写法是 `dst = to_engine_intrinsics(src)`。详见 [depth_backproject_cv.md](../../engine/core/depth_backproject_cv.md) §2.3。

> 💡 两者类型名刻意不同：CV 侧 `CameraIntrinsics` 是新建类型，按命名规范用大驼峰；engine 侧 `engine::core::camera_intrinsics` 属存量代码（已被 `examples/Robot Control` 使用），按存量容忍原则保持蛇形不改。互转适配头按这两个不同的名字分别书写，不要为对齐字段而统一名字。

### 3.5 `enum class DepthUnit`

深度图像单位，消费方据此解释 `get_depth_image` 返回像素值的含义。

| 枚举值 | 含义 |
|---|---|
| `DepthUnit::disparity` | 视差（像素单位，双目未标定时） |
| `DepthUnit::meters` | 公制深度（米） |

| 场景 | `depth_unit()` | 无效像素哨兵 | 详见 |
|---|---|---|---|
| `StereoCamera` 未标定（内参全 0 或基线非正） | `disparity` | `-1000.0f` | [stereo_camera.md](./stereo_camera.md) §3.3 |
| `StereoCamera` 标定有效（**默认**，内置 HBVCAM 名义值） | `meters` | `0.0f` | [stereo_camera.md](./stereo_camera.md) §3.4 |
| `RealSenseCamera` | `meters` | `0.0f` | [realsense_camera.md](./realsense_camera.md) §3.1 |

> ⚠️ 两种相机的米制无效判据统一为 `z > 0`（有效），视差模式仍是 `-1000.0f`。消费方**不要**硬编码哨兵值，先读 `depth_unit()` 再决定过滤条件。

> 💡 本头只提供 `DepthUnit` **枚举类型**，不提供 `depth_unit()` 虚函数。两个相机的 `depth_unit()` 是各自的普通成员函数（不加 `override`）：双目需要按标定切换单位，RealSense 恒为米，在基类放虚函数会把两者语义强行统一。

> 💡 双目自本轮起**默认就出米**（内置 HBVCAM-W2280U3-2 V22 规格推算的名义标定），这是相对旧版"恒出视差"的破坏性变更。旧代码若按 `> -999.f` 过滤深度，在默认配置下会把 `0.0f` 无效像素当有效值统计，必须改成先读 `depth_unit()`。

### 3.6 `disparity_to_meters`

视差 → 公制深度的唯一换算实现，`inline` 自由函数，定义在 `include/CV/camera/camera_base.h` 的 `namespace CV` 内（`CameraIntrinsics` / `DepthUnit` 之后、`CameraBase` 类之前）。

```cpp
inline float disparity_to_meters(float fx, float baseline_m, float disparity);
```

| 参数 | 类型 | 含义 |
|---|---|---|
| `fx` | `float` | 单目内参焦距（像素） |
| `baseline_m` | `float` | 双目基线（米） |
| `disparity` | `float` | 视差（像素，无效哨兵 `-1000.0f`） |

返回值：`Z = fx * baseline_m / d`（米）；`d <= 0` 时返回 `0.0f`。

语义要点：

| 项 | 口径 |
|---|---|
| 换算公式 | `Z(m) = fx * baseline_m / d` |
| 无效判据 | 统一为 `d <= 0`（零视差与负视差都算不出距离），`-1000.0f` 哨兵天然落在其中 |
| 无效返回值 | `0.0f`——米制口径的无效值，与 RealSense 侧 Z16 原生 0 乘出的 `0.0f` 同口径 |
| 消费方判据 | 两种相机的米制有效性都只需判 `z > 0` |
| 边界 | `baseline_m` 或 `fx` 非正时仍按公式返回（可能为负或 0），有效性由 `StereoCamera::stereo_calibration::valid()` 在调用点前置把关，本函数不重复判 |

> 💡 为什么单独提取成公有函数：生产侧（`StereoCamera::depth_compute_once` 的逐像素换算，见 [stereo_camera.md](./stereo_camera.md) §5.3）与单元测试共用同一份实现。若测试自带一份参考实现，生产公式改成 `fx / (B * d)` 时测试仍会对着自己的实现全绿，形成盲区。提取后公式只有一份，写错两侧同时暴露。

> ⚠️ 使用前提：本函数返回**米**，只在 `depth_unit() == DepthUnit::meters` 时才有意义。视差模式下深度缓存里是像素值，对它调用本函数会得到没有物理意义的数字。调用前先读 `depth_unit()`。

<a id="4"></a>
## 4. API 参考

### 4.1 `start`

```cpp
bool start();
```

| 失败点 | 返回 | 附带日志 |
|---|---|---|
| `!thread::get_pool().is_initialized()` | `false` | `_err` "<CameraBase> 线程池未初始化" |
| `!m_is_initialized` | `false` | `_err` "<CameraBase> 未初始化" |
| 已在运行 | `true`（幂等） | `_war` "<CameraBase> 已经在运行" |

流程：三项前置检查 → `m_running = true` → `m_loop_active = true` → `thread::get_pool().submit([this]{ cap_ture_loop(); })` 并保存 `m_capture_token_` → 返回 `true`。提交失败（异常/任务丢弃）时复位两个标志并返回 `false`。

> ⚠️ `start()` 返回 `true` 只表示任务已提交，不表示循环已开始或设备可读。

### 4.2 `stop`

```cpp
void stop();
```

流程：

1. `!is_running()` → 直接返回（不打日志）。
2. `m_running = false`。
3. 以 1 ms 轮询 `m_loop_active` 等待循环退出，总预算 `k_stop_timeout_ms`（默认 5000ms，运行时可调）；超时打 `<CameraBase> [ERR] stop() 等待采集循环退出超时（Nms）` 并直接返回，**不清除** `m_loop_active`、**不重置** `m_capture_token_`、**不 detach** 采集线程。
4. 循环已退出且仍有剩余预算时才 `m_capture_token_->wait()` 并释放令牌；绝不对令牌做无界等待。

> 💡 等待时长通常约一帧间隔（循环按 `m_frame_interval` 休眠后检查 `m_running`）。`m_loop_active` 由 `cap_ture_loop` 的退出守卫在 normal 与异常路径都有保证地清零，保证正常路径 `stop()` 返回时对象不再被采集线程访问。

> ⚠️ **超时口径（严禁 UAF）**：采集线程若卡在设备 SDK/驱动里，`stop()` 超时返回并不代表它已结束，仍可能访问 `this`。调用方必须保持相机对象存活直至采集线程自然退出，或由进程退出一并终止；**不得在超时后析构对象，也不得 detach 采集线程**。`~CameraBase()` 在发现 `m_loop_active` 仍为真时会再打一条 `[ERR]` 提示 UAF 风险。

### 4.3 `get_color_image`

```cpp
bool get_color_image(cv::Mat& output);
```

| 场景 | 行为 |
|---|---|
| `m_running == true` | 加 `m_color_mutex`；缓存为空 → `false`；否则 `output = m_color_image`（浅拷贝，共享数据） |
| `m_running == false` | 直接调 `cap_ture_frame(m_color_image, m_depth_image)` 单次采集；成功则 `output = m_color_image` |

> ⚠️ 运行中返回的是浅拷贝。调用方持有 `output` 期间，采集线程可能 `swap` 掉缓存 Mat 的引用，但因引用计数保护不会崩；若需要独占数据请自行 `clone()`（`StereoCamera` 的三个 getter 就是这么做的）。

> ⚠️ 未运行时的单次采集会写入基类成员缓存（`m_color_image`），不是纯读操作。

### 4.4 `get_depth_image`

基类默认实现恒 `return false;`（参数 `[[maybe_unused]]`）。`StereoCamera` 重写。

### 4.5 `cap_ture_loop`（protected）

流程（与实现一致）：

1. `_inf` "采集线程启动"；`m_loop_active = true`；`last_time = steady_clock::now()`。
2. `while (m_running)`：
   1. `cap_ture_frame(color, depth)` 失败 → `sleep_for(10ms)` + `continue`（重试，不退出）。
   2. `!color.empty()` → 加锁 `std::swap(m_color_image, color)`。
   3. `!depth.empty()` → 加锁 `std::swap(m_depth_image, depth)`。
   4. `on_preview()`——虚钩子，默认实现即改造前的单窗 imshow 块（见 §4.6）。
   5. 帧率控制：`elapsed < m_frame_interval` → `sleep_for(m_frame_interval - elapsed)`；更新 `last_time`。
3. `_inf` "采集线程退出 frames=N"；退出守卫清 `m_running = false` 与 `m_loop_active = false`。
4. 整个循环体包在 `try/catch(cv::Exception / std::exception / ...)` 内：异常捕获后打 `_err`，含当前阶段名（启动 / cap_ture_frame / 更新图像缓存 / on_preview / 帧率控制）、已采集帧数与异常文本，不再静默终止进程；退出守卫保证 `stop()` 可退出。

> ⚠️ `imshow` 在采集线程里执行。OpenCV 的 `cv::imshow`/`waitKey` 需要 GUI 后端且与调用线程绑定，跨线程使用在某些后端（如 Qt、Win32）行为受限。生产环境建议 `show=false`，自行在主线程取帧显示。

### 4.6 `on_preview`（protected，virtual）

```cpp
virtual void on_preview();
```

每帧在缓存更新之后、帧率控制之前被调用一次，是留给派生类的预览扩展点。

默认实现（逐字等于改造前 `cap_ture_loop` 里的那段 imshow 块）：

```cpp
virtual void on_preview() {
    // 显示预览窗口
    if (m_show_flag && !m_color_image.empty()) {
        cv::imshow(m_window_name, m_color_image);
        // 检查是否按下ESC键关闭窗口
        if (cv::waitKey(1) == 27) {
            cv::destroyWindow(m_window_name);
            set_show(false);
        }
    }
}
```

因此不覆写本函数的派生类（`RgbCamera` / `StereoCamera`）行为与改造前**完全一致**。

覆写契约：

| 项 | 约定 |
|---|---|
| 调用线程 | 采集线程，与 `cap_ture_frame` 同线程，不可假定在 UI 线程 |
| 显示开关 | 实现应自行判断 `m_show_flag` |
| ESC 关窗 | 实现应保持 `waitKey(1) == 27` → `destroyWindow` + `set_show(false)` 语义，否则用户无法关闭预览 |
| 窗口名 | 一律基于 `m_window_name` 派生，避免多实例互相覆盖 |
| 缓存加锁 | 默认实现沿用改造前**不加锁**读 `m_color_image` 的写法（既有行为，刻意不变）。覆写方若要一致性快照需自行加 `m_color_mutex` / `m_depth_mutex` |
| 异常 | 抛出的异常会被 `cap_ture_loop` 捕获并写可读 `_err` 日志后结束采集循环；覆写方仍应自行兜底以免中断采集 |

与 `cap_ture_loop` 的调用关系：

```text
cap_ture_loop
  ├── cap_ture_frame(color, depth)
  ├── 加锁 swap 彩色缓存
  ├── 加锁 swap 深度缓存
  ├── on_preview()          ← 虚调用，派生类可覆写
  └── 帧率控制
```

覆写示例（`RealSenseCamera` 的四面板思路，RGB / 深度伪彩 / IR1 / IR2；真实实现见 [realsense_camera.md](./realsense_camera.md) §5.5）：

```cpp
void on_preview() override {
    if (!m_show_flag) return;
    cv::Mat color, depth;
    {
        std::lock_guard<std::mutex> lock(m_color_mutex);
        color = m_color_image;
    }
    {
        std::lock_guard<std::mutex> lock(m_depth_mutex);
        depth = m_depth_image;
    }
    // 拼成 2x2 面板后 imshow(m_window_name, panel)，ESC 语义同默认实现
}
```

> ⚠️ 覆写方若沿用默认实现的不加锁读法，四面板可能读到半帧（缓存正被采集线程 swap）。上例先加锁拷贝再拼图。

### 4.7 `count_video_inputs_win_mf`

```cpp
inline int count_video_inputs_win_mf();
```

返回系统视频输入设备数；`0` 表示"数不到"（非 Windows / COM 或 MF 初始化失败 / 权限问题），调用方据此保守不收缩探测上界。

流程（Windows）：

1. `MFStartup(MF_VERSION)`，失败返回 0。
2. `CoInitializeEx(nullptr, COINIT_MULTITHREADED)`；仅当返回 `S_OK` 时本函数负责 `CoUninitialize`（`S_FALSE` 已初始化不配平；`RPC_E_CHANGED_MODE` 不配平也不失败）。
3. `MFCreateAttributes` → `SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, ...VIDCAP_GUID)` → `MFEnumDeviceSources` 取 `num`，逐个 `Release` + `CoTaskMemFree`。
4. `attrs->Release()` → 条件性 `CoUninitialize()` → `MFShutdown()` → 返回 `count`。

非 Windows：`inline int count_video_inputs_win_mf() { return 0; }`。

### 4.8 `probe_camera_index`

```cpp
inline bool probe_camera_index(int index, bool& has_frame_out);
```

返回：`true` = 该索引在某个候选后端下 `isOpened()` 成功（即"设备存在"）；`false` = 所有候选都失败。
`has_frame_out`：出参，打开成功后是否真能读出一帧。

流程（与实现一致）：

1. 遍历 `camera_backend::backend_candidates()`。
2. `cap.open(index, backend_id)` 包 `try/catch(const cv::Exception&)` → 异常时 `continue`（该后端视为打开失败；构造抛异常时对象不存在，无需 release）。
3. `!isOpened()` → `continue`。
4. `has_frame_out = false`；`cap.read(frame) && !frame.empty()` 包 `try/catch` → 异常转"无帧"。
5. `return true`（打开成功即视为存在，与旧语义一致）。

> ⚠️ 本函数**不 set 分辨率**。源码注释：stereo 真机教训显示分辨率 set 会触发流重协商（FOURCC 被重置回 YUY2 掉档甚至 `initStream` 失败），而探测只需读一帧，无需协商。

### 4.9 `probe_index_with_timeout`

```cpp
inline bool probe_index_with_timeout(int index, std::chrono::milliseconds timeout, probe_out& out);
```

返回：`true` = 正常完成且 `out` 已填充；`false` = 超时（此时探测线程仍在后台运行，完成后自行释放资源）。

流程：

1. `shared_ptr<probe_out> sp` + `shared_ptr<std::promise<probe_out>> pf`，取 `future`。
2. `std::thread([...]{ try { sp->exists = probe_camera_index(index, sp->has_frame); try { pf->set_value(*sp); } catch(...) {} } catch(...) {} }).detach();`
3. `fut.wait_for(timeout) != ready` → 返回 false；否则 `out = fut.get()` 返回 true。

> ⚠️ 必须 `detach` + `shared_ptr`，**禁止 `std::async`**：`std::async` 返回的 `future` 析构会阻塞等待任务完成，超时保护完全失效（源码注释明示）。
> ⚠️ 线程 lambda 主体整体兜底 `catch(...)`：`std::thread` 入口函数若异常逃逸会 `std::terminate` 崩进程。`set_value` 再包一层 try（已超时弃用的 promise 会抛）。

### 4.10 `enumerate_cameras`

```cpp
inline const std::vector<int>& enumerate_cameras(int max_probe = 10, bool refresh = false);
```

| 参数 | 默认值 | 说明 |
|---|---|---|
| `max_probe` | `10` | 探测索引区间上界（探测 `0 .. upper-1`，`upper <= max_probe`）；`<= 0` 时不探测任何索引，返回空列表 |
| `refresh` | `false` | `true` 强制重新探测并刷新缓存 |

返回：可用设备索引列表的**只读引用**，指向函数内 `static std::vector<int>` 缓存。

流程（与实现一致）：

1. `static std::mutex s_mutex` + `static std::vector<int> s_indices` + `static bool s_probed`；全程持锁（并发首次调用串行等待）。
2. 命中缓存且 `!refresh` → 直接返回。
3. `camera_backend::ensure_msmf_fast_open()`。
4. `n = count_video_inputs_win_mf()`；`upper = max_probe`；`k_use_fast_probe && n > 0` 时 `upper = min(max_probe, n + 1)`（`+1` 余量防 MF/DSHOW 计数差异）。
5. `for index in [0, upper)`：`probe_index_with_timeout(index, 3000ms, r)`
   - 超时 → `_war` "探测超时 3000 ms，跳过（设备可能被占用）"，`continue`。
   - `!r.exists` → `continue`（不存在的索引不打日志，避免刷屏）。
   - 记录索引；`!r.has_frame` → `_war` "已打开但读不出帧，仍记录"；`_log` 打印该索引耗时与候选后端数。
6. `std::sort`（防御性排序）。
7. `_inf` 打印总数、索引列表、探测范围、总耗时、MF 预筛设备数（`n<=0` 显示 `0(预筛失败,未收缩)`）。
8. `s_probed = true`，返回 `s_indices`。

> ⚠️ 返回的是 static 缓存的引用。`refresh = true` 会使先前拿到的引用内容失效（同一对象被 clear + 重填）。跨线程长期持有引用并在 refresh 后遍历存在数据竞争——每次调用重新获取。

<a id="5"></a>
## 5. 行为详解

| 主题 | 行为 |
|---|---|
| 采集与析构顺序 | `~CameraBase()` 调 `stop()`；派生类析构（如 `RgbCamera`）先调 `stop()`，基类析构再调一次（幂等，`is_running()` 已 false 直接 return） |
| `m_frame_interval` 未设置 | 若派生类未写入（如 `init` 前直接 `start`），该字段未初始化值参与 `sleep_for`。基类不校验；`init` 成功是 `start` 的前置条件，实际由 `m_is_initialized` 把关 |
| 采集失败重试 | 10ms 后重试，永不因连续失败退出循环（调用方 `stop()` 是唯一退出路径） |
| 预览 | 由 `on_preview()` 虚钩子负责（见 §4.6）；默认实现按 ESC 键关闭当前预览窗并复位 `show` 标志，不退出采集 |
| 预览扩展 | 派生类覆写 `on_preview()` 可换显示内容（如 `RealSenseCamera` 的四面板），`cap_ture_loop` 无需改动；不覆写则行为与改造前逐字一致 |
| 枚举结果稳定性 | 缓存后同一进程内（不传 `refresh`）返回同一列表；热插拔设备需 `refresh=true` |
| 平台差异 | Windows：MF 预筛 + DSHOW 优先；其他平台：`count_video_inputs_win_mf()` 恒 0 → 不收缩上界，候选只 `CAP_ANY` |
| 线程安全 | `m_color_mutex` 与 `m_depth_mutex` 分离；`set_show`/`is_show` 原子；`start`/`stop` 未加互斥（并发调用 `start` 可能提交两个循环任务，靠 `is_running()` 检查但非原子判改） |

> ⚠️ `start()` 的"已在运行"检查与 `m_running = true` 之间没有锁。两个线程同时 `start()` 可能都通过检查并提交两个采集循环，各自 `read` 同一 `VideoCapture`。单对象请只从一处控制启停。

<a id="6"></a>
## 6. 完整示例

> ⚠️ 以下示例为源码推导，未在本环境运行验证；编译与运行结果以实际工程为准。

```cpp
#include "CV/camera/rgb_camera.h"     // 含 camera_base.h
#include "thread/pool.hpp"
#include <cstdio>

int main() {
    thread::get_pool().initialize(4);              // ① 采集依赖线程池

    const auto& indices = CV::enumerate_cameras(); // ② 枚举（首次调用慢，之后走缓存）
    std::printf("找到 %zu 个相机\n", indices.size());
    for (int i : indices) std::printf("  index=%d\n", i);

    if (indices.empty()) return 0;

    CV::RgbCamera cam;
    if (!cam.init(indices[0], 30, false)) {        // ③ 打开（内部走 camera_backend 工具）
        std::puts("初始化失败"); return 1;
    }
    if (!cam.start()) { std::puts("启动失败"); return 1; }   // ④ 提交采集循环

    cv::Mat frame;
    for (int n = 0; n < 100 && !cam.get_color_image(frame); ++n)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));   // ⑤ 等首帧
    if (!frame.empty())
        std::printf("首帧 %dx%d ch=%d\n", frame.cols, frame.rows, frame.channels());

    cam.stop();                                     // ⑥ 等待循环退出后才可安全析构
    return 0;
}
```

### 6.1 强制重扫设备

```cpp
#include "CV/camera/camera_base.h"

// 设备热插拔后刷新
const auto& fresh = CV::enumerate_cameras(16, /*refresh=*/true);
// 需要长期保存请拷贝，不要持有引用
std::vector<int> snapshot = fresh;
```

<a id="7"></a>
## 7. 常见问题

**`start()` 返回 true 但 `get_color_image` 一直 false？**
首帧尚未到达（循环刚提交）或设备持续读帧失败（内部每 10ms 重试）。看是否有 `<CameraBase> 采集线程启动` 日志；若持续失败则没有 `_err` 输出，需要检查派生类实现。

**能否多线程分别 start/stop？**
不建议。§5 已说明 `start` 的判改非原子。

**`enumerate_cameras` 为什么第一次很慢？**
逐个索引真实打开设备。已做的优化：MF 预筛收缩上界、DSHOW 优先、单索引 3s 超时保险。若某索引设备被其他程序独占，会看到超时告警并跳过。

**预筛会不会漏掉设备？**
可能（MF 与 DSHOW 枚举口径差异）。`k_use_fast_probe = false` 可关闭预筛，回到按 `max_probe` 全量探测；`n + 1` 的余量已考虑常见差异。

**`stop()` 会阻塞多久？**
通常不超过一帧间隔（当前帧处理完 + 休眠到点）。派生类的 `cap_ture_frame` 若内部阻塞（如设备驱动卡死），`stop()` 最多等待 `k_stop_timeout_ms`（默认 5000ms），随后打 `[ERR]` 取证；此时采集线程仍在访问 `this`，必须保持对象存活并由进程退出结束，绝不可析构或 detach（UAF）。

**想换成四面板 / 多窗口预览，要改 `cap_ture_loop` 吗？**
不用。覆写 protected virtual 的 `on_preview()` 即可，采集循环、缓存交换与帧率控制都不动。记得保留 `m_show_flag` 判断与 ESC 关窗语义，读缓存自行加锁（见 §4.6）。

**`CameraIntrinsics` 和 engine 里的同构结构是什么关系？**
`include/engine/core/depth_backproject.h` 有 `engine::core::camera_intrinsics`，与本头的 `CV::CameraIntrinsics` 字段顺序、类型、默认值与 `valid()` 语义逐字一致。二者由 engine 侧适配头 `include/engine/core/depth_backproject_cv.h` 的**具名转换函数** `to_engine_intrinsics` / `to_cv_intrinsics` 互转（逐字段拷贝，双向都有），engine 不依赖 CV（整个头包在 `__has_include` 守卫内）。改一侧必须同步另一侧。

> 💡 名字不同是有意的：`CV::CameraIntrinsics` 是新建类型（大驼峰），`engine::core::camera_intrinsics` 是存量类型（蛇形，按存量容忍不改）。

> 💡 不是 `operator=`：非成员 `operator=` 在 C++ 中非法（[over.ass]/1，MSVC C2801 / GCC 同样拒绝）。方案原稿写的是双向 `operator=`，T7 实测后改为具名函数，调用方写法 `dst = to_engine_intrinsics(src)`。详见 [depth_backproject_cv.md](../../engine/core/depth_backproject_cv.md) §2.3。

**`depth_unit()` 怎么用？**
先查单位再解释像素值：`disparity` 时无效哨兵是 `-1000.0f`（有效判据 `> -999.f`），`meters` 时无效哨兵是 `0.0f`（有效判据 `z > 0`）。不要硬编码哨兵，否则换相机后单位错配。

> ⚠️ 双目自本轮起默认内置 HBVCAM 名义标定，**默认返回 `meters`**；`set_calibration` 传全 0 才退回 `disparity`。RealSense 恒返回 `meters`。旧代码里按 `> -999.f` 过滤深度的写法在默认配置下会把 `0.0f` 无效像素当有效值统计。详见 [stereo_camera.md](./stereo_camera.md) §3.3 与 [realsense_camera.md](./realsense_camera.md) §3.1。

**`on_preview()` 覆写时最容易踩什么坑？**
两件事：① 读缓存必须自行加锁（默认实现刻意不加锁，是既有行为；四面板读到半帧就是这么来的）；② 单通道 Mat 不能直接 `copyTo` 进 `CV_8UC3` 画布，必须先 `cvtColor(..., COLOR_GRAY2BGR)`。RealSense 的红外是 `CV_8UC1`，踩了这个坑的症状是 OpenCV `(-215) channels() == CV_MAT_CN(dtype)` 异常被 catch 吞掉、`imshow` 永不执行、预览窗连关都关不掉——这是 T3 修过的真实 bug，见 [realsense_camera.md](./realsense_camera.md) §5.5。
