# communication / adb detail/screenrecord_backend 开发手册

> 模块文件：声明 `include/communication/adb/detail/screenrecord_backend.hpp`，实现 `src/communication/adb/detail/screenrecord_backend.cpp`
> 命名空间：`comm::adb::detail`（detail 符号跨 TU/单测使用，以 `DSWY_API` 导出，非对外承诺 API）
> 职责：屏幕流可注入后端——`stream_engine`（泵）、进程工厂/时钟/探测（可替换，便于离线单测）、命令 argv 构造、能力缓存、时限策略。
> 交叉：门面 [../screen_stream.md](../screen_stream.md)、编解码 [envelope.md](./envelope.md)、切分 [nal.md](./nal.md)、状态机 [stream_state.md](./stream_state.md)。

## 1. 模块定位

把"真实 adb 子进程"抽象成可注入的 `stream_process_factory` + `stream_clock` + `capability_probe_fn`，使 `stream_engine` 的泵/重启/降级逻辑可用假后端离线单测。

## 2. 可注入抽象

### 2.1 stream_process_handle

函数式进程句柄：`read_output(timeout_ms)/read_error/is_running/stop/exit_code`；`valid()/read()/read_err()/running()/close()`。

### 2.2 stream_process_factory / 默认工厂

```cpp
using stream_process_factory = std::function<adb_result<stream_process_handle>(
    const std::string& executable, const std::vector<std::string>& argv, int read_timeout_hint_ms)>;
stream_process_factory make_real_process_factory();   // 真实 comm::ProcessPipe
```

> ⚠️ **真实工厂不用 ProcessPipe 的 output callback**：历史 P2——callback 在锁内执行。读取只经 `read_output/read_error`；泵线程用 `read_output(50)` 及时 drain，避免 ProcessPipe 内部 10 MiB 缓冲被静默清空（见 process_pipe.md §4.3）。

### 2.3 stream_clock

`now_us`/`sleep_ms`；`steady()` 真实时钟；假时钟用于在单测里推进时限/看门狗而无需真等。

### 2.4 capability_probe_fn / probe_capability

默认探测：`--help`（合 stdout+stderr）解析 + 按 `codec_preference` 顺序对「未探测」编码试跑（首个确认可用即短路；已确认不支持的不重复试跑）。`known` 通常来自缓存（含 probed/supports 三态），绝不把未探测当不支持。

## 3. 命令构造与解析

| 函数 | 说明（与实现一致） |
|---|---|
| `adb_global_args(adb)` | adb 全局参数（当前只有 `-s <serial>`） |
| `build_screenrecord_argv(adb, config, codec, time_limit_sec)` | `exec-out screenrecord ...`，**最后参数为 `-`**；`time_limit_sec` 传 `--time-limit`（0=去限时，仅设备支持时） |
| `build_screencap_argv(adb)` | PNG 兜底 `exec-out screencap -p` |
| `parse_screenrecord_help(text, cap)` | 解析版本/`--size`/`--time-limit 0`；**对换行与大小写不敏感**（"Set to 0"与"to remove the time limit."折行，先归一化空白） |
| `looks_like_annex_b(head, codec)` | 首字节是否合法 Annex-B（含起始码且 NAL 类型对编码合理） |
| `looks_like_png(head)` | 是否 PNG 签名 `89 50 4E 47 0D 0A 1A 0A` |

## 4. 时限策略（C6）

```cpp
struct time_limit_policy { int command_time_limit_sec; int proactive_restart_sec; };
time_limit_policy resolve_time_limit(const stream_config& config, const stream_capability& cap);
```

| 条件 | command `--time-limit` | 主动重启 |
|---|---|---|
| `time_limit_sec > 0` | 该值 | 提前 `restart_margin_sec` |
| `time_limit_sec == 0` 且 help 明示支持 0 | 0（去限时） | 不主动重启（靠看门狗/EOF） |
| 其它 | `180 - restart_margin_sec`（默认 170） | 到点主动重启 |

## 5. 能力缓存

| 函数 | 说明 |
|---|---|
| `capability_cache_key(adb, config)` | `serial + adb 路径 + 采集尺寸`（空串=不缓存） |
| `cache_capability(key, cap)` | 原样保存三态（probed/supports） |
| `cached_capability(key, out)` | 命中返回 true 并写 out（可能是**部分**探测结果，调用方继续补探测） |
| `clear_capability_cache()` | 清全部 |
| `clear_capability_cache_for_serial(serial)` | 按 serial 前缀清除（空=全部；对应公共 `clear_capability_cache(serial)`） |

## 6. stream_engine

```cpp
struct options { adb_config adb; stream_config stream; stream_clock clock;
                 stream_process_factory factory; capability_probe_fn probe; };
adb_result<void> start(options opts);   // 非法状态/参数→错误；能力不可用→capability_unsupported
void stop(); bool running() const;
stream_state state() const; stream_capability capability() const; stream_stats stats() const;
void set_frame_sink(frame_sink sink); adb_result<frame_data> next_frame(int timeout_ms);
```

`options` 五个字段默认：clock=steady、factory=make_real_process_factory、probe=probe_capability。替换它们即可离线跑泵/重启/降级逻辑。

## 7. 完整示例（离线假后端）

```cpp
comm::adb::detail::stream_engine eng;
comm::adb::detail::stream_engine::options o;
o.adb.serial = "fake";
o.stream.width = 720; o.stream.height = 1280;
o.clock = /* 假时钟：手动推进 now_us / 记录 sleep_ms */;
o.factory = /* 假工厂：返回预置 H.264 字节 */;
o.probe = [](auto&, auto&, auto known, auto&, auto&){ /* 直接声明 supports_h264 */ };
eng.start(o);        // 不触碰真机
```

## 待确认清单

- [ ] `stream_engine` 泵线程内"探测/首进程同步完成"的细节（C9 线程模型）在 [../screen_stream.md](../screen_stream.md) §4 描述，本册聚焦可注入面，未逐行展开 engine 内部重启串行化实现。
