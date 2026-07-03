#include "communication/process_pipe.hpp"
#include "message/print.hpp"

#if defined(_WIN32) || defined(_WIN64)
#include <Windows.h>
#include <vector>
#include <thread>
#include <mutex>
#include <condition_variable>

namespace comm {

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

    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.hStdError = impl_->hChildStd_ERR_Wr;
    si.hStdOutput = impl_->hChildStd_OUT_Wr;
    si.hStdInput = impl_->hChildStd_IN_Rd;
    si.dwFlags |= STARTF_USESTDHANDLES;

    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));

    const wchar_t* working_dir_ptr = impl_->working_dir.empty() ? nullptr : wworking_dir.c_str();

    if (!CreateProcessW(
        nullptr,
        const_cast<wchar_t*>(wcommand_line.c_str()),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        working_dir_ptr,
        &si,
        &pi)) {

        unsigned long error = GetLastError();
        print(MES::_err, "<ProcessPipe> 创建进程失败，错误代码: " + std::to_string(error));
        return comm_result<void>::failure(communication_error::process_start_failed,
            "创建进程失败，错误代码: " + std::to_string(error));
    }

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
                // 管道被 signaled 但无数据 → 写端已关闭（EOF）
                // stdout EOF（常见，可能是 ffmpeg 关闭了 stdout 句柄）：
                //   用进程句柄替换，WFMO 变为等待 {进程退出, stderr数据}
                // stderr EOF（进程即将退出，触发正常退出路径）
                print(MES::_log, "<ProcessPipe> [DBG] 管道 EOF, is_stdout=" + std::to_string(is_stdout));
                if (is_stdout) {
                    CloseHandle(hPipe);
                    handles[0] = impl_->process_handle;  // 进程退出时此句柄 signaled
                    impl_->hChildStd_OUT_Rd = nullptr;
                    return true;
                } else {
                    // stderr EOF → 进程即将退出，触发错误路径走退出检查
                    return false;
                }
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
        while (impl_->is_running && !process_exited) {
            unsigned long result = WaitForMultipleObjects(2, handles, FALSE, 100);
            ++loop_count;

            if (result == WAIT_OBJECT_0) {
                // stdout 有数据或管道断开
                print(MES::_log, "<ProcessPipe> [DBG] WFMO=WAIT_OBJECT_0 (stdout), 循环=" + std::to_string(loop_count));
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
                print(MES::_log, "<ProcessPipe> [DBG] WFMO=WAIT_OBJECT_0+1 (stderr), 循环=" + std::to_string(loop_count));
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

namespace comm {

struct ProcessPipe::Impl {};

ProcessPipe::ProcessPipe() : impl_(std::make_unique<Impl>()) {}
ProcessPipe::ProcessPipe(const std::string&, const std::vector<std::string>&, const std::string&)
    : impl_(std::make_unique<Impl>()) {}
ProcessPipe::~ProcessPipe() {}
ProcessPipe::ProcessPipe(ProcessPipe&& other) noexcept : impl_(std::move(other.impl_)) {}
ProcessPipe& ProcessPipe::operator=(ProcessPipe&& other) noexcept {
    impl_ = std::move(other.impl_);
    return *this;
}

void ProcessPipe::init(const std::string&, const std::vector<std::string>&, const std::string&) {}
comm_result<void> ProcessPipe::start() {
    return comm_result<void>::failure(communication_error::internal_error, "Linux 平台未实现");
}
void ProcessPipe::stop() {}
bool ProcessPipe::is_process_alive() const { return false; }
void ProcessPipe::set_max_buffer_size(size_t) {}
int ProcessPipe::write(const std::string&) { return -1; }
int ProcessPipe::write(const char*, size_t) { return -1; }
std::string ProcessPipe::read_output(int) { return ""; }
std::string ProcessPipe::read_error(int) { return ""; }
bool ProcessPipe::is_running() const { return false; }
unsigned long ProcessPipe::get_exit_code() const { return 0; }
void ProcessPipe::set_output_callback(OutputCallback) {}
void ProcessPipe::set_error_callback(ErrorCallback) {}
void ProcessPipe::set_exit_callback(ExitCallback) {}
void ProcessPipe::set_read_buffer_size(size_t) {}
void* ProcessPipe::get_process_handle() const { return nullptr; }

}

#endif
