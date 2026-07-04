# CV_frame GPU 模块

GPU 加速图像处理模块，提供高性能的图像放大、帧插值等功能。

## 模块概述

本模块利用 GPU 计算着色器加速图像处理任务，支持 DirectX 12 和 OpenGL 后端。通过 RHI（渲染硬件接口）抽象层实现跨平台兼容。

### 主要特性

- **多后端支持**：DirectX 12（Windows）、OpenGL（跨平台）
- **自动后端选择**：根据平台自动选择最优后端
- **CPU 回退**：GPU 处理失败时自动回退到 CPU 实现
- **计算着色器**：Lanczos 放大、CAS 锐化、光流计算、帧插值

## 文件结构

| 文件 | 说明 |
|------|------|
| `gpu.h` | GPU 加速主接口，提供便捷的 API 封装 |
| `gpu_backend.h` | GPU 后端实现，包含完整的 GPU 操作逻辑 |
| `gpu_backend_decl.h` | GPU 后端声明，用于编译库模式 |
| `compute_shaders.h` | 计算着色器源码（GLSL/HLSL） |

## 核心类

### gpu_backend_type（后端类型枚举）

```cpp
enum class gpu_backend_type {
    none,        // 未初始化
    directx12,   // DirectX 12（仅 Windows）
    opengl,      // OpenGL
    vulkan,      // Vulkan（预留）
    cpu          // CPU 回退
};
```

### scaling_config（放大配置）

```cpp
struct scaling_config {
    float sharpness = 0.0f;      // 锐化强度（0.0 ~ 2.0）
    float contrast = 0.0f;       // 对比度增强（0.0 ~ 1.0）
    bool use_lanczos = true;     // 使用 Lanczos 算法
    bool use_cas = true;         // 启用 CAS 锐化
    int lanczos_window = 3;      // Lanczos 窗口大小（通常 2-5）
};
```

### interpolation_config（插值配置）

```cpp
struct interpolation_config {
    bool use_bidirectional = true;   // 双向光流
    
    // Farneback 光流参数
    float pyr_scale = 0.5f;          // 金字塔缩放比例
    int levels = 2;                  // 金字塔层数
    int winsize = 15;                // 窗口大小
    int iterations = 2;              // 迭代次数
    int poly_n = 5;                  // 多项式展开阶数
    double poly_sigma = 1.1;         // 高斯标准差
};
```

### gpu_device_info（设备信息）

```cpp
struct gpu_device_info {
    gpu_backend_type backend = gpu_backend_type::none;
    std::string device_name;              // 设备名称
    size_t vram_mb = 0;                   // 显存大小（MB）
    uint32_t max_work_group_size = 0;     // 最大工作组大小
    bool is_initialized = false;          // 是否已初始化
};
```

### gpu_backend（GPU 后端类）

```cpp
class gpu_backend {
public:
    bool initialize(gpu_backend_type preferred = gpu_backend_type::none);
    void shutdown();
    
    bool is_initialized() const;
    gpu_backend_type get_backend_type() const;
    const gpu_device_info& get_device_info() const;
    
    // 核心操作
    cv::Mat upscale(const cv::Mat& input, int dst_width, int dst_height,
                    const scaling_config& config = {});
    cv::Mat compute_optical_flow(const cv::Mat& prev, const cv::Mat& curr,
                                  const interpolation_config& config = {});
    cv::Mat motion_compensate(const cv::Mat& frame, const cv::Mat& flow, float time_ratio);
    cv::Mat blend_frames(const cv::Mat& frame1, const cv::Mat& frame2, float time_ratio);
    cv::Mat generate_interpolated_frame(const cv::Mat& prev, const cv::Mat& curr,
                                         float time_ratio, const interpolation_config& config = {});
    
    std::string get_backend_summary() const;
};
```

### gpu_compute_manager（GPU 计算管理器）

单例模式，管理 GPU 后端生命周期：

```cpp
class gpu_compute_manager {
public:
    static gpu_compute_manager& instance();

    bool initialize(gpu_backend_type preferred = gpu_backend_type::none);
    void shutdown();

    gpu_backend& get_backend();
    bool is_initialized() const;
    std::string get_info() const;

    cv::Mat upscale(const cv::Mat& input, int dst_width, int dst_height,
                    const scaling_config& config = {});
    cv::Mat upscale_by_ratio(const cv::Mat& input, float scale,
                             const scaling_config& config = {});
    cv::Mat generate_interpolated_frame(const cv::Mat& prev, const cv::Mat& curr,
                                         float time_ratio, const interpolation_config& config = {});

    // All-or-Nothing 模板化API
    template<typename Src, typename Dst = cv::Mat>
    Dst upscale_auto(const Src& src, int dst_width, int dst_height,
                     const scaling_config& config = {});

    template<typename Src, typename Dst = cv::Mat>
    Dst upscale_by_ratio_auto(const Src& src, float scale,
                              const scaling_config& config = {});

    template<typename Img, typename Dst = cv::Mat>
    std::vector<Dst> interpolate_auto(const Img& prev, const Img& curr,
                                       float time_ratio,
                                       const interpolation_config& config = {});
};
```

