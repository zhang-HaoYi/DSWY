# rhi_allocator 模块手册

> 模块文件：`include/CV/concepts/rhi_allocator.h`（header-only，无对应 `.cpp`）
> 职责：`RHIBufferAllocator` 继承 `cv::MatAllocator`，把 `rhi::buffer` 的映射内存挂到 `cv::Mat` 上；附 `gpu_image_to_mat` 辅助转换。
> 交叉链接：[gpu_image.md](./gpu_image.md)、[image_concepts.md](./image_concepts.md)、[../README.md](../README.md) §4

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
| 职责边界 | 只做"内存所有权桥接"，不做上传/下载调度 |
| 设计要点 1 | 分配器持有 `shared_ptr<rhi::buffer>`；`deallocate` 只 `delete u`，buffer 的释放随最后一个 `shared_ptr` 析构自然发生（注释所述"引用计数归零自动释放"） |
| 设计要点 2 | `allocate` 的入参 `data` 被**完全忽略**，实际地址来自 `m_buffer->map()` |
| 设计要点 3 | `gpu_image_to_mat` 是**有拷贝**的转换（注释提到 clone 保证独立性，实际实现是新建 Mat + `std::copy`），与"零拷贝"标题不符，以实现为准 |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/concepts/rhi_allocator.h"
```

```text
rhi_allocator.h
├── <opencv2/opencv.hpp> / <memory>
├── #include "../../rhi/resources.h"  → include/rhi/resources.h（rhi::buffer）
└── #include "gpu_image.h"            → include/CV/concepts/gpu_image.h
```

使用现状：本仓库无任何编译单元 include 本头（预接入代码）。

<a id="3"></a>
## 3. 类型定义

### 3.1 `class RHIBufferAllocator : public cv::MatAllocator`

| 字段 | 类型 | 说明 |
|---|---|---|
| `m_buffer` | `std::shared_ptr<rhi::buffer>` | 构造函数移入 |

| 成员 | 签名（逐字） | 行为 |
|---|---|---|
| 构造 | `explicit RHIBufferAllocator(std::shared_ptr<rhi::buffer> buf)` | 移动保存 |
| `allocate` | `cv::UMatData* allocate(int dims, const int* sizes, int type, void* data, size_t* step, int flags, cv::AccessPatternHash hashVal) const override` | 见 §4.1 |
| `deallocate` | `void deallocate(cv::UMatData* u) const override` | `delete u;`（不 `unmap`） |

> ⚠️ `allocate` 的重写签名含 `cv::AccessPatternHash`。该形参名/类型须与所用 OpenCV 版本的 `cv::MatAllocator::allocate` 完全一致才能构成 override（不同 OpenCV 版本此处签名有变动）。本头当前无人 include，因此未随库验证过；升级 OpenCV 时此处是首要编译断点。

### 3.2 辅助函数

```cpp
template<typename Pixel>
inline cv::Mat gpu_image_to_mat(const GpuImage<Pixel>& gpu_img);
```

<a id="4"></a>
## 4. API 参考

### 4.1 `RHIBufferAllocator::allocate`

| 参数 | 类型 | 说明 |
|---|---|---|
| `dims` | `int` | 维数 |
| `sizes` | `const int*` | 各维长度；代码使用 `sizes[0]`、`sizes[1]` |
| `type` | `int` | OpenCV 深度/通道编码，用 `CV_ELEM_SIZE(type)` 求元素字节数 |
| `data` | `void*` | **被忽略** |
| `step` | `size_t*` | 输出参数：函数写入行步长 |
| `flags` | `int` | 原样写入 `u->flags` |
| `hashVal` | `cv::AccessPatternHash` | 未使用 |

成功返回：`cv::UMatData*`，其 `data = static_cast<uchar*>(m_buffer->map())`、`size = m_buffer->get_size()`、`handle = 0`。
失败返回：`m_buffer` 为空时返回 `nullptr`。

处理流程（与实现一致）：

1. `!m_buffer` → 返回 `nullptr`。
2. `new cv::UMatData(this)`，`u->data = m_buffer->map()`（**不检查 map 是否为 null**）、`u->size = get_size()`、`u->flags = flags`、`u->handle = 0`。
3. 计算步长：`step[0] = CV_ELEM_SIZE(type) * sizes[1]`，其后 `step[i] = step[i-1] * sizes[i-1]`（`i` 从 1 到 `dims-1`）。
4. 返回 `u`。

> ⚠️ 第 3 步的步长推导假定"最后一维连续"（`step[0]` 按 `sizes[1]` 而非调用方请求值），且**要求 `dims >= 2`**。传 `dims == 1` 时 `sizes[1]` 越界读取（UB）；传 3 维以上时 `step[1] = step[0]*sizes[0]` 的写法与 OpenCV 惯例（`step[i] = step[i-1] * sizes[i-1]`）方向一致，但 `step[0]` 已按 2 维假设算好，多维 Mat 不保证正确。仅推荐图像（2 维）场景。

### 4.2 `gpu_image_to_mat`

| 参数 | 类型 | 说明 |
|---|---|---|
| `gpu_img` | `const GpuImage<Pixel>&` | 源 GPU 图像容器 |

返回值：`cv::Mat`；`gpu_img.is_valid()` 为 false 时返回**空 Mat**（不报错、不打日志）。

处理流程（与实现一致）：

1. `!is_valid()` → 返回 `cv::Mat()`。
2. 构造 `cv::Mat(rows, cols, cv::DataType<Pixel>::type)`。
3. `std::copy(src, src + rows*cols, dst)`，其中 `src = gpu_img.data()`、`dst = mat.ptr<Pixel>()`。
4. 返回该 Mat。

> 💡 返回的 Mat 与 `GpuImage` 无共享内存，`GpuImage` 析构（`unmap`）后仍可安全使用。代价是一次全图拷贝，不是零拷贝。

<a id="5"></a>
## 5. 行为详解

| 主题 | 行为 |
|---|---|
| `unmap` 时机 | `RHIBufferAllocator` 从不调 `unmap`。`rhi::buffer` 的 `unmap` 依赖其析构或调用方显式处理；`GpuImage` 的 RAII 路径不会覆盖这里 |
| 生命周期 | `shared_ptr` 由分配器持有；分配器对象本身通常被 `cv::MatAllocator` 引用计数体系间接持有，请保证其活得比 Mat 久 |
| 线程安全 | 无同步；`map()` 在 `allocate` 中每次调用都会执行一次（若同一分配器实例服务多次 allocate，会重复 map 同一 buffer，行为由 RHI 后端决定） |
| 空指针风险 | `map()` 返回 null 时 `u->data == nullptr`，`cv::Mat` 后续解引用直接崩，不做防御 |
| `gpu_image_to_mat` 的通道语义 | 类型由 `cv::DataType<Pixel>::type` 决定，`GpuImage::channels()` 完全不参与（`Pixel=cv::Vec3b` 即 3 通道） |

<a id="6"></a>
## 6. 完整示例

```cpp
#include "CV/concepts/rhi_allocator.h"
#include "CV/concepts/gpu_image.h"
#include <cstdio>

