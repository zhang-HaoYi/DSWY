# communication / adb detail/stream_state 开发手册

> 模块文件：声明 `include/communication/adb/detail/stream_state.hpp`，实现 `src/communication/adb/detail/stream_state.cpp`
> 命名空间：`comm::adb::detail`（detail 层，符号跨 TU/单测使用，以 `DSWY_API` 导出，非对外承诺 API）
> 职责：屏幕流生命周期的显式状态机，非法转移返回 `adb_error::invalid_state`。
> 交叉：使用方 [../screen_stream.md](../screen_stream.md)、状态枚举 [../screen_stream.md](../screen_stream.md)。

## 1. 模块定位

只保存当前状态；转移规则由静态转移表给出，供实现与测试共用。非线程安全（由 screen_stream/stream_engine 在互斥锁内调用）。不 include process_pipe/thread_pool/memory_token。

## 2. 转移表（与头注释一致）

| from | 允许的 to |
|---|---|
| `idle` | starting / stopped |
| `starting` | streaming / degraded / stopping / failed |
| `streaming` | restarting / degraded / stopping / failed |
| `restarting` | streaming / degraded / stopping / failed |
| `degraded` | streaming / restarting / stopping / failed |
| `stopping` | stopped / failed |
| `stopped` | starting |
| `failed` | starting / stopped |

语义约定：starting 后进入 streaming（H.26x 常驻推流）或 degraded（PNG 兜底/降级，仍出帧）；restarting 是「旧进程已停、新进程启动中」过渡态；stopping 仅由调用方 stop() 触发；failed 仅由 start()/stop() 离开。

## 3. API 参考

```cpp
class state_machine {
public:
    state_machine();                                   // 初始 idle
    explicit state_machine(stream_state initial);      // 单测用，不校验可达性
    stream_state state() const noexcept;
    const char* name() const noexcept;
    static bool is_allowed(stream_state from, stream_state to) noexcept;
    bool can_transition(stream_state to) const noexcept;
    adb_result<void> transition(stream_state to);      // 非法→invalid_state 且状态不变
    void reset(stream_state to = stream_state::idle) noexcept; // 不校验
};
```

> ⚠️ **`transition` 非法时状态不变**：返回 `invalid_state`，`state()` 仍为原值；调用方据错误决定重试/中止。
>
> ⚠️ **`state_machine(initial)` 与 `reset(to)` 不校验**：仅供单测构造与 stop/重启清理，可达性由调用方保证。

## 4. 完整示例

```cpp
comm::adb::detail::state_machine sm;            // idle
sm.transition(comm::adb::stream_state::starting);   // ok
// 从 starting 直接 to stopped 非法 → 返回 invalid_state，仍为 starting
```
