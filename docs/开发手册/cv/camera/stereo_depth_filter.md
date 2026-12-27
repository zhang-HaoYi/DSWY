# stereo_depth_filter 模块手册

> 模块文件：`include/CV/camera/stereo_depth_filter.h`（header-only，全部 inline，无独立 .cpp）
> 职责：双目视差域无效哨兵统一定义（`CV::kDisparityInvalid = -1000.0f`）与归一化（把 SGBM 的无效像素统一写成哨兵）。
> 交叉链接：[camera_base.md](./camera_base.md)、[stereo_camera.md](./stereo_camera.md)、[../error.md](../error.md)、验收测试 `tests/cv/test_cv_stereo_depth.cpp`。路径自仓库根相对。

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [易错点](#6-易错点)
7. [最小示例](#7-最小示例)

## 1 模块定位

CPU 路径 `stereo_depth_cpu` 的视差直接来自 `cv::StereoSGBM::compute`，SGBM 对无效像素的约定是 `minDisparity - 1`（默认 `min_disparity = 0` 即 -1），经 `convertTo(CV_32F, 1/16)` 之后仍是 -1.0f；GPU 路径使用 `include/CV/gpu/shaders/stereo_depth_shader.h` 的 `k_disp_invalid = -1000.0`。两条路径口径不一致会让视差模式下的消费者把 CPU 的 -1.0 当成合法视差，也会污染后续视差域后处理（导向滤波、加权统计等）的均值。

口径裁定：统一走「CPU 对齐 GPU」，即把 SGBM 的 `minDisparity - 1` 及以下写成 `kDisparityInvalid`。反向做法（让 GPU 用 -1）会让 `-1 x 16 = -16` 与合法负视差的定点值撞车，并动摇 EMA 历史槽的无效标记语义，故不取。

## 2 引入方式与依赖

```cpp
#include "CV/camera/stereo_depth_filter.h"
```

| 依赖 | 说明 |
|---|---|
| `config.hpp` | 导出宏 `DSWY_API`（由各公共头声明区统一引入） |
| `<opencv2/core.hpp>` | `cv::Mat` |
| 无链接依赖 | header-only inline，不产生独立符号 |

## 3 类型定义

无自有类型。常量与函数见 §4。

## 4 API 参考

| 符号 | 签名 | 语义 |
|---|---|---|
| `kDisparityInvalid` | `inline constexpr float kDisparityInvalid = -1000.0f` | 视差域无效哨兵；CPU/GPU 统一口径，有效判据 `> -999.f` |
| `normalize_disparity_sentinel` | `void normalize_disparity_sentinel(cv::Mat& disparity, int min_disparity)` | 就地归一化：把 `<= min_disparity - 1` 的像素写成哨兵 |

函数 `inline` 放头文件的原因：纯小函数、无隐藏状态、无设备依赖，便于无设备单测与后续滤波实现复用。

## 5 行为详解

| 场景 | 行为 |
|---|---|
| `disparity` 为空或类型不是 `CV_32FC1` | 直接返回，不抛异常、不改动像素 |
| 像素值 `<= min_disparity - 1` | 写成 `kDisparityInvalid` |
| 像素值更大 | 保持不变 |
| 已归一化的 Mat 再调用 | 幂等，不改变任何像素（哨兵 -1000.0 低于任何 `min_disparity - 1`） |
| `min_disparity` 为负（如 -8） | 判据用 `<= min_disparity - 1`（-9），不会误伤 -8 到 -1 之间的合法负视差 |

## 6 易错点

- 判据不能用 `<= 0`：`min_disparity` 可配负值，合法负视差会被误判成无效。
- GPU 侧哨兵定义在 `stereo_depth_shader.h` 的 `k_disp_invalid`，与本头 `kDisparityInvalid` 必须保持同值 -1000.0f。
- 米制模式下 `disparity_to_meters` 的 `d <= 0` 判据会吃掉 CPU 的 -1.0，因此该缺陷只在视差模式或视差域后处理中暴露。

## 7 最小示例

```cpp
#include "CV/camera/stereo_depth_filter.h"
#include <opencv2/core.hpp>

void post_process(cv::Mat& disparity, int min_disparity) {
    CV::normalize_disparity_sentinel(disparity, min_disparity);
    // 后续视差域统计/滤波按 CV::kDisparityInvalid 识别无效像素
}
```

验收测试：`tests/cv/test_cv_stereo_depth.cpp`（覆盖哨兵定义与归一化的类型守卫、边界与幂等）。
