#pragma once

#include"../communication/shell.h"
#include"../message/print.h"

namespace adb {

	// ADB 封装主体类
	class AdbDevice {
	public:
		AdbDevice(const std::string& adb_path = "adb.exe") : adb_path(adb_path) {
			print(MES::_inf, "<ADB> 初始化 ADB 设备");
		}

		~AdbDevice() {
			print(MES::_inf, "<ADB> 释放 ADB 资源");
		}

		// 添加网络监听端口
		void add_network_listening_port(std::string port = "127.0.0.1:7555") {
			print(MES::_inf, "<ADB> 添加网络端口，若程序卡住请重新进入");
			shell(adb_path + " connect " + port);
		}

		// 获取设备列表
		std::string get_devices() {
			std::string devices = shell(adb_path + " devices");

			if (devices.empty()) {
				print(MES::_err, "<ADB> 获取设备列表失败");
				return "";
			}

			return devices;
		}

		// 设置设备
		void set_device(const std::string& device) {
			if (!adb_device.empty()) {
				print(MES::_err, "<ADB> 设备已设置");
				return;
			}
			adb_device = device;
			print(MES::_inf, "<ADB> 设备名称：" + adb_device);
		}

		// 获取当前设备
		std::string get_device() const {
			return adb_device;
		}

		// 获取 ADB 路径
		std::string get_adb_path() const {
			return adb_path;
		}

	protected:
		std::string adb_path;   // adb路径
		std::string adb_device; // 设备名称
	};

}