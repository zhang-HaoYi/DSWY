/**
 * @file test_thread.cpp
 * @brief 线程池模块测试
 * 
 * 测试线程池的基本功能：
 * - 初始化和关闭
 * - 任务提交
 * - 结果获取
 */

#include "thread/thread.hpp"
#include "message/print.hpp"
#include <iostream>
#include <chrono>

// 测试函数：计算斐波那契数列
int fibonacci(int n) {
    if (n <= 1) return n;
    return fibonacci(n - 1) + fibonacci(n - 2);
}

// 测试函数：模拟耗时操作
void simulate_work(int seconds) {
    std::this_thread::sleep_for(std::chrono::seconds(seconds));
    print(MES::_log, "<Test> 工作完成，耗时 " + std::to_string(seconds) + " 秒");
}

int main() {
    MES::get_console().set_console_utf8();
    
    print(MES::_inf, "========== 线程池模块测试 ==========");
    
    // 获取线程池实例
    auto& pool = thread::get_pool();
    
    // 初始化线程池：2个核心线程，允许扩展到4个
    print(MES::_inf, "初始化线程池...");
    pool.init(2, true, 4);
    
    if (!pool.is_initialized()) {
        print(MES::_err, "线程池初始化失败！");
        return 1;
    }
    
    print(MES::_inf, "线程池初始化成功");
    
    // 测试1：提交计算任务
    print(MES::_inf, "\n----- 测试1：计算任务 -----");
    auto task1 = pool.submit(fibonacci, 10);
    auto task2 = pool.submit(fibonacci, 15);
    auto task3 = pool.submit(fibonacci, 20);
    
    print(MES::_inf, "任务已提交，等待结果...");
    print(MES::_inf, "fibonacci(10) = " + std::to_string(task1.get()));
    print(MES::_inf, "fibonacci(15) = " + std::to_string(task2.get()));
    print(MES::_inf, "fibonacci(20) = " + std::to_string(task3.get()));
    
    // 测试2：提交Lambda任务
    print(MES::_inf, "\n----- 测试2：Lambda任务 -----");
    auto task4 = pool.submit([](int a, int b) {
        print(MES::_log, "<Lambda> 计算 " + std::to_string(a) + " + " + std::to_string(b));
        return a + b;
    }, 100, 200);
    
    print(MES::_inf, "100 + 200 = " + std::to_string(task4.get()));
    
    // 测试3：提交void任务
    print(MES::_inf, "\n----- 测试3：Void任务 -----");
    auto task5 = pool.submit([]() {
        print(MES::_log, "<Void> 这是一个无返回值的任务");
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    });
    
    task5.wait();
    print(MES::_inf, "Void任务完成");
    
    // 测试4：批量任务
    print(MES::_inf, "\n----- 测试4：批量任务 -----");
    std::vector<thread::task_token<int>> tasks;
    for (int i = 0; i < 5; ++i) {
        tasks.push_back(pool.submit([i]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(50 * (i + 1)));
            return i * i;
        }));
    }
    
    print(MES::_inf, "等待所有任务完成...");
    for (size_t i = 0; i < tasks.size(); ++i) {
        print(MES::_inf, "任务 " + std::to_string(i) + " 结果: " + std::to_string(tasks[i].get()));
    }
    
    // 关闭线程池
    print(MES::_inf, "\n----- 关闭线程池 -----");
    pool.shut_down();
    
    print(MES::_inf, "========== 测试完成 ==========");
    return 0;
}
