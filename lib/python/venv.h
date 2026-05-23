#pragma once

#include"uv.h"
#include"../message/print.h"
#include"../communication/shell.h"

#include<string>
#include<filesystem>

// uv管理的虚拟环境c++封装


namespace python {

	inline std::filesystem::path venv_path; // 虚拟环境路径
	
	// python虚拟环境路径（跨平台适配）
	#if defined(_WIN32) || defined(_WIN64)
		inline std::filesystem::path python_venv_path = "Scripts\\python.exe";
	#else
		inline std::filesystem::path python_venv_path = "bin/python";
	#endif

	// 虚拟化环境状态检测
	inline bool venv_exist(std::filesystem::path path = "");

	// 创建虚拟化环境
	inline bool set_venv(std::filesystem::path venv_path, std::filesystem::path python_path = "");

	// 删除虚拟化环境
	inline bool delete_venv();

	// 返回虚拟python路径
	inline std::filesystem::path get_venv_python_path();
	
	// 返回虚拟python路径
	inline std::filesystem::path get_venv_python_path() {
		return venv_path / python_venv_path;
	}

	// 创建虚拟化环境
	inline bool set_venv(std::filesystem::path new_venv_path, std::filesystem::path python_path) {
		// 默认使用 .venv 目录
		if (new_venv_path.empty()) {
			new_venv_path = ".venv";
		}
		python::venv_path = new_venv_path;

		if (venv_exist()) {
			print(MES::_war, "<Python> 虚拟化环境存在");
			return true;
		}
		
		if (python_path.empty()) {
			python::uv(" venv "+venv_path.string());
		}
		else {
			python::uv(" venv " + venv_path.string()+" --python " + python_path.string());
		}	

		if (!venv_exist()) {
			print(MES::_err, "<Python> 虚拟化环境创建失败");
			python::venv_path = "";
			return false;
		}
		print(MES::_inf, "<Python> 虚拟化环境创建成功,位于"+venv_path.string());
		return true;
	}

	// 删除虚拟化环境
	inline bool delete_venv() {
		if (!venv_exist()) {
			print(MES::_war, "<Python> 虚拟化环境不存在");

			python::uv_path = "";

			return true;
		}

		// 跨平台删除命令
		#if defined(_WIN32) || defined(_WIN64)
			std::string delete_cmd = "rm -r -fo " + venv_path.string();
		#else
			std::string delete_cmd = "rm -rf " + venv_path.string();
		#endif
		
		std::string return_=shell(delete_cmd);

		print(MES::_log, "<Python> 删除命令返回:\n" + return_);

		if (venv_exist()) {
			print(MES::_err, "<Python> 虚拟化环境删除失败");
			return false;
		}
		print(MES::_inf, "<Python> 虚拟化环境删除成功");

		python::uv_path = "";

		return true;
	}

	// 虚拟化环境状态检测
	inline bool venv_exist(std::filesystem::path path) {
		// 如果传入了路径，使用它代替 venv_path
		std::filesystem::path check_path = path.empty() ? venv_path : path;
		if (check_path.empty()) {
			print(MES::_err, "<Python> 虚拟环境路径为空，无法检测");
			return false;
		}

		std::string str = "[option] ... [-c cmd | -m mod | file | -]";// 目标语句
		std::string return_ = shell((check_path / python_venv_path).string() + " -h");

		print(MES::_log, "<Python> 虚拟化环境状态检测返回" + return_);

		// 查找是否含有str
		if (return_.find(str) != std::string::npos) {
			print(MES::_inf, "<Python> python虚拟环境正常");
			// 如果是通过传入路径检测成功，将 venv_path 设置为该路径
			if (!path.empty()) {
				venv_path = path;
			}
			return true;
		}
		print(MES::_err, "<Python> python虚拟环境不存在");
		return false;
	}
}