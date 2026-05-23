# CV_frame 模块

计算机视觉核心框架，提供图像采集、处理、目标检测、GPU 加速等完整的视觉处理能力。

## 模块概述

CV_frame 是一个模块化的计算机视觉框架，整合了图像采集、目标检测、GPU 加速处理等核心功能。主要特性：

- **多源图像采集**：支持 RGB 相机、RealSense 深度相机、屏幕捕获
- **目标检测**：基于 ONNX Runtime 的 YOLOv8 检测，支持 CPU/CUDA 加速
- **GPU 加速**：DirectX 12 / OpenGL 后端，支持图像放大、帧插值等高性能处理
- **图像处理**：图像缩放、帧插值、图像分割等算法
- **窗口管理**：Windows 窗口枚举与操作

## 子模块

| 子模块 | 说明 | 详细文档 |
|--------|------|----------|
| [camera](./camera/README.md) | 相机模块，支持 RGB 相机和 RealSense 深度相机 | [camera 模块](./camera/README.md) |
| [yolo](./yolo/README.md) | YOLO 目标检测模块，支持 YOLOv8 模型推理 | [yolo 模块](./yolo/README.md) |
| [gpu](./gpu/README.md) | GPU 加速模块，提供图像放大、帧插值等功能 | [gpu 模块](./gpu/README.md) |

## 核心组件

| 组件 | 头文件 | 说明 |
|------|--------|------|
| 主接口 | `cv_frame.h` | 模块主入口，包含全局配置 |
| 屏幕捕获 | `screen_capture.h` | 基于 DXGI Desktop Duplication 的高性能屏幕捕获（仅 Windows） |
| 窗口管理 | `window_manager.h` | Windows 窗口枚举与操作工具 |
| 图像缩放 | `image_scaling.h` | CPU 图像缩放算法 |
| 帧插值 | `frame_interpolation.h` | CPU 帧插值算法 |
| 图像分割 | `Felzenszwalb.h` | Felzenszwalb 图像分割算法 |
| 图像加载 | `stb_image_frame/image.h` | 基于 stb_image 的图像加载 |

## 快速开始

### 相机采集

```cpp
#include "CV_frame/camera/rgb_camera.h"
#include "thread/pool.hpp"

int main() {
    thread::pool.init(4);
    
    CV::RGB_Camera cam;
    cam.init(0, 30, false);
    cam.start();
    
    cv::Mat frame;
    while (true) {
        if (cam.get_color_image(frame)) {
            cv::imshow("Camera", frame);
            if (cv::waitKey(1) == 27) break;
        }
    }
    
    cam.stop();
    return 0;
}
```

### YOLO 目标检测

```cpp
#include "CV_frame/yolo/yolo.h"

int main() {
    CV::yolo::yolo_task_token token;
    token.init("yolo_env", "res/yolo/models/yolov8n.onnx", 1, true);
    
    cv::Mat img = cv::imread("test.jpg");
    token.img_rgb = std::make_shared<cv::Mat>(img);
    
    auto outputs = CV::yolo::inference(token);
    auto results = CV::yolo::analysis_v8(token, outputs, CV::yolo::COCO_80, true);
    
    for (const auto& det : results) {
        std::cout << "检测到: " << det.id 
                  << " 置信度: " << det.confidence << std::endl;
    }
    
    return 0;
}
```

### 屏幕捕获

```cpp
#include "CV_frame/screen_capture.h"

int main() {
    CV::screen_capture capture;
    capture.init(0, 30, false);
    capture.start();
    
    cv::Mat screen;
    while (true) {
        screen = capture.get_image();
        if (!screen.empty()) {
            cv::imshow("Screen", screen);
            if (cv::waitKey(1) == 27) break;
        }
    }
    
    capture.stop();
    return 0;
}
```

### GPU 图像放大

