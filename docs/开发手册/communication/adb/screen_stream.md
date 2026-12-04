# communication / adb screen_stream 开发手册

> 模块文件：声明 `include/communication/adb/screen_stream.hpp`，实现 `src/communication/adb/screen_stream.cpp`（泵逻辑在 `detail/screenrecord_backend.cpp` 的 `stream_engine`）
> 命名空间：`comm::adb`
> 职责：`screenrecord` 常驻推流的屏幕流门面——H.265→H.264→PNG 三阶回退、180s 时限处理、看门狗与串行重启；帧交付（回调 / 有界队列）。
> 交叉：线格式 [envelope_view.md](./envelope_view.md)、编解码 [detail/envelope.md](./detail/envelope.md)、引擎 [detail/screenrecord_backend.md](./detail/screenrecord_backend.md)、状态机 [detail/stream_state.md](./detail/stream_state.md)。

## 目录
1. [模块定位](#1-模块定位)
2. [类型定义](#2-类型定义)
3. [API 参考](#3-api-参考)
4. [行为详解](#4-行为详解)
5. [完整示例](#5-完整示例)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`screen_stream`（PIMPL）把采集细节下沉到 `detail::stream_engine`，对外只暴露启动/停止/状态/帧交付。帧 payload 为**原始码流**（库不解码）。

## 2. 类型定义

### 2.1 stream_state

`idle(0)/starting/streaming/restarting/degraded/stopping/stopped/failed`。`stream_state_name()` 短名。转移表见 [detail/stream_state.md](./detail/stream_state.md)。

### 2.2 stream_config

| 字段 | 默认 | 说明 |
|---|---|---|
| `codec_preference` | `{h265,h264,png}` | 探测顺序，首个可用即短路 |
| `width/height` | 720/1280 | 采集尺寸（`size_arg()`→"720x1280"） |
| `bit_rate` | 8'000'000 | 目标码率 bit/s |
| `time_limit_sec` | 0 | 0=自动策略 |
| `restart_margin_sec` | 10 | 自动策略提前量（180-10=170s 重启） |
| `watchdog_timeout_ms` | 5000 | 无数据重启阈值 |
| `png_interval_ms` | 200 | PNG 兜底每帧间隔 |
| `max_queue_bytes` | 16 MiB | 字节缓冲/帧队列上界 |
| `max_restarts` | 5 | 会话内自动重启上限（超即 failed） |
| `use_capability_cache` | true | 复用「serial+adb_path+size」能力缓存 |
| `max_payload_bytes` | 8 MiB | 单帧 payload 上限（超限 failed，不静默丢帧） |

### 2.3 stream_capability

三态能力：`probed_*`（是否已试跑）× `supports_*`（是否确认可用）。`supports_h265/h264/png`、`probed_h265/h264/png`、`help_parsed`、`supports_time_limit_zero`、`size_supported`、`screenrecord_version`、`probe_error`。方法 `any_supported()/supported(c)/probed(c)/set_probe_result(c,ok)`。

> ⚠️ **probed=false 不代表不支持**：仅 `probed_*==true` 时 `supported_*` 结论才可信。探测按 `codec_preference` 顺序，首个确认可用即短路——更低位编码保持「未探测」。

### 2.4 stream_stats / frame_data

`stream_stats`：`frames/bytes/seq_last/restarts/drops/resyncs/current_codec/state/last_error`。`restarts` 不含「达上限被拒那次」；`drops` 帧队列溢出逐帧计 1、字节队列溢出按事件计 1。

`frame_data`：`{frame_envelope envelope; std::string payload; view()}`——payload 副本，可长期持有。

`frame_sink` = `std::function<void(const frame_envelope&)>`（回调期视图有效）。

## 3. API 参考

```cpp
screen_stream();  explicit screen_stream(adb_config config);
adb_result<void> start(const stream_config& config = stream_config{});
void stop();
stream_state state() const;
stream_capability capability() const;
stream_stats stats() const;
void set_frame_sink(frame_sink sink);
adb_result<frame_data> next_frame(int timeout_ms = 0);
```

| API | 行为（与实现一致） |
|---|---|
| `start` | 成功=泵线程已启动（探测/首进程在泵线程内同步完成，失败进 `failed`，原因在 `stats().last_error`）；重复 start 在 stopped/failed/idle 允许，运行/收尾中→`invalid_state` |
| `stop` | 幂等；等泵线程/分发线程退出；返回后无回调 |
| `set_frame_sink` | 设回调后 `next_frame()` 不再出帧（返回超时）；未设则入有界队列 |
| `next_frame` | 队列有帧返回副本；空/超时→`timeout` |

## 4. 行为详解

### 4.1 启动与三阶回退（与实现一致）

1. 能力探测：`screenrecord --help`（输出可能在 stderr，实现合并 out+err 解析）→ 判版本/`--size`/`--time-limit 0`；按 `codec_preference` 顺序「试跑+首字节校验」（H.265→H.264→PNG），首个可用即短路。
2. 时限策略：help 明示可去限 ⇒ `--time-limit 0` + 看门狗；否则 `180 - restart_margin_sec = 170s` 主动重启。**不得默认相信 0**（部分机型仍强制 180s）。
3. 重启触发：时间到/看门狗(默认 5s 无数据)/EOF/环形缓冲溢出；**串行**（先停旧再起新）；`seq/timestamp` 跨重启单调，重启首帧 `RESTART` 置位，参数集随新流重发；`max_restarts`（默认 5）超限进 `failed`。
4. PNG 兜底：每轮 `exec-out screencap -p` 一进程一帧（实测 1–3s/帧），`codec=png`、`KEYFRAME=1`、首帧 `RESTART`；失败计 drops 并吃重启预算；状态 `degraded`（仍出帧）。

### 4.2 线程与内存（C9）

- 一个专用泵线程做阻塞读（`read_output(50)`），NAL 切分+envelope 封装同线程完成。
- 回调分发优先投递到 `runtime::thread_pool`，未初始化/抛异常退回专用分发线程。
- 帧缓冲 `MemoryToken("adb.screen_stream")`+`BufferPool(64KiB)`；`max_queue_bytes`（默认 16 MiB，约 16.9 MB/流记账）同时约束环+解析器滞留。

> ⚠️ **`start()/stop()` 不得在帧回调线程内调用**（会自我等待死锁）。把停止动作移出回调线程。
>
> ⚠️ **`clear_capability_cache(serial)`（自由函数）**：能力缓存按 `serial+adb_path+size`；换设备/尺寸或探测可疑时调用（空 serial=清全部）。

## 5. 完整示例

```cpp
#include <communication/adb/screen_stream.hpp>
#include <iostream>

int main() {
    comm::adb::adb_config cfg; cfg.serial = "127.0.0.1:16480";
    comm::adb::screen_stream stream(cfg);
    stream.set_frame_sink([](const comm::adb::frame_envelope& f){
        // 仅回调期内有效；需要留存请拷贝 f.payload
    });
    comm::adb::stream_config sc; sc.width=720; sc.height=1280;
    if (auto r = stream.start(sc); !r.ok()) { std::cerr << r.error_string() << "\n"; return 1; }
    std::this_thread::sleep_for(std::chrono::seconds(5));
    std::cout << "frames=" << stream.stats().frames
              << " codec=" << comm::adb::codec_name(stream.stats().current_codec) << "\n";
    stream.stop();
    return 0;
}
```

## 6. 常见问题

- **`capability_unsupported`**：三阶探测均失败。确认设备为 `device`（非 offline/unauthorized），看 `capability().probe_error`；部分模拟器 `screenrecord --help` 在 stderr 且不含 `--output-format`，以「试跑首字节」为准。
- **流跑 ~180s 后重启**：设备忽略了 `--time-limit 0`，是预期兜底（EOF→重启→RESTART）。
- **PNG 路径帧率极低（1–3s/帧）**：正常，仅兜底；连续画面须用 H.26x。
- **多流内存偏大**：`max_queue_bytes` 默认 16 MiB≈16.9 MB/流，按并发数调小。
