# Camera 模块

相机模块提供统一的相机接口，支持多种相机类型的图像采集。

## 模块概述

本模块采用面向对象设计，通过基类 `camera_base` 定义统一的相机操作接口，派生类实现具体的相机类型。主要特性：

- **统一接口**：所有相机类型共享相同的初始化、启动、停止、获取图像接口
- **多线程采集**：基于线程池的异步图像采集，不阻塞主线程
- **帧率控制**：精确的帧率控制，避免 CPU 资源浪费
- **线程安全**：使用互斥锁和原子变量保护共享数据
- **预览窗口**：可选的实时预览功能

## 文件结构

```
camera/
├── camera_base.h        # 相机基类，定义统一接口
├── rgb_camera.h         # RGB 相机实现（基于 OpenCV VideoCapture）
├── realsense_camera.h   # RealSense 深度相机实现（基于 librealsense2）
└── camera.h             # 旧版相机类（兼容旧代码）
```

## 支持的相机类型

| 相机类型 | 类名 | 头文件 | 说明 |
|---------|------|--------|------|
| RGB 相机 | `RGB_Camera` | `rgb_camera.h` | 基于 OpenCV VideoCapture，支持普通 USB 摄像头 |
| RealSense 深度相机 | `RealSense_Camera` | `realsense_camera.h` | 基于 Intel RealSense SDK，支持 RGB-D 深度相机 |
| 旧版相机 | `camera` | `camera.h` | 兼容旧代码，等同于 `RGB_Camera` |

### RGB_Camera

普通 RGB 相机实现，适用于：
- USB 摄像头
- 笔记本内置摄像头
- 网络摄像头（RTSP 流）

**核心功能**：
- 彩色图像采集
- 可配置帧率
- 预览窗口
- 线程安全图像获取

**实现原理**：
- 使用 `cv::VideoCapture` 打开设备
- 独立采集线程持续读取帧
- 双缓冲机制减少拷贝开销

### RealSense_Camera

Intel RealSense 深度相机实现，适用于：
- RealSense D400 系列（D415, D435, D455 等）
- RealSense L500 系列（L515 等）

**核心功能**：
- 彩色图像采集（1280x720, BGR8）
- 深度图像采集（1280x720, Z16）
- 深度与彩色图像对齐
- 深度单位转换（毫米→米）
- 相机内参获取

**实现原理**：
- 使用 `rs2::pipeline` 管理数据流
- `rs2::align` 实现深度与彩色对齐
- 深度缩放因子从传感器获取

## 核心类

### camera_base（基类）

相机操作的抽象基类，定义统一接口：

```cpp
class camera_base {
public:
    virtual ~camera_base();
    
    // 初始化相机（派生类实现）
    virtual bool init(int device_id, int fps = 30, bool show = false) = 0;
    
    // 启动采集线程
    bool start();
    
    // 停止采集线程
    void stop();
    
    // 获取彩色图像
    bool get_color_image(cv::Mat& output);
    
    // 获取深度图像（派生类可重写）
    virtual bool get_depth_image(cv::Mat& output);
    
    // 状态查询
    bool is_running() const;
    bool is_show() const;
    void set_show(bool show);
    
protected:
    // 采集一帧（派生类实现）
    virtual bool cap_ture_frame(cv::Mat& color, cv::Mat& depth) = 0;
    
    // 采集线程主循环
    void cap_ture_loop();
};
```

### RGB_Camera

```cpp
class RGB_Camera : public camera_base {
public:
    bool init(int device_id, int fps = 30, bool show = false) override;
    
protected:
    bool cap_ture_frame(cv::Mat& color, cv::Mat& depth) override;
    
private:
    int device_id_ = 0;
    std::unique_ptr<cv::VideoCapture> cap_;
};
```

### RealSense_Camera

```cpp
class RealSense_Camera : public camera_base {
public:
    bool init(int device_id, int fps = 30, bool show = false) override;
    
    // 扩展接口
    bool get_depth_image(cv::Mat& output) override;
    bool get_aligned_depth_image(cv::Mat& output);
    bool get_depth_in_meters(cv::Mat& output);
    float get_depth_scale() const;
    bool get_intrinsics(rs2_intrinsics& color, rs2_intrinsics& depth);
    void set_align_enabled(bool enable);
    
protected:
    bool cap_ture_frame(cv::Mat& color, cv::Mat& depth) override;
    
private:
    rs2::context ctx_;
    rs2::pipeline pipeline_;
    rs2::pipeline_profile pipeline_profile_;
    std::unique_ptr<rs2::align> align_;
    float depth_scale_ = 0.001f;
};
```

## 使用示例

### RGB 相机基本使用

```cpp
#include "CV_frame/camera/rgb_camera.h"

int main() {
    // 初始化线程池（必须）
    thread::pool.init(4);
    
    // 创建 RGB 相机实例
    CV::RGB_Camera cam;
    
    // 初始化相机（设备ID=0, 帧率=30, 不显示预览）
    if (!cam.init(0, 30, false)) {
        std::cerr << "相机初始化失败" << std::endl;
        return -1;
    }
    
    // 启动采集
    if (!cam.start()) {
        std::cerr << "启动采集失败" << std::endl;
        return -1;
    }
    
    // 获取图像
    cv::Mat frame;
    while (true) {
        if (cam.get_color_image(frame)) {
            // 处理图像
            cv::imshow("Frame", frame);
            if (cv::waitKey(1) == 27) break;
        }
    }
    
    // 停止采集（析构时自动调用）
    cam.stop();
    return 0;
}
```

