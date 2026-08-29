// ndjson_dataset.h - NDJSON 数据集（逐行 JSON 加载）
//
// 说明：
// - 用 nlohmann::json 逐行解析 NDJSON 文件
// - 每行约定两种形式：
//   1) {"input": [..], "target": [..]}：显式键
//   2) [features..., label...]（纯数组）：取 input=[0]（除最后元素），target=[1]（最后元素）
// - 构造时一次性解析进内存 vector<Sample>

#pragma once

#include <string>
#include <vector>

#include "mylib/result.hpp"
#include "AI/neural_network/data/dataset.h"

namespace AI::neural_network::data {

// NDJSON 文本数据集
class NdjsonDataset : public Dataset {
public:
    // 构造：解析 path 指向的 NDJSON 文件；解析失败返回错误 result
    explicit NdjsonDataset(const std::string& path);
    ~NdjsonDataset() override = default;

    size_t size() const override { return samples_.size(); }
    mylib::result<Sample> get(size_t index) const override;

    // 解析单行文本为 Sample（供外部直接复用 / 测试）
    static mylib::result<Sample> parse_line(const std::string& line);

private:
    std::vector<Sample> samples_;
};

} // namespace AI::neural_network::data