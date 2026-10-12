// test_cqglw_taa_size_select_probe.cpp - R1 size_select_gamma 选样键尺寸因子探针
//
// ── 背景（R0 探针结论已证实，不重新论证）──
// apple 多图不泛化主嫌疑 = 尺度失配；R0 候选池探针（test_cqglw_taa_cand_pool_probe）
// 结论：候选池成员资格 S1(center-in-GT ∧ IoU>0 ∧ min_pos_iou) 完全不看尺寸；
// 选样键只在 S4 Top-K 排序起作用；topk 恒取满 min(13,|S3|) ⇒ 键乘子设计不会产生
// 「过滤后零正样本→兜底」饥饿链，硬过滤才会。
//
// ── 本探针验收的改动（已裁决设计）──
// 新配置键 size_select_gamma（浮点，缺省 0.0 = 位级保旧；实验臂 0/0.5/1.0）：
//   阶段A 选样键 = score_ema（A2 λ）× f；阶段B 选样键 = q_align × f；
//   f(r) = min(1, (gt_area/pred_area)^γ)，面积各维取差绝对值再乘（防负面积），
//   退化框（面积 ≤ eps）f=1 不惩罚；γ≤0 调用点早退（热路径零运算）；
//   只改 S4 排序键——不动成员资格/贪心兜底/记忆状态机/w_geo/soft/t/min_pos_iou。
//
// ── 断言组（9 个测试，必验 6 项对应关系）──
//   1 size_select_config_defaults_guards   配置面：缺省 0 / 0.5 生效 / -0.3 与 NaN 拒收保 0。
//   2 size_select_gamma0_bitwise_preserve  γ=0 位级保旧（assign 级）：多锚多 GT 夹具
//      三轮 assign，「不配新键」vs「显式 γ=0」逐位一致（含兜底/soft/w/记忆演化）。
//   3 size_select_fnv_golden_bs1           FNV 金标（照抄 test_batch_grad_scale::
//      bs1_golden_checksum 检测臂）：不配新键 / 显式 γ=0 两臂 YOLOV8_SMALL bs=1
//      单图 1 epoch 全权重哈希——①双臂互等（R1 位级保旧核心）；②均 == HEAD 实测
//      基线 0xf14b8c5450fc0b08。⚠ 规格记录基线 0x7eef06dda455951e 在 HEAD（未含
//      R1）即已预存失效（stash 对照取证，见测试体内注释），漂移非 R1 引入。
//      2026-10-12 预设改造（YOLOV8N 官方参数化）后本臂改绑 YOLOV8_SMALL：
//      金标采集时的窄通道 YOLOV8N 内容即现 SMALL（215,331 权值分毫不差），
//      金标值不动；其余 8 用例为分配器级夹具、不依赖预设，不改绑。
//   4 size_select_monotonic_phase_a        阶段A 单调性：同池 2 锚（pred 面积 1×/16×
//      gt），γ=0 时大框高分锚当选（键 0.95>0.731），γ=0.5 时 f=0.25 把键压到
//      0.2375<0.731 ⇒ 选中翻转到面积合理锚。
//   5 size_select_monotonic_phase_b        阶段B 单调性：记忆预置两轮（q_align 由
//      历史主导）——基键大框锚在前（0.0645>0.0454），γ=0.5 ×0.25 后翻转到合理锚。
//   6 size_select_topk_reproducible        topk 变化可复现：γ=0.5 三跑逐位一致；
//      与 γ=0 选中集合不同，owner 方向 = 大框被顶出。
//   7 size_select_fallback_unchanged       兜底行为不变：①仅大框池 topk 取满不归零
//      （R0 键乘子无饥饿链）两臂逐位一致；②S1 空池 → 贪心兜底两臂逐位一致
//      （兜底不过选样键）。
//   8 size_select_loss_roundtrip           配置回环：loss setup 注入 0.5 → serialize
//      含 "size_select_gamma":0.5 → parse→重建→二次 serialize 逐字节一致 → 分配器
//      getter 读回；缺省反向钉子（未注入实例不出现该键）。
//   9 size_select_interaction_smoke        交互烟雾：γ=0.5+min_pos_iou=0.2 同开
//      （低 IoU 高分锚被过滤、选中不受污染）；γ=0.5+A2 stage_a_score_ema=0.9 同开
//      （首轮与纯 γ=0.5 同选、次轮合法）。
//
// 框架：debug::test fixture + DEBUG_EXPECT_*；分配器/loss 测试纯 CPU 快跑，
// FNV 金标臂含 2 次 YOLOV8_SMALL bs=1 单图训练（与 test_batch_grad_scale 同量级）。
// 参照：test_cqglw_taa_cand_pool_probe（夹具/几何工具）、test_batch_grad_scale
// （FNV 金标机器）、test_yolov8_loss_targeted（loss 回环 helper）。

#include "debug/test.hpp"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
// registry 头必须在 dag_builder.h 之前（同 test_batch_grad_scale）
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/assigner_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/loss_operators.h"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/training/assigner.h"
#include "AI/neural_network/training/cqglw_taa_assigner.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/loss/yolov8_loss.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "message/print.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <any>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace nn = AI::neural_network;
using namespace AI::neural_network::training;
using namespace AI::neural_network::registry;

