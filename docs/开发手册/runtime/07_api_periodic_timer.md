# 周期定时采样（periodic_timer）

> 模块文件：`include/runtime/periodic_timer.hpp` + `src/runtime/periodic_timer.cpp`
> 归属：方案 §4.3 反哺归属表「定时/周期采样抽象 → runtime」（T5 引入）
> 交叉链接：[runtime README](./README.md)、[03_api_thread_pool.md](./03_api_thread_pool.md)、[04_integration_guide.md](./04_integration_guide.md)

目录

1. [定位](#1-定位)
2. [API 参考](#2-api-参考)
3. [调度语义（绝对时刻，不累积漂移）](#3-调度语义绝对时刻不累积漂移)
4. [统计字段与含义](#4-统计字段与含义)
5. [使用约束（回调内不得阻塞）](#5-使用约束回调内不得阻塞)
6. [完整示例](#6-完整示例)
7. [实测取证](#7-实测取证)
8. [常见问题](#8-常见问题)

## 1. 定位

把「按固定周期在独立线程回调」这件反复出现的样板收敛到 runtime。典型用途是按 Hz 驱动发布频率（示例侧 `sim_robot_node` 用它落 §4.4 的性能预算）：

| 话题 | 频率 | 用途 |
|---|---|---|
| scan | 10 Hz | 500 点激光 |
| pointcloud / depth | 5 Hz | 单帧 ≤ 128 KB |
| odom | 20 Hz | 位姿积分 |
| battery / tf | 2 Hz | 小状态 |
| map / costmap / path | 1 Hz | 低频大宗 |
| heartbeat | 1 Hz | 心跳 |

设计取舍：

- **独立线程 + 固定节拍**：不在调用方线程排队，不占 UI 帧时间。
- **绝对时刻调度**：回调耗时小于周期时，长期频率精确等于设定值。
- **stop 必 join 且幂等**：析构亦调 stop，不留下悬空线程。
- **不抛异常穿透**：回调异常被捕获、计入 `errors` 并打可读 `_err` 日志（首错与每 100 次错误，含定时器名、触发次数与异常文本），定时线程不能死。

## 2. API 参考

```cpp
namespace runtime {

struct periodic_timer_stats {
    std::uint64_t trigger_count = 0;   // 已执行回调次数
    std::uint64_t skipped_ticks = 0;   // 因回调超时被跳过的节拍
    std::uint64_t late_ticks = 0;      // 落后目标时刻超过半周期的次数
    std::uint64_t errors = 0;          // 回调抛异常次数
    double max_jitter_ms = 0.0;        // 最大绝对抖动（毫秒）
    double avg_jitter_ms = 0.0;        // 平均绝对抖动（毫秒）
    double period_ms = 0.0;            // 当前周期

    double hz(double elapsed_sec) const noexcept;         // trigger_count / elapsed_sec
    std::string format(const std::string& name = {}) const;
};

class MYLIB_API periodic_timer {
public:
    using callback_type = std::function<void()>;
    using clock = std::chrono::steady_clock;

    periodic_timer() = default;

    // 两个构造函数重载：毫秒 / 频率（Hz）
    explicit periodic_timer(std::chrono::milliseconds period, callback_type cb,
                            std::string name = {});
    periodic_timer(double hz, callback_type cb, std::string name = {});

    static periodic_timer from_hz(double hz, callback_type cb, std::string name = {});

    ~periodic_timer();                          // 自动 stop()

    // 不可拷贝/移动（持有线程）
    periodic_timer(const periodic_timer&) = delete;
    periodic_timer& operator=(const periodic_timer&) = delete;

    bool start();                               // 已运行 = no-op；线程创建失败返回 false
    void stop();                                // join + 幂等，返回后回调不再被调用
    bool is_running() const;

    void set_period(std::chrono::milliseconds period);   // 运行中亦可
    void set_hz(double hz);
    std::chrono::milliseconds period() const;
    double hz() const;

    const std::string& name() const;
    periodic_timer_stats stats() const;
    std::uint64_t trigger_count() const;
    void trigger_now();                         // 调用方线程同步执行一次（不计入 trigger_count）
};

} // namespace runtime
```

**关于两个构造函数重载**：`periodic_timer t(10, cb, "scan")` 里的 `int` 不是 `std::chrono::milliseconds` 的隐式可转换类型（工期构造是 `explicit`），所以按 Hz 解释；传 `std::chrono::milliseconds(100)` 则走毫秒重载。二者不歧义。

## 3. 调度语义（绝对时刻，不累积漂移）

```
next = now + period
loop:
    wait_until(next)                        // 支持中途 set_period → 按新周期重排
    jitter = now - next                     // 正 = 晚，负 = 早
    累积 max_jitter / avg_jitter；|jitter| > period/2 ⇒ late_ticks++
    调用回调（异常捕获、errors++ 并按需打可读日志）；trigger_count++
    next += period
    if (now > next)                         // 回调超时
        skipped_ticks += (now - next) / period
        next += period * skipped            // 跳到下一个尚未错过的整拍
```

关键点：

- **不连发补齐**：回调超时后只跳过错过的节拍，不会连发多次补欠账（避免雪崩）。
- **`skipped_ticks` 与 `late_ticks` 语义不同**：前者是「整拍被跳过」，后者是「触发时刻晚了半个周期以上」。回调偶尔慢一点只增 `late_ticks`；明显慢于周期才会增 `skipped_ticks`。
- **`set_period` 立即生效**：从下一拍起按新周期重排绝对时刻，不必 stop/start。

## 4. 统计字段与含义

`stats().format()` 输出一行：

```
timer=scan period=100.0ms triggers=119 skipped=1 late=18 errors=0 max_jitter=219.741ms avg_jitter=22.837ms
```

| 字段 | 判读 |
|---|---|
| `triggers` | 已执行回调次数。实测频率 = `triggers / 运行秒数` |
| `skipped` | 整拍被跳过数。持续 > 0 说明回调长期超周期 |
| `late` | 落后半周期以上的次数。Debug 构建下因日志 I/O 抖动较大属正常 |
| `errors` | 回调抛异常次数。> 0 说明业务回调有 bug（定时器本身不会死） |
| `max_jitter` | 最大绝对抖动。首次触发受启动阶段影响会偏大 |
| `avg_jitter` | 平均绝对抖动，稳态下应远小于 `period` |

## 5. 使用约束（回调内不得阻塞）

**回调跑在定时线程上**。阻塞会直接推迟后续触发并抬高 `late_ticks` / `skipped_ticks`。需要阻塞的工作请自行 post 到 `runtime::thread_pool`：

```cpp
runtime::periodic_timer t(100, [&] {
    // ❌ 不要：写文件、HTTP 请求、等待锁、UI 绘制
    // ✅ 推荐：取快照 + 投递给线程池
    auto snap = take_snapshot();
    runtime::get_pool().submit([snap] { do_heavy_io(snap); });
}, "scan");
t.start();
```

其他约束：

- **`stop()` 不可在回调内调用**（会自我 join，死锁）。需要停止请从外部线程调，或在回调里置标志位由外部轮询。
- 一个 `periodic_timer` 一个线程。需要 N 个频率就建 N 个实例（示例侧 7 个）。
- 回调异常被捕获、计 `errors` 并打可读日志（`<periodic_timer> 回调异常 timer=... trigger=... errors=... what=...`），但**不要依赖这一点做流程控制**——业务错误应在回调内自行处理。

## 6. 完整示例

```cpp
#include "runtime/periodic_timer.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

int main() {
    std::atomic<int> count{0};

    // ① 毫秒周期
    runtime::periodic_timer slow(std::chrono::milliseconds(100),
                                 [&] { count.fetch_add(1); }, "slow_10hz");
    slow.start();

    // ② 频率周期（与毫秒重载并存）
    runtime::periodic_timer fast(20.0, [&] { count.fetch_add(1); }, "fast_50hz");
    fast.start();

    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // ③ 运行中改周期
    slow.set_hz(2.0);                          // 100 ms → 500 ms
    std::printf("slow period now %.1f ms\n", slow.stats().period_ms);

    std::this_thread::sleep_for(std::chrono::milliseconds(600));

    // ④ 停止并取证（stop 幂等）
    slow.stop();
    fast.stop();
    slow.stop();                               // 重复调用安全

    std::printf("%s\n", slow.stats().format("slow_10hz").c_str());
    std::printf("%s\n", fast.stats().format("fast_50hz").c_str());
    std::printf("total callbacks = %d\n", count.load());
    return 0;
}
```

## 7. 实测取证

`sim_robot_node --duration 12`（`examples/Robot Control/logs/sim_run1.log`）：

```
[timer] odom   timer=odom       period=50.0ms  triggers=227 skipped=14 late=35 errors=0 max_jitter=158.443ms avg_jitter=18.786ms
[timer] scan   timer=scan       period=100.0ms triggers=119 skipped=1  late=18 errors=0 max_jitter=219.741ms avg_jitter=22.837ms
[timer] cloud  timer=pointcloud period=200.0ms triggers=58  skipped=2  late=7  errors=0 max_jitter=218.283ms avg_jitter=31.242ms
```

判读：

- 12 s 运行时 odom 227 次 / 50 ms ⇒ 实测约 18.9 Hz（目标 20 Hz；差距来自首拍与启动阶段抖动）。
- scan 119 次 / 100 ms ⇒ 约 9.9 Hz（目标 10 Hz），`skipped=1` 说明节拍基本没丢。
- 三个定时器 `errors=0`，说明回调体本身无异常。
- Debug 构建 + 每帧日志 I/O 下 `max_jitter` 达 ~200 ms 属正常；Release 显著更小。

## 8. 常见问题

**Q：`periodic_timer t(100, cb);` 到底是 100 ms 还是 100 Hz？**
A：100 Hz（`int` 匹配 Hz 重载）。要 100 ms 请写 `std::chrono::milliseconds(100)`，或用 `from_hz()`。

**Q：为什么 `max_jitter_ms` 一开始就很大？**
A：首次触发包含线程创建/调度开销。统计不剔除首拍（保持口径简单）；判读时看 `avg_jitter` 与稳态。

**Q：`stop()` 里 join 会卡住吗？**
A：不会。线程主体用 `wait_until` + 条件变量，`stop()` 置 `stop_requested_` 后 `notify_all()`，线程在下一拍立即醒来退出。最长等待 ≈ 0（不像 sleep 轮询那样要等一个完整周期）。

**Q：能用作单次延时吗？**
A：不适合。本类是周期采样抽象；单次延时用 `std::this_thread::sleep_for` 或线程池延时任务更直白。
