/**
 * @file python.cpp
 * @brief Python 环境管理实现
 */

#include "communication/python/python.hpp"
#include "communication/python/venv.hpp"
#include "communication/python/uv.hpp"
#include "message/print.hpp"
#include "communication/python/process_capture.hpp"

namespace python {

static std::filesystem::path g_python_path;

std::filesystem::path get_python_path() {
    return g_python_path;
}

bool check_python() {
    if (g_python_path.empty()) {
        print(MES::_err, "<Python> 未设置python环境");
        return false;
    }

    std::string str = "[option] ... [-c cmd | -m mod | file | -]";
    std::string return_ = python::detail::run_capture(g_python_path.string(), {"-h"});

    print(MES::_log, "<Python> 环境状态检测返回" + return_);

    if (return_.find(str) != std::string::npos) {
        print(MES::_inf, "<Python> python环境正常");
        return true;
    }
    print(MES::_err, "<Python> python环境不存在");
    return false;
}

python_result<void> set_python(std::filesystem::path python_path_) {
    g_python_path = python_path_;
    if (!check_python()) {
        print(MES::_err, "<Python> 环境设置失败");
        g_python_path = "";
        return python_result<void>::failure(comm::communication_error::python_not_found,
            "Python 环境不可用: " + python_path_.string());
    }
    print(MES::_inf, "<Python> 环境设置成功");
    return python_result<void>::success();
}

std::string python_run(std::filesystem::path py_path) {
    if (!check_python()) {
        print(MES::_err, "<Python> 未设置python环境");
        return "";
    }

    std::string result = python::detail::run_capture(g_python_path.string(), {py_path.string()});
    return result;
}

} // namespace python
