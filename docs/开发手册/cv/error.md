# error 模块手册

> 模块文件：声明 `include/CV/error.h`（header-only，全部实现内联在头文件中，无对应 `.cpp`）
> 职责：定义 CV 分支统一的错误枚举 `cv_error` 与描述函数 `cv_error_message`。
> 交叉链接：分支总览 [README.md](./README.md) §4 公共约定；返回值包装为 `mylib::result<T, E>`（`include/mylib/result.hpp`）。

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
| 职责边界 | 只提供错误码与中文描述；不负责日志输出（日志走 `message/print.hpp`），不负责 result 包装本身（在 `mylib/result.hpp`） |
| 消费者 | 除 `camera/`（返回 `bool`）与 `gpu/`（返回裸 `cv::Mat`/空值判失败）外，CV 全部处理函数都以 `mylib::result<T, cv_error>` 返回 |
| 设计要点 1 | `success = 0` 显式赋值，其余按声明顺序自增，故枚举整数值即声明序（1..8），落盘/跨 ABI 时不要把整数当作稳定协议 |
| 设计要点 2 | `cv_error_message` 用 `switch` 覆盖 8 个错误值 + `default` 分支返回"未知错误"，`success` 走 default（即 `cv_error_message(cv_error::success)` 返回 `"未知错误"`） |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/error.h"     // 通常无需单独引入，"CV/cv.h" 已含
```

内部引入树：

```text
error.h
└── #include "../../mylib/result.hpp"  → include/mylib/result.hpp
```

> 头文件 include 了 `result.hpp`，但自身声明并不使用 `result`（只有枚举与 inline 函数）；这层依赖是为让下游 `#include "CV/error.h"` 后能直接书写 `mylib::result<T, cv_error>`。

<a id="3"></a>
## 3. 类型定义

### 3.1 `enum class cv_error`（逐字抄自源码）

| 枚举值 | 整数值 | 描述（`cv_error_message` 返回值） | 典型触发场景（依据源码检索） |
|---|---|---|---|
| `success` | 0 | "未知错误"（走 default） | 成功态；不应传入描述函数 |
| `empty_input` | 1 | "空输入" | 传入空 `cv::Mat`：`scaling::scale/lanczos/cas_sharpen/downscale`、`interpolation` 各函数、`algo::orb_detect_*`/`OrbDetector`、`felzenszwalb`（空或通道≠3）、`plot` 各图数据为空、`io::save_image` 空 Mat、`hash` 相关 |
| `invalid_param` | 2 | "无效参数" | 目标尺寸 ≤0、缩放比例非法（`downscale` 要求 (0,1)）、插帧倍率 <2、`time_ratio` 越界（部分场景）、plot 的 `width/height/margin` 非法与 x/y 数量不匹配、`orb_match_flann` 描述子非 CV_8U、`io` 路径/格式不支持、`felzenszwalb` 图像深度非 8U/32F |
| `gpu_failure` | 3 | "GPU操作失败" | **CPU 光流路径也在用**：`interpolation::compute_optical_flow` 失败、`generate_intermediate` 运动补偿失败、模板层 `interpolate_adaptive` 光流计算失败——名字带 gpu 但当前全部触发点在 CPU Farneback 路径 |
| `device_not_found` | 4 | "设备未找到" | **当前 CV 源码无任何返回点**（相机失败路径返回 `bool false`），保留给后续 API 统一 |
| `io_failure` | 5 | "IO操作失败" | 仅 `io::load_image`/`save_image`：stb 加载失败、创建父目录失败、stb 写文件失败 |
| `not_initialized` | 6 | "未初始化" | **当前无返回点**（`CameraBase::start` 未初始化时打日志返回 false） |
| `already_initialized` | 7 | "已初始化" | **当前无返回点**（`RgbCamera::init` 重复初始化打日志返回 false） |
| `platform_unsupported` | 8 | "平台不支持" | **当前无返回点**（GPU 后端不可用返回空 Mat，不返回错误码） |

### 3.2 描述函数签名

```cpp
inline const char* cv_error_message(cv_error e);
```

