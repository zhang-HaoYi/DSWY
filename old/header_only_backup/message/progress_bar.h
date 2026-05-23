#pragma once

/**
 * @file progress_bar.h
 * @brief 进度条组件
 * 
 * 基于 print.h 实现的进度条显示，支持多线程环境
 */

#include "print.h"
#include <cmath>
#include <string>
#include <algorithm>
#include <chrono>  // 添加时间控制支持
#include <atomic>  // 原子变量支持

namespace MES {
    class ProgressBar {
    public:
        // 构造函数：初始化进度条
        // 参数:
        //   test_name - 进度条名称（如"Processing"）
        //   total_num - 总任务数
        //   txt - 附加文本（默认为空）
        ProgressBar(std::string test_name, unsigned int total_num, std::string txt = " ") :
            total_num(total_num),
            test_name(std::move(test_name)),
            progress(0),  // 初始进度为 0%
            min_refresh_interval(100),  // 最小刷新间隔 100ms
            last_update_time(std::chrono::steady_clock::now()),  // 初始化更新时间
            auto_finish(true),  // 默认自动完成
            finished(false)     // 初始未完成
        {
            // 初始打印进度条（0% 状态）
            if (console.get_mutex().try_lock()) {
                try {
                    cursor_count = print(_inf, "[" + this->test_name + "] " + get_progress_bar(0, txt));
                } catch (...) {
                    // 忽略异常
                }
                console.get_mutex().unlock();
            } else {
                // 如果获取锁失败，使用默认值
                cursor_count = 0;
            }
        }

        // 析构函数：根据配置决定是否自动完成
        ~ProgressBar() {
            if (!finished && auto_finish) {
                // 使用 is_internal=true 避免重复加锁（因为析构函数没有锁保护）
                finish(true);
            }
        }

        // 更新进度
        // 参数:
        //   new_num - 当前完成数
        //   txt - 附加文本（可选）
        void update(unsigned int new_num, std::string txt = " ") {
            // 计算新进度百分比（0-100）
            int new_progress = static_cast<int>(std::round(static_cast<float>(new_num) / total_num * 100));

            // 仅当进度变化时更新
            if (new_progress != progress) {
                // 检查刷新间隔（100% 完成时强制更新）
                auto now = std::chrono::steady_clock::now();
                auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_update_time).count();

                if (new_progress == 100 || elapsed >= min_refresh_interval) {
                    // 尝试获取锁，如果获取失败则跳过（避免死锁）
                    if (console.get_mutex().try_lock()) {
                        try {
                            progress = new_progress;
                            last_update_time = now;
                            std::string bar = get_progress_bar(progress, txt);

                            // 清除当前行并重新输出，确保不与其他进度条重叠
                            console.set_cursor_pos(cursor_count, 0, true);
                            // 清除当前行
                            std::cout << ansi::clear_line;
                            // 输出进度条
                            std::string full_bar = "[" + test_name + "] " + bar;
                            std::cout << full_bar << std::flush;
                        } catch (...) {
                            // 忽略异常
                        }
                        console.get_mutex().unlock();
                    }
                }
            }
        }

        // 显式完成进度条
        // 参数:
        //   is_internal - 是否内部调用（用于析构函数）
        void finish(bool is_internal = false) {
            if (finished) return;  // 避免重复完成

            // 先标记为已完成，避免重复调用
            finished = true;

            if (!is_internal) {
                std::lock_guard<std::mutex> lock(console.get_mutex());
                update(total_num, " ");
            } else {
                // 内部调用，直接更新（析构函数调用）
                try {
                    // 尝试获取锁，如果获取失败则跳过（避免死锁）
                    if (console.get_mutex().try_lock()) {
                        std::string bar = get_progress_bar(100, " ");
                        console.set_cursor_pos(cursor_count, 0, true);
                        std::cout << ansi::clear_line;
                        std::string full_bar = "[" + test_name + "] " + bar;
                        std::cout << full_bar << std::flush;
                        console.get_mutex().unlock();
                    }
                } catch (...) {
                    // 忽略异常，确保析构函数不会抛出异常
                }
            }
        }

        // 设置是否自动完成
        void set_auto_finish(bool enable) {
            auto_finish = enable;
        }

        // 设置最小刷新间隔（毫秒）
        void set_min_refresh_interval(int interval) {
            if (interval > 0) {
                min_refresh_interval = interval;
            }
        }

    private:
        unsigned int total_num;  // 总任务数
        unsigned int cursor_count;  // 进度条所在行号
        std::atomic<int> progress;  // 当前进度百分比（原子变量，提高线程安全性）
        std::string test_name;  // 进度条名称
        int min_refresh_interval;  // 最小刷新间隔（毫秒）
        std::chrono::steady_clock::time_point last_update_time;  // 上次更新时间
        std::atomic<bool> auto_finish;  // 是否自动完成（原子变量，提高线程安全性）
        std::atomic<bool> finished;  // 是否已完成（原子变量，提高线程安全性）

        // 生成进度条字符串
        std::string get_progress_bar(int percentage, const std::string& txt) {
            const int bar_width = 50;  // 进度条宽度
            std::string bar;

            // 预分配缓冲区：百分比 (5) + 括号 (2) + 进度条 (50) + 文本 + ANSI 码 (约 20)
            size_t estimated_size = 80 + txt.size();
            bar.reserve(estimated_size);

            // 限制百分比在 0-100 范围内
            int valid_percentage;
            if (percentage < 0) valid_percentage = 0;
            else if (percentage > 100) valid_percentage = 100;
            else valid_percentage = percentage;

            // 计算已填充和剩余长度
            int completed = (valid_percentage * bar_width) / 100;
            int remaining = bar_width - completed;

            // 生成进度条内容
            bar += std::to_string(valid_percentage) + "% [";
            bar += std::string(completed, '=');
            bar += std::string(remaining, '-');
            bar += "]";
            bar += txt;

            // 100% 时添加绿色完成提示
            if (remaining == 0) {
                bar = std::string(ansi::green) + bar + "完成" + std::string(ansi::reset) + " ";  // 绿色"完成"提示
            }
            return bar;
        }
    };
}  // namespace MES
