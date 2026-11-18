// synthetic.h - V3 T8 数据层（P4）：确定性合成噪声数据集生成器
//
// 目的：给训练链路与用例提供**可复现**的合成样本（真源 §5.8：噪声数据只证明链路，
// 不得当作模型性能/安全结论）。参数全部显式：草种数（由 schema 的 slot 数决定，不硬编码）、
// 每实例关键点数（数据层 = 每类 1 点，配置不符 ⇒ V3D3009）、遮挡比例、重叠比例、样本数、种子。
//
// 确定性口径（同种子 ⇒ 同字节，跨进程/跨平台可复现）：
//   - 随机数用 splitmix64（纯 uint64 位运算 + 一次整数→double 缩放），不用
//     std::uniform_*（libstdc++/MSVC 分布实现不同会改变字节）；
//   - 所有坐标先量化到 1e-6 网格（整数微像素），落盘 6 位小数（与真源 gen_noise_data.py
//     的 f"{v:.6f}" 口径一致）；解析器按整数微像素回读 ⇒ 往返网格相等（误差 0）。
//
// 「遮挡」语义：真源 §5.3 规定严重遮挡到看不清主茎的草种**整株不标框**，不得留框乱点。
// 故 occlusion_ratio = 该比例的草种实例被整株丢弃（作物实例没有关键点，不受该比例影响）。
// 若某样本所有实例都被丢弃，输出空 instances 的样本（真源 §4.2 允许无目标图）。
//
// 落盘：<dir>/noise.ndjson + <dir>/metadata.json（seed / 参数 / schema 版本 / 类别表 / 样本数）。

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "AI/neural_network/v3/data/dataset.h"
#include "AI/neural_network/v3/data/schema.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::data {

struct NoiseParams {
    std::int64_t num_samples = 8;
    std::int64_t min_instances = 1;
    std::int64_t max_instances = 3;
    // 草种实例被「遮挡到看不清主茎」的比例（0..1）⇒ 整株不标（真源 §5.3）
    double occlusion_ratio = 0.0;
    // 同图相邻框发生重叠的概率（0..1）
    double overlap_ratio = 0.15;
    std::uint64_t seed = 0;
};

struct NoiseDataset {
    std::vector<Sample> samples;
    NoiseParams params;
    KptSchemaConfig schema;
};

// schema 版本（写进 metadata；数据格式变更时递增）
inline constexpr const char* kDataSchemaVersion = "V3D1";

// 生成（确定性）：同 schema/params ⇒ 逐字节相同的 samples
mylib::result<NoiseDataset> generate_noise_samples(const KptSchemaConfig& cfg,
                                                   const NoiseParams& params);

// metadata.json 文本（确定性键序）
std::string noise_metadata_json(const KptSchemaConfig& cfg, const NoiseParams& params,
                                std::size_t sample_count);

// 落盘：dir 不存在则创建（递归）；返回写入的文件路径
struct NoiseWriteSummary {
    std::string ndjson_path;
    std::string metadata_path;
    std::size_t samples = 0;
    std::size_t instances = 0;
    std::size_t ndjson_bytes = 0;
};
mylib::result<NoiseWriteSummary> write_noise_dataset(const std::string& dir,
                                                     const KptSchemaConfig& cfg,
                                                     const NoiseParams& params);

}  // namespace AI::neural_network::v3::data
