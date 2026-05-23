#pragma once

#include"../message/print.h"
#include"../communication/shell.h"
#include"uv.h"
#include"venv.h"

#include<string>
#include<filesystem>


// python 的c++调用封装

namespace python{
	inline std::filesystem::path python_path;

	// 使用虚拟环境
	inline bool set_venv_python();

	// python环境检测
	inline bool check_python();

	// 设置环境
	inline bool set_python(std::filesystem::path python_path_);

	// 单次无交互python文件调用
	inline std::string python_run(std::filesystem::path py_path);

	// 设置环境
	inline bool set_python(std::filesystem::path python_path_) {
		python_path = python_path_;
		if (!check_python()) {
			print(MES::_err, "<Python> 环境设置失败");
			python_path = "";
			return false;
		}
		print(MES::_inf, "<Python> 环境设置成功");
		return true;
	}

	// python环境检测
	inline bool check_python() {
		if (python_path.empty()) {
			print(MES::_err, "<Python> 未设置python环境");
			return false;
		}

		std::string str = "[option] ... [-c cmd | -m mod | file | -]";// 目标语句
		std::string return_ = shell(python_path.string() + " -h");

		print(MES::_log, "<Python> 环境状态检测返回" + return_);

		// 查找是否含有str
		if (return_.find(str) != std::string::npos) {
			print(MES::_inf, "<Python> python环境正常");
			return true;
		}
		print(MES::_err, "<Python> python环境不存在");
		return false;
	}

	// 使用虚拟环境
	inline bool set_venv_python() {

		if (!python::venv_exist()) {
			print(MES::_err, "<Python> 虚拟环境不存在");
			return false;
		}

		python_path = python::get_venv_python_path();
		
		return true;
	}

	// 单次无交互python文件调用
	inline std::string python_run(std::filesystem::path py_path) {
		if (!check_python()) {
			print(MES::_err, "<Python> 未设置python环境");
			return "";
		}

		std::string command = python_path.string() + " " + py_path.string();
		std::string result = shell(command);
		return result;
	}
}