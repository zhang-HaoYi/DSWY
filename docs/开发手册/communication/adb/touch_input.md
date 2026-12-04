# communication / adb touch_input 开发手册

> 模块文件：声明 `include/communication/adb/touch_input.hpp`，实现 `src/communication/adb/touch_input.cpp`（探针/几何在 `detail/touch_device.cpp`、`detail/touch_encoder.cpp`）
> 命名空间：`comm::adb`
> 职责：单指触控推流——`sendevent` 优先、`input` 兜底、MOVE 合并、ack 可靠、失败强制抬起。
> 交叉：设备发现 [detail/touch_device.md](./detail/touch_device.md)、编码 [detail/touch_encoder.md](./detail/touch_encoder.md)、会话 [adb_session.md](./adb_session.md)。

## 目录
1. [模块定位](#1-模块定位)
2. [类型定义](#2-类型定义)
3. [API 参考](#3-api-参考)
4. [行为详解](#4-行为详解)
5. [完整示例](#5-完整示例)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`touch_input`（PIMPL）只支持单指 down/move/up（多指为二期预留，当前 `pointer_id` 恒 0）。线程：所有公开接口内部串行化，同实例多线程调用不并发下发；`stats()/active_mode()/probe()` 只读快照；`connect()/stop()` 幂等。

## 2. 类型定义

### 2.1 touch_point

| 字段 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `x/y` | `double` | 0 | 逻辑坐标 px（左上原点，当前屏幕朝向） |
| `ts_us` | `u64` | 0 | 事件时间戳（微秒，单调；**0=未提供**） |
| `pointer_id` | `u8` | 0 | 单指恒 0 |

> ⚠️ **`ts_us==0` 的含义**：`perform()` 会按「合并窗口+1ms」合成单调时间戳保证轨迹点不被静默丢弃；但**直接调 detail 规划函数时**，任一点 `ts_us==0` 会关闭 MOVE 合并（保留全部点）。

### 2.2 touch_mode

`auto_detect(0)/sendevent(1)/input_events(2)`。

### 2.3 touch_config（关键默认值）

| 字段 | 默认 | 说明 |
|---|---|---|
| `serial` | "" | 空=不追加 `-s` |
| `adb_path` | "" | 空=「显式 > MYLIB_ADB_PATH > PATH」；经 `adb_session::touch()` 创建时自动继承会话已解析路径 |
| `mode` | auto_detect | 注入模式 |
| `move_merge_window_ms` | 8 | MOVE 合并窗口（<=0 关闭） |
| `batch_max_points` | 8 | 单 sendevent 批最多接触点 |
| `ack_timeout_ms` | 1500 | 单批等待 shell ack 超时 |
| `probe_samples` | 20 | 探针实测批 ack 样本数 |
| `probe_success_ratio` | 1.0 | 启用 sendevent 最低 ack 成功率 |
| `allow_probe_injection` | true | 探针是否允许真实试注入 |
| `max_retries` | 1 | 单批 ack 失败重发次数 |
| `rotation_override` | -1 | -1=自动；0/90/180/270=强制 |
| `use_probe_cache` | true | 复用按 serial 缓存的成功探针结果 |
| `adaptive_batching` | true | 按实测每事件开销自动收紧批大小/超时 |
| `degrade_after_failures` | 3 | 连续批失败达此数自动降级 input_events（0=不降级） |

### 2.4 touch_stats / touch_probe_report

`touch_stats`：`gestures/taps/swipes/points/batches/retries/forced_releases/failures/consecutive_failures/p50_us/p95_us/max_us/active_mode/last_error`。

`touch_probe_report`（connect 后有效）：判定模式、`sendevent_exists`、`shell_in_input_group`(gid 1004)、`node_writable`、`injection_ok`、`ack_success_ratio`、`samples/successes`、`per_event_us`、`effective_batch_points/effective_ack_timeout_ms`、`device_node`、`raw_min/max_x/y`、`panel/logical_width/height`、`rotation`、`rotation_source`、`reason`（启用 sendevent 时为空）。

## 3. API 参考

```cpp
struct gesture { touch_point down; std::vector<touch_point> moves; std::uint64_t up_ts_us = 0; };
touch_input();  explicit touch_input(touch_config config);
adb_result<void> connect();
adb_result<void> tap(double x, double y);
adb_result<void> swipe(double x1, double y1, double x2, double y2, int duration_ms);
adb_result<void> perform(const gesture& g);
touch_stats stats() const;  touch_mode active_mode() const;  bool connected() const;
touch_probe_report probe() const;
void stop();
// 自由函数
MYLIB_API void clear_touch_probe_cache(const std::string& serial = "");
```

| API | 行为（与实现一致） |
|---|---|
| `connect()` | 解析 adb 路径、启动持久 shell、发现触摸设备与屏幕几何、跑探针；显式 `sendevent` 模式探针/发现失败→错误；`auto_detect` 降级到 input_events 并在 `probe().reason` 说明；显式 `input_events` 跳过设备发现 |
| `tap(x,y)` | sendevent=DOWN 批+UP 批；input 兜底=`input tap`（1 进程） |
| `swipe(...)` | sendevent=DOWN+若干 MOVE 批+UP；input 兜底=`input swipe`；内部约 10ms 采样 |
| `perform(g)` | sendevent=DOWN+MOVE 批+UP；input 兜底=`input motionevent` 序列（每点一进程） |
| `stop()` | 幂等；可再 connect |

> ⚠️ **手势中途失败强制抬起**：tap/swipe/perform 失败时会执行抢救性 UP（计入 `forced_releases`），避免设备停在按下态。
>
> ⚠️ **`up_ts_us` 不触发 sleep**：gesture 的抬起时间戳只作时间轴记录/统计口径，当前实现不据它等待（避免人为拉长延迟）。
>
> ⚠️ **`clear_touch_probe_cache` 只缓存成功正结果**：失败/降级结果不入缓存；设备权限或 SELinux 变化后可用它强制重探。

## 4. 行为详解

### 4.1 探针决定模式（connect）

① 权限探测（`/system/bin/sendevent` 存在？shell 在 input 组？节点可写？试注入成功？）；② `getevent -pl` 发现触摸节点与 ABS 范围；③ 批 ack 实测 `probe_samples` 个样本，成功率 < `probe_success_ratio` 或不可注入→降级 input_events；④ `adaptive_batching` 据 `per_event_us` 收紧 `effective_batch_points/effective_ack_timeout_ms`。

### 4.2 坐标映射（detail/touch_device，与实现一致）

面板坐标→raw：`map_panel_to_raw`；逻辑坐标（当前 rotation）→raw：`map_logical_to_raw`（rotation 来自 `dumpsys input` 的 SurfaceOrientation，退路 `wm size`+`dumpsys window displays` 的 cur=WxH，或 `rotation_override`）。

## 5. 完整示例

```cpp
#include <communication/adb/touch_input.hpp>

int main() {
    comm::adb::touch_config cfg; cfg.serial = "127.0.0.1:16480";
    comm::adb::touch_input input(cfg);
    if (!input.connect().ok()) return 1;     // auto_detect；失败可看 probe().reason
    input.tap(540, 960);
    input.swipe(400, 800, 800, 800, 300);
    auto s = input.stats();
    std::cout << "p95_us=" << s.p95_us << " batches=" << s.batches << "\n";
    input.stop();
    return 0;
}
```

## 6. 常见问题

- **一直 input_events 模式（手感差）**：探针未通过。看 `probe().reason`（常见：sendevent 不存在、不在 input 组、节点不可写）。
- **横竖屏坐标错位**：rotation 探测失败，试 `rotation_override=0/90/180/270` 强制。
- **批失败降级**：连续失败达 `degrade_after_failures` 自动转 input_events（看 `stats().active_mode`）。
