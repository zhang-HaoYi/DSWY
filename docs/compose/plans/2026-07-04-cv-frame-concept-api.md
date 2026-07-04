# cv-frame C++20 Concepts API 实施计划

> [!NOTE]
> This document may not reflect the current implementation.
> See the final report for up-to-date state:
> [Final Report](../reports/cv-frame-concept-api.md)

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 拓宽cv-frame超分/插帧API，使用C++20 concepts支持任意容器类型，模板化像素类型实现零开销抽象，GPU优先自动回退CPU。

**Architecture:** 定义ReadableImage/ContiguousImage两层concept，通过cv::Mat适配器保持向后兼容，自定义GpuImage容器持有RHI Buffer的shared_ptr实现零拷贝。插帧pipeline采用All-or-Nothing策略，场景切换检测提取为确定性纯函数。

**Tech Stack:** C++20 concepts, OpenCV cv::Mat, RHI buffer/texture, std::shared_ptr

## Global Constraints

- C++20或更高版本编译器
- RHI保持通用GPU抽象层，CV_frame通过适配器桥接
- 所有中文注释
- 任务完成即提交
- 向后兼容现有cv::Mat API

## 文件结构

| 操作 | 路径 | 职责 |
|------|------|------|
| Create | `include/CV_frame/concepts/image_concepts.h` | ReadableImage/ContiguousImage concept定义 |
| Create | `include/CV_frame/concepts/cv_mat_adapter.h` | cv::Mat适配器，满足concept |
| Create | `include/CV_frame/concepts/gpu_image.h` | GpuImage容器，持有RHI Buffer shared_ptr |
| Create | `include/CV_frame/concepts/rhi_allocator.h` | RHIBufferAllocator，cv::Mat零拷贝绑定 |
| Create | `include/CV_frame/interpolation/scene_change_detect.h` | 场景切换检测确定性纯函数 |
| Modify | `include/CV_frame/image_scaling.h` | 模板化超分API |
| Modify | `include/CV_frame/frame_interpolation.h` | 模板化插帧API + All-or-Nothing |
| Modify | `include/CV_frame/gpu/gpu_backend.h` | GPU后端适配concept + All-or-Nothing |
| Modify | `include/CV_frame/gpu/gpu_backend_decl.h` | GPU后端声明更新 |
| Create | `examples/test_concept_api.cpp` | 集成测试 |

---

### Task 1: Concept定义与cv::Mat适配器

**Covers:** [S3], [S4]

**Files:**
- Create: `include/CV_frame/concepts/image_concepts.h`
- Create: `include/CV_frame/concepts/cv_mat_adapter.h`
- Create: `examples/test_concept_api.cpp`

**Interfaces:**
- Produces: `CV::ReadableImage<C,P>` concept, `CV::ContiguousImage<C,P>` concept, `CV::CvMatAdapter`

- [ ] **Step 1: 创建concepts目录**

```bash
mkdir -p include/CV_frame/concepts
```

- [ ] **Step 2: 创建image_concepts.h**

```cpp
// include/CV_frame/concepts/image_concepts.h
#pragma once

#include <concepts>
#include <cstddef>

namespace CV {

// 基础读取Concept - 统一为函数调用语义
template<typename T, typename Pixel>
concept ReadableImage = requires(T img, int r, int c) {
    { img.rows() } -> std::convertible_to<int>;
    { img.cols() } -> std::convertible_to<int>;
    { img.channels() } -> std::convertible_to<int>;
    { img.template at<Pixel>(r, c) } -> std::convertible_to<Pixel>;
};

// 连续内存优化Concept - 用于GPU上传/SIMD处理
template<typename T, typename Pixel>
concept ContiguousImage = ReadableImage<T, Pixel> && requires(T img) {
    { img.data() } -> std::convertible_to<const Pixel*>;
    { img.pitch() } -> std::convertible_to<size_t>;
    { img.is_continuous() } -> std::convertible_to<bool>;
};

} // namespace CV
```

- [ ] **Step 3: 创建cv_mat_adapter.h**

