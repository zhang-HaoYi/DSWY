/**
 * @file ctl_file.cpp
 * @brief lingshu.ctl 实现：独占创建 / 读取 / 清理 / PID 存活探测
 *
 * 关键点（网关 local_control.cpp 同构，去台账化）：
 *   - 独占创建：Windows CreateFileW(CREATE_NEW)，POSIX O_CREAT|O_EXCL；
 *     std::filesystem 无原生独占语义，走平台 API。
 *   - 令牌：uid::generate_sk_token（sk-32），比对用 uid::sk_token_equal（常量时间）。
 *   - 路径：UTF-8 通道（u8string -> MultiByteToWideChar(CP_UTF8)），禁 path::string()
 *     （ACP 语义，中文 exe 目录缺字抛 1113）。
 *   - 单实例只观测不杀：pid_alive 只查存活，任何分支都不终止进程。
 * 本 TU 不含任何 JSON 头（C10 纪律）。
 */

#include "server/ctl_file.h"

#include <cerrno>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "config/path_text.h"
#include "id/uid.hpp"   // generate_sk_token / is_valid_sk_token / sk_token_equal

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
#else
  #include <fcntl.h>
  #include <signal.h>
  #include <sys/stat.h>
  #include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace lingshu {
namespace {

/// 当前进程 PID
uint32_t self_pid() {
#ifdef _WIN32
    return static_cast<uint32_t>(GetCurrentProcessId());
#else
    return static_cast<uint32_t>(getpid());
#endif
}

/// 当前 epoch 秒
long long now_epoch_seconds() {
    return static_cast<long long>(std::time(nullptr));
}

} // namespace

fs::path ctl_path(const fs::path& exe_dir) {
    if (exe_dir.empty()) {
        return fs::path();
    }
    return exe_dir / path_from_utf8(k_ctl_filename);
}

bool write_ctl_exclusive(const fs::path& exe_dir, const std::string& token, uint16_t port,
                         std::string& error) {
    error.clear();
    const fs::path file = ctl_path(exe_dir);
    if (file.empty()) {
        error = "exe 目录为空，无法定位 lingshu.ctl";
        return false;
    }
    if (!uid::is_valid_sk_token(token)) {
        error = "一次性令牌格式非法，拒绝写入控制文件";
        return false;
    }

    const std::string content =
        "token=" + token + "\n" +
        "pid=" + std::to_string(self_pid()) + "\n" +
        "port=" + std::to_string(static_cast<int>(port)) + "\n" +
        "issued=" + std::to_string(now_epoch_seconds()) + "\n";

    bool created = false;
    std::string fail_reason;
#ifdef _WIN32
    // UTF-8 -> 宽字符（u8string 通道，禁 path::string() 的 ACP 语义）
    const std::string utf8 = to_utf8(file);
    if (utf8.empty()) {
        error = "控制文件路径转换失败";
        return false;
    }
    const int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (wlen <= 0) {
        error = "控制文件路径宽字符转换失败";
        return false;
    }
    std::vector<wchar_t> wbuf(static_cast<std::size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, wbuf.data(), wlen);
    HANDLE h = CreateFileW(wbuf.data(), GENERIC_WRITE, 0 /*不共享 = 独占*/, nullptr,
                           CREATE_NEW /*已存在即失败*/, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        fail_reason = (err == ERROR_FILE_EXISTS) ? "文件已存在（独占创建被拒，不覆盖）"
                                                 : "CreateFileW 失败（错误码 " +
                                                       std::to_string(err) + "）";
    } else {
        DWORD written = 0;
        const BOOL ok = WriteFile(h, content.data(), static_cast<DWORD>(content.size()),
                                  &written, nullptr);
        const bool write_ok = ok && written == content.size();
        CloseHandle(h);
        if (write_ok) {
            created = true;
        } else {
            fail_reason = "写入失败（磁盘/权限）";
            std::error_code ec;
            fs::remove(file, ec);  // 半截文件会破坏读取侧解析，删掉残件
        }
    }
#else
    const std::string native = file.string();
    const int fd = ::open(native.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) {
        fail_reason = errno == EEXIST ? "文件已存在（独占创建被拒，不覆盖）"
                                      : std::string("open 失败（") + std::strerror(errno) + "）";
    } else {
        const ssize_t written = ::write(fd, content.data(), content.size());
        const bool write_ok = written == static_cast<ssize_t>(content.size());
        ::close(fd);
        if (write_ok) {
            created = true;
        } else {
            fail_reason = "写入失败（磁盘/权限）";
            std::error_code ec;
            fs::remove(file, ec);
        }
    }
#endif

    if (!created) {
        error = std::string("lingshu.ctl 创建失败（") + fail_reason + "）";
        return false;
    }
    return true;
}

