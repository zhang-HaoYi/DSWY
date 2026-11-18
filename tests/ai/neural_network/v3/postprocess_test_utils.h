// postprocess_test_utils.h - V3 T6 后处理三套用例的公共构造/断言辅助
//
// 只被 tests/ai/neural_network/v3/test_postprocess_{decode,safety,veto}.cpp 使用：
// 合成预测张量、真实 4 类 schema 的 head spec、注册表与处理器链、跑完整七步、
// 记录查找与 veto 断言。放在 tests 下（不进 include/，不参与库构建）。

#pragma once

#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/processors/builtin_processors.h"
#include "AI/neural_network/v3/run/processors/decode.h"
#include "AI/neural_network/v3/run/processors/pipeline.h"
#include "AI/neural_network/v3/run/processors/postprocess_config.h"
#include "AI/neural_network/v3/run/processors/postprocess_types.h"
#include "AI/neural_network/v3/run/processors/processor.h"
#include "AI/neural_network/v3/run/processors/safety_zone.h"
#include "AI/neural_network/v3/run/processors/stream_state.h"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace pp_test {

using namespace AI::neural_network::v3;
namespace pp = AI::neural_network::v3::run::processors;
// 注册表命名空间别名（tests 里用 pp_reg:: 以免把长限定名写满）
namespace pp_reg = AI::neural_network::v3::registry;

// ── 合成预测张量（行布局与 Python RawModelOutput 同构） ─────────────────────
struct PredBuilder {
    std::int64_t nc;
    std::int64_t kpt;
    std::int64_t anchors;
    std::vector<double> v;

    PredBuilder(std::int64_t nc_, std::int64_t kpt_, std::int64_t anchors_)
        : nc(nc_), kpt(kpt_), anchors(anchors_),
          v(static_cast<std::size_t>((4 + nc_ + kpt_) * anchors_), 0.0) {}

    void set(std::int64_t row, std::int64_t a, double x) {
        v[static_cast<std::size_t>(row * anchors + a)] = x;
    }
    void box(std::int64_t a, double cx, double cy, double w, double h) {
        set(0, a, cx);
        set(1, a, cy);
        set(2, a, w);
        set(3, a, h);
    }
    void cls(std::int64_t a, std::int64_t c, double s) { set(4 + c, a, s); }
    void kpt_at(std::int64_t a, std::int64_t ch, double x, double y, double vis) {
        set(4 + nc + ch, a, x);
        set(4 + nc + ch + 1, a, y);
        set(4 + nc + ch + 2, a, vis);
    }
    pp::RawPrediction build(std::int64_t w = 640, std::int64_t h = 640) const {
        pp::RawPrediction r;
        r.nc = nc;
        r.kpt_channels = kpt;
        r.anchors = anchors;
        r.values = v;
        r.letterbox_ratio = 1.0;
        r.letterbox_pad = {0.0, 0.0};
        r.image_hw = {h, w};
        return r;
    }
};

// 只有该类有分数（其余类 0.05，保证类别门通过）
inline void one_hot(PredBuilder& p, std::int64_t a, std::int64_t cls, double score) {
    for (std::int64_t c = 0; c < p.nc; ++c) {
        p.cls(a, c, c == cls ? score : 0.05);
    }
}

// ── 真实 4 类 schema（数据集格式要求.md） ───────────────────────────────────
// 0 asparagus（一级作物，只框无点）/ 1 grass_a / 2 grass_b / 3 grass_c；
// 每个草种独占 1 个 slot ⇒ kpt_channels = 9，class_kpt_offset = [-1, 0, 3, 6]。
inline HeadSpec real_spec() {
    HeadSpec s;
    s.kind = "kpt";
    s.branch_node = "head_kpt";
    s.num_classes = 4;
    s.reg_max = 16;
    s.species = {
        {"asparagus", 0, true},
        {"grass_a", 1, false},
        {"grass_b", 1, false},
        {"grass_c", 1, false},
    };
    s.class_species = {0, 1, 2, 3};
    return s;
}

// nc>=2 多作物：0 asparagus / 1 pepper（两个一级作物）/ 2 grass_a / 3 grass_b / 4 grass_c
inline HeadSpec multi_crop_spec() {
    HeadSpec s;
    s.kind = "kpt";
    s.branch_node = "head_kpt";
    s.num_classes = 5;
    s.reg_max = 16;
    s.species = {
        {"asparagus", 0, true},
        {"pepper", 0, true},
        {"grass_a", 1, false},
        {"grass_b", 1, false},
        {"grass_c", 1, false},
    };
    s.class_species = {0, 1, 2, 3, 4};
    return s;
}

// ── 注册表与处理器链（进程内一次构建） ─────────────────────────────────────
inline pp_reg::Registry& test_registry() {
    static pp_reg::Registry reg;
    static const bool once = []() {
        pp::ensure_builtin_processors(reg);
        return true;
    }();
    (void)once;
    return reg;
}

