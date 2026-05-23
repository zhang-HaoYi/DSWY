#pragma once

#include"python.h"
#include "script_process_manager.h"
#include "../message/print.h"
#include "types.h"
#include <string>
#include <vector>

namespace python {

class ServiceManager {
public:
    ServiceManager() 
        : status_(STOPPED) {
    }

    ~ServiceManager() {
        stop();
    }

    // 初始化服务管理器
    bool initialize(const std::string& script_path, const std::vector<std::string>& args = {},const std::string& py_path=python::python_path.string()) {
        python_path_ = py_path;
        script_path_ = script_path;
        args_ = args;

        return script_process_manager_.initialize(py_path, script_path, args);
    }

    // 启动服务
    bool start() {
        if (status_ == RUNNING) {
            print(MES::_inf, "<ServiceManager> 服务已经在运行");
            return true;
        }

        status_ = STARTING;
        print(MES::_inf, "<ServiceManager> 启动服务");

        if (script_process_manager_.start()) {
            status_ = RUNNING;
            print(MES::_inf, "<ServiceManager> 服务启动成功");
            return true;
        } else {
            status_ = SERVICE_ERROR;
            print(MES::_err, "<ServiceManager> 服务启动失败");
            return false;
        }
    }

    // 停止服务
    void stop() {
        if (status_ == STOPPED) {
            return;
        }

        status_ = STOPPING;
        print(MES::_inf, "<ServiceManager> 停止服务");

        script_process_manager_.stop();
        status_ = STOPPED;
        print(MES::_inf, "<ServiceManager> 服务已停止");
    }

    // 重启服务
    bool restart() {
        stop();
        return start();
    }

    // 发送命令到脚本
    bool send_command(const std::string& command, const std::string& data = "") {
        return script_process_manager_.send_command(command, data);
    }

    // 接收脚本响应
    std::string receive_response(int timeout_ms = 1000) {
        return script_process_manager_.receive_response(timeout_ms);
    }

    // 获取服务状态
    ServiceStatus get_status() const {
        return status_;
    }

    // 获取脚本进程管理器
    ScriptProcessManager& get_script_process_manager() {
        return script_process_manager_;
    }

    // 检查服务是否在运行
    bool is_running() const {
        return status_ == RUNNING && script_process_manager_.is_running();
    }

private:
    std::string python_path_;
    std::string script_path_;
    std::vector<std::string> args_;
    ServiceStatus status_;
    ScriptProcessManager script_process_manager_;
};

} // namespace python
