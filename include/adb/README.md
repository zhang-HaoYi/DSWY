# ADB 模块

Android Debug Bridge 设备管理与屏幕截图功能封装。

## 模块概述

本模块封装 ADB 命令行工具，提供以下功能：

- **设备管理**：设备连接、发现、选择
- **屏幕截图**：实时获取 Android 设备屏幕画面
- **网络连接**：支持通过网络连接模拟器或设备

## 文件结构

```
adb/
├── adb_device.hpp   # ADB 设备管理类
└── screencap.hpp    # 屏幕截图功能（依赖 OpenCV）
```

### adb_device.hpp

ADB 设备管理类，提供基础的设备连接和命令执行功能。

| 方法 | 说明 |
|------|------|
| `AdbDevice(adb_path)` | 构造函数，指定 ADB 可执行文件路径 |
| `add_network_listening_port(port)` | 添加网络监听端口 |
| `get_devices()` | 获取已连接设备列表 |
| `set_device(device)` | 设置目标设备 |
| `get_device()` | 获取当前设备名称 |
| `get_adb_path()` | 获取 ADB 路径 |

### screencap.hpp

屏幕截图类，实时获取 Android 设备屏幕画面。

| 方法 | 说明 |
|------|------|
| `ScreenCap(adb_path, timeout)` | 构造函数 |
| `set_fps(fps_value)` | 设置目标帧率（1-60） |
| `start()` | 启动截图线程 |
| `get_screen_img(img)` | 获取当前屏幕图像 |

特性：
- 帧率控制
- 自动重连机制
- 线程安全

## 使用示例

### 连接设备

```cpp
#include <mylib/adb/adb_device.hpp>

int main() {
    // 创建 ADB 设备实例
    adb::AdbDevice device("res/ADB/adb.exe");
    
    // 添加网络端口（用于连接模拟器）
    device.add_network_listening_port("127.0.0.1:7555");
    
    // 获取设备列表
    std::string devices = device.get_devices();
    std::cout << devices << std::endl;
    
    // 设置目标设备
    device.set_device("emulator-5554");
    
    return 0;
}
```

### 获取屏幕截图

```cpp
#include <mylib/adb/screencap.hpp>
#include <opencv2/opencv.hpp>

int main() {
    // 创建截图实例
    adb::ScreenCap cap("res/ADB/adb.exe");
    
    // 设置设备和帧率
    cap.set_device("emulator-5554");
    cap.set_fps(30);
    
    // 启动截图
    cap.start();
    
    // 获取屏幕图像
    cv::Mat img;
    cap.get_screen_img(img);
    
    if (!img.empty()) {
        cv::imshow("Screen", img);
        cv::waitKey(0);
    }
    
    return 0;
}
```

## 依赖关系

### 外部依赖

| 依赖 | 说明 |
|------|------|
| ADB 工具 | Android Debug Bridge 命令行工具 |
| OpenCV | 图像处理库（screencap 模块必需） |

### 内部依赖

| 依赖 | 说明 |
|------|------|
| `config.hpp` | 库配置文件 |
| `process_pipe.hpp` | 进程管道通信 |

## 编译配置

启用屏幕截图功能需要在 CMake 中设置：

```cmake
add_definitions(-DMYLIB_ADB_WITH_OPENCV)
# 或
set(MYLIB_ADB_WITH_OPENCV ON)
```

## 注意事项

1. 确保系统中已安装 ADB 工具并正确配置路径
2. 使用前需确保设备已通过 USB 或网络连接
3. `screencap` 模块依赖 OpenCV，需在编译前安装
4. 实际帧率受设备性能和网络延迟影响
