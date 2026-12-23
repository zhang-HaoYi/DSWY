// test_ai_agent_log.cpp
// 覆盖 agent_trace_gate / agent_trace 的默认静默与时间窗放行
#include "debug/test.hpp"
#include "AI/agent/agent_log.h"
#include <chrono>
#include <thread>

namespace {

using namespace AI::agent;

struct trace_switch_guard {
    explicit trace_switch_guard(bool enabled) : previous_(agent_trace_enabled()) {
        set_agent_trace_enabled(enabled);
    }
    ~trace_switch_guard() { set_agent_trace_enabled(previous_); }
    bool previous_;
};

} // namespace

DEBUG_TEST(ai_agent_log, default_silent) {
    trace_switch_guard guard(false);
    DEBUG_ASSERT_FALSE(agent_trace_enabled());
    agent_trace_gate gate;
    agent_trace(gate, "silent message");
    DEBUG_ASSERT_EQ(gate.suppressed_count(), static_cast<std::size_t>(0));
}

DEBUG_TEST(ai_agent_log, window_throttle_and_suppression) {
    agent_trace_gate gate;
    DEBUG_ASSERT_TRUE(gate.should_emit());
    DEBUG_ASSERT_FALSE(gate.should_emit());
    DEBUG_ASSERT_EQ(gate.suppressed_count(), static_cast<std::size_t>(1));
    DEBUG_ASSERT_FALSE(gate.should_emit());
    DEBUG_ASSERT_EQ(gate.suppressed_count(), static_cast<std::size_t>(2));
    gate.reset();
    DEBUG_ASSERT_EQ(gate.suppressed_count(), static_cast<std::size_t>(0));
    DEBUG_ASSERT_TRUE(gate.should_emit());
}

DEBUG_TEST(ai_agent_log, short_window_releases) {
    agent_trace_gate gate(std::chrono::milliseconds(1));
    DEBUG_ASSERT_TRUE(gate.should_emit());
    DEBUG_ASSERT_FALSE(gate.should_emit());
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    DEBUG_ASSERT_TRUE(gate.should_emit());
    DEBUG_ASSERT_EQ(gate.suppressed_count(), static_cast<std::size_t>(1));
}

DEBUG_TEST(ai_agent_log, trace_uses_gate_when_enabled) {
    trace_switch_guard guard(true);
    DEBUG_ASSERT_TRUE(agent_trace_enabled());
    agent_trace_gate gate(std::chrono::milliseconds(1000));
    agent_trace(gate, "first trace");
    agent_trace(gate, "suppressed trace");
    DEBUG_ASSERT_EQ(gate.suppressed_count(), static_cast<std::size_t>(1));
    gate.reset();
    agent_trace(gate, "after reset");
    DEBUG_ASSERT_EQ(gate.suppressed_count(), static_cast<std::size_t>(0));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