### RealSense 深度相机使用

```cpp
#include "CV_frame/camera/realsense_camera.h"

int main() {
    // 初始化线程池（必须）
    thread::pool.init(4);
    
    // 创建 RealSense 相机实例
    CV::RealSense_Camera cam;
    
    // 初始化相机
    if (!cam.init(0, 30, false)) {
        std::cerr << "RealSense 初始化失败" << std::endl;
        return -1;
    }
    
    // 启动采集
    cam.start();
    
    // 获取彩色图像和深度图像
    cv::Mat color, depth, aligned_depth;
    while (true) {
        if (cam.get_color_image(color) && cam.get_depth_image(depth)) {
            // 获取对齐后的深度图
            cam.get_aligned_depth_image(aligned_depth);
            
            // 显示彩色图像
            cv::imshow("Color", color);
            
            // 深度图可视化（需要转换）
            cv::Mat depth_vis;
            depth.convertTo(depth_vis, CV_8U, 255.0 / 4096.0);
            cv::imshow("Depth", depth_vis);
            
            if (cv::waitKey(1) == 27) break;
        }
    }
    
    cam.stop();
    return 0;
}
```

### 获取深度数据（米单位）

```cpp
CV::RealSense_Camera cam;
cam.init(0, 30);
cam.start();

cv::Mat depth_meters;
if (cam.get_depth_in_meters(depth_meters)) {
    // depth_meters 为 CV_32F 类型，单位为米
    float center_depth = depth_meters.at<float>(360, 640);
    std::cout << "中心点深度: " << center_depth << " 米" << std::endl;
}
```

### 获取相机内参

```cpp
CV::RealSense_Camera cam;
cam.init(0, 30);

rs2_intrinsics color_intrin, depth_intrin;
if (cam.get_intrinsics(color_intrin, depth_intrin)) {
    std::cout << "彩色相机内参:" << std::endl;
    std::cout << "  fx: " << color_intrin.fx << std::endl;
    std::cout << "  fy: " << color_intrin.fy << std::endl;
    std::cout << "  ppx: " << color_intrin.ppx << std::endl;
    std::cout << "  ppy: " << color_intrin.ppy << std::endl;
}
```

### 启用预览窗口

```cpp
CV::RGB_Camera cam;
// 初始化时启用预览
cam.init(0, 30, true);
cam.start();

// 或在运行时切换
cam.set_show(true);   // 开启预览
cam.set_show(false);  // 关闭预览
```

## API 参考

### camera_base 基类接口

| 方法 | 说明 |
|------|------|
| `init(device_id, fps, show)` | 初始化相机设备 |
| `start()` | 启动采集线程 |
| `stop()` | 停止采集线程 |
| `get_color_image(output)` | 获取彩色图像 |
| `get_depth_image(output)` | 获取深度图像（仅深度相机支持） |
| `is_running()` | 检查是否正在运行 |
| `is_show()` | 检查是否显示预览 |
| `set_show(show)` | 设置预览窗口显示状态 |

### RealSense_Camera 扩展接口

| 方法 | 说明 |
|------|------|
| `get_aligned_depth_image(output)` | 获取对齐后的深度图像 |
| `get_depth_in_meters(output)` | 获取米单位的深度图像 |
| `get_depth_scale()` | 获取深度缩放因子 |
| `get_intrinsics(color, depth)` | 获取相机内参 |
| `set_align_enabled(enable)` | 设置是否启用深度对齐 |

## 依赖关系

### 公共依赖

| 依赖库 | 版本要求 | 说明 |
|--------|---------|------|
| OpenCV | >= 4.0 | 图像处理核心库 |

### 模块内部依赖

| 依赖模块 | 头文件路径 | 说明 |
|----------|-----------|------|
| message | `../../message/print.hpp` | 日志输出模块 |
| thread | `../../thread/pool.hpp` | 线程池模块 |

### RealSense 相机额外依赖

| 依赖库 | 版本要求 | 说明 |
|--------|---------|------|
| librealsense2 | >= 2.50 | Intel RealSense SDK |

**安装 RealSense SDK**：
```bash
# Ubuntu
sudo apt-get install librealsense2-dev librealsense2-utils

# Windows
# 从 Intel 官网下载安装包：https://github.com/IntelRealSense/librealsense/releases
```

**编译配置**：
需要在 CMake 中定义 `REALSENSE2_FOUND` 宏以启用 RealSense 支持：
```cmake
find_package(realsense2 REQUIRED)
add_definitions(-DREALSENSE2_FOUND)
```

## 注意事项

1. **线程池初始化**：使用 `camera_base` 派生类前，必须先初始化线程池 `thread::pool.init()`
2. **RealSense SDK**：使用 `RealSense_Camera` 需要安装 librealsense2 并定义 `REALSENSE2_FOUND` 宏
3. **资源释放**：相机对象析构时会自动停止采集，无需手动调用 `stop()`
4. **线程安全**：`get_*_image()` 方法是线程安全的，可在多线程环境中调用
5. **双缓冲机制**：使用 `std::swap` 交换图像，减少拷贝开销
6. **帧率控制**：使用 `std::chrono::steady_clock` 实现精确帧率控制

## 性能优化

1. **双缓冲**：采集线程与主线程使用双缓冲，避免锁竞争
2. **原子变量**：运行状态使用 `std::atomic`，减少锁开销
3. **交换而非拷贝**：使用 `std::swap` 更新图像缓存
4. **帧率控制**：精确的帧间隔计算，避免忙等待
