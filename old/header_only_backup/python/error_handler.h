#pragma once

#include "types.h"
#include "../message/print.h"
#include <string>
#include <functional>

namespace mylib {
namespace python {

// 错误类型
enum class ErrorType {
    NETWORK_ERROR,
    PROCESS_ERROR,
    COMMAND_ERROR,
    RESOURCE_ERROR,
    CONFIG_ERROR,
    UNKNOWN_ERROR
};

// 错误处理策略
enum class ErrorStrategy {
    RETRY,
    RESTART,
    IGNORE,
    FAIL
};

class ErrorHandler {
public:
    using ErrorCallback = std::function<void(const Error&)>;

    ErrorHandler() {
    }

    ~ErrorHandler() {
    }

    // 处理错误
    bool handle_error(const Error& error) {
        ErrorType error_type = get_error_type(error);
        ErrorStrategy strategy = get_error_strategy(error_type);

        log_error(error);

        switch (error_type) {
        case ErrorType::NETWORK_ERROR:
            return handle_network_error(error);
        case ErrorType::PROCESS_ERROR:
            return handle_process_error(error);
        case ErrorType::COMMAND_ERROR:
            return handle_command_error(error);
        case ErrorType::RESOURCE_ERROR:
            return handle_resource_error(error);
        case ErrorType::CONFIG_ERROR:
            return handle_config_error(error);
        default:
            return false;
        }
    }

    // 获取错误类型
    ErrorType get_error_type(const Error& error) {
        if (error.code == "E001" || error.code == "E002") {
            return ErrorType::NETWORK_ERROR;
        } else if (error.code == "E003" || error.code == "E004") {
            return ErrorType::PROCESS_ERROR;
        } else if (error.code == "E005" || error.code == "E006") {
            return ErrorType::COMMAND_ERROR;
        } else if (error.code == "E007" || error.code == "E008") {
            return ErrorType::RESOURCE_ERROR;
        } else if (error.code == "E009" || error.code == "E010") {
            return ErrorType::CONFIG_ERROR;
        } else {
            return ErrorType::UNKNOWN_ERROR;
        }
    }

    // 获取错误处理策略
    ErrorStrategy get_error_strategy(ErrorType error_type) {
        switch (error_type) {
        case ErrorType::NETWORK_ERROR:
            return ErrorStrategy::RETRY;
        case ErrorType::PROCESS_ERROR:
            return ErrorStrategy::RESTART;
        case ErrorType::COMMAND_ERROR:
            return ErrorStrategy::IGNORE;
        case ErrorType::RESOURCE_ERROR:
            return ErrorStrategy::RETRY;
        case ErrorType::CONFIG_ERROR:
            return ErrorStrategy::FAIL;
        default:
            return ErrorStrategy::FAIL;
        }
    }

    // 设置错误回调
    void set_error_callback(ErrorCallback callback) {
        error_callback_ = callback;
    }

    // 记录错误
    void log_error(const Error& error) {
        print(MES::_err, "<ErrorHandler> 错误: " + error.code + " - " + error.message);
        if (error_callback_) {
            error_callback_(error);
        }
    }

private:
    // 处理网络错误
    bool handle_network_error(const Error& error) {
        print(MES::_war, "<ErrorHandler> 处理网络错误: " + error.message);
        // 这里需要实现网络错误的处理逻辑
        // 暂时返回true表示处理成功
        return true;
    }

    // 处理进程错误
    bool handle_process_error(const Error& error) {
        print(MES::_war, "<ErrorHandler> 处理进程错误: " + error.message);
        // 这里需要实现进程错误的处理逻辑
        // 暂时返回true表示处理成功
        return true;
    }

    // 处理命令错误
    bool handle_command_error(const Error& error) {
        print(MES::_war, "<ErrorHandler> 处理命令错误: " + error.message);
        // 这里需要实现命令错误的处理逻辑
        // 暂时返回true表示处理成功
        return true;
    }

    // 处理资源错误
    bool handle_resource_error(const Error& error) {
        print(MES::_war, "<ErrorHandler> 处理资源错误: " + error.message);
        // 这里需要实现资源错误的处理逻辑
        // 暂时返回true表示处理成功
        return true;
    }

    // 处理配置错误
    bool handle_config_error(const Error& error) {
        print(MES::_war, "<ErrorHandler> 处理配置错误: " + error.message);
        // 这里需要实现配置错误的处理逻辑
        // 暂时返回true表示处理成功
        return true;
    }

private:
    ErrorCallback error_callback_;
};

} // namespace python
} // namespace mylib
