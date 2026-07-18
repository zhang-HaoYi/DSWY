/**
 * @file adb_device.cpp
 * @brief ADB 设备管理类实现
 */

#include "adb/adb_device.hpp"
#include "message/print.hpp"
#include "communication/shell.hpp"

namespace adb {

AdbDevice::AdbDevice(const std::string& adb_path) : adb_path_(adb_path) {
    print(MES::_inf, "<ADB> 初始化 ADB 设备");
}

AdbDevice::~AdbDevice() {
    print(MES::_inf, "<ADB> 释放 ADB 资源");
}

void AdbDevice::add_network_listening_port(const std::string& port) {
    print(MES::_inf, "<ADB> 添加网络端口，若程序卡住请重新进入");
    comm::shell(adb_path_ + " connect " + port);
}

std::string AdbDevice::get_devices() {
    std::string devices = comm::shell(adb_path_ + " devices");

    if (devices.empty()) {
        print(MES::_err, "<ADB> 获取设备列表失败");
        return "";
    }

    return devices;
}

void AdbDevice::set_device(const std::string& device) {
    if (!adb_device_.empty()) {
        print(MES::_err, "<ADB> 设备已设置");
        return;
    }
    adb_device_ = device;
    print(MES::_inf, "<ADB> 设备名称：" + adb_device_);
}

std::string AdbDevice::get_device() const {
    return adb_device_;
}

std::string AdbDevice::get_adb_path() const {
    return adb_path_;
}

} // namespace adb
