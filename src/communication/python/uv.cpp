/**
 * @file uv.cpp
 * @brief uv 包管理器封装实现
 */

#include "communication/python/uv.hpp"
#include "message/print.hpp"
#include "communication/shell.hpp"
#include "communication/shared_detail.hpp"
#include "communication/python/process_capture.hpp"
#include "file/path.hpp"                // file::get_executable_path（exe 旁 bin/UV 候选取法）

#if defined(_WIN32) || defined(_WIN64)
#include <Windows.h>
#include <cstdlib>

namespace {

// UTF-8 窄串转宽串；用于把 PowerShell 命令编成 UTF-16LE 字节串，
// 以及把 SystemRoot 路径转宽串后拼出 powershell.exe 绝对路径。
std::wstring utf8_to_wide(const std::string& str) {
    if (str.empty()) return L"";
    const int size = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, nullptr, 0);
    if (size <= 0) return L"";
    std::wstring result(static_cast<size_t>(size - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, &result[0], size);
    return result;
}

// 复用 comm::ProcessPipe 执行一条 PowerShell 命令并捕获 stdout/stderr/退出码。
// 命令编成 UTF-16LE Base64 交给绝对路径的 powershell.exe -EncodedCommand，
// 保留调用方既有的 PowerShell 语法（单引号、$LASTEXITCODE 等）。
// 等待、flush、drain 逻辑统一在 python::detail::run_capture_detailed 中实现，
// 与 venv.cpp、python.cpp 的捕获调用点共享同一套 ProcessPipe 时序。
python::detail::CaptureResult run_powershell_via_process_pipe_detailed(
        const std::wstring& ps_command) {
    // UTF-16LE 字节串交给 Base64 编码，避免命令里的引号经 cmd.exe 嵌套后被拆散。
    const std::string command_bytes(
        reinterpret_cast<const char*>(ps_command.data()),
        ps_command.size() * sizeof(wchar_t));
    const std::string encoded_command = comm::detail::base64_encode(command_bytes);

    const char* system_root = std::getenv("SystemRoot");
    const std::string powershell = std::string(system_root ? system_root : "C:\\Windows")
        + "\\System32\\WindowsPowerShell\\v1.0\\powershell.exe";

    return python::detail::run_capture_detailed(powershell,
        {"-NoProfile", "-EncodedCommand", encoded_command});
}

std::string run_powershell_via_process_pipe(const std::wstring& ps_command) {
    return run_powershell_via_process_pipe_detailed(ps_command).stdout_text;
}

} // namespace
#endif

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

#if defined(_WIN32) || defined(_WIN64)
    // g_uv_path.string() 是 UTF-8 窄串，先转宽串再拼进 PowerShell 命令；
    // 命令整体编成 UTF-16LE Base64 传给绝对路径的 powershell.exe。
    const std::wstring ps_command = L"& '" + utf8_to_wide(g_uv_path.string())
        + L"' " + utf8_to_wide(cmd);
    const std::string cmd_str = g_uv_path.string() + " " + cmd;
#else
    std::string cmd_str = "'" + g_uv_path.string() + "' " + cmd;
#endif

    print(MES::_log, "<Python_UV> 最终命令" + cmd_str);

#if defined(_WIN32) || defined(_WIN64)
    std::string return_ = run_powershell_via_process_pipe(ps_command);
#else
    std::string return_ = comm::shell(cmd_str);
#endif
    if (MES::get_log_enable()) {
        print(MES::_log, "<Python_UV> " + cmd_str + "命令返回:\n" + return_);
    }
    return return_;
}

UvCommandResult uv_run(std::string cmd) {
    UvCommandResult result;
    // 自动发现：g_uv_path 为空时尝试系统 PATH
    if (g_uv_path.empty() && !auto_discover_uv()) {
        print(MES::_err, "<Python_UV> uv路径不存在且无法自动发现");
        result.stderr_text = "uv 路径不存在且无法自动发现";
        return result;
    }

#if defined(_WIN32) || defined(_WIN64)
    // 显式 exit $LASTEXITCODE：把 uv 的真实退出码带回 powershell.exe，
    // 避免仅靠 stdout 解析 marker 而丢失 uv stderr（如镜像不可达/版本冲突）。
    const std::wstring ps_command = L"& '" + utf8_to_wide(g_uv_path.string())
        + L"' " + utf8_to_wide(cmd) + L"; exit $LASTEXITCODE";
    const std::string cmd_str = g_uv_path.string() + " " + cmd;
    print(MES::_log, "<Python_UV> 最终命令(捕获 stderr+退出码)" + cmd_str);

    const python::detail::CaptureResult cap =
        run_powershell_via_process_pipe_detailed(ps_command);
    result.stdout_text = cap.stdout_text;
    result.stderr_text = cap.stderr_text;
    result.exit_code = cap.exit_code;
#else
    std::string cmd_str = "'" + g_uv_path.string() + "' " + cmd;
    print(MES::_log, "<Python_UV> 最终命令(捕获 stderr+退出码)" + cmd_str);
    const python::detail::CaptureResult cap =
        python::detail::run_capture_detailed("/bin/sh", {"-c", cmd_str + "; exit $?"});
    result.stdout_text = cap.stdout_text;
    result.stderr_text = cap.stderr_text;
    result.exit_code = cap.exit_code;
#endif
    if (MES::get_log_enable()) {
        print(MES::_log, "<Python_UV> " + cmd_str + "命令返回:\n" + result.stdout_text);
        if (!result.stderr_text.empty()) {
            print(MES::_log, "<Python_UV> " + cmd_str + "命令 stderr:\n" + result.stderr_text);
        }
    }
    return result;
}

} // namespace python
