#pragma once

#include "communication_manager.h"
#include "../message/print.h"
#include "types.h"
#include <string>
#include <vector>
#include <atomic>

namespace python {

class ScriptProcessManager {
public:
    ScriptProcessManager() 
        : status_(SCRIPT_STOPPED),
          pid_(0) {
    }

    ~ScriptProcessManager() {
        stop();
    }

    // 初始化脚本进程管理器
    bool initialize(const std::string& py_path, const std::string& script_path, const std::vector<std::string>& args = {}) {
        python_path_ = py_path;
        script_path_ = script_path;
        args_ = args;

        return communication_manager_.initialize(py_path, script_path, args);
    }

    // 启动脚本进程
    bool start() {
        if (status_ == SCRIPT_RUNNING) {
            print(MES::_inf, "<ScriptProcessManager> 脚本已经在运行");
            return true;
        }

        status_ = SCRIPT_STARTING;
        print(MES::_inf, "<ScriptProcessManager> 启动脚本进程");

        if (communication_manager_.start()) {
            status_ = SCRIPT_RUNNING;
            print(MES::_inf, "<ScriptProcessManager> 脚本进程启动成功");
            return true;
        } else {
            status_ = SCRIPT_ERROR;
            print(MES::_err, "<ScriptProcessManager> 脚本进程启动失败");
            return false;
        }
    }

    // 停止脚本进程
    void stop() {
        if (status_ == SCRIPT_STOPPED) {
            return;
        }

        status_ = SCRIPT_STOPPING;
        print(MES::_inf, "<ScriptProcessManager> 停止脚本进程");

        communication_manager_.stop();
        status_ = SCRIPT_STOPPED;
        print(MES::_inf, "<ScriptProcessManager> 脚本进程已停止");
    }

    // 重启脚本进程
    bool restart() {
        stop();
        return start();
    }

    // 发送命令到脚本
    bool send_command(const std::string& command, const std::string& data = "") {
        if (status_ != SCRIPT_RUNNING) {
            print(MES::_err, "<ScriptProcessManager> 脚本未运行，无法发送命令");
            return false;
        }

        return communication_manager_.send_command(command, data);
    }

    // 接收脚本响应
    std::string receive_response(int timeout_ms = 1000) {
        if (status_ != SCRIPT_RUNNING) {
            print(MES::_err, "<ScriptProcessManager> 脚本未运行，无法接收响应");
            return "";
        }

        return communication_manager_.receive_response(timeout_ms);
    }

    // 获取脚本状态
    ScriptStatus get_status() const {
        return status_;
    }

    // 获取通信管理器
    CommunicationManager& get_communication_manager() {
        return communication_manager_;
    }

    // 检查脚本是否在运行
    bool is_running() const {
        return status_ == SCRIPT_RUNNING && communication_manager_.is_active();
    }

private:
    std::string python_path_;
    std::string script_path_;
    std::vector<std::string> args_;
    ScriptStatus status_;
    
    // 跨平台进程 ID 类型
    #if defined(_WIN32) || defined(_WIN64)
        DWORD pid_;
    #else
        pid_t pid_;
    #endif
    
    CommunicationManager communication_manager_;
};

} // namespace python
