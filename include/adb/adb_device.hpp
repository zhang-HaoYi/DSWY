#pragma once

/**
 * @file adb_device.hpp
 * @brief ADB 设备管理类
 * @details 封装 Android Debug Bridge 命令行工具，提供设备连接、管理功能
 * 
 * 主要功能：
 * - 设备连接管理
 * - 网络端口监听
 * - 设备列表获取
 * 
 * 使用示例：
 * @code
 * #include <mylib/adb/adb_device.hpp>
 * 
 * adb::AdbDevice device("res/ADB/adb.exe");
 * device.add_network_listening_port("127.0.0.1:7555");
 * std::string devices = device.get_devices();
 * device.set_device("device_id");
 * @endcode
 */

#include "../config.hpp"
#include <string>

namespace adb {

/**
 * @brief ADB 设备封装类
 * @details 提供 ADB 设备连接、命令执行等基础功能
 * 
 * 该类封装了 ADB 命令行工具的常用操作，支持：
 * - 设备发现和选择
 * - 网络连接配置
 * - 基本命令执行
 */
class MYLIB_API AdbDevice {
public:
    /**
     * @brief 构造函数
     * @param adb_path ADB 可执行文件路径，默认为 "adb.exe"
     * 
     * 示例：
     * @code
     * adb::AdbDevice device("res/ADB/adb.exe");
     * @endcode
     */
    explicit AdbDevice(const std::string& adb_path = "adb.exe");

    /**
     * @brief 析构函数
     * @details 释放资源并输出日志
     */
    ~AdbDevice();

    /**
     * @brief 添加网络监听端口
     * @param port 网络端口地址，格式为 "IP:端口"，默认为 "127.0.0.1:7555"
     * 
     * 用于通过网络连接 Android 设备（如模拟器）
     * 
     * @code
     * device.add_network_listening_port("127.0.0.1:7555");
     * @endcode
     */
    void add_network_listening_port(const std::string& port = "127.0.0.1:7555");

    /**
     * @brief 获取设备列表
     * @return 设备列表字符串，包含所有已连接设备的信息
     * 
     * @code
     * std::string devices = device.get_devices();
     * // 输出格式：
     * // List of devices attached
     * // device_id    device
     * @endcode
     */
    std::string get_devices();

    /**
     * @brief 设置设备名称
     * @param device 设备标识符（从 get_devices 获取）
     * 
     * 在多设备环境下，需要先设置目标设备
     * 
     * @code
     * device.set_device("emulator-5554");
     * @endcode
     */
    void set_device(const std::string& device);

    /**
     * @brief 获取当前设备名称
     * @return 设备标识符
     */
    std::string get_device() const;

    /**
     * @brief 获取 ADB 路径
     * @return ADB 可执行文件路径
     */
    std::string get_adb_path() const;

protected:
    std::string adb_path_;   ///< ADB 可执行文件路径
    std::string adb_device_; ///< 当前设备标识符
};

} // namespace adb