## 主要功能

### 1. 图像放大（Lanczos 算法）

使用 Lanczos 重采样算法进行高质量图像放大，支持可配置的窗口大小。

**算法原理**：
- Lanczos 核函数：`L(x) = sinc(x) * sinc(x/a)`，其中 `a` 为窗口大小
- 分离式 2D 卷积：先水平后垂直，减少计算量
- 边界处理：使用镜像边界扩展

### 2. CAS 锐化

对比度自适应锐化（Contrast Adaptive Sharpening），增强图像细节。

**算法原理**：
- 计算局部平均值（3x3 邻域）
- 差值增强：`output = center + sharpness * (center - avg)`
- 对比度调整：`output = mid + (output - mid) * (1 + contrast * 0.5)`

### 3. 光流计算

基于块匹配的光流估计算法，用于运动检测。

**算法原理**：
- 在搜索范围内寻找最小 SAD（绝对差之和）的位移
- 支持可配置的块大小和搜索范围

### 4. 运动补偿

根据光流场进行帧扭曲，实现运动补偿。

**算法原理**：
- 根据光流和时间比例计算目标位置
- 双线性插值获取扭曲后的像素值

### 5. 帧插值

基于双向光流的帧插值，生成中间帧。

**算法原理**：
- 计算前向光流：`prev → curr`
- 计算后向光流：`curr → prev`
- 扭曲两帧到中间时刻
- 混合扭曲后的帧

## 使用示例

### 基本初始化

```cpp
#include "CV_frame/gpu/gpu.h"

// 初始化 GPU 后端（自动选择最优后端）
CV::gpu::initialize();

// 查看当前后端信息
std::cout << CV::gpu::get_backend_info() << std::endl;

// 使用完毕后关闭
CV::gpu::shutdown();
```

### 指定后端类型

```cpp
#include "CV_frame/gpu/gpu.h"

// 强制使用 OpenGL 后端
CV::gpu::initialize(CV::gpu::gpu_backend_type::opengl);

// 或强制使用 DirectX 12 后端（仅 Windows）
CV::gpu::initialize(CV::gpu::gpu_backend_type::directx12);
```

### 图像放大

```cpp
#include "CV_frame/gpu/gpu.h"
#include <opencv2/opencv.hpp>

CV::gpu::initialize();

cv::Mat input = cv::imread("input.png");

// 配置放大参数
CV::gpu::scaling_config config;
config.lanczos_window = 3;    // Lanczos 窗口大小
config.use_lanczos = true;    // 使用 Lanczos 算法
config.use_cas = true;        // 启用 CAS 锐化
config.sharpness = 0.5f;      // 锐化强度

// 指定目标尺寸放大
cv::Mat output = CV::gpu::upscale(input, 1920, 1080, config);

// 或按比例放大
cv::Mat output2 = CV::gpu::upscale_by_ratio(input, 2.0f, config);

CV::gpu::shutdown();
```

### 帧插值

```cpp
#include "CV_frame/gpu/gpu.h"
#include <opencv2/opencv.hpp>

CV::gpu::initialize();

cv::Mat prev_frame = cv::imread("frame_001.png");
cv::Mat curr_frame = cv::imread("frame_002.png");

// 配置插值参数
CV::gpu::interpolation_config config;
config.use_bidirectional = true;  // 双向光流

// 生成单个中间帧（time_ratio: 0.0 ~ 1.0）
cv::Mat mid_frame = CV::gpu::interpolate_frame(prev_frame, curr_frame, 0.5f, config);

// 批量生成多个中间帧（factor: 插值倍数）
std::vector<cv::Mat> frames = CV::gpu::interpolate_frames(prev_frame, curr_frame, 4, config);

CV::gpu::shutdown();
```

### 完整示例：视频帧率提升

