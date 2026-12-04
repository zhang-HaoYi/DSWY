#include "communication/process_pipe.hpp"
#include "message/print.hpp"

#if defined(_WIN32) || defined(_WIN64)
#include <Windows.h>
#include <vector>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <cstdlib>

namespace comm {

namespace {

/// 数据事件追踪开关（默认关闭，进程内只读一次）。
///
/// 读循环每收到一批 stdout/stderr 数据就会醒一次；对 screenrecord 这类持续输出，
/// 频率可达数万次/秒（200s 实测 5,227,840 行 / 501.5 MiB，占全部日志 99.995%），
/// 足以冲爆 message 队列并占满磁盘。故逐事件 DBG 改为：
///   1) 默认关闭——关闭时不构造字符串、不打点；
///   2) 排障时置环境变量 MYLIB_PIPE_TRACE=1（"0"/空 = 关闭）打开；
///   3) 打开后仍按同类事件 ≥1s 时间窗限流，被省略的次数附在下一行「省略=N 次」。
/// WAIT_TIMEOUT 的 5s 限流、管道断开/错误日志不受本开关影响，保持原样。
bool pipe_trace_enabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("MYLIB_PIPE_TRACE");
        if (value == nullptr || value[0] == '\0') return false;
        return !(value[0] == '0' && value[1] == '\0');
    }();
    return enabled;
}

/// 单类事件的 ≥1s 时间窗限流器；被省略次数累积到下一次允许输出时取走。
class pipe_trace_gate {
public:
    bool allow() {
        const auto now = std::chrono::steady_clock::now();
        if (now - last_ < std::chrono::seconds(1)) {
            ++suppressed_;
            return false;
        }
        last_ = now;
        return true;
    }
    unsigned long long take_suppressed() {
        const unsigned long long n = suppressed_;
        suppressed_ = 0;
        return n;
    }

private:
    std::chrono::steady_clock::time_point last_{};
    unsigned long long suppressed_ = 0;
};

}  // namespace

// UTF-8 转 UTF-16
inline std::wstring utf8_to_wide(const std::string& str) {
    if (str.empty()) return L"";
    int size = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, nullptr, 0);
    if (size <= 0) return L"";
    std::wstring result(size - 1, 0);
    MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, &result[0], size);
    return result;
}

// UTF-16 转 UTF-8
inline std::string wide_to_utf8(const std::wstring& wstr) {
    if (wstr.empty()) return "";
    int size = WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (size <= 0) return "";
    std::string result(size - 1, 0);
    WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), -1, &result[0], size, nullptr, nullptr);
    return result;
}

struct ProcessPipe::Impl {
    std::string executable_path;
    std::vector<std::string> args;
    std::string working_dir;
    size_t read_buffer_size = 10240;
    size_t max_buffer_size = 1024 * 1024 * 10;
    size_t max_read_size = 20 * 1024 * 1024;

    std::atomic<bool> is_running{false};
    std::atomic<unsigned long> exit_code{0};  // 存储退出码，防止句柄关闭后丢失

    HANDLE process_handle = nullptr;
    HANDLE thread_handle = nullptr;

    HANDLE hChildStd_IN_Rd = nullptr;
    HANDLE hChildStd_IN_Wr = nullptr;
    HANDLE hChildStd_OUT_Rd = nullptr;
    HANDLE hChildStd_OUT_Wr = nullptr;
    HANDLE hChildStd_ERR_Rd = nullptr;
    HANDLE hChildStd_ERR_Wr = nullptr;

    std::thread read_thread;

    std::string output_buffer;
    std::string error_buffer;

    std::mutex mutex;
    std::mutex output_mutex;
    std::mutex error_mutex;
    std::condition_variable output_condition;
    std::condition_variable error_condition;

    OutputCallback output_callback;
    ErrorCallback error_callback;
    ExitCallback exit_callback;

    bool detached = false;  // 是否已脱离（脱离后 stop() 不再杀进程）
};

ProcessPipe::ProcessPipe() : impl_(std::make_unique<Impl>()) {}

ProcessPipe::ProcessPipe(const std::string& executable_path,
                         const std::vector<std::string>& args,
                         const std::string& working_dir)
    : impl_(std::make_unique<Impl>()) {
    init(executable_path, args, working_dir);
}

ProcessPipe::~ProcessPipe() {
    stop();
}

ProcessPipe::ProcessPipe(ProcessPipe&& other) noexcept
    : impl_(std::move(other.impl_)) {}

ProcessPipe& ProcessPipe::operator=(ProcessPipe&& other) noexcept {
    if (this != &other) {
        stop();
        impl_ = std::move(other.impl_);
    }
    return *this;
}

void ProcessPipe::init(const std::string& executable_path,
                       const std::vector<std::string>& args,
                       const std::string& working_dir) {
    impl_->executable_path = executable_path;
    impl_->args = args;
    impl_->working_dir = working_dir;
    impl_->is_running = false;
    impl_->process_handle = nullptr;
    impl_->thread_handle = nullptr;
    impl_->hChildStd_IN_Rd = nullptr;
    impl_->hChildStd_IN_Wr = nullptr;
    impl_->hChildStd_OUT_Rd = nullptr;
    impl_->hChildStd_OUT_Wr = nullptr;
    impl_->hChildStd_ERR_Rd = nullptr;
    impl_->hChildStd_ERR_Wr = nullptr;
    impl_->read_buffer_size = impl_->max_buffer_size + 32;
    print(MES::_inf, "<ProcessPipe> 创建管道通信对象，程序路径: " + executable_path);
}

