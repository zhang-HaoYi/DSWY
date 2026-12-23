/// @file agent_log.cpp
/// @brief MES::_log 时间窗节流与全局默认静默开关实现

#include "AI/agent/agent_log.h"

#include "message/print.hpp"

namespace AI::agent {
namespace {

std::atomic<bool> g_agent_trace_enabled{false};

} // namespace

agent_trace_gate::agent_trace_gate(std::chrono::milliseconds window)
    : last_emit_{}, window_(window), suppressed_(0) {}

bool agent_trace_gate::should_emit() {
  const auto now = std::chrono::steady_clock::now();
  if (now - last_emit_ >= window_) {
    last_emit_ = now;
    return true;
  }
  ++suppressed_;
  return false;
}

std::size_t agent_trace_gate::suppressed_count() const noexcept {
  return suppressed_;
}

void agent_trace_gate::reset() {
  last_emit_ = std::chrono::steady_clock::time_point{};
  suppressed_ = 0;
}

void agent_trace(agent_trace_gate& gate, const std::string& message) {
  if (!g_agent_trace_enabled.load(std::memory_order_acquire)) return;
  if (!gate.should_emit()) return;
  ::print(MES::_log, "[AI::agent] " + message);
}

void set_agent_trace_enabled(bool enabled) noexcept {
  g_agent_trace_enabled.store(enabled, std::memory_order_release);
}

bool agent_trace_enabled() noexcept {
  return g_agent_trace_enabled.load(std::memory_order_acquire);
}

} // namespace AI::agent
