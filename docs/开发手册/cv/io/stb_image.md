# stb_image（io）模块手册

> 模块文件：声明 `include/CV/io/stb_image.h`；实现 `src/CV/io/stb_image.cpp`（本文件是 stb 实现宏的**唯一**展开单元）
> 职责：`load_image` / `save_image`，基于 stb_image / stb_image_write 的 `cv::Mat` 读写，不依赖 OpenCV highgui。
> 交叉链接：[../plot/plot.md](../plot/plot.md)、[../error.md](../error.md)、[../README.md](../README.md) §4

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
| 职责边界 | 单文件读写与通道/深度转换；不做批量、不做缩略图、不管 DPI |
| 与 `cv::imread` 的正交 | 本模块走 stb，支持格式由 stb 决定（读：jpg/png/bmp/gif/tga/psd/hdr/pic；写：png/jpg/bmp），可避开 highgui 依赖 |
| 设计要点 1 | 内存边界做 BGR↔RGB 翻转：stb 输出 RGB/RGBA，OpenCV 约定 BGR/BGRA |
| 设计要点 2 | `src/CV/io/stb_image.cpp` 里 `#define STB_IMAGE_IMPLEMENTATION` / `#define STB_IMAGE_WRITE_IMPLEMENTATION` 后 include 第三方头；这两个宏在整个仓库只能展开一次，其他文件只 include 声明头 |
| 设计要点 3 | 读入时先直接用 stb 缓冲构造 `cv::Mat`（零拷贝视图）再 `clone()`，随后 `stbi_image_free` |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/io/stb_image.h"     // "CV/cv.h" 已含
```

```text
include/CV/io/stb_image.h
├── <string> / <filesystem> / <opencv2/core.hpp>
├── #include "CV/error.h"
└── #include "mylib/result.hpp"
```

实现文件 `src/CV/io/stb_image.cpp` 额外 include（尖括号，走 include 根目录）：

```text
<stb_image.h>          → include/stb_image.h         （实现宏展开）
<stb_image_write.h>    → include/stb_image_write.h   （实现宏展开）
"CV/io/stb_image.h"    → 本模块声明头
<opencv2/core.hpp> / <opencv2/imgproc.hpp>           → 通道翻转与深度转换
<stdexcept> / <system_error> / <cstring> / <cctype> / <algorithm> / <filesystem>
```

链接目标：`mylib_CV`（stb 头文件库，无额外链接依赖）。

<a id="3"></a>
## 3. 类型定义

无。命名空间 `CV::io`。

<a id="4"></a>
## 4. API 参考

### 4.1 `load_image`

签名（逐字）：

```cpp
mylib::result<cv::Mat, cv_error> load_image(
    const std::filesystem::path& path, int desired_channels = 4);
```

| 参数 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `path` | `const std::filesystem::path&` | — | 文件路径（转 `std::string` 传给 stb） |
| `desired_channels` | `int` | `4` | `0` = 保持原始通道数；`3` = 强制 RGB；`4` = 强制 RGBA |

成功：`cv::Mat`，`CV_8UC(actual_channels)`，BGR/BGRA 语义。
失败：

| 失败点 | 返回 | message |
|---|---|---|
| `path.string()` 为空 | `invalid_param` | "路径为空" |
| `stbi_load` 返回 null | `io_failure` | `"加载图片失败: <path> (<stbi_failure_reason()>)"` |

处理流程（与实现一致）：

1. `path_str = path.string()`；空 → 失败。
2. `stbi_load(path_str, &w, &h, &channels, desired_channels)`；null → `io_failure`，携带 `stbi_failure_reason()`（无则"未知错误"）。
3. `actual_channels = (desired_channels > 0) ? desired_channels : channels`；`cv_type = CV_8UC(actual_channels)`。
4. 以 stb 缓冲直接构造 `cv::Mat mat(h, w, cv_type, data, AUTO_STEP)`（视图）。
5. `result = mat.clone()` → `stbi_image_free(data)`。
6. 通道翻转：`actual_channels == 3` → `COLOR_RGB2BGR`；`== 4` → `COLOR_RGBA2BGRA`；其他（1、2 等）不翻转。
7. 返回 `result`。

> ⚠️ 默认值是 **4 通道**（BGRA）。若源图是 jpg（3 通道），结果会变成 4 通道 BGRA（alpha 由 stb 填 255）。要与 `cv::imread` 默认行为一致请显式传 `3`，或传 `0` 保留原通道数。

> ⚠️ `desired_channels` 传 1 时 stb 转灰度，但第 6 步不做翻转（灰度无通道顺序问题），结果 `CV_8UC1`。

> ⚠️ 非 Windows 平台的中文路径依赖 `path.string()` 的 narrow 结果；Windows 下 `std::filesystem::path::string()` 返回 UTF-8 `char` 串，stb 内部按平台 ANSI 打开文件——源码注释提到 `stbi_convert_wchar_to_utf8` 但未使用，含非 ASCII 路径时建议先实测。

### 4.2 `save_image`

签名（逐字）：

```cpp
mylib::result<bool, cv_error> save_image(
    const cv::Mat& image, const std::filesystem::path& path);