comm_result<void> ProcessPipe::start() {
    std::lock_guard<std::mutex> lock(impl_->mutex);

    if (impl_->is_running) {
        print(MES::_err, "<ProcessPipe> 进程已在运行中");
        return comm_result<void>::failure(communication_error::process_start_failed, "进程已在运行中");
    }

    print(MES::_inf, "<ProcessPipe> 正在启动进程...");

    SECURITY_ATTRIBUTES sa_attr;
    sa_attr.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa_attr.bInheritHandle = TRUE;
    sa_attr.lpSecurityDescriptor = nullptr;

    if (!CreatePipe(&impl_->hChildStd_IN_Rd, &impl_->hChildStd_IN_Wr, &sa_attr, 0)) {
        print(MES::_err, "<ProcessPipe> 创建标准输入管道失败");
        return comm_result<void>::failure(communication_error::process_start_failed,
            "创建标准输入管道失败，错误码: " + std::to_string(GetLastError()));
    }

    if (!CreatePipe(&impl_->hChildStd_OUT_Rd, &impl_->hChildStd_OUT_Wr, &sa_attr, 0)) {
        print(MES::_err, "<ProcessPipe> 创建标准输出管道失败");
        return comm_result<void>::failure(communication_error::process_start_failed,
            "创建标准输出管道失败，错误码: " + std::to_string(GetLastError()));
    }

    if (!CreatePipe(&impl_->hChildStd_ERR_Rd, &impl_->hChildStd_ERR_Wr, &sa_attr, 0)) {
        print(MES::_err, "<ProcessPipe> 创建标准错误管道失败");
        return comm_result<void>::failure(communication_error::process_start_failed,
            "创建标准错误管道失败，错误码: " + std::to_string(GetLastError()));
    }

    if (!SetHandleInformation(impl_->hChildStd_IN_Wr, HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(impl_->hChildStd_OUT_Rd, HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(impl_->hChildStd_ERR_Rd, HANDLE_FLAG_INHERIT, 0)) {
        print(MES::_err, "<ProcessPipe> 设置句柄继承属性失败");
        return comm_result<void>::failure(communication_error::process_start_failed,
            "设置句柄继承属性失败，错误码: " + std::to_string(GetLastError()));
    }

    // 构建命令行，正确处理引号转义
    // Windows 命令行规则：
    // - 参数用双引号包围
    // - 参数中的双引号用 \" 转义
    // - 反斜杠在引号前需要加倍
    // 注：不使用短路径或 \\?\ 前缀，系统不支持
    
    auto escape_arg = [](const std::string& arg) -> std::string {
        std::string result;
        result.reserve(arg.size() * 2);
        
        for (size_t i = 0; i < arg.size(); ++i) {
            char c = arg[i];
            if (c == '"') {
                result += "\\\"";
            } else if (c == '\\') {
                size_t j = i + 1;
                while (j < arg.size() && arg[j] == '\\') ++j;
                if (j < arg.size() && arg[j] == '"') {
                    result += "\\\\";
                } else {
                    result += '\\';
                }
            } else {
                result += c;
            }
        }
        return result;
    };
    
    // 直接使用原始路径，不做短路径转换
    std::string command_line = "\"" + escape_arg(impl_->executable_path) + "\"";
    for (const auto& arg : impl_->args) {
        command_line += " \"" + escape_arg(arg) + "\"";
    }

    print(MES::_log, "<ProcessPipe> 命令行: " + command_line);

    // 转换为宽字符
    std::wstring wcommand_line = utf8_to_wide(command_line);
    std::wstring wworking_dir = utf8_to_wide(impl_->working_dir);

    // 句柄继承白名单（PROC_THREAD_ATTRIBUTE_HANDLE_LIST）：只允许子进程继承
    // 本对象标准 IO 管道的三个子进程侧端，不继承父进程自身的其他可继承句柄
    // （控制台、上游捕获 stdout/stderr 的管道写端等）。否则常驻型子进程（如
    // detach 后台服务）会长期持有父进程输出管道的写端，父进程退出后该管道
    // 无 EOF，上游（shell/启动器）等待输出结束将无限期挂起。
    HANDLE inherit_handles[3] = {
        impl_->hChildStd_IN_Rd,
        impl_->hChildStd_OUT_Wr,
        impl_->hChildStd_ERR_Wr,
    };

    // 先以空指针调用取得所需属性列表大小（文档规定的两段式用法）
    SIZE_T attribute_size = 0;
    (void)InitializeProcThreadAttributeList(nullptr, 1, 0, &attribute_size);
    std::vector<char> attribute_buffer(attribute_size);
    LPPROC_THREAD_ATTRIBUTE_LIST attribute_list =
        reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attribute_buffer.data());
    if (!InitializeProcThreadAttributeList(attribute_list, 1, 0, &attribute_size)) {
        print(MES::_err, "<ProcessPipe> 初始化进程属性列表失败，错误码: " + std::to_string(GetLastError()));
        return comm_result<void>::failure(communication_error::process_start_failed,
            "初始化进程属性列表失败，错误码: " + std::to_string(GetLastError()));
    }
    if (!UpdateProcThreadAttribute(attribute_list, 0,
        PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
        inherit_handles, sizeof(inherit_handles), nullptr, nullptr)) {
        DeleteProcThreadAttributeList(attribute_list);
        print(MES::_err, "<ProcessPipe> 设置句柄继承白名单失败，错误码: " + std::to_string(GetLastError()));
        return comm_result<void>::failure(communication_error::process_start_failed,
            "设置句柄继承白名单失败，错误码: " + std::to_string(GetLastError()));
    }

    STARTUPINFOEXW siex;
    ZeroMemory(&siex, sizeof(siex));
    siex.StartupInfo.cb = sizeof(siex);
    siex.StartupInfo.hStdError = impl_->hChildStd_ERR_Wr;
    siex.StartupInfo.hStdOutput = impl_->hChildStd_OUT_Wr;
    siex.StartupInfo.hStdInput = impl_->hChildStd_IN_Rd;
    siex.StartupInfo.dwFlags |= STARTF_USESTDHANDLES;

    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));

    const wchar_t* working_dir_ptr = impl_->working_dir.empty() ? nullptr : wworking_dir.c_str();

    if (!CreateProcessW(
        nullptr,
        const_cast<wchar_t*>(wcommand_line.c_str()),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
        nullptr,
        working_dir_ptr,
        &siex.StartupInfo,
        &pi)) {

        DeleteProcThreadAttributeList(attribute_list);
        unsigned long error = GetLastError();
        print(MES::_err, "<ProcessPipe> 创建进程失败，错误代码: " + std::to_string(error));
        return comm_result<void>::failure(communication_error::process_start_failed,
            "创建进程失败，错误代码: " + std::to_string(error));
    }

    DeleteProcThreadAttributeList(attribute_list);

    impl_->process_handle = pi.hProcess;
    impl_->thread_handle = pi.hThread;

    CloseHandle(pi.hThread);

    CloseHandle(impl_->hChildStd_IN_Rd);
    CloseHandle(impl_->hChildStd_OUT_Wr);
    CloseHandle(impl_->hChildStd_ERR_Wr);
    impl_->hChildStd_IN_Rd = nullptr;
    impl_->hChildStd_OUT_Wr = nullptr;
    impl_->hChildStd_ERR_Wr = nullptr;

    impl_->is_running = true;
    impl_->read_thread = std::thread([this]() {
        print(MES::_log, "<ProcessPipe> 读线程已启动, OUT_Rd=" + std::to_string(reinterpret_cast<uintptr_t>(impl_->hChildStd_OUT_Rd))
            + " ERR_Rd=" + std::to_string(reinterpret_cast<uintptr_t>(impl_->hChildStd_ERR_Rd)));
        HANDLE handles[2] = { impl_->hChildStd_OUT_Rd, impl_->hChildStd_ERR_Rd };
        std::vector<char> buffer(impl_->read_buffer_size);

        // 刷新管道剩余数据的 lambda
        auto flush_pipes = [&]() {
            for (int i = 0; i < 2; ++i) {
                HANDLE hPipe = (i == 0) ? impl_->hChildStd_OUT_Rd : impl_->hChildStd_ERR_Rd;
                DWORD bytes_avail = 0;
                while (PeekNamedPipe(hPipe, nullptr, 0, nullptr, &bytes_avail, nullptr) && bytes_avail > 0) {
                    if (bytes_avail > impl_->max_read_size) {
                        bytes_avail = static_cast<DWORD>(impl_->max_read_size);
                    }
                    if (buffer.size() < bytes_avail) {
                        buffer.resize(bytes_avail);
                    }
                    DWORD bytes_read = 0;
                    if (ReadFile(hPipe, buffer.data(), bytes_avail, &bytes_read, nullptr) && bytes_read > 0) {
                        std::string data(buffer.data(), bytes_read);
                        if (i == 0) {
                            std::lock_guard<std::mutex> lock(impl_->output_mutex);
                            impl_->output_buffer += data;
                            impl_->output_condition.notify_one();
                            if (impl_->output_callback) {
                                impl_->output_callback(data);
                            }
                        } else {
                            std::lock_guard<std::mutex> lock(impl_->error_mutex);
                            impl_->error_buffer += data;
                            impl_->error_condition.notify_one();
                            if (impl_->error_callback) {
                                impl_->error_callback(data);
                            }
                        }
                    } else {
                        break;
                    }
                }
            }
        };

        // 辅助函数：检查进程是否已退出
        auto check_process_exited = [&]() -> bool {
            if (!impl_->process_handle) return true;
            return WaitForSingleObject(impl_->process_handle, 0) == WAIT_OBJECT_0;
        };

        // 辅助函数：处理管道数据读取
        auto read_pipe_data = [&](HANDLE hPipe, bool is_stdout) -> bool {
            DWORD bytes_avail = 0;
            // PeekNamedPipe 失败意味着管道已断开（进程退出关闭了管道）
            if (!PeekNamedPipe(hPipe, nullptr, 0, nullptr, &bytes_avail, nullptr)) {
                DWORD err = GetLastError();
                print(MES::_log, "<ProcessPipe> [DBG] PeekNamedPipe 失败, is_stdout=" + std::to_string(is_stdout) + " 错误码=" + std::to_string(err));
                return false;  // 管道已断开
            }
            if (bytes_avail == 0) {
                // 无数据 ≠ EOF：写端仍可存活（train 持续 print 时短暂读空完全正常）。
                // 真正的断开以 PeekNamedPipe 返回 FALSE（写端全部关闭）为准，由上方
                // if 分支捕获。若在这里 CloseHandle 并丢弃 stdout 读句柄，子进程后续
                // 所有输出都会堆积在管道 FIFO 无人读取——前端实时日志空白、进度解析
                // 不出、后端空等退出标识。故保持句柄，返回 true 让 WFMO 等下批数据。
                return true;
            }
            
            if (bytes_avail > impl_->max_read_size) {
                bytes_avail = static_cast<DWORD>(impl_->max_read_size);
            }
            if (buffer.size() < bytes_avail) {
                buffer.resize(bytes_avail);
            }
            DWORD bytes_read = 0;
            if (ReadFile(hPipe, buffer.data(), bytes_avail, &bytes_read, nullptr) && bytes_read > 0) {
                std::string data(buffer.data(), bytes_read);
                if (is_stdout) {
                    std::lock_guard<std::mutex> lock(impl_->output_mutex);
                    if (impl_->output_buffer.size() + data.size() > impl_->max_buffer_size) {
                        impl_->output_buffer.clear();
                    }
                    impl_->output_buffer += data;
                    impl_->output_condition.notify_one();
                    if (impl_->output_callback) {
                        impl_->output_callback(data);
                    }
                } else {
                    std::lock_guard<std::mutex> lock(impl_->error_mutex);
                    if (impl_->error_buffer.size() + data.size() > impl_->max_buffer_size) {
                        impl_->error_buffer.clear();
                    }
                    impl_->error_buffer += data;
                    impl_->error_condition.notify_one();
                    if (impl_->error_callback) {
                        impl_->error_callback(data);
                    }
                }
            }
            return true;
        };

        bool process_exited = false;
        int loop_count = 0;

        // 数据事件逐次 DBG：默认关闭（MYLIB_PIPE_TRACE=1 打开），打开后同类事件
        // ≥1s 一条。只影响日志，读/回调/缓冲语义与错误路径不变。
        const bool trace_data_events = pipe_trace_enabled();
        pipe_trace_gate stdout_trace_gate;
        pipe_trace_gate stderr_trace_gate;
        auto log_data_event = [&](bool is_stdout, int loop) {
            if (!trace_data_events) return;
            pipe_trace_gate& gate = is_stdout ? stdout_trace_gate : stderr_trace_gate;
            if (!gate.allow()) return;
            std::string line = is_stdout
                ? "<ProcessPipe> [DBG] WFMO=WAIT_OBJECT_0 (stdout), 循环=" + std::to_string(loop)
                : "<ProcessPipe> [DBG] WFMO=WAIT_OBJECT_0+1 (stderr), 循环=" + std::to_string(loop);
            const unsigned long long omitted = gate.take_suppressed();
            if (omitted > 0) {
                line += ", 省略=" + std::to_string(omitted) + " 次";
            }
            print(MES::_log, line);
        };

        while (impl_->is_running && !process_exited) {
            unsigned long result = WaitForMultipleObjects(2, handles, FALSE, 100);
            ++loop_count;

            if (result == WAIT_OBJECT_0) {
                // stdout 有数据或管道断开
                log_data_event(true, loop_count);
                if (!read_pipe_data(impl_->hChildStd_OUT_Rd, true)) {
                    // PeekNamedPipe 失败，管道已断开，检查进程
                    print(MES::_log, "<ProcessPipe> [DBG] stdout 管道断开，检查进程退出");
                    if (check_process_exited()) {
                        process_exited = true;
                        break;
                    }
                }
            } else if (result == WAIT_OBJECT_0 + 1) {
                // stderr 有数据或管道断开
                log_data_event(false, loop_count);
                if (!read_pipe_data(impl_->hChildStd_ERR_Rd, false)) {
                    print(MES::_log, "<ProcessPipe> [DBG] stderr 管道断开，检查进程退出");
                    if (check_process_exited()) {
                        process_exited = true;
                        break;
                    }
                }
            } else if (result == WAIT_TIMEOUT) {
                // 超时：检查进程是否已退出
                if (loop_count % 50 == 0) {  // 约每5秒打印一次
                    print(MES::_log, "<ProcessPipe> [DBG] WFMO=WAIT_TIMEOUT x" + std::to_string(loop_count));
                }
                if (check_process_exited()) {
                    process_exited = true;
                    break;
                }
            } else {
                print(MES::_err, "<ProcessPipe> [DBG] WFMO=错误代码: " + std::to_string(result) + ", GetLastError=" + std::to_string(GetLastError()));
                break;
            }

            // 每次循环后检查进程状态
            if (check_process_exited()) {
                process_exited = true;
                break;
            }
        }
        
        if (process_exited) {
            print(MES::_log, "<ProcessPipe> [DBG] 读线程检测到进程退出，flush 剩余数据");
            flush_pipes();
            print(MES::_log, "<ProcessPipe> [DBG] 读线程设置 is_running=false (退出前)");
            impl_->is_running = false;
        } else {
            print(MES::_log, "<ProcessPipe> [DBG] 读线程意外退出，process_exited=false, is_running=" + std::to_string(impl_->is_running.load()));
            if (impl_->is_running) {
                print(MES::_log, "<ProcessPipe> [DBG] 读线程强制设置 is_running=false");
                flush_pipes();
                impl_->is_running = false;
            }
        }

        if (impl_->process_handle) {
            unsigned long code = 0;
            GetExitCodeProcess(impl_->process_handle, &code);
            impl_->exit_code.store(code);
            if (impl_->exit_callback) {
                impl_->exit_callback(code);
            }
        }
    });

    print(MES::_inf, "<ProcessPipe> 进程启动成功，PID: " + std::to_string(GetProcessId(impl_->process_handle)));
    return comm_result<void>::success();
}

