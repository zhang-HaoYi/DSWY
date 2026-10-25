# cas_sharpen 模块手册（CPU）

> 模块文件：声明 `include/CV/scaling/cas_sharpen.h`；实现 `src/CV/scaling/cas_sharpen.cpp`
> 职责：单线程 CPU 实现的对比度自适应锐化（3×3 邻域均值 + 锐化 + 可选对比度拉伸）。
> 交叉链接：[scaling_config.md](./scaling_config.md)、[../gpu/shaders/cas_sharpen_shader.md](../gpu/shaders/cas_sharpen_shader.md)、[../gpu/gpu.md](../gpu/gpu.md)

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
| 职责边界 | 只锐化，不改尺寸、不改通道数、不做亮度保持 |
| 与 GPU 版正交 | `gpu::cas_sharpen` 走 `cas_sharpen_shader`，参数夹取区间一致（本文件是其 CPU 参照实现） |
| 设计要点 1 | 算法是 unsharp mask 的简化形式：`out = center + sharpness * (center - avg3x3)`，`avg` 为 3×3 邻域均值（含中心自身） |
| 设计要点 2 | 对比度增强以 127.5 为中点：`val = 127.5 + (val - 127.5) * (1 + contrast * 0.5)` |
| 设计要点 3 | 边界 1 像素圈不处理：输出 `out = img.clone()` 后仅覆盖 `y ∈ [1, height-1)`、`x ∈ [1, width-1)`，最外圈保持原值 |
| 设计要点 4 | 支持 3 通道与 1 通道；其他通道数直接返回 clone（不报错） |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/scaling/cas_sharpen.h"
```

```text
cas_sharpen.h
├── <opencv2/opencv.hpp>
├── #include "mylib/result.hpp"
└── #include "CV/error.h"
```

实现文件额外依赖 `message/print.hpp`。

<a id="3"></a>
## 3. 类型定义

无。命名空间 `CV::scaling`。

<a id="4"></a>
## 4. API 参考

### 4.1 `cas_sharpen`

签名（逐字）：

```cpp
mylib::result<cv::Mat, cv_error> cas_sharpen(
    const cv::Mat& img, float sharpness = 0.0f, float contrast = 0.0f);
```

| 参数 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `img` | `const cv::Mat&` | — | 输入图，1 或 3 通道 |
| `sharpness` | `float` | `0.0f` | 锐化强度，实现内夹取到 `[0, 2]` |
| `contrast` | `float` | `0.0f` | 对比度增益，实现内夹取到 `[0, 1]` |

成功：`cv::Mat`，与输入同尺寸同类型；输出为独立缓冲（`img.clone()` 后覆写）。

失败：

| 失败点 | 返回 | 附带日志 |
|---|---|---|
| `img.empty()` | `empty_input` | `print(MES::_err, "<CV_Scaling> cas_sharpen: 输入图像为空！")` |

其他情形一律成功：

- 夹取后 `sharpness <= 0 && contrast <= 0` → 返回 `img.clone()`（提前退出，不做邻域遍历）。
- 通道数非 1/3 → 返回 `img.clone()`（遍历分支都不进）。
- `height < 3` 或 `width < 3` → 循环 `y ∈ [1, height-1)` 自然不执行，返回原图副本。

处理流程（与实现一致）：

1. 空输入判定。
2. `sharpness = clamp(sharpness, 0, 2)`、`contrast = clamp(contrast, 0, 1)`。
3. 两者皆 `<= 0` → 返回 clone。
4. `out = img.clone()`。
5. 3 通道分支：对每个内部像素取 3×3 邻域和 / 9 得 `avg`，逐通道 `val = center + sharpness * (center - avg)`；`contrast > 0` 时按中点 127.5 拉伸；clamp `[0, 255]` 写入。
6. 1 通道分支：同构逻辑，标量版本。
7. 返回 `out`。

<a id="5"></a>
## 5. 行为详解

| 主题 | 行为 |
|---|---|
| 参数越界 | 静默夹取，不返回 `invalid_param`。传 `sharpness=10` 等价 `2` |
| 负参数 | 夹到 0，等价不锐化；`sharpness=-1, contrast=0` 走"两者皆 ≤0"提前返回 clone |
| 边界 1 像素 | 保持原图值（GPU 版同样最外圈直拷，见 shader 手册） |
| 溢出 | 每通道写回前 clamp `[0,255]`，无 16-bit 中间溢出问题 |
| 精度 | `float` 累加 + `static_cast<uchar>` 截断（非四舍五入）；与 GPU 版 `round` 存在 ±1 级别差异 |
| 深度 | 按 `cv::Vec3b`/`uchar` 访问，`CV_16U`/`CV_32F` 输入会按错误步长解读（未做深度校验）。输入必须是 8U |
| 性能 | 逐像素 `.at<>()` 无 SIMD，1080p 单帧约十毫秒级 |

<a id="6"></a>
## 6. 完整示例

> ⚠️ 以下示例为源码推导，未在本环境运行验证；编译与运行结果以实际工程为准。

```cpp
#include "CV/scaling/cas_sharpen.h"
#include <cstdio>

int main() {
    cv::Mat img(480, 640, CV_8UC3, cv::Scalar(120, 90, 60));
    cv::rectangle(img, {100, 100}, {400, 300}, cv::Scalar(255, 255, 255), 2);

    // ① 典型用法：中等锐化，不带对比度
    auto a = CV::scaling::cas_sharpen(img, 0.8f);
    std::printf("ok=%d size=%dx%d type=%d\n", static_cast<int>(a.ok()),
                a.value().cols, a.value().rows, a.value().type());
    // 预期输出：ok=1 size=640x480 type=16   (CV_8UC3)

    // ② 锐化 + 对比度，参数越界被静默夹取
    CV::scaling::config cfg{3.5f, 2.0f, true, true, 3};   // 实际按 2.0 / 1.0 执行
    auto b = CV::scaling::cas_sharpen(img, cfg.sharpness, cfg.contrast);
    std::printf("clamped ok=%d\n", static_cast<int>(b.ok()));  // 预期输出：clamped ok=1

    // ③ 零强度：等价 clone
    auto c = CV::scaling::cas_sharpen(img);
    std::printf("same=%d\n", static_cast<int>(cv::norm(c.value(), img) == 0));  // 预期输出：same=1
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**这是标准 CAS（AMD Contrast Adaptive Sharpening）吗？**
不是。标准 CAS 会按局部 min/max 自适应计算权重；本实现是固定 3×3 均值差的 unsharp mask，外加可选的全局对比度拉伸。函数名 `cas_sharpen` 是项目内的命名约定。

**为什么我的 16U 图锐化后画面错乱？**
实现按 8U 步长访问像素，深度不是 `CV_8U` 会解读错误。先 `convertTo(dst, CV_8U)`。

**`scale` 里已经会调 CAS，还要单独调吗？**
不需要。`scale(src, w, h, cfg)` 在 `cfg.use_cas && (sharpness>0 || contrast>0)` 时自动叠加。单独调用 `cas_sharpen` 适用于尺寸不变的纯锐化场景。