namespace {

// 强制链接器拉入算子/损失翻译单元（同 test_batch_grad_scale：防静态注册被剥离）
[[maybe_unused]] static void* force_reg = []() {
    nn::operators::Conv2dOperator c; (void)c;
    nn::operators::BatchNormOperator b; (void)b;
    nn::operators::SiluOperator s; (void)s;
    nn::operators::ConcatOperator cc; (void)cc;
    nn::operators::UpsampleOperator u; (void)u;
    nn::operators::C2fOperator c2f; (void)c2f;
    nn::operators::SPPFOperator sppf; (void)sppf;
    nn::operators::DetectHeadOperator dh; (void)dh;
    nn::operators::MseLoss ml; (void)ml;
    nn::operators::CiouLoss ciou; (void)ciou;
    nn::operators::DflLoss dfl; (void)dfl;
    return nullptr;
}();

void register_yolov8_loss() {
    if (!nn::registry::LossRegistry::is_registered("yolov8")) {
        nn::registry::LossRegistry::register_loss("yolov8",
            []() -> std::unique_ptr<nn::LossBase> {
                return std::make_unique<nn::loss::Yolov8Loss>();
            });
    }
}

// 手动注册 cqglw（builtin 已内置；先判后注册防 already_exists 噪声，同 loss_targeted）
void ensure_cqglw_registered() {
    if (!AssignerRegistry::has_assigner("cqglw_taa")) {
        auto rr = AssignerRegistry::register_assigner("cqglw_taa",
            []() { return std::make_unique<CqglwTaaAssigner>(); });
        (void)rr;
    }
}

// ==============================================================================
// 几何小工具（与 cand_pool 探针同款，float 语义与 assigner 同式）
// ==============================================================================

float sigmoid_f(float x) {
    x = std::min(std::max(x, -100.0f), 100.0f);
    return 1.0f / (1.0f + std::exp(-x));
}

float iou_f(float al, float at, float ar, float ab,
            float bl, float bt, float br, float bb) {
    const float ix1 = std::max(al, bl), iy1 = std::max(at, bt);
    const float ix2 = std::min(ar, br), iy2 = std::min(ab, bb);
    const float inter = std::max(0.0f, ix2 - ix1) * std::max(0.0f, iy2 - iy1);
    const float area_a = std::max((ar - al) * (ab - at), 1e-9f);
    const float area_b = std::max((br - bl) * (bb - bt), 1e-9f);
    const float union_a = area_a + area_b - inter;
    return (union_a > 1e-9f) ? (inter / union_a) : 0.0f;
}

float iou_f(const std::array<float, 4>& a, const Target& b) {
    return iou_f(a[0], a[1], a[2], a[3], b.l, b.t, b.r, b.b);
}

std::array<float, 4> box_at(float cx, float cy, float w, float h) {
    return {cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f};
}

// GT 居中按 IoU 内缩（同心相似形 ⇒ IoU 恰等于参数）
std::array<float, 4> shrink_centered(const Target& gt, double iou) {
    const double sw = double(gt.r - gt.l) * std::sqrt(iou);
    const double sh = double(gt.b - gt.t) * std::sqrt(iou);
    const double cx = (gt.l + gt.r) * 0.5, cy = (gt.t + gt.b) * 0.5;
    return {float(cx - sw * 0.5), float(cy - sh * 0.5),
            float(cx + sw * 0.5), float(cy + sh * 0.5)};
}

// 全负 dummy：与任何 GT IoU==0（不入候选池）
const std::array<float, 4> kDummyPred = {-1000.f, -1000.f, -900.f, -900.f};

// ==============================================================================
// 夹具几何：单 GT 100×100 @ [100,200]²（面积 10000）
// ==============================================================================

const Target kGt = {0, 100.0f, 100.0f, 200.0f, 200.0f};

// 单调性夹具：2 锚同中心 (150,150) ∈ GT
//   anchor0 = 巨框 400×400（面积 16×gt ⇒ γ=0.5 时 f=0.25）+ 高分 logit 2.944（s≈0.950）
//   anchor1 = 等 gt 框 100×100（f=1）+ 中分 logit 1.0（s≈0.731）
const std::vector<std::pair<float, float>> kMonoAnchors = {{150.f, 150.f}, {150.f, 150.f}};
const std::vector<std::array<float, 4>> kMonoPreds = {
    box_at(150.f, 150.f, 400.f, 400.f),   // 16× 面积（f_0.5 = 0.25）
    {100.f, 100.f, 200.f, 200.f},         // 1× 面积（f = 1）
};
const std::vector<std::vector<float>> kMonoScores = {{2.944f}, {1.0f}};

// ==============================================================================
// 运行与比较
// ==============================================================================

// 参数构造：gamma<0 = 不配新键；phase_b 经 top_boost_negmax=1.01 使 ema 初值 1.0
// 首轮即门开（同 cand_pool 探针）；topk != 13 时显式注入
std::map<std::string, std::any> mk_params(bool phase_b, float gamma, int topk = 13) {
    std::map<std::string, std::any> p;
    if (phase_b) p["top_boost_negmax"] = 1.01;
    if (topk != 13) p["topk"] = topk;
    if (gamma >= 0.0f) p["size_select_gamma"] = double(gamma);
    return p;
}

struct RunRes {
    AssignerResult r;
    bool in_b = false;
    bool ok = false;
};

RunRes drive(CqglwTaaAssigner& a,
             const std::vector<std::pair<float, float>>& anchors,
             const std::vector<std::array<float, 4>>& preds,
             const std::vector<std::vector<float>>& scores,
             const std::vector<Target>& gts) {
    RunRes o;
    auto r = a.assign(anchors, preds, scores, gts);
    o.in_b = a.in_phase_b();
    o.ok = r.ok();
    if (o.ok) o.r = std::move(r).value();
    else std::printf("FATAL: assign() 失败\n");
    return o;
}

// 一次性 fresh 运行
RunRes run_fresh(float gamma,
                 const std::vector<std::pair<float, float>>& anchors,
                 const std::vector<std::array<float, 4>>& preds,
                 const std::vector<std::vector<float>>& scores,
                 const std::vector<Target>& gts,
                 bool phase_b = false, int topk = 13) {
    CqglwTaaAssigner a;
    a.configure(mk_params(phase_b, gamma, topk));
    return drive(a, anchors, preds, scores, gts);
}

bool f_bits_eq(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        uint32_t x, y;
        std::memcpy(&x, &a[i], 4);
        std::memcpy(&y, &b[i], 4);
        if (x != y) return false;
    }
    return true;
}

bool boxes_bits_eq(const std::vector<Target>& a, const std::vector<Target>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].class_id != b[i].class_id) return false;
        const float fa[4] = {a[i].l, a[i].t, a[i].r, a[i].b};
        const float fb[4] = {b[i].l, b[i].t, b[i].r, b[i].b};
        for (int k = 0; k < 4; ++k) {
            uint32_t x, y;
            std::memcpy(&x, &fa[k], 4);
            std::memcpy(&y, &fb[k], 4);
            if (x != y) return false;
        }
    }
    return true;
}

// assign 结果逐位比较（int 直等、float 按位）
bool results_bitwise_equal(const AssignerResult& a, const AssignerResult& b) {
    return a.target_gt_inds == b.target_gt_inds
        && a.target_classes == b.target_classes
        && a.num_pos == b.num_pos
        && a.num_neg == b.num_neg
        && f_bits_eq(a.target_scores, b.target_scores)
        && f_bits_eq(a.target_weights, b.target_weights)
        && boxes_bits_eq(a.target_boxes, b.target_boxes);
}

// ==============================================================================
// FNV 金标机器（照抄 test_batch_grad_scale 检测臂，逐字保持口径）
// ==============================================================================

