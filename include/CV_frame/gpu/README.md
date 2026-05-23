# CV_frame GPU 模块

GPU 加速图像处理模块，提供高性能的图像放大、帧插值等功能。

## 模块概述

本模块利用 GPU 计算着色器加速图像处理任务，支持 DirectX 12 和 OpenGL 后端。通过 RHI（渲染硬件接口）抽象层实现跨平台兼容。

### 文件结构

| 文件 | 说明 |
|------|------|
| `gpu.h` | GPU 加速主接口，提供便捷的 API 封装 |
| `gpu_backend.h` | GPU 后端实现，包含完整的 GPU 操作逻辑 |
| `gpu_backend_decl.h` | GPU 后端声明，用于编译库模式 |
| `compute_shaders.h` | 计算着色器源码（GLSL/HLSL） |

## 主要功能

### 1. 图像放大（Lanczos 算法）

使用 Lanczos 重采样算法进行高质量图像放大，支持可配置的窗口大小。

### 2. CAS 锐化

对比度自适应锐化（Contrast Adaptive Sharpening），增强图像细节。

### 3. 光流计算

基于块匹配的光流估计算法，用于运动检测。

### 4. 运动补偿

根据光流场进行帧扭曲，实现运动补偿。

### 5. 帧插值

基于双向光流的帧插值，生成中间帧。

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
config.motion_threshold = 5.0f;   // 运动阈值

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

## 配置参数说明

### scaling_config（放大配置）

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `sharpness` | float | 0.0f | 锐化强度 |
| `contrast` | float | 0.0f | 对比度增强 |
| `use_lanczos` | bool | true | 使用 Lanczos 算法 |
| `use_cas` | bool | true | 启用 CAS 锐化 |
| `lanczos_window` | int | 3 | Lanczos 窗口大小（通常 2-5） |

### interpolation_config（插值配置）

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `interpolation_factor` | int | 2 | 插值倍数 |
| `use_adaptive` | bool | false | 自适应插值 |
| `motion_threshold` | float | 5.0f | 运动检测阈值 |
| `use_temporal_filter` | bool | false | 时域滤波 |
| `use_bidirectional` | bool | true | 双向光流 |
| `pyr_scale` | float | 0.5f | 金字塔缩放比例 |
| `levels` | int | 2 | 金字塔层数 |
| `winsize` | int | 15 | 窗口大小 |
| `iterations` | int | 2 | 迭代次数 |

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
| RHI | `rhi/rhi.h` | 渲染硬件接口抽象层 |
| Compute Shader | `rhi/compute_shader.h` | 计算着色器调度器 |
| OpenGL Context | `rhi/opengl/gl_context.h` | OpenGL 上下文管理 |
| DX12 Device | `rhi/directx12/dx12_device.h` | DirectX 12 设备管理 |
| Image Scaling | `CV_frame/image_scaling.h` | CPU 图像缩放（回退用） |
| Message | `message/print.hpp` | 日志输出 |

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

## 支持的后端类型

```cpp
enum class gpu_backend_type {
    none,        // 未初始化
    directx12,   // DirectX 12（仅 Windows）
    opengl,      // OpenGL
    vulkan,      // Vulkan（预留）
    cpu          // CPU 回退
};
```