<a id="4"></a>
## 4. API 参考

### 4.1 `cv_error_message`

| 参数 | 类型 | 说明 |
|---|---|---|
| `e` | `cv_error` | 错误码 |

返回：静态字符串字面量（中文），生命周期与程序同长，无需释放。

处理流程（与实现一致）：

1. `switch` 精确匹配 8 个非 success 枚举值 → 返回对应中文串。
2. 其余（含 `success`）→ `default` 返回 `"未知错误"`。

失败值：本函数不会失败、不返回 `nullptr`。

> ⚠️ `cv_error_message(cv_error::success)` 返回"未知错误"而非"成功"。打印前须先判 `result::ok()`，或用 `result::message()` 取调用方附带的具体描述。

<a id="5"></a>
## 5. 行为详解

| 失败点 | 返回 | 说明 |
|---|---|---|
| 空输入 | `empty_input` | 多数函数同时 `print(MES::_err, ...)`；`plot`/`interpolation` 部分路径仅返回不带日志 |
| 参数非法 | `invalid_param` | 数值边界（尺寸、比例、倍率、格式）统一归此类 |
| 光流/补偿失败 | `gpu_failure` | CPU 路径的 Farneback 失败也用它；看到"GPU操作失败"不代表走了 GPU |
| 文件读写失败 | `io_failure` | 仅 `io/`；`hash` 的落盘失败（如 `ofstream` 打不开）是静默 return，不产生错误码 |
| 相机/设备失败 | `bool false` | `camera/` 不使用本枚举 |
| GPU 算子失败 | 空 `cv::Mat` / 空 `vector` | `gpu/` 不使用本枚举 |

`result` 的双通道：`failure(E)` 的第二个参数 `msg` 可选。

- 带 msg：`r.message()` 返回该文本（通常更具体，如 "插帧倍率必须 >= 2"）。
- 不带 msg：`r.message()` 为空串，此时用 `cv_error_message(r.error())` 补描述。

<a id="6"></a>
## 6. 完整示例

> ⚠️ 以下示例为源码推导，未在本环境运行验证；编译与运行结果以实际工程为准。

```cpp
#include "CV/cv.h"
#include <cstdio>

int main() {
    cv::Mat empty;
    auto r = CV::scaling::scale(empty, 100, 100);          // ① 触发 empty_input
    if (!r.ok()) {
        std::printf("code=%d msg=%s\n",
                    static_cast<int>(r.error()),
                    CV::cv_error_message(r.error()));      // 预期输出：code=1 msg=空输入
    }

    cv::Mat img = cv::Mat::zeros(10, 10, CV_8UC3);
    auto r2 = CV::scaling::scale(img, 0, 100);             // ② 触发 invalid_param
    std::printf("%s\n", CV::cv_error_message(r2.error())); // 预期输出：无效参数

    // ③ 推荐范式：先 message()（具体），空则回退枚举描述（通用）
    auto r3 = CV::interpolation::interpolate(img, img, 1);
    if (!r3.ok()) {
        const char* m = r3.message().empty()
            ? CV::cv_error_message(r3.error())
            : r3.message().c_str();
        std::printf("插帧失败: %s\n", m);                  // 预期输出：插帧失败: 插帧倍率必须 >= 2
    }
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**`gpu_failure` 是不是说明我用了 GPU？**
不是。当前 CV 源码中 `gpu_failure` 的全部返回点都在 CPU 光流路径（`CV/interpolation/frame_interpolation.*`）。GPU 后端失败返回空 `cv::Mat`，根本不产生错误码。

**为什么 `HashDatabase::save()` 磁盘写失败也不报错？**
`save()` 返回 `void`；`save_binary` 在 `ofstream` 打不开时直接 `return`。判断持久化成败需自行校验文件存在或大小。

**`device_not_found`/`not_initialized`/`already_initialized`/`platform_unsupported` 什么时候会返回？**
当前 CV 源码中没有任何返回点，属预留值。相机与平台的失败信号形式分别是 `bool false` 与空 Mat。
