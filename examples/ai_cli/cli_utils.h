// cli_utils.h - ai_cli 统一CLI工具函数
// 提供参数解析、数据集生成、格式化输出等通用功能
//
// 仿照 llama.cpp 设计理念，所有子命令共享的工具函数
// 输出委托给 message 模块（MES::print），命令行解析委托给 argparse

#pragma once

#include <iostream>
#include <vector>
#include <string>
#include <random>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <algorithm>
#include <limits>
#include <numeric>

// message 模块：负责所有输出
#include "../../include/message/print.hpp"
// argparse 模块：负责命令行解析
#include "../../include/argparse/argparse.hpp"

namespace ai_cli {

// ========== 格式化输出（委托给 message 模块） ==========

// 信息输出（绿色，通过 message::print）
template<typename T>
inline void print_info(const T& msg) {
    std::ostringstream oss;
    oss << msg;
    ::print(MES::_inf, oss.str());
}

// 警告输出（黄色，通过 message::print）
template<typename T>
inline void print_warn(const T& msg) {
    std::ostringstream oss;
    oss << msg;
    ::print(MES::_war, oss.str());
}

// 错误输出（红色，通过 message::print）
template<typename T>
inline void print_error(const T& msg) {
    std::ostringstream oss;
    oss << msg;
    ::print(MES::_err, oss.str());
}

// 标题输出（粗体高亮，通过 message::print）
template<typename T>
inline void print_title(const T& msg) {
    std::ostringstream oss;
    oss << "\n=== " << msg << " ===";
    ::print(MES::_inf, oss.str());
}

// 进度条
inline void print_progress_bar(int current, int total, int bar_width = 50) {
    float progress = static_cast<float>(current) / total;
    int pos = static_cast<int>(bar_width * progress);

    std::cout << ansi::green << "\r[";
    for (int i = 0; i < bar_width; ++i) {
        if (i < pos) std::cout << "=";
        else if (i == pos) std::cout << ">";
        else std::cout << " ";
    }
    std::cout << "] " << std::setw(3) << static_cast<int>(progress * 100.0f) << "%";
    std::cout << ansi::reset;
    std::cout.flush();

    if (current == total) {
        std::cout << std::endl;
    }
}

// 格式化时间
inline std::string format_duration(float seconds) {
    if (seconds < 1.0f) {
        return std::to_string(static_cast<int>(seconds * 1000.0f)) + " ms";
    } else if (seconds < 60.0f) {
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(2) << seconds << " s";
        return oss.str();
    } else {
        int mins = static_cast<int>(seconds) / 60;
        int secs = static_cast<int>(seconds) % 60;
        return std::to_string(mins) + "m " + std::to_string(secs) + "s";
    }
}

// 格式化内存大小
inline std::string format_memory(size_t bytes) {
    if (bytes < 1024) return std::to_string(bytes) + " B";
    if (bytes < 1024 * 1024) return std::to_string(bytes / 1024) + " KB";
    if (bytes < 1024 * 1024 * 1024)
        return std::to_string(bytes / (1024 * 1024)) + " MB";
    return std::to_string(bytes / (1024 * 1024 * 1024)) + " GB";
}

// ========== 数据集生成 ==========

// 异或数据集
struct xor_dataset {
    std::vector<std::vector<float>> inputs;
    std::vector<std::vector<float>> targets;

    static xor_dataset create(int samples = 1000, float noise = 0.0f) {
        xor_dataset data;
        std::random_device rd;
        std::mt19937 gen(rd());
        std::uniform_real_distribution<float> dist(0.0f, 1.0f);

        for (int i = 0; i < samples; ++i) {
            float x = dist(gen) > 0.5f ? 1.0f : 0.0f;
            float y = dist(gen) > 0.5f ? 1.0f : 0.0f;
            float target = (x != y) ? 1.0f : 0.0f;

            // 只有当 noise > 0 时才添加噪声
            if (noise > 0.0f) {
                std::normal_distribution<float> gauss(0.0f, noise);
                data.inputs.push_back({x + gauss(gen), y + gauss(gen)});
            } else {
                data.inputs.push_back({x, y});
            }
            data.targets.push_back({target});
        }
        return data;
    }
};

// 螺旋数据集
struct spiral_dataset {
    std::vector<std::vector<float>> inputs;
    std::vector<std::vector<float>> targets;