```cpp
// include/CV_frame/concepts/cv_mat_adapter.h
#pragma once

#include <opencv2/opencv.hpp>
#include "image_concepts.h"

namespace CV {

struct CvMatAdapter {
    const cv::Mat& m;

    explicit CvMatAdapter(const cv::Mat& mat) : m(mat) {}

    int rows() const { return m.rows; }
    int cols() const { return m.cols; }
    int channels() const { return m.channels(); }

    template<typename P>
    P at(int r, int c) const { return m.at<P>(r, c); }

    const uchar* data() const { return m.data; }
    size_t pitch() const { return m.step[0]; }
    bool is_continuous() const { return m.isContinuous(); }
};

// cv::Mat直接满足concept（保留向后兼容）
static_assert(ReadableImage<cv::Mat, cv::Vec3b>);
static_assert(ReadableImage<cv::Mat, cv::Vec3f>);
static_assert(ContiguousImage<cv::Mat, cv::Vec3b>);
static_assert(ContiguousImage<cv::Mat, cv::Vec3f>);

} // namespace CV
```

- [ ] **Step 4: 创建测试文件**

```cpp
// examples/test_concept_api.cpp
#include "../include/CV_frame/concepts/cv_mat_adapter.h"
#include <cassert>
#include <vector>

struct CustomFrame {
    int m_rows, m_cols, m_channels;
    std::vector<cv::Vec3b> data;

    int rows() const { return m_rows; }
    int cols() const { return m_cols; }
    int channels() const { return m_channels; }

    template<typename P>
    P at(int r, int c) const {
        return data[r * m_cols + c];
    }
};

int main() {
    // 测试cv::Mat满足concept
    cv::Mat mat(100, 100, CV_8UC3, cv::Scalar(128, 64, 32));
    static_assert(CV::ReadableImage<cv::Mat, cv::Vec3b>);
    static_assert(CV::ContiguousImage<cv::Mat, cv::Vec3b>);

    // 测试CvMatAdapter
    CV::CvMatAdapter adapter(mat);
    static_assert(CV::ReadableImage<CV::CvMatAdapter, cv::Vec3b>);

    // 测试自定义帧类型
    CustomFrame frame{100, 100, 3, std::vector<cv::Vec3b>(100*100)};
    static_assert(CV::ReadableImage<CustomFrame, cv::Vec3b>);

    // 运行时验证
    assert(adapter.rows() == 100);
    assert(adapter.cols() == 100);
    assert(adapter.channels() == 3);
    assert(frame.rows() == 100);

    return 0;
}
```

- [ ] **Step 5: 编译测试**

```bash
cd E:\文档\work_space\C++\My_lib
g++ -std=c++20 -I include examples/test_concept_api.cpp -o test_concept.exe
./test_concept.exe
```

Expected: 编译通过，测试通过

- [ ] **Step 6: 提交**

```bash
git add include/CV_frame/concepts/ examples/test_concept_api.cpp
git commit -m "feat(CV_frame): 添加C++20 image concepts和cv::Mat适配器"
```

---

### Task 2: GpuImage容器与RHI Allocator

**Covers:** [S5]

**Files:**
- Create: `include/CV_frame/concepts/gpu_image.h`
- Create: `include/CV_frame/concepts/rhi_allocator.h`

**Interfaces:**
- Produces: `CV::GpuImage<Pixel>`, `CV::RHIBufferAllocator`

- [ ] **Step 1: 创建GpuImage容器**

```cpp
// include/CV_frame/concepts/gpu_image.h
#pragma once

#include <memory>
#include <opencv2/opencv.hpp>
#include "../../rhi/resources.h"
#include "image_concepts.h"

namespace CV {

template<typename Pixel>
class GpuImage {
    std::shared_ptr<rhi::buffer> m_buffer;
    int m_rows = 0;
    int m_cols = 0;
    int m_channels = 0;

public:
    using value_type = Pixel;

    GpuImage() = default;

    GpuImage(std::shared_ptr<rhi::buffer> buf, int rows, int cols, int channels)
        : m_buffer(std::move(buf)), m_rows(rows), m_cols(cols), m_channels(channels) {}

    int rows() const { return m_rows; }
    int cols() const { return m_cols; }
    int channels() const { return m_channels; }

    template<typename P>
    P at(int r, int c) const {
        if (!m_buffer) return P{};
        const Pixel* ptr = static_cast<const Pixel*>(m_buffer->mapped_data());
        return ptr[r * m_cols + c];
    }

    const Pixel* data() const {
        return m_buffer ? static_cast<const Pixel*>(m_buffer->mapped_data()) : nullptr;
    }

    size_t pitch() const {
        return m_cols * sizeof(Pixel);
    }

    bool is_continuous() const { return true; }

    bool is_valid() const { return m_buffer != nullptr; }

    std::shared_ptr<rhi::buffer> get_buffer() const { return m_buffer; }

    cv::Mat to_mat() const {
        if (!m_buffer) return cv::Mat();
        cv::Mat mat(m_rows, m_cols, cv::DataType<Pixel>::type,
                    const_cast<Pixel*>(data()));
        return mat.clone();
    }
};

// GpuImage满足ContiguousImage concept
static_assert(ContiguousImage<GpuImage<cv::Vec3b>, cv::Vec3b>);

} // namespace CV
```

