# agent_log 开发手册

> 模块文件：include/AI/agent/agent_log.h + src/AI/agent/agent_log.cpp。
> 职责：MES::_log 时间窗节流门控、默认静默与抑制计数，防止热路径日志洪峰。
> 交叉链接：[README.md](README.md)、验收测试 [test_ai_agent_log.cpp](../../../../tests/ai/agent/test_ai_agent_log.cpp)。

## 目录

- [1 类型与接口](#1-类型与接口)
- [2 门控口径](#2-门控口径)
- [3 最小示例](#3-最小示例)
- [4 易错点](#4-易错点)

## 1 类型与接口

```cpp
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
void set_agent_trace_enabled(bool enabled) noexcept;
bool agent_trace_enabled() noexcept;
}
```

| 成员 | 说明 |
|---|---|
| window | 节流时间窗，默认 1000ms |
| should_emit | 首次或距上次放行 >= window 时返回 true 并刷新 last_emit_；否则 suppressed_ 加一并返回 false |
| suppressed_count | 返回自构造或上次 reset 以来被抑制的次数 |
| reset | 清空 last_emit_ 与 suppressed_ |
| agent_trace | 全局开关关闭时静默返回；开启后经 should_emit 门控调用 ::print(MES::_log, ...) |
| set_agent_trace_enabled | 全局默认关闭开关，供宿主显式开启或测试使用 |

## 2 门控口径

默认静默与时间窗节流是双重门控：agent_trace_enabled() 默认 false，因此热路径默认零输出且不进入 should_emit；宿主确认需要观测后显式开启，仍由 agent_trace_gate 保证 1s 窗口内至多放行一条，其余计入 suppressed_count。

## 3 最小示例

```cpp
#include "AI/agent/agent_log.h"

int main() {
    AI::agent::agent_trace_gate gate;
    bool first = gate.should_emit();
    bool second = gate.should_emit();
    return (first && !second && gate.suppressed_count() == 1) ? 0 : 1;
}
```

预期行为：首次放行，紧接第二次被抑制，suppressed_count 为 1；等待超过时间窗或调用 reset 后再次放行。

## 4 易错点

- MES::_log 在 set_log_enable(false) 时仍会异步落盘，因此热路径必须由 agent_trace 门控，不得改用 LOG_INFO/LOG_WARN/LOG_ERROR 宏。
- 输出为纯文本并加 [AI::agent] 前缀，不套用 {TIMESTAMP}、{PID} 等内置占位符。
- 使用 std::chrono::steady_clock，不受系统时间回拨影响。
