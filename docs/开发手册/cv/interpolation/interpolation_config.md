# interpolation_config 模块手册

> 模块文件：`include/CV/interpolation/interpolation_config.h`（header-only struct，无对应 `.cpp`）
> 职责：定义 `CV::interpolation::config`，帧插值管线（CPU Farneback + GPU 块匹配）的参数载体。
> 交叉链接：[frame_interpolation.md](./frame_interpolation.md)、[scene_change_detect.md](./scene_change_detect.md)、[../gpu/gpu.md](../gpu/gpu.md)、[../gpu/gpu_backend.md](../gpu/gpu_backend.md)、[../gpu/shaders/optical_flow_shader.md](../gpu/shaders/optical_flow_shader.md)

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
| 职责边界 | 10 个字段的参数结构，无校验函数；合法区间由各消费方运行时处理 |
| 独立性的显式约定 | 文件头注释注明"独立定义，不依赖 `gpu_backend.h`"，因此 CPU 路径与 GPU 路径共用同一 config 而不引入 RHI 依赖 |
| 设计要点 1 | 前 7 个字段（`use_bidirectional`…`poly_sigma`）是 CPU Farneback 的直接入参；后 5 个（`pyramid_levels` 起）只被 GPU 光流/插帧消费，CPU 路径读不到也不报错 |
| 设计要点 2 | 开关默认全开（`occlusion_aware`/`flow_subpixel`/`refine_static_skip`/`low_res_backward`/`hole_filling`/`edge_aware_blend` 均 `true`），逐个关闭可回退到对应迭代版本的行为 |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/interpolation/interpolation_config.h"   // 通常经 frame_interpolation.h 引入
```

无依赖（连 OpenCV 都不 include）。命名空间 `CV::interpolation`。

<a id="3"></a>
## 3. 类型定义

### 3.1 `struct config`（逐字抄源码，含原文注释）

```cpp
struct config {
    bool use_bidirectional = true;
    float pyr_scale = 0.5f;
    int levels = 2;
    int winsize = 15;
    int iterations = 2;
    int poly_n = 5;
    double poly_sigma = 1.1;
    int pyramid_levels = 2;      // GPU 粗到细金字塔总层数（含原图），clamp[1,4]
    bool occlusion_aware = true; // 遮挡感知混合（DX12 专属）
    bool flow_subpixel = true;   // 亚像素抛物线拟合
    int block_size = 8;          // 块匹配块边长，clamp[4,16] 且偶数
    bool refine_static_skip = true;
    bool low_res_backward = true;
    bool hole_filling = true;
    bool edge_aware_blend = true;
};
```

| 字段 | 类型 | 默认值 | 消费者 | 说明 |
|---|---|---|---|---|
| `use_bidirectional` | `bool` | `true` | CPU `generate_intermediate` | `false` 时只算前向流，补偿帧与线性混合各 50% 融合 |
| `pyr_scale` | `float` | `0.5f` | CPU `cv::calcOpticalFlowFarneback` | Farneback 金字塔比例 |
| `levels` | `int` | `2` | CPU Farneback | Farneback 金字塔层数（与 GPU 的 `pyramid_levels` 无关） |
| `winsize` | `int` | `15` | CPU Farneback | 窗口尺寸 |
| `iterations` | `int` | `2` | CPU Farneback | 每层迭代次数 |
| `poly_n` | `int` | `5` | CPU Farneback | 像素邻域大小 |
| `poly_sigma` | `double` | `1.1` | CPU Farneback | 高斯标准差 |
| `pyramid_levels` | `int` | `2` | GPU 光流/插帧 | GPU 块匹配金字塔总层数（层 0 = 原图）；`1` = 纯全搜索；上限 4；GPU impl 按"每层至少 32×32"再收缩 |
| `occlusion_aware` | `bool` | `true` | GPU DX12 合并插帧 | 遮挡感知混合开关；GL 路径忽略；DX12 设备不支持 `TypedUAVLoadAdditionalFormats` 时自动失效 |
| `flow_subpixel` | `bool` | `true` | GPU 光流着色器 | 整数 argmin 后 x/y 独立抛物线拟合，输出 ±0.5 亚像素修正 |
| `block_size` | `int` | `8` | GPU 光流着色器 | SAD 窗口边长，impl 内 clamp 到 `[4,16]` 且取偶数，非法回退 8 |
| `refine_static_skip` | `bool` | `true` | GPU refine 着色器 | 初值光流 L1 范数 `< 0.25` 的像素直接输出初值，跳过邻域穷举与拟合 |
| `low_res_backward` | `bool` | `true` | DX12 合并插帧 multi_level | 反向流只在最粗层 full-search，一次整图倍率自适应上采样；`levels==1` 或 GL 路径不生效 |
| `hole_filling` | `bool` | `true` | GPU blend | 混合权重乘 warp 输出的 alpha 有效性后归一化；`false` 时不读 alpha |
| `edge_aware_blend` | `bool` | `true` | GPU 遮挡 blend | 两补偿帧色差大时偏向 vis 胜者；仅 `occlusion_aware=true` 路径生效 |

<a id="4"></a>
## 4. API 参考

无函数。用法：

```cpp
CV::interpolation::config cfg;
cfg.pyramid_levels = 3;
cfg.use_bidirectional = false;
```

> ⚠️ 无字段范围校验：`levels`、`winsize` 等传给 OpenCV 后若非法，由 OpenCV 内部断言决定是否抛 `cv::Exception`（本模块不捕获，异常会向上传播）。`block_size=0` 与 `pyramid_levels=100` 这类值不会报错，会被 GPU impl 静默 clamp。

<a id="5"></a>
## 5. 行为详解

CPU / GPU 对同一字段的响应差异：

| 字段 | CPU（`frame_interpolation.cpp`） | GPU（`gpu_backend.cpp`） |
|---|---|---|
| `use_bidirectional` | 生效（单向 / 双向两条分支） | 不消费（GPU 恒正反双流光流） |
| `pyr_scale`/`levels`/`winsize`/`iterations`/`poly_n`/`poly_sigma` | 全部作为 Farneback 实参 | 不消费 |
| `pyramid_levels` | 不消费 | clamp `[1,4]`；`make_pyramid_levels` 按每层 ≥32px 减层；DX12 无 `TypedUAVLoadAdditionalFormats` 时强制 1 |
| `block_size` | 不消费 | clamp `[4,16]` 且偶数，非法回退 8；下传到 6 处调用点 |
| `flow_subpixel` / `refine_static_skip` | 不消费 | 下传着色器 push constant（0/1） |
| `occlusion_aware` | 不消费 | DX12 合并插帧：`&& TypedUAVLoadAdditionalFormats` 门控 |
| `low_res_backward` | 不消费 | 仅 DX12 合并插帧 multi_level（levels≥2）生效 |
| `hole_filling` | 不消费 | blend / 遮挡 blend 读 alpha 的开关（warp 的 alpha 标记恒开启） |
| `edge_aware_blend` | 不消费 | 仅遮挡 blend 生效 |

> 💡 只想用 CPU：`pyramid_levels` 等 GPU 字段随便填都不会影响结果。只想用 GPU：`winsize` 等 Farneback 字段同样无效，光流质量由 `pyramid_levels`/`block_size`/`flow_subpixel` 决定。

<a id="6"></a>
## 6. 完整示例

> ⚠️ 以下示例为源码推导，未在本环境运行验证；编译与运行结果以实际工程为准。

```cpp
#include "CV/interpolation/frame_interpolation.h"
#include <cstdio>

