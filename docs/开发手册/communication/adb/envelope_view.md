# communication / adb envelope_view 开发手册

> 模块文件：`include/communication/adb/envelope_view.hpp`（header-only 纯数据：常量、枚举、inline 函数、POD 视图，无对应 `.cpp`）
> 命名空间：`comm::adb`
> 职责：帧 envelope 的**公共视图**——线格式常量、`codec` 枚举、flag 组装/解析、`frame_envelope` POD。
> 交叉：编解码实现在 [detail/envelope.md](./detail/envelope.md)；屏幕流 [screen_stream.md](./screen_stream.md)。

## 1. 模块定位

只暴露视图/常量/枚举（纯数据，不引入流/日志/实现依赖），不含编解码器，也不新增导出符号。`codec` 的流输出重载在 detail/envelope.hpp。

## 2. 线格式（小端，与 C5 逐字节一致）

| 偏移 | 长度 | 字段 | 说明 |
|---|---|---|---|
| 0 | 1 | `version` | 低 4 位=协议版本（当前 `1`），高 4 位=flags |
| 1 | 4 | `seq` | 帧序号（u32，回绕按 u32 处理） |
| 5 | 8 | `timestamp_us` | 采集时间戳（u64 微秒，单调不倒退） |
| 13 | 4 | `length` | payload 字节数（u32，默认上限 8 MiB） |
| 17 | N | `payload` | 码流原始字节（H.26x=单个 Annex-B NAL；PNG=完整 PNG） |
| 17+N | 4 | `crc32c` | CRC32C(17 字节头 + payload)，小端 |

flags（version 字节高 4 位，保持原始位序）：bit4..5=codec（0=h264,1=h265,2=png,3 保留），bit6=RESTART（重启首帧），bit7=KEYFRAME（IDR/IRAP 或 PNG）。

## 3. 常量与函数

```cpp
inline constexpr std::size_t envelope_header_size = 17;
inline constexpr std::size_t envelope_checksum_size = 4;
inline constexpr std::size_t envelope_overhead_size = envelope_header_size + envelope_checksum_size; // 21
inline constexpr std::size_t envelope_max_payload_default = 8u*1024u*1024u;
inline constexpr std::uint8_t envelope_version_current = 0x01;
inline constexpr std::uint8_t envelope_version_mask = 0x0F;
inline constexpr std::uint8_t frame_flag_codec_mask = 0x30;
inline constexpr std::uint8_t frame_flag_restart = 0x40;
inline constexpr std::uint8_t frame_flag_keyframe = 0x80;

enum class codec : std::uint8_t { h264=0, h265=1, png=2 };
inline constexpr const char* codec_name(codec c);
inline constexpr std::uint8_t codec_from_flags(std::uint8_t flags);       // (flags&0x30)>>4
inline constexpr bool codec_bits_valid(std::uint8_t bits);               // bits<=2
inline constexpr std::uint8_t make_frame_flags(codec c, bool restart, bool keyframe);
inline constexpr std::uint8_t make_version_byte(std::uint8_t flags);     // (flags&0xF0)|(ver&0x0F)
inline constexpr std::size_t envelope_frame_size(std::uint32_t payload_size); // 21 + payload
```

> ⚠️ **`codec` 数值与线上位强绑定**：`h264=0/h265=1/png=2`，禁止重排（与 flags bit4..5 一一对应，重排会破坏与已交付码流的兼容）。

## 4. frame_envelope（POD 视图）

| 字段 | 类型 | 说明 |
|---|---|---|
| `version` | `u8` | 低 4 位协议版本（解码后已掩掉 flags） |
| `flags` | `u8` | 高 4 位 flags（原始位序） |
| `seq` | `u32` | 帧序号 |
| `timestamp_us` | `u64` | 采集时间戳 |
| `payload_size` | `u32` | 头部 length（有效帧时 == payload.size()） |
| `checksum` | `u32` | 头部携带的 CRC32C |
| `checksum_ok` | `bool` | 校验是否通过 |
| `payload` | `std::string_view` | payload 视图 |

方法：`codec_bits()/codec_type()/restart()/keyframe()/version_byte()/frame_size()`。

> ⚠️ **`payload` 视图生命周期**：由解码器 `feed_into` 产出的 `frame_envelope`，其 `payload` 指向解码器内部缓冲，**仅在回调期间有效**；要长期持有用 `frame_data`（[screen_stream.md](./screen_stream.md)）或 `decoded_frame.payload` 副本（[detail/envelope.md](./detail/envelope.md)）。

## 5. 完整示例

```cpp
std::uint8_t v = comm::adb::make_version_byte(comm::adb::make_frame_flags(comm::adb::codec::h265, true, true));
// version 字节：低4位=1，bit5..4=01(h265)，bit6=1(restart)，bit7=1(keyframe)
comm::adb::frame_envelope fe; fe.flags = 0xF0 | 0x01;   // 仅示意
auto c = fe.codec_type();                                 // 解析 codec 位
```
