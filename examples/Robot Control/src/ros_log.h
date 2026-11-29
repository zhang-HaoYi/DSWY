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

#include <chrono>
#include <cstdio>
#include <string>

namespace robot_control {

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
inline void log_line(const std::string& text) {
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
