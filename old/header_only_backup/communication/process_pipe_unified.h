#pragma once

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
#include <optional>

#if defined(_WIN32) || defined(_WIN64)
    #include <windows.h>
#else
    #include <unistd.h>
    #include <sys/types.h>
    #include <sys/wait.h>
    #include <sys/select.h>
    #include <signal.h>
    #include <fcntl.h>
    #include <poll.h>
    #include <cstring>
    #include <errno.h>
#endif

#include"../message/print.h"
#include"../thread/task_token.h"
#include"../thread/pool.h"

namespace communication {

#if defined(_WIN32) || defined(_WIN64)
    inline std::wstring utf8_to_wide(const std::string& utf8) {
        if (utf8.empty()) return L"";
        int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
        if (wlen <= 0) return L"";
        std::wstring wide(wlen - 1, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, &wide[0], wlen);
        return wide;
    }

    inline std::string wide_to_utf8(const std::wstring& wide) {
        if (wide.empty()) return "";
        int len = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (len <= 0) return "";
        std::string utf8(len - 1, '\0');
        WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, &utf8[0], len, nullptr, nullptr);
        return utf8;
    }
#endif

    class ProcessPipeUnified {
    public:
        using OutputCallback = std::function<void(const std::string&)>;
        using ErrorCallback = std::function<void(const std::string&)>;
#if defined(_WIN32) || defined(_WIN64)
        using ExitCallback = std::function<void(DWORD)>;
#else
        using ExitCallback = std::function<void(int)>;
#endif

        ProcessPipeUnified() : 
            m_useUnicode(true),
            m_maxBufferSize(1024 * 1024 * 10),
            m_maxReadSize(20 * 1024 * 1024),
            m_readBufferSize(m_maxBufferSize + 32),
            m_isRunning(false)
#if defined(_WIN32) || defined(_WIN64)
            ,m_processHandle(nullptr),
            m_threadHandle(nullptr),
            m_hChildStd_IN_Rd(nullptr),
            m_hChildStd_IN_Wr(nullptr),
            m_hChildStd_OUT_Rd(nullptr),
            m_hChildStd_OUT_Wr(nullptr),
            m_hChildStd_ERR_Rd(nullptr),
            m_hChildStd_ERR_Wr(nullptr)
#else
            ,m_childPid(-1),
            m_stdinPipe{-1, -1},
            m_stdoutPipe{-1, -1},
            m_stderrPipe{-1, -1}
#endif
            {}

        ProcessPipeUnified(const std::string& executablePath, 
                       const std::vector<std::string>& args = {},
                       const std::string& workingDir = "",
                       bool useUnicode = true)
        {
            init(executablePath, args, workingDir, useUnicode);
        }

        void init(const std::string& executablePath, 
                  const std::vector<std::string>& args = {},
                  const std::string& workingDir = "",
                  bool useUnicode = true) {
            m_executablePath = executablePath;
            m_args = args;
            m_workingDir = workingDir;
            m_useUnicode = useUnicode;
            m_maxBufferSize = 1024 * 1024 * 10;
            m_maxReadSize = 20 * 1024 * 1024;
            m_readBufferSize = m_maxBufferSize + 32;
            m_isRunning = false;
#if defined(_WIN32) || defined(_WIN64)
            m_processHandle = nullptr;
            m_threadHandle = nullptr;
            m_hChildStd_IN_Rd = nullptr;
            m_hChildStd_IN_Wr = nullptr;
            m_hChildStd_OUT_Rd = nullptr;
            m_hChildStd_OUT_Wr = nullptr;
            m_hChildStd_ERR_Rd = nullptr;
            m_hChildStd_ERR_Wr = nullptr;
#else
            m_childPid = -1;
            m_stdinPipe[0] = -1; m_stdinPipe[1] = -1;
            m_stdoutPipe[0] = -1; m_stdoutPipe[1] = -1;
            m_stderrPipe[0] = -1; m_stderrPipe[1] = -1;
#endif
            m_readTaskToken.reset();
            print(MES::_inf, "<ProcessPipeUnified> 创建管道通信对象，程序路径: " + executablePath);
        }

        ~ProcessPipeUnified() {
            stop();
            print(MES::_inf, "<ProcessPipeUnified> 对象销毁");
        }

        bool start() {
            std::lock_guard<std::mutex> lock(m_mutex);
            
            if (m_isRunning) {
                print(MES::_err, "<ProcessPipeUnified> 进程已在运行中");
                return false;
            }

            print(MES::_inf, "<ProcessPipeUnified> 正在启动进程...");

#if defined(_WIN32) || defined(_WIN64)
            if (!createPipesWindows()) {
                print(MES::_err, "<ProcessPipeUnified> 创建管道失败");
                return false;
            }

            if (!createChildProcessWindows()) {
                print(MES::_err, "<ProcessPipeUnified> 创建子进程失败");
                closePipesWindows();
                return false;
            }

            m_isRunning = true;
            m_readTaskToken = thread::pool.submit([this]() {
                this->readOutputThreadWindows();
            });
            
            print(MES::_inf, "<ProcessPipeUnified> 进程启动成功，PID: " + std::to_string(GetProcessId(m_processHandle)));
#else
            if (!createPipesLinux()) {
                print(MES::_err, "<ProcessPipeUnified> 创建管道失败");
                return false;
            }

            if (!createChildProcessLinux()) {
                print(MES::_err, "<ProcessPipeUnified> 创建子进程失败");
                closePipesLinux();
                return false;
            }

            m_isRunning = true;
            m_readTaskToken = thread::pool.submit([this]() {
                this->readOutputThreadLinux();
            });
            
            print(MES::_inf, "<ProcessPipeUnified> 进程启动成功，PID: " + std::to_string(m_childPid));
#endif
            return true;
        }

        void stop() {
            std::lock_guard<std::mutex> lock(m_mutex);
            
            if (!m_isRunning) {
                return;
            }

            print(MES::_inf, "<ProcessPipeUnified> 正在停止进程...");

            m_isRunning = false;
            
#if defined(_WIN32) || defined(_WIN64)
            if (m_hChildStd_IN_Wr) {
                CloseHandle(m_hChildStd_IN_Wr);
                m_hChildStd_IN_Wr = nullptr;
            }

            if (m_processHandle) {
                if (WaitForSingleObject(m_processHandle, 1000) == WAIT_TIMEOUT) {
                    print(MES::_war, "<ProcessPipeUnified> 进程未正常退出，强制终止");
                    TerminateProcess(m_processHandle, 0);
                }
                
                CloseHandle(m_processHandle);
                m_processHandle = nullptr;
            }

            closePipesWindows();
#else
            if (m_stdinPipe[1] >= 0) {
                close(m_stdinPipe[1]);
                m_stdinPipe[1] = -1;
            }

            if (m_childPid > 0) {
                int status;
                if (waitpid(m_childPid, &status, WNOHANG) == 0) {
                    print(MES::_war, "<ProcessPipeUnified> 进程未正常退出，发送 SIGTERM");
                    kill(m_childPid, SIGTERM);
                    usleep(100000);
                    if (waitpid(m_childPid, &status, WNOHANG) == 0) {
                        kill(m_childPid, SIGKILL);
                    }
                }
                waitpid(m_childPid, &status, 0);
            }

            closePipesLinux();
#endif

            print(MES::_inf, "<ProcessPipeUnified> 进程已停止");
        }

        bool isProcessAlive() const {
#if defined(_WIN32) || defined(_WIN64)
            if (m_processHandle == INVALID_HANDLE_VALUE || m_processHandle == nullptr) {
                return false;
            }
            DWORD exitCode = 0;
            if (GetExitCodeProcess(m_processHandle, &exitCode)) {
                return exitCode == STILL_ACTIVE;
            }
            return false;
#else
            if (m_childPid <= 0) {
                return false;
            }
            int status;
            return waitpid(m_childPid, &status, WNOHANG) == 0;
#endif
        }

        void setMaxBufferSize(size_t maxBytes) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_maxBufferSize = maxBytes;
        }

        int write(const std::string& data) {
            return write(data.c_str(), data.size());
        }

        int write(const char* buffer, size_t size) {
            std::lock_guard<std::mutex> lock(m_mutex);
            
#if defined(_WIN32) || defined(_WIN64)
            if (!m_isRunning || !m_hChildStd_IN_Wr) {
                print(MES::_err, "<ProcessPipeUnified> 无法写入，进程未运行或管道未就绪");
                return -1;
            }

            DWORD bytesWritten = 0;
            if (!WriteFile(m_hChildStd_IN_Wr, buffer, static_cast<DWORD>(size), &bytesWritten, nullptr)) {
                DWORD error = GetLastError();
                print(MES::_err, "<ProcessPipeUnified> 写入失败，错误代码: " + std::to_string(error));
                return -1;
            }

            print(MES::_log, "<ProcessPipeUnified> 写入 " + std::to_string(bytesWritten) + " 字节数据");
            return static_cast<int>(bytesWritten);
#else
            if (!m_isRunning || m_stdinPipe[1] < 0) {
                print(MES::_err, "<ProcessPipeUnified> 无法写入，进程未运行或管道未就绪");
                return -1;
            }

            ssize_t bytesWritten = ::write(m_stdinPipe[1], buffer, size);
            if (bytesWritten < 0) {
                print(MES::_err, "<ProcessPipeUnified> 写入失败，错误: " + std::string(strerror(errno)));
                return -1;
            }

            print(MES::_log, "<ProcessPipeUnified> 写入 " + std::to_string(bytesWritten) + " 字节数据");
            return static_cast<int>(bytesWritten);
#endif
        }

        std::string readOutput(int timeoutMs = 0) {
            std::unique_lock<std::mutex> lock(m_outputMutex);
            
            if (timeoutMs > 0) {
                if (!m_outputCondition.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                    [this]() { return !m_outputBuffer.empty(); })) {
                    return "";
                }
            } else if (m_outputBuffer.empty()) {
                return "";
            }

            std::string result = m_outputBuffer;
            m_outputBuffer.clear();
            return result;
        }

        std::string readError(int timeoutMs = 0) {
            std::unique_lock<std::mutex> lock(m_errorMutex);
            
            if (timeoutMs > 0) {
                if (!m_errorCondition.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                    [this]() { return !m_errorBuffer.empty(); })) {
                    return "";
                }
            } else if (m_errorBuffer.empty()) {
                return "";
            }

            std::string result = m_errorBuffer;
            m_errorBuffer.clear();
            return result;
        }

        bool isRunning() const {
            return m_isRunning;
        }

