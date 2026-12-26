# realsense_camera 模块手册

> 模块文件：`include/CV/camera/realsense_camera.h` + `src/CV/camera/realsense_camera.cpp`（实装）/ `src/CV/camera/realsense_camera_stub.cpp`（降级，二者互斥编入）
> 职责：`RealSenseCamera` —— Intel RealSense 深度相机。用 `rs2::pipeline` 拉取彩色 + 深度 + 左红外 + 右红外四路硬件同步流，深度直出公制米（`CV_32FC1`，无效像素 `0.0f`）；对外 API 形状对齐 `StereoCamera`。
> 交叉链接：[camera_base.md](./camera_base.md)（`CameraIntrinsics` / `DepthUnit` / `on_preview` 钩子）、[stereo_camera.md](./stereo_camera.md)（同族相机，深度口径对照）、[rgb_camera.md](./rgb_camera.md)、[depth_colormap.md](./depth_colormap.md)（库内深度伪彩的公共实现，本类预览为同口径的局部实现）、[../README.md](../README.md) §7（依赖与平台表）
> 验收测试：`tests/cv/test_cv_realsense_camera.cpp`（阶段一纯函数断言恒跑，阶段二枚举有界性与阶段日志断言，阶段三设备用例无设备时软跳过）、`tests/cv/camera/test_camera_base_loop.cpp`（采集线程异常不静默、异常路径清活跃标志、stop() 有界超时取证）