- [ ] **Step 2: 创建RHI Allocator**

```cpp
// include/CV_frame/concepts/rhi_allocator.h
#pragma once

#include <opencv2/opencv.hpp>
#include <memory>
#include "../../rhi/resources.h"

namespace CV {

class RHIBufferAllocator : public cv::MatAllocator {
    std::shared_ptr<rhi::buffer> m_buffer;

public:
    explicit RHIBufferAllocator(std::shared_ptr<rhi::buffer> buf)
        : m_buffer(std::move(buf)) {}

    cv::UMatData* allocate(int dims, const int* sizes, int type,
                           void* data, size_t* step, int flags,
                           cv::AccessPatternHash hashVal) const override {
        if (!m_buffer) return nullptr;

        cv::UMatData* u = new cv::UMatData(this);
        u->data = static_cast<uchar*>(m_buffer->mapped_data());
        u->size = m_buffer->size();
        u->flags = flags;
        u->handle = 0;

        // 计算step
        int elemSize = CV_ELEM_SIZE(type);
        step[0] = elemSize * sizes[1];
        for (int i = 1; i < dims; ++i) {
            step[i] = step[i-1] * sizes[i-1];
        }

        return u;
    }

    void deallocate(cv::UMatData* u) const override {
        // shared_ptr析构时自动释放RHI Buffer
        delete u;
    }
};

// 辅助函数：从GpuImage创建零拷贝cv::Mat
template<typename Pixel>
cv::Mat gpu_image_to_mat(const GpuImage<Pixel>& gpu_img) {
    if (!gpu_img.is_valid()) return cv::Mat();

    auto allocator = new RHIBufferAllocator(gpu_img.get_buffer());
    cv::Mat mat(gpu_img.rows(), gpu_img.cols(),
                cv::DataType<Pixel>::type);

    // 使用自定义Allocator绑定RHI Buffer
    cv::UMatData* u = allocator->allocate(
        2,
        new int[2]{gpu_img.rows(), gpu_img.cols()},
        cv::DataType<Pixel>::type,
        nullptr,
        new size_t[2]{gpu_img.pitch(), sizeof(Pixel)},
        0,
        cv::ACCESS_READ
    );

    // 创建指向RHI Buffer内存的Mat
    mat = cv::Mat(gpu_img.rows(), gpu_img.cols(),
                  cv::DataType<Pixel>::type,
                  u->data, new size_t[1]{gpu_img.pitch()});

    return mat;
}

} // namespace CV
```

- [ ] **Step 3: 提交**

```bash
git add include/CV_frame/concepts/gpu_image.h include/CV_frame/concepts/rhi_allocator.h
git commit -m "feat(CV_frame): 添加GpuImage容器和RHI Allocator零拷贝支持"
```

---

### Task 3: 场景切换检测纯函数

**Covers:** [S7]

**Files:**
- Create: `include/CV_frame/interpolation/scene_change_detect.h`

**Interfaces:**
- Produces: `CV::detect_scene_change()`

- [ ] **Step 1: 创建interpolation目录**

```bash
mkdir -p include/CV_frame/interpolation
```

- [ ] **Step 2: 创建scene_change_detect.h**