void ProcessPipe::stop() {
    std::lock_guard<std::mutex> lock(impl_->mutex);

    // detached 优先：跳过进程终止但清理资源
    if (impl_->detached) {
        print(MES::_inf, "<ProcessPipe> 进程已脱离，stop() 跳过");
        impl_->is_running = false;
        if (impl_->read_thread.joinable()) {
            impl_->read_thread.join();
        }
        auto close_handle = [](HANDLE& h) {
            if (h && h != INVALID_HANDLE_VALUE) {
                CloseHandle(h);
                h = nullptr;
            }
        };
        close_handle(impl_->hChildStd_IN_Wr);
        close_handle(impl_->hChildStd_IN_Rd);
        close_handle(impl_->hChildStd_OUT_Rd);
        close_handle(impl_->hChildStd_ERR_Rd);
        close_handle(impl_->hChildStd_ERR_Wr);
        if (impl_->process_handle) {
            CloseHandle(impl_->process_handle);
            impl_->process_handle = nullptr;
        }
        return;
    }

    if (!impl_->is_running) {
        // 即使进程已停止，也要确保线程被join
        if (impl_->read_thread.joinable()) {
            impl_->read_thread.join();
        }
        return;
    }

    print(MES::_inf, "<ProcessPipe> 正在停止进程...");

    impl_->is_running = false;

    if (impl_->hChildStd_IN_Wr) {
        CloseHandle(impl_->hChildStd_IN_Wr);
        impl_->hChildStd_IN_Wr = nullptr;
    }

    if (impl_->read_thread.joinable()) {
        impl_->read_thread.join();
    }

    if (impl_->process_handle) {
        if (WaitForSingleObject(impl_->process_handle, 1000) == WAIT_TIMEOUT) {
            print(MES::_war, "<ProcessPipe> 进程未正常退出，强制终止");
            TerminateProcess(impl_->process_handle, 0);
        }
        CloseHandle(impl_->process_handle);
        impl_->process_handle = nullptr;
    }

    auto close_handle = [](HANDLE& h) {
        if (h && h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
            h = nullptr;
        }
    };

    close_handle(impl_->hChildStd_IN_Rd);
    close_handle(impl_->hChildStd_IN_Wr);
    close_handle(impl_->hChildStd_OUT_Rd);
    close_handle(impl_->hChildStd_OUT_Wr);
    close_handle(impl_->hChildStd_ERR_Rd);
    close_handle(impl_->hChildStd_ERR_Wr);

    print(MES::_inf, "<ProcessPipe> 进程已停止");
}