目录：
1. [模块定位](#1)
2. [引入方式与依赖](#2)
3. [类型定义](#3)
4. [API 参考](#4)
5. [行为详解](#5)
6. [完整示例](#6)
7. [常见问题](#7)
8. [待确认与真机验证结论](#8)
9. [2026-12-25 发送段卡死崩溃取证加固](#9)

<a id="1"></a>
## 1. 模块定位

| 项 | 说明 |
|---|---|
| 职责边界 | 打开 RealSense 设备、四路流同步取帧、把 Z16 深度换算成米。不做点云、不做双目标定、不做后处理滤镜参数结构（spatial/temporal/hole-filling 等一律走 `set_option` 字符串透传） |
| 与 `StereoCamera` 的差异 | 深度不是算出来的，是设备给的：无深度线程、无 SGBM、无 GPU 着色器、无内存池、无标定结构。深度单位恒为米，不存在"按标定退回视差"的分支 |
| 与 `RgbCamera` 的差异 | 多三件事：四路流协商、深度/红外缓存、四面板预览。采集循环与彩色缓存机制仍由 `CameraBase` 承担 |
| 关键设计 1 | 公有头零 SDK 泄漏。`rs2::` 类型全部藏在 `struct impl`（PIMPL）之后，消费方 include 本头不需要 librealsense 的 include 路径，也不需要 `MYLIB_HAS_REALSENSE` 宏 |
| 关键设计 2 | 深度单位单一事实源。`depth_unit()` 恒返 `DepthUnit::meters`，与所有写缓存路径一致；无效像素靠 SDK 原生 `Z16 == 0` 乘比例后天然得 `0.0f`，不需要额外分支 |
| 关键设计 3 | 四路必须齐全才算一帧有效。`cap_ture_frame` 缺任何一路即返回 `false` 并点名缺哪一路，不静默降级成"只有彩色" |
| 关键设计 4 | 索引口径不稳定、序列号稳定。`init(int)` 只是把索引翻译成序列号再转调序列号重载，内部一律按序列号定位设备 |
| 关键设计 5 | 无 SDK 时用 stub TU 顶替实装 TU（不是整目标 `return`）。类符号始终存在，消费方代码无需 `#if`，代价是所有方法返回 `false` |
| 关键设计 6 | 运行期故障日志去重。采集循环每帧重试，同一故障只报一次，恢复后复位（`frame_error_logged_` / `preview_error_logged_`） |

命名口径：本类的成员带尾下划线（`m_impl_`、`m_ir_mutex_`），与同目录 `StereoCamera`（存量蛇形、无尾下划线）不同，属新建代码按规范执行。

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/camera/realsense_camera.h"    // 必须直接包含：CV/cv.h 不含本头
```

> ⚠️ `include/CV/cv.h` 的聚合树里没有 `camera/realsense_camera.h`（只有 `camera/rgb_camera.h`）。只用 `cv.h` 的代码看不到 `RealSenseCamera`。

```text
realsense_camera.h
├── #include "camera_base.h"        → 传递引入 camera_backend_utils.h、opencv2/opencv、
│                                      message/print.hpp、thread/pool.hpp、(Windows) MF 头
├── #include <memory>               unique_ptr<impl>
├── #include <mutex>                本类自带的两把锁（m_state_mutex_ / m_ir_mutex_）；
│                                      彩色与深度缓存用基类的 m_color_mutex / m_depth_mutex
├── #include <string>              init 的序列号重载、窗口名
├── #include <vector>              enumerate_realsense_devices 返回类型
└── namespace CV 内前向声明 struct RealSenseCamera::impl
     （完整定义只在 .cpp 可见，公有头不出现任何 rs2:: 类型）

realsense_camera.cpp 额外引入（仅实装 TU）
├── <librealsense2/rs.hpp>         rs2::context / pipeline / align / frameset / device ...
├── <opencv2/imgproc.hpp>          resize / applyColorMap / putText / minMaxLoc
├── "message/print.hpp"
└── <algorithm> <chrono> <sstream> <string> <utility> <vector>

realsense_camera_stub.cpp（降级 TU，严禁 include 任何 librealsense 头）
├── "CV/camera/realsense_camera.h"
├── <atomic>                       一次性提示开关
└── "message/print.hpp"
```

链接：`mylib_CV` 静态库。`src/CV/CMakeLists.txt` 用 `find_package(realsense2 CONFIG QUIET)` 探测：

| 探测结果 | 编入的 TU | 附加动作 |
|---|---|---|
| 找到 SDK | `camera/realsense_camera.cpp` | `target_link_libraries(mylib_CV PUBLIC realsense2::realsense2)` + `target_compile_definitions(... PUBLIC MYLIB_HAS_REALSENSE=1)` |
| 未找到 | `camera/realsense_camera_stub.cpp` | 打印 `STATUS` 降级说明，不报错不中断配置 |

> ⚠️ 两个 TU 提供完全相同的符号，**互斥编入**。同时加入源列表会导致同名符号重复定义（LNK2001/LNK2005）。这条约定写在两个 TU 的文件头注释与 CMake 注释里，改动源列表时必须保持。

> 💡 `realsense2` 是 **SHARED** 库：`realsense2.dll` 需随 exe 部署。本仓库 vcpkg 的 AppLocal 部署已生效，产物目录通常已带上；自行分发时别漏。

<a id="3"></a>
## 3. 类型定义

### 3.1 输出格式约定

| 输出 | 类型 | 尺寸 | 值域与哨兵 |
|---|---|---|---|
| `get_color_image`（基类） | `CV_8UC3`（BGR） | 彩色分辨率（默认 640×480） | 无特殊约定，通道顺序与 OpenCV 一致，无需转换 |
| `get_depth_image` | `CV_32FC1`（米） | 对齐开启时 = 彩色分辨率；关闭时 = 深度流分辨率 | 无效像素 `0.0f`，有效判据 `z > 0`。无负值（不存在视差哨兵） |
| `get_left_ir_image` / `get_right_ir_image` | `CV_8UC1`（Y8） | 红外流分辨率（默认 640×480） | 无特殊约定，**不受对齐开关影响** |
| `depth_scale()` | `float` | — | `Z16 原始值 × depth_scale = 米`。未初始化返回 `0.0f`；实装校验 `> 0`，典型值 `0.001` |
| `get_depth_intrinsics()` | `CameraIntrinsics` | — | 随对齐开关切换口径（见 §4.8）；未初始化返回全 0，`valid()` 为 `false` |
| `get_color_intrinsics()` | `CameraIntrinsics` | — | 彩色流内参；未初始化返回全 0 |

> ⚠️ 三张图尺寸可能不一致。对齐开启时深度图被 SDK 重投影到彩色相机坐标系（尺寸 = 彩色分辨率），而红外两路**无法对齐到彩色**（SDK 只支持 depth↔color），始终保持红外分辨率。默认参数下四路同为 640×480 所以看起来一致，但消费方不得把"默认一致"当契约——换分辨率或换设备后就可能不同。

### 3.2 `struct CameraIntrinsics`

定义在 `include/CV/camera/camera_base.h` 的 `namespace CV` 内（不在本头），`StereoCamera` 与 `RealSenseCamera` 共用。字段表、`valid()` 语义与 engine 侧同构类型的关系见 [camera_base.md](./camera_base.md) §3.4。

本模块只负责把 SDK 的 `rs2_intrinsics` 搬进来：

| SDK 字段 | 本库字段 | 备注 |
|---|---|---|
| `fx` / `fy` | `fx` / `fy` | 同名同义 |
| `ppx` / `ppy` | `cx` / `cy` | 主点在 SDK 叫 `ppx/ppy`，本库统一叫 `cx/cy` |
| `width` / `height` | `width` / `height` | 该流的分辨率 |

搬运函数 `to_intrinsics()` 是 `.cpp` 匿名命名空间内的私有辅助，**逐字段赋值不用 `memcpy`**：字段顺序变动时会编译失败而不是静默错值。

### 3.3 `enum class DepthUnit`

定义在 `include/CV/camera/camera_base.h`。本类的 `depth_unit()` 恒返 `DepthUnit::meters`，没有视差路径。

> 💡 `CameraBase` 只有 `DepthUnit` **枚举类型**，没有同名虚函数。因此 `RealSenseCamera::depth_unit()` 与 `StereoCamera::depth_unit()` 都是各自的普通成员函数，**不加 `override`**。消费方按具体类型调用，不要试图通过 `CameraBase*` 取单位。

### 3.4 PIMPL 与 `impl` 内部状态

公有头只前向声明 `struct impl` 并持有 `std::unique_ptr<impl> m_impl_`。`impl` 的字段全部在 `.cpp`：

| 字段 | 类型 | 用途 |
|---|---|---|
| `context_` | `rs2::context` | 设备枚举与查询 |
| `pipeline_` | `rs2::pipeline` | 采集管线（`init` 时 start，析构前 stop） |
| `aligner_` | `rs2::align` | 深度对齐到彩色（构造时固定 `RS2_STREAM_COLOR`） |
| `device_` | `rs2::device` | 本次打开的物理设备（选项透传用） |
| `started_` | `bool` | pipeline 是否已 start |
| `align_enabled_` | `bool` | 对齐开关，默认 `true` |
| `depth_scale_` | `float` | Z16 到米的乘数 |
| `depth_intrinsics_` | `CameraIntrinsics` | 深度流原始内参（未对齐口径） |
| `aligned_depth_intrinsics_` | `CameraIntrinsics` | 对齐后深度内参（等于彩色内参） |
| `color_intrinsics_` | `CameraIntrinsics` | 彩色流内参 |
| `serial_` / `device_name_` | `std::string` | 序列号与型号名（日志用） |
| `frame_error_logged_` | `bool` | 等帧/对齐/缺流故障是否已报过 |
| `preview_error_logged_` | `bool` | 预览异常是否已报过 |

类的私有成员（在公有头里）：

| 成员 | 类型 | 说明 |
|---|---|---|
| `m_impl_` | `std::unique_ptr<impl>` | 实装句柄，降级构建恒为空 |
| `m_state_mutex_` | `mutable std::mutex` | 保护内参 / 深度比例 / 对齐开关 / 两个日志去重标志 |
| `m_ir_mutex_` | `std::mutex` | 保护两路红外缓存 |
| `m_ir_left_image_` / `m_ir_right_image_` | `cv::Mat` | 红外缓存（`CV_8UC1`，`m_ir_mutex_` 保护） |

> 💡 红外缓存是本类自带的成员，不是基类的。`CameraBase` 只有 `m_color_image` / `m_depth_image` 两个缓存位，`cap_ture_loop` 只 swap 这两个，所以红外必须自己管锁。

### 3.5 内部常量（实现约定，非公开 API）

`.cpp` 匿名命名空间里的 `constexpr`，改动等于改对外承诺的默认值：

| 常量 | 值 | 含义 |
|---|---|---|
| `k_stream_width` / `k_stream_height` | `640` / `480` | 四路流的请求分辨率 |
| `k_default_fps` | `30` | `fps <= 0` 时的实际请求帧率 |
| `k_wait_timeout_ms` | `5000` | `wait_for_frames` 超时（毫秒） |
| `k_enum_timeout_ms` | `4000` | `enumerate_realsense_devices()` 独立工作线程枚举超时（毫秒，可调 3000–5000） |
| `k_panel_width` / `k_panel_height` | `320` / `240` | 预览单格尺寸 |
| `k_canvas_width` / `k_canvas_height` | `640` / `480` | 四面板画布（2×2） |
| `k_label_margin_x` / `k_label_margin_y` | `8` / `18` | 面板标签边距 |

<a id="4"></a>
## 4. API 参考

### 4.1 `RealSenseCamera()`

构造。内部 `try` 创建 `impl`（`rs2::context` 构造本身就可能因驱动缺失或 SDK 版本不匹配抛 `rs2::error`）。

| 情形 | 结果 |
|---|---|
| 创建成功 | `m_impl_` 非空，可继续 `init` |
| 抛 `rs2::error` / `std::exception` | 打一条 `_err` 日志，`m_impl_.reset()`，后续 `init` 返回 `false` 并提示"SDK 句柄不可用" |

> 💡 构造刻意不抛：让"构造一个相机对象"变成可能终止进程的操作，调用方也无从降级。

### 4.2 `~RealSenseCamera() override`

顺序固定三步，不可调换：

| 步 | 动作 | 理由 |
|---|---|---|
| 1 | `stop()`（基类） | 停采集循环并等待它真正退出（轮询 `m_loop_active`） |
| 2 | `m_impl_->started_` 为真时 `pipeline_.stop()` | 包 `try/catch(const rs2::error&)`，失败只打 `_war` 并继续释放（析构路径不允许抛） |
| 3 | `m_impl_.reset()` | 释放 SDK 对象 |

先停线程再停 pipeline 的理由：若先析构 pipeline，仍在 `wait_for_frames` 里的采集线程会访问已析构对象（UAF，直接崩进程）。

> ⚠️ 析构最长可阻塞约 5 秒（理论上限）：`stop()` 等采集循环退出，而循环可能正卡在 `wait_for_frames(5000)` 里。真机实测三组析构耗时为 0.22–0.31 s，未触及该上限，见 §8 第 7 项。
>
> ⚠️ 若 `stop()` 达到 `CV::k_stop_timeout_ms` 上限并打 `[ERR]`，采集线程仍可能访问 this，严禁 detach 或析构本对象；调用方须保持对象存活并由进程退出结束（详见 [camera_base.md](./camera_base.md) §4.2）。

### 4.3 `bool init(int device_id, int fps = 30, bool show = false) override`

基类纯虚 `CameraBase::init` 的覆写。索引口径 = `enumerate_realsense_devices()` 的返回顺序。

| 参数 | 说明 |
|---|---|
| `device_id` | 设备索引（`>= 0`）。越界、负值、或该索引的设备不提供序列号时返回 `false` |
| `fps` | 请求帧率。`<= 0` 按 30 处理，同时决定帧间隔 `1000 / fps` |
| `show` | 传给基类采集循环，预览窗标题 `RealSense Camera <serial>` |

实现是"翻译索引 → 序列号 → 转调 §4.4"，因此四路流协商、内参采集等全部逻辑只存在于序列号重载里。本重载自己的失败出口：

| 位置 | 级别 | 原因 |
|---|---|---|
| 入口 | err | 已初始化（`m_is_initialized`） |
| 入口 | err | `device_id < 0` |
| 枚举后 | err | 未发现任何 RealSense 设备 |
| 枚举后 | err | `device_id` 越界（日志带当前枚举到的台数） |
| 枚举后 | err | 该索引设备不提供序列号（提示改用其他索引或序列号重载） |

成功时先打一条 `_inf` 把索引翻译出的序列号留痕，再进入序列号重载。

### 4.4 `bool init(const std::string& serial, int fps = 30, bool show = false)`

真正干活的重载。流程见 §5.1。返回 `false` 的全部出口：

| 阶段 | 级别 | 原因 |
|---|---|---|
| 入口 | err | 已初始化 / `m_impl_` 为空 / 序列号为空 |
| 定位设备 | err | 未找到该序列号的设备（可能已拔出） |
| 逐路核对 | err | 某一路流不支持 `640×480@fps <format>`，日志点名流并列出该流实际可用配置（最多 6 条） |
| 组合预判 | err | `config.can_resolve` 为假：四路组合无法同时解析（USB 带宽或设备能力） |
| 生效复核 | err | 某一路的实际生效配置与请求不符（格式/宽高/帧率），日志给出实际值；先 `pipeline_.stop()` 再返回 |
| 深度比例 | err | `get_depth_scale()` 返回 `<= 0`；先 `pipeline_.stop()` 再返回 |
| 异常 | err | `catch (rs2::error / std::exception / ...)`，若已 start 则回滚 `pipeline_.stop()` |

成功时副作用：`m_frame_interval`、`m_show_flag`、`m_window_name`、`m_is_initialized = true` 落位，并打一条汇总 `_inf`（型号、序列号、深度比例、对齐开关、四路分辨率与帧率）。

> 💡 `fps` 会被同时用于三处：请求帧率、`active_profile_has` 的复核阈值、`m_frame_interval` 的计算。设备把 30 降到 15 也算"协商结果不符"，不会静默接受。

### 4.5 `bool get_depth_image(cv::Mat& output) override`

| 步骤 | 行为 |
|---|---|
| 1 | 锁 `m_depth_mutex`（基类成员） |
| 2 | `m_depth_image.empty()` → 返回 `false`，`output` 不被修改 |
| 3 | `output = m_depth_image.clone()`，返回 `true` |

输出 `CV_32FC1` 米，无效像素 `0.0f`。缓存由采集循环 swap 换入（基类负责加锁），未 `start()` 时缓存为空。

> 💡 与 `StereoCamera::get_depth_image` 的语义差：双目在标定无效时可能返视差（哨兵 `-1000.0f`），本类**恒返米**。同一段消费代码用 `z > 0` 判据对两种相机都成立。

### 4.6 `bool get_left_ir_image(cv::Mat& output)` / `bool get_right_ir_image(cv::Mat& output)`

| 步骤 | 行为 |
|---|---|
| 1 | 锁 `m_ir_mutex_` |
| 2 | 对应缓存 `empty()` → 返回 `false`，`output` 不被修改 |
| 3 | `output = 缓存.clone()`，返回 `true` |

输出 `CV_8UC1`（SDK 的 `RS2_FORMAT_Y8`）。对应 `RS2_STREAM_INFRARED` 的 `index = 1`（左）/ `2`（右）——RealSense D400 系列本身就是主动红外双目相机（左右成像器 + 可选投影器 + D4 视觉处理器算视差），所以这两路接口与 `StereoCamera` 的左/右目对应。

两个 getter 分别取锁，因此不保证跨调用同帧；红外与彩色/深度之间也不保证同帧（基类 `cap_ture_loop` 是先后两次独立 swap）。要求严格同帧时不适用。

### 4.7 `float depth_scale() const`

`Z16 原始值 × 本值 = 米`，来自深度传感器（`device.first<rs2::depth_sensor>().get_depth_scale()`）。

| 状态 | 返回 |
|---|---|
| 已初始化 | `init` 阶段采集到的比例（校验过 `> 0`） |
| 未初始化 / 降级构建 | `0.0f` |

> 💡 降级构建返回 `0.0f` 而非 `1.0f` 是刻意的：拿它去乘原始深度得到全 0，明显是"没数据"；`1.0f` 会让错误看起来像合法值。

### 4.8 `CameraIntrinsics get_depth_intrinsics() const`

| `align_to_color()` | 返回 | 尺寸 |
|---|---|---|
| `true`（默认） | `aligned_depth_intrinsics_`，即彩色内参 | 彩色分辨率 |
| `false` | `depth_intrinsics_`，深度流原始内参 | 深度流分辨率 |

未初始化时返回全 0（`valid()` 为 `false`）。

> ⚠️ 开关切换后本函数**立即**反映新口径，但已缓存的深度图要等下一帧才换成新尺寸——存在一个"内参已切换、图还是旧尺寸"的短暂窗口。反投影前建议重新取一次深度图，或自行按 `depth.size()` 判断。

### 4.9 `CameraIntrinsics get_color_intrinsics() const`

彩色流内参（`profile.get_stream(RS2_STREAM_COLOR)` 的 `rs2_intrinsics` 搬运）。未初始化返回全 0。

### 4.10 `void set_align_to_color(bool enable)` / `bool align_to_color() const`

| 方法 | 行为 |
|---|---|
| `set_align_to_color` | 锁 `m_state_mutex_`；`m_impl_` 为空直接返回；值未变直接返回；否则改 `align_enabled_` 并打一条 `_inf`（"下一帧起生效"） |
| `align_to_color` | 锁 `m_state_mutex_`；未初始化时返回 `true`（与默认口径一致，降级构建同样返回 `true`） |

只切开关不重建管线：对齐是帧后处理，下一帧起生效。红外两路不受本开关影响。

### 4.11 `bool set_option(const std::string& name, float value)` / `bool get_option(const std::string& name, float& out) const`

SDK 选项透传，作为扩展接口保留（本轮不做滤镜参数结构体）。

| 环节 | 行为 |
|---|---|
| 前置 | `m_impl_` 为空或 `!started_` → `set_option` 打 `_war` 返回 `false`；`get_option` 直接返回 `false` |
| 名字解析 | `rs2_option_from_string(name)`；返回 `RS2_OPTION_COUNT` 表示未知名字（不抛异常），打 `_war` 返回 `false` |
| 设置 | 遍历 `device_.query_sensors()`，跳过 `!supports(option)` 与 `is_option_read_only(option)`，第一个可写的传感器 `set_option` 后返回 `true` |
| 读取 | 遍历传感器，第一个 `supports(option)` 的 `get_option` 写入 `out` 后返回 `true`（`out` 仅在成功时写入） |
| 兜底 | 无传感器支持时打 `_war` 返回 `false`；`rs2::error` 时打 `_err` 返回 `false` |

选项名**区分大小写**，例如 `Emitter Enabled`、`Laser Power`、`Enable Auto Exposure`。

> 💡 一个选项可能挂在多个传感器上（深度传感器与 RGB 传感器各有自己的曝光）。逐传感器尝试的语义是"第一个支持且可写的接受设置即成功"，不保证是用户想改的那一个传感器；需要精确定位时只能用 SDK 原生接口。

### 4.12 `DepthUnit depth_unit() const`

恒返 `DepthUnit::meters`，无锁、无分支。不加 `override`（基类无同名虚函数，见 §3.3）。

### 4.13 受保护与私有成员函数

| 签名 | 职责 |
|---|---|
| `bool cap_ture_frame(cv::Mat& color, cv::Mat& depth) override` | 等同步帧集 → 可选对齐 → 拆四路 → 转 `cv::Mat` → 写缓存。见 §5.4 |
| `void on_preview() override` | 2×2 四面板（RGB / 深度伪彩 / IR1 / IR2）。见 §5.5 |

### 4.14 自由函数 `std::vector<std::string> enumerate_realsense_devices()`

| 项 | 说明 |
|---|---|
| 返回 | 设备序列号列表；**返回顺序即 `init(int device_id)` 的索引口径** |
| 不支持序列号的设备 | 以空串占位（跳过会让索引塌缩，调用方传的 `device_id` 与实际设备错位） |
| 缓存 | 不缓存。每次调用重新查询，便于热插拔后立刻看到新设备 |
| 超时保险 | 独立 detach 工作线程持有自己的 `rs2::context`，主线程按 `k_enum_timeout_ms=4000ms` 有界等待（参照 `camera_base.h` 的 `k_probe_timeout_ms` / `probe_index_with_timeout`）；工作线程与主线程无共享栈对象，禁止 `std::async` |
| 阶段日志 | 进入 `[stage] 枚举设备进入`、完成 `[stage] 枚举设备完成: N 台`、超时 `[ERR] 枚举设备超时` |
| 无设备 | 返回空列表 |
| 超时 | `[ERR]` 含上限值、实测耗时与 USB3/驱动/其他进程占用提示，返回空列表让调用方 failfast；主流程绝不继续构造第二个 `rs2::context` |
| SDK 报错 | 打一条 `_war`，返回空列表（按"无设备"处理） |
| 降级构建 | 恒返回空列表，**不打日志**（调用方通常在探测阶段就调用，打日志会与构造/init 的降级提示重复） |

> ⚠️ 索引口径不稳定：枚举顺序会随 USB 口、上下电顺序、重插而改变，序列号在设备生命周期内恒定。交互式选择用索引重载，长期运行的产线代码一律用序列号重载。

<a id="5"></a>
## 5. 行为详解

### 5.1 `init` 全流程

按源码顺序，共 11 个阶段。

阶段 1，入口检查：已初始化 / `m_impl_` 为空 / 序列号为空（三者各自返回 `false`）。

阶段 2，帧率归一：

```cpp
const int request_fps = (fps > 0 ? fps : k_default_fps);   // k_default_fps = 30
```

阶段 3，按序列号定位设备：遍历 `m_impl_->context_.query_devices()`，跳过不支持 `RS2_CAMERA_INFO_SERIAL_NUMBER` 的设备，命中即记下。

阶段 4，逐路核对设备是否真的支持所请求的配置。对 `k_requests` 的四个元素逐个调 `device_supports_profile`：

```cpp
constexpr stream_request k_requests[] = {
    {"彩色",   RS2_STREAM_COLOR,    -1, RS2_FORMAT_BGR8},
    {"深度",   RS2_STREAM_DEPTH,    -1, RS2_FORMAT_Z16},
    {"左红外", RS2_STREAM_INFRARED,  1, RS2_FORMAT_Y8},
    {"右红外", RS2_STREAM_INFRARED,  2, RS2_FORMAT_Y8},
};
```

`device_supports_profile` 的匹配条件是**五项全等**：流类型、流索引（`index >= 0` 时）、像素格式、帧率、宽高。任一不中即返回 `false`。

为什么在 `pipeline.start` 之前逐路核对：`start` 失败只抛一条笼统的 SDK 错误，拿不到"到底是哪一路协商不上"。逐路核对能把失败流名与该流实际可用的配置（`collect_stream_support`，去重后最多 6 条 `宽x高@帧率 格式`）一起报出来。这是方案 C6 的可诊断性要求。

阶段 5，组装四路流配置：

```cpp
rs2::config config;
config.enable_device(serial);
for (auto&& request : k_requests) {
    config.enable_stream(request.stream, request.index, k_stream_width, k_stream_height,
                         request.format, request_fps);
}
```

红外两路必须给 `index = 1/2`，否则拿到的是同一路红外。

阶段 6，组合可行性预判：

```cpp
if (!config.can_resolve(m_impl_->pipeline_)) { /* 报"四路组合无法解析"并返回 false */ }
```

单路各自可行不等于四路能同时开（USB 带宽、传感器共用同一条链路）。`can_resolve` 为 `false` 时 `start` 必然失败，提前报出来以便与"单路不支持"区分——这条日志基本等同于"带宽/设备能力不足"。

阶段 7，启动管线：`pipeline_.start(config)`，随后立刻置 `started = true` 与 `m_impl_->started_ = true`（catch 块据此决定要不要回滚 stop）。

阶段 8，复核生效配置：对四路逐个调 `active_profile_has`，按 `profile.get_streams()` 的实际流列表核流类型/索引/格式/宽高/**帧率**。不符则打 `_err`（带实际值）后 `pipeline_.stop()` + `started_ = false` + 返回 `false`。

> 💡 预检通过而复核不通过，说明设备在组合协商时把某一路降档了。必须报出来而不是当成"少一路也能跑"。

阶段 9，采集深度比例：

```cpp
const rs2::depth_sensor depth_sensor = device.first<rs2::depth_sensor>();
m_impl_->depth_scale_ = depth_sensor.get_depth_scale();
if (m_impl_->depth_scale_ <= 0.0f) { /* 停管线并返回 false */ }
```

拿不到比例就无法把 Z16 换算成米，此时必须失败而不是返回一张全 0 的"深度图"让调用方以为拍到了空白场景。

阶段 10，采集内参：

```cpp
const auto color_profile = profile.get_stream(RS2_STREAM_COLOR).as<rs2::video_stream_profile>();
const auto depth_profile = profile.get_stream(RS2_STREAM_DEPTH).as<rs2::video_stream_profile>();
m_impl_->color_intrinsics_ = to_intrinsics(color_profile);
m_impl_->depth_intrinsics_ = to_intrinsics(depth_profile);
m_impl_->aligned_depth_intrinsics_ = m_impl_->color_intrinsics_;
```

最后一行依据的是 SDK 文档口径（对齐后深度帧被重投影到彩色相机坐标系，内参即彩色内参），**已于 2026-12-05 真机实测核对**（`align` 开时深度内参 == 彩色内参，fx 603.406 / fy 603.418 / cx 328.139 / cy 234.229 @640×480），见 §8 第 4 项。

阶段 11，基类状态落位：

```cpp
m_frame_interval = std::chrono::milliseconds(1000 / request_fps);
m_show_flag = show;
m_window_name = "RealSense Camera " + serial;   // 带序列号，多设备窗口不互相覆盖
m_is_initialized = true;
```

`1000 / fps` 是整数除法：`fps = 30` 得 33ms，`fps = 60` 得 16ms（16.67ms 被截断）。

整个阶段 3–10 包在 `try { } catch` 内，依次覆盖 `rs2::error` / `std::exception` / `...`；catch 里若 `started` 为真则再补一次 `pipeline_.stop()`（失败只打 `_war`），最后统一 `return false`。

### 5.2 四路流协商的三个层次

| 层次 | 判据 | 失败含义 | 日志特征 |
|---|---|---|---|
| 单路支持 | `device_supports_profile`（五项全等） | 该流在这台设备上就没有这个配置 | "流协商失败：<流名> 流不支持 640x480@30 <format>（设备实际可用：…）" |
| 组合可行 | `config.can_resolve` | 各路单独可行但不能同时开（带宽/链路） | "四路流组合无法解析（… 可能超出 USB 带宽或设备能力）" |
| 生效复核 | `active_profile_has`（含帧率） | 设备在组合协商时降档了某一路 | "流协商结果不符：<流名> 请求 … 实际 …" |

三层依次收窄，任何一层不过都返回 `false`，不存在"少一路也能跑"的降级路径。

### 5.3 对齐机制

| 项 | 行为 |
|---|---|
| 实现 | `impl::aligner_` 构造时固定 `rs2::align(RS2_STREAM_COLOR)`，即把深度重投影到彩色相机坐标系 |
| 开关粒度 | 每帧在 `cap_ture_frame` 开头取一次 `align_enabled_` 快照（锁内只读一个布尔），不在整个对齐过程中持锁 |
| 生效时机 | 下一帧起。帧中途翻转开关时本帧仍按旧口径处理 |
| 尺寸联动 | 开启时深度图尺寸 = 彩色分辨率；关闭时 = 深度流分辨率 |
| 内参联动 | `get_depth_intrinsics()` 立即反映新口径（见 §4.8） |
| 红外 | **不受影响**。SDK 只支持 depth↔color 对齐，IR 与 RGB 是不同光轴的成像器，物理上无法对齐 |
| 开销 | 每帧一次 SDK 后处理（数十毫秒量级），持锁范围刻意不含它，否则 `set_align_to_color` 与内参查询会被阻塞 |

> ⚠️ 深度图与彩色图在对齐开启时是逐像素配准的，可直接同坐标取用；红外两路**不是**——它们的坐标系与彩色不同，也不能靠对齐开关改变。三图叠加时必须自行做几何映射。

### 5.4 采集与缓存（`cap_ture_frame`）

| 步 | 行为 |
|---|---|
| 1 | `!m_impl_ \|\| !m_impl_->started_` → 返回 `false`（免锁读：两者只在 `init` 写入，`init` 在 `start()` 之前完成） |
| 2 | 锁 `m_state_mutex_` 取 `align_enabled_` 快照 |
| 3 | `pipeline_.wait_for_frames(k_wait_timeout_ms)`；`rs2::error` → 去重 `_war`（"取帧失败（后续同类故障不再重复打印）"）后返回 `false` |
| 4 | 对齐开启时 `aligner_.process(frames)` |
| 5 | 取四路：`get_color_frame()` / `get_depth_frame()` / `get_infrared_frame(1)` / `get_infrared_frame(2)`；任一为空 → 去重 `_war`（"帧集缺流（彩色 有/缺 深度 有/缺 左红外 有/缺 右红外 有/缺）"）后返回 `false` |
| 6 | 拆帧与四次转换（`copy_bgr8` / `copy_depth_meters` / `copy_y8` ×2）整体纳入 `try/catch(rs2::error / cv::Exception / std::exception / ...)`；空帧/格式/尺寸/对齐一致性校验失败走原有 `frame_error_logged_` 去重 `_war` 日志并返回 `false`，异常同样按该口径落可读文本（含阶段名），不外逃采集线程 |
| 7 | `color` / `depth` 用 `std::move` 交出（基类负责加锁 swap 进 `m_color_image` / `m_depth_image`）；两路红外锁 `m_ir_mutex_` 后 move 进本类缓存 |
| 8 | 复位 `frame_error_logged_`，返回 `true` |

三个转换函数的共同点：SDK 帧的**行跨度可能大于宽度**（`stride >= width`），因此都用带 stride 的 `cv::Mat` 视图包一层再 `copyTo` 产出连续内存。直接 `memcpy` 会在 `stride > width` 时把行尾填充字节混进下一行。

| 函数 | 输入 | 输出 | 校验 |
|---|---|---|---|
| `copy_y8` | `rs2::video_frame`（Y8） | `CV_8UC1` | 宽高非正、数据指针为空或 `stride < width` 时 `release()` |
| `copy_bgr8` | `rs2::video_frame`（BGR8） | `CV_8UC3` | 宽高非正、数据指针为空或 `int64` 计算下 `stride < width * 3` 时 `release()`（防整数溢出） |
| `copy_depth_meters` | `rs2::depth_frame`（Z16） | `CV_32FC1` 米 | 宽高非正、数据指针为空、`depth_scale <= 0` 或 `int64` 计算下 `stride < width * 2` 时 `release()`；`convertTo(..., CV_32FC1, depth_scale)` |

深度换算不需要额外分支：SDK 原生 `Z16 == 0` 是无效像素，乘任何比例仍是 `0.0f`，正好是本库约定的米制哨兵。

### 5.5 预览四面板（`on_preview` 覆写）

`CameraBase` 新增的 protected virtual 钩子（见 [camera_base.md](./camera_base.md) §4.6），本类覆写为 2×2 四面板：

| 位置 | 内容 | 标签 |
|---|---|---|
| 左上 | 彩色（BGR） | `RGB` |
| 右上 | 深度伪彩（JET） | `DEPTH JET (m)` |
| 左下 | 左红外（Y8→BGR） | `IR1` |
| 右下 | 右红外（Y8→BGR） | `IR2` |

流程：

| 步 | 行为 |
|---|---|
| 1 | `!m_show_flag` → 直接返回 |
| 2 | 三把锁分别浅拷贝：`m_color_mutex` → `color`、`m_depth_mutex` → `depth`、`m_ir_mutex_` → 两路红外。锁内只做浅拷贝（`cv::Mat` 引用计数保证拼图期间数据存活） |
| 3 | 四图全空 → 返回 |
| 4 | 建 640×480 黑画布，四次 `blit_panel`，然后 `imshow` + `waitKey(1)` |
| 5 | `waitKey(1) == 27` → `destroyWindow` + `set_show(false)`（只关窗，不退出采集循环，语义与基类默认实现一致） |
| 6 | 成功即复位 `preview_error_logged_` |
| 7 | `catch (const cv::Exception&)` → 去重 `_war`（"预览失败（后续同类故障不再重复打印）"），异常不外逃 |

`blit_panel` 做三件事，其中第一条是 T3 修过的真实 bug：

| 动作 | 说明 |
|---|---|
| 通道归一 | `source.channels() == 1` 时先 `cvtColor(..., COLOR_GRAY2BGR)`。画布是 `CV_8UC3`，单通道 Mat 直接 `copyTo` 进三通道 ROI 会抛 OpenCV `(-215) channels() == CV_MAT_CN(dtype)` 断言，异常被 `on_preview` 的 catch 吞掉后 `imshow` 永不执行——预览窗连关都关不掉 |
| 拉伸 | `resize` 到 320×240（`INTER_AREA`）。三图源分辨率可能不同，一律 resize 到固定格位，宽高比差异由拉伸吸收（预览只求四路都能看到，不做信箱式留边） |
| 标签 | `putText` 写**英文**标签。Hershey 字体不含中文字形，写中文只会出方块 |

深度伪彩（`.cpp` 匿名命名空间内的 `depth_to_pseudo_color`）：

| 步 | 行为 |
|---|---|
| 1 | 空图或类型不是 `CV_32FC1` → 返回空 `Mat`（面板保持黑格） |
| 2 | 有效掩码 `depth > 0`；`countNonZero == 0` → 返回纯黑面板（避免归一化除零） |
| 3 | `minMaxLoc(depth, ..., valid_mask)` 只在有效像素上求量程 |
| 4 | 全帧同深度时 `range` 兜成 `1.0` 避免除零（整幅取中间色） |
| 5 | `convertTo(CV_8U, 255/range, -min*255/range)` 归一化 → `applyColorMap(COLORMAP_JET)` → 无效像素 `setTo(黑)` |

> 💡 无效像素不参与归一化是刻意的：近处大片空洞（`0.0f`）若参与 min-max，会把整幅图的动态范围压到 0 附近，有效区域全挤成同一色。这条"只在有效像素上求量程"的做法在库内已另有 `include/CV/camera/depth_colormap.h`（百分位裁剪 + 固定量程钳制，见 [depth_colormap.md](./depth_colormap.md)）承担，本类的预览仍用自带的局部实现，两者口径一致但实现独立。

### 5.6 析构与阻塞

```text
~RealSenseCamera()
  ├── stop()                       基类：置 m_running=false，轮询 m_loop_active 直到循环退出
  ├── pipeline_.stop()             started_ 为真时，包 try/catch(const rs2::error&)
  └── m_impl_.reset()              释放 SDK 对象（context / pipeline / align / device）
```

`stop()` 的等待时长上界约一帧间隔，但采集循环可能正卡在 `wait_for_frames(5000)` 里，因此**析构最长可阻塞约 `CV::k_stop_timeout_ms`（默认 5000ms）**。这是刻意取舍：宁可等 5 秒，也不让采集线程在 pipeline 析构后继续访问它。超时后 `stop()` 打 `[ERR]` 并保留 `m_capture_token_` 与 `m_loop_active`，不 detach 采集线程，也不得析构本对象（否则 UAF），应由进程退出结束。

<a id="6"></a>
## 6. 完整示例

以下示例含全部所需 `#include`，可直接编译（需工程已配置 OpenCV、初始化线程池，且 RealSense SDK 已编入或接受降级）。运行结果依赖真实设备，未在本环境运行验证。

```cpp
#include "CV/camera/realsense_camera.h"
#include "thread/pool.hpp"
#include "message/print.hpp"
#include <opencv2/highgui.hpp>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

int main() {
    thread::get_pool().init(4);          // ① 采集循环依赖线程池

    // ② 枚举设备：返回顺序就是 init(int) 的索引口径
    const std::vector<std::string> serials = CV::enumerate_realsense_devices();
    print(MES::_inf, "枚举到 {} 台 RealSense 设备", serials.size());
    if (serials.empty()) {
        print(MES::_war, "无可用 RealSense 设备（或本构建未编入 SDK，此时本类全部方法返回 false）");
        thread::get_pool().shut_down();
        return 0;
    }

    CV::RealSenseCamera cam;
    // ③ 用序列号打开：索引会随 USB 口与上下电顺序变化，序列号不会
    if (!cam.init(serials.front(), 30, false)) {
        print(MES::_err, "RealSense 初始化失败（日志会点名失败流）");
        thread::get_pool().shut_down();
        return 1;
    }
    print(MES::_inf, "深度比例 {:.6f}，对齐彩色 {}", cam.depth_scale(),
          cam.align_to_color() ? "开" : "关");

    if (!cam.start()) {
        print(MES::_err, "采集循环启动失败");
        cam.stop();
        thread::get_pool().shut_down();
        return 1;
    }

    cv::Mat color, depth, ir_left, ir_right;
    for (int i = 0; i < 60; ++i) {
        const bool has_color = cam.get_color_image(color);
        const bool has_depth = cam.get_depth_image(depth);
        const bool has_ir = cam.get_left_ir_image(ir_left) && cam.get_right_ir_image(ir_right);

        if (has_depth && !depth.empty()) {
            // ④ 米制判据统一为 z > 0（无效像素 0.0f，不存在视差哨兵）
            double min_z = 0.0;
            double max_z = 0.0;
            cv::minMaxLoc(depth, &min_z, &max_z, nullptr, nullptr, depth > 0.0f);
            const double valid_ratio =
                100.0 * cv::countNonZero(depth > 0.0f) / static_cast<double>(depth.total());
            print(MES::_inf, "第 {} 帧：彩色 {:d} 红外 {:d} 深度 {}x{} z={:.2f}..{:.2f}m 有效 {:.1f}%",
                  i, has_color ? 1 : 0, has_ir ? 1 : 0, depth.cols, depth.rows,
                  min_z, max_z, valid_ratio);
        } else {
            print(MES::_inf, "第 {} 帧深度未就绪（采集线程异步产出）", i);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }

    // ⑤ 内参：对齐开启时深度内参等于彩色内参
    const CV::CameraIntrinsics kd = cam.get_depth_intrinsics();
    const CV::CameraIntrinsics kc = cam.get_color_intrinsics();
    print(MES::_inf, "深度内参 fx={:.2f} fy={:.2f} cx={:.2f} cy={:.2f} {}x{}",
          kd.fx, kd.fy, kd.cx, kd.cy, kd.width, kd.height);
    print(MES::_inf, "彩色内参 fx={:.2f} 尺寸 {}x{}", kc.fx, kc.width, kc.height);

    cam.stop();                          // ⑥ 显式停止，确保循环在预期时刻退出
    thread::get_pool().shut_down();
    return 0;
}
```

预期输出（有设备、D435 类设备、默认参数）：

```text
[INF] 枚举到 1 台 RealSense 设备
[INF] <RealSenseCamera> 初始化成功: Intel RealSense D435 序列号 123456789 深度比例 0.001000 对齐彩色 开 四路 640x480@30
[INF] 深度比例 0.001000，对齐彩色 开
[INF] 第 0 帧深度未就绪（采集线程异步产出）
[INF] 第 1 帧：彩色 1 红外 1 深度 640x480 z=0.31..4.85m 有效 92.3%
...
[INF] 深度内参 fx=615.20 fy=615.10 cx=321.55 cy=239.47 640x480
[INF] 彩色内参 fx=615.20 尺寸 640x480
```

无设备或降级构建时的预期输出：

```text
[WAR] <RealSenseCamera> 构造：RealSense SDK 未编译进本构建，本类所有方法返回 false（降级实装 realsense_camera_stub.cpp）
[INF] 枚举到 0 台 RealSense 设备
[WAR] 无可用 RealSense 设备（或本构建未编入 SDK，此时本类全部方法返回 false）
```

要点：

| 要点 | 说明 |
|---|---|
| 必须先初始化线程池 | `start()` 检查 `thread::get_pool().is_initialized()`，未初始化直接失败 |
| 用序列号而非索引 | 索引口径随枚举顺序变化；产线代码一律序列号 |
| 深度前几帧可能取不到 | 采集线程异步产出，等首帧用轮询（示例里靠循环自然覆盖） |
| 有效像素判据是 `z > 0` | 不是 `>= 0`（0 就是无效），也不存在 `-999.f` 过滤（米制没有负值） |
| 三图尺寸不得假设一致 | 默认参数下相同，换分辨率或设备后可能不同 |
| 结束前显式 `stop()` | 析构会调 `stop()`，但显式停止可确保循环在预期时刻退出，且析构最长会阻塞约 5 秒 |

<a id="7"></a>
## 7. 常见问题

**Q1：`init` 返回 `false`，日志说"流协商失败：左红外 流不支持 640x480@30 Y8"。**
该设备（或该设备的当前固件）不提供这一路的这个配置。日志括号里已经列出该流实际可用的 `宽x高@帧率 格式` 组合（去重后最多 6 条），照单比对即可。常见原因：设备型号不支持双红外（如只有一路 IR 的型号）、请求了设备没有的帧率、或固件把 Y8 换成了 Y16。

**Q2：日志说"四路流组合无法解析"。**
每一路单独都支持，但不能同时开。USB 带宽（USB2 口开四路 640×480@30 很容易超）或设备内部链路能力不足。排查顺序：换 USB3 口 → 降帧率（`init(serial, 15)`）→ 换设备型号。这条日志与"单路不支持"是两回事，不要混。

**Q3：`init` 成功但 `get_depth_image` 一直返回 `false`。**
先看有没有"帧集缺流"的告警。有的话说明某一路帧没进帧集——**`align` 开启时这是最高风险场景**（真机实测该风险不成立，但保留作复发预案，见 §8 第 2 项）。临时验证办法：`set_align_to_color(false)` 后重试，若深度恢复则问题定位在对齐环节。另外确认已调 `start()`（未 start 时缓存恒空）。

**Q4：深度图全 0 或大面积 0。**
`0.0f` 就是无效像素，不是错误值。原因分层：① 遮挡/超出量程（D435 标称约 0.3–3m 最可靠，远距离反射率低的物体算不出来）；② 投影器被关（`set_option("Emitter Enabled", 0)` 之后无纹理表面基本无深度）；③ 场景本身无纹理（白墙、玻璃、镜面）。先确认 `depth_scale() > 0` 且至少有一个有效像素，再按场景排查。

**Q5：深度图尺寸和红外图尺寸不一样。**
设计如此。对齐开启时深度被重投影到彩色相机坐标系（尺寸 = 彩色分辨率），红外两路无法对齐到彩色（SDK 只支持 depth↔color），始终保持红外分辨率。三图尺寸可能不一致，消费方不得假设同尺寸。默认四路同为 640×480 所以看起来一致。

**Q6：`get_depth_intrinsics()` 和 `get_color_intrinsics()` 返回一样，是不是 bug？**
不是。对齐开启（默认）时深度已被重投影到彩色相机，内参就是彩色内参。`set_align_to_color(false)` 之后 `get_depth_intrinsics()` 会切回深度流原始口径，此时两者才不同。

**Q7：切换 `set_align_to_color` 后第一帧内参和图对不上。**
已知窗口期：开关只切标志不重建管线，`get_depth_intrinsics()` 立即反映新口径，但已缓存的深度图要等下一帧才换尺寸。反投影前重新取一次深度图，或按 `depth.size()` 自行判断。

**Q8：`on_preview` 里红外贴进画布时报 OpenCV `(-215) channels() == CV_MAT_CN(dtype)`。**
红外是 `CV_8UC1`，画布是 `CV_8UC3`，单通道 Mat 不能直接 `copyTo` 进三通道 ROI。必须先 `cvtColor(..., COLOR_GRAY2BGR)`。库内 `blit_panel` 已按"源图实际通道数"判断后再转（这是 T3 修过的真实 bug），自行覆写 `on_preview` 时别重犯。踩了这个坑的症状很隐蔽：异常被 catch 吞掉后 `imshow` 永不执行，预览窗连关都关不掉。

**Q9：预览窗打不开 / 一开就报"预览失败"。**
多半是 GUI 后端不可用（无显示环境、远程会话、highgui 未编入）。日志只报一次（去重）。生产环境建议 `show=false`，自行在主线程取帧显示——`imshow` 在采集线程里执行，跨线程使用在某些后端（Qt、Win32）行为受限。

**Q10：没有 RealSense SDK 的机器上能编译吗？**
能。CMake 未找到 `realsense2` 时编入 `realsense_camera_stub.cpp`，提供完全相同的符号：`init` 返回 `false`，`get_*` 返回 `false` 并清空输出，`depth_scale()` 返回 `0.0f`，内参全 0，`align_to_color()` 返回 `true`，`depth_unit()` 返回 `meters`，`enumerate_realsense_devices()` 返回空列表。消费方代码不需要任何 `#if`。

**Q11：链接期报 `LNK2019` 找不到 `RealSenseCamera` 的符号。**
检查 `src/CV/CMakeLists.txt` 的条件源块：两个 TU 必须**恰好编入一个**。同时编入是重复定义（LNK2001/LNK2005），一个都没编入是找不到符号（LNK2019）。该 CMake 段在文件尚未创建时会跳过追加并打 `STATUS` 提示，文件落地后无需回改。

**Q12：运行时报找不到 `realsense2.dll`。**
`realsense2` 是 SHARED 库，dll 需随 exe 部署。本仓库 vcpkg 的 AppLocal 部署已生效；自行分发或用 `cmake --install` 打包时确认 dll 在同一目录。

**Q13：`set_option` 总是返回 `false`。**
按顺序排查：① 是否已 `init` 成功（未初始化时直接返回 `false`）；② 选项名是否拼对（**区分大小写**，如 `Emitter Enabled`）；③ 该选项是否只读（`is_option_read_only` 为真时跳过）；④ 是否有任何传感器 `supports` 它。日志会区分"未知的选项名"与"没有可写传感器支持选项"两种情况。

**Q14：能否多线程同时调 `get_depth_image` 与 `set_align_to_color`？**
可以。`m_depth_mutex`（基类）、`m_state_mutex_`、`m_ir_mutex_` 三把锁互相独立。不可触碰的是 SDK 对象本身：`pipeline_` 只在 `init`/析构/`cap_ture_frame` 里用，`set_option`/`get_option` 只遍历 `device_.query_sensors()`。

<a id="8"></a>
## 8. 待确认与真机验证结论

**真机验证状态（2026-12-05）**：本节十项已在真机上完成实测。设备为 Intel RealSense D435i，序列号 `109622072395`，固件 `5.15.1`，产品线 D400（取自探针输出）。探针为 `tests/manual/realsense_probe.cpp`（构建产物 `build/tests/Debug/cv/realsense_probe.exe`，构建命令 `cmake --build build --target realsense_probe`），跑数命令与原始输出（均退出码 0，日志留存于 `build/tests/manual_logs/`，该目录不入库）：

- 全套默认（P1–P10）：`realsense_probe.exe > full_run.txt`
- 析构耗时统计：`realsense_probe.exe --repeat 3 > repeat3.txt`
- 库内 `on_preview` 实时预览（`--display`，init `show=true`，`--display-sec 20`）：`realsense_probe.exe --display --display-sec 20 > display.txt`，另存截图 `display_shot1.png` / `display_shot2.png`
- `--quick` 第 3 次一致性核对（与 T1 两次结果一致）：`realsense_probe.exe --quick > quick3.txt`

下表每行保留原风险描述作**历史口径**，另列真机实测结论（适用/不适用 + 实测值 + 结论）。**fps 一律为主线程轮询口径**（采集线程真实帧率未单独计时，不得据此推断丢帧）。实测未覆盖的子问题如实标注，不当作已验证结论引用。

| # | 项 | 现状与风险（历史口径） | 真机实测结论（2026-12-05，D435i 109622072395） |
|---|---|---|---|
| 1 | 四路流能否在 640×480@30 同时协商成功 | 代码只做了三层协商核对（单路支持 / `can_resolve` / 生效复核），真实设备上的带宽与并发能力未测。D435 类设备在 USB3 下预期可行，USB2 下大概率不行；`init` 会点名失败层次，但**成功与否未知** | **适用**：实测四路 640×480@30 协商成功，P1 PASS；10 秒采 215 帧 ≈ 21.5 fps（主线程轮询口径，低于 30 属正常损耗）。结论：本机 USB3 下四路并发可行，"成功与否未知"的口径已被实测推翻 |
| 2 | **`rs2::align` 输出帧集是否保留两路 IR 帧（最高风险）** | `aligner_.process(frames)` 的返回帧集是否仍含 `get_infrared_frame(1)` / `(2)` 未验证。若 SDK 在对齐时丢弃红外帧，则 `align` 默认开启下 `cap_ture_frame` 会**每帧**命中"帧集缺流"返回 `false`，整机取不到任何图像（彩色与深度也一并取不到，因为四路齐全才返回 `true`）。这是本模块最危险的未验证假设。兜底路径：`set_align_to_color(false)` 可绕过对齐，但需先确认问题确实出在对齐 | **适用**：实测 P2 PASS——`align` 开 100/100 帧、`align` 关 100/100 帧，两路 IR 均非空且为 `CV_8UC1`。结论：该最高风险在本机**不成立**，SDK 对齐时保留 IR 帧；原兜底路径保留为复发预案（见本节末尾警示块） |
| 3 | `depth_scale` 实测值是否 0.001 | 代码只校验 `> 0`，不假设具体值。D400 系列文档口径是 0.001（1mm 单位），但不同型号/固件可能有别。`depth_scale()` 返回值必须实测核对 | **适用**：实测 `depth_scale = 0.001`，与 D400 文档口径一致，P3 PASS；20 帧有效像素占比均值 55%（全套）/ 73%（quick3），有效区 Z 中位数 0.392 m / 2.87 m（随场景变化，非设备常量）。结论：0.001 口径在本机固件 5.15.1 下实测成立 |
| 4 | align 开启后深度内参是否确实等于彩色内参 | 代码在 `init` 里直接令 `aligned_depth_intrinsics_ = color_intrinsics_`，依据是 SDK 文档口径，**未实测核对**。若实际不等（例如 SDK 保留深度流的焦距只改主点），反投影会整体偏 | **适用**：实测 P4 PASS——`align` 开时深度内参 == 彩色内参（fx 603.406 / fy 603.418 / cx 328.139 / cy 234.229，640×480，四项全等），`align` 关时不等（符合预期形态）。结论：SDK 文档口径实测成立，反投影无系统偏移 |
| 5 | IR 曝光与投影器联动 | 四路同开时 IR 自动曝光与投影器（`Emitter Enabled` / `Laser Power`）的相互影响未测。已知现象（来自 SDK 社区口径，本仓库未验证）：投影器开启时 IR 图样斑纹明显、关掉后无纹理表面深度大幅变差 | **适用（部分覆盖）**：实测 P5 PASS——`Emitter` 关 → IR 均值 40.5、深度有效 66.2%；开 → IR 均值 81.6、深度有效 54.6%（全套；quick3 复测：关 29.7 / 72.8%，开 51.7 / 73.7%），原值 1 已恢复。结论：投影器开关确实联动 IR 亮度与深度有效区，方向与 SDK 社区口径一致。**未覆盖**：仅测 `Emitter Enabled` 0/1 两值，`Laser Power` 量程、曝光量程、自动曝光交互未实测 |
| 6 | 320×240 拉伸的宽高比是否可接受 | 四面板一律 `resize` 到 320×240（`INTER_AREA`），源图 4:3 时无形变；若设备给的是 16:9 流（如 640×360），纵向会被拉伸约 1.33 倍。预览只求"四路都能看到"，不做信箱留边，实际观感未评估 | **适用**：实测 P6 PASS——当前流 640×480（4:3）对 320×240 面板拉伸系数 1（无形变）。结论：4:3 源下无形变已实测成立。**未覆盖**：16:9 流的 1.333 拉伸情形本机未出现；预览肉眼观感未评估（`--display` 跑通、四路预览帧率见第 10 项，但截图未捕获到预览窗画面） |
| 7 | 析构最长可阻塞约 5 秒 | `stop()` 等采集循环退出，而循环可能正卡在 `wait_for_frames(5000)` 里。这是刻意取舍（防 UAF），但**在 UI 线程析构会造成最长 5 秒卡顿**，实际发生频率与时长未测 | **适用**：实测 P7 PASS（三组）——全套 3 轮 247.1 / 314.8 / 302.2 ms（最长 314.8、均值 288.1 ms）；`--repeat 3` 306.0 / 298.9 / 294.7 ms（最长 306.0、均值 299.9 ms）；`--display` 跑 218.2 / 232.5 / 236.9 ms（最长 236.9、均值 229.2 ms）。结论：实测析构阻塞约 0.22–0.31 s，远低于 5 秒理论上限，未复现 >1 s 卡顿；"约 5 秒"是 `wait_for_frames(5000)` 的最坏口径，本机三组均未触及 |
| 8 | 序列号重枚举行为 | `enumerate_realsense_devices` 每次调用重新查询、不缓存，热插拔后能否立刻看到新设备未测。同一台设备重插后序列号是否恒定（预期恒定，未验证） | **适用（软件侧重枚举）/ 不适用（物理热插拔，人工待办）**：实测 P8 PASS——5 次重枚举序列号恒为 `109622072395`。结论：同一设备序列号稳定性实测成立。**未覆盖**：物理拔插后新设备能否立刻看到属人工待办，本轮未拔设备 |
| 9 | `set_option` / `get_option` 的选项可用性 | 逐传感器"第一个支持且可写的接受设置"这一策略在真机上的实际效果未测；多传感器同名选项（如曝光）具体落到哪个传感器未验证 | **适用（部分覆盖）**：实测 P9 WARN——5/6 个 set 后 get 回读成功；`Exposure` 置 0 被 SDK 拒绝（`out of range value for argument "value"`）。结论：逐传感器接受策略在本机基本生效，但 `Exposure` 0 值不被接受，该子项判 WARN。**未覆盖**：仅测 0/1 两值，曝光合法量程、多传感器同名选项具体落点未验证 |
| 10 | 四路流下的 CPU 占用 | 每帧一次 `align` 后处理（数十毫秒量级为估算）+ 四次 `copyTo`，实际帧率与 CPU 占用未测 | **适用**：实测 P10 PASS——四路 640×480@30 下主线程轮询 fps 21.5（全套 10 秒 215 帧）/ 21.6（quick3 5 秒 108 帧）；进程 CPU/墙钟 2.5%（全套）、2.8%（`--repeat`）、2.2%（`--display`）、66.9%（`--quick`，短窗 5 秒，波动大，仅作参考）。`--display` 跑四路预览 20 秒各 582 帧（29.1 fps，采集侧满帧）。结论：实际帧率与 CPU 占用已实测，采集侧可达 29.1 fps，主线程轮询口径 21.5–21.6 fps；CPU 占用跨跑数离散（2.2%–66.9%），短窗测量不可作稳定基线 |

> ⚠️ 第 2 项（最高风险）已按 P2 实测**不成立**：`align` 开/关各 100/100 帧两路 IR 非空且 `CV_8UC1`，本机未出现"帧集缺流"。原风险描述与兜底顺序保留为**历史口径与复发预案**：若其他设备/固件上 `get_depth_image` 恒 `false` 且日志反复出现"帧集缺流（… 左红外 缺 右红外 缺）"，处理顺序仍是——先 `set_align_to_color(false)` 确认四路本身正常，再决定是否需要在 `cap_ture_frame` 里改成"先取 IR 帧、再对齐"的两段式处理（当前实现是先整体对齐再取四路）。

> ⚠️ 实测边界：① 物理热插拔（第 8 项）为人工待办，本轮未拔设备；② 第 9 项只测 0/1 两值，曝光量程未测；③ 预览肉眼观感未评估——`--display` 跑通且日志确认窗口创建（`Creating Win32UI window: RealSense Camera 109622072395`）、四路各 29.1 fps，但截屏未捕获到预览窗画面（`build/tests/manual_logs/display_shot1.png`、`display_shot2.png`）；④ 早期一次 `--display` 尝试命中 MSVC Debug 断言对话框（`_CrtIsValidHeapPointer`，`debug_heap.cpp:904`，日志截断留存于 `display_run3_truncated.txt`），随后两次跑干净退出未复现，未定位，属遗留风险。

<a id="9"></a>
## 9. 2026-12-25 发送段卡死崩溃取证加固（T1）

> 用户事实：「相机刚才没插，先在查了。无报错日志，只知道相机正常工作，程序执行到深度还是 rgb 发送的时候卡死，崩溃，无明显崩溃日志。怀疑：未知」。本节为静态加固记录；真机复现门待用户插入相机后执行，不冒充真机通过。

| 环节 | 加固口径 | 落盘证据 |
|---|---|---|
| 采集线程 | `CameraBase::cap_ture_loop` 捕获 `cv::Exception` / `std::exception` / `...`，`_err` 打阶段名与帧计数；退出守卫清 `m_loop_active` 与 `m_running`，`stop()` 可退出 | `<CameraBase> 采集线程异常 stage=... frames=...` |
| 取帧与拷贝 | `RealSenseCamera::cap_ture_frame` 将 `get_*_frame` 与拷贝链纳入 `try/catch`，空帧/格式/尺寸/对齐校验沿用 `frame_error_logged_` 去重口径 | `<RealSenseCamera> 取帧失败 / 拆帧与拷贝阶段 ...` |
| 发送定时器 | `realsense_camera_node.cpp` 的 depth/cloud/image/camera_info 回调均经 `run_publish_stage`，带阶段名与帧计数写 `[ERR]`，`quiet` 档不抑制；`start()` 返回值检查 | `[ERR] [depth] 回调异常 stage=... frame=...` |
| 设备枚举（质量轮 P0） | `enumerate_realsense_devices()` 改为独立 detach 工作线程持有自己的 `rs2::context` + `k_enum_timeout_ms=4000ms` 有界等待；超时打 `[ERR]`（含上限/实测耗时/USB3 驱动/其他进程占用提示）并返回空列表 failfast，主流程不再继续构造 `rs2::context` | `[stage] 枚举设备进入` / `[stage] 枚举设备完成` / `[ERR] 枚举设备超时` |
| 启动定界（质量轮 P0） | `realsense_camera_node.cpp` 在「线程池已初始化」与 `[enumerate]` 之间、`network::init` / `cam.init` / `cam.start` 前各打一条 `[stage]`，保证任何卡死都能由末行唯一定界 | `[stage] 即将调用 CV::enumerate_realsense_devices()` 等 |
| stop() 有界等待 | `CameraBase::stop()` 按 `CV::k_stop_timeout_ms` 有界等待，超时打 `[ERR]` 且不 detach / 不析构采集线程；口径见 [camera_base.md](./camera_base.md) §4.2 | `<CameraBase> [ERR] stop() 等待采集循环退出超时` |
| 组播发送 | `udp_mcast_transport` 设 `SO_SNDTIMEO=1000ms`（失败即拒启动），`sock_mtx_` 串行化 `sendto` 与 `close_sockets`；`seq` 已是原子量；发送失败落 `[ERR]`（含 `msg_seq`/`frag` 与 socket 错误），整帧预算 `kSendBatchBudgetMs=3000ms` 防 674 片逐片超时累加，`open_sender` 设置纳入 `sock_mtx_` | `<udp_mcast> [ERR] 发送失败 msg_seq=... frag=.../...`；`last_error()` 含超时设置失败原因 |
| 子进程落盘 | `package_manager.h` 默认把子进程 stdout/stderr 落包目录/log，`--log-dir` 可覆盖；存活探测失败附日志路径 | `package/<包名>/log/<包名>_N.log` |

**真机复现门（待执行）**：插入 RealSense 相机后，以 `rocore.exe --run <根包>` 启动（可选 `--log-dir <目录>`），在 `package/realsense_camera_node/log/` 或指定目录中核对 `[stage]`、`[ERR]`、`[probe]`、`[timer]` 行；重点看「线程池已初始化」之后的 `[stage] 即将调用 CV::enumerate_realsense_devices()`、`[stage] 枚举设备完成` 或 `[ERR] 枚举设备超时`、`[enumerate]`、`[stage] 即将 network::init()` / `init()` / `cam.start()`，以最后一条定界行定位二次修复。无设备环境下 `test_cv_realsense_camera.exe` 须在枚举超时上限内退出（不再无限挂起）。当前状态：相机未插，未执行真机复现，不判通过。

验收测试：`tests/cv/test_cv_realsense_camera.cpp`（阶段二枚举有界性）、`tests/cv/camera/test_camera_base_loop.cpp`、`tests/runtime/test_periodic_timer_exception.cpp`、`tests/message/test_udp_mcast_concurrency.cpp`。
