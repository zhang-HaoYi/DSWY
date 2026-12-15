/**
 * @file venv.cpp
 * @brief Python 虚拟环境管理实现
 *
 * 旧 API（全局单例）+ 新 API（无状态多环境）
 */

#include "communication/python/venv.hpp"
#include "communication/python/uv.hpp"
#include "message/print.hpp"
#include "communication/python/process_capture.hpp"

#include <cstdint>
#include <string>
#include <system_error>
#include <vector>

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

    std::string return_ = python::detail::run_capture(
        (check_path / g_python_venv_path).string(), {"-c", "print('this is python')"});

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

    // 不再起子进程删目录：Windows 原 rm -r -fo 是 PowerShell 语法经窄 shell 转发，
    // 中文路径在 ACP=936 下被误解；remove_all 带错误码，直接走系统文件 API，
    // 两个平台统一，消除 rm -rf 子进程。
    std::error_code remove_ec;
    const std::uintmax_t removed = std::filesystem::remove_all(g_venv_path, remove_ec);
    if (remove_ec) {
        print(MES::_err, "<Python> 删除目录失败: " + remove_ec.message()
            + " (已移除 " + std::to_string(removed) + " 项)");
    } else {
        print(MES::_log, "<Python> 删除目录完成，共移除 " + std::to_string(removed) + " 项");
    }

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
    // 复用 ProcessPipe 捕获：中文路径走宽字符 CreateProcessW，不被 ACP 误解
    auto out = python::detail::run_capture(py.string(), {"-c", "print('this is python')"});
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

    // 参数拆成向量交给 ProcessPipe 逐个加引号转义，不再手拼引号串
    std::vector<std::string> run_args;
    run_args.push_back(script_path);
    for (const auto& arg : args) {
        run_args.push_back(arg);
    }

    try {
        return python::detail::run_capture(env.python_path.string(), run_args);
    } catch (const std::exception& e) {
        print(MES::_err, "<Python> 执行异常: " + std::string(e.what()));
        return "";
    }
}

} // namespace python
