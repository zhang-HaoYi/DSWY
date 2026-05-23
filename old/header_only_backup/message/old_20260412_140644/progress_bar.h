#pragma once
#include "print.h"
#include <cmath>
#include <string>
#include <algorithm>
#include <chrono> // 添加时间控制支持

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
            test_name(test_name),
            progress(0), // 初始进度为0%
            min_refresh_interval(100), // 最小刷新间隔100ms
            last_update_time(std::chrono::steady_clock::now()), // 初始化更新时间
            auto_finish(true), // 默认自动完成
            finished(false) // 初始未完成
        {
            // 初始打印进度条（0%状态）
            cursor_count = print(_inf, "[" + test_name + "] " + get_progress_bar(0, txt));
        }

        // 析构函数：根据配置决定是否自动完成
        ~ProgressBar() {
            if (!finished && auto_finish) {
                // 使用is_internal=true避免重复加锁（因为析构函数没有锁保护）
                finish(true);
            }
        }

        // 更新进度
        // 参数:
        //   new_num - 当前完成数
        //   txt - 附加文本（可选）
        void update(unsigned int new_num, std::string txt = " ") {
            // 使用console的互斥锁确保线程安全
            std::lock_guard<std::mutex> lock(console.get_mutex());

            // 计算新进度百分比（0-100）
            int new_progress = static_cast<int>(std::round(static_cast<float>(new_num) / total_num * 100));

            // 仅当进度变化时更新
            if (new_progress != progress) {
                // 检查刷新间隔（100%完成时强制更新）
                auto now = std::chrono::steady_clock::now();
                auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_update_time).count();

                if (new_progress == 100 || elapsed >= min_refresh_interval) {
                    progress = new_progress;
                    last_update_time = now;
                    std::string bar = get_progress_bar(progress, txt);

                    // 尝试更新当前进度条行（使用is_internal=true避免重复加锁）
                    unsigned int cursor_count_tmp = print_at(cursor_count, _inf, "[" + test_name + "] " + bar, true);
                    if (cursor_count_tmp != cursor_count) {
                        // 储存新行号
                        cursor_count = cursor_count_tmp;
                    }
                }
            }
        }

        // 显式完成进度条
        // 参数:
        //   is_internal - 是否内部调用（用于析构函数）
        void finish(bool is_internal = false) {
            if (finished) return; // 避免重复完成

            if (!is_internal) {
                std::lock_guard<std::mutex> lock(console.get_mutex());
                finished = true;
                update(total_num, " ");
            } else {
                // 内部调用，直接更新（析构函数调用）
                finished = true;
                std::string bar = get_progress_bar(100, " ");
                print_at(cursor_count, _inf, "[" + test_name + "] " + bar, true);
            }
        }

        // 设置是否自动完成
        void set_auto_finish(bool enable) {
            auto_finish = enable;
        }

    private:
        unsigned int total_num; // 总任务数
        unsigned int cursor_count; // 进度条所在行号
        int progress; // 当前进度百分比
        std::string test_name; // 进度条名称
        int min_refresh_interval; // 最小刷新间隔（毫秒）
        std::chrono::steady_clock::time_point last_update_time; // 上次更新时间
        bool auto_finish; // 是否自动完成
        bool finished; // 是否已完成

        // 生成进度条字符串
        std::string get_progress_bar(int percentage, const std::string& txt) {
            const int bar_width = 50; // 进度条宽度
            std::string bar;

            // 预分配缓冲区：百分比(5) + 括号(2) + 进度条(50) + 文本 + ANSI码(约20)
            size_t estimated_size = 80 + txt.size();
            bar.reserve(estimated_size);

            // 限制百分比在0-100范围内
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

            // 100%时添加绿色完成提示
            if (remaining == 0) {
                bar = "\033[32m" + bar + "完成\033[0m "; // 绿色"完成"提示
            }
            return bar;
        }
    };
}