inline pp::ProcessorChain builtin_chain() {
    auto r = pp::resolve_processor_chain(pp::builtin_processor_chain_spec(),
                                         test_registry());
    if (!r.ok()) std::cout << "[pp-test] chain-fail: " << r.message() << std::endl;
    return r.value();
}

// 无状态链（第 1–5 步 + 第 7 步，故意不含第 6 步时序）：用于「无状态可并行」与
// 「无状态链不需要 store」的正例（有状态门只对有 stateful 处理器的链生效）。
inline const char* kStatelessChainSpec() {
    return "v3.pp.nms,v3.pp.class_gather,v3.pp.box_gate,v3.pp.safety_zone,"
           "v3.pp.allowed_offset,v3.pp.risk_grading";
}

inline pp::ProcessorChain stateless_chain() {
    auto r = pp::resolve_processor_chain(kStatelessChainSpec(), test_registry());
    if (!r.ok()) std::cout << "[pp-test] stateless-chain-fail: " << r.message()
                           << std::endl;
    return r.value();
}

inline pp::FrameMeta meta_of(const char* id = "f0", std::int64_t index = 0,
                             double ts = 0.0) {
    pp::FrameMeta m;
    m.frame_id = id;
    m.frame_index = index;
    m.timestamp = ts;
    m.imgsz = 640;
    return m;
}

// 跑一遍完整七步；失败打印消息并返回 false。
// ★ T6 第二阶段：内置链里有 stateful 处理器（第 6 步），按「有状态处理器必须拿到 store」
//   的契约在此传一个**单帧序列**的 store（未声明 sequence_length ⇒ 单帧模式 ⇒ 与 Python
//   run_postprocess(tracker=None) 的 begin_sequence(1) + single_frame_policy 等价）。
inline bool run_full(const pp::RawPrediction& raw, const HeadSpec& spec,
                     const pp::PostprocessConfig& cfg, pp::FrameDocument& out,
                     const char* tag, const pp::FrameMeta& meta = meta_of()) {
    auto binding = pp::make_head_binding(spec);
    if (!binding.ok()) {
        std::cout << "[" << tag << "] binding-fail: " << binding.message() << std::endl;
        return false;
    }
    pp::PerStreamStateStore store;
    auto doc = pp::run_postprocess(raw, meta, cfg, binding.value(), builtin_chain(),
                                   &store, "test.single_frame");
    if (!doc.ok()) {
        std::cout << "[" << tag << "] run-fail: " << doc.message() << std::endl;
        return false;
    }
    out = std::move(doc).value();
    return true;
}

// 序列模式：调用方持有 store 与 stream 键（多帧/多流/并发用例用）。
// 失败时把失败信息写到 err（便于断言确定性错误码），返回 false。
inline bool run_frame(pp::PerStreamStateStore& store, const std::string& stream_id,
                      const pp::RawPrediction& raw, const HeadSpec& spec,
                      const pp::PostprocessConfig& cfg, pp::FrameDocument& out,
                      const pp::FrameMeta& meta, std::string* err = nullptr) {
    auto binding = pp::make_head_binding(spec);
    if (!binding.ok()) {
        if (err) *err = std::string("binding:") + binding.message();
        return false;
    }
    auto doc = pp::run_postprocess(raw, meta, cfg, binding.value(), builtin_chain(),
                                   &store, stream_id);
    if (!doc.ok()) {
        if (err) *err = doc.message();
        return false;
    }
    out = std::move(doc).value();
    return true;
}

// ── 记录查找与断言辅助 ────────────────────────────────────────────────────
inline const pp::Record* find_record(const pp::FrameDocument& doc,
                                     std::int64_t class_id, int nth = 0) {
    int seen = 0;
    for (const auto& r : doc.records) {
        if (r.class_id != class_id) continue;
        if (seen == nth) return &r;
        ++seen;
    }
    return nullptr;
}

inline const pp::Record* find_by_anchor(const pp::FrameDocument& doc, int anchor) {
    for (const auto& r : doc.records) {
        if (r.raw_index == anchor) return &r;
    }
    return nullptr;
}

inline bool has_veto(const pp::Record& r, pp::VetoReason reason) {
    return std::find(r.veto_reasons.begin(), r.veto_reasons.end(), reason) !=
           r.veto_reasons.end();
}

inline std::string doc_json(const pp::FrameDocument& doc) {
    auto j = pp::frame_document_to_json(doc);
    return j.ok() ? j.value() : std::string();
}

inline std::string record_json(const pp::Record& r) {
    auto j = pp::record_to_json(r);
    return j.ok() ? j.value() : std::string();
}

}  // namespace pp_test
