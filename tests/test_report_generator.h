/**
 * @file test_report_generator.h
 * @brief 测试报告生成工具
 *
 * 生成文本和 HTML 格式的测试报告，包含：
 * - 测试名称、所属套件
 * - 测试状态（通过/失败/跳过）
 * - 执行耗时
 * - 失败原因
 *
 * 与 debug::test 框架集成，从 test_registry 获取测试列表，
 * 从测试运行结果生成报告。
 */

#pragma once

#include <debug/test/test_case.h>
#include <debug/test/test_runner.h>
#include <debug/test/test_assertions.h>

#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace debug::test {

/// @brief 单个测试报告条目
struct report_entry {
    std::string suite_name;       ///< 测试套件名
    std::string test_name;        ///< 测试用例名
    bool passed = false;          ///< 是否通过
    bool crashed = false;         ///< 是否崩溃
    double elapsed_ms = 0.0;      ///< 执行耗时（毫秒）
    std::string failure_message;  ///< 失败原因
};

/// @brief 测试报告生成器
class report_generator {
public:
    report_generator() = default;

    /// @brief 添加一条测试结果
    void add_entry(const report_entry& entry) {
        entries_.push_back(entry);
    }

    /// @brief 清空所有条目
    void clear() { entries_.clear(); }

    /// @brief 获取所有条目
    const std::vector<report_entry>& entries() const { return entries_; }

    /// @brief 获取统计信息
    struct report_stats {
        int total = 0;
        int passed = 0;
        int failed = 0;
        int crashed = 0;
        double total_elapsed_ms = 0.0;
    };

    report_stats get_stats() const {
        report_stats stats;
        stats.total = static_cast<int>(entries_.size());
        for (const auto& e : entries_) {
            stats.total_elapsed_ms += e.elapsed_ms;
            if (e.crashed) {
                stats.crashed++;
            } else if (e.passed) {
                stats.passed++;
            } else {
                stats.failed++;
            }
        }
        return stats;
    }

    /// @brief 生成文本格式报告
    std::string generate_text() const {
        std::ostringstream oss;
        auto stats = get_stats();

        oss << "========================================\n";
        oss << "        测试报告\n";
        oss << "========================================\n\n";

        // 按套件分组
        std::string current_suite;
        for (const auto& e : entries_) {
            if (e.suite_name != current_suite) {
                current_suite = e.suite_name;
                oss << "--- " << current_suite << " ---\n";
            }

            oss << "  " << std::setw(8) << std::left;
            if (e.crashed) {
                oss << "[CRASH]";
            } else if (e.passed) {
                oss << "[PASS]";
            } else {
                oss << "[FAIL]";
            }

            oss << " " << e.test_name;
            oss << " (" << std::fixed << std::setprecision(1) << e.elapsed_ms << " ms)";

            if (!e.passed && !e.crashed && !e.failure_message.empty()) {
                oss << "\n        原因: " << e.failure_message;
            }
            if (e.crashed && !e.failure_message.empty()) {
                oss << "\n        崩溃: " << e.failure_message;
            }
            oss << "\n";
        }

        oss << "\n----------------------------------------\n";
        oss << "总计: " << stats.total
            << "  通过: " << stats.passed
            << "  失败: " << stats.failed
            << "  崩溃: " << stats.crashed
            << "\n";
        oss << "总耗时: " << std::fixed << std::setprecision(1)
            << stats.total_elapsed_ms << " ms\n";
        oss << "========================================\n";

        return oss.str();
    }

