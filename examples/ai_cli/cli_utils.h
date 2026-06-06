// cli_utils.h - ai_cli 统一CLI工具函数
// 提供参数解析、数据集生成、格式化输出等通用功能
//
// 仿照 llama.cpp 设计理念，所有子命令共享的工具函数

#pragma once

#include <iostream>
#include <vector>
#include <string>
#include <random>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <algorithm>

namespace ai_cli {

// ========== 格式化输出 ==========

// 颜色/样式枚举（跨平台，使用前缀避免 Windows 宏冲突）
enum class term_style {
    ST_DEFAULT = 0,
    ST_BOLD = 1,
    ST_DIM = 2,
    ST_RED = 31,
    ST_GREEN = 32,
    ST_YELLOW = 33,
    ST_BLUE = 34,
    ST_MAGENTA = 35,
    ST_CYAN = 36,
    ST_WHITE = 37
};

// 设置终端颜色（Windows兼容）
inline void set_style(term_style style) {
#ifdef _WIN32
    std::cout << "\033[" << static_cast<int>(style) << "m";
#else
    std::cout << "\033[" << static_cast<int>(style) << "m";
#endif
}

// 重置终端样式
inline void reset_style() {
#ifdef _WIN32
    std::cout << "\033[0m";
#else
    std::cout << "\033[0m";
#endif
}

// 带颜色的输出
template<typename T>
inline void print_colored(term_style style, const T& msg) {
    set_style(style);
    std::cout << msg;
    reset_style();
}

// 信息输出（绿色 [INFO]）
template<typename T>
inline void print_info(const T& msg) {
    set_style(term_style::ST_GREEN);
    std::cout << "[INFO] ";
    reset_style();
    std::cout << msg << std::endl;
}

// 警告输出（黄色 [WARN]）
template<typename T>
inline void print_warn(const T& msg) {
    set_style(term_style::ST_YELLOW);
    std::cout << "[WARN] ";
    reset_style();
    std::cout << msg << std::endl;
}

// 错误输出（红色 [ERROR]）
template<typename T>
inline void print_error(const T& msg) {
    set_style(term_style::ST_RED);
    std::cout << "[ERROR] ";
    reset_style();
    std::cout << msg << std::endl;
}

// 标题输出（粗体蓝色）
template<typename T>
inline void print_title(const T& msg) {
    set_style(term_style::ST_BOLD);
    set_style(term_style::ST_CYAN);
    std::cout << "\n=== " << msg << " ===" << std::endl;
    reset_style();
}

// 进度条
inline void print_progress_bar(int current, int total, int bar_width = 50) {
    float progress = static_cast<float>(current) / total;
    int pos = static_cast<int>(bar_width * progress);

    set_style(term_style::ST_GREEN);
    std::cout << "\r[";
    for (int i = 0; i < bar_width; ++i) {
        if (i < pos) std::cout << "=";
        else if (i == pos) std::cout << ">";
        else std::cout << " ";
    }
    std::cout << "] " << std::setw(3) << static_cast<int>(progress * 100.0f) << "%";
    reset_style();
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
        std::normal_distribution<float> gauss(0.0f, noise);

        for (int i = 0; i < samples; ++i) {
            float x = dist(gen) > 0.5f ? 1.0f : 0.0f;
            float y = dist(gen) > 0.5f ? 1.0f : 0.0f;
            float target = (x != y) ? 1.0f : 0.0f;
            data.inputs.push_back({x + gauss(gen), y + gauss(gen)});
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
    std::cout << "  次数: " << stats.count
              << " | 最小: " << std::fixed << std::setprecision(3) << stats.min << "ms"
              << " | 最大: " << stats.max << "ms"
              << " | 平均: " << stats.avg << "ms"
              << " | 中位数: " << stats.median << "ms"
              << " | P95: " << stats.p95 << "ms"
              << " | 标准差: " << stats.stddev << "ms"
              << std::endl;
}

} // namespace ai_cli