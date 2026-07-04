# cv-frame C++20 Concepts API 设计规范

> [!NOTE]
> This document may not reflect the current implementation.
> See the final report for up-to-date state:
> [Final Report](../reports/cv-frame-concept-api.md)

## [S1] 问题

当前cv-frame模块所有超分/插帧算法硬编码使用`cv::Mat`，限制了灵活性：
- 无法直接处理自定义帧类型
- 无法利用GPU buffer的零拷贝路径
- 无法支持不同内存布局（planar/interleaved）
- GPU/CPU回退机制缺乏统一抽象

## [S2] 设计目标

1. 使用C++20 concepts定义图像容器接口，支持任意STL容器和自定义类型
2. 模板化像素类型，编译期确定，零开销抽象
3. 模板化返回类型，支持零拷贝输出到自定义容器
4. GPU优先自动回退CPU，All-or-Nothing策略，对调用方透明
5. RHI保持通用GPU抽象层，CV_frame通过适配器桥接

## [S3] Concept两层分离

```cpp
// include/CV_frame/concepts/image_concepts.h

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

## [S4] cv::Mat适配器

```cpp
// include/CV_frame/concepts/cv_mat_adapter.h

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

} // namespace CV
```

## [S5] 零拷贝返回与生命周期管理

```cpp
// 自定义容器持有RHI Buffer的shared_ptr
template<typename Pixel>
class GpuImage {
    std::shared_ptr<rhi::buffer> m_buffer;
    int m_rows, m_cols, m_channels;
public:
    // ... 接口实现
};

// cv::Mat自定义Allocator绑定RHI Buffer
class RHIBufferAllocator : public cv::MatAllocator {
    std::shared_ptr<rhi::buffer> m_buffer;
public:
    RHIBufferAllocator(std::shared_ptr<rhi::buffer> buf)
        : m_buffer(std::move(buf)) {}

    void deallocate(cv::UMatData* u) const override {
        delete u;
        // shared_ptr析构时自动释放RHI Buffer
    }
    // allocate等虚函数按需实现
};
```

关键约束：
- RHI Buffer必须处于Host Readable/Writeable状态
- D3D12: Readback Heap; Vulkan: Host Visible Memory
- cv::Mat引用计数归零时自动触发shared_ptr析构

## [S6] GPU回退：All-or-Nothing策略

```cpp
// 对外只暴露顶层函数，内部封装完整GPU try -> CPU fallback
template<ContiguousImage Img>
auto interpolate_frames(const Img& prev, const Img& curr, float t)
    -> std::vector<typename Img::value_type>;

// 内部错误码语义
enum class RHIComputeStatus {
    SUCCESS,
    FALLBACK_CPU_FULL,      // GPU彻底失败，CPU从头重算
    FALLBACK_CPU_PARTIAL,   // 慎用：GPU部分成功需回读中间结果
    DEVICE_LOST             // 设备丢失，需重建上下文
};
```

插帧pipeline强制All-or-Nothing：
- GPU光流成功但插帧失败 → 主动丢弃光流显存 → CPU全量重算
- 不向上传递"部分成功"状态
- 避免PCIe中间态数据搬运开销

## [S7] 场景切换检测：确定性纯函数

```cpp
// include/CV_frame/interpolation/scene_change_detect.h

namespace CV {

// 使用整数直方图差异，消除浮点不确定性
// 标记为constexpr/inline，CPU和GPU共用同一份源码
inline bool detect_scene_change(
    const cv::Mat& prev, const cv::Mat& curr,
    float threshold = 0.35f)
{
    // 固定小数运算，避免fast-math差异
    // 阈值参数化，允许运行时微调
}

} // namespace CV
```

## [S8] CAS CPU降级方案

CPU回退路径使用OpenCV可分离滤波器实现Unsharp Mask：
- USM = 原图 + 强度 × (原图 - 高斯模糊图)
- 使用`getGaussianKernel` + `filter2D`拆解为两次1D卷积
- 比直接2D卷积快一个数量级

可选QualityHint枚举控制降级级别：
```cpp
enum class QualityHint {
    HIGH,    // GPU全功能
    MEDIUM,  // CPU: Lanczos + 弱USM
    LOW      // CPU: 双线性放大，不锐化
};
```

## [S9] API重构示例

### 超分API

```cpp
// 旧API
inline cv::Mat scale_image(const cv::Mat& src, int w, int h, const scaling_config& config);

// 新API - 模板化输入输出
template<ReadableImage Src, typename Dst = cv::Mat>
inline Dst scale_image(const Src& src, int w, int h,
                       const scaling_config& config = {});

// 便捷版本：按比例缩放
template<ReadableImage Src, typename Dst = cv::Mat>
inline Dst scale_image_by_ratio(const Src& src, float scale,
                                const scaling_config& config = {});
```

### 插帧API

```cpp
// 新API - All-or-Nothing，模板化
template<ContiguousImage Img, typename Dst = cv::Mat>
inline std::vector<Dst> interpolate_frames(
    const Img& prev, const Img& curr,
    int factor,
    const interpolation_config& config = {});

// 自适应插帧
template<ContiguousImage Img, typename Dst = cv::Mat>
inline std::pair<std::vector<Dst>, std::vector<float>>
interpolate_frames_adaptive(
    const Img& prev, const Img& curr,
    int min_factor, int max_factor,
    const interpolation_config& config = {});
```

## [S10] 实施顺序

1. 基础设施：Concept定义 + cv::Mat适配器 + 单元测试
2. 超分模块：重构`image_scaling.h`，GPU回退验证
3. 插帧模块：重构`frame_interpolation.h`，场景切换检测提取
4. GPU后端：适配`gpu_backend.h`，All-or-Nothing策略实现
5. RHI Allocator：零拷贝返回的生命周期管理
6. 集成测试：全路径验证

## [S11] 验收标准

- [ ] Concept编译期约束通过static_assert验证
- [ ] cv::Mat向后兼容，现有API无需修改
- [ ] 自定义帧类型可编译通过
- [ ] GPU回退路径All-or-Nothing，无中间态泄露
- [ ] 零拷贝返回无悬空指针
- [ ] 场景切换检测GPU/CPU行为一致
- [ ] CAS CPU降级使用可分离滤波器