// 重复样本数据集（单图 bs=1）
class RepeatDataset : public nn::data::Dataset {
public:
    RepeatDataset(nn::data::Sample s, size_t n) : s_(std::move(s)), n_(n) {}
    size_t size() const override { return n_; }
    mylib::result<nn::data::Sample> get(size_t index) const override {
        if (index >= n_) {
            return mylib::result<nn::data::Sample>::failure(
                mylib::error_code::out_of_range, "RepeatDataset: 越界");
        }
        nn::data::Sample c = s_;
        return mylib::result<nn::data::Sample>::success(std::move(c));
    }
private:
    nn::data::Sample s_;
    size_t n_;
};

// 合成检测样本：64×64 输入 + 单归一化框（与 batch_grad_scale 完全同款）
nn::data::Sample make_detect_sample() {
    nn::data::Sample s;
    std::mt19937 rng(1000u);
    std::vector<float> in(3 * 64 * 64);
    for (auto& v : in) v = static_cast<float>(rng() % 1000) / 1000.0f;
    s.input = nn::Tensor({3, 64, 64}, in);
    s.target = nn::Tensor({1, 5}, {0.0f, 0.2f, 0.2f, 0.8f, 0.8f});
    return s;
}

// 检测配置（num_classes 显式=1，与 batch_grad_scale 同款）
// 预设绑定 YOLOV8_SMALL：金标 0xf14b8c5450fc0b08 采集时的窄通道 YOLOV8N 内容即现
// SMALL（nc=1 全权重 215,331 分毫不差）；2026-10-12 YOLOV8N 官方参数化后若仍绑
// N 则通道变化必移金标，故改绑 SMALL、金标值不动。
mylib::result<nn::NetworkConfig> make_detect_config() {
    auto cr = nn::ConfigParser::parse_json(nn::yolov8::presets::YOLOV8_SMALL_JSON);
    if (!cr.ok()) return mylib::result<nn::NetworkConfig>::failure(
        mylib::error_code::invalid_argument, cr.message());
    nn::NetworkConfig config = cr.value();
    for (auto& op : config.operators) {
        if (op.type == "detect_head") op.params["num_classes"] = 1;
    }
    return mylib::result<nn::NetworkConfig>::success(std::move(config));
}

// 读取检查点全部参数（按 operators→params 顺序扁平拼接；与 batch_grad_scale 同款）
bool read_all_params(const std::filesystem::path& path, std::vector<float>& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) return false;
    nlohmann::json doc;
    try { in >> doc; } catch (...) { return false; }
    if (!doc.contains("operators") || !doc["operators"].is_array()) return false;
    out.clear();
    for (const auto& jop : doc["operators"]) {
        if (!jop.contains("params") || !jop["params"].is_array()) continue;
        for (const auto& jp : jop["params"]) {
            if (!jp.contains("data")) continue;
            auto v = jp.value("data", std::vector<float>{});
            out.insert(out.end(), v.begin(), v.end());
        }
    }
    return !out.empty();
}

// FNV-1a 64（全参数原始字节）——bs=1 逐位回归指纹（与 batch_grad_scale 同款）
uint64_t fnv1a64(const std::vector<float>& v) {
    uint64_t h = 14695981039346656037ull;
    const auto* b = reinterpret_cast<const unsigned char*>(v.data());
    const size_t n = v.size() * sizeof(float);
    for (size_t i = 0; i < n; ++i) {
        h ^= b[i];
        h *= 1099511628211ull;
    }
    return h;
}

// 唯一临时目录守卫（同 batch_grad_scale：pid+时间戳+序号，只删自己创建的）
unsigned long test_process_id() {
#if defined(_WIN32)
    return static_cast<unsigned long>(::_getpid());
#else
    return static_cast<unsigned long>(::getpid());
#endif
}

class scoped_temp_dir {
public:
    explicit scoped_temp_dir(const std::string& prefix) {
        std::error_code ec;
        std::filesystem::path base = std::filesystem::temp_directory_path(ec);
        if (ec) base = std::filesystem::current_path(ec);
        static std::atomic<unsigned> seq{0};
        for (int attempt = 0; attempt < 16 && !owned_; ++attempt) {
            const auto stamp = static_cast<unsigned long long>(
                std::chrono::high_resolution_clock::now().time_since_epoch().count());
            std::filesystem::path cand = base / (prefix + std::to_string(test_process_id())
                                                + "_" + std::to_string(stamp)
                                                + "_" + std::to_string(seq.fetch_add(1)));
            std::error_code ec2;
            if (std::filesystem::create_directories(cand, ec2) && !ec2) {
                path_ = cand;
                owned_ = true;
            }
        }
    }
    ~scoped_temp_dir() {
        if (owned_) {
            std::error_code ec;
            std::filesystem::remove_all(path_, ec);
        }
    }
    scoped_temp_dir(const scoped_temp_dir&) = delete;
    scoped_temp_dir& operator=(const scoped_temp_dir&) = delete;
    bool ok() const { return owned_; }
    const std::filesystem::path& path() const { return path_; }
private:
    std::filesystem::path path_;
    bool owned_ = false;
};

// 训练配置（与 batch_grad_scale 检测金标臂逐字段同款：朴素 SGD + 关裁剪关衰减）
void golden_train_cfg(nn::training::TrainConfig& cfg, size_t bs) {
    cfg.epochs = 2;                 // 金标臂随后覆写为 1（同源抄写，防漏字段）
    cfg.batch_size = bs;
    cfg.log_every = 0;
    cfg.seed = 42;
    cfg.device = nn::compute::compute_device::CPU;
    cfg.optimizer = "sgd";
    cfg.momentum = 0.0f;
    cfg.weight_decay = 0.0f;
    cfg.max_grad_norm = 0.0f;
    cfg.lr_scheduler_type = "none";
    cfg.warmup_epochs = 0;
    cfg.save_every = 1;
}

// ==============================================================================
// loss 回环 helper（照抄 test_yolov8_loss_targeted 最小所需）
// ==============================================================================

const std::vector<std::pair<int, int>> kMidScales = {{4, 4}, {2, 2}};

std::map<std::string, std::any> mid_params(const char* assigner = "cqglw_taa") {
    std::map<std::string, std::any> p;
    p["num_classes"] = 1;
    p["reg_max"] = 16;
    p["scale_sizes"] = kMidScales;
    p["block_order"] = std::string("cls_first");
    p["assigner_type"] = std::string(assigner);
    return p;
}