int main() {
    cv::Mat prev(480, 640, CV_8UC3, cv::Scalar(50, 50, 50));
    cv::Mat curr(480, 640, CV_8UC3, cv::Scalar(60, 60, 60));

    // ① CPU 调优：减小窗口提速
    CV::interpolation::config cpu;
    cpu.levels = 1; cpu.winsize = 9; cpu.iterations = 1;
    auto f = CV::interpolation::interpolate(prev, curr, 2, cpu);
    std::printf("cpu frames=%zu ok=%d\n", f.value().size(), static_cast<int>(f.ok()));
    // 预期输出：cpu frames=1 ok=1

    // ② GPU 金字塔加深（实时相机场景）
    CV::interpolation::config gpu;
    gpu.pyramid_levels = 3;      // 顶层 1/4 分辨率全搜索
    gpu.block_size = 8;
    gpu.occlusion_aware = true;  // 仅 DX12 生效
    // CV::gpu::interpolate_frames(prev, curr, 2, gpu);  见 ../gpu/gpu.md
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**`levels` 和 `pyramid_levels` 是一个东西吗？**
不是。`levels` 是 OpenCV Farneback 的金字塔层数，只影响 CPU 路径；`pyramid_levels` 是 GPU 块匹配光流的粗到细层数。互不干涉。

**关闭某个开关能完全回到旧版本行为吗？**
按源码注释，`flow_subpixel=false` 回到"整数量化流"；`occlusion_aware=false` 回到固定权重混合；`hole_filling=false` 时 blend 不读 alpha，输出与改动前逐位一致；`refine_static_skip=false` 恢复全像素 refine。`low_res_backward=false` 恢复反向逐层 refine。

**为什么 `block_size=7` 实际按 8 跑？**
GPU impl 要求偶数并 clamp 到 `[4,16]`，非偶数值会被调整。CPU 路径不消费该字段。
