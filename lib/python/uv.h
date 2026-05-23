#pragma once

#include<string>
#include<filesystem>

#include"../communication/shell.h"
#include"../message/print.h"

// uv的c++封装

namespace python{

	inline std::filesystem::path uv_path;	// uv的路径
	
	// uv命令
	inline std::string uv(std::string cmd);

	// 设置uv的路径
	inline bool set_uv_path(std::filesystem::path path) {
		uv_path = path;
		// 测试help命令
		std::string str = "An extremely fast Python package manager.";
		std::string return_ = uv("help");

		print(MES::_log, "<Python_UV> help命令返回:\n" + return_);

		// 查找是否含有str
		if (return_.find(str) != std::string::npos) {
			print(MES::_inf, "<Python_UV> uv路径设置成功" + uv_path.string());
			return true;
		}
		print(MES::_err, "<Python_UV> uv路径设置失败");
		uv_path = "";
		return false;
	}

	// uv命令
	inline std::string uv(std::string cmd) {
		if (uv_path.empty()) {
			print(MES::_err, "<Python_UV> uv路径不存在");
			return "";
		}

		// 拼接命令
		std::string cmd_str=uv_path.string()+" "+cmd;

		print(MES::_log, "<Python_UV> 最终命令" + cmd_str);

		// 运行命令
		std::string resturn_=shell(cmd_str);
		if(MES::log_enable) {
			print(MES::_log, "<Python_UV> " + cmd_str + "命令返回:\n" + resturn_);
		}
		return resturn_;
	}
}