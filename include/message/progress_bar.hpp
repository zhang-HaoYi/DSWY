#pragma once

#include "../config.hpp"

/**
 * @file progress_bar.hpp
 * @brief 进度条组件（增强版）
 * 
 * 基于 print.hpp 实现的进度条显示，支持多线程环境
 * 增强功能：
 * - ETA（预计剩余时间）显示
 * - 训练速度（samples/sec）显示
 * - 实时更新频率控制
 */

#include "print.hpp"
#include <cmath>
#include <string>
#include <algorithm>
#include <chrono>
#include <atomic>

namespace MES {
    class DSWY_API ProgressBar {
    public:
        ProgressBar(std::string test_name, unsigned int total_num, std::string txt = " ") :
            total_num(total_num),
            test_name(std::move(test_name)),
            progress(0),
            min_refresh_interval(100),
            last_update_time(std::chrono::steady_clock::now()),
            start_time_(std::chrono::steady_clock::now()),
            auto_finish(true),
            finished(false),
            samples_processed_(0),
            total_samples_(0)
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

        /**
         * @brief 更新进度
         * @param new_num 当前完成数量
         * @param txt 附加文本
         */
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

        /**
         * @brief 更新进度（带样本数的增强版）
         * @param new_num 当前完成数量
         * @param batch_samples 本轮处理的样本数（用于计算速度）
         * @param txt 附加文本
         */
        void update(unsigned int new_num, unsigned int batch_samples, std::string txt = " ") {
            samples_processed_ += batch_samples;
            total_samples_ += batch_samples;
            update(new_num, txt);
        }

        /**
         * @brief 更新进度（带样本数和总样本数，用于精确速度计算）
         * @param new_num 当前完成数量
         * @param batch_samples 本轮处理的样本数
         * @param total_samples 总样本数
         * @param txt 附加文本
         */
        void update_with_samples(unsigned int new_num, unsigned int batch_samples, 
                                 unsigned int total_samples, std::string txt = " ") {
            samples_processed_ += batch_samples;
            total_samples_ = total_samples;
            update(new_num, txt);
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

        /**
         * @brief 获取当前速度（样本/秒）
         */
        double get_speed() const {
            auto now = std::chrono::steady_clock::now();
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - start_time_).count();
            if (elapsed < 10) return 0.0;  // 避免除零
            return static_cast<double>(samples_processed_) / (elapsed / 1000.0);
        }

        /**
         * @brief 获取ETA（预计剩余时间，秒）
         */
        double get_eta() const {
            double speed = get_speed();
            if (speed <= 0.0) return 0.0;
            
            int remaining_steps = total_num - (progress * total_num / 100);
            return remaining_steps / speed;
        }

        /**
         * @brief 设置总样本数（用于精确的samples/sec计算）
         */
        void set_total_samples(unsigned int total) {
            total_samples_ = total;
        }

        /**
         * @brief 重置进度条（用于复用）
         */
        void reset(unsigned int new_total_num = 0) {
            if (new_total_num > 0) {
                total_num = new_total_num;
            }
            progress = 0;
            samples_processed_ = 0;
            total_samples_ = 0;
            finished = false;
            start_time_ = std::chrono::steady_clock::now();
            last_update_time = std::chrono::steady_clock::now();
        }

    private:
        unsigned int total_num;
        unsigned int cursor_count;
        std::atomic<int> progress;
        std::string test_name;
        int min_refresh_interval;
        std::chrono::steady_clock::time_point last_update_time;
        std::chrono::steady_clock::time_point start_time_;
        std::atomic<bool> auto_finish;
        std::atomic<bool> finished;
        std::atomic<unsigned long long> samples_processed_;
        unsigned int total_samples_;

        std::string get_progress_bar(int percentage, const std::string& txt) {
            const int bar_width = 50;
            std::string bar;

            size_t estimated_size = 120 + txt.size();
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

            // 添加ETA信息
            if (valid_percentage > 0 && valid_percentage < 100) {
                double eta = get_eta();
                double speed = get_speed();
                
                bar += " | ETA: ";
                if (eta >= 3600.0) {
                    bar += std::to_string(static_cast<int>(eta) / 3600) + "h "
                         + std::to_string((static_cast<int>(eta) % 3600) / 60) + "m";
                } else if (eta >= 60.0) {
                    bar += std::to_string(static_cast<int>(eta) / 60) + "m "
                         + std::to_string(static_cast<int>(eta) % 60) + "s";
                } else {
                    bar += std::to_string(static_cast<int>(eta)) + "s";
                }

                // 添加速度信息
                if (speed >= 1.0) {
                    bar += " | " + std::to_string(static_cast<int>(speed)) + " samples/s";
                } else if (speed > 0.0) {
                    bar += " | " + std::to_string(static_cast<int>(1.0 / speed)) + " s/sample";
                }
            }

            bar += txt;

            if (remaining == 0) {
                // 计算总耗时
                auto total_elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::steady_clock::now() - start_time_).count();
                bar += " | Total: ";
                if (total_elapsed >= 3600) {
                    bar += std::to_string(total_elapsed / 3600) + "h "
                         + std::to_string((total_elapsed % 3600) / 60) + "m";
                } else if (total_elapsed >= 60) {
                    bar += std::to_string(total_elapsed / 60) + "m "
                         + std::to_string(total_elapsed % 60) + "s";
                } else {
                    bar += std::to_string(total_elapsed) + "s";
                }

                bar = std::string(ansi::green) + bar + "完成" + std::string(ansi::reset) + " ";
            }
            return bar;
        }
    };
}  // namespace MES