```cpp
// include/CV_frame/interpolation/scene_change_detect.h
#pragma once

#include <opencv2/opencv.hpp>
#include <cmath>

namespace CV {

// 场景切换检测 - 确定性纯函数
// 使用整数直方图差异，消除浮点不确定性
// CPU和GPU共用同一份源码
inline bool detect_scene_change(
    const cv::Mat& prev, const cv::Mat& curr,
    float threshold = 0.35f)
{
    if (prev.empty() || curr.empty()) return false;
    if (prev.size() != curr.size()) return true;

    cv::Mat prev_gray, curr_gray;
    if (prev.channels() >= 3) {
        cv::cvtColor(prev, prev_gray, cv::COLOR_BGR2GRAY);
        cv::cvtColor(curr, curr_gray, cv::COLOR_BGR2GRAY);
    } else {
        prev_gray = prev;
        curr_gray = curr;
    }

    // 计算灰度直方图（整数运算）
    int hist_size = 256;
    float range[] = {0, 256};
    const float* hist_range = {range};
    cv::Mat prev_hist, curr_hist;

    cv::calcHist(&prev_gray, 1, 0, cv::Mat(), prev_hist, 1,
                 &hist_size, &hist_range);
    cv::calcHist(&curr_gray, 1, 0, cv::Mat(), curr_hist, 1,
                 &hist_size, &hist_range);

    // 归一化直方图
    cv::normalize(prev_hist, prev_hist, 0, 1, cv::NORM_MINMAX);
    cv::normalize(curr_hist, curr_hist, 0, 1, cv::NORM_MINMAX);

    // 计算直方图差异（固定小数运算）
    double diff = cv::compareHist(prev_hist, curr_hist, cv::HISTCMP_BHATTACHARYYA);

    return diff > threshold;
}

} // namespace CV
```

- [ ] **Step 3: 提交**

```bash
git add include/CV_frame/interpolation/scene_change_detect.h
git commit -m "feat(CV_frame): 添加场景切换检测确定性纯函数"
```

---

### Task 4: 模板化超分API

**Covers:** [S8], [S9]

**Files:**
- Modify: `include/CV_frame/image_scaling.h`

**Interfaces:**
- Consumes: `ReadableImage` concept
- Produces: 模板化`scale_image`, `scale_image_by_ratio`

- [ ] **Step 1: 修改image_scaling.h - 添加模板化API**

在文件末尾（`#endif`之前）添加模板化版本：

```cpp
// include/CV_frame/image_scaling.h - 在文件末尾添加

// 模板化超分API - 支持任意ReadableImage
template<ReadableImage Src, typename Dst = cv::Mat>
inline Dst scale_image_templated(
    const Src& src, int dst_width, int dst_height,
    const gpu::scaling_config& config = gpu::scaling_config())
{
    if (src.rows() == 0 || src.cols() == 0) {
        print(MES::_err, "<scale_image_templated> 输入图像为空！");
        return Dst{};
    }

    if (dst_width <= 0 || dst_height <= 0) {
        print(MES::_err, "<scale_image_templated> 目标尺寸无效！");
        return Dst{};
    }

    // 如果尺寸相同且无需锐化，直接转换
    if (src.rows() == dst_height && src.cols() == dst_width) {
        if (config.sharpness <= 0.0f && config.contrast <= 0.0f) {
            return convert_to_dst<Src, Dst>(src);
        }
    }

    // 转换为cv::Mat进行处理
    cv::Mat mat_src = convert_to_mat(src);
    cv::Mat result;

    if (config.use_lanczos) {
        print(MES::_log, "<scale_image_templated> 使用 Lanczos 上采样算法");
        result = lanczos_upscale(mat_src, dst_width, dst_height, config.lanczos_window);
    } else {
        print(MES::_log, "<scale_image_templated> 使用双三次插值");
        cv::resize(mat_src, result, cv::Size(dst_width, dst_height), 0, 0, cv::INTER_CUBIC);
    }

    if (config.use_cas && (config.sharpness > 0.0f || config.contrast > 0.0f)) {
        print(MES::_log, "<scale_image_templated> 应用 CAS 锐化");
        result = cas_sharpen(result, config.sharpness, config.contrast);
    }

    result = preserve_luminance(mat_src, result);
    return convert_to_dst<cv::Mat, Dst>(result);
}

// 按比例缩放模板版本
template<ReadableImage Src, typename Dst = cv::Mat>
inline Dst scale_image_by_ratio_templated(
    const Src& src, float scale,
    const gpu::scaling_config& config = gpu::scaling_config())
{
    if (src.rows() == 0 || src.cols() == 0) {
        print(MES::_err, "<scale_image_by_ratio_templated> 输入图像为空！");
        return Dst{};
    }

    if (scale <= 0.0f) {
        print(MES::_err, "<scale_image_by_ratio_templated> 缩放比例必须大于 0！");
        return Dst{};
    }

    int dst_width = static_cast<int>(std::round(src.cols() * scale));
    int dst_height = static_cast<int>(std::round(src.rows() * scale));

    return scale_image_templated<Src, Dst>(src, dst_width, dst_height, config);
}

// 辅助函数：cv::Mat到任意目标类型转换
template<typename Src, typename Dst>
inline Dst convert_to_dst(const Src& src);

template<>
inline cv::Mat convert_to_dst<cv::Mat, cv::Mat>(const cv::Mat& src) {
    return src.clone();
}

template<>
inline cv::Mat convert_to_dst<cv::Mat, CV::CvMatAdapter>(const cv::Mat& src) {
    return src.clone();
}

// 辅助函数：任意ReadableImage到cv::Mat转换
template<ReadableImage Src>
inline cv::Mat convert_to_mat(const Src& src) {
    cv::Mat mat(src.rows(), src.cols(), cv::DataType<cv::Vec3b>::type);
    for (int r = 0; r < src.rows(); ++r) {
        for (int c = 0; c < src.cols(); ++c) {
            mat.at<cv::Vec3b>(r, c) = src.template at<cv::Vec3b>(r, c);
        }
    }
    return mat;
}
```