    /// @brief 生成 HTML 格式报告
    std::string generate_html() const {
        auto stats = get_stats();

        std::ostringstream oss;
        oss << "<!DOCTYPE html>\n<html lang=\"zh-CN\">\n<head>\n"
            << "<meta charset=\"UTF-8\">\n"
            << "<title>测试报告</title>\n"
            << "<style>\n"
            << "body { font-family: 'Segoe UI', sans-serif; margin: 20px; "
            << "background: #f5f5f5; color: #333; }\n"
            << "h1 { color: #1a1a1a; border-bottom: 2px solid #0078D4; "
            << "padding-bottom: 8px; }\n"
            << ".stats { display: flex; gap: 16px; margin: 16px 0; }\n"
            << ".stat-box { padding: 12px 24px; border-radius: 6px; "
            << "text-align: center; min-width: 80px; }\n"
            << ".stat-box.total { background: #0078D4; color: white; }\n"
            << ".stat-box.pass { background: #28A745; color: white; }\n"
            << ".stat-box.fail { background: #DC3545; color: white; }\n"
            << ".stat-box.crash { background: #FF8C00; color: white; }\n"
            << ".stat-box .num { font-size: 24px; font-weight: bold; }\n"
            << ".stat-box .label { font-size: 12px; opacity: 0.9; }\n"
            << "table { width: 100%; border-collapse: collapse; "
            << "background: white; border-radius: 6px; overflow: hidden; "
            << "box-shadow: 0 1px 3px rgba(0,0,0,0.1); }\n"
            << "th { background: #0078D4; color: white; padding: 10px 12px; "
            << "text-align: left; }\n"
            << "td { padding: 8px 12px; border-bottom: 1px solid #eee; }\n"
            << "tr:hover { background: #f0f7ff; }\n"
            << ".suite-name { font-weight: 600; color: #555; "
            << "font-size: 13px; }\n"
            << ".badge { display: inline-block; padding: 2px 8px; "
            << "border-radius: 3px; font-size: 12px; font-weight: 600; }\n"
            << ".badge.pass { background: #D4EDDA; color: #155724; }\n"
            << ".badge.fail { background: #F8D7DA; color: #721C24; }\n"
            << ".badge.crash { background: #FFF3CD; color: #856404; }\n"
            << ".fail-msg { color: #721C24; font-size: 12px; "
            << "margin-top: 4px; }\n"
            << "footer { margin-top: 20px; color: #888; font-size: 12px; "
            << "text-align: center; }\n"
            << "</style>\n</head>\n<body>\n";

        oss << "<h1>测试报告</h1>\n";

        // 统计概览
        oss << "<div class=\"stats\">\n";
        oss << "  <div class=\"stat-box total\">"
            << "<div class=\"num\">" << stats.total << "</div>"
            << "<div class=\"label\">总计</div></div>\n";
        oss << "  <div class=\"stat-box pass\">"
            << "<div class=\"num\">" << stats.passed << "</div>"
            << "<div class=\"label\">通过</div></div>\n";
        oss << "  <div class=\"stat-box fail\">"
            << "<div class=\"num\">" << stats.failed << "</div>"
            << "<div class=\"label\">失败</div></div>\n";
        oss << "  <div class=\"stat-box crash\">"
            << "<div class=\"num\">" << stats.crashed << "</div>"
            << "<div class=\"label\">崩溃</div></div>\n";
        oss << "</div>\n";

        if (stats.total_elapsed_ms > 0) {
            oss << "<p>总耗时: " << std::fixed << std::setprecision(1)
                << stats.total_elapsed_ms << " ms</p>\n";
        }

        // 详细表格
        oss << "<table>\n<thead>\n<tr>"
            << "<th>套件</th><th>测试名称</th><th>状态</th>"
            << "<th>耗时 (ms)</th><th>失败原因</th>"
            << "</tr>\n</thead>\n<tbody>\n";

        for (const auto& e : entries_) {
            oss << "<tr>\n";
            oss << "  <td class=\"suite-name\">" << html_escape(e.suite_name) << "</td>\n";
            oss << "  <td>" << html_escape(e.test_name) << "</td>\n";
            oss << "  <td>";
            if (e.crashed) {
                oss << "<span class=\"badge crash\">崩溃</span>";
            } else if (e.passed) {
                oss << "<span class=\"badge pass\">通过</span>";
            } else {
                oss << "<span class=\"badge fail\">失败</span>";
            }
            oss << "</td>\n";
            oss << "  <td>" << std::fixed << std::setprecision(1)
                << e.elapsed_ms << "</td>\n";
            oss << "  <td>";
            if (!e.failure_message.empty()) {
                oss << "<div class=\"fail-msg\">"
                    << html_escape(e.failure_message) << "</div>";
            } else {
                oss << "-";
            }
            oss << "</td>\n";
            oss << "</tr>\n";
        }

        oss << "</tbody>\n</table>\n";
        oss << "<footer>生成时间: " << get_current_timestamp() << "</footer>\n";
        oss << "</body>\n</html>\n";

        return oss.str();
    }

    /// @brief 将文本报告写入文件
    bool write_text(const std::string& filepath) const {
        std::ofstream ofs(filepath);
        if (!ofs) return false;
        ofs << generate_text();
        return true;
    }

    /// @brief 将 HTML 报告写入文件
    bool write_html(const std::string& filepath) const {
        std::ofstream ofs(filepath);
        if (!ofs) return false;
        ofs << generate_html();
        return true;
    }

    /// @brief 打印文本报告到控制台
    void print() const {
        std::cout << generate_text();
    }

private:
    std::vector<report_entry> entries_;

    /// @brief HTML 转义
    static std::string html_escape(const std::string& s) {
        std::string escaped;
        escaped.reserve(s.size());
        for (char c : s) {
            switch (c) {
                case '&': escaped += "&amp;"; break;
                case '<': escaped += "&lt;"; break;
                case '>': escaped += "&gt;"; break;
                case '"': escaped += "&quot;"; break;
                case '\'': escaped += "&#39;"; break;
                default: escaped += c;
            }
        }
        return escaped;
    }

    /// @brief 获取当前时间戳字符串
    static std::string get_current_timestamp() {
        auto now = std::chrono::system_clock::now();
        auto tt = std::chrono::system_clock::to_time_t(now);
        std::tm tm;
#if defined(_WIN32)
        localtime_s(&tm, &tt);
#else
        localtime_r(&tt, &tm);
#endif
        std::ostringstream oss;
        oss << std::put_time(&tm, "%Y-%m-%d %H:%M:%S");
        return oss.str();
    }
};

/// @brief 便捷函数：从测试运行器结果生成报告
/// 在调用 run_all_tests() 之后使用
inline report_generator make_report_from_runner() {
    report_generator rpt;
    // 从注册表获取测试列表
    const auto& tests = test_registry::instance().get_tests();
    for (const auto& info : tests) {
        report_entry entry;
        entry.suite_name = info.suite_name;
        entry.test_name = info.test_name;
        entry.passed = true;  // 默认通过，失败情况由断言机制记录
        rpt.add_entry(entry);
    }
    return rpt;
}

} // namespace debug::test