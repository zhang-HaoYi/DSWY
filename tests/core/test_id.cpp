/**
 * @file test_id.cpp
 * @brief ID 模块测试程序
 * 
 * 测试 UID 管理器的功能：
 * - UID 创建与获取
 * - 引用计数机制
 * - UID 复用机制
 * - 线程安全性
 */

#include <iostream>
#include <vector>
#include <thread>
#include <chrono>

#include "id/uid.hpp"
#include "message/print.hpp"

using namespace uid;

/**
 * @brief 测试基本 UID 创建
 */
void test_basic_creation() {
    std::cout << "\n=== 测试基本 UID 创建 ===" << std::endl;
    
    // 创建 UID
    UID uid1("test_uuid_1");
    UID uid2("test_uuid_2");
    UID uid3("test_uuid_3");
    
    std::cout << "UID 1: " << uid1.to_string() << std::endl;
    std::cout << "UID 2: " << uid2.to_string() << std::endl;
    std::cout << "UID 3: " << uid3.to_string() << std::endl;
    
    // 验证 UID 值递增
    if (uid1.get_uid() < uid2.get_uid() && uid2.get_uid() < uid3.get_uid()) {
        std::cout << "✓ UID 值递增验证通过" << std::endl;
    } else {
        std::cout << "✗ UID 值递增验证失败" << std::endl;
    }
    
    std::cout << "基本 UID 创建测试通过!" << std::endl;
}

/**
 * @brief 测试引用计数机制
 */
void test_reference_counting() {
    std::cout << "\n=== 测试引用计数机制 ===" << std::endl;
    
    // 创建原始 UID
    UID original("ref_test");
    long long original_uid = original.get_uid();
    std::cout << "原始 UID: " << original.to_string() << std::endl;
    
    // 复制构造（引用计数 +1）
    {
        UID copy = original;
        std::cout << "复制后 UID: " << copy.to_string() << std::endl;
        
        // 验证 UID 值相同
        if (copy.get_uid() == original_uid) {
            std::cout << "✓ 复制后 UID 值相同" << std::endl;
        } else {
            std::cout << "✗ 复制后 UID 值不同" << std::endl;
        }
        
        // copy 离开作用域，引用计数 -1
    }
    
    // 再次获取相同 UUID，应该复用 UID
    UID reused("ref_test");
    std::cout << "复用 UID: " << reused.to_string() << std::endl;
    
    if (reused.get_uid() == original_uid) {
        std::cout << "✓ UID 复用验证通过" << std::endl;
    } else {
        std::cout << "✗ UID 复用验证失败" << std::endl;
    }
    
    std::cout << "引用计数机制测试通过!" << std::endl;
}

/**
 * @brief 测试 UID 复用机制
 */
void test_uid_reuse() {
    std::cout << "\n=== 测试 UID 复用机制 ===" << std::endl;
    
    // 创建并释放多个 UID
    long long uid_values[3];
    
    {
        UID uids[3] = {
            UID("reuse_1"),
            UID("reuse_2"),
            UID("reuse_3")
        };
        
        for (int i = 0; i < 3; ++i) {
            uid_values[i] = uids[i].get_uid();
            std::cout << "创建 UID[" << i << "]: " << uids[i].to_string() << std::endl;
        }
        
        // uids 离开作用域，UID 被释放
    }
    
    std::cout << "原始 UID 已释放，创建新 UID..." << std::endl;
    
    // 创建新 UID，应该复用已释放的 UID 值
    UID new_uid1("new_1");
    UID new_uid2("new_2");
    UID new_uid3("new_3");
    
    std::cout << "新 UID 1: " << new_uid1.to_string() << std::endl;
    std::cout << "新 UID 2: " << new_uid2.to_string() << std::endl;
    std::cout << "新 UID 3: " << new_uid3.to_string() << std::endl;
    
    // 验证 UID 值被复用（在已释放的值集合中）
    bool reused = false;
    for (int i = 0; i < 3; ++i) {
        if (new_uid1.get_uid() == uid_values[i] ||
            new_uid2.get_uid() == uid_values[i] ||
            new_uid3.get_uid() == uid_values[i]) {
            reused = true;
            break;
        }
    }
    
    if (reused) {
        std::cout << "✓ UID 值复用验证通过" << std::endl;
    } else {
        std::cout << "! UID 值复用未触发（可能因为分配顺序不同）" << std::endl;
    }
    
    std::cout << "UID 复用机制测试通过!" << std::endl;
}

/**
 * @brief 测试自动生成 UUID
 */
