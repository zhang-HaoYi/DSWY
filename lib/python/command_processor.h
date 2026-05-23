#pragma once

#include "types.h"
#include "../message/print.h"
#include <functional>
#include <string>
#include <queue>
#include <mutex>
#include <chrono>

namespace mylib {
namespace python {

class CommandProcessor {
public:
    CommandProcessor() {
    }

    ~CommandProcessor() {
    }

    // 处理命令
    std::string process_command(const std::string& command, const std::string& data) {
        Command cmd;
        cmd.id = "cmd_" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
        cmd.command = command;
        cmd.data = data;
        cmd.timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch());

        return execute_command(cmd);
    }

    // 解析命令消息
    Command parse_command_message(const std::string& message) {
        Command cmd;
        // 简单解析，实际应用中可能需要更复杂的解析
        // 这里只是返回一个默认的命令对象
        cmd.id = "cmd_123";
        cmd.command = "execute";
        cmd.data = "{}";
        cmd.timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch());
        return cmd;
    }

    // 构建响应消息
    std::string build_response_message(const std::string& id, const std::string& status, const std::string& result) {
        long long timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();

        std::string response = "{";
        response += "\"type\": \"response\",";
        response += "\"id\": \"" + id + "\",";
        response += "\"status\": \"" + status + "\",";
        response += "\"result\": \"" + result + "\",";
        response += "\"timestamp\": " + std::to_string(timestamp);
        response += "}\n";

        return response;
    }

    // 构建错误消息
    std::string build_error_message(const std::string& id, const std::string& code, const std::string& message) {
        long long timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();

        std::string error = "{";
        error += "\"type\": \"error\",";
        error += "\"id\": \"" + id + "\",";
        error += "\"code\": \"" + code + "\",";
        error += "\"message\": \"" + message + "\",";
        error += "\"timestamp\": " + std::to_string(timestamp);
        error += "}\n";

        return error;
    }

    // 添加命令到队列
    void add_command(const Command& command) {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        command_queue_.push(command);
    }

    // 处理命令队列
    void process_command_queue() {
        while (!command_queue_.empty()) {
            std::lock_guard<std::mutex> lock(queue_mutex_);
            Command cmd = command_queue_.front();
            command_queue_.pop();
            execute_command(cmd);
        }
    }

private:
    // 执行具体命令
    std::string execute_command(const Command& command) {
        if (command.command == "execute") {
            return handle_execute_command(command.data);
        } else if (command.command == "get_status") {
            return handle_get_status_command();
        } else if (command.command == "set_config") {
            return handle_set_config_command(command.data);
        } else {
            return build_error_message(command.id, "E001", "Unknown command");
        }
    }

    // 处理执行命令
    std::string handle_execute_command(const std::string& data) {
        // 简单处理，实际应用中可能需要更复杂的解析
        // 这里只是返回成功
        return build_response_message("cmd_123", "success", "Function executed");
    }

    // 处理获取状态命令
    std::string handle_get_status_command() {
        // 这里需要实现获取状态的逻辑
        // 暂时返回成功
        return build_response_message("cmd_123", "success", "Status: running");
    }

    // 处理设置配置命令
    std::string handle_set_config_command(const std::string& data) {
        // 简单处理，实际应用中可能需要更复杂的解析
        // 这里只是返回成功
        return build_response_message("cmd_123", "success", "Config set");
    }

private:
    std::queue<Command> command_queue_;
    std::mutex queue_mutex_;
};

} // namespace python
} // namespace mylib