```

| 参数 | 说明 |
|---|---|
| `image` | 必须 3 或 4 通道；深度非 8U 时做饱和转换 |
| `path` | 由扩展名决定编码器，大小写不敏感 |

成功：`true`。

失败：

| 失败点 | 返回 | message |
|---|---|---|
| `image.empty()` | `empty_input` | "保存图片失败: 输入 Mat 为空" |
| 通道数非 3/4 | `invalid_param` | "保存图片失败: 仅支持 3/4 通道, 实际通道数 N" |
| 扩展名非 `.png/.jpg/.jpeg/.bmp` | `invalid_param` | "保存图片失败: 不支持的格式 \"ext\"（仅支持 png/jpg/jpeg/bmp）" |
| `path.string()` 为空 | `invalid_param` | "保存图片失败: 路径为空" |
| 创建父目录失败（`error_code`） | `io_failure` | "保存图片失败: 创建目录 <dir> 失败 (<ec.message()>)" |
| stb 写函数返回 0 | `io_failure` | "保存图片失败: <path>" |

处理流程（与实现一致）：

1. 空 Mat → 通道数 → 扩展名 → 路径字符串，四项校验按此顺序。
2. `parent = path.parent_path()`；非空则 `create_directories(parent, ec)`，`ec` 置位即失败。
3. 深度转换：`image.depth() != CV_8U` → `convertTo(converted, CV_MAKETYPE(CV_8U, channels))`（饱和转换）；否则直接引用。
4. 通道翻转：3 通道 `COLOR_BGR2RGB`，4 通道 `COLOR_BGRA2RGBA`。
5. 连续性兜底：`rgb.isContinuous() ? rgb : rgb.clone()`。
6. 按扩展名分派：`.png` → `stbi_write_png(path, w, h, comp, data, stride)`；`.bmp` → `stbi_write_bmp(path, w, h, comp, data)`（**不传 stride**）；`.jpg`/`.jpeg` → `stbi_write_jpg(path, w, h, comp, data, 95)`（质量固定 95）。
7. 返回码非 0 → `io_failure`；否则 `success(true)`。

> ⚠️ `stbi_write_bmp` 的签名不含 stride 参数。若输入是 ROI（非连续）Mat，第 5 步的 `clone()` 保证连续；这一步是关键保护，任何绕过 clone 的改动都会导致 BMP 图像错位。

> ⚠️ jpg 质量硬编码 95，`save_image` 不接受质量参数。要低码率请自行用 `cv::imwrite`。

> ⚠️ 通道数 4 存 jpg/bmp 时 stb 会写 4 分量 BMP/带 alpha 的 jpg（jpg 标准无 alpha，stb 内部按 comp 传参处理，输出可能不被查看器接受）。稳妥做法：存 jpg 前先降到 3 通道。

<a id="5"></a>
## 5. 行为详解

| 主题 | 行为 |
|---|---|
| 支持读格式 | 由 stb_image 决定：jpg / png / bmp / gif / tga / psd / hdr / pic。`desired_channels` 只能传 0、1、3、4（其他值由 stb 定义为按原通道返回） |
| 支持写格式 | png / jpg / jpeg / bmp（扩展名判定，不看内容） |
| 16-bit PNG | 深度转换后按 `CV_8UC(channels)` 解读，stb_image 读 16-bit 时 `req_comp` 模式下会降为 8 位（stb 行为） |
| 深度 | 返回恒为 `CV_8U` |
| 中文路径 | 见 §4.1 提示，Windows 下未做 wide→utf8 显式处理 |
| 大文件 | 一次性载入内存，无分块 |
| `io_failure` 来源 | 本枚举在 CV 分支的唯一使用点就是本模块（见 [../error.md](../error.md) §3） |

<a id="6"></a>
## 6. 完整示例

```cpp
#include "CV/io/stb_image.h"
#include <cstdio>

