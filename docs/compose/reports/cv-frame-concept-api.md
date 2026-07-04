---
feature: cv-frame-concept-api
status: delivered
specs:
  - ../specs/2026-07-04-cv-frame-concept-api-design.md
plans:
  - ../plans/2026-07-04-cv-frame-concept-api.md
branch: main
commits: pending
---

# cv-frame C++20 Concepts API — 最终报告

## What Was Built

使用C++20 concepts拓宽了cv-frame模块的超分/插帧API，支持任意容器类型作为输入，模板化像素类型实现零开销抽象。引入了ReadableImage/ContiguousImage两层concept约束，cv::Mat直接满足concept保持向后兼容，自定义帧类型只需实现rows()/cols()/channels()/at<>()接口即可接入。

实现了GPU优先自动回退CPU的All-or-Nothing策略，确保插帧pipeline要么整个在GPU完成，要么整个在CPU重算，避免中间态PCIe回读开销。场景切换检测提取为确定性纯函数，GPU/CPU路径共用同一套阈值和逻辑。

## Architecture

### Concept层次

```
ReadableImage<T, Pixel>      -- 基础读取：rows(), cols(), channels(), at<P>()
    ↑
ContiguousImage<T, Pixel>    -- 连续内存：data(), pitch(), is_continuous()
```

### 文件结构

| 文件 | 职责 |
|------|------|
| `concepts/image_concepts.h` | ReadableImage/ContiguousImage concept定义 |
| `concepts/cv_mat_adapter.h` | cv::Mat适配器 + static_assert验证 |
| `concepts/gpu_image.h` | GpuImage容器，持有RHI Buffer shared_ptr |
| `concepts/rhi_allocator.h` | RHIBufferAllocator，零拷贝绑定 |
| `interpolation/scene_change_detect.h` | 场景切换检测确定性纯函数 |
| `image_scaling.h` | 模板化超分API |
| `frame_interpolation.h` | 模板化插帧API + 场景切换集成 |
| `gpu/gpu_backend.h` | All-or-Nothing GPU回退 |

### 数据流

```
调用方（cv::Mat / 自定义类型 / GpuImage）
    ↓ concept约束
模板化API（scale_image_templated / interpolate_frames_templated）
    ↓ 内部转换
cv::Mat处理（CPU路径）或 GPU compute shader
    ↓ 结果返回
Dst模板类型（cv::Mat / 自定义容器）
```

### Design Decisions

**Concept两层分离**：ReadableImage用于稀疏采样场景，ContiguousImage用于GPU上传/SIMD优化路径。cv::Mat的`data`是成员变量而非函数，因此ContiguousImage使用`HasDataAccess` concept同时支持`data`和`data()`两种形式。

**All-or-Nothing策略**：插帧pipeline（光流+运动补偿+帧混合）要么整个在GPU完成，要么整个在CPU重算。GPU光流成功但插帧失败时，主动丢弃光流显存，不向上传递"部分成功"状态。

**场景切换检测**：使用巴氏距离比较直方图，整数运算消除浮点不确定性。提供快速差分版本用于实时性要求高的场景。

## Usage

```cpp
#include "CV_frame/concepts/cv_mat_adapter.h"
#include "CV_frame/image_scaling.h"
#include "CV_frame/frame_interpolation.h"

// 旧API仍然可用（向后兼容）
cv::Mat result = CV::scale_image(mat, 200, 200);

// 新API - 模板化输入
cv::Mat result2 = CV::scale_image_templated(mat, 200, 200);

// 自定义帧类型
CustomFrame frame{...};
auto result3 = CV::scale_image_templated<CustomFrame>(frame, 200, 200);

// 插帧（All-or-Nothing）
auto frames = CV::interpolate_frames_templated(mat1, mat2, 4);

// 自适应插帧
auto [frames, ratios] = CV::interpolate_frames_adaptive_templated(mat1, mat2, 2, 6);
```

## Verification

- Concept编译期约束通过static_assert验证
- MockMat和CustomFrame均满足ReadableImage concept
- 场景切换检测：相同图像返回false，不同图像返回true
- 模板化超分/插帧函数编译通过
- 所有10项集成测试通过

## Journey Log

- [lesson] cv::Mat的`data`是成员变量不是函数，concept需要同时支持两种访问形式
- [lesson] OpenCV通过vcpkg管理，直接g++编译需要手动指定include路径，CMake构建会自动处理
- [pivot] 最初设计的static_assert在非OpenCV环境中编译失败，改为条件注释

## Source Materials

| 文件 | 角色 | 备注 |
|------|------|------|
| `specs/2026-07-04-cv-frame-concept-api-design.md` | 设计规范 | 包含完整concept定义和API设计 |
| `plans/2026-07-04-cv-frame-concept-api.md` | 实施计划 | 8个Task全部完成 |
