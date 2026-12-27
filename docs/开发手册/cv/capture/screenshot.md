# screenshot 模块手册

> 适用范围：`include/CV/capture/screenshot/` 与 `src/CV/capture/screenshot/`，目标 `dswy_cv_screenshot`（独立 STATIC 库）。
> 职责：CV 侧系统截图重写——统一 `capture_scheme` 六值枚举驱动截图，输出 `cv::Mat`（BGR），支持全屏与指定窗口两种抓取范围（与 scheme 正交）；GDI / GDI+ / BitBlt 三套系统方案各有独立实现路径。
> 交叉链接：[window_manager.md](./window_manager.md)、[com_ptr.md](./com_ptr.md)、[../README.md](../README.md)、验收测试 `tests/cv/capture/test_cv_screenshot.cpp`。

目录：

1. [模块定位](#1)
2. [文件清单与依赖](#2)
3. [类型定义](#3)
4. [API 参考](#4)
5. [行为详解](#5)
6. [最小可编译示例](#6)
7. [易错点](#7)

<a id="1"></a>
## 1. 模块定位

| 项 | 说明 |
|---|---|
| 职责边界 | 系统截图（GDI / GDI+ / BitBlt）与统一 scheme API；不负责 rhi 图形 API 底层抓帧（dx12/opengl/vulkan 独立构建下软失败） |
| 目标名 | `dswy_cv_screenshot`，经 `dswy_add_library(NAME cv_screenshot TYPE STATIC)` 创建，遵循 C1 `dswy_` 前缀 |
| 命名 | 命名空间 `CV::capture::screenshot`；枚举值蛇形小写；类大驼峰；成员尾下划线 |
| 返回值 | `dswy::result<cv::Mat>`，失败码为 `dswy::error_code`（unsupported / io_error / not_initialized 等） |
| 颜色约定 | 输出 `cv::Mat` 为 `CV_8UC3` BGR；系统路径内部做 BGRA→BGR 转换 |
| 平台 | Windows 下三套系统方案可用；Linux / 非 WIN32 接口存在但全部 scheme 返回 unsupported，不引 X11 |

<a id="2"></a>
## 2. 文件清单与依赖

| 路径 | 归属 | 说明 |
|---|---|---|
| `include/CV/capture/screenshot/screenshot_scheme.h` | 公共头 | `capture_scheme` 六值枚举、`capture_scope` 抓取范围、`to_string`/`parse_scheme`/`registry_key` |
| `include/CV/capture/screenshot/screenshot.h` | 公共头 | `grab_screenshot`/`grab_screenshot_async`、`async_frame`、`strategy_registry` |
| `src/CV/capture/screenshot/screenshot_scheme.cpp` | 实现 TU | scheme 字符串与注册表键映射（平台无关） |
| `src/CV/capture/screenshot/screenshot_windows.cpp` | 实现 TU | Windows 三套系统方案（仅 `_WIN32`） |
| `src/CV/capture/screenshot/screenshot_unsupported.cpp` | 软失败 TU | 非 WIN32 全部 scheme 返回 unsupported（仅 `!_WIN32`） |
| `tests/cv/capture/test_cv_screenshot.cpp` | 测试 | debug::test 验收，注册 CTest |

依赖（显式直接链接，不经伞状、不 find_package 传递 runtime）：

| 依赖 | 用途 |
|---|---|
| `dswy_runtime` | `get_pool()` / `is_initialized()` / `submit()` 异步抓取 |
| `dswy_runtime_memory` | `MemoryToken` + `BufferPool` 管理帧缓冲 |
| `dswy_runtime_registry` | `TypeRegistry` 按 scheme 注册无参工厂（键名带 `screenshot.` 前缀） |
| OpenCV 4.x | `cv::Mat`；缺失时定义 `DSWY_CV_HAS_OPENCV=0`，公共头用空壳声明保持可编译，实现提供软失败 |
| Windows 系统库 | `gdiplus` / `user32` / `gdi32` |

<a id="3"></a>
## 3. capture_scheme 与 capture_scope

| capture_scheme 值 | 字符串 | 注册表键 | 本库独立构建行为 |
|---|---|---|---|
| `gdi` | `gdi` | `screenshot.gdi` | GDI 屏幕 DC + BitBlt |
| `gdi_plus` | `gdi_plus` | `screenshot.gdi_plus` | GDI+ Bitmap（RAII 启动关闭） |
| `bitblt` | `bitblt` | `screenshot.bitblt` | 内存 DC + BitBlt（不经 GDI+） |
| `dx12` | `dx12` | `screenshot.dx12` | unsupported（联合构建由 T3 提供） |
| `opengl` | `opengl` | `screenshot.opengl` | unsupported（同上） |
| `vulkan` | `vulkan` | `screenshot.vulkan` | unsupported（同上） |

`capture_scope` 与 scheme 正交：

| 范围 | 构造 | 行为 |
|---|---|---|
| 全屏 | `capture_scope::full()` | 取屏幕 DC，抓全屏 |
| 指定窗口 | `capture_scope::for_window(handle)` | PrintWindow（PW_RENDERFULLCONTENT）或窗口 DC BitBlt 直接取窗口图像，不先抓全屏再裁剪 |

<a id="4"></a>
## 4. API 参考

### 4.1 `grab_screenshot(const capture_request&)`
按请求的 scheme 与 scope 同步抓取，成功返回 BGR `cv::Mat`，失败返回 `dswy::result<cv::Mat>::failure(code, msg)`。

### 4.2 `grab_screenshot(capture_scheme, const capture_scope&)`
便捷重载，直接指定 scheme 与范围。

### 4.3 `grab_screenshot_async(const capture_request&)`
返回 `async_frame`（`std::shared_future<result<cv::Mat>>` 包装）。仅当 `runtime::get_pool().is_initialized()` 为真时提交任务，否则返回无效句柄（用 `valid()` 判定）。本模块不自行 `init()` / `shut_down()` 线程池，进程级单源初始化归宿主。

### 4.4 `strategy_registry`
| 方法 | 说明 |
|---|---|
| `register_strategy(scheme, factory, overwrite=false)` | 注册/覆盖 scheme 的无参工厂（键名带前缀），供联合构建扩展 rhi 三值 |
| `has_strategy(scheme)` | scheme 是否已注册（六值内置恒真） |
| `strategy_count()` | 已注册 scheme 数（内置 6） |

<a id="5"></a>
## 5. 行为详解

1. **窗口抓取不经过全屏中间缓冲**：`capture_scope::for_window` 分支直接对目标窗口取 `GetWindowDC` + `PrintWindow`/BitBlt，输出即窗口矩形图像。
2. **黑屏软失败**：PrintWindow 对硬件加速 / D3D 窗口可能返回全黑；检测到全黑帧时返回 `io_error` 并明确文本，不伪装成功。
3. **RAII**：GDI+ 经 `GdiplusStartup`/`GdiplusShutdown` 单例封装；GDI 句柄与 GDI+ Bitmap 在每条路径末尾成对释放；帧缓冲经 `MemoryToken`+`BufferPool` 取放，回调内只取放、不跨线程持裸指针。
4. **scheme 分派**：六值经 `TypeRegistry` 无参工厂注册（键名 `screenshot.` 前缀防冲突）；联合构建可覆盖 rhi 三值工厂。
5. **异步守卫**：`submit()` 前判 `is_initialized()`；不自行初始化或关闭线程池。

<a id="6"></a>
## 6. 最小可编译示例

```cpp
#include "CV/capture/screenshot/screenshot.h"
#include <opencv2/imgcodecs.hpp>
#include <cstdio>

int main() {
    using namespace CV::capture::screenshot;
    capture_request request;
    request.scheme = capture_scheme::gdi;
    request.scope  = capture_scope::full();       // 或 capture_scope::for_window(hwnd)
    const auto frame = grab_screenshot(request);
    if (!frame.ok()) {
        std::printf("截图失败: %s\n", frame.error_string().c_str());
        return 1;
    }
    cv::imwrite("screen.bmp", frame.value());     // 预期输出：screen.bmp（BGR）
    std::printf("%dx%d\n", frame.value().cols, frame.value().rows);
    return 0;
}
```

<a id="7"></a>
## 7. 易错点

> 注意：dx12 / opengl / vulkan 三值在本库独立构建下恒返回 unsupported。要启用它们需联合构建 `dswy_cv_screenshot_hook`（T3），不要误判为缺陷。

> 注意：Linux / 非 WIN32 下所有 scheme 均软失败返回 unsupported，且本库不链接 X11；不要指望接口在非 Windows 上真的抓到图。

> 注意：窗口抓取的句柄来自 `WindowManager` 或调用方自管；PrintWindow 对 D3D / 硬件加速窗口常黑屏，本库返回 io_error 而非静默返回黑图，调用方可改用 rhi present 帧路径（联合构建）。

> 注意：异步入口返回无效句柄时说明线程池未初始化。宿主须进程级单源初始化 `runtime::get_pool().init()`；本模块刻意不 `init`/`shut_down`，避免多源初始化竞态。退出阶段偶发 005xc 属线程池与日志模块的历史退出竞态，非本模块引入、对逻辑无影响，勿归因本变更。

> 注意：截图运行产物由测试落 `build/tests/<Release|Debug>/cv/capture/`（已随 `build/` 被 .gitignore 覆盖），目录由 CTest 通过 `DSWY_SCREENSHOT_TEST_OUTPUT` 下发（旧键 `MYLIB_SCREENSHOT_TEST_OUTPUT` 兼容回退），不要写到源码树。