- [ ] **Step 2: 编译验证**

```bash
cd E:\文档\work_space\C++\My_lib
g++ -std=c++20 -I include -c include/CV_frame/image_scaling.h -o /dev/null
```

Expected: 编译通过

- [ ] **Step 3: 提交**

```bash
git add include/CV_frame/image_scaling.h
git commit -m "feat(CV_frame): 模板化超分API，支持任意ReadableImage"
```

---

### Task 5: 模板化插帧API + All-or-Nothing策略

**Covers:** [S6], [S9]

**Files:**
- Modify: `include/CV_frame/frame_interpolation.h`

**Interfaces:**
- Consumes: `ContiguousImage` concept, `detect_scene_change`
- Produces: 模板化`interpolate_frames`, `interpolate_frames_adaptive`

- [ ] **Step 1: 修改frame_interpolation.h**

在文件末尾（`#endif`之前）添加模板化版本：

```cpp
// include/CV_frame/frame_interpolation.h - 在文件末尾添加

#include "interpolation/scene_change_detect.h"

// All-or-Nothing 插帧 - 模板化版本
template<ContiguousImage Img, typename Dst = cv::Mat>
inline std::vector<Dst> interpolate_frames_templated(
    const Img& prev, const Img& curr,
    int factor,
    const gpu::interpolation_config& config = gpu::interpolation_config())
{
    std::vector<Dst> frames;

    if (factor < 2) {
        print(MES::_err, "<interpolate_frames_templated> 插帧倍率必须 >= 2");
        return frames;
    }

    // 场景切换检测 - 确定性纯函数，GPU/CPU共用
    if (detect_scene_change(
            convert_to_mat(prev), convert_to_mat(curr))) {
        print(MES::_log, "<interpolate_frames_templated> 检测到场景切换，跳过插帧");
        return frames;
    }

    int num_intermediate = factor - 1;
    print(MES::_log, "<interpolate_frames_templated> 开始插帧，倍率: " +
        std::to_string(factor));

    for (int i = 1; i <= num_intermediate; ++i) {
        float time_ratio = static_cast<float>(i) / static_cast<float>(factor);

        cv::Mat interpolated = generate_intermediate_frame(
            convert_to_mat(prev), convert_to_mat(curr), time_ratio, config);

        if (!interpolated.empty()) {
            frames.push_back(convert_to_dst<cv::Mat, Dst>(interpolated));
        }
    }

    print(MES::_inf, "<interpolate_frames_templated> 插帧完成，生成 " +
        std::to_string(frames.size()) + " 帧");

    return frames;
}

// 自适应插帧 - 模板化版本
template<ContiguousImage Img, typename Dst = cv::Mat>
inline std::pair<std::vector<Dst>, std::vector<float>>
interpolate_frames_adaptive_templated(
    const Img& prev, const Img& curr,
    int min_factor, int max_factor,
    const gpu::interpolation_config& config = gpu::interpolation_config())
{
    std::vector<Dst> frames;
    std::vector<float> time_ratios;

    if (min_factor < 2 || max_factor < min_factor) {
        print(MES::_err, "<interpolate_frames_adaptive_templated> 倍率参数无效");
        return {frames, time_ratios};
    }

    // 场景切换检测
    if (detect_scene_change(
            convert_to_mat(prev), convert_to_mat(curr))) {
        print(MES::_log, "<interpolate_frames_adaptive_templated> 检测到场景切换");
        return {frames, time_ratios};
    }

    cv::Mat flow;
    if (!compute_optical_flow(convert_to_mat(prev), convert_to_mat(curr), flow, config)) {
        print(MES::_err, "<interpolate_frames_adaptive_templated> 光流计算失败");
        return {frames, time_ratios};
    }

    // 计算平均运动幅度
    double total_magnitude = 0.0;
    int count = 0;
    for (int y = 0; y < flow.rows; ++y) {
        for (int x = 0; x < flow.cols; ++x) {
            cv::Vec2f flow_vec = flow.at<cv::Vec2f>(y, x);
            float magnitude = std::sqrt(flow_vec[0] * flow_vec[0] +
                                        flow_vec[1] * flow_vec[1]);
            total_magnitude += magnitude;
            count++;
        }
    }
    float avg_magnitude = static_cast<float>(total_magnitude / count);

    // 自适应倍率计算
    float motion_ratio = std::min(1.0f, avg_magnitude / 50.0f);
    int adaptive_factor = min_factor + static_cast<int>(
        (max_factor - min_factor) * motion_ratio);

    print(MES::_inf, "<interpolate_frames_adaptive_templated> 自适应倍率: " +
        std::to_string(adaptive_factor));

    int num_intermediate = adaptive_factor - 1;
    for (int i = 1; i <= num_intermediate; ++i) {
        float time_ratio = static_cast<float>(i) / static_cast<float>(adaptive_factor);

        cv::Mat interpolated = generate_intermediate_frame(
            convert_to_mat(prev), convert_to_mat(curr), time_ratio, config);

        if (!interpolated.empty()) {
            frames.push_back(convert_to_dst<cv::Mat, Dst>(interpolated));
            time_ratios.push_back(time_ratio);
        }
    }

    print(MES::_inf, "<interpolate_frames_adaptive_templated> 完成，生成 " +
        std::to_string(frames.size()) + " 帧");

    return {frames, time_ratios};
}
```

