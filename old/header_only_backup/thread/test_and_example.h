#pragma once
// ==================== 使用示例 ====================
#include"pool.h"
#include"../message/print.h"

#include <chrono>

int pool_test_main() {
    // 示例1：固定大小线程池（不允许扩展）
    {
       //std::cout << "=== 固定大小线程池（核心线程数=4）===\n";
        print(MES::_inf, "<pool_test_main> === 固定大小线程池（核心线程数=4）===");
        auto& pool = thread::thread_pool::get_instance();

        pool.init(4, false);

        std::vector<task_token<int>> tokens;
        for (int i = 0; i < 10; ++i) {
            tokens.push_back(pool.submit([i]() {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                //std::cout << "Task " << i << " executed by thread " << std::this_thread::get_id() << std::endl;
                print(MES::_inf, "任务 " + std::to_string(i) + " 被线程执行 " );
                return i * i;
                                         }));
        }

        for (auto& token : tokens) {
            //std::cout << "Result: " << token.get() << std::endl;
            print(MES::_inf, "结果：" + std::to_string(token.get()));
        }
    }

    // 示例2：动态扩展线程池（允许临时线程）
    {
        //std::cout << "\n=== 动态扩展线程池（核心线程数=2，最大线程数=6）===\n";
        print(MES::_inf, "\n=== 动态扩展线程池（核心线程数=2，最大线程数=6）===");
        //thread_pool pool(2, true, 6);  // 核心2，最大6，允许扩展
        auto& pool = thread::thread_pool::get_instance();

        pool.shut_down();  // 先关闭原有线程池

        pool.init(4, true ,20);
        std::vector<task_token<int>> tokens;
        // 提交大量任务，触发临时线程创建
        for (int i = 0; i < 20; ++i) {
            tokens.push_back(pool.submit([i]() {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                //std::cout << "Task " << i << " executed by thread " << std::this_thread::get_id() << std::endl;
                print(MES::_inf, "任务 " + std::to_string(i) + " 被线程执行 " );
                return i * 2;
                                         }));
        }

        for (auto& token : tokens) {
            //std::cout << "Result: " << token.get() << std::endl;
            print(MES::_inf, "结果：" + std::to_string(token.get()));
        }
    }
    thread::pool.shut_down();
    return 0;
}