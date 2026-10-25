# camera_backend_utils 模块手册

> 模块文件：`include/CV/camera/camera_backend_utils.h`（header-only，全部 `inline`，无对应 `.cpp`）
> 职责：`CV::camera_backend` —— USB 相机打开提速、后端候选序列、探测帧验证、实测帧率验收、兜底重开的共享权威实现。
> 交叉链接：[camera_base.md](./camera_base.md)、[rgb_camera.md](./rgb_camera.md)、[stereo_camera.md](./stereo_camera.md)、[../README.md](../README.md) §7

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
| 职责边界 | 只处理"把一个设备打开到可用状态并证明它真出图、真达帧率"；不管理采集循环、不做图像后处理 |
| 与相邻模块的关系 | `RgbCamera` 与 `enumerate_cameras` 直接消费本工具；`StereoCamera` 因与分辨率协商深度耦合，在 `src/CV/camera/stereo_camera.cpp` 内保留了一份**同源本地副本**（两套语义必须保持一致，是本模块最重要的维护约束） |
| 设计要点 1 | 帧率优先于打开速度：DSHOW 打开快但高分辨率流常掉帧，必须实测帧率验收而非只看 `isOpened()` |
| 设计要点 2 | `get(CAP_PROP_*)` 读回值不可信：set 失败后 get 返回的恰是刚请求的值。只有实际 `read()` 一帧才算数 |
| 设计要点 3 | OpenCV 在流死掉时读帧会抛 `cv::Exception` 断言异常；本工具全部读帧都包 `try/catch`，否则 `std::terminate` 崩进程 |
| 设计要点 4 | MSMF 提速依赖环境变量，进程内首次调用生效且必须在任何 `VideoCapture` 创建之前 |

真机教训（源码注释浓缩，逐条对应实现位置）：

1. 提速变量名必须含 `HW_`。旧代码误写 `OPENCV_VIDEOIO_MSMF_ENABLE_TRANSFORMATIONS`（不存在），21 秒慢路径从未消除。
2. `set(CAP_PROP_FOURCC)` 必须是对流的最后一次 set（stereo 场景）。本工具服务的 `RgbCamera` 不 set 分辨率，故无该分支，只做 MJPG 一次请求。
3. `CAP_PROP_FPS` 标称值不可信（标 30 实跑 17），用连续读帧 `steady_clock` 实测。

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/camera/camera_backend_utils.h"   // 经 camera_base.h 传递引入
```

依赖：`<chrono>`、`<cstdlib>`（`_putenv`）、`<memory>`、`<string>`、`<vector>`、`<opencv2/videoio.hpp>`（`VideoWriter::fourcc`）、`message/print.hpp`。命名空间 `CV::camera_backend`。

<a id="3"></a>
## 3. 类型定义

### 3.1 常量

| 名称 | 类型 | 值 | 说明 |
|---|---|---|---|
| `k_fps_accept_ratio` | `constexpr double` | `0.8` | 实测帧率须 `>= 0.8 × 请求帧率` 才算该后端可用 |
| `k_fps_probe_frames` | `constexpr int` | `6` | 验收共读 6 帧 |
| `k_fps_warmup_frames` | `constexpr int` | `2` | 前 2 帧为曝光/自动参数预热，丢弃 |

### 3.2 `struct open_probe_result`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `opened` | `bool` | `false` | 设备打开成功（`isOpened()`） |
| `has_frame` | `bool` | `false` | 探测帧出图成功且非空 |
| `fps_ok` | `bool` | `false` | 通过帧率验收（`enforce_fps=false` 时实测但不据此出局） |
| `measured_fps` | `double` | `0.0` | 实测帧率（出图成功后有效） |

<a id="4"></a>
## 4. API 参考

### 4.1 `ensure_msmf_fast_open`

```cpp
inline void ensure_msmf_fast_open();
```

流程：`static bool done` 幂等守卫；Windows 下 `_putenv("OPENCV_VIDEOIO_MSMF_ENABLE_HW_TRANSFORMS=0")`；非 Windows 空实现。

> ⚠️ 必须在**任何 `cv::VideoCapture` 创建之前**调用。`OpenCV 4.12` 的 `cap_msmf.cpp` 每次打开时经 `getenv` 实时读取该变量（源码注释核到行号：`cap_msmf.cpp:956`、`system.cpp:2272`，无缓存），所以进程内 `_putenv` 有效；但已经创建的 capture 不受影响。

### 4.2 `fourcc_to_str`

```cpp
inline std::string fourcc_to_str(int f);
```

按低字节在前解出 4 字符（OpenCV 打包顺序）。用于诊断日志，例如确认 DSHOW 的 MJPG 请求是否生效。

### 4.3 `elapsed_ms`

```cpp
inline long long elapsed_ms(std::chrono::steady_clock::time_point start);
```

返回自 `start` 起的毫秒数。

### 4.4 `backend_candidates`

```cpp
inline std::vector<int> backend_candidates();
```

| 平台 | 返回 |
|---|---|
| Windows | `{cv::CAP_DSHOW, cv::CAP_ANY}`（DSHOW 打开快优先，CAP_ANY 落 MSMF 兜底保帧率） |
| 其他 | `{cv::CAP_ANY}` |

### 4.5 `try_open_candidate`

```cpp
inline open_probe_result try_open_candidate(std::unique_ptr<cv::VideoCapture>& cap,
                                           int device_id, int backend_id,
                                           double request_fps, bool enforce_fps,
                                           const char* tag);