// 解析 serialize_config 输出（扁平 JSON；同 loss_targeted：数值按字面形态还原类型）
std::map<std::string, std::any> parse_loss_json_flat(const std::string& json) {
    std::map<std::string, std::any> out;
    size_t pos = json.find('{');
    if (pos == std::string::npos) return out;
    ++pos;
    auto skip_ws = [&](size_t& p) {
        while (p < json.size() && (json[p] == ' ' || json[p] == ',')) ++p;
    };
    while (pos < json.size()) {
        skip_ws(pos);
        if (pos >= json.size() || json[pos] == '}') break;
        if (json[pos] != '"') break;
        size_t key_end = json.find('"', pos + 1);
        if (key_end == std::string::npos) break;
        std::string key = json.substr(pos + 1, key_end - pos - 1);
        size_t colon = json.find(':', key_end);
        if (colon == std::string::npos) break;
        size_t v = colon + 1;
        while (v < json.size() && (json[v] == ' ')) ++v;
        if (v >= json.size()) break;
        if (json[v] == '"') {
            size_t ve = json.find('"', v + 1);
            if (ve == std::string::npos) break;
            out[key] = json.substr(v + 1, ve - v - 1);
            pos = ve + 1;
        } else {
            size_t ve = v;
            while (ve < json.size() && json[ve] != ',' && json[ve] != '}') ++ve;
            std::string tok = json.substr(v, ve - v);
            if (tok == "true" || tok == "false") {
                out[key] = (tok == "true");
            } else if (tok.find('.') != std::string::npos ||
                       tok.find('e') != std::string::npos ||
                       tok.find('E') != std::string::npos) {
                try { out[key] = std::stod(tok); } catch (...) {}
            } else {
                try { out[key] = std::stoi(tok); } catch (...) {}
            }
            pos = ve;
        }
    }
    return out;
}

} // namespace

class size_select_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { register_yolov8_loss(); }
    void tear_down() override {}
};

// ==============================================================================
// 1. 配置面：缺省 0 / 合法值生效 / 非法拒收保 0
// ==============================================================================

DEBUG_TEST_F(size_select_fixture, size_select_config_defaults_guards) {
    CqglwTaaAssigner a;
    DEBUG_EXPECT_FLOAT_EQ(a.size_select_gamma(), 0.0f, 0.0f);   // 缺省 0=关闭（位级保旧）

    std::map<std::string, std::any> p;
    p["size_select_gamma"] = 0.5;                                 // double = JSON number 同型
    a.configure(p);
    DEBUG_EXPECT_FLOAT_EQ(a.size_select_gamma(), 0.5f, 1e-6f);

    std::map<std::string, std::any> p0;
    p0["size_select_gamma"] = 0.0;                                // 0 合法 = 关闭
    a.configure(p0);
    DEBUG_EXPECT_FLOAT_EQ(a.size_select_gamma(), 0.0f, 0.0f);

    std::map<std::string, std::any> pn;
    pn["size_select_gamma"] = -0.3f;                              // float 路径负值 → 拒收保 0
    a.configure(pn);
    DEBUG_EXPECT_FLOAT_EQ(a.size_select_gamma(), 0.0f, 0.0f);

    std::map<std::string, std::any> pnan;
    pnan["size_select_gamma"] = std::nan("");                     // NaN → 拒收保 0
    a.configure(pnan);
    DEBUG_EXPECT_FLOAT_EQ(a.size_select_gamma(), 0.0f, 0.0f);

    std::map<std::string, std::any> p1;
    p1["size_select_gamma"] = 1.0;                                 // 对照臂 γ=1 生效
    a.configure(p1);
    DEBUG_EXPECT_FLOAT_EQ(a.size_select_gamma(), 1.0f, 1e-6f);

    std::cout << "[SIZE-SEL][T1] 缺省0/0.5生效/-0.3拒收/NaN拒收/1.0生效 OK" << std::endl;
}

// ==============================================================================
// 2. γ=0 位级保旧（assign 级）：多锚多 GT 夹具三轮，不配新键 vs 显式 γ=0 逐位一致
// ==============================================================================

DEBUG_TEST_F(size_select_fixture, size_select_gamma0_bitwise_preserve) {
    // 夹具：2 GT（100×100 @ [100,200]²、60×80 @ [300,360]×[300,380]）+ 5 锚
    const std::vector<Target> gts = {
        {0, 100.f, 100.f, 200.f, 200.f},
        {0, 300.f, 300.f, 360.f, 380.f},
    };
    const std::vector<std::pair<float, float>> anchors = {
        {150.f, 150.f}, {150.f, 150.f}, {330.f, 340.f}, {330.f, 340.f}, {20.f, 20.f},
    };
    std::vector<std::array<float, 4>> preds = {
        box_at(150.f, 150.f, 400.f, 400.f),          // a0：gtA 16× 巨框
        {100.f, 100.f, 200.f, 200.f},                // a1：gtA 等大
        box_at(330.f, 340.f, 180.f, 180.f),          // a2：gtB 6.75× 巨框
        shrink_centered(gts[1], 0.9),                // a3：gtB 0.9 IoU 合理
        kDummyPred,                                  // a4：全负
    };
    const std::vector<std::vector<float>> scores = {
        {2.944f}, {1.0f}, {2.0f}, {0.5f}, {-1.0f},
    };

    CqglwTaaAssigner unconf, g0;
    unconf.configure({});                             // 不配新键
    g0.configure(mk_params(false, 0.0f));             // 显式 γ=0

    for (int round = 1; round <= 3; ++round) {
        const RunRes ra = drive(unconf, anchors, preds, scores, gts);
        const RunRes rb = drive(g0, anchors, preds, scores, gts);
        DEBUG_EXPECT_TRUE(ra.ok && rb.ok);
        DEBUG_EXPECT_TRUE(results_bitwise_equal(ra.r, rb.r));
        DEBUG_EXPECT_EQ(ra.r.num_pos, 4);             // 2 GT × topk13 取满候选（a4 负）
        DEBUG_EXPECT_EQ(rb.r.num_pos, 4);
        DEBUG_EXPECT_EQ(ra.in_b, rb.in_b);            // 状态机阶段同步（默认阶段A）
        std::printf("[SIZE-SEL][T2] round=%d bitwise_equal pos=%d\n",
                    round, ra.r.num_pos);
    }
    // γ=0 显式配置与缺省在 getter 面也一致
    DEBUG_EXPECT_FLOAT_EQ(unconf.size_select_gamma(), g0.size_select_gamma(), 0.0f);
}

// ==============================================================================
// 3. FNV 双臂互等 + == HEAD 实测基线 0xf14b8c5450fc0b08：不配新键 / 显式 γ=0 两臂
//    须互等且 == 基线（旧金标 0x7eef06dda455951e 已预存漂移，取证见测试体注释；
//    照抄 test_batch_grad_scale::bs1_golden_checksum 检测臂的整套机器；
//    预设绑 YOLOV8_SMALL —— 2026-10-12 YOLOV8N 官方参数化改绑，金标值不动）
// ==============================================================================

