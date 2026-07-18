/**
 * @file communication.cpp
 * @brief 进程通信模块实现
 * 
 * 提供跨进程通信功能，包括：
 * - 进程创建与管理
 * - 管道通信（标准输入/输出）
 * - 超时读取控制
 * 
 * Windows 平台使用命名管道实现
 * Linux 平台暂未实现
 */

#include "communication/communication.hpp"
#include "message/print.hpp"

#if defined(_WIN32) || defined(_WIN64)
#include <Windows.h>
#include <vector>
#include <chrono>
#include <thread>
#include <atomic>

namespace comm {

/**
 * @brief Communication 类的私有实现结构体
 * 
 * 使用 PIMPL 模式隐藏平台相关实现细节
 */
struct Communication::Impl {
    PROCESS_INFORMATION pi = { 0 };     // 进程信息
    HANDLE hChildStd_IN_Rd = NULL;      // 子进程标准输入读取端
    HANDLE hChildStd_IN_Wr = NULL;      // 子进程标准输入写入端
    HANDLE hChildStd_OUT_Rd = NULL;     // 子进程标准输出读取端
    HANDLE hChildStd_OUT_Wr = NULL;     // 子进程标准输出写入端
    std::string return_data;            // 读取到的数据缓冲区
};

/**
 * @brief 构造函数：创建子进程并建立管道通信
 * @param exe_path 可执行文件路径
 * @param args 命令行参数
 * 
 * 流程：
 * 1. 创建标准输入/输出管道
 * 2. 配置启动信息
 * 3. 创建子进程
 */
Communication::Communication(const std::wstring& exe_path, const std::wstring& args)
    : impl_(new Impl()) {
    impl_->pi = { 0 };

    // 配置安全属性（允许句柄继承）
    SECURITY_ATTRIBUTES sa = { sizeof(SECURITY_ATTRIBUTES), NULL, TRUE };

    // 创建标准输出管道
    if (!CreatePipe(&impl_->hChildStd_OUT_Rd, &impl_->hChildStd_OUT_Wr, &sa, 16384)) {
        close_handles();
        return;
    }
    // 禁止读取端继承
    if (!SetHandleInformation(impl_->hChildStd_OUT_Rd, HANDLE_FLAG_INHERIT, 0)) {
        close_handles();
        return;
    }

    // 创建标准输入管道
    if (!CreatePipe(&impl_->hChildStd_IN_Rd, &impl_->hChildStd_IN_Wr, &sa, 0) ||
        !SetHandleInformation(impl_->hChildStd_IN_Wr, HANDLE_FLAG_INHERIT, 0)) {
        close_handles();
        return;
    }

    print(MES::_log, "<communication> Create pipes success");

    // 配置启动信息
    STARTUPINFOW si = { sizeof(STARTUPINFOW) };
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = impl_->hChildStd_IN_Rd;
    si.hStdOutput = impl_->hChildStd_OUT_Wr;
    si.hStdError = impl_->hChildStd_OUT_Wr;

    // 构建命令行
    std::wstring cmd = args.empty() ? exe_path : exe_path + L" " + args;

    std::vector<wchar_t> cmdBuffer(cmd.size() + 1);
    wcscpy_s(cmdBuffer.data(), cmd.size() + 1, cmd.c_str());

    // 创建子进程
    if (!CreateProcessW(NULL, cmdBuffer.data(), NULL, NULL, TRUE, 0, NULL, NULL, &si, &impl_->pi)) {
        close_handles();
        return;
    }

    print(MES::_inf, "<communication> Create process success");

    // 关闭不需要的句柄
    safe_close_handle(reinterpret_cast<void*&>(impl_->hChildStd_IN_Rd));
    safe_close_handle(reinterpret_cast<void*&>(impl_->hChildStd_OUT_Wr));
    safe_close_handle(reinterpret_cast<void*&>(impl_->pi.hThread));
}

/**
 * @brief 析构函数：清理资源
 */
Communication::~Communication() {
    close_handles();
    delete impl_;
    print(MES::_inf, "<communication> Destroy communication");
}

/**
 * @brief 从子进程标准输出读取数据
 * @param timeout_ms 超时时间（毫秒）
 * @param min_bytes 最小读取字节数
 * 
 * 使用 PeekNamedPipe 非阻塞检查数据，支持超时控制
 */
void Communication::read(unsigned long timeout_ms, unsigned long min_bytes) {
    impl_->return_data.clear();
    unsigned long total_read = 0;
    unsigned long last_read_time = GetTickCount();
    unsigned long last_data_size = 0;
    const unsigned long buffer_size = 10240;
    char buffer[10240];

    // 超时判断函数
    auto should_continue = [&](unsigned long current_time) -> bool {
        // 进程已结束且有数据时返回
        if (!is_process_running() && last_data_size > 0) return true;
        // 有新数据时重置超时计时
        if (total_read > last_data_size) {
            last_read_time = current_time;
            last_data_size = total_read;
            return true;
        }
        // 检查是否超时
        return (current_time - last_read_time) < timeout_ms;
    };

    // 主读取循环
    while (true) {
        unsigned long current_time = GetTickCount();
        if (!should_continue(current_time)) break;

        unsigned long bytes_avail = 0;
        unsigned long bytes_read = 0;

        // 检查管道中可用数据
        if (!PeekNamedPipe(impl_->hChildStd_OUT_Rd, NULL, 0, NULL, &bytes_avail, NULL)) {
            unsigned long err = GetLastError();
            if (err == ERROR_BROKEN_PIPE || err == ERROR_HANDLE_EOF) {
                break;
            }
            if (err != ERROR_IO_PENDING) {
                break;
            }
        }

        // 读取数据
        if (bytes_avail >= min_bytes) {
            if (bytes_avail > buffer_size - 1) {
                bytes_avail = buffer_size - 1;
            }
            if (ReadFile(impl_->hChildStd_OUT_Rd, buffer, bytes_avail, &bytes_read, NULL) && bytes_read > 0) {
                impl_->return_data.append(buffer, bytes_read);
                total_read += bytes_read;
            }
        }

        // 无数据时短暂休眠
        if (bytes_avail == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    // 进程结束后读取剩余数据
    if (!is_process_running()) {
        unsigned long bytes_avail = 0;
        while (PeekNamedPipe(impl_->hChildStd_OUT_Rd, NULL, 0, NULL, &bytes_avail, NULL) && bytes_avail > 0) {
            unsigned long bytes_read = 0;
            if (bytes_avail > buffer_size - 1) {
                bytes_avail = buffer_size - 1;
            }
            if (ReadFile(impl_->hChildStd_OUT_Rd, buffer, bytes_avail, &bytes_read, NULL) && bytes_read > 0) {
                impl_->return_data.append(buffer, bytes_read);
                total_read += bytes_read;
                bytes_avail -= bytes_read;
            } else {
                break;
            }
        }
    }
}

/**
 * @brief 向子进程标准输入写入数据
 * @param data 要写入的数据
 * @return 写入成功返回 true
 */
comm_result<void> Communication::write(const std::string& data) {
    if (!impl_->hChildStd_IN_Wr) {
        return comm_result<void>::failure(communication_error::process_not_running, "输入管道未就绪");
    }

    unsigned long bytes_written = 0;
    unsigned long remaining = static_cast<unsigned long>(data.size());
    const char* ptr = data.c_str();

    // 分块写入
    while (remaining > 0) {
        unsigned long to_write = (remaining > 4096) ? 4096 : remaining;
        if (!WriteFile(impl_->hChildStd_IN_Wr, ptr, to_write, &bytes_written, NULL) || bytes_written == 0) {
            return comm_result<void>::failure(communication_error::write_failed,
                "写入失败，错误码: " + std::to_string(GetLastError()));
        }
        ptr += bytes_written;
        remaining -= bytes_written;
    }
    return comm_result<void>::success();
}

/**
 * @brief 获取读取到的数据
 * @return 数据字符串
 */
std::string Communication::get_data() const {
    return impl_->return_data;
}

/**
 * @brief 检查子进程是否仍在运行
 * @return 进程运行中返回 true
 */
bool Communication::is_process_running() const {
    if (!impl_->pi.hProcess) return false;
    unsigned long exit_code = STILL_ACTIVE;
    if (!GetExitCodeProcess(impl_->pi.hProcess, &exit_code)) {
        return false;
    }
    return exit_code == STILL_ACTIVE;
}

/**
 * @brief 初始化句柄为空
 */
void Communication::initialize_handles() {
    impl_->hChildStd_IN_Rd = impl_->hChildStd_IN_Wr = NULL;
    impl_->hChildStd_OUT_Rd = impl_->hChildStd_OUT_Wr = NULL;
    impl_->pi.hProcess = impl_->pi.hThread = NULL;
}

/**
 * @brief 安全关闭句柄
 * @param handle 句柄引用
 */
void Communication::safe_close_handle(void*& handle) {
    if (handle) {
        CloseHandle(handle);
        handle = NULL;
    }
}

/**
 * @brief 关闭所有句柄并清理资源
 */
void Communication::close_handles() {
    // 进程运行中时先读取剩余数据
    if (is_process_running() && impl_->hChildStd_OUT_Rd) {
        read(500);
    }

    // 关闭所有句柄
    safe_close_handle(reinterpret_cast<void*&>(impl_->hChildStd_IN_Rd));
    safe_close_handle(reinterpret_cast<void*&>(impl_->hChildStd_IN_Wr));
    safe_close_handle(reinterpret_cast<void*&>(impl_->hChildStd_OUT_Rd));
    safe_close_handle(reinterpret_cast<void*&>(impl_->hChildStd_OUT_Wr));

    if (impl_->pi.hProcess) {
        safe_close_handle(reinterpret_cast<void*&>(impl_->pi.hProcess));
    }
    safe_close_handle(reinterpret_cast<void*&>(impl_->pi.hThread));
}

}

#else

// Linux 平台占位实现
namespace comm {

struct Communication::Impl {};

Communication::Communication(const std::wstring& exe_path, const std::wstring& args)
    : impl_(new Impl()) {
    print(MES::_err, "<communication> Linux implementation not available");
}

Communication::~Communication() {
    delete impl_;
}

void Communication::read(unsigned long, unsigned long) {}
comm_result<void> Communication::write(const std::string&) {
    return comm_result<void>::failure(communication_error::internal_error, "Linux 平台未实现");
}
std::string Communication::get_data() const { return ""; }
bool Communication::is_process_running() const { return false; }
void Communication::initialize_handles() {}
void Communication::safe_close_handle(void*&) {}
void Communication::close_handles() {}

}

#endif
