/**
 * @file venv.cpp
 * @brief Python 虚拟环境管理实现
 *
 * 旧 API（全局单例）+ 新 API（无状态多环境）
 */

#include "communication/python/venv.hpp"
#include "communication/python/uv.hpp"
#include "message/print.hpp"
#include "communication/shell.hpp"

namespace python {

// ==============================================================================
// 旧 API（全局单例，向后兼容）
// ==============================================================================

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

    std::string return_ = comm::shell((check_path / g_python_venv_path).string() + " -c \"print('this is python')\"");

    print(MES::_log, "<Python> 虚拟化环境状态检测返回" + return_);

    if (return_.find("this is python") != std::string::npos) {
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

// ==============================================================================
// 新 API（无状态，多环境支持）
// ==============================================================================

static std::filesystem::path resolve_python_in_venv(const std::filesystem::path& venv_path) {
#if defined(_WIN32) || defined(_WIN64)
    return venv_path / "Scripts" / "python.exe";
#else
    return venv_path / "bin" / "python";
#endif
}

bool venv_check(const std::filesystem::path& path) {
    if (path.empty()) return false;
    auto py = resolve_python_in_venv(path);
    if (!std::filesystem::exists(py)) return false;
    // 用 shell_w（宽字符 + cmd.exe）避免 PowerShell 引号嵌套与中文路径问题
    auto out = comm::shell_w(L"\"" + py.wstring() + L"\" -c \"print('this is python')\"");
    return out.find("this is python") != std::string::npos;
}

venv_env venv_create(const std::filesystem::path& path, const std::string& python_version) {
    venv_env env{path, ""};
    if (path.empty()) return env;

    // 已存在则直接检测
    if (venv_check(path)) {
        env.python_path = resolve_python_in_venv(path);
        return env;
    }

    // 不存在则创建（--seed 确保 venv 内含 pip，后续 uv pip install 才能工作）
    std::string cmd = " venv " + path.string() + " --seed";
    if (!python_version.empty()) {
        cmd += " --python " + python_version;
    }
    print(MES::_inf, "<Python> 创建虚拟环境: " + path.string());
    uv(cmd);

    if (venv_check(path)) {
        env.python_path = resolve_python_in_venv(path);
        print(MES::_inf, "<Python> 虚拟环境创建成功: " + path.string());
    } else {
        print(MES::_err, "<Python> 虚拟环境创建失败: " + path.string());
    }
    return env;
}

bool venv_install_deps(const venv_env& env, const std::vector<std::string>& dependencies) {
    if (!env.valid() || dependencies.empty()) return true;

    std::string deps_str;
    for (size_t i = 0; i < dependencies.size(); ++i) {
        if (i > 0) deps_str += " ";
        deps_str += dependencies[i];
    }

    std::string cmd = "pip install " + deps_str;
    print(MES::_log, "<Python> 安装依赖: " + cmd);
    std::string output = uv(cmd);

    if (output.find("ERROR") != std::string::npos || output.find("error") != std::string::npos) {
        print(MES::_err, "<Python> 依赖安装失败:\n" + output);
        return false;
    }
    return true;
}

std::string venv_run(const venv_env& env, const std::string& script_path, const std::vector<std::string>& args) {
    if (!env.valid()) return "";

    std::string cmd = "\"" + env.python_path.string() + "\" \"" + script_path + "\"";
    for (const auto& arg : args) {
        cmd += " \"" + arg + "\"";
    }

    try {
        return comm::shell(cmd);
    } catch (const std::exception& e) {
        print(MES::_err, "<Python> 执行异常: " + std::string(e.what()));
        return "";
    }
}

} // namespace python
