# screenshot_hook 模块手册

> 适用范围：`include/CV/capture/screenshot_hook/` 与 `src/CV/capture/screenshot_hook/`，目标 `mylib_cv_screenshot_hook`（联合聚合 STATIC 库）。
> 职责：CV 与 rhi::hook 联合截图统一入口——同一 `grab_screenshot` API 传不同 `capture_scheme` 即切换 gdi/gdi_plus/bitblt/dx12/opengl/vulkan 六值；系统三值保持 T1 内置实现，rhi 三值经覆盖工厂调 rhi present 钩子抓帧转 cv::Mat（BGR）。
> 交叉链接：[screenshot.md](./screenshot.md)、[../../rhi/hook/rhi_hook.md](../../rhi/hook/rhi_hook.md)、[../README.md](../README.md)、验收测试 `tests/cv/capture/test_cv_screenshot_hook.cpp`。

目录：

1. [模块定位](#1)
2. [文件清单与依赖](#2)
3. [统一 API 与分派](#3)
4. [context 注入与覆盖工厂](#4)
5. [行为详解](#5)
6. [最小可编译示例](#6)
7. [易错点](#7)

<a id="1"></a>
## 1. 模块定位

| 项 | 说明 |
|---|---|
| 职责边界 | 聚合链接 T1 的 `mylib_cv_screenshot` 与 T2 的 `mylib_rhi_hook`，自身不写业务桥接逻辑（C9）；六 scheme 经同一 `TypeRegistry` 分派 |
| 目标名 | `mylib_cv_screenshot_hook`，经 `mylib_add_library(NAME cv_screenshot_hook TYPE STATIC)` 创建，遵循 C1 `mylib_` 前缀 |
| 命名 | 命名空间 `CV::capture::screenshot_hook`；蛇形小写函数与大驼峰类型；成员无（聚合入口无状态类） |
| 返回值 | `mylib::result<cv::Mat>`，失败码为 `mylib::error_code`（unsupported / internal_error 等） |
| 颜色约定 | 输出 `cv::Mat` 为 `CV_8UC3` BGR；rhi 原生像素 BGRA（DX12）/ RGBA（GL）按 backend 转 BGR |
| 平台 | 联合构建下六值均可选；`RHI_HOOK_ENABLE=0`（Release / MYLIB_DEBUG_LAYER=OFF）时 rhi 三值走软失败分支，编译不依赖钩子符号 |

<a id="2"></a>
## 2. 文件清单与依赖

| 路径 | 归属 | 说明 |
|---|---|---|
| `include/CV/capture/screenshot_hook/screenshot_hook.h` | 公共头 | 统一转发入口、`set_active_context` / `get_active_context`、`install_rhi_overrides` |
| `src/CV/capture/screenshot_hook/screenshot_hook.cpp` | 实现 TU | 覆盖工厂安装、context 注入、rhi 抓帧转 cv::Mat、`#if RHI_HOOK_ENABLE` 门控 |
| `src/CV/capture/screenshot_hook/CMakeLists.txt` | 构建 | `mylib_cv_screenshot_hook` 目标定义，聚合链接两库 + runtime 三库 |
| `tests/cv/capture/test_cv_screenshot_hook.cpp` | 测试 | debug::test 验收，注册 CTest |

依赖（显式直接链接，不经伞状、不 find_package 传递 runtime）：

| 依赖 | 用途 |
|---|---|
| `mylib_cv_screenshot` | T1 系统截图实现与 `strategy_registry` / `grab_screenshot` 统一分派 |
| `mylib_rhi_hook` | T2 present 钩子：`install_default_hook` / `capture_present_frame` |
| `mylib_runtime` | 线程池（异步由 T1 入口承载）、`get_pool().is_initialized()` 守卫 |
| `mylib_runtime_memory` | `MemoryToken` + `BufferPool`（经 T1/T2 传递） |
| `mylib_runtime_registry` | `TypeRegistry` 按 scheme 覆盖无参工厂（键名带 `screenshot.` 前缀） |
| OpenCV 4.x | `cv::Mat`；缺失时宏 `MYLIB_CV_HAS_OPENCV=0`，rhi 抓帧分支返回 unsupported |

<a id="3"></a>
## 3. 统一 API 与分派

| API | 说明 |
|---|---|
| `grab_screenshot(const capture_request&)` | 与 T1 同签名的转发入口；先确保覆盖工厂已安装，再走 `screenshot::grab_screenshot` 由 `TypeRegistry` 分派 |
| `grab_screenshot(capture_scheme, const capture_scope&)` | 便捷重载，直接指定 scheme 与范围 |
| `grab_screenshot_with_context(scheme, scope, ctx)` | 先把 `ctx` 注入进程槽，再走同一分派入口；系统三值忽略 `ctx` |
| `install_rhi_overrides()` | 幂等安装 dx12/opengl/vulkan 覆盖工厂（`overwrite=true`），首次 `grab_screenshot` 自动调用 |
| `rhi_overrides_installed()` | 查询覆盖工厂是否已安装 |
| `set_active_context` / `get_active_context` | 进程级 `rhi::context*` 注入槽的读写（原子快照） |
| `next_frame_number()` | 单调帧号源，供覆盖工厂抓帧透传 |

六 scheme 分派路径：

| scheme | 工厂来源 | 行为 |
|---|---|---|
| gdi / gdi_plus / bitblt | T1 内置（联合构建保留） | PrintWindow / 窗口 DC BitBlt 直取，全屏取屏幕 DC |
| dx12 / opengl / vulkan | T3 覆盖（本库安装） | 从注入槽取 `context*`，安装默认钩子后 `capture_present_frame` 抓帧转 BGR |

<a id="4"></a>
## 4. context 注入与覆盖工厂

`TypeRegistry` 工厂无参，配置参数须经 setter / 上下文注入（方案风险节）。本库参照 `rhi::active_device` 的服务定位器范式建立进程级 `context*` 注入槽：

| 步骤 | 动作 |
|---|---|
| ① 注入 | `set_active_context(ctx)` 原子写入当前 `rhi::context*`（`grab_screenshot_with_context` 自动完成） |
| ② 安装覆盖 | `install_rhi_overrides()` 把 dx12/opengl/vulkan 三键注册为无参工厂（`overwrite=true`） |
| ③ 分派 | `grab_screenshot(scheme, scope)` 经 `TypeRegistry` 取出覆盖工厂并调用 |
| ④ 抓帧 | 覆盖工厂从注入槽读 `ctx`，按 scheme 映射 `backend_type`，`install_default_hook` + `capture_present_frame` |
| ⑤ 转换 | `frame_capture.pixels`（BGRA/RGBA 8 位）逐行转 `CV_8UC3` BGR `cv::Mat` |

`RHI_HOOK_ENABLE=0` 关闭态：步骤④、⑤整段 `#if` 剔除，覆盖工厂仍注册但返回 unsupported，不引用钩子符号。

<a id="5"></a>
## 5. 行为详解

1. **聚合链接（C9）**：本库只写「安装覆盖 + 转发入口」，不重写系统截图也不重写钩子抓帧逻辑；系统三值委托 T1，rhi 三值委托 T2。
2. **范围正交**：`capture_scope` 与 scheme 正交；rhi 三值的窗口范围语义由传入 `context` 绑定的 present 帧提供（不先抓全屏再裁剪），全屏为默认。
3. **依赖单向**：CV → rhi_hook，rhi 不反向依赖 CV；本库经聚合链接实现单向引用。
4. **关闭态软失败**：Release / `MYLIB_DEBUG_LAYER=OFF` 下钩子整头为空，rhi 三值返回 unsupported 且编译通过；system 三值不受影响。
5. **帧号透传**：每次覆盖工厂抓取前调用 `next_frame_number()` 生成单调帧号，透传到 `frame_capture.frame_number`。

<a id="6"></a>
## 6. 最小可编译示例

```cpp
#include "CV/capture/screenshot_hook/screenshot_hook.h"
#include <opencv2/imgcodecs.hpp>
#include <cstdio>

int main() {
    using namespace CV::capture::screenshot;
    using namespace CV::capture::screenshot_hook;

    // 系统三值：无需 context，行为同 T1。
    const auto shot = grab_screenshot(capture_scheme::gdi,
                                      capture_scope::full());
    if (!shot.ok()) {
        std::printf("截图失败: %s\n", shot.error_string().c_str());
        return 1;
    }
    cv::imwrite("screen.bmp", shot.value());   // 预期输出：screen.bmp（BGR）

    // rhi 三值：注入已初始化的 rhi::context*，经 present 钩子抓帧。
    // rhi::context* ctx = ...;  // 由宿主创建并 initialize()
    // const auto frame = grab_screenshot_with_context(
    //     capture_scheme::dx12, capture_scope::full(), ctx);
    // if (frame.ok()) cv::imwrite("dx12.bmp", frame.value());
    return 0;
}
```

预期输出：`screen.bmp`（BGR 图像）；dx12 分支在注入有效上下文且后端已注册时输出 `dx12.bmp`，否则返回 unsupported。

<a id="7"></a>
## 7. 易错点

> 注意：rhi 三值在独立 `mylib_cv_screenshot` 构建下恒返回 unsupported。必须链接聚合库 `mylib_cv_screenshot_hook` 才启用，不要误判为缺陷。

> 注意：`RHI_HOOK_ENABLE=0`（Release / MYLIB_DEBUG_LAYER=OFF）下钩子整头为空，rhi 三值走软失败分支返回 unsupported，编译不会失败；若需要 rhi 抓帧须以 Debug / MYLIB_DEBUG_LAYER=ON 构型构建。

> 注意：覆盖工厂无参，`context*` 必须经 `set_active_context` 或 `grab_screenshot_with_context` 注入；直接调 T1 的 `screenshot::grab_screenshot(dx12, ...)` 不会自动安装本库覆盖工厂，故不会启用 rhi 抓帧。

> 注意：未注入 `context*` 时 rhi 三值返回 unsupported，注入空指针等价于清空槽；`install_default_hook` 对未注册后端或 Vulkan 恒返回 false，也走软失败。

> 注意：日志与线程池退出阶段偶发 005xc 属线程池与日志模块的历史退出竞态，偶发、无法避免、发生在程序最终退出且所有逻辑已结束后、对逻辑无影响，非本变更引入、不归因本变更。
