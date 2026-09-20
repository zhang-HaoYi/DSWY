#include "communication/shell.hpp"
#include "message/print.hpp"
#include <cstdio>
#include <array>
#include <stdexcept>

namespace comm {

std::string shell(const std::string& cmd) {
#if defined(_WIN32) || defined(_WIN64)
    std::string command = "powershell.exe /c \"";
#else
    std::string command = "/bin/bash -c \"";
#endif
    command += cmd + "\"";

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

    print(MES::_log, "<shell>命令" + command + "执行成功");

#if defined(_WIN32) || defined(_WIN64)
    int return_code = _pclose(pipe);
#else
    int return_code = pclose(pipe);
#endif

    if (return_code == -1) {
        throw std::runtime_error("pclose() failed!");
    }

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

    _pclose(pipe);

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
