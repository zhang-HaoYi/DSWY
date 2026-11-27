/**
 * @file local_control.cpp
 * @brief T8 本机控制文件 gateway.ctl 实现（独占创建/读取/删除/存活探测/令牌轨校验）
 *
 * 关键实现点：
 *   - 独占创建：Windows 用 CreateFileW(dwCreationDisposition = CREATE_NEW)——文件已存在
 *     即失败（ERROR_FILE_EXISTS），绝不覆盖；POSIX 用 O_CREAT|O_EXCL。这是 C4 的
 *     「写入校验独占创建（已存在则拒绝覆盖）」的落地。std::filesystem 无原生独占
 *     创建语义，故走平台 API。
 *   - 令牌：uid::generate_sk_token()（C13 唯一熵源），与台账 admin token 同规格但
 *     **独立生成**、不进台账 —— 用户口径「能用控制台的人员默认为运维」，本机文件
 *     即运维凭据。
 *   - PID 存活探测：Windows OpenProcess + GetExitCodeProcess（STILL_ACTIVE）；
 *     注意 GetExitCodeProcess 对退出码 == STILL_ACTIVE 的进程有理论误报边界
 *     （进程恰以 259 退出），OpenProcess 失败（已终止/句柄失效）为权威判定。
 *     POSIX 用 kill(pid, 0)。
 *   - 令牌比对：uid::sk_token_equal（常量时间，C6/T4 纪律，不写 operator==）。
 *
 * C12：本 TU 不含任何 JSON 头。全部 fs/系统调用包 try/catch，异常降级为返回值。
 */

#include "local_control.hpp"

#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "auth_util.hpp"    // now_epoch_seconds（时间统一 epoch 秒）
#include "id/uid.hpp"       // generate_sk_token / is_valid_sk_token / sk_token_equal（C13/C6）
#include "message/print.hpp"
#include "path_text.hpp"    // to_utf8 / path_from_utf8（路径 ↔ 文本唯一入口，禁裸 .string()）

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>   // 与 server.cpp 同序：网络头先行时由包含守卫跳过
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace gateway {
namespace {

/// 控制文件路径（exe 目录 / gateway.ctl）；空 dir 或空结果返回空 path
fs::path control_file_path(const fs::path& exe_dir) {
    if (exe_dir.empty()) {
        return fs::path();
    }
    return exe_dir / path_from_utf8(k_local_control_filename);
}

#ifdef _WIN32
/**
 * @brief 控制文件路径 → UTF-8 窄串（供 MultiByteToWideChar 还原宽字符）
 *
 * ⚠ 勿用 path::string()（本地 ACP/GBK 语义，中文 exe 目录会丢字/抛 1113）；
 * u8string() 恒成功且与 path_from_utf8 严格互逆（path_text.hpp 纪律）。
 */
std::string to_utf8_for_create(const fs::path& file) {
    return to_utf8(file);
}
#endif

} // namespace

// ==================== 写（独占创建） ====================

bool write_local_control_file(const fs::path& exe_dir, uint16_t port, std::string& warning) {
    warning.clear();
    const fs::path file = control_file_path(exe_dir);
    if (file.empty()) {
        warning = "exe 目录为空，无法定位控制文件路径";
        return false;
    }

    // ---- 令牌（C13：只用 uid 熵源；生成失败明确告警，不写占位符文件）----
    const std::string token = uid::generate_sk_token();
    if (!uid::is_valid_sk_token(token)) {
        warning = "一次性控制令牌生成失败（熵源不可用），本次启动无控制文件（--stop 需 admin token）";
        return false;
    }

    const std::string content =
        "token=" + token + "\n" +
        "pid=" + std::to_string(static_cast<long long>(
#ifdef _WIN32
            GetCurrentProcessId()
#else
            static_cast<long long>(getpid())
#endif
            )) + "\n" +
        "port=" + std::to_string(static_cast<int>(port)) + "\n" +
        "issued=" + std::to_string(now_epoch_seconds()) + "\n";

    // ---- 独占创建：已存在即失败（C4；std::filesystem 无此语义，走平台 API）----
    bool created = false;
    std::string fail_reason;
#ifdef _WIN32
    do {
        // u8string（UTF-8 字节）→ MultiByteToWideChar(CP_UTF8) 还原宽字符；
        // 不用 path::string()（本地 ACP 语义，中文 exe 目录会丢字/抛 1113）
        const std::string utf8 = to_utf8_for_create(file);
        if (utf8.empty()) {
            fail_reason = "路径转换失败";
            break;
        }
        const int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
        if (wlen <= 0) {
            fail_reason = "路径宽字符转换失败";
            break;
        }
        std::vector<wchar_t> wbuf(static_cast<std::size_t>(wlen), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, wbuf.data(), wlen);
        HANDLE h = CreateFileW(wbuf.data(), GENERIC_WRITE, 0 /*不共享 = 独占*/, nullptr,
                               CREATE_NEW /*已存在即失败*/, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            const DWORD err = GetLastError();
            if (err == ERROR_FILE_EXISTS) {
                fail_reason = "文件已存在（独占创建被拒，不覆盖）";
            } else {
                fail_reason = "CreateFileW 失败（错误码 " + std::to_string(err) + "）";
            }
            break;
        }
        DWORD written = 0;
        const BOOL ok = WriteFile(h, content.data(),
                                  static_cast<DWORD>(content.size()), &written, nullptr);
        const bool write_ok = ok && written == content.size();
        CloseHandle(h);
        if (!write_ok) {
            fail_reason = "写入失败（磁盘/权限）";
            // 半截文件会破坏 --stop 读取侧解析，删掉残件（失败吞掉，由读取侧再兜底）
            std::error_code ec;
            fs::remove(file, ec);
            break;
        }
        created = true;
    } while (false);
#else
    // POSIX：O_CREAT | O_EXCL 独占创建
    const std::string native = file.string();
    const int fd = ::open(native.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) {
        fail_reason = errno == EEXIST ? "文件已存在（独占创建被拒，不覆盖）"
                                      : std::string("open 失败（") + std::strerror(errno) + "）";
    } else {
        const ssize_t written = ::write(fd, content.data(), content.size());
        const bool write_ok = written == static_cast<ssize_t>(content.size());
        ::close(fd);
        if (!write_ok) {
            fail_reason = "写入失败（磁盘/权限）";
            std::error_code ec;
            fs::remove(file, ec);
        } else {
            created = true;
        }
    }
#endif

    if (!created) {
        warning = std::string("控制文件 ") + k_local_control_filename +
                  " 创建失败（" + fail_reason +
                  "）；残留文件可能是强杀残留（C5），--stop 侧将按过期文件处置，本次启动继续（C7 降级）";
        return false;
    }
    return true;
}

// ==================== 读（--stop 侧） ====================

bool read_local_control_file(const fs::path& exe_dir, local_control_info& info,
                             std::string& error) {
    info = local_control_info();
    error.clear();
    const fs::path file = control_file_path(exe_dir);
    if (file.empty()) {
        error = "exe 目录为空，无法定位控制文件路径";
        return false;
    }

    std::string text;
    try {
        std::error_code ec;
        if (!fs::is_regular_file(file, ec) || ec) {
            error = "控制文件不存在（后台未写或已清理）";
            return false;
        }
        std::ifstream in(file, std::ios::binary);
        if (!in.is_open()) {
            error = "控制文件无法打开（权限/占用）";
            return false;
        }
        // 单文件 ≤ 数百字节，一次性读入
        std::string line;
        while (std::getline(in, line)) {
            text += line;
            text += '\n';
        }
    } catch (const std::exception& e) {
        error = std::string("控制文件读取异常：") + e.what();
        return false;
    } catch (...) {
        error = "控制文件读取异常（未知）";
        return false;
    }

    // ---- 行式 key=value 解析（未知行忽略；缺关键字段视为格式非法）----
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) {
            eol = text.size();
        }
        std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        // 去尾部 \r（跨平台宽容）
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
                info.issued_at = std::stoll(value);
            }
            // 未知 key 忽略（向前兼容）
        } catch (...) {
            error = "控制文件字段值非法（" + key + "）";
            return false;
        }
    }

    if (info.token.empty() || !uid::is_valid_sk_token(info.token)) {
        error = "控制文件令牌字段缺失或格式非法";
        return false;
    }
    if (info.pid == 0) {
        error = "控制文件 PID 字段缺失或非法";
        return false;
    }
    return true;
}