#if defined(_WIN32) || defined(_WIN64)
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
#else
        int getExitCode() const {
            if (m_childPid <= 0) {
                return 0;
            }
            int status;
            if (waitpid(m_childPid, &status, WNOHANG) > 0) {
                if (WIFEXITED(status)) {
                    return WEXITSTATUS(status);
                } else if (WIFSIGNALED(status)) {
                    return -WTERMSIG(status);
                }
            }
            return -1;
        }
#endif

        void setOutputCallback(OutputCallback callback) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_outputCallback = callback;
        }

        void setErrorCallback(ErrorCallback callback) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_errorCallback = callback;
        }

#if defined(_WIN32) || defined(_WIN64)
        void setExitCallback(ExitCallback callback) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_exitCallback = callback;
        }
#else
        void setExitCallback(ExitCallback callback) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_exitCallback = callback;
        }
#endif

        void setReadBufferSize(size_t size) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_readBufferSize = size;
        }

#if defined(_WIN32) || defined(_WIN64)
        HANDLE getProcessHandle() const {
            return m_processHandle;
        }
#else
        pid_t getProcessId() const {
            return m_childPid;
        }
#endif

    private:
        ProcessPipeUnified(const ProcessPipeUnified&) = delete;
        ProcessPipeUnified& operator=(const ProcessPipeUnified&) = delete;

#if defined(_WIN32) || defined(_WIN64)
        bool createPipesWindows() {
            SECURITY_ATTRIBUTES saAttr;
            saAttr.nLength = sizeof(SECURITY_ATTRIBUTES);
            saAttr.bInheritHandle = TRUE;
            saAttr.lpSecurityDescriptor = nullptr;

            if (!CreatePipe(&m_hChildStd_IN_Rd, &m_hChildStd_IN_Wr, &saAttr, 0)) {
                print(MES::_err, "<ProcessPipeUnified> 创建标准输入管道失败");
                return false;
            }

            if (!CreatePipe(&m_hChildStd_OUT_Rd, &m_hChildStd_OUT_Wr, &saAttr, 0)) {
                print(MES::_err, "<ProcessPipeUnified> 创建标准输出管道失败");
                return false;
            }

            if (!CreatePipe(&m_hChildStd_ERR_Rd, &m_hChildStd_ERR_Wr, &saAttr, 0)) {
                print(MES::_err, "<ProcessPipeUnified> 创建标准错误管道失败");
                return false;
            }

            if (!SetHandleInformation(m_hChildStd_IN_Wr, HANDLE_FLAG_INHERIT, 0) ||
                !SetHandleInformation(m_hChildStd_OUT_Rd, HANDLE_FLAG_INHERIT, 0) ||
                !SetHandleInformation(m_hChildStd_ERR_Rd, HANDLE_FLAG_INHERIT, 0)) {
                print(MES::_err, "<ProcessPipeUnified> 设置句柄继承属性失败");
                return false;
            }

            print(MES::_log, "<ProcessPipeUnified> 管道创建成功");
            return true;
        }

        bool createChildProcessWindows() {
            if (m_useUnicode) {
                return createChildProcessUnicode();
            } else {
                return createChildProcessAnsi();
            }
        }

        bool createChildProcessUnicode() {
            std::wstring commandLine = L"\"" + utf8_to_wide(m_executablePath) + L"\"";
            for (const auto& arg : m_args) {
                commandLine += L" \"" + utf8_to_wide(arg) + L"\"";
            }

            print(MES::_log, "<ProcessPipeUnified> 命令行: " + wide_to_utf8(commandLine));

            STARTUPINFOW si;
            ZeroMemory(&si, sizeof(si));
            si.cb = sizeof(si);
            si.hStdError = m_hChildStd_ERR_Wr;
            si.hStdOutput = m_hChildStd_OUT_Wr;
            si.hStdInput = m_hChildStd_IN_Rd;
            si.dwFlags |= STARTF_USESTDHANDLES;

            PROCESS_INFORMATION pi;
            ZeroMemory(&pi, sizeof(pi));

            const wchar_t* workingDir = m_workingDir.empty() ? nullptr : utf8_to_wide(m_workingDir).c_str();

            if (!CreateProcessW(
                nullptr,
                const_cast<wchar_t*>(commandLine.c_str()),
                nullptr,
                nullptr,
                TRUE,
                CREATE_NO_WINDOW,
                nullptr,
                workingDir,
                &si,
                &pi)) {
                
                DWORD error = GetLastError();
                print(MES::_err, "<ProcessPipeUnified> 创建进程失败，错误代码: " + std::to_string(error));
                return false;
            }

            m_processHandle = pi.hProcess;
            m_threadHandle = pi.hThread;

            CloseHandle(pi.hThread);
            m_threadHandle = nullptr;
            
            CloseHandle(m_hChildStd_IN_Rd);
            CloseHandle(m_hChildStd_OUT_Wr);
            CloseHandle(m_hChildStd_ERR_Wr);
            m_hChildStd_IN_Rd = nullptr;
            m_hChildStd_OUT_Wr = nullptr;
            m_hChildStd_ERR_Wr = nullptr;

            return true;
        }

        bool createChildProcessAnsi() {
            std::string commandLine = "\"" + m_executablePath + "\"";
            for (const auto& arg : m_args) {
                commandLine += " \"" + arg + "\"";
            }

            print(MES::_log, "<ProcessPipeUnified> 命令行: " + commandLine);

            STARTUPINFOA si;
            ZeroMemory(&si, sizeof(si));
            si.cb = sizeof(si);
            si.hStdError = m_hChildStd_ERR_Wr;
            si.hStdOutput = m_hChildStd_OUT_Wr;
            si.hStdInput = m_hChildStd_IN_Rd;
            si.dwFlags |= STARTF_USESTDHANDLES;

            PROCESS_INFORMATION pi;
            ZeroMemory(&pi, sizeof(pi));

            const char* workingDir = m_workingDir.empty() ? nullptr : m_workingDir.c_str();

            if (!CreateProcessA(
                nullptr,
                const_cast<char*>(commandLine.c_str()),
                nullptr,
                nullptr,
                TRUE,
                CREATE_NO_WINDOW,
                nullptr,
                workingDir,
                &si,
                &pi)) {
                
                DWORD error = GetLastError();
                print(MES::_err, "<ProcessPipeUnified> 创建进程失败，错误代码: " + std::to_string(error));
                return false;
            }

            m_processHandle = pi.hProcess;
            m_threadHandle = pi.hThread;

            CloseHandle(pi.hThread);
            m_threadHandle = nullptr;
            
            CloseHandle(m_hChildStd_IN_Rd);
            CloseHandle(m_hChildStd_OUT_Wr);
            CloseHandle(m_hChildStd_ERR_Wr);
            m_hChildStd_IN_Rd = nullptr;
            m_hChildStd_OUT_Wr = nullptr;
            m_hChildStd_ERR_Wr = nullptr;

            return true;
        }

        void readOutputThreadWindows() {
            HANDLE handles[2] = { m_hChildStd_OUT_Rd, m_hChildStd_ERR_Rd };
            std::vector<char> buffer(m_readBufferSize);

            while (m_isRunning) {
                DWORD result = WaitForMultipleObjects(2, handles, FALSE, 100);

                if (result == WAIT_OBJECT_0) {
                    readFromPipeWindows(m_hChildStd_OUT_Rd, buffer, false);
                } else if (result == WAIT_OBJECT_0 + 1) {
                    readFromPipeWindows(m_hChildStd_ERR_Rd, buffer, true);
                } else if (result == WAIT_TIMEOUT) {
                    if (m_processHandle && WaitForSingleObject(m_processHandle, 0) == WAIT_OBJECT_0) {
                        print(MES::_log, "<ProcessPipeUnified> 子进程已退出");
                        m_isRunning = false;
                        break;
                    }
                    continue;
                } else {
                    DWORD error = GetLastError();
                    print(MES::_err, "<ProcessPipeUnified> 等待管道失败，错误代码: " + std::to_string(error));
                    m_isRunning = false;
                    break;
                }
            }

            if (m_processHandle) {
                DWORD exitCode = 0;
                GetExitCodeProcess(m_processHandle, &exitCode);
                
                print(MES::_log, "<ProcessPipeUnified> 进程退出，代码: " + std::to_string(exitCode));
                
                if (m_exitCallback) {
                    m_exitCallback(exitCode);
                }
            }
        }

        void readFromPipeWindows(HANDLE pipeHandle, std::vector<char>& buffer, bool isError) {
            DWORD bytesAvailable = 0;
            if (!PeekNamedPipe(pipeHandle, nullptr, 0, nullptr, &bytesAvailable, nullptr)) {
                DWORD error = GetLastError();
                if (error != ERROR_BROKEN_PIPE) {
                    print(MES::_err, "<ProcessPipeUnified> 检查管道数据失败，错误代码: " + std::to_string(error));
                    return;
                } else {
                    if (m_processHandle && WaitForSingleObject(m_processHandle, 0) == WAIT_OBJECT_0) {
                        print(MES::_log, "<ProcessPipeUnified> 子进程已退出（管道断开）");
                        DWORD bytesRead = 0;
                        std::vector<char> finalBuffer(4096);
                        if (ReadFile(pipeHandle, finalBuffer.data(), static_cast<DWORD>(finalBuffer.size()), &bytesRead, nullptr) && bytesRead > 0) {
                            std::string data(finalBuffer.data(), bytesRead);
                            if (isError) {
                                std::lock_guard<std::mutex> lock(m_errorMutex);
                                if (m_errorBuffer.size() + data.size() > m_maxBufferSize) {
                                    m_errorBuffer.clear();
                                }
                                m_errorBuffer += data;
                                m_errorCondition.notify_one();
                                if (m_errorCallback) {
                                    m_errorCallback(data);
                                }
                                print(MES::_log, "<ProcessPipeUnified> 管道断开时读取错误数据 " + std::to_string(bytesRead) + " 字节");
                            } else {
                                std::lock_guard<std::mutex> lock(m_outputMutex);
                                if (m_outputBuffer.size() + data.size() > m_maxBufferSize) {
                                    m_outputBuffer.clear();
                                }
                                m_outputBuffer += data;
                                m_outputCondition.notify_one();
                                if (m_outputCallback) {
                                    m_outputCallback(data);
                                }
                                print(MES::_log, "<ProcessPipeUnified> 管道断开时读取标准数据 " + std::to_string(bytesRead) + " 字节");
                            }
                        }
                        m_isRunning = false;
                    }
                    return;
                }
            }

            if (bytesAvailable == 0) {
                return;
            }

            if (bytesAvailable > m_maxReadSize) {
                bytesAvailable = static_cast<DWORD>(m_maxReadSize);
            }
                
            if (buffer.size() < bytesAvailable) {
                buffer.resize(bytesAvailable);
            }

            DWORD bytesRead = 0;

            size_t i = buffer.size() < static_cast<size_t>(bytesAvailable) ? buffer.size() : static_cast<size_t>(bytesAvailable);

            if (ReadFile(pipeHandle, buffer.data(), static_cast<DWORD>(i), &bytesRead, nullptr)) {

                if (bytesRead > 0) {
                    std::string data(buffer.data(), bytesRead);

                    if (isError) {
                        std::lock_guard<std::mutex> lock(m_errorMutex);
                        if (m_errorBuffer.size() + data.size() > m_maxBufferSize) {
                            print(MES::_war, "<ProcessPipeUnified> 错误缓冲区超限，自动清空");
                            m_errorBuffer.clear();
                        }
                        m_errorBuffer += data;
                        m_errorCondition.notify_one();

                        if (m_errorCallback) {
                            m_errorCallback(data);
                        }
                        print(MES::_log, "<ProcessPipeUnified> 收到错误输出 (" + std::to_string(bytesRead) + " 字节)");
                    }
                    else {

                        std::lock_guard<std::mutex> lock(m_outputMutex);
                        if (m_outputBuffer.size() + data.size() > m_maxBufferSize) {
                            print(MES::_war, "<ProcessPipeUnified> 输出缓冲区超限，自动清空");
                            m_outputBuffer.clear();
                        }
                        m_outputBuffer += data;
                        m_outputCondition.notify_one();

                        if (m_outputCallback) {
                            m_outputCallback(data);
                        }
                        print(MES::_log, "<ProcessPipeUnified> 收到标准输出 (" + std::to_string(bytesRead) + " 字节)");
                    }
                }
            }
            else {
                DWORD error = GetLastError();
                if (error != ERROR_BROKEN_PIPE) {
                    print(MES::_err, "<ProcessPipeUnified> 读取管道失败，错误代码: " + std::to_string(error));
                } else {
                    if (m_processHandle && WaitForSingleObject(m_processHandle, 0) == WAIT_OBJECT_0) {
                        print(MES::_log, "<ProcessPipeUnified> 子进程已退出（管道断开）");
                        m_isRunning = false;
                    }
                }
            }
        }

        void closePipesWindows() {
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
#else
        bool createPipesLinux() {
            if (pipe(m_stdinPipe) < 0) {
                print(MES::_err, "<ProcessPipeUnified> 创建标准输入管道失败: " + std::string(strerror(errno)));
                return false;
            }

            if (pipe(m_stdoutPipe) < 0) {
                print(MES::_err, "<ProcessPipeUnified> 创建标准输出管道失败: " + std::string(strerror(errno)));
                close(m_stdinPipe[0]);
                close(m_stdinPipe[1]);
                return false;
            }

            if (pipe(m_stderrPipe) < 0) {
                print(MES::_err, "<ProcessPipeUnified> 创建标准错误管道失败: " + std::string(strerror(errno)));
                close(m_stdinPipe[0]);
                close(m_stdinPipe[1]);
                close(m_stdoutPipe[0]);
                close(m_stdoutPipe[1]);
                return false;
            }

            print(MES::_log, "<ProcessPipeUnified> 管道创建成功");
            return true;
        }

        bool createChildProcessLinux() {
            std::string commandLine = m_executablePath;
            for (const auto& arg : m_args) {
                commandLine += " " + arg;
            }
            print(MES::_log, "<ProcessPipeUnified> 命令行: " + commandLine);

            m_childPid = fork();
            
            if (m_childPid < 0) {
                print(MES::_err, "<ProcessPipeUnified> fork 失败: " + std::string(strerror(errno)));
                return false;
            }

            if (m_childPid == 0) {
                dup2(m_stdinPipe[0], STDIN_FILENO);
                dup2(m_stdoutPipe[1], STDOUT_FILENO);
                dup2(m_stderrPipe[1], STDERR_FILENO);

                close(m_stdinPipe[0]);
                close(m_stdinPipe[1]);
                close(m_stdoutPipe[0]);
                close(m_stdoutPipe[1]);
                close(m_stderrPipe[0]);
                close(m_stderrPipe[1]);

                if (!m_workingDir.empty()) {
                    if (chdir(m_workingDir.c_str()) < 0) {
                        print(MES::_err, "<ProcessPipeUnified> 切换工作目录失败: " + std::string(strerror(errno)));
                        _exit(127);
                    }
                }

                std::vector<char*> argv;
                argv.push_back(const_cast<char*>(m_executablePath.c_str()));
                for (auto& arg : m_args) {
                    argv.push_back(const_cast<char*>(arg.c_str()));
                }
                argv.push_back(nullptr);

                execvp(m_executablePath.c_str(), argv.data());
                
                print(MES::_err, "<ProcessPipeUnified> execvp 失败: " + std::string(strerror(errno)));
                _exit(127);
            }

            close(m_stdinPipe[0]);
            close(m_stdoutPipe[1]);
            close(m_stderrPipe[1]);
            
            m_stdinPipe[0] = -1;
            m_stdoutPipe[1] = -1;
            m_stderrPipe[1] = -1;

            return true;
        }

        void readOutputThreadLinux() {
            std::vector<char> buffer(m_readBufferSize);

            while (m_isRunning) {
                struct pollfd fds[2];
                fds[0].fd = m_stdoutPipe[0];
                fds[0].events = POLLIN;
                fds[1].fd = m_stderrPipe[0];
                fds[1].events = POLLIN;

                int ret = poll(fds, 2, 100);

                if (ret < 0) {
                    if (errno == EINTR) continue;
                    print(MES::_err, "<ProcessPipeUnified> poll 失败: " + std::string(strerror(errno)));
                    m_isRunning = false;
                    break;
                }

                if (ret == 0) {
                    if (m_childPid > 0) {
                        int status;
                        if (waitpid(m_childPid, &status, WNOHANG) > 0) {
                            print(MES::_log, "<ProcessPipeUnified> 子进程已退出");
                            m_isRunning = false;
                            break;
                        }
                    }
                    continue;
                }

                if (fds[0].revents & (POLLIN | POLLHUP)) {
                    readFromPipeLinux(m_stdoutPipe[0], buffer, false);
                }

                if (fds[1].revents & (POLLIN | POLLHUP)) {
                    readFromPipeLinux(m_stderrPipe[0], buffer, true);
                }
            }

            if (m_childPid > 0) {
                int status;
                waitpid(m_childPid, &status, 0);
                
                int exitCode = 0;
                if (WIFEXITED(status)) {
                    exitCode = WEXITSTATUS(status);
                } else if (WIFSIGNALED(status)) {
                    exitCode = -WTERMSIG(status);
                }
                
                print(MES::_log, "<ProcessPipeUnified> 进程退出，代码: " + std::to_string(exitCode));
                
                if (m_exitCallback) {
                    m_exitCallback(exitCode);
                }
            }
        }

        void readFromPipeLinux(int fd, std::vector<char>& buffer, bool isError) {
            if (fd < 0) return;

            ssize_t bytesRead = read(fd, buffer.data(), buffer.size());
            
            if (bytesRead > 0) {
                std::string data(buffer.data(), bytesRead);

                if (isError) {
                    std::lock_guard<std::mutex> lock(m_errorMutex);
                    if (m_errorBuffer.size() + data.size() > m_maxBufferSize) {
                        print(MES::_war, "<ProcessPipeUnified> 错误缓冲区超限，自动清空");
                        m_errorBuffer.clear();
                    }
                    m_errorBuffer += data;
                    m_errorCondition.notify_one();

                    if (m_errorCallback) {
                        m_errorCallback(data);
                    }
                    print(MES::_log, "<ProcessPipeUnified> 收到错误输出 (" + std::to_string(bytesRead) + " 字节)");
                } else {
                    std::lock_guard<std::mutex> lock(m_outputMutex);
                    if (m_outputBuffer.size() + data.size() > m_maxBufferSize) {
                        print(MES::_war, "<ProcessPipeUnified> 输出缓冲区超限，自动清空");
                        m_outputBuffer.clear();
                    }
                    m_outputBuffer += data;
                    m_outputCondition.notify_one();

                    if (m_outputCallback) {
                        m_outputCallback(data);
                    }
                    print(MES::_log, "<ProcessPipeUnified> 收到标准输出 (" + std::to_string(bytesRead) + " 字节)");
                }
            } else if (bytesRead < 0) {
                if (errno != EAGAIN && errno != EINTR) {
                    print(MES::_err, "<ProcessPipeUnified> 读取管道失败: " + std::string(strerror(errno)));
                }
            } else {
                if (m_childPid > 0) {
                    int status;
                    if (waitpid(m_childPid, &status, WNOHANG) > 0) {
                        print(MES::_log, "<ProcessPipeUnified> 子进程已退出（管道断开）");
                        m_isRunning = false;
                    }
                }
            }
        }

        void closePipesLinux() {
            auto closeFd = [](int& fd) {
                if (fd >= 0) {
                    close(fd);
                    fd = -1;
                }
            };

            closeFd(m_stdinPipe[0]);
            closeFd(m_stdinPipe[1]);
            closeFd(m_stdoutPipe[0]);
            closeFd(m_stdoutPipe[1]);
            closeFd(m_stderrPipe[0]);
            closeFd(m_stderrPipe[1]);
        }
#endif

    private:
        std::string m_executablePath;
        std::vector<std::string> m_args;
        std::string m_workingDir;
        bool m_useUnicode;
        size_t m_maxBufferSize;
        size_t m_maxReadSize;
        size_t m_readBufferSize;

        std::atomic<bool> m_isRunning;
        
#if defined(_WIN32) || defined(_WIN64)
        HANDLE m_processHandle;
        HANDLE m_threadHandle;
        HANDLE m_hChildStd_IN_Rd;
        HANDLE m_hChildStd_IN_Wr;
        HANDLE m_hChildStd_OUT_Rd;
        HANDLE m_hChildStd_OUT_Wr;
        HANDLE m_hChildStd_ERR_Rd;
        HANDLE m_hChildStd_ERR_Wr;
#else
        pid_t m_childPid;
        int m_stdinPipe[2];
        int m_stdoutPipe[2];
        int m_stderrPipe[2];
#endif
        
        std::optional<task_token<void>> m_readTaskToken;
        
        std::string m_outputBuffer;
        std::string m_errorBuffer;
        
        std::mutex m_mutex;
        std::mutex m_outputMutex;
        std::mutex m_errorMutex;
        std::condition_variable m_outputCondition;
        std::condition_variable m_errorCondition;
        
        OutputCallback m_outputCallback;
        ErrorCallback m_errorCallback;
        ExitCallback m_exitCallback;
    };

} // namespace communication
