// ==============================================================================
// examples/Robot Control/src/ros_log.h
// 统一 TX/RX 日志口径（方案 §4.10，双方一致，写入手册与 README 的格式）
//
//   [TX] topic=<topic> payload=<json>
//   [RX] topic=<topic> node=<name> payload=<json>
//
// T1 起即按此格式输出，T5 返航点/快捷指令直接复用，避免两轮格式漂移。
// ==============================================================================
#pragma once

#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

namespace robot_control {

// ==============================================================================
// 日志过滤（方案 C5：可选开关，默认关闭，默认行为不回归）
//
// 规则形态：对 log_line 收到的整行文本做子串匹配（整行已含 [HH:MM:SS.mmm] 前缀
// 与 [INF]/[TX]/[RX] 标签），不做正则、不引第三方库。判定顺序：
//   1. 整行命中任一 exclude 规则 → 丢弃
//   2. include 规则表非空且整行未命中任一 include 规则 → 丢弃
//   3. 其余放行（include 为空时仅受 exclude 约束）
//
// 默认关闭：过滤未启用时 log_line 只多一次原子读，前缀/格式/flush 时机与关闭前
// 完全一致，输出字节不回归。
// 线程安全：规则表在启动期一次性写入（set_log_filter），运行期只读；启用标志为
// 原子量，写侧 release、读侧 acquire，保证规则先于标志可见。
// 签名不变：log_line/log_tx/log_rx/log_info 的参数与返回类型均未改动，多节点
// include 本头不受影响。
// ==============================================================================

/// 日志过滤规则表（新结构体按 STANDARDS §1.1 用大驼峰；成员蛇形加尾下划线）
struct LogFilterConfig {
    std::vector<std::string> include_rules_;
    std::vector<std::string> exclude_rules_;
};

/// 规则本体：启动期写入后只读，运行期不再修改
inline LogFilterConfig g_log_filter_rules;

/// 过滤启用标志：false 时 log_line 走零规则快路径
inline std::atomic<bool> g_log_filter_enabled{false};

/// 过滤是否已启用
inline bool log_filter_enabled() {
    return g_log_filter_enabled.load(std::memory_order_acquire);
}

/// 去掉规则串首尾空白（规则内部的空格保留，例如 env 探测 这类中文短语）
inline std::string trim_log_rule(const std::string& text) {
    const char* kWhitespace = " \t\r\n";
    const size_t begin = text.find_first_not_of(kWhitespace);
    if (begin == std::string::npos) return std::string();
    const size_t end = text.find_last_not_of(kWhitespace);
    return text.substr(begin, end - begin + 1);
}

/// 把一条逗号分隔的规则串拆成规则表（空项丢弃）
inline std::vector<std::string> split_log_rules(const std::string& text) {
    std::vector<std::string> out;
    size_t pos = 0;
    for (;;) {
        const size_t comma = text.find(',', pos);
        const size_t len = (comma == std::string::npos)
                               ? std::string::npos
                               : comma - pos;
        const std::string seg = trim_log_rule(text.substr(pos, len));
        if (!seg.empty()) out.push_back(seg);
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return out;
}

/// 规则表拼回一行文本（启动期状态行取证用）
inline std::string log_rules_text(const std::vector<std::string>& rules) {
    std::string out;
    for (const auto& rule : rules) {
        if (!out.empty()) out += ",";
        out += rule;
    }
    return out;
}

/// 子串命中判定（对整行文本）
inline bool log_rule_hit(const std::string& line,
                         const std::vector<std::string>& rules) {
    for (const auto& rule : rules) {
        if (line.find(rule) != std::string::npos) return true;
    }
    return false;
}

/// 过滤判定：true = 放行。未启用时只做一次原子读即返回，不做任何匹配。
inline bool log_line_allowed(const std::string& text) {
    if (!g_log_filter_enabled.load(std::memory_order_acquire)) return true;
    if (log_rule_hit(text, g_log_filter_rules.exclude_rules_)) return false;
    if (g_log_filter_rules.include_rules_.empty()) return true;
    return log_rule_hit(text, g_log_filter_rules.include_rules_);
}

/// 安装过滤规则：规则先落表，再原子发布启用标志（两侧规则都空 = 保持关闭）
inline void set_log_filter(const LogFilterConfig& cfg) {
    g_log_filter_rules = cfg;
    const bool on =
        !cfg.include_rules_.empty() || !cfg.exclude_rules_.empty();
    g_log_filter_enabled.store(on, std::memory_order_release);
}

/// 时间戳前缀 [HH:MM:SS.mmm]（本地时间，便于和截图/控制台对齐）
inline std::string now_stamp() {
    using namespace std::chrono;
    const auto t = system_clock::now();
    const auto ms = duration_cast<milliseconds>(t.time_since_epoch()) % 1000;
    const std::time_t tt = system_clock::to_time_t(t);
    std::tm tm_buf{};
#if defined(_WIN32)
    localtime_s(&tm_buf, &tt);
#else
    localtime_r(&tt, &tm_buf);
#endif
    char buf[32];
    std::snprintf(buf, sizeof(buf), "[%02d:%02d:%02d.%03d]",
                  tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec,
                  static_cast<int>(ms.count()));
    return buf;
}

/// 打一行并立即 flush（日志重定向到文件时也能实时落盘）
/// 过滤关闭时行为与过滤引入前逐字节一致；启用时按规则丢弃整行（不写不 flush）
inline void log_line(const std::string& text) {
    if (!log_line_allowed(text)) return;
    std::fwrite(text.data(), 1, text.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

/// [TX] topic=<topic> payload=<json>
inline void log_tx(const std::string& topic, const std::string& payload_json) {
    log_line(now_stamp() + " [TX] topic=" + topic + " payload=" + payload_json);
}

/// [RX] topic=<topic> node=<name> payload=<json>
inline void log_rx(const std::string& topic, const std::string& node,
                   const std::string& payload_json) {
    log_line(now_stamp() + " [RX] topic=" + topic + " node=" + node +
             " payload=" + payload_json);
}

/// 通用信息行（启动横幅、配置来源、组播地址、发现到的 peer 等）
inline void log_info(const std::string& text) {
    log_line(now_stamp() + " [INF] " + text);
}

} // namespace robot_control