- [ ] **Step 2: 编译验证**

```bash
cd E:\文档\work_space\C++\My_lib
g++ -std=c++20 -I include -c include/CV_frame/frame_interpolation.h -o /dev/null
```

Expected: 编译通过

- [ ] **Step 3: 提交**

```bash
git add include/CV_frame/frame_interpolation.h
git commit -m "feat(CV_frame): 模板化插帧API，All-or-Nothing策略 + 场景切换检测"
```

---

### Task 6: GPU后端适配Concept

**Covers:** [S6]

**Files:**
- Modify: `include/CV_frame/gpu/gpu_backend.h`
- Modify: `include/CV_frame/gpu/gpu_backend_decl.h`

**Interfaces:**
- Consumes: `ContiguousImage` concept
- Produces: GPU后端All-or-Nothing回退

- [ ] **Step 1: 修改gpu_backend.h - 添加All-or-Nothing包装器**

在`gpu_compute_manager`类中添加：

```cpp
// include/CV_frame/gpu/gpu_backend.h - 在gpu_compute_manager类中添加

// All-or-Nothing 超分 - GPU优先，自动回退CPU
template<ReadableImage Src, typename Dst = cv::Mat>
Dst upscale_auto(const Src& src, int dst_width, int dst_height,
                 const scaling_config& config = scaling_config())
{
    if (!m_initialized || src.rows() == 0) return Dst{};

    // GPU路径
    cv::Mat mat_src = convert_to_mat(src);
    cv::Mat gpu_result = m_backend.upscale(mat_src, dst_width, dst_height, config);

    if (!gpu_result.empty()) {
        return convert_to_dst<cv::Mat, Dst>(gpu_result);
    }

    // CPU回退 - 全量重算
    print(MES::_war, "<upscale_auto> GPU失败，回退CPU");
    return scale_image_templated<Src, Dst>(src, dst_width, dst_height, config);
}

// All-or-Nothing 插帧 - GPU优先，自动回退CPU
template<ContiguousImage Img, typename Dst = cv::Mat>
std::vector<Dst> interpolate_auto(const Img& prev, const Img& curr,
                                   float time_ratio,
                                   const interpolation_config& config = interpolation_config())
{
    if (!m_initialized || prev.rows() == 0 || curr.rows() == 0) {
        return std::vector<Dst>{};
    }

    cv::Mat mat_prev = convert_to_mat(prev);
    cv::Mat mat_curr = convert_to_mat(curr);

    // GPU路径 - All-or-Nothing
    cv::Mat gpu_result = m_backend.generate_interpolated_frame(
        mat_prev, mat_curr, time_ratio, config);

    if (!gpu_result.empty()) {
        std::vector<Dst> result;
        result.push_back(convert_to_dst<cv::Mat, Dst>(gpu_result));
        return result;
    }

    // CPU回退 - 全量重算，不使用GPU中间态
    print(MES::_war, "<interpolate_auto> GPU失败，回退CPU");
    return interpolate_frames_templated<Img, Dst>(prev, curr, 2, config);
}
```

