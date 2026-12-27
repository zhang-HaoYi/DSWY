# communication / adb detail/envelope 开发手册

> 模块文件：声明 `include/communication/adb/detail/envelope.hpp`，实现 `src/communication/adb/detail/envelope.cpp`
> 命名空间：`comm::adb::detail`（detail 符号跨 TU/单测使用，以 `DSWY_API` 导出，非对外承诺 API）；并在 `comm::adb` 提供 `operator<<(ostream&, codec)`
> 职责：中层 envelope 协议——CRC32C、帧编码器 `frame_encoder`、流式帧解码器 `frame_decoder`。
> 交叉：线格式 [../envelope_view.md](../envelope_view.md)、切分 [nal.md](./nal.md)、引擎 [screenrecord_backend.md](./screenrecord_backend.md)。

## 1. 模块定位

线格式与 envelope_view 字段表逐项一致（小端）。编码器只组装不流控；解码器按流式任意切块喂入、损坏/空洞逐字节重同步，任何异常只计数不抛。一个流一个实例，非线程安全。

## 2. CRC32C（Castagnoli，反射多项式 0x82F63B78）

```cpp
inline constexpr std::uint32_t crc32c_initial_state = 0xFFFFFFFFu;
std::uint32_t crc32c_update(std::uint32_t state, std::string_view data) noexcept;  // 续算（未取反）
constexpr std::uint32_t crc32c_finish(std::uint32_t state);                         // 取反得校验值
std::uint32_t crc32c(std::string_view data) noexcept;                               // 一次性
std::uint32_t crc32c_extend(std::uint32_t previous, std::string_view data) noexcept; // 在已算值上追加
```

> 💡 `crc32c_extend(previous, data)` 内部 `crc32c_update(~previous, data)`——`previous` 是**最终校验值**（已取反），故先 `~` 还原状态再续算，结果与一次性 `crc32c(拼接)` 一致。用于分块喂入时增量校验。

## 3. frame_encoder

```cpp
explicit frame_encoder(std::size_t max_payload = envelope_max_payload_default);  // 默认 8 MiB
adb_result<std::string> encode(codec c, bool restart, bool keyframe,
                               std::string_view payload, std::uint64_t timestamp_us);
std::uint32_t next_seq() const;
void reset_seq(std::uint32_t seq = 0);
std::size_t max_payload() const;
```

| 行为 | 说明（与实现一致） |
|---|---|
| seq | 每次 encode 消耗一个 seq（从 0 起，u32 回绕）；**失败不消耗**（可重试同帧） |
| timestamp | 由调用方提供（u64 微秒），保证重启后仍单调 |
| payload 超限 | `output_limit_exceeded` |
| codec 非法 | `invalid_argument` |

## 4. frame_decoder

```cpp
using frame_sink = std::function<bool(const frame_envelope&)>;   // 返回 false=不再要后续帧
explicit frame_decoder(std::size_t max_payload = envelope_max_payload_default);
std::vector<decoded_frame> feed(std::string_view chunk);
void feed_into(std::string_view chunk, const frame_sink& sink);
void reset() noexcept;                 // 清空半帧缓冲与上一帧状态（统计不清零）
const decoder_stats& stats() const;
std::size_t pending_bytes() const;
std::size_t max_payload() const;  void set_max_payload(std::size_t);
std::size_t stall_budget() const; void set_stall_budget(std::size_t);
```

`decoded_frame`：`{frame_envelope envelope; std::string payload; view()}`——payload 为**独立副本**（不引用解码器内部缓冲），可长期持有/搬运，避免悬垂 `string_view`。

`decoder_stats`：`frames/payload_bytes/resyncs/dropped_bytes/crc_failures/length_rejects/seq_gaps/timestamp_regressions/restart_frames`。`resyncs`=连续丢弃段次数（每段只记 1 次）；`seq_gaps/timestamp_regressions` 不计 restart 帧。

重同步逻辑（与实现一致）：
1. 扫描低 4 位==版本号 且 length 合法 且 CRC 通过的候选；
2. 头部声明 length 未凑齐时，在 `max_payload` 内前视「完整且 CRC 通过」的帧，避免一个坏 length 卡死整条流；
3. 性能模型：游标每字节只查一次、同候选整帧 CRC 只验一次、前视预算按输入字节累积（每 feed ≥64KiB），故 1–8MiB 大帧分块喂入也不 O(n²) 退化。

> ⚠️ **`feed_into` 不吞异常**：调用方（sink）抛出的异常会直接从 `feed_into` 传播（区别于 feed 内部只计数）。
>
> ⚠️ **`set_max_payload` 仅在缓冲为空时有确定语义**：会同步夹紧 `stall_budget ≥ max_payload + 21`（一帧完整候选字节数），防止调小后安全阀误伤真实帧。
>
> ⚠️ **流重启/重连须调 `reset()`**：否则旧半帧数据会作为「待凑齐的半帧」吞掉新流开头。

## 5. 完整示例

```cpp
comm::adb::detail::frame_decoder dec;
dec.feed_into(chunk, [](const comm::adb::frame_envelope& f){
    if (!f.checksum_ok) return true;        // 理论不会发生：解码器只产出通过校验的帧
    // 处理 f.seq / f.timestamp_us / f.payload（仅本次回调有效）
    return true;                            // false 则提前结束本段
});
auto st = dec.stats();                      // 看 resyncs/dropped_bytes 判断链路质量
```