int main() {
    cv::Mat img(480, 640, CV_8UC3, cv::Scalar(20, 80, 200));   // BGR
    cv::rectangle(img, {50, 50}, {300, 250}, cv::Scalar(255, 255, 255), -1);

    // ① 存 PNG（3 通道 → BGR2RGB 后写盘）
    auto s = CV::io::save_image(img, "out/shot.png");
    std::printf("save ok=%d\n", static_cast<int>(s.ok()));      // 预期输出：save ok=1

    // ② 读回，保持原通道数（0），避免默认 4 通道
    auto l = CV::io::load_image("out/shot.png", 0);
    if (l.ok())
        std::printf("load %dx%d ch=%d\n", l.value().cols,
                    l.value().rows, l.value().channels());      // 预期输出：640x480 ch=3

    // ③ 用默认参数读 → BGRA 4 通道
    auto l4 = CV::io::load_image("out/shot.png");
    std::printf("default ch=%d\n", l4.value().channels());      // 预期输出：default ch=4

    // ④ 错误处理范式
    auto bad = CV::io::load_image("no/such/file.png", 3);
    if (!bad.ok())
        std::printf("code=%d msg=%s\n",
                    static_cast<int>(bad.error()), bad.message().c_str());
    // 预期：code=5 msg=加载图片失败: no/such/file.png (Failed to open input file.)

    cv::Mat gray(100, 100, CV_8UC1);
    auto b2 = CV::io::save_image(gray, "x.bmp");
    std::printf("gray save: %s\n", CV::cv_error_message(b2.error()));  // 预期输出：无效参数
    return 0;
}
```

> 未运行验证：`stbi_failure_reason()` 的具体文案与 PNG 读写往返结果依据 stb 文档与本仓库实现推导，未在本环境编译执行。

<a id="7"></a>
## 7. 常见问题

**读回来的图颜色通道反了（红蓝互换）？**
说明你按 BGR 假设处理了一张实际是 RGB 的图，或跳过了本模块的翻转。`load_image` 已做 RGB→BGR，返回值就是 OpenCV 惯用 BGR；若你自己再用 `cv::imread` 混读，两者结果一致但不要二次翻转。

**为什么读 jpg 得到 4 通道？**
默认 `desired_channels = 4`。传 `3` 或 `0`。

**能不能存 webp/tiff？**
本模块写路径只分派 png/jpg/bmp。webp/tiff 可读不可写（`HashLibrary::is_image_file` 允许它们的扩展名，与本模块写能力无关）。

**其他文件也 include 了 `<stb_image.h>`，会不会重复定义？**
只要不重复 `#define STB_IMAGE_IMPLEMENTATION` 就安全。本仓库只在 `src/CV/io/stb_image.cpp` 定义该宏。

## 附：跨模块的实现展开冲突

| 展开位置 | 库目标 | 宏 |
|---|---|---|
| `src/CV/io/stb_image.cpp` | `mylib_CV` | `STB_IMAGE_IMPLEMENTATION` + `STB_IMAGE_WRITE_IMPLEMENTATION` |
| `src/ui_rhi/stb_impl.cpp` | `mylib_ui_rhi` | `STB_IMAGE_IMPLEMENTATION` + `STB_TRUETYPE_IMPLEMENTATION` |

两处都展开 `STB_IMAGE_IMPLEMENTATION`，而 stb_image 的公开函数默认非 static（`STBIDEF`）。两个静态库若被同一可执行文件同时链接，可能触发符号重复（MSVC 下 `LNK2005`）。静态库的按需抽取特性使该冲突并非必然发生，取决于最终链接了哪些目标文件。

> 待确认：本次编写未做全量构建验证（工作区内 build 目录属既有构建产物，不在本次授权操作范围）。若你遇到 stb 相关 `LNK2005`，先检查可执行目标是否同时依赖 `mylib_CV` 与 `mylib_ui_rhi`，再考虑保留一处展开（例如把 `src/CV/io/stb_image.cpp` 的读实现改为引用 ui_rhi 侧，或反之）。