```

| 参数 | 说明 |
|---|---|
| `cap` | 出参：函数内部 `make_unique` 重开，上一候选的对象在此被覆盖释放 |
| `device_id` / `backend_id` | 设备索引与 OpenCV 后端 |
| `request_fps` | 验收基准帧率 |
| `enforce_fps` | `false` 仅供兜底重开使用（实测但不据此出局） |
| `tag` | 日志前缀，如 `"<RgbCamera>"` |

处理流程（与实现一致）：

1. `cap = make_unique<VideoCapture>(device_id, backend_id)`；`!isOpened()` → `_war` 日志 + 返回（`opened=false`）。
2. `_inf` 打印后端名与打开耗时。
3. Windows 且 `backend_id == CAP_DSHOW`：`set(CAP_PROP_FOURCC, fourcc('M','J','P','G'))`，并 `_inf` 打印读回 FOURCC。这是本函数对流的唯一 set。
4. 探测帧：`cap->read(probe)`，失败或空 → `_war` + 返回（`opened=true, has_frame=false`）；抛 `cv::Exception` → `_war` 截断 120 字符的异常文本 + 返回（同上）。
5. 帧率验收：连续读 `k_fps_probe_frames`（6）帧；`i == 1` 记 `t1`（第 2 帧读完），`i == 5` 记 `t5`（第 6 帧读完），实测 `fps = (6-2)/(t5-t1)` = 4 个帧间隔的倒数。任一帧读失败 → `_war`（带 FOURCC 诊断）+ 返回 `has_frame=true, fps_ok=false`；抛异常 → 同探测帧处理。
6. `enforce_fps` 且 `measured_fps < 0.8 × request_fps` → `_war`（带实测值、阈值、FOURCC）+ 返回 `fps_ok=false`。
7. 返回 `fps_ok=true`。

> ⚠️ 出局时**不** `cap.reset()`：留给下一候选覆盖，或由调用方在最终失败路径清理。直接拿本函数返回值判断成败时，`cap` 可能仍指向一个已判失败的 capture。

> 💡 计时点选取：`t1` 在第 2 帧读完后取、`t5` 在第 6 帧读完后取，之间正好 4 次 `read`，即 4 个帧间隔。前 2 帧只用于预热，不计入时长。

### 4.6 `open_with_backend_fallback`

```cpp
inline bool open_with_backend_fallback(std::unique_ptr<cv::VideoCapture>& cap,
                                      int device_id, double request_fps,
                                      const char* tag, double& out_measured_fps);
