# scaling_config 模块手册

> 模块文件：`include/CV/scaling/scaling_config.h`（header-only struct，无对应 `.cpp`）
> 职责：定义 `CV::scaling::config`，缩放与锐化管线的参数载体。
> 交叉链接：[image_scaling.md](./image_scaling.md)、[lanczos.md](./lanczos.md)、[cas_sharpen.md](./cas_sharpen.md)、[../gpu/gpu_backend.md](../gpu/gpu_backend.md)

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
| 职责边界 | 只有 5 个字段，无方法、无校验函数；参数合法性由各消费方在运行时自行处理 |
| 消费者 | `CV::scaling::scale` / `scale_by_ratio`（Mat 层 + 模板层）、`CV::gpu::upscale` / `upscale_by_ratio` / `cas_sharpen`、`GpuBackend::upscale` / `cas_sharpen` |
| 设计要点 1 | 默认值组合是"放大 + 锐化都开但强度为 0"：`use_lanczos=true`、`use_cas=true`、`sharpness=0`、`contrast=0`。默认配置下 CAS 分支不触发（见 §5） |
| 设计要点 2 | CPU 与 GPU 共用同一 struct，`GPU::cas_sharpen` 对 `sharpness`/`contrast` 的夹取区间与 CPU 一致（0..2 / 0..1） |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/scaling/scaling_config.h"   // 通常经 image_scaling.h 引入
```

无外部依赖（不含 OpenCV、不含 error.h）。命名空间：`CV::scaling`。

<a id="3"></a>
## 3. 类型定义

### 3.1 `struct config`（逐字抄源码）

```cpp
struct config {
    float sharpness = 0.0f;
    float contrast = 0.0f;
    bool use_lanczos = true;
    bool use_cas = true;
    int lanczos_window = 3;
};
```

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `sharpness` | `float` | `0.0f` | CAS 锐化强度。消费方夹取到 `[0, 2]`；`<=0` 视为不锐化 |
| `contrast` | `float` | `0.0f` | CAS 对比度增益。消费方夹取到 `[0, 1]`；`<=0` 视为不增强 |
| `use_lanczos` | `bool` | `true` | `true` 走 Lanczos 上采样；`false` 走 `cv::resize(..., INTER_CUBIC)` |
| `use_cas` | `bool` | `true` | 是否允许在缩放后叠加 CAS 锐化。还需 `sharpness>0` 或 `contrast>0` 才实际执行 |
| `lanczos_window` | `int` | `3` | Lanczos 核窗口 a（每轴采样 `2*window` 个邻域）。头文件未做校验，取值直接影响核函数（见下） |

> ⚠️ `lanczos_window <= 0` 时 `lanczos_kernel` 中的 `std::abs(x) >= window` 判定与 `sin(pi_x / window)` 会出现退化或除零，CPU 与 GPU 路径都不做兜底。有效取值从 1 起，常用 3（Lanczos3）。

> ⚠️ 结构体没有 `interpolation` 或 `dst_channels` 之类的字段：目标通道数由源图决定，输出与源图 `type()` 相同。

<a id="4"></a>
## 4. API 参考

无函数。聚合初始化与逐字段赋值均可：

```cpp
CV::scaling::config cfg;                  // 全默认
cfg.sharpness = 0.5f;                     // 只加锐化
CV::scaling::config cfg2{0.5f, 0.2f, true, true, 3};   // 顺序即声明顺序
```

<a id="5"></a>
## 5. 行为详解

各消费方对同一字段的处理差异（依据实现核对）：

| 字段 | `scaling::scale`（Mat 层） | `scaling::scale`（模板层） | `gpu::upscale` | `gpu::cas_sharpen` |
|---|---|---|---|---|
| `use_lanczos` | 决定 Lanczos 还是 INTER_CUBIC | 同左 | 忽略（GPU 放大恒为 Lanczos 着色器） | 不涉及 |
| `lanczos_window` | 下传给 `lanczos()` | 同左 | 下传给着色器 push constant（`1_4=window_size`） | 不涉及 |
| `use_cas` | 参与判定（`src`/`dst` 同尺寸分支不看该字段） | 同左 | 忽略 | 不涉及（本函数只管锐化） |
| `sharpness`/`contrast` | `>0` 才执行 CAS；`cas_sharpen` 内再夹取 | 同左 | 忽略（GPU upscale 不做锐化叠加） | 夹取到 `[0,2]`/`[0,1]`；两者皆 `<=0` 时 CPU 返回 clone、GPU 返回空 Mat |

`scale` 的"源尺寸 == 目标尺寸"特殊分支（两处实现都有）：

1. `sharpness <= 0 && contrast <= 0` → 直接返回 `src.clone()`（模板层）/ `src.clone()`（Mat 层）。
2. 否则只跑 `cas_sharpen`，跳过所有缩放逻辑。

> 💡 想"只做锐化不改尺寸"，用同尺寸调用 `scale` 或直接用 `cas_sharpen` 都行；GPU 侧只能走 `gpu::cas_sharpen`，它没有回退。

<a id="6"></a>
## 6. 完整示例

> ⚠️ 以下示例为源码推导，未在本环境运行验证；编译与运行结果以实际工程为准。

```cpp
#include "CV/scaling/image_scaling.h"
#include <cstdio>

int main() {
    cv::Mat src = cv::Mat::zeros(540, 960, CV_8UC3);

    CV::scaling::config cfg;
    cfg.sharpness = 0.6f;          // 适度锐化
    cfg.contrast = 0.15f;          // 轻微对比拉伸
    cfg.lanczos_window = 3;        // Lanczos3

    auto r = CV::scaling::scale(src, 1920, 1080, cfg);
    std::printf("ok=%d %dx%d\n", static_cast<int>(r.ok()),
                r.value().cols, r.value().rows);      // 预期输出：ok=1 1920x1080

    // 关闭 Lanczos 改走 OpenCV 三次插值（更快、边缘略软）
    CV::scaling::config cub{};
    cub.use_lanczos = false;
    auto r2 = CV::scaling::scale(src, 1920, 1080, cub);
    std::printf("cubic ok=%d\n", static_cast<int>(r2.ok()));   // 预期输出：cubic ok=1
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**默认 config 会锐化吗？**
不会。`sharpness` 与 `contrast` 默认 0，`use_cas=true` 但 `scale` 内的执行条件是 `use_cas && (sharpness>0 || contrast>0)`。

**`lanczos_window=2` 和 `=3` 的实际差别在哪？**
CPU 侧：每轴采样点数从 4 变 6（循环 `ky/kx` 上界为 `2*window`），邻域更大、更慢、振铃更明显。GPU 侧：着色器同样按 `window_size` 遍历 `2*window` 邻域。

**GPU upscale 会应用 `sharpness` 吗？**
不会。`GpuBackend::upscale` 只跑 Lanczos 着色器；锐化要单独调 `gpu::cas_sharpen`（见 [../gpu/gpu.md](../gpu/gpu.md)）。
