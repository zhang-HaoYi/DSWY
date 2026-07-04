# CV_frame 模块

计算机视觉核心框架，提供图像采集、处理、目标检测、GPU 加速等完整的视觉处理能力。

## 模块概述

CV_frame 是一个模块化的计算机视觉框架，整合了图像采集、目标检测、GPU 加速处理等核心功能。主要特性：

- **多源图像采集**：支持 RGB 相机、RealSense 深度相机、屏幕捕获
- **目标检测**：基于 ONNX Runtime 的 YOLOv8 检测，支持 CPU/CUDA 加速
- **GPU 加速**：DirectX 12 / OpenGL 后端，支持图像放大、帧插值等高性能处理
- **图像处理**：图像缩放（Lanczos、CAS 锐化）、帧插值（光流法）、亮度保持
- **图像哈希识别**：aHash/dHash/pHash/颜色直方图哈希，素材库管理，多线程加速
- **C++20 Concepts API**：ReadableImage/ContiguousImage concept，支持任意容器类型，GPU优先自动回退CPU
- **屏幕捕获**：基于 DXGI Desktop Duplication 的高性能屏幕捕获
- **窗口管理**：Windows 窗口枚举、查找、管理工具

## 目录结构

```
CV_frame/
├── camera/                  # 相机采集模块
│   ├── camera_base.h        # 相机基类
│   ├── rgb_camera.h         # RGB 相机实现
│   ├── realsense_camera.h   # RealSense 深度相机实现
│   └── camera.h             # 旧版相机类（兼容）
├── concepts/                # C++20 Concepts API
│   ├── image_concepts.h     # ReadableImage/ContiguousImage concept定义
│   ├── cv_mat_adapter.h     # cv::Mat适配器
│   ├── gpu_image.h          # GpuImage容器（零拷贝RHI Buffer）
│   └── rhi_allocator.h      # RHIBufferAllocator（cv::Mat绑定）
├── interpolation/           # 插帧工具
│   └── scene_change_detect.h # 场景切换检测确定性纯函数
├── gpu/                     # GPU 加速模块
│   ├── gpu.h                # GPU 主接口
│   ├── gpu_backend.h        # GPU 后端实现
│   ├── gpu_backend_decl.h   # GPU 后端声明
│   └── compute_shaders.h    # 计算着色器源码
├── yolo/                    # YOLO 目标检测模块
│   ├── yolo.h               # YOLO 主接口
│   ├── yolo_types.h         # 类型定义
│   ├── COCO_80.h            # COCO 80 类别定义
│   ├── analysis/            # 结果分析
│   └── utils/               # 工具函数
├── stb_image_frame/         # STB 图像加载
├── cv_frame.h               # 模块主入口
├── screen_capture.h         # 屏幕捕获
├── window_manager.h         # 窗口管理器
├── frame_interpolation.h    # 帧插值
├── image_scaling.h          # 图像缩放
└── Felzenszwalb.h           # 图像分割算法
```

## 核心功能

### 1. 图像缩放（image_scaling.h）

高质量图像缩放，支持多种算法：

- **Lanczos 重采样**：高质量上采样算法，支持可配置窗口大小（默认 3）
- **CAS 锐化**：对比度自适应锐化，增强图像细节
- **亮度保持**：自动保持输入输出图像亮度一致性

```cpp
#include "CV_frame/image_scaling.h"

cv::Mat input = cv::imread("input.png");

// 按比例缩放（使用 Lanczos + CAS）
CV::gpu::scaling_config config;
config.sharpness = 0.5f;
config.contrast = 0.1f;
cv::Mat output = CV::scale_image_by_ratio(input, 2.0f, config);

// 指定目标尺寸
cv::Mat output2 = CV::scale_image(input, 1920, 1080);

// 按比例缩小
cv::Mat small = CV::downscale_image(input, 0.5f);
```

### 2. C++20 Concepts API（concepts/）

使用C++20 concepts拓宽API，支持任意容器类型：

```cpp
#include "CV_frame/concepts/cv_mat_adapter.h"
#include "CV_frame/image_scaling.h"

// cv::Mat直接使用（向后兼容）
cv::Mat result = CV::scale_image(mat, 200, 200);

// 自定义帧类型
struct MyFrame {
    int rows() const;
    int cols() const;
    int channels() const;
    template<typename P> P at(int r, int c) const;
};

MyFrame frame{...};
auto result2 = CV::scale_image_templated<MyFrame>(frame, 200, 200);

// 模板化插帧（All-or-Nothing GPU回退）
auto frames = CV::interpolate_frames_templated<MyFrame>(frame1, frame2, 4);
```

**Concept层次**：
- `ReadableImage<T, Pixel>` - 基础读取：rows(), cols(), channels(), at<P>()
- `ContiguousImage<T, Pixel>` - 连续内存：data(), pitch(), is_continuous()

### 3. 帧插值（frame_interpolation.h）

基于光流的帧插值，用于视频帧率提升：

- **光流计算**：Farneback 算法计算帧间运动
- **运动补偿**：根据光流场扭曲帧
- **双向插值**：前后向光流结合，提高插值质量
- **自适应插值**：根据运动幅度自动调整插值帧数

```cpp
#include "CV_frame/frame_interpolation.h"

cv::Mat prev = cv::imread("frame1.png");
cv::Mat curr = cv::imread("frame2.png");

// 固定倍率插帧
std::vector<cv::Mat> frames = CV::interpolate_frames_fixed(prev, curr, 4);

// 自适应插帧（根据运动幅度调整）
auto [frames, ratios] = CV::interpolate_frames_adaptive(prev, curr, 2, 4);
```

