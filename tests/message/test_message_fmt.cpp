/**
 * @file test_message_fmt.cpp
 * @brief message 模块 {} 格式化与分层架构测试
 *
 * 验证：
 *   1. 内置占位符替换（EXE_PATH, SYSTEM_TYPE, DATE, TIME, TIMESTAMP, PID, TID）
 *   2. {} 位置参数格式化（int, double, string, const char* 等）
 *   3. 两阶段处理（先内置占位符，再 {} 替换）
 *   4. 安全降级（{} 数量不匹配时输出错误提示，不崩溃）
 *   5. 自定义占位符注册
 *   6. 便捷宏（LOG_INFO, LOG_LOG, LOG_WARN, LOG_ERROR）
 *   7. 旧接口兼容（原有 print() 调用不变）
 */

#include "message/print.hpp"
#include <iostream>
#include <string>

static int g_passed = 0;
static int g_failed = 0;

#define TEST_ASSERT(expr, msg) do { \
    if (expr) { \
        g_passed++; \
    } else { \
        g_failed++; \
        std::cerr << "  [FAIL] " << msg << " (" #expr ")" << std::endl; \
    } \
} while(0)

// ============================================================
//  测试1：内置占位符替换
// ============================================================
void test_builtin_placeholders() {
    std::cout << "\n=== 测试1：内置占位符替换 ===" << std::endl;

    // 测试 replace_placeholders 基本功能
    std::string result1 = MES::fmt::replace_placeholders("{PID}");
    TEST_ASSERT(!result1.empty(), "PID 应非空");
    TEST_ASSERT(result1 != "{PID}", "PID 应被替换");
    std::cout << "  {PID} → " << result1 << std::endl;

    std::string result2 = MES::fmt::replace_placeholders("{TID}");
    TEST_ASSERT(!result2.empty(), "TID 应非空");
    std::cout << "  {TID} → " << result2 << std::endl;

    std::string result3 = MES::fmt::replace_placeholders("{DATE}");
    TEST_ASSERT(result3.size() == 10, "DATE 格式应为 YYYY-MM-DD (10字符)");
    std::cout << "  {DATE} → " << result3 << std::endl;

    std::string result4 = MES::fmt::replace_placeholders("{TIME}");
    TEST_ASSERT(result4.size() == 8, "TIME 格式应为 HH:MM:SS (8字符)");
    std::cout << "  {TIME} → " << result4 << std::endl;

    std::string result5 = MES::fmt::replace_placeholders("{TIMESTAMP}");
    TEST_ASSERT(result5.size() == 19, "TIMESTAMP 格式应为 YYYY-MM-DD HH:MM:SS (19字符)");
    std::cout << "  {TIMESTAMP} → " << result5 << std::endl;

    std::string result6 = MES::fmt::replace_placeholders("{EXE_PATH}");
    TEST_ASSERT(!result6.empty(), "EXE_PATH 应非空");
    std::cout << "  {EXE_PATH} → " << result6 << std::endl;

    std::string result7 = MES::fmt::replace_placeholders("{SYSTEM_TYPE}");
    TEST_ASSERT(!result7.empty(), "SYSTEM_TYPE 应非空");
    std::cout << "  {SYSTEM_TYPE} → " << result7 << std::endl;

    // 多个内置占位符组合
    std::string combined = MES::fmt::replace_placeholders(
        "日期:{DATE} 时间:{TIME} PID:{PID}");
    TEST_ASSERT(combined.find("{") == std::string::npos, "所有内置占位符应被替换");
    std::cout << "  组合 → " << combined << std::endl;
}

// ============================================================
//  测试2：{} 位置参数格式化
// ============================================================
void test_format_args() {
    std::cout << "\n=== 测试2：{} 位置参数格式化 ===" << std::endl;

    // 单参数
    std::string r1 = MES::fmt::format("值={}", 42);
    TEST_ASSERT(r1 == "值=42", "int 参数替换");
    std::cout << "  " << r1 << std::endl;

    // 多参数
    std::string r2 = MES::fmt::format("a={}, b={}, c={}", 1, 2.5, "hello");
    TEST_ASSERT(r2 == "a=1, b=2.500000, c=hello", "多类型参数替换");
    std::cout << "  " << r2 << std::endl;

    // string 类型
    std::string r3 = MES::fmt::format("name={}", std::string("Alice"));
    TEST_ASSERT(r3 == "name=Alice", "std::string 参数替换");
    std::cout << "  " << r3 << std::endl;

    // bool 类型
    std::string r4 = MES::fmt::format("flag={}", true);
    TEST_ASSERT(r4 == "flag=true", "bool 参数替换");
    std::cout << "  " << r4 << std::endl;

    // char 类型
    std::string r5 = MES::fmt::format("ch={}", 'A');
    TEST_ASSERT(r5 == "ch=A", "char 参数替换");
    std::cout << "  " << r5 << std::endl;

    // 无 {} 的字符串
    std::string r6 = MES::fmt::format("无占位符");
    TEST_ASSERT(r6 == "无占位符", "无 {} 原样返回");
    std::cout << "  " << r6 << std::endl;
}

