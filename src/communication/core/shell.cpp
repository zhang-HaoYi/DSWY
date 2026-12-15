#include "communication/shell.hpp"
#include "message/print.hpp"
#include <cstdio>
#include <cstdlib>
#include <array>
#include <stdexcept>
#if !defined(_WIN32) && !defined(_WIN64)
#include <sys/wait.h>
#endif

namespace comm {
namespace {

// 日志用输出预览：只截取前若干字节，避免整段输出灌进日志文件
std::string preview_output(const std::string& output, std::size_t max_bytes = 200) {
    if (output.size() <= max_bytes) {
        return output;
    }
    return output.substr(0, max_bytes) + "...(共 " + std::to_string(output.size()) + " 字节)";
}

// 非零退出码的统一收口：先留日志（命令、退出码、输出预览），再上抛
[[noreturn]] void throw_command_failed(const std::string& command, int exit_code,
                                       const std::string& output) {
    print(MES::_err, "<shell>命令" + command + "执行失败，退出码 " +
                         std::to_string(exit_code) + "，输出：" + preview_output(output));
    throw std::runtime_error("command failed with exit code " + std::to_string(exit_code) +
                             ": " + command);
}

}  // namespace

std::string shell(const std::string& cmd, bool fail_on_empty_output) {
#if defined(_WIN32) || defined(_WIN64)
    const char* system_root = std::getenv("SystemRoot");
    const std::string powershell = std::string(system_root ? system_root : "C:\\Windows")
        + "\\System32\\WindowsPowerShell\\v1.0\\powershell.exe";
    // _popen 在 Windows 下以 cmd.exe /c 本串执行。本串若直接以引号开头，
    // cmd 的 /c 引号规则会剥掉首尾引号并破坏内层结构，命令根本不会执行，
    // 标准输出恒为空、标准错误报 The directory name is invalid.，
    // 上层解析一律拿不到数据（GPU 探测与 CIM 回退因此双双失败）。
    // 最外层再包一对引号，使 cmd 走保留内层引号的分支，命令才真正落地。
    std::string command = "\"\"" + powershell + "\" /c \"" + cmd + "\"\"";
#else
    std::string command = "/bin/bash -c \"" + cmd + "\"";
#endif

    print(MES::_log, "<shell>收到命令：" + command);

    std::array<char, 1024> buffer;
    std::string result;

#if defined(_WIN32) || defined(_WIN64)
    FILE* pipe = _popen(command.c_str(), "r");
#else
    FILE* pipe = popen(command.c_str(), "r");
#endif

    if (!pipe) {
        print(MES::_err, "<shell> popen() failed!");
        throw std::runtime_error("popen() failed!");
    }

    while (fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) {
        result += buffer.data();
    }

#if defined(_WIN32) || defined(_WIN64)
    const int return_code = _pclose(pipe);
    if (return_code == -1) {
        throw std::runtime_error("pclose() failed!");
    }
    const int exit_code = return_code;
#else
    const int status = pclose(pipe);
    if (status == -1) {
        throw std::runtime_error("pclose() failed!");
    }
    const int exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif

    // 退出码必须在打印「执行成功」之前判：旧实现先报成功再取退出码，
    // 非零退出码的探测腿也会被记成执行成功，失败完全不可观测。
    if (exit_code != 0) {
        throw_command_failed(command, exit_code, result);
    }

    if (fail_on_empty_output && result.empty()) {
        print(MES::_err, "<shell>命令" + command + "退出码 0 但标准输出为空，按失败处理");
        throw std::runtime_error("command produced no output: " + command);
    }

    print(MES::_log, "<shell>命令" + command + "执行成功，退出码 0，输出：" +
                         preview_output(result));

    return result;
}

std::string shell_w(const std::wstring& cmd) {
#if defined(_WIN32) || defined(_WIN64)
    // 用 cmd.exe 直接执行（不用 PowerShell），避免引号嵌套问题
    // cmd.exe 对宽字符路径支持良好
    std::wstring command = L"cmd.exe /c \"" + cmd + L"\"";

    print(MES::_log, "<shell_w>收到命令（宽字符）");

    std::array<wchar_t, 1024> wbuffer;
    std::wstring wresult;

    FILE* pipe = _wpopen(command.c_str(), L"r");
    if (!pipe) {
        print(MES::_err, "<shell_w> _wpopen() failed!");
        throw std::runtime_error("_wpopen() failed!");
    }

    while (fgetws(wbuffer.data(), static_cast<int>(wbuffer.size()), pipe) != nullptr) {
        wresult += wbuffer.data();
    }

    const int return_code = _pclose(pipe);
    if (return_code == -1) {
        throw std::runtime_error("_pclose() failed!");
    }
    if (return_code != 0) {
        // 与窄字符版同口径：非零退出码上抛，不再静默返回半截输出
        print(MES::_err, "<shell_w>命令执行失败，退出码 " + std::to_string(return_code));
        throw std::runtime_error("command failed with exit code " +
                                 std::to_string(return_code));
    }

    // 宽字符串 → UTF-8
    if (wresult.empty()) return "";

    int utf8_len = WideCharToMultiByte(CP_UTF8, 0, wresult.c_str(), (int)wresult.size(),
        nullptr, 0, nullptr, nullptr);
    std::string result(utf8_len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wresult.c_str(), (int)wresult.size(),
        result.data(), utf8_len, nullptr, nullptr);
    return result;
#else
    // Linux/macOS：直接转窄字符调用 shell()
    // locale 为 UTF-8 时 std::string 即可承载
    return shell(std::string(cmd.begin(), cmd.end()));
#endif
}

}