void ProcessPipe::detach() {
    std::thread read_thread;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);

        if (!impl_->is_running) {
            return;
        }

        print(MES::_inf, "<ProcessPipe> 正在脱离进程...");

        impl_->detached = true;
        impl_->is_running = false;

        // 关闭管道写端（不再需要写入）
        if (impl_->hChildStd_IN_Wr) {
            CloseHandle(impl_->hChildStd_IN_Wr);
            impl_->hChildStd_IN_Wr = nullptr;
        }

        // 转移线程所有权，避免在持有锁时 join 导致死锁
        if (impl_->read_thread.joinable()) {
            read_thread = std::move(impl_->read_thread);
        }
    }

    // 等待读线程退出（管道关闭后读线程会自然结束）
    if (read_thread.joinable()) {
        read_thread.join();
    }

    {
        std::lock_guard<std::mutex> lock(impl_->mutex);

        // 关闭读端管道句柄
        auto close_handle = [](HANDLE& h) {
            if (h && h != INVALID_HANDLE_VALUE) {
                CloseHandle(h);
                h = nullptr;
            }
        };

        close_handle(impl_->hChildStd_IN_Rd);
        close_handle(impl_->hChildStd_OUT_Rd);
        close_handle(impl_->hChildStd_ERR_Rd);
        close_handle(impl_->hChildStd_ERR_Wr);

        // 释放进程句柄（不杀进程）
        if (impl_->process_handle) {
            CloseHandle(impl_->process_handle);
            impl_->process_handle = nullptr;
        }
    }

    print(MES::_inf, "<ProcessPipe> 进程已脱离，进程将继续在后台运行");
}

