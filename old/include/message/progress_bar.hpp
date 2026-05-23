#pragma once

/**
 * @file progress_bar.hpp
 * @brief 进度条组件
 * 
 * 基于 print.hpp 实现的进度条显示，支持多线程环境
 */

#include "print.hpp"
#include <cmath>
#include <string>
#include <algorithm>
#include <chrono>
#include <atomic>

namespace MES {
    class ProgressBar {
    public:
        ProgressBar(std::string test_name, unsigned int total_num, std::string txt = " ") :
            total_num(total_num),
            test_name(std::move(test_name)),
            progress(0),
            min_refresh_interval(100),
            last_update_time(std::chrono::steady_clock::now()),
            auto_finish(true),
            finished(false)
        {
            if (get_console().get_mutex().try_lock()) {
                try {
                    cursor_count = print(_inf, "[" + this->test_name + "] " + get_progress_bar(0, txt));
                } catch (...) {
                }
                get_console().get_mutex().unlock();
            } else {
                cursor_count = 0;
            }
        }

        ~ProgressBar() {
            if (!finished && auto_finish) {
                finish(true);
            }
        }

        void update(unsigned int new_num, std::string txt = " ") {
            int new_progress = static_cast<int>(std::round(static_cast<float>(new_num) / total_num * 100));

            if (new_progress != progress) {
                auto now = std::chrono::steady_clock::now();
                auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_update_time).count();

                if (new_progress == 100 || elapsed >= min_refresh_interval) {
                    if (get_console().get_mutex().try_lock()) {
                        try {
                            progress = new_progress;
                            last_update_time = now;
                            std::string bar = get_progress_bar(progress, txt);

                            get_console().set_cursor_pos(cursor_count, 0, true);
                            std::cout << ansi::clear_line;
                            std::string full_bar = "[" + test_name + "] " + bar;
                            std::cout << full_bar << std::flush;
                        } catch (...) {
                        }
                        get_console().get_mutex().unlock();
                    }
                }
            }
        }

        void finish(bool is_internal = false) {
            if (finished) return;

            finished = true;

            if (!is_internal) {
                std::lock_guard<std::mutex> lock(get_console().get_mutex());
                update(total_num, " ");
            } else {
                try {
                    if (get_console().get_mutex().try_lock()) {
                        std::string bar = get_progress_bar(100, " ");
                        get_console().set_cursor_pos(cursor_count, 0, true);
                        std::cout << ansi::clear_line;
                        std::string full_bar = "[" + test_name + "] " + bar;
                        std::cout << full_bar << std::flush;
                        get_console().get_mutex().unlock();
                    }
                } catch (...) {
                }
            }
        }

        void set_auto_finish(bool enable) {
            auto_finish = enable;
        }

        void set_min_refresh_interval(int interval) {
            if (interval > 0) {
                min_refresh_interval = interval;
            }
        }

    private:
        unsigned int total_num;
        unsigned int cursor_count;
        std::atomic<int> progress;
        std::string test_name;
        int min_refresh_interval;
        std::chrono::steady_clock::time_point last_update_time;
        std::atomic<bool> auto_finish;
        std::atomic<bool> finished;

        std::string get_progress_bar(int percentage, const std::string& txt) {
            const int bar_width = 50;
            std::string bar;

            size_t estimated_size = 80 + txt.size();
            bar.reserve(estimated_size);

            int valid_percentage;
            if (percentage < 0) valid_percentage = 0;
            else if (percentage > 100) valid_percentage = 100;
            else valid_percentage = percentage;

            int completed = (valid_percentage * bar_width) / 100;
            int remaining = bar_width - completed;

            bar += std::to_string(valid_percentage) + "% [";
            bar += std::string(completed, '=');
            bar += std::string(remaining, '-');
            bar += "]";
            bar += txt;

            if (remaining == 0) {
                bar = std::string(ansi::green) + bar + "完成" + std::string(ansi::reset) + " ";
            }
            return bar;
        }
    };
}  // namespace MES