// ==================== 删（优雅退出清理） ====================

bool remove_local_control_file(const fs::path& exe_dir) {
    const fs::path file = control_file_path(exe_dir);
    if (file.empty()) {
        return false;
    }
    try {
        std::error_code ec;
        if (!fs::exists(file, ec) || ec) {
            return true;  // 不存在 = 幂等成功
        }
        fs::remove(file, ec);
        if (ec) {
            LOG_WARN("控制文件 {} 删除失败（{}）；强杀场景残留由 --stop 读取侧 C5 兜底",
                     to_utf8(file), ec.message());
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        LOG_WARN("控制文件删除异常（{}）；残留由 --stop 读取侧 C5 兜底", e.what());
        return false;
    } catch (...) {
        LOG_WARN("控制文件删除异常（未知）；残留由 --stop 读取侧 C5 兜底");
        return false;
    }
}

// ==================== PID 存活探测（C5 防误杀） ====================

bool pid_alive(uint32_t pid) {
    if (pid == 0) {
        return false;
    }
#ifdef _WIN32
    // 只查存活，不需要任何访问权：SYNCHRONIZE 足以等待/查询退出码；SYSTEM_PROCESS
    // 权限不足时（跨权限会话）OpenProcess 会失败，此时按「不可判」= 不存活处理 ——
    // --stop 侧报「控制文件过期，可删除」，绝不误发停机指令（C5 宁可误报死亡）。
    // 判活口径：GetExitCodeProcess 成功且退出码 == STILL_ACTIVE(259) 即在运行；
    // 已退出进程的退出码是真实退出码（非 259），不能当存活。任一 API 失败一律按不存活处理。
    HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h == nullptr) {
        return false;
    }
    DWORD code = 0;
    const bool ok = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return ok;
#else
    // kill(pid, 0)：权限不足（EPERM）也代表进程存在；ESRCH 才是不存在
    const int ret = ::kill(static_cast<pid_t>(pid), 0);
    return ret == 0 || errno == EPERM;
#endif
}

// ==================== 控制令牌轨校验（后台 handler 用） ====================

bool verify_local_control_token(const fs::path& exe_dir, const std::string& bearer_token) {
    if (bearer_token.empty()) {
        return false;
    }
    local_control_info info;
    std::string error;
    if (!read_local_control_file(exe_dir, info, error)) {
        return false;
    }
    // 常量时间比较（C6/T4 纪律：token 比对只用 uid::sk_token_equal）
    return uid::sk_token_equal(bearer_token, info.token);
}

} // namespace gateway
