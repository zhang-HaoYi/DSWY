/**
 * @file test_aria2.cpp
 * @brief aria2 模块测试程序
 * @details 测试 aria2 下载管理功能
 * 
 * 依赖：
 * - nlohmann_json（vcpkg install nlohmann-json）
 * - cpp-httplib（vcpkg install httplib）
 * 
 * 如果未安装依赖，此测试将仅输出提示信息
 */

#include "message/print.hpp"
#include <iostream>

// 检查依赖是否可用
#if __has_include(<nlohmann/json.hpp>) && __has_include(<httplib.h>)
#ifndef MYLIB_ARIA2_DEPS_AVAILABLE
#define MYLIB_ARIA2_DEPS_AVAILABLE
#endif
#include "communication/aria2/aria2_rpc.hpp"
#include <thread>
#include <chrono>
#endif

/**
 * @brief 测试 aria2 服务状态
 */
void test_service_status() {
#ifdef MYLIB_ARIA2_DEPS_AVAILABLE
    print(MES::_inf, "========== aria2 服务状态测试 ==========");
    
    // 检查 aria2c 是否可用
    print(MES::_inf, "--- 检查 aria2c ---");
    if (aria2_rpc::aria2_client::is_aria2c_available()) {
        print(MES::_inf, "aria2c 在 PATH 中可用");
    } else {
        print(MES::_war, "aria2c 未在 PATH 中找到");
        print(MES::_inf, "请将 aria2c 添加到 PATH，或放在 res/Ariac/ 目录下");
    }
    
    // 检查服务是否运行
    print(MES::_inf, "--- 检查服务状态 ---");
    if (aria2_rpc::aria2_client::is_service_running()) {
        print(MES::_inf, "aria2 RPC 服务正在运行");
    } else {
        print(MES::_inf, "aria2 RPC 服务未运行");
    }
    
    print(MES::_inf, "========== aria2 服务状态测试完成 ==========");
#else
    print(MES::_war, "aria2 依赖不可用，跳过服务状态测试");
#endif
}

/**
 * @brief 测试下载任务管理
 */
void test_download_tasks() {
#ifdef MYLIB_ARIA2_DEPS_AVAILABLE
    print(MES::_inf, "========== 下载任务测试 ==========");
    
    try {
        // 创建客户端（自动启动 aria2c）
        print(MES::_inf, "--- 创建 aria2 客户端 ---");
        print(MES::_inf, "注意：aria2c 需要在 PATH 中或 res/Ariac/ 目录下");
        
        aria2_rpc::aria2_client client("http://localhost:6800/jsonrpc", true);
        
        // 获取全局统计
        print(MES::_inf, "--- 获取全局统计 ---");
        auto stat = client.get_global_stat();
        print(MES::_log, "统计信息: " + stat.dump(2));
        
        // 获取活动任务
        print(MES::_inf, "--- 获取活动任务 ---");
        auto active = client.tell_active();
        print(MES::_inf, "活动任务数: " + std::to_string(active.size()));
        
        // 获取等待任务
        auto waiting = client.tell_waiting();
        print(MES::_inf, "等待任务数: " + std::to_string(waiting.size()));
        
        // 获取已停止任务
        auto stopped = client.tell_stopped();
        print(MES::_inf, "已停止任务数: " + std::to_string(stopped.size()));
        
    } catch (const std::exception& e) {
        print(MES::_err, "错误: " + std::string(e.what()));
        print(MES::_inf, "请确保 aria2c 正在运行或已安装");
    }
    
    print(MES::_inf, "========== 下载任务测试完成 ==========");
#else
    print(MES::_war, "aria2 依赖不可用，跳过下载任务测试");
#endif
}

/**
 * @brief 测试进度监控
 */
void test_progress_monitor() {
#ifdef MYLIB_ARIA2_DEPS_AVAILABLE
    print(MES::_inf, "========== 进度监控测试 ==========");
    
    try {
        aria2_rpc::aria2_client client("http://localhost:6800/jsonrpc", true);
        
        // 获取活动任务
        auto active_gids = client.tell_active();
        
        if (active_gids.empty()) {
            print(MES::_inf, "没有活动任务");
        } else {
            for (const auto& gid : active_gids) {
                auto status = client.tell_status(gid);
                
                print(MES::_inf, "--- 任务 " + gid + " ---");
                print(MES::_log, "状态: " + status.status);
                
                if (status.total_length > 0) {
                    int progress = static_cast<int>(
                        status.completed_length * 100 / status.total_length
                    );
                    print(MES::_log, "进度: " + std::to_string(progress) + "%");
                }
                
                print(MES::_log, "下载速度: " + 
                      std::to_string(status.download_speed / 1024) + " KB/s");
                
                if (!status.files.empty()) {
                    print(MES::_log, "文件: " + status.files[0]);
                }
            }
        }
        
    } catch (const std::exception& e) {
        print(MES::_err, "错误: " + std::string(e.what()));
    }
    
    print(MES::_inf, "========== 进度监控测试完成 ==========");
#else
    print(MES::_war, "aria2 依赖不可用，跳过进度监控测试");
#endif
}

int main() {
    print(MES::_inf, "========== aria2 模块测试程序 ==========");
    
#ifdef MYLIB_ARIA2_DEPS_AVAILABLE
    print(MES::_inf, "库版本: " + aria2_rpc::aria2_client::version());
    
    // 测试服务状态
    test_service_status();
    
    // 测试下载任务
    test_download_tasks();
    
    // 测试进度监控
    test_progress_monitor();
#else
    print(MES::_war, "aria2 模块依赖未安装");
    print(MES::_inf, "请通过 vcpkg 安装依赖:");
    print(MES::_inf, "  vcpkg install nlohmann-json");
    print(MES::_inf, "  vcpkg install httplib");
    print(MES::_inf, "然后重新构建项目");
#endif
    
    print(MES::_inf, "========== aria2 模块测试完成 ==========");
    return 0;
}