int main() {
    const int W = 320, H = 240;
    CV::GpuImage<cv::Vec3b> img;   // 示意：由 RHI buffer 构造，见 gpu_image.md §6

    cv::Mat m = CV::gpu_image_to_mat(img);
    std::printf("mat empty=%d\n", static_cast<int>(m.empty()));  // 未映射时预期输出：mat empty=1

    // 零拷贝绑定路径（注意 §4.1 的维度与 map 前提）
    // auto alloc = std::make_shared<CV::RHIBufferAllocator>(shared_buf);
    // cv::Mat::allocator 相关调用需按所用 OpenCV 版本 API 组装，
    // 本仓库当前无使用者，未做实机验证 —— 见本手册 §7。
    return 0;
}
```

> 未运行验证：本模块在仓库内无使用者与测试目标，示例中的 buffer 构造与 Mat 绑定步骤依据源码推导，未实际编译执行。

<a id="7"></a>
## 7. 常见问题

**`RHIBufferAllocator` 真的实现了零拷贝吗？**
分配侧是的：`u->data` 直接指向 `map()` 出来的地址，Mat 不另分配。但前提是你的 OpenCV 版本接受这条 `allocate` 签名，且 `dims==2`。

**`gpu_image_to_mat` 和名字暗示的零拷贝冲突吗？**
冲突。注释写着"使用 clone() 确保数据独立"，实现是新建 Mat + `std::copy` 全图拷贝。以实现为准：它是安全但有一次拷贝的转换函数。

**为什么 Mat 用完后 buffer 没释放？**
`deallocate` 只 `delete u`。buffer 的生命周期由 `shared_ptr` 决定，分配器被析构（或其 `shared_ptr` 被释放）才会回收显存/映射。
