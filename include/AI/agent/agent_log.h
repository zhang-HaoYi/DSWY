/// @file agent_log.h
/// @brief MES::_log 时间窗节流门控，默认静默以防热路径日志洪峰

#pragma once

#include <chrono>
#include <cstddef>
#include <string>

namespace AI::agent {

class agent_trace_gate {
public:
  explicit agent_trace_gate(std::chrono::milliseconds window = std::chrono::milliseconds(1000));
  bool should_emit();
  std::size_t suppressed_count() const noexcept;
  void reset();
private:
  std::chrono::steady_clock::time_point last_emit_{};
  std::chrono::milliseconds window_;
  std::size_t suppressed_ = 0;
};

void agent_trace(agent_trace_gate& gate, const std::string& message);

// 全局默认关闭开关：仅测试或宿主显式开启后 agent_trace 才会进入时间窗门控
void set_agent_trace_enabled(bool enabled) noexcept;
bool agent_trace_enabled() noexcept;

} // namespace AI::agent