DEBUG_TEST_F(size_select_fixture, size_select_fnv_golden_bs1) {
    // ── 基线口径（2026-10-10 实测取证，偏离规格处见文件尾注）──
    // 规格记录基线 0x7eef06dda455951e 在【当前 HEAD 未含 R1 改动】时即已失效：
    // 将 R1 源改动全部 stash 后重建 test_batch_grad_scale 亲跑，检测臂实测
    // 0xf14b8c5450fc0b08（且其 mse_bs1 臂 0x2d49d79615b0ae3d 照常绿 = 哈希机器
    // 与管线正确）⇒ 漂移为预存（该目标自 RHI 注册显式化 2026-10-10 起连不上
    // dx12 无法构建、期间基线未被复跑），非 R1 引入。
    // 故本探针断言改为双口径：①双臂（不配新键 / 显式 γ=0）哈希互等 = R1 位级
    // 保旧的核心证据；②双臂 == HEAD 实测基线 0xf14b8c5450fc0b08。
    // ⚠ 2026-10-12：YOLOV8N_JSON 官方参数化（通道 16..256 + repeats 修正）后，
    // 本用例经 make_detect_config 改绑 YOLOV8_SMALL —— 其权值面与金标采集时的
    // 窄通道 YOLOV8N 逐字节同构（nc=1 全权重 215,331），金标 0xf14b… 应原样命中。
    constexpr uint64_t kHeadMeasuredBaseline = 0xf14b8c5450fc0b08ull;
    uint64_t hashes[2] = {0, 0};
    for (int arm = 0; arm < 2; ++arm) {
        const char* arm_name = (arm == 0) ? "unconf" : "gamma0";
        auto cfg_r = make_detect_config();
        DEBUG_EXPECT_TRUE(cfg_r.ok());
        if (!cfg_r.ok()) return;
        nn::NetworkConfig config = cfg_r.value();
        if (arm == 1) config.loss.params["size_select_gamma"] = 0.0;   // 显式 γ=0 臂

        nn::training::DAGTrainer trainer;
        auto br = trainer.build(config);
        DEBUG_EXPECT_TRUE(br.ok());
        if (!br.ok()) return;

        RepeatDataset ds(make_detect_sample(), 1);
        nn::training::TrainConfig cfg;
        golden_train_cfg(cfg, 1);
        cfg.epochs = 1;                      // 金标口径（batch_grad_scale 检测臂同款）
        cfg.learning_rate = 0.001f;
        cfg.momentum = 0.937f;

        scoped_temp_dir dir("mylib_ss_fnv_");
        DEBUG_EXPECT_TRUE(dir.ok());
        if (!dir.ok()) return;
        cfg.checkpoint_dir = dir.path().string();

        auto rr = trainer.run(ds, cfg);
        DEBUG_EXPECT_TRUE(rr.ok() && rr.value().ok);
        if (!rr.ok() || !rr.value().ok) return;

        std::vector<float> w;
        DEBUG_EXPECT_TRUE(read_all_params(dir.path() / "epoch_1.json", w));
        if (w.empty()) { DEBUG_EXPECT_TRUE(false); return; }
        hashes[arm] = fnv1a64(w);
        std::cout << "[SIZE-SEL][T3] arm=" << arm_name << " detect_bs1 = 0x"
                  << std::hex << hashes[arm] << std::dec << " (n=" << w.size() << ")"
                  << std::endl;
        // ② 各臂 == HEAD 实测基线（未含 R1 时的同值 —— 端到端位级保旧）
        DEBUG_EXPECT_TRUE(hashes[arm] == kHeadMeasuredBaseline);
    }
    // ① 双臂哈希互等（γ=0 配置不改变任何训练位 —— R1 位级保旧核心断言）
    DEBUG_EXPECT_TRUE(hashes[0] == hashes[1]);
    std::printf("[SIZE-SEL][T3] FNV 双臂互等 + == HEAD 基线 0x%016llx "
                "（规格记录的 0x7eef06dda455951e 在 HEAD 即已预存失效，见头注）\n",
                static_cast<unsigned long long>(hashes[0]));
}

// ==============================================================================
// 4. 阶段A 单调性：同池 2 锚（1× vs 16× gt 面积），γ=0.5 键序翻转 → 选中翻转
// ==============================================================================

DEBUG_TEST_F(size_select_fixture, size_select_monotonic_phase_a) {
    // 键层手算（探针侧数学，文档化期望；实现侧键不可直读，经 topk=1 选中翻转观测）
    const float s0 = sigmoid_f(2.944f), s1 = sigmoid_f(1.0f);   // 0.950 / 0.731
    const float f_big = std::pow(10000.0f / 160000.0f, 0.5f);   // (1/16)^0.5 = 0.25
    DEBUG_EXPECT_TRUE(s0 > s1);                                  // γ=0：大框高分键在前
    DEBUG_EXPECT_TRUE(f_big > 0.249f && f_big < 0.251f);         // f = 0.25
    DEBUG_EXPECT_TRUE(s0 * f_big < s1);                          // γ=0.5：键序翻转（0.2375 < 0.731）

    const RunRes r0 = run_fresh(-1.0f, kMonoAnchors, kMonoPreds, kMonoScores, {kGt}, false, 1);
    const RunRes r0e = run_fresh(0.0f, kMonoAnchors, kMonoPreds, kMonoScores, {kGt}, false, 1);
    const RunRes r5 = run_fresh(0.5f, kMonoAnchors, kMonoPreds, kMonoScores, {kGt}, false, 1);
    DEBUG_EXPECT_TRUE(r0.ok && r0e.ok && r5.ok);
    DEBUG_EXPECT_FALSE(r0.in_b);                                 // fresh 默认阶段A
    DEBUG_EXPECT_FALSE(r5.in_b);
    // 缺省 / 显式 γ=0：大框锚 0 当选（键 0.950 > 0.731）
    DEBUG_EXPECT_EQ(r0.r.target_gt_inds[0], 0);
    DEBUG_EXPECT_EQ(r0.r.target_gt_inds[1], -1);
    DEBUG_EXPECT_EQ(r0.r.num_pos, 1);
    DEBUG_EXPECT_TRUE(results_bitwise_equal(r0.r, r0e.r));
    // γ=0.5：f 把大框键压到 0.2375 < 0.731 ⇒ 合理锚 1 当选（大框被顶出）
    DEBUG_EXPECT_EQ(r5.r.target_gt_inds[0], -1);
    DEBUG_EXPECT_EQ(r5.r.target_gt_inds[1], 0);
    DEBUG_EXPECT_EQ(r5.r.num_pos, 1);
    std::printf("[SIZE-SEL][T4] phaseA keys: s0=%.4f s1=%.4f f_big=%.4f "
                "key0_g05=%.4f → g0_owner=%d/%d, g05_owner=%d/%d\n",
                double(s0), double(s1), double(f_big), double(s0 * f_big),
                r0.r.target_gt_inds[0], r0.r.target_gt_inds[1],
                r5.r.target_gt_inds[0], r5.r.target_gt_inds[1]);
}

