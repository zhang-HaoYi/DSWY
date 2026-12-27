# communication / adb detail/touch_encoder 开发手册

> 模块文件：声明 `include/communication/adb/detail/touch_encoder.hpp`，实现 `src/communication/adb/detail/touch_encoder.cpp`
> 命名空间：`comm::adb::detail`（detail 符号跨 TU/单测使用，以 `DSWY_API` 导出，非对外承诺 API）
> 职责：sendevent 事件编码、MOVE 合并、input 兜底编码、探针/模式判定、自适应批参数、统计累加、可靠批发送。
> 交叉：调用方 [../touch_input.md](../touch_input.md)、几何/映射 [touch_device.md](./touch_device.md)。

## 1. 模块定位

触控注入的"编码 + 规划 + 探针 + 统计"层，几乎所有环节可注入（`touch_exec`/`batch_runner`/`point_mapper`），离线单测无需设备。

## 2. 类型定义

| 结构 | 关键字段 |
|---|---|
| `sendevent_geometry` | `node`、ABS 事件码（`abs_mt_slot/tracking_id/position_x/y`、`btn_touch`）；`valid()=!node.empty()` |
| `touch_command` | `vector<string>`（一条 sendevent 命令行） |
| `gesture_batch` | `commands`、`point_count`、`contains_down`、`contains_up` |
| `encoded_gesture` | `batches`、`move_points`（合并后）、`dropped_moves`（合并窗口丢弃）；`points()` |

## 3. sendevent 编码

```cpp
std::vector<touch_command> encode_down(const sendevent_geometry&, int slot, int tracking_id, int raw_x, int raw_y);
std::vector<touch_command> encode_move(const sendevent_geometry&, int raw_x, int raw_y);
std::vector<touch_command> encode_up(const sendevent_geometry&);
std::vector<touch_command> encode_syn(const sendevent_geometry&);
std::vector<touch_point> merge_move_points(const std::vector<touch_point>& moves, int window_ms, std::size_t* dropped=nullptr);
void fill_missing_timestamps(touch_input::gesture&, std::uint64_t origin_us, int merge_window_ms);
encoded_gesture plan_sendevent_gesture(const sendevent_geometry&, const touch_config&, int tracking_id,
                                       const touch_input::gesture&, const point_mapper& mapper);
touch_command pack_sendevent_batch(const gesture_batch&);
```

- `plan_sendevent_gesture`：DOWN 批 + MOVE 批（每批 ≤ `batch_max_points`）+ UP 批。`mapper=nullptr` 时直接取整（纯编码单测）。
- `merge_move_points`：按 `window_ms` 合并 MOVE 点；`dropped` 返回丢弃数。
- `pack_sendevent_batch`：把一批折成 `sh -c "<cmd1>; <cmd2>; ..."`——设备侧仍是逐个 sendevent 进程，但**一次 shell ack**；命令行只由常量与整数构成（节点路径经白名单），不含调用方输入。

> ⚠️ **ts_us==0 的语义**（与 touch_input.md 一致）：`plan_sendevent_gesture` 中 ts_us 为 0 的点不参与合并判定，视为沿用上一点时间；`fill_missing_timestamps` 在 perform 前补齐（合并窗口+1ms 单调）。

## 4. input 兜底编码（每次调用一个 Java 进程）

```cpp
touch_command make_input_tap(int x, int y);
touch_command make_input_swipe(int x1, int y1, int x2, int y2, int duration_ms);
touch_command make_input_motionevent(const std::string& action, int x, int y);
encoded_gesture plan_input_tap(int x, int y);            // 一条 input tap = 1 进程
encoded_gesture plan_input_swipe(...);                   // 一条 input swipe = 1 进程
encoded_gesture plan_input_gesture(const touch_config&, const touch_input::gesture&); // 自由轨迹，每批 1 点
```

`plan_input_gesture` 仅用于 `perform()` 自由轨迹（tap/swipe 各有单进程专线）；MOVE 点按合并窗口合并以减少进程数，每批 `point_count=1`。

## 5. 探针与模式判定

```cpp
struct probe_facts { bool sendevent_exists, shell_in_input_group, node_writable, injection_ok;
                     int samples, successes; std::uint64_t per_event_us; };
struct probe_result { touch_mode mode; probe_facts facts; double ack_success_ratio; std::string reason; };
struct adaptive_limits { std::size_t batch_points=8; int ack_timeout_ms=1500; int force_release_timeout_ms=2000; };
struct probe_deps { touch_exec exec; std::function<...> write_batch; sendevent_geometry geometry;
                    bool injection_point_available; int probe_raw_x, probe_raw_y; };

adaptive_limits compute_adaptive_limits(const touch_config&, std::uint64_t per_event_us);
touch_mode decide_touch_mode(const probe_facts&, const touch_config&, std::string* reason);
probe_result run_probe(const probe_deps&, const touch_config&);
bool lookup_probe_cache(const std::string& serial, probe_result& out);
void store_probe_cache(const std::string& serial, const probe_result& result);
void clear_probe_cache(const std::string& serial = "");
```

探针顺序（与实现一致）：`sendevent 存在 → shell 在 input 组 → 节点可写 → 试注入（allow_probe_injection 时点按注入，否则只写 SYN）→ probe_samples 次批 ack 实测`。`decide_touch_mode`：全部达标才 sendevent，否则 input_events（`reason` 说明）。

`compute_adaptive_limits`（`per_event_us=0` 时严格用配置值）：批大小使「批耗时 ≈ 0.6×超时」留 40% 余量；超时 ≥ 2×批耗时 + 200ms；强制抬起超时始终 ≥ 2000ms（安全动作不因激进超时失败）。

> ⚠️ **缓存只存 sendevent 可用结果**：`store_probe_cache` 按 serial 缓存；`clear_probe_cache` 空 serial=清全部（对应公共 `clear_touch_probe_cache`）。

## 6. 统计与可靠发送

```cpp
struct touch_metrics {
    static constexpr std::size_t k_max_latency_samples = 4096;
    mutable std::mutex mutex; touch_stats counters; std::vector<std::uint32_t> latency_us;
    void record_batch(std::uint32_t latency_us);   // batches+1、采样、连续失败清零
    void record_points/retry/forced_release/failure/gesture/tap/swipe(...);
    void set_mode(touch_mode); void set_last_error(std::string);
    std::uint64_t consecutive_failures() const;
    touch_stats snapshot() const;                  // 排序副本算 P50/P95/max
};
using batch_runner = std::function<adb_result<std::string>(const std::vector<touch_command>& commands, int timeout_ms)>;
```

延迟在「批 submit → ack 完成」处采样（steady_clock 微秒），环形保留最近 4096 个；`snapshot()` 排序求 P50/P95/max。连续失败计数（成功一批即清零）是运行时自动降级（`degrade_after_failures`）的判据。`batch_runner` 真实实现包 `shell_session::run_batch`（每批一次 ack）。

## 7. 完整示例（离线编码）

```cpp
comm::adb::detail::sendevent_geometry g; g.node = "/dev/input/event3";
comm::adb::touch_config cfg;
comm::adb::touch_input::gesture gg;
gg.down = {540,960,1000,0};
gg.moves = {{560,960,1008,0},{580,960,1016,0},{600,960,1024,0}};
auto enc = comm::adb::detail::plan_sendevent_gesture(g, cfg, /*tracking_id*/1, gg, nullptr);
// enc.batches：DOWN 批 + MOVE 批（按合并窗口）+ UP 批
```
