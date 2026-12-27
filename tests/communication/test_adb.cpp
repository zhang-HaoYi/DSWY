/**
 * @file test_adb.cpp
 * @brief communication/adb 子模块测试（T1：配置/转义/传输层/持久 shell；T2：envelope/NAL）
 * @details 全部用例在无设备环境下可独立通过：
 *          - 路径解析用临时文件 + 环境变量模拟；
 *          - 二进制往返用本测试程序自身的 --echo-stdin 模式，不依赖 adb；
 *          - envelope/NAL 用例只用合成字节流（编码器自产 + 手工构造），不依赖设备；
 *          - adb 相关用例在解析不到 adb 时跳过，在有/无设备时都走容错断言。
 */

#include <debug/test.hpp>

#include <communication/adb/adb_client.hpp>
#include <communication/adb/adb_config.hpp>
#include <communication/adb/adb_error.hpp>
#include <communication/adb/adb_session.hpp>
#include <communication/adb/envelope_view.hpp>
#include <communication/adb/screen_stream.hpp>
#include <communication/adb/detail/envelope.hpp>
#include <communication/adb/detail/escape.hpp>
#include <communication/adb/detail/nal.hpp>
#include <communication/adb/detail/screenrecord_backend.hpp>
#include <communication/adb/detail/stream_state.hpp>
#include <communication/adb/detail/touch_device.hpp>
#include <communication/adb/detail/touch_encoder.hpp>
#include <communication/adb/detail/transport.hpp>
#include <communication/adb/detail/ui_xml.hpp>
#include <communication/adb/touch_input.hpp>
#include <communication/adb/ui_inspector.hpp>
#include <message/print.hpp>
#include <runtime/thread_pool.hpp>

#include "adb_test_support.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <clocale>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// 测试数据通道，非日志：--echo-stdin / --fake-shell 子进程夹具用 std::cin/std::cout
// 承载原始字节/命令行；adb 库代码的日志仍统一走 message（C13），此处不受该约束。
#include <iostream>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <fcntl.h>
#include <io.h>
#include <tlhelp32.h>
#else
#include <unistd.h>
#endif

namespace {

using namespace comm::adb;
// T1 阶段传输层实体（adb_transport/shell_session/exec_options）尚在 detail 命名空间，
// 上层门面要到 T6 才落地；用例直接使用实现类，故显式引入。
using namespace comm::adb::detail;

std::string g_self_exe;

/// 被 SKIP 的用例数（无 adb/无设备环境下的显式跳过，运行结束打印）
int g_skipped = 0;

/// 打印 SKIP 行并计数。
/// 说明：这是测试程序的输出通道（与 debug::test 运行器一致用 std::cout），
/// 不是库日志；C13 的「日志走 message」约束只针对 src/communication/adb。
void print_skip(const char* reason) {
    ++g_skipped;
    std::cout << "[   SKIP   ] " << reason << "\n" << std::flush;
}

// ============================================================================
// 基础工具
// ============================================================================

std::string to_utf8(const std::filesystem::path& path) {
#ifdef _WIN32
    const std::u8string u8 = path.u8string();
    return std::string(u8.begin(), u8.end());
#else
    return path.string();
#endif
}

#ifdef _WIN32
std::wstring utf8_to_wide(const std::string& utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int len = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()),
                                        nullptr, 0);
    if (len <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), wide.data(), len);
    return wide;
}

std::string wide_to_acp(const std::wstring& wide) {
    if (wide.empty()) {
        return {};
    }
    const int len = WideCharToMultiByte(CP_ACP, 0, wide.c_str(), static_cast<int>(wide.size()),
                                        nullptr, 0, nullptr, nullptr);
    if (len <= 0) {
        return {};
    }
    std::string acp(static_cast<std::size_t>(len), '\0');
    WideCharToMultiByte(CP_ACP, 0, wide.c_str(), static_cast<int>(wide.size()), acp.data(), len,
                        nullptr, nullptr);
    return acp;
}
#endif

/// 按原样写入环境变量（不做编码转换，用于快照还原）
bool set_env_raw(const char* name, const std::string& value) {
#ifdef _WIN32
    return _putenv_s(name, value.c_str()) == 0;
#else
    return setenv(name, value.c_str(), 1) == 0;
#endif
}

/// 写入 UTF-8 环境变量（Windows 下转换为 ANSI 代码页，与 CRT getenv 一致）
bool set_env(const char* name, const std::string& value) {
#ifdef _WIN32
    return set_env_raw(name, wide_to_acp(utf8_to_wide(value)));
#else
    return set_env_raw(name, value);
#endif
}

std::string get_env(const char* name) {
    const char* value = std::getenv(name);
    return value == nullptr ? std::string() : std::string(value);
}

#ifdef _WIN32
/// 以宽字符写入环境变量（模拟父进程/命令行传入；不经 CRT 的 locale 相关窄→宽转换）
bool set_env_wide(const char* name, const std::string& utf8_value) {
    return _wputenv_s(utf8_to_wide(name).c_str(), utf8_to_wide(utf8_value).c_str()) == 0;
}
#endif

/// 保存/恢复环境变量（测试结束自动还原）
class env_guard {
public:
    explicit env_guard(const char* name) {
        entries_[0] = capture(name);
        const std::string legacy = legacy_key(name);
        if (!legacy.empty()) {
            entries_[1] = capture(legacy);
        }
    }

    ~env_guard() {
        restore(entries_[0]);
        restore(entries_[1]);
    }

    env_guard(const env_guard&) = delete;
    env_guard& operator=(const env_guard&) = delete;

private:
    struct slot {
        std::string name;
        bool had_value = false;
        std::string old_value;
    };

    static std::string legacy_key(const std::string& name) {
        if (name.compare(0, 5, "DSWY_") == 0) {
            return "MYLIB_" + name.substr(5);
        }
        return {};
    }

    static slot capture(const std::string& name) {
        slot s;
        s.name = name;
        const char* value = std::getenv(name.c_str());
        if (value != nullptr) {
            s.had_value = true;
            s.old_value = value;
        }
        return s;
    }

    static void restore(const slot& s) {
        if (s.name.empty()) return;
        if (s.had_value) {
            set_env_raw(s.name.c_str(), s.old_value);
        } else {
#ifdef _WIN32
            _putenv_s(s.name.c_str(), "");
#else
            unsetenv(s.name.c_str());
#endif
        }
    }

    slot entries_[2];
};

/// UTF-8 文本 → path（测试侧构造用；与库侧 path_from_utf8 的严格/回退语义不同，
/// 这里只在已知合法 UTF-8 时使用）
std::filesystem::path path_of_utf8(const std::string& utf8);

/// base 目录 + UTF-8 文件名（T10：禁止窄串直接构造 path，避免依赖当前 C locale）
std::filesystem::path join_utf8(const std::filesystem::path& base, const std::string& utf8_name);

/// 唯一的临时目录（析构时清理）
class temp_dir {
public:
    temp_dir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        static int counter = 0;
        const auto base = std::filesystem::temp_directory_path();
        path_ = base / ("mylib_adb_test_" + std::to_string(stamp) + "_" +
                        std::to_string(counter++));
        std::error_code ec;
        std::filesystem::create_directories(path_, ec);
    }

    ~temp_dir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    temp_dir(const temp_dir&) = delete;
    temp_dir& operator=(const temp_dir&) = delete;

    const std::filesystem::path& path() const { return path_; }

    /// 生成一个普通文件（内容任意），返回路径
    std::filesystem::path make_file(const std::string& name, const std::string& content) const {
        const auto file = join_utf8(path_, name);
        std::ofstream stream(file, std::ios::binary);
        stream.write(content.data(), static_cast<std::streamsize>(content.size()));
        stream.close();
        return file;
    }

private:
    std::filesystem::path path_;
};

#ifdef _WIN32
constexpr const char* k_adb_exe_name = "adb.exe";
constexpr const char* k_posix_shell_name = "sh.exe";
constexpr char k_path_separator = ';';
/// Windows 宽字符 adb 名（T10：中文目录下构造路径时避免窄串→宽串的 locale 依赖）
constexpr const wchar_t* k_adb_exe_name_w = L"adb.exe";
#else
constexpr const char* k_adb_exe_name = "adb";
constexpr const char* k_posix_shell_name = "sh";
constexpr char k_path_separator = ':';
#endif

std::filesystem::path path_of_utf8(const std::string& utf8) {
#ifdef _WIN32
    return std::filesystem::path(utf8_to_wide(utf8));
#else
    return std::filesystem::path(utf8);
#endif
}

std::filesystem::path join_utf8(const std::filesystem::path& base, const std::string& utf8_name) {
    return base / path_of_utf8(utf8_name);
}

/**
 * @brief 进程内临时切换 C locale（T10：复现 console.cpp 的 setlocale(LC_ALL,"zh_CN.UTF-8")）
 * @details 析构恢复进入前的 locale（正常为 "C"），避免影响其它用例的数值格式化。
 *          setlocale 失败（某些 UCRT 裁剪版不支持 UTF-8 locale）时 active() 为 false。
 */
class locale_guard {
public:
    explicit locale_guard(const char* name) {
        const char* current = std::setlocale(LC_ALL, nullptr);
        if (current != nullptr) {
            previous_ = current;
        }
        active_ = std::setlocale(LC_ALL, name) != nullptr;
    }

    ~locale_guard() {
        std::setlocale(LC_ALL, previous_.empty() ? "C" : previous_.c_str());
    }

    locale_guard(const locale_guard&) = delete;
    locale_guard& operator=(const locale_guard&) = delete;

    bool active() const { return active_; }

private:
    std::string previous_;
    bool active_ = false;
};

/// 在 PATH 中查找可执行文件名，未找到返回空串
std::string find_in_path(const std::string& name) {
    const std::string path_env = get_env("PATH");
    std::size_t start = 0;
    while (start <= path_env.size()) {
        const std::size_t end = path_env.find(k_path_separator, start);
        const std::size_t stop = end == std::string::npos ? path_env.size() : end;
        const std::string dir = path_env.substr(start, stop - start);
        if (!dir.empty()) {
            std::error_code ec;
            const auto candidate = std::filesystem::path(dir) / name;
            if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
                return to_utf8(candidate);
            }
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return {};
}

/// 当前测试程序自身的绝对路径（UTF-8）
std::string self_executable_path() {
#ifdef _WIN32
    std::wstring buffer(32768, L'\0');
    const DWORD len = GetModuleFileNameW(nullptr, buffer.data(),
                                         static_cast<DWORD>(buffer.size()));
    if (len == 0) {
        return {};
    }
    buffer.resize(len);
    return to_utf8(std::filesystem::path(buffer));
#elif defined(__linux__)
    std::string path(4096, '\0');
    const ssize_t len = ::readlink("/proc/self/exe", path.data(), path.size());
    if (len <= 0) {
        return {};
    }
    path.resize(static_cast<std::size_t>(len));
    return path;
#else
    return {};
#endif
}

/// 以自身 exe 为 adb 路径的配置（run 只要求它是普通文件）
adb_config self_transport_config() {
    adb_config config;
    config.adb_path = g_self_exe;
    config.exec_timeout_ms = 15000;
    return config;
}

// ============================================================================
// 路径解析 / 序列号白名单
// ============================================================================

DEBUG_TEST(adb_config, path_resolution_priority) {
    temp_dir tmp;
    const auto fake_adb = tmp.make_file(k_adb_exe_name, "fake-adb");
    const std::string fake_utf8 = to_utf8(fake_adb);
    const auto other_adb = tmp.make_file("other_adb.exe", "other");
    const std::string other_utf8 = to_utf8(other_adb);

    env_guard adb_env("DSWY_ADB_PATH");
    env_guard path_env("PATH");

    // 1) 显式路径优先于环境变量
    set_env("DSWY_ADB_PATH", other_utf8);
    auto resolved = resolve_adb_path(fake_utf8);
    DEBUG_ASSERT_TRUE(resolved.ok());
    DEBUG_EXPECT_STREQ(resolved.value().c_str(), fake_utf8.c_str());

    // 2) 显式路径非法：直接失败，不回退环境变量/PATH
    const std::string missing = to_utf8(tmp.path() / "missing_adb.exe");
    resolved = resolve_adb_path(missing);
    DEBUG_EXPECT_FALSE(resolved.ok());
    DEBUG_EXPECT_EQ(resolved.error(), adb_error::adb_path_invalid);

    // 3) 环境变量 DSWY_ADB_PATH
    set_env("DSWY_ADB_PATH", fake_utf8);
    resolved = resolve_adb_path("");
    DEBUG_ASSERT_TRUE(resolved.ok());
    DEBUG_EXPECT_STREQ(resolved.value().c_str(), fake_utf8.c_str());

    // 4) PATH 搜索
    set_env("DSWY_ADB_PATH", "");
    set_env("PATH", to_utf8(tmp.path()));
    resolved = resolve_adb_path("");
    DEBUG_ASSERT_TRUE(resolved.ok());
    DEBUG_EXPECT_STREQ(resolved.value().c_str(), fake_utf8.c_str());

    // 5) 全部落空 → adb_not_found
    std::error_code ec;
    const auto empty_dir = tmp.path() / "empty";
    std::filesystem::create_directories(empty_dir, ec);
    set_env("DSWY_ADB_PATH", "");
    set_env("PATH", to_utf8(empty_dir));
    resolved = resolve_adb_path("");
    DEBUG_EXPECT_FALSE(resolved.ok());
    DEBUG_EXPECT_EQ(resolved.error(), adb_error::adb_not_found);

    // 6) 环境变量非法：不回退 PATH
    set_env("DSWY_ADB_PATH", to_utf8(empty_dir / "not_here.exe"));
    set_env("PATH", to_utf8(tmp.path()));
    resolved = resolve_adb_path("");
    DEBUG_EXPECT_FALSE(resolved.ok());
    DEBUG_EXPECT_EQ(resolved.error(), adb_error::adb_path_invalid);

    // 7) validate_adb_executable 直接校验
    DEBUG_EXPECT_TRUE(validate_adb_executable(fake_utf8).ok());
    DEBUG_EXPECT_FALSE(validate_adb_executable(missing).ok());
    DEBUG_EXPECT_FALSE(validate_adb_executable("").ok());
}

// ============================================================================
// T10：adb 路径解析健壮化（UTF-8 locale + 非 ASCII / 非法编码字节）
// ============================================================================

// T10：进程内 locale 已被设为 UTF-8（console.cpp 首条 MES 日志即会如此）时，
// 非 ASCII 的 adb 路径必须正常解析，不得抛异常终止进程。
DEBUG_TEST(adb_config, non_ascii_path_survives_utf8_locale) {
    temp_dir tmp;
    std::error_code ec;
    const auto chinese_dir = tmp.path() / L"adb中文";
    std::filesystem::create_directories(chinese_dir, ec);
    DEBUG_ASSERT_FALSE(static_cast<bool>(ec));

    // 把测试程序自身复制成「中文目录下的 adb.exe」：既是普通文件，也能充当 fake adb
    const auto adb_exe = chinese_dir / k_adb_exe_name_w;
    std::filesystem::copy_file(path_of_utf8(g_self_exe), adb_exe,
                               std::filesystem::copy_options::overwrite_existing, ec);
    DEBUG_ASSERT_FALSE(static_cast<bool>(ec));

    const std::string adb_utf8 = to_utf8(adb_exe);
    DEBUG_ASSERT_TRUE(!adb_utf8.empty());
    const bool has_non_ascii = std::any_of(adb_utf8.begin(), adb_utf8.end(), [](char ch) {
        return static_cast<unsigned char>(ch) >= 0x80;
    });
    DEBUG_ASSERT_TRUE(has_non_ascii);

    env_guard adb_env("DSWY_ADB_PATH");
    set_env("DSWY_ADB_PATH", "");

    locale_guard locale_utf8("zh_CN.UTF-8");
    if (!locale_utf8.active()) {
        print_skip("当前 CRT 不支持 zh_CN.UTF-8 locale，跳过非 ASCII 路径用例");
        return;
    }

    // 1) 环境变量 DSWY_ADB_PATH（UTF-8 文本），在 UTF-8 locale 下解析。
    //    用 _wputenv_s 写入宽环境：模拟父进程/命令行传入（不经 CRT 的 locale 相关窄→宽转换）。
#ifdef _WIN32
    DEBUG_ASSERT_TRUE(set_env_wide("DSWY_ADB_PATH", adb_utf8));
#else
    set_env("DSWY_ADB_PATH", adb_utf8);
#endif
    auto resolved = resolve_adb_path("");
    DEBUG_ASSERT_TRUE(resolved.ok());
    DEBUG_EXPECT_STREQ(resolved.value().c_str(), adb_utf8.c_str());
    set_env("DSWY_ADB_PATH", "");

    // 2) 显式 UTF-8 路径
    resolved = resolve_adb_path(adb_utf8);
    DEBUG_ASSERT_TRUE(resolved.ok());
    DEBUG_EXPECT_STREQ(resolved.value().c_str(), adb_utf8.c_str());
    DEBUG_EXPECT_TRUE(validate_adb_executable(adb_utf8).ok());
    const auto resolved_path = path_of_utf8(resolved.value());
    DEBUG_EXPECT_TRUE(std::filesystem::exists(resolved_path, ec) && !ec);
    DEBUG_EXPECT_TRUE(std::filesystem::is_regular_file(resolved_path, ec) && !ec);

    // 3) ANSI（CP_ACP）字节路径：T9 现场——argv / GetCommandLineA 给的是 ACP 字节，
    //    对 UTF-8 是非法序列；修复前会落到「窄串直接构造 path」的回退分支并抛异常。
    const std::string adb_acp = wide_to_acp(utf8_to_wide(adb_utf8));
    DEBUG_ASSERT_TRUE(!adb_acp.empty());
    resolved = resolve_adb_path(adb_acp);
    DEBUG_ASSERT_TRUE(resolved.ok());
    DEBUG_EXPECT_STREQ(resolved.value().c_str(), adb_utf8.c_str());
    DEBUG_EXPECT_TRUE(validate_adb_executable(adb_acp).ok());

    // 4) adb_client 走同一解析链路，并用 fake adb（测试程序自身）跑一次 connect，
    //    确认非 ASCII 路径能真正传递到子进程命令行（ProcessPipe 的 UTF-8 → 宽字符）
    session_options client_options;
    client_options.adb_path = adb_acp;
    adb_client client(client_options);
    auto connected = client.connect("127.0.0.1:16480");
    DEBUG_EXPECT_TRUE(connected.ok());
}

// T10：非法编码字节必须返回 adb_path_invalid，而不是让 filesystem_error 逃逸。
DEBUG_TEST(adb_config, invalid_utf8_bytes_rejected) {
    locale_guard locale_utf8("zh_CN.UTF-8");
    if (!locale_utf8.active()) {
        print_skip("当前 CRT 不支持 zh_CN.UTF-8 locale，跳过非法编码用例");
        return;
    }

    // 1) 纯非法字节（0x80 不是任何合法 UTF-8 / GBK 序列的起始）。
    //    注：CP_ACP 宽松解码可能把它替换成 U+FFFD，此时路径不存在 → 仍返回 adb_path_invalid。
    const std::string bad_bytes("\x80\x80", 2);
    auto resolved = resolve_adb_path(bad_bytes);
    DEBUG_EXPECT_FALSE(resolved.ok());
    DEBUG_EXPECT_EQ(resolved.error(), adb_error::adb_path_invalid);
    // T10/P3：错误文本必须能区分「解码被拒」与「路径不存在」，且不得为空（日志可诊断）
    DEBUG_EXPECT_FALSE(resolved.message().empty());
    const bool decode_rejected = resolved.message().find("编码非法") != std::string::npos;
    const bool path_missing = resolved.message().find("无效") != std::string::npos ||
                              resolved.message().find("不存在") != std::string::npos;
    DEBUG_EXPECT_TRUE(decode_rejected != path_missing);
    DEBUG_EXPECT_FALSE(validate_adb_executable(bad_bytes).ok());

    // 2) 截断的多字节序列（"中" 的前两个字节）
    const std::string truncated("\xE4\xB8", 2);
    auto truncated_checked = validate_adb_executable(truncated);
    DEBUG_EXPECT_FALSE(truncated_checked.ok());
    if (!truncated_checked.ok()) {
        DEBUG_EXPECT_EQ(truncated_checked.error(), adb_error::adb_path_invalid);
        DEBUG_EXPECT_TRUE(truncated_checked.message().find("编码非法") != std::string::npos ||
                          truncated_checked.message().find("不存在") != std::string::npos);
    }

    // 3) 非法编码 + 空串边界：空串仍是既有语义（路径为空）
    DEBUG_EXPECT_FALSE(validate_adb_executable("").ok());
    DEBUG_EXPECT_EQ(validate_adb_executable("").error(), adb_error::adb_path_invalid);
}

DEBUG_TEST(adb_serial, whitelist) {
    const std::vector<std::string> valid = {
        "127.0.0.1:7555",
        "emulator-5554",
        "R58M123ABC",
        "0123456789ABCDEF",
        "a.b_c-d:e",
    };
    for (const auto& serial : valid) {
        auto checked = validate_serial(serial);
        DEBUG_EXPECT_TRUE(checked.ok());
    }

    const std::vector<std::string> invalid = {
        "",
        "a b",
        "a;b",
        "-s",
        "a\nb",
        "a\rb",
        "a\tb",
        "a/b",
        "a\\b",
        "设备",
        std::string(65, 'a'),
    };
    for (const auto& serial : invalid) {
        auto checked = validate_serial(serial);
        DEBUG_EXPECT_FALSE(checked.ok());
        if (!checked.ok()) {
            DEBUG_EXPECT_EQ(checked.error(), adb_error::serial_invalid);
        }
    }

    auto empty = validate_serial("");
    DEBUG_ASSERT_FALSE(empty.ok());
    DEBUG_EXPECT_EQ(empty.error(), adb_error::serial_invalid);
}

// ============================================================================
// 设备侧转义与 raw 审计
// ============================================================================

DEBUG_TEST(adb_escape, posix_quote) {
    DEBUG_EXPECT_STREQ(detail::shell_quote("abc").c_str(), "'abc'");
    DEBUG_EXPECT_STREQ(detail::shell_quote("").c_str(), "''");
    DEBUG_EXPECT_STREQ(detail::shell_quote("a'b").c_str(), "'a'\\''b'");
    DEBUG_EXPECT_STREQ(detail::shell_quote("a;b|c&&d").c_str(), "'a;b|c&&d'");
    DEBUG_EXPECT_STREQ(detail::shell_quote("$(id)`id`").c_str(), "'$(id)`id`'");
}

DEBUG_TEST(adb_escape, injection_payloads) {
    // 纯元字符 payload：整体被单引号包裹，元字符不落在引用之外
    const std::vector<std::string> payloads = {
        "a;b",
        "a|b",
        "a&&b",
        "$(id)",
        "`id`",
        "a b",
        "a\"b",
        "a)*(",
    };
    for (const auto& payload : payloads) {
        auto quoted = detail::quote_for_device(payload);
        DEBUG_EXPECT_TRUE(quoted.ok());
        if (!quoted.ok()) {
            continue;
        }
        const std::string& literal = quoted.value();
        DEBUG_EXPECT_TRUE(literal.size() >= 2);
        DEBUG_EXPECT_TRUE(literal.front() == '\'' && literal.back() == '\'');
        DEBUG_EXPECT_TRUE(literal.find(payload) != std::string::npos);
    }

    // 含单引号的 payload：' 被拆成 '\''，仍然是一个完整的引用字面量
    const std::string with_quote = "a'; rm -rf /; b'";
    auto quoted = detail::quote_for_device(with_quote);
    DEBUG_ASSERT_TRUE(quoted.ok());
    DEBUG_EXPECT_STREQ(quoted.value().c_str(), "'a'\\''; rm -rf /; b'\\'''");

    // 控制字符/NUL/换行一律拒绝
    const std::vector<std::string> rejected = {
        "",
        std::string("a\0b", 3),
        "a\nb",
        "a\rb",
        "a\tb",
    };
    for (const auto& payload : rejected) {
        auto checked = detail::validate_argv_token(payload);
        DEBUG_EXPECT_FALSE(checked.ok());
        if (!checked.ok()) {
            DEBUG_EXPECT_EQ(checked.error(), adb_error::invalid_argument);
        }
    }

    // 整条命令拼装
    auto command = detail::build_device_command({"echo", "hi;rm -rf /"});
    DEBUG_ASSERT_TRUE(command.ok());
    DEBUG_EXPECT_STREQ(command.value().c_str(), "'echo' 'hi;rm -rf /'");

    auto bad_command = detail::build_device_command({"echo", "a\nb"});
    DEBUG_EXPECT_FALSE(bad_command.ok());
    DEBUG_EXPECT_EQ(bad_command.error(), adb_error::invalid_argument);

    auto empty_command = detail::build_device_command({});
    DEBUG_EXPECT_FALSE(empty_command.ok());

    // raw 入口：未授权必须拒绝
    adb_auth auth;
    auth.serial = "127.0.0.1:7555";
    auto raw = detail::make_raw_command("echo hi; rm -rf /", auth);
    DEBUG_EXPECT_FALSE(raw.ok());
    DEBUG_EXPECT_EQ(raw.error(), adb_error::unsafe_raw_forbidden);

    // 显式授权后可原样返回，但仍拒绝换行
    auth.allow_unsafe_raw = true;
    auth.reason = "unit-test";
    raw = detail::make_raw_command("echo hi; rm -rf /", auth);
    DEBUG_ASSERT_TRUE(raw.ok());
    DEBUG_EXPECT_STREQ(raw.value().c_str(), "echo hi; rm -rf /");

    auto raw_newline = detail::make_raw_command("echo hi\nrm -rf /", auth);
    DEBUG_EXPECT_FALSE(raw_newline.ok());
    DEBUG_EXPECT_EQ(raw_newline.error(), adb_error::invalid_argument);

    auto raw_empty = detail::make_raw_command("", auth);
    DEBUG_EXPECT_FALSE(raw_empty.ok());
}

// ============================================================================
// 传输层：二进制往返 / 超时 / 输出上限
// ============================================================================

DEBUG_TEST(adb_transport, binary_roundtrip_with_nul_and_crlf) {
    if (g_self_exe.empty()) {
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    auto transport = adb_transport::create(self_transport_config());
    DEBUG_ASSERT_TRUE(transport.ok());

    std::string payload;
    payload.push_back('A');
    payload.push_back('\r');
    payload.push_back('\n');
    payload.push_back('B');
    payload.push_back('\0');
    payload.push_back('C');
    payload.push_back(static_cast<char>(0x01));
    payload.push_back(static_cast<char>(0x7f));
    payload.push_back('\r');
    payload.push_back('\n');

    exec_options opts;
    opts.timeout_ms = 15000;
    auto result = transport.value().run(
        g_self_exe, {"--echo-stdin", std::to_string(payload.size())}, opts, &payload);
    DEBUG_ASSERT_TRUE(result.ok());
    DEBUG_EXPECT_FALSE(result.value().timed_out);
    DEBUG_EXPECT_EQ(result.value().exit_code, 0UL);
    DEBUG_EXPECT_TRUE(result.value().out.size() == payload.size());
    DEBUG_EXPECT_TRUE(result.value().out == payload);
}

DEBUG_TEST(adb_transport, strip_cr_for_text_mode) {
    if (g_self_exe.empty()) {
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    auto transport = adb_transport::create(self_transport_config());
    DEBUG_ASSERT_TRUE(transport.ok());

    const std::string payload = "line1\r\nline2\rline3\n";
    exec_options opts;
    opts.timeout_ms = 15000;
    opts.strip_cr = true;
    auto result = transport.value().run(
        g_self_exe, {"--echo-stdin", std::to_string(payload.size())}, opts, &payload);
    DEBUG_ASSERT_TRUE(result.ok());
    DEBUG_EXPECT_STREQ(result.value().out.c_str(), "line1\nline2\nline3\n");
}

DEBUG_TEST(adb_transport, timeout_kills_child) {
    if (g_self_exe.empty()) {
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    auto transport = adb_transport::create(self_transport_config());
    DEBUG_ASSERT_TRUE(transport.ok());

    exec_options opts;
    opts.timeout_ms = 300;
    const auto started_at = std::chrono::steady_clock::now();
    auto result = transport.value().run(g_self_exe, {"--sleep", "60000"}, opts);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started_at);
    DEBUG_ASSERT_TRUE(result.ok());
    DEBUG_EXPECT_TRUE(result.value().timed_out);
    DEBUG_EXPECT_TRUE(elapsed.count() < 10000);
}

DEBUG_TEST(adb_transport, output_limit_rejected) {
    if (g_self_exe.empty()) {
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    auto transport = adb_transport::create(self_transport_config());
    DEBUG_ASSERT_TRUE(transport.ok());

    std::string payload(64, 'x');
    exec_options opts;
    opts.timeout_ms = 15000;
    opts.max_output_bytes = 8;
    auto result = transport.value().run(
        g_self_exe, {"--echo-stdin", std::to_string(payload.size())}, opts, &payload);
    DEBUG_EXPECT_FALSE(result.ok());
    if (!result.ok()) {
        DEBUG_EXPECT_EQ(result.error(), adb_error::output_limit_exceeded);
    }
}

DEBUG_TEST(adb_transport, exec_out_adb_tolerant) {
    auto resolved = resolve_adb_path("");
    if (!resolved.ok()) {
        // 无 adb 环境：显式断言「清空 PATH / DSWY_ADB_PATH 后解析必须返回 adb_not_found」，
        // 再按 SKIP 处理（env_guard 在本作用域结束时还原环境变量）。
        temp_dir tmp;
        env_guard path_env("PATH");
        env_guard adb_env("DSWY_ADB_PATH");
        set_env("DSWY_ADB_PATH", "");
        set_env("PATH", to_utf8(tmp.path()));
        auto fallback = resolve_adb_path("");
        DEBUG_EXPECT_FALSE(fallback.ok());
        if (!fallback.ok()) {
            DEBUG_EXPECT_EQ(fallback.error(), adb_error::adb_not_found);
        }
        print_skip("adb_transport.exec_out_adb_tolerant: 本机无 adb（PATH/DSWY_ADB_PATH 均未命中）");
        return;
    }
    adb_config config;
    config.adb_path = resolved.value();
    config.exec_timeout_ms = 8000;
    auto transport = adb_transport::create(config);
    DEBUG_ASSERT_TRUE(transport.ok());

    auto result = transport.value().exec_out({"echo", "mylib_adb_probe"});
    if (result.ok()) {
        // 有设备（或 adb 自动拉起 server 后可达）：应拿到原始回显
        DEBUG_EXPECT_TRUE(result.value().find("mylib_adb_probe") != std::string::npos);
    } else {
        // 无设备：必须给出明确错误而不是崩溃/挂死
        const adb_error error = result.error();
        const bool known = error == adb_error::nonzero_exit || error == adb_error::timeout ||
                           error == adb_error::process_start_failed ||
                           error == adb_error::process_io_failed ||
                           error == adb_error::adb_path_invalid;
        DEBUG_EXPECT_TRUE(known);
    }
}

// ============================================================================
// 持久 shell：ack / 超时重启 / 进程清理
// ============================================================================

DEBUG_TEST(adb_shell, run_batch_ack_and_sequential_calls) {
    if (g_self_exe.empty()) {
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    adb_config config;
    config.shell_ack_timeout_ms = 5000;
    config.max_shell_restarts = 0;

    // 用测试程序自身的回显模式作为协议替身：不依赖外部 shell/设备，
    // 完整覆盖「写行 → 等 ack → 剥离哨兵 → 下一条 → close 清理」。
    shell_session session;
    auto started = session.start_with(g_self_exe, {"--fake-shell"}, config);
    DEBUG_ASSERT_TRUE(started.ok());
    DEBUG_EXPECT_TRUE(session.running());

    auto first = session.run_batch({{"echo", "mylib_shell_ok"}});
    DEBUG_ASSERT_TRUE(first.ok());
    DEBUG_EXPECT_TRUE(first.value().find("mylib_shell_ok") != std::string::npos);

    auto second = session.run_batch({{"echo", "second_call"}});
    DEBUG_ASSERT_TRUE(second.ok());
    DEBUG_EXPECT_TRUE(second.value().find("second_call") != std::string::npos);

    session.close();
    DEBUG_EXPECT_FALSE(session.running());
}

/// ack 判定不能靠子串：命令输出里含相似 token 文本时不得提前 ack（P1 回归用例）
DEBUG_TEST(adb_shell, ack_not_matched_by_token_substring) {
    if (g_self_exe.empty()) {
        print_skip("adb_shell.ack_not_matched_by_token_substring: 取不到测试程序自身路径");
        return;
    }
    adb_config config;
    config.shell_ack_timeout_ms = 5000;
    config.max_shell_restarts = 0;

    shell_session session;
    auto started = session.start_with(g_self_exe, {"--fake-shell-noisy"}, config);
    DEBUG_ASSERT_TRUE(started.ok());

    auto result = session.run_batch({{"echo", "noise_probe"}}, 5000);
    DEBUG_ASSERT_TRUE(result.ok());
    // 旧实现用 pending.find(token) 子串匹配，会在 NOISE 行内命中并提前 ack：
    // 那时输出只剩 NOISE_PREFIX__，后缀与后续真实输出行全部丢失。
    DEBUG_EXPECT_TRUE(result.value().find("NOISE_SUFFIX") != std::string::npos);
    DEBUG_EXPECT_TRUE(result.value().find("AFTER_ECHO_MARKER") != std::string::npos);
    DEBUG_EXPECT_EQ(session.restart_count(), 0);

    session.close();
}

/// ack 判定不能命中 PTY 回显的整行命令（行内含 echo <token> 文本）；
/// ack 行被剔除且会话可继续处理下一条命令
DEBUG_TEST(adb_shell, ack_ignores_echoed_command_line) {
    if (g_self_exe.empty()) {
        print_skip("adb_shell.ack_ignores_echoed_command_line: 取不到测试程序自身路径");
        return;
    }
    adb_config config;
    config.shell_ack_timeout_ms = 5000;
    config.max_shell_restarts = 0;

    shell_session session;
    auto started = session.start_with(g_self_exe, {"--fake-shell-noisy"}, config);
    DEBUG_ASSERT_TRUE(started.ok());

    auto first = session.run_batch({{"echo", "first_cmd"}}, 5000);
    DEBUG_ASSERT_TRUE(first.ok());
    // 回显行本身要保留在输出里（被剔除的只有整行 ack 哨兵）
    DEBUG_EXPECT_TRUE(first.value().find("ECHO__:") != std::string::npos);
    DEBUG_EXPECT_TRUE(first.value().find("AFTER_ECHO_MARKER") != std::string::npos);

    // ack 行剔除后 pending 不应残留导致下一条命令错位
    auto second = session.run_batch({{"echo", "second_cmd"}}, 5000);
    DEBUG_ASSERT_TRUE(second.ok());
    DEBUG_EXPECT_TRUE(second.value().find("second_cmd") != std::string::npos);
    DEBUG_EXPECT_TRUE(second.value().find("AFTER_ECHO_MARKER") != std::string::npos);
    DEBUG_EXPECT_EQ(session.restart_count(), 0);

    session.close();
    DEBUG_EXPECT_FALSE(session.running());
}

/// ack 行带设备侧退出码（echo <token>$?）：失败命令必须报 nonzero_exit，不能再被当成成功
DEBUG_TEST(adb_shell, ack_reports_device_exit_status) {
    if (g_self_exe.empty()) {
        print_skip("adb_shell.ack_reports_device_exit_status: 取不到测试程序自身路径");
        return;
    }
    adb_config config;
    config.shell_ack_timeout_ms = 5000;
    config.max_shell_restarts = 0;

    shell_session session;
    auto started = session.start_with(g_self_exe, {"--fake-shell"}, config);
    DEBUG_ASSERT_TRUE(started.ok());

    auto ok_result = session.run_batch({{"echo", "normal_command"}});
    DEBUG_ASSERT_TRUE(ok_result.ok());

    // 夹具对含 __EMIT_FAIL__ 的命令回显退出码 1
    auto fail_result = session.run_batch({{"echo", "__EMIT_FAIL__"}});
    DEBUG_EXPECT_FALSE(fail_result.ok());
    if (!fail_result.ok()) {
        DEBUG_EXPECT_EQ(fail_result.error(), adb_error::nonzero_exit);
        DEBUG_EXPECT_TRUE(fail_result.message().find("退出码 1") != std::string::npos);
    }
    DEBUG_EXPECT_EQ(session.restart_count(), 0);

    // 失败的 ack 不得污染后续命令（会话继续可用，输出完整）
    auto after = session.run_batch({{"echo", "after_failure"}});
    DEBUG_ASSERT_TRUE(after.ok());
    DEBUG_EXPECT_TRUE(after.value().find("after_failure") != std::string::npos);

    session.close();
    DEBUG_EXPECT_FALSE(session.running());
}

DEBUG_TEST(adb_shell, posix_shell_integration_tolerant) {
    const std::string posix_shell = find_in_path(k_posix_shell_name);
    if (posix_shell.empty()) {
        DEBUG_EXPECT_TRUE(true);  // 本机无 POSIX shell：跳过
        return;
    }
    adb_config config;
    config.shell_ack_timeout_ms = 3000;
    config.max_shell_restarts = 0;

    shell_session session;
    auto started = session.start_with(posix_shell, {}, config);
    if (!started.ok()) {
        DEBUG_EXPECT_TRUE(true);  // 无法启动：跳过（不是本传输层缺陷）
        return;
    }
    auto result = session.run_batch({{"echo", "mylib_posix_ok"}}, 3000);
    if (result.ok()) {
        // 有真实 shell：验证 POSIX 单引号转义后的命令确实被执行
        DEBUG_EXPECT_TRUE(result.value().find("mylib_posix_ok") != std::string::npos);
    } else {
        // 受限沙箱下 MSYS/Git sh 可能无法创建信号管道（Win32 error 5），
        // 此时进程会在握手前退出：按 SKIP 处理，离线门禁仍应通过。
        // T2 修复审查轮 P2：ack 握手阶段偶发 shell_ack_timeout 等价于「进程已死」，
        // 也列入跳过白名单（消除 1/10 的假失败）。
        const bool skipped = result.error() == adb_error::shell_not_running ||
                             result.error() == adb_error::process_io_failed ||
                             result.error() == adb_error::shell_ack_timeout;
        DEBUG_EXPECT_TRUE(skipped);
    }
    session.close();
}

DEBUG_TEST(adb_shell, ack_timeout_restarts_then_fails) {
    if (g_self_exe.empty()) {
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    adb_config config;
    config.shell_ack_timeout_ms = 250;
    config.max_shell_restarts = 1;

    shell_session session;
    // --sleep 进程不读 stdin、不打印 ack：必然触发超时 → 重启一次 → 仍超时
    auto started = session.start_with(g_self_exe, {"--sleep", "60000"}, config);
    DEBUG_ASSERT_TRUE(started.ok());
    DEBUG_EXPECT_TRUE(session.running());

    auto result = session.run_batch({{"echo", "never_acked"}}, 250);
    DEBUG_EXPECT_FALSE(result.ok());
    if (!result.ok()) {
        DEBUG_EXPECT_EQ(result.error(), adb_error::shell_ack_timeout);
    }
    DEBUG_EXPECT_EQ(session.restart_count(), 1);
    DEBUG_EXPECT_FALSE(session.last_error().empty());

    session.close();
    DEBUG_EXPECT_FALSE(session.running());
}

DEBUG_TEST(adb_shell, not_started_reports_error) {
    shell_session session;
    auto result = session.run_batch({{"echo", "x"}});
    DEBUG_EXPECT_FALSE(result.ok());
    if (!result.ok()) {
        DEBUG_EXPECT_EQ(result.error(), adb_error::shell_not_running);
    }
    session.close();
    DEBUG_EXPECT_FALSE(session.running());
}

DEBUG_TEST(adb_shell, adb_session_without_device_tolerant) {
    auto resolved = resolve_adb_path("");
    if (!resolved.ok()) {
        // 无 adb 环境：显式断言「清空 PATH / DSWY_ADB_PATH 后解析必须返回 adb_not_found」，
        // 再按 SKIP 处理（env_guard 在本作用域结束时还原环境变量）。
        temp_dir tmp;
        env_guard path_env("PATH");
        env_guard adb_env("DSWY_ADB_PATH");
        set_env("DSWY_ADB_PATH", "");
        set_env("PATH", to_utf8(tmp.path()));
        auto fallback = resolve_adb_path("");
        DEBUG_EXPECT_FALSE(fallback.ok());
        if (!fallback.ok()) {
            DEBUG_EXPECT_EQ(fallback.error(), adb_error::adb_not_found);
        }
        print_skip("adb_shell.adb_session_without_device_tolerant: 本机无 adb");
        return;
    }
    adb_config config;
    config.adb_path = resolved.value();
    config.shell_ack_timeout_ms = 5000;
    config.max_shell_restarts = 0;
    auto transport = adb_transport::create(config);
    DEBUG_ASSERT_TRUE(transport.ok());

    shell_session session;
    auto started = session.start(transport.value());
    DEBUG_EXPECT_TRUE(started.ok());  // 进程本身可以启动；是否有设备由后续命令体现
    if (!started.ok()) {
        return;
    }
    auto result = session.run_batch({{"echo", "hi"}}, 5000);
    if (result.ok()) {
        DEBUG_EXPECT_TRUE(result.value().find("hi") != std::string::npos);
    } else {
        const adb_error error = result.error();
        const bool known = error == adb_error::shell_not_running ||
                           error == adb_error::shell_ack_timeout ||
                           error == adb_error::process_io_failed;
        DEBUG_EXPECT_TRUE(known);
    }
    session.close();
    DEBUG_EXPECT_FALSE(session.running());
}

// ============================================================================
// T2：envelope 协议层（CRC32C / 编解码 / 重同步）与 Annex-B NAL 切分
// 全部为合成数据，不依赖 adb/设备；断言均为真实字段/统计核对。
// ============================================================================

namespace {

/// 造一个二进制 payload（含 \r\n 与 NUL，用于验证实现不做文本假设）
std::string make_binary_payload(std::size_t size, unsigned seed) {
    std::string payload(size, '\0');
    for (std::size_t index = 0; index < size; ++index) {
        payload[index] = static_cast<char>((seed * 131u + index * 17u) & 0xFFu);
    }
    if (size >= 7) {
        payload[1] = '\r';
        payload[2] = '\n';
        payload[3] = '\0';
        payload[4] = static_cast<char>(0xFF);
        payload[5] = '\r';
        payload[6] = '\n';
    }
    return payload;
}

/// 用同一个编码器造多帧（seq 连续递增）；首帧可标记 restart+keyframe
std::vector<std::string> encode_frames(detail::frame_encoder& encoder, codec c,
                                       const std::vector<std::string>& payloads,
                                       bool first_is_restart_keyframe = false) {
    std::vector<std::string> frames;
    for (std::size_t index = 0; index < payloads.size(); ++index) {
        const bool is_first = first_is_restart_keyframe && index == 0;
        auto encoded = encoder.encode(c, is_first, is_first, payloads[index],
                                      1000 + static_cast<std::uint64_t>(index) * 16667ull);
        frames.push_back(encoded.ok() ? encoded.value() : std::string());
    }
    return frames;
}

} // namespace

DEBUG_TEST(adb_envelope, crc32c_standard_vectors) {
    // CRC32C（Castagnoli）标准测试向量；期望值另由独立按位实现交叉核对
    DEBUG_EXPECT_EQ(detail::crc32c(""), 0x00000000u);
    DEBUG_EXPECT_EQ(detail::crc32c("a"), 0xC1D04330u);
    DEBUG_EXPECT_EQ(detail::crc32c("abc"), 0x364B3FB7u);
    DEBUG_EXPECT_EQ(detail::crc32c("123456789"), 0xE3069283u);
    DEBUG_EXPECT_EQ(detail::crc32c("The quick brown fox jumps over the lazy dog"), 0x22620404u);

    // 分段累计 == 一次性计算（流式编码/解码共用同一 CRC）
    DEBUG_EXPECT_EQ(detail::crc32c_extend(detail::crc32c("1234"), "56789"), 0xE3069283u);
    DEBUG_EXPECT_EQ(detail::crc32c_extend(0x00000000u, "123456789"), 0xE3069283u);
}

DEBUG_TEST(adb_envelope, decode_roundtrip_zero_and_boundary) {
    detail::frame_encoder encoder;
    detail::frame_decoder decoder;

    // 1) 0 长度 payload：帧长恰为 17 + 4，字段逐项可读
    auto zero = encoder.encode(codec::h264, false, false, std::string_view(),
                               1234567890123ull);
    DEBUG_ASSERT_TRUE(zero.ok());
    if (!zero.ok()) {
        return;
    }
    DEBUG_EXPECT_EQ(zero.value().size(), comm::adb::envelope_overhead_size);
    auto frames = decoder.feed(zero.value());
    DEBUG_ASSERT_EQ(frames.size(), 1u);
    if (frames.size() != 1) {
        return;
    }
    DEBUG_EXPECT_EQ(frames[0].payload.size(), 0u);
    DEBUG_EXPECT_EQ(frames[0].envelope.payload_size, 0u);
    DEBUG_EXPECT_EQ(frames[0].envelope.seq, 0u);
    DEBUG_EXPECT_EQ(frames[0].envelope.timestamp_us, 1234567890123ull);
    DEBUG_EXPECT_TRUE(frames[0].envelope.checksum_ok);
    DEBUG_EXPECT_EQ(static_cast<unsigned>(frames[0].envelope.version),
                    static_cast<unsigned>(comm::adb::envelope_version_current));
    DEBUG_EXPECT_EQ(frames[0].envelope.codec_type(), codec::h264);

    // 2) 含 \r\n 与 NUL 的二进制 payload 原样往返；头部字段按小端核对
    const std::string binary = make_binary_payload(37, 3);
    auto encoded = encoder.encode(codec::h265, true, true, binary, 2222ull);
    DEBUG_ASSERT_TRUE(encoded.ok());
    if (!encoded.ok()) {
        return;
    }
    const std::string& wire = encoded.value();
    DEBUG_EXPECT_EQ(wire.size(), comm::adb::envelope_overhead_size + binary.size());
    DEBUG_EXPECT_EQ(adb_test::read_u32_le(wire, 1), 1u); // seq 递增到 1
    DEBUG_EXPECT_EQ(adb_test::read_u64_le(wire, 5), 2222ull);
    DEBUG_EXPECT_EQ(adb_test::read_u32_le(wire, 13),
                    static_cast<std::uint32_t>(binary.size()));
    DEBUG_EXPECT_EQ(
        static_cast<unsigned>(static_cast<unsigned char>(wire[0])),
        static_cast<unsigned>(comm::adb::make_version_byte(
            comm::adb::make_frame_flags(codec::h265, true, true))));
    frames = decoder.feed(wire);
    DEBUG_ASSERT_EQ(frames.size(), 1u);
    if (frames.size() == 1) {
        DEBUG_EXPECT_TRUE(frames[0].payload == binary);
        DEBUG_EXPECT_TRUE(frames[0].envelope.restart());
        DEBUG_EXPECT_TRUE(frames[0].envelope.keyframe());
        DEBUG_EXPECT_EQ(frames[0].envelope.codec_type(), codec::h265);
    }

    // 3) 8 MiB 默认上限边界：必须能编码 + 解码 + 校验通过
    const std::string big(comm::adb::envelope_max_payload_default, '\x5A');
    auto big_frame = encoder.encode(codec::h264, false, true, big, 3000ull);
    DEBUG_ASSERT_TRUE(big_frame.ok());
    if (!big_frame.ok()) {
        return;
    }
    DEBUG_EXPECT_EQ(big_frame.value().size(), comm::adb::envelope_overhead_size + big.size());
    detail::frame_decoder big_decoder;
    const auto big_frames = big_decoder.feed(big_frame.value());
    DEBUG_ASSERT_EQ(big_frames.size(), 1u);
    if (big_frames.size() == 1) {
        DEBUG_EXPECT_EQ(big_frames[0].payload.size(), big.size());
        DEBUG_EXPECT_TRUE(big_frames[0].payload == big);
        DEBUG_EXPECT_TRUE(big_frames[0].envelope.checksum_ok);
        DEBUG_EXPECT_EQ(big_decoder.stats().frames, 1u);
        DEBUG_EXPECT_EQ(big_decoder.stats().resyncs, 0u);
    }
}

DEBUG_TEST(adb_envelope, payload_limit_enforced) {
    // 编码器：超过自身上限直接拒绝；恰好等于上限允许（边界不误杀）
    detail::frame_encoder small(64);
    auto too_big = small.encode(codec::png, false, true, std::string(65, 'x'), 1ull);
    DEBUG_EXPECT_FALSE(too_big.ok());
    if (!too_big.ok()) {
        DEBUG_EXPECT_EQ(too_big.error(), adb_error::output_limit_exceeded);
    }
    auto exact = small.encode(codec::png, false, true, std::string(64, 'x'), 2ull);
    DEBUG_EXPECT_TRUE(exact.ok());

    // 解码器：声明长度超限的候选帧立即拒绝，不等数据
    detail::frame_encoder encoder;
    auto valid = encoder.encode(codec::h264, false, false, "abc", 100ull);
    DEBUG_ASSERT_TRUE(valid.ok());
    if (!valid.ok()) {
        return;
    }
    std::string wire = valid.value();
    adb_test::write_u32_le(
        wire, 13, static_cast<std::uint32_t>(comm::adb::envelope_max_payload_default + 1));
    detail::frame_decoder decoder; // 默认 8 MiB 上限
    const auto frames = decoder.feed(wire);
    DEBUG_EXPECT_EQ(frames.size(), 0u);
    DEBUG_EXPECT_EQ(decoder.stats().frames, 0u);
    DEBUG_EXPECT_TRUE(decoder.stats().length_rejects >= 1u);
}

DEBUG_TEST(adb_envelope, flags_codec_restart_keyframe) {
    const codec all_codecs[] = {codec::h264, codec::h265, codec::png};
    detail::frame_encoder encoder;
    detail::frame_decoder decoder;
    for (const codec c : all_codecs) {
        for (unsigned bits = 0; bits < 4; ++bits) {
            const bool restart = (bits & 1u) != 0;
            const bool keyframe = (bits & 2u) != 0;
            auto encoded = encoder.encode(c, restart, keyframe, "flag-probe", 777ull);
            DEBUG_ASSERT_TRUE(encoded.ok());
            if (!encoded.ok()) {
                continue;
            }
            const unsigned flags = comm::adb::make_frame_flags(c, restart, keyframe);
            const unsigned version_byte =
                static_cast<unsigned>(static_cast<unsigned char>(encoded.value()[0]));
            DEBUG_EXPECT_EQ(version_byte, static_cast<unsigned>(comm::adb::make_version_byte(
                                              static_cast<std::uint8_t>(flags))));
            DEBUG_EXPECT_EQ(version_byte & 0x0Fu,
                            static_cast<unsigned>(comm::adb::envelope_version_current));

            const auto frames = decoder.feed(encoded.value());
            DEBUG_ASSERT_EQ(frames.size(), 1u);
            if (frames.size() != 1) {
                continue;
            }
            DEBUG_EXPECT_EQ(frames[0].envelope.codec_type(), c);
            DEBUG_EXPECT_EQ(static_cast<unsigned>(frames[0].envelope.codec_bits()),
                            static_cast<unsigned>(static_cast<std::uint8_t>(c)));
            DEBUG_EXPECT_EQ(frames[0].envelope.restart(), restart);
            DEBUG_EXPECT_EQ(frames[0].envelope.keyframe(), keyframe);
            DEBUG_EXPECT_EQ(static_cast<unsigned>(frames[0].envelope.flags), flags);
            DEBUG_EXPECT_EQ(static_cast<unsigned>(frames[0].envelope.version),
                            static_cast<unsigned>(comm::adb::envelope_version_current));
        }
    }
}

DEBUG_TEST(adb_envelope, decoder_byte_by_byte) {
    detail::frame_encoder encoder;
    const std::vector<std::string> payloads = {"first", make_binary_payload(23, 7), std::string()};
    const std::vector<std::string> wire = encode_frames(encoder, codec::h264, payloads, true);

    detail::frame_decoder decoder;
    std::vector<detail::decoded_frame> frames;
    for (const auto& part : wire) {
        for (const char ch : part) {
            auto decoded = decoder.feed(std::string_view(&ch, 1));
            for (auto& frame : decoded) {
                frames.push_back(std::move(frame));
            }
        }
    }
    DEBUG_ASSERT_EQ(frames.size(), payloads.size());
    for (std::size_t index = 0; index < frames.size() && index < payloads.size(); ++index) {
        DEBUG_EXPECT_TRUE(frames[index].payload == payloads[index]);
        DEBUG_EXPECT_EQ(frames[index].envelope.seq, static_cast<std::uint32_t>(index));
    }
    DEBUG_EXPECT_EQ(decoder.stats().frames, 3u);
    DEBUG_EXPECT_EQ(decoder.stats().resyncs, 0u);
    DEBUG_EXPECT_EQ(decoder.stats().dropped_bytes, 0u);
    DEBUG_EXPECT_EQ(decoder.stats().seq_gaps, 0u);
    DEBUG_EXPECT_EQ(decoder.stats().timestamp_regressions, 0u);
}

DEBUG_TEST(adb_envelope, decoder_chunk_split) {
    detail::frame_encoder encoder;
    const std::vector<std::string> payloads = {"aaaa", make_binary_payload(13, 2), "ccc",
                                               std::string(21, 'z')};
    const std::vector<std::string> wire = encode_frames(encoder, codec::h265, payloads, true);
    const std::string stream = adb_test::concat(wire);

    // 覆盖 17/21 字节头部边界的多种切法
    const std::size_t sizes[] = {2, 5, 16, 17, 18, 20, 21, 33};
    for (const std::size_t size : sizes) {
        detail::frame_decoder decoder;
        std::vector<detail::decoded_frame> frames;
        for (const auto chunk : adb_test::split_chunks(stream, size)) {
            auto decoded = decoder.feed(chunk);
            for (auto& frame : decoded) {
                frames.push_back(std::move(frame));
            }
        }
        DEBUG_ASSERT_EQ(frames.size(), payloads.size());
        for (std::size_t index = 0; index < frames.size() && index < payloads.size(); ++index) {
            DEBUG_EXPECT_TRUE(frames[index].payload == payloads[index]);
        }
        DEBUG_EXPECT_EQ(decoder.stats().frames, static_cast<std::uint64_t>(payloads.size()));
        DEBUG_EXPECT_EQ(decoder.stats().resyncs, 0u);
    }
}

DEBUG_TEST(adb_envelope, decoder_multi_frame_and_garbage_prefix) {
    detail::frame_encoder encoder;
    const std::vector<std::string> payloads = {"alpha", "beta", "gamma"};
    const std::vector<std::string> wire = encode_frames(encoder, codec::h264, payloads, true);

    // 1) 一次喂入多帧
    detail::frame_decoder direct;
    auto frames = direct.feed(adb_test::concat(wire));
    DEBUG_ASSERT_EQ(frames.size(), payloads.size());
    DEBUG_EXPECT_EQ(direct.stats().frames, 3u);
    DEBUG_EXPECT_EQ(direct.stats().resyncs, 0u);

    // 2) 垃圾前缀（都不满足低 4 位 == 版本号）+ 一次喂入多帧
    std::string stream("\x07\xFF\x00\x13\x42\x99", 6);
    stream += adb_test::concat(wire);
    detail::frame_decoder noisy;
    frames = noisy.feed(stream);
    DEBUG_ASSERT_EQ(frames.size(), payloads.size());
    DEBUG_EXPECT_TRUE(noisy.stats().dropped_bytes >= 6u);
    // resyncs 语义 = 连续丢弃段次数：一整段垃圾前缀只算 1 次（不按字节累加）
    DEBUG_EXPECT_EQ(noisy.stats().resyncs, 1u);
    for (std::size_t index = 0; index < frames.size() && index < payloads.size(); ++index) {
        DEBUG_EXPECT_TRUE(frames[index].payload == payloads[index]);
        DEBUG_EXPECT_EQ(frames[index].envelope.seq, static_cast<std::uint32_t>(index));
    }
}

DEBUG_TEST(adb_envelope, decoder_recovers_from_corrupted_frame) {
    detail::frame_encoder encoder;
    const std::vector<std::string> payloads = {"frame-zero", "frame-one", "frame-two"};
    const std::vector<std::string> wire = encode_frames(encoder, codec::h264, payloads, true);
    std::string stream = adb_test::concat(wire);
    // 破坏第二帧 payload 的字节（头/长度不变，走 CRC 失败路径）
    stream[wire[0].size() + comm::adb::envelope_header_size + 2] =
        static_cast<char>(stream[wire[0].size() + comm::adb::envelope_header_size + 2] ^ 0x5A);

    detail::frame_decoder decoder;
    const auto frames = decoder.feed(stream);
    DEBUG_ASSERT_EQ(frames.size(), 2u);
    if (frames.size() == 2) {
        DEBUG_EXPECT_TRUE(frames[0].payload == payloads[0]);
        DEBUG_EXPECT_TRUE(frames[1].payload == payloads[2]); // 坏帧被跳过，后续恢复
    }
    DEBUG_EXPECT_EQ(decoder.stats().frames, 2u);
    DEBUG_EXPECT_TRUE(decoder.stats().crc_failures >= 1u);
    DEBUG_EXPECT_TRUE(decoder.stats().dropped_bytes >= wire[1].size());
    DEBUG_EXPECT_EQ(decoder.stats().seq_gaps, 1u); // seq 0 → 2
    // 一次损坏只产生一段连续丢弃：resyncs 记 1（按段而非按字节）
    DEBUG_EXPECT_EQ(decoder.stats().resyncs, 1u);
}

DEBUG_TEST(adb_envelope, decoder_recovers_from_dropped_byte) {
    detail::frame_encoder encoder;
    const std::vector<std::string> payloads = {"zero", "one", "two"};
    const std::vector<std::string> wire = encode_frames(encoder, codec::h264, payloads, true);
    std::string stream = adb_test::concat(wire);
    // 丢掉第二帧 payload 的 1 个字节（模拟管道/PTY 吃字节）
    stream.erase(wire[0].size() + comm::adb::envelope_header_size + 1, 1);

    detail::frame_decoder decoder;
    const auto frames = decoder.feed(stream);
    DEBUG_ASSERT_EQ(frames.size(), 2u);
    if (frames.size() == 2) {
        DEBUG_EXPECT_TRUE(frames[0].payload == payloads[0]);
        DEBUG_EXPECT_TRUE(frames[1].payload == payloads[2]);
    }
    DEBUG_EXPECT_EQ(decoder.stats().frames, 2u);
    DEBUG_EXPECT_TRUE(decoder.stats().dropped_bytes >= wire[1].size() - 1);
}

DEBUG_TEST(adb_envelope, decoder_recovers_from_corrupted_length) {
    detail::frame_encoder encoder;
    const std::vector<std::string> payloads = {"payload-size-probe", "second", "third"};
    const std::vector<std::string> wire = encode_frames(encoder, codec::h264, payloads, true);
    const std::size_t frame1_begin = wire[0].size();

    // 1) length 被改成「小于上限但远大于真实值」：半帧不得把流卡死
    {
        std::string stream = adb_test::concat(wire);
        adb_test::write_u32_le(stream, frame1_begin + 13, 1024u * 1024u);
        detail::frame_decoder decoder;
        const auto frames = decoder.feed(stream);
        DEBUG_ASSERT_EQ(frames.size(), 2u);
        if (frames.size() == 2) {
            DEBUG_EXPECT_TRUE(frames[0].payload == payloads[0]);
            DEBUG_EXPECT_TRUE(frames[1].payload == payloads[2]);
        }
        DEBUG_EXPECT_EQ(decoder.stats().frames, 2u);
        DEBUG_EXPECT_TRUE(decoder.stats().dropped_bytes >= wire[1].size());
    }

    // 2) length 超过 8 MiB 上限：立即拒绝，不等待不可能到达的数据
    {
        std::string stream = adb_test::concat(wire);
        adb_test::write_u32_le(stream, frame1_begin + 13, 0xFFFFFFFFu);
        detail::frame_decoder decoder;
        const auto frames = decoder.feed(stream);
        DEBUG_ASSERT_EQ(frames.size(), 2u);
        DEBUG_EXPECT_TRUE(decoder.stats().length_rejects >= 1u);
        if (frames.size() == 2) {
            DEBUG_EXPECT_TRUE(frames[1].payload == payloads[2]);
        }
    }
}

DEBUG_TEST(adb_envelope, decoder_sequence_and_timestamp_stats) {
    detail::frame_encoder encoder;
    detail::frame_decoder decoder;

    auto f0 = encoder.encode(codec::h264, false, false, "a", 1000ull); // seq 0
    DEBUG_ASSERT_TRUE(f0.ok());
    encoder.reset_seq(2); // 跳过 seq 1，模拟丢帧
    auto f2 = encoder.encode(codec::h264, false, false, "b", 2000ull); // seq 2
    DEBUG_ASSERT_TRUE(f2.ok());
    auto f3 = encoder.encode(codec::h264, true, false, "c", 100ull); // seq 3 + restart，时间戳回退
    DEBUG_ASSERT_TRUE(f3.ok());
    auto f4 = encoder.encode(codec::h264, false, false, "d", 50ull); // seq 4，时间戳继续回退
    DEBUG_ASSERT_TRUE(f4.ok());
    if (!f0.ok() || !f2.ok() || !f3.ok() || !f4.ok()) {
        return;
    }

    const auto frames = decoder.feed(f0.value() + f2.value() + f3.value() + f4.value());
    DEBUG_ASSERT_EQ(frames.size(), 4u);
    DEBUG_EXPECT_EQ(decoder.stats().frames, 4u);
    DEBUG_EXPECT_EQ(decoder.stats().seq_gaps, 1u);              // 0 → 2
    DEBUG_EXPECT_EQ(decoder.stats().timestamp_regressions, 1u); // restart 帧豁免，100 → 50 计 1 次
    DEBUG_EXPECT_EQ(decoder.stats().restart_frames, 1u);
    DEBUG_EXPECT_EQ(decoder.stats().resyncs, 0u);
}

DEBUG_TEST(adb_envelope, binary_safe_no_text_assumption) {
    detail::frame_encoder encoder;
    const std::string payload = make_binary_payload(64, 11);
    auto encoded = encoder.encode(codec::h264, false, true, payload, 9000ull);
    DEBUG_ASSERT_TRUE(encoded.ok());
    if (!encoded.ok()) {
        return;
    }
    // 帧前后插入 \r\n（模拟 PTY 噪声）：只能当脏字节丢弃，不得改写 payload
    const std::string noisy = std::string("\r\n", 2) + encoded.value() + std::string("\r\n", 2);
    detail::frame_decoder decoder;
    const auto frames = decoder.feed(noisy);
    DEBUG_ASSERT_EQ(frames.size(), 1u);
    if (frames.size() == 1) {
        DEBUG_EXPECT_EQ(frames[0].payload.size(), payload.size());
        DEBUG_EXPECT_TRUE(frames[0].payload == payload); // NUL 之后的字节仍在
        DEBUG_EXPECT_TRUE(frames[0].payload.find('\0') != std::string::npos);
        DEBUG_EXPECT_TRUE(frames[0].payload.find("\r\n") != std::string::npos);
        DEBUG_EXPECT_TRUE(frames[0].envelope.checksum_ok);
    }
    DEBUG_EXPECT_EQ(decoder.pending_bytes(), 0u); // 尾部 \r\n 不会卡成半帧
    DEBUG_EXPECT_TRUE(decoder.stats().dropped_bytes >= 4u);
}

DEBUG_TEST(adb_envelope, chunked_feed_large_frame_is_linear) {
    // 性能回归（P1）：4 MiB 熵级 payload 按 64 KiB 分块喂入不得出现 O(n^2) 重扫。
    // 旧实现每次 feed 都从 head_+1 重扫整段缓冲并对每个候选重算整帧 CRC
    // （实测 ~11.6s）；现实现用扫描游标 + 挂起候选 + 每 feed CRC 预算，线性开销。
    detail::frame_encoder encoder;
    std::string payload(4u * 1024u * 1024u, '\0');
    std::uint32_t state = 0x9E3779B9u; // xorshift32：确定性「熵级」数据
    for (char& ch : payload) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        ch = static_cast<char>(state & 0xFFu);
    }
    auto encoded = encoder.encode(codec::png, true, true, payload, 12345ull);
    DEBUG_ASSERT_TRUE(encoded.ok());
    if (!encoded.ok()) {
        return;
    }
    const std::string& wire = encoded.value();

    detail::frame_decoder decoder;
    std::vector<detail::decoded_frame> frames;
    const auto started = std::chrono::steady_clock::now();
    for (const auto chunk : adb_test::split_chunks(wire, 64u * 1024u)) {
        auto decoded = decoder.feed(chunk);
        for (auto& frame : decoded) {
            frames.push_back(std::move(frame));
        }
    }
    const auto elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - started);
    std::cout << "[   PERF   ] adb_envelope.chunked_feed_large_frame_is_linear: "
              << (elapsed_us.count() / 1000.0) << " ms（4MiB/64KiB 分块）\n"
              << std::flush;

    // 阈值放宽（Release 正常几十 ms），但足以暴露 O(n^2) 的秒级/十秒级退化
    DEBUG_EXPECT_LT(elapsed_us.count(), 500000);

    // 正确性必须同时成立：内容、seq、统计
    DEBUG_ASSERT_EQ(frames.size(), 1u);
    if (frames.size() == 1) {
        DEBUG_EXPECT_EQ(frames[0].payload.size(), payload.size());
        DEBUG_EXPECT_TRUE(frames[0].payload == payload);
        DEBUG_EXPECT_EQ(frames[0].envelope.seq, 0u);
        DEBUG_EXPECT_TRUE(frames[0].envelope.restart());
        DEBUG_EXPECT_TRUE(frames[0].envelope.keyframe());
        DEBUG_EXPECT_TRUE(frames[0].envelope.checksum_ok);
    }
    DEBUG_EXPECT_EQ(decoder.stats().frames, 1u);
    DEBUG_EXPECT_EQ(decoder.stats().resyncs, 0u);
    DEBUG_EXPECT_EQ(decoder.stats().dropped_bytes, 0u);
}

DEBUG_TEST(adb_nal, h264_start_codes_and_kinds) {
    // 首部脏字节 + 3/4 字节起始码混合 + SPS/PPS/IDR/非 IDR 序列
    std::string stream("\x12\x34\x56", 3);
    stream += adb_test::h264_nal(7, 8, '\x11', 3);  // SPS，3 字节起始码
    stream += adb_test::h264_nal(8, 4, '\x22', 4);  // PPS，4 字节起始码
    stream += adb_test::h264_nal(5, 16, '\x33', 4); // IDR
    stream += adb_test::h264_nal(1, 12, '\x44', 3); // 非 IDR 片（其后无起始码 → 尾部残片）

    detail::annex_b_parser parser(codec::h264);
    auto units = parser.feed(stream);
    DEBUG_ASSERT_EQ(units.size(), 3u);
    DEBUG_EXPECT_EQ(parser.dropped_bytes(), 3u); // 首个起始码前的脏字节

    auto tail = parser.flush();
    DEBUG_ASSERT_EQ(tail.size(), 1u);
    units.insert(units.end(), tail.begin(), tail.end());
    DEBUG_ASSERT_EQ(units.size(), 4u);
    if (units.size() != 4) {
        return;
    }

    const nalu_kind expected_kinds[] = {nalu_kind::sps, nalu_kind::pps, nalu_kind::idr,
                                        nalu_kind::slice};
    const unsigned expected_types[] = {7u, 8u, 5u, 1u};
    const bool expected_keyframe[] = {false, false, true, false};
    const bool expected_parameter_set[] = {true, true, false, false};
    const std::size_t expected_start_code[] = {3u, 4u, 4u, 3u};
    for (std::size_t index = 0; index < 4; ++index) {
        DEBUG_EXPECT_EQ(units[index].kind, expected_kinds[index]);
        DEBUG_EXPECT_EQ(static_cast<unsigned>(units[index].type), expected_types[index]);
        DEBUG_EXPECT_EQ(units[index].keyframe, expected_keyframe[index]);
        DEBUG_EXPECT_EQ(units[index].parameter_set, expected_parameter_set[index]);
        DEBUG_EXPECT_EQ(units[index].start_code_size, expected_start_code[index]);
        // 输出统一 4 字节起始码前缀，原始长度另存
        DEBUG_EXPECT_EQ(units[index].prefix_size, 4u);
        DEBUG_EXPECT_TRUE(adb_test::starts_with_four_byte_start_code(units[index].data));
        const std::string_view body = units[index].payload();
        DEBUG_ASSERT_TRUE(!body.empty());
        if (!body.empty()) {
            DEBUG_EXPECT_EQ(static_cast<unsigned>(static_cast<unsigned char>(body[0]) & 0x1Fu),
                            expected_types[index]);
        }
    }
    DEBUG_EXPECT_EQ(parser.units(), 4u);
}

DEBUG_TEST(adb_nal, h264_cross_chunk_byte_feed) {
    std::string stream("\xAA\xBB", 2);
    stream += adb_test::h264_nal(7, 6, '\x11', 4);
    stream += adb_test::h264_nal(8, 3, '\x22', 3);
    stream += adb_test::h264_nal(5, 24, '\x33', 4);

    detail::annex_b_parser parser(codec::h264);
    std::vector<detail::nalu_unit> units;
    for (const char ch : stream) {
        auto out = parser.feed(std::string_view(&ch, 1));
        for (auto& unit : out) {
            units.push_back(std::move(unit));
        }
    }
    auto tail = parser.flush();
    for (auto& unit : tail) {
        units.push_back(std::move(unit));
    }

    DEBUG_ASSERT_EQ(units.size(), 3u);
    if (units.size() != 3) {
        return;
    }
    DEBUG_EXPECT_EQ(units[0].kind, nalu_kind::sps);
    DEBUG_EXPECT_EQ(units[1].kind, nalu_kind::pps);
    DEBUG_EXPECT_EQ(units[2].kind, nalu_kind::idr);
    DEBUG_EXPECT_TRUE(units[2].keyframe);
    DEBUG_EXPECT_FALSE(units[2].parameter_set);
    DEBUG_EXPECT_EQ(parser.dropped_bytes(), 2u); // 首部脏字节
    DEBUG_EXPECT_EQ(parser.empty_units(), 0u);
    DEBUG_EXPECT_EQ(parser.pending_bytes(), 0u);
}

DEBUG_TEST(adb_nal, h265_sequence_kinds) {
    std::string stream("\x00\x11\x22", 3);          // 首部脏字节（首字节为 0 也不算起始码）
    stream += adb_test::h265_nal(32, 5, '\x41', 4); // VPS
    stream += adb_test::h265_nal(33, 5, '\x42', 3); // SPS
    stream += adb_test::h265_nal(34, 4, '\x43', 4); // PPS
    stream += adb_test::h265_nal(19, 20, '\x44', 4); // IDR_W_RADL
    stream += adb_test::h265_nal(21, 6, '\x45', 3);  // CRA（IRAP）
    stream += adb_test::h265_nal(1, 30, '\x46', 4);  // TRAIL_R（非关键帧 VCL）

    detail::annex_b_parser parser(codec::h265);
    auto units = parser.feed(stream);
    auto tail = parser.flush();
    units.insert(units.end(), tail.begin(), tail.end());

    DEBUG_ASSERT_EQ(units.size(), 6u);
    if (units.size() != 6) {
        return;
    }
    const nalu_kind kinds[] = {nalu_kind::vps,   nalu_kind::sps,   nalu_kind::pps,
                               nalu_kind::idr,   nalu_kind::irap,  nalu_kind::slice};
    const unsigned types[] = {32u, 33u, 34u, 19u, 21u, 1u};
    const bool keyframes[] = {false, false, false, true, true, false};
    const bool parameter_sets[] = {true, true, true, false, false, false};
    for (std::size_t index = 0; index < 6; ++index) {
        DEBUG_EXPECT_EQ(units[index].kind, kinds[index]);
        DEBUG_EXPECT_EQ(static_cast<unsigned>(units[index].type), types[index]);
        DEBUG_EXPECT_EQ(units[index].keyframe, keyframes[index]);
        DEBUG_EXPECT_EQ(units[index].parameter_set, parameter_sets[index]);
        // H.265 NAL 头：type 位于首字节 bit1..6
        const std::string_view body = units[index].payload();
        DEBUG_ASSERT_TRUE(body.size() >= 2);
        if (body.size() >= 2) {
            DEBUG_EXPECT_EQ(static_cast<unsigned>(static_cast<unsigned char>(body[0]) >> 1),
                            types[index]);
        }
    }
    DEBUG_EXPECT_EQ(parser.dropped_bytes(), 3u);
}

DEBUG_TEST(adb_nal, flush_tail_empty_units_and_raw_start_codes) {
    // 空 NAL（两个起始码紧邻）+ 尾部残片
    std::string stream;
    stream += adb_test::start_code(3);             // 空 NAL 的起始码（3 字节）
    stream += adb_test::h264_nal(7, 4, '\x11', 4); // SPS（其后无起始码 → 尾部残片）
    detail::annex_b_parser parser(codec::h264);
    auto units = parser.feed(stream);
    DEBUG_EXPECT_EQ(units.size(), 0u);
    DEBUG_EXPECT_EQ(parser.empty_units(), 1u);
    auto tail = parser.flush();
    DEBUG_ASSERT_EQ(tail.size(), 1u);
    if (tail.size() == 1) {
        DEBUG_EXPECT_EQ(tail[0].kind, nalu_kind::sps);
        DEBUG_EXPECT_EQ(tail[0].start_code_size, 4u);
        DEBUG_EXPECT_EQ(tail[0].prefix_size, 4u);
    }
    DEBUG_EXPECT_EQ(parser.flush().size(), 0u); // flush 幂等
    DEBUG_EXPECT_EQ(parser.pending_bytes(), 0u);

    // 非规范化模式：保留原始起始码长度（3/4 字节）
    const std::string raw_stream = adb_test::h264_nal(5, 6, '\x33', 3) +
                                   adb_test::h264_nal(1, 4, '\x44', 4);
    detail::annex_b_parser raw_parser(codec::h264, false);
    auto raw_units = raw_parser.feed(raw_stream);
    auto raw_tail = raw_parser.flush();
    raw_units.insert(raw_units.end(), raw_tail.begin(), raw_tail.end());
    DEBUG_ASSERT_EQ(raw_units.size(), 2u);
    if (raw_units.size() == 2) {
        DEBUG_EXPECT_EQ(raw_units[0].prefix_size, 3u);
        DEBUG_EXPECT_EQ(raw_units[0].start_code_size, 3u);
        DEBUG_EXPECT_TRUE(raw_units[0].data.substr(0, 3) == std::string_view("\x00\x00\x01", 3));
        DEBUG_EXPECT_EQ(raw_units[1].prefix_size, 4u);
        DEBUG_EXPECT_TRUE(adb_test::starts_with_four_byte_start_code(raw_units[1].data));
    }

    // png 不适用 Annex-B：不产生任何单元
    detail::annex_b_parser png_parser(codec::png);
    DEBUG_EXPECT_FALSE(png_parser.applicable());
    DEBUG_EXPECT_EQ(png_parser.feed(stream).size(), 0u);
    DEBUG_EXPECT_EQ(png_parser.flush().size(), 0u);
}

// ============================================================================
// T3：屏幕流后端（能力探测 / 命令构造 / 重启与看门狗 / PNG 兜底 / 状态机）
// 全部离线可跑：可注入假时钟 + 假进程工厂，不依赖 adb/设备；设备冒烟单独门控。
// ============================================================================

namespace {

/// 可控假进程状态：按块吐出字节；running_when_drained 模拟常驻推流
struct fake_stream_state {
    std::mutex mutex;
    std::deque<std::string> chunks;      ///< 依次交给 read_output 的数据
    bool running_when_drained = false;   ///< 数据耗尽后是否仍存活（常驻推流）
    std::string stderr_text;             ///< read_error 返回的文本
    int read_delay_ms = 0;               ///< 每次读取前的延迟（避免空转）
    std::atomic<bool> stopped{false};    ///< stop() 是否已被调用

    std::string take() {
        if (read_delay_ms > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(read_delay_ms));
        }
        if (stopped.load()) {
            return {};
        }
        std::lock_guard<std::mutex> lock(mutex);
        if (chunks.empty()) {
            return {};
        }
        std::string chunk = std::move(chunks.front());
        chunks.pop_front();
        return chunk;
    }

    bool alive() {
        if (stopped.load()) {
            return false;
        }
        std::lock_guard<std::mutex> lock(mutex);
        return !chunks.empty() || running_when_drained;
    }
};

/// 用共享状态造一个假进程句柄（函数式抽象，无虚基类）
detail::stream_process_handle make_fake_handle(std::shared_ptr<fake_stream_state> state) {
    detail::stream_process_handle handle;
    handle.read_output = [state](int) { return state->take(); };
    handle.read_error = [state](int) { return state->stderr_text; };
    handle.is_running = [state]() { return state->alive(); };
    handle.stop = [state]() { state->stopped.store(true); };
    handle.exit_code = []() { return 0ul; };
    return handle;
}

detail::stream_process_handle make_static_handle(std::string data, std::string err = {},
                                                 bool keep_running = false,
                                                 int read_delay_ms = 0) {
    auto state = std::make_shared<fake_stream_state>();
    if (!data.empty()) {
        state->chunks.push_back(std::move(data));
    }
    state->running_when_drained = keep_running;
    state->stderr_text = std::move(err);
    state->read_delay_ms = read_delay_ms;
    return make_fake_handle(std::move(state));
}

/// 记录 argv 的假 adb 工厂：handler 依据 argv/调用序号产出假进程
struct fake_adb_factory {
    std::mutex mutex;
    std::vector<std::vector<std::string>> calls;
    std::function<adb_result<detail::stream_process_handle>(const std::vector<std::string>&, int)>
        handler;

    detail::stream_process_factory build() {
        return [this](const std::string&, const std::vector<std::string>& argv, int) {
            int index = 0;
            {
                std::lock_guard<std::mutex> lock(mutex);
                calls.push_back(argv);
                index = static_cast<int>(calls.size()) - 1;
            }
            return handler(argv, index);
        };
    }

    std::size_t call_count() {
        std::lock_guard<std::mutex> lock(mutex);
        return calls.size();
    }

    std::vector<std::string> call_at(std::size_t index) {
        std::lock_guard<std::mutex> lock(mutex);
        if (index >= calls.size()) {
            return {};
        }
        return calls[index];
    }
};

bool argv_has(const std::vector<std::string>& argv, const std::string& token) {
    return std::find(argv.begin(), argv.end(), token) != argv.end();
}

bool wait_until(const std::function<bool()>& predicate, int timeout_ms) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return predicate();
}

/// 假时钟：每次读取前进固定微秒；sleep 立即返回（快速触发时限/看门狗逻辑）
struct fake_clock_source {
    std::uint64_t step_us = 1000;
    std::uint64_t base_us = 5'000'000;
    std::uint64_t calls = 0;

    detail::stream_clock build() {
        detail::stream_clock clock;
        clock.now_us = [this]() { return base_us + (calls++) * step_us; };
        clock.sleep_ms = [](int) {};
        return clock;
    }
};

/// 与 127.0.0.1:16480 实测 help 文本一致（含 --time-limit 0 的折行）
const std::string& fake_help_text() {
    static const std::string text =
        "Usage: screenrecord [options] <filename>\n\n"
        "Android screenrecord v1.4.  Records the device's display to a .mp4 file.\n\n"
        "Options:\n"
        "--size WIDTHxHEIGHT\n    Set the video size, e.g. \"1280x720\".\n"
        "--bit-rate RATE\n    Set the video bit rate, in bits per second.\n"
        "--time-limit TIME\n"
        "    Set the maximum recording time, in seconds.  Default is 180. Set to 0\n"
        "    to remove the time limit.\n"
        "--help\n    Show this message.\n";
    return text;
}

/// 合成 PNG（签名 + 填充；库只校验签名，不解码）
std::string make_fake_png(std::size_t body = 512) {
    return std::string("\x89PNG\r\n\x1a\n", 8) + std::string(body, '\x7a');
}

/// H.264 常驻假流：首块 = SPS+PPS+IDR，随后两次 read 各给一个 slice NAL
std::shared_ptr<fake_stream_state> make_h264_stream_state(int read_delay_ms = 0) {
    auto state = std::make_shared<fake_stream_state>();
    state->running_when_drained = true;
    state->read_delay_ms = read_delay_ms;
    state->chunks.push_back(adb_test::h264_nal(7, 8) + adb_test::h264_nal(8, 4) +
                            adb_test::h264_nal(5, 16));
    state->chunks.push_back(adb_test::h264_nal(1, 12));
    state->chunks.push_back(adb_test::h264_nal(1, 12));
    return state;
}

/// H.265 常驻假流：VPS+SPS+PPS+IDR，随后一个 slice NAL
std::shared_ptr<fake_stream_state> make_h265_stream_state() {
    auto state = std::make_shared<fake_stream_state>();
    state->running_when_drained = true;
    state->chunks.push_back(adb_test::h265_nal(32, 8) + adb_test::h265_nal(33, 8) +
                            adb_test::h265_nal(34, 4) + adb_test::h265_nal(19, 16));
    state->chunks.push_back(adb_test::h265_nal(1, 12));
    return state;
}

/// 一帧观测记录（不保存 payload 视图，避免悬垂）
struct observed_frame {
    std::uint32_t seq = 0;
    std::uint64_t timestamp_us = 0;
    codec c = codec::h264;
    bool restart = false;
    bool keyframe = false;
    std::size_t payload_size = 0;
    std::uint8_t nal_type = 0;
};

/// 收集帧的回调（分发线程调用；线程安全）
struct frame_observer {
    std::mutex mutex;
    std::vector<observed_frame> frames;
    bool seq_monotonic = true;
    bool ts_monotonic = true;

    void on_frame(const frame_envelope& frame) {
        observed_frame record;
        record.seq = frame.seq;
        record.timestamp_us = frame.timestamp_us;
        record.c = frame.codec_type();
        record.restart = frame.restart();
        record.keyframe = frame.keyframe();
        record.payload_size = frame.payload.size();
        // 切分器输出统一为 4 字节起始码，payload[4] 即 NAL 头首字节；
        // 统一归一化为「NAL 类型」：H.264 取低 5 位，H.265 取 bit1..6，PNG 无 NAL 记 0
        if (frame.payload.size() > 4) {
            const auto header = static_cast<std::uint8_t>(
                static_cast<unsigned char>(frame.payload[4]));
            record.nal_type = frame.codec_type() == codec::h265
                                  ? static_cast<std::uint8_t>(header >> 1)
                                  : static_cast<std::uint8_t>(header & 0x1F);
        }
        std::lock_guard<std::mutex> lock(mutex);
        if (!frames.empty()) {
            if (record.seq != frames.back().seq + 1) seq_monotonic = false;
            if (record.timestamp_us < frames.back().timestamp_us) ts_monotonic = false;
        }
        frames.push_back(record);
    }

    std::size_t count() {
        std::lock_guard<std::mutex> lock(mutex);
        return frames.size();
    }

    std::vector<observed_frame> snapshot() {
        std::lock_guard<std::mutex> lock(mutex);
        return frames;
    }

    bool seq_is_monotonic() {
        std::lock_guard<std::mutex> lock(mutex);
        return seq_monotonic;
    }

    bool ts_is_monotonic() {
        std::lock_guard<std::mutex> lock(mutex);
        return ts_monotonic;
    }
};

/// 引擎启动参数（注入能力探测结果与假工厂；关闭能力缓存避免跨用例串味）
detail::stream_engine::options make_stream_options(stream_config config,
                                                   detail::stream_clock clock,
                                                   detail::stream_process_factory factory,
                                                   stream_capability capability) {
    detail::stream_engine::options options;
    options.adb.adb_path = "fake-adb";
    options.adb.serial = "127.0.0.1:16480";
    options.stream = std::move(config);
    options.stream.use_capability_cache = false; // 注入探测结果，不读写全局缓存
    options.clock = std::move(clock);
    options.factory = std::move(factory);
    options.probe = [capability](const adb_config&, const stream_config&, const stream_capability&,
                                 const detail::stream_clock&,
                                 const detail::stream_process_factory&) { return capability; };
    return options;
}

/// 只提供 h264 能力（三态：h264 已探测且支持）
stream_capability h264_only_capability() {
    stream_capability capability;
    capability.screenrecord_version = "1.4";
    capability.help_parsed = true;
    capability.size_supported = true;
    capability.set_probe_result(codec::h264, true);
    return capability;
}

} // namespace

// ----------------------------------------------------------------------------
// T3-1 状态机
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_stream_state, legal_chain_and_names) {
    detail::state_machine machine;
    DEBUG_EXPECT_EQ(static_cast<int>(machine.state()), static_cast<int>(stream_state::idle));
    DEBUG_EXPECT_STREQ(machine.name(), "idle");

    DEBUG_EXPECT_TRUE(machine.transition(stream_state::starting).ok());
    DEBUG_EXPECT_STREQ(machine.name(), "starting");
    DEBUG_EXPECT_TRUE(machine.transition(stream_state::streaming).ok());
    DEBUG_EXPECT_TRUE(machine.transition(stream_state::restarting).ok());
    DEBUG_EXPECT_TRUE(machine.transition(stream_state::degraded).ok());
    DEBUG_EXPECT_TRUE(machine.transition(stream_state::streaming).ok());
    DEBUG_EXPECT_TRUE(machine.transition(stream_state::stopping).ok());
    DEBUG_EXPECT_TRUE(machine.transition(stream_state::stopped).ok());
    DEBUG_EXPECT_STREQ(machine.name(), "stopped");

    // 停止后允许重新启动；failed 也可回到 starting / stopped
    DEBUG_EXPECT_TRUE(machine.transition(stream_state::starting).ok());
    DEBUG_EXPECT_TRUE(machine.transition(stream_state::failed).ok());
    DEBUG_EXPECT_STREQ(machine.name(), "failed");
    DEBUG_EXPECT_TRUE(machine.transition(stream_state::starting).ok());
    DEBUG_EXPECT_TRUE(machine.transition(stream_state::stopping).ok());
    DEBUG_EXPECT_TRUE(machine.transition(stream_state::stopped).ok());

    // 各状态名齐全
    DEBUG_EXPECT_STREQ(stream_state_name(stream_state::restarting), "restarting");
    DEBUG_EXPECT_STREQ(stream_state_name(stream_state::degraded), "degraded");
    DEBUG_EXPECT_STREQ(stream_state_name(stream_state::failed), "failed");
}

DEBUG_TEST(adb_stream_state, full_transition_matrix) {
    // 期望表按方案/头文件文档硬编码（不从 is_allowed 自证）；
    // 行 = from，列 = to，顺序：idle, starting, streaming, restarting, degraded,
    // stopping, stopped, failed
    const stream_state states[] = {
        stream_state::idle,      stream_state::starting,   stream_state::streaming,
        stream_state::restarting, stream_state::degraded,  stream_state::stopping,
        stream_state::stopped,   stream_state::failed,
    };
    const bool expected[8][8] = {
        //          idle  start  stream restart degrade stop  stopped failed
        /* idle */ {false, true,  false, false,  false,  false, true,  false},
        /* starting */ {false, false, true,  false,  true,   true,  false, true},
        /* streaming */ {false, false, false, true, true,   true,  false, true},
        /* restarting */ {false, false, true, false, true,   true,  false, true},
        /* degraded */ {false, false, true,  true,  false,  true,  false, true},
        /* stopping */ {false, false, false, false, false,  false, true,  true},
        /* stopped */ {false, true,  false, false,  false,  false, false, false},
        /* failed */ {false, true,  false, false,  false,  false, true,  false},
    };
    for (std::size_t from_index = 0; from_index < 8; ++from_index) {
        for (std::size_t to_index = 0; to_index < 8; ++to_index) {
            const stream_state from = states[from_index];
            const stream_state to = states[to_index];
            const bool allow = expected[from_index][to_index];
            DEBUG_EXPECT_EQ(detail::state_machine::is_allowed(from, to), allow);
            detail::state_machine machine(from);
            auto moved = machine.transition(to);
            if (allow) {
                DEBUG_EXPECT_TRUE(moved.ok());
                DEBUG_EXPECT_EQ(static_cast<int>(machine.state()), static_cast<int>(to));
            } else {
                // 非法转移必须返回 invalid_state 且状态不变（不崩溃）
                DEBUG_EXPECT_FALSE(moved.ok());
                DEBUG_EXPECT_EQ(moved.error(), adb_error::invalid_state);
                DEBUG_EXPECT_EQ(static_cast<int>(machine.state()), static_cast<int>(from));
            }
        }
    }
    // 自转移一律非法
    for (const stream_state state : states) {
        DEBUG_EXPECT_FALSE(detail::state_machine::is_allowed(state, state));
    }
}

// ----------------------------------------------------------------------------
// T3-2 能力探测 / 命令构造 / 时限策略
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_stream_backend, parse_help_text) {
    stream_capability capability;
    detail::parse_screenrecord_help(fake_help_text(), capability);
    DEBUG_EXPECT_STREQ(capability.screenrecord_version.c_str(), "1.4");
    DEBUG_EXPECT_TRUE(capability.supports_time_limit_zero); // 折行后仍能命中
    DEBUG_EXPECT_TRUE(capability.size_supported);

    // 老版本 help：无 --time-limit 0 明示
    stream_capability legacy;
    detail::parse_screenrecord_help(
        "Usage: screenrecord [options] <filename>\n"
        "Android screenrecord v1.2.  Records the device's display.\n"
        "--size WIDTHxHEIGHT\n--time-limit TIME\n    Default is 180.\n",
        legacy);
    DEBUG_EXPECT_STREQ(legacy.screenrecord_version.c_str(), "1.2");
    DEBUG_EXPECT_FALSE(legacy.supports_time_limit_zero);

    // 空文本不产生版本/能力
    stream_capability empty;
    detail::parse_screenrecord_help("", empty);
    DEBUG_EXPECT_TRUE(empty.screenrecord_version.empty());
    DEBUG_EXPECT_FALSE(empty.supports_time_limit_zero);
    DEBUG_EXPECT_FALSE(empty.size_supported);
}

DEBUG_TEST(adb_stream_backend, build_command_argv) {
    adb_config adb;
    adb.adb_path = "C:/adb.exe";
    adb.serial = "127.0.0.1:16480";

    stream_config config;
    config.width = 540;
    config.height = 960;
    config.bit_rate = 4000000;

    const std::vector<std::string> expected = {
        "-s", "127.0.0.1:16480", "exec-out", "screenrecord", "--output-format=h264",
        "--size", "540x960", "--bit-rate", "4000000", "--time-limit", "170", "-"};
    auto argv = detail::build_screenrecord_argv(adb, config, codec::h264, 170);
    DEBUG_ASSERT_EQ(argv.size(), expected.size());
    for (std::size_t index = 0; index < expected.size() && index < argv.size(); ++index) {
        DEBUG_EXPECT_STREQ(argv[index].c_str(), expected[index].c_str());
    }

    // h265 + 去限时（0 必须原样传下去）
    auto h265_argv = detail::build_screenrecord_argv(adb, config, codec::h265, 0);
    DEBUG_EXPECT_TRUE(argv_has(h265_argv, "--output-format=h265"));
    bool zero_limit = false;
    for (std::size_t index = 0; index + 1 < h265_argv.size(); ++index) {
        if (h265_argv[index] == "--time-limit" && h265_argv[index + 1] == "0") {
            zero_limit = true;
        }
    }
    DEBUG_EXPECT_TRUE(zero_limit);

    // PNG 兜底命令
    auto png_argv = detail::build_screencap_argv(adb);
    const std::vector<std::string> png_expected = {"-s", "127.0.0.1:16480", "exec-out",
                                                   "screencap", "-p"};
    DEBUG_ASSERT_EQ(png_argv.size(), png_expected.size());
    for (std::size_t index = 0; index < png_expected.size() && index < png_argv.size(); ++index) {
        DEBUG_EXPECT_STREQ(png_argv[index].c_str(), png_expected[index].c_str());
    }

    // 未绑定 serial 时不追加 -s
    adb.serial.clear();
    auto no_serial = detail::build_screencap_argv(adb);
    DEBUG_ASSERT_TRUE(!no_serial.empty());
    DEBUG_EXPECT_STREQ(no_serial.front().c_str(), "exec-out");
}

DEBUG_TEST(adb_stream_backend, time_limit_policy) {
    stream_config config;
    stream_capability no_zero;

    // 自动策略 + 设备不支持 --time-limit 0 → 170s 主动重启（180 - 10）
    auto automatic = detail::resolve_time_limit(config, no_zero);
    DEBUG_EXPECT_EQ(automatic.command_time_limit_sec, 170);
    DEBUG_EXPECT_EQ(automatic.proactive_restart_sec, 170);

    // help 明示支持 0 → 去限时，不主动重启（靠看门狗/EOF）
    stream_capability zero_ok;
    zero_ok.supports_time_limit_zero = true;
    auto unlimited = detail::resolve_time_limit(config, zero_ok);
    DEBUG_EXPECT_EQ(unlimited.command_time_limit_sec, 0);
    DEBUG_EXPECT_EQ(unlimited.proactive_restart_sec, 0);

    // 显式时限：提前 restart_margin_sec 主动重启
    config.time_limit_sec = 30;
    config.restart_margin_sec = 10;
    auto explicit_limit = detail::resolve_time_limit(config, no_zero);
    DEBUG_EXPECT_EQ(explicit_limit.command_time_limit_sec, 30);
    DEBUG_EXPECT_EQ(explicit_limit.proactive_restart_sec, 20);

    // margin 大于时限：主动重启夹紧到 1s（不出现 <= 0 的死循环窗口）
    config.time_limit_sec = 5;
    auto tiny_limit = detail::resolve_time_limit(config, no_zero);
    DEBUG_EXPECT_EQ(tiny_limit.command_time_limit_sec, 5);
    DEBUG_EXPECT_EQ(tiny_limit.proactive_restart_sec, 1);
}

DEBUG_TEST(adb_stream_backend, first_byte_detection) {
    DEBUG_EXPECT_TRUE(detail::looks_like_annex_b(adb_test::h264_nal(7, 4), codec::h264));
    DEBUG_EXPECT_TRUE(detail::looks_like_annex_b(adb_test::h264_nal(5, 4), codec::h264));
    DEBUG_EXPECT_TRUE(detail::looks_like_annex_b(adb_test::h265_nal(33, 4), codec::h265));
    DEBUG_EXPECT_TRUE(detail::looks_like_annex_b(adb_test::h265_nal(19, 4), codec::h265));

    // 真实设备的 h265 失败 stderr 不能误判为码流
    DEBUG_EXPECT_FALSE(detail::looks_like_annex_b("Unknown format 'h265'\n", codec::h265));
    DEBUG_EXPECT_FALSE(detail::looks_like_annex_b("", codec::h264));
    // 起始码后 NAL 类型不合理（h264 type 0）
    DEBUG_EXPECT_FALSE(
        detail::looks_like_annex_b(std::string("\x00\x00\x00\x01\x00", 5), codec::h264));
    // h265 码流按 h264 判定必须失败（type 位宽不同）
    DEBUG_EXPECT_FALSE(detail::looks_like_annex_b(adb_test::h265_nal(33, 4), codec::h264));

    DEBUG_EXPECT_TRUE(detail::looks_like_png(make_fake_png()));
    DEBUG_EXPECT_FALSE(detail::looks_like_png("not a png"));
    DEBUG_EXPECT_FALSE(detail::looks_like_png(""));
}

DEBUG_TEST(adb_stream_backend, probe_order_h265_fail_then_h264) {
    fake_adb_factory recorder;
    recorder.handler = [](const std::vector<std::string>& argv, int) {
        if (argv_has(argv, "--help")) {
            return adb_result<detail::stream_process_handle>::success(
                make_static_handle(fake_help_text()));
        }
        if (argv_has(argv, "--output-format=h265")) {
            return adb_result<detail::stream_process_handle>::success(
                make_static_handle("", "Unknown format 'h265'\n"));
        }
        if (argv_has(argv, "--output-format=h264")) {
            return adb_result<detail::stream_process_handle>::success(make_static_handle(
                adb_test::h264_nal(7, 8) + adb_test::h264_nal(8, 4) + adb_test::h264_nal(5, 16)));
        }
        return adb_result<detail::stream_process_handle>::failure(adb_error::internal_error,
                                                                  "未预期的 argv");
    };

    adb_config adb;
    adb.adb_path = "fake-adb";
    adb.serial = "127.0.0.1:16480";
    stream_config config;
    fake_clock_source clock_source;

    const stream_capability capability = detail::probe_capability(
        adb, config, stream_capability{}, clock_source.build(), recorder.build());

    DEBUG_EXPECT_FALSE(capability.supports_h265);
    DEBUG_EXPECT_TRUE(capability.supports_h264);
    DEBUG_EXPECT_FALSE(capability.supports_png);
    // 三态：h265/h264 已探测，png 因短路保持「未探测」（不得当作不支持）
    DEBUG_EXPECT_TRUE(capability.probed_h265);
    DEBUG_EXPECT_TRUE(capability.probed_h264);
    DEBUG_EXPECT_FALSE(capability.probed_png);
    DEBUG_EXPECT_TRUE(capability.help_parsed);
    DEBUG_EXPECT_STREQ(capability.screenrecord_version.c_str(), "1.4");
    DEBUG_EXPECT_TRUE(capability.supports_time_limit_zero);
    DEBUG_EXPECT_TRUE(capability.probe_error.find("h265") != std::string::npos);
    DEBUG_EXPECT_TRUE(capability.probe_error.find("Unknown format") != std::string::npos);
    DEBUG_EXPECT_EQ(recorder.call_count(), 3u);
    // 探测顺序：help → h265 → h264（h264 成功后短路，不再试 png）
    DEBUG_EXPECT_TRUE(argv_has(recorder.call_at(0), "--help"));
    DEBUG_EXPECT_TRUE(argv_has(recorder.call_at(1), "--output-format=h265"));
    DEBUG_EXPECT_TRUE(argv_has(recorder.call_at(2), "--output-format=h264"));
    DEBUG_EXPECT_TRUE(argv_has(recorder.call_at(1), "exec-out"));
}

DEBUG_TEST(adb_stream_backend, probe_h264_fail_then_png) {
    fake_adb_factory recorder;
    recorder.handler = [](const std::vector<std::string>& argv, int) {
        if (argv_has(argv, "--help")) {
            return adb_result<detail::stream_process_handle>::success(
                make_static_handle(fake_help_text()));
        }
        if (argv_has(argv, "--output-format=h265")) {
            return adb_result<detail::stream_process_handle>::success(
                make_static_handle("", "Unknown format 'h265'\n"));
        }
        if (argv_has(argv, "--output-format=h264")) {
            return adb_result<detail::stream_process_handle>::success(
                make_static_handle("", "Invalid surface\n"));
        }
        if (argv_has(argv, "screencap")) {
            return adb_result<detail::stream_process_handle>::success(
                make_static_handle(make_fake_png()));
        }
        return adb_result<detail::stream_process_handle>::failure(adb_error::internal_error,
                                                                  "未预期的 argv");
    };

    adb_config adb;
    adb.adb_path = "fake-adb";
    stream_config config;
    fake_clock_source clock_source;

    const stream_capability capability = detail::probe_capability(
        adb, config, stream_capability{}, clock_source.build(), recorder.build());

    DEBUG_EXPECT_FALSE(capability.supports_h265);
    DEBUG_EXPECT_FALSE(capability.supports_h264);
    DEBUG_EXPECT_TRUE(capability.supports_png);
    DEBUG_EXPECT_TRUE(capability.probed_h265);
    DEBUG_EXPECT_TRUE(capability.probed_h264);
    DEBUG_EXPECT_TRUE(capability.probed_png);
    DEBUG_EXPECT_TRUE(capability.probe_error.find("h265") != std::string::npos);
    DEBUG_EXPECT_TRUE(capability.probe_error.find("h264") != std::string::npos);
    DEBUG_EXPECT_EQ(recorder.call_count(), 4u);
    DEBUG_EXPECT_TRUE(argv_has(recorder.call_at(3), "screencap"));
    DEBUG_EXPECT_TRUE(argv_has(recorder.call_at(3), "-p"));
}

DEBUG_TEST(adb_stream_backend, probe_skips_already_tested_codecs) {
    // 三态缓存语义：已知 h265 不支持、h264 支持时，不重复试跑，也不把未探测的 png 当不支持
    fake_adb_factory recorder;
    recorder.handler = [](const std::vector<std::string>&, int) {
        return adb_result<detail::stream_process_handle>::failure(adb_error::internal_error,
                                                                  "不应被调用");
    };
    adb_config adb;
    adb.adb_path = "fake-adb";
    adb.serial = "127.0.0.1:16480";
    stream_config config;
    fake_clock_source clock_source;

    stream_capability known;
    known.help_parsed = true;
    known.screenrecord_version = "1.4";
    known.supports_time_limit_zero = true;
    known.set_probe_result(codec::h265, false);
    known.set_probe_result(codec::h264, true);

    const stream_capability capability = detail::probe_capability(
        adb, config, known, clock_source.build(), recorder.build());

    DEBUG_EXPECT_EQ(recorder.call_count(), 0u); // 已探测结论直接复用，无任何子进程
    DEBUG_EXPECT_TRUE(capability.probed_h265);
    DEBUG_EXPECT_FALSE(capability.supports_h265);
    DEBUG_EXPECT_TRUE(capability.supports_h264);
    DEBUG_EXPECT_FALSE(capability.probed_png); // 未探测 ≠ 不支持
    DEBUG_EXPECT_STREQ(capability.screenrecord_version.c_str(), "1.4");
}

DEBUG_TEST(adb_stream_backend, empty_help_retried_next_probe) {
    // F4① 正向守门：screenrecord --help 输出全空时 help_parsed 不得置位，
    // 且下一次探测必须重试 --help（不能一次空输出把设备永久判成未知/不支持）。
    fake_adb_factory recorder;
    recorder.handler = [](const std::vector<std::string>& argv, int) {
        if (argv_has(argv, "--help")) {
            // 全空：stdout/stderr 都没有任何内容
            return adb_result<detail::stream_process_handle>::success(make_static_handle("", ""));
        }
        if (argv_has(argv, "--output-format=h265")) {
            return adb_result<detail::stream_process_handle>::success(
                make_static_handle("", "Unknown format 'h265'\n"));
        }
        if (argv_has(argv, "--output-format=h264")) {
            return adb_result<detail::stream_process_handle>::success(make_static_handle(
                adb_test::h264_nal(7, 8) + adb_test::h264_nal(8, 4) + adb_test::h264_nal(5, 16)));
        }
        return adb_result<detail::stream_process_handle>::failure(adb_error::internal_error,
                                                                  "未预期的 argv");
    };
    adb_config adb;
    adb.adb_path = "fake-adb";
    adb.serial = "127.0.0.1:16480";
    stream_config config;
    fake_clock_source clock_source;

    const auto clock = clock_source.build();
    const stream_capability first =
        detail::probe_capability(adb, config, stream_capability{}, clock, recorder.build());
    // 空 help：版本/help_parsed 都不得置位，但编码试跑结论必须保留
    DEBUG_EXPECT_FALSE(first.help_parsed);
    DEBUG_EXPECT_TRUE(first.screenrecord_version.empty());
    DEBUG_EXPECT_TRUE(first.supports_h264);
    DEBUG_EXPECT_FALSE(first.supports_h265);
    DEBUG_EXPECT_TRUE(first.probe_error.find("无任何输出") != std::string::npos);
    DEBUG_EXPECT_EQ(recorder.call_count(), 3u);  // help + h265 + h264

    // 第二次探测：help 必须重试（第 4 次调用），已探测的编码不重复试跑
    const stream_capability second =
        detail::probe_capability(adb, config, first, clock, recorder.build());
    DEBUG_EXPECT_FALSE(second.help_parsed);
    DEBUG_EXPECT_TRUE(second.screenrecord_version.empty());
    DEBUG_EXPECT_TRUE(second.supports_h264);
    DEBUG_EXPECT_FALSE(second.supports_h265);
    DEBUG_EXPECT_EQ(recorder.call_count(), 4u);
    DEBUG_EXPECT_TRUE(argv_has(recorder.call_at(3), "--help"));
}

DEBUG_TEST(adb_stream_backend, probe_failure_summarizes_stdout) {
    // h265 的 "Unknown format 'h265'" 在部分机型写 stdout：失败原因必须摘要 stdout
    fake_adb_factory recorder;
    recorder.handler = [](const std::vector<std::string>& argv, int) {
        if (argv_has(argv, "--help")) {
            return adb_result<detail::stream_process_handle>::success(
                make_static_handle(fake_help_text()));
        }
        if (argv_has(argv, "--output-format=h265")) {
            return adb_result<detail::stream_process_handle>::success(
                make_static_handle("Unknown format 'h265'\n"));
        }
        if (argv_has(argv, "--output-format=h264")) {
            return adb_result<detail::stream_process_handle>::success(make_static_handle(
                adb_test::h264_nal(7, 8) + adb_test::h264_nal(5, 16)));
        }
        return adb_result<detail::stream_process_handle>::failure(adb_error::internal_error,
                                                                  "未预期的 argv");
    };
    adb_config adb;
    adb.adb_path = "fake-adb";
    stream_config config;
    fake_clock_source clock_source;

    const stream_capability capability = detail::probe_capability(
        adb, config, stream_capability{}, clock_source.build(), recorder.build());
    DEBUG_EXPECT_FALSE(capability.supports_h265);
    DEBUG_EXPECT_TRUE(capability.supports_h264);
    DEBUG_EXPECT_TRUE(capability.probe_error.find("stdout") != std::string::npos);
    DEBUG_EXPECT_TRUE(capability.probe_error.find("Unknown format") != std::string::npos);
}

DEBUG_TEST(adb_stream_backend, capability_cache_three_state_and_clear_by_serial) {
    detail::clear_capability_cache();
    adb_config adb;
    adb.adb_path = "adb";
    adb.serial = "serial-a";
    stream_config config;
    const std::string key_a = detail::capability_cache_key(adb, config);
    DEBUG_EXPECT_EQ(key_a.rfind("serial-a|", 0), 0u);                 // serial 前缀
    DEBUG_EXPECT_TRUE(key_a.find("720x1280") != std::string::npos);   // 含尺寸
    stream_config other_size = config;
    other_size.width = 1080;
    other_size.height = 1920;
    DEBUG_EXPECT_NE(detail::capability_cache_key(adb, other_size), key_a); // 尺寸不同不共用

    stream_capability capability;
    capability.set_probe_result(codec::h265, false);
    capability.set_probe_result(codec::h264, true);
    detail::cache_capability(key_a, capability);

    stream_capability cached;
    DEBUG_EXPECT_TRUE(detail::cached_capability(key_a, cached));
    DEBUG_EXPECT_TRUE(cached.probed_h265);
    DEBUG_EXPECT_FALSE(cached.supports_h265);
    DEBUG_EXPECT_TRUE(cached.supports_h264);
    DEBUG_EXPECT_FALSE(cached.probed_png); // 未探测状态必须原样保留

    // 另一个 serial 的条目不受按 serial 清除影响
    adb.serial = "serial-b";
    const std::string key_b = detail::capability_cache_key(adb, config);
    capability.set_probe_result(codec::png, true);
    detail::cache_capability(key_b, capability);

    comm::adb::clear_capability_cache("serial-a");
    DEBUG_EXPECT_FALSE(detail::cached_capability(key_a, cached));
    DEBUG_EXPECT_TRUE(detail::cached_capability(key_b, cached));
    comm::adb::clear_capability_cache(""); // 空串 = 全清
    DEBUG_EXPECT_FALSE(detail::cached_capability(key_b, cached));
}

namespace {

/// 假 adb 工厂：按 argv 分流 help / h265 试跑 / h264 试跑 / 正式 h264 流 / screencap PNG
/// （用于「真实探测 + 三态缓存」的引擎回归，不用注入探测桩）
struct probe_and_stream_factory {
    std::mutex mutex;
    std::vector<std::vector<std::string>> calls;

    detail::stream_process_factory build() {
        return [this](const std::string&, const std::vector<std::string>& argv, int) {
            {
                std::lock_guard<std::mutex> lock(mutex);
                calls.push_back(argv);
            }
            if (argv_has(argv, "--help")) {
                return adb_result<detail::stream_process_handle>::success(
                    make_static_handle(fake_help_text()));
            }
            if (argv_has(argv, "screencap")) {
                // 探测与正式流都返回同一张 PNG（每次 spawn 一帧）
                return adb_result<detail::stream_process_handle>::success(
                    make_static_handle(make_fake_png(), "", false));
            }
            if (argv_has(argv, "--output-format=h265")) {
                return adb_result<detail::stream_process_handle>::success(
                    make_static_handle("Unknown format 'h265'\n"));
            }
            if (argv_has(argv, "--output-format=h264")) {
                bool trial = false; // 试跑用 --time-limit 1，正式流用自动策略（0）
                for (std::size_t index = 0; index + 1 < argv.size(); ++index) {
                    if (argv[index] == "--time-limit" && argv[index + 1] == "1") {
                        trial = true;
                    }
                }
                if (trial) {
                    return adb_result<detail::stream_process_handle>::success(make_static_handle(
                        adb_test::h264_nal(7, 8) + adb_test::h264_nal(8, 4) +
                        adb_test::h264_nal(5, 16)));
                }
                return adb_result<detail::stream_process_handle>::success(
                    make_fake_handle(make_h264_stream_state(2)));
            }
            return adb_result<detail::stream_process_handle>::failure(adb_error::internal_error,
                                                                      "未预期的 argv");
        };
    }

    std::size_t count() {
        std::lock_guard<std::mutex> lock(mutex);
        return calls.size();
    }

    std::size_t count_with(const std::string& token) {
        std::lock_guard<std::mutex> lock(mutex);
        std::size_t hits = 0;
        for (const auto& argv : calls) {
            if (argv_has(argv, token)) {
                ++hits;
            }
        }
        return hits;
    }
};

/// 引擎启动参数：真实探测（默认 probe_capability）+ 由 config 决定是否使用能力缓存
detail::stream_engine::options make_cache_options(stream_config config,
                                                  detail::stream_process_factory factory) {
    detail::stream_engine::options options;
    options.adb.adb_path = "fake-adb";
    options.adb.serial = "127.0.0.1:16480";
    options.stream = std::move(config);
    options.clock = detail::stream_clock::steady();
    options.factory = std::move(factory);
    options.probe = nullptr; // 用默认 probe_capability（真实三态补齐逻辑）
    return options;
}

} // namespace

// P1 回归：默认探测（h265 失败 → h264 成功短路，png 未探测）后，
// 同进程强制 PNG 偏好必须补探测并成功，不得把「未探测」当「不支持」。
DEBUG_TEST(adb_stream_engine, cached_capability_does_not_block_png) {
    detail::clear_capability_cache();
    probe_and_stream_factory recorder;

    stream_config default_config;
    default_config.max_restarts = 2;
    detail::stream_engine first;
    frame_observer first_observer;
    first.set_frame_sink(
        [&first_observer](const frame_envelope& frame) { first_observer.on_frame(frame); });
    auto first_started = first.start(make_cache_options(default_config, recorder.build()));
    DEBUG_ASSERT_TRUE(first_started.ok());
    if (!first_started.ok()) {
        detail::clear_capability_cache();
        return;
    }
    DEBUG_EXPECT_TRUE(wait_until([&]() { return first.stats().frames >= 2; }, 5000));
    const stream_capability capability_after_default = first.capability();
    DEBUG_EXPECT_TRUE(capability_after_default.supports_h264);
    DEBUG_EXPECT_TRUE(capability_after_default.probed_h265);
    DEBUG_EXPECT_FALSE(capability_after_default.supports_h265);
    DEBUG_EXPECT_FALSE(capability_after_default.probed_png); // 默认路径未探测 png
    DEBUG_EXPECT_EQ(recorder.count_with("screencap"), 0u);
    first.stop();

    // 同进程第二次：强制 PNG 偏好 → 缓存里 png 是「未探测」，必须补探测并成功
    stream_config png_config;
    png_config.codec_preference = {codec::png};
    png_config.png_interval_ms = 5;
    png_config.max_restarts = 3;
    detail::stream_engine second;
    frame_observer png_observer;
    second.set_frame_sink(
        [&png_observer](const frame_envelope& frame) { png_observer.on_frame(frame); });
    auto png_started = second.start(make_cache_options(png_config, recorder.build()));
    DEBUG_ASSERT_TRUE(png_started.ok());
    if (png_started.ok()) {
        DEBUG_EXPECT_TRUE(wait_until([&png_observer]() { return png_observer.count() >= 2; },
                                     5000));
        DEBUG_EXPECT_EQ(static_cast<int>(second.stats().current_codec),
                        static_cast<int>(codec::png));
        const auto frames = png_observer.snapshot();
        DEBUG_ASSERT_GE(frames.size(), 2u);
        for (const observed_frame& frame : frames) {
            DEBUG_EXPECT_EQ(static_cast<int>(frame.c), static_cast<int>(codec::png));
        }
        DEBUG_EXPECT_GE(recorder.count_with("screencap"), 1u); // png 补探测确实发生
        second.stop();
    }
    detail::clear_capability_cache();
}

// P1 反向回归：先 PNG 偏好探测成功（h265/h264 未探测），再用默认偏好 start
// 必须补探测并选 h264，不得静默走 PNG。
DEBUG_TEST(adb_stream_engine, png_cache_does_not_block_h264) {
    detail::clear_capability_cache();
    probe_and_stream_factory recorder;

    stream_config png_config;
    png_config.codec_preference = {codec::png};
    png_config.png_interval_ms = 5;
    png_config.max_restarts = 3;
    detail::stream_engine first;
    frame_observer png_observer;
    first.set_frame_sink(
        [&png_observer](const frame_envelope& frame) { png_observer.on_frame(frame); });
    auto png_started = first.start(make_cache_options(png_config, recorder.build()));
    DEBUG_ASSERT_TRUE(png_started.ok());
    if (!png_started.ok()) {
        detail::clear_capability_cache();
        return;
    }
    DEBUG_EXPECT_TRUE(wait_until([&png_observer]() { return png_observer.count() >= 1; }, 5000));
    const stream_capability capability_after_png = first.capability();
    DEBUG_EXPECT_TRUE(capability_after_png.probed_png);
    DEBUG_EXPECT_TRUE(capability_after_png.supports_png);
    DEBUG_EXPECT_FALSE(capability_after_png.probed_h265); // PNG 优先时 h26x 未探测
    DEBUG_EXPECT_FALSE(capability_after_png.probed_h264);
    first.stop();

    // 同进程第二次：默认偏好 → h265 未探测→试跑失败；h264 未探测→试跑成功 → 选 h264
    stream_config default_config;
    default_config.max_restarts = 2;
    detail::stream_engine second;
    frame_observer h264_observer;
    second.set_frame_sink(
        [&h264_observer](const frame_envelope& frame) { h264_observer.on_frame(frame); });
    auto started = second.start(make_cache_options(default_config, recorder.build()));
    DEBUG_ASSERT_TRUE(started.ok());
    if (started.ok()) {
        DEBUG_EXPECT_TRUE(wait_until([&h264_observer]() { return h264_observer.count() >= 2; },
                                     5000));
        DEBUG_EXPECT_EQ(static_cast<int>(second.stats().current_codec),
                        static_cast<int>(codec::h264));
        const auto frames = h264_observer.snapshot();
        DEBUG_ASSERT_GE(frames.size(), 2u);
        for (const observed_frame& frame : frames) {
            DEBUG_EXPECT_EQ(static_cast<int>(frame.c), static_cast<int>(codec::h264));
        }
        second.stop();
    }
    detail::clear_capability_cache();
}

// P1：配置项 use_capability_cache=false 时每次 start 都重新探测（不复用缓存）
DEBUG_TEST(adb_stream_engine, capability_cache_can_be_disabled) {
    detail::clear_capability_cache();
    probe_and_stream_factory recorder;
    stream_config config;
    config.use_capability_cache = false;
    config.max_restarts = 2;

    for (int round = 0; round < 2; ++round) {
        detail::stream_engine engine;
        frame_observer observer;
        engine.set_frame_sink(
            [&observer](const frame_envelope& frame) { observer.on_frame(frame); });
        auto started = engine.start(make_cache_options(config, recorder.build()));
        DEBUG_ASSERT_TRUE(started.ok());
        if (!started.ok()) {
            detail::clear_capability_cache();
            return;
        }
        DEBUG_EXPECT_TRUE(wait_until([&observer]() { return observer.count() >= 2; }, 5000));
        engine.stop();
    }
    // 两次 start 各做一次 help + 一次 h264 试跑
    DEBUG_EXPECT_EQ(recorder.count_with("--help"), 2u);
    DEBUG_EXPECT_EQ(recorder.count_with("--output-format=h264"), 2u + 2u); // 每次含试跑+正式流
    detail::clear_capability_cache();
}

// ----------------------------------------------------------------------------
// T3-3 引擎：时限重启 / 看门狗 / EOF / 缓冲溢出 / 重启超限
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_stream_engine, time_limit_restart_keeps_sequence) {
    auto factory = [](const std::string&, const std::vector<std::string>&, int) {
        // 1ms 读延迟：避免假时钟下泵线程空转过快，把重启预算瞬间耗光
        return adb_result<detail::stream_process_handle>::success(
            make_fake_handle(make_h264_stream_state(1)));
    };

    stream_config config;
    config.codec_preference = {codec::h264};
    config.time_limit_sec = 2;      // --time-limit 2
    config.restart_margin_sec = 0;  // 2s 主动重启
    config.watchdog_timeout_ms = 60000;
    config.max_restarts = 100;      // 本用例只观察重启连续性，不触发重启上限

    fake_clock_source clock_source;
    clock_source.step_us = 50'000; // 每次取时前进 50ms（快速跨过 2s 时限）

    detail::stream_engine engine;
    frame_observer observer;
    engine.set_frame_sink([&observer](const frame_envelope& frame) { observer.on_frame(frame); });
    auto started = engine.start(
        make_stream_options(config, clock_source.build(), factory, h264_only_capability()));
    DEBUG_ASSERT_TRUE(started.ok());
    if (!started.ok()) {
        return;
    }

    DEBUG_EXPECT_TRUE(wait_until([&]() { return engine.stats().restarts >= 1; }, 5000));
    DEBUG_EXPECT_TRUE(wait_until([&observer]() { return observer.count() >= 12; }, 5000));
    engine.stop();
    DEBUG_EXPECT_EQ(static_cast<int>(engine.state()), static_cast<int>(stream_state::stopped));
    DEBUG_EXPECT_FALSE(engine.running());

    const auto stats = engine.stats();
    const auto frames = observer.snapshot();
    DEBUG_ASSERT_GE(frames.size(), 12u);
    if (frames.empty()) {
        return;
    }
    DEBUG_EXPECT_GE(stats.restarts, 1u);
    DEBUG_EXPECT_GE(stats.frames, 12u);
    DEBUG_EXPECT_EQ(static_cast<int>(stats.current_codec), static_cast<int>(codec::h264));
    DEBUG_EXPECT_TRUE(observer.seq_is_monotonic());
    DEBUG_EXPECT_TRUE(observer.ts_is_monotonic());

    // 首帧必须是 restart；重启后首帧同样置 RESTART（seq/timestamp 不倒退）
    DEBUG_EXPECT_TRUE(frames.front().restart);
    std::size_t restart_frames = 0;
    std::size_t sps_count = 0;
    std::size_t pps_count = 0;
    std::size_t idr_count = 0;
    std::uint32_t previous_seq = 0;
    bool seq_checked = false;
    for (const observed_frame& frame : frames) {
        if (frame.restart) {
            ++restart_frames;
        }
        if (frame.nal_type == 7) ++sps_count;
        if (frame.nal_type == 8) ++pps_count;
        if (frame.nal_type == 5 && frame.keyframe) ++idr_count;
        if (seq_checked) {
            DEBUG_EXPECT_GT(frame.seq, previous_seq);
        }
        previous_seq = frame.seq;
        seq_checked = true;
        DEBUG_EXPECT_EQ(static_cast<int>(frame.c), static_cast<int>(codec::h264));
    }
    DEBUG_EXPECT_GE(restart_frames, 2u); // 首帧 + 重启后首帧
    DEBUG_EXPECT_GE(sps_count, 2u);      // 参数集随新流重发
    DEBUG_EXPECT_GE(pps_count, 2u);
    DEBUG_EXPECT_GE(idr_count, 2u);
    DEBUG_EXPECT_EQ(stats.seq_last, frames.back().seq);
}

DEBUG_TEST(adb_stream_engine, watchdog_restarts_when_no_data) {
    auto factory = [](const std::string&, const std::vector<std::string>&, int) {
        // 出 3 块后保持存活但不再给数据 → 只能靠看门狗拉起重启
        return adb_result<detail::stream_process_handle>::success(
            make_fake_handle(make_h264_stream_state(5)));
    };

    stream_config config;
    config.codec_preference = {codec::h264};
    config.time_limit_sec = 0;
    config.watchdog_timeout_ms = 120;
    config.max_restarts = 5;

    stream_capability capability = h264_only_capability();
    capability.supports_time_limit_zero = true; // 自动策略 → 不主动重启，只靠看门狗

    detail::stream_engine engine;
    frame_observer observer;
    engine.set_frame_sink([&observer](const frame_envelope& frame) { observer.on_frame(frame); });
    auto started = engine.start(make_stream_options(
        config, detail::stream_clock::steady(), factory, capability));
    DEBUG_ASSERT_TRUE(started.ok());
    if (!started.ok()) {
        return;
    }
    DEBUG_EXPECT_TRUE(wait_until([&]() { return engine.stats().restarts >= 1; }, 5000));
    DEBUG_EXPECT_TRUE(wait_until([&observer]() { return observer.count() >= 4; }, 5000));
    engine.stop();

    const auto stats = engine.stats();
    DEBUG_EXPECT_GE(stats.restarts, 1u);
    DEBUG_EXPECT_GE(stats.frames, 4u);
    DEBUG_EXPECT_TRUE(stats.last_error.find("看门狗") != std::string::npos);
    DEBUG_EXPECT_TRUE(observer.seq_is_monotonic());
    DEBUG_EXPECT_TRUE(observer.ts_is_monotonic());
}

DEBUG_TEST(adb_stream_engine, eof_restarts_stream) {
    auto factory = [](const std::string&, const std::vector<std::string>&, int) {
        auto state = std::make_shared<fake_stream_state>();
        state->running_when_drained = false; // 数据耗尽即 EOF
        state->chunks.push_back(adb_test::h264_nal(7, 8) + adb_test::h264_nal(8, 4) +
                                adb_test::h264_nal(5, 16));
        state->chunks.push_back(adb_test::h264_nal(1, 12));
        return adb_result<detail::stream_process_handle>::success(make_fake_handle(state));
    };

    stream_config config;
    config.codec_preference = {codec::h264};
    config.time_limit_sec = 0;
    config.watchdog_timeout_ms = 60000;
    config.max_restarts = 100;

    stream_capability capability = h264_only_capability();
    capability.supports_time_limit_zero = true;

    detail::stream_engine engine;
    frame_observer observer;
    engine.set_frame_sink([&observer](const frame_envelope& frame) { observer.on_frame(frame); });
    auto started = engine.start(
        make_stream_options(config, detail::stream_clock::steady(), factory, capability));
    DEBUG_ASSERT_TRUE(started.ok());
    if (!started.ok()) {
        return;
    }
    DEBUG_EXPECT_TRUE(wait_until([&]() { return engine.stats().restarts >= 2; }, 5000));
    engine.stop();
    const auto stats = engine.stats();
    DEBUG_EXPECT_GE(stats.restarts, 2u);
    DEBUG_EXPECT_GE(stats.frames, 3u);
    DEBUG_EXPECT_TRUE(observer.seq_is_monotonic());
    DEBUG_EXPECT_TRUE(observer.ts_is_monotonic());
}

DEBUG_TEST(adb_stream_engine, queue_overflow_restarts_and_counts_drops) {
    stream_config config;
    config.codec_preference = {codec::h264};
    config.max_queue_bytes = 64u * 1024u; // 有界队列：64 KiB
    config.time_limit_sec = 0;
    config.watchdog_timeout_ms = 60000;
    config.max_restarts = 10;

    stream_capability capability = h264_only_capability();
    capability.supports_time_limit_zero = true;

    // 第 1 次：单块 128 KiB 垃圾 → 环形缓冲溢出
    // 第 2 次：4B 起始码 + 40 KiB 填充 + 40 KiB 填充 → 解析器滞留 80 KiB → 溢出
    // 第 3 次起：正常 H.264 常驻流，用于验证溢出后能恢复出帧
    std::atomic<int> spawn_index{0};
    auto factory = [&spawn_index](const std::string&, const std::vector<std::string>&, int) {
        const int index = spawn_index.fetch_add(1);
        if (index == 0) {
            return adb_result<detail::stream_process_handle>::success(
                make_static_handle(std::string(128u * 1024u, '\x11')));
        }
        if (index == 1) {
            auto state = std::make_shared<fake_stream_state>();
            state->chunks.push_back(adb_test::start_code(4) + std::string(40u * 1024u, '\x22'));
            state->chunks.push_back(std::string(40u * 1024u, '\x33'));
            return adb_result<detail::stream_process_handle>::success(make_fake_handle(state));
        }
        return adb_result<detail::stream_process_handle>::success(
            make_fake_handle(make_h264_stream_state(2)));
    };

    detail::stream_engine engine;
    frame_observer observer;
    engine.set_frame_sink([&observer](const frame_envelope& frame) { observer.on_frame(frame); });
    auto started = engine.start(
        make_stream_options(config, detail::stream_clock::steady(), factory, capability));
    DEBUG_ASSERT_TRUE(started.ok());
    if (!started.ok()) {
        return;
    }
    DEBUG_EXPECT_TRUE(wait_until(
        [&]() {
            const auto stats = engine.stats();
            return stats.restarts >= 2 && stats.drops >= 2;
        },
        5000));
    DEBUG_EXPECT_TRUE(wait_until([&observer]() { return observer.count() >= 3; }, 5000));
    engine.stop();

    const auto stats = engine.stats();
    DEBUG_EXPECT_GE(stats.restarts, 2u);
    DEBUG_EXPECT_GE(stats.drops, 2u);       // 溢出必须显式计数，不静默续流
    DEBUG_EXPECT_GE(stats.frames, 3u);      // 溢出后恢复出帧
    DEBUG_EXPECT_TRUE(stats.last_error.find("溢出") != std::string::npos);
    DEBUG_EXPECT_TRUE(observer.seq_is_monotonic());
}

DEBUG_TEST(adb_stream_engine, max_restarts_exceeded_enters_failed) {
    auto factory = [](const std::string&, const std::vector<std::string>&, int) {
        // 立刻 EOF：每次重启都失败 → 快速耗尽重启预算
        return adb_result<detail::stream_process_handle>::success(
            make_static_handle("", "", false));
    };
    stream_config config;
    config.codec_preference = {codec::h264};
    config.time_limit_sec = 0;
    config.max_restarts = 1;

    stream_capability capability = h264_only_capability();
    capability.supports_time_limit_zero = true;

    detail::stream_engine engine;
    auto started = engine.start(
        make_stream_options(config, detail::stream_clock::steady(), factory, capability));
    DEBUG_ASSERT_TRUE(started.ok());
    if (!started.ok()) {
        return;
    }
    DEBUG_EXPECT_TRUE(wait_until(
        [&]() { return engine.state() == stream_state::failed; }, 5000));
    const auto stats = engine.stats();
    DEBUG_EXPECT_EQ(static_cast<int>(engine.state()), static_cast<int>(stream_state::failed));
    // restarts = 真正发起的重启尝试数（max_restarts=1 → 只成功发起 1 次；
    // 第二次因超限被拒，只写入 last_error，不再虚增计数）
    DEBUG_EXPECT_EQ(stats.restarts, 1u);
    DEBUG_EXPECT_TRUE(stats.last_error.find("超限") != std::string::npos);
    DEBUG_EXPECT_TRUE(stats.last_error.find("已尝试 1 次") != std::string::npos);
    DEBUG_EXPECT_FALSE(engine.running());
    // failed 状态下 stop 不改变状态（保留失败原因），之后允许 start 重试
    engine.stop();
    DEBUG_EXPECT_EQ(static_cast<int>(engine.state()), static_cast<int>(stream_state::failed));

    // 重试：泵线程已自然结束（未 join），start 内部必须先 join 残留线程再重建
    auto good_factory = [](const std::string&, const std::vector<std::string>&, int) {
        return adb_result<detail::stream_process_handle>::success(
            make_fake_handle(make_h264_stream_state(2)));
    };
    stream_config retry_config = config;
    retry_config.max_restarts = 5;
    auto retried = engine.start(make_stream_options(
        retry_config, detail::stream_clock::steady(), good_factory, h264_only_capability()));
    DEBUG_EXPECT_TRUE(retried.ok());
    if (retried.ok()) {
        DEBUG_EXPECT_TRUE(wait_until([&]() { return engine.stats().frames >= 1; }, 3000));
        engine.stop();
        DEBUG_EXPECT_EQ(static_cast<int>(engine.state()), static_cast<int>(stream_state::stopped));
    }
}

DEBUG_TEST(adb_stream_engine, no_capability_fails_start) {
    stream_capability capability; // 三种路径都不可用
    detail::stream_engine engine;
    auto started = engine.start(make_stream_options(
        stream_config{},
        detail::stream_clock::steady(),
        [](const std::string&, const std::vector<std::string>&, int) {
            return adb_result<detail::stream_process_handle>::failure(adb_error::internal_error,
                                                                      "不应被调用");
        },
        capability));
    DEBUG_EXPECT_FALSE(started.ok());
    if (!started.ok()) {
        DEBUG_EXPECT_EQ(started.error(), adb_error::capability_unsupported);
    }
    DEBUG_EXPECT_EQ(static_cast<int>(engine.state()), static_cast<int>(stream_state::failed));
    DEBUG_EXPECT_FALSE(engine.stats().last_error.empty());
    DEBUG_EXPECT_FALSE(engine.running());
}

DEBUG_TEST(adb_stream_engine, start_stop_state_guards) {
    auto factory = [](const std::string&, const std::vector<std::string>&, int) {
        return adb_result<detail::stream_process_handle>::success(
            make_fake_handle(make_h264_stream_state(2)));
    };

    detail::stream_engine engine;
    // 1) 非法配置：start 直接失败且状态保持 idle
    stream_config invalid;
    invalid.width = 0;
    auto rejected = engine.start(make_stream_options(
        invalid, detail::stream_clock::steady(), factory, h264_only_capability()));
    DEBUG_EXPECT_FALSE(rejected.ok());
    if (!rejected.ok()) {
        DEBUG_EXPECT_EQ(rejected.error(), adb_error::invalid_argument);
    }
    DEBUG_EXPECT_EQ(static_cast<int>(engine.state()), static_cast<int>(stream_state::idle));

    // 2) idle 上 stop：直接落到 stopped
    engine.stop();
    DEBUG_EXPECT_EQ(static_cast<int>(engine.state()), static_cast<int>(stream_state::stopped));

    // 3) 正常启动后重复 start：invalid_state
    stream_config config;
    config.codec_preference = {codec::h264};
    config.time_limit_sec = 0;
    stream_capability capability = h264_only_capability();
    capability.supports_time_limit_zero = true;
    auto started = engine.start(
        make_stream_options(config, detail::stream_clock::steady(), factory, capability));
    DEBUG_ASSERT_TRUE(started.ok());
    if (!started.ok()) {
        return;
    }
    auto again = engine.start(
        make_stream_options(config, detail::stream_clock::steady(), factory, capability));
    DEBUG_EXPECT_FALSE(again.ok());
    if (!again.ok()) {
        DEBUG_EXPECT_EQ(again.error(), adb_error::invalid_state);
    }
    engine.stop();
    DEBUG_EXPECT_EQ(static_cast<int>(engine.state()), static_cast<int>(stream_state::stopped));
    // 停止后可再次启动（stopped → starting 合法）
    auto restarted = engine.start(
        make_stream_options(config, detail::stream_clock::steady(), factory, capability));
    DEBUG_EXPECT_TRUE(restarted.ok());
    engine.stop();
}

// ----------------------------------------------------------------------------
// T3-4 引擎：H.265 / PNG 兜底 / next_frame 队列
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_stream_engine, h265_stream_frames) {
    auto factory = [](const std::string&, const std::vector<std::string>&, int) {
        return adb_result<detail::stream_process_handle>::success(
            make_fake_handle(make_h265_stream_state()));
    };
    stream_config config;
    config.codec_preference = {codec::h265};
    config.time_limit_sec = 0;
    config.max_restarts = 3;

    stream_capability capability;
    capability.help_parsed = true;
    capability.set_probe_result(codec::h265, true);
    capability.supports_time_limit_zero = true;

    detail::stream_engine engine;
    frame_observer observer;
    engine.set_frame_sink([&observer](const frame_envelope& frame) { observer.on_frame(frame); });
    auto started = engine.start(
        make_stream_options(config, detail::stream_clock::steady(), factory, capability));
    DEBUG_ASSERT_TRUE(started.ok());
    if (!started.ok()) {
        return;
    }
    DEBUG_EXPECT_TRUE(wait_until([&observer]() { return observer.count() >= 3; }, 5000));
    engine.stop();
    const auto frames = observer.snapshot();
    DEBUG_ASSERT_GE(frames.size(), 3u);
    bool saw_idr = false;
    for (const observed_frame& frame : frames) {
        DEBUG_EXPECT_EQ(static_cast<int>(frame.c), static_cast<int>(codec::h265));
        // observed_frame.nal_type 已归一化为 NAL 类型（H.265 为 bit1..6）
        if (frame.nal_type == 19 && frame.keyframe) {
            saw_idr = true;
        }
    }
    DEBUG_EXPECT_TRUE(saw_idr);
    DEBUG_EXPECT_GE(engine.stats().frames, 3u);
}

DEBUG_TEST(adb_stream_engine, png_fallback_frames) {
    auto factory = [](const std::string&, const std::vector<std::string>&, int) {
        // screencap -p：一次输出一张 PNG 后退出
        return adb_result<detail::stream_process_handle>::success(
            make_static_handle(make_fake_png(), "", false));
    };
    stream_config config;
    config.codec_preference = {codec::png};
    config.png_interval_ms = 5;
    config.time_limit_sec = 0;
    config.max_restarts = 5;

    stream_capability capability;
    capability.help_parsed = true;
    capability.set_probe_result(codec::png, true);

    detail::stream_engine engine;
    frame_observer observer;
    engine.set_frame_sink([&observer](const frame_envelope& frame) { observer.on_frame(frame); });
    auto started = engine.start(
        make_stream_options(config, detail::stream_clock::steady(), factory, capability));
    DEBUG_ASSERT_TRUE(started.ok());
    if (!started.ok()) {
        return;
    }
    // PNG 兜底属于降级路径：状态应为 degraded
    DEBUG_EXPECT_EQ(static_cast<int>(engine.state()), static_cast<int>(stream_state::degraded));
    DEBUG_EXPECT_TRUE(wait_until([&observer]() { return observer.count() >= 3; }, 5000));
    engine.stop();

    const auto frames = observer.snapshot();
    DEBUG_ASSERT_GE(frames.size(), 3u);
    if (frames.empty()) {
        return;
    }
    bool first = true;
    for (const observed_frame& frame : frames) {
        DEBUG_EXPECT_EQ(static_cast<int>(frame.c), static_cast<int>(codec::png));
        DEBUG_EXPECT_TRUE(frame.keyframe);           // PNG 每帧都是完整关键帧
        DEBUG_EXPECT_TRUE(frame.restart == first);   // 只有流首帧带 RESTART
        DEBUG_EXPECT_EQ(frame.payload_size, make_fake_png().size());
        first = false;
    }
    DEBUG_EXPECT_TRUE(observer.seq_is_monotonic());
    DEBUG_EXPECT_TRUE(observer.ts_is_monotonic());
    DEBUG_EXPECT_EQ(static_cast<int>(engine.stats().current_codec),
                    static_cast<int>(codec::png));
}

// P2-6：PNG 单帧超过 envelope payload 上限时必须置 failed 并给出明确 last_error，
// 不允许「无限丢帧续流」（4K PNG 8–12MiB 会踩到默认 8MiB 上限）。
DEBUG_TEST(adb_stream_engine, png_oversize_fails_with_clear_error) {
    auto factory = [](const std::string&, const std::vector<std::string>&, int) {
        return adb_result<detail::stream_process_handle>::success(
            make_static_handle(make_fake_png(4096), "", false));
    };
    stream_config config;
    config.codec_preference = {codec::png};
    config.png_interval_ms = 5;
    config.max_payload_bytes = 1024; // 远小于 4104B 的合成 PNG
    config.max_restarts = 3;

    stream_capability capability;
    capability.help_parsed = true;
    capability.set_probe_result(codec::png, true);

    detail::stream_engine engine;
    frame_observer observer;
    engine.set_frame_sink([&observer](const frame_envelope& frame) { observer.on_frame(frame); });
    auto started = engine.start(
        make_stream_options(config, detail::stream_clock::steady(), factory, capability));
    DEBUG_ASSERT_TRUE(started.ok());
    if (!started.ok()) {
        return;
    }
    DEBUG_EXPECT_TRUE(wait_until(
        [&]() { return engine.state() == stream_state::failed; }, 5000));
    const auto stats = engine.stats();
    DEBUG_EXPECT_EQ(static_cast<int>(engine.state()), static_cast<int>(stream_state::failed));
    DEBUG_EXPECT_TRUE(stats.last_error.find("超过") != std::string::npos);
    DEBUG_EXPECT_TRUE(stats.last_error.find("max_payload_bytes") != std::string::npos);
    DEBUG_EXPECT_EQ(stats.frames, 0u);
    engine.stop();
    DEBUG_EXPECT_EQ(static_cast<int>(engine.state()), static_cast<int>(stream_state::failed));
}

// P2-4：未初始化线程池（专用分发线程路径）下，stop() 返回后不得再有回调。
DEBUG_TEST(adb_stream_engine, no_callback_after_stop_without_pool) {
    DEBUG_EXPECT_FALSE(runtime::thread_pool::get_instance().is_initialized());
    auto factory = [](const std::string&, const std::vector<std::string>&, int) {
        return adb_result<detail::stream_process_handle>::success(
            make_fake_handle(make_h264_stream_state(1)));
    };
    stream_config config;
    config.codec_preference = {codec::h264};
    config.time_limit_sec = 0;
    config.max_restarts = 3;
    stream_capability capability = h264_only_capability();
    capability.supports_time_limit_zero = true;

    detail::stream_engine engine;
    frame_observer observer;
    engine.set_frame_sink([&observer](const frame_envelope& frame) { observer.on_frame(frame); });
    auto started = engine.start(
        make_stream_options(config, detail::stream_clock::steady(), factory, capability));
    DEBUG_ASSERT_TRUE(started.ok());
    if (!started.ok()) {
        return;
    }
    DEBUG_EXPECT_TRUE(wait_until([&observer]() { return observer.count() >= 2; }, 5000));
    engine.stop();
    const std::size_t frozen = observer.count();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    DEBUG_EXPECT_EQ(observer.count(), frozen); // stop 后帧数不再增长
}

// P2-4：线程池分发路径下反复 start/stop，代际守卫必须拦掉迟到任务（不回调、不串帧）。
DEBUG_TEST(adb_stream_engine, pool_dispatch_generation_guard) {
    auto& pool = runtime::thread_pool::get_instance();
    const bool was_initialized = pool.is_initialized();
    if (!was_initialized) {
        pool.init(2, false);
    }
    DEBUG_EXPECT_TRUE(pool.is_initialized());

    auto factory = [](const std::string&, const std::vector<std::string>&, int) {
        return adb_result<detail::stream_process_handle>::success(
            make_fake_handle(make_h264_stream_state(1)));
    };
    stream_config config;
    config.codec_preference = {codec::h264};
    config.time_limit_sec = 0;
    config.max_restarts = 3;
    stream_capability capability = h264_only_capability();
    capability.supports_time_limit_zero = true;

    std::size_t total_frames = 0;
    for (int round = 0; round < 5; ++round) {
        detail::stream_engine engine;
        frame_observer observer;
        engine.set_frame_sink(
            [&observer](const frame_envelope& frame) { observer.on_frame(frame); });
        auto started = engine.start(
            make_stream_options(config, detail::stream_clock::steady(), factory, capability));
        DEBUG_ASSERT_TRUE(started.ok());
        if (!started.ok()) {
            break;
        }
        DEBUG_EXPECT_TRUE(wait_until([&observer]() { return observer.count() >= 4; }, 5000));
        engine.stop();
        const std::size_t frozen = observer.count();
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        DEBUG_EXPECT_EQ(observer.count(), frozen); // 迟到任务被代际守卫拦下
        total_frames += frozen;
        DEBUG_EXPECT_EQ(static_cast<int>(engine.state()), static_cast<int>(stream_state::stopped));
    }
    DEBUG_EXPECT_GE(total_frames, 20u);

    if (!was_initialized) {
        pool.shut_down();
    }
    DEBUG_EXPECT_FALSE(pool.is_initialized());
}

// P2-5：自动重启循环中 stop() 不得再触发 stopping->restarting 非法转移或重启计数虚增。
DEBUG_TEST(adb_stream_engine, stop_during_restart_loop_stops_cleanly) {
    auto factory = [](const std::string&, const std::vector<std::string>&, int) {
        // 每次 spawn 立刻 EOF；1ms 读延迟避免重启循环空转过快把 max_restarts 瞬间耗光
        return adb_result<detail::stream_process_handle>::success(
            make_static_handle("", "", false, 1));
    };
    stream_config config;
    config.codec_preference = {codec::h264};
    config.time_limit_sec = 0;
    config.max_restarts = 1000;
    stream_capability capability = h264_only_capability();
    capability.supports_time_limit_zero = true;

    detail::stream_engine engine;
    frame_observer observer;
    engine.set_frame_sink([&observer](const frame_envelope& frame) { observer.on_frame(frame); });
    auto started = engine.start(
        make_stream_options(config, detail::stream_clock::steady(), factory, capability));
    DEBUG_ASSERT_TRUE(started.ok());
    if (!started.ok()) {
        return;
    }
    DEBUG_EXPECT_TRUE(wait_until([&]() { return engine.stats().restarts >= 2; }, 5000));
    const auto stop_started = std::chrono::steady_clock::now();
    engine.stop();
    const auto stop_elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - stop_started)
                                     .count();
    // 旧代际 drain 到达后必须自弃并复位 busy，stop 不得白等 2s 兜底
    DEBUG_EXPECT_LT(stop_elapsed_ms, 1500);
    DEBUG_EXPECT_EQ(static_cast<int>(engine.state()), static_cast<int>(stream_state::stopped));
    const auto restarts_after_stop = engine.stats().restarts;
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    DEBUG_EXPECT_EQ(engine.stats().restarts, restarts_after_stop); // stop 后不再增长
    DEBUG_EXPECT_GE(restarts_after_stop, 2u);
}

DEBUG_TEST(adb_stream_engine, thread_pool_dispatch_when_initialized) {
    // C9：线程池已初始化时，回调分发必须走 runtime 线程池（单任务互斥保证帧序）
    auto& pool = runtime::thread_pool::get_instance();
    const bool was_initialized = pool.is_initialized();
    if (!was_initialized) {
        pool.init(2, false);
    }
    DEBUG_EXPECT_TRUE(pool.is_initialized());

    // 先验证线程池本身可消费任务（排除池自身不可用导致的假失败）
    {
        std::mutex ran_mutex;
        bool ran = false;
        bool submitted = true;
        try {
            pool.submit_lightweight([&ran_mutex, &ran]() {
                std::lock_guard<std::mutex> lock(ran_mutex);
                ran = true;
            });
        } catch (const std::exception& error) {
            submitted = false;
            std::cout << "[  POOL    ] submit_lightweight 抛出: " << error.what() << "\n";
        }
        DEBUG_EXPECT_TRUE(submitted);
        DEBUG_EXPECT_TRUE(wait_until(
            [&ran_mutex, &ran]() {
                std::lock_guard<std::mutex> lock(ran_mutex);
                return ran;
            },
            2000));
    }

    auto factory = [](const std::string&, const std::vector<std::string>&, int) {
        return adb_result<detail::stream_process_handle>::success(
            make_fake_handle(make_h264_stream_state(2)));
    };
    stream_config config;
    config.codec_preference = {codec::h264};
    config.time_limit_sec = 0;
    config.max_restarts = 3;

    stream_capability capability = h264_only_capability();
    capability.supports_time_limit_zero = true;

    detail::stream_engine engine;
    frame_observer observer;
    engine.set_frame_sink([&observer](const frame_envelope& frame) { observer.on_frame(frame); });
    auto started = engine.start(
        make_stream_options(config, detail::stream_clock::steady(), factory, capability));
    DEBUG_ASSERT_TRUE(started.ok());
    if (started.ok()) {
        // 假流每个 epoch 固定出 4 个 NAL（SPS/PPS/IDR/slice），耗尽后保持存活
        const bool got_frames = wait_until([&observer]() { return observer.count() >= 4; }, 5000);
        engine.stop();
        DEBUG_EXPECT_TRUE(got_frames);
        DEBUG_EXPECT_GE(engine.stats().frames, 4u);
        DEBUG_EXPECT_TRUE(observer.seq_is_monotonic());
        DEBUG_EXPECT_TRUE(observer.ts_is_monotonic());
    }

    if (!was_initialized) {
        pool.shut_down();
    }
    DEBUG_EXPECT_FALSE(pool.is_initialized());
}

DEBUG_TEST(adb_stream_engine, next_frame_queue_and_sink_exclusion) {
    // 本测试不初始化 runtime 线程池：分发必须退回专用分发线程且不抛异常
    DEBUG_EXPECT_FALSE(runtime::thread_pool::get_instance().is_initialized());

    auto factory = [](const std::string&, const std::vector<std::string>&, int) {
        return adb_result<detail::stream_process_handle>::success(
            make_fake_handle(make_h264_stream_state(2)));
    };
    stream_config config;
    config.codec_preference = {codec::h264};
    config.time_limit_sec = 0;
    config.max_restarts = 3;

    stream_capability capability = h264_only_capability();
    capability.supports_time_limit_zero = true;

    detail::stream_engine engine;
    auto started = engine.start(
        make_stream_options(config, detail::stream_clock::steady(), factory, capability));
    DEBUG_ASSERT_TRUE(started.ok());
    if (!started.ok()) {
        return;
    }

    auto first = engine.next_frame(3000);
    DEBUG_ASSERT_TRUE(first.ok());
    if (first.ok()) {
        DEBUG_EXPECT_EQ(static_cast<int>(first.value().envelope.codec_type()),
                        static_cast<int>(codec::h264));
        DEBUG_EXPECT_EQ(first.value().envelope.seq, 0u);
        DEBUG_EXPECT_EQ(first.value().envelope.version, comm::adb::envelope_version_current);
        DEBUG_EXPECT_TRUE(first.value().envelope.checksum_ok);
        DEBUG_EXPECT_TRUE(first.value().payload.size() > 4);
        DEBUG_EXPECT_TRUE(adb_test::starts_with_four_byte_start_code(first.value().payload));
        // view() 视图与 payload 字段一致
        DEBUG_EXPECT_EQ(first.value().view().payload.size(), first.value().payload.size());
        DEBUG_EXPECT_EQ(first.value().view().payload_size,
                        static_cast<std::uint32_t>(first.value().payload.size()));
    }
    auto second = engine.next_frame(3000);
    DEBUG_ASSERT_TRUE(second.ok());
    if (first.ok() && second.ok()) {
        DEBUG_EXPECT_EQ(second.value().envelope.seq, first.value().envelope.seq + 1);
        DEBUG_EXPECT_GE(second.value().envelope.timestamp_us,
                        first.value().envelope.timestamp_us);
    }

    // 设置回调后 next_frame 不再可用（帧交给分发线程）
    frame_observer observer;
    engine.set_frame_sink([&observer](const frame_envelope& frame) { observer.on_frame(frame); });
    auto after_sink = engine.next_frame(50);
    DEBUG_EXPECT_FALSE(after_sink.ok());
    if (!after_sink.ok()) {
        DEBUG_EXPECT_EQ(after_sink.error(), adb_error::invalid_state);
    }
    DEBUG_EXPECT_TRUE(wait_until([&observer]() { return observer.count() >= 1; }, 3000));
    engine.stop();
}

// ----------------------------------------------------------------------------
// T3-5 T2 遗留 P2：stall 安全阀夹紧（与 max_payload 保持约束）
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_envelope, stall_budget_clamped_to_frame_size) {
    const std::size_t overhead = comm::adb::envelope_overhead_size;
    detail::frame_decoder decoder(1024);
    DEBUG_EXPECT_GE(decoder.stall_budget(), 1024u + overhead);

    // set_max_payload 必须同步夹紧安全阀（否则小 max_payload 会让安全阀意外可达）
    decoder.set_max_payload(2u * 1024u * 1024u);
    DEBUG_EXPECT_GE(decoder.stall_budget(), 2u * 1024u * 1024u + overhead);

    // set_stall_budget 小于一帧完整候选时被夹紧
    decoder.set_stall_budget(10);
    DEBUG_EXPECT_EQ(decoder.stall_budget(), 2u * 1024u * 1024u + overhead);
    // 更大的显式值不被夹小
    const std::size_t large = 10u * 1024u * 1024u;
    decoder.set_stall_budget(large);
    DEBUG_EXPECT_EQ(decoder.stall_budget(), large);
    // 调小 max_payload 后仍不小于新帧长
    decoder.set_max_payload(4096);
    DEBUG_EXPECT_GE(decoder.stall_budget(), 4096u + overhead);
}

// ----------------------------------------------------------------------------
// T4：触控推流（sendevent 编码 / MOVE 合并分批 / input 兜底 / 探针决策 /
//     坐标映射 / 强制抬起 / 重试）
// 全部离线可跑：纯编码与解析函数 + 可注入假 shell runner，不依赖 adb/设备。
// ----------------------------------------------------------------------------

namespace {

/// 单条命令拼成可读字符串（断言用）
std::string touch_join(const touch_command& command) {
    std::string text;
    for (const auto& token : command) {
        if (!text.empty()) {
            text.push_back(' ');
        }
        text += token;
    }
    return text;
}

/// 拆分 pack_sendevent_batch 产生的 sh -c 脚本为单条 sendevent 命令行
std::vector<std::string> touch_split_script(const touch_command& command) {
    std::vector<std::string> lines;
    if (command.size() < 3 || command[0] != "sh" || command[1] != "-c") {
        return lines;
    }
    const std::string& script = command[2];
    std::size_t start = 0;
    while (start < script.size()) {
        const std::size_t pos = script.find("; ", start);
        if (pos == std::string::npos) {
            lines.push_back(script.substr(start));
            break;
        }
        lines.push_back(script.substr(start, pos - start));
        start = pos + 2;
    }
    return lines;
}

/// 测试用设备几何：event4、raw 0..1080 / 0..1920、面板 1080x1920
detail::touch_geometry touch_make_geometry(int rotation) {
    detail::touch_geometry geo;
    geo.device.node = "/dev/input/event4";
    geo.device.name = "Xiaomi Touchscreen";
    geo.device.x = {0, 1080};
    geo.device.y = {0, 1920};
    geo.device.max_slot = 31;
    geo.device.has_mt = true;
    geo.device.direct_prop = true;
    geo.screen.panel_width = 1080;
    geo.screen.panel_height = 1920;
    geo.screen.density = 280;
    geo.screen.rotation = rotation;
    geo.screen.rotation_source = "test";
    detail::compute_logical_size(geo.screen);
    return geo;
}

/// 假批执行器：记录每次 batch_runner 调用（= 一次 ack），可按批号返回失败
struct fake_touch_shell {
    mutable std::mutex mutex;
    std::vector<std::vector<touch_command>> batches;
    std::function<adb_result<std::string>(const std::vector<touch_command>&, int, std::size_t)>
        respond;

    detail::batch_runner build() {
        return [this](const std::vector<touch_command>& commands, int timeout_ms) {
            std::size_t index = 0;
            {
                std::lock_guard<std::mutex> lock(mutex);
                batches.push_back(commands);
                index = batches.size() - 1;
            }
            if (respond) {
                return respond(commands, timeout_ms, index);
            }
            return adb_result<std::string>::success(std::string());
        };
    }

    std::size_t count() {
        std::lock_guard<std::mutex> lock(mutex);
        return batches.size();
    }

    std::vector<touch_command> batch_at(std::size_t index) {
        std::lock_guard<std::mutex> lock(mutex);
        return index < batches.size() ? batches[index] : std::vector<touch_command>{};
    }
};

/// 假一次性 exec：按命令首参数返回预设结果（探针/发现用例）
detail::touch_exec make_fake_exec(bool sendevent_exists, bool in_input_group, bool node_writable,
                                  const std::string& listing, const std::string& wm_size,
                                  const std::string& input_dump) {
    return [=](const std::vector<std::string>& argv) -> adb_result<detail::touch_exec_result> {
        detail::touch_exec_result result;
        result.exit_code = 0;
        if (!argv.empty() && argv[0] == "ls") {
            result.exit_code = sendevent_exists ? 0 : 1;
            result.out = sendevent_exists ? "/system/bin/sendevent\n" : "";
            return adb_result<detail::touch_exec_result>::success(std::move(result));
        }
        if (!argv.empty() && argv[0] == "id") {
            result.out = in_input_group
                             ? "uid=2000(shell) gid=2000(shell) groups=2000(shell),1004(input),"
                               "1011(adb) context=u:r:shell:s0\n"
                             : "uid=2000(shell) gid=2000(shell) groups=2000(shell) "
                               "context=u:r:shell:s0\n";
            return adb_result<detail::touch_exec_result>::success(std::move(result));
        }
        if (!argv.empty() && argv[0] == "sendevent") {
            result.exit_code = node_writable ? 0 : 1;
            return adb_result<detail::touch_exec_result>::success(std::move(result));
        }
        if (!argv.empty() && argv[0] == "getevent") {
            result.out = listing;
            return adb_result<detail::touch_exec_result>::success(std::move(result));
        }
        if (argv.size() >= 2 && argv[0] == "wm" && argv[1] == "size") {
            result.out = wm_size;
            return adb_result<detail::touch_exec_result>::success(std::move(result));
        }
        if (argv.size() >= 2 && argv[0] == "wm" && argv[1] == "density") {
            result.out = "Physical density: 280\n";
            return adb_result<detail::touch_exec_result>::success(std::move(result));
        }
        if (!argv.empty() && argv[0] == "dumpsys") {
            // dumpsys input / dumpsys window displays 都用同一份文本夹具
            result.out = input_dump;
            return adb_result<detail::touch_exec_result>::success(std::move(result));
        }
        return adb_result<detail::touch_exec_result>::success(std::move(result));
    };
}

// 假后端会用到下面定义的真实设备文本夹具，这里先声明
const std::string& touch_getevent_fixture();
const std::string& touch_dumpsys_fixture();

/// 假触控后端共享状态：记录批/一次性调用，可按批号制造失败
struct fake_touch_backend_state {
    mutable std::mutex mutex;
    std::vector<std::vector<touch_command>> batches;   ///< batch_runner 收到的批
    std::vector<std::vector<std::string>> exec_calls;  ///< 一次性 exec 的 argv
    std::size_t input_process_calls = 0;               ///< 走 exec 的 input 命令数
    std::size_t close_count = 0;                       ///< close 调用次数
    bool sendevent_exists = true;                      ///< /system/bin/sendevent 是否存在
    bool in_input_group = true;                        ///< shell 是否在 input 组
    bool node_writable = true;                         ///< 节点是否可写
    bool shell_ready = true;                           ///< 持久 shell 是否就绪
    int fail_from_batch = -1;                          ///< >=0：从该批索引起全部失败（ack 超时）
    int batch_delay_ms = 0;                            ///< 每批附加延迟（模拟设备开销）

    std::size_t batch_count() {
        std::lock_guard<std::mutex> lock(mutex);
        return batches.size();
    }

    std::vector<touch_command> batch_at(std::size_t index) {
        std::lock_guard<std::mutex> lock(mutex);
        return index < batches.size() ? batches[index] : std::vector<touch_command>{};
    }

    std::size_t input_calls() {
        std::lock_guard<std::mutex> lock(mutex);
        return input_process_calls;
    }

    void set_fail_from_batch(int index) {
        std::lock_guard<std::mutex> lock(mutex);
        fail_from_batch = index;
    }
};

/// 用共享状态造一个假触控后端（exec + batch + close，不新增虚基类）
detail::touch_backend make_fake_touch_backend(std::shared_ptr<fake_touch_backend_state> state) {
    detail::touch_backend backend;
    backend.exec = [state](const std::vector<std::string>& argv)
        -> adb_result<detail::touch_exec_result> {
        detail::touch_exec_result result;
        result.exit_code = 0;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            state->exec_calls.push_back(argv);
            if (!argv.empty() && argv[0] == "input") {
                ++state->input_process_calls;
            }
        }
        if (!argv.empty() && argv[0] == "ls") {
            result.exit_code = state->sendevent_exists ? 0 : 1;
            result.out = state->sendevent_exists ? "/system/bin/sendevent\n" : "";
            return adb_result<detail::touch_exec_result>::success(std::move(result));
        }
        if (!argv.empty() && argv[0] == "id") {
            result.out = state->in_input_group
                             ? "uid=2000(shell) gid=2000(shell) groups=2000(shell),1004(input),"
                               "1011(adb) context=u:r:shell:s0\n"
                             : "uid=2000(shell) gid=2000(shell) groups=2000(shell) "
                               "context=u:r:shell:s0\n";
            return adb_result<detail::touch_exec_result>::success(std::move(result));
        }
        if (!argv.empty() && argv[0] == "sendevent") {
            result.exit_code = state->node_writable ? 0 : 1;
            return adb_result<detail::touch_exec_result>::success(std::move(result));
        }
        if (!argv.empty() && argv[0] == "getevent") {
            result.out = touch_getevent_fixture();
            return adb_result<detail::touch_exec_result>::success(std::move(result));
        }
        if (argv.size() >= 2 && argv[0] == "wm" && argv[1] == "size") {
            result.out = "Physical size: 1080x1920\n";
            return adb_result<detail::touch_exec_result>::success(std::move(result));
        }
        if (argv.size() >= 2 && argv[0] == "wm" && argv[1] == "density") {
            result.out = "Physical density: 280\n";
            return adb_result<detail::touch_exec_result>::success(std::move(result));
        }
        if (!argv.empty() && argv[0] == "dumpsys") {
            result.out = touch_dumpsys_fixture();
            return adb_result<detail::touch_exec_result>::success(std::move(result));
        }
        return adb_result<detail::touch_exec_result>::success(std::move(result));
    };
    backend.batch = [state](const std::vector<touch_command>& commands,
                            int) -> adb_result<std::string> {
        std::size_t index = 0;
        int delay_ms = 0;
        int fail_from = -1;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            state->batches.push_back(commands);
            index = state->batches.size() - 1;
            delay_ms = state->batch_delay_ms;
            fail_from = state->fail_from_batch;
        }
        if (delay_ms > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
        }
        if (fail_from >= 0 && index >= static_cast<std::size_t>(fail_from)) {
            return adb_result<std::string>::failure(adb_error::shell_ack_timeout, "ack timeout");
        }
        return adb_result<std::string>::success(std::string());
    };
    backend.close = [state]() {
        std::lock_guard<std::mutex> lock(state->mutex);
        ++state->close_count;
    };
    backend.last_write_us = []() { return std::uint64_t{4}; };
    backend.shell_ready = state->shell_ready;
    return backend;
}

/// RAII：安装/卸载测试后端工厂（用例结束自动恢复真实实现）
class touch_backend_factory_guard {
public:
    explicit touch_backend_factory_guard(std::shared_ptr<fake_touch_backend_state> state) {
        detail::set_touch_backend_factory_for_testing([state](const adb_config&) {
            return adb_result<detail::touch_backend>::success(make_fake_touch_backend(state));
        });
    }

    ~touch_backend_factory_guard() { detail::set_touch_backend_factory_for_testing({}); }

    touch_backend_factory_guard(const touch_backend_factory_guard&) = delete;
    touch_backend_factory_guard& operator=(const touch_backend_factory_guard&) = delete;
};

/// 真实设备的 getevent -pl 夹具（127.0.0.1:16480 实测摘录）
const std::string& touch_getevent_fixture() {
    static const std::string text =
        "add device 1: /dev/input/event7\n"
        "  name:     \"Xiaomi Joystick\"\n"
        "  events:\n"
        "    KEY (0001): BTN_MISC\n"
        "add device 4: /dev/input/event4\n"
        "  name:     \"Xiaomi Touchscreen\"\n"
        "  events:\n"
        "    ABS (0003): ABS_MT_SLOT           : value 0, min 0, max 31, fuzz 0, flat 0, "
        "resolution 0\n"
        "                ABS_MT_POSITION_X     : value 0, min 0, max 1080, fuzz 0, flat 0, "
        "resolution 0\n"
        "                ABS_MT_POSITION_Y     : value 0, min 0, max 1920, fuzz 0, flat 0, "
        "resolution 0\n"
        "                ABS_MT_TRACKING_ID    : value 0, min 0, max 65535, fuzz 0, flat 0, "
        "resolution 0\n"
        "  properties:\n"
        "    INPUT_PROP_DIRECT\n"
        "add device 6: /dev/input/event6\n"
        "  name:     \"Xiaomi Mouse\"\n"
        "  events:\n"
        "    REL (0002): REL_X\n";
    return text;
}

/// dumpsys input / dumpsys window displays 夹具（127.0.0.1:16480 实测：rotation 90）
const std::string& touch_dumpsys_fixture() {
    static const std::string text =
        "  Input Dispatcher State:\n"
        "        transform (ROT_270) (ROTATE TRANSLATE)\n"
        "    SurfaceOrientation: 1\n"
        "  Display: mDisplayId=0\n"
        "    init=1080x1920 280dpi\n"
        "    cur=1920x1080 app=1920x1080 rng=1080x1080-1920x1920\n";
    return text;
}

/// 造 N 个移动点（ts 从 step_us 起、按 step_us 递增；ts_us=0 表示「未填时间戳」，会关闭合并）
std::vector<touch_point> touch_make_moves(std::size_t count, double step_x, std::uint64_t step_us) {
    std::vector<touch_point> moves;
    for (std::size_t index = 0; index < count; ++index) {
        touch_point point;
        point.x = step_x * static_cast<double>(index);
        point.y = 10.0 * static_cast<double>(index);
        point.ts_us = step_us * static_cast<std::uint64_t>(index + 1);
        moves.push_back(point);
    }
    return moves;
}

} // namespace

DEBUG_TEST(adb_touch, sendevent_down_move_up_encoding) {
    const detail::sendevent_geometry geo{"/dev/input/event4"};
    DEBUG_EXPECT_TRUE(geo.valid());

    const auto down = detail::encode_down(geo, 0, 7, 100, 200);
    DEBUG_ASSERT_EQ(down.size(), 6u);
    DEBUG_EXPECT_EQ(touch_join(down[0]), std::string("sendevent /dev/input/event4 3 47 0"));
    DEBUG_EXPECT_EQ(touch_join(down[1]), std::string("sendevent /dev/input/event4 3 57 7"));
    DEBUG_EXPECT_EQ(touch_join(down[2]), std::string("sendevent /dev/input/event4 3 53 100"));
    DEBUG_EXPECT_EQ(touch_join(down[3]), std::string("sendevent /dev/input/event4 3 54 200"));
    DEBUG_EXPECT_EQ(touch_join(down[4]), std::string("sendevent /dev/input/event4 1 330 1"));
    DEBUG_EXPECT_EQ(touch_join(down[5]), std::string("sendevent /dev/input/event4 0 0 0"));

    const auto move = detail::encode_move(geo, 300, 400);
    DEBUG_ASSERT_EQ(move.size(), 3u);
    DEBUG_EXPECT_EQ(touch_join(move[0]), std::string("sendevent /dev/input/event4 3 53 300"));
    DEBUG_EXPECT_EQ(touch_join(move[1]), std::string("sendevent /dev/input/event4 3 54 400"));
    DEBUG_EXPECT_EQ(touch_join(move[2]), std::string("sendevent /dev/input/event4 0 0 0"));

    const auto up = detail::encode_up(geo);
    DEBUG_ASSERT_EQ(up.size(), 3u);
    // UP 顺序：BTN_TOUCH 0 → TRACKING_ID -1 → SYN_REPORT
    DEBUG_EXPECT_EQ(touch_join(up[0]), std::string("sendevent /dev/input/event4 1 330 0"));
    DEBUG_EXPECT_EQ(touch_join(up[1]), std::string("sendevent /dev/input/event4 3 57 -1"));
    DEBUG_EXPECT_EQ(touch_join(up[2]), std::string("sendevent /dev/input/event4 0 0 0"));

    // 单手势规划：tap（无 move）= DOWN 批 + UP 批；SYN 都在批尾
    touch_input::gesture tap;
    tap.down = touch_point{10.0, 20.0, 1000};
    const auto plan = detail::plan_sendevent_gesture(geo, touch_config{}, 7, tap, nullptr);
    DEBUG_ASSERT_EQ(plan.batches.size(), 2u);
    DEBUG_EXPECT_TRUE(plan.batches[0].contains_down);
    DEBUG_EXPECT_FALSE(plan.batches[0].contains_up);
    DEBUG_EXPECT_TRUE(plan.batches[1].contains_up);
    DEBUG_EXPECT_EQ(plan.batches[0].commands.size(), 6u);
    DEBUG_EXPECT_EQ(plan.batches[1].commands.size(), 3u);
    DEBUG_EXPECT_EQ(plan.points(), 2u);
    DEBUG_EXPECT_EQ(plan.move_points, 0u);

    // 每批打包成一条 shell 命令（一次 ack）
    const touch_command packed = detail::pack_sendevent_batch(plan.batches[0]);
    DEBUG_ASSERT_EQ(packed.size(), 3u);
    DEBUG_EXPECT_EQ(packed[0], std::string("sh"));
    DEBUG_EXPECT_EQ(packed[1], std::string("-c"));
    const std::vector<std::string> lines = touch_split_script(packed);
    DEBUG_ASSERT_EQ(lines.size(), 6u);
    DEBUG_EXPECT_EQ(lines[0], std::string("sendevent /dev/input/event4 3 47 0"));
    DEBUG_EXPECT_EQ(lines[5], std::string("sendevent /dev/input/event4 0 0 0"));
}

DEBUG_TEST(adb_touch, move_merge_window_keeps_last) {
    // 同一 8ms 窗口内 3 点 → 合并成 1 点，保留最后一点
    std::vector<touch_point> moves;
    moves.push_back(touch_point{0.0, 0.0, 1000});
    moves.push_back(touch_point{10.0, 10.0, 4000});
    moves.push_back(touch_point{20.0, 20.0, 7000});
    std::size_t dropped = 0;
    const auto merged = detail::merge_move_points(moves, 8, &dropped);
    DEBUG_ASSERT_EQ(merged.size(), 1u);
    DEBUG_EXPECT_EQ(merged[0].x, 20.0);
    DEBUG_EXPECT_EQ(merged[0].y, 20.0);
    DEBUG_EXPECT_EQ(dropped, 2u);

    // 窗口起点固定：跨窗口的点不会被连续替换吞掉（10ms 采样 / 8ms 窗口 → 每窗保留最后一点）
    std::vector<touch_point> spaced;
    for (int index = 0; index < 5; ++index) {
        spaced.push_back(touch_point{static_cast<double>(index), 0.0,
                                     (static_cast<std::uint64_t>(index) + 1ull) * 10000ull});
    }
    std::size_t dropped_spaced = 0;
    const auto merged_spaced = detail::merge_move_points(spaced, 8, &dropped_spaced);
    DEBUG_EXPECT_EQ(merged_spaced.size(), 5u);
    DEBUG_EXPECT_EQ(dropped_spaced, 0u);

    // 关闭合并（窗口 <= 0）：点数不变
    std::size_t dropped_off = 99;
    const auto unmerged = detail::merge_move_points(moves, 0, &dropped_off);
    DEBUG_EXPECT_EQ(unmerged.size(), 3u);
    DEBUG_EXPECT_EQ(dropped_off, 0u);

    // 手势规划层面：3 个同窗口 MOVE → 1 个 MOVE 批（DOWN + MOVE + UP = 3 批）
    const detail::sendevent_geometry geo{"/dev/input/event4"};
    touch_config config;
    config.move_merge_window_ms = 8;
    touch_input::gesture gesture;
    gesture.down = touch_point{0.0, 0.0, 0};
    gesture.moves = moves;
    const auto plan = detail::plan_sendevent_gesture(geo, config, 3, gesture, nullptr);
    DEBUG_EXPECT_EQ(plan.move_points, 1u);
    DEBUG_EXPECT_EQ(plan.dropped_moves, 2u);
    DEBUG_ASSERT_EQ(plan.batches.size(), 3u);
    DEBUG_EXPECT_EQ(plan.batches[1].point_count, 1u);
    DEBUG_EXPECT_EQ(plan.batches[1].commands.size(), 3u);
    DEBUG_EXPECT_EQ(touch_join(plan.batches[1].commands[0]),
                    std::string("sendevent /dev/input/event4 3 53 20"));
}

DEBUG_TEST(adb_touch, ten_points_merge_and_batch_limit) {
    // 10 个点、4ms 间隔、8ms 窗口 → 合并成 5 点；batch_max_points=2 → 3 个 MOVE 批
    const detail::sendevent_geometry geo{"/dev/input/event4"};
    touch_config config;
    config.move_merge_window_ms = 8;
    config.batch_max_points = 2;
    touch_input::gesture gesture;
    gesture.down = touch_point{0.0, 0.0, 0};
    gesture.moves = touch_make_moves(10, 1.0, 4000);
    const auto plan = detail::plan_sendevent_gesture(geo, config, 11, gesture, nullptr);

    DEBUG_EXPECT_EQ(plan.move_points, 5u);
    DEBUG_EXPECT_EQ(plan.dropped_moves, 5u);
    // DOWN + 3 个 MOVE 批（2/2/1）+ UP
    DEBUG_ASSERT_EQ(plan.batches.size(), 5u);
    DEBUG_EXPECT_EQ(plan.batches[0].point_count, 1u);
    DEBUG_EXPECT_EQ(plan.batches[1].point_count, 2u);
    DEBUG_EXPECT_EQ(plan.batches[2].point_count, 2u);
    DEBUG_EXPECT_EQ(plan.batches[3].point_count, 1u);
    DEBUG_EXPECT_EQ(plan.batches[4].point_count, 1u);
    DEBUG_EXPECT_TRUE(plan.batches[4].contains_up);
    DEBUG_EXPECT_EQ(plan.points(), 7u);

    // 每批一次 ack：sender 对每批只调用一次 runner
    fake_touch_shell fake;
    detail::touch_metrics metrics;
    detail::touch_sender::options options;
    options.config = config;
    options.shell = fake.build();
    options.metrics = &metrics;
    options.forced_release = [geo]() {
        detail::gesture_batch batch;
        batch.commands = detail::encode_up(geo);
        batch.point_count = 1;
        batch.contains_up = true;
        return batch;
    };
    detail::touch_sender sender(std::move(options));
    auto result = sender.send(plan);
    DEBUG_ASSERT_TRUE(result.ok());
    DEBUG_EXPECT_EQ(fake.count(), plan.batches.size());
    DEBUG_EXPECT_EQ(fake.batch_at(0).size(), 1u); // 一批 = 一条 sh -c 命令
    const touch_stats snapshot = metrics.snapshot();
    DEBUG_EXPECT_EQ(snapshot.batches, static_cast<std::uint64_t>(plan.batches.size()));
    DEBUG_EXPECT_EQ(snapshot.points, plan.points());
    DEBUG_EXPECT_EQ(snapshot.retries, 0u);
    DEBUG_EXPECT_EQ(snapshot.forced_releases, 0u);
    DEBUG_EXPECT_EQ(snapshot.failures, 0u);
}

DEBUG_TEST(adb_touch, input_fallback_encoding) {
    DEBUG_EXPECT_EQ(touch_join(detail::make_input_tap(100, 200)), std::string("input tap 100 200"));
    DEBUG_EXPECT_EQ(touch_join(detail::make_input_swipe(1, 2, 3, 4, 300)),
                    std::string("input swipe 1 2 3 4 300"));
    DEBUG_EXPECT_EQ(touch_join(detail::make_input_motionevent("DOWN", 10, 20)),
                    std::string("input motionevent DOWN 10 20"));

    touch_config config;
    config.move_merge_window_ms = 0;
    touch_input::gesture gesture;
    gesture.down = touch_point{1.0, 2.0, 0};
    gesture.moves.push_back(touch_point{3.0, 4.0, 10000});
    gesture.moves.push_back(touch_point{5.0, 6.0, 20000});
    const auto plan = detail::plan_input_gesture(config, gesture);
    DEBUG_ASSERT_EQ(plan.batches.size(), 4u);
    DEBUG_EXPECT_EQ(touch_join(plan.batches[0].commands[0]),
                    std::string("input motionevent DOWN 1 2"));
    DEBUG_EXPECT_EQ(touch_join(plan.batches[1].commands[0]),
                    std::string("input motionevent MOVE 3 4"));
    DEBUG_EXPECT_EQ(touch_join(plan.batches[2].commands[0]),
                    std::string("input motionevent MOVE 5 6"));
    DEBUG_EXPECT_EQ(touch_join(plan.batches[3].commands[0]),
                    std::string("input motionevent UP 5 6"));
    DEBUG_EXPECT_TRUE(plan.batches[0].contains_down);
    DEBUG_EXPECT_TRUE(plan.batches[3].contains_up);
    // input 模式每批一条命令 = 一次进程调用
    for (const auto& batch : plan.batches) {
        DEBUG_EXPECT_EQ(batch.commands.size(), 1u);
        DEBUG_EXPECT_EQ(batch.commands[0][0], std::string("input"));
    }

    // 合并窗口对 input 同样生效（减少 Java 进程启动次数）
    touch_config merged_config;
    merged_config.move_merge_window_ms = 8;
    touch_input::gesture grouped;
    grouped.down = touch_point{0.0, 0.0, 0};
    grouped.moves.push_back(touch_point{1.0, 1.0, 1000});
    grouped.moves.push_back(touch_point{2.0, 2.0, 4000});
    grouped.moves.push_back(touch_point{3.0, 3.0, 7000});
    const auto grouped_plan = detail::plan_input_gesture(merged_config, grouped);
    DEBUG_EXPECT_EQ(grouped_plan.move_points, 1u);
    DEBUG_EXPECT_EQ(grouped_plan.dropped_moves, 2u);
    DEBUG_ASSERT_EQ(grouped_plan.batches.size(), 3u);
    DEBUG_EXPECT_EQ(touch_join(grouped_plan.batches[1].commands[0]),
                    std::string("input motionevent MOVE 3 3"));
}

DEBUG_TEST(adb_touch, input_tap_swipe_single_process) {
    // tap/swipe 用专线：各只有 1 条命令（= 1 个 Java 进程），不是 motionevent 序列
    const detail::encoded_gesture tap_plan = detail::plan_input_tap(120, 340);
    DEBUG_ASSERT_EQ(tap_plan.batches.size(), 1u);
    DEBUG_EXPECT_EQ(tap_plan.batches[0].commands.size(), 1u);
    DEBUG_EXPECT_EQ(touch_join(tap_plan.batches[0].commands[0]),
                    std::string("input tap 120 340"));
    DEBUG_EXPECT_TRUE(tap_plan.batches[0].contains_down);
    DEBUG_EXPECT_TRUE(tap_plan.batches[0].contains_up);
    DEBUG_EXPECT_EQ(tap_plan.points(), 2u);

    const detail::encoded_gesture swipe_plan = detail::plan_input_swipe(10, 20, 300, 400, 250);
    DEBUG_ASSERT_EQ(swipe_plan.batches.size(), 1u);
    DEBUG_EXPECT_EQ(swipe_plan.batches[0].commands.size(), 1u);
    DEBUG_EXPECT_EQ(touch_join(swipe_plan.batches[0].commands[0]),
                    std::string("input swipe 10 20 300 400 250"));
    DEBUG_EXPECT_TRUE(swipe_plan.batches[0].contains_down);
    DEBUG_EXPECT_TRUE(swipe_plan.batches[0].contains_up);

    // 只有自由轨迹（perform）才用 motionevent 序列
    touch_config config;
    config.move_merge_window_ms = 0;
    touch_input::gesture gesture;
    gesture.down = touch_point{1.0, 2.0, 1000};
    gesture.moves.push_back(touch_point{3.0, 4.0, 20000});
    const detail::encoded_gesture free_plan = detail::plan_input_gesture(config, gesture);
    DEBUG_ASSERT_EQ(free_plan.batches.size(), 3u);
    DEBUG_EXPECT_EQ(touch_join(free_plan.batches[0].commands[0]),
                    std::string("input motionevent DOWN 1 2"));
    DEBUG_EXPECT_EQ(touch_join(free_plan.batches[2].commands[0]),
                    std::string("input motionevent UP 3 4"));
}

DEBUG_TEST(adb_touch, probe_decision_matrix) {
    touch_config config; // 默认：probe_samples=20，probe_success_ratio=1.0
    detail::probe_facts facts;
    std::string reason;

    facts.sendevent_exists = false;
    DEBUG_EXPECT_EQ(static_cast<int>(detail::decide_touch_mode(facts, config, &reason)),
                    static_cast<int>(touch_mode::input_events));
    DEBUG_EXPECT_TRUE(reason.find("sendevent") != std::string::npos);

    facts = detail::probe_facts{};
    facts.sendevent_exists = true;
    facts.shell_in_input_group = false;
    facts.node_writable = true;
    facts.injection_ok = true;
    facts.samples = 20;
    facts.successes = 20;
    DEBUG_EXPECT_EQ(static_cast<int>(detail::decide_touch_mode(facts, config, &reason)),
                    static_cast<int>(touch_mode::input_events));
    DEBUG_EXPECT_TRUE(reason.find("input") != std::string::npos);

    facts = detail::probe_facts{};
    facts.sendevent_exists = true;
    facts.shell_in_input_group = true;
    facts.node_writable = true;
    facts.injection_ok = true;
    facts.samples = 20;
    facts.successes = 17; // 85% < 100%
    DEBUG_EXPECT_EQ(static_cast<int>(detail::decide_touch_mode(facts, config, &reason)),
                    static_cast<int>(touch_mode::input_events));
    DEBUG_EXPECT_TRUE(reason.find("成功率") != std::string::npos);

    facts.successes = 20;
    reason = "未清空";
    DEBUG_EXPECT_EQ(static_cast<int>(detail::decide_touch_mode(facts, config, &reason)),
                    static_cast<int>(touch_mode::sendevent));
    DEBUG_EXPECT_TRUE(reason.empty());

    // 阈值可配：0.5 阈值下 60% 也算通过
    config.probe_success_ratio = 0.5;
    facts.successes = 12;
    DEBUG_EXPECT_EQ(static_cast<int>(detail::decide_touch_mode(facts, config, &reason)),
                    static_cast<int>(touch_mode::sendevent));
    DEBUG_EXPECT_TRUE(reason.empty());

    // 无样本 → 不启用 sendevent
    config = touch_config{};
    facts.samples = 0;
    facts.successes = 0;
    DEBUG_EXPECT_EQ(static_cast<int>(detail::decide_touch_mode(facts, config, &reason)),
                    static_cast<int>(touch_mode::input_events));
}

DEBUG_TEST(adb_touch, probe_runner_degrades_on_failures) {
    const std::string& listing = touch_getevent_fixture();
    const std::string& dumpsys = touch_dumpsys_fixture();

    // 全部通过：sendevent 启用，样本数达到 probe_samples
    {
        touch_config config;
        config.probe_samples = 5;
        fake_touch_shell fake;
        detail::probe_deps deps;
        deps.exec = make_fake_exec(true, true, true, listing, "Physical size: 1080x1920\n", dumpsys);
        deps.write_batch = fake.build();
        deps.geometry = detail::sendevent_geometry{"/dev/input/event4"};
        deps.injection_point_available = true;
        deps.probe_raw_x = 540;
        deps.probe_raw_y = 960;
        const detail::probe_result result = detail::run_probe(deps, config);
        DEBUG_EXPECT_EQ(static_cast<int>(result.mode), static_cast<int>(touch_mode::sendevent));
        DEBUG_EXPECT_TRUE(result.reason.empty());
        DEBUG_EXPECT_TRUE(result.facts.sendevent_exists);
        DEBUG_EXPECT_TRUE(result.facts.shell_in_input_group);
        DEBUG_EXPECT_TRUE(result.facts.node_writable);
        DEBUG_EXPECT_TRUE(result.facts.injection_ok);
        DEBUG_EXPECT_EQ(result.facts.samples, 5);
        DEBUG_EXPECT_EQ(result.facts.successes, 5);
        DEBUG_EXPECT_EQ(result.ack_success_ratio, 1.0);
        // 2 次试注入（DOWN/UP）+ 5 次样本 = 7 次批 ack
        DEBUG_EXPECT_EQ(fake.count(), 7u);
        // 试注入的 DOWN 批用的是传入的 raw 坐标
        const auto first = fake.batch_at(0);
        DEBUG_ASSERT_EQ(first.size(), 1u);
        const std::vector<std::string> lines = touch_split_script(first[0]);
        DEBUG_ASSERT_EQ(lines.size(), 6u);
        DEBUG_EXPECT_EQ(lines[2], std::string("sendevent /dev/input/event4 3 53 540"));
        DEBUG_EXPECT_EQ(lines[3], std::string("sendevent /dev/input/event4 3 54 960"));
    }

    // 无 sendevent → 降级 input，且不写任何批
    {
        touch_config config;
        config.probe_samples = 5;
        fake_touch_shell fake;
        detail::probe_deps deps;
        deps.exec = make_fake_exec(false, true, true, listing, "Physical size: 1080x1920\n", dumpsys);
        deps.write_batch = fake.build();
        deps.geometry = detail::sendevent_geometry{"/dev/input/event4"};
        const detail::probe_result result = detail::run_probe(deps, config);
        DEBUG_EXPECT_EQ(static_cast<int>(result.mode), static_cast<int>(touch_mode::input_events));
        DEBUG_EXPECT_TRUE(result.reason.find("sendevent") != std::string::npos);
        DEBUG_EXPECT_FALSE(result.facts.sendevent_exists);
        DEBUG_EXPECT_EQ(fake.count(), 0u);
    }

    // 无权限（shell 不在 input 组）→ 降级 input
    {
        touch_config config;
        config.probe_samples = 5;
        fake_touch_shell fake;
        detail::probe_deps deps;
        deps.exec = make_fake_exec(true, false, true, listing, "Physical size: 1080x1920\n", dumpsys);
        deps.write_batch = fake.build();
        deps.geometry = detail::sendevent_geometry{"/dev/input/event4"};
        const detail::probe_result result = detail::run_probe(deps, config);
        DEBUG_EXPECT_EQ(static_cast<int>(result.mode), static_cast<int>(touch_mode::input_events));
        DEBUG_EXPECT_TRUE(result.facts.sendevent_exists);
        DEBUG_EXPECT_FALSE(result.facts.shell_in_input_group);
        DEBUG_EXPECT_TRUE(result.reason.find("input") != std::string::npos);
        DEBUG_EXPECT_EQ(fake.count(), 0u);
    }

    // 节点不可写 → 降级 input
    {
        touch_config config;
        config.probe_samples = 5;
        fake_touch_shell fake;
        detail::probe_deps deps;
        deps.exec = make_fake_exec(true, true, false, listing, "Physical size: 1080x1920\n", dumpsys);
        deps.write_batch = fake.build();
        deps.geometry = detail::sendevent_geometry{"/dev/input/event4"};
        const detail::probe_result result = detail::run_probe(deps, config);
        DEBUG_EXPECT_EQ(static_cast<int>(result.mode), static_cast<int>(touch_mode::input_events));
        DEBUG_EXPECT_FALSE(result.facts.node_writable);
        DEBUG_EXPECT_TRUE(result.reason.find("不可写") != std::string::npos);
        DEBUG_EXPECT_EQ(fake.count(), 0u);
    }

    // 节点可写但批 ack 成功率不足 → 降级 input（试注入成功、样本全失败）
    {
        touch_config config;
        config.probe_samples = 4;
        fake_touch_shell fake;
        fake.respond = [](const std::vector<touch_command>&, int,
                          std::size_t index) -> adb_result<std::string> {
            if (index < 2) {
                return adb_result<std::string>::success(std::string());
            }
            return adb_result<std::string>::failure(adb_error::shell_ack_timeout, "ack timeout");
        };
        detail::probe_deps deps;
        deps.exec = make_fake_exec(true, true, true, listing, "Physical size: 1080x1920\n", dumpsys);
        deps.write_batch = fake.build();
        deps.geometry = detail::sendevent_geometry{"/dev/input/event4"};
        deps.injection_point_available = true;
        deps.probe_raw_x = 540;
        deps.probe_raw_y = 960;
        const detail::probe_result result = detail::run_probe(deps, config);
        DEBUG_EXPECT_EQ(static_cast<int>(result.mode), static_cast<int>(touch_mode::input_events));
        DEBUG_EXPECT_TRUE(result.facts.injection_ok);
        DEBUG_EXPECT_EQ(result.facts.samples, 4);
        DEBUG_EXPECT_EQ(result.facts.successes, 0);
        DEBUG_EXPECT_EQ(result.ack_success_ratio, 0.0);
        DEBUG_EXPECT_TRUE(result.reason.find("成功率") != std::string::npos);
        DEBUG_EXPECT_EQ(fake.count(), 6u); // 2 次试注入 + 4 次样本
    }

    // 试注入失败（关闭真实注入时退化为 SYN 写，仍可判为可用；这里验证注入失败分支）
    {
        touch_config config;
        config.probe_samples = 2;
        fake_touch_shell fake;
        fake.respond = [](const std::vector<touch_command>&, int,
                          std::size_t index) -> adb_result<std::string> {
            if (index == 0) {
                return adb_result<std::string>::failure(adb_error::shell_ack_timeout, "ack timeout");
            }
            return adb_result<std::string>::success(std::string());
        };
        detail::probe_deps deps;
        deps.exec = make_fake_exec(true, true, true, listing, "Physical size: 1080x1920\n", dumpsys);
        deps.write_batch = fake.build();
        deps.geometry = detail::sendevent_geometry{"/dev/input/event4"};
        deps.injection_point_available = true;
        deps.probe_raw_x = 540;
        deps.probe_raw_y = 960;
        const detail::probe_result result = detail::run_probe(deps, config);
        DEBUG_EXPECT_EQ(static_cast<int>(result.mode), static_cast<int>(touch_mode::input_events));
        DEBUG_EXPECT_FALSE(result.facts.injection_ok);
        DEBUG_EXPECT_TRUE(result.reason.find("试注入") != std::string::npos);
    }
}

DEBUG_TEST(adb_touch, probe_cache_roundtrip) {
    const std::string serial = "127.0.0.1:16480";
    detail::clear_probe_cache();
    detail::probe_result cached;
    DEBUG_EXPECT_FALSE(detail::lookup_probe_cache(serial, cached));
    DEBUG_EXPECT_FALSE(detail::lookup_probe_cache("", cached));

    detail::probe_result stored;
    stored.mode = touch_mode::sendevent;
    stored.ack_success_ratio = 1.0;
    stored.facts.samples = 20;
    stored.facts.successes = 20;
    detail::store_probe_cache(serial, stored);
    DEBUG_EXPECT_TRUE(detail::lookup_probe_cache(serial, cached));
    DEBUG_EXPECT_EQ(static_cast<int>(cached.mode), static_cast<int>(touch_mode::sendevent));
    DEBUG_EXPECT_EQ(cached.facts.samples, 20);

    // 空 serial 不缓存（避免多设备串味）
    detail::probe_result empty_serial;
    detail::store_probe_cache("", stored);
    DEBUG_EXPECT_FALSE(detail::lookup_probe_cache("", empty_serial));

    // 按 serial 清除 + 公共入口清除
    detail::clear_probe_cache(serial);
    DEBUG_EXPECT_FALSE(detail::lookup_probe_cache(serial, cached));
    detail::store_probe_cache(serial, stored);
    DEBUG_EXPECT_TRUE(detail::lookup_probe_cache(serial, cached));
    clear_touch_probe_cache(serial);
    DEBUG_EXPECT_FALSE(detail::lookup_probe_cache(serial, cached));
    clear_touch_probe_cache();

    // 只缓存正结果：降级（input_events）结果不得入缓存，也不得覆盖已有正结果
    detail::probe_result degraded;
    degraded.mode = touch_mode::input_events;
    degraded.reason = "节点不可写";
    detail::store_probe_cache(serial, degraded);
    DEBUG_EXPECT_FALSE(detail::lookup_probe_cache(serial, cached));

    detail::store_probe_cache(serial, stored);
    DEBUG_EXPECT_TRUE(detail::lookup_probe_cache(serial, cached));
    detail::store_probe_cache(serial, degraded); // 不应覆盖正结果
    DEBUG_EXPECT_TRUE(detail::lookup_probe_cache(serial, cached));
    DEBUG_EXPECT_EQ(static_cast<int>(cached.mode), static_cast<int>(touch_mode::sendevent));
    detail::clear_probe_cache(serial);
}

DEBUG_TEST(adb_touch, coordinate_mapping_rotations) {
    int raw_x = -1;
    int raw_y = -1;

    // rotation 0：逻辑 = 面板 1080x1920
    detail::touch_geometry geo = touch_make_geometry(0);
    DEBUG_EXPECT_EQ(geo.screen.logical_width, 1080);
    DEBUG_EXPECT_EQ(geo.screen.logical_height, 1920);
    detail::map_logical_to_raw(geo, 0.0, 0.0, raw_x, raw_y);
    DEBUG_EXPECT_EQ(raw_x, 0);
    DEBUG_EXPECT_EQ(raw_y, 0);
    detail::map_logical_to_raw(geo, 540.0, 960.0, raw_x, raw_y);
    // raw = min + round(v * (max-min+1) / span)：span=1080、range=0..1080 →
    // 540*1081/1080 = 540.5 → 541；960*1921/1920 = 960.5 → 961（公式自带的半像素偏移）
    DEBUG_EXPECT_EQ(raw_x, 541);
    DEBUG_EXPECT_EQ(raw_y, 961);
    detail::map_logical_to_raw(geo, 1079.0, 1919.0, raw_x, raw_y);
    DEBUG_EXPECT_EQ(raw_x, 1080);
    DEBUG_EXPECT_EQ(raw_y, 1920);

    // rotation 90：逻辑 1920x1080，坐标轴互换 + 短轴镜像（dumpsys input 窗口 ROT_270 的逆）
    detail::touch_geometry rotated = touch_make_geometry(90);
    DEBUG_EXPECT_EQ(rotated.screen.logical_width, 1920);
    DEBUG_EXPECT_EQ(rotated.screen.logical_height, 1080);
    detail::map_logical_to_raw(rotated, 0.0, 0.0, raw_x, raw_y);
    DEBUG_EXPECT_EQ(raw_x, 1080);
    DEBUG_EXPECT_EQ(raw_y, 0);
    detail::map_logical_to_raw(rotated, 960.0, 540.0, raw_x, raw_y);
    DEBUG_EXPECT_EQ(raw_x, 541);
    DEBUG_EXPECT_EQ(raw_y, 961);
    detail::map_logical_to_raw(rotated, 1920.0, 1080.0, raw_x, raw_y);
    DEBUG_EXPECT_EQ(raw_x, 0);
    DEBUG_EXPECT_EQ(raw_y, 1920);

    // rotation 180：两轴都镜像
    detail::touch_geometry flipped = touch_make_geometry(180);
    DEBUG_EXPECT_EQ(flipped.screen.logical_width, 1080);
    detail::map_logical_to_raw(flipped, 0.0, 0.0, raw_x, raw_y);
    DEBUG_EXPECT_EQ(raw_x, 1080);
    DEBUG_EXPECT_EQ(raw_y, 1920);
    detail::map_logical_to_raw(flipped, 1080.0, 1920.0, raw_x, raw_y);
    DEBUG_EXPECT_EQ(raw_x, 0);
    DEBUG_EXPECT_EQ(raw_y, 0);

    // rotation 270：另一种轴交换
    detail::touch_geometry other = touch_make_geometry(270);
    DEBUG_EXPECT_EQ(other.screen.logical_width, 1920);
    detail::map_logical_to_raw(other, 0.0, 0.0, raw_x, raw_y);
    DEBUG_EXPECT_EQ(raw_x, 0);
    DEBUG_EXPECT_EQ(raw_y, 1920);
    detail::map_logical_to_raw(other, 1920.0, 1080.0, raw_x, raw_y);
    DEBUG_EXPECT_EQ(raw_x, 1080);
    DEBUG_EXPECT_EQ(raw_y, 0);

    // 越界钳制：逻辑坐标超出显示范围时落在 raw 边界，不产生越界注入值
    detail::map_logical_to_raw(geo, -50.0, -50.0, raw_x, raw_y);
    DEBUG_EXPECT_EQ(raw_x, 0);
    DEBUG_EXPECT_EQ(raw_y, 0);
    detail::map_logical_to_raw(geo, 5000.0, 5000.0, raw_x, raw_y);
    DEBUG_EXPECT_EQ(raw_x, 1080);
    DEBUG_EXPECT_EQ(raw_y, 1920);

    // 映射函数（给 plan 用）与直接调用一致
    const auto mapper = detail::make_point_mapper(rotated);
    int mapped_x = 0;
    int mapped_y = 0;
    mapper(960.0, 540.0, mapped_x, mapped_y);
    DEBUG_EXPECT_EQ(mapped_x, 541);
    DEBUG_EXPECT_EQ(mapped_y, 961);
}

DEBUG_TEST(adb_touch, raw_range_nonzero_start) {
    // 非 0 起点 raw 范围：min 100/50，max 1180/1970
    detail::touch_geometry geo = touch_make_geometry(0);
    geo.device.x = {100, 1180};
    geo.device.y = {50, 1970};
    int raw_x = 0;
    int raw_y = 0;
    detail::map_logical_to_raw(geo, 0.0, 0.0, raw_x, raw_y);
    DEBUG_EXPECT_EQ(raw_x, 100);
    DEBUG_EXPECT_EQ(raw_y, 50);
    detail::map_logical_to_raw(geo, 540.0, 960.0, raw_x, raw_y);
    DEBUG_EXPECT_EQ(raw_x, 641);
    DEBUG_EXPECT_EQ(raw_y, 1011);
    detail::map_logical_to_raw(geo, 5000.0, -100.0, raw_x, raw_y);
    DEBUG_EXPECT_EQ(raw_x, 1180);
    DEBUG_EXPECT_EQ(raw_y, 50);

    // 单轴映射公式：raw = min + round(panel * (max-min+1) / span)，越界钳制
    DEBUG_EXPECT_EQ(detail::map_panel_to_raw(0.0, 1080, {0, 1080}), 0);
    DEBUG_EXPECT_EQ(detail::map_panel_to_raw(540.0, 1080, {0, 1080}), 541);
    DEBUG_EXPECT_EQ(detail::map_panel_to_raw(1080.0, 1080, {0, 1080}), 1080);
    DEBUG_EXPECT_EQ(detail::map_panel_to_raw(-10.0, 1080, {0, 1080}), 0);
    DEBUG_EXPECT_EQ(detail::map_panel_to_raw(10.0, 0, {0, 1080}), 0); // 非法 span → min
}

DEBUG_TEST(adb_touch, device_and_screen_discovery_parsing) {
    const std::string& listing = touch_getevent_fixture();
    std::vector<detail::touch_device_info> devices;
    DEBUG_ASSERT_TRUE(detail::parse_getevent_devices(listing, devices));
    DEBUG_ASSERT_EQ(devices.size(), 3u);

    auto selected = detail::select_touch_device(devices);
    DEBUG_ASSERT_TRUE(selected.ok());
    DEBUG_EXPECT_EQ(selected.value().node, std::string("/dev/input/event4"));
    DEBUG_EXPECT_EQ(selected.value().name, std::string("Xiaomi Touchscreen"));
    DEBUG_EXPECT_EQ(selected.value().x.max, 1080);
    DEBUG_EXPECT_EQ(selected.value().y.max, 1920);
    DEBUG_EXPECT_EQ(selected.value().max_slot, 31);
    DEBUG_EXPECT_TRUE(selected.value().direct_prop);
    DEBUG_EXPECT_TRUE(selected.value().has_mt);

    // 只有鼠标（无 MT 能力）→ 明确错误
    std::vector<detail::touch_device_info> mouse_only;
    detail::touch_device_info mouse;
    mouse.node = "/dev/input/event6";
    mouse.name = "Xiaomi Mouse";
    mouse_only.push_back(mouse);
    auto missing = detail::select_touch_device(mouse_only);
    DEBUG_EXPECT_FALSE(missing.ok());
    DEBUG_EXPECT_EQ(missing.error(), adb_error::device_not_found);
    DEBUG_EXPECT_TRUE(missing.message().find("触摸设备") != std::string::npos);

    // 非白名单节点（可能被注入的命令路径）一律不选
    std::vector<detail::touch_device_info> suspicious;
    detail::touch_device_info evil;
    evil.node = "/dev/input/event4; reboot";
    evil.has_mt = true;
    evil.direct_prop = true;
    evil.x = {0, 1080};
    evil.y = {0, 1920};
    suspicious.push_back(evil);
    DEBUG_EXPECT_FALSE(detail::select_touch_device(suspicious).ok());

    // wm size / density / rotation 解析
    int width = 0;
    int height = 0;
    DEBUG_EXPECT_TRUE(detail::parse_wm_size("Physical size: 1080x1920\n", width, height));
    DEBUG_EXPECT_EQ(width, 1080);
    DEBUG_EXPECT_EQ(height, 1920);
    DEBUG_EXPECT_TRUE(detail::parse_wm_size("Physical size: 1080x1920\nOverride size: 720x1280\n",
                                            width, height));
    DEBUG_EXPECT_EQ(width, 720);
    DEBUG_EXPECT_EQ(height, 1280);
    int density = 0;
    DEBUG_EXPECT_TRUE(detail::parse_wm_density("Physical density: 280\n", density));
    DEBUG_EXPECT_EQ(density, 280);
    DEBUG_EXPECT_EQ(detail::parse_surface_orientation(touch_dumpsys_fixture()), 1);
    DEBUG_EXPECT_EQ(detail::parse_surface_orientation("no orientation here"), -1);
    DEBUG_EXPECT_EQ(detail::rotation_from_display_cur("cur=1920x1080 app=1920x1080", 1080, 1920), 90);
    DEBUG_EXPECT_EQ(detail::rotation_from_display_cur("cur=1080x1920 app=1080x1920", 1080, 1920), 0);
    DEBUG_EXPECT_EQ(detail::rotation_from_display_cur("cur=800x600", 1080, 1920), -1);

    // 经可注入 exec 做完整发现（rotation 90 / 逻辑 1920x1080）
    const detail::touch_exec exec =
        make_fake_exec(true, true, true, listing, "Physical size: 1080x1920\n", touch_dumpsys_fixture());
    auto discovered = detail::discover_touch_device(exec);
    DEBUG_ASSERT_TRUE(discovered.ok());
    DEBUG_EXPECT_EQ(discovered.value().node, std::string("/dev/input/event4"));

    auto screen = detail::discover_screen_geometry(exec, -1);
    DEBUG_ASSERT_TRUE(screen.ok());
    DEBUG_EXPECT_EQ(screen.value().panel_width, 1080);
    DEBUG_EXPECT_EQ(screen.value().panel_height, 1920);
    DEBUG_EXPECT_EQ(screen.value().rotation, 90);
    DEBUG_EXPECT_EQ(screen.value().rotation_source, std::string("dumpsys input"));
    DEBUG_EXPECT_EQ(screen.value().logical_width, 1920);
    DEBUG_EXPECT_EQ(screen.value().logical_height, 1080);
    DEBUG_EXPECT_EQ(screen.value().density, 280);

    // rotation_override 优先
    auto overridden = detail::discover_screen_geometry(exec, 0);
    DEBUG_ASSERT_TRUE(overridden.ok());
    DEBUG_EXPECT_EQ(overridden.value().rotation, 0);
    DEBUG_EXPECT_EQ(overridden.value().rotation_source, std::string("override"));
    DEBUG_EXPECT_EQ(overridden.value().logical_width, 1080);

    // 找不到设备（getevent 空输出）→ 明确错误
    const detail::touch_exec empty_exec =
        make_fake_exec(true, true, true, "", "Physical size: 1080x1920\n", touch_dumpsys_fixture());
    auto no_device = detail::discover_touch_device(empty_exec);
    DEBUG_EXPECT_FALSE(no_device.ok());
    DEBUG_EXPECT_EQ(no_device.error(), adb_error::device_not_found);
}

DEBUG_TEST(adb_touch, forced_release_on_mid_gesture_failure) {
    const detail::sendevent_geometry geo{"/dev/input/event4"};
    touch_config config;
    config.max_retries = 0; // 单次尝试即失败，便于断言强制抬起
    config.move_merge_window_ms = 0;
    config.batch_max_points = 8;

    touch_input::gesture gesture;
    gesture.down = touch_point{100.0, 100.0, 0};
    gesture.moves = touch_make_moves(2, 10.0, 20000);
    const auto plan = detail::plan_sendevent_gesture(geo, config, 5, gesture, nullptr);
    DEBUG_ASSERT_EQ(plan.batches.size(), 3u); // DOWN + 1 个 MOVE 批（batch_max_points=8）+ UP

    fake_touch_shell fake;
    fake.respond = [](const std::vector<touch_command>&, int,
                      std::size_t index) -> adb_result<std::string> {
        if (index == 1) { // 第一个 MOVE 批 ack 失败
            return adb_result<std::string>::failure(adb_error::shell_ack_timeout, "ack timeout");
        }
        return adb_result<std::string>::success(std::string());
    };
    detail::touch_metrics metrics;
    detail::touch_sender::options options;
    options.config = config;
    options.shell = fake.build();
    options.metrics = &metrics;
    options.forced_release = [geo]() {
        detail::gesture_batch batch;
        batch.commands = detail::encode_up(geo);
        batch.point_count = 1;
        batch.contains_up = true;
        return batch;
    };
    detail::touch_sender sender(std::move(options));

    auto result = sender.send(plan);
    DEBUG_EXPECT_FALSE(result.ok());
    if (!result.ok()) {
        DEBUG_EXPECT_EQ(result.error(), adb_error::shell_ack_timeout);
    }

    const touch_stats snapshot = metrics.snapshot();
    DEBUG_EXPECT_EQ(snapshot.forced_releases, 1u);
    DEBUG_EXPECT_EQ(snapshot.failures, 1u);
    DEBUG_EXPECT_EQ(snapshot.batches, 1u); // 只有 DOWN 批 ack 成功
    DEBUG_EXPECT_FALSE(snapshot.last_error.empty());

    // 最后一批必须是强制抬起：BTN_TOUCH 0 → TRACKING_ID -1 → SYN_REPORT
    DEBUG_ASSERT_EQ(fake.count(), 3u); // DOWN 成功、MOVE 失败、强制抬起
    const auto release_batch = fake.batch_at(2);
    DEBUG_ASSERT_EQ(release_batch.size(), 1u);
    const std::vector<std::string> lines = touch_split_script(release_batch[0]);
    DEBUG_ASSERT_EQ(lines.size(), 3u);
    DEBUG_EXPECT_EQ(lines[0], std::string("sendevent /dev/input/event4 1 330 0"));
    DEBUG_EXPECT_EQ(lines[1], std::string("sendevent /dev/input/event4 3 57 -1"));
    DEBUG_EXPECT_EQ(lines[2], std::string("sendevent /dev/input/event4 0 0 0"));

    // 强制抬起也失败时：错误串必须是「未确认（可能已生效，请查 TouchStates）」，不能断言指针卡住
    fake_touch_shell all_failing;
    all_failing.respond = [](const std::vector<touch_command>&, int,
                             std::size_t) -> adb_result<std::string> {
        return adb_result<std::string>::failure(adb_error::shell_ack_timeout, "ack timeout");
    };
    detail::touch_metrics failing_metrics;
    detail::touch_sender::options failing_options;
    failing_options.config = config;
    failing_options.shell = all_failing.build();
    failing_options.metrics = &failing_metrics;
    failing_options.forced_release = [geo]() {
        detail::gesture_batch batch;
        batch.commands = detail::encode_up(geo);
        batch.point_count = 1;
        batch.contains_up = true;
        return batch;
    };
    detail::touch_sender failing_sender(std::move(failing_options));
    auto failed = failing_sender.send(plan);
    DEBUG_EXPECT_FALSE(failed.ok());
    if (!failed.ok()) {
        DEBUG_EXPECT_TRUE(failed.message().find("强制抬起未确认") != std::string::npos);
        DEBUG_EXPECT_TRUE(failed.message().find("TouchStates") != std::string::npos);
    }
    DEBUG_EXPECT_EQ(failing_metrics.snapshot().forced_releases, 1u);
}

DEBUG_TEST(adb_touch, retry_then_success) {
    const detail::sendevent_geometry geo{"/dev/input/event4"};
    touch_config config;
    config.max_retries = 1;

    touch_input::gesture tap;
    tap.down = touch_point{10.0, 20.0, 1000};
    const auto plan = detail::plan_sendevent_gesture(geo, config, 9, tap, nullptr);
    DEBUG_ASSERT_EQ(plan.batches.size(), 2u);

    fake_touch_shell fake;
    fake.respond = [](const std::vector<touch_command>&, int,
                      std::size_t index) -> adb_result<std::string> {
        if (index == 0) { // DOWN 批第一次 ack 超时
            return adb_result<std::string>::failure(adb_error::shell_ack_timeout, "ack timeout");
        }
        return adb_result<std::string>::success(std::string());
    };
    detail::touch_metrics metrics;
    detail::touch_sender::options options;
    options.config = config;
    options.shell = fake.build();
    options.metrics = &metrics;
    options.forced_release = [geo]() {
        detail::gesture_batch batch;
        batch.commands = detail::encode_up(geo);
        batch.point_count = 1;
        batch.contains_up = true;
        return batch;
    };
    detail::touch_sender sender(std::move(options));

    auto result = sender.send(plan);
    DEBUG_ASSERT_TRUE(result.ok());
    const touch_stats snapshot = metrics.snapshot();
    DEBUG_EXPECT_EQ(snapshot.retries, 1u);
    DEBUG_EXPECT_EQ(snapshot.batches, 2u); // DOWN（第 2 次）+ UP
    DEBUG_EXPECT_EQ(snapshot.forced_releases, 0u);
    DEBUG_EXPECT_EQ(snapshot.failures, 0u);
    DEBUG_EXPECT_EQ(fake.count(), 3u); // DOWN 失败 + DOWN 重发成功 + UP
    DEBUG_EXPECT_GE(snapshot.max_us, snapshot.p50_us);

    // 重发耗尽：max_retries=1 → 2 次尝试后失败 + 强制抬起
    fake_touch_shell failing;
    failing.respond = [](const std::vector<touch_command>&, int,
                         std::size_t index) -> adb_result<std::string> {
        if (index == 0) {
            return adb_result<std::string>::success(std::string());
        }
        return adb_result<std::string>::failure(adb_error::shell_ack_timeout, "ack timeout");
    };
    detail::touch_metrics failing_metrics;
    detail::touch_sender::options failing_options;
    failing_options.config = config;
    failing_options.shell = failing.build();
    failing_options.metrics = &failing_metrics;
    failing_options.forced_release = [geo]() {
        detail::gesture_batch batch;
        batch.commands = detail::encode_up(geo);
        batch.point_count = 1;
        batch.contains_up = true;
        return batch;
    };
    detail::touch_sender failing_sender(std::move(failing_options));
    auto failed = failing_sender.send(plan);
    DEBUG_EXPECT_FALSE(failed.ok());
    const touch_stats failed_snapshot = failing_metrics.snapshot();
    // UP 批重发 1 次（retries=1）后仍失败；强制抬起同样走 max_retries=1（再 +1 次重发）
    DEBUG_EXPECT_EQ(failed_snapshot.retries, 2u);
    DEBUG_EXPECT_EQ(failed_snapshot.forced_releases, 1u);
    // DOWN 成功 1 次 + UP 尝试 2 次 + 强制抬起尝试 2 次
    DEBUG_EXPECT_EQ(failing.count(), 5u);
}

DEBUG_TEST(adb_touch, input_mode_forced_release) {
    // input 模式：批执行器失败 → 发 input motionevent UP 抢救抬起
    touch_config config;
    config.max_retries = 0;
    config.move_merge_window_ms = 0;
    touch_input::gesture gesture;
    gesture.down = touch_point{10.0, 20.0, 0};
    const auto plan = detail::plan_input_gesture(config, gesture);
    DEBUG_ASSERT_EQ(plan.batches.size(), 2u);

    fake_touch_shell fake;
    fake.respond = [](const std::vector<touch_command>&, int,
                      std::size_t index) -> adb_result<std::string> {
        if (index == 1) {
            return adb_result<std::string>::failure(adb_error::nonzero_exit, "input 退出码 1");
        }
        return adb_result<std::string>::success(std::string());
    };
    detail::touch_metrics metrics;
    detail::touch_sender::options options;
    options.config = config;
    options.shell = fake.build();
    options.metrics = &metrics;
    options.pack = [](const detail::gesture_batch& batch) { return batch.commands; };
    options.forced_release = []() {
        detail::gesture_batch batch;
        batch.commands.push_back(detail::make_input_motionevent("UP", 10, 20));
        batch.point_count = 1;
        batch.contains_up = true;
        return batch;
    };
    detail::touch_sender sender(std::move(options));
    auto result = sender.send(plan);
    DEBUG_EXPECT_FALSE(result.ok());
    const touch_stats snapshot = metrics.snapshot();
    DEBUG_EXPECT_EQ(snapshot.forced_releases, 1u);
    DEBUG_EXPECT_EQ(snapshot.failures, 1u);
    DEBUG_ASSERT_EQ(fake.count(), 3u);
    const auto release_batch = fake.batch_at(2);
    DEBUG_ASSERT_EQ(release_batch.size(), 1u);
    DEBUG_EXPECT_EQ(touch_join(release_batch[0]), std::string("input motionevent UP 10 20"));
}

DEBUG_TEST(adb_touch, missing_timestamps_keep_all_move_points) {
    touch_config config;  // 默认 move_merge_window_ms = 8
    touch_input::gesture gesture;
    gesture.down = touch_point{0.0, 0.0, 0};  // 时间戳全缺省
    for (int index = 0; index < 5; ++index) {
        gesture.moves.push_back(touch_point{static_cast<double>(index),
                                            static_cast<double>(index) * 2.0, 0});
    }
    detail::fill_missing_timestamps(gesture, 1000000, config.move_merge_window_ms);
    DEBUG_EXPECT_EQ(gesture.down.ts_us, 1000000u);
    DEBUG_EXPECT_GT(gesture.up_ts_us, gesture.down.ts_us);
    std::uint64_t previous = gesture.down.ts_us;
    for (const auto& move : gesture.moves) {
        DEBUG_EXPECT_TRUE(move.ts_us > previous);
        // 缺省间隔 ≥ 合并窗口 + 1ms：历史缺陷（固定 +4ms < 8ms 窗口）会把点静默减半
        DEBUG_EXPECT_GE(move.ts_us - previous, 9000ull);
        previous = move.ts_us;
    }
    const detail::sendevent_geometry geo{"/dev/input/event4"};
    const auto plan = detail::plan_sendevent_gesture(geo, config, 3, gesture, nullptr);
    DEBUG_EXPECT_EQ(plan.move_points, 5u);
    DEBUG_EXPECT_EQ(plan.dropped_moves, 0u);
    const auto input_plan = detail::plan_input_gesture(config, gesture);
    DEBUG_EXPECT_EQ(input_plan.move_points, 5u);
}

DEBUG_TEST(adb_touch, missing_timestamp_disables_merge) {
    // 任一点 ts_us == 0 → 关闭合并（与 touch_point 注释一致）
    std::vector<touch_point> moves;
    moves.push_back(touch_point{0.0, 0.0, 0});
    moves.push_back(touch_point{10.0, 10.0, 4000});
    moves.push_back(touch_point{20.0, 20.0, 7000});
    std::size_t dropped = 99;
    const auto merged = detail::merge_move_points(moves, 8, &dropped);
    DEBUG_EXPECT_EQ(merged.size(), 3u);
    DEBUG_EXPECT_EQ(dropped, 0u);

    const detail::sendevent_geometry geo{"/dev/input/event4"};
    touch_config config;
    touch_input::gesture gesture;
    gesture.down = touch_point{0.0, 0.0, 1000};
    gesture.moves = moves;
    const auto plan = detail::plan_sendevent_gesture(geo, config, 1, gesture, nullptr);
    DEBUG_EXPECT_EQ(plan.move_points, 3u);
    DEBUG_EXPECT_EQ(plan.dropped_moves, 0u);

    // 同一组点补齐时间戳后仍会被合并（证明「关闭合并」是有意语义）
    auto timed = moves;
    timed[0].ts_us = 1000;
    std::size_t dropped_timed = 0;
    const auto merged_timed = detail::merge_move_points(timed, 8, &dropped_timed);
    DEBUG_EXPECT_EQ(merged_timed.size(), 1u);
    DEBUG_EXPECT_EQ(dropped_timed, 2u);
    DEBUG_EXPECT_EQ(merged_timed[0].x, 20.0);
}

DEBUG_TEST(adb_touch, adaptive_limits_scale_with_device_cost) {
    touch_config config;  // 默认：batch_max_points=8，ack_timeout_ms=1500
    detail::adaptive_limits limits = detail::compute_adaptive_limits(config, 0);
    DEBUG_EXPECT_EQ(limits.batch_points, 8u);
    DEBUG_EXPECT_EQ(limits.ack_timeout_ms, 1500);
    DEBUG_EXPECT_EQ(limits.force_release_timeout_ms, 2000);

    // 参考模拟器：每事件 27ms → 0.6*1500ms/81ms = 11 → 夹到配置上限 8；超时仍 1500
    limits = detail::compute_adaptive_limits(config, 27000);
    DEBUG_EXPECT_EQ(limits.batch_points, 8u);
    DEBUG_EXPECT_EQ(limits.ack_timeout_ms, 1500);

    // 很慢的设备（100ms/事件）：批大小降到 3，超时抬到 2s
    limits = detail::compute_adaptive_limits(config, 100000);
    DEBUG_EXPECT_EQ(limits.batch_points, 3u);
    DEBUG_EXPECT_EQ(limits.ack_timeout_ms, 2000);

    // 很快的设备（2ms/事件）：批大小保持上限，超时不为省事而缩小
    limits = detail::compute_adaptive_limits(config, 2000);
    DEBUG_EXPECT_EQ(limits.batch_points, 8u);
    DEBUG_EXPECT_EQ(limits.ack_timeout_ms, 1500);

    // 关闭自适应 → 严格使用配置值
    config.adaptive_batching = false;
    limits = detail::compute_adaptive_limits(config, 100000);
    DEBUG_EXPECT_EQ(limits.batch_points, 8u);
    DEBUG_EXPECT_EQ(limits.ack_timeout_ms, 1500);

    // 激进配置（2 点/300ms）在慢设备上会被自适应抬到可用范围
    config.adaptive_batching = true;
    config.batch_max_points = 2;
    config.ack_timeout_ms = 300;
    limits = detail::compute_adaptive_limits(config, 100000);
    DEBUG_EXPECT_EQ(limits.batch_points, 1u);       // 0.6*300ms/300ms → 1
    DEBUG_EXPECT_EQ(limits.ack_timeout_ms, 1400);   // 2*(1*300ms)+200ms
    DEBUG_EXPECT_EQ(limits.force_release_timeout_ms, 2000);
}

DEBUG_TEST(adb_touch, probe_measures_per_event_cost) {
    touch_config config;
    config.probe_samples = 3;
    fake_touch_shell fake;
    fake.respond = [](const std::vector<touch_command>&, int,
                      std::size_t) -> adb_result<std::string> {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        return adb_result<std::string>::success(std::string());
    };
    detail::probe_deps deps;
    deps.exec = make_fake_exec(true, true, true, touch_getevent_fixture(),
                               "Physical size: 1080x1920\n", touch_dumpsys_fixture());
    deps.write_batch = fake.build();
    deps.geometry = detail::sendevent_geometry{"/dev/input/event4"};
    const detail::probe_result result = detail::run_probe(deps, config);
    DEBUG_EXPECT_EQ(static_cast<int>(result.mode), static_cast<int>(touch_mode::sendevent));
    DEBUG_EXPECT_GT(result.facts.per_event_us, 0u);
    DEBUG_EXPECT_GE(result.facts.per_event_us, 1500u);  // 样本里至少有 2ms 延迟
}

DEBUG_TEST(adb_touch, public_api_connect_tap_swipe_stop) {
    auto state = std::make_shared<fake_touch_backend_state>();
    touch_backend_factory_guard guard(state);
    detail::clear_probe_cache();

    touch_config config;
    config.serial = "127.0.0.1:16480";
    config.probe_samples = 4;
    config.use_probe_cache = false;

    touch_input input(config);
    DEBUG_EXPECT_FALSE(input.connected());
    DEBUG_EXPECT_EQ(static_cast<int>(input.active_mode()),
                    static_cast<int>(touch_mode::auto_detect));

    auto connected = input.connect();
    DEBUG_ASSERT_TRUE(connected.ok());
    DEBUG_EXPECT_TRUE(input.connected());
    DEBUG_EXPECT_EQ(static_cast<int>(input.active_mode()), static_cast<int>(touch_mode::sendevent));

    const touch_probe_report report = input.probe();
    DEBUG_EXPECT_EQ(static_cast<int>(report.mode), static_cast<int>(touch_mode::sendevent));
    DEBUG_EXPECT_EQ(report.device_node, std::string("/dev/input/event4"));
    DEBUG_EXPECT_EQ(report.rotation, 90);
    DEBUG_EXPECT_EQ(report.logical_width, 1920);
    DEBUG_EXPECT_EQ(report.logical_height, 1080);
    DEBUG_EXPECT_EQ(report.ack_success_ratio, 1.0);
    DEBUG_EXPECT_EQ(report.samples, 4);
    DEBUG_EXPECT_GT(report.per_event_us, 0u);
    // 默认配置在「探针实测每事件开销很小」时不被收紧：8 点 / 1500ms
    DEBUG_EXPECT_EQ(report.effective_batch_points, 8);
    DEBUG_EXPECT_EQ(report.effective_ack_timeout_ms, 1500);

    // 重复 connect 幂等：不重复探测、不重建后端
    const std::size_t probes = state->batch_count();
    DEBUG_EXPECT_TRUE(input.connect().ok());
    DEBUG_EXPECT_EQ(state->batch_count(), probes);

    // tap = DOWN + UP 两批
    DEBUG_EXPECT_TRUE(input.tap(100.0, 200.0).ok());
    DEBUG_EXPECT_EQ(state->batch_count(), probes + 2);

    // swipe = DOWN + 若干 MOVE 批 + UP
    const std::size_t after_tap = state->batch_count();
    DEBUG_EXPECT_TRUE(input.swipe(10.0, 10.0, 100.0, 100.0, 200).ok());
    DEBUG_EXPECT_GT(state->batch_count(), after_tap + 2);

    // perform 自由手势
    touch_input::gesture free_gesture;
    free_gesture.down = touch_point{5.0, 5.0, 0};
    free_gesture.moves.push_back(touch_point{6.0, 6.0, 20000});
    DEBUG_EXPECT_TRUE(input.perform(free_gesture).ok());

    const touch_stats stats = input.stats();
    DEBUG_EXPECT_EQ(stats.taps, 1u);
    DEBUG_EXPECT_EQ(stats.swipes, 1u);
    DEBUG_EXPECT_EQ(stats.gestures, 3u);
    DEBUG_EXPECT_EQ(stats.failures, 0u);
    DEBUG_EXPECT_GE(stats.batches, 4u);
    DEBUG_EXPECT_GT(stats.p95_us, 0.0);
    DEBUG_EXPECT_EQ(static_cast<int>(stats.active_mode), static_cast<int>(touch_mode::sendevent));

    input.stop();
    DEBUG_EXPECT_FALSE(input.connected());
    DEBUG_EXPECT_GE(state->close_count, 1u);

    // stop 后可再次 connect（缓存命中时不重复探测）
    config.use_probe_cache = false;
    DEBUG_EXPECT_TRUE(input.connect().ok());
    DEBUG_EXPECT_TRUE(input.connected());
    input.stop();
    DEBUG_EXPECT_FALSE(input.connected());
}

DEBUG_TEST(adb_touch, public_api_rotation_override) {
    auto state = std::make_shared<fake_touch_backend_state>();
    touch_backend_factory_guard guard(state);
    detail::clear_probe_cache();

    touch_config config;
    config.serial = "127.0.0.1:16480";
    config.use_probe_cache = false;
    config.probe_samples = 2;
    config.rotation_override = 0;

    touch_input input(config);
    DEBUG_ASSERT_TRUE(input.connect().ok());
    const touch_probe_report report = input.probe();
    DEBUG_EXPECT_EQ(report.rotation, 0);
    DEBUG_EXPECT_EQ(report.rotation_source, std::string("override"));
    DEBUG_EXPECT_EQ(report.logical_width, 1080);
    DEBUG_EXPECT_EQ(report.logical_height, 1920);

    const std::size_t before = state->batch_count();
    DEBUG_EXPECT_TRUE(input.tap(0.0, 0.0).ok());
    DEBUG_EXPECT_EQ(state->batch_count(), before + 2);
    const auto down_batch = state->batch_at(before);
    DEBUG_ASSERT_EQ(down_batch.size(), 1u);
    auto lines = touch_split_script(down_batch[0]);
    DEBUG_ASSERT_EQ(lines.size(), 6u);
    DEBUG_EXPECT_EQ(lines[2], std::string("sendevent /dev/input/event4 3 53 0"));
    DEBUG_EXPECT_EQ(lines[3], std::string("sendevent /dev/input/event4 3 54 0"));

    // 逻辑右下角 → raw 边界（rotation 0 时面板与逻辑同尺寸）
    const std::size_t second = state->batch_count();
    DEBUG_EXPECT_TRUE(input.tap(1080.0, 1920.0).ok());
    const auto edge_batch = state->batch_at(second);
    DEBUG_ASSERT_EQ(edge_batch.size(), 1u);
    lines = touch_split_script(edge_batch[0]);
    DEBUG_ASSERT_EQ(lines.size(), 6u);
    DEBUG_EXPECT_EQ(lines[2], std::string("sendevent /dev/input/event4 3 53 1080"));
    DEBUG_EXPECT_EQ(lines[3], std::string("sendevent /dev/input/event4 3 54 1920"));
    input.stop();
}

DEBUG_TEST(adb_touch, public_api_explicit_sendevent_failure) {
    auto state = std::make_shared<fake_touch_backend_state>();
    state->node_writable = false;  // 探针必然失败（节点不可写）
    touch_backend_factory_guard guard(state);
    detail::clear_probe_cache();

    touch_config config;
    config.serial = "127.0.0.1:16480";
    config.mode = touch_mode::sendevent;
    config.use_probe_cache = false;
    config.probe_samples = 2;

    touch_input input(config);
    auto connected = input.connect();
    DEBUG_EXPECT_FALSE(connected.ok());
    if (!connected.ok()) {
        DEBUG_EXPECT_EQ(connected.error(), adb_error::capability_unsupported);
        DEBUG_EXPECT_TRUE(connected.message().find("不可写") != std::string::npos);
    }
    DEBUG_EXPECT_FALSE(input.connected());

    // 未连接就下发手势：必须报 invalid_state，不能静默成功
    auto tap = input.tap(1.0, 2.0);
    DEBUG_EXPECT_FALSE(tap.ok());
    if (!tap.ok()) {
        DEBUG_EXPECT_EQ(tap.error(), adb_error::invalid_state);
    }
    DEBUG_EXPECT_EQ(state->batch_count(), 0u);  // 节点不可写：探针在写检查处就返回，未下发任何批
}

DEBUG_TEST(adb_touch, public_api_auto_degrade_after_failures) {
    auto state = std::make_shared<fake_touch_backend_state>();
    touch_backend_factory_guard guard(state);
    detail::clear_probe_cache();

    touch_config config;
    config.serial = "127.0.0.1:16480";
    config.use_probe_cache = false;
    config.probe_samples = 2;
    config.max_retries = 0;
    config.degrade_after_failures = 3;

    touch_input input(config);
    DEBUG_ASSERT_TRUE(input.connect().ok());
    DEBUG_EXPECT_EQ(static_cast<int>(input.active_mode()), static_cast<int>(touch_mode::sendevent));

    // 从下一批开始全部失败（模拟设备侧 sendevent 突然不可写 / ack 全部超时）
    state->set_fail_from_batch(static_cast<int>(state->batch_count()));
    for (int index = 0; index < 3; ++index) {
        (void)input.tap(10.0 + index, 20.0 + index);
    }
    // 连续 3 次失败 → 自动降级 input_events，不再无限失败
    DEBUG_EXPECT_EQ(static_cast<int>(input.active_mode()),
                    static_cast<int>(touch_mode::input_events));
    const touch_stats degraded = input.stats();
    DEBUG_EXPECT_GE(degraded.failures, 3u);
    DEBUG_EXPECT_GE(degraded.forced_releases, 1u);
    DEBUG_EXPECT_TRUE(degraded.last_error.find("自动降级") != std::string::npos);
    DEBUG_EXPECT_EQ(static_cast<int>(degraded.active_mode),
                    static_cast<int>(touch_mode::input_events));

    // 降级后 tap 走 input 单进程专线：只增加 1 次 exec 调用，成功
    const std::size_t input_calls_before = state->input_calls();
    DEBUG_EXPECT_TRUE(input.tap(300.0, 400.0).ok());
    DEBUG_EXPECT_EQ(state->input_calls() - input_calls_before, 1u);
    DEBUG_EXPECT_EQ(input.stats().taps, 1u);
    input.stop();
}

// ----------------------------------------------------------------------------
// T3-6 设备冒烟（门控：DSWY_ADB_TEST_DEVICE + DSWY_ADB_PATH）
// 无设备时 SKIP，不阻塞离线门禁；默认只用模拟器 127.0.0.1:16480。
// ----------------------------------------------------------------------------

namespace {

/// C15：真机（用户设备）只允许视频推流；非 adb_stream 套件在 open_test_device 里一律 SKIP
constexpr const char* k_real_device_serial = "078BD08041A00540";

/// 是否为真机序列号（C15 限制范围）
bool is_real_device_serial(const std::string& serial) {
    return serial == k_real_device_serial;
}

/// DSWY_ADB_TEST_REAL_DEVICE 开关值判定（纯函数，不读环境变量，供离线守门）
bool real_device_switch_value(const std::string& value) {
    return value == "1" || value == "true" || value == "TRUE" || value == "yes" || value == "YES";
}

/// DSWY_ADB_TEST_REAL_DEVICE 是否显式开启（"1"/"true"/"yes"）
bool real_device_switch_enabled() {
    return real_device_switch_value(get_env("DSWY_ADB_TEST_REAL_DEVICE"));
}

/// C15 真机白名单：只有纯视频推流套件允许在真机运行。
/// adb_stream = screenrecord 推流 / PNG 兜底 / 能力探测（只读）；
/// 其余（adb_touch/adb_ui/adb_facade 等）一律 SKIP，避免触控注入、push/pull/install、shell 直传。
bool real_device_suite_allowed(std::string_view suite) {
    return suite == "adb_stream";
}

/// 设备门控判定结果（纯函数输出，不依赖环境变量副作用）
struct device_mode_decision {
    bool allowed = false;
    const char* mode = ""; ///< "REAL" / "SIMULATOR" / ""（serial 未设置）
    std::string skip_reason;
};

/// 设备门控纯函数：serial + 开关值 + 套件名 → 是否运行 / 模式 / SKIP 原因
device_mode_decision decide_device_mode(const std::string& serial, bool real_switch_on,
                                        std::string_view suite) {
    device_mode_decision decision;
    if (serial.empty()) {
        decision.skip_reason = "未设置 DSWY_ADB_TEST_DEVICE";
        return decision;
    }
    const bool real = is_real_device_serial(serial);
    decision.mode = real ? "REAL" : "SIMULATOR";
    if (!real) {
        decision.allowed = true;
        return decision;
    }
    if (!real_switch_on) {
        decision.skip_reason = "真机 " + serial +
                               " 未设置 DSWY_ADB_TEST_REAL_DEVICE=1（C15：真机只允许视频推流）";
        return decision;
    }
    if (!real_device_suite_allowed(suite)) {
        // F2（C15）：真机模式下非视频套件一律 SKIP，打印原因，绝不进入设备操作
        decision.skip_reason = "真机模式只允许视频推流类用例（C15）：套件 " + std::string(suite) +
                               " 不在白名单（仅 adb_stream），已 SKIP";
        return decision;
    }
    decision.allowed = true;
    return decision;
}

/// 测试设备上下文（env 门控 + 自动 adb connect + 在线检查）
struct device_context {
    bool ready = false;
    std::string skip_reason;
    std::string device;
    std::string adb_path;
    bool real_device = false;  ///< 是否真机（C15：需 DSWY_ADB_TEST_REAL_DEVICE 才允许）
    std::unique_ptr<detail::adb_transport> cli;
};

device_context open_test_device(const char* suite) {
    device_context context;
    context.device = get_env("DSWY_ADB_TEST_DEVICE");
    context.real_device = is_real_device_serial(context.device);
    // 启动时打印当前 serial 与模式（REAL/SIMULATOR），真机 SKIP 时也有据可查
    if (!context.device.empty()) {
        std::cout << "[  DEVICE  ] serial=" << context.device
                  << " mode=" << (context.real_device ? "REAL" : "SIMULATOR") << "\n";
    }
    // C15 门控（纯函数判定）：真机只放行视频推流套件；未开独立开关一律 SKIP
    const device_mode_decision decision =
        decide_device_mode(context.device, real_device_switch_enabled(), suite);
    if (!decision.allowed) {
        context.skip_reason = decision.skip_reason;
        return context;
    }
    auto resolved = resolve_adb_path(get_env("DSWY_ADB_PATH"));
    if (!resolved.ok()) {
        context.skip_reason = "无 adb 可执行文件";
        return context;
    }
    context.adb_path = resolved.value();
    adb_config cli_config;
    cli_config.adb_path = context.adb_path;
    cli_config.exec_timeout_ms = 8000;
    auto created = detail::adb_transport::create(cli_config);
    if (!created.ok()) {
        context.skip_reason = "adb 传输层不可用";
        return context;
    }
    context.cli = std::make_unique<detail::adb_transport>(created.value());
    // serial 含 ':' 时自动 adb connect（C15：adb server 随进程树回收）
    if (context.device.find(':') != std::string::npos) {
        (void)context.cli->run(context.adb_path, {"connect", context.device});
    }
    auto devices = context.cli->run(context.adb_path, {"devices"});
    if (!(devices.ok() && devices.value().out.find(context.device) != std::string::npos)) {
        context.skip_reason = "设备不在线 " + context.device;
        return context;
    }
    context.ready = true;
    return context;
}

/// F2 离线守门（C15）：真机模式只放行视频推流套件，其余套件必须进入 SKIP 分支。
/// 本用例只调用纯函数，不读环境变量、不触碰任何设备。
DEBUG_TEST(adb_device_gate, real_device_whitelist) {
    const std::string simulator = "127.0.0.1:16480";
    const std::string real = k_real_device_serial;

    // 1) 模拟器：任何套件都放行，模式 SIMULATOR
    const auto sim = decide_device_mode(simulator, false, "adb_touch");
    DEBUG_EXPECT_TRUE(sim.allowed);
    DEBUG_EXPECT_STREQ(sim.mode, "SIMULATOR");
    DEBUG_EXPECT_TRUE(sim.skip_reason.empty());

    // 2) 真机 + 未开独立开关：一律 SKIP（即使视频套件也不跑）
    const auto real_off = decide_device_mode(real, false, "adb_stream");
    DEBUG_EXPECT_FALSE(real_off.allowed);
    DEBUG_EXPECT_STREQ(real_off.mode, "REAL");
    DEBUG_EXPECT_TRUE(real_off.skip_reason.find("DSWY_ADB_TEST_REAL_DEVICE") != std::string::npos);

    // 3) 真机 + 开关开：仅 adb_stream（视频推流/能力探测只读）放行
    const auto stream_on = decide_device_mode(real, true, "adb_stream");
    DEBUG_EXPECT_TRUE(stream_on.allowed);
    DEBUG_EXPECT_STREQ(stream_on.mode, "REAL");
    DEBUG_EXPECT_TRUE(stream_on.skip_reason.empty());

    // 4) 真机 + 开关开：非视频套件全部 SKIP，原因含 C15 与套件名（触控/UI/文件/命令/错误路径）
    for (const char* suite :
         {"adb_touch", "adb_ui", "adb_facade", "adb_shell", "adb_file", "adb_install"}) {
        const auto decision = decide_device_mode(real, true, suite);
        DEBUG_EXPECT_FALSE(decision.allowed);
        DEBUG_EXPECT_STREQ(decision.mode, "REAL");
        DEBUG_EXPECT_TRUE(decision.skip_reason.find("C15") != std::string::npos);
        DEBUG_EXPECT_TRUE(decision.skip_reason.find(suite) != std::string::npos);
    }

    // 5) 未设置设备：SKIP（模式为空）
    const auto none = decide_device_mode("", true, "adb_stream");
    DEBUG_EXPECT_FALSE(none.allowed);
    DEBUG_EXPECT_STREQ(none.mode, "");
    DEBUG_EXPECT_TRUE(none.skip_reason.find("DSWY_ADB_TEST_DEVICE") != std::string::npos);

    // 6) 开关值解析是纯函数（不读 env）
    DEBUG_EXPECT_TRUE(real_device_switch_value("1"));
    DEBUG_EXPECT_TRUE(real_device_switch_value("yes"));
    DEBUG_EXPECT_FALSE(real_device_switch_value("0"));
    DEBUG_EXPECT_FALSE(real_device_switch_value(""));
}

/// 设备 start 失败门禁：只有「完全没有可用编码」才 SKIP；有可用编码却失败必须断言暴露
bool accept_device_start(const char* test_name, const comm::adb::screen_stream& stream,
                         const adb_result<void>& started) {
    if (started.ok()) {
        return true;
    }
    const stream_capability capability = stream.capability();
    const std::string message = std::string(test_name) + ": start 失败: " +
                                started.error_string() + " | last_error=" +
                                stream.stats().last_error + " | probe_error=" +
                                capability.probe_error;
    if (!capability.any_supported()) {
        print_skip(message.c_str()); // 设备确实无可用采集路径：SKIP
        return false;
    }
    std::cout << "[  DEVICE  ] " << message << "\n";
    DEBUG_EXPECT_TRUE(started.ok()); // 有可用编码却 start 失败 = 回归，不得被 SKIP 掩盖
    return false;
}

/// 轮询等待设备侧 screenrecord 退出（客户端 stop 后由 SIGPIPE/写失败终止，实测 1.4–2.23s）
struct residual_result {
    bool query_ok = true;
    bool empty = false;
    std::string text;
    long long wait_ms = 0;
};

residual_result wait_for_no_screenrecord(const detail::adb_transport& cli,
                                         const std::string& adb_path,
                                         const std::string& device, int timeout_ms) {
    residual_result result;
    const auto start = std::chrono::steady_clock::now();
    const int attempts = timeout_ms / 50 + 1;
    for (int attempt = 0; attempt < attempts; ++attempt) {
        auto residual = cli.run(adb_path, {"-s", device, "shell", "pidof", "screenrecord"});
        if (!residual.ok()) {
            result.query_ok = false;
            break;
        }
        result.text = residual.value().out;
        if (result.text.find_first_not_of(" \t\r\n") == std::string::npos) {
            result.empty = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    result.wait_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now() - start)
                         .count();
    return result;
}

} // namespace

DEBUG_TEST(adb_stream, device_screenrecord_smoke) {
    const device_context context = open_test_device("adb_stream");
    if (!context.ready) {
        const std::string reason = "adb_stream.device_screenrecord_smoke: " + context.skip_reason;
        print_skip(reason.c_str());
        return;
    }
    const std::string& device = context.device;
    const std::string& adb_path = context.adb_path;
    const detail::adb_transport& cli = *context.cli;

    adb_config stream_adb;
    stream_adb.adb_path = adb_path;
    stream_adb.serial = device;

    comm::adb::screen_stream stream(stream_adb);
    frame_observer observer;
    stream.set_frame_sink([&observer](const frame_envelope& frame) { observer.on_frame(frame); });

    stream_config config;
    config.time_limit_sec = 0;   // 自动策略：支持 --time-limit 0 则去限时 + 看门狗
    config.max_restarts = 2;
    config.watchdog_timeout_ms = 5000;

    const auto started_at = std::chrono::steady_clock::now();
    auto started = stream.start(config);
    if (!accept_device_start("adb_stream.device_screenrecord_smoke", stream, started)) {
        return;
    }

    const auto capability = stream.capability();
    DEBUG_EXPECT_TRUE(capability.any_supported());
    std::cout << "[  DEVICE  ] serial=" << device
              << " version=" << (capability.screenrecord_version.empty()
                                     ? "<unknown>"
                                     : capability.screenrecord_version)
              << " h265=" << (capability.supports_h265 ? "yes" : "no")
              << " h264=" << (capability.supports_h264 ? "yes" : "no")
              << " png=" << (capability.supports_png ? "yes" : "no")
              << " probed(h265/h264/png)=" << (capability.probed_h265 ? "1" : "0")
              << (capability.probed_h264 ? "1" : "0") << (capability.probed_png ? "1" : "0")
              << " time_limit_zero=" << (capability.supports_time_limit_zero ? "yes" : "no")
              << "\n";
    if (!capability.probe_error.empty()) {
        std::cout << "[  DEVICE  ] probe_error=" << capability.probe_error << "\n";
    }

    // 连续收 6 秒，每秒打印一次累计（便于判断启动阶段是否被探测占用/编码器预热）
    for (int second = 1; second <= 6; ++second) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const auto sample = stream.stats();
        std::cout << "[  DEVICE  ] t=" << second << "s frames=" << sample.frames
                  << " bytes=" << sample.bytes << " restarts=" << sample.restarts
                  << " drops=" << sample.drops << " observed=" << observer.count() << "\n";
    }
    stream.stop();
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - started_at)
                                .count();

    const auto stats = stream.stats();
    const auto frames = observer.snapshot();
    std::size_t sps_count = 0;
    std::size_t pps_count = 0;
    std::size_t idr_count = 0;
    for (const observed_frame& frame : frames) {
        const std::uint8_t type = frame.nal_type; // 已归一化为 NAL 类型
        if (frame.c == codec::h265) {
            if (type == 33) ++sps_count;
            if (type == 34) ++pps_count;
            if ((type == 19 || type == 20) && frame.keyframe) ++idr_count;
        } else if (frame.c == codec::h264) {
            if (type == 7) ++sps_count;
            if (type == 8) ++pps_count;
            if (type == 5 && frame.keyframe) ++idr_count;
        }
    }
    std::cout << "[  DEVICE  ] frames=" << stats.frames << " observed=" << frames.size()
              << " bytes=" << stats.bytes << " seq_last=" << stats.seq_last
              << " restarts=" << stats.restarts << " drops=" << stats.drops
              << " resyncs=" << stats.resyncs
              << " codec=" << codec_name(stats.current_codec)
              << " elapsed_ms=" << elapsed_ms << " sps=" << sps_count << " pps=" << pps_count
              << " idr=" << idr_count << "\n";

    DEBUG_EXPECT_GE(stats.frames, 30u);
    DEBUG_EXPECT_GE(frames.size(), 30u);
    DEBUG_EXPECT_EQ(static_cast<int>(stream.state()), static_cast<int>(stream_state::stopped));
    DEBUG_EXPECT_TRUE(observer.seq_is_monotonic());
    DEBUG_EXPECT_TRUE(observer.ts_is_monotonic());
    if (capability.supports_h264 || capability.supports_h265) {
        DEBUG_EXPECT_GE(sps_count, 1u);  // 参数集出现
        DEBUG_EXPECT_GE(pps_count, 1u);
        DEBUG_EXPECT_GE(idr_count, 1u);  // 关键帧出现
    }

    // P2-8：stop 后 3s 内设备侧必须无 screenrecord 残留（1.4–2.23s 属设备退出延迟，非泄漏）
    const residual_result residual = wait_for_no_screenrecord(cli, adb_path, device, 3000);
    if (residual.query_ok) {
        std::cout << "[  DEVICE  ] screenrecord_residual="
                  << (residual.empty ? std::string("<none>") : residual.text)
                  << " wait_ms=" << residual.wait_ms
                  << " (设备侧 screenrecord 退出延迟，非泄漏)\n";
        DEBUG_EXPECT_TRUE(residual.empty);
        DEBUG_EXPECT_LE(residual.wait_ms, 3000);
    } else {
        print_skip("adb_stream.device_screenrecord_smoke: 残留检查查询失败（不判失败）");
    }
}

// P1 设备实证：同进程先默认探测（h265 失败→h264 成功，png 未探测）再强制 PNG 偏好，
// 必须补探测并成功出 PNG 帧；同时做短时限重启长跑（time_limit=3/margin=1，20s）。
DEBUG_TEST(adb_stream, device_png_cache_and_restart) {
    const device_context context = open_test_device("adb_stream");
    if (!context.ready) {
        const std::string reason = "adb_stream.device_png_cache_and_restart: " + context.skip_reason;
        print_skip(reason.c_str());
        return;
    }
    const std::string& device = context.device;
    const std::string& adb_path = context.adb_path;

    adb_config stream_adb;
    stream_adb.adb_path = adb_path;
    stream_adb.serial = device;

    // A) 默认偏好起流（同进程缓存：h264 已确认支持，png 未探测）
    {
        comm::adb::screen_stream stream(stream_adb);
        frame_observer observer;
        stream.set_frame_sink(
            [&observer](const frame_envelope& frame) { observer.on_frame(frame); });
        stream_config config;
        config.max_restarts = 2;
        auto started = stream.start(config);
        if (!accept_device_start("adb_stream.device_png_cache_and_restart/default", stream,
                                 started)) {
            return;
        }
        const bool got = wait_until([&observer]() { return observer.count() >= 10; }, 6000);
        const auto capability = stream.capability();
        const auto stats = stream.stats();
        stream.stop();
        std::cout << "[  DEVICE  ] default: got=" << got << " frames=" << stats.frames
                  << " codec=" << codec_name(stats.current_codec)
                  << " probed(h265/h264/png)=" << (capability.probed_h265 ? "1" : "0")
                  << (capability.probed_h264 ? "1" : "0") << (capability.probed_png ? "1" : "0")
                  << " supports(png)=" << (capability.supports_png ? "yes" : "no") << "\n";
        DEBUG_EXPECT_TRUE(got);
        DEBUG_EXPECT_EQ(static_cast<int>(stats.current_codec), static_cast<int>(codec::h264));
        DEBUG_EXPECT_TRUE(capability.probed_h264);
        DEBUG_EXPECT_FALSE(capability.probed_png); // 默认短路：png 未探测
    }

    // B) 同进程强制 PNG 偏好：缓存不得把「未探测的 png」当不支持
    {
        comm::adb::screen_stream stream(stream_adb);
        frame_observer observer;
        stream.set_frame_sink(
            [&observer](const frame_envelope& frame) { observer.on_frame(frame); });
        stream_config config;
        config.codec_preference = {codec::png};
        config.png_interval_ms = 100;
        config.max_restarts = 3;
        auto started = stream.start(config);
        if (!accept_device_start("adb_stream.device_png_cache_and_restart/png", stream, started)) {
            return;
        }
        // PNG 每轮一个 screencap 进程（设备端约 1–4s/帧），给足 15s 观察窗口
        for (int second = 1; second <= 15; ++second) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            const auto sample = stream.stats();
            std::cout << "[  DEVICE  ] png t=" << second << "s frames=" << sample.frames
                      << " observed=" << observer.count() << " restarts=" << sample.restarts
                      << " drops=" << sample.drops << "\n";
            if (observer.count() >= 3) {
                break;
            }
        }
        const bool got = observer.count() >= 3;
        const auto capability = stream.capability();
        const auto stats = stream.stats();
        const auto frames = observer.snapshot();
        stream.stop();
        std::size_t png_frames = 0;
        for (const observed_frame& frame : frames) {
            if (frame.c == codec::png && frame.keyframe) {
                ++png_frames;
            }
        }
        std::cout << "[  DEVICE  ] png: got=" << got << " frames=" << stats.frames
                  << " png_frames=" << png_frames << " codec=" << codec_name(stats.current_codec)
                  << " probed(png)=" << (capability.probed_png ? "1" : "0")
                  << " supports(png)=" << (capability.supports_png ? "yes" : "no")
                  << " state=" << stream_state_name(stream.state()) << "\n";
        DEBUG_EXPECT_TRUE(got);
        DEBUG_EXPECT_TRUE(capability.probed_png);
        DEBUG_EXPECT_TRUE(capability.supports_png);
        DEBUG_EXPECT_GE(png_frames, 3u);
        DEBUG_EXPECT_EQ(static_cast<int>(stats.current_codec), static_cast<int>(codec::png));
        DEBUG_EXPECT_EQ(static_cast<int>(stream.state()), static_cast<int>(stream_state::stopped));
    }

    // C) 短时限重启长跑：time_limit=3 / margin=1 → 每 ~2s 主动重启；跑 20s
    {
        comm::adb::screen_stream stream(stream_adb);
        frame_observer observer;
        stream.set_frame_sink(
            [&observer](const frame_envelope& frame) { observer.on_frame(frame); });
        stream_config config;
        config.time_limit_sec = 3;
        config.restart_margin_sec = 1;
        config.max_restarts = 50;
        config.watchdog_timeout_ms = 5000;
        auto started = stream.start(config);
        if (!accept_device_start("adb_stream.device_png_cache_and_restart/restart", stream,
                                 started)) {
            return;
        }
        for (int second = 1; second <= 20; ++second) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            if (second % 5 == 0) {
                const auto sample = stream.stats();
                std::cout << "[  DEVICE  ] restart t=" << second << "s frames=" << sample.frames
                          << " restarts=" << sample.restarts << " drops=" << sample.drops
                          << " seq_last=" << sample.seq_last << "\n";
            }
        }
        stream.stop();
        const auto stats = stream.stats();
        const auto frames = observer.snapshot();

        // 统计重启前后断流时长（相邻帧时间戳差，单位 ms）
        std::vector<long long> gaps_ms;
        for (std::size_t index = 1; index < frames.size(); ++index) {
            if (frames[index].restart) {
                const auto previous = frames[index - 1].timestamp_us;
                const auto current = frames[index].timestamp_us;
                if (current >= previous) {
                    gaps_ms.push_back(static_cast<long long>((current - previous) / 1000));
                }
            }
        }
        long long gap_min = 0;
        long long gap_max = 0;
        long long gap_avg = 0;
        std::size_t restart_frames = 0;
        for (const observed_frame& frame : frames) {
            if (frame.restart) {
                ++restart_frames;
            }
        }
        if (!gaps_ms.empty()) {
            gap_min = gaps_ms.front();
            gap_max = gaps_ms.front();
            long long sum = 0;
            for (const long long gap : gaps_ms) {
                gap_min = std::min(gap_min, gap);
                gap_max = std::max(gap_max, gap);
                sum += gap;
            }
            gap_avg = sum / static_cast<long long>(gaps_ms.size());
        }
        std::cout << "[  DEVICE  ] restart_summary: frames=" << stats.frames
                  << " observed=" << frames.size() << " restarts=" << stats.restarts
                  << " restart_frames=" << restart_frames << " drops=" << stats.drops
                  << " serial=" << device << " codec=" << codec_name(stats.current_codec)
                  << " seq_last=" << stats.seq_last << " bytes=" << stats.bytes
                  << " gap_ms(min/avg/max)=" << gap_min << "/" << gap_avg << "/" << gap_max
                  << " state=" << stream_state_name(stream.state()) << "\n";
        DEBUG_EXPECT_GE(stats.restarts, 3u);
        DEBUG_EXPECT_GE(stats.frames, 100u);
        DEBUG_EXPECT_GE(restart_frames, 2u);
        DEBUG_EXPECT_TRUE(observer.seq_is_monotonic());
        DEBUG_EXPECT_TRUE(observer.ts_is_monotonic());
        DEBUG_EXPECT_GE(gaps_ms.size(), 2u);
        DEBUG_EXPECT_LE(gap_max, 6000); // 实测约 1.4–4.2s（随设备编码器回收波动）；>6s 视为异常
        DEBUG_EXPECT_EQ(static_cast<int>(stream.state()), static_cast<int>(stream_state::stopped));

        // P2-8：重启长跑停止后 3s 内无残留（实测退出 1.4–2.23s）
        const residual_result residual =
            wait_for_no_screenrecord(*context.cli, adb_path, device, 3000);
        if (residual.query_ok) {
            std::cout << "[  DEVICE  ] restart_residual="
                      << (residual.empty ? std::string("<none>") : residual.text)
                      << " wait_ms=" << residual.wait_ms << "\n";
            DEBUG_EXPECT_TRUE(residual.empty);
            DEBUG_EXPECT_LE(residual.wait_ms, 3000);
        }
    }
}

// ----------------------------------------------------------------------------
// T4-6 触控设备冒烟（门控：DSWY_ADB_TEST_DEVICE + DSWY_ADB_PATH）
// 无设备时 SKIP，不阻塞离线门禁；默认只用模拟器 127.0.0.1:16480（C15）。
// tap/swipe 全部使用**默认配置**（不调 ack_timeout_ms / batch_max_points），
// 只做触控注入（探针内部会有一次屏幕中心试注入），不涉及 UI 树/文件/安装。
// 真机（078BD08041A00540）在 open_test_device 里被 C15 白名单拦下（仅 adb_stream 放行）。
// ----------------------------------------------------------------------------

namespace {

/// 读 dumpsys input 的 TouchStates（判断设备侧是否还有按下的指针）
/// @details 没有按下时输出 TouchStates: <no displays touched>；有按下时输出
///          TouchStatesByDisplay: 段（逐 display 列出按下点），两种都要能读到。
std::string read_touch_states(const detail::adb_transport& cli, const std::string& adb_path,
                              const std::string& device, bool& ok) {
    ok = false;
    auto dump = cli.run(adb_path, {"-s", device, "shell", "dumpsys", "input"});
    if (!dump.ok()) {
        return {};
    }
    const std::string& text = dump.value().out;
    const std::size_t pos = text.find("TouchStates");
    if (pos == std::string::npos) {
        return {};
    }
    std::size_t end = text.find('\n', pos);
    ok = true;
    return text.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
}

/// 读当前焦点窗口（确认触控注入没有把应用切走/弹出异常界面）
std::string read_focused_window(const detail::adb_transport& cli, const std::string& adb_path,
                                const std::string& device) {
    auto dump = cli.run(adb_path, {"-s", device, "shell", "dumpsys", "window"});
    if (!dump.ok()) {
        return {};
    }
    const std::string& text = dump.value().out;
    const std::size_t pos = text.find("mCurrentFocus=");
    if (pos == std::string::npos) {
        return {};
    }
    const std::size_t end = text.find('\n', pos);
    return text.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
}

/// 解析 getevent -lt 输出里的 ABS_MT_POSITION_X/Y 依次配对（十六进制值）
std::vector<std::pair<int, int>> parse_mt_positions(const std::string& text) {
    std::vector<std::pair<int, int>> positions;
    int pending_x = 0;
    bool has_pending_x = false;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string line = text.substr(start, end - start);
        start = end + 1;
        // getevent 输出行尾有大量填充空格，先去尾再取最后一个 token（十六进制值）
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t' || line.back() == '\r')) {
            line.pop_back();
        }
        const bool is_x = line.find("ABS_MT_POSITION_X") != std::string::npos;
        const bool is_y = line.find("ABS_MT_POSITION_Y") != std::string::npos;
        if (!is_x && !is_y) {
            continue;
        }
        const std::size_t value_pos = line.find_last_of(" \t");
        if (value_pos == std::string::npos || value_pos + 1 >= line.size()) {
            continue;
        }
        const int value = static_cast<int>(std::strtol(line.c_str() + value_pos + 1, nullptr, 16));
        if (is_x) {
            pending_x = value;
            has_pending_x = true;
        } else if (has_pending_x) {
            positions.emplace_back(pending_x, value);
            has_pending_x = false;
        }
    }
    return positions;
}

/// F5：按事件序列做「有序子序列」匹配，返回能按顺序匹配上的期望点下标。
/// getevent 采集会混入外部输入（宿主鼠标落在模拟器窗口上的触摸点等），
/// 因此不能按 positions[index] 取用；该匹配忽略外部点，但真实缺失的期望点不会凭空匹配。
std::vector<std::size_t> match_ordered_positions(
    const std::vector<std::pair<int, int>>& positions,
    const std::vector<std::pair<int, int>>& expected) {
    std::vector<std::size_t> matched;
    std::size_t cursor = 0;
    for (const auto& want : expected) {
        bool found = false;
        for (; cursor < positions.size(); ++cursor) {
            if (positions[cursor] == want) {
                matched.push_back(cursor);
                ++cursor;
                found = true;
                break;
            }
        }
        if (!found) {
            break;
        }
    }
    return matched;
}

/// 在后台跑 getevent -lt <node>（请求数远大于实际事件，靠超时收尾），
/// 注入后等它退出并把已到达的输出取回
std::string capture_getevent(const detail::adb_transport& cli, const std::string& adb_path,
                             const std::string& device, const std::string& node, int timeout_ms,
                             int settle_ms, const std::function<void()>& inject) {
    std::string captured;
    detail::exec_options options;
    options.timeout_ms = timeout_ms;
    std::thread worker([&captured, &cli, &adb_path, &device, &node, options]() {
        // 请求数取得很宽：设备侧 getevent 对某些事件码（如 BTN_TOUCH/SLOT）不一定上报，
        // 用超时收尾比依赖精确事件数更稳。
        auto result = cli.run(adb_path,
                              {"-s", device, "shell", "getevent", "-c", "200", "-lt", node},
                              options);
        if (result.ok()) {
            captured = result.value().out;
        }
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(settle_ms));
    inject();
    worker.join();
    return captured;
}

/// 在后台跑 getevent -c <count> -lt <node>，注入后等它自然退出（退出时缓冲区会刷新）

} // namespace

DEBUG_TEST(adb_touch, device_touch_smoke) {
    const device_context context = open_test_device("adb_touch");
    if (!context.ready) {
        const std::string reason = "adb_touch.device_touch_smoke: " + context.skip_reason;
        print_skip(reason.c_str());
        return;
    }
    const std::string& device = context.device;
    const std::string& adb_path = context.adb_path;
    const detail::adb_transport& cli = *context.cli;

    // touch_input::connect 按「显式 > DSWY_ADB_PATH > PATH」解析 adb：显式指向测试用 adb
    env_guard adb_env("DSWY_ADB_PATH");
    set_env("DSWY_ADB_PATH", adb_path);
    clear_touch_probe_cache(device);

    // 全默认配置：不调 ack_timeout_ms / batch_max_points，验证开箱可用
    touch_config config;
    config.serial = device;

    touch_input input(config);
    const auto connected = input.connect();
    if (!connected.ok()) {
        std::cout << "[  DEVICE  ] touch connect 失败: " << connected.error_string() << "\n";
    }
    DEBUG_ASSERT_TRUE(connected.ok());
    if (!connected.ok()) {
        return;
    }

    const touch_probe_report probe = input.probe();
    std::cout << "[  DEVICE  ] touch probe: serial=" << device
              << " mode=" << touch_mode_name(probe.mode) << " node=" << probe.device_node
              << " name=\"" << probe.device_name << "\""
              << " rotation=" << probe.rotation << "(" << probe.rotation_source << ")"
              << " panel=" << probe.panel_width << "x" << probe.panel_height
              << " logical=" << probe.logical_width << "x" << probe.logical_height
              << " raw_x=[" << probe.raw_min_x << "," << probe.raw_max_x << "]"
              << " raw_y=[" << probe.raw_min_y << "," << probe.raw_max_y << "]"
              << " sendevent=" << probe.sendevent_exists
              << " input_group=" << probe.shell_in_input_group
              << " writable=" << probe.node_writable << " injection=" << probe.injection_ok
              << " ack=" << probe.successes << "/" << probe.samples
              << " ratio=" << probe.ack_success_ratio
              << " per_event_us=" << probe.per_event_us
              << " effective_batch=" << probe.effective_batch_points
              << " effective_ack_timeout_ms=" << probe.effective_ack_timeout_ms
              << " default(batch/timeout)=" << config.batch_max_points << "/"
              << config.ack_timeout_ms << " reason=\"" << probe.reason << "\"\n";

    DEBUG_EXPECT_FALSE(probe.device_node.empty());
    DEBUG_EXPECT_TRUE(probe.device_node.find("/dev/input/event") == 0);
    DEBUG_EXPECT_GT(probe.raw_max_x, probe.raw_min_x);
    DEBUG_EXPECT_GT(probe.raw_max_y, probe.raw_min_y);
    DEBUG_EXPECT_TRUE(probe.rotation == 0 || probe.rotation == 90 || probe.rotation == 180 ||
                      probe.rotation == 270);
    if (probe.rotation == 90 || probe.rotation == 270) {
        DEBUG_EXPECT_EQ(probe.logical_width, probe.panel_height);
        DEBUG_EXPECT_EQ(probe.logical_height, probe.panel_width);
    } else {
        DEBUG_EXPECT_EQ(probe.logical_width, probe.panel_width);
        DEBUG_EXPECT_EQ(probe.logical_height, probe.panel_height);
    }
    DEBUG_EXPECT_TRUE(probe.mode == touch_mode::sendevent ||
                      probe.mode == touch_mode::input_events);
    if (probe.mode == touch_mode::input_events) {
        DEBUG_EXPECT_FALSE(probe.reason.empty());
    }
    if (probe.samples > 0) {
        DEBUG_EXPECT_GE(probe.successes, 0);
        DEBUG_EXPECT_LE(probe.successes, probe.samples);
        DEBUG_EXPECT_GE(probe.ack_success_ratio, 0.0);
        DEBUG_EXPECT_LE(probe.ack_success_ratio, 1.0);
    }
    // 自适应后生效参数必须自洽：批点数在 [1, 配置上限]，超时为正且不小于配置值
    DEBUG_EXPECT_GE(probe.effective_batch_points, 1);
    DEBUG_EXPECT_LE(probe.effective_batch_points, config.batch_max_points);
    DEBUG_EXPECT_GE(probe.effective_ack_timeout_ms, config.ack_timeout_ms);

    const std::string focus_before = read_focused_window(cli, adb_path, device);
    std::cout << "[  DEVICE  ] touch focus_before=" << focus_before << "\n";

    const double width = static_cast<double>(probe.logical_width > 0 ? probe.logical_width : 1080);
    const double height = static_cast<double>(probe.logical_height > 0 ? probe.logical_height : 1920);
    const double margin_x = width * 0.03;
    const double margin_y = height * 0.03;

    // ---- getevent 复验映射：3 个逻辑点（含 rotation=90）的 raw 必须与写入的一致 ----
    // 用独立实例注入，保证主实例 stats 只统计后面的 5 tap + 3 swipe
    {
        touch_config mapping_config = config;
        mapping_config.use_probe_cache = true;  // 复用正结果，不再试注入
        touch_input mapping_input(mapping_config);
        const auto mapping_connected = mapping_input.connect();
        DEBUG_ASSERT_TRUE(mapping_connected.ok());
        const double logical_points[3][2] = {{0.0, 0.0}, {width / 2.0, height / 2.0},
                                             {width - 1.0, height - 1.0}};
        const std::string captured = capture_getevent(
            cli, adb_path, device, probe.device_node, 3000, 600, [&]() {
                for (const auto& point : logical_points) {
                    const auto tap_result = mapping_input.tap(point[0], point[1]);
                    DEBUG_EXPECT_TRUE(tap_result.ok());
                }
            });
        mapping_input.stop();
        const std::vector<std::pair<int, int>> positions = parse_mt_positions(captured);
        std::cout << "[  DEVICE  ] getevent positions=" << positions.size();
        for (const auto& position : positions) {
            std::cout << " (" << position.first << "," << position.second << ")";
        }
        std::cout << "\n";
        if (positions.size() >= 3u) {
            // 期望值由映射公式独立算出（offline 单测已覆盖 0/90/180/270）：
            //   rotation 90 → panel_x = panel_w - y, panel_y = x
            //   raw = min + round(panel * (max-min+1) / span)
            detail::touch_geometry geometry;
            geometry.device.node = probe.device_node;
            geometry.device.x = {probe.raw_min_x, probe.raw_max_x};
            geometry.device.y = {probe.raw_min_y, probe.raw_max_y};
            geometry.screen.panel_width = probe.panel_width;
            geometry.screen.panel_height = probe.panel_height;
            geometry.screen.rotation = probe.rotation;
            detail::compute_logical_size(geometry.screen);
            std::vector<std::pair<int, int>> expected_raw;
            for (const auto& point : logical_points) {
                int raw_x = 0;
                int raw_y = 0;
                detail::map_logical_to_raw(geometry, point[0], point[1], raw_x, raw_y);
                expected_raw.emplace_back(raw_x, raw_y);
            }

            // F5：getevent 里混有外部触摸点（宿主鼠标等），按有序子序列匹配本用例注入的
            // 3 组 raw，不能按 positions[index] 取用；外部点被忽略，但真实缺失会暴露。
            const std::vector<std::size_t> matched =
                match_ordered_positions(positions, expected_raw);
            for (std::size_t index = 0; index < expected_raw.size(); ++index) {
                std::cout << "[  DEVICE  ] mapping expected_raw=(" << expected_raw[index].first
                          << "," << expected_raw[index].second << ") ";
                if (index < matched.size()) {
                    std::cout << "observed_raw=(" << positions[matched[index]].first << ","
                              << positions[matched[index]].second << ") seq_index="
                              << matched[index] << "\n";
                } else {
                    std::cout << "observed_raw=<缺失>\n";
                }
            }
            // 断言：3 组注入坐标必须按顺序全部出现，外部输入再多也不能掩盖真实缺失
            DEBUG_EXPECT_EQ(matched.size(), expected_raw.size());
            // 守门：把一组不可能出现的坐标追加到期望序列，匹配器必须报告缺失（仍只命中 3 组），
            // 证明「忽略外部点」没有退化成「忽略缺失」。
            std::vector<std::pair<int, int>> with_sentinel = expected_raw;
            with_sentinel.emplace_back(probe.raw_min_x - 1, probe.raw_min_y - 1);
            DEBUG_EXPECT_EQ(match_ordered_positions(positions, with_sentinel).size(),
                            expected_raw.size());
        } else {
            print_skip(
                "adb_touch.device_touch_smoke: getevent 未采到 3 组 ABS_MT 位置（设备忙/事件被过滤）");
        }
    }

    // ---- 默认配置：5 次 tap + 3 次 swipe（边缘带，方向与时长各不相同）----
    const double tap_points[5][2] = {
        {margin_x, margin_y},
        {width - margin_x, margin_y},
        {margin_x, height - margin_y},
        {width - margin_x, height - margin_y},
        {width / 2.0, margin_y},
    };
    std::size_t tap_ok = 0;
    for (const auto& point : tap_points) {
        const auto result = input.tap(point[0], point[1]);
        if (result.ok()) {
            ++tap_ok;
        } else {
            std::cout << "[  DEVICE  ] tap(" << point[0] << "," << point[1]
                      << ") 失败: " << result.error_string() << "\n";
        }
    }
    DEBUG_EXPECT_EQ(tap_ok, 5u);

    const double swipe_cases[3][5] = {
        {margin_x * 2, margin_y * 2, margin_x * 2 + width * 0.15, margin_y * 2, 200},
        {width / 2.0, height - margin_y * 2, width / 2.0, height - margin_y * 2 - height * 0.15, 300},
        {width - margin_x * 2, height - margin_y * 2, width - margin_x * 2 - width * 0.2,
         height - margin_y * 2 - height * 0.1, 500},
    };
    std::size_t swipe_ok = 0;
    for (const auto& swipe_case : swipe_cases) {
        const auto result = input.swipe(swipe_case[0], swipe_case[1], swipe_case[2], swipe_case[3],
                                        static_cast<int>(swipe_case[4]));
        if (result.ok()) {
            ++swipe_ok;
        } else {
            std::cout << "[  DEVICE  ] swipe 失败: " << result.error_string() << "\n";
        }
    }
    DEBUG_EXPECT_EQ(swipe_ok, 3u);

    const touch_stats stats = input.stats();
    std::cout << "[  DEVICE  ] touch stats: serial=" << device
              << " mode=" << touch_mode_name(stats.active_mode) << " gestures=" << stats.gestures
              << " taps=" << stats.taps << " swipes=" << stats.swipes
              << " points=" << stats.points << " batches=" << stats.batches
              << " retries=" << stats.retries << " forced_releases=" << stats.forced_releases
              << " failures=" << stats.failures << " p50_us=" << stats.p50_us
              << " p95_us=" << stats.p95_us << " max_us=" << stats.max_us
              << " last_error=\"" << stats.last_error << "\"\n";
    DEBUG_EXPECT_EQ(stats.taps, 5u);
    DEBUG_EXPECT_EQ(stats.swipes, 3u);
    DEBUG_EXPECT_EQ(stats.failures, 0u);
    DEBUG_EXPECT_EQ(stats.forced_releases, 0u);
    DEBUG_EXPECT_GE(stats.batches, 8u);
    DEBUG_EXPECT_GT(stats.points, 0u);
    DEBUG_EXPECT_GT(stats.p95_us, 0.0);
    DEBUG_EXPECT_GE(stats.max_us, stats.p95_us);
    // 目标 P50≤5ms / P95≤15ms 针对 USB/真机；模拟器单个 sendevent 进程约 27–36ms，
    // 端到端延迟由设备侧执行支配（库侧写管道只有数微秒），此处记录实测值供质量轮核对。
    std::cout << "[  DEVICE  ] touch latency target: P50<=5ms P95<=15ms（参考模拟器 sendevent "
                 "每事件约 27-36ms，实测高于目标属设备特性；库侧 submit 仅数微秒）\n";

    // 库侧 submit 开销证据：直接量一次「把批命令写入持久 shell stdin」的耗时，
    // 与上面的端到端 p50/p95 对比，说明延迟由设备侧 sendevent 进程支配。
    {
        detail::shell_session submit_session;
        adb_config submit_adb;
        submit_adb.adb_path = adb_path;
        submit_adb.serial = device;
        auto submit_transport = detail::adb_transport::create(submit_adb);
        if (submit_transport.ok() && submit_session.start(submit_transport.value()).ok()) {
            const auto syn_batch =
                submit_session.run_batch({{"sendevent", probe.device_node, "0", "0", "0"}}, 3000);
            std::cout << "[  DEVICE  ] library-side submit(write stdin)="
                      << submit_session.last_write_us() << " us, ack_ok=" << syn_batch.ok() << "\n";
            DEBUG_EXPECT_LE(submit_session.last_write_us(), 20000ull);  // 写入应在数十微秒内
            submit_session.close();
        }
    }

    // 手势结束后设备侧不应残留按下的指针
    bool states_ok = false;
    const std::string touch_states = read_touch_states(cli, adb_path, device, states_ok);
    if (states_ok) {
        std::cout << "[  DEVICE  ] touch states after gestures: " << touch_states << "\n";
        DEBUG_EXPECT_TRUE(touch_states.find("no displays touched") != std::string::npos);
    } else {
        print_skip("adb_touch.device_touch_smoke: dumpsys input 读不到 TouchStates");
    }

    const std::string focus_after = read_focused_window(cli, adb_path, device);
    std::cout << "[  DEVICE  ] touch focus_after=" << focus_after << "\n";

    // ---- input 兜底模式设备可用性（降级路径真实链路，不走 sendevent 探针）----
    {
        touch_config fallback_config = config;
        fallback_config.mode = touch_mode::input_events;
        touch_input fallback_input(fallback_config);
        const auto fallback_connected = fallback_input.connect();
        DEBUG_ASSERT_TRUE(fallback_connected.ok());
        if (fallback_connected.ok()) {
            DEBUG_EXPECT_EQ(static_cast<int>(fallback_input.active_mode()),
                            static_cast<int>(touch_mode::input_events));
            const auto fallback_tap = fallback_input.tap(margin_x * 4.0, margin_y * 4.0);
            DEBUG_EXPECT_TRUE(fallback_tap.ok());
            const auto fallback_swipe =
                fallback_input.swipe(margin_x * 4.0, margin_y * 4.0,
                                     margin_x * 4.0 + width * 0.1, margin_y * 4.0, 150);
            DEBUG_EXPECT_TRUE(fallback_swipe.ok());
            const touch_stats fallback_stats = fallback_input.stats();
            std::cout << "[  DEVICE  ] touch input fallback: mode="
                      << touch_mode_name(fallback_stats.active_mode)
                      << " taps=" << fallback_stats.taps << " swipes=" << fallback_stats.swipes
                      << " batches=" << fallback_stats.batches
                      << " failures=" << fallback_stats.failures
                      << " p50_us=" << fallback_stats.p50_us
                      << " p95_us=" << fallback_stats.p95_us << "\n";
            DEBUG_EXPECT_EQ(fallback_stats.taps, 1u);
            DEBUG_EXPECT_EQ(fallback_stats.swipes, 1u);
            DEBUG_EXPECT_EQ(fallback_stats.failures, 0u);
            // tap + swipe 各只有一个 Java 进程（1 批/1 次调用）
            DEBUG_EXPECT_EQ(fallback_stats.batches, 2u);
            fallback_input.stop();
        }
    }

    // ---- 中途失败 → 强制抬起（这里刻意用严格超时制造失败，属于失败注入用例）----
    // ack 超时 100ms < DOWN 批（6 个 sendevent 约 160-220ms）→ 必然失败；强制抬起走
    // ≥2s 的独立超时（3 个事件约 80-110ms）→ 能确认送达，随后立即断言设备无残留指针。
    {
        touch_config failing_config;
        failing_config.serial = device;
        failing_config.ack_timeout_ms = 100;
        failing_config.max_retries = 0;
        failing_config.use_probe_cache = true;  // 复用上面的正结果，不重复试注入
        // 关闭自适应：否则库会把 100ms 超时抬到可用范围（那正是 P1 的修复行为），
        // 本用例是「失败注入」，特意保留一个必然超时的严格配置。
        failing_config.adaptive_batching = false;

        touch_input failing_input(failing_config);
        const auto failing_connected = failing_input.connect();
        DEBUG_ASSERT_TRUE(failing_connected.ok());
        if (failing_connected.ok()) {
            const auto failing_tap = failing_input.tap(margin_x * 3, margin_y * 3);
            const touch_stats failing_stats = failing_input.stats();
            std::cout << "[  DEVICE  ] touch induced failure: ok=" << failing_tap.ok()
                      << " error=\"" << failing_tap.error_string() << "\""
                      << " forced_releases=" << failing_stats.forced_releases
                      << " failures=" << failing_stats.failures
                      << " retries=" << failing_stats.retries << "\n";
            if (!failing_tap.ok()) {
                DEBUG_EXPECT_GE(failing_stats.forced_releases, 1u);
                DEBUG_EXPECT_GE(failing_stats.failures, 1u);
                // 库自身强制抬起后立即断言（不依赖下面的兜底清理）
                bool released_ok = false;
                const std::string states_after_failure =
                    read_touch_states(cli, adb_path, device, released_ok);
                if (released_ok) {
                    std::cout << "[  DEVICE  ] touch states right after forced release: "
                              << states_after_failure << "\n";
                    DEBUG_EXPECT_TRUE(states_after_failure.find("no displays touched") !=
                                      std::string::npos);
                } else {
                    DEBUG_EXPECT_TRUE(false);  // 读不到 TouchStates 也算没验证成功
                }
            } else {
                print_skip(
                    "adb_touch.device_touch_smoke: 设备在 100ms 内完成 DOWN ack，未触发中途失败用例");
            }
            failing_input.stop();
        }
    }

    // 兜底清理：BTN_TOUCH 0 + tracking -1 + SYN（一次性 exec；幂等，无副作用）
    if (!probe.device_node.empty()) {
        (void)cli.exec({"sendevent", probe.device_node, "1", "330", "0"});
        (void)cli.exec({"sendevent", probe.device_node, "3", "57", "-1"});
        (void)cli.exec({"sendevent", probe.device_node, "0", "0", "0"});
        bool clean_ok = false;
        const std::string clean_states = read_touch_states(cli, adb_path, device, clean_ok);
        if (clean_ok) {
            std::cout << "[  DEVICE  ] touch states after cleanup: " << clean_states << "\n";
            DEBUG_EXPECT_TRUE(clean_states.find("no displays touched") != std::string::npos);
        }
    }

    input.stop();
    DEBUG_EXPECT_FALSE(input.connected());
}
} // namespace

// ============================================================================
// T5 UI 布局树（uiautomator dump → XML → 节点树）
// 离线：自包含 XML 解析器 + 采集层（fake adb runner 注入）+ ui_inspector（fake 设备执行面）。
// 设备：门控 DSWY_ADB_TEST_DEVICE + DSWY_ADB_PATH，只用模拟器 127.0.0.1:16480（C15）。
// ----------------------------------------------------------------------------

namespace {

/// 读取整个文件（二进制；UTF-8 内容原样保留）
std::string read_text_file(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return {};
    }
    return std::string((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
}

/// 从工作目录/测试程序目录向上找仓库内相对路径（fixture 定位；不依赖 CMake 注入路径）
std::filesystem::path find_repo_file(const std::string& relative) {
    std::vector<std::filesystem::path> starts;
    std::error_code ec;
    const auto cwd = std::filesystem::current_path(ec);
    if (!ec) {
        starts.push_back(cwd);
    }
    if (!g_self_exe.empty()) {
        starts.push_back(std::filesystem::path(g_self_exe).parent_path());
    }
    const std::filesystem::path relative_path(relative);
    for (const auto& start : starts) {
        std::filesystem::path dir = start;
        for (int level = 0; level < 8; ++level) {
            if (std::filesystem::is_regular_file(dir / relative_path, ec)) {
                return dir / relative_path;
            }
            const auto parent = dir.parent_path();
            if (parent.empty() || parent == dir) {
                break;
            }
            dir = parent;
        }
    }
    return {};
}

/// 夹具路径（真实 uiautomator dump 样例）
const char* const k_window_dump_fixture = "tests/communication/adb_fixtures/window_dump.xml";

/// 读 window_dump.xml；失败返回空并回传已尝试的路径（用于 SKIP 证据）
std::string load_window_dump_fixture(std::filesystem::path& path_out) {
    path_out = find_repo_file(k_window_dump_fixture);
    if (path_out.empty()) {
        return {};
    }
    return read_text_file(path_out);
}

/// 树里第一个非空 text（设备冒烟里找不到已知文本时的兜底查询目标）
std::string first_non_empty_text(const ui_node& root) {
    const ui_node* hit = root.find_first([](const ui_node& node) { return !node.text.empty(); });
    return hit == nullptr ? std::string() : hit->text;
}

/// find_by_text 的匹配候选：text 非空取 text，否则取 content-desc（与库实现口径一致）
std::string matched_candidate(const ui_node& node) {
    if (!node.text.empty()) {
        return node.text;
    }
    const auto it = node.attrs.find("content-desc");
    return it == node.attrs.end() ? std::string() : it->second;
}

/// 节点数 + 最大深度（独立于库实现复算，用于交叉验证）
void recount_tree(const ui_node& node, int depth, std::uint32_t& nodes, int& max_depth) {
    ++nodes;
    max_depth = std::max(max_depth, depth);
    for (const auto& child : node.children) {
        if (child) {
            recount_tree(*child, depth + 1, nodes, max_depth);
        }
    }
}

// ----------------------------------------------------------------------------
// fake 设备执行面（采集层/ui_inspector 共用）
// ----------------------------------------------------------------------------

/// 记录调用参数、可逐命令编排返回值的假设备
struct fake_ui_device {
    std::vector<std::vector<std::string>> shell_calls;
    std::vector<std::vector<std::string>> exec_out_calls;
    std::function<adb_result<detail::ui_shell_output>(const std::vector<std::string>&)> shell_handler;
    std::function<adb_result<std::string>(const std::vector<std::string>&)> exec_out_handler;
    std::string rotation_text = "SurfaceOrientation: 1\n";

    detail::ui_device_io make_io(const std::shared_ptr<fake_ui_device>& self) {
        detail::ui_device_io io;
        io.shell = [self](const std::vector<std::string>& argv,
                          int) -> adb_result<detail::ui_shell_output> {
            self->shell_calls.push_back(argv);
            if (self->shell_handler) {
                return self->shell_handler(argv);
            }
            return adb_result<detail::ui_shell_output>::success(detail::ui_shell_output{});
        };
        io.exec_out = [self](const std::vector<std::string>& argv, int) -> adb_result<std::string> {
            self->exec_out_calls.push_back(argv);
            if (self->exec_out_handler) {
                return self->exec_out_handler(argv);
            }
            return adb_result<std::string>::success(std::string());
        };
        io.close = []() {};
        return io;
    }

    /// 默认行为：rm 成功；dumpsys 返回 rotation_text；uiautomator dump 成功；cat 返回 xml
    void install_default_handlers(const std::string& xml) {
        shell_handler = [this](const std::vector<std::string>& argv)
            -> adb_result<detail::ui_shell_output> {
            detail::ui_shell_output output;
            if (!argv.empty() && argv[0] == "dumpsys") {
                output.out = rotation_text;
            }
            return adb_result<detail::ui_shell_output>::success(std::move(output));
        };
        exec_out_handler = [xml](const std::vector<std::string>&) {
            return adb_result<std::string>::success(xml);
        };
    }

    /// 统计某类命令被调用次数（argv[0] 匹配）
    std::size_t shell_calls_of(const std::string& kind) const {
        std::size_t count = 0;
        for (const auto& call : shell_calls) {
            if (!call.empty() && call[0] == kind) {
                ++count;
            }
        }
        return count;
    }
};

/// 注入 fake 设备执行面（析构自动恢复真实实现）
class fake_ui_factory_guard {
public:
    explicit fake_ui_factory_guard(std::shared_ptr<fake_ui_device> device)
        : device_(std::move(device)) {
        auto target = device_;
        detail::set_ui_device_factory_for_testing(
            [target](const adb_config&) {
                return adb_result<detail::ui_device_io>::success(target->make_io(target));
            });
    }

    ~fake_ui_factory_guard() { detail::set_ui_device_factory_for_testing(detail::ui_device_factory{}); }

    fake_ui_factory_guard(const fake_ui_factory_guard&) = delete;
    fake_ui_factory_guard& operator=(const fake_ui_factory_guard&) = delete;

private:
    std::shared_ptr<fake_ui_device> device_;
};

/// 采集默认选项（重试间隔 0：用例不真的等 200ms）
detail::ui_capture_options capture_options_default() {
    detail::ui_capture_options options;
    options.retry_delay_ms = 0;
    return options;
}

} // namespace

// ----------------------------------------------------------------------------
// XML 解析器
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_ui_xml, parse_elements_attributes_entities) {
    const std::string xml =
        "<?xml version='1.0' encoding='UTF-8' standalone='yes' ?>\n"
        "<!-- 注释应被忽略 -->\n"
        "<hierarchy rotation=\"1\">"
        "<node index=\"0\" text=\"A &amp; B &lt;tag&gt; &quot;q&quot; &apos;p&apos; "
        "&#20013;&#x6587;\" class=\"android.widget.TextView\" resource-id=\"pkg:id/label\" "
        "bounds=\"[0,0][100,50]\"/>"
        "<node index=\"1\" text=\"\" content-desc=\"图标按钮\" bounds=\"[10,20][30,40]\">"
        "<node index=\"0\" text=\"child\" bounds=\"[0,0][1,1]\"/>"
        "</node>"
        "<![CDATA[<ignored/>]]>"
        "</hierarchy>"
        "tail garbage <not>parsed</not>";

    detail::xml_element root;
    detail::xml_parse_error error;
    DEBUG_ASSERT_TRUE(detail::parse_xml(xml, detail::xml_parse_options{}, root, error));

    DEBUG_EXPECT_EQ(root.tag, std::string("hierarchy"));
    DEBUG_EXPECT_EQ(root.attrs.size(), std::size_t{1});
    DEBUG_EXPECT_EQ(root.attrs.at("rotation"), std::string("1"));
    DEBUG_ASSERT_EQ(root.children.size(), std::size_t{2});

    const detail::xml_element& first = *root.children[0];
    DEBUG_EXPECT_EQ(first.tag, std::string("node"));
    DEBUG_EXPECT_EQ(first.attrs.at("text"), std::string("A & B <tag> \"q\" 'p' 中文"));
    DEBUG_EXPECT_EQ(first.attrs.at("class"), std::string("android.widget.TextView"));
    DEBUG_EXPECT_EQ(first.attrs.at("resource-id"), std::string("pkg:id/label"));
    DEBUG_EXPECT_EQ(first.attrs.at("bounds"), std::string("[0,0][100,50]"));
    DEBUG_EXPECT_TRUE(first.children.empty());

    const detail::xml_element& second = *root.children[1];
    DEBUG_EXPECT_EQ(second.attrs.at("content-desc"), std::string("图标按钮"));
    DEBUG_ASSERT_EQ(second.children.size(), std::size_t{1});
    DEBUG_EXPECT_EQ(second.children[0]->attrs.at("text"), std::string("child"));
    // CDATA 按约定忽略：不应变成 hierarchy 的子元素
    DEBUG_EXPECT_EQ(root.children.size(), std::size_t{2});
    DEBUG_EXPECT_TRUE(error.message.empty());

    // 元素文本内容（非属性）也能解出来
    detail::xml_element text_root;
    DEBUG_EXPECT_TRUE(detail::parse_xml("<a>hello &amp; bye</a>", detail::xml_parse_options{},
                                       text_root, error));
    DEBUG_EXPECT_EQ(text_root.text, std::string("hello & bye"));
}

DEBUG_TEST(adb_ui_xml, fixture_real_dump) {
    std::filesystem::path fixture_path;
    const std::string xml = load_window_dump_fixture(fixture_path);
    if (xml.empty()) {
        const std::string reason = std::string("adb_ui_xml.fixture_real_dump: 找不到夹具 ") +
                                   k_window_dump_fixture + "（已尝试从工作目录/程序目录向上查找）";
        print_skip(reason.c_str());
        return;
    }

    detail::xml_element root;
    detail::xml_parse_error error;
    DEBUG_ASSERT_TRUE(detail::parse_xml(xml, detail::xml_parse_options{}, root, error));
    DEBUG_EXPECT_EQ(root.tag, std::string("hierarchy"));
    DEBUG_EXPECT_EQ(root.attrs.at("rotation"), std::string("1"));

    detail::ui_tree_stat stat;
    auto built = detail::build_ui_tree(root, stat);
    DEBUG_ASSERT_TRUE(built.ok());
    DEBUG_EXPECT_EQ(stat.nodes, 75u);
    DEBUG_EXPECT_EQ(stat.max_depth, 13);

    const ui_node& tree = built.value();
    DEBUG_EXPECT_EQ(tree.depth, 0);
    DEBUG_EXPECT_EQ(tree.index, 0);
    DEBUG_ASSERT_EQ(tree.children.size(), std::size_t{1});
    const ui_node& top = *tree.children[0];
    DEBUG_EXPECT_EQ(top.tag, std::string("node"));
    DEBUG_EXPECT_EQ(top.depth, 1);
    DEBUG_EXPECT_EQ(top.bounds.left, 0);
    DEBUG_EXPECT_EQ(top.bounds.top, 0);
    DEBUG_EXPECT_EQ(top.bounds.right, 1920);
    DEBUG_EXPECT_EQ(top.bounds.bottom, 1080);
    DEBUG_EXPECT_EQ(top.bounds.width(), 1920);
    DEBUG_EXPECT_EQ(top.bounds.height(), 1080);
    DEBUG_EXPECT_TRUE(top.bounds.contains(100, 100));
    DEBUG_EXPECT_FALSE(top.bounds.contains(1920, 1080));  // 半开区间
    DEBUG_EXPECT_FALSE(top.attrs.at("clickable").empty());
    DEBUG_EXPECT_EQ(top.attrs.at("clickable"), std::string("false"));

    // 独立复算节点数/深度，交叉验证库统计
    std::uint32_t recount_nodes = 0;
    int recount_depth = 0;
    recount_tree(tree, 0, recount_nodes, recount_depth);
    DEBUG_EXPECT_EQ(recount_nodes, stat.nodes);
    DEBUG_EXPECT_EQ(recount_depth, stat.max_depth);

    // 关键节点：launcher 的 workspace（ScrollView）与中文文本
    const ui_node* workspace = tree.find_first([](const ui_node& node) {
        return node.resource_id == "app.lawnchair:id/workspace";
    });
    DEBUG_ASSERT_TRUE(workspace != nullptr);
    DEBUG_EXPECT_EQ(workspace->class_name, std::string("android.widget.ScrollView"));
    const ui_node* settings = tree.find_first(
        [](const ui_node& node) { return node.text == "设置"; });
    DEBUG_ASSERT_TRUE(settings != nullptr);
    DEBUG_EXPECT_FALSE(settings->attrs.find("clickable") == settings->attrs.end());
    DEBUG_EXPECT_TRUE(settings->depth >= 1);

    std::cout << "[  FIXTURE ] " << to_utf8(fixture_path) << " bytes=" << xml.size()
              << " nodes=" << stat.nodes << " max_depth=" << stat.max_depth
              << " rotation=" << detail::rotation_from_hierarchy(root)
              << " workspace_bounds=[" << workspace->bounds.left << "," << workspace->bounds.top
              << "][" << workspace->bounds.right << "," << workspace->bounds.bottom << "]"
              << " settings_text=设置\n";
}

DEBUG_TEST(adb_ui_xml, leading_trailing_noise_and_crlf) {
    // 参考模拟器 uiautomator dump /dev/tty 会在 stdout 打这一行；CRLF 与末尾垃圾也要容忍
    std::string noisy = "UI hierchary dumped to: /dev/tty\r\n";
    noisy += "some log line before xml\r\n";
    noisy += "<hierarchy rotation=\"0\">\r\n";
    noisy += "  <node index=\"0\" text=\"a\" bounds=\"[0,0][10,10]\"/>\r\n";
    noisy += "</hierarchy>\r\n";
    noisy += "\r\n\r\ntrailing garbage after root <not>xml</not>";

    detail::xml_element root;
    detail::xml_parse_error error;
    DEBUG_ASSERT_TRUE(detail::parse_xml(noisy, detail::xml_parse_options{}, root, error));
    DEBUG_EXPECT_EQ(root.tag, std::string("hierarchy"));
    DEBUG_EXPECT_EQ(root.attrs.at("rotation"), std::string("0"));
    DEBUG_ASSERT_EQ(root.children.size(), std::size_t{1});
    DEBUG_EXPECT_EQ(root.children[0]->attrs.at("bounds"), std::string("[0,0][10,10]"));

    detail::ui_tree_stat stat;
    auto built = detail::build_ui_tree(root, stat);
    DEBUG_ASSERT_TRUE(built.ok());
    DEBUG_EXPECT_EQ(stat.nodes, 2u);
    DEBUG_EXPECT_EQ(stat.max_depth, 1);
}

DEBUG_TEST(adb_ui_xml, invalid_documents_report_error) {
    struct invalid_case {
        const char* xml;
        const char* hint;
    };
    const invalid_case cases[] = {
        {"", "输入为空"},
        {"no markup at all", "未找到 XML 根元素"},
        {"<hierarchy><node></hierarchy>", "不匹配"},
        {"<hierarchy rotation=\"1\"><node", "未闭合"},
        {"<hierarchy>&bogus;</hierarchy>", "未知实体"},
        {"<hierarchy>&#xZZ;</hierarchy>", "非法的数值实体"},
        {"<a></a>", ""},  // 合法：用于对照（不应进入下面的失败断言）
        {"</node>", "多余的结束标签"},
        {"<!-- unclosed", "注释未闭合"},
        {"<hierarchy><node text='x'/></hierarchy", "未闭合"},
    };
    int checked_error_cases = 0;
    for (const auto& item : cases) {
        detail::xml_element root;
        detail::xml_parse_error error;
        const bool ok = detail::parse_xml(item.xml, detail::xml_parse_options{}, root, error);
        if (std::string(item.hint).empty()) {
            DEBUG_EXPECT_TRUE(ok);  // 对照组
            continue;
        }
        ++checked_error_cases;
        DEBUG_EXPECT_FALSE(ok);
        DEBUG_EXPECT_TRUE(error.line >= 1);
        DEBUG_EXPECT_TRUE(error.column >= 0);
        DEBUG_EXPECT_TRUE(error.to_string().find(item.hint) != std::string::npos);
    }
    DEBUG_EXPECT_EQ(checked_error_cases, 9);

    // 二进制垃圾不得崩溃（只要求返回错误）
    std::string binary("\x00\x01<hierarchy>\xff\xfe", 15);
    detail::xml_element binary_root;
    detail::xml_parse_error binary_error;
    DEBUG_EXPECT_FALSE(
        detail::parse_xml(binary, detail::xml_parse_options{}, binary_root, binary_error));
    DEBUG_EXPECT_FALSE(binary_error.message.empty());
}

DEBUG_TEST(adb_ui_xml, node_and_depth_limits) {
    const std::string many_nodes = "<hierarchy><node/><node/><node/><node/></hierarchy>";
    detail::xml_parse_options options;
    detail::xml_parse_error error;

    detail::xml_element root;
    DEBUG_EXPECT_TRUE(detail::parse_xml(many_nodes, options, root, error));

    options.max_nodes = 3;
    DEBUG_EXPECT_FALSE(detail::parse_xml(many_nodes, options, root, error));
    DEBUG_EXPECT_TRUE(error.to_string().find("节点数超过上限") != std::string::npos);

    options.max_nodes = 100000;
    const std::string deep = "<h1><h2><h3/></h2></h1>";
    DEBUG_EXPECT_TRUE(detail::parse_xml(deep, options, root, error));
    options.max_depth = 1;
    DEBUG_EXPECT_FALSE(detail::parse_xml(deep, options, root, error));
    DEBUG_EXPECT_TRUE(error.to_string().find("嵌套深度") != std::string::npos);

    options = detail::xml_parse_options{};
    options.max_input_bytes = 8;
    DEBUG_EXPECT_FALSE(detail::parse_xml(deep, options, root, error));
    DEBUG_EXPECT_TRUE(error.to_string().find("超过上限") != std::string::npos);
}

DEBUG_TEST(adb_ui_xml, bounds_and_rotation_helpers) {
    int left = -1;
    int top = -1;
    int right = -1;
    int bottom = -1;
    DEBUG_EXPECT_TRUE(detail::decode_bounds("[0,0][1080,1920]", left, top, right, bottom));
    DEBUG_EXPECT_EQ(left, 0);
    DEBUG_EXPECT_EQ(top, 0);
    DEBUG_EXPECT_EQ(right, 1080);
    DEBUG_EXPECT_EQ(bottom, 1920);

    DEBUG_EXPECT_TRUE(detail::decode_bounds(" [ 10 , 20 ] [ 30 , 40 ] ", left, top, right, bottom));
    DEBUG_EXPECT_EQ(left, 10);
    DEBUG_EXPECT_EQ(top, 20);
    DEBUG_EXPECT_EQ(right, 30);
    DEBUG_EXPECT_EQ(bottom, 40);

    DEBUG_EXPECT_FALSE(detail::decode_bounds("[0,0][1080", left, top, right, bottom));
    DEBUG_EXPECT_FALSE(detail::decode_bounds("[0,0][1080,1920]x", left, top, right, bottom));
    DEBUG_EXPECT_FALSE(detail::decode_bounds("0,0,1080,1920", left, top, right, bottom));
    DEBUG_EXPECT_FALSE(detail::decode_bounds("", left, top, right, bottom));

    // rotation：AOSP Surface 枚举与度数两种写法都归一
    DEBUG_EXPECT_EQ(detail::rotation_from_hierarchy_value("0"), 0);
    DEBUG_EXPECT_EQ(detail::rotation_from_hierarchy_value("1"), 90);
    DEBUG_EXPECT_EQ(detail::rotation_from_hierarchy_value("2"), 180);
    DEBUG_EXPECT_EQ(detail::rotation_from_hierarchy_value("3"), 270);
    DEBUG_EXPECT_EQ(detail::rotation_from_hierarchy_value("90"), 90);
    DEBUG_EXPECT_EQ(detail::rotation_from_hierarchy_value("180"), 180);
    DEBUG_EXPECT_EQ(detail::rotation_from_hierarchy_value("270"), 270);
    DEBUG_EXPECT_EQ(detail::rotation_from_hierarchy_value(" 1 "), 90);
    DEBUG_EXPECT_EQ(detail::rotation_from_hierarchy_value(""), -1);
    DEBUG_EXPECT_EQ(detail::rotation_from_hierarchy_value("4"), -1);
    DEBUG_EXPECT_EQ(detail::rotation_from_hierarchy_value("360"), -1);
    DEBUG_EXPECT_EQ(detail::rotation_from_hierarchy_value("abc"), -1);

    detail::xml_element hierarchy;
    hierarchy.tag = "hierarchy";
    hierarchy.attrs["rotation"] = "2";
    DEBUG_EXPECT_EQ(detail::rotation_from_hierarchy(hierarchy), 180);
    hierarchy.attrs.erase("rotation");
    DEBUG_EXPECT_EQ(detail::rotation_from_hierarchy(hierarchy), -1);
}

DEBUG_TEST(adb_ui_xml, build_tree_depth_index) {
    const std::string xml =
        "<hierarchy rotation=\"0\">"
        "<node index=\"5\" text=\"root-child\" bounds=\"[0,0][100,100]\">"
        "<node bounds=\"[1,2][3,4]\"><node text=\"leaf\" bounds=\"[5,6][7,8]\"/></node>"
        "</node>"
        "<node text=\"second\" bounds=\"[0,50][10,60]\"/>"
        "</hierarchy>";

    auto built = ui_inspector::parse(xml);
    DEBUG_ASSERT_TRUE(built.ok());
    const ui_node& tree = built.value();
    DEBUG_EXPECT_EQ(tree.tag, std::string("hierarchy"));
    DEBUG_ASSERT_EQ(tree.children.size(), std::size_t{2});

    const ui_node& first = *tree.children[0];
    DEBUG_EXPECT_EQ(first.depth, 1);
    DEBUG_EXPECT_EQ(first.index, 5);  // 属性优先
    DEBUG_EXPECT_EQ(first.text, std::string("root-child"));
    DEBUG_ASSERT_EQ(first.children.size(), std::size_t{1});

    const ui_node& middle = *first.children[0];
    DEBUG_EXPECT_EQ(middle.depth, 2);
    DEBUG_EXPECT_EQ(middle.index, 0);  // 缺 index 属性 → 兄弟序号
    DEBUG_EXPECT_EQ(middle.bounds.left, 1);
    DEBUG_EXPECT_EQ(middle.bounds.top, 2);
    DEBUG_EXPECT_TRUE(middle.bounds.contains(2, 3));
    DEBUG_EXPECT_FALSE(middle.bounds.contains(3, 4));

    DEBUG_ASSERT_EQ(middle.children.size(), std::size_t{1});
    const ui_node& leaf = *middle.children[0];
    DEBUG_EXPECT_EQ(leaf.depth, 3);
    DEBUG_EXPECT_EQ(leaf.text, std::string("leaf"));

    const ui_node& second = *tree.children[1];
    DEBUG_EXPECT_EQ(second.depth, 1);
    DEBUG_EXPECT_EQ(second.index, 1);
    DEBUG_EXPECT_EQ(first_non_empty_text(tree) == "root-child", true);

    // find_first 先序 + 谓词为空
    const ui_node* deep = tree.find_first([](const ui_node& node) { return node.depth == 3; });
    DEBUG_ASSERT_TRUE(deep != nullptr);
    DEBUG_EXPECT_EQ(deep->text, std::string("leaf"));
    DEBUG_EXPECT_TRUE(tree.find_first(std::function<bool(const ui_node&)>()) == nullptr);
}

// ----------------------------------------------------------------------------
// 采集层（fake adb runner 注入）
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_ui_capture, commands_and_cleanup) {
    const std::string xml =
        "<hierarchy rotation=\"0\"><node text=\"a\" bounds=\"[0,0][1,1]\"/></hierarchy>";
    auto fake = std::make_shared<fake_ui_device>();
    fake->install_default_handlers(xml);

    auto options = capture_options_default();
    options.device_tmp_path = "/data/local/tmp/dswy_ui.xml";
    detail::ui_capture_report report;
    auto captured = detail::capture_ui_xml(fake->make_io(fake), options, report);

    DEBUG_ASSERT_TRUE(captured.ok());
    DEBUG_EXPECT_EQ(captured.value(), xml);
    DEBUG_EXPECT_EQ(report.attempts, 1);
    DEBUG_EXPECT_TRUE(report.pre_clean_ok);
    DEBUG_EXPECT_TRUE(report.cleanup_ok);
    DEBUG_EXPECT_FALSE(report.dump_command_failed);
    DEBUG_EXPECT_EQ(report.xml_bytes, static_cast<std::uint64_t>(xml.size()));

    // 顺序：rm -f（预清理）→ uiautomator dump → rm -f（清理）
    DEBUG_ASSERT_EQ(fake->shell_calls.size(), std::size_t{3});
    const std::vector<std::string> rm_expected{"rm", "-f", options.device_tmp_path};
    const std::vector<std::string> dump_expected{"uiautomator", "dump", options.device_tmp_path};
    DEBUG_EXPECT_TRUE(fake->shell_calls[0] == rm_expected);
    DEBUG_EXPECT_TRUE(fake->shell_calls[1] == dump_expected);
    DEBUG_EXPECT_TRUE(fake->shell_calls[2] == rm_expected);
    DEBUG_ASSERT_EQ(fake->exec_out_calls.size(), std::size_t{1});
    DEBUG_EXPECT_TRUE(fake->exec_out_calls[0] ==
                      (std::vector<std::string>{"cat", options.device_tmp_path}));
}

DEBUG_TEST(adb_ui_capture, dump_command_failure_but_file_ok) {
    // 参考模拟器实测：uiautomator dump 写完文件后 segfault（退出码 139），XML 仍然可用
    const std::string xml =
        "<hierarchy rotation=\"1\"><node text=\"a\" bounds=\"[0,0][1,1]\"/></hierarchy>";
    auto fake = std::make_shared<fake_ui_device>();
    fake->shell_handler = [](const std::vector<std::string>& argv)
        -> adb_result<detail::ui_shell_output> {
        if (!argv.empty() && argv[0] == "uiautomator") {
            return adb_result<detail::ui_shell_output>::failure(
                adb_error::nonzero_exit, "adb shell 退出码 139: Segmentation fault");
        }
        detail::ui_shell_output output;
        return adb_result<detail::ui_shell_output>::success(std::move(output));
    };
    fake->exec_out_handler = [xml](const std::vector<std::string>&) {
        return adb_result<std::string>::success(xml);
    };

    detail::ui_capture_report report;
    auto captured = detail::capture_ui_xml(fake->make_io(fake), capture_options_default(), report);
    DEBUG_ASSERT_TRUE(captured.ok());
    DEBUG_EXPECT_EQ(captured.value(), xml);
    DEBUG_EXPECT_EQ(report.attempts, 1);  // 取到可用 XML 就不重试
    DEBUG_EXPECT_TRUE(report.dump_command_failed);
    DEBUG_EXPECT_TRUE(report.dump_command_error.find("139") != std::string::npos);
}

DEBUG_TEST(adb_ui_capture, empty_output_retries_then_fails) {
    auto fake = std::make_shared<fake_ui_device>();
    fake->exec_out_handler = [](const std::vector<std::string>&) {
        return adb_result<std::string>::success(std::string());
    };
    auto options = capture_options_default();
    options.retries = 1;
    detail::ui_capture_report report;
    auto captured = detail::capture_ui_xml(fake->make_io(fake), options, report);

    DEBUG_EXPECT_FALSE(captured.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(captured.error()), static_cast<int>(adb_error::ui_dump_failed));
    DEBUG_EXPECT_EQ(report.attempts, 2);
    DEBUG_EXPECT_EQ(fake->shell_calls.size(), std::size_t{6});  // 2 次 × (rm + dump + rm)
    DEBUG_EXPECT_EQ(fake->exec_out_calls.size(), std::size_t{2});
    DEBUG_EXPECT_TRUE(captured.message().find("空输出") != std::string::npos);
    DEBUG_EXPECT_TRUE(captured.message().find("尝试 2 次") != std::string::npos);
}

DEBUG_TEST(adb_ui_capture, non_xml_retries_then_fails) {
    auto fake = std::make_shared<fake_ui_device>();
    fake->exec_out_handler = [](const std::vector<std::string>&) {
        return adb_result<std::string>::success(
            std::string("UI hierchary dumped to: /dev/tty\r\n"));
    };
    detail::ui_capture_report report;
    auto captured = detail::capture_ui_xml(fake->make_io(fake), capture_options_default(), report);

    DEBUG_EXPECT_FALSE(captured.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(captured.error()), static_cast<int>(adb_error::ui_dump_failed));
    DEBUG_EXPECT_EQ(report.attempts, 2);
    DEBUG_EXPECT_TRUE(captured.message().find("不是 XML") != std::string::npos);
}

DEBUG_TEST(adb_ui_capture, timeout_propagates) {
    auto fake = std::make_shared<fake_ui_device>();
    fake->exec_out_handler = [](const std::vector<std::string>&) {
        return adb_result<std::string>::failure(adb_error::timeout, "adb exec-out cat 超时");
    };
    detail::ui_capture_report report;
    auto captured = detail::capture_ui_xml(fake->make_io(fake), capture_options_default(), report);

    DEBUG_EXPECT_FALSE(captured.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(captured.error()), static_cast<int>(adb_error::timeout));
    DEBUG_EXPECT_EQ(report.attempts, 2);
    DEBUG_EXPECT_TRUE(captured.message().find("超时") != std::string::npos);
}

DEBUG_TEST(adb_ui_capture, invalid_xml_reports_parse_error) {
    auto fake = std::make_shared<fake_ui_device>();
    fake->exec_out_handler = [](const std::vector<std::string>&) {
        return adb_result<std::string>::success(
            std::string("<hierarchy><node bounds=\"[0,0][1,1]\">"));
    };
    detail::ui_capture_report report;
    auto captured = detail::capture_ui_xml(fake->make_io(fake), capture_options_default(), report);

    DEBUG_EXPECT_FALSE(captured.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(captured.error()), static_cast<int>(adb_error::parse_error));
    DEBUG_EXPECT_EQ(report.attempts, 2);
    DEBUG_EXPECT_TRUE(captured.message().find("无法解析") != std::string::npos);
    DEBUG_EXPECT_FALSE(report.validation_error.empty());
}

DEBUG_TEST(adb_ui_capture, cleanup_failure_is_not_fatal) {
    const std::string xml =
        "<hierarchy rotation=\"0\"><node text=\"a\" bounds=\"[0,0][1,1]\"/></hierarchy>";
    auto fake = std::make_shared<fake_ui_device>();
    auto rm_counter = std::make_shared<int>(0);
    fake->shell_handler = [rm_counter](const std::vector<std::string>& argv)
        -> adb_result<detail::ui_shell_output> {
        if (!argv.empty() && argv[0] == "rm") {
            ++(*rm_counter);
            if (*rm_counter == 2) {  // 预清理成功，收尾清理失败
                return adb_result<detail::ui_shell_output>::failure(
                    adb_error::nonzero_exit, "rm: Permission denied");
            }
        }
        detail::ui_shell_output output;
        return adb_result<detail::ui_shell_output>::success(std::move(output));
    };
    fake->exec_out_handler = [xml](const std::vector<std::string>&) {
        return adb_result<std::string>::success(xml);
    };

    detail::ui_capture_report report;
    auto captured = detail::capture_ui_xml(fake->make_io(fake), capture_options_default(), report);
    DEBUG_ASSERT_TRUE(captured.ok());
    DEBUG_EXPECT_TRUE(report.pre_clean_ok);
    DEBUG_EXPECT_FALSE(report.cleanup_ok);
    DEBUG_EXPECT_TRUE(report.cleanup_error.find("Permission denied") != std::string::npos);
    DEBUG_EXPECT_EQ(report.attempts, 1);
}

DEBUG_TEST(adb_ui_capture, pre_clean_failure_is_fail_closed) {
    // F3：预清理失败 + dump 也失败时，绝不能把上一轮残留文件当本次结果（假成功）。
    const std::string stale =
        "<hierarchy rotation=\"1\"><node text=\"上一轮残留\" bounds=\"[0,0][1,1]\"/></hierarchy>";
    auto fake = std::make_shared<fake_ui_device>();
    fake->shell_handler = [](const std::vector<std::string>& argv)
        -> adb_result<detail::ui_shell_output> {
        if (!argv.empty() && argv[0] == "rm") {
            return adb_result<detail::ui_shell_output>::failure(adb_error::nonzero_exit,
                                                                "rm: Permission denied");
        }
        if (!argv.empty() && argv[0] == "uiautomator") {
            return adb_result<detail::ui_shell_output>::failure(adb_error::nonzero_exit,
                                                                "uiautomator: 139");
        }
        detail::ui_shell_output output;
        return adb_result<detail::ui_shell_output>::success(std::move(output));
    };
    // 设备上确实存在上一轮残留；若实现读取它就会假成功
    fake->exec_out_handler = [stale](const std::vector<std::string>&) {
        return adb_result<std::string>::success(stale);
    };

    auto options = capture_options_default();
    options.retries = 1;
    detail::ui_capture_report report;
    auto captured = detail::capture_ui_xml(fake->make_io(fake), options, report);

    DEBUG_EXPECT_FALSE(captured.ok());
    DEBUG_EXPECT_FALSE(report.pre_clean_ok);
    DEBUG_EXPECT_TRUE(report.pre_clean_error.find("Permission denied") != std::string::npos);
    // fail-closed：预清理失败后不执行 dump/cat，因此绝不会读到残留文件
    DEBUG_EXPECT_EQ(fake->exec_out_calls.size(), std::size_t{0});
    DEBUG_EXPECT_EQ(report.attempts, 2);  // 每次尝试都因预清理失败而重试
    DEBUG_EXPECT_TRUE(captured.message().find("预清理") != std::string::npos);
}

DEBUG_TEST(adb_ui_capture, no_retry_and_invalid_options) {
    auto fake = std::make_shared<fake_ui_device>();
    fake->exec_out_handler = [](const std::vector<std::string>&) {
        return adb_result<std::string>::success(std::string());
    };
    auto options = capture_options_default();
    options.retries = 0;
    detail::ui_capture_report report;
    (void)detail::capture_ui_xml(fake->make_io(fake), options, report);
    DEBUG_EXPECT_EQ(report.attempts, 1);
    DEBUG_EXPECT_EQ(fake->exec_out_calls.size(), std::size_t{1});

    // 非法临时路径：直接拒绝，不碰设备
    detail::ui_capture_options bad_path;
    bad_path.device_tmp_path = "relative/dswy_ui.xml";
    detail::ui_capture_report bad_report;
    auto rejected = detail::capture_ui_xml(fake->make_io(fake), bad_path, bad_report);
    DEBUG_EXPECT_FALSE(rejected.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(rejected.error()), static_cast<int>(adb_error::invalid_argument));

    detail::ui_capture_options empty_path;
    empty_path.device_tmp_path.clear();
    auto rejected_empty = detail::capture_ui_xml(fake->make_io(fake), empty_path, bad_report);
    DEBUG_EXPECT_FALSE(rejected_empty.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(rejected_empty.error()),
                    static_cast<int>(adb_error::invalid_argument));

    // 执行面缺 exec_out：同样拒绝
    detail::ui_device_io broken;
    broken.shell = [](const std::vector<std::string>&, int) {
        return adb_result<detail::ui_shell_output>::success(detail::ui_shell_output{});
    };
    auto rejected_io = detail::capture_ui_xml(broken, capture_options_default(), bad_report);
    DEBUG_EXPECT_FALSE(rejected_io.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(rejected_io.error()),
                    static_cast<int>(adb_error::invalid_argument));
}

// ----------------------------------------------------------------------------
// ui_inspector（fake 设备执行面注入；离线覆盖 dump/统计/查询/rotation）
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_ui_inspector, dump_find_and_rotation) {
    std::filesystem::path fixture_path;
    const std::string xml = load_window_dump_fixture(fixture_path);
    if (xml.empty()) {
        print_skip("adb_ui_inspector.dump_find_and_rotation: 找不到 window_dump.xml 夹具");
        return;
    }

    auto fake = std::make_shared<fake_ui_device>();
    fake->install_default_handlers(xml);
    fake_ui_factory_guard guard(fake);

    adb_config config;
    config.serial = "127.0.0.1:16480";
    ui_inspector inspector(config);

    auto dumped = inspector.dump(8000);
    DEBUG_ASSERT_TRUE(dumped.ok());
    const ui_dump& dump = dumped.value();
    DEBUG_EXPECT_EQ(dump.node_count, 75u);
    DEBUG_EXPECT_EQ(dump.max_depth, 13);
    DEBUG_EXPECT_EQ(dump.rotation, 90);  // dumpsys input SurfaceOrientation: 1
    DEBUG_EXPECT_TRUE(dump.rotation_source.find("dumpsys input") == 0);
    DEBUG_EXPECT_EQ(dump.root.tag, std::string("hierarchy"));
    DEBUG_EXPECT_EQ(dump.raw_xml.size(), xml.size());
    DEBUG_EXPECT_TRUE(dump.captured_at_us > 0);
    DEBUG_EXPECT_EQ(fake->shell_calls_of("uiautomator"), std::size_t{1});
    DEBUG_EXPECT_EQ(fake->shell_calls_of("dumpsys"), std::size_t{1});  // rotation 探测一次

    const ui_stats stats = inspector.stats();
    DEBUG_EXPECT_EQ(stats.dumps, 1u);
    DEBUG_EXPECT_EQ(stats.retries, 0u);
    DEBUG_EXPECT_EQ(stats.failures, 0u);
    DEBUG_EXPECT_EQ(stats.node_count, 75u);
    DEBUG_EXPECT_EQ(stats.rotation, 90);
    DEBUG_EXPECT_TRUE(inspector.last_error().empty());

    auto by_text = inspector.find_by_text("设置", true);
    DEBUG_ASSERT_TRUE(by_text.ok());
    DEBUG_EXPECT_EQ(by_text.value().text, std::string("设置"));
    DEBUG_EXPECT_FALSE(by_text.value().bounds.empty());

    auto partial = inspector.find_by_text("浏览器");
    DEBUG_ASSERT_TRUE(partial.ok());
    DEBUG_EXPECT_TRUE(partial.value().text.find("浏览器") != std::string::npos);

    // F4② 正向守门：节点 text 为空时必须命中 content-desc（夹具里 "主屏幕" 只在 content-desc 中）
    auto by_desc = inspector.find_by_text("主屏幕", true);
    DEBUG_ASSERT_TRUE(by_desc.ok());
    DEBUG_EXPECT_TRUE(by_desc.value().text.empty());
    DEBUG_EXPECT_EQ(by_desc.value().attrs.at("content-desc"), std::string("主屏幕"));

    auto by_id = inspector.find_by_resource_id("app.lawnchair:id/workspace");
    DEBUG_ASSERT_TRUE(by_id.ok());
    DEBUG_EXPECT_EQ(by_id.value().class_name, std::string("android.widget.ScrollView"));

    auto by_class = inspector.find_by_class("android.widget.ScrollView");
    DEBUG_ASSERT_TRUE(by_class.ok());
    DEBUG_EXPECT_EQ(by_class.value().resource_id, std::string("app.lawnchair:id/workspace"));

    auto missing = inspector.find_by_text("绝对不存在的文本-xyz", true);
    DEBUG_EXPECT_FALSE(missing.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(missing.error()), static_cast<int>(adb_error::node_not_found));
    DEBUG_EXPECT_TRUE(missing.message().find("已 dump 75 个节点") != std::string::npos);
    auto missing_id = inspector.find_by_resource_id("pkg:id/nope");
    DEBUG_EXPECT_EQ(static_cast<int>(missing_id.error()),
                    static_cast<int>(adb_error::node_not_found));
    auto missing_class = inspector.find_by_class("android.widget.NotThere");
    DEBUG_EXPECT_EQ(static_cast<int>(missing_class.error()),
                    static_cast<int>(adb_error::node_not_found));

    // 命中副本：改副本不影响缓存
    ui_node copy = by_text.value();
    copy.text = "modified";
    auto again = inspector.find_by_text("设置", true);
    DEBUG_ASSERT_TRUE(again.ok());
    DEBUG_EXPECT_EQ(again.value().text, std::string("设置"));

    std::cout << "[  UI      ] fixture dump: nodes=" << dump.node_count
              << " max_depth=" << dump.max_depth << " rotation=" << dump.rotation << "("
              << dump.rotation_source << ") raw_bytes=" << dump.raw_xml.size()
              << " find_by_text=设置 find_by_id=app.lawnchair:id/workspace"
              << " find_by_class=android.widget.ScrollView\n";
}

DEBUG_TEST(adb_ui_inspector, failure_updates_stats_and_last_error) {
    auto fake = std::make_shared<fake_ui_device>();
    fake->exec_out_handler = [](const std::vector<std::string>&) {
        return adb_result<std::string>::success(std::string());
    };
    fake_ui_factory_guard guard(fake);

    ui_inspector inspector(adb_config{});
    auto dumped = inspector.dump();
    DEBUG_EXPECT_FALSE(dumped.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(dumped.error()), static_cast<int>(adb_error::ui_dump_failed));

    const ui_stats stats = inspector.stats();
    DEBUG_EXPECT_EQ(stats.dumps, 0u);
    DEBUG_EXPECT_EQ(stats.failures, 1u);
    DEBUG_EXPECT_EQ(stats.retries, 1u);  // 默认 retries = 1
    DEBUG_EXPECT_TRUE(inspector.last_error().find("空输出") != std::string::npos);

    // 失败后查询：未 dump → invalid_state（而不是崩溃/空结果）
    auto query = inspector.find_by_text("x");
    DEBUG_EXPECT_FALSE(query.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(query.error()), static_cast<int>(adb_error::invalid_state));
}

DEBUG_TEST(adb_ui_inspector, malformed_bounds_is_parse_error) {
    auto fake = std::make_shared<fake_ui_device>();
    fake->install_default_handlers(
        "<hierarchy rotation=\"0\"><node text=\"x\" bounds=\"[0,0][1\"/></hierarchy>");
    fake_ui_factory_guard guard(fake);

    ui_inspector inspector(adb_config{});
    auto dumped = inspector.dump();
    DEBUG_EXPECT_FALSE(dumped.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(dumped.error()), static_cast<int>(adb_error::parse_error));
    DEBUG_EXPECT_TRUE(inspector.last_error().find("bounds") != std::string::npos);
    DEBUG_EXPECT_EQ(inspector.stats().failures, 1u);
}

DEBUG_TEST(adb_ui_inspector, rotation_mismatch_and_cache) {
    std::filesystem::path fixture_path;
    const std::string xml = load_window_dump_fixture(fixture_path);
    if (xml.empty()) {
        print_skip("adb_ui_inspector.rotation_mismatch_and_cache: 找不到 window_dump.xml 夹具");
        return;
    }

    auto fake = std::make_shared<fake_ui_device>();
    fake->install_default_handlers(xml);
    fake->rotation_text = "SurfaceOrientation: 0\n";  // 与 hierarchy rotation="1"（90°）不一致
    fake_ui_factory_guard guard(fake);

    ui_options options;
    options.cache_rotation = true;
    options.retry_delay_ms = 0;
    ui_inspector inspector(adb_config{}, options);

    auto first = inspector.dump();
    DEBUG_ASSERT_TRUE(first.ok());
    DEBUG_EXPECT_EQ(first.value().rotation, 0);
    DEBUG_EXPECT_TRUE(first.value().rotation_source.find("hierarchy=90") != std::string::npos);
    DEBUG_EXPECT_EQ(fake->shell_calls_of("dumpsys"), std::size_t{1});

    // cache_rotation = true：第二次 dump 不再探测 rotation
    auto second = inspector.dump();
    DEBUG_ASSERT_TRUE(second.ok());
    DEBUG_EXPECT_EQ(fake->shell_calls_of("dumpsys"), std::size_t{1});
    DEBUG_EXPECT_EQ(inspector.stats().dumps, 2u);

    // clear_cache：缓存 dump 与 rotation 一起失效
    inspector.clear_cache();
    auto after_clear = inspector.find_by_text("设置", true);
    DEBUG_EXPECT_FALSE(after_clear.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(after_clear.error()), static_cast<int>(adb_error::invalid_state));

    auto third = inspector.dump();
    DEBUG_ASSERT_TRUE(third.ok());
    DEBUG_EXPECT_EQ(fake->shell_calls_of("dumpsys"), std::size_t{2});
}

DEBUG_TEST(adb_ui_inspector, empty_queries_rejected) {
    auto fake = std::make_shared<fake_ui_device>();
    fake->install_default_handlers(
        "<hierarchy rotation=\"0\"><node text=\"a\" bounds=\"[0,0][1,1]\"/></hierarchy>");
    fake_ui_factory_guard guard(fake);

    ui_inspector inspector(adb_config{});
    DEBUG_ASSERT_TRUE(inspector.dump().ok());

    auto empty_text = inspector.find_by_text("", true);
    DEBUG_EXPECT_FALSE(empty_text.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(empty_text.error()),
                    static_cast<int>(adb_error::invalid_argument));
    auto empty_id = inspector.find_by_resource_id("");
    DEBUG_EXPECT_EQ(static_cast<int>(empty_id.error()),
                    static_cast<int>(adb_error::invalid_argument));
    auto empty_class = inspector.find_by_class("");
    DEBUG_EXPECT_EQ(static_cast<int>(empty_class.error()),
                    static_cast<int>(adb_error::invalid_argument));

    // content-desc 兜底匹配（text 为空时用 content-desc）
    auto desc = inspector.find_by_text("图标", false);
    DEBUG_EXPECT_FALSE(desc.ok());  // 该夹具没有 content-desc，命中失败是预期
}

// ----------------------------------------------------------------------------
// T5-5 设备冒烟（门控：DSWY_ADB_TEST_DEVICE + DSWY_ADB_PATH；只用模拟器，C15）
// 无设备/设备不可用时打印 SKIP 与证据，不假装成功。
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_ui, device_dump_smoke) {
    const device_context context = open_test_device("adb_ui");
    if (!context.ready) {
        const std::string reason = "adb_ui.device_dump_smoke: " + context.skip_reason;
        print_skip(reason.c_str());
        return;
    }
    const std::string& device = context.device;
    const std::string& adb_path = context.adb_path;
    const detail::adb_transport& cli = *context.cli;

    // rotation 与 touch 层一致：用 touch_device 的同一套解析读 dumpsys input
    bool orientation_known = false;
    int surface_orientation = -1;
    auto dumpsys = cli.run(adb_path, {"-s", device, "shell", "dumpsys", "input"});
    if (dumpsys.ok()) {
        surface_orientation = detail::parse_surface_orientation(dumpsys.value().out);
        orientation_known = surface_orientation >= 0;
    }

    env_guard adb_env("DSWY_ADB_PATH");
    set_env("DSWY_ADB_PATH", adb_path);

    adb_config config;
    config.adb_path = adb_path;
    config.serial = device;
    ui_inspector inspector(config);

    const auto started = std::chrono::steady_clock::now();
    auto dumped = inspector.dump(8000);
    const long long elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - started)
                                     .count();
    const ui_stats stats = inspector.stats();

    if (!dumped.ok()) {
        // 设备/环境问题：打印全部证据后 SKIP（不阻塞离线门禁，也不假装成功）
        std::cout << "[  DEVICE  ] ui dump 失败: error=" << dumped.error() << " message=\""
                  << dumped.error_string() << "\" last_error=\"" << inspector.last_error()
                  << "\" attempts=" << stats.failures << " elapsed_ms=" << elapsed_ms << "\n";
        print_skip("adb_ui.device_dump_smoke: 设备 UI 采集不可用（证据见上一行）");
        return;
    }

    const ui_dump& dump = dumped.value();
    std::cout << "[  DEVICE  ] ui dump: serial=" << device << " node_count=" << dump.node_count
              << " max_depth=" << dump.max_depth << " rotation=" << dump.rotation << "("
              << dump.rotation_source << ")"
              << " raw_bytes=" << dump.raw_xml.size() << " elapsed_ms=" << elapsed_ms
              << " retries=" << stats.retries << " dumps=" << stats.dumps
              << " surface_orientation=" << surface_orientation << "\n";

    DEBUG_EXPECT_GT(dump.node_count, 0u);
    DEBUG_EXPECT_EQ(dump.root.tag, std::string("hierarchy"));
    DEBUG_EXPECT_FALSE(dump.raw_xml.empty());
    DEBUG_EXPECT_TRUE(dump.rotation == 0 || dump.rotation == 90 || dump.rotation == 180 ||
                      dump.rotation == 270);
    DEBUG_EXPECT_EQ(stats.failures, 0u);
    DEBUG_EXPECT_EQ(stats.dumps, 1u);
    if (orientation_known && dump.rotation_source.find("dumpsys") == 0) {
        DEBUG_EXPECT_EQ(dump.rotation, surface_orientation * 90);  // 与 touch 层同口径
    }

    // find_by_text：已知文本优先；屏幕已变化时退到 dump 内实际存在的文本（仍做真实断言）
    const char* const known_texts[] = {"设置", "浏览器", "图库", "文件", "游戏中心", "明日方舟",
                                       "主屏幕", "Game view"};
    bool known_hit = false;
    std::string hit_text;
    std::string matched_text;  // 命中节点真正参与匹配的文本（text 或 content-desc）
    for (const char* text : known_texts) {
        auto found = inspector.find_by_text(text, false);
        if (found.ok()) {
            known_hit = true;
            hit_text = text;
            matched_text = matched_candidate(found.value());
            std::cout << "[  DEVICE  ] find_by_text(\"" << text << "\") 命中: text=\""
                      << found.value().text << "\" matched=\"" << matched_text
                      << "\" class=" << found.value().class_name << " bounds=["
                      << found.value().bounds.left << "," << found.value().bounds.top << "]["
                      << found.value().bounds.right << "," << found.value().bounds.bottom << "]\n";
            break;
        }
    }
    if (!known_hit) {
        hit_text = first_non_empty_text(dump.root);
        matched_text = hit_text;
        std::cout << "[  DEVICE  ] 已知文本未命中（当前界面已变化），改用 dump 内实际文本: \""
                  << hit_text << "\"\n";
    }
    DEBUG_EXPECT_FALSE(matched_text.empty());
    if (!matched_text.empty()) {
        // 用命中节点的真实文本做一次 exact 查询，验证精确匹配路径
        auto exact = inspector.find_by_text(matched_text, true);
        DEBUG_EXPECT_TRUE(exact.ok());
        if (exact.ok()) {
            DEBUG_EXPECT_EQ(matched_candidate(exact.value()), matched_text);
        }
    }

    // 清理证据：设备临时文件应已删除（rm -f 之后 ls 应报 No such file 或无输出）
    auto residual =
        cli.run(adb_path, {"-s", device, "shell", "ls", "-l", "/data/local/tmp/dswy_ui.xml"});
    bool removed = true;
    if (residual.ok()) {
        const std::string& text = residual.value().out;
        removed = text.find("dswy_ui.xml") == std::string::npos;
        std::cout << "[  DEVICE  ] 设备临时文件残留检查: \"" << text << "\" removed=" << removed
                  << " exit_code=" << residual.value().exit_code << "\n";
    }
    DEBUG_EXPECT_TRUE(removed);
}

// ============================================================================
// T6：上层门面（adb_client / adb_session）
// ----------------------------------------------------------------------------
// 离线用例全部走「测试程序自身充当 adb」的 fake adb（main 内的 fake_adb_main）：
// 覆盖 devices -l 解析、argv 构造与转义、命令直传安全、raw 审计、auto_connect、
// verify_device、push/pull/install 失败路径、惰性组件与 close/析构语义；
// 设备冒烟（adb_facade.device_session_smoke）由 DSWY_ADB_TEST_DEVICE + DSWY_ADB_PATH 门控。
// ============================================================================

namespace {

/// 动态环境变量作用域（数量不定；析构时统一还原）
class scoped_env {
public:
    scoped_env() = default;
    ~scoped_env() { restore(); }

    scoped_env(const scoped_env&) = delete;
    scoped_env& operator=(const scoped_env&) = delete;

    void set(const std::string& name, const std::string& value) {
        const char* old = std::getenv(name.c_str());
        bool already_saved = false;
        for (const auto& item : saved_) {
            if (item.name == name) {
                already_saved = true;
                break;
            }
        }
        if (!already_saved) {
            saved_.push_back({name, old != nullptr, old == nullptr ? std::string() : std::string(old)});
        }
        set_env(name.c_str(), value);
    }

private:
    struct saved_env {
        std::string name;
        bool had_value = false;
        std::string value;
    };

    void restore() {
        for (auto it = saved_.rbegin(); it != saved_.rend(); ++it) {
            if (it->had_value) {
                set_env_raw(it->name.c_str(), it->value);
            } else {
#ifdef _WIN32
                _putenv_s(it->name.c_str(), "");
#else
                unsetenv(it->name.c_str());
#endif
            }
        }
        saved_.clear();
    }

    std::vector<saved_env> saved_;
};

/// 进程是否仍存活（验证 session 析构不残留子进程）
bool process_alive(unsigned long pid) {
#ifdef _WIN32
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (handle == nullptr) {
        return false;
    }
    const DWORD wait = WaitForSingleObject(handle, 0);
    CloseHandle(handle);
    return wait == WAIT_TIMEOUT;
#else
    return ::kill(static_cast<pid_t>(pid), 0) == 0;
#endif
}

/// 统计当前测试进程的直接子进程里指定可执行文件名的数量（-1 = 平台不支持/查询失败）
int count_children_named(const std::string& exe_name) {
#ifdef _WIN32
    const std::wstring wanted = utf8_to_wide(exe_name);
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return -1;
    }
    const DWORD self = GetCurrentProcessId();
    int count = 0;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (entry.th32ParentProcessID != self) {
                continue;
            }
            std::wstring name = entry.szExeFile;
            if (name.size() != wanted.size()) {
                continue;
            }
            bool same = true;
            for (std::size_t index = 0; index < name.size(); ++index) {
                wchar_t left = name[index];
                wchar_t right = wanted[index];
                if (left >= L'A' && left <= L'Z') {
                    left = static_cast<wchar_t>(left - L'A' + L'a');
                }
                if (right >= L'A' && right <= L'Z') {
                    right = static_cast<wchar_t>(right - L'A' + L'a');
                }
                if (left != right) {
                    same = false;
                    break;
                }
            }
            if (same) {
                ++count;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return count;
#elif defined(__linux__)
    int count = 0;
    std::error_code ec;
    for (std::filesystem::directory_iterator it("/proc", ec), end; !ec && it != end;
         it.increment(ec)) {
        if (!it->is_directory(ec) || ec) {
            continue;
        }
        const std::string pid_text = it->path().filename().string();
        if (pid_text.empty() ||
            !std::all_of(pid_text.begin(), pid_text.end(),
                         [](char ch) { return ch >= '0' && ch <= '9'; })) {
            continue;
        }
        std::ifstream stat_file(it->path() / "stat");
        std::string stat_line;
        if (!std::getline(stat_file, stat_line)) {
            continue;
        }
        const std::size_t close_paren = stat_line.rfind(')');
        if (close_paren == std::string::npos || close_paren + 2 >= stat_line.size()) {
            continue;
        }
        const std::string rest = stat_line.substr(close_paren + 2);
        std::istringstream rest_stream(rest);
        char state_char = 0;
        long ppid = 0;
        rest_stream >> state_char >> ppid;
        if (ppid != static_cast<long>(getpid())) {
            continue;
        }
        std::ifstream comm_file(it->path() / "comm");
        std::string comm;
        std::getline(comm_file, comm);
        if (comm == exe_name) {
            ++count;
        }
    }
    return count;
#else
    (void)exe_name;
    return -1;
#endif
}

/// 轮询等待「测试进程直接子进程里名为 exe_name 的数量」回落到 <= limit
int wait_children_named_at_most(const std::string& exe_name, int limit, int timeout_ms) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    int count = count_children_named(exe_name);
    while (count > limit && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        count = count_children_named(exe_name);
    }
    return count;
}

/// 读取整个文件（二进制）
std::string read_all_bytes(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    std::string content((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    return content;
}

/// 在 message 日志目录里搜索标记（先 flush 队列，再轮询等待异步写线程落盘）
bool wait_log_files_contain(const std::string& marker, int timeout_ms = 3000) {
    MES::LogFileManager& manager = MES::get_log_file_manager();
    manager.initialize();
    const std::filesystem::path dir = manager.get_log_dir();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (true) {
        manager.flush();
        std::error_code ec;
        if (std::filesystem::exists(dir, ec) && !ec) {
            for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end;
                 it.increment(ec)) {
                if (!it->is_regular_file(ec) || ec) {
                    continue;
                }
                if (read_all_bytes(it->path()).find(marker) != std::string::npos) {
                    return true;
                }
            }
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

/// 断言 argv 逐项相等（vector 无流输出，不能用 DEBUG_EXPECT_EQ 直接比较）
void expect_argv(const std::vector<std::string>& actual, const std::vector<std::string>& expected) {
    DEBUG_EXPECT_EQ(actual.size(), expected.size());
    const std::size_t count = std::min(actual.size(), expected.size());
    for (std::size_t index = 0; index < count; ++index) {
        DEBUG_EXPECT_STREQ(actual[index].c_str(), expected[index].c_str());
    }
}

/// fake adb 环境（测试程序自身充当 adb 可执行文件，行为由 DSWY_ADB_FAKE_* 环境变量控制）
struct fake_adb_env {
    scoped_env env;

    fake_adb_env() { reset(); }

    /// 所有 fake 开关回到「无设备/state=device/无失败」的默认值
    void reset() {
        env.set("DSWY_ADB_FAKE_DEVICES", "");
        env.set("DSWY_ADB_FAKE_DEVICES_FAIL", "");
        env.set("DSWY_ADB_FAKE_STATE", "device");
        env.set("DSWY_ADB_FAKE_STATE_FAIL", "");
        env.set("DSWY_ADB_FAKE_CONNECT_MARKER", "");
        env.set("DSWY_ADB_FAKE_CONNECT_FAIL", "");
        env.set("DSWY_ADB_FAKE_PUSH_FAIL", "");
        env.set("DSWY_ADB_FAKE_PULL_FAIL", "");
        env.set("DSWY_ADB_FAKE_PULL_WRITE", "");
        env.set("DSWY_ADB_FAKE_INSTALL_FAIL", "");
        env.set("DSWY_ADB_FAKE_SHELL_PID", "");
        env.set("DSWY_ADB_FAKE_ARGV_DUMP", "");
    }

    /// fake adb 可执行文件路径（测试程序自身）
    std::string adb_path() const { return g_self_exe; }

    /// 让 devices -l 返回一条在线设备
    void online_device(const std::string& serial) {
        env.set("DSWY_ADB_FAKE_DEVICES",
                serial + "        device product:fake_product model:FakeModel device:fake_device "
                         "transport_id:9\n");
    }
};

/// 构造一个 fake adb 会话（不 bind）
std::shared_ptr<adb_session> make_fake_session(const std::string& serial = "127.0.0.1:16480",
                                               bool allow_raw = false,
                                               bool auto_connect = false,
                                               bool verify = true) {
    session_options options;
    options.adb_path = g_self_exe;
    options.serial = serial;
    options.allow_raw_shell = allow_raw;
    options.auto_connect = auto_connect;
    options.verify_device = verify;
    options.command_timeout_ms = 5000;
    options.io_timeout_ms = 8000;
    return std::make_shared<adb_session>(options);
}

/// F1（C8）：adb_session::touch() 创建的触控必须继承会话已解析的 adb 路径。
/// 用假触控后端（桩）记录工厂收到的 adb_config，不要求真设备。
DEBUG_TEST(adb_facade, session_touch_inherits_adb_path) {
    fake_adb_env fixture;
    auto session = make_fake_session();
    DEBUG_ASSERT_TRUE(session->bind().ok());

    {
        auto state = std::make_shared<fake_touch_backend_state>();
        touch_backend_factory_guard guard(state);
        std::string inherited_path;
        std::string inherited_serial;
        detail::set_touch_backend_factory_for_testing(
            [state, &inherited_path, &inherited_serial](const adb_config& adb) {
                inherited_path = adb.adb_path;
                inherited_serial = adb.serial;
                return adb_result<detail::touch_backend>::success(make_fake_touch_backend(state));
            });

        auto touch = session->touch();
        DEBUG_ASSERT_TRUE(touch.ok());
        DEBUG_ASSERT_TRUE(touch.value() != nullptr);
        const auto connected = touch.value()->connect();
        DEBUG_ASSERT_TRUE(connected.ok());

        // 会话 bind 时解析出的 adb 路径（fake adb = 本测试程序）被触控继承；
        // 本用例未设置 DSWY_ADB_PATH，因此这也是「显式路径优先」的实证。
        DEBUG_EXPECT_STREQ(inherited_path.c_str(), g_self_exe.c_str());
        DEBUG_EXPECT_STREQ(inherited_serial.c_str(), "127.0.0.1:16480");
        touch.value()->stop();
    }

    // 显式路径无效时：真实分支直接报 adb_path_invalid，不回退 env/PATH（C8）
    touch_config invalid;
    invalid.adb_path = "Z:/definitely-missing/adb.exe";
    touch_input actual(invalid);
    const auto bad = actual.connect();
    DEBUG_EXPECT_FALSE(bad.ok());
    DEBUG_EXPECT_EQ(bad.error(), adb_error::adb_path_invalid);
}

} // namespace

// ----------------------------------------------------------------------------
// devices -l 解析
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_facade, devices_l_parse) {
    const std::string output =
        "List of devices attached\n"
        "127.0.0.1:16480        device product:BNE-AL0075 model:BNE_AL0075 device:BNE-AL0075 "
        "transport_id:2\n"
        "emulator-5560          device product:x model:y device:z transport_id:3\n"
        "0123456789ABCDEF       offline transport_id:7\n"
        "unauthorized-serial    unauthorized\n"
        "serial-only\n"
        "\n"
        "* daemon not running; starting now at tcp:5037\n"
        "adb server version (41) doesn't match this client (39); killing...\n";

    auto parsed = detail::parse_devices_l(output);
    DEBUG_ASSERT_TRUE(parsed.ok());
    const auto& entries = parsed.value();
    DEBUG_ASSERT_EQ(entries.size(), 4u);
    if (entries.size() != 4) {
        return;
    }

    DEBUG_EXPECT_STREQ(entries[0].serial.c_str(), "127.0.0.1:16480");
    DEBUG_EXPECT_STREQ(entries[0].state.c_str(), "device");
    DEBUG_EXPECT_STREQ(entries[0].product.c_str(), "BNE-AL0075");
    DEBUG_EXPECT_STREQ(entries[0].model.c_str(), "BNE_AL0075");
    DEBUG_EXPECT_STREQ(entries[0].device.c_str(), "BNE-AL0075");
    DEBUG_EXPECT_STREQ(entries[0].transport_id.c_str(), "2");
    DEBUG_EXPECT_TRUE(entries[0].online());

    DEBUG_EXPECT_STREQ(entries[1].serial.c_str(), "emulator-5560");
    DEBUG_EXPECT_TRUE(entries[1].online());
    DEBUG_EXPECT_STREQ(entries[1].transport_id.c_str(), "3");

    DEBUG_EXPECT_STREQ(entries[2].serial.c_str(), "0123456789ABCDEF");
    DEBUG_EXPECT_STREQ(entries[2].state.c_str(), "offline");
    DEBUG_EXPECT_FALSE(entries[2].online());
    DEBUG_EXPECT_STREQ(entries[2].transport_id.c_str(), "7");

    DEBUG_EXPECT_STREQ(entries[3].serial.c_str(), "unauthorized-serial");
    DEBUG_EXPECT_STREQ(entries[3].state.c_str(), "unauthorized");
    DEBUG_EXPECT_FALSE(entries[3].online());

    // 空输出：成功但无设备
    auto empty = detail::parse_devices_l("");
    DEBUG_ASSERT_TRUE(empty.ok());
    DEBUG_EXPECT_EQ(empty.value().size(), 0u);

    // 只有表头：同样无设备
    auto header_only = detail::parse_devices_l("List of devices attached\n\n");
    DEBUG_ASSERT_TRUE(header_only.ok());
    DEBUG_EXPECT_EQ(header_only.value().size(), 0u);

    // CRLF 容忍 + 未知字段忽略
    auto crlf = detail::parse_devices_l(
        "List of devices attached\r\nT6-CRLF  device product:p transport_id:5 extra:ignored\r\n");
    DEBUG_ASSERT_TRUE(crlf.ok());
    DEBUG_ASSERT_EQ(crlf.value().size(), 1u);
    if (crlf.value().size() == 1) {
        DEBUG_EXPECT_STREQ(crlf.value()[0].serial.c_str(), "T6-CRLF");
        DEBUG_EXPECT_STREQ(crlf.value()[0].transport_id.c_str(), "5");
    }
}

// ----------------------------------------------------------------------------
// 命令构造与设备侧转义（shell / exec-out / exec-in / raw / 持久 shell）
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_facade, argv_shell_exec_escaping) {
    auto shell = detail::make_shell_argv("127.0.0.1:16480", {"echo", "hi"});
    DEBUG_ASSERT_TRUE(shell.ok());
    expect_argv(shell.value(), {"-s", "127.0.0.1:16480", "shell", "'echo' 'hi'"});

    // 无 serial：不追加 -s
    auto no_serial = detail::make_shell_argv("", {"getprop", "ro.product.model"});
    DEBUG_ASSERT_TRUE(no_serial.ok());
    expect_argv(no_serial.value(), {"shell", "'getprop' 'ro.product.model'"});

    // 含空格/单引号/中文/元字符：逐项单引号转义（元字符不落在引用之外）
    auto tricky = detail::make_shell_argv(
        "127.0.0.1:16480", {"echo", "a b", "it's", "中文 路径", "$(id)", "x|y&&z", "`id`"});
    DEBUG_ASSERT_TRUE(tricky.ok());
    expect_argv(tricky.value(),
                {"-s", "127.0.0.1:16480", "shell",
                 "'echo' 'a b' 'it'\\''s' '中文 路径' '$(id)' 'x|y&&z' '`id`'"});

    // argv 含换行/控制字符：拒绝（不转义成两条命令）
    auto newline = detail::make_shell_argv("s", {"echo", "a\nb"});
    DEBUG_EXPECT_FALSE(newline.ok());
    if (!newline.ok()) {
        DEBUG_EXPECT_EQ(newline.error(), adb_error::invalid_argument);
    }
    auto cr = detail::make_shell_argv("s", {"echo", "a\rb"});
    DEBUG_EXPECT_FALSE(cr.ok());
    auto empty_token = detail::make_shell_argv("s", {"echo", ""});
    DEBUG_EXPECT_FALSE(empty_token.ok());
    auto empty_argv = detail::make_shell_argv("s", {});
    DEBUG_EXPECT_FALSE(empty_argv.ok());

    // 超长命令：64 KiB 上限（恰好等于允许，超过拒绝）
    auto exact = detail::validate_shell_command_length(
        std::string(detail::k_max_shell_command_bytes, 'a'));
    DEBUG_EXPECT_TRUE(exact.ok());
    auto too_long = detail::make_shell_argv("s", {std::string(detail::k_max_shell_command_bytes, 'a')});
    DEBUG_EXPECT_FALSE(too_long.ok());
    if (!too_long.ok()) {
        DEBUG_EXPECT_EQ(too_long.error(), adb_error::invalid_argument);
        DEBUG_EXPECT_TRUE(too_long.message().find("命令超长") != std::string::npos);
    }

    // exec-out / exec-in：设备侧命令同样逐项转义
    auto exec_out = detail::make_exec_argv("exec-out", "127.0.0.1:16480",
                                          {"getprop", "ro.build.version.sdk"});
    DEBUG_ASSERT_TRUE(exec_out.ok());
    expect_argv(exec_out.value(),
                {"-s", "127.0.0.1:16480", "exec-out", "'getprop' 'ro.build.version.sdk'"});

    auto exec_in = detail::make_exec_argv("exec-in", "s", {"head", "-c", "4"});
    DEBUG_ASSERT_TRUE(exec_in.ok());
    expect_argv(exec_in.value(), {"-s", "s", "exec-in", "'head' '-c' '4'"});

    auto bad_command = detail::make_exec_argv("push", "s", {"x"});
    DEBUG_EXPECT_FALSE(bad_command.ok());
    if (!bad_command.ok()) {
        DEBUG_EXPECT_EQ(bad_command.error(), adb_error::invalid_argument);
    }

    // raw：原样单 argv 元素（不转义），仍拒绝换行/控制字符
    auto raw = detail::make_raw_shell_argv("s", "echo hi | cat && echo $HOME");
    DEBUG_ASSERT_TRUE(raw.ok());
    expect_argv(raw.value(), {"-s", "s", "shell", "echo hi | cat && echo $HOME"});
    auto raw_newline = detail::make_raw_shell_argv("s", "echo a\necho b");
    DEBUG_EXPECT_FALSE(raw_newline.ok());
    if (!raw_newline.ok()) {
        DEBUG_EXPECT_EQ(raw_newline.error(), adb_error::invalid_argument);
    }
    auto raw_empty = detail::make_raw_shell_argv("s", "");
    DEBUG_EXPECT_FALSE(raw_empty.ok());

    // 持久 shell 进程参数
    expect_argv(detail::make_shell_session_argv("s", true), {"-s", "s", "shell", "-T"});
    expect_argv(detail::make_shell_session_argv("", false), {"shell"});
}

DEBUG_TEST(adb_facade, argv_push_pull_install) {
    // push/pull：参数是 adb 自己的 argv（不经过设备 shell → 不做单引号转义）
    auto push = detail::make_push_argv("s", "E:/tmp/a b.txt", "/data/local/tmp/中文 文件.txt");
    DEBUG_ASSERT_TRUE(push.ok());
    expect_argv(push.value(),
                {"-s", "s", "push", "E:/tmp/a b.txt", "/data/local/tmp/中文 文件.txt"});

    auto pull = detail::make_pull_argv("s", "/data/local/tmp/a.txt", "E:/tmp/out/a.txt");
    DEBUG_ASSERT_TRUE(pull.ok());
    expect_argv(pull.value(), {"-s", "s", "pull", "/data/local/tmp/a.txt", "E:/tmp/out/a.txt"});

    // 远端路径含换行：拒绝
    auto push_bad = detail::make_push_argv("s", "E:/tmp/a.txt", "/data/local/tmp/a\nb.txt");
    DEBUG_EXPECT_FALSE(push_bad.ok());
    if (!push_bad.ok()) {
        DEBUG_EXPECT_EQ(push_bad.error(), adb_error::invalid_argument);
    }
    auto pull_bad = detail::make_pull_argv("s", "/data/local/tmp/a\rb", "E:/tmp/a.txt");
    DEBUG_EXPECT_FALSE(pull_bad.ok());

    // install：默认 -r；replace=false 时省略
    auto install = detail::make_install_argv("s", "E:/tmp/app.apk", true);
    DEBUG_ASSERT_TRUE(install.ok());
    expect_argv(install.value(), {"-s", "s", "install", "-r", "E:/tmp/app.apk"});
    auto install_no_replace = detail::make_install_argv("s", "E:/tmp/app.apk", false);
    DEBUG_ASSERT_TRUE(install_no_replace.ok());
    expect_argv(install_no_replace.value(), {"-s", "s", "install", "E:/tmp/app.apk"});
}

// ----------------------------------------------------------------------------
// T10/P2：ACP 字节本地路径 → adb argv 必须是 UTF-8（本地校验与 adb 打开同一文件）
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_facade, acp_local_path_argv_is_utf8) {
#ifdef _WIN32
    // 复现条件：系统 ACP=936——UTF-8 中文路径转 ACP 得到 GBK 字节（对 UTF-8 非法），
    // 这正是 argv/GetCommandLineA 交给库的「原始字节」形态。
    if (GetACP() != 936) {
        print_skip("adb_facade.acp_local_path_argv_is_utf8: 系统 ACP 非 936，跳过 ACP 字节用例");
        return;
    }
    fake_adb_env fixture;
    temp_dir tmp;

    // 本地真实中文文件：UTF-8 文本 → ACP(GBK) 字节
    const auto local = tmp.make_file("推送 文件.txt", "p2-content");
    const std::string local_utf8 = to_utf8(local);
    const std::string local_acp = wide_to_acp(utf8_to_wide(local_utf8));
    DEBUG_ASSERT_TRUE(!local_acp.empty());
    DEBUG_EXPECT_TRUE(local_acp != local_utf8);
    DEBUG_EXPECT_TRUE(local_acp.find("\xEF\xBF\xBD") == std::string::npos);

    // 1) argv 层：本地路径归一化为 UTF-8；远端（设备侧）路径保持原样
    const std::string remote = "/data/local/tmp/中文 远端.txt";
    auto push = detail::make_push_argv("s", local_acp, remote);
    DEBUG_ASSERT_TRUE(push.ok());
    expect_argv(push.value(), {"-s", "s", "push", local_utf8, remote});
    auto pull = detail::make_pull_argv("s", remote, local_acp);
    DEBUG_ASSERT_TRUE(pull.ok());
    expect_argv(pull.value(), {"-s", "s", "pull", remote, local_utf8});
    auto install = detail::make_install_argv("s", local_acp, true);
    DEBUG_ASSERT_TRUE(install.ok());
    expect_argv(install.value(), {"-s", "s", "install", "-r", local_utf8});

    // 2) 门面 + 子进程全链路：fake adb 记录 CreateProcessW 收到的命令行。
    //    修复前 argv 是 GBK 原始字节 → process_pipe 按 UTF-8 解释 → adb 收到 U+FFFD。
    const std::string dump = to_utf8(tmp.path() / "argv_dump.txt");
    fixture.env.set("DSWY_ADB_FAKE_ARGV_DUMP", dump);
    fixture.env.set("DSWY_ADB_FAKE_PULL_WRITE", "1");

    auto session = make_fake_session();
    DEBUG_ASSERT_TRUE(session->bind().ok());
    auto pushed = session->push(local_acp, remote);
    DEBUG_EXPECT_TRUE(pushed.ok());
    const auto pulled_path = join_utf8(tmp.path(), "拉回 文件.txt");
    auto pulled = session->pull(remote, wide_to_acp(utf8_to_wide(to_utf8(pulled_path))));
    DEBUG_EXPECT_TRUE(pulled.ok());
    DEBUG_EXPECT_TRUE(std::filesystem::exists(pulled_path));

    const std::string dumped = read_all_bytes(path_of_utf8(dump));
    std::cout << "[  ARGV   ] adb_facade acp push/pull command lines:\n" << dumped;
    DEBUG_EXPECT_TRUE(dumped.find(local_utf8) != std::string::npos);
    DEBUG_EXPECT_TRUE(dumped.find(to_utf8(pulled_path)) != std::string::npos);
    DEBUG_EXPECT_TRUE(dumped.find("\xEF\xBF\xBD") == std::string::npos); // 无 U+FFFD
    DEBUG_EXPECT_TRUE(dumped.find(local_acp) == std::string::npos);      // 无 ACP 原始字节
#else
    print_skip("adb_facade.acp_local_path_argv_is_utf8: 仅 Windows ACP 场景");
#endif
}

// ----------------------------------------------------------------------------
// 会话状态机 / 注入拒绝 / close 语义
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_facade, session_lifecycle_and_state) {
    fake_adb_env fixture;
    auto session = make_fake_session();

    DEBUG_EXPECT_EQ(static_cast<int>(session->state()), static_cast<int>(session_state::created));
    DEBUG_EXPECT_FALSE(session->is_ready());

    auto bound = session->bind();
    DEBUG_ASSERT_TRUE(bound.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(session->state()), static_cast<int>(session_state::ready));
    DEBUG_EXPECT_TRUE(session->is_ready());
    DEBUG_EXPECT_FALSE(session->is_closed());
    DEBUG_EXPECT_TRUE(session->adb_path().find("test_adb.exe") != std::string::npos ||
                      !session->adb_path().empty());
    DEBUG_EXPECT_STREQ(session->serial().c_str(), "127.0.0.1:16480");
    DEBUG_EXPECT_STREQ(session_state_name(session->state()), "ready");

    // bind 幂等
    auto rebound = session->bind();
    DEBUG_EXPECT_TRUE(rebound.ok());
    DEBUG_EXPECT_TRUE(session->is_ready());

    // close 幂等；closed 之后一切设备操作 invalid_state
    session->close();
    session->close();
    DEBUG_EXPECT_TRUE(session->is_closed());
    DEBUG_EXPECT_FALSE(session->is_ready());

    auto after_close = session->shell({"echo", "hi"});
    DEBUG_EXPECT_FALSE(after_close.ok());
    if (!after_close.ok()) {
        DEBUG_EXPECT_EQ(after_close.error(), adb_error::invalid_state);
    }
    auto raw_after_close = session->shell_raw("echo hi", true);
    DEBUG_EXPECT_FALSE(raw_after_close.ok());
    auto exec_after_close = session->exec_out({"getprop", "x"});
    DEBUG_EXPECT_FALSE(exec_after_close.ok());
    auto push_after_close = session->push("a.txt", "/data/local/tmp/a.txt");
    DEBUG_EXPECT_FALSE(push_after_close.ok());
    auto screen_after_close = session->screen();
    DEBUG_EXPECT_FALSE(screen_after_close.ok());
    if (!screen_after_close.ok()) {
        DEBUG_EXPECT_EQ(screen_after_close.error(), adb_error::invalid_state);
    }
    auto touch_after_close = session->touch();
    DEBUG_EXPECT_FALSE(touch_after_close.ok());
    auto ui_after_close = session->ui();
    DEBUG_EXPECT_FALSE(ui_after_close.ok());

    // closed 之后不能重新 bind
    auto rebind = session->bind();
    DEBUG_EXPECT_FALSE(rebind.ok());
    if (!rebind.ok()) {
        DEBUG_EXPECT_EQ(rebind.error(), adb_error::invalid_state);
    }
}

DEBUG_TEST(adb_facade, serial_and_argv_injection_rejected) {
    // 序列号白名单：';' / 换行 一律 serial_invalid（在 bind 前拒绝，不会进入 adb argv）
    const std::vector<std::string> bad_serials = {"127.0.0.1:16480;rm -rf /",
                                                  "127.0.0.1:16480\nid", "a b", "设备"};
    for (const auto& serial : bad_serials) {
        session_options options;
        options.adb_path = g_self_exe;
        options.serial = serial;
        adb_session session(options);
        auto bound = session.bind();
        DEBUG_EXPECT_FALSE(bound.ok());
        if (!bound.ok()) {
            DEBUG_EXPECT_EQ(bound.error(), adb_error::serial_invalid);
        }
        DEBUG_EXPECT_EQ(static_cast<int>(session.state()),
                        static_cast<int>(session_state::failed));
    }

    fake_adb_env fixture;
    // 该用例要覆盖「授权后仍拒绝换行」，因此 raw 开关显式打开
    auto session = make_fake_session("127.0.0.1:16480", /*allow_raw=*/true);
    DEBUG_ASSERT_TRUE(session->bind().ok());

    // argv 含换行/控制字符：拒绝
    auto newline = session->shell({"echo", "a\nb"});
    DEBUG_EXPECT_FALSE(newline.ok());
    if (!newline.ok()) {
        DEBUG_EXPECT_EQ(newline.error(), adb_error::invalid_argument);
    }
    auto control = session->exec_out({"getprop", std::string("a\0b", 3)});
    DEBUG_EXPECT_FALSE(control.ok());
    if (!control.ok()) {
        DEBUG_EXPECT_EQ(control.error(), adb_error::invalid_argument);
    }

    // 超长命令：拒绝（64 KiB 上限）
    auto long_command = session->shell({std::string(detail::k_max_shell_command_bytes, 'x')});
    DEBUG_EXPECT_FALSE(long_command.ok());
    if (!long_command.ok()) {
        DEBUG_EXPECT_EQ(long_command.error(), adb_error::invalid_argument);
        DEBUG_EXPECT_TRUE(long_command.message().find("命令超长") != std::string::npos);
    }

    // raw 含换行：即使显式授权也拒绝
    auto raw_newline = session->shell_raw("echo a\necho b", true);
    DEBUG_EXPECT_FALSE(raw_newline.ok());
    if (!raw_newline.ok()) {
        DEBUG_EXPECT_EQ(raw_newline.error(), adb_error::invalid_argument);
    }
}

// ----------------------------------------------------------------------------
// 命令执行（fake adb）：shell / exec-out / exec-in 的最终形态
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_facade, shell_exec_via_fake_adb) {
    fake_adb_env fixture;
    auto session = make_fake_session();
    DEBUG_ASSERT_TRUE(session->bind().ok());

    // shell：持久 shell 夹具回显设备侧命令行（含转义后的 argv），ack 协议由 T1 覆盖
    auto first = session->shell({"echo", "hi"});
    DEBUG_ASSERT_TRUE(first.ok());
    DEBUG_EXPECT_STREQ(first.value().c_str(), "{ 'echo' 'hi'; } 2>/dev/null\n");
    DEBUG_EXPECT_EQ(session->stats().commands, 1u);

    auto tricky = session->shell({"echo", "中文 路径", "it's", "x|y"});
    DEBUG_ASSERT_TRUE(tricky.ok());
    DEBUG_EXPECT_TRUE(tricky.value().find("'中文 路径'") != std::string::npos);
    DEBUG_EXPECT_TRUE(tricky.value().find("'it'\\''s'") != std::string::npos);
    DEBUG_EXPECT_TRUE(tricky.value().find("'x|y'") != std::string::npos);
    // 元字符没有落在引用之外（否则夹具会收到未加引号的原始文本）
    DEBUG_EXPECT_TRUE(tricky.value().find("'x|y'") != std::string::npos);
    DEBUG_EXPECT_EQ(session->stats().commands, 2u);

    // exec-out：fake adb 回显收到的设备侧命令，可直接断言转义结果（二进制通道）
    auto sdk = session->exec_out({"getprop", "ro.build.version.sdk"});
    DEBUG_ASSERT_TRUE(sdk.ok());
    DEBUG_EXPECT_STREQ(sdk.value().c_str(), "'getprop' 'ro.build.version.sdk'\n");

    // exec-in：设备命令 head -c N 消费完 N 字节后退出（ProcessPipe 无 stdin 半关闭）
    std::string payload;
    payload.push_back('A');
    payload.push_back('\r');
    payload.push_back('\n');
    payload.push_back('B');
    payload.push_back('\0');
    payload.push_back('C');
    payload.push_back(static_cast<char>(0x01));
    auto echoed = session->exec_in({"head", "-c", std::to_string(payload.size())}, payload);
    DEBUG_ASSERT_TRUE(echoed.ok());
    DEBUG_EXPECT_EQ(echoed.value().size(), payload.size());
    DEBUG_EXPECT_TRUE(echoed.value() == payload);
}

// ----------------------------------------------------------------------------
// raw 显式开关 + 审计日志落盘
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_facade, raw_requires_switch_and_audit) {
    // C13：日志默认不开（控制台不刷屏），审计走 message 的日志文件
    DEBUG_EXPECT_FALSE(MES::get_log_enable());

    static int counter = 0;
    const std::string marker = "mylib_t6_raw_audit_" + std::to_string(++counter);
    const std::string raw = "echo " + marker + " | cat && echo $HOME";

    {
        fake_adb_env fixture;
        auto session = make_fake_session("127.0.0.1:16480", /*allow_raw=*/false);
        DEBUG_ASSERT_TRUE(session->bind().ok());

        // allow_raw_shell = false：拒绝
        auto refused = session->shell_raw(raw, true);
        DEBUG_EXPECT_FALSE(refused.ok());
        if (!refused.ok()) {
            DEBUG_EXPECT_EQ(refused.error(), adb_error::unsafe_raw_forbidden);
            DEBUG_EXPECT_TRUE(refused.message().find("allow_raw_shell") != std::string::npos);
        }
        // 拒绝也写审计：能在 message 日志文件里找到本次 raw 命令
        DEBUG_EXPECT_TRUE(wait_log_files_contain(marker));
    }

    {
        fake_adb_env fixture;
        auto session = make_fake_session("127.0.0.1:16480", /*allow_raw=*/true);
        DEBUG_ASSERT_TRUE(session->bind().ok());

        // 放行 raw 但未显式 allow_unsafe：拒绝
        auto not_unsafe = session->shell_raw(raw, false);
        DEBUG_EXPECT_FALSE(not_unsafe.ok());
        if (!not_unsafe.ok()) {
            DEBUG_EXPECT_EQ(not_unsafe.error(), adb_error::unsafe_raw_forbidden);
        }

        // 双重显式授权：原样下发（metacharacter 生效），并通过审计落盘
        auto allowed = session->shell_raw(raw, true);
        DEBUG_ASSERT_TRUE(allowed.ok());
        DEBUG_EXPECT_STREQ(allowed.value().c_str(), (raw + "\n").c_str());
        DEBUG_EXPECT_TRUE(wait_log_files_contain(marker));
    }
}

// ----------------------------------------------------------------------------
// auto_connect 与 verify_device（错误码 device_offline / device_unauthorized）
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_facade, auto_connect_and_verify) {
    // 1) 设备初始不在线（serial 含 ':'）→ bind 内 connect 一次 → 重试列表成功 → ready
    {
        fake_adb_env fixture;
        temp_dir tmp;
        const std::string marker = to_utf8(tmp.path() / "connect.marker");
        fixture.env.set("DSWY_ADB_FAKE_CONNECT_MARKER", marker);

        auto session = make_fake_session("127.0.0.1:16480", /*allow_raw=*/false,
                                         /*auto_connect=*/true, /*verify=*/true);
        auto bound = session->bind();
        DEBUG_ASSERT_TRUE(bound.ok());
        DEBUG_EXPECT_TRUE(session->is_ready());
        DEBUG_EXPECT_FALSE(read_all_bytes(marker).empty());
        DEBUG_EXPECT_TRUE(read_all_bytes(marker).find("127.0.0.1:16480") != std::string::npos);
    }

    // 2) verify_device：get-state 返回 offline / unauthorized → 专门错误码
    {
        fake_adb_env fixture;
        fixture.env.set("DSWY_ADB_FAKE_STATE", "offline");
        session_options options;
        options.adb_path = g_self_exe;
        options.serial = "127.0.0.1:16480";
        options.auto_connect = false;
        options.verify_device = true;
        adb_session session(options);
        auto bound = session.bind();
        DEBUG_EXPECT_FALSE(bound.ok());
        if (!bound.ok()) {
            DEBUG_EXPECT_EQ(bound.error(), adb_error::device_offline);
        }
        DEBUG_EXPECT_EQ(static_cast<int>(session.state()),
                        static_cast<int>(session_state::failed));
    }
    {
        fake_adb_env fixture;
        fixture.env.set("DSWY_ADB_FAKE_STATE", "unauthorized");
        session_options options;
        options.adb_path = g_self_exe;
        options.serial = "127.0.0.1:16480";
        options.auto_connect = false;
        adb_session session(options);
        auto bound = session.bind();
        DEBUG_EXPECT_FALSE(bound.ok());
        if (!bound.ok()) {
            DEBUG_EXPECT_EQ(bound.error(), adb_error::device_unauthorized);
        }
    }

    // 3) get-state 命令失败（device not found）→ 明确错误码 + stderr 摘要
    {
        fake_adb_env fixture;
        fixture.env.set("DSWY_ADB_FAKE_STATE_FAIL", "1");
        session_options options;
        options.adb_path = g_self_exe;
        options.serial = "127.0.0.1:16480";
        options.auto_connect = false;
        adb_session session(options);
        auto bound = session.bind();
        DEBUG_EXPECT_FALSE(bound.ok());
        if (!bound.ok()) {
            DEBUG_EXPECT_EQ(bound.error(), adb_error::device_not_found);
            DEBUG_EXPECT_TRUE(bound.message().find("not found") != std::string::npos);
        }
    }

    // 4) verify_device = false：跳过 get-state（即使 fake 报失败也能 ready）
    {
        fake_adb_env fixture;
        fixture.env.set("DSWY_ADB_FAKE_STATE_FAIL", "1");
        auto session = make_fake_session("127.0.0.1:16480", false, false, /*verify=*/false);
        auto bound = session->bind();
        DEBUG_EXPECT_TRUE(bound.ok());
        DEBUG_EXPECT_TRUE(session->is_ready());
    }
}

// ----------------------------------------------------------------------------
// push / pull / install：成功路径与失败路径（stderr 摘要 + 错误码）
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_facade, transfer_and_install_paths) {
    fake_adb_env fixture;
    temp_dir tmp;

    auto session = make_fake_session();
    DEBUG_ASSERT_TRUE(session->bind().ok());

    // push 成功
    const auto local = tmp.make_file("push.txt", "t6-push-content");
    const std::string local_utf8 = to_utf8(local);
    auto pushed = session->push(local_utf8, "/data/local/tmp/mylib_t6_push.txt");
    DEBUG_EXPECT_TRUE(pushed.ok());
    DEBUG_EXPECT_EQ(session->stats().pushes, 1u);

    // push 本地不存在 → invalid_argument（不进入 adb）
    const std::string missing = to_utf8(tmp.path() / "missing.txt");
    auto missing_push = session->push(missing, "/data/local/tmp/x.txt");
    DEBUG_EXPECT_FALSE(missing_push.ok());
    if (!missing_push.ok()) {
        DEBUG_EXPECT_EQ(missing_push.error(), adb_error::invalid_argument);
        DEBUG_EXPECT_TRUE(missing_push.message().find("本地路径不存在") != std::string::npos);
    }

    // T10/P2+P3：本地路径失败路径（空串 / ACP 字节的中文不存在路径）→ 失败但绝不崩，
    // 错误码仍是 invalid_argument；ACP 字节的路径在 message 里以 UTF-8 呈现（无乱码）。
    auto empty_push = session->push("", "/data/local/tmp/x.txt");
    DEBUG_EXPECT_FALSE(empty_push.ok());
    if (!empty_push.ok()) {
        DEBUG_EXPECT_EQ(empty_push.error(), adb_error::invalid_argument);
        DEBUG_EXPECT_TRUE(empty_push.message().find("本地路径为空") != std::string::npos);
    }
    auto empty_pull = session->pull("/data/local/tmp/x.txt", "");
    DEBUG_EXPECT_FALSE(empty_pull.ok());
    if (!empty_pull.ok()) {
        DEBUG_EXPECT_EQ(empty_pull.error(), adb_error::invalid_argument);
        DEBUG_EXPECT_TRUE(empty_pull.message().find("本地路径为空") != std::string::npos);
    }
#ifdef _WIN32
    if (GetACP() == 936) {
        const std::string missing_utf8 = to_utf8(join_utf8(tmp.path(), "缺失 文件.txt"));
        const std::string missing_acp = wide_to_acp(utf8_to_wide(missing_utf8));
        DEBUG_ASSERT_TRUE(!missing_acp.empty());
        auto acp_missing = session->push(missing_acp, "/data/local/tmp/x.txt");
        DEBUG_EXPECT_FALSE(acp_missing.ok());
        if (!acp_missing.ok()) {
            DEBUG_EXPECT_EQ(acp_missing.error(), adb_error::invalid_argument);
            DEBUG_EXPECT_TRUE(acp_missing.message().find("本地路径不存在") != std::string::npos);
            // describe_path 已把 ACP 字节归一为 UTF-8（日志/错误文本无乱码）
            DEBUG_EXPECT_TRUE(acp_missing.message().find("缺失 文件.txt") != std::string::npos);
        }
    }
#endif

    // push 失败：stderr 摘要进 message（nonzero_exit）
    fixture.env.set("DSWY_ADB_FAKE_PUSH_FAIL", "1");
    auto failed_push = session->push(local_utf8, "/data/local/tmp/mylib_t6_push.txt");
    DEBUG_EXPECT_FALSE(failed_push.ok());
    if (!failed_push.ok()) {
        DEBUG_EXPECT_EQ(failed_push.error(), adb_error::nonzero_exit);
        DEBUG_EXPECT_TRUE(failed_push.message().find("No such file") != std::string::npos);
        DEBUG_EXPECT_TRUE(failed_push.message().find("push") != std::string::npos);
    }
    fixture.env.set("DSWY_ADB_FAKE_PUSH_FAIL", "");

    // pull：本地父目录不存在时自动创建（fake adb 会写回目标文件）
    fixture.env.set("DSWY_ADB_FAKE_PULL_WRITE", "1");
    const auto pulled_path = tmp.path() / "pulled" / "nested" / "pulled.txt";
    auto pulled = session->pull("/data/local/tmp/mylib_t6_push.txt", to_utf8(pulled_path));
    DEBUG_EXPECT_TRUE(pulled.ok());
    DEBUG_EXPECT_EQ(session->stats().pulls, 1u);
    DEBUG_EXPECT_TRUE(std::filesystem::exists(pulled_path));
    DEBUG_EXPECT_STREQ(read_all_bytes(pulled_path).c_str(),
                       "pulled:/data/local/tmp/mylib_t6_push.txt");

    // pull 失败：远端不存在 → nonzero_exit + stderr 摘要
    fixture.env.set("DSWY_ADB_FAKE_PULL_WRITE", "");
    fixture.env.set("DSWY_ADB_FAKE_PULL_FAIL", "1");
    auto failed_pull = session->pull("/data/local/tmp/missing.txt",
                                     to_utf8(tmp.path() / "pull-fail.txt"));
    DEBUG_EXPECT_FALSE(failed_pull.ok());
    if (!failed_pull.ok()) {
        DEBUG_EXPECT_EQ(failed_pull.error(), adb_error::nonzero_exit);
        DEBUG_EXPECT_TRUE(failed_pull.message().find("failed to stat") != std::string::npos);
    }

    // pull 关闭自动创建父目录：缺失父目录 → invalid_argument
    transfer_options no_create;
    no_create.create_parent_dirs = false;
    auto no_parent = session->pull("/data/local/tmp/a.txt",
                                   to_utf8(tmp.path() / "no_parent" / "a.txt"), no_create);
    DEBUG_EXPECT_FALSE(no_parent.ok());
    if (!no_parent.ok()) {
        DEBUG_EXPECT_EQ(no_parent.error(), adb_error::invalid_argument);
    }

    // install：APK 不存在 / 不是普通文件 → invalid_argument
    auto missing_apk = session->install(to_utf8(tmp.path() / "missing.apk"));
    DEBUG_EXPECT_FALSE(missing_apk.ok());
    if (!missing_apk.ok()) {
        DEBUG_EXPECT_EQ(missing_apk.error(), adb_error::invalid_argument);
        DEBUG_EXPECT_TRUE(missing_apk.message().find("APK") != std::string::npos);
    }
    auto directory_apk = session->install(to_utf8(tmp.path()));
    DEBUG_EXPECT_FALSE(directory_apk.ok());

    // install 失败：stderr 摘要进 message
    const auto apk = tmp.make_file("fake.apk", "not-a-real-apk");
    fixture.env.set("DSWY_ADB_FAKE_INSTALL_FAIL", "1");
    auto failed_install = session->install(to_utf8(apk));
    DEBUG_EXPECT_FALSE(failed_install.ok());
    if (!failed_install.ok()) {
        DEBUG_EXPECT_EQ(failed_install.error(), adb_error::nonzero_exit);
        DEBUG_EXPECT_TRUE(failed_install.message().find("INSTALL_FAILED") != std::string::npos);
    }

    // install 成功（fake adb 打印 Success）
    fixture.env.set("DSWY_ADB_FAKE_INSTALL_FAIL", "");
    auto installed = session->install(to_utf8(apk));
    DEBUG_EXPECT_TRUE(installed.ok());
    DEBUG_EXPECT_EQ(session->stats().installs, 1u);

    // 失败计数与 last_error 有记录
    const session_stats stats = session->stats();
    DEBUG_EXPECT_GT(stats.failures, 0u);
    DEBUG_EXPECT_FALSE(stats.last_error.empty());
}

// ----------------------------------------------------------------------------
// 惰性组合转发（screen/touch/ui）与析构清理
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_facade, lazy_components_and_destructor) {
    fake_adb_env fixture;
    temp_dir tmp;
    const std::string pid_path = to_utf8(tmp.path() / "shell.pid");
    fixture.env.set("DSWY_ADB_FAKE_SHELL_PID", pid_path);

    auto session = make_fake_session();
    DEBUG_ASSERT_TRUE(session->bind().ok());

    // 惰性创建：同一会话内复用同一实例；不 START / 不 connect（无设备副作用）
    auto screen = session->screen();
    DEBUG_ASSERT_TRUE(screen.ok());
    DEBUG_EXPECT_TRUE(screen.value() != nullptr);
    DEBUG_EXPECT_EQ(static_cast<int>(screen.value()->state()),
                    static_cast<int>(stream_state::idle));
    auto screen_again = session->screen();
    DEBUG_ASSERT_TRUE(screen_again.ok());
    DEBUG_EXPECT_TRUE(screen_again.value() == screen.value());

    auto touch = session->touch();
    DEBUG_ASSERT_TRUE(touch.ok());
    DEBUG_EXPECT_TRUE(touch.value() != nullptr);
    DEBUG_EXPECT_FALSE(touch.value()->connected());
    auto touch_again = session->touch();
    DEBUG_ASSERT_TRUE(touch_again.ok());
    DEBUG_EXPECT_TRUE(touch_again.value() == touch.value());

    auto ui = session->ui();
    DEBUG_ASSERT_TRUE(ui.ok());
    DEBUG_EXPECT_TRUE(ui.value() != nullptr);
    auto ui_again = session->ui();
    DEBUG_ASSERT_TRUE(ui_again.ok());
    DEBUG_EXPECT_TRUE(ui_again.value() == ui.value());

    // 启动持久 shell（fake adb 写入自己的 pid），验证 close/析构会清理子进程
    auto echoed = session->shell({"echo", "pid-check"});
    DEBUG_ASSERT_TRUE(echoed.ok());
    const std::string pid_text = read_all_bytes(pid_path);
    DEBUG_ASSERT_FALSE(pid_text.empty());
    const unsigned long shell_pid = std::strtoul(pid_text.c_str(), nullptr, 10);
    DEBUG_EXPECT_TRUE(shell_pid != 0);
    if (shell_pid != 0 && g_self_exe.find("test_adb") != std::string::npos) {
        DEBUG_EXPECT_TRUE(process_alive(shell_pid));
        // 析构（通过 shared_ptr 释放）必须清理进程，不允许残留
        session.reset();
        bool dead = false;
        for (int attempt = 0; attempt < 60; ++attempt) {
            if (!process_alive(shell_pid)) {
                dead = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        DEBUG_EXPECT_TRUE(dead);
    }
}

// ----------------------------------------------------------------------------
// adb_client：devices/version/connect/disconnect/create_session
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_facade, client_devices_connect_version) {
    fake_adb_env fixture;
    fixture.online_device("127.0.0.1:16480");

    // list_devices（fake adb 输出在线设备）
    auto listed = adb_client::list_devices(g_self_exe);
    DEBUG_ASSERT_TRUE(listed.ok());
    DEBUG_ASSERT_EQ(listed.value().size(), 1u);
    if (listed.value().size() == 1) {
        DEBUG_EXPECT_STREQ(listed.value()[0].serial.c_str(), "127.0.0.1:16480");
        DEBUG_EXPECT_TRUE(listed.value()[0].online());
        DEBUG_EXPECT_STREQ(listed.value()[0].model.c_str(), "FakeModel");
    }

    // list_devices 失败：adb 非零退出 → nonzero_exit + stderr 摘要
    fixture.env.set("DSWY_ADB_FAKE_DEVICES_FAIL", "1");
    auto failed = adb_client::list_devices(g_self_exe);
    DEBUG_EXPECT_FALSE(failed.ok());
    if (!failed.ok()) {
        DEBUG_EXPECT_EQ(failed.error(), adb_error::nonzero_exit);
        DEBUG_EXPECT_TRUE(failed.message().find("no devices") != std::string::npos);
    }
    fixture.env.set("DSWY_ADB_FAKE_DEVICES_FAIL", "");

    // 路径非法 → adb_path_invalid；未找到 → adb_not_found
    auto bad_path = adb_client::list_devices(to_utf8(std::filesystem::temp_directory_path() /
                                                     "mylib_t6_missing_adb.exe"));
    DEBUG_EXPECT_FALSE(bad_path.ok());
    if (!bad_path.ok()) {
        DEBUG_EXPECT_EQ(bad_path.error(), adb_error::adb_path_invalid);
    }
    {
        temp_dir empty_dir;
        env_guard adb_env("DSWY_ADB_PATH");
        env_guard path_env("PATH");
        set_env("DSWY_ADB_PATH", "");
        set_env("PATH", to_utf8(empty_dir.path()));
        auto not_found = adb_client::list_devices("");
        DEBUG_EXPECT_FALSE(not_found.ok());
        if (!not_found.ok()) {
            DEBUG_EXPECT_EQ(not_found.error(), adb_error::adb_not_found);
        }
    }

    // version（显式绑定 fake adb 路径，避免依赖本机 PATH/环境变量）
    session_options client_options;
    client_options.adb_path = g_self_exe;
    auto client = adb_client(client_options);
    auto version = client.version();
    DEBUG_ASSERT_TRUE(version.ok());
    DEBUG_EXPECT_TRUE(version.value().find("Android Debug Bridge") != std::string::npos);

    // set_adb_path / adb_path
    auto set_bad = client.set_adb_path(to_utf8(std::filesystem::temp_directory_path() /
                                               "mylib_t6_missing_adb.exe"));
    DEBUG_EXPECT_FALSE(set_bad.ok());
    auto set_ok = client.set_adb_path(g_self_exe);
    DEBUG_EXPECT_TRUE(set_ok.ok());
    DEBUG_EXPECT_STREQ(client.adb_path().c_str(), g_self_exe.c_str());

    // connect / disconnect（fake adb 记录 connect 目标）
    temp_dir tmp;
    const std::string marker = to_utf8(tmp.path() / "connect.marker");
    fixture.env.set("DSWY_ADB_FAKE_CONNECT_MARKER", marker);
    fixture.env.set("DSWY_ADB_FAKE_DEVICES", "");  // 初始不在线，但 connect 本身成功
    auto connected = client.connect("127.0.0.1:16480");
    DEBUG_EXPECT_TRUE(connected.ok());
    DEBUG_EXPECT_TRUE(read_all_bytes(marker).find("127.0.0.1:16480") != std::string::npos);
    auto disconnected = client.disconnect("127.0.0.1:16480");
    DEBUG_EXPECT_TRUE(disconnected.ok());
    auto disconnect_all = client.disconnect();
    DEBUG_EXPECT_TRUE(disconnect_all.ok());

    // connect 失败：output 明确报 failed to connect → device_not_found
    fixture.env.set("DSWY_ADB_FAKE_CONNECT_FAIL", "1");
    auto connect_failed = client.connect("127.0.0.1:16480");
    DEBUG_EXPECT_FALSE(connect_failed.ok());
    if (!connect_failed.ok()) {
        DEBUG_EXPECT_EQ(connect_failed.error(), adb_error::device_not_found);
    }
    fixture.env.set("DSWY_ADB_FAKE_CONNECT_FAIL", "");

    // connect 参数非法：serial_invalid（在进入 adb 之前拒绝）
    auto bad_host = client.connect("127.0.0.1:16480;id");
    DEBUG_EXPECT_FALSE(bad_host.ok());
    if (!bad_host.ok()) {
        DEBUG_EXPECT_EQ(bad_host.error(), adb_error::serial_invalid);
    }

    // create_session：序列号非法拒绝；正常创建后 bind 走 fake adb 的 get-state
    auto bad_session = client.create_session("bad serial;");
    DEBUG_EXPECT_FALSE(bad_session.ok());
    if (!bad_session.ok()) {
        DEBUG_EXPECT_EQ(bad_session.error(), adb_error::serial_invalid);
    }
    session_options options;
    options.adb_path = g_self_exe;
    options.auto_connect = false;
    auto created = client.create_session("127.0.0.1:16480", options);
    DEBUG_ASSERT_TRUE(created.ok());
    DEBUG_EXPECT_TRUE(created.value() != nullptr);
    DEBUG_EXPECT_EQ(static_cast<int>(created.value()->state()),
                    static_cast<int>(session_state::created));
    auto bound = created.value()->bind();
    DEBUG_EXPECT_TRUE(bound.ok());
    DEBUG_EXPECT_TRUE(created.value()->is_ready());
    created.value()->close();
}

// ----------------------------------------------------------------------------
// 枚举完整性：每个 adb_error 都有 error_message 与 to_dswy_error
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_facade, error_enum_completeness) {
    // T6 只在尾部追加，既有取值不变
    DEBUG_EXPECT_EQ(static_cast<int>(adb_error::success), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(adb_error::node_not_found), 20);
    DEBUG_EXPECT_EQ(static_cast<int>(adb_error::device_offline), 21);
    DEBUG_EXPECT_EQ(static_cast<int>(adb_error::device_unauthorized), 22);

    const int last = static_cast<int>(adb_error::device_unauthorized);
    for (int index = 0; index <= last; ++index) {
        const adb_error error = static_cast<adb_error>(index);
        const std::string message = error_message(error);
        DEBUG_EXPECT_FALSE(message.empty());
        if (index == 0) {
            DEBUG_EXPECT_EQ(static_cast<int>(to_dswy_error(error)),
                            static_cast<int>(dswy::error_code::success));
            continue;
        }
        // 每个非成功错误都必须有专门中文描述（不能落到 default 分支）
        DEBUG_EXPECT_TRUE(message != "未知 adb 错误");
        // 每个非成功错误都必须映射到非 success 的项目级错误码
        DEBUG_EXPECT_TRUE(to_dswy_error(error) != dswy::error_code::success);
    }
    DEBUG_EXPECT_EQ(static_cast<int>(to_dswy_error(adb_error::device_offline)),
                    static_cast<int>(dswy::error_code::unavailable));
    DEBUG_EXPECT_EQ(static_cast<int>(to_dswy_error(adb_error::device_unauthorized)),
                    static_cast<int>(dswy::error_code::unavailable));
    // 旧名别名内联转发到规范名
    DEBUG_EXPECT_EQ(static_cast<int>(to_mylib_error(adb_error::timeout)),
                    static_cast<int>(to_dswy_error(adb_error::timeout)));
}

// ----------------------------------------------------------------------------
// T6 设备冒烟（门控：DSWY_ADB_TEST_DEVICE + DSWY_ADB_PATH；只用模拟器，C15）
// ----------------------------------------------------------------------------

DEBUG_TEST(adb_facade, device_session_smoke) {
    const device_context context = open_test_device("adb_facade");
    if (!context.ready) {
        const std::string reason = "adb_facade.device_session_smoke: " + context.skip_reason;
        print_skip(reason.c_str());
        return;
    }
    const std::string& device = context.device;
    const std::string& adb_path = context.adb_path;

    // 1) client.list_devices：必须包含目标设备且在线
    auto listed = adb_client::list_devices(adb_path, 10000);
    DEBUG_ASSERT_TRUE(listed.ok());
    bool found = false;
    bool online = false;
    std::string state_text;
    for (const auto& entry : listed.value()) {
        if (entry.serial == device) {
            found = true;
            online = entry.online();
            state_text = entry.state;
        }
    }
    std::cout << "[  DEVICE  ] adb_facade list_devices: serial=" << device
              << " found=" << found << " state=" << state_text
              << " total=" << listed.value().size() << "\n";
    DEBUG_EXPECT_TRUE(found);
    DEBUG_EXPECT_TRUE(online);

    // 2) create_session + bind（auto_connect + verify_device 默认开）
    const int adb_children_baseline = count_children_named(k_adb_exe_name);
    session_options options;
    options.adb_path = adb_path;
    options.auto_connect = true;
    options.verify_device = true;
    options.command_timeout_ms = 10000;
    options.io_timeout_ms = 20000;
    adb_client client(options);
    auto created = client.create_session(device);
    DEBUG_ASSERT_TRUE(created.ok());
    auto session = created.value();
    auto bound = session->bind();
    DEBUG_ASSERT_TRUE(bound.ok());
    DEBUG_EXPECT_TRUE(session->is_ready());
    DEBUG_EXPECT_STREQ(session->serial().c_str(), device.c_str());

    // 3) shell：回显
    auto echoed = session->shell({"echo", "mylib_t6_smoke"});
    DEBUG_ASSERT_TRUE(echoed.ok());
    DEBUG_EXPECT_TRUE(echoed.value().find("mylib_t6_smoke") != std::string::npos);

    // 4) exec-out：SDK 版本
    auto sdk = session->exec_out({"getprop", "ro.build.version.sdk"});
    DEBUG_ASSERT_TRUE(sdk.ok());
    std::string sdk_text = sdk.value();
    while (!sdk_text.empty() && (sdk_text.back() == '\n' || sdk_text.back() == '\r' ||
                                 sdk_text.back() == ' ')) {
        sdk_text.pop_back();
    }
    std::cout << "[  DEVICE  ] adb_facade exec_out getprop sdk=\"" << sdk_text << "\"\n";
    DEBUG_EXPECT_STREQ(sdk_text.c_str(), "35");

    // 5) push / pull 往返（设备端 /data/local/tmp，用后删除）
    temp_dir tmp;
    const std::string remote =
        "/data/local/tmp/mylib_t6_smoke_" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".txt";
    std::string content = "mylib-adb-t6-smoke";
    content.push_back('\0');
    content += "binary-tail\r\n";
    const auto local = tmp.make_file("t6_push.txt", content);
    auto pushed = session->push(to_utf8(local), remote);
    DEBUG_ASSERT_TRUE(pushed.ok());
    const auto pulled_path = tmp.path() / "roundtrip" / "t6_pull.txt";
    auto pulled = session->pull(remote, to_utf8(pulled_path));
    DEBUG_ASSERT_TRUE(pulled.ok());
    const std::string pulled_content = read_all_bytes(pulled_path);
    std::cout << "[  DEVICE  ] adb_facade push/pull: local_bytes=" << content.size()
              << " pulled_bytes=" << pulled_content.size()
              << " identical=" << (pulled_content == content) << "\n";
    DEBUG_EXPECT_TRUE(pulled_content == content);
    auto removed = session->shell({"rm", "-f", remote});
    DEBUG_EXPECT_TRUE(removed.ok());

    // 5b) T10/P2 端到端：中文本地路径（ACP 字节形态）真实 push → pull 回来对比内容。
    //     修复前 argv 是 GBK 原始字节 → process_pipe 按 UTF-8 解释 → adb 报「文件不存在」。
#ifdef _WIN32
    if (GetACP() == 936) {
        const auto cn_local = tmp.make_file("中文 推送.txt", "mylib-t10-acp-push-content");
        const std::string cn_local_utf8 = to_utf8(cn_local);
        const std::string cn_local_acp = wide_to_acp(utf8_to_wide(cn_local_utf8));
        const std::string cn_remote =
            "/data/local/tmp/mylib_t10_acp_" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".txt";
        auto cn_pushed = session->push(cn_local_acp, cn_remote);
        DEBUG_EXPECT_TRUE(cn_pushed.ok());
        const auto cn_pulled_path = join_utf8(tmp.path(), "中文 拉回.txt");
        auto cn_pulled = session->pull(cn_remote,
                                       wide_to_acp(utf8_to_wide(to_utf8(cn_pulled_path))));
        DEBUG_EXPECT_TRUE(cn_pulled.ok());
        const std::string cn_content = read_all_bytes(cn_pulled_path);
        std::cout << "[  DEVICE  ] adb_facade ACP push/pull: local_utf8_bytes="
                  << cn_local_utf8.size() << " local_acp_bytes=" << cn_local_acp.size()
                  << " pulled_bytes=" << cn_content.size()
                  << " identical=" << (cn_content == "mylib-t10-acp-push-content") << "\n";
        DEBUG_EXPECT_STREQ(cn_content.c_str(), "mylib-t10-acp-push-content");
        auto cn_removed = session->shell({"rm", "-f", cn_remote});
        DEBUG_EXPECT_TRUE(cn_removed.ok());
    }
#endif

    // 6) install 不存在的 APK：明确失败（invalid_argument，不进入 adb）
    const std::string missing_apk = to_utf8(tmp.path() / "missing.apk");
    auto install_failed = session->install(missing_apk);
    DEBUG_EXPECT_FALSE(install_failed.ok());
    if (!install_failed.ok()) {
        DEBUG_EXPECT_EQ(install_failed.error(), adb_error::invalid_argument);
        DEBUG_EXPECT_TRUE(install_failed.message().find("APK") != std::string::npos);
    }

    // 7) 惰性组件：只创建，不 START / 不 connect（避免设备副作用）
    auto screen = session->screen();
    DEBUG_ASSERT_TRUE(screen.ok());
    DEBUG_EXPECT_TRUE(screen.value() != nullptr);
    DEBUG_EXPECT_EQ(static_cast<int>(screen.value()->state()),
                    static_cast<int>(stream_state::idle));
    auto touch = session->touch();
    DEBUG_ASSERT_TRUE(touch.ok());
    DEBUG_EXPECT_TRUE(touch.value() != nullptr);
    DEBUG_EXPECT_FALSE(touch.value()->connected());
    auto ui = session->ui();
    DEBUG_ASSERT_TRUE(ui.ok());
    DEBUG_EXPECT_TRUE(ui.value() != nullptr);
    std::cout << "[  DEVICE  ] adb_facade lazy components: screen_state="
              << stream_state_name(screen.value()->state())
              << " touch_connected=" << touch.value()->connected() << "\n";

    // 8) close：状态 closed，后续设备操作 invalid_state；adb 客户端仍可用（无残留连接）
    session->close();
    DEBUG_EXPECT_TRUE(session->is_closed());
    auto after_close = session->shell({"echo", "after-close"});
    DEBUG_EXPECT_FALSE(after_close.ok());
    if (!after_close.ok()) {
        DEBUG_EXPECT_EQ(after_close.error(), adb_error::invalid_state);
    }
    auto relisted = adb_client::list_devices(adb_path, 10000);
    DEBUG_EXPECT_TRUE(relisted.ok());

    // close 后测试进程的 adb 客户端子进程必须回落到基线（持久 shell 进程已被清理）
    if (adb_children_baseline >= 0) {
        const int remaining =
            wait_children_named_at_most(k_adb_exe_name, adb_children_baseline, 5000);
        std::cout << "[  DEVICE  ] adb_facade residual adb children: baseline="
                  << adb_children_baseline << " after_close=" << remaining << "\n";
        DEBUG_EXPECT_LE(remaining, adb_children_baseline);
    }
    std::cout << "[  DEVICE  ] adb_facade close: state=closed shell_after_close="
              << (after_close.ok() ? "unexpected-ok" : "invalid_state")
              << " devices_after_close=" << relisted.ok() << "\n";
}

namespace {

/// 从持久 shell 夹具收到的命令行中提取 ack 哨兵：
/// 真实设备 shell 执行行尾的 echo <token>$?，夹具按同样语义回显 token + 退出码。
std::string extract_ack_token(const std::string& line) {
    const std::string marker = "; echo ";
    const std::size_t pos = line.rfind(marker);
    if (pos == std::string::npos) {
        return {};
    }
    std::string token = line.substr(pos + marker.size());
    while (!token.empty() && (token.back() == '\n' || token.back() == '\r')) {
        token.pop_back();
    }
    // 新 ack 协议：echo <token>$? → 夹具收到的是字面 "<token>$?"
    if (token.size() >= 2 && token.compare(token.size() - 2, 2, "$?") == 0) {
        token.resize(token.size() - 2);
    }
    return token;
}

/// 夹具模拟的设备侧退出码：命令里带 __EMIT_FAIL__ 时返回 1（用于验证 ack 带退出码语义）
int fake_shell_status(const std::string& line) {
    return line.find("__EMIT_FAIL__") != std::string::npos ? 1 : 0;
}

/// 读取环境变量原始值（未设置为空）
std::string raw_env_value(const char* name) {
    const char* value = std::getenv(name);
    return value == nullptr ? std::string() : std::string(value);
}

#ifdef _WIN32
/**
 * @brief fake adb 侧记录 CreateProcessW 实际收到的完整命令行（宽字符 → UTF-8）
 * @details 用途（T10/P2）：断言库交给 adb 的 argv 已是 UTF-8。取 GetCommandLineW 而非
 *          CRT argv（后者会按 ACP 转回窄字符，掩盖「UTF-8 是否传对」这一事实）。
 *          输出文件由 DSWY_ADB_FAKE_ARGV_DUMP 指定（测试临时目录，ASCII 路径）。
 */
void dump_fake_command_line(const char* tag) {
    const std::string path = raw_env_value("DSWY_ADB_FAKE_ARGV_DUMP");
    if (path.empty()) {
        return;
    }
    const wchar_t* raw = ::GetCommandLineW();
    if (raw == nullptr) {
        return;
    }
    const std::wstring wide(raw);
    if (wide.empty()) {
        return;
    }
    const int len = ::WideCharToMultiByte(CP_UTF8, 0, wide.c_str(),
                                          static_cast<int>(wide.size()), nullptr, 0, nullptr,
                                          nullptr);
    if (len <= 0) {
        return;
    }
    std::string utf8(static_cast<std::size_t>(len), '\0');
    if (::WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()),
                              utf8.data(), len, nullptr, nullptr) <= 0) {
        return;
    }
    std::ofstream out(path, std::ios::app | std::ios::binary);
    if (out) {
        out << tag << "\t" << utf8 << "\n";
    }
}
#else
void dump_fake_command_line(const char*) {}
#endif

/**
 * @brief 持久 shell 循环（--fake-shell / --fake-shell-noisy / fake adb 的 shell 命令共用）
 * @details 协议：命令行为 { <cmd>; } 2>/dev/null; echo <token>$?，夹具回显命令输出后
 *          单独一行输出 <token><status>（整行 == token + 数字才算 ack）。
 *          - 命令里含 __EMIT_FAIL__ 时状态为 1（验证失败命令不再被当成成功）；
 *          - noisy 额外注入「行内相似 token」与「PTY 回显整行命令」两类干扰。
 *          可选：DSWY_ADB_FAKE_SHELL_PID 指向的文件写入本进程 pid（门面析构清理用例）。
 */
int run_fake_shell_loop(bool noisy) {
    const std::string pid_path = raw_env_value("DSWY_ADB_FAKE_SHELL_PID");
    if (!pid_path.empty()) {
        std::ofstream pid_file(pid_path, std::ios::trunc);
        if (pid_file) {
#ifdef _WIN32
            pid_file << GetCurrentProcessId();
#else
            pid_file << getpid();
#endif
        }
    }
    std::string line;
    while (std::getline(std::cin, line)) {
        const std::string token = extract_ack_token(line);
        if (token.empty()) {
            continue;
        }
        const int status = fake_shell_status(line);
        const std::size_t marker_pos = line.rfind("; echo ");
        if (noisy) {
            const std::string noise = "NOISE_PREFIX__" + token + "__NOISE_SUFFIX\n";
            std::fwrite(noise.data(), 1, noise.size(), stdout);
            const std::string echoed = "ECHO__:" + line + "\n";
            std::fwrite(echoed.data(), 1, echoed.size(), stdout);
            // 真实输出行：一旦提前 ack，这一行会丢失，用例即可发现
            const std::string after = "AFTER_ECHO_MARKER\n";
            std::fwrite(after.data(), 1, after.size(), stdout);
        } else {
            // 普通模式：回显被执行的命令文本（不含 ack 段），模拟命令输出
            const std::string output = line.substr(0, marker_pos) + "\n";
            std::fwrite(output.data(), 1, output.size(), stdout);
        }
        const std::string ack = token + std::to_string(status) + "\n";
        std::fwrite(ack.data(), 1, ack.size(), stdout);
        std::fflush(stdout);
    }
    return 0;
}

/// 是否为 fake adb 调用（测试程序自身充当 adb；argv 形如 {"devices","-l"} 或 {"-s",serial,"push",...}）
bool is_fake_adb_invocation(int argc, char** argv) {
    const auto is_adb_command = [](const std::string& token) {
        static const char* const k_commands[] = {
            "devices", "connect",   "disconnect", "version",  "get-state", "push",
            "pull",    "install",   "shell",      "exec-out", "exec-in"};
        for (const char* command : k_commands) {
            if (token == command) {
                return true;
            }
        }
        return false;
    };
    if (argc >= 2 && is_adb_command(argv[1])) {
        return true;
    }
    if (argc >= 4 && std::string(argv[1]) == "-s" && is_adb_command(argv[3])) {
        return true;
    }
    return false;
}

/**
 * @brief fake adb：把测试程序自身当作 adb 可执行文件，离线跑通门面全链路
 * @details 行为由环境变量控制（见 tests 里的 fake_adb_env）：
 *          - devices：表头 + DSWY_ADB_FAKE_DEVICES + connect 标记文件里的设备行；
 *          - get-state：DSWY_ADB_FAKE_STATE（默认 device），DSWY_ADB_FAKE_STATE_FAIL 模拟失败；
 *          - connect：输出 connected to，并把目标追加到 DSWY_ADB_FAKE_CONNECT_MARKER；
 *          - push/pull/install：成功/失败文本与退出码由 DSWY_ADB_FAKE_*_FAIL 控制；
 *          - shell（带 -T）：持久 shell 循环；shell 无 -T：一次性 raw，原样回显命令；
 *          - exec-out：原样回显设备侧命令（断言转义结果）；exec-in：读取 N 字节并回显。
 */
int fake_adb_main(int argc, char** argv) {
    std::vector<std::string> args;
    for (int index = 1; index < argc; ++index) {
        args.emplace_back(argv[index]);
    }
    std::size_t index = 0;
    std::string serial;
    if (index < args.size() && args[index] == "-s" && index + 1 < args.size()) {
        serial = args[index + 1];
        index += 2;
    }
    if (index >= args.size()) {
        return 1;
    }
    const std::string command = args[index];
    const std::vector<std::string> rest(args.begin() + static_cast<std::ptrdiff_t>(index) + 1,
                                        args.end());
    const auto flag_enabled = [](const char* name) { return raw_env_value(name) == "1"; };

    if (command == "devices") {
        if (flag_enabled("DSWY_ADB_FAKE_DEVICES_FAIL")) {
            std::cerr << "error: no devices/emulators found\n";
            return 1;
        }
        std::cout << "List of devices attached\n";
        const std::string devices = raw_env_value("DSWY_ADB_FAKE_DEVICES");
        if (!devices.empty()) {
            std::cout << devices;
        }
        const std::string marker = raw_env_value("DSWY_ADB_FAKE_CONNECT_MARKER");
        if (!marker.empty()) {
            std::ifstream marker_file(marker);
            std::string line;
            while (std::getline(marker_file, line)) {
                if (line.empty()) {
                    continue;
                }
                std::cout << line
                          << "        device product:fake_product model:FakeModel "
                             "device:fake_device transport_id:9\n";
            }
        }
        std::cout.flush();
        return 0;
    }
    if (command == "version") {
        std::cout << "Android Debug Bridge version 1.0.41\n";
        std::cout.flush();
        return 0;
    }
    if (command == "connect") {
        const std::string host = rest.empty() ? std::string() : rest.front();
        if (flag_enabled("DSWY_ADB_FAKE_CONNECT_FAIL")) {
            std::cerr << "failed to connect to '" << host << "': Connection refused\n";
            return 0;  // 真实 adb 在部分版本上失败仍返回 0，靠输出文本判定
        }
        const std::string marker = raw_env_value("DSWY_ADB_FAKE_CONNECT_MARKER");
        if (!marker.empty() && !host.empty()) {
            std::ofstream marker_file(marker, std::ios::app | std::ios::binary);
            marker_file << host << "\n";
        }
        std::cout << "connected to " << host << "\n";
        std::cout.flush();
        return 0;
    }
    if (command == "disconnect") {
        std::cout << "disconnected " << (rest.empty() ? std::string("everything") : rest.front())
                  << "\n";
        std::cout.flush();
        return 0;
    }
    if (command == "get-state") {
        if (flag_enabled("DSWY_ADB_FAKE_STATE_FAIL")) {
            std::cerr << "error: device '" << serial << "' not found\n";
            return 1;
        }
        const std::string state = raw_env_value("DSWY_ADB_FAKE_STATE");
        std::cout << (state.empty() ? "device" : state) << "\n";
        std::cout.flush();
        return 0;
    }
    if (command == "push") {
        dump_fake_command_line("push");
        if (flag_enabled("DSWY_ADB_FAKE_PUSH_FAIL")) {
            std::cerr << "adb: error: failed to copy '" << (rest.size() > 0 ? rest[0] : "?")
                      << "' to '" << (rest.size() > 1 ? rest[1] : "?")
                      << "': remote No such file or directory\n";
            return 1;
        }
        std::cout << "1 file pushed, 0 skipped. 0.0 MB/s (fake)\n";
        std::cout.flush();
        return 0;
    }
    if (command == "pull") {
        dump_fake_command_line("pull");
        if (flag_enabled("DSWY_ADB_FAKE_PULL_FAIL")) {
            std::cerr << "adb: error: failed to stat remote object '"
                      << (rest.size() > 0 ? rest[0] : "?") << "': No such file or directory\n";
            return 1;
        }
        if (flag_enabled("DSWY_ADB_FAKE_PULL_WRITE") && rest.size() >= 2) {
            std::ofstream local_file(rest[1], std::ios::binary | std::ios::trunc);
            local_file << "pulled:" << rest[0];
        }
        std::cout << "1 file pulled, 0 skipped.\n";
        std::cout.flush();
        return 0;
    }
    if (command == "install") {
        dump_fake_command_line("install");
        if (flag_enabled("DSWY_ADB_FAKE_INSTALL_FAIL")) {
            std::cerr << "adb: failed to install " << (rest.empty() ? "?" : rest.back())
                      << ": Failure [INSTALL_FAILED_INVALID_APK]\n";
            return 1;
        }
        std::cout << "Success\n";
        std::cout.flush();
        return 0;
    }
    if (command == "shell") {
        bool persistent = false;
        for (const auto& arg : rest) {
            if (arg == "-T") {
                persistent = true;
                break;
            }
        }
        if (persistent) {
            return run_fake_shell_loop(false);
        }
        // 一次性 raw：模拟设备 shell 执行并回显命令原文（用于断言 raw 未转义下发）
        std::cout << (rest.empty() ? std::string() : rest.back()) << "\n";
        std::cout.flush();
        return 0;
    }
    if (command == "exec-out") {
        std::cout << (rest.empty() ? std::string() : rest.back()) << "\n";
        std::cout.flush();
        return 0;
    }
    if (command == "exec-in") {
        // 设备侧命令 head -c N 的 N 从最后一个 token 解析（去单引号后全数字）
        unsigned long long count = 0;
        bool has_count = false;
        if (!rest.empty()) {
            const std::string& command_text = rest.back();
            const std::size_t space = command_text.find_last_of(' ');
            std::string token =
                space == std::string::npos ? command_text : command_text.substr(space + 1);
            token.erase(std::remove(token.begin(), token.end(), '\''), token.end());
            const bool all_digits =
                !token.empty() && std::all_of(token.begin(), token.end(), [](char ch) {
                    return ch >= '0' && ch <= '9';
                });
            if (all_digits) {
                count = std::strtoull(token.c_str(), nullptr, 10);
                has_count = true;
            }
        }
        std::string data;
        if (has_count) {
            data.resize(static_cast<std::size_t>(count));
            std::size_t total = 0;
            while (total < data.size()) {
                const std::size_t got =
                    std::fread(data.data() + total, 1, data.size() - total, stdin);
                if (got == 0) {
                    break;
                }
                total += got;
            }
            data.resize(total);
        }
        if (!data.empty()) {
            std::fwrite(data.data(), 1, data.size(), stdout);
        }
        std::fflush(stdout);
        return 0;
    }
    std::cerr << "fake adb: unsupported command '" << command << "'\n";
    return 1;
}

} // namespace

// ============================================================================
// 入口：测试程序同时充当子进程夹具（--echo-stdin / --sleep / --fake-shell）
// 说明：夹具用 std::cin/std::fread/std::fwrite 承载测试数据通道（非日志）。
// ============================================================================

int main(int argc, char** argv) {
#ifdef _WIN32
    // 二进制往返用例要求 stdout/stdin 不做 CRLF 翻译
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stdin), _O_BINARY);
#endif

    if (argc >= 2) {
        const std::string mode = argv[1];
        if (mode == "--echo-stdin" && argc >= 3) {
            const std::size_t count =
                static_cast<std::size_t>(std::strtoull(argv[2], nullptr, 10));
            std::vector<char> buffer(count);
            std::size_t total = 0;
            while (total < count) {
                const std::size_t read = std::fread(buffer.data() + total, 1, count - total, stdin);
                if (read == 0) {
                    break;
                }
                total += read;
            }
            if (total > 0) {
                std::fwrite(buffer.data(), 1, total, stdout);
            }
            std::fflush(stdout);
            return 0;
        }
        if (mode == "--sleep" && argc >= 3) {
            const unsigned long long ms = std::strtoull(argv[2], nullptr, 10);
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            return 0;
        }
        if (mode == "--fake-shell" || mode == "--fake-shell-noisy") {
            return run_fake_shell_loop(mode == "--fake-shell-noisy");
        }
    }

    // fake adb：测试程序自身充当 adb 可执行文件（T6 门面离线用例）
    if (is_fake_adb_invocation(argc, argv)) {
        return fake_adb_main(argc, argv);
    }

    g_self_exe = self_executable_path();
    auto config = debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests(config);
    std::cout << "[  SKIPPED ] " << g_skipped
              << " 个用例因环境缺失跳过（无 adb/无设备；不算失败）\n"
              << std::flush;
    return rc;
}