```cpp
#include "CV_frame/gpu/gpu.h"
#include <opencv2/opencv.hpp>
#include <iostream>

void upscale_video_fps(const std::string& input_path, const std::string& output_path, int factor) {
    CV::gpu::initialize();
    
    cv::VideoCapture cap(input_path);
    int width = static_cast<int>(cap.get(cv::CAP_PROP_FRAME_WIDTH));
    int height = static_cast<int>(cap.get(cv::CAP_PROP_FRAME_HEIGHT));
    double fps = cap.get(cv::CAP_PROP_FPS);
    int total_frames = static_cast<int>(cap.get(cv::CAP_PROP_FRAME_COUNT));
    
    cv::VideoWriter writer(output_path, cv::VideoWriter::fourcc('m', 'p', '4', 'v'),
                           fps * factor, cv::Size(width, height));
    
    cv::Mat prev, curr;
    cap >> prev;
    
    CV::gpu::interpolation_config config;
    config.use_bidirectional = true;
    
    int frame_count = 1;
    while (cap >> curr, !curr.empty()) {
        writer << prev;
        
        auto intermediate = CV::gpu::interpolate_frames(prev, curr, factor, config);
        for (const auto& frame : intermediate) {
            writer << frame;
        }
        
        prev = curr;
        std::cout << "处理进度: " << frame_count++ << "/" << total_frames << std::endl;
    }
    
    writer << prev;
    CV::gpu::shutdown();
}
```

## 计算着色器

### 支持的着色器

| 着色器 | GLSL | HLSL | 说明 |
|--------|------|------|------|
| Lanczos 放大 | ✅ | ✅ | 高质量图像放大 |
| CAS 锐化 | ✅ | ✅ | 对比度自适应锐化 |
| 光流计算 | ✅ | ✅ | 块匹配光流估计 |
| 运动补偿 | ✅ | ✅ | 帧扭曲 |
| 帧混合 | ✅ | ✅ | 线性混合 |

### 着色器获取函数

```cpp
namespace CV::gpu::shaders {
    const char* get_lanczos_shader(gpu_backend_type backend);
    const char* get_cas_shader(gpu_backend_type backend);
    const char* get_optical_flow_shader(gpu_backend_type backend);
    const char* get_motion_compensate_shader(gpu_backend_type backend);
    const char* get_frame_blend_shader(gpu_backend_type backend);
}
```

## 依赖关系

### 外部依赖

| 依赖 | 说明 |
|------|------|
| OpenCV | 图像处理基础库 |
| OpenGL | 跨平台图形 API（可选） |
| DirectX 12 | Windows 图形 API（可选，仅 Windows） |

### 内部依赖

| 模块 | 路径 | 说明 |
|------|------|------|
| RHI | `../../rhi/rhi.h` | 渲染硬件接口抽象层 |
| Compute Shader | `../../rhi/compute_shader.h` | 计算着色器调度器 |
| OpenGL Context | `../../rhi/opengl/gl_context.h` | OpenGL 上下文管理 |
| DX12 Device | `../../rhi/directx12/dx12_device.h` | DirectX 12 设备管理 |
| Image Scaling | `../image_scaling.h` | CPU 图像缩放（回退用） |
| Message | `../../message/print.hpp` | 日志输出 |

## 后端选择策略

模块按以下优先级自动选择 GPU 后端：

1. **DirectX 12**（仅 Windows）：性能最优，推荐使用
2. **OpenGL**：跨平台兼容，作为备选方案
3. **CPU 回退**：GPU 处理失败时自动回退到 CPU 实现

## 编译模式

### Header-only 模式（默认）

直接包含头文件即可使用，无需额外编译配置。

```cpp
#include "CV_frame/gpu/gpu.h"
```

### 编译库模式

定义 `CV_FRAME_GPU_COMPILATION` 宏，仅包含声明，需链接实现库。

```cpp
#define CV_FRAME_GPU_COMPILATION
#include "CV_frame/gpu/gpu.h"
```

## 注意事项

1. **线程安全**：`gpu_compute_manager` 使用单例模式，初始化和关闭操作需在主线程进行
2. **内存管理**：GPU 资源在 `shutdown()` 时自动释放
3. **错误处理**：GPU 处理失败时会自动回退到 CPU 实现
4. **性能建议**：批量处理图像时保持 GPU 初始化状态，避免频繁初始化/关闭
5. **纹理尺寸限制**：DirectX 12 后端支持最大 16384x16384 纹理

## 性能优化建议

1. **批量处理**：一次初始化后处理多张图像，避免重复初始化开销
2. **合适的窗口大小**：Lanczos 窗口大小 3 通常足够，更大的窗口增加计算量但效果提升有限
3. **锐化强度**：锐化强度 0.5 左右效果较好，过大会引入 artifacts
4. **光流参数**：对于快速运动场景，增大搜索范围；对于慢速运动，减小搜索范围提高速度