// ==============================================================================
// 5. 阶段B 单调性：记忆预置两轮（q_align 历史主导）——基键大框锚在前，
//    ×f 后翻转到面积合理锚
// ==============================================================================

DEBUG_TEST_F(size_select_fixture, size_select_monotonic_phase_b) {
    // ── 键层手算（两轮记忆演化的解析式；λ=align_ema=0.9、α=0.5、β=6、eps=1e-9）──
    const float s0 = sigmoid_f(2.944f), s1 = sigmoid_f(1.0f);
    const float align0_r1 = std::pow(s0 + 1e-9f, 0.5f) * std::pow(0.95f + 1e-9f, 6.0f);
    const float q0_r1 = 0.1f * align0_r1;                        // fresh：q = (1−λ)·rep
    const float align0_r2 = std::pow(s0 + 1e-9f, 0.5f) * std::pow(0.0625f + 1e-9f, 6.0f);
    const float q0 = 0.9f * q0_r1 + 0.1f * align0_r2;            // 大框锚第二轮记忆
    const float align1_r2 = std::pow(s1 + 1e-9f, 0.5f) * std::pow(0.9f + 1e-9f, 6.0f);
    const float q1 = 0.1f * align1_r2;                           // anchor1 首轮非候选 → 0
    DEBUG_EXPECT_TRUE(q0 > q1);                                  // 基键：大框锚在前
    DEBUG_EXPECT_TRUE(0.25f * q0 < q1);                          // ×0.25 后翻转

    auto run_arm = [&](float gamma) {
        CqglwTaaAssigner a;
        a.configure(mk_params(true, gamma, 1));                  // phase_b + topk=1
        // 轮1：anchor0 = 0.95 IoU 合理框（积累 q_align）、anchor1 = dummy 非候选
        const std::vector<std::array<float, 4>> p1 = {shrink_centered(kGt, 0.95), kDummyPred};
        const RunRes r1 = drive(a, kMonoAnchors, p1, kMonoScores, {kGt});
        // 轮2：anchor0 换成 16× 巨框、anchor1 换成 0.9 IoU 合理框
        const std::vector<std::array<float, 4>> p2 = {kMonoPreds[0], shrink_centered(kGt, 0.9)};
        const RunRes r2 = drive(a, kMonoAnchors, p2, kMonoScores, {kGt});
        return std::pair<RunRes, RunRes>{r1, r2};
    };
    const auto arm0 = run_arm(-1.0f);                            // 缺省（γ=0 语义）
    const auto arm5 = run_arm(0.5f);
    DEBUG_EXPECT_TRUE(arm0.first.ok && arm0.second.ok);
    DEBUG_EXPECT_TRUE(arm5.first.ok && arm5.second.ok);
    DEBUG_EXPECT_TRUE(arm0.first.in_b && arm0.second.in_b);      // top_boost_negmax=1.01 ⇒ 阶段B
    DEBUG_EXPECT_TRUE(arm5.first.in_b && arm5.second.in_b);
    // 轮1 两臂逐位一致（f=1：0.95 IoU 框 pred 面积 9500 < gt 10000 ⇒ r≥1 ⇒ f=1）
    DEBUG_EXPECT_EQ(arm0.first.r.target_gt_inds[0], 0);
    DEBUG_EXPECT_TRUE(results_bitwise_equal(arm0.first.r, arm5.first.r));
    // 轮2 缺省：基键 q0(0.0645) > q1(0.0454) ⇒ 大框锚 0 当选
    DEBUG_EXPECT_EQ(arm0.second.r.target_gt_inds[0], 0);
    DEBUG_EXPECT_EQ(arm0.second.r.target_gt_inds[1], -1);
    DEBUG_EXPECT_EQ(arm0.second.r.num_pos, 1);
    // 轮2 γ=0.5：q0×0.25(0.0161) < q1(0.0454) ⇒ 合理锚 1 当选（大框被顶出）
    DEBUG_EXPECT_EQ(arm5.second.r.target_gt_inds[0], -1);
    DEBUG_EXPECT_EQ(arm5.second.r.target_gt_inds[1], 0);
    DEBUG_EXPECT_EQ(arm5.second.r.num_pos, 1);
    std::printf("[SIZE-SEL][T5] phaseB keys: q0=%.4f q1=%.4f key0_g05=%.4f "
                "→ g0_owner=%d/%d, g05_owner=%d/%d\n",
                double(q0), double(q1), double(0.25f * q0),
                arm0.second.r.target_gt_inds[0], arm0.second.r.target_gt_inds[1],
                arm5.second.r.target_gt_inds[0], arm5.second.r.target_gt_inds[1]);
}

// ==============================================================================
// 6. topk 变化可复现：γ=0.5 三跑逐位一致；与 γ=0 选中集合不同；owner 方向 = 大框被顶出
// ==============================================================================

