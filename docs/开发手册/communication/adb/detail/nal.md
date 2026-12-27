# communication / adb detail/nal 开发手册

> 模块文件：声明 `include/communication/adb/detail/nal.hpp`，实现 `src/communication/adb/detail/nal.cpp`
> 命名空间：`comm::adb::detail`（detail 符号跨 TU/单测使用，以 `DSWY_API` 导出，非对外承诺 API）
> 职责：H.264/H.265 Annex-B 起始码切分与 NAL 类型判定（只切分分类，不解码）。
> 交叉：被 [screenrecord_backend.md](./screenrecord_backend.md)/[envelope.md](./envelope.md) 用于 H.26x 码流成帧；编解码 [envelope.md](./envelope.md)。

## 1. 模块定位

`annex_b_parser` 流式切分器，一个输入流一个实例，非线程安全。支持 3 字节（00 00 01）与 4 字节（00 00 00 01）起始码，前导零按 Annex-B 规范并入起始码。对 PNG（非 Annex-B）不适用（`applicable()==false`，feed/flush 恒空）。

## 2. 类型定义

### 2.1 nalu_kind

`unknown(0)/vps/sps/pps/sei/idr/irap/slice/other`。映射（与注释一致）：vps=H.265(32)，sps=H.264(7)/H.265(33)，pps=H.264(8)/H.265(34)，sei=H.264(6)/H.265(39/40)，idr=H.264(5)/H.265(19/20)，irap=H.265(16..18/21)，slice=非关键帧 VCL 片。`nalu_kind_name()`/`operator<<` 供日志。

### 2.2 nalu_unit

| 字段 | 说明 |
|---|---|
| `kind` | 语义分类 |
| `type` | 原始 nal_unit_type |
| `keyframe` | 是否 IDR/IRAP |
| `parameter_set` | 是否 VPS/SPS/PPS |
| `start_code_size` | 原始起始码字节数（3/4，含前导零） |
| `prefix_size` | data 内起始码前缀长度（normalize 时为 4） |
| `data` | 完整 NAL 字节（含起始码） |
| `payload()` | 去起始码的 NAL 字节（首字节=NAL 头） |

## 3. API 参考

```cpp
explicit annex_b_parser(codec c, bool normalize_start_code = true);
std::vector<nalu_unit> feed(std::string_view chunk);
std::vector<nalu_unit> flush();
void reset() noexcept;                 // 清缓冲与状态（计数保留）
std::size_t pending_bytes() const;     // 未成帧待解析字节数
codec codec_type() const;
bool applicable() const;               // codec != png
std::size_t dropped_bytes() const;     // 首个起始码前被丢弃脏字节累计
std::size_t empty_units() const;       // 零长度 NAL 丢弃次数
std::size_t units() const;             // 已输出 NAL 数
```

切分规则（与实现一致）：
1. 任意切块喂入（跨块缓冲），不假设输入是完整码流；
2. 首个起始码之前的脏字节直接丢弃并计 `dropped_bytes`；
3. 零长度 NAL（两起始码紧邻）丢弃并计 `empty_units`；
4. `flush()` 输出尾部残片（可能被截断，调用方判定可用性）后清缓冲；
5. 输出 data 默认统一为 4 字节起始码前缀（`normalize`），原始起始码长度另存。

> ⚠️ **normalize 改前缀长度**：默认 4 字节起始码，`payload()` 用 `prefix_size` 跳过；若 `normalize_start_code=false` 则保留原始 3/4 字节。下游 envelope 封装按"单个 Annex-B NAL"交付原始字节。
>
> ⚠️ **PNG 不能用本解析器**：`applicable()` 为 false，feed/flush 恒空。PNG 整帧直接作为 payload（见 envelope.md）。

## 4. 完整示例

```cpp
comm::adb::detail::annex_b_parser parser(comm::adb::codec::h264);
for (const auto& nalu : parser.feed(chunk)) {
    if (nalu.keyframe) { /* IDR，参数集+关键帧一起作为一帧 */ }
}
for (const auto& nalu : parser.flush()) { /* 流结束残片 */ }
```