    static spiral_dataset create(int samples_per_class = 200, int num_classes = 3) {
        spiral_dataset data;
        std::random_device rd;
        std::mt19937 gen(rd());
        std::normal_distribution<float> noise(0.0f, 0.1f);

        for (int c = 0; c < num_classes; ++c) {
            for (int i = 0; i < samples_per_class; ++i) {
                float t = static_cast<float>(i) / samples_per_class;
                float angle = t * 4.0f * 3.14159f + c * 2.0f * 3.14159f / num_classes;
                float r = t + 0.1f;
                float x = r * std::sin(angle) + noise(gen);
                float y = r * std::cos(angle) + noise(gen);
                data.inputs.push_back({x, y});

                std::vector<float> target(num_classes, 0.0f);
                target[c] = 1.0f;
                data.targets.push_back(target);
            }
        }
        return data;
    }
};

// 正弦数据集
struct sin_dataset {
    std::vector<std::vector<float>> inputs;
    std::vector<std::vector<float>> targets;

    static sin_dataset create(int samples = 500) {
        sin_dataset data;
        std::random_device rd;
        std::mt19937 gen(rd());
        std::uniform_real_distribution<float> dist(-3.0f, 3.0f);

        for (int i = 0; i < samples; ++i) {
            float x = dist(gen);
            data.inputs.push_back({x});
            data.targets.push_back({std::sin(x)});
        }
        return data;
    }
};

// 圆形数据集
struct circle_dataset {
    std::vector<std::vector<float>> inputs;
    std::vector<std::vector<float>> targets;

    static circle_dataset create(int samples = 500, float radius = 1.0f) {
        circle_dataset data;
        std::random_device rd;
        std::mt19937 gen(rd());
        std::uniform_real_distribution<float> dist(-2.0f, 2.0f);

        for (int i = 0; i < samples; ++i) {
            float x = dist(gen);
            float y = dist(gen);
            bool inside = (x * x + y * y) < radius * radius;
            data.inputs.push_back({x, y});
            data.targets.push_back({inside ? 1.0f : 0.0f});
        }
        return data;
    }
};

// ========== 参数解析辅助 ==========

// 将 argv 子集转换为 vector（用于 argparse 解析）
inline std::vector<std::string> argv_to_vector(int argc, char* argv[], int start_idx) {
    std::vector<std::string> args;
    for (int i = start_idx; i < argc; ++i) {
        args.push_back(argv[i]);
    }
    return args;
}

inline std::vector<int> parse_layer_sizes(const std::string& str) {
    std::vector<int> sizes;
    std::stringstream ss(str);
    std::string token;
    while (std::getline(ss, token, ',')) {
        sizes.push_back(std::stoi(token));
    }
    return sizes;
}

// ========== 性能统计 ==========

struct perf_stats {
    double min = std::numeric_limits<double>::max();
    double max = 0.0;
    double avg = 0.0;
    double median = 0.0;
    double p95 = 0.0;
    double stddev = 0.0;
    size_t count = 0;

    static perf_stats compute(std::vector<double>& samples) {
        perf_stats stats;
        if (samples.empty()) return stats;

        std::sort(samples.begin(), samples.end());
        stats.count = samples.size();
        stats.min = samples.front();
        stats.max = samples.back();

        double sum = 0.0;
        for (auto v : samples) sum += v;
        stats.avg = sum / stats.count;

        stats.median = samples[stats.count / 2];
        stats.p95 = samples[static_cast<size_t>(stats.count * 0.95)];

        double sq_sum = 0.0;
        for (auto v : samples) {
            double diff = v - stats.avg;
            sq_sum += diff * diff;
        }
        stats.stddev = std::sqrt(sq_sum / stats.count);

        return stats;
    }
};

inline void print_perf_stats(const std::string& label, const perf_stats& stats) {
    print_info(label + ":");
    std::ostringstream oss;
    oss << "  次数: " << stats.count
        << " | 最小: " << std::fixed << std::setprecision(3) << stats.min << "ms"
        << " | 最大: " << stats.max << "ms"
        << " | 平均: " << stats.avg << "ms"
        << " | 中位数: " << stats.median << "ms"
        << " | P95: " << stats.p95 << "ms"
        << " | 标准差: " << stats.stddev << "ms";
    ::print(MES::_inf, oss.str());
}

} // namespace ai_cli