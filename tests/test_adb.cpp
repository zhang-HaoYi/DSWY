/**
 * @file test_adb.cpp
 * @brief ADB 模块测试程序
 * @details 测试 ADB 设备管理功能
 */

#include "adb/adb_device.hpp"
#include "message/print.hpp"
#include <iostream>

/**
 * @brief 测试 ADB 设备基础功能
 */
void test_adb_device() {
    print(MES::_inf, "========== ADB 设备模块测试 ==========");
    
    // 创建 ADB 设备实例
    // 注意：需要将 ADB 放在 res/ADB/ 目录下，或修改路径
    adb::AdbDevice device("res/ADB/adb.exe");
    
    // 获取设备列表
    print(MES::_inf, "--- 获取设备列表 ---");
    std::string devices = device.get_devices();
    print(MES::_log, "设备列表:\n" + devices);
    
    // 添加网络端口（用于连接模拟器）
    // print(MES::_inf, "--- 添加网络端口 ---");
    // device.add_network_listening_port("127.0.0.1:7555");
    
    // 设置设备（如果有多台设备）
    // device.set_device("emulator-5554");
    
    // 获取当前设置
    print(MES::_inf, "ADB 路径: " + device.get_adb_path());
    print(MES::_inf, "当前设备: " + device.get_device());
    
    print(MES::_inf, "========== ADB 设备测试完成 ==========");
}

/**
 * @brief 测试屏幕截图功能（需要 OpenCV）
 */
void test_screencap() {
#ifdef MYLIB_ADB_WITH_OPENCV
    print(MES::_inf, "========== 屏幕截图模块测试 ==========");
    
    adb::ScreenCap cap("res/ADB/adb.exe");
    
    // 设置设备
    cap.set_device("emulator-5554");
    
    // 设置帧率
    cap.set_fps(30);
    
    // 开始截图
    print(MES::_inf, "启动截图服务...");
    cap.start();
    
    // 等待几帧
    std::this_thread::sleep_for(std::chrono::seconds(2));
    
    // 获取图像
    cv::Mat img;
    cap.get_screen_img(img);
    
    if (!img.empty()) {
        print(MES::_inf, "获取到屏幕图像，尺寸: " + 
              std::to_string(img.cols) + "x" + std::to_string(img.rows));
        
        // 保存图像
        cv::imwrite("screenshot.png", img);
        print(MES::_inf, "已保存到 screenshot.png");
    } else {
        print(MES::_err, "未能获取屏幕图像");
    }
    
    print(MES::_inf, "========== 屏幕截图测试完成 ==========");
#else
    print(MES::_war, "屏幕截图功能未启用（需要定义 MYLIB_ADB_WITH_OPENCV）");
#endif
}

int main() {
    print(MES::_inf, "ADB 模块测试程序启动");
    
    // 测试设备管理
    test_adb_device();
    
    // 测试屏幕截图（可选）
    // test_screencap();
    
    print(MES::_inf, "ADB 模块测试程序结束");
    return 0;
}