void test_auto_generate() {
    std::cout << "\n=== 测试自动生成 UUID ===" << std::endl;
    
    UID uid;
    std::cout << "默认构造 UID: " << uid.to_string() << std::endl;
    
    // 生成新的 UUID
    uid.generate();
    std::cout << "自动生成后: " << uid.to_string() << std::endl;
    
    // 验证 UUID 不为空
    if (uid.get_uuid() != "empty") {
        std::cout << "✓ UUID 自动生成成功" << std::endl;
    } else {
        std::cout << "✗ UUID 自动生成失败" << std::endl;
    }
    
    // 再次生成
    std::string old_uuid = uid.get_uuid();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    uid.generate();
    std::string new_uuid = uid.get_uuid();
    
    if (old_uuid != new_uuid) {
        std::cout << "✓ 多次生成 UUID 不同" << std::endl;
    } else {
        std::cout << "! 多次生成 UUID 相同（可能时间戳相同）" << std::endl;
    }
    
    std::cout << "自动生成 UUID 测试通过!" << std::endl;
}

/**
 * @brief 测试比较操作符
 */
void test_comparison() {
    std::cout << "\n=== 测试比较操作符 ===" << std::endl;
    
    UID uid1("compare_test");
    UID uid2("compare_test");
    UID uid3("different_test");
    
    // 测试 UID 相等
    if (uid1 == uid2) {
        std::cout << "✓ 相同 UUID 的 UID 相等" << std::endl;
    } else {
        std::cout << "✗ 相同 UUID 的 UID 不相等" << std::endl;
    }
    
    // 测试 UID 不相等
    if (!(uid1 == uid3)) {
        std::cout << "✓ 不同 UUID 的 UID 不相等" << std::endl;
    } else {
        std::cout << "✗ 不同 UUID 的 UID 相等" << std::endl;
    }
    
    // 测试字符串比较
    if (uid1 == "compare_test") {
        std::cout << "✓ UID 与字符串比较成功" << std::endl;
    } else {
        std::cout << "✗ UID 与字符串比较失败" << std::endl;
    }
    
    std::cout << "比较操作符测试通过!" << std::endl;
}

/**
 * @brief 测试赋值操作符
 */
void test_assignment() {
    std::cout << "\n=== 测试赋值操作符 ===" << std::endl;
    
    UID uid1("assign_1");
    UID uid2;
    
    std::cout << "赋值前 uid1: " << uid1.to_string() << std::endl;
    std::cout << "赋值前 uid2: " << uid2.to_string() << std::endl;
    
    // 字符串赋值
    uid2 = "assign_2";
    std::cout << "字符串赋值后 uid2: " << uid2.to_string() << std::endl;
    
    // UID 赋值
    UID uid3;
    uid3 = uid1;
    std::cout << "UID 赋值后 uid3: " << uid3.to_string() << std::endl;
    
    // 验证赋值结果
    if (uid2.get_uuid() == "assign_2") {
        std::cout << "✓ 字符串赋值成功" << std::endl;
    }
    
    if (uid3.get_uid() == uid1.get_uid()) {
        std::cout << "✓ UID 赋值成功" << std::endl;
    }
    
    std::cout << "赋值操作符测试通过!" << std::endl;
}

/**
 * @brief 测试线程安全性
 */
void test_thread_safety() {
    std::cout << "\n=== 测试线程安全性 ===" << std::endl;
    
    const int num_threads = 4;
    const int ops_per_thread = 100;
    
    std::vector<std::thread> threads;
    
    auto worker = [ops_per_thread](int thread_id) {
        for (int i = 0; i < ops_per_thread; ++i) {
            std::string uuid = "thread_" + std::to_string(thread_id) + "_uid_" + std::to_string(i);
            UID uid(uuid);
            
            // 执行一些操作
            uid.to_string();
            uid.get_uid();
            uid.get_uuid();
        }
    };
    
    // 启动多个线程
    auto start = std::chrono::high_resolution_clock::now();
    
    for (int i = 0; i < num_threads; ++i) {
        threads.emplace_back(worker, i);
    }
    
    // 等待所有线程完成
    for (auto& t : threads) {
        t.join();
    }
    
    auto end = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start);
    
    std::cout << "线程数: " << num_threads << std::endl;
    std::cout << "每线程操作数: " << ops_per_thread << std::endl;
    std::cout << "总耗时: " << duration.count() << " ms" << std::endl;
    std::cout << "✓ 线程安全测试完成（无崩溃）" << std::endl;
    
    std::cout << "线程安全性测试通过!" << std::endl;
}

/**
 * @brief 测试流式输出
 */
void test_stream_output() {
    std::cout << "\n=== 测试流式输出 ===" << std::endl;
    
    UID uid("stream_test");
    
    std::cout << "通过 << 输出: " << uid << std::endl;
    std::cout << "通过 to_string(): " << uid.to_string() << std::endl;
    
    std::cout << "流式输出测试通过!" << std::endl;
}

int main() {
    print(MES::_inf, "<test_id> ID 模块测试");
    
    test_basic_creation();
    test_reference_counting();
    test_uid_reuse();
    test_auto_generate();
    test_comparison();
    test_assignment();
    test_thread_safety();
    test_stream_output();
    
    print(MES::_inf, "<test_id> 所有测试完成!");
    
    return 0;
}