```

| 参数 | 说明 |
|---|---|
| `cap` | 出参：成功时保证 `cap && cap->isOpened()` |
| `out_measured_fps` | 出参：胜出/兜底后端的实测帧率 |

返回：`true` 打开成功；`false` 所有候选失败（此时 `cap` 已 `reset()`）。

处理流程（与实现一致）：

1. `ensure_msmf_fast_open()`。
2. 遍历 `backend_candidates()`：调 `try_open_candidate(..., enforce_fps=true)`。
   - `r.fps_ok` → 记为胜出，`cap_matches_chosen=true`，`fps_accepted=true`，**break**。
   - 仅 `r.has_frame`（出图成功但帧率不过）→ 记为兜底候选，继续下一候选。
3. `!fps_accepted` 时：
   - `chosen_backend == -1`（连出图都没成功）→ `_err` 提示"确认设备 id 有效、未被其他程序占用" + `cap.reset()` + 返回 false。
   - `!cap_matches_chosen`（兜底候选的 cap 已被后续失败候选覆盖）→ 用 `enforce_fps=false` 重开兜底后端走完整流程；仍失败（`!has_frame || !fps_ok`）→ `_err` + `cap.reset()` + 返回 false。
   - `_war` 打印"所有后端实测帧率均低于验收阈值，回退兜底后端（实测 X）"。
4. `out_measured_fps = chosen_fps`；返回 `cap && cap->isOpened()`。

> ⚠️ `cap_matches_chosen` 每轮循环开头都会先置 `false`（本轮将重开覆盖旧 cap）。它表达的是"最终选中的后端是否就是当前 `cap` 指向的那个"，用于避免拿着被覆盖的 capture 当成功结果。

<a id="5"></a>
## 5. 行为详解

失败点与日志对照：

| 失败点 | 日志级别 | 结果 |
|---|---|---|
| 后端打不开 | `_war`（逐候选） | 继续下一候选 |
| 探测帧无输出 | `_war` | 该候选出局（`has_frame=false`） |
| 探测帧抛异常 | `_war`（截断 120 字符） | 同上，不 terminate |
| 验收期读帧失败/异常 | `_war` | 出局（`has_frame=true, fps_ok=false`），可能成为兜底候选 |
| 实测帧率不达标 | `_war`（含 FOURCC 诊断） | 出局，可能成为兜底候选 |
| 全部候选无出图 | `_err` | `open_with_backend_fallback` 返回 false |
| 兜底重开失败 | `_err` | 返回 false |

| 主题 | 行为 |
|---|---|
| 请求帧率与验收 | 验收基准是**调用方传入的 `request_fps`**；`RgbCamera` 传 `fps > 0 ? fps : 30` |
| MJPG | 只在 DSHOW 后端请求；CAP_ANY 不设 FOURCC |
| 非 Windows | 候选只有 `CAP_ANY`，`_putenv` 分支不编译进去（空实现），MJPG 分支被 `#ifdef _WIN32` 排除 |
| 副作用 | 每次 `try_open_candidate` 都会真实打开并释放设备（含 `reset`），高频调用有设备重开成本 |
| 与 stereo 的分歧 | `stereo_camera.cpp` 的本地副本额外含"分辨率协商 + FOURCC 后置 + 协商后探测帧 + 格式重置回退"逻辑，本工具版没有分辨率协商（`RgbCamera` 不需要）。两处语义需人工保持一致 |

<a id="6"></a>
## 6. 完整示例

```cpp
#include "CV/camera/camera_backend_utils.h"
#include <cstdio>
#include <memory>

int main() {
    std::unique_ptr<cv::VideoCapture> cap;
    double measured = 0.0;

    CV::camera_backend::ensure_msmf_fast_open();     // ① 可省略（工具内部会调），但必须早于任何 VideoCapture
    bool ok = CV::camera_backend::open_with_backend_fallback(
        cap, /*device_id=*/0, /*request_fps=*/30.0, "<my_app>", measured);

    if (ok) {
        std::printf("打开成功：后端 %s 实测 %.1f fps\n",
                    cap->getBackendName().c_str(), measured);
        cv::Mat frame;
        cap->read(frame);
        std::printf("首帧 %dx%d\n", frame.cols, frame.rows);
    } else {
        std::puts("打开失败：设备无效或被占用（详见日志）");
    }

    // ② 单候选试开（自行控制兜底策略时）
    auto r = CV::camera_backend::try_open_candidate(
        cap, 0, CV::camera_backend::backend_candidates().front(), 30.0, true, "<probe>");
    std::printf("opened=%d has_frame=%d fps_ok=%d measured=%.1f\n",
                r.opened, r.has_frame, r.fps_ok, r.measured_fps);
    return 0;
}
```

> 未运行验证：本示例需要真实相机设备，未在本环境执行。日志文案与返回值语义依据源码逐条核对。

<a id="7"></a>
## 7. 常见问题

**打开耗时 20 秒以上？**
`ensure_msmf_fast_open()` 没在任何 `VideoCapture` 之前调用。检查是否在别处（例如 `cv::imshow` 之前的某个 capture）先创建了对象。变量名必须含 `HW_`。

**DSHOW 总是因为帧率出局？**
常见于高分辨率拼接流。看 `_war` 日志里的 FOURCC：如果请求 MJPG 后仍是 `YUY2`，说明设备/驱动不接受 MJPG。此时 CAP_ANY（MSMF）兜底是预期的正确行为。

**能不能不要帧率验收（快速打开就走）？**
可以：调 `try_open_candidate(..., enforce_fps=false, ...)`，它会实测但不据此出局。`open_with_backend_fallback` 没有关闭验收的开关。

**`get(CAP_PROP_FRAME_WIDTH)` 读回来是对的，为什么还说不可信？**
set 失败后 get 返回的恰是你刚请求的值（源码注释标记为真机日志证实）。所以判定必须以实际 `read()` 出图为准，本工具就是这么实现的。
