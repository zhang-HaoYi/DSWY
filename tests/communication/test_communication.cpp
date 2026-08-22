/**
 * @file test_communication.cpp
 * @brief 进程通信模块测试
 * 
 * 测试进程通信模块的基本功能：
 * - Shell命令执行
 * - 进程管道通信
 */

#include "communication/communication_module.hpp"
#include "message/print.hpp"
#include <iostream>
#include <chrono>

void test_shell() {
    print(MES::_inf, "\n----- 测试Shell命令 -----");
    
    // 测试简单命令
    print(MES::_inf, "执行命令: echo Hello World");
    std::string result = comm::shell("echo Hello World");
    print(MES::_inf, "输出: " + result);
    
    // 测试系统信息
    print(MES::_inf, "\n执行命令: hostname");
    result = comm::shell("hostname");
    print(MES::_inf, "主机名: " + result);
}

void test_process_pipe() {
    print(MES::_inf, "\n----- 测试进程管道 -----");
    
    comm::ProcessPipe pipe;
    
    // 初始化管道
    pipe.init("cmd.exe", {}, "");
    
    // 设置输出回调
    pipe.set_output_callback([](const std::string& data) {
        print(MES::_log, "<Output> " + data);
    });
    
    pipe.set_error_callback([](const std::string& data) {
        print(MES::_err, "<Error> " + data);
    });
    
    pipe.set_exit_callback([](unsigned long code) {
        print(MES::_inf, "进程退出，代码: " + std::to_string(code));
    });
    
    // 启动进程
    print(MES::_inf, "启动进程...");
    if (auto r = pipe.start(); r.ok()) {
        print(MES::_inf, "进程启动成功");

        // 写入命令
        print(MES::_inf, "发送命令: echo Test from pipe");
        if (pipe.write("echo Test from pipe\n") < 0) {
            print(MES::_err, "写入失败");
        }
        
        // 等待输出
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        
        // 读取输出
        std::string output = pipe.read_output(1000);
        if (!output.empty()) {
            print(MES::_inf, "读取到输出: " + output);
        }
        
        // 发送退出命令
        print(MES::_inf, "发送退出命令");
        if (pipe.write("exit\n") < 0) {
            print(MES::_err, "写入退出命令失败");
        }

        // 等待进程结束
        std::this_thread::sleep_for(std::chrono::milliseconds(500));

        // 停止进程
        pipe.stop();
        print(MES::_inf, "进程已停止");
    } else {
        print(MES::_err, "进程启动失败: " + r.error_string());
    }
}

void test_communication() {
    print(MES::_inf, "\n----- 测试进程通信类 -----");
    
    // 使用ping命令测试
    comm::Communication comm(L"ping.exe", L"127.0.0.1 -n 2");
    
    print(MES::_inf, "等待进程输出...");
    comm.read(3000);
    
    std::string data = comm.get_data();
    if (!data.empty()) {
        print(MES::_inf, "收到数据:\n" + data);
    }
    
    // 检查进程状态
    if (comm.is_process_running()) {
        print(MES::_inf, "进程仍在运行");
    } else {
        print(MES::_inf, "进程已结束");
    }
}

int main() {
    MES::get_console().set_console_utf8();
    
    print(MES::_inf, "========== 进程通信模块测试 ==========");
    
    test_shell();
    test_process_pipe();
    test_communication();
    
    print(MES::_inf, "\n========== 测试完成 ==========");
    return 0;
}
