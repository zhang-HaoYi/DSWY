# CV_frame - 计算机视觉框架

一个基于C++和OpenCV的高性能计算机视觉库，提供相机采集、屏幕捕获、图像处理、目标检测等功能。

## 项目结构

```
CV_frame/
├── camera/               # 相机采集模块
│   ├── camera_base.h     # 相机基类（支持线程池）
│   ├── camera.h          # 相机采集类（优化版本）
│   ├── realsense_camera.h # RealSense深度相机支持
│   └── rgb_camera.h      # RGB相机实现（兼容旧接口）
├── stb_image_frame/      # 图像处理模块
│   └── image.h           # 图像处理工具
├── yolo/                 # YOLOv8目标检测
│   ├── yolo.h            # 主要YOLO推理实现
│   ├── COCO_80.h         # COCO 80类标签定义
│   └── old/              # 旧版本实现（归档）
├── cv_frame.h            # CV框架初始化配置
├── Felzenszwalb.h        # Felzenszwalb图像分割
├── frame_interpolation.h # 视频帧插值（基于光流，类似FSR 3）
├── image_scaling.h       # 图像缩放（Lanczos+CAS，类似NIS/FSR）
├── screen_capture.h      # 屏幕捕获（Windows Desktop Duplication API）
└── window_manager.h      # Windows窗口管理器
```

## 主要功能

### 1. 相机采集
- **camera**: ⚠️ **已过时，建议使用`camera_base`或`RGB_Camera`**。这是旧的优化相机类，使用std::thread，不推荐在新项目中使用。
- **camera_base**: ✅ **推荐** - 抽象基类，支持线程池集成，更灵活的设计
- **RGB_Camera**: ✅ **推荐** - 基于camera_base的RGB相机实现，同时提供`using camera = RGB_Camera;`保持接口兼容

```cpp
// 新代码推荐使用 camera_base 或 RGB_Camera
CV::RGB_Camera cam;
cam.init(0, 30, true);  // 设备ID=0, 30FPS, 显示
cam.start();
cv::Mat frame;
cam.get_color_image(frame);
```

### 2. 屏幕捕获
基于Windows Desktop Duplication API，支持多显示器、高帧率屏幕捕获。

```cpp
CV::screen_capture capture;
capture.init(0, 60, false);  // 显示器索引0, 60FPS, 不显示
capture.start();
cv::Mat screen = capture.get_image();
```

**特性**:
- 零拷贝GPU-GPU传输（DXGI Desktop Duplication）
- 自动处理显示器热插拔
- 支持多显示器切换

### 3. 窗口管理
Windows窗口枚举、查找、操作。

```cpp
auto windows = CV::window_manager::enum_visible_windows();
CV::window_manager::print_all_windows();
HWND hwnd = CV::window_manager::find_window_by_title("Notepad");
```

### 4. 帧插值
基于Farneback光流的视频帧插值，参考AMD FSR 3技术。

```cpp
CV::interpolation_config config;
config.interpolation_factor = 2;  // 2x插值
config.use_bidirectional = true;  // 双向光流

auto frames = CV::interpolate_frames_fixed(prev_frame, curr_frame, 2, config);
// 或使用便捷函数
cv::Mat mid_frame = CV::interpolate_2x(prev_frame, curr_frame);
```

**特性**:
- 支持固定倍率（2x, 3x）和自适应插值
- 快速运动检测，避免果冻效应
- 可选双向光流（更高质量但性能开销大）

### 5. 图像缩放
结合Lanczos上采样（NVIDIA NIS风格）和CAS锐化（AMD FSR风格）。

```cpp
CV::scaling_config config;
config.sharpness = 0.5f;  // 锐化强度
config.use_lanczos = true;

cv::Mat result = CV::scale_image(src, 1920, 1080, config);
// 或按比例缩放
cv::Mat upscaled = CV::upscale_image(src, 2.0f, 0.5f);
```

**特性**:
- Lanczos上采样（高质量抗锯齿）
- CAS对比度自适应锐化
- 自适应亮度保持

### 6. YOLOv8目标检测
基于ONNX Runtime的YOLOv8推理实现，支持CPU和GPU推理，提供深度信息集成。