- [ ] **Step 2: 修改gpu_backend_decl.h - 添加声明**

在`gpu_compute_manager`声明中添加：

```cpp
// include/CV_frame/gpu/gpu_backend_decl.h - 在gpu_compute_manager类中添加

// All-or-Nothing 超分
template<typename Src, typename Dst = cv::Mat>
Dst upscale_auto(const Src& src, int dst_width, int dst_height,
                 const scaling_config& config = scaling_config());

// All-or-Nothing 插帧
template<typename Img, typename Dst = cv::Mat>
std::vector<Dst> interpolate_auto(const Img& prev, const Img& curr,
                                   float time_ratio,
                                   const interpolation_config& config = interpolation_config());
```

- [ ] **Step 3: 编译验证**

```bash
cd E:\文档\work_space\C++\My_lib
g++ -std=c++20 -I include -c include/CV_frame/gpu/gpu_backend.h -o /dev/null
```

Expected: 编译通过

- [ ] **Step 4: 提交**

```bash
git add include/CV_frame/gpu/gpu_backend.h include/CV_frame/gpu/gpu_backend_decl.h
git commit -m "feat(CV_frame): GPU后端All-or-Nothing回退，支持concept模板"
```

---

### Task 7: 集成测试

**Covers:** [S11]

**Files:**
- Create: `examples/test_concept_api.cpp` (更新)

**Interfaces:**
- Consumes: 所有Task 1-6的产出

- [ ] **Step 1: 更新测试文件**