// ============================================================
//  测试3：两阶段处理（内置占位符 + {} 参数）
// ============================================================
void test_two_stage() {
    std::cout << "\n=== 测试3：两阶段处理 ===" << std::endl;

    std::string result = MES::fmt::format_with_placeholders(
        "路径:{EXE_PATH}, 值:{}", 42);
    // 内置占位符应被替换，{} 应被参数替换
    TEST_ASSERT(result.find("{EXE_PATH}") == std::string::npos,
                "内置占位符应被替换");
    TEST_ASSERT(result.find("{}") == std::string::npos,
                "{} 应被参数替换");
    TEST_ASSERT(result.find("值:42") != std::string::npos,
                "参数值应出现在结果中");
    std::cout << "  " << result << std::endl;

    // 同时使用多个内置占位符和 {} 参数
    std::string result2 = MES::fmt::format_with_placeholders(
        "系统:{SYSTEM_TYPE}, 时间:{TIMESTAMP}, x={}", 100);
    TEST_ASSERT(result2.find("{") == std::string::npos, "所有占位符应被替换");
    std::cout << "  " << result2 << std::endl;
}

// ============================================================
//  测试4：安全降级（{} 数量不匹配）
// ============================================================
void test_error_handling() {
    std::cout << "\n=== 测试4：安全降级 ===" << std::endl;

    // {} 多于参数 → 附加错误提示
    std::string r1 = MES::fmt::format("a={}, b={}", 1);
    TEST_ASSERT(r1.find("[MES::fmt::error]") != std::string::npos,
                "参数不足时应有 error 提示");
    std::cout << "  参数不足: " << r1 << std::endl;

    // 参数多于 {} → 附加警告提示
    std::string r2 = MES::fmt::format("a={}", 1, 2, 3);
    TEST_ASSERT(r2.find("[MES::fmt::warning]") != std::string::npos,
                "参数多余时应有 warning 提示");
    std::cout << "  参数多余: " << r2 << std::endl;

    // 无 {} 但有参数 → 警告
    std::string r3 = MES::fmt::format("无占位符", 42);
    TEST_ASSERT(r3.find("[MES::fmt::warning]") != std::string::npos,
                "无 {} 但有参数时应有 warning 提示");
    std::cout << "  无 {} 有参数: " << r3 << std::endl;
}

// ============================================================
//  测试5：格式说明符 {:spec} 支持
// ============================================================
void test_format_spec() {
    std::cout << "\n=== 测试5：格式说明符 {:spec} 支持 ===" << std::endl;

    // 5.1 整数右对齐 {:>3}
    {
        std::string r = MES::fmt::format("Batch [{:>3}]", 1);
        TEST_ASSERT(r == "Batch [  1]", "{:>3} 整数右对齐宽度3");
        std::cout << "  {:>3}: " << r << std::endl;
    }

    // 5.2 浮点精度 {:.4f}
    {
        std::string r = MES::fmt::format("Loss {:.4f}", 3.1415926);
        TEST_ASSERT(r == "Loss 3.1416", "{:.4f} 四位小数");
        std::cout << "  {:.4f}: " << r << std::endl;
    }

    // 5.3 宽度+精度 {:5.2f}
    {
        std::string r = MES::fmt::format("Fwd {:5.2f}s", 3.456);
        TEST_ASSERT(r == "Fwd  3.46s", "{:5.2f} 宽度5两位小数");
        std::cout << "  {:5.2f}: " << r << std::endl;
    }

    // 5.4 一位小数 {:.1f}
    {
        std::string r = MES::fmt::format("ETA {:5.1f}s", 12.34);
        TEST_ASSERT(r == "ETA  12.3s", "{:5.1f} 宽度5一位小数");
        std::cout << "  {:5.1f}: " << r << std::endl;
    }

    // 5.5 混合 {} 和 {:spec}
    {
        std::string r = MES::fmt::format("Batch [{:>3}/{}]  Loss {:.4f}", 1, 100, 0.5678);
        TEST_ASSERT(r == "Batch [  1/100]  Loss 0.5678", "混合 {} 和 {:spec}");
        std::cout << "  混合: " << r << std::endl;
    }

    // 5.6 实际 yolov8 风格的 batch 日志（简化格式）
    {
        std::string r = MES::fmt::format(
            "  Batch [{:>3}/{}]  Fwd {:.2f}s  Bwd {:.2f}s  Loss {:.4f}  lr {:.6f}  ETA {:.1f}s",
            1, 1, 0.1234, 0.5678, 2.3456, 0.001, 10.5);
        TEST_ASSERT(r == "  Batch [  1/1]  Fwd 0.12s  Bwd 0.57s  Loss 2.3456  lr 0.001000  ETA 10.5s",
                    "yolov8 batch 日志格式");
        std::cout << "  yolov8 batch: " << r << std::endl;
    }

    // 5.7 {:3} 纯宽度（浮点）
    {
        std::string r = MES::fmt::format("val={:8}", 3.14);
        // 浮点默认右对齐，宽度8
        TEST_ASSERT(r.size() > 8 && r.find("3.14") != std::string::npos,
                    "{:8} 宽度8");
        std::cout << "  {:8}: " << r << std::endl;
    }

    // 5.8 空说明符 {:} 退化 {}
    {
        std::string r = MES::fmt::format("val={:}", 42);
        TEST_ASSERT(r == "val=42", "{:} 退化 {}");
        std::cout << "  {:}: " << r << std::endl;
    }

    // 5.9 未匹配的 {:...} → error 不崩溃
    {
        std::string r = MES::fmt::format("val={:.4f}, {}", 3.14);
        TEST_ASSERT(r.find("[MES::fmt::error]") != std::string::npos,
                    "{:.4f} 多占位符应有 error 提示");
        std::cout << "  {:spec} 参数不足: " << r << std::endl;
    }

    // 5.10 左对齐 {:<5}
    {
        std::string r = MES::fmt::format("x={:<5}x", 123);
        TEST_ASSERT(r == "x=123  x", "{:<5} 左对齐宽度5");
        std::cout << "  {:<5}: " << r << std::endl;
    }
}