bool read_ctl(const fs::path& exe_dir, CtlInfo& info, std::string& error) {
    info = CtlInfo();
    error.clear();
    const fs::path file = ctl_path(exe_dir);
    if (file.empty()) {
        error = "exe 目录为空，无法定位 lingshu.ctl";
        return false;
    }

    std::string text;
    try {
        std::error_code ec;
        if (!fs::is_regular_file(file, ec) || ec) {
            error = "lingshu.ctl 不存在（后端未写或已清理）";
            return false;
        }
        std::ifstream in(file, std::ios::binary);
        if (!in.is_open()) {
            error = "lingshu.ctl 无法打开（权限/占用）";
            return false;
        }
        std::string line;
        while (std::getline(in, line)) {
            text += line;
            text += '\n';
        }
    } catch (const std::exception& e) {
        error = std::string("lingshu.ctl 读取异常：") + e.what();
        return false;
    } catch (...) {
        error = "lingshu.ctl 读取异常（未知）";
        return false;
    }

    // 行式 key=value 解析（未知行忽略；字段值非法报错）
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) {
            eol = text.size();
        }
        std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos || eq == 0) {
            continue;
        }
        const std::string key = line.substr(0, eq);
        const std::string value = line.substr(eq + 1);
        try {
            if (key == "token") {
                info.token = value;
            } else if (key == "pid") {
                info.pid = static_cast<uint32_t>(std::stoul(value));
            } else if (key == "port") {
                info.port = static_cast<uint16_t>(std::stoul(value));
            } else if (key == "issued") {
                info.issued = std::stoll(value);
            }
            // 未知 key 忽略（向前兼容）
        } catch (...) {
            error = "lingshu.ctl 字段值非法（" + key + "）";
            return false;
        }
    }

    if (info.token.empty() || !uid::is_valid_sk_token(info.token)) {
        error = "lingshu.ctl 令牌字段缺失或格式非法";
        return false;
    }
    if (info.pid == 0) {
        error = "lingshu.ctl PID 字段缺失或非法";
        return false;
    }
    if (info.port == 0) {
        error = "lingshu.ctl 端口字段缺失或非法";
        return false;
    }
    return true;
}

bool remove_ctl(const fs::path& exe_dir) {
    const fs::path file = ctl_path(exe_dir);
    if (file.empty()) {
        return false;
    }
    try {
        std::error_code ec;
        if (!fs::exists(file, ec) || ec) {
            return true;  // 不存在 = 幂等成功
        }
        fs::remove(file, ec);
        return !ec;
    } catch (...) {
        return false;
    }
}

bool pid_alive(uint32_t pid) {
    if (pid == 0) {
        return false;
    }
#ifdef _WIN32
    // 只查存活：OpenProcess 失败（已终止/句柄失效）为权威死亡判定；
    // 任一 API 失败一律按不存活处理（宁可误报死亡，绝不误杀）。
    HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h == nullptr) {
        return false;
    }
    DWORD code = 0;
    const bool ok = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return ok;
#else
    const int ret = ::kill(static_cast<pid_t>(pid), 0);
    return ret == 0 || errno == EPERM;
#endif
}

bool ctl_usable(const fs::path& exe_dir, uint16_t expected_port, CtlInfo& info,
                std::string& error) {
    if (!read_ctl(exe_dir, info, error)) {
        return false;
    }
    if (!pid_alive(info.pid)) {
        error = "lingshu.ctl 记录的 PID " + std::to_string(info.pid) + " 已不存在（实例已退出）";
        return false;
    }
    if (expected_port != 0 && info.port != expected_port) {
        error = "lingshu.ctl 端口 " + std::to_string(info.port) + " 与目标端口 " +
                std::to_string(expected_port) + " 不匹配";
        return false;
    }
    return true;
}

} // namespace lingshu
