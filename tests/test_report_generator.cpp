/**
 * @file test_report_generator.cpp
 * @brief 测试报告生成器验证程序
 *
 * 验证 test_report_generator.h 的文本和 HTML 报告生成功能。
 * 使用 debug::test 框架。
 */

#include <debug/test.hpp>
#include "test_report_generator.h"

#include <string>
#include <vector>

using namespace debug::test;

// ============================================================
// 测试 1: 报告条目基本功能
// ============================================================
DEBUG_TEST(report_generator, basic_entries) {
    report_generator rpt;

    report_entry e1;
    e1.suite_name = "math";
    e1.test_name = "add";
    e1.passed = true;
    e1.elapsed_ms = 1.5;
    rpt.add_entry(e1);

    report_entry e2;
    e2.suite_name = "math";
    e2.test_name = "div";
    e2.passed = false;
    e2.elapsed_ms = 2.0;
    e2.failure_message = "division by zero";
    rpt.add_entry(e2);

    report_entry e3;
    e3.suite_name = "string";
    e3.test_name = "concat";
    e3.passed = true;
    e3.crashed = false;
    e3.elapsed_ms = 0.5;
    rpt.add_entry(e3);

    DEBUG_EXPECT_EQ(rpt.entries().size(), static_cast<size_t>(3));

    auto stats = rpt.get_stats();
    DEBUG_EXPECT_EQ(stats.total, 3);
    DEBUG_EXPECT_EQ(stats.passed, 2);
    DEBUG_EXPECT_EQ(stats.failed, 1);
    DEBUG_EXPECT_EQ(stats.crashed, 0);
}

// ============================================================
// 测试 2: 文本报告生成
// ============================================================
DEBUG_TEST(report_generator, text_report) {
    report_generator rpt;

    report_entry e1;
    e1.suite_name = "math";
    e1.test_name = "add";
    e1.passed = true;
    e1.elapsed_ms = 1.0;
    rpt.add_entry(e1);

    report_entry e2;
    e2.suite_name = "math";
    e2.test_name = "div";
    e2.passed = false;
    e2.elapsed_ms = 2.0;
    e2.failure_message = "division by zero";
    rpt.add_entry(e2);

    std::string text = rpt.generate_text();
    DEBUG_EXPECT_FALSE(text.empty());
    // 应包含统计信息
    DEBUG_EXPECT_TRUE(text.find("测试报告") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("[PASS]") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("[FAIL]") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("add") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("div") != std::string::npos);
    // 应包含失败原因
    DEBUG_EXPECT_TRUE(text.find("division by zero") != std::string::npos);
}

// ============================================================
// 测试 3: HTML 报告生成
// ============================================================
DEBUG_TEST(report_generator, html_report) {
    report_generator rpt;

    report_entry e1;
    e1.suite_name = "math";
    e1.test_name = "add";
    e1.passed = true;
    e1.elapsed_ms = 1.0;
    rpt.add_entry(e1);

    report_entry e2;
    e2.suite_name = "string";
    e2.test_name = "concat";
    e2.passed = false;
    e2.elapsed_ms = 2.5;
    e2.failure_message = "length mismatch";
    rpt.add_entry(e2);

    report_entry e3;
    e3.suite_name = "crash";
    e3.test_name = "segfault";
    e3.passed = false;
    e3.crashed = true;
    e3.elapsed_ms = 0.1;
    e3.failure_message = "SIGSEGV";
    rpt.add_entry(e3);

    std::string html = rpt.generate_html();
    DEBUG_EXPECT_FALSE(html.empty());
    // 应包含 HTML 结构
    DEBUG_EXPECT_TRUE(html.find("<!DOCTYPE html>") != std::string::npos);
    DEBUG_EXPECT_TRUE(html.find("</html>") != std::string::npos);
    // 应包含统计信息
    DEBUG_EXPECT_TRUE(html.find("测试报告") != std::string::npos);
    DEBUG_EXPECT_TRUE(html.find("崩溃") != std::string::npos);
    // 应包含失败原因
    DEBUG_EXPECT_TRUE(html.find("length mismatch") != std::string::npos);
    DEBUG_EXPECT_TRUE(html.find("SIGSEGV") != std::string::npos);
}

// ============================================================
// 测试 4: 写入文件
// ============================================================
DEBUG_TEST(report_generator, write_files) {
    report_generator rpt;

    report_entry e;
    e.suite_name = "test";
    e.test_name = "sample";
    e.passed = true;
    e.elapsed_ms = 0.5;
    rpt.add_entry(e);

    // 写入文本文件
    bool text_ok = rpt.write_text("test_report_temp.txt");
    DEBUG_EXPECT_TRUE(text_ok);

    // 读取并验证
    std::ifstream ifs("test_report_temp.txt");
    DEBUG_EXPECT_TRUE(ifs.good());
    if (ifs) {
        std::string content((std::istreambuf_iterator<char>(ifs)),
                            std::istreambuf_iterator<char>());
        DEBUG_EXPECT_FALSE(content.empty());
        DEBUG_EXPECT_TRUE(content.find("sample") != std::string::npos);
    }

    // 清理
    std::remove("test_report_temp.txt");
}

// ============================================================
// 测试 5: 清空报告
// ============================================================
DEBUG_TEST(report_generator, clear) {
    report_generator rpt;

    report_entry e;
    e.suite_name = "test";
    e.test_name = "item";
    e.passed = true;
    rpt.add_entry(e);

    DEBUG_EXPECT_EQ(rpt.entries().size(), static_cast<size_t>(1));
    rpt.clear();
    DEBUG_EXPECT_EQ(rpt.entries().size(), static_cast<size_t>(0));
}

// ============================================================
// 测试 6: 全部通过/全部失败场景
// ============================================================
DEBUG_TEST(report_generator, all_pass_and_all_fail) {
    // 全部通过
    report_generator pass_rpt;
    for (int i = 0; i < 5; ++i) {
        report_entry e;
        e.suite_name = "all_pass";
        e.test_name = "test_" + std::to_string(i);
        e.passed = true;
        pass_rpt.add_entry(e);
    }
    auto pass_stats = pass_rpt.get_stats();
    DEBUG_EXPECT_EQ(pass_stats.total, 5);
    DEBUG_EXPECT_EQ(pass_stats.passed, 5);
    DEBUG_EXPECT_EQ(pass_stats.failed, 0);

    // 全部失败
    report_generator fail_rpt;
    for (int i = 0; i < 3; ++i) {
        report_entry e;
        e.suite_name = "all_fail";
        e.test_name = "test_" + std::to_string(i);
        e.passed = false;
        e.failure_message = "intentional failure";
        fail_rpt.add_entry(e);
    }
    auto fail_stats = fail_rpt.get_stats();
    DEBUG_EXPECT_EQ(fail_stats.total, 3);
    DEBUG_EXPECT_EQ(fail_stats.passed, 0);
    DEBUG_EXPECT_EQ(fail_stats.failed, 3);
}

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}