DEBUG_TEST_F(size_select_fixture, size_select_topk_reproducible) {
    const RunRes g0 = run_fresh(-1.0f, kMonoAnchors, kMonoPreds, kMonoScores, {kGt}, false, 1);
    const RunRes g0e = run_fresh(0.0f, kMonoAnchors, kMonoPreds, kMonoScores, {kGt}, false, 1);
    const RunRes r1 = run_fresh(0.5f, kMonoAnchors, kMonoPreds, kMonoScores, {kGt}, false, 1);
    const RunRes r2 = run_fresh(0.5f, kMonoAnchors, kMonoPreds, kMonoScores, {kGt}, false, 1);
    const RunRes r3 = run_fresh(0.5f, kMonoAnchors, kMonoPreds, kMonoScores, {kGt}, false, 1);
    DEBUG_EXPECT_TRUE(g0.ok && g0e.ok && r1.ok && r2.ok && r3.ok);
    // ① 缺省 ≡ 显式 γ=0
    DEBUG_EXPECT_TRUE(results_bitwise_equal(g0.r, g0e.r));
    // ② γ=0.5 三跑逐位一致（同输入重复调用可复现）
    DEBUG_EXPECT_TRUE(results_bitwise_equal(r1.r, r2.r));
    DEBUG_EXPECT_TRUE(results_bitwise_equal(r2.r, r3.r));
    // ③ 选中集合与 γ=0 不同，方向 = 大框被顶出
    const int g0_owner0 = g0.r.target_gt_inds[0], g0_owner1 = g0.r.target_gt_inds[1];
    const int r5_owner0 = r1.r.target_gt_inds[0], r5_owner1 = r1.r.target_gt_inds[1];
    DEBUG_EXPECT_EQ(g0_owner0, 0);      // γ=0：大框锚当选
    DEBUG_EXPECT_EQ(g0_owner1, -1);
    DEBUG_EXPECT_EQ(r5_owner0, -1);     // γ=0.5：大框锚被顶出
    DEBUG_EXPECT_EQ(r5_owner1, 0);
    DEBUG_EXPECT_TRUE((g0_owner0 != r5_owner0) || (g0_owner1 != r5_owner1));
    std::printf("[SIZE-SEL][T6] 集合可复现: γ0={%d,%d} γ05={%d,%d} (3×γ05 逐位同)\n",
                g0_owner0, g0_owner1, r5_owner0, r5_owner1);
}

// ==============================================================================
// 7. 兜底行为不变：①仅大框池 topk 恒取满（R0 键乘子无饥饿链）两臂逐位一致；
//    ②S1 空池 → 贪心兜底两臂逐位一致（兜底不过选样键）
// ==============================================================================

