// serialize.h - IR 规范化序列化 / 反序列化 / 哈希
//
// 规范化规则（C12 确定性）：
// - 集合字段（values / nodes / tasks / bridges）按名排序后写出；
//   outputs[] 顺序有语义，保持声明序
// - consumers 排序去重；params / ports 用 std::map 天然按键有序
// - 只含确定性字段：无时间戳、无指针、无遍历顺序敏感项
// - 浮点参数以最短往返表示写出；非有限值（NaN/Inf）不可表示 ⇒ 序列化失败
// - 显式类型标签（{"t":..,"v":..}）保证 ParamValue 往返无歧义
//
// dump 即 canonical：dump(pretty) 与 dump(compact) 解析回 IR 后 hash 相同。

#pragma once

#include <string>

#include "AI/neural_network/v3/ir/ir.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3 {

// 规范化 JSON 文本（pretty=true 时缩进 2 空格，供人读与取证）
mylib::result<std::string> dump_json(const Ir& ir, bool pretty = false);

// 从规范化 JSON 文本还原 IR（严格类型校验，任何字段类型/缺失错误 ⇒ parse_error）
mylib::result<Ir> parse_json(const std::string& text);

// IR hash = FNV-1a64(dump_json compact) 的 16 位小写十六进制。
// 序列化失败（如非有限浮点参数）返回空串。
std::string ir_hash(const Ir& ir);

// dump 落盘（后续任务与质量轮取证用）；pretty 默认 true
mylib::result<void> write_dump(const Ir& ir, const std::string& path,
                               bool pretty = true);

}  // namespace AI::neural_network::v3