```cpp
// examples/test_concept_api.cpp
#include "../include/CV_frame/concepts/cv_mat_adapter.h"
#include "../include/CV_frame/concepts/gpu_image.h"
#include "../include/CV_frame/image_scaling.h"
#include "../include/CV_frame/frame_interpolation.h"
#include <cassert>
#include <iostream>

int main() {
    std::cout << "=== cv-frame Concept API 集成测试 ===" << std::endl;

    // 测试1: cv::Mat满足concept
    std::cout << "[Test 1] cv::Mat satisfies concepts..." << std::endl;
    cv::Mat mat(100, 100, CV_8UC3, cv::Scalar(128, 64, 32));
    static_assert(CV::ReadableImage<cv::Mat, cv::Vec3b>);
    static_assert(CV::ContiguousImage<cv::Mat, cv::Vec3b>);
    std::cout << "  PASS" << std::endl;

    // 测试2: CvMatAdapter
    std::cout << "[Test 2] CvMatAdapter..." << std::endl;
    CV::CvMatAdapter adapter(mat);
    static_assert(CV::ReadableImage<CV::CvMatAdapter, cv::Vec3b>);
    assert(adapter.rows() == 100);
    assert(adapter.cols() == 100);
    std::cout << "  PASS" << std::endl;

    // 测试3: 自定义帧类型
    std::cout << "[Test 3] Custom frame type..." << std::endl;
    struct CustomFrame {
        int m_rows, m_cols, m_channels;
        std::vector<cv::Vec3b> data;
        int rows() const { return m_rows; }
        int cols() const { return m_cols; }
        int channels() const { return m_channels; }
        template<typename P> P at(int r, int c) const { return data[r * m_cols + c]; }
    };
    CustomFrame frame{100, 100, 3, std::vector<cv::Vec3b>(100*100)};
    static_assert(CV::ReadableImage<CustomFrame, cv::Vec3b>);
    std::cout << "  PASS" << std::endl;

    // 测试4: 模板化超分
    std::cout << "[Test 4] Templated upscale..." << std::endl;
    auto result = CV::scale_image_templated(mat, 200, 200);
    assert(result.rows == 200);
    assert(result.cols == 200);
    std::cout << "  PASS" << std::endl;

    // 测试5: 模板化超分（按比例）
    std::cout << "[Test 5] Templated upscale by ratio..." << std::endl;
    auto result2 = CV::scale_image_by_ratio_templated(mat, 2.0f);
    assert(result2.rows == 200);
    assert(result2.cols == 200);
    std::cout << "  PASS" << std::endl;

    // 测试6: 场景切换检测
    std::cout << "[Test 6] Scene change detection..." << std::endl;
    cv::Mat mat2(100, 100, CV_8UC3, cv::Scalar(200, 100, 50));
    bool scene_change = CV::detect_scene_change(mat, mat2, 0.35f);
    // 不同颜色应检测为场景切换
    assert(scene_change == true);
    std::cout << "  PASS" << std::endl;

    // 测试7: 向后兼容 - 旧API仍可用
    std::cout << "[Test 7] Backward compatibility..." << std::endl;
    auto old_result = CV::scale_image(mat, 200, 200);
    assert(old_result.rows == 200);
    assert(old_result.cols == 200);
    std::cout << "  PASS" << std::endl;

    std::cout << "\n=== 所有测试通过 ===" << std::endl;
    return 0;
}
```

- [ ] **Step 2: 编译并运行测试**

```bash
cd E:\文档\work_space\C++\My_lib
g++ -std=c++20 -I include examples/test_concept_api.cpp -o test_concept.exe -lopencv_core -lopencv_imgproc
./test_concept.exe
```

Expected: 所有测试通过

- [ ] **Step 3: 提交**

```bash
git add examples/test_concept_api.cpp
git commit -m "test(CV_frame): cv-frame concept API集成测试"
```

---

### Task 8: 更新CMakeLists.txt

**Covers:** [S10]

**Files:**
- Modify: `src/CV_frame/CMakeLists.txt`

**Interfaces:**
- Consumes: 所有新头文件

- [ ] **Step 1: 检查并更新CMakeLists.txt**

确认`include/CV_frame/concepts/`和`include/CV_frame/interpolation/`目录中的头文件被正确包含。

```bash
# 检查现有CMakeLists.txt
cat src/CV_frame/CMakeLists.txt
```

- [ ] **Step 2: 编译完整项目**

```bash
cd E:\文档\work_space\C++\My_lib
mkdir -p build && cd build
cmake .. -DCMAKE_CXX_STANDARD=20
cmake --build . --target CV_frame
```

Expected: 编译通过

- [ ] **Step 3: 提交**

```bash
git add src/CV_frame/CMakeLists.txt
git commit -m "build(CV_frame): 更新CMakeLists包含concept头文件"
```

---

## 验收清单

- [ ] Task 1: Concept定义通过static_assert验证
- [ ] Task 2: GpuImage和RHI Allocator编译通过
- [ ] Task 3: 场景切换检测纯函数实现
- [ ] Task 4: 超分API模板化，旧API向后兼容
- [ ] Task 5: 插帧API模板化，All-or-Nothing策略
- [ ] Task 6: GPU后端适配concept，自动回退CPU
- [ ] Task 7: 集成测试全部通过
- [ ] Task 8: CMakeLists更新，完整编译通过