DEBUG_TEST_F(size_select_fixture, size_select_fallback_unchanged) {
    const std::vector<Target> gts = {kGt};
    const std::vector<std::vector<float>> scores = {{2.944f}, {1.0f}};

    // ① S1 非空、全池 f<1（16× 与 4× 两巨框）：topk=13 取满 ⇒ 无零正样本、无兜底
    const std::vector<std::pair<float, float>> anchors = {{150.f, 150.f}, {150.f, 150.f}};
    const std::vector<std::array<float, 4>> huge_only = {
        box_at(150.f, 150.f, 400.f, 400.f),   // f_0.5 = 0.25
        box_at(150.f, 150.f, 200.f, 200.f),   // f_0.5 = 0.5
    };
    const RunRes u0 = run_fresh(-1.0f, anchors, huge_only, scores, gts);
    const RunRes u5 = run_fresh(0.5f, anchors, huge_only, scores, gts);
    DEBUG_EXPECT_TRUE(u0.ok && u5.ok);
    DEBUG_EXPECT_EQ(u0.r.num_pos, 2);        // 恒取满 min(13,|S3|)：键乘子不过滤
    DEBUG_EXPECT_EQ(u5.r.num_pos, 2);
    DEBUG_EXPECT_TRUE(results_bitwise_equal(u0.r, u5.r));
    DEBUG_EXPECT_TRUE(u0.r.target_gt_inds[0] >= 0 && u0.r.target_gt_inds[1] >= 0);

    // ② S1 空池（锚心全在 GT 外、pred 与 GT 有交叠）→ 选样集空 → 贪心兜底
    const std::vector<std::pair<float, float>> out_anchors = {{50.f, 150.f}, {240.f, 150.f}};
    const std::vector<std::array<float, 4>> out_preds = {
        box_at(50.f, 150.f, 200.f, 200.f),    // 中心 x=50 < gt.l=100 → S1 出局
        box_at(240.f, 150.f, 400.f, 400.f),   // 中心 x=240 > gt.r=200 → S1 出局
    };
    const float iou0 = iou_f(out_preds[0], kGt);   // ≈0.1111（兜底应选它）
    const float iou1 = iou_f(out_preds[1], kGt);   // ≈0.0625
    DEBUG_EXPECT_TRUE(iou0 > iou1 && iou0 > 0.0f);
    const RunRes f0 = run_fresh(-1.0f, out_anchors, out_preds, scores, gts);
    const RunRes f5 = run_fresh(0.5f, out_anchors, out_preds, scores, gts);
    DEBUG_EXPECT_TRUE(f0.ok && f5.ok);
    DEBUG_EXPECT_EQ(f0.r.num_pos, 1);              // 兜底补 1（每饥饿 GT 至多 1）
    DEBUG_EXPECT_EQ(f5.r.num_pos, 1);
    // 兜底签名：选中 = 全局 IoU 最大锚（anchor0），soft=iou、w=1（不过选样键）
    DEBUG_EXPECT_EQ(f0.r.target_gt_inds[0], 0);
    DEBUG_EXPECT_EQ(f0.r.target_gt_inds[1], -1);
    DEBUG_EXPECT_EQ(f5.r.target_gt_inds[0], 0);
    DEBUG_EXPECT_EQ(f5.r.target_gt_inds[1], -1);
    DEBUG_EXPECT_FLOAT_EQ(f0.r.target_scores[0], iou0, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(f5.r.target_scores[0], iou0, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(f0.r.target_weights[0], 1.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(f5.r.target_weights[0], 1.0f, 0.0f);
    // 两臂逐位一致（兜底路径完全不经 f）
    DEBUG_EXPECT_TRUE(results_bitwise_equal(f0.r, f5.r));
    std::printf("[SIZE-SEL][T7] ①全大框池 pos=%d/%d 逐位同; ②空池兜底 owner=%d/%d "
                "soft=%.4f 两臂逐位同\n",
                u0.r.num_pos, u5.r.num_pos,
                f0.r.target_gt_inds[0], f0.r.target_gt_inds[1],
                double(f0.r.target_scores[0]));
}

// ==============================================================================
// 8. 配置回环：loss setup 注入 → serialize 含键 → parse→重建→二次 serialize
//    逐字节一致 → 分配器 getter 读回；缺省反向钉子（未注入不出现该键）
// ==============================================================================

DEBUG_TEST_F(size_select_fixture, size_select_loss_roundtrip) {
    ensure_cqglw_registered();
    auto p = mid_params("cqglw_taa");
    p["size_select_gamma"] = 0.5;                       // double = JSON number 同型
    nn::loss::Yolov8Loss l;
    DEBUG_EXPECT_TRUE(l.setup(p).ok());
    auto s1 = l.serialize_config();
    DEBUG_EXPECT_TRUE(s1.ok());
    DEBUG_EXPECT_TRUE(s1.value().find("\"size_select_gamma\":0.5") != std::string::npos);
    // 分配器访问器读回（白名单透传 → configure 生效）
    auto* cq = dynamic_cast<CqglwTaaAssigner*>(l.assigner().get());
    DEBUG_EXPECT_TRUE(cq != nullptr);
    if (cq) DEBUG_EXPECT_FLOAT_EQ(cq->size_select_gamma(), 0.5f, 1e-6f);
    // 回环：parse → 新实例 setup → serialize 逐字节一致 + getter 读回
    auto rp = parse_loss_json_flat(s1.value());
    DEBUG_EXPECT_TRUE(rp.count("size_select_gamma") == 1);
    nn::loss::Yolov8Loss l2;
    DEBUG_EXPECT_TRUE(l2.setup(rp).ok());
    auto s2 = l2.serialize_config();
    DEBUG_EXPECT_TRUE(s2.ok());
    DEBUG_EXPECT_TRUE(s2.value() == s1.value());
    auto* cq2 = dynamic_cast<CqglwTaaAssigner*>(l2.assigner().get());
    DEBUG_EXPECT_TRUE(cq2 != nullptr);
    if (cq2) DEBUG_EXPECT_FLOAT_EQ(cq2->size_select_gamma(), 0.5f, 1e-6f);
    // 缺省反向钉子：未注入实例 serialize 不含该键（map-only 有才写，同 min_pos_iou 先例）
    nn::loss::Yolov8Loss ld;
    DEBUG_EXPECT_TRUE(ld.setup(mid_params("cqglw_taa")).ok());
    auto sd = ld.serialize_config();
    DEBUG_EXPECT_TRUE(sd.ok());
    DEBUG_EXPECT_TRUE(sd.value().find("\"size_select_gamma\"") == std::string::npos);
    std::cout << "[SIZE-SEL][T8] json1=" << s1.value() << std::endl;
}

// ==============================================================================
// 9. 交互烟雾：γ=0.5+min_pos_iou 同开（成员资格过滤照旧、选中不受污染）；
//    γ=0.5+A2 stage_a_score_ema 同开（首轮与纯 γ=0.5 同选、两轮合法）
// ==============================================================================

DEBUG_TEST_F(size_select_fixture, size_select_interaction_smoke) {
    const std::vector<Target> gts = {kGt};
    const std::vector<std::pair<float, float>> anchors = {
        {150.f, 150.f}, {150.f, 150.f}, {150.f, 150.f},
    };
    // a0 等 gt 框（iou=1 过滤线内、中分）；a1 16× 巨框（iou=0.0625<0.2 被 min_pos_iou
    // 拦下、即使它分数最高）；a2 10×10 微框（iou=0.01<0.2 被拦）
    const std::vector<std::array<float, 4>> preds = {
        {100.f, 100.f, 200.f, 200.f},
        box_at(150.f, 150.f, 400.f, 400.f),
        box_at(150.f, 150.f, 10.f, 10.f),
    };
    const std::vector<std::vector<float>> scores = {{1.0f}, {3.5f}, {0.0f}};

    // (a) γ=0.5 + min_pos_iou=0.2 同开
    {
        CqglwTaaAssigner a;
        std::map<std::string, std::any> p;
        p["size_select_gamma"] = 0.5;
        p["min_pos_iou"] = 0.2;
        a.configure(p);
        const RunRes r = drive(a, anchors, preds, scores, gts);
        DEBUG_EXPECT_TRUE(r.ok);
        DEBUG_EXPECT_EQ(r.r.num_pos, 1);              // 只有 a0 过成员资格层
        DEBUG_EXPECT_EQ(r.r.target_gt_inds[0], 0);
        DEBUG_EXPECT_EQ(r.r.target_gt_inds[1], -1);   // 低 IoU 高分巨框被 min_pos_iou 拦
        DEBUG_EXPECT_EQ(r.r.target_gt_inds[2], -1);
        for (int i = 0; i < 3; ++i) {                 // 结果域 sanity
            DEBUG_EXPECT_TRUE(r.r.target_gt_inds[i] >= -1 && r.r.target_gt_inds[i] < 1);
            DEBUG_EXPECT_TRUE(r.r.target_scores[i] >= 0.0f && r.r.target_scores[i] <= 1.0f);
            DEBUG_EXPECT_TRUE(r.r.target_weights[i] >= 0.0f && r.r.target_weights[i] <= 1.0f);
        }
        std::printf("[SIZE-SEL][T9a] γ=0.5+min_pos_iou=0.2: pos=%d owners=[%d,%d,%d]\n",
                    r.r.num_pos, r.r.target_gt_inds[0], r.r.target_gt_inds[1],
                    r.r.target_gt_inds[2]);
    }
    // (b) γ=0.5 + A2 stage_a_score_ema=0.9 同开：两轮不崩、首轮与纯 γ=0.5 同选
    {
        CqglwTaaAssigner a;
        std::map<std::string, std::any> p;
        p["size_select_gamma"] = 0.5;
        p["stage_a_score_ema"] = 0.9;
        p["topk"] = 1;
        a.configure(p);
        const RunRes r1 = drive(a, kMonoAnchors, kMonoPreds, kMonoScores, {kGt});
        const RunRes r2 = drive(a, kMonoAnchors, kMonoPreds, kMonoScores, {kGt});
        DEBUG_EXPECT_TRUE(r1.ok && r2.ok);
        // 首轮 fresh：score_ema 全 0 → 键 = 0.1×score×f，与纯 γ=0.5 同序同选
        const RunRes plain = run_fresh(0.5f, kMonoAnchors, kMonoPreds, kMonoScores, {kGt}, false, 1);
        DEBUG_EXPECT_TRUE(plain.ok);
        DEBUG_EXPECT_EQ(r1.r.target_gt_inds[0], plain.r.target_gt_inds[0]);
        DEBUG_EXPECT_EQ(r1.r.target_gt_inds[1], plain.r.target_gt_inds[1]);
        // 次轮合法（EMA 记忆接入后仍结构合法）
        DEBUG_EXPECT_TRUE(r2.r.num_pos >= 0 && r2.r.num_pos <= 2);
        for (int i = 0; i < 2; ++i) {
            DEBUG_EXPECT_TRUE(r2.r.target_gt_inds[i] >= -1 && r2.r.target_gt_inds[i] < 1);
            DEBUG_EXPECT_TRUE(r2.r.target_scores[i] >= 0.0f && r2.r.target_scores[i] <= 1.0f);
        }
        std::printf("[SIZE-SEL][T9b] γ=0.5+A2(0.9): r1_owner=[%d,%d] r2_owner=[%d,%d] pos2=%d\n",
                    r1.r.target_gt_inds[0], r1.r.target_gt_inds[1],
                    r2.r.target_gt_inds[0], r2.r.target_gt_inds[1], r2.r.num_pos);
    }
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}
