#pragma once

#include <windows.h>
#include <string>
#include <vector>
#include <thread>
#include <mutex>
#include <atomic>
#include <memory>
#include <functional>
#include <stdexcept>
#include <iostream>
#include <chrono>

// 使用项目现有的日志系统
#include"../message/print.h"

namespace wide {

    // 字符串转换辅助函数：UTF-8 到 UTF-16
    inline std::wstring utf8_to_wide(const std::string& utf8) {
        if (utf8.empty()) return L"";
        int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
        if (wlen <= 0) return L"";
        std::wstring wide(wlen - 1, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, &wide[0], wlen);
        return wide;
    }

    // 字符串转换辅助函数：UTF-16 到 UTF-8
    inline std::string wide_to_utf8(const std::wstring& wide) {
        if (wide.empty()) return "";
        int len = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (len <= 0) return "";
        std::string utf8(len - 1, '\0');
        WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, &utf8[0], len, nullptr, nullptr);
        return utf8;
    }

    /**
     * @brief Windows 匿名管道通信类（宽字符版本）
     * 
     * 通过 Windows Unicode API 与外部 .exe 程序建立双向、持续的数据通信
     * 支持连续读写，自动管理子进程生命周期
     * 输入输出使用 UTF-8 编码，内部使用 UTF-16 与 Windows API 交互
     */
    class ProcessPipeWide {
    public:
        // 回调函数类型定义
        using OutputCallback = std::function<void(const std::string&)>;
        using ErrorCallback = std::function<void(const std::string&)>;
        using ExitCallback = std::function<void(DWORD)>;

        /**
         * @brief 构造函数
         * @param executablePath 要执行的 .exe 程序路径（UTF-8 编码）
         * @param args 命令行参数（UTF-8 编码，可选）
         * @param workingDir 工作目录（UTF-8 编码，默认为空）
         */
        ProcessPipeWide(){}
        ProcessPipeWide(const std::string& executablePath, 
                       const std::vector<std::string>& args = {},
                       const std::string& workingDir = "")
        {
            init(executablePath, args, workingDir);
        }

        // init
        void init(const std::string& executablePath,
                  const std::vector<std::string>& args = {},
                  const std::string& workingDir = "") {
            m_executablePath = utf8_to_wide(executablePath);
            m_args.clear();
            for (const auto& arg : args) {
                m_args.push_back(utf8_to_wide(arg));
            }
            m_workingDir = utf8_to_wide(workingDir);
            m_isRunning = false;
            m_processHandle = nullptr;
            m_threadHandle = nullptr;
            m_hChildStd_IN_Rd = nullptr;
            m_hChildStd_IN_Wr = nullptr;
            m_hChildStd_OUT_Rd = nullptr;
            m_hChildStd_OUT_Wr = nullptr;
            m_hChildStd_ERR_Rd = nullptr;
            m_hChildStd_ERR_Wr = nullptr;
            m_readBufferSize = m_maxBufferSize + 32;
            print(MES::_inf, "<ProcessPipeWide> 创建管道通信对象，程序路径: " + executablePath);
        }

        /**
         * @brief 析构函数 - 自动清理资源
         */
        ~ProcessPipeWide() {
            stop();
            print(MES::_inf, "<ProcessPipeWide> 对象销毁");
        }

        /**
         * @brief 启动子进程并建立管道连接
         * @return 成功返回 true，失败返回 false
         */
        bool start() {
            std::lock_guard<std::mutex> lock(m_mutex);
            
            if (m_isRunning) {
                print(MES::_err, "<ProcessPipeWide> 进程已在运行中");
                return false;
            }

            print(MES::_inf, "<ProcessPipeWide> 正在启动进程...");

            // 创建管道
            if (!createPipes()) {
                print(MES::_err, "<ProcessPipeWide> 创建管道失败");
                return false;
            }

            // 创建子进程
            if (!createChildProcess()) {
                print(MES::_err, "<ProcessPipeWide> 创建子进程失败");
                closePipes();
                return false;
            }

            // 启动读取线程
            m_isRunning = true;
            m_readThread = std::thread(&ProcessPipeWide::readOutputThread, this);
            
            print(MES::_inf, "<ProcessPipeWide> 进程启动成功，PID: " + std::to_string(GetProcessId(m_processHandle)));
            return true;
        }

        /**
         * @brief 停止子进程并清理资源
         */
        void stop() {
            std::lock_guard<std::mutex> lock(m_mutex);
            
            if (!m_isRunning) {
                return;
            }

            print(MES::_inf, "<ProcessPipeWide> 正在停止进程...");

            // 停止读取线程
            m_isRunning = false;
            
            // 关闭写入管道，通知子进程结束
            if (m_hChildStd_IN_Wr) {
                CloseHandle(m_hChildStd_IN_Wr);
                m_hChildStd_IN_Wr = nullptr;
            }

            // 等待读取线程结束
            if (m_readThread.joinable()) {
                m_readThread.join();
            }

            // 终止子进程
            if (m_processHandle) {
                // 先尝试正常退出
                if (WaitForSingleObject(m_processHandle, 1000) == WAIT_TIMEOUT) {
                    print(MES::_war, "<ProcessPipeWide> 进程未正常退出，强制终止");
                    TerminateProcess(m_processHandle, 0);
                }
                
                CloseHandle(m_processHandle);
                m_processHandle = nullptr;
            }

            // 关闭所有管道句柄
            closePipes();

            print(MES::_inf, "<ProcessPipeWide> 进程已停止");
        }

        // 进程是否存活
        bool isProcessAlive() const {
            if (m_processHandle == INVALID_HANDLE_VALUE || m_processHandle == nullptr) {
                return false;
            }
            DWORD exitCode = 0;
            if (GetExitCodeProcess(m_processHandle, &exitCode)) {
                return exitCode == STILL_ACTIVE;
            }
            return false;
        }

        // 设置缓冲区最大多少
        void setMaxBufferSize(size_t maxBytes) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_maxBufferSize = maxBytes;
        }

        /**
         * @brief 向子进程发送数据
         * @param data 要发送的数据（UTF-8 编码）
         * @return 成功发送的字节数，-1 表示失败
         */
        int write(const std::string& data) {
            return write(data.c_str(), data.size());
        }

        /**
         * @brief 向子进程发送数据
         * @param buffer 数据缓冲区（UTF-8 编码）
         * @param size 数据大小
         * @return 成功发送的字节数，-1 表示失败
         */
        int write(const char* buffer, size_t size) {
            std::lock_guard<std::mutex> lock(m_mutex);
            
            if (!m_isRunning || !m_hChildStd_IN_Wr) {
                print(MES::_err, "<ProcessPipeWide> 无法写入，进程未运行或管道未就绪");
                return -1;
            }

            // 将 UTF-8 数据转换为 UTF-16 写入管道
            // 注意：管道写入的是原始字节，但子进程期望的是宽字符数据
            // 这里我们直接将字节写入，假设子进程能够正确处理编码
            DWORD bytesWritten = 0;
            if (!WriteFile(m_hChildStd_IN_Wr, buffer, static_cast<DWORD>(size), &bytesWritten, nullptr)) {
                DWORD error = GetLastError();
                print(MES::_err, "<ProcessPipeWide> 写入失败，错误代码: " + std::to_string(error));
                return -1;
            }

            print(MES::_log, "<ProcessPipeWide> 写入 " + std::to_string(bytesWritten) + " 字节数据");
            return static_cast<int>(bytesWritten);
        }

        /**
         * @brief 读取子进程输出（非阻塞）
         * @param timeoutMs 超时时间（毫秒），0 表示立即返回
         * @return 读取到的数据（UTF-8 编码），超时或失败返回空字符串
         */
        std::string readOutput(int timeoutMs = 0) {
            std::unique_lock<std::mutex> lock(m_outputMutex);
            
            if (timeoutMs > 0) {
                // 等待数据到达
                if (!m_outputCondition.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                    [this]() { return !m_outputBuffer.empty(); })) {
                    return ""; // 超时
                }
            } else if (m_outputBuffer.empty()) {
                return ""; // 无数据
            }

            std::string result = m_outputBuffer;
            m_outputBuffer.clear();
            return result;
        }

        /**
         * @brief 读取子进程错误输出（非阻塞）
         * @param timeoutMs 超时时间（毫秒），0 表示立即返回
         * @return 读取到的错误数据（UTF-8 编码），超时或失败返回空字符串
         */
        std::string readError(int timeoutMs = 0) {
            std::unique_lock<std::mutex> lock(m_errorMutex);
            
            if (timeoutMs > 0) {
                // 等待数据到达
                if (!m_errorCondition.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                    [this]() { return !m_errorBuffer.empty(); })) {
                    return ""; // 超时
                }
            } else if (m_errorBuffer.empty()) {
                return ""; // 无数据
            }

            std::string result = m_errorBuffer;
            m_errorBuffer.clear();
            return result;
        }

        /**
         * @brief 检查进程是否正在运行
         * @return true 表示正在运行
         */
        bool isRunning() const {
            return m_isRunning;
        }

        /**
         * @brief 获取进程退出代码
         * @return 退出代码，如果进程仍在运行则返回 STILL_ACTIVE
         */
        DWORD getExitCode() const {
            if (!m_processHandle) {
                return 0;
            }

            DWORD exitCode = 0;
            if (!GetExitCodeProcess(m_processHandle, &exitCode)) {
                return 0;
            }
            return exitCode;
        }

        /**
         * @brief 设置标准输出回调
         * @param callback 回调函数
         */
        void setOutputCallback(OutputCallback callback) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_outputCallback = callback;
        }

        /**
         * @brief 设置错误输出回调
         * @param callback 回调函数
         */
        void setErrorCallback(ErrorCallback callback) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_errorCallback = callback;
        }

        /**
         * @brief 设置进程退出回调
         * @param callback 回调函数
         */
        void setExitCallback(ExitCallback callback) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_exitCallback = callback;
        }

        /**
         * @brief 设置读取缓冲区大小
         * @param size 缓冲区大小（字节）
         */
        void setReadBufferSize(size_t size) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_readBufferSize = size;
        }

        /**
         * @brief 获取进程句柄（仅供高级使用）
         * @return 进程句柄
         */
        HANDLE getProcessHandle() const {
            return m_processHandle;
        }

    private:
        // 禁止拷贝和赋值
        ProcessPipeWide(const ProcessPipeWide&) = delete;
        ProcessPipeWide& operator=(const ProcessPipeWide&) = delete;

        /**
         * @brief 创建匿名管道
         * @return 成功返回 true
         */
        bool createPipes() {
            SECURITY_ATTRIBUTES saAttr;
            saAttr.nLength = sizeof(SECURITY_ATTRIBUTES);
            saAttr.bInheritHandle = TRUE; // 子进程继承句柄
            saAttr.lpSecurityDescriptor = nullptr;

            // 创建标准输入管道（父进程写入，子进程读取）
            if (!CreatePipe(&m_hChildStd_IN_Rd, &m_hChildStd_IN_Wr, &saAttr, 0)) {
                print(MES::_err, "<ProcessPipeWide> 创建标准输入管道失败");
                return false;
            }

            // 创建标准输出管道（子进程写入，父进程读取）
            if (!CreatePipe(&m_hChildStd_OUT_Rd, &m_hChildStd_OUT_Wr, &saAttr, 0)) {
                print(MES::_err, "<ProcessPipeWide> 创建标准输出管道失败");
                return false;
            }

            // 创建标准错误管道（子进程写入，父进程读取）
            if (!CreatePipe(&m_hChildStd_ERR_Rd, &m_hChildStd_ERR_Wr, &saAttr, 0)) {
                print(MES::_err, "<ProcessPipeWide> 创建标准错误管道失败");
                return false;
            }

            // 确保父进程端不继承子进程端的句柄
            if (!SetHandleInformation(m_hChildStd_IN_Wr, HANDLE_FLAG_INHERIT, 0) ||
                !SetHandleInformation(m_hChildStd_OUT_Rd, HANDLE_FLAG_INHERIT, 0) ||
                !SetHandleInformation(m_hChildStd_ERR_Rd, HANDLE_FLAG_INHERIT, 0)) {
                print(MES::_err, "<ProcessPipeWide> 设置句柄继承属性失败");
                return false;
            }

            print(MES::_log, "<ProcessPipeWide> 管道创建成功");
            return true;
        }

        /**
         * @brief 创建子进程
         * @return 成功返回 true
         */
        bool createChildProcess() {
            // 构建命令行（宽字符）
            std::wstring commandLine = L"\"" + m_executablePath + L"\"";
            for (const auto& arg : m_args) {
                commandLine += L" \"" + arg + L"\"";
            }

            print(MES::_log, "<ProcessPipeWide> 命令行: " + wide_to_utf8(commandLine));

            // 准备 STARTUPINFO 结构
            STARTUPINFOW si;
            ZeroMemory(&si, sizeof(si));
            si.cb = sizeof(si);
            si.hStdError = m_hChildStd_ERR_Wr;
            si.hStdOutput = m_hChildStd_OUT_Wr;
            si.hStdInput = m_hChildStd_IN_Rd;
            si.dwFlags |= STARTF_USESTDHANDLES;

            PROCESS_INFORMATION pi;
            ZeroMemory(&pi, sizeof(pi));

            // 创建工作目录
            const wchar_t* workingDir = m_workingDir.empty() ? nullptr : m_workingDir.c_str();

            // 创建进程（使用 Unicode 版本）
            if (!CreateProcessW(
                nullptr,                    // 应用程序名（使用命令行）
                const_cast<wchar_t*>(commandLine.c_str()), // 命令行
                nullptr,                    // 进程安全属性
                nullptr,                    // 线程安全属性
                TRUE,                       // 继承句柄
                CREATE_NO_WINDOW,           // 创建标志（无窗口）
                nullptr,                    // 环境变量
                workingDir,                 // 工作目录
                &si,                        // STARTUPINFO
                &pi)) {                     // PROCESS_INFORMATION
                
                DWORD error = GetLastError();
                print(MES::_err, "<ProcessPipeWide> 创建进程失败，错误代码: " + std::to_string(error));
                return false;
            }

            // 保存进程和线程句柄
            m_processHandle = pi.hProcess;
            m_threadHandle = pi.hThread;

            // 关闭不需要的句柄
            CloseHandle(pi.hThread);
            
            // 关闭子进程端的管道句柄（父进程不再需要）
            CloseHandle(m_hChildStd_IN_Rd);
            CloseHandle(m_hChildStd_OUT_Wr);
            CloseHandle(m_hChildStd_ERR_Wr);
            m_hChildStd_IN_Rd = nullptr;
            m_hChildStd_OUT_Wr = nullptr;
            m_hChildStd_ERR_Wr = nullptr;

            return true;
        }

        /**
         * @brief 读取输出线程函数
         */
        void readOutputThread() {
            HANDLE handles[2] = { m_hChildStd_OUT_Rd, m_hChildStd_ERR_Rd };
            std::vector<char> buffer(m_readBufferSize);

            while (m_isRunning) {
                DWORD result = WaitForMultipleObjects(2, handles, FALSE, 100); // 100ms 超时

                if (result == WAIT_OBJECT_0) { // 标准输出
                    readFromPipe(m_hChildStd_OUT_Rd, buffer, false);
                } else if (result == WAIT_OBJECT_0 + 1) { // 标准错误
                    readFromPipe(m_hChildStd_ERR_Rd, buffer, true);
                } else if (result == WAIT_TIMEOUT) {
                    // 超时，检查进程是否还在运行
                    if (m_processHandle && WaitForSingleObject(m_processHandle, 0) == WAIT_OBJECT_0) {
                        print(MES::_log, "<ProcessPipeWide> 子进程已退出");
                        m_isRunning = false;
                        break;
                    }
                    continue;
                } else {
                    // 错误或句柄无效
                    DWORD error = GetLastError();
                    print(MES::_err, "<ProcessPipeWide> 等待管道失败，错误代码: " + std::to_string(error));
                    break;
                }
            }

            // 进程退出处理
            if (m_processHandle) {
                DWORD exitCode = 0;
                GetExitCodeProcess(m_processHandle, &exitCode);
                
                print(MES::_log, "<ProcessPipeWide> 进程退出，代码: " + std::to_string(exitCode));
                
                if (m_exitCallback) {
                    m_exitCallback(exitCode);
                }
            }
        }

        // 从管道读取数据
        void readFromPipe(HANDLE pipeHandle, std::vector<char>& buffer, bool isError) {
            DWORD bytesAvailable = 0;
            if (!PeekNamedPipe(pipeHandle, nullptr, 0, nullptr, &bytesAvailable, nullptr)) {
                DWORD error = GetLastError();
                if (error != ERROR_BROKEN_PIPE) {
                    print(MES::_err, "<ProcessPipeWide> 检查管道数据失败，错误代码: " + std::to_string(error));
                }
                return;
            }

            if (bytesAvailable == 0) {
                return;
            }

            // 限制最大读取量（防 OOM）
            if (bytesAvailable > m_maxReadSize) {
                bytesAvailable = static_cast<DWORD>(m_maxReadSize);
            }
                
            // 复用 buffer：仅当不够大时才扩容（不会 shrink，但安全）
            if (buffer.size() < bytesAvailable) {
                buffer.resize(bytesAvailable);
            }

            DWORD bytesRead = 0;

            size_t i;
            if (buffer.size() < static_cast<size_t>(bytesAvailable)) i = buffer.size();
            else i = static_cast<size_t>(bytesAvailable);

            if (ReadFile(pipeHandle, buffer.data(), static_cast<DWORD>(i), &bytesRead, nullptr)) {

                if (bytesRead > 0) {
                    std::string data(buffer.data(), bytesRead);

                    if (isError) {
                        std::lock_guard<std::mutex> lock(m_errorMutex);
                        // 检查是否超出最大缓冲区
                        if (m_errorBuffer.size() + data.size() > m_maxBufferSize) {
                            print(MES::_war, "<ProcessPipeWide> 错误缓冲区超限，自动清空");
                            m_errorBuffer.clear(); // 或者保留最后部分：m_errorBuffer = m_errorBuffer.substr(m_errorBuffer.size() - m_maxBufferSize/2);
                        }
                        m_errorBuffer += data;
                        m_errorCondition.notify_one();

                        if (m_errorCallback) {
                            m_errorCallback(data);
                        }
                        print(MES::_log, "<ProcessPipeWide> 收到错误输出 (" + std::to_string(bytesRead) + " 字节)");
                    }
                    else {

                        std::lock_guard<std::mutex> lock(m_outputMutex);
                        if (m_outputBuffer.size() + data.size() > m_maxBufferSize) {
                            print(MES::_war, "<ProcessPipeWide> 输出缓冲区超限，自动清空");
                            m_outputBuffer.clear();
                        }
                        m_outputBuffer += data;
                        m_outputCondition.notify_one();

                        if (m_outputCallback) {
                            m_outputCallback(data);
                        }
                        print(MES::_log, "<ProcessPipeWide> 收到标准输出 (" + std::to_string(bytesRead) + " 字节)");
                    }
                }
            }
            else {
                DWORD error = GetLastError();
                if (error != ERROR_BROKEN_PIPE) {
                    print(MES::_err, "<ProcessPipeWide> 读取管道失败，错误代码: " + std::to_string(error));
                }
            }
        }

        /**
         * @brief 关闭所有管道句柄
         */
        void closePipes() {
            auto closeHandle = [](HANDLE& handle) {
                if (handle && handle != INVALID_HANDLE_VALUE) {
                    CloseHandle(handle);
                    handle = nullptr;
                }
            };

            closeHandle(m_hChildStd_IN_Rd);
            closeHandle(m_hChildStd_IN_Wr);
            closeHandle(m_hChildStd_OUT_Rd);
            closeHandle(m_hChildStd_OUT_Wr);
            closeHandle(m_hChildStd_ERR_Rd);
            closeHandle(m_hChildStd_ERR_Wr);
        }

    private:
        // 配置参数（宽字符存储）
        std::wstring m_executablePath;
        std::vector<std::wstring> m_args;
        std::wstring m_workingDir;
        size_t m_readBufferSize;

        size_t m_maxBufferSize = 1024 * 1024 * 10; // 缓冲最大字符
        size_t m_maxReadSize = 20 * 1024 * 1024;

        // 状态标志
        std::atomic<bool> m_isRunning;
        
        // 进程和线程句柄
        HANDLE m_processHandle;
        HANDLE m_threadHandle;
        
        // 管道句柄
        HANDLE m_hChildStd_IN_Rd;   // 子进程标准输入读取端
        HANDLE m_hChildStd_IN_Wr;   // 子进程标准输入写入端（父进程写入）
        HANDLE m_hChildStd_OUT_Rd;  // 子进程标准输出读取端（父进程读取）
        HANDLE m_hChildStd_OUT_Wr;  // 子进程标准输出写入端
        HANDLE m_hChildStd_ERR_Rd;  // 子进程标准错误读取端（父进程读取）
        HANDLE m_hChildStd_ERR_Wr;  // 子进程标准错误写入端
        
        // 线程
        std::thread m_readThread;
        
        // 缓冲区（UTF-8 编码）
        std::string m_outputBuffer;
        std::string m_errorBuffer;
        
        // 同步原语
        std::mutex m_mutex;
        std::mutex m_outputMutex;
        std::mutex m_errorMutex;
        std::condition_variable m_outputCondition;
        std::condition_variable m_errorCondition;
        
        // 回调函数
        OutputCallback m_outputCallback;
        ErrorCallback m_errorCallback;
        ExitCallback m_exitCallback;
    };

} // namespace wide