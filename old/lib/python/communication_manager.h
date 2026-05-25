#pragma once

#include "../communication/process_pipe_unified.h"
#include "../message/print.h"
#include "types.h"
#include <string>
#include <vector>
#include <atomic>

namespace python {

class CommunicationManager {
public:
    CommunicationManager() 
        : is_active_(false) {
    }

    ~CommunicationManager() {
        stop();
    }

    // 初始化通信管理器
    bool initialize(const std::string& py_path, const std::string& script_path, const std::vector<std::string>& args = {}) {
        python_path_ = py_path;
        script_path_ = script_path;
        args_ = args;

        return true;
    }

    // 启动通信
    bool start() {
        if (is_active_) {
            print(MES::_inf, "<CommunicationManager> 通信已经在运行");
            return true;
        }

        print(MES::_inf, "<CommunicationManager> 启动通信");

        // 构建命令行参数
        std::vector<std::string> cmd_args;
        cmd_args.push_back(script_path_);
        for (const auto& arg : args_) {
            cmd_args.push_back(arg);
        }

        // 初始化并启动Python进程
        pipe_.init(python_path_, cmd_args);
        if (pipe_.start()) {
            is_active_ = true;
            print(MES::_inf, "<CommunicationManager> 通信启动成功");
            return true;
        } else {
            print(MES::_err, "<CommunicationManager> 通信启动失败");
            return false;
        }
    }

    // 停止通信
    void stop() {
        if (!is_active_) {
            return;
        }

        print(MES::_inf, "<CommunicationManager> 停止通信");

        pipe_.stop();
        is_active_ = false;
        print(MES::_inf, "<CommunicationManager> 通信已停止");
    }

    // 发送命令到Python脚本
    bool send_command(const std::string& command, const std::string& data = "") {
        if (!is_active_) {
            print(MES::_err, "<CommunicationManager> 通信未激活，无法发送命令");
            return false;
        }

        // 构建命令消息
        std::string message = "COMMAND:" + command;
        if (!data.empty()) {
            message += ":" + data;
        }
        message += "\n"; // 添加换行符，确保Python脚本能正确读取命令

        // 发送命令
        if (pipe_.write(message)) {
            print(MES::_inf, "<CommunicationManager> 命令发送成功: " + command);
            return true;
        } else {
            print(MES::_err, "<CommunicationManager> 命令发送失败: " + command);
            return false;
        }
    }

    // 接收Python脚本的响应
    std::string receive_response(int timeout_ms = 1000) {
        if (!is_active_) {
            print(MES::_err, "<CommunicationManager> 通信未激活，无法接收响应");
            return "";
        }

        // 接收响应
        std::string response = pipe_.readOutput(timeout_ms);
        if (!response.empty()) {
            print(MES::_inf, "<CommunicationManager> 收到响应: " + response);
            return response;
        }
        return "";
    }

    // 检查通信是否激活
    bool is_active() const {
        return is_active_;
    }

    // 获取管道实例
    communication::ProcessPipeUnified& get_pipe() {
        return pipe_;
    }

private:
    std::string python_path_;
    std::string script_path_;
    std::vector<std::string> args_;
    std::atomic<bool> is_active_;
    communication::ProcessPipeUnified pipe_;
};

} // namespace python
