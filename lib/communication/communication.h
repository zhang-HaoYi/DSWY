#pragma once
#include<string>
#include"../message/message.h"
#if defined(_WIN32) || defined(_WIN64)
#include<Windows.h>
#include <vector>
#include <chrono>
#include <thread>
#include <atomic>

class Communication {
public:
    Communication(std::wstring exe_path, std::wstring args = L"") {
        initialize_handles();

        SECURITY_ATTRIBUTES sa = { sizeof(SECURITY_ATTRIBUTES), NULL, TRUE };

        // 创建子->父管道 (STDOUT/STDERR)
        if (!CreatePipe(&hChildStd_OUT_Rd, &hChildStd_OUT_Wr, &sa, 16384)) { // 增加管道缓冲区
            close_handles();
            return;
        }
        if (!SetHandleInformation(hChildStd_OUT_Rd, HANDLE_FLAG_INHERIT, 0)) {
            close_handles();
            return;
        }

        // 创建父->子管道 (STDIN)
        if (!CreatePipe(&hChildStd_IN_Rd, &hChildStd_IN_Wr, &sa, 0) ||
            !SetHandleInformation(hChildStd_IN_Wr, HANDLE_FLAG_INHERIT, 0)) {
            close_handles();
            return;
        }

        print(_log, "<communication> Create pipes success");

        STARTUPINFO si = { sizeof(STARTUPINFO) };
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = hChildStd_IN_Rd;
        si.hStdOutput = hChildStd_OUT_Wr;
        si.hStdError = hChildStd_OUT_Wr;

        std::wstring cmd = args.empty() ? exe_path : exe_path + L" " + args;

        std::vector<wchar_t> cmdBuffer(cmd.size() + 1);
        wcscpy_s(cmdBuffer.data(), cmd.size() + 1, cmd.c_str());

        if (!CreateProcessW(NULL, cmdBuffer.data(), NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
            close_handles();
            return;
        }

        print(_out, "<communication> Create process success");

        // 安全关闭不需要的句柄
        safe_close_handle(hChildStd_IN_Rd);
        safe_close_handle(hChildStd_OUT_Wr);
        safe_close_handle(pi.hThread);
    }

    ~Communication() {
        close_handles();

        print(_out, "<communication> Destroy communication");
    }

    // 改进的读取函数，带智能缓冲
    void read(DWORD timeoutMs = 1000, DWORD minBytes = 1) {
        return_data.clear();
        DWORD totalRead = 0;
        DWORD lastReadTime = GetTickCount();
        DWORD lastDataSize = 0;
        const DWORD bufferSize = 10240; // 缓冲区
        char buffer[bufferSize];

        // 智能超时：当有持续数据流时延长超时
        auto should_continue = [&](DWORD currentTime) -> bool {
            // 情况1: 进程已结束，但还有数据
            if (!is_process_running() && lastDataSize > 0) return true;

            // 情况2: 有新数据到达
            if (totalRead > lastDataSize) {
                lastReadTime = currentTime;
                lastDataSize = totalRead;
                return true;
            }

            // 情况3: 超时检查
            return (currentTime - lastReadTime) < timeoutMs;
            };

        while (true) {
            DWORD currentTime = GetTickCount();
            if (!should_continue(currentTime)) break;

            DWORD bytesAvail = 0;
            DWORD bytesRead = 0;

            // 检查可用数据
            if (!PeekNamedPipe(hChildStd_OUT_Rd, NULL, 0, NULL, &bytesAvail, NULL)) {
                DWORD err = GetLastError();
                if (err == ERROR_BROKEN_PIPE || err == ERROR_HANDLE_EOF) {
                    break; // 管道已关闭
                }
                if (err != ERROR_IO_PENDING) {
                    break; // 其他错误
                }
            }

            // 读取可用数据（至少minBytes，最多bufferSize-1）
            if (bytesAvail >= minBytes) {
                //DWORD toRead = std::min(bytesAvail, bufferSize - 1);
                if (bytesAvail > bufferSize - 1) {
                    bytesAvail = bufferSize - 1;
                }
                DWORD toRead = bytesAvail;
                if (ReadFile(hChildStd_OUT_Rd, buffer, toRead, &bytesRead, NULL) && bytesRead > 0) {
                    return_data.append(buffer, bytesRead);
                    totalRead += bytesRead;
                }
            }

            // 防止CPU占用过高
            if (bytesAvail == 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }

        // 额外确保：如果进程结束，读取所有剩余数据
        if (!is_process_running()) {
            DWORD bytesAvail = 0;
            while (PeekNamedPipe(hChildStd_OUT_Rd, NULL, 0, NULL, &bytesAvail, NULL) && bytesAvail > 0) {
                DWORD bytesRead = 0;
                if (bytesAvail > bufferSize - 1) {
                    bytesAvail = bufferSize - 1;
                }
                DWORD toRead = bytesAvail;
                if (ReadFile(hChildStd_OUT_Rd, buffer, toRead, &bytesRead, NULL) && bytesRead > 0) {
                    return_data.append(buffer, bytesRead);
                    totalRead += bytesRead;
                    bytesAvail -= bytesRead;
                }
                else {
                    break;
                }
            }
        }
    }

    bool write(std::string data) {
        if (!hChildStd_IN_Wr) return false;

        DWORD bytesWritten = 0;
        DWORD remaining = static_cast<DWORD>(data.size());
        const char* ptr = data.c_str();

        // 防止写入阻塞，分块写入
        while (remaining > 0) {
            DWORD toWrite;
            if (remaining > 4096) {
                toWrite = 4096;
            }
            else {
                toWrite = remaining;
            }
            if (!WriteFile(hChildStd_IN_Wr, ptr, toWrite, &bytesWritten, NULL) || bytesWritten == 0) {
                return false;
            }
            ptr += bytesWritten;
            remaining -= bytesWritten;
        }
        return true;
    }

    std::string get_data() const {
        return return_data;
    }

    bool is_process_running() const {
        if (!pi.hProcess) return false;
        DWORD exitCode = STILL_ACTIVE;
        if (!GetExitCodeProcess(pi.hProcess, &exitCode)) {
            return false;
        }
        return exitCode == STILL_ACTIVE;
    }

private:
    void initialize_handles() {
        hChildStd_IN_Rd = hChildStd_IN_Wr = NULL;
        hChildStd_OUT_Rd = hChildStd_OUT_Wr = NULL;
        pi.hProcess = pi.hThread = NULL;
    }

    void safe_close_handle(HANDLE& handle) {
        if (handle) {
            CloseHandle(handle);
            handle = NULL;
        }
    }

    void close_handles() {
        // 首先刷新所有数据
        if (is_process_running() && hChildStd_OUT_Rd) {
            read(500); // 最后一次读取
        }

        safe_close_handle(hChildStd_IN_Rd);
        safe_close_handle(hChildStd_IN_Wr);
        safe_close_handle(hChildStd_OUT_Rd);
        safe_close_handle(hChildStd_OUT_Wr);

        if (pi.hProcess) {
            // 清理进程资源，但不等待
            safe_close_handle(pi.hProcess);
        }
        safe_close_handle(pi.hThread);
    }

    PROCESS_INFORMATION pi = { 0 };
    HANDLE hChildStd_IN_Rd = NULL, hChildStd_IN_Wr = NULL;
    HANDLE hChildStd_OUT_Rd = NULL, hChildStd_OUT_Wr = NULL;
    std::string return_data;
};
#endif