bool ProcessPipe::is_process_alive() const {
    if (impl_->process_handle == INVALID_HANDLE_VALUE || impl_->process_handle == nullptr) {
        return false;
    }
    unsigned long code = 0;
    if (GetExitCodeProcess(impl_->process_handle, &code)) {
        return code == STILL_ACTIVE;
    }
    return false;
}

unsigned long ProcessPipe::get_exit_code() const {
    // 优先从存储的退出码读取（句柄可能已被 close）
    unsigned long stored = impl_->exit_code.load();
    if (stored != 0 || impl_->process_handle == nullptr) {
        return stored;
    }
    if (!impl_->process_handle) return 0;
    unsigned long code = 0;
    if (!GetExitCodeProcess(impl_->process_handle, &code)) {
        return 0;
    }
    return code;
}

void ProcessPipe::set_max_buffer_size(size_t max_bytes) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->max_buffer_size = max_bytes;
}

int ProcessPipe::write(const std::string& data) {
    return write(data.c_str(), data.size());
}

int ProcessPipe::write(const char* buffer, size_t size) {
    std::lock_guard<std::mutex> lock(impl_->mutex);

    if (!impl_->is_running || !impl_->hChildStd_IN_Wr) {
        print(MES::_err, "<ProcessPipe> 无法写入，进程未运行或管道未就绪");
        return -1;
    }

    unsigned long bytes_written = 0;
    if (!WriteFile(impl_->hChildStd_IN_Wr, buffer, static_cast<unsigned long>(size), &bytes_written, nullptr)) {
        unsigned long error = GetLastError();
        print(MES::_err, "<ProcessPipe> 写入失败，错误代码: " + std::to_string(error));
        return -1;
    }

    print(MES::_log, "<ProcessPipe> 写入 " + std::to_string(bytes_written) + " 字节数据");
    return static_cast<int>(bytes_written);
}

std::string ProcessPipe::read_output(int timeout_ms) {
    std::unique_lock<std::mutex> lock(impl_->output_mutex);

    if (timeout_ms > 0) {
        if (!impl_->output_condition.wait_for(lock, std::chrono::milliseconds(timeout_ms),
            [this]() { return !impl_->output_buffer.empty(); })) {
            return "";
        }
    } else if (impl_->output_buffer.empty()) {
        return "";
    }

    std::string result = impl_->output_buffer;
    impl_->output_buffer.clear();
    return result;
}

std::string ProcessPipe::read_error(int timeout_ms) {
    std::unique_lock<std::mutex> lock(impl_->error_mutex);

    if (timeout_ms > 0) {
        if (!impl_->error_condition.wait_for(lock, std::chrono::milliseconds(timeout_ms),
            [this]() { return !impl_->error_buffer.empty(); })) {
            return "";
        }
    } else if (impl_->error_buffer.empty()) {
        return "";
    }

    std::string result = impl_->error_buffer;
    impl_->error_buffer.clear();
    return result;
}

bool ProcessPipe::is_running() const {
    return impl_->is_running;
}

void ProcessPipe::set_output_callback(OutputCallback callback) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->output_callback = std::move(callback);
}

void ProcessPipe::set_error_callback(ErrorCallback callback) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->error_callback = std::move(callback);
}

void ProcessPipe::set_exit_callback(ExitCallback callback) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->exit_callback = std::move(callback);
}

void ProcessPipe::set_read_buffer_size(size_t size) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->read_buffer_size = size;
}

void* ProcessPipe::get_process_handle() const {
    return impl_->process_handle;
}

}

#else

#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <errno.h>
#include <cstring>
#include <cstdint>
#include <vector>
#include <string>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <chrono>
#include <functional>
#include <algorithm>

