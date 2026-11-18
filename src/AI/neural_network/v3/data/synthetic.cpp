// synthetic.cpp - V3 T8 数据层：确定性合成噪声数据集（P4）

#include "AI/neural_network/v3/data/synthetic.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>

#include <nlohmann/json.hpp>

namespace AI::neural_network::v3::data {

namespace {

// splitmix64：纯整数位运算 ⇒ 跨平台/跨标准库字节一致（不用 std::uniform_* 分布）
struct Rng {
    std::uint64_t state = 0;

    explicit Rng(std::uint64_t seed) : state(seed) {}

    std::uint64_t next_u64() {
        state += 0x9E3779B97F4A7C15ull;
        std::uint64_t z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    // [0,1)：取高 53 位 ⇒ 2^-53 网格，全由整数运算决定
    double next_unit() {
        return static_cast<double>(next_u64() >> 11) * (1.0 / 9007199254740992.0);
    }
    std::int64_t below(std::int64_t n) {
        return n <= 0 ? 0 : static_cast<std::int64_t>(next_u64() % static_cast<std::uint64_t>(n));
    }
};

// 量化到 1e-6 网格（整数微像素）：落盘 6 位小数 ⇒ 往返解析后网格相等（误差 0）
double quantize(double v) {
    const double clamped = v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
    return static_cast<double>(to_micro(clamped)) / 1e6;
}

double clamp01(double v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }

}  // namespace

mylib::result<NoiseDataset> generate_noise_samples(const KptSchemaConfig& cfg,
                                                   const NoiseParams& params) {
    auto cv = cfg.validate();
    if (!cv.ok()) return mylib::result<NoiseDataset>::failure(cv.error(), cv.message());
    if (params.num_samples < 0 || params.min_instances < 0 ||
        params.max_instances < params.min_instances ||
        params.occlusion_ratio < 0.0 || params.occlusion_ratio > 1.0 ||
        params.overlap_ratio < 0.0 || params.overlap_ratio > 1.0) {
        return mylib::result<NoiseDataset>::failure(
            mylib::error_code::invalid_argument,
            data_error_code(DataError::config_invalid) + " NoiseParams 非法：num_samples=" +
                std::to_string(params.num_samples) + " min=" +
                std::to_string(params.min_instances) + " max=" +
                std::to_string(params.max_instances) + " occlusion=" +
                std::to_string(params.occlusion_ratio) + " overlap=" +
                std::to_string(params.overlap_ratio));
    }

    Rng rng(params.seed);
    NoiseDataset ds;
    ds.params = params;
    ds.schema = cfg;
    ds.samples.reserve(static_cast<std::size_t>(params.num_samples));

    for (std::int64_t i = 0; i < params.num_samples; ++i) {
        Sample s;
        char name[64];
        std::snprintf(name, sizeof(name), "noise_%04lld", static_cast<long long>(i));
        s.image = name;
        // 尺寸按样本序号确定（偶数 1280x720 / 奇数 960x540），便于测试固定尺寸假设
        if (i % 2 == 0) {
            s.width = 1280;
            s.height = 720;
        } else {
            s.width = 960;
            s.height = 540;
        }
        const std::int64_t span = params.max_instances - params.min_instances + 1;
        const std::int64_t n_inst = params.min_instances + rng.below(span);

        for (std::int64_t k = 0; k < n_inst; ++k) {
            const std::int64_t cls = rng.below(cfg.nc);
            // 遮挡：草种实例整株不标（真源 §5.3：留框乱点 = 红线）；作物没有关键点，不受影响
            if (cfg.has_keypoints(cls) && rng.next_unit() < params.occlusion_ratio) continue;

            Instance inst;
            inst.class_id = cls;
            double bw = 0.08 + 0.25 * rng.next_unit();
            double bh = 0.10 + 0.30 * rng.next_unit();
            double cx = 0.0, cy = 0.0;
            const bool overlap = (!s.instances.empty() && rng.next_unit() < params.overlap_ratio);
            if (overlap) {
                // 与上一个框重叠：中心只做小幅偏移，尺寸接近
                const Box& prev = s.instances.back().box;
                bw = std::min(1.0, prev.w * (0.85 + 0.30 * rng.next_unit()));
                bh = std::min(1.0, prev.h * (0.85 + 0.30 * rng.next_unit()));
                cx = prev.cx + (rng.next_unit() - 0.5) * bw * 0.6;
                cy = prev.cy + (rng.next_unit() - 0.5) * bh * 0.6;
            } else {
                cx = bw / 2.0 + rng.next_unit() * (1.0 - bw);
                cy = bh / 2.0 + rng.next_unit() * (1.0 - bh);
            }
            // 夹到框完全落在 [0,1] 内（截断后 w/h 仍 > 0）
            cx = clamp01(cx);
            cy = clamp01(cy);
            bw = std::min(bw, 2.0 * std::min(cx, 1.0 - cx));
            bh = std::min(bh, 2.0 * std::min(cy, 1.0 - cy));
            if (bw <= 1e-4 || bh <= 1e-4) continue;  // 退化目标：整株不标（真源 §5.5）
            inst.box.cx = quantize(cx);
            inst.box.cy = quantize(cy);
            inst.box.w = quantize(bw);
            inst.box.h = quantize(bh);

            inst.kpts.resize(static_cast<std::size_t>(cfg.num_keypoints));
            for (auto& p : inst.kpts) {
                p.x = 0.0;
                p.y = 0.0;
                p.vis = cfg.vis_absent;
            }
            const std::int64_t slot = cfg.slot_of(cls);
            if (slot >= 0) {
                // 本类 slot：主茎基部点在框内小范围抖动（合成噪声无语义，真源 §5.8）
                const double px_norm =
                    inst.box.cx + (rng.next_unit() - 0.5) * inst.box.w * 0.6;
                const double py_norm =
                    inst.box.cy + (rng.next_unit() - 0.5) * inst.box.h * 0.6;
                inst.kpts[static_cast<std::size_t>(slot)] =
                    Point{quantize(px_norm), quantize(py_norm), cfg.vis_present};
            }
            s.instances.push_back(std::move(inst));
        }
        // 自检：生成的数据必须能被自己的校验器接受（往返一致的前提）
        std::vector<DataDiagnostic> diags;
        validate_sample(cfg, s, -1, diags);
        if (!diags.empty()) {
            std::string msg;
            for (const auto& d : diags) {
                if (!msg.empty()) msg += " | ";
                msg += d.to_string();
            }
            return mylib::result<NoiseDataset>::failure(
                mylib::error_code::internal_error,
                "生成器自检失败（生成样本未通过 schema 校验）: " + msg);
        }
        ds.samples.push_back(std::move(s));
    }
    return mylib::result<NoiseDataset>::success(std::move(ds));
}

std::string noise_metadata_json(const KptSchemaConfig& cfg, const NoiseParams& params,
                                std::size_t sample_count) {
    nlohmann::json j;
    j["generator"] = "v3/data/synthetic";
    j["schema_version"] = kDataSchemaVersion;
    j["seed"] = params.seed;
    j["samples"] = sample_count;
    j["params"] = {{"num_samples", params.num_samples},
                   {"min_instances", params.min_instances},
                   {"max_instances", params.max_instances},
                   {"occlusion_ratio", params.occlusion_ratio},
                   {"overlap_ratio", params.overlap_ratio}};
    j["schema"] = {{"nc", cfg.nc},
                   {"kpt_shape", {cfg.num_keypoints, cfg.keypoint_dim}},
                   {"class_names", cfg.class_names},
                   {"class_kpt_slot", cfg.class_slot},
                   {"loss_mask_shape", cfg.loss_mask_shape()},
                   {"kpt_channels", cfg.kpt_channels()}};
    return j.dump(2) + "\n";
}

mylib::result<NoiseWriteSummary> write_noise_dataset(const std::string& dir,
                                                     const KptSchemaConfig& cfg,
                                                     const NoiseParams& params) {
    auto gen = generate_noise_samples(cfg, params);
    if (!gen.ok()) return mylib::result<NoiseWriteSummary>::failure(gen.error(), gen.message());
    const auto& ds = gen.value();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        return mylib::result<NoiseWriteSummary>::failure(
            mylib::error_code::io_error,
            data_error_code(DataError::parse_error) + " 创建目录失败: " + dir + " (" + ec.message() +
                ")");
    }
    NoiseWriteSummary sum;
    sum.ndjson_path = (std::filesystem::path(dir) / "noise.ndjson").string();
    sum.metadata_path = (std::filesystem::path(dir) / "metadata.json").string();
    sum.samples = ds.samples.size();
    for (const auto& s : ds.samples) sum.instances += s.instances.size();
    const std::string text = to_ndjson(ds.samples);
    sum.ndjson_bytes = text.size();
    {
        std::ofstream f(sum.ndjson_path, std::ios::binary | std::ios::trunc);
        if (!f) {
            return mylib::result<NoiseWriteSummary>::failure(
                mylib::error_code::io_error,
                data_error_code(DataError::parse_error) + " 无法写入 " + sum.ndjson_path);
        }
        f << text;
    }
    {
        std::ofstream f(sum.metadata_path, std::ios::binary | std::ios::trunc);
        if (!f) {
            return mylib::result<NoiseWriteSummary>::failure(
                mylib::error_code::io_error,
                data_error_code(DataError::parse_error) + " 无法写入 " + sum.metadata_path);
        }
        f << noise_metadata_json(cfg, params, ds.samples.size());
    }
    return mylib::result<NoiseWriteSummary>::success(sum);
}

}  // namespace AI::neural_network::v3::data