```cpp
#include "yolo/yolo.h"
#include "yolo/COCO_80.h"

// 创建任务令牌
CV::yolo::yolo_task_token token;
token.CONF_THRESHOLD = 0.5f;
token.MODEL_PATH = "path/to/yolov8n.onnx";
token.init("yolo_env", 1, true);  // 环境名, 线程数, 使用CPU

// 加载图像
token.img_rgb = std::make_shared<cv::Mat>(cv::imread("test.jpg"));

// 执行推理
auto outputs = CV::yolo::inference(token);
auto detections = CV::yolo::analysis_v8(token, outputs, CV::yolo::COCO_80, true);

// 处理检测结果
for (const auto& det : detections) {
    std::cout << "类别: " << det.id
              << " 中心: (" << det.cx << ", " << det.cy << ")"
              << " 深度: " << det.z << "m"
              << std::endl;
}
```

**特性**:
- 支持CPU/GPU推理（需编译时启用CUDA）
- Letterbox预处理，保持宽高比
- 自动NMS后处理
- 提供边界框、中心点坐标和深度信息
- 支持COCO 80类标签和自定义类别
- 详细文档见 [yolo/README.md](yolo/README.md)

### 7. Felzenszwalb图像分割
高效的基于图的分割算法。

```cpp
cv::Mat labels = CV::felzenszwalb_segmentation(image, 0.8f, 125.0f, 200);
// 获取彩色标签图
cv::Mat colored = CV::felzenszwalb_segmentation(image, 0.8f, 125.0f, 200, true);
```

## 依赖要求

### 必需依赖
- **OpenCV 4.x**: 核心图像处理
  - 建议编译时启用CUDA支持（可选）
- **CMake 3.15+**: 构建系统
- **C++17兼容编译器**:
  - Windows: MSVC 2017+
  - Linux: GCC 7+, Clang 5+

### 可选依赖
- **ONNX Runtime**: YOLOv8推理（CPU版本即可）
- **CUDA + cuDNN**: GPU加速（需ONNX Runtime CUDA提供者）

### Windows特有
- **DXGI/D3D11**: 屏幕捕获（系统自带，无需额外安装）

## 编译指南

### 使用CMake

```bash
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . --config Release
```

### CMake选项
- `BUILD_SHARED_LIBS`: 构建共享库（默认OFF）
- `WITH_CUDA`: 启用CUDA支持（默认OFF）
- `WITH_OPENCV_CUDA`: 使用OpenCV的CUDA模块（默认OFF）

## 使用示例

### 示例1: 相机采集 + YOLO检测

```cpp
#include "CV_frame/camera.h"
#include "CV_frame/yolo/yolov8.h"

int main() {
    CV::camera cam;
    if (!cam.init(0, 30) || !cam.start()) {
        return -1;
    }

    CV::yolo::yolov8 detector;
    detector.load_model("models/yolov8n.onnx");

    cv::Mat frame;
    while (true) {
        if (cam.get_image(frame)) {
            auto detections = detector.detect(frame, true);
            // 处理检测结果...
        }
        if (cv::waitKey(1) == 27) break;  // ESC退出
    }

    return 0;
}
```

### 示例2: 屏幕捕获 + 帧插值

```cpp
#include "CV_frame/screen_capture.h"
#include "CV_frame/frame_interpolation.h"

int main() {
    CV::screen_capture capture;
    capture.init(0, 60);  // 60FPS捕获主显示器
    capture.start();

    cv::Mat prev_frame, curr_frame;
    while (true) {
        curr_frame = capture.get_image();
        if (!prev_frame.empty() && !curr_frame.empty()) {
            // 生成中间帧（2x插值）
            cv::Mat mid_frame = CV::interpolate_2x(prev_frame, curr_frame);
            // 使用mid_frame...
        }
        prev_frame = curr_frame.clone();
    }

    return 0;
}
```

## 性能优化建议

1. **相机采集**: 使用`camera_base`配合线程池，避免频繁创建销毁线程
2. **屏幕捕获**: Desktop Duplication API性能最佳，避免GDI截图
3. **帧插值**: 快速运动区域自动回退到线性插值，避免果冻效应
4. **YOLO推理**: 启用CUDA可提升5-10倍推理速度
5. **内存**: 尽量使用引用传递，避免不必要的`clone()`

## 已知问题

1. **屏幕捕获**: Desktop Duplication API要求Windows 8+，且独占模式下可能失败
2. **YOLO**: 需确保ONNX模型导出参数为`dynamic=False, imgsz=640, batch=1`
3. **CUDA**: 需手动定义`YOLOV8_ENABLE_CUDA`宏并链接CUDA提供者库

## 贡献

欢迎提交Issue和Pull Request！

## 许可证

MIT License（详见LICENSE文件）

## 联系方式

- 问题反馈: [GitHub Issues](https://github.com/your-repo/issues)
- 文档: [Wiki](https://github.com/your-repo/wiki)

---

**注意**: 本项目仅供学习和研究使用，请遵守相关法律法规。