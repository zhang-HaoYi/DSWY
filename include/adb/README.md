# ADB Android 设备管理模块

## 模块概述

ADB 模块封装 Android Debug Bridge 命令行工具，提供设备管理与屏幕截图功能。支持设备连接、发现、选择，以及实时获取 Android 设备屏幕画面。

### 主要功能

- **设备管理**：设备连接、发现、选择
- **网络连接**：支持通过网络连接模拟器或设备
- **屏幕截图**：实时获取 Android 设备屏幕画面（依赖 OpenCV）
- **帧率控制**：支持自定义截图帧率
- **自动重连**：设备断开后自动重连

---

## 核心类/函数

### 核心类

| 类名 | 说明 |
|------|------|
| `AdbDevice` | ADB 设备管理类，提供设备连接和命令执行功能 |
| `ScreenCap` | 屏幕截图类，实时获取 Android 设备屏幕画面（依赖 OpenCV） |

### 核心函数

| 函数 | 说明 |
|------|------|
| `add_network_listening_port(port)` | 添加网络监听端口 |
| `get_devices()` | 获取已连接设备列表 |
| `set_device(device)` | 设置目标设备 |
| `set_fps(fps_value)` | 设置目标帧率 |
| `start()` | 启动截图线程 |
| `get_screen_img(img)` | 获取当前屏幕图像 |

---

## 文件结构

```
adb/
├── adb_device.hpp   # ADB 设备管理类
└── screencap.hpp    # 屏幕截图功能（依赖 OpenCV）
```

---

## 使用示例

### 连接设备

```cpp
#include <adb/adb_device.hpp>
#include <iostream>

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
#include <adb/screencap.hpp>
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

---

## 依赖关系

### 外部依赖

| 依赖 | 说明 |
|------|------|
| **ADB 工具** | Android Debug Bridge 命令行工具 |
| **OpenCV** | 图像处理库（screencap 模块必需） |

### 内部依赖

```
adb 模块
├── config.hpp           # 库配置文件
├── process_pipe.hpp     # 进程管道通信
└── OpenCV（可选）       # 图像处理
```

---

## 编译配置

启用屏幕截图功能需要在 CMake 中设置：

```cmake
add_definitions(-DMYLIB_ADB_WITH_OPENCV)
# 或
set(MYLIB_ADB_WITH_OPENCV ON)
```

---

## 注意事项

1. **ADB 路径**：确保系统中已安装 ADB 工具并正确配置路径
2. **设备连接**：使用前需确保设备已通过 USB 或网络连接
3. **OpenCV 依赖**：`screencap` 模块依赖 OpenCV，需在编译前安装
4. **帧率限制**：实际帧率受设备性能和网络延迟影响
5. **线程安全**：`ScreenCap` 类的图像获取是线程安全的
