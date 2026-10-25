# gpu_image 模块手册

> 模块文件：`include/CV/concepts/gpu_image.h`（header-only 模板，无对应 `.cpp`）
> 职责：`GpuImage<Pixel>` —— 持有 `rhi::buffer` 的 `shared_ptr` 并在构造期映射为 CPU 可见指针的图像容器，满足 `ContiguousImage` 的接口形态。
> 交叉链接：[image_concepts.md](./image_concepts.md)、[cv_mat_adapter.md](./cv_mat_adapter.md)、[rhi_allocator.md](./rhi_allocator.md)、[../README.md](../README.md) §4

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
| 职责边界 | 容器与映射生命周期管理；不做像素运算，不做 GPU 提交（提交在 `gpu/` 后端） |
| 与相邻模块的正交关系 | `image_concepts` 只定义约束、`rhi_allocator` 把 buffer 绑进 `cv::Mat`；本类型是"把 RHI buffer 当图像读"的独立容器 |
| 设计要点 1 | 构造即 `map()`、析构即 `unmap()`（仅当两者都有效），映射指针存于 `m_mapped_ptr` |
| 设计要点 2 | 禁拷贝、可移动；移动后源对象的指针与尺寸全部清零，避免二次 `unmap` |
| 设计要点 3 | `at<P>(r,c)` 索引按 `r * m_cols + c`，即**假定 pitch 等于 cols×sizeof(Pixel)**，无行尾填充 |
| 设计要点 4 | `is_continuous()` 恒返回 `true`；`pitch()` = `m_cols * sizeof(Pixel)` |
| 使用现状 | 本仓库内除 `rhi_allocator.h` include 本头外，无编译单元使用 `GpuImage`（待启用代码） |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/concepts/gpu_image.h"
```

内部引入树：

```text
gpu_image.h
├── <memory> / <vector>
├── #include "../../rhi/resources.h"  → include/rhi/resources.h（rhi::buffer：map/unmap/get_size）
└── #include "image_concepts.h"       → include/CV/concepts/image_concepts.h
```

链接目标：`mylib_CV`（并传递依赖 `mylib_rhi`）。

<a id="3"></a>
## 3. 类型定义

### 3.1 `template<typename Pixel> class GpuImage`

成员（含义取自实现）：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `m_buffer` | `std::shared_ptr<rhi::buffer>` | nullptr | 底层 RHI 缓冲 |
| `m_rows` / `m_cols` / `m_channels` | `int` | 0 | 尺寸与通道数 |
| `m_mapped_ptr` | `Pixel*` | nullptr | `map()` 返回指针的 `static_cast<Pixel*>` 结果 |

类型别名：`using value_type = Pixel;`（供 `scaling`/`interpolation` 模板层读取）。

`GpuImage` 提供的接口全集：

| 成员 | 签名 | 行为 |
|---|---|---|
| 默认构造 | `GpuImage() = default` | 全字段空/0，`is_valid()` 为 false |
| 主构造 | `GpuImage(std::shared_ptr<rhi::buffer> buf, int rows, int cols, int channels)` | `buf` 非空时立即 `m_buffer->map()` 并转型为 `Pixel*`；**不校验** `rows*cols*sizeof(Pixel)` 是否 ≤ `get_size()`，也**不使用** `channels` 做步长计算 |
| 析构 | `~GpuImage()` | `m_buffer && m_mapped_ptr` 时 `unmap()` 并置空 |
| 拷贝 | 已删除 | — |
| 移动构造/赋值 | `noexcept` | 转移 buffer、尺寸、指针；源侧指针与尺寸清零；移动赋值时先对目标已有映射 `unmap()` |
| `rows()/cols()/channels()` | `int` | 直接返回成员 |
| `at<P>(int r, int c) const` | `P` | `m_mapped_ptr` 为空时返回 `P{}`（零值，**不越界检查**）；否则 `m_mapped_ptr[r*m_cols+c]` |
| `data()` | `const Pixel*` / `Pixel*` | 返回映射指针（可为 nullptr） |
| `pitch()` | `size_t` | `m_cols * sizeof(Pixel)` |
| `is_continuous()` | `bool` | 恒 `true` |
| `is_valid()` | `bool` | `m_buffer != nullptr && m_mapped_ptr != nullptr` |
| `get_buffer()` | `std::shared_ptr<rhi::buffer>` | 返回 buffer 副本（共享所有权） |
| `to_vector()` | `std::vector<Pixel>` | 未映射返回空 vector；否则拷贝 `m_rows*m_cols` 个元素 |

> ⚠️ `at<P>(r,c)` 返回类型是 `P`（模板参数），而 `data()`/`to_vector()` 用的是类参数 `Pixel`。concept 要求的是 `at<Pixel>`，因此跨类型读（如 `Pixel=uchar` 却 `at<cv::Vec3b>`）会按 `P` 做指针步长 reinterpret 式索引——实际是 `m_mapped_ptr[...]` 按 `Pixel` 步长索引后**返回 `P`**，只有 `P` 与 `Pixel` 布局一致才有意义。请保持 `at<>` 的实参与 `Pixel` 相同。

> ⚠️ 构造期映射意味着对象存活期间 buffer 一直被 `map` 占用。不要让 `GpuImage` 跨帧长期持有，需要长期持有 GPU 资源时改用 `rhi::texture`（`gpu/` 后端就是这么做的）。

<a id="4"></a>
## 4. API 参考

### 4.1 构造

```cpp
GpuImage(std::shared_ptr<rhi::buffer> buf, int rows, int cols, int channels);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `buf` | `std::shared_ptr<rhi::buffer>` | 已分配好的 RHI 缓冲；为空则不映射，对象等价默认构造 |
| `rows` | `int` | 行数 |
| `cols` | `int` | 列数 |
| `channels` | `int` | 通道数，仅由 `channels()` 回显，不参与寻址 |