// ============================================================
//  测试6：自定义占位符注册（原测试5）
// ============================================================
void test_custom_placeholder() {
    std::cout << "\n=== 测试5：自定义占位符 ===" << std::endl;

    MES::fmt::register_placeholder("BUILD", []() { return "v1.2.3"; });
    MES::fmt::register_placeholder("MY_NAME", []() { return "测试用户"; });

    std::string r1 = MES::fmt::replace_placeholders("版本:{BUILD}, 用户:{MY_NAME}");
    TEST_ASSERT(r1 == "版本:v1.2.3, 用户:测试用户", "自定义占位符替换");
    std::cout << "  " << r1 << std::endl;

    // 自定义 + 内置占位符混合
    std::string r2 = MES::fmt::replace_placeholders(
        "版本:{BUILD}, PID:{PID}, 日期:{DATE}");
    TEST_ASSERT(r2.find("{") == std::string::npos,
                "混合占位符应全部被替换");
    std::cout << "  混合: " << r2 << std::endl;
}

// ============================================================
//  测试6：便捷宏
// ============================================================
void test_macros() {
    std::cout << "\n=== 测试6：便捷宏 ===" << std::endl;

    // 这些宏调用不应崩溃
    LOG_INFO("宏测试: 值={}", 123);
    LOG_LOG("宏调试: {DATE} {TIME}");
    LOG_WARN("宏警告: PID={PID}");
    LOG_ERROR("宏错误: 系统={SYSTEM_TYPE}");

    TEST_ASSERT(true, "宏调用不应崩溃");
    std::cout << "  所有宏调用成功" << std::endl;
}

// ============================================================
//  测试7：旧接口兼容
// ============================================================
void test_old_interface_compat() {
    std::cout << "\n=== 测试7：旧接口兼容 ===" << std::endl;

    // 原有的 print 调用应完全兼容
    print(MES::_inf, "旧接口: 纯文本输出");
    print(MES::_inf, "旧接口: 带 ANSI 颜色");

    TEST_ASSERT(true, "旧接口调用不应崩溃");
    std::cout << "  旧接口兼容性验证通过" << std::endl;
}

// ============================================================
//  测试8：print 模板重载与内置占位符
// ============================================================
void test_print_template() {
    std::cout << "\n=== 测试8：print 模板重载 ===" << std::endl;

    // 使用内置占位符
    print(MES::_inf, "程序路径: {EXE_PATH}");
    print(MES::_inf, "系统: {SYSTEM_TYPE}");
    print(MES::_inf, "PID: {PID}, TID: {TID}");
    print(MES::_inf, "时间: {TIMESTAMP}");

    // 使用 {} 参数
    int a = 10, b = 20;
    print(MES::_inf, "计算和: a+b={}", a + b);
    print(MES::_inf, "浮点: pi={}", 3.14159);

    // 混合使用
    print(MES::_inf, "系统:{SYSTEM_TYPE}, 值:{}", 42);

    TEST_ASSERT(true, "print 模板重载调用不应崩溃");
    std::cout << "  print 模板重载验证通过" << std::endl;
}

int main() {
    std::cout << "============================================" << std::endl;
    std::cout << "  message 模块 {} 格式化与分层架构测试" << std::endl;
    std::cout << "============================================" << std::endl;

    test_builtin_placeholders();
    test_format_args();
    test_two_stage();
    test_error_handling();
    test_format_spec();
    test_custom_placeholder();
    test_macros();
    test_old_interface_compat();
    test_print_template();

    std::cout << "\n============================================" << std::endl;
    std::cout << "  结果: " << g_passed << " 通过, " << g_failed << " 失败" << std::endl;
    std::cout << "============================================" << std::endl;

    return g_failed > 0 ? 1 : 0;
}
