/**
 * @file uv.cpp
 * @brief uv 包管理器封装实现
 */

#include "communication/python/uv.hpp"
#include "message/print.hpp"
#include "communication/shell.hpp"

namespace python {

static std::filesystem::path g_uv_path;

std::filesystem::path& get_uv_path() {
    return g_uv_path;
}

python_result<void> set_uv_path(std::filesystem::path path) {
    g_uv_path = path;
    std::string str = "An extremely fast Python package manager.";
    std::string return_ = uv("help");

    print(MES::_log, "<Python_UV> help命令返回:\n" + return_);

    if (return_.find(str) != std::string::npos) {
        print(MES::_inf, "<Python_UV> uv路径设置成功" + g_uv_path.string());
        return python_result<void>::success();
    }
    print(MES::_err, "<Python_UV> uv路径设置失败");
    g_uv_path = "";
    return python_result<void>::failure(comm::communication_error::uv_not_found,
        "uv 包管理器不可用: " + path.string());
}

/// 自动发现 uv（PATH），成功则设置 g_uv_path
static bool auto_discover_uv() {
    auto str = comm::shell(
        "Get-Command uv -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source");
    while (!str.empty() && (str.front() == ' ' || str.front() == '\n' || str.front() == '\r'))
        str.erase(str.begin());
    while (!str.empty() && (str.back() == ' ' || str.back() == '\n' || str.back() == '\r'))
        str.pop_back();

    if (!str.empty() && str.find("uv") != std::string::npos) {
        auto result = set_uv_path(std::filesystem::path(str));
        if (result.ok()) return true;
    }
    return false;
}

std::string uv(std::string cmd) {
    // 自动发现：g_uv_path 为空时尝试系统 PATH
    if (g_uv_path.empty()) {
        if (!auto_discover_uv()) {
            print(MES::_err, "<Python_UV> uv路径不存在且无法自动发现");
            return "";
        }
    }

    std::string cmd_str = g_uv_path.string() + " " + cmd;

    print(MES::_log, "<Python_UV> 最终命令" + cmd_str);

    std::string return_ = comm::shell(cmd_str);
    if (MES::get_log_enable()) {
        print(MES::_log, "<Python_UV> " + cmd_str + "命令返回:\n" + return_);
    }
    return return_;
}

} // namespace python