返回值：无错误通道（构造函数不返回状态）。失败判定请用 `is_valid()`。

处理流程（与实现一致）：

1. 移动保存 `buf`，写入三个尺寸字段。
2. `m_buffer` 非空 → `m_mapped_ptr = static_cast<Pixel*>(m_buffer->map())`。
3. 结束。`map()` 若返回 `nullptr`，`m_mapped_ptr` 为 null，后续 `at()` 返回零值、`is_valid()` 为 false。

### 4.2 `to_vector`

```cpp
std::vector<Pixel> to_vector() const;
```

流程：未映射 → 返回 `{}`；否则按 `[m_mapped_ptr, m_mapped_ptr + m_rows*m_cols)` 拷贝。

> 该方法假设数据总量是 `rows*cols` 个 `Pixel`。若 `Pixel` 是 `cv::Vec3b`（3 字节）而 buffer 按 3 通道分配，`rows*cols` 个元素正好覆盖整图；`Pixel` 为 `uchar` 时同理表示单通道图。**跨通道语义请靠 `Pixel` 类型表达，不要指望 `channels()`。**

<a id="5"></a>
## 5. 行为详解

| 场景 | 行为 |
|---|---|
| buffer 尺寸小于 `rows*cols*sizeof(Pixel)` | 不检查，`at()`/`to_vector()` 越界访问（UB）。调用方须保证 `get_size()` ≥ 数据量 |
| `map()` 返回 null | 对象构造成功但 `is_valid()==false`；`at()` 返回 `P{}`；`data()` 返回 null |
| 自移动赋值（`a = std::move(a)`） | 有 `this != &other` 保护，不动作 |
| 析构顺序 | `unmap()` 在成员 `m_buffer` 释放之前执行（析构函数体先于成员析构），符合 RHI 要求 |
| 线程安全 | 未提供任何同步；`map` 出的指针在多主题下共享需调用方加锁 |
| 与非连续 cv::Mat 的关系 | 无。`CvMatAdapter::pitch()` 返回 `m.step[0]`（真实步长），`GpuImage::pitch()` 恒为 cols×sizeof（假定连续） |

<a id="6"></a>
## 6. 完整示例

> ⚠️ 以下示例为源码推导，未在本环境运行验证；编译与运行结果以实际工程为准。

```cpp
#include "CV/concepts/gpu_image.h"
#include "rhi/rhi.h"        // rhi::context / device / buffer
#include <opencv2/core.hpp>
#include <cstdio>
#include <memory>

int main() {
    const int W = 640, H = 480;

    // 真实接口：device->create_buffer(size, buffer_type, buffer_usage, memory_property)
    //          返回 unique_ptr<rhi::buffer>，GpuImage 需 shared_ptr（转移所有权即可）
    //          buffer_usage / memory_property 为位标志枚举（include/rhi/types.h）
    auto ctx = rhi::create_context(rhi::backend_type::opengl);
    ctx->initialize();
    auto buf = std::shared_ptr<rhi::buffer>(
        ctx->get_device()->create_buffer(
            static_cast<size_t>(H) * W * sizeof(cv::Vec3b),
            rhi::buffer_type::storage,
            static_cast<rhi::buffer_usage>(
                rhi::buffer_usage::transfer_src | rhi::buffer_usage::transfer_dst),
            static_cast<rhi::memory_property>(
                rhi::memory_property::host_visible | rhi::memory_property::host_coherent)));

    CV::GpuImage<cv::Vec3b> img(std::move(buf), H, W, 3);

    std::printf("valid=%d continuous=%d pitch=%zu\n",           // 预期输出：
                static_cast<int>(img.is_valid()),               //   valid=1 continuous=1 pitch=1920
                static_cast<int>(img.is_continuous()),
                img.pitch());

    if (img.is_valid()) {
        img.data()[0] = cv::Vec3b(255, 0, 0);                  // 首像素填蓝
        auto c = img.at<cv::Vec3b>(0, 0);
        std::printf("bgr=(%d,%d,%d)\n", c[0], c[1], c[2]);     // 预期输出：bgr=(255,0,0)
    }

    auto other = std::move(img);                                // 移动：img 侧指针已清空
    (void)other;
    std::printf("after move valid=%d\n",
                static_cast<int>(img.is_valid()));              // 预期输出：after move valid=0
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**`GpuImage` 能直接传给 `CV::scaling::scale` 吗？**
可以走模板层：`GpuImage` 有 `value_type` 且接口满足 `ReadableImage`，`scale<GpuImage<cv::Vec3b>>(img, w, h)` 能实例化（内部经 `image_to_mat` 逐像素搬运）。但 `interpolation` 模板层使用的转换辅助是 `interpolation_image_to_mat`，同样依赖 `value_type`。

**为什么我的 `GpuImage` 读出来全是 0？**
最常见两种：`map()` 返回 null（`is_valid()` 会 false）；或构造传入的 `rows/cols` 与 buffer 实际布局不符（本类不做校验）。

**能用 `GpuImage` 直接给 GPU 算子当输入吗？**
不能。`gpu/` 后端接收 `cv::Mat`，内部自行上传纹理；`GpuImage` 是 CPU 侧映射视图（`map` 出来的指针），设计目标是让 `cv::Mat` 与 RHI buffer 互转（见 [rhi_allocator.md](./rhi_allocator.md)）。