namespace comm {

/// 安全关闭文件描述符
static void close_fd(int& fd) {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

struct ProcessPipe::Impl {
    std::string executable_path;
    std::vector<std::string> args;
    std::string working_dir;
    size_t read_buffer_size = 10240;
    size_t max_buffer_size = 1024 * 1024 * 10;
    size_t max_read_size = 20 * 1024 * 1024;

    std::atomic<bool> is_running{false};
    std::atomic<unsigned long> exit_code{0};

    pid_t child_pid = -1;

    int stdin_write_fd = -1;   ///< 父进程写入子进程 stdin
    int stdout_read_fd = -1;   ///< 父进程读取子进程 stdout
    int stderr_read_fd = -1;   ///< 父进程读取子进程 stderr

    std::thread read_thread;

    std::string output_buffer;
    std::string error_buffer;

    std::mutex mutex;
    std::mutex output_mutex;
    std::mutex error_mutex;
    std::condition_variable output_condition;
    std::condition_variable error_condition;

    OutputCallback output_callback;
    ErrorCallback error_callback;
    ExitCallback exit_callback;

    std::atomic<bool> detached{false};
};

ProcessPipe::ProcessPipe() : impl_(std::make_unique<Impl>()) {}
ProcessPipe::ProcessPipe(const std::string& executable_path,
                         const std::vector<std::string>& args,
                         const std::string& working_dir)
    : impl_(std::make_unique<Impl>()) {
    init(executable_path, args, working_dir);
}
ProcessPipe::~ProcessPipe() {
    stop();
}

ProcessPipe::ProcessPipe(ProcessPipe&& other) noexcept
    : impl_(std::move(other.impl_)) {}

ProcessPipe& ProcessPipe::operator=(ProcessPipe&& other) noexcept {
    if (this != &other) {
        stop();
        impl_ = std::move(other.impl_);
    }
    return *this;
}

void ProcessPipe::init(const std::string& executable_path,
                       const std::vector<std::string>& args,
                       const std::string& working_dir) {
    stop();
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->executable_path = executable_path;
    impl_->args = args;
    impl_->working_dir = working_dir;
    impl_->is_running = false;
    impl_->exit_code.store(0);
    impl_->child_pid = -1;
    close_fd(impl_->stdin_write_fd);
    close_fd(impl_->stdout_read_fd);
    close_fd(impl_->stderr_read_fd);
    impl_->detached = false;
    impl_->read_buffer_size = impl_->max_buffer_size + 32;
    print(MES::_inf, "<ProcessPipe> 创建管道通信对象，程序路径: " + executable_path);
}

comm_result<void> ProcessPipe::start() {
    std::lock_guard<std::mutex> lock(impl_->mutex);

    if (impl_->is_running) {
        print(MES::_err, "<ProcessPipe> 进程已在运行中");
        return comm_result<void>::failure(communication_error::process_start_failed, "进程已在运行中");
    }

    print(MES::_inf, "<ProcessPipe> 正在启动进程...");

    if (impl_->executable_path.empty()) {
        return comm_result<void>::failure(communication_error::executable_not_found, "可执行文件路径为空");
    }

    // 创建三个管道用于标准 IO 重定向
    int stdin_pipe[2] = {-1, -1};
    int stdout_pipe[2] = {-1, -1};
    int stderr_pipe[2] = {-1, -1};

    if (pipe(stdin_pipe) != 0) {
        return comm_result<void>::failure(communication_error::process_start_failed,
            "创建 stdin 管道失败: " + std::string(std::strerror(errno)));
    }
    if (pipe(stdout_pipe) != 0) {
        close_fd(stdin_pipe[0]);
        close_fd(stdin_pipe[1]);
        return comm_result<void>::failure(communication_error::process_start_failed,
            "创建 stdout 管道失败: " + std::string(std::strerror(errno)));
    }
    if (pipe(stderr_pipe) != 0) {
        close_fd(stdin_pipe[0]);
        close_fd(stdin_pipe[1]);
        close_fd(stdout_pipe[0]);
        close_fd(stdout_pipe[1]);
        return comm_result<void>::failure(communication_error::process_start_failed,
            "创建 stderr 管道失败: " + std::string(std::strerror(errno)));
    }

    // 设置 close-on-exec，避免父进程 fd 泄漏到子进程
    auto set_cloexec = [](int fd) {
        int flags = fcntl(fd, F_GETFD, 0);
        if (flags >= 0) {
            fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
        }
    };
    set_cloexec(stdin_pipe[0]);
    set_cloexec(stdin_pipe[1]);
    set_cloexec(stdout_pipe[0]);
    set_cloexec(stdout_pipe[1]);
    set_cloexec(stderr_pipe[0]);
    set_cloexec(stderr_pipe[1]);

    // 构建 argv（args 成员在 execvp 前保持有效）
    std::vector<const char*> argv;
    argv.reserve(impl_->args.size() + 2);
    argv.push_back(impl_->executable_path.c_str());
    for (const auto& arg : impl_->args) {
        argv.push_back(arg.c_str());
    }
    argv.push_back(nullptr);

    pid_t pid = fork();
    if (pid < 0) {
        close_fd(stdin_pipe[0]);
        close_fd(stdin_pipe[1]);
        close_fd(stdout_pipe[0]);
        close_fd(stdout_pipe[1]);
        close_fd(stderr_pipe[0]);
        close_fd(stderr_pipe[1]);
        return comm_result<void>::failure(communication_error::process_start_failed,
            "fork 失败: " + std::string(std::strerror(errno)));
    }

    if (pid == 0) {
        // 子进程：关闭父进程侧 fd
        ::close(stdin_pipe[1]);
        ::close(stdout_pipe[0]);
        ::close(stderr_pipe[0]);

        // 重定向标准 IO
        if (dup2(stdin_pipe[0], STDIN_FILENO) < 0 ||
            dup2(stdout_pipe[1], STDOUT_FILENO) < 0 ||
            dup2(stderr_pipe[1], STDERR_FILENO) < 0) {
            _exit(127);
        }

        ::close(stdin_pipe[0]);
        ::close(stdout_pipe[1]);
        ::close(stderr_pipe[1]);

        // 切换工作目录
        if (!impl_->working_dir.empty()) {
            if (chdir(impl_->working_dir.c_str()) != 0) {
                _exit(126);
            }
        }

        // 忽略 SIGPIPE，避免父进程关闭管道读端后子进程被终止
        signal(SIGPIPE, SIG_IGN);
        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);

        execvp(impl_->executable_path.c_str(), const_cast<char* const*>(argv.data()));
        // execvp 失败
        _exit(127);
    }

    // 父进程
    ::close(stdin_pipe[0]);
    ::close(stdout_pipe[1]);
    ::close(stderr_pipe[1]);

    impl_->stdin_write_fd = stdin_pipe[1];
    impl_->stdout_read_fd = stdout_pipe[0];
    impl_->stderr_read_fd = stderr_pipe[0];
    impl_->child_pid = pid;
    impl_->is_running = true;
    impl_->exit_code.store(0);
    impl_->detached = false;

    impl_->read_thread = std::thread([this]() {
        print(MES::_log, "<ProcessPipe> 读线程已启动");
        std::vector<char> buffer(impl_->read_buffer_size);

        auto flush_pipe = [&](int fd, bool is_stdout) {
            while (true) {
                ssize_t n = ::read(fd, buffer.data(), buffer.size());
                if (n <= 0) break;
                std::string data(buffer.data(), static_cast<size_t>(n));
                if (is_stdout) {
                    std::lock_guard<std::mutex> lock(impl_->output_mutex);
                    if (impl_->output_buffer.size() + data.size() > impl_->max_buffer_size) {
                        impl_->output_buffer.clear();
                    }
                    impl_->output_buffer += data;
                    impl_->output_condition.notify_one();
                    if (impl_->output_callback) {
                        impl_->output_callback(data);
                    }
                } else {
                    std::lock_guard<std::mutex> lock(impl_->error_mutex);
                    if (impl_->error_buffer.size() + data.size() > impl_->max_buffer_size) {
                        impl_->error_buffer.clear();
                    }
                    impl_->error_buffer += data;
                    impl_->error_condition.notify_one();
                    if (impl_->error_callback) {
                        impl_->error_callback(data);
                    }
                }
            }
        };

        int stdout_fd = impl_->stdout_read_fd;
        int stderr_fd = impl_->stderr_read_fd;

        while (impl_->is_running) {
            struct pollfd fds[2];
            fds[0].fd = stdout_fd;
            fds[0].events = POLLIN;
            fds[1].fd = stderr_fd;
            fds[1].events = POLLIN;

            int ret = poll(fds, 2, 100);
            if (ret < 0) {
                if (errno == EINTR) continue;
                break;
            }

            if (ret == 0) {
                // 超时，检查进程是否已退出
                int status = 0;
                pid_t result = waitpid(impl_->child_pid, &status, WNOHANG);
                if (result == impl_->child_pid) {
                    if (WIFEXITED(status)) {
                        impl_->exit_code.store(static_cast<unsigned long>(WEXITSTATUS(status)));
                    } else if (WIFSIGNALED(status)) {
                        impl_->exit_code.store(static_cast<unsigned long>(128 + WTERMSIG(status)));
                    }
                    flush_pipe(stdout_fd, true);
                    flush_pipe(stderr_fd, false);
                    break;
                }
                continue;
            }

            if (fds[0].revents & POLLIN) {
                flush_pipe(stdout_fd, true);
            } else if (fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) {
                stdout_fd = -1;
            }

            if (fds[1].revents & POLLIN) {
                flush_pipe(stderr_fd, false);
            } else if (fds[1].revents & (POLLHUP | POLLERR | POLLNVAL)) {
                stderr_fd = -1;
            }

            if (stdout_fd < 0 && stderr_fd < 0) {
                break;
            }
        }

        // 最终 flush
        flush_pipe(impl_->stdout_read_fd, true);
        flush_pipe(impl_->stderr_read_fd, false);

        if (!impl_->detached) {
            // 获取当前 pid 副本，避免与 detach() 竞争
            pid_t pid = -1;
            {
                std::lock_guard<std::mutex> lock(impl_->mutex);
                pid = impl_->child_pid;
            }
            if (pid > 0) {
                int status = 0;
                pid_t result = waitpid(pid, &status, WNOHANG);
                if (result == 0) {
                    result = waitpid(pid, &status, 0);
                }
                if (result == pid) {
                    if (WIFEXITED(status)) {
                        impl_->exit_code.store(static_cast<unsigned long>(WEXITSTATUS(status)));
                    } else if (WIFSIGNALED(status)) {
                        impl_->exit_code.store(static_cast<unsigned long>(128 + WTERMSIG(status)));
                    }
                    if (impl_->exit_callback) {
                        impl_->exit_callback(impl_->exit_code.load());
                    }
                }
            }
        }

        impl_->is_running = false;
        print(MES::_log, "<ProcessPipe> 读线程已退出");
    });

    print(MES::_inf, "<ProcessPipe> 进程启动成功，PID: " + std::to_string(pid));
    return comm_result<void>::success();
}

void ProcessPipe::stop() {
    std::lock_guard<std::mutex> lock(impl_->mutex);

    if (impl_->detached) {
        print(MES::_inf, "<ProcessPipe> 进程已脱离，stop() 跳过");
        impl_->is_running = false;
        close_fd(impl_->stdin_write_fd);
        close_fd(impl_->stdout_read_fd);
        close_fd(impl_->stderr_read_fd);
        if (impl_->read_thread.joinable()) {
            impl_->read_thread.join();
        }
        impl_->child_pid = -1;
        return;
    }

    if (!impl_->is_running && impl_->child_pid < 0) {
        if (impl_->read_thread.joinable()) {
            impl_->read_thread.join();
        }
        return;
    }

    print(MES::_inf, "<ProcessPipe> 正在停止进程...");

    impl_->is_running = false;
    close_fd(impl_->stdin_write_fd);

    if (impl_->read_thread.joinable()) {
        impl_->read_thread.join();
    }

    if (impl_->child_pid > 0) {
        int status = 0;
        pid_t result = waitpid(impl_->child_pid, &status, WNOHANG);
        if (result == 0) {
            print(MES::_war, "<ProcessPipe> 进程未正常退出，发送 SIGTERM");
            kill(impl_->child_pid, SIGTERM);
            for (int i = 0; i < 100; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                result = waitpid(impl_->child_pid, &status, WNOHANG);
                if (result != 0) break;
            }
        }
        if (result == 0) {
            print(MES::_war, "<ProcessPipe> 进程仍未退出，发送 SIGKILL");
            kill(impl_->child_pid, SIGKILL);
            waitpid(impl_->child_pid, &status, 0);
        }
        if (result == impl_->child_pid) {
            if (WIFEXITED(status)) {
                impl_->exit_code.store(static_cast<unsigned long>(WEXITSTATUS(status)));
            } else if (WIFSIGNALED(status)) {
                impl_->exit_code.store(static_cast<unsigned long>(128 + WTERMSIG(status)));
            }
        }
        impl_->child_pid = -1;
    }

    close_fd(impl_->stdout_read_fd);
    close_fd(impl_->stderr_read_fd);

    print(MES::_inf, "<ProcessPipe> 进程已停止");
}

void ProcessPipe::detach() {
    std::thread read_thread;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);