### 4. 屏幕捕获（screen_capture.h）

基于 DXGI Desktop Duplication 的高性能屏幕捕获：

- **多显示器支持**：自动枚举所有显示器，支持动态切换
- **高性能捕获**：直接获取 GPU 纹理，避免 CPU 拷贝
- **帧率控制**：精确的帧率控制
- **线程安全**：独立捕获线程，不阻塞主线程

```cpp
#include "CV_frame/screen_capture.h"

CV::screen_capture cap;

// 初始化（显示器索引=0, 帧率=60, 不显示预览）
cap.init(0, 60, false);

// 启动捕获
cap.start();

// 获取屏幕截图
cv::Mat screen;
while (true) {
    screen = cap.get_image();
    if (!screen.empty()) {
        cv::imshow("Screen", screen);
        if (cv::waitKey(1) == 27) break;
    }
}

cap.stop();
```

### 5. 窗口管理器（window_manager.h）

Windows 窗口枚举与管理工具：

```cpp
#include "CV_frame/window_manager.h"

// 枚举所有可见窗口
auto windows = CV::window_manager::enum_visible_windows();

// 按标题搜索窗口
auto results = CV::window_manager::search_windows("Chrome");

// 按窗口标题查找
HWND hwnd = CV::window_manager::find_window_by_title("Notepad");

// 打印所有窗口信息
CV::window_manager::print_all_windows();
```

### 6. 模块初始化（cv_frame.h）

```cpp
#include "CV_frame/cv_frame.h"

// 查询 CUDA 设备数量
int cuda_count = CV::cuda_devices;

// 设置 OpenCV 线程数
CV::set_num_threads(4);  // 使用 4 个线程
CV::set_num_threads(-1); // 使用所有 CPU 核心
```

## 子模块

| 子模块 | 说明 | 文档 |
|--------|------|------|
| [camera](camera/README.md) | 相机采集模块，支持 RGB 相机、RealSense 深度相机 | [README](camera/README.md) |
| [gpu](gpu/README.md) | GPU 加速模块，支持 DirectX 12 / OpenGL 后端 | [README](gpu/README.md) |
| [yolo](yolo/README.md) | YOLO 目标检测模块，支持 YOLOv8 | [README](yolo/README.md) |
| [image_hash](image_hash/README.md) | 图像哈希识别模块，支持去重/相似搜索/素材库管理 | [README](image_hash/README.md) |

## 依赖关系

### 外部依赖

| 依赖库 | 版本要求 | 说明 |
|--------|---------|------|
| OpenCV | >= 4.0 | 图像处理核心库 |
| CUDA | 可选 | GPU 加速（OpenCV CUDA 模块） |

### 内部依赖

| 依赖模块 | 路径 | 说明 |
|----------|------|------|
| message | `../message/print.hpp` | 日志输出模块 |
| rhi | `../rhi/rhi.h` | 渲染硬件接口（GPU 模块） |
| thread | `../thread/pool.hpp` | 线程池（相机模块、图像哈希） |
| file | `../file/path.hpp` | 文件路径工具（素材库路径） |
| id | `../id/uid.hpp` | 唯一标识（素材库条目标识） |
| nlohmann/json | 外部 | 素材库元数据 JSON 读写 |

## 使用示例

### 完整工作流示例

```cpp
#include "CV_frame/cv_frame.h"
#include "CV_frame/camera/rgb_camera.h"
#include "CV_frame/yolo/yolo.h"
#include "CV_frame/gpu/gpu.h"

int main() {
    // 1. 初始化线程池
    thread::pool.init(4);
    
    // 2. 初始化 GPU 后端
    CV::gpu::initialize();
    
    // 3. 初始化 YOLO 模型
    CV::yolo::yolo_task_token token;
    token.init("yolo", "res/yolo/models/yolov8n.onnx", 4, true);
    
    // 4. 初始化相机
    CV::RGB_Camera cam;
    cam.init(0, 30, false);
    cam.start();
    
    // 5. 主循环
    cv::Mat frame;
    while (true) {
        if (cam.get_color_image(frame)) {
            // YOLO 检测
            token.img_rgb = std::make_shared<cv::Mat>(frame);
            auto outputs = CV::yolo::inference(token);
            auto results = CV::yolo::analysis_v8(token, outputs, CV::yolo::COCO_80, true);
            
            cv::imshow("Detection", frame);
            if (cv::waitKey(1) == 27) break;
        }
    }
    
    // 6. 清理资源
    cam.stop();
    CV::gpu::shutdown();
    
    return 0;
}
```

## 注意事项

1. **线程安全**：所有模块的获取图像方法都是线程安全的
2. **资源管理**：使用 RAII 模式，析构时自动释放资源
3. **GPU 回退**：GPU 处理失败时自动回退到 CPU 实现
4. **平台限制**：屏幕捕获和窗口管理器仅支持 Windows 平台

## 编译配置

### CMake 配置示例

```cmake
find_package(OpenCV REQUIRED)
find_package(CUDA QUIET)

target_include_directories(your_target PRIVATE
    ${OpenCV_INCLUDE_DIRS}
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(your_target PRIVATE
    ${OpenCV_LIBS}
)

# 启用 CUDA 支持
if(CUDA_FOUND)
    target_compile_definitions(your_target PRIVATE USE_CUDA)
endif()

# 启用 RealSense 支持
find_package(realsense2 QUIET)
if(realsense2_FOUND)
    target_compile_definitions(your_target PRIVATE REALSENSE2_FOUND)
    target_link_libraries(your_target PRIVATE ${realsense2_LIBRARIES})
endif()
```
