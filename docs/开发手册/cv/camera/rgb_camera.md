# rgb_camera 模块手册

> 模块文件：`include/CV/camera/rgb_camera.h`（header-only，无对应 `.cpp`；`RgbCamera` 全部成员内联实现）
> 职责：`RgbCamera` —— 基于 `cv::VideoCapture` 的单目 RGB 相机，`CameraBase` 的最简派生实现。
> 交叉链接：[camera_base.md](./camera_base.md)、[camera_backend_utils.md](./camera_backend_utils.md)、[stereo_camera.md](./stereo_camera.md)、[../gpu/gpu.md](../gpu/gpu.md)

目录：
1. [模块定位](#1)
2. [引入方式与依赖](#2)
3. [类型定义](#3)
4. [API 参考](#4)
5. [行为详解](#5)
6. [旧版兼容接口](#6)
7. [完整示例](#7)
8. [常见问题](#8)

<a id="1"></a>
## 1. 模块定位

| 项 | 说明 |
|---|---|
| 职责边界 | 只负责"打开一个单目设备 + 每帧读一帧彩色图"；不做分辨率/帧率协商，不做深度 |
| 与相邻模块正交 | 打开流程全部委托 `CV::camera_backend::open_with_backend_fallback`；循环与缓存由 `CameraBase` 承担 |
| 设计要点 1 | **不 set 分辨率、不 set 帧率**（只由 backend 工具在 DSHOW 下请求 MJPG）。行为兼容旧版：设备给什么分辨率就用什么 |
| 设计要点 2 | `init` 成功日志包含后端名与实测 fps，便于现场定位设备能力 |
| 设计要点 3 | `depth` 输出恒 `release()`（RGB 相机无深度），因此 `CameraBase` 的深度缓存不会被写入 |
| 设计要点 4 | `using Camera = RgbCamera;` 是旧代码兼容别名 |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/camera/rgb_camera.h"    // "CV/cv.h" 已含
```

```text
rgb_camera.h
├── #include "camera_base.h"        → 传递引入 camera_backend_utils.h、thread/pool.hpp、
│                                      message/print.hpp、opencv、(Windows) MF 头
└── <memory>
```

<a id="3"></a>
## 3. 类型定义

### 3.1 `class RgbCamera : public CameraBase`

| 成员 | 签名 | 说明 |
|---|---|---|
| 构造 | `RgbCamera() = default` | — |
| 析构 | `~RgbCamera() override` | 调 `stop()` |
| `init` | `bool init(int device_id, int fps = 30, bool show = false) override` | 见 §4.1 |
| `cap_ture_frame` | `bool cap_ture_frame(cv::Mat& color, cv::Mat& depth) override` | 见 §4.2 |
| private | `int m_device_id = 0`；`std::unique_ptr<cv::VideoCapture> m_cap` | 设备索引与捕获对象 |

`CameraBase` 的 `start`/`stop`/`get_color_image`/`is_running`/`set_show` 等直接继承可用，语义见 [camera_base.md](./camera_base.md) §4。

### 3.2 别名

```cpp
using Camera = RgbCamera;   // 兼容旧代码
```

<a id="4"></a>
## 4. API 参考

### 4.1 `init`

```cpp
bool init(int device_id, int fps = 30, bool show = false) override;
```

| 参数 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `device_id` | `int` | — | 设备索引（可用 `CV::enumerate_cameras()` 获取） |
| `fps` | `int` | `30` | **只作为帧率验收基准与采集循环间隔**，不向设备请求该帧率；`<= 0` 按 `30` 处理 |
| `show` | `bool` | `false` | 是否显示预览窗口（窗口名 `"RGB Camera <id>"`） |

返回：`true` 初始化成功（设备可用、通过验收或走兜底）；`false` 失败。

| 失败点 | 返回 | 附带日志 |
|---|---|---|
| `m_is_initialized` 已为 true | `false` | `_err` "<RgbCamera> 已经初始化" |
| 所有后端候选失败 / 兜底重开失败 | `false` | 具体原因由 `camera_backend` 工具按级别打印（`_war`/`_err`） |

流程（与实现一致）：

1. 重复初始化检查。
2. `m_device_id = device_id`。
3. `request_fps = (fps > 0 ? fps : 30)`（注释说明：与验收基准口径一致，同时消除 `1000/fps` 除零隐患）。
4. `m_frame_interval = std::chrono::milliseconds(1000 / (fps > 0 ? fps : 30))`（**整数除法**，见 §5）。
5. `m_show_flag = show`；`m_window_name = "RGB Camera " + std::to_string(device_id)`。
6. `camera_backend::open_with_backend_fallback(m_cap, device_id, request_fps, "<RgbCamera>", measured_fps)`；失败返回 `false`。
7. `m_is_initialized = true`；`_inf` "初始化成功: 后端 <name> 实测 fps <x>（请求 <y>）"。

### 4.2 `cap_ture_frame`

```cpp
bool cap_ture_frame(cv::Mat& color, cv::Mat& depth) override;
```

流程：

1. `!m_cap || !m_cap->isOpened()` → `false`。
2. `!m_cap->read(color) || color.empty()` → `false`。
3. `depth.release()`（清空调用方传入的深度输出）。
4. 返回 `true`。

| 主题 | 行为 |
|---|---|
| 异常 | `cap->read` **未包 `try/catch`**（与 `camera_backend` 工具内的读帧不同）。流死掉时 OpenCV 可能抛 `cv::Exception`，异常从 `CameraBase::cap_ture_loop` 逃逸到线程池任务内部（基类循环也未接）。对比：`enumerate_cameras` 与 `camera_backend` 工具的读帧全部包了 `try/catch`，采集循环没有。已列入待确认清单 |
| `depth` 参数 | 恒被 `release()`。基类循环见 `depth.empty()` 不写深度缓存 |
| 返回的 `color` | OpenCV 内部缓冲的浅拷贝（`Mat` 引用计数），随后基类 `swap` 进缓存 |

> ⚠️ 若你在长时间运行中出现相机流异常崩溃（`cv::Exception` 未被接住），这是 `cap_ture_frame` 的已知薄弱点。上层可用 `thread::pool` 的任务异常包装，或改用 `StereoCamera`（其读取路径同样直连 `read`，但 init 阶段有完整异常接）。已在待确认清单登记。

<a id="5"></a>
## 5. 行为详解

| 主题 | 行为 |
|---|---|
| 帧间隔整数除法 | `1000 / fps`：`fps=30` → 33ms（实际 ~30.3fps）；`fps=60` → 16ms（实际 62.5fps）；`fps=45` → 22ms（45.45fps）；`fps > 1000` → 0ms（不 sleep，满速读） |
| 请求帧率 vs 实际能力 | 不向设备 set 帧率。设备原生帧率若低于 `request_fps` 的 0.8 倍，该后端在验收阶段出局，改试下一候选 |
| 分辨率 | 设备默认（常见为最小或上次使用的模式）。要指定分辨率需自行持有 `cv::VideoCapture` 或改用 `StereoCamera`（有协商流程） |
| 重复 `init` | 直接返回 false，不会重开设备。换设备需析构重建对象 |
| 线程池依赖 | `start()` 前必须 `thread::get_pool().is_initialized()` |
| 与 GPU 的衔接 | 取到的 `cv::Mat` 可直接喂 `CV::gpu::upscale` / `cas_sharpen` / `interpolate_frames`；采集循环异常路径测试见 `tests/cv/camera/test_camera_base_loop.cpp` |
| 输出格式 | OpenCV 后端默认 BGR（DSHOW/MSMF 均返回 3 通道 BGR） |

<a id="6"></a>
## 6. 旧版兼容接口

| 接口 | 状态 | 等价替代 | 保留原因 |
|---|---|---|---|
| `CV::Camera` | 别名（非 deprecated 标记） | `CV::RgbCamera` | 旧代码以 `Camera` 指称单目相机 |

<a id="7"></a>
## 7. 完整示例

> ⚠️ 以下示例为源码推导，未在本环境运行验证；编译与运行结果以实际工程为准。

```cpp
#include "CV/camera/rgb_camera.h"
#include "thread/pool.hpp"
#include <cstdio>

int main() {
    thread::get_pool().initialize(4);

    CV::RgbCamera cam;
    // ① 初始化：fps 只作验收基准与循环节拍
    if (!cam.init(/*device_id=*/0, /*fps=*/30, /*show=*/false)) {
        std::puts("相机初始化失败（设备无效或被占用）");
        return 1;
    }

    // ② 预览可运行中开关
    cam.set_show(true);

    // ③ 启动采集
    if (!cam.start()) { std::puts("启动失败：检查线程池/初始化状态"); return 1; }

    cv::Mat frame;
    for (int i = 0; i < 300; ++i) {
        if (cam.get_color_image(frame) && !frame.empty()) {
            std::printf("frame %d: %dx%d\n", i, frame.cols, frame.rows);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }

    cam.set_show(false);
    cam.stop();                    // ④ 必须等循环退出再析构
    return 0;
}
```

### 7.1 别名用法与单次采集（不启线程）

```cpp
#include "CV/camera/rgb_camera.h"

int main() {
    CV::Camera cam;                 // = RgbCamera
    if (cam.init(1, 30)) {
        cv::Mat f;
        // 不调 start()：get_color_image 走"单次采集"分支，无需线程池
        if (cam.get_color_image(f)) {
            // ... 用 f
        }
    }
    return 0;
}
```

> 💡 单次采集分支不要求线程池已初始化（`CameraBase::get_color_image` 在未运行时直接调 `cap_ture_frame`）。这是最简单的"拍一张"用法。

<a id="8"></a>
## 8. 常见问题

**能设置 1920x1080 吗？**
`RgbCamera` 没有分辨率参数，也不 set。要么接受设备默认，要么参照 `StereoCamera::init` 的协商流程自行实现（注意 `camera_backend_utils.h` 的头注释：`RgbCamera` 刻意不 set 以保持行为兼容）。

**`init` 传 `fps=60` 但实际只有 30？**
`fps` 是验收基准：DSHOW 若实测 30fps 会因 `30 < 0.8*60=48` 出局，改试 CAP_ANY。两条都不达标时走兜底（设备可用优先）并打 `_war`，此时实测就是 30，采集循环按 `1000/60 = 16ms` 节拍取最新帧（拿不到新帧时读到的是同一帧缓存）。

**为什么 `stop()` 之后马上析构还是崩了？**
`stop()` 已经等待循环退出；若仍崩，检查是否有其他线程持有 `get_color_image` 返回的浅拷贝并在使用（缓存 Mat 被下一次 `swap` 覆盖不影响已有引用计数，但请确认没有在循环之外继续用 `m_cap`）。

**能用 `Camera` 这个名字吗？**
可以（`using Camera = RgbCamera;`），但新代码建议用 `RgbCamera`，因为 `StereoCamera` 的存在让 `Camera` 指代不清。