        if (!impl_->is_running || impl_->child_pid <= 0) {
            return;
        }

        print(MES::_inf, "<ProcessPipe> 正在脱离进程...");

        impl_->detached = true;
        impl_->is_running = false;

        // 关闭所有管道，让子进程独立运行
        close_fd(impl_->stdin_write_fd);
        close_fd(impl_->stdout_read_fd);
        close_fd(impl_->stderr_read_fd);

        // 转移线程所有权，避免在持有锁时 join 导致死锁
        if (impl_->read_thread.joinable()) {
            read_thread = std::move(impl_->read_thread);
        }

        impl_->child_pid = -1;
    }

    if (read_thread.joinable()) {
        read_thread.join();
    }

    print(MES::_inf, "<ProcessPipe> 进程已脱离，进程将继续在后台运行");
}

bool ProcessPipe::is_process_alive() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->child_pid <= 0) {
        return false;
    }
    return kill(impl_->child_pid, 0) == 0;
}

unsigned long ProcessPipe::get_exit_code() const {
    unsigned long stored = impl_->exit_code.load();
    if (stored != 0) {
        return stored;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->child_pid <= 0) {
        return impl_->exit_code.load();
    }
    int status = 0;
    pid_t result = waitpid(impl_->child_pid, &status, WNOHANG);
    if (result == impl_->child_pid) {
        if (WIFEXITED(status)) {
            impl_->exit_code.store(static_cast<unsigned long>(WEXITSTATUS(status)));
        } else if (WIFSIGNALED(status)) {
            impl_->exit_code.store(static_cast<unsigned long>(128 + WTERMSIG(status)));
        }
    }
    return impl_->exit_code.load();
}

