/**
 * @file venv.cpp
 * @brief Python 虚拟环境管理实现
 */

#include "communication/python/venv.hpp"
#include "communication/python/uv.hpp"
#include "message/print.hpp"
#include "communication/shell.hpp"

namespace python {

static std::filesystem::path g_venv_path;

#if defined(_WIN32) || defined(_WIN64)
static std::filesystem::path g_python_venv_path = "Scripts\\python.exe";
#else
static std::filesystem::path g_python_venv_path = "bin/python";
#endif

std::filesystem::path& get_venv_path() {
    return g_venv_path;
}

std::filesystem::path get_venv_python_path() {
    return g_venv_path / g_python_venv_path;
}

bool venv_exist(std::filesystem::path path) {
    std::filesystem::path check_path = path.empty() ? g_venv_path : path;
    if (check_path.empty()) {
        print(MES::_err, "<Python> 虚拟环境路径为空，无法检测");
        return false;
    }

    std::string str = "[option] ... [-c cmd | -m mod | file | -]";
    std::string return_ = comm::shell((check_path / g_python_venv_path).string() + " -h");

    print(MES::_log, "<Python> 虚拟化环境状态检测返回" + return_);

    if (return_.find(str) != std::string::npos) {
        print(MES::_inf, "<Python> python虚拟环境正常");
        if (!path.empty()) {
            g_venv_path = path;
        }
        return true;
    }
    print(MES::_err, "<Python> python虚拟环境不存在");
    return false;
}

python_result<void> set_venv(std::filesystem::path new_venv_path, std::filesystem::path python_path) {
    if (new_venv_path.empty()) {
        new_venv_path = ".venv";
    }
    g_venv_path = new_venv_path;

    if (venv_exist()) {
        print(MES::_war, "<Python> 虚拟化环境存在");
        return python_result<void>::success();
    }

    if (python_path.empty()) {
        uv(" venv " + g_venv_path.string());
    }
    else {
        uv(" venv " + g_venv_path.string() + " --python " + python_path.string());
    }

    if (!venv_exist()) {
        print(MES::_err, "<Python> 虚拟化环境创建失败");
        g_venv_path = "";
        return python_result<void>::failure(comm::communication_error::venv_creation_failed,
            "虚拟环境创建失败: " + new_venv_path.string());
    }
    print(MES::_inf, "<Python> 虚拟化环境创建成功,位于" + g_venv_path.string());
    return python_result<void>::success();
}

python_result<void> delete_venv() {
    if (!venv_exist()) {
        print(MES::_war, "<Python> 虚拟化环境不存在");
        get_uv_path() = "";
        return python_result<void>::success();
    }

#if defined(_WIN32) || defined(_WIN64)
    std::string delete_cmd = "rm -r -fo " + g_venv_path.string();
#else
    std::string delete_cmd = "rm -rf " + g_venv_path.string();
#endif

    std::string return_ = comm::shell(delete_cmd);

    print(MES::_log, "<Python> 删除命令返回:\n" + return_);

    if (venv_exist()) {
        print(MES::_err, "<Python> 虚拟化环境删除失败");
        return python_result<void>::failure(comm::communication_error::venv_delete_failed,
            "虚拟环境删除失败: " + g_venv_path.string());
    }
    print(MES::_inf, "<Python> 虚拟化环境删除成功");

    get_uv_path() = "";

    return python_result<void>::success();
}

} // namespace python
