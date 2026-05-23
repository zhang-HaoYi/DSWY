# ADB 功能模块

## 概述

本目录包含 ADB（Android Debug Bridge）相关的功能实现，主要用于与 Android 设备进行通信，包括设备管理和屏幕截图功能。

## 核心类

### 1. AdbDevice

ADB 设备管理类，提供以下功能：

- **初始化**：创建 AdbDevice 实例，指定 ADB 路径
- **添加网络监听端口**：连接网络设备
- **获取设备列表**：获取当前连接的设备列表
- **设置设备**：指定要操作的设备
- **获取设备**：获取当前设置的设备名称
- **获取 ADB 路径**：获取当前使用的 ADB 路径

### 2. ScreenCap

屏幕截图类，继承自 AdbDevice，提供以下功能：

- **初始化**：创建 ScreenCap 实例，指定 ADB 路径和超时时间
- **设置帧率**：设置截图帧率
- **开始截图**：启动截图线程
- **获取屏幕图像**：获取当前屏幕截图
- **重启**：当 ADB 进程异常时自动重启

## 使用示例

### 基本使用

```cpp
// 创建 ADB 设备实例
adb::AdbDevice adb_device("adb.exe");

// 添加网络监听端口
adb_device.add_network_listening_port("127.0.0.1:7555");

// 获取设备列表
std::string devices = adb_device.get_devices();
print(MES::_inf, "设备列表: " + devices);

// 设置设备
adb_device.set_device("设备名称");

// 创建屏幕截图实例
adb::ScreenCap screen_cap("adb.exe", 10000);

// 设置设备
screen_cap.set_device("设备名称");

// 设置帧率
screen_cap.set_fps(30);

// 开始截图
screen_cap.start();

// 获取屏幕图像
cv::Mat img;
screen_cap.get_screen_img(img);

// 处理图像
if (!img.empty()) {
    // 处理图像...
}
```

### 测试功能

项目提供了 ADB 测试功能，可通过主菜单选择 "7. 测试 ADB 功能" 来测试 ADB 相关功能。

## 技术实现

- **通信方式**：使用 ProcessPipeUnified 类进行进程间通信
- **线程管理**：使用 std::thread 进行异步截图
- **图像处理**：使用 OpenCV 进行图像处理
- **错误处理**：包含异常处理和自动重启机制

## 注意事项

1. 使用前请确保 ADB 已正确安装并添加到系统路径
2. 确保设备已正确连接并授权
3. 对于网络设备，需要先使用 `add_network_listening_port` 方法连接
4. 截图功能需要设备支持 `screencap` 命令
5. 若遇到连接问题，请检查 ADB 服务是否正常运行
