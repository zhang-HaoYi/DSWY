/**
 * @file test_robot_console_relay.cpp
 * @brief 2026-12-26 T1/T2 控制台回归修复：独立控制台 + 日志双写中继测试
 *
 * 钉住四项口径：
 * 1. 中继参数编解码在中文路径、空格与引号下无失真（命令行单参数安全传递）；
 * 2. 中继进程创建标志含 CREATE_NEW_CONSOLE 与 CREATE_SUSPENDED，
 *    且命令行携带 --child-console-relay 模式入口；
 * 3. 常驻排空线程持续读取匿名管道，大块 stdout/stderr 双写到逐包日志且不挂死；
 * 4. 中继与真实包 entry 收进同一 Job Object，关闭 job 后两者一并回收。
 *
 * 运行依赖本机 python（3.8+；stdlib 即可），不可用时相关用例按 STANDARDS §4.8
 * 跳过（不判失败）。全部临时文件写 %TEMP% 子目录，不污染工作区。
 */

#include <debug/test.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "communication/python/process_capture.hpp"
#include "package_manager.h"

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
#endif

namespace {

namespace fs = std::filesystem;

std::string FindPython() {
    // CreateProcessW 指定 lpApplicationName 时不搜 PATH，需解析为绝对路径
    const auto cap = python::detail::run_capture_detailed(
        "python", {"-c", "import sys; print(sys.executable)"}, 10000);
    if (cap.exit_code != 0) return std::string();
    std::string path = cap.stdout_text;
    while (!path.empty() && (path.back() == '\r' || path.back() == '\n')) path.pop_back();
    return fs::is_regular_file(path) ? path : std::string();
}

fs::path TempTestDir() {
    const fs::path dir = fs::temp_directory_path() / "t1t2_console_relay_test";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

} // namespace

DEBUG_TEST(robot_console_relay, config_encode_decode_preserves_utf8_and_quotes) {
#if defined(_WIN32)
    robot_control::ConsoleRelayConfig cfg;
    cfg.pkg_name = "yolov8-pose 中文包";
    cfg.console_title = "rocore - yolov8-pose 中文包";
    cfg.app = L"E:\\文档\\work_space\\C++\\My_lib\\Robot Control\\python.exe";
    cfg.cmdline = L"\"E:\\文档\\My_lib\\python.exe\" -u \"C:\\a b\\node_main.py\" --name \"中文 参数\"";
    cfg.cwd = L"E:\\文档\\work_space\\C++\\My_lib\\Robot Control";
    cfg.log_path = L"C:\\Users\\QQ302\\AppData\\Local\\Temp\\包日志\\demo_1.log";
    cfg.ready_ms = 3000;
    cfg.job_handle = 0x1234abcd;
    cfg.ctrl_write = 0x5678ef01;
    cfg.python_utf8 = true;

    const std::string encoded = robot_control::encode_console_relay_config(cfg);
    DEBUG_EXPECT_TRUE(encoded.find(' ') == std::string::npos);
    DEBUG_EXPECT_TRUE(encoded.find('"') == std::string::npos);

    robot_control::ConsoleRelayConfig out;
    DEBUG_EXPECT_TRUE(robot_control::decode_console_relay_config(encoded, out));
    DEBUG_EXPECT_STREQ(out.pkg_name.c_str(), cfg.pkg_name.c_str());
    DEBUG_EXPECT_STREQ(out.console_title.c_str(), cfg.console_title.c_str());
    DEBUG_EXPECT_TRUE(out.app == cfg.app);
    DEBUG_EXPECT_TRUE(out.cmdline == cfg.cmdline);
    DEBUG_EXPECT_TRUE(out.cwd == cfg.cwd);
    DEBUG_EXPECT_TRUE(out.log_path == cfg.log_path);
    DEBUG_EXPECT_EQ(out.ready_ms, cfg.ready_ms);
    DEBUG_EXPECT_EQ(out.job_handle, cfg.job_handle);
    DEBUG_EXPECT_EQ(out.ctrl_write, cfg.ctrl_write);
    DEBUG_EXPECT_TRUE(out.python_utf8);

    DEBUG_EXPECT_FALSE(robot_control::decode_console_relay_config("deadbeef", out));
    DEBUG_EXPECT_FALSE(robot_control::decode_console_relay_config("zz:aa", out));
#endif
}

DEBUG_TEST(robot_console_relay, creation_flags_and_cmdline_include_new_console) {
#if defined(_WIN32)
    const DWORD flags = robot_control::console_relay_creation_flags();
    DEBUG_EXPECT_TRUE((flags & CREATE_NEW_CONSOLE) != 0);
    DEBUG_EXPECT_TRUE((flags & CREATE_SUSPENDED) != 0);

    robot_control::ConsoleRelayConfig cfg;
    cfg.pkg_name = "sim_robot_node";
    cfg.console_title = "rocore - sim_robot_node";
    cfg.app = L"C:\\bin\\sim_robot_node.exe";
    cfg.cmdline = L"\"C:\\bin\\sim_robot_node.exe\"";
    cfg.ready_ms = 200;
    const std::wstring cmd =
        robot_control::build_console_relay_cmdline(L"C:\\bin\\Robot Control\\rocore.exe", cfg);
    DEBUG_EXPECT_TRUE(cmd.find(L"--child-console-relay") != std::wstring::npos);
    DEBUG_EXPECT_TRUE(cmd.find(L"C:\\bin\\Robot Control\\rocore.exe") == 1);
#endif
}

DEBUG_TEST(robot_console_relay, drains_large_stdout_and_stderr_to_log) {
#if defined(_WIN32)
    const std::string py = FindPython();
    if (py.empty()) return;

    const fs::path log_path = TempTestDir() / "large_drain.log";
    std::error_code ec;
    fs::remove(log_path, ec);

    // stdout 约 120KB + stderr 约 40KB，远超匿名管道 4KB 缓冲；若排空线程
    // 未常驻或提前退出，子进程会写满管道挂死，本用例将无法在 30s 内结束。
    const std::string script =
        "import sys\n"
        "for i in range(300):\n"
        "    sys.stdout.write('STDOUT_MARK_%03d_' % i + 'A' * 380 + '\\n')\n"
        "sys.stdout.flush()\n"
        "for i in range(100):\n"
        "    sys.stderr.write('STDERR_MARK_%03d_' % i + 'B' * 380 + '\\n')\n"
        "sys.stderr.flush()\n"
        "sys.exit(7)\n";
    const std::wstring py_w = robot_control::relay_utf8_to_wide(py);
    const std::wstring script_w = robot_control::relay_utf8_to_wide(script);
    const std::wstring cmdline = L"\"" + py_w + L"\" -u -c \"" + script_w + L"\"";

    robot_control::ConsoleRelayConfig cfg;
    cfg.pkg_name = "large_drain";
    cfg.app = py_w;
    cfg.cmdline = cmdline;
    cfg.cwd = TempTestDir().wstring();
    cfg.log_path = log_path.wstring();
    cfg.ready_ms = 0;
    cfg.python_utf8 = true;

    const int rc = robot_control::run_console_relay(
        robot_control::encode_console_relay_config(cfg));
    DEBUG_EXPECT_EQ(rc, 7);

    std::ifstream ifs(log_path, std::ios::binary);
    DEBUG_EXPECT_TRUE(ifs.is_open());
    std::ostringstream oss;
    oss << ifs.rdbuf();
    const std::string text = oss.str();
    DEBUG_EXPECT_TRUE(text.size() > 150000);
    DEBUG_EXPECT_TRUE(text.find("STDOUT_MARK_000_") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("STDOUT_MARK_299_") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("STDERR_MARK_000_") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("STDERR_MARK_099_") != std::string::npos);
    fs::remove(log_path, ec);
#endif
}

DEBUG_TEST(robot_console_relay, job_object_reaps_relay_and_entry) {
#if defined(_WIN32)
    const std::string py = FindPython();
    if (py.empty()) return;

    const fs::path log_path = TempTestDir() / "job_reap.log";
    std::error_code ec;
    fs::remove(log_path, ec);

    // job 主句柄不设可继承，避免 entry 继承后阻塞 KILL_ON_JOB_CLOSE
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    DEBUG_EXPECT_TRUE(job != nullptr);
    if (job == nullptr) return;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    DEBUG_EXPECT_TRUE(SetInformationJobObject(
        job, JobObjectExtendedLimitInformation, &info, sizeof(info)) != 0);

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE ctrl_read = nullptr;
    HANDLE ctrl_write = nullptr;
    DEBUG_EXPECT_TRUE(CreatePipe(&ctrl_read, &ctrl_write, &sa, 0) != 0);
    SetHandleInformation(ctrl_read, HANDLE_FLAG_INHERIT, 0);

    const std::wstring py_w = robot_control::relay_utf8_to_wide(py);
    const std::wstring script_w = robot_control::relay_utf8_to_wide(
        "import sys, time; print('CONSOLE_RELAY_ALIVE', flush=True); time.sleep(300)");
    robot_control::ConsoleRelayConfig cfg;
    cfg.pkg_name = "job_reap";
    cfg.app = py_w;
    cfg.cmdline = L"\"" + py_w + L"\" -u -c \"" + script_w + L"\"";
    cfg.cwd = TempTestDir().wstring();
    cfg.log_path = log_path.wstring();
    cfg.ready_ms = 800;
    // 同进程内调用 run_console_relay 时，中继会关闭传入的 job 与 ctrl_write
    // 句柄；因此给中继一份独立复制的 job 句柄，测试保留原始 job 句柄用于
    // 最后触发 KILL_ON_JOB_CLOSE。
    HANDLE relay_job = nullptr;
    DEBUG_EXPECT_TRUE(DuplicateHandle(GetCurrentProcess(), job, GetCurrentProcess(),
                                      &relay_job, 0, FALSE, DUPLICATE_SAME_ACCESS) != 0);
    cfg.job_handle = reinterpret_cast<uintptr_t>(relay_job);
    cfg.ctrl_write = reinterpret_cast<uintptr_t>(ctrl_write);
    cfg.python_utf8 = true;
    const std::string encoded = robot_control::encode_console_relay_config(cfg);

    std::atomic<int> relay_rc{-1};
    std::thread relay_thread([&] { relay_rc.store(robot_control::run_console_relay(encoded)); });

    std::string line;
    const bool got = robot_control::relay_read_ctrl_line(ctrl_read, line, 12000);
    CloseHandle(ctrl_read);
    DEBUG_EXPECT_TRUE(got);
    DEBUG_EXPECT_TRUE(line.find("[READY ") == 0);
    DWORD entry_pid = 0;
    if (line.find("[READY ") == 0) {
        entry_pid = static_cast<DWORD>(std::stoul(line.substr(7)));
    }
    DEBUG_EXPECT_TRUE(entry_pid != 0);
    HANDLE h_entry = entry_pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,
                                             FALSE, entry_pid) : nullptr;
    DEBUG_EXPECT_TRUE(h_entry != nullptr);
    if (h_entry != nullptr) CloseHandle(h_entry);

    // KILL_ON_JOB_CLOSE：关闭 job 即同时收割中继与 entry
    CloseHandle(job);
    bool entry_gone = false;
    for (int i = 0; i < 100; ++i) {
        HANDLE h = entry_pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,
                                           FALSE, entry_pid) : nullptr;
        if (h == nullptr) { entry_gone = true; break; }
        DWORD code = 0;
        const bool ok = GetExitCodeProcess(h, &code) != 0;
        CloseHandle(h);
        if (ok && code != STILL_ACTIVE) { entry_gone = true; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    DEBUG_EXPECT_TRUE(entry_gone);
    relay_thread.join();
    DEBUG_EXPECT_TRUE(relay_rc.load() != -1);

    std::ifstream ifs(log_path, std::ios::binary);
    DEBUG_EXPECT_TRUE(ifs.is_open());
    std::string text((std::istreambuf_iterator<char>(ifs)),
                     std::istreambuf_iterator<char>());
    DEBUG_EXPECT_TRUE(text.find("CONSOLE_RELAY_ALIVE") != std::string::npos);
    fs::remove(log_path, ec);
#endif
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
