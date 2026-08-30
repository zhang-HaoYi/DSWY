// ndjson_dataset.cpp - NDJSON 数据集实现
//
// 用 nlohmann::json 逐行解析 NDJSON；行内约定见头文件说明。
// 解析失败返回 mylib::result，不抛异常（nlohmann 异常在内部捕获转换为 error）。

#include "AI/neural_network/data/ndjson_dataset.h"

#include <fstream>
#include <nlohmann/json.hpp>

namespace AI::neural_network::data {

namespace {

// 把 json 数值数组转换为 vector<float>
bool read_float_array(const nlohmann::json& j, core::aligned_vector<float>& out) {
    if (!j.is_array()) return false;
    out.clear();
    for (const auto& e : j) {
        if (e.is_number()) {
            out.push_back(e.get<float>());
        } else {
            return false;
        }
    }
    return true;
}

} // namespace

mylib::result<Sample> NdjsonDataset::parse_line(const std::string& line) {
    // 跳过空行/注释（'#' ）行
    // （注释行在 load 中过滤；此处为防御）
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(line);
    } catch (const std::exception& e) {
        return mylib::result<Sample>::failure(
            mylib::error_code::parse_error,
            std::string("NdjsonDataset: 行 JSON 解析失败: ") + e.what());
    }

    Sample sample;
    if (j.is_object()) {
        // 显式 {"input": [...], "target": [...]}
        if (!j.contains("input") || !j.contains("target")) {
            return mylib::result<Sample>::failure(
                mylib::error_code::parse_error,
                "NdjsonDataset: 对象行缺少 input/target 键");
        }
        core::aligned_vector<float> x, t;
        if (!read_float_array(j["input"], x) || !read_float_array(j["target"], t)) {
            return mylib::result<Sample>::failure(
                mylib::error_code::parse_error,
                "NdjsonDataset: input/target 须为数值数组");
        }
        sample.input = Tensor({x.size()}, x);
        sample.target = Tensor({t.size()}, t);
    } else if (j.is_array()) {
        // 纯数组：[features..., label]，末元素为 target
        core::aligned_vector<float> flat;
        if (!read_float_array(j, flat) || flat.size() < 2) {
            return mylib::result<Sample>::failure(
                mylib::error_code::parse_error,
                "NdjsonDataset: 纯数组行至少需 2 个元素");
        }
        core::aligned_vector<float> x(flat.begin(), flat.end() - 1);
        core::aligned_vector<float> t(flat.begin() + static_cast<std::ptrdiff_t>(flat.size()) - 1, flat.end());
        sample.input = Tensor({x.size()}, x);
        sample.target = Tensor({t.size()}, t);
    } else {
        return mylib::result<Sample>::failure(
            mylib::error_code::parse_error,
            "NdjsonDataset: 行须为对象或数组");
    }
    return mylib::result<Sample>::success(std::move(sample));
}

NdjsonDataset::NdjsonDataset(const std::string& path) {
    std::ifstream in(path);
    if (!in.is_open()) {
        // 构造失败时清空并记录错误（构造函数无法返回 result，通过 size()==0 表示失败）
        samples_.clear();
        return;
    }
    std::string line;
    while (std::getline(in, line)) {
        if (line.find_first_not_of(" \t\r") == std::string::npos) continue;  // 空行
        auto s = line.substr(line.find_first_not_of(" \t\r"));
        if (s[0] == '#') continue;   // 注释行
        auto sample_res = parse_line(s);
        if (sample_res.ok()) {
            samples_.push_back(std::move(sample_res.value()));
        }
        // 出错行按容错跳过（保持向前兼容）
    }
}

mylib::result<Sample> NdjsonDataset::get(size_t index) const {
    if (index >= samples_.size()) {
        return mylib::result<Sample>::failure(
            mylib::error_code::out_of_range, "NdjsonDataset: 索引越界");
    }
    return mylib::result<Sample>::success(samples_[index]);
}

} // namespace AI::neural_network::data