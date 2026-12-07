/**
 * @file uv.cpp
 * @brief uv 包管理器封装实现
 */

#include "communication/python/uv.hpp"
#include "message/print.hpp"
#include "communication/shell.hpp"
#include "file/path.hpp"                // file::get_executable_path（exe 旁 bin/UV 候选取法）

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

/// 自动发现 uv，成功则设置 g_uv_path
/// 候选顺序：exe 旁 bin/UV/uv.exe（随编译复制的落位）→ 系统 PATH（Get-Command 兜底）
static bool auto_discover_uv() {
    // exe 旁候选：set_uv_path 内部跑 uv help 校验特征串，失败会自行清空路径落到下一候选
    const std::filesystem::path sidecar_uv =
        file::get_executable_path().parent_path() / "bin" / "UV" / "uv.exe";
    if (std::filesystem::exists(sidecar_uv) && set_uv_path(sidecar_uv).ok()) {
        return true;
    }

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

    // exe 路径可能含空格（如 Robot Control），须整体加引号否则 PowerShell 在
    // 空格处截断；外层双引号会被参数拆分吃掉，实测单引号 + & 调用操作符可
    // 穿过 cmd/powershell 整条链（裸名与含空格全路径均验证通过）
#if defined(_WIN32) || defined(_WIN64)
    std::string cmd_str = "& '" + g_uv_path.string() + "' " + cmd;
#else
    std::string cmd_str = "'" + g_uv_path.string() + "' " + cmd;
#endif

    print(MES::_log, "<Python_UV> 最终命令" + cmd_str);

    std::string return_ = comm::shell(cmd_str);
    if (MES::get_log_enable()) {
        print(MES::_log, "<Python_UV> " + cmd_str + "命令返回:\n" + return_);
    }
    return return_;
}

} // namespace python
