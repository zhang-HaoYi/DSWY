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

}