```cpp
#include "CV_frame/gpu/gpu.h"

int main() {
    CV::gpu::initialize();
    
    cv::Mat input = cv::imread("input.png");
    
    CV::gpu::scaling_config config;
    config.use_lanczos = true;
    config.use_cas = true;
    
    cv::Mat output = CV::gpu::upscale(input, 1920, 1080, config);
    
    CV::gpu::shutdown();
    return 0;
}
```

### 窗口管理

```cpp
#include "CV_frame/window_manager.h"

int main() {
    auto windows = CV::window_manager::enum_visible_windows();
    
    for (const auto& win : windows) {
        std::cout << "窗口: " << win.title << std::endl;
        std::cout << "  大小: " << (win.rect.right - win.rect.left) 
                  << "x" << (win.rect.bottom - win.rect.top) << std::endl;
    }
    
    auto results = CV::window_manager::search_windows("Chrome");
    if (!results.empty()) {
        CV::window_manager::bring_to_front(results[0].hwnd);
    }
    
    return 0;
}
```

## 依赖关系

### 外部依赖

| 依赖库 | 版本要求 | 说明 |
|--------|----------|------|
| OpenCV | >= 4.0 | 图像处理核心库 |
| ONNX Runtime | >= 1.0 | YOLO 模块推理引擎（可选） |
| librealsense2 | >= 2.50 | RealSense 相机支持（可选） |
| DirectX 11 | - | 屏幕捕获、GPU 模块（仅 Windows） |
| OpenGL | - | GPU 模块备选后端（可选） |

### 内部依赖

| 模块 | 路径 | 说明 |
|------|------|------|
| message | `message/print.hpp` | 日志输出 |
| thread | `thread/pool.hpp` | 线程池（相机模块必需） |
| file | `file/path.hpp` | 路径处理 |
| rhi | `rhi/rhi.h` | 渲染硬件接口（GPU 模块） |

## 文件结构

```
CV_frame/
├── camera/                    # 相机模块
│   ├── camera_base.h          # 相机基类
│   ├── rgb_camera.h           # RGB 相机
│   └── realsense_camera.h     # RealSense 深度相机
├── gpu/                       # GPU 加速模块
│   ├── gpu.h                  # GPU 主接口
│   ├── gpu_backend.h          # GPU 后端实现
│   └── compute_shaders.h      # 计算着色器
├── yolo/                      # YOLO 目标检测模块
│   ├── yolo.h                 # YOLO 主接口
│   ├── yolo_types.h           # 类型定义
│   ├── COCO_80.h              # COCO 类别标签
│   ├── analysis/              # 后处理分析
│   └── utils/                 # 工具函数
├── stb_image_frame/           # 图像加载
│   └── image.h
├── cv_frame.h                 # 模块主入口
├── screen_capture.h           # 屏幕捕获
├── screen_capture_decl.h      # 屏幕捕获声明
├── window_manager.h           # 窗口管理
├── image_scaling.h            # 图像缩放
├── frame_interpolation.h      # 帧插值
└── Felzenszwalb.h             # 图像分割
```

## 编译配置

### Header-only 模式（默认）

直接包含头文件即可使用：

```cpp
#include "CV_frame/cv_frame.h"
```

### 编译库模式

定义 `CV_FRAME_GPU_COMPILATION` 宏，仅包含声明：

```cpp
#define CV_FRAME_GPU_COMPILATION
#include "CV_frame/cv_frame.h"
```

### 可选功能宏

| 宏定义 | 说明 |
|--------|------|
| `REALSENSE2_FOUND` | 启用 RealSense 相机支持 |
| `USE_CUDA` | 启用 ONNX Runtime CUDA 加速 |
| `CV_FRAME_GPU_COMPILATION` | 编译库模式 |

## 注意事项

1. **线程池初始化**：使用相机模块前必须初始化线程池 `thread::pool.init()`
2. **Windows 平台**：屏幕捕获和窗口管理功能仅支持 Windows
3. **GPU 后端选择**：Windows 推荐 DirectX 12，跨平台使用 OpenGL
4. **资源释放**：各模块在析构时自动释放资源，无需手动调用 `stop()`