void ProcessPipe::set_max_buffer_size(size_t max_bytes) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->max_buffer_size = max_bytes;
}

int ProcessPipe::write(const std::string& data) {
    return write(data.c_str(), data.size());
}

int ProcessPipe::write(const char* buffer, size_t size) {
    std::lock_guard<std::mutex> lock(impl_->mutex);

    if (!impl_->is_running || impl_->stdin_write_fd < 0) {
        print(MES::_err, "<ProcessPipe> 无法写入，进程未运行或管道未就绪");
        return -1;
    }

    ssize_t n = ::write(impl_->stdin_write_fd, buffer, size);
    if (n < 0) {
        print(MES::_err, "<ProcessPipe> 写入失败: " + std::string(std::strerror(errno)));
        return -1;
    }
    print(MES::_log, "<ProcessPipe> 写入 " + std::to_string(n) + " 字节数据");
    return static_cast<int>(n);
}

std::string ProcessPipe::read_output(int timeout_ms) {
    std::unique_lock<std::mutex> lock(impl_->output_mutex);

    if (timeout_ms > 0) {
        if (!impl_->output_condition.wait_for(lock, std::chrono::milliseconds(timeout_ms),
            [this]() { return !impl_->output_buffer.empty(); })) {
            return "";
        }
    } else if (impl_->output_buffer.empty()) {
        return "";
    }

    std::string result = impl_->output_buffer;
    impl_->output_buffer.clear();
    return result;
}

std::string ProcessPipe::read_error(int timeout_ms) {
    std::unique_lock<std::mutex> lock(impl_->error_mutex);

    if (timeout_ms > 0) {
        if (!impl_->error_condition.wait_for(lock, std::chrono::milliseconds(timeout_ms),
            [this]() { return !impl_->error_buffer.empty(); })) {
            return "";
        }
    } else if (impl_->error_buffer.empty()) {
        return "";
    }

    std::string result = impl_->error_buffer;
    impl_->error_buffer.clear();
    return result;
}

bool ProcessPipe::is_running() const {
    return impl_->is_running;
}

void ProcessPipe::set_output_callback(OutputCallback callback) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->output_callback = std::move(callback);
}

void ProcessPipe::set_error_callback(ErrorCallback callback) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->error_callback = std::move(callback);
}

void ProcessPipe::set_exit_callback(ExitCallback callback) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->exit_callback = std::move(callback);
}

void ProcessPipe::set_read_buffer_size(size_t size) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->read_buffer_size = size;
}

void* ProcessPipe::get_process_handle() const {
    return reinterpret_cast<void*>(static_cast<intptr_t>(impl_->child_pid));
}

}

#endif
