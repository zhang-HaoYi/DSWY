// test_yolov8_loss_targeted.cpp - Yolov8Loss 针对性测试（梯度对拍 / 解析金标 /
//                                setup 守卫 / R2a-R2b 生命周期 / eval 只读 /
//                                异常计数节拍 / 边界 / 生产链路指纹与 batch>1）
//
// 分组（A-专项 共 38 例）：
//   A 梯度对拍组（10）：中央差分 (f(x+h)−f(x−h))/2h 与 with_grad 解析梯度逐元素对拍，
//     场景矩阵：单 GT 单正 / 多 GT / 零正样本 / 负样本 only / cls 分母四臂 /
//     block_order 双臂 / cqglw 阶段A、阶段B / 三子项隔离 / neg_cls_denom 三态。
//   B 解析金标组（5）：DFL 解码三分布手算 / target 归一化→像素换算 / 权重线性性 /
//     format_loss+serialize_config / 批次日志窗口 Σ分子/Σ分母 加权聚合。
//   C setup 守卫组（6）：权重三类型 / block_order 非法回退 / 三负值守卫 /
//     未注册分配器回退 / 二次 setup 保留 / setup 失效分配缓存。
//   D R2a/R2b 缓存生命周期（3，+专项 S2 承担「同 target 跨步不切」）：配对计数 /
//     消费后置空 / 指纹换仓。
//   E eval 只读（2）、F 异常计数与节拍（3）、G 边界（4）、
//   专项 生产链路指纹区分度+batch>1+clamped DFL 金标（5）。
//
// 约定：
//   - 全部 [N,5] target（cls,l,t,r,b 画布系归一化，画布 S_px = 最粗尺度 H×32）；
//   - 中差分只扰动 pred 张量，h=1e-3；容差按「负锚区（数学严格）/ 正锚区
//     （stop-grad 结构差）」双档混合容差（绝对+相对），实测见报告；
//   - 不修改 src/include 实现；疑似缺陷只记录不上报修复。
//   - 数据集只读 4.ndjson 标注文本，严禁读取任何图片文件。

#include "debug/test.hpp"
#include "AI/neural_network/loss/yolov8_loss.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/assigner_registry.h"
#include "AI/neural_network/training/cqglw_taa_assigner.h"
#include "AI/neural_network/training/task_aligned_assigner.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/core/tensor.h"

#include <string>
#include <memory>
#include <vector>
#include <map>
#include <any>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <sstream>
#include <iostream>
#include <iomanip>
#include <fstream>
#include <cstdlib>
#include <algorithm>
#include <functional>

using namespace AI::neural_network;
using namespace AI::neural_network::loss;
using AI::neural_network::training::CqglwTaaAssigner;

class yolov8_loss_tgd_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

namespace {

// ==============================================================================
// 共用场景：中尺寸 3? 两尺度网格 S_px=64（scale {4,4} stride16 + {2,2} stride32）
//   anchors = 16+4 = 20，per_anchor = nc1 + 64 = 65，pred 总长 20×65 = 1300。
//   全量中央差分 1300×2 次 compute 可承受；比 r6 场景（87360）轻两个数量级。
// ==============================================================================
const std::vector<std::pair<int, int>> kMidScales = {{4, 4}, {2, 2}};
constexpr size_t kMidAnchors = 20;
constexpr size_t kMidTotal = 1300;   // 16×65 + 4×65
constexpr float kMidSPx = 64.0f;     // scale_sizes.back().first × 32 = 2×32

// 各尺度块布局偏移（cls_first / reg_first 通用，块位置随 order 翻转）
struct ScaleBlocks {
    size_t off = 0;       // 该尺度在 pred 中的起始
    size_t hw = 0;        // H×W
    size_t cls_sz = 0;    // nc×H×W（nc=1 ⇒ hw）
    size_t reg_sz = 0;    // 64×H×W
    int cum_anchor = 0;   // 该尺度之前累计 anchor 数
};
std::vector<ScaleBlocks> mid_blocks() {
    std::vector<ScaleBlocks> v;
    size_t off = 0;
    int cum = 0;
    for (auto& sc : kMidScales) {
        ScaleBlocks b;
        b.off = off;
        b.hw = static_cast<size_t>(sc.first) * sc.second;
        b.cls_sz = b.hw;              // nc=1
        b.reg_sz = 64 * b.hw;
        b.cum_anchor = cum;
        cum += static_cast<int>(b.hw);
        off += b.cls_sz + b.reg_sz;
        v.push_back(b);
    }
    return v;
}

// cls 下标（nc=1：cls 块即 anchor 连续下标）
size_t cls_index(int scale, int h, int w, bool reg_first) {
    const auto B = mid_blocks();
    const auto& b = B[scale];
    const int W = kMidScales[scale].second;
    return b.off + (reg_first ? b.reg_sz : 0) + static_cast<size_t>(h) * W + w;
}
// reg 下标（bin r = coord*16 + j；idx = reg 块基址 + anchor_rel + r×H×W）
size_t reg_index(int scale, int h, int w, int coord, int j, bool reg_first) {
    const auto B = mid_blocks();
    const auto& b = B[scale];
    const int W = kMidScales[scale].second;
    const size_t rel = static_cast<size_t>(h) * W + w;
    const size_t r = static_cast<size_t>(coord) * 16 + j;
    return b.off + (reg_first ? 0 : b.cls_sz) + rel + r * b.hw;
}

// pred 下标 → anchor 序号（scale-major 行主序，与 compute 解析循环一致；-1=不属任何 anchor）
int index_to_anchor(size_t idx, bool reg_first) {
    for (const auto& b : mid_blocks()) {
        if (idx < b.off) return -1;
        const size_t rel_cls = idx - b.off;
        if (rel_cls < b.cls_sz + b.reg_sz) {
            size_t within = rel_cls;
            if (reg_first) {
                if (within < b.reg_sz) within += b.cls_sz;   // reg 块在前 → 平移出 cls 段
                else within -= b.reg_sz;                     // cls 块在后
            }
            // within ∈ [0, cls_sz+reg_sz)：anchor 部分 = within % hw
            return b.cum_anchor + static_cast<int>(within % b.hw);
        }
    }
    return -1;
}

// 超限元素归因诊断：下标 → "a{anchor}.cls" 或 "a{anchor}.reg c{coord}j{bin}"
// （2026-10-05 A 组容差重标定新增：逐超限元素区分 cls 通道 / reg box+DFL 通道）
std::string index_diag(size_t idx, bool reg_first) {
    for (const auto& b : mid_blocks()) {
        if (idx < b.off) break;
        const size_t rel_cls = idx - b.off;
        if (rel_cls < b.cls_sz + b.reg_sz) {
            bool is_reg;
            size_t within;
            if (reg_first) {
                is_reg = (rel_cls < b.reg_sz);
                within = is_reg ? rel_cls : rel_cls - b.reg_sz;
            } else {
                is_reg = (rel_cls >= b.cls_sz);
                within = is_reg ? rel_cls - b.cls_sz : rel_cls;
            }
            const int anchor = b.cum_anchor + static_cast<int>(within % b.hw);
            if (!is_reg)
                return "a" + std::to_string(anchor) + ".cls";
            const size_t r = within / b.hw;   // 0..63（cls_first/reg_first 已归一）
            return "a" + std::to_string(anchor) + ".reg c" + std::to_string(r / 16) +
                   "j" + std::to_string(r % 16);
        }
    }
    return "?";
}

// 中尺寸场景确定性 pred：
//   cls = cls_base + 0.1·sin —— 正样本 t=soft×w 非零、负样本 BCE 非退化；
//   reg 每坐标 bin1 峰值（decode≈0.7 → 框与 anchor 同量级 ⇒ IoU 非退化，
//   stop-grad 结构差（t/w 对 pred 的依赖）在对拍中真实存在而非恒 0）。
Tensor make_mid_pred(float cls_base = 1.0f) {
    std::vector<float> d(kMidTotal, 0.0f);
    const auto B = mid_blocks();
    for (size_t s = 0; s < kMidScales.size(); ++s) {
        const int H = kMidScales[s].first, W = kMidScales[s].second;
        const auto& b = B[s];
        for (int h = 0; h < H; ++h) {
            for (int w = 0; w < W; ++w) {
                const size_t rel = static_cast<size_t>(h) * W + w;
                d[b.off + rel] = cls_base + 0.1f * std::sin(static_cast<float>(b.off + rel) * 0.37f);
                for (int r = 0; r < 64; ++r) {
                    const int coord = r / 16, j = r % 16;
                    float v = (j == 1) ? 3.0f : 0.0f;
                    v += 0.05f * std::sin(static_cast<float>(r + rel) * 0.11f);
                    d[b.off + b.cls_sz + rel + static_cast<size_t>(r) * b.hw] = v;
                }
            }
        }
    }
    return Tensor({kMidTotal}, d);
}

std::map<std::string, std::any> mid_params(const char* assigner = "task_aligned") {
    std::map<std::string, std::any> p;
    p["num_classes"] = 1;
    p["reg_max"] = 16;
    p["scale_sizes"] = kMidScales;
    p["block_order"] = std::string("cls_first");
    p["assigner_type"] = std::string(assigner);
    return p;
}

// 场景 target 构造
Tensor make_target(const std::vector<float>& rows) {
    return Tensor({rows.size() / 5, 5}, rows);
}
// A1 单 GT 单正样本：像素 [5.76,12.8]² 只覆盖 scale0 中心 (8,8)（scale1 (16,16) 出界）
Tensor target_single()  { return make_target({0.0f, 0.09f, 0.09f, 0.20f, 0.20f}); }
// A2 多 GT：两框不相交，gt1 候选 2 个、gt2 候选 5 个 ⇒ num_pos≈7（≠13）
Tensor target_multi() {
    return make_target({0.0f, 0.05f, 0.05f, 0.35f, 0.35f,
                        0.0f, 0.55f, 0.55f, 0.90f, 0.90f});
}
// A3 零正样本几何：像素 [0,0.64]² 不含任何网格中心（最近 8px）⇒ task_aligned 无候选
Tensor target_zeropos() { return make_target({0.0f, 0.0f, 0.0f, 0.01f, 0.01f}); }

// 手动注册 cqglw（builtin 已内置；先判后注册防 already_exists 噪声）
void ensure_cqglw_registered() {
    if (!registry::AssignerRegistry::has_assigner("cqglw_taa")) {
        auto rr = registry::AssignerRegistry::register_assigner("cqglw_taa",
            []() { return std::make_unique<CqglwTaaAssigner>(); });
        (void)rr;
    }
}

// 浮点位级 hex（与 test_yolov8_loss 同款 bit_cast→uint32 打印）
std::string hex_of(float v) {
    uint32_t u;
    std::memcpy(&u, &v, sizeof(u));
    std::ostringstream os;
    os << std::hex << std::uppercase << u;
    return os.str();
}

// 从 format_loss "loss X (box=B cls=C dfl=D pos=P ...)" 解析子项
float parse_sub_loss(const std::string& formatted, const std::string& key) {
    auto pos = formatted.find(key);
    if (pos == std::string::npos) return -1.0f;
    pos += key.size();
    while (pos < formatted.size() && (formatted[pos] == ' ' || formatted[pos] == '=')) ++pos;
    size_t end = pos;
    while (end < formatted.size() &&
           (std::isdigit(static_cast<unsigned char>(formatted[end])) || formatted[end] == '.' ||
            formatted[end] == '-' || formatted[end] == 'e' || formatted[end] == '+')) {
        ++end;
    }
    try { return std::stof(formatted.substr(pos, end - pos)); }
    catch (...) { return -1.0f; }
}

// 解析 serialize_config 输出（扁平 JSON：字符串/布尔/数值三类标量，无嵌套）——
// 数值按字面形态还原类型（含小数点/指数 → double，整数 → int），模拟 checkpoint
// 恢复路径的反序列化（随②回环语义新增，供 B4 回环验证消费）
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
        if (json[pos] != '"') break;                    // 键必须以引号开头
        size_t key_end = json.find('"', pos + 1);
        if (key_end == std::string::npos) break;
        std::string key = json.substr(pos + 1, key_end - pos - 1);
        size_t colon = json.find(':', key_end);
        if (colon == std::string::npos) break;
        size_t v = colon + 1;
        while (v < json.size() && json[v] == ' ') ++v;
        if (v >= json.size()) break;
        if (json[v] == '"') {                           // 字符串值
            size_t ve = json.find('"', v + 1);
            if (ve == std::string::npos) break;
            out[key] = json.substr(v + 1, ve - v - 1);
            pos = ve + 1;
        } else {                                        // 布尔 / 数值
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

// ==============================================================================
// 中差分对拍统计：按「正锚 / 负锚」双档记录 max |数值梯度 − 解析梯度| 与超限数。
//   负锚区（t≡0、w 恒定、box/DFL 不消费）⇒ 数学严格，紧容差；
//   正锚区（t=soft×w 对 pred 有 stop-grad 结构差 —— 官方 TAA 语义为设计使然）⇒ 放宽容差。
//   容差为混合型：|diff| ≤ abs_eps + rel_eps·max(|num|,|ana|)（负 eps 在实现层恒红）。
// ==============================================================================
struct TierMax {
    double max_neg = 0.0;  size_t idx_neg = 0;
    double max_pos = 0.0;  size_t idx_pos = 0;
    int over_neg = 0;
    int over_pos = 0;
    int detail_printed = 0;   // 超限明细已打印条数（封顶防刷屏）
};

// 超限明细打印（2026-10-05 容差标定新增）：逐元素给 idx/通道/num/ana/diff/tol，
// 供「stop-grad 结构差 vs 残余 bug」归因；每臂封顶 30 条，超限总在 over_* 计数可见。
// 最终容差下 over=0 ⇒ 本打印静默，零日常噪音。
void fdiff_record(TierMax& tm, bool pos_tier, double diff, size_t idx,
                  double num, double ana,
                  double abs_e, double rel_e, int& over,
                  const char* tag = nullptr, bool reg_first = false) {
    if (pos_tier) {
        if (diff > tm.max_pos) { tm.max_pos = diff; tm.idx_pos = idx; }
    } else {
        if (diff > tm.max_neg) { tm.max_neg = diff; tm.idx_neg = idx; }
    }
    const double tol = abs_e + rel_e * std::max(std::fabs(num), std::fabs(ana));
    if (diff > tol) {
        ++over;
        if (tag && tm.detail_printed < 30) {
            ++tm.detail_printed;
            std::cout << "[FDIFF-OVER] " << tag
                      << " idx=" << idx << " " << index_diag(idx, reg_first)
                      << " tier=" << (pos_tier ? "pos" : "neg")
                      << " num=" << std::scientific << std::setprecision(5) << num
                      << " ana=" << ana << " diff=" << diff << " tol=" << tol
                      << std::endl;
        }
    }
}

// 无状态（task_aligned / stub）全量或指定下标中差分对拍：
//   计算序：compute(base) 快照分配分组 → gradient(base) 解析梯度（缓存命中同源）→
//           逐下标 compute(base±h·e_i) 中差分。
//   task_aligned 无状态 ⇒ 每次 compute 重新分配结果恒同 ⇒ f 为纯函数，差分合法。
TierMax fdiff_stateless(const char* tag,
                        std::map<std::string, std::any> params,
                        const Tensor& base, const Tensor& target,
                        const std::vector<size_t>& idxs, float h,
                        double a_neg, double r_neg, double a_pos, double r_pos,
                        bool reg_first = false) {
    TierMax tm;
    Yolov8Loss loss;
    DEBUG_EXPECT_TRUE(loss.setup(params).ok());
    auto c0 = loss.compute(base, target);
    DEBUG_EXPECT_TRUE(c0.ok());
    const training::AssignerResult* snap = loss.last_train_assign();
    DEBUG_EXPECT_TRUE(snap != nullptr);
    if (!snap) return tm;
    const std::vector<int> cls_t = snap->target_classes;   // 快照（gradient 消费后失效）
    auto g = loss.gradient(base, target);
    DEBUG_EXPECT_TRUE(g.ok());
    if (!g.ok()) return tm;
    const auto& gv = g.value().values();
    const auto& bv = base.values();

    Tensor sp({base.size()});
    Tensor sm({base.size()});
    for (size_t idx : idxs) {
        std::memcpy(sp.data(), bv.data(), base.size() * sizeof(float));
        std::memcpy(sm.data(), bv.data(), base.size() * sizeof(float));
        sp.data()[idx] = bv[idx] + h;
        sm.data()[idx] = bv[idx] - h;
        auto fp = loss.compute(sp, target);
        auto fm = loss.compute(sm, target);
        DEBUG_EXPECT_TRUE(fp.ok() && fm.ok());
        if (!fp.ok() || !fm.ok()) continue;
        const double num = (static_cast<double>(fp.value()) - static_cast<double>(fm.value())) /
                           (2.0 * static_cast<double>(h));
        const double ana = gv[idx];
        const double diff = std::fabs(num - ana);
        const int a = index_to_anchor(idx, reg_first);
        const bool pos_tier = (a >= 0 && a < static_cast<int>(cls_t.size()) && cls_t[a] >= 0);
        int& over = pos_tier ? tm.over_pos : tm.over_neg;
        fdiff_record(tm, pos_tier, diff, idx, num, ana,
                     pos_tier ? a_pos : a_neg, pos_tier ? r_pos : r_neg, over,
                     tag, reg_first);
    }
    std::cout << "[FDIFF-" << tag << "] n=" << idxs.size()
              << " max_neg=" << tm.max_neg << " @idx=" << tm.idx_neg
              << " | max_pos=" << tm.max_pos << " @idx=" << tm.idx_pos
              << " | over_neg=" << tm.over_neg << " over_pos=" << tm.over_pos
              << std::endl;
    DEBUG_EXPECT_EQ(tm.over_neg, 0);
    DEBUG_EXPECT_EQ(tm.over_pos, 0);
    return tm;
}

// 全量下标（中尺寸 1300）
std::vector<size_t> all_indices() {
    std::vector<size_t> v(kMidTotal);
    for (size_t i = 0; i < kMidTotal; ++i) v[i] = i;
    return v;
}

// ==============================================================================
// 有状态（cqglw_taa）抽样对拍：每次求值用「全新（或全新+同款预热）」实例，
// 保证 f(x+h)/f(x−h)/解析梯度三路看到完全相同的分配器初始状态（状态机一步滞后
// 语义下，同实例连跑会推进 ema/q_ema 使差分被状态漂移污染）。
//   make_loss: 工厂（阶段A=全新；阶段B=全新+预热至 ema 门开）
//   pre_eval:  求值前对实例的断言钩子（阶段A断言门关 / 阶段B断言门开）
// ==============================================================================
TierMax fdiff_stateful(const char* tag,
                       const std::function<std::unique_ptr<Yolov8Loss>()>& make_loss,
                       const std::function<void(Yolov8Loss&)>& pre_eval,
                       const Tensor& base, const Tensor& target,
                       const std::vector<size_t>& idxs, float h,
                       double a_neg, double r_neg, double a_pos, double r_pos,
                       bool reg_first = false) {
    TierMax tm;
    const auto& bv = base.values();
    Tensor sp({base.size()});
    Tensor sm({base.size()});

    for (size_t idx : idxs) {
        // 参考实例：compute(base) 快照分组（用于正/负锚分档）
        auto inst_ref = make_loss();
        auto cr = inst_ref->compute(base, target);
        DEBUG_EXPECT_TRUE(cr.ok());
        pre_eval(*inst_ref);
        std::vector<int> cls_t;
        if (const training::AssignerResult* s = inst_ref->last_train_assign())
            cls_t = s->target_classes;

        // 解析梯度实例：gradient(base)（缓存未写过 ⇒ 独立 assign，状态同起点）
        auto inst_g = make_loss();
        auto g = inst_g->gradient(base, target);
        DEBUG_EXPECT_TRUE(g.ok());
        if (!g.ok()) continue;
        const auto& gv = g.value().values();

        // 中差分两路
        std::memcpy(sp.data(), bv.data(), base.size() * sizeof(float));
        std::memcpy(sm.data(), bv.data(), base.size() * sizeof(float));
        sp.data()[idx] = bv[idx] + h;
        sm.data()[idx] = bv[idx] - h;
        auto inst_p = make_loss();
        auto inst_m = make_loss();
        auto fp = inst_p->compute(sp, target);
        auto fm = inst_m->compute(sm, target);
        DEBUG_EXPECT_TRUE(fp.ok() && fm.ok());
        if (!fp.ok() || !fm.ok()) continue;

        const double num = (static_cast<double>(fp.value()) - static_cast<double>(fm.value())) /
                           (2.0 * static_cast<double>(h));
        const double ana = gv[idx];
        const double diff = std::fabs(num - ana);
        const int a = index_to_anchor(idx, reg_first);
        const bool pos_tier = (a >= 0 && a < static_cast<int>(cls_t.size()) && cls_t[a] >= 0);
        int& over = pos_tier ? tm.over_pos : tm.over_neg;
        fdiff_record(tm, pos_tier, diff, idx, num, ana,
                     pos_tier ? a_pos : a_neg, pos_tier ? r_pos : r_neg, over,
                     tag, reg_first);
    }
    std::cout << "[FDIFF-" << tag << "] n=" << idxs.size()
              << " max_neg=" << tm.max_neg << " @idx=" << tm.idx_neg
              << " | max_pos=" << tm.max_pos << " @idx=" << tm.idx_pos
              << " | over_neg=" << tm.over_neg << " over_pos=" << tm.over_pos
              << std::endl;
    DEBUG_EXPECT_EQ(tm.over_neg, 0);
    DEBUG_EXPECT_EQ(tm.over_pos, 0);
    return tm;
}

// 有状态抽样下标：全部 cls（20）+ 分层 reg（scale0 锚(0,0)(1,2)(3,3)、
// scale1 锚(0,0)(1,1) × 4 坐标 × bin{0,7,15}）
std::vector<size_t> stateful_sample_indices() {
    std::vector<size_t> v;
    for (int s = 0; s < 2; ++s) {
        const int H = kMidScales[s].first, W = kMidScales[s].second;
        for (int h = 0; h < H; ++h)
            for (int w = 0; w < W; ++w) v.push_back(cls_index(s, h, w, false));
    }
    auto add_reg = [&](int s, int h, int w) {
        for (int c = 0; c < 4; ++c)
            for (int j : {0, 7, 15}) v.push_back(reg_index(s, h, w, c, j, false));
    };
    add_reg(0, 0, 0); add_reg(0, 1, 2); add_reg(0, 3, 3);
    add_reg(1, 0, 0); add_reg(1, 1, 1);
    return v;
}

// 阶段B 预热：低 cls logits（p≈0.018）连跑 n 次 compute ⇒ ema 收敛到门限 0.5 以下
void warm_phase_b(Yolov8Loss& loss, const Tensor& warm_pred, const Tensor& target, int n) {
    for (int k = 0; k < n; ++k) {
        auto c = loss.compute(warm_pred, target);
        DEBUG_EXPECT_TRUE(c.ok());
    }
}

// ==============================================================================
// 测试用分配器桩（唯一 tg_ 前缀；仓内先例=不 unregister、先判后注册）
// ==============================================================================

// 成功但恒全负：记录最近一次收到的 GT 数（G2「越界 GT ≡ 空 GT」接口级证据）
class StubAllNegRecord : public training::AssignerBase {
public:
    mylib::result<training::AssignerResult> assign(
        const std::vector<std::pair<float, float>>&,
        const std::vector<std::array<float, 4>>& pred_boxes,
        const std::vector<std::vector<float>>&,
        const std::vector<training::Target>& gts) const override {
        last_gt_n_ = gts.size();
        const size_t n = pred_boxes.size();
        training::AssignerResult res;
        res.target_gt_inds.assign(n, -1);
        res.target_classes.assign(n, -1);
        res.target_boxes.assign(n, training::Target{-1, 0, 0, 0, 0});
        res.target_scores.assign(n, 0.0f);
        // target_weights 留空：消费端 resize 全 1.0（与 task_aligned 同款）
        res.num_pos = 0;
        res.num_neg = static_cast<int>(n);
        return mylib::result<training::AssignerResult>::success(std::move(res));
    }
    void configure(const std::map<std::string, std::any>&) override {}
    std::string type() const override { return "tg_allneg_stub"; }
    size_t last_gt_n() const { return last_gt_n_; }
private:
    mutable size_t last_gt_n_ = 0;
};

// 恒失败（B 类计数注入）
class StubFail : public training::AssignerBase {
public:
    mylib::result<training::AssignerResult> assign(
        const std::vector<std::pair<float, float>>&,
        const std::vector<std::array<float, 4>>&,
        const std::vector<std::vector<float>>&,
        const std::vector<training::Target>&) const override {
        return mylib::result<training::AssignerResult>::failure(
            mylib::error_code::invalid_argument, "tg_fail_stub: 故意失败");
    }
    void configure(const std::map<std::string, std::any>&) override {}
    std::string type() const override { return "tg_fail_stub"; }
};

// 回显 GT：anchor0 置为正样本并把收到的 GT（已归一化→像素）原样写入 target_boxes，
// 同时记录收到的 GT（B2 归一化换算金标）。
class StubEchoGt : public training::AssignerBase {
public:
    mylib::result<training::AssignerResult> assign(
        const std::vector<std::pair<float, float>>&,
        const std::vector<std::array<float, 4>>& pred_boxes,
        const std::vector<std::vector<float>>&,
        const std::vector<training::Target>& gts) const override {
        const size_t n = pred_boxes.size();
        training::AssignerResult res;
        res.target_gt_inds.assign(n, -1);
        res.target_classes.assign(n, -1);
        res.target_boxes.assign(n, training::Target{-1, 0, 0, 0, 0});
        res.target_scores.assign(n, 0.0f);
        if (!gts.empty() && n > 0) {
            last_gt_ = gts[0];
            has_gt_ = true;
            res.target_gt_inds[0] = 0;
            res.target_classes[0] = gts[0].class_id;
            res.target_boxes[0] = gts[0];   // 像素 ltrb 原样回显
            res.target_scores[0] = 1.0f;
            res.num_pos = 1;
            res.num_neg = static_cast<int>(n) - 1;
        }
        return mylib::result<training::AssignerResult>::success(std::move(res));
    }
    void configure(const std::map<std::string, std::any>&) override {}
    std::string type() const override { return "tg_echo_stub"; }
    bool has_gt() const { return has_gt_; }
    training::Target last_gt() const { return last_gt_; }
private:
    mutable training::Target last_gt_{-1, 0, 0, 0, 0};
    mutable bool has_gt_ = false;
};

void ensure_tg_stubs_registered() {
    if (!registry::AssignerRegistry::has_assigner("tg_allneg_stub")) {
        auto rr = registry::AssignerRegistry::register_assigner("tg_allneg_stub",
            []() { return std::make_unique<StubAllNegRecord>(); });
        DEBUG_EXPECT_TRUE(rr.ok());
    }
    if (!registry::AssignerRegistry::has_assigner("tg_fail_stub")) {
        auto rr = registry::AssignerRegistry::register_assigner("tg_fail_stub",
            []() { return std::make_unique<StubFail>(); });
        DEBUG_EXPECT_TRUE(rr.ok());
    }
    if (!registry::AssignerRegistry::has_assigner("tg_echo_stub")) {
        auto rr = registry::AssignerRegistry::register_assigner("tg_echo_stub",
            []() { return std::make_unique<StubEchoGt>(); });
        DEBUG_EXPECT_TRUE(rr.ok());
    }
}

} // namespace

// ═════════════════════════════════════════════════════════════════════════════
// A 组：梯度对拍（中央差分 vs 解析梯度）
// 容差（2026-10-05 问题二修复后逐臂重标定——不沿用旧 1.5e-2；流程：正锚 abs 先临时
// 收到 1e-3/rel=0 跑诊断，逐超限元素（[FDIFF-OVER] 明细带 idx/通道/num/ana/diff）
// 归因后按实测上限 ×2 安全系数定档）：
//   负锚区 abs=3e-3 rel=5e-3 —— 数学严格区，但 compute 返回 float32，f≈20~25 时
//   中差分噪声底 ≈ ulp(f)/2h ≈ 2.4e-3（h=1e-3），故 abs 取该底之上（诊断跑实测
//   max_neg ≤ 1.3e-3，未超旧档 ⇒ 负锚档不动）；
//   正锚区逐臂标定表（旧容差 → 新容差 / 诊断实测 max_pos / 归因）：
//     task_aligned 全量臂：1.5e-2 → 7.5e-3（rel 1e-1 不动）；实测 3.63e-3（A1，
//       其余臂 ≤2.6e-3）。归因：FD 中差分量化噪声（f 由 cls BCE 主导，ulp(f)/2h
//       ~1e-3 量级 + 涨落）+ t=soft×w 微结构差——A9 三隔离臂（box 4.5e-5 /
//       cls 1.1e-4 / dfl 7.7e-4）在 abs=1e-3 下全闭合，证明解析链无残余 bug，
//       超限全落正锚 reg 通道且量级连续无跳变（非分组翻转、非第五处 bug）；
//     cqglw 阶段A：6e-2 → 8.5e-2（rel 1.5e-1 不动）；实测 4.19e-2。归因：
//       stop-grad 结构差——w_geo（CIoU 中心距门控）/soft(IoU 分层) 对 pred 的依赖
//       按官方语义 stop-gradient，FD 携带该一阶项而解析不带；
//     cqglw 阶段B：1.5e-1 → 2.8e-1（rel 1.5e-1 不动）；实测 1.37e-1。归因：
//       stop-grad 结构差——w=w_geo·align/best、q_ema 顶升全依赖 pred（抽样臂
//       stateful_sample_indices n=80）。rel 均不动：abs 已按 ×2 吸收全部实测差，
//   abs/rel 分工（P2-1 标定）：abs 单独覆盖结构差/噪声实测上限（×2 后仍 < rel 档
//   触发区），rel 只留浮点噪声余量。A8 rel 曾为 0.5：容差=0.15+0.5·max(|num|,|ana|)，
//   2× 梯度因子错误（diff=|g|）在 |g|<0.15/(1−0.5)=0.3 及更大区间均可任意漏检；
//   收紧至 0.15 后 2× 错误仅当 |g|(1−0.15) ≤ 0.15 即 |g| ≲ 0.176 才可能漏，A7 同理
//   （rel 0.2→0.15）。禁止为绿放宽回 0.5——超限时先核对超限元素是否仍属
//   stop-grad 结构差（结构差应被 abs 档吸收，必要时只能在实测上限内微调 abs）；
//   若超出 ×2 上限 ⇒ 视为残余 bug，不许放宽，先归因修复。
// ═════════════════════════════════════════════════════════════════════════════

// A1. 单 GT 单正样本（num_pos=1，正/负锚双档全覆盖）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, fdiff_single_gt_single_pos) {
    const Tensor pred = make_mid_pred();
    const Tensor target = target_single();
    fdiff_stateless("A1-single", mid_params(), pred, target, all_indices(), 1e-3f,
                    3e-3, 5e-3, 7.5e-3, 1e-1);   // 2026-10-05 重标：实测 max_pos=3.63e-3 ×2
}

// A2. 多 GT（两框不相交，num_pos≈7 ≠ 13；neg_cls_denom 缺省动态分母的真实读数）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, fdiff_multi_gt) {
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();
    fdiff_stateless("A2-multi", mid_params(), pred, target, all_indices(), 1e-3f,
                    3e-3, 5e-3, 7.5e-3, 1e-1);   // 2026-10-05 重标：实测 max_pos=3.63e-3 ×2
}

// A3. 零正样本（全负几何：GT 不含任何网格中心 ⇒ task_aligned 候选空、num_pos=0，
//     梯度只剩负样本单向打压 —— 全部下标应落负锚紧容差档）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, fdiff_zero_pos_geometry) {
    const Tensor pred = make_mid_pred();
    const Tensor target = target_zeropos();
    auto tm = fdiff_stateless("A3-zeropos", mid_params(), pred, target, all_indices(), 1e-3f,
                              3e-3, 5e-3, 7.5e-3, 1e-1);   // 2026-10-05 重标：实测 max_pos=3.63e-3 ×2
    // 分档自检：零正样本场景不应存在正锚档样本（max_pos 保持 0）
    DEBUG_EXPECT_TRUE(tm.max_pos == 0.0);
    DEBUG_EXPECT_EQ(tm.over_pos, 0);
}

// A4. 负样本 only（tg_allneg 桩：GT 非空但分配恒全负 —— 与 A3 不同的注入路径）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, fdiff_neg_only_stub) {
    ensure_tg_stubs_registered();
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();
    auto params = mid_params("tg_allneg_stub");
    auto tm = fdiff_stateless("A4-negonly", params, pred, target, all_indices(), 1e-3f,
                              3e-3, 5e-3, 7.5e-3, 1e-1);   // 2026-10-05 重标：实测 max_pos=3.63e-3 ×2
    DEBUG_EXPECT_TRUE(tm.max_pos == 0.0);   // 桩恒全负 ⇒ 无正锚档
}

// A5. cls 分母组合四臂：开×缺省 / 开×pos_cls_denom=0 / 开×13 / 关×缺省
//     （每臂全量对拍；并断言 0 臂与缺省臂位级同、13 臂与缺省臂不同 —— 键区分力）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, fdiff_denom_four_arms) {
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();

    auto run_arm = [&](const char* tag, bool neg_on, bool set_pos0, bool set_pos13,
                       float* total_out) {
        auto p = mid_params();
        p["cls_loss_on_negatives"] = neg_on;
        if (set_pos0)  p["pos_cls_denom"] = 0;
        if (set_pos13) p["pos_cls_denom"] = 13;
        // 先取 total（对拍内部也会 compute，这里用独立实例保证 total 来自缺省态首算）
        Yolov8Loss probe;
        DEBUG_EXPECT_TRUE(probe.setup(p).ok());
        auto c = probe.compute(pred, target);
        DEBUG_EXPECT_TRUE(c.ok());
        *total_out = c.value();
        return fdiff_stateless(tag, p, pred, target, all_indices(), 1e-3f,
                               3e-3, 5e-3, 7.5e-3, 1e-1);   // 2026-10-05 重标：实测 max_pos=3.63e-3 ×2
    };
    float t_def = 0, t_p0 = 0, t_p13 = 0, t_off = 0;
    run_arm("A5-on-def",  true,  false, false, &t_def);
    run_arm("A5-on-pos0", true,  true,  false, &t_p0);
    run_arm("A5-on-pos13", true, false, true,  &t_p13);
    run_arm("A5-off-def", false, false, false, &t_off);

    std::cout << "[A5] total: on-def=" << hex_of(t_def)
              << " on-pos0=" << hex_of(t_p0)
              << " on-pos13=" << hex_of(t_p13)
              << " off-def=" << hex_of(t_off) << std::endl;
    // ① 显式 pos_cls_denom=0 == 缺省（0=不设=缺省语义，位级同 ⇒ 无漂移）
    DEBUG_EXPECT_TRUE(t_p0 == t_def);
    // ② 固定 13 ≠ 缺省动态（本场景 num_pos≈7 ⇒ 分母不同 ⇒ 值必不同，键接线区分力）
    DEBUG_EXPECT_TRUE(t_p13 != t_def);
    // ③ neg 关闭改变总损失（负项从参与变为不参与 ⇒ 值必不同）
    DEBUG_EXPECT_TRUE(t_off != t_def);
    (void)t_p13;
}

// A6. block_order 双臂：同一 raw 值序列在 cls_first / reg_first 两种声明下各自对拍
//     （回归「reg 块偏移错位」类静默错值），并断言两臂损失不同（布局确实被区分消费）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, fdiff_block_order_two_arms) {
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();

    auto p_cls = mid_params();
    p_cls["block_order"] = std::string("cls_first");
    auto p_reg = mid_params();
    p_reg["block_order"] = std::string("reg_first");

    Yolov8Loss l_cls, l_reg;
    DEBUG_EXPECT_TRUE(l_cls.setup(p_cls).ok());
    DEBUG_EXPECT_TRUE(l_reg.setup(p_reg).ok());
    auto c1 = l_cls.compute(pred, target);
    auto c2 = l_reg.compute(pred, target);
    DEBUG_EXPECT_TRUE(c1.ok() && c2.ok());
    std::cout << "[A6] loss cls_first=" << hex_of(c1.value())
              << " reg_first=" << hex_of(c2.value()) << std::endl;
    DEBUG_EXPECT_TRUE(c1.value() != c2.value());   // 区分力：布局必须被真实消费

    fdiff_stateless("A6-cls_first", p_cls, pred, target, all_indices(), 1e-3f,
                    3e-3, 5e-3, 7.5e-3, 1e-1, /*reg_first=*/false);
    fdiff_stateless("A6-reg_first", p_reg, pred, target, all_indices(), 1e-3f,
                    3e-3, 5e-3, 7.5e-3, 1e-1, /*reg_first=*/true);
}

// A7. cqglw 阶段A（门关）抽样对拍：每元素用全新实例求值（状态机初始态恒同），
//     参考实例断言本轮确实处于阶段A
DEBUG_TEST_F(yolov8_loss_tgd_fixture, fdiff_phase_a_cqglw) {
    ensure_cqglw_registered();
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();
    auto params = mid_params("cqglw_taa");

    auto make_a = [&]() {
        auto l = std::make_unique<Yolov8Loss>();
        DEBUG_EXPECT_TRUE(l->setup(params).ok());
        return l;
    };
    auto pre_a = [](Yolov8Loss& l) {
        auto* cq = dynamic_cast<CqglwTaaAssigner*>(l.assigner().get());
        DEBUG_EXPECT_TRUE(cq != nullptr);
        if (cq) DEBUG_EXPECT_TRUE(!cq->in_phase_b());   // 本臂必须停在阶段A
    };
    fdiff_stateful("A7-phaseA", make_a, pre_a, pred, target,
                   stateful_sample_indices(), 1e-3f,
                   3e-3, 5e-3, 8.5e-2, 1.5e-1);   // 2026-10-05 重标：实测 max_pos=4.19e-2 ×2
}

// A8. cqglw 阶段B（门开）抽样对拍：低 cls logits 预热 16 轮把 ema 压破门限，
//     三路（解析/+h/−h）各自独立预热到同一状态后只求值一次
DEBUG_TEST_F(yolov8_loss_tgd_fixture, fdiff_phase_b_cqglw) {
    ensure_cqglw_registered();
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();
    const Tensor warm_pred = make_mid_pred(-4.0f);   // p≈0.018 ⇒ ema 快速跌破 0.5
    auto params = mid_params("cqglw_taa");

    // 预热可行性探针（一次性断言）
    {
        Yolov8Loss probe;
        DEBUG_EXPECT_TRUE(probe.setup(params).ok());
        warm_phase_b(probe, warm_pred, target, 16);
        auto* cq = dynamic_cast<CqglwTaaAssigner*>(probe.assigner().get());
        DEBUG_EXPECT_TRUE(cq != nullptr);
        if (cq) {
            DEBUG_EXPECT_TRUE(cq->in_phase_b());
            std::cout << "[A8] 预热后 ema=" << cq->ema_value()
                      << " phase_switch=" << cq->phase_switch_count() << std::endl;
        }
    }

    auto make_b = [&]() {
        auto l = std::make_unique<Yolov8Loss>();
        DEBUG_EXPECT_TRUE(l->setup(params).ok());
        warm_phase_b(*l, warm_pred, target, 16);
        return l;
    };
    auto pre_b = [](Yolov8Loss& l) {
        auto* cq = dynamic_cast<CqglwTaaAssigner*>(l.assigner().get());
        DEBUG_EXPECT_TRUE(cq != nullptr);
        if (cq) DEBUG_EXPECT_TRUE(cq->in_phase_b());   // 本臂必须已进阶段B
    };
    fdiff_stateful("A8-phaseB", make_b, pre_b, pred, target,
                   stateful_sample_indices(), 1e-3f,
                   3e-3, 5e-3, 2.8e-1, 1.5e-1);   // 2026-10-05 重标：实测 max_pos=1.37e-1 ×2
}

// A9. 三子项隔离：box 单开（cls=dfl=0）/ cls 单开 / dfl 单开 各自对拍，
//     并断言总损失恰等于被打开的那个分项（权重=1 ⇒ total==分项）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, fdiff_three_subloss_isolated) {
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();

    auto run = [&](const char* tag, float wb, float wc, float wd, float* total_out) {
        auto p = mid_params();
        p["box_weight"] = wb;
        p["cls_weight"] = wc;
        p["dfl_weight"] = wd;
        Yolov8Loss probe;
        DEBUG_EXPECT_TRUE(probe.setup(p).ok());
        auto c = probe.compute(pred, target);
        DEBUG_EXPECT_TRUE(c.ok());
        *total_out = c.value();
        return fdiff_stateless(tag, p, pred, target, all_indices(), 1e-3f,
                               3e-3, 5e-3, 7.5e-3, 1e-1);   // 2026-10-05 重标：实测 max_pos=3.63e-3 ×2
    };
    float t_box = 0, t_cls = 0, t_dfl = 0;
    run("A9-box", 1.0f, 0.0f, 0.0f, &t_box);
    run("A9-cls", 0.0f, 1.0f, 0.0f, &t_cls);
    run("A9-dfl", 0.0f, 0.0f, 1.0f, &t_dfl);

    // 分项读数（format_loss 取自各臂 probe …… 重新在对拍实例外读会互相覆盖，
    // 这里直接用独立实例复算分项做「total==分项」一致性断言）
    auto read_parts = [&](float wb, float wc, float wd) {
        auto p = mid_params();
        p["box_weight"] = wb; p["cls_weight"] = wc; p["dfl_weight"] = wd;
        Yolov8Loss l;
        DEBUG_EXPECT_TRUE(l.setup(p).ok());
        auto c = l.compute(pred, target);
        DEBUG_EXPECT_TRUE(c.ok());
        return l.format_loss();
    };
    const std::string f_box = read_parts(1.0f, 0.0f, 0.0f);
    const std::string f_cls = read_parts(0.0f, 1.0f, 0.0f);
    const std::string f_dfl = read_parts(0.0f, 0.0f, 1.0f);
    DEBUG_EXPECT_FLOAT_EQ(t_box, parse_sub_loss(f_box, "box="), 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(t_cls, parse_sub_loss(f_cls, "cls="), 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(t_dfl, parse_sub_loss(f_dfl, "dfl="), 1e-4f);
    // 三子项在本场景都应真实非零（正样本 ⇒ box/dfl>0；负项 ⇒ cls>0）
    DEBUG_EXPECT_TRUE(t_box > 0.0f);
    DEBUG_EXPECT_TRUE(t_cls > 0.0f);
    DEBUG_EXPECT_TRUE(t_dfl > 0.0f);
    std::cout << "[A9] box=" << t_box << " cls=" << t_cls << " dfl=" << t_dfl << std::endl;
}

// A10. neg_cls_denom 新键三态纳入对拍：缺省(-1 动态) / 0(回退÷na) / 13(固定)
//      —— 每态全量对拍（各态内部值/梯度同口径 ⇒ 差分应匹配），并断言三态损失互异
DEBUG_TEST_F(yolov8_loss_tgd_fixture, fdiff_neg_cls_denom_three_states) {
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();

    auto run = [&](const char* tag, int mode, float* total_out) {
        auto p = mid_params();
        if (mode == 1) p["neg_cls_denom"] = 0;
        if (mode == 2) p["neg_cls_denom"] = 13;
        Yolov8Loss probe;
        DEBUG_EXPECT_TRUE(probe.setup(p).ok());
        if (mode == 0) DEBUG_EXPECT_FLOAT_EQ(probe.neg_cls_denom(), -1.0f, 0.0f);
        if (mode == 1) DEBUG_EXPECT_FLOAT_EQ(probe.neg_cls_denom(), 0.0f, 0.0f);
        if (mode == 2) DEBUG_EXPECT_FLOAT_EQ(probe.neg_cls_denom(), 13.0f, 0.0f);
        auto c = probe.compute(pred, target);
        DEBUG_EXPECT_TRUE(c.ok());
        *total_out = c.value();
        return fdiff_stateless(tag, p, pred, target, all_indices(), 1e-3f,
                               3e-3, 5e-3, 7.5e-3, 1e-1);   // 2026-10-05 重标：实测 max_pos=3.63e-3 ×2
    };
    float t_def = 0, t_0 = 0, t_13 = 0;
    run("A10-def",  0, &t_def);
    run("A10-neg0", 1, &t_0);
    run("A10-neg13", 2, &t_13);
    std::cout << "[A10] total: def=" << hex_of(t_def)
              << " 0=" << hex_of(t_0) << " 13=" << hex_of(t_13) << std::endl;
    // 区分力：本场景 num_pos≈7（≠20≠13）⇒ 三态分母两两不同 ⇒ 值必互异
    DEBUG_EXPECT_TRUE(t_def != t_0);
    DEBUG_EXPECT_TRUE(t_def != t_13);
    DEBUG_EXPECT_TRUE(t_0 != t_13);
}

// ═════════════════════════════════════════════════════════════════════════════
// B 组：解析金标
// ═════════════════════════════════════════════════════════════════════════════

// B1. DFL 解码三分布金标：解码公式（读实现独立手算）decoded = Σ_j j·softmax(logit)_j，
//     双精度 softmax 重算对照：
//     ① 均匀（全 0）⇒ 精确 (reg_max−1)/2 = 7.5（1/16 为二进制精确分数）；
//     ② one-hot 锐峰 bin12（logit 30）≈ 12.0；
//     ③ 中等锐峰 bin5（logit 6，仍可见旁瓣）≈ 双精度手算值。
DEBUG_TEST_F(yolov8_loss_tgd_fixture, golden_dfl_decode_three_dists) {
    const int reg_max = 16;

    // 双精度独立手算（与实现同公式、不同精度路径）
    auto ref_decode = [&](const std::vector<float>& logits) {
        double mx = logits[0];
        for (double v : logits) mx = std::max(mx, v);
        double sum = 0.0, acc = 0.0;
        for (double v : logits) { const double e = std::exp(v - mx); sum += e; }
        for (int j = 0; j < reg_max; ++j) {
            const double e = std::exp(static_cast<double>(logits[j]) - mx);
            acc += static_cast<double>(j) * (e / sum);
        }
        return acc;
    };
    auto run_one = [&](const char* tag, const std::vector<float>& logits, double eps) {
        core::aligned_vector<float> dist(64, 0.0f);
        for (int c = 0; c < 4; ++c)
            for (int j = 0; j < reg_max; ++j) dist[static_cast<size_t>(c * reg_max + j)] = logits[j];
        auto out = operators::DetectHeadOperator::dfl_decode(dist, reg_max);
        const double expect = ref_decode(logits);
        std::cout << "[B1-" << tag << "] decoded=" << out[0]
                  << " ref=" << expect << std::endl;
        for (int c = 0; c < 4; ++c) {
            DEBUG_EXPECT_TRUE(std::fabs(static_cast<double>(out[c]) - expect) <= eps);
        }
        return out[0];
    };

    // ① 均匀：精确 7.5（eps=0 位级）
    std::vector<float> uni(reg_max, 0.0f);
    const float v_uni = run_one("uniform", uni, 0.0);
    DEBUG_EXPECT_TRUE(v_uni == 7.5f);
    // ② one-hot 锐峰 bin12：≈12（旁瓣 e^-30 可忽略）
    std::vector<float> onehot(reg_max, 0.0f);
    onehot[12] = 30.0f;
    const float v_oh = run_one("onehot12", onehot, 1e-4);
    DEBUG_EXPECT_TRUE(std::fabs(v_oh - 12.0f) < 1e-4f);
    // ③ 锐峰 bin5（logit 6，旁瓣可见）：与双精度手算对照
    std::vector<float> sharp(reg_max, 0.0f);
    sharp[5] = 6.0f;
    run_one("sharp5", sharp, 1e-5);
}

// B2. target [cls,l,t,r,b] 归一化 → 像素换算 + box 分项消费金标：
//     tg_echo 桩把 loss 端归一化后的 GT（×S_px=64）原样回显 —— 逐字段位级对照
//     target_data×64 的独立重算；再用均匀 reg（decode 精确 7.5）手算 CIoU 与
//     last_box_（format_loss box=）紧容差对拍，闭合「换算→CIoU 消费」整条链。
DEBUG_TEST_F(yolov8_loss_tgd_fixture, golden_target_norm_and_box_consumption) {
    ensure_tg_stubs_registered();
    // 均匀 reg：手算 decode=7.5 需要每坐标 16 bin 全 0 —— 单独构造均匀 reg pred
    std::vector<float> uni(kMidTotal, 0.0f);
    const auto B = mid_blocks();
    for (size_t s = 0; s < kMidScales.size(); ++s) {
        const int H = kMidScales[s].first, W = kMidScales[s].second;
        const auto& b = B[s];
        for (int h = 0; h < H; ++h)
            for (int w = 0; w < W; ++w) {
                const size_t rel = static_cast<size_t>(h) * W + w;
                uni[b.off + rel] = 1.0f;   // cls logit 与本用例 box 无关（t=soft 由桩定）
                // reg 全 0 ⇒ decode 每坐标精确 7.5
            }
    }
    const Tensor pred_uni({kMidTotal}, uni);
    // GT：归一化 [0.09,0.09,0.20,0.20]（含 anchor0 中心 (8,8) ⇒ 桩回显 + 正锚无 clamp）
    const Tensor target = make_target({0.0f, 0.09f, 0.09f, 0.20f, 0.20f});

    auto params = mid_params("tg_echo_stub");
    Yolov8Loss loss;
    DEBUG_EXPECT_TRUE(loss.setup(params).ok());
    auto c = loss.compute(pred_uni, target);
    DEBUG_EXPECT_TRUE(c.ok());
    DEBUG_EXPECT_TRUE(std::isfinite(c.value()));

    // ① 归一化换算位级金标：桩收到的 GT == target_data 字段 ×64（同式同序 ⇒ 位级同）
    auto* echo = dynamic_cast<StubEchoGt*>(loss.assigner().get());
    DEBUG_EXPECT_TRUE(echo != nullptr && echo->has_gt());
    if (echo && echo->has_gt()) {
        const training::Target g = echo->last_gt();
        const float exp_l = 0.09f * kMidSPx;
        const float exp_t = 0.09f * kMidSPx;
        const float exp_r = 0.20f * kMidSPx;
        const float exp_b = 0.20f * kMidSPx;
        DEBUG_EXPECT_TRUE(g.l == exp_l);   // 位级（实现 target_data[..]*S_px，S_px=64.0f）
        DEBUG_EXPECT_TRUE(g.t == exp_t);
        DEBUG_EXPECT_TRUE(g.r == exp_r);
        DEBUG_EXPECT_TRUE(g.b == exp_b);
        DEBUG_EXPECT_EQ(g.class_id, 0);
        std::cout << "[B2] GT 像素回显 ltrb=(" << g.l << "," << g.t << "," << g.r << "," << g.b
                  << ") hex_l=" << hex_of(g.l) << std::endl;
    }

    // ② box 分项消费金标：均匀 reg ⇒ decode=7.5 ⇒ pred 框 = anchor0 中心(8,8) ± 7.5×stride16
    //    手算 CIoU（复制实现公式独立计算）与 format_loss box= 对拍
    const float stride0 = kMidSPx / kMidScales[0].first;   // 16
    const float acx = (0 + 0.5f) * stride0;                // anchor0 中心 (8,8)
    const float acy = (0 + 0.5f) * stride0;
    const float dec = 7.5f;
    const float p_l = acx - dec * stride0, p_t = acy - dec * stride0;
    const float p_r = acx + dec * stride0, p_b = acy + dec * stride0;
    const training::Target g = echo ? echo->last_gt() : training::Target{-1, 0, 0, 0, 0};
    // 手算 CIoU（与 yolov8_loss.cpp ciou_forward 同式，独立求值）
    auto hand_ciou = [](float px, float py, float pw, float ph,
                        float tx, float ty, float tw, float th) {
        const float eps = 1e-7f;
        float px1 = px - pw / 2, py1 = py - ph / 2, px2 = px + pw / 2, py2 = py + ph / 2;
        float tx1 = tx - tw / 2, ty1 = ty - th / 2, tx2 = tx + tw / 2, ty2 = ty + th / 2;
        float ix1 = std::max(px1, tx1), iy1 = std::max(py1, ty1);
        float ix2 = std::min(px2, tx2), iy2 = std::min(py2, ty2);
        float inter = std::max(0.0f, ix2 - ix1) * std::max(0.0f, iy2 - iy1);
        float ap = std::max(pw * ph, eps), at = tw * th;
        float iou = inter / std::max(ap + at - inter, eps);
        float cx1 = std::min(px1, tx1), cy1 = std::min(py1, ty1);
        float cx2 = std::max(px2, tx2), cy2 = std::max(py2, ty2);
        float cd = (cx2 - cx1) * (cx2 - cx1) + (cy2 - cy1) * (cy2 - cy1);
        float d2 = (px - tx) * (px - tx) + (py - ty) * (py - ty);
        float v = 4.0f / (3.14159265f * 3.14159265f) *
                  std::pow(std::atan(tw / std::max(th, eps)) - std::atan(pw / std::max(ph, eps)), 2.0f);
        float alpha = v / std::max(1.0f - iou + v, eps);
        return 1.0f - (iou - d2 / std::max(cd, eps) - alpha * v);
    };
    const float pa_cx = (p_l + p_r) * 0.5f, pa_cy = (p_t + p_b) * 0.5f;
    const float pa_w = p_r - p_l, pa_h = p_b - p_t;
    const float ta_cx = (g.l + g.r) * 0.5f, ta_cy = (g.t + g.b) * 0.5f;
    const float ta_w = g.r - g.l, ta_h = g.b - g.t;
    const float expect_box = hand_ciou(pa_cx, pa_cy, pa_w, pa_h, ta_cx, ta_cy, ta_w, ta_h);
    const float got_box = parse_sub_loss(loss.format_loss(), "box=");
    std::cout << "[B2] box 手算=" << expect_box << " 实测=" << got_box
              << " | pred框=(" << p_l << "," << p_t << "," << p_r << "," << p_b << ")"
              << std::endl;
    DEBUG_EXPECT_TRUE(got_box > 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(got_box, expect_box, 1e-4f);
    // 正样本存在 ⇒ 桩路径 num_pos=1（format pos=1）
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(loss.format_loss(), "pos="), 1.0f, 0.0f);
}

// B3. 权重线性性：2×box_weight ⇒ 总损失增量恰为 box_weight×bl（cls/dfl 同理各一断言）；
//     分项 bl/cl/dl 本身与权重无关（format_loss），故期望值可独立构造
DEBUG_TEST_F(yolov8_loss_tgd_fixture, golden_weight_linearity) {
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();

    auto total_with = [&](float wb, float wc, float wd) {
        auto p = mid_params();
        p["box_weight"] = wb; p["cls_weight"] = wc; p["dfl_weight"] = wd;
        Yolov8Loss l;
        DEBUG_EXPECT_TRUE(l.setup(p).ok());
        auto c = l.compute(pred, target);
        DEBUG_EXPECT_TRUE(c.ok());
        return c.value();
    };
    // 基准：构造 7.5/0.5/1.5（与构造函数缺省一致，显式写死防缺省漂移）
    const float t1 = total_with(7.5f, 0.5f, 1.5f);
    // 分项读数（权重无关）
    Yolov8Loss ref;
    auto pr = mid_params();
    pr["box_weight"] = 7.5; pr["cls_weight"] = 0.5; pr["dfl_weight"] = 1.5;
    DEBUG_EXPECT_TRUE(ref.setup(pr).ok());
    DEBUG_EXPECT_TRUE(ref.compute(pred, target).ok());
    const std::string fmt = ref.format_loss();
    const float bl = parse_sub_loss(fmt, "box=");
    const float cl = parse_sub_loss(fmt, "cls=");
    const float dl = parse_sub_loss(fmt, "dfl=");
    DEBUG_EXPECT_TRUE(bl > 0.0f && cl > 0.0f && dl > 0.0f);

    // ① box×2：期望 = 2·wb·bl + wc·cl + wd·dl（独立 double 构造）
    const float t_box2 = total_with(15.0f, 0.5f, 1.5f);
    const double exp_box2 = 2.0 * 7.5 * bl + 0.5 * cl + 1.5 * dl;
    DEBUG_EXPECT_TRUE(std::fabs(static_cast<double>(t_box2) - exp_box2) <= 1e-4);
    DEBUG_EXPECT_TRUE(std::fabs(static_cast<double>(t_box2 - t1) - 7.5 * bl) <= 1e-4);
    DEBUG_EXPECT_TRUE(t_box2 != t1);   // 区分力

    // ② cls×2
    const float t_cls2 = total_with(7.5f, 1.0f, 1.5f);
    const double exp_cls2 = 7.5 * bl + 2.0 * 0.5 * cl + 1.5 * dl;
    DEBUG_EXPECT_TRUE(std::fabs(static_cast<double>(t_cls2) - exp_cls2) <= 1e-4);
    DEBUG_EXPECT_TRUE(t_cls2 != t1);

    // ③ dfl×2
    const float t_dfl2 = total_with(7.5f, 0.5f, 3.0f);
    const double exp_dfl2 = 7.5 * bl + 0.5 * cl + 2.0 * 1.5 * dl;
    DEBUG_EXPECT_TRUE(std::fabs(static_cast<double>(t_dfl2) - exp_dfl2) <= 1e-4);
    DEBUG_EXPECT_TRUE(t_dfl2 != t1);

    std::cout << std::setprecision(9)
              << "[B3] t1=" << t1 << " box2=" << t_box2 << " cls2=" << t_cls2
              << " dfl2=" << t_dfl2 << " | bl=" << bl << " cl=" << cl << " dl=" << dl
              << std::endl;
}

// B4. format_loss 三子项齐全且与加权总和一致 + serialize_config 序列化检查
//     （随②回环语义变更：serialize_config 定位改为「配置回环」——补齐全部白名单
//      运行键与非分母运行键；原「neg/pos_cls_denom 不进 JSON」反向钉子翻红，
//      改为正向键值断言 + serialize→parse→setup→serialize 回环一致性验证）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, output_format_and_serialize) {
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();
    Yolov8Loss loss;
    DEBUG_EXPECT_TRUE(loss.setup(mid_params()).ok());
    auto c = loss.compute(pred, target);
    DEBUG_EXPECT_TRUE(c.ok());

    const std::string fmt = loss.format_loss();
    DEBUG_EXPECT_TRUE(fmt.find("box=") != std::string::npos);
    DEBUG_EXPECT_TRUE(fmt.find("cls=") != std::string::npos);
    DEBUG_EXPECT_TRUE(fmt.find("dfl=") != std::string::npos);
    DEBUG_EXPECT_TRUE(fmt.find("pos=") != std::string::npos);
    // 三子项与总损失的加权和一致（std::to_string 6 位小数 ⇒ 容差 1e-4）
    const float bl = parse_sub_loss(fmt, "box=");
    const float cl = parse_sub_loss(fmt, "cls=");
    const float dl = parse_sub_loss(fmt, "dfl=");
    const double weighted = 7.5 * bl + 0.5 * cl + 1.5 * dl;
    DEBUG_EXPECT_TRUE(std::fabs(weighted - static_cast<double>(c.value())) <= 1e-4);
    // 连续两次 format_loss 稳定
    DEBUG_EXPECT_TRUE(loss.format_loss() == fmt);

    // serialize_config —— 核心六键（写法/顺序不变）
    auto ser = loss.serialize_config();
    DEBUG_EXPECT_TRUE(ser.ok());
    const std::string json = ser.value();
    DEBUG_EXPECT_TRUE(json.front() == '{' && json.back() == '}');
    DEBUG_EXPECT_TRUE(json.find("\"type\":\"yolov8\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"box_weight\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"cls_weight\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"dfl_weight\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"num_classes\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"reg_max\"") != std::string::npos);
    // 随②回环语义变更：非分母运行键 + 白名单成员键全部序列化（原 npos 反向钉子翻红）
    // 白名单 22 键（原 18 + denom_scope→19，2026-10-07 R2 +2：stage_a_score_ema/
    // conflict_rule→21，本轮 +1：min_pos_iou→22——仅计数口径更新，数值金标不动）：
    // 成员键四键 = cls_monitor_interval/
    // pos_cls_denom/neg_cls_denom/denom_scope，均写当前生效值
    DEBUG_EXPECT_TRUE(json.find("\"cls_loss_on_negatives\":true") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"block_order\":\"cls_first\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"assigner_type\":\"task_aligned\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"cls_monitor_interval\":0") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"pos_cls_denom\":0") != std::string::npos);
    // neg 缺省态原值 -1 照写，回环 setup 后行为等价（读回处 v<0 → 保 -1）
    DEBUG_EXPECT_TRUE(json.find("\"neg_cls_denom\":-1") != std::string::npos);
    // denom_scope（白名单 22 键末键）缺省态 "sample" 照写（非法值拒收保 sample 的缺省语义）
    DEBUG_EXPECT_TRUE(json.find("\"denom_scope\":\"sample\"") != std::string::npos);
    // R2 两新键（map-only 有才写）：本例未注入 → 缺省不出现（缺省位级行为不变的正向钉子）
    DEBUG_EXPECT_TRUE(json.find("\"stage_a_score_ema\"") == std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"conflict_rule\"") == std::string::npos);
    std::cout << "[B4] json=" << json << std::endl;

    // ── 回环验证（随②回环语义变更）：serialize → parse → 重新 setup → serialize ──
    // 二次序列化与一次逐字节一致 = 全部序列化键都能被 setup 消费且落回当前生效值
    auto round_params = parse_loss_json_flat(json);
    DEBUG_EXPECT_TRUE(round_params.count("neg_cls_denom") == 1);
    DEBUG_EXPECT_TRUE(round_params.count("pos_cls_denom") == 1);
    DEBUG_EXPECT_TRUE(round_params.count("assigner_type") == 1);
    DEBUG_EXPECT_TRUE(round_params.count("denom_scope") == 1);
    Yolov8Loss loss2;
    DEBUG_EXPECT_TRUE(loss2.setup(round_params).ok());
    auto ser2 = loss2.serialize_config();
    DEBUG_EXPECT_TRUE(ser2.ok());
    DEBUG_EXPECT_TRUE(ser2.value() == json);
    // 成员读回位级一致
    DEBUG_EXPECT_FLOAT_EQ(loss2.neg_cls_denom(), loss.neg_cls_denom(), 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(loss2.pos_cls_denom(), loss.pos_cls_denom(), 0.0f);
    DEBUG_EXPECT_EQ(loss2.cls_monitor_interval(), loss.cls_monitor_interval());
    DEBUG_EXPECT_EQ(loss2.cls_loss_on_negatives(), loss.cls_loss_on_negatives());
    DEBUG_EXPECT_TRUE(loss2.assigner_type() == loss.assigner_type());
    DEBUG_EXPECT_TRUE(loss2.denom_scope() == loss.denom_scope());
    DEBUG_EXPECT_TRUE(loss2.denom_scope() == "sample");

    // ── R2 两新键非缺省回环（2026-10-07）：loss 不持有新键成员（map-only 透传，
    //    与 align_ema/soft_gamma 等 15+2 分配器键同款）——验证路径 = serialize
    //    字符串断言 + parse→重建→二次 serialize 逐字节一致（denom_scope 同款）
    //    + 分配器访问器读回（configure 真实生效的直接证据）──
    {
        ensure_cqglw_registered();
        auto p2 = mid_params("cqglw_taa");
        p2["stage_a_score_ema"] = 0.9;                 // double = JSON number 同型（read_float 兼容）
        p2["conflict_rule"] = std::string("iou");
        Yolov8Loss l3;
        DEBUG_EXPECT_TRUE(l3.setup(p2).ok());
        auto s3 = l3.serialize_config();
        DEBUG_EXPECT_TRUE(s3.ok());
        DEBUG_EXPECT_TRUE(s3.value().find("\"stage_a_score_ema\":0.9") != std::string::npos);
        DEBUG_EXPECT_TRUE(s3.value().find("\"conflict_rule\":\"iou\"") != std::string::npos);
        // 分配器访问器读回（白名单透传 → configure 生效）
        auto* cq3 = dynamic_cast<CqglwTaaAssigner*>(l3.assigner().get());
        DEBUG_EXPECT_TRUE(cq3 != nullptr);
        if (cq3) {
            DEBUG_EXPECT_FLOAT_EQ(cq3->stage_a_score_ema(), 0.9f, 1e-6f);
            DEBUG_EXPECT_STREQ(cq3->conflict_rule().c_str(), "iou");
        }
        // 回环：parse → 新实例 setup → serialize 逐字节一致 + 访问器读回
        auto rp = parse_loss_json_flat(s3.value());
        DEBUG_EXPECT_TRUE(rp.count("stage_a_score_ema") == 1);
        DEBUG_EXPECT_TRUE(rp.count("conflict_rule") == 1);
        Yolov8Loss l4;
        DEBUG_EXPECT_TRUE(l4.setup(rp).ok());
        auto s4 = l4.serialize_config();
        DEBUG_EXPECT_TRUE(s4.ok());
        DEBUG_EXPECT_TRUE(s4.value() == s3.value());
        auto* cq4 = dynamic_cast<CqglwTaaAssigner*>(l4.assigner().get());
        DEBUG_EXPECT_TRUE(cq4 != nullptr);
        if (cq4) {
            DEBUG_EXPECT_FLOAT_EQ(cq4->stage_a_score_ema(), 0.9f, 1e-6f);
            DEBUG_EXPECT_STREQ(cq4->conflict_rule().c_str(), "iou");
        }
        std::cout << "[B4-R2] json3=" << s3.value() << std::endl;
    }

    // ── min_pos_iou 回环（本轮 +1，2026-10-07）：map-only 透传同款——serialize
    //    字符串断言 + 分配器访问器读回（白名单透传 → configure 生效的直接证据）
    //    + parse→重建→二次 serialize 逐字节一致，末尾缺省反向钉子（未注入实例
    //    不出现该键，与上方 stage_a_score_ema/conflict_rule 同款）──
    //    值取 0.3（double 注入 = JSON number 同型）：map 存原始 double 0.3，
    //    ostringstream 默认精度（6 位有效数字）输出 "0.3"；parse 回 stod("0.3")
    //    = double 0.3 → 二次序列化同 token，逐字节可比。
    {
        ensure_cqglw_registered();
        auto pm = mid_params("cqglw_taa");
        pm["min_pos_iou"] = 0.3;                    // double = JSON number 同型
        Yolov8Loss l5;
        DEBUG_EXPECT_TRUE(l5.setup(pm).ok());
        auto s5 = l5.serialize_config();
        DEBUG_EXPECT_TRUE(s5.ok());
        DEBUG_EXPECT_TRUE(s5.value().find("\"min_pos_iou\":0.3") != std::string::npos);
        // 分配器访问器读回（白名单透传 → configure 生效）
        auto* cq5 = dynamic_cast<CqglwTaaAssigner*>(l5.assigner().get());
        DEBUG_EXPECT_TRUE(cq5 != nullptr);
        if (cq5) DEBUG_EXPECT_FLOAT_EQ(cq5->min_pos_iou(), 0.3f, 1e-6f);
        // 回环：parse → 新实例 setup → serialize 逐字节一致 + 访问器读回
        auto rpm = parse_loss_json_flat(s5.value());
        DEBUG_EXPECT_TRUE(rpm.count("min_pos_iou") == 1);
        Yolov8Loss l6;
        DEBUG_EXPECT_TRUE(l6.setup(rpm).ok());
        auto s6 = l6.serialize_config();
        DEBUG_EXPECT_TRUE(s6.ok());
        DEBUG_EXPECT_TRUE(s6.value() == s5.value());
        auto* cq6 = dynamic_cast<CqglwTaaAssigner*>(l6.assigner().get());
        DEBUG_EXPECT_TRUE(cq6 != nullptr);
        if (cq6) DEBUG_EXPECT_FLOAT_EQ(cq6->min_pos_iou(), 0.3f, 1e-6f);
        // 缺省反向钉子：未注入实例 serialize 不含 min_pos_iou（map-only 有才写）
        Yolov8Loss ldef;
        DEBUG_EXPECT_TRUE(ldef.setup(mid_params("cqglw_taa")).ok());
        auto sdef = ldef.serialize_config();
        DEBUG_EXPECT_TRUE(sdef.ok());
        DEBUG_EXPECT_TRUE(sdef.value().find("\"min_pos_iou\"") == std::string::npos);
        std::cout << "[B4-minpos] json5=" << s5.value() << std::endl;
    }
}

// B5. 批次日志窗口加权聚合（Σ分子/Σ分母）+ reset 清窗 + format_loss 末样本语义不动。
//     手算场景（全零 pred：cls logit=0 ⇒ p=0.5；reg 全 0 ⇒ 均匀分布 decode=7.5/坐标）：
//       tg_echo_stub 每个非空样本恒 anchor0 正（soft=1、w=1，其余 19 锚负）⇒
//       num_pos=1、wsum=1、neg_den=动态 max(1,1)=1；显式 pos_cls_denom=2 ⇒ pos_den=2
//       （制造「样本私有分母互不相同」，让 Σ/Σ 与任何逐样本均值口径可区分）。
//     三个样本连续 compute：A（GT [5.76,12.8]²px）、C（GT [19.2,38.4]²px）、
//     B（空 target [0,5] ⇒ 早退全零记录）。
//     手算式（裁决公式，全部独立于实现输出）：
//       box = (CIoU_A + CIoU_C)/(1+1)            ← 空记录 wsum=0 不入 Σ
//         CIoU = 1 − IoU + d²/cd（v=0：pred/GT 均正方形）；
//         c² = 240²+240² = 115200（GT 均含于 pred 框 [-112,128]² ⇒ 外接= pred 框）；
//         A: IoU=49.5616/57600, d²=2·1.28²=3.2768 ⇒ CIoU_A = 1−0.000832 = 0.999168
//         C: IoU=368.64/57600=0.0064, d²=2·20.8²=865.28 ⇒ CIoU_C = 1+128/115200
//            = 1.00111111…
//         box = 1 + (−0.000832 + 0.00111111)/2 = 1.00013955…
//       dfl = (4·ln16 + 4·ln16)/2 = 4·ln16      ← 均匀 softmax CE=ln16×4 坐标
//       cls = (2·ln2)/(2+2) + (2·19·ln2)/(1+1) = 19.5·ln2（正项 ÷Σpos_den=4、
//             负项 ÷Σneg_den=2；若错用「逐样本归一化再均值」= 19.5·ln2·(1/3+…) 不同）
//       total = 7.5·box + 0.5·cls + 1.5·dfl
//       pos = (1+1+0)/3、negHi = (19+19+0)/3、negMax = (0.5+0.5+0)/3（算术均值）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, batch_report_window_weighted_mean) {
    ensure_tg_stubs_registered();
    // 全零 pred：cls logit 0 ⇒ p=0.5；reg 全 0 ⇒ decode 每坐标 7.5（B2 同款推论）
    const Tensor pred({kMidTotal}, std::vector<float>(kMidTotal, 0.0f));
    const Tensor tgt_a = make_target({0.0f, 0.09f, 0.09f, 0.20f, 0.20f});   // ×64 → [5.76,12.8]²
    const Tensor tgt_c = make_target({0.0f, 0.30f, 0.30f, 0.60f, 0.60f});   // ×64 → [19.2,38.4]²
    const Tensor tgt_b({0, 5}, {});   // 空 target：compute 早退全零记录

    Yolov8Loss loss;
    auto p = mid_params("tg_echo_stub");
    p["pos_cls_denom"] = 2;   // 固定正锚分母（样本私有 pos_den=2，与 wsum=1/neg_den=1 互异；int 读回先例 C3）
    DEBUG_EXPECT_TRUE(loss.setup(p).ok());
    DEBUG_EXPECT_TRUE(loss.compute(pred, tgt_a).ok());
    DEBUG_EXPECT_TRUE(loss.compute(pred, tgt_c).ok());
    // format_loss 末样本（=C）快照：box 应 = 手算 CIoU_C（末样本语义，非聚合值）
    const float fmt_c_box = parse_sub_loss(loss.format_loss(), "box=");
    DEBUG_EXPECT_TRUE(loss.compute(pred, tgt_b).ok());
    const std::string fmt_last = loss.format_loss();   // 末样本=空 ⇒ 全零

    // ── 手算 CIoU（与实现 ciou_forward 同式独立求值；B2 已验证该式）──
    auto hand_ciou = [](float px, float py, float pw, float ph,
                        float tx, float ty, float tw, float th) {
        const float eps = 1e-7f;
        float px1 = px - pw / 2, py1 = py - ph / 2, px2 = px + pw / 2, py2 = py + ph / 2;
        float tx1 = tx - tw / 2, ty1 = ty - th / 2, tx2 = tx + tw / 2, ty2 = ty + th / 2;
        float ix1 = std::max(px1, tx1), iy1 = std::max(py1, ty1);
        float ix2 = std::min(px2, tx2), iy2 = std::min(py2, ty2);
        float inter = std::max(0.0f, ix2 - ix1) * std::max(0.0f, iy2 - iy1);
        float ap = std::max(pw * ph, eps), at = tw * th;
        float iou = inter / std::max(ap + at - inter, eps);
        float cx1 = std::min(px1, tx1), cy1 = std::min(py1, ty1);
        float cx2 = std::max(px2, tx2), cy2 = std::max(py2, ty2);
        float cd = (cx2 - cx1) * (cx2 - cx1) + (cy2 - cy1) * (cy2 - cy1);
        float d2 = (px - tx) * (px - tx) + (py - ty) * (py - ty);
        float v = 4.0f / (3.14159265f * 3.14159265f) *
                  std::pow(std::atan(tw / std::max(th, eps)) - std::atan(pw / std::max(ph, eps)), 2.0f);
        float alpha = v / std::max(1.0f - iou + v, eps);
        return 1.0f - (iou - d2 / std::max(cd, eps) - alpha * v);
    };
    // pred 框 = anchor0 中心(8,8) ± 7.5×stride16 ⇒ [-112,128]²（cx=8, w=h=240）
    const double hand_a = hand_ciou(8.0f, 8.0f, 240.0f, 240.0f,
                                    9.28f, 9.28f, 7.04f, 7.04f);    // GT_A 中心/边长
    const double hand_c = hand_ciou(8.0f, 8.0f, 240.0f, 240.0f,
                                    28.8f, 28.8f, 19.2f, 19.2f);    // GT_C 中心/边长
    // 独立手算锚点（上式注释的精确值；lambda 只是同式复核）
    DEBUG_EXPECT_FLOAT_EQ(static_cast<float>(hand_a), 0.999168f, 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(static_cast<float>(hand_c), 1.0011111f, 1e-4f);

    const double ln2 = std::log(2.0), ln16 = std::log(16.0);
    const double exp_box = (hand_a + hand_c) / 2.0;             // Σbox_num/Σwsum = /2
    const double exp_dfl = 4.0 * ln16;                          // Σdfl_num/Σwsum
    const double exp_cls = (2.0 * ln2) / 4.0 + (2.0 * 19.0 * ln2) / 2.0;  // 19.5·ln2
    const double exp_total = 7.5 * exp_box + 0.5 * exp_cls + 1.5 * exp_dfl;
    const double exp_pos = 2.0 / 3.0, exp_hi = 38.0 / 3.0, exp_nmax = 1.0 / 3.0;

    const std::string batch = loss.format_loss_batch();
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(batch, "box="),  static_cast<float>(exp_box),  1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(batch, "cls="),  static_cast<float>(exp_cls),  1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(batch, "dfl="),  static_cast<float>(exp_dfl),  1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(batch, "loss "), static_cast<float>(exp_total), 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(batch, "pos="),    static_cast<float>(exp_pos), 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(batch, "negHi="),  static_cast<float>(exp_hi),  1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(batch, "negMax="), static_cast<float>(exp_nmax), 1e-4f);
    std::cout << std::setprecision(9)
              << "[B5] batch=" << batch
              << " | exp box=" << exp_box << " cls=" << exp_cls << " dfl=" << exp_dfl
              << " total=" << exp_total << " pos=" << exp_pos
              << " negHi=" << exp_hi << " negMax=" << exp_nmax << std::endl;

    // ① format_loss 末样本语义未变：C 快照 = 手算 CIoU_C（≠窗口聚合值，1e-4 档可区分）
    DEBUG_EXPECT_FLOAT_EQ(fmt_c_box, static_cast<float>(hand_c), 1e-4f);
    // 空样本早退末样本全零（box/pos/negMax 三键抽查）
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(fmt_last, "box="), 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(fmt_last, "pos="), 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(fmt_last, "negMax="), 0.0f, 0.0f);
    // ② 新窗口 API 不碰 format_loss（读窗口前后末样本文本逐字节一致）
    DEBUG_EXPECT_TRUE(loss.format_loss() == fmt_last);
    (void)loss.format_loss_batch();
    DEBUG_EXPECT_TRUE(loss.format_loss() == fmt_last);

    // ③ 红线：gradient（两遍协议 pass2 / sample 口径双调）绝不入窗
    const std::string batch_before_grad = loss.format_loss_batch();
    auto g = loss.gradient(pred, tgt_a);
    DEBUG_EXPECT_TRUE(g.ok());
    DEBUG_EXPECT_TRUE(loss.format_loss_batch() == batch_before_grad);

    // ④ reset 清窗：聚合全零精确文本；format_loss 依旧不动
    const std::string f_before_reset = loss.format_loss();
    loss.reset_loss_report_window();
    DEBUG_EXPECT_TRUE(loss.format_loss_batch() ==
                      "loss 0.000000 (box=0.000000 cls=0.000000 dfl=0.000000 "
                      "pos=0.000000 negHi=0.000000 negMax=0.000000)");
    DEBUG_EXPECT_TRUE(loss.format_loss() == f_before_reset);
    // ④b 打印回退判据：reset 后窗口必空 —— 手算依据 report_window_.clear() 使
    //     size()==0 ⇒ has_loss_report_window()=!empty()==false（trainer 据此选
    //     format_loss()）；format_loss_batch() 仍返回上方精确全零文本（API 语义
    //     不改，上方 ④ 断言即锁定，此处引用不复抄）
    DEBUG_EXPECT_TRUE(!loss.has_loss_report_window());

    // ⑤ 清窗后再入一条：box 恢复为单样本 CIoU_A、pos 均值=1（证明确实从零起算）
    DEBUG_EXPECT_TRUE(loss.compute(pred, tgt_a).ok());
    const std::string batch_refill = loss.format_loss_batch();
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(batch_refill, "box="),
                          static_cast<float>(hand_a), 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(batch_refill, "pos="), 1.0f, 0.0f);
    // ⑤b 一次 compute 后窗口非空 —— 手算依据：compute 非 eval 路径 push_loss_report
    //     恰追加 1 条记录 ⇒ size()==1 ⇒ has_loss_report_window()==true（trainer 据此
    //     选 format_loss_batch()；与 ④b 合起来构成回退判据的两态）
    DEBUG_EXPECT_TRUE(loss.has_loss_report_window());
}

// ═════════════════════════════════════════════════════════════════════════════
// C 组：setup 守卫
// ═════════════════════════════════════════════════════════════════════════════

// C1. 权重三类型读取：double/float/int 全部生效（serialize 读回）——
//     随修复①变更：read_float 补 int 分支（与 cls_monitor_interval/pos_cls_denom/
//     neg_cls_denom 读回口径对齐），原「int 被吞保持缺省 1.5」钉子翻红，改为生效断言
DEBUG_TEST_F(yolov8_loss_tgd_fixture, setup_weight_type_double_float_int) {
    // ① double：box_weight=10.5 生效
    {
        Yolov8Loss l;
        std::map<std::string, std::any> p;
        p["box_weight"] = 10.5;   // int? 不——字面量 double
        DEBUG_EXPECT_TRUE(l.setup(p).ok());
        auto j = l.serialize_config();
        DEBUG_EXPECT_TRUE(j.ok());
        DEBUG_EXPECT_TRUE(j.value().find("\"box_weight\":10.5") != std::string::npos);
    }
    // ② float：cls_weight=2.5f 生效
    {
        Yolov8Loss l;
        std::map<std::string, std::any> p;
        p["cls_weight"] = 2.5f;
        DEBUG_EXPECT_TRUE(l.setup(p).ok());
        auto j = l.serialize_config();
        DEBUG_EXPECT_TRUE(j.ok());
        DEBUG_EXPECT_TRUE(j.value().find("\"cls_weight\":2.5") != std::string::npos);
    }
    // ③ int：dfl_weight=3（int）—— 随修复①生效：读回 3（不再被 catch 吞掉保持 1.5）
    {
        Yolov8Loss l;
        std::map<std::string, std::any> p;
        p["dfl_weight"] = 3;      // int 类型
        DEBUG_EXPECT_TRUE(l.setup(p).ok());
        auto j = l.serialize_config();
        DEBUG_EXPECT_TRUE(j.ok());
        const std::string json = j.value();
        // 精确钉 "3,"（防 "3.x" 前缀误匹配；后随 num_classes 键）
        DEBUG_EXPECT_TRUE(json.find("\"dfl_weight\":3,\"num_classes\"") != std::string::npos);
        DEBUG_EXPECT_TRUE(json.find("\"dfl_weight\":1.5") == std::string::npos);
        std::cout << "[C1] int 权重生效 json=" << json << std::endl;
    }
}

// C2. block_order 非法值回退 cls_first：非法声明的损失必须与显式 cls_first 位级一致，
//     且与 reg_first 不同（回退真实发生且布局语义被消费）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, setup_block_order_invalid_fallback) {
    // 单尺度 {1,1} ⇒ 恰 1 anchor、65 元素（S_px=32、stride=32、中心 (16,16)）
    auto base = []() {
        std::map<std::string, std::any> p;
        p["num_classes"] = 1;
        p["reg_max"] = 16;
        p["scale_sizes"] = std::vector<std::pair<int, int>>{{1, 1}};
        p["assigner_type"] = std::string("task_aligned");
        return p;
    };
    std::vector<float> d(65, 0.0f);
    for (size_t i = 0; i < d.size(); ++i) d[i] = 0.3f * std::sin(static_cast<float>(i));
    const Tensor pred({65}, d);
    const Tensor target({1, 5}, {0.0f, 0.2f, 0.2f, 0.8f, 0.8f});

    auto run = [&](const char* order) {
        auto p = base();
        p["block_order"] = std::string(order);
        Yolov8Loss l;
        DEBUG_EXPECT_TRUE(l.setup(p).ok());
        auto c = l.compute(pred, target);
        DEBUG_EXPECT_TRUE(c.ok());
        return c.value();
    };
    const float v_bogus = run("totally_bogus_order");
    const float v_cls = run("cls_first");
    const float v_reg = run("reg_first");
    std::cout << "[C2] bogus=" << hex_of(v_bogus) << " cls=" << hex_of(v_cls)
              << " reg=" << hex_of(v_reg) << std::endl;
    DEBUG_EXPECT_TRUE(v_bogus == v_cls);   // 非法 ⇒ 回退 cls_first（位级）
    DEBUG_EXPECT_TRUE(v_cls != v_reg);     // 区分力：布局被真实消费
}

// C3. 三个负值守卫：pos_cls_denom<0 → 拒收保 0；cls_monitor_interval<0 → 保 0；
//     neg_cls_denom<0 → 拒收保缺省 -1（同一次 setup 注入负值前先置非缺省值，
//     证明「拒收」不是靠与缺省相同蒙混过关）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, setup_negative_guards_three_keys) {
    Yolov8Loss l;
    // ① 先置三个非缺省正值
    std::map<std::string, std::any> p1;
    p1["pos_cls_denom"] = 13;
    p1["cls_monitor_interval"] = 7;
    p1["neg_cls_denom"] = 13;
    DEBUG_EXPECT_TRUE(l.setup(p1).ok());
    DEBUG_EXPECT_FLOAT_EQ(l.pos_cls_denom(), 13.0f, 0.0f);
    DEBUG_EXPECT_EQ(l.cls_monitor_interval(), 7);
    DEBUG_EXPECT_FLOAT_EQ(l.neg_cls_denom(), 13.0f, 0.0f);

    // ② 注入负值 → 各自拒收目标
    std::map<std::string, std::any> p2;
    p2["pos_cls_denom"] = -5;
    p2["cls_monitor_interval"] = -3;
    p2["neg_cls_denom"] = -5;
    DEBUG_EXPECT_TRUE(l.setup(p2).ok());
    DEBUG_EXPECT_FLOAT_EQ(l.pos_cls_denom(), 0.0f, 0.0f);      // 拒收保 0（非保 13）
    DEBUG_EXPECT_EQ(l.cls_monitor_interval(), 0);              // 拒收保 0（非保 7）
    DEBUG_EXPECT_FLOAT_EQ(l.neg_cls_denom(), -1.0f, 0.0f);     // 拒收保缺省 -1（非保 13）
    std::cout << "[C3] 守卫后 pos=" << l.pos_cls_denom()
              << " monitor=" << l.cls_monitor_interval()
              << " neg=" << l.neg_cls_denom() << std::endl;
}

// C4. 分配器未注册（type 传不存在名）→ 不崩溃、回退当前分配器（构造默认
//     task_aligned）、行为可用（compute 有限）；请求类型字符串照常累积读回
DEBUG_TEST_F(yolov8_loss_tgd_fixture, setup_unregistered_assigner_fallback) {
    auto p = mid_params();
    p["assigner_type"] = std::string("tg_never_registered_xyz");
    Yolov8Loss l;
    auto st = l.setup(p);
    DEBUG_EXPECT_TRUE(st.ok());                       // setup 本身不失败（仅告警）
    DEBUG_EXPECT_STREQ(l.assigner_type().c_str(), "tg_never_registered_xyz");  // 请求保留
    DEBUG_EXPECT_TRUE(static_cast<bool>(l.assigner()));
    if (l.assigner()) {
        // 实际实例回退为构造默认 task_aligned（≠ 请求 ⇒ 回退真实发生）
        DEBUG_EXPECT_STREQ(l.assigner()->type().c_str(), "task_aligned");
    }
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();
    auto c = l.compute(pred, target);
    DEBUG_EXPECT_TRUE(c.ok());
    DEBUG_EXPECT_TRUE(std::isfinite(c.value()));
    auto g = l.gradient(pred, target);
    DEBUG_EXPECT_TRUE(g.ok());
    DEBUG_EXPECT_EQ(g.value().size(), pred.size());
    std::cout << "[C4] 请求=" << l.assigner_type() << " 实际="
              << (l.assigner() ? l.assigner()->type() : std::string("<空>")) << std::endl;
}

// C5. 二次 setup 保留两连：① 缺 assigner_type → 类型保留（用 tg_allneg 桩名，
//     与内建默认 cqglw_taa 不同 ⇒ 有区分力）；② 缺 neg_cls_denom → 旧值 13 保留
//     （白名单累积；紧接 C3 的负值注入用例，此处置 13 为正路径）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, setup_second_call_keeps_type_and_denom) {
    ensure_tg_stubs_registered();
    Yolov8Loss l;
    std::map<std::string, std::any> p1;
    p1["num_classes"] = 1;
    p1["reg_max"] = 16;
    p1["scale_sizes"] = kMidScales;
    p1["assigner_type"] = std::string("tg_allneg_stub");
    p1["neg_cls_denom"] = 13;
    DEBUG_EXPECT_TRUE(l.setup(p1).ok());
    DEBUG_EXPECT_STREQ(l.assigner_type().c_str(), "tg_allneg_stub");
    DEBUG_EXPECT_FLOAT_EQ(l.neg_cls_denom(), 13.0f, 0.0f);

    // 二次 setup：完全空参数（模拟 run() 期无显式覆盖的注入）
    std::map<std::string, std::any> p2;
    DEBUG_EXPECT_TRUE(l.setup(p2).ok());
    DEBUG_EXPECT_STREQ(l.assigner_type().c_str(), "tg_allneg_stub");   // 类型不丢
    if (l.assigner()) DEBUG_EXPECT_STREQ(l.assigner()->type().c_str(), "tg_allneg_stub");
    DEBUG_EXPECT_FLOAT_EQ(l.neg_cls_denom(), 13.0f, 0.0f);             // 白名单键不丢

    // 三次 setup：只带无关键，两个保留量仍不动
    std::map<std::string, std::any> p3;
    p3["cls_monitor_interval"] = 4;
    DEBUG_EXPECT_TRUE(l.setup(p3).ok());
    DEBUG_EXPECT_STREQ(l.assigner_type().c_str(), "tg_allneg_stub");
    DEBUG_EXPECT_FLOAT_EQ(l.neg_cls_denom(), 13.0f, 0.0f);
    DEBUG_EXPECT_EQ(l.cls_monitor_interval(), 4);
    std::cout << "[C5] 二次 setup 后 type=" << l.assigner_type()
              << " neg_cls_denom=" << l.neg_cls_denom() << std::endl;
}

// C6. setup 后分配缓存失效：compute 写缓存 → setup（空参）→ last_train_assign()
//     置空，且随后的 gradient 不再命中旧缓存而是重新 assign（invoke +1）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, setup_invalidates_assign_cache) {
    auto p = mid_params();
    Yolov8Loss l;
    DEBUG_EXPECT_TRUE(l.setup(p).ok());
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();

    auto c = l.compute(pred, target);
    DEBUG_EXPECT_TRUE(c.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_invoke_count()), 1);
    DEBUG_EXPECT_TRUE(l.last_train_assign() != nullptr);   // compute 后缓存有效

    DEBUG_EXPECT_TRUE(l.setup(p).ok());                    // 二次 setup（陈旧缓存禁用）
    DEBUG_EXPECT_TRUE(l.last_train_assign() == nullptr);   // 置空

    auto g = l.gradient(pred, target);                     // 缓存未写过 ⇒ 独立 assign
    DEBUG_EXPECT_TRUE(g.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_invoke_count()), 2);
    DEBUG_EXPECT_TRUE(l.last_train_assign() == nullptr);   // gradient 不写缓存，仍空
    std::cout << "[C6] setup 后 gradient 重分配 invoke=" << l.assign_invoke_count() << std::endl;
}

// ═════════════════════════════════════════════════════════════════════════════
// D 组：R2a/R2b 缓存生命周期（「同 target 跨步不切」由专项 S2 用例承担，见文末）
// ═════════════════════════════════════════════════════════════════════════════

// D1. compute→gradient 配对恰 +1、连续两对 +2（R2a 单次分配；修复前配对为 +2）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, r2a_pair_assign_count) {
    Yolov8Loss l;
    DEBUG_EXPECT_TRUE(l.setup(mid_params()).ok());
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();

    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_invoke_count()), 0);
    DEBUG_EXPECT_TRUE(l.compute(pred, target).ok());
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_invoke_count()), 1);   // compute 恰 1
    DEBUG_EXPECT_TRUE(l.gradient(pred, target).ok());
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_invoke_count()), 1);   // 缓存命中不重复 assign
    // 第二对
    DEBUG_EXPECT_TRUE(l.compute(pred, target).ok());
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_invoke_count()), 2);
    DEBUG_EXPECT_TRUE(l.gradient(pred, target).ok());
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_invoke_count()), 2);   // 连续两对 ⇒ +2
    std::cout << "[D1] 两对后 invoke=" << l.assign_invoke_count() << std::endl;
}

// D2. gradient 消费后 last_train_assign()==nullptr；且缓存保存的是防御 resize 之前
//     的副本（task_aligned 不填 target_weights ⇒ 空数组）—— 消费端语义「空→1.0」，
//     按空读取防越界（已知坑登记，不构造越界读）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, r2a_cache_consumed_then_null) {
    Yolov8Loss l;
    DEBUG_EXPECT_TRUE(l.setup(mid_params()).ok());
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();

    DEBUG_EXPECT_TRUE(l.compute(pred, target).ok());
    const training::AssignerResult* res = l.last_train_assign();
    DEBUG_EXPECT_TRUE(res != nullptr);
    if (res) {
        DEBUG_EXPECT_EQ(res->target_classes.size(), kMidAnchors);   // 已按 anchor 数填充
        // 已知坑：缓存是消费端 resize 之前的副本 —— task_aligned 未填 weights ⇒ 空
        DEBUG_EXPECT_TRUE(res->target_weights.empty());
        // 消费端语义自检：空 weights ⇒ 视为全 1.0（不按下标直读，防越界）
        double wsum = 0.0;
        for (size_t i = 0; i < res->target_classes.size(); ++i) {
            if (res->target_classes[i] >= 0) {
                const float w = (i < res->target_weights.size()) ? res->target_weights[i] : 1.0f;
                wsum += w;
            }
        }
        DEBUG_EXPECT_TRUE(wsum >= 1.0);   // 场景必有正样本 ⇒ Σw ≥ 1
    }
    DEBUG_EXPECT_TRUE(l.gradient(pred, target).ok());
    DEBUG_EXPECT_TRUE(l.last_train_assign() == nullptr);   // 一次性消费
    std::cout << "[D2] 消费后 last_train_assign=null ✓" << std::endl;
}

// D3. 换 target 内容（FNV-1a 指纹变）→ switch_sample_memory 切仓：
//     ① 换仓后 loss 与「干净实例直接算 B」位级相等（无跨样本污染）；
//     ② 换仓后活跃记忆是 B 自己的：A 的正样本锚（在 B 中为负）q_ema 归 0
//        （若指纹不触发换仓，该读数仍为 A 的记忆值 >0 ⇒ 必红）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, r2b_target_fingerprint_switch) {
    ensure_cqglw_registered();
    const Tensor pred = make_mid_pred();
    // A：左上 GT（正锚含 scale0 (8,8)/(8,24)/(24,8)/(24,24)、scale1 (16,16)）
    const Tensor targetA = make_target({0.0f, 0.1f, 0.1f, 0.5f, 0.5f});
    // B：右移 GT ⇒ A 的 (8,*)、(16,16) 正锚在 B 中为负样本
    const Tensor targetB = make_target({0.0f, 0.45f, 0.1f, 0.9f, 0.9f});

    // 喂 A 建记忆（2 对 compute→gradient）
    Yolov8Loss warm;
    DEBUG_EXPECT_TRUE(warm.setup(mid_params("cqglw_taa")).ok());
    for (int k = 0; k < 2; ++k) {
        DEBUG_EXPECT_TRUE(warm.compute(pred, targetA).ok());
        DEBUG_EXPECT_TRUE(warm.gradient(pred, targetA).ok());
    }
    auto* cq = dynamic_cast<CqglwTaaAssigner*>(warm.assigner().get());
    DEBUG_EXPECT_TRUE(cq != nullptr);
    if (!cq) return;
    // A 记忆前提：存在 q_ema>0 的锚（A 正锚）
    const size_t probeA = cls_index(0, 0, 0, false);   // scale0 (8,8) 在 A 中为正
    DEBUG_EXPECT_TRUE(cq->q_ema_at(probeA) > 0.0f);

    // 换 B：指纹变 ⇒ 切到 B 自己的记忆仓（B 首访开仓为空）
    auto b1 = warm.compute(pred, targetB);
    DEBUG_EXPECT_TRUE(b1.ok());
    // ② 换仓证据：A 正锚在 B 记忆中从未正样本化 ⇒ q_ema[probeA] 精确 0
    DEBUG_EXPECT_TRUE(cq->q_ema_at(probeA) == 0.0f);

    // ① 干净对照：全新实例直接算 B —— 位级相等
    Yolov8Loss fresh;
    DEBUG_EXPECT_TRUE(fresh.setup(mid_params("cqglw_taa")).ok());
    auto b2 = fresh.compute(pred, targetB);
    DEBUG_EXPECT_TRUE(b2.ok());
    std::cout << "[D3] lossB afterA=" << b1.value() << " (" << hex_of(b1.value())
              << ") cleanB=" << b2.value() << " (" << hex_of(b2.value())
              << ") q_ema[probeA]=" << cq->q_ema_at(probeA) << std::endl;
    DEBUG_EXPECT_TRUE(b1.value() == b2.value());
    // q 全列位级对照（换仓后 B 记忆 == 干净 B 记忆）
    Yolov8Loss fresh2;
    DEBUG_EXPECT_TRUE(fresh2.setup(mid_params("cqglw_taa")).ok());
    DEBUG_EXPECT_TRUE(fresh2.compute(pred, targetB).ok());
    auto* cq_f = dynamic_cast<CqglwTaaAssigner*>(fresh2.assigner().get());
    if (cq_f) {
        size_t mism = 0;
        for (size_t i = 0; i < kMidAnchors; ++i)
            if (cq->q_ema_at(i) != cq_f->q_ema_at(i)) ++mism;
        DEBUG_EXPECT_EQ(static_cast<int>(mism), 0);
        std::cout << "[D3] q_ema 全列 mismatch=" << mism << std::endl;
    }
}

// ═════════════════════════════════════════════════════════════════════════════
// E 组：eval 只读
// ═════════════════════════════════════════════════════════════════════════════

// E1. 评估只读全冻结（训练预热后切 eval）：assign_invoke_count 不增、ema_value/
//     q_ema/phase_switch 不变、last_train_assign 保持空（eval 不写缓存）、
//     eval_mode() 读回；退出 eval 后训练路径恢复推进（+1）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, eval_readonly_frozen_warmed) {
    ensure_cqglw_registered();
    Yolov8Loss l;
    DEBUG_EXPECT_TRUE(l.setup(mid_params("cqglw_taa")).ok());
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();

    // 训练预热 2 对（推进状态机 + 建记忆 + 消费掉缓存）
    for (int k = 0; k < 2; ++k) {
        DEBUG_EXPECT_TRUE(l.compute(pred, target).ok());
        DEBUG_EXPECT_TRUE(l.gradient(pred, target).ok());
    }
    auto* cq = dynamic_cast<CqglwTaaAssigner*>(l.assigner().get());
    DEBUG_EXPECT_TRUE(cq != nullptr);
    if (!cq) return;
    const size_t probe = cls_index(0, 0, 0, false);
    DEBUG_EXPECT_TRUE(cq->q_ema_at(probe) > 0.0f);   // 记忆已建立（冻结可测）
    const size_t cnt0 = l.assign_invoke_count();
    const float ema0 = cq->ema_value();
    const float q0 = cq->q_ema_at(probe);
    const int ps0 = cq->phase_switch_count();
    const int pa0 = cq->phase_a_calls();
    DEBUG_EXPECT_TRUE(l.last_train_assign() == nullptr);   // 预热末尾 gradient 已消费

    // 切只读评估
    l.set_eval_mode(true);
    DEBUG_EXPECT_TRUE(l.eval_mode());
    auto e1 = l.compute(pred, target);
    DEBUG_EXPECT_TRUE(e1.ok());
    DEBUG_EXPECT_TRUE(std::isfinite(e1.value()));
    // 全冻结（任一变化 ⇒ 只读失效 ⇒ 红）
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_invoke_count()), static_cast<int>(cnt0));
    DEBUG_EXPECT_TRUE(cq->ema_value() == ema0);
    DEBUG_EXPECT_TRUE(cq->q_ema_at(probe) == q0);
    DEBUG_EXPECT_EQ(cq->phase_switch_count(), ps0);
    DEBUG_EXPECT_EQ(cq->phase_a_calls(), pa0);
    DEBUG_EXPECT_TRUE(l.last_train_assign() == nullptr);   // eval 不写训练缓存
    l.set_eval_mode(false);
    DEBUG_EXPECT_FALSE(l.eval_mode());

    // 退出后训练恢复推进
    DEBUG_EXPECT_TRUE(l.compute(pred, target).ok());
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_invoke_count()), static_cast<int>(cnt0 + 1));
    std::cout << "[E1] cnt0=" << cnt0 << " ema0=" << ema0 << " q0=" << hex_of(q0)
              << "（eval 全冻结 + 退出恢复）" << std::endl;
}

// E2. eval 下 assign 失败 → 只计 eval_assign_fail_count，不计 assign_fail_count
//     （compute+gradient 各走一次只读分配 ⇒ eval 计数 2、训练计数 0）；
//     切回训练路径后训练计数才开始增长、eval 计数冻结
DEBUG_TEST_F(yolov8_loss_tgd_fixture, eval_assign_fail_counts_eval_only) {
    ensure_tg_stubs_registered();
    Yolov8Loss l;
    auto p = mid_params("tg_fail_stub");
    DEBUG_EXPECT_TRUE(l.setup(p).ok());
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_fail_count()), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(l.eval_assign_fail_count()), 0);

    // ① 只读评估路径：compute + gradient 各一次失败
    l.set_eval_mode(true);
    auto c = l.compute(pred, target);
    DEBUG_EXPECT_TRUE(c.ok());                 // 失败降级全负，compute 仍返回有限值
    auto g = l.gradient(pred, target);
    DEBUG_EXPECT_TRUE(g.ok());
    l.set_eval_mode(false);
    DEBUG_EXPECT_EQ(static_cast<int>(l.eval_assign_fail_count()), 2);   // 两路各计一次，恰 2
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_fail_count()), 0);   // 训练计数零污染
    const size_t eval_fail_after_eval = l.eval_assign_fail_count();

    // ② 训练路径：一次失败 → 训练计数 +1，eval 计数冻结
    auto ct = l.compute(pred, target);
    DEBUG_EXPECT_TRUE(ct.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_fail_count()), 1);   // 恰 1（P2-2 改 >= 为 ==）
    DEBUG_EXPECT_EQ(l.eval_assign_fail_count(), eval_fail_after_eval);
    // 合计探针（= null0 + fail1 + eval_fail2 + zero_pos1，实测恰 4；P2-2 改 >=3 为 ==）
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_anomaly_total()), 4);
    std::cout << "[E2] assign_fail=" << l.assign_fail_count()
              << " eval_fail=" << l.eval_assign_fail_count()
              << " total=" << l.assign_anomaly_total() << std::endl;
}

// ═════════════════════════════════════════════════════════════════════════════
// F 组：异常计数与节拍（口径先读实现确认：
//   A 类——compute 与 gradient 两条路径各自独立观测 ⇒ 一次配对 +2；
//   B 类——compute assign 失败后仍写缓存，紧随的 gradient 缓存命中不重复计 ⇒ 配对 +1；
//   C 类——zero_pos 在两路径各自观测（头文件 getter 注释口径）⇒ 配对 +2。
//   三类均累计不复位。）
// ═════════════════════════════════════════════════════════════════════════════

// F1. A 类：assigner 为空 + GT 非空（注入方式：const_cast 清空成员分配器 ——
//     公开 API 无置空入口，指向的成员本体非 const ⇒ 合法；不改实现）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, anomaly_A_assigner_null_counted) {
    Yolov8Loss l;
    DEBUG_EXPECT_TRUE(l.setup(mid_params()).ok());
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();   // GT 非空

    // 注入：清空成员分配器（assigner() 返回成员 const 引用，原对象非 const）
    auto* sp = const_cast<std::shared_ptr<training::AssignerBase>*>(&l.assigner());
    sp->reset();
    DEBUG_EXPECT_TRUE(!l.assigner());

    // 配对 1：compute +1、gradient 各自路径 +1 ⇒ A=2，C（全负+GT 非空）同走两路 ⇒ C=2
    DEBUG_EXPECT_TRUE(l.compute(pred, target).ok());
    DEBUG_EXPECT_EQ(static_cast<int>(l.assigner_null_count()), 1);
    DEBUG_EXPECT_EQ(static_cast<int>(l.zero_pos_with_gt_count()), 1);
    DEBUG_EXPECT_TRUE(l.gradient(pred, target).ok());
    DEBUG_EXPECT_EQ(static_cast<int>(l.assigner_null_count()), 2);
    DEBUG_EXPECT_EQ(static_cast<int>(l.zero_pos_with_gt_count()), 2);
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_fail_count()), 0);       // A/C 不混入 B
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_invoke_count()), 0);     // 空分配器不计 invoke

    // 配对 2：只增不复位 ⇒ A=4、C=4、合计 8
    DEBUG_EXPECT_TRUE(l.compute(pred, target).ok());
    DEBUG_EXPECT_TRUE(l.gradient(pred, target).ok());
    DEBUG_EXPECT_EQ(static_cast<int>(l.assigner_null_count()), 4);
    DEBUG_EXPECT_EQ(static_cast<int>(l.zero_pos_with_gt_count()), 4);
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_anomaly_total()), 8);
    std::cout << "[F1] null=" << l.assigner_null_count()
              << " zero_pos=" << l.zero_pos_with_gt_count()
              << " total=" << l.assign_anomaly_total() << "（配对口径各 +2）" << std::endl;
}

// F2. B 类：assign 失败（tg_fail 桩）——compute 失败 +1 并写缓存，紧随 gradient
//     缓存命中不重复计 ⇒ 一次配对 B=1、C（降级全负+GT 非空）=2；两对后 B=2、C=4、合计 6
DEBUG_TEST_F(yolov8_loss_tgd_fixture, anomaly_B_assign_fail_counted) {
    ensure_tg_stubs_registered();
    Yolov8Loss l;
    DEBUG_EXPECT_TRUE(l.setup(mid_params("tg_fail_stub")).ok());
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();

    DEBUG_EXPECT_TRUE(l.compute(pred, target).ok());
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_fail_count()), 1);   // compute 失败恰 1
    DEBUG_EXPECT_EQ(static_cast<int>(l.zero_pos_with_gt_count()), 1);
    DEBUG_EXPECT_TRUE(l.gradient(pred, target).ok());              // 缓存命中：B 不再 +
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_fail_count()), 1);   // 配对口径 B=1
    DEBUG_EXPECT_EQ(static_cast<int>(l.zero_pos_with_gt_count()), 2);   // C 两路各观测

    // 第二对：B=2、C=4
    DEBUG_EXPECT_TRUE(l.compute(pred, target).ok());
    DEBUG_EXPECT_TRUE(l.gradient(pred, target).ok());
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_fail_count()), 2);
    DEBUG_EXPECT_EQ(static_cast<int>(l.zero_pos_with_gt_count()), 4);
    DEBUG_EXPECT_EQ(static_cast<int>(l.assigner_null_count()), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_anomaly_total()), 6);
    std::cout << "[F2] fail=" << l.assign_fail_count()
              << " zero_pos=" << l.zero_pos_with_gt_count()
              << " total=" << l.assign_anomaly_total() << "（B 配对 +1、C 配对 +2）" << std::endl;
}

// F3. C 类：assign 成功但恒全负（tg_allneg 桩）——compute/gradient 各自观测 +1
//     ⇒ 配对 C=2；两对后 C=4，B/A 恒 0（区分力：assign 成功不进失败类）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, anomaly_C_zero_pos_counted) {
    ensure_tg_stubs_registered();
    Yolov8Loss l;
    DEBUG_EXPECT_TRUE(l.setup(mid_params("tg_allneg_stub")).ok());
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();

    DEBUG_EXPECT_TRUE(l.compute(pred, target).ok());
    DEBUG_EXPECT_EQ(static_cast<int>(l.zero_pos_with_gt_count()), 1);
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_fail_count()), 0);      // 成功 ⇒ 不计 B
    DEBUG_EXPECT_EQ(static_cast<int>(l.assigner_null_count()), 0);    // 非空 ⇒ 不计 A
    DEBUG_EXPECT_TRUE(l.gradient(pred, target).ok());
    DEBUG_EXPECT_EQ(static_cast<int>(l.zero_pos_with_gt_count()), 2); // 配对口径 C=2

    DEBUG_EXPECT_TRUE(l.compute(pred, target).ok());
    DEBUG_EXPECT_TRUE(l.gradient(pred, target).ok());
    DEBUG_EXPECT_EQ(static_cast<int>(l.zero_pos_with_gt_count()), 4); // 只增不复位
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_fail_count()), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_anomaly_total()), 4);
    std::cout << "[F3] zero_pos=" << l.zero_pos_with_gt_count()
              << " total=" << l.assign_anomaly_total() << "（C 配对 +2、A/B=0）" << std::endl;
}

// ═════════════════════════════════════════════════════════════════════════════
// G 组：边界
// ═════════════════════════════════════════════════════════════════════════════

// G1. 三权重全 0 ⇒ loss 恒 0 且梯度全 0（每个梯度项都带权重因子；−0.0f == 0.0f 为真）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, edge_all_weights_zero) {
    auto p = mid_params();
    p["box_weight"] = 0.0;
    p["cls_weight"] = 0.0;
    p["dfl_weight"] = 0.0;
    Yolov8Loss l;
    DEBUG_EXPECT_TRUE(l.setup(p).ok());
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();

    auto c = l.compute(pred, target);
    DEBUG_EXPECT_TRUE(c.ok());
    DEBUG_EXPECT_TRUE(c.value() == 0.0f);   // 0·有限值 ⇒ 精确 0（±0 均判等）
    DEBUG_EXPECT_TRUE(std::isfinite(c.value()));

    auto g = l.gradient(pred, target);
    DEBUG_EXPECT_TRUE(g.ok());
    DEBUG_EXPECT_EQ(g.value().size(), pred.size());
    const auto& gv = g.value().values();
    size_t nonzero = 0, nonfinite = 0;
    for (size_t i = 0; i < gv.size(); ++i) {
        if (!std::isfinite(gv[i])) ++nonfinite;
        else if (gv[i] != 0.0f) ++nonzero;   // −0.0f 通过
    }
    DEBUG_EXPECT_EQ(static_cast<int>(nonzero), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(nonfinite), 0);
    std::cout << "[G1] 全零权重 loss=" << c.value() << " 非零梯度=" << nonzero << std::endl;
}

// G2. 全 GT class 越界（cid≥nc 或负数）⇒ 解析端逐条跳过 ⇒ 传到分配器的 gt_targets
//     为空（≡ 空 GT 接口语义）；行为可用：无正样本、box/dfl=0、负项 cls 正常、
//     不计任何异常（gt_targets 空 ⇒ C 类条件不成立）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, edge_all_gt_class_invalid) {
    ensure_tg_stubs_registered();
    const Tensor pred = make_mid_pred();
    // nc=1：cid=5 越上界、cid=-2 负数非法 ⇒ 两条全部跳过
    const Tensor target = make_target({5.0f, 0.1f, 0.1f, 0.5f, 0.5f,
                                       -2.0f, 0.6f, 0.6f, 0.9f, 0.9f});

    // ① 接口级证据：记录桩收到的 GT 数 == 0（target 有 2 行但全被跳过）
    Yolov8Loss l_stub;
    DEBUG_EXPECT_TRUE(l_stub.setup(mid_params("tg_allneg_stub")).ok());
    auto cs = l_stub.compute(pred, target);
    DEBUG_EXPECT_TRUE(cs.ok());
    auto* rec = dynamic_cast<StubAllNegRecord*>(l_stub.assigner().get());
    DEBUG_EXPECT_TRUE(rec != nullptr);
    if (rec) DEBUG_EXPECT_EQ(static_cast<int>(rec->last_gt_n()), 0);   // ≡ 空 GT

    // ② 真实分配器行为：等价「无 GT」—— 全负打压路径可用
    Yolov8Loss l;
    DEBUG_EXPECT_TRUE(l.setup(mid_params()).ok());
    auto c = l.compute(pred, target);
    DEBUG_EXPECT_TRUE(c.ok());
    DEBUG_EXPECT_TRUE(std::isfinite(c.value()));
    const std::string fmt = l.format_loss();
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(fmt, "pos="), 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(fmt, "box="), 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(fmt, "dfl="), 0.0f, 0.0f);
    DEBUG_EXPECT_TRUE(parse_sub_loss(fmt, "cls=") > 0.0f);   // 负项打压仍在
    // gt_targets 空 ⇒ C 类（GT 非空却零正样本）不触发；A/B 也不触发
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_anomaly_total()), 0);
    auto g = l.gradient(pred, target);
    DEBUG_EXPECT_TRUE(g.ok());
    DEBUG_EXPECT_EQ(g.value().size(), pred.size());
    std::cout << "[G2] 越界 GT 全跳过：pos=0 box=0 cls>0、anomaly=0 ✓" << std::endl;
}

// G3. 畸形 target（长度非 5 倍数 / 非 [N,5] 形状）——按实现实际行为断言：
//     compute 落 MSE 兜底（ok、三子项归 0）；gradient 直接拒绝（需要 [N,5]）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, edge_malformed_target) {
    Yolov8Loss l;
    DEBUG_EXPECT_TRUE(l.setup(mid_params()).ok());
    const Tensor pred = make_mid_pred();

    // ① 1D 长度 3（非 5 倍数）：非 multi_box ⇒ MSE 路径
    const Tensor t1d({3}, {0.1f, 0.2f, 0.3f});
    auto c = l.compute(pred, t1d);
    DEBUG_EXPECT_TRUE(c.ok());
    double mse = 0.0;
    for (size_t i = 0; i < 3; ++i) {
        const double d = static_cast<double>(pred.values()[i]) - static_cast<double>(t1d.values()[i]);
        mse += d * d;
    }
    mse /= 3.0;
    DEBUG_EXPECT_TRUE(std::fabs(static_cast<double>(c.value()) - mse) <= 1e-5);
    const std::string fmt = l.format_loss();
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(fmt, "box="), 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(fmt, "cls="), 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(fmt, "dfl="), 0.0f, 0.0f);
    auto g1 = l.gradient(pred, t1d);
    DEBUG_EXPECT_FALSE(g1.ok());   // 拒绝：需要 [N,5] 格式

    // ② 形状 [1,4]（第二维非 5）：同样落 MSE + 拒绝
    const Tensor t14({1, 4}, {0.0f, 0.2f, 0.3f, 0.4f});
    auto c2 = l.compute(pred, t14);
    DEBUG_EXPECT_TRUE(c2.ok());
    auto g2 = l.gradient(pred, t14);
    DEBUG_EXPECT_FALSE(g2.ok());
    std::cout << "[G3] 畸形 target：compute=MSE 兜底 ok、gradient=拒绝 ✓" << std::endl;
}

// G4. num_pos=0 时缺省负锚分母 = max(0,1) = 1 的已知边角（钉住现状；
//     已知定稿推论「零正样本放大负锚」非缺陷 —— 报告注明）：
//     缺省臂总损失 == 20 × neg_cls_denom=0 臂（0 臂 ÷na=÷20，缺省臂 ÷1）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, edge_zero_pos_denom_default_one) {
    const Tensor pred = make_mid_pred();
    const Tensor target = target_zeropos();   // GT 非空但零正样本

    auto run = [&](int mode, float* total_out) {
        auto p = mid_params();
        if (mode == 1) p["neg_cls_denom"] = 0;
        Yolov8Loss l;
        DEBUG_EXPECT_TRUE(l.setup(p).ok());
        auto c = l.compute(pred, target);
        DEBUG_EXPECT_TRUE(c.ok());
        *total_out = c.value();
        return l.format_loss();
    };
    float t_def = 0, t_0 = 0;
    const std::string f_def = run(0, &t_def);
    const std::string f_0 = run(1, &t_0);
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(f_def, "pos="), 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(parse_sub_loss(f_0, "pos="), 0.0f, 0.0f);
    // cl = neg_sum/max(np,1)=neg_sum/1（缺省） vs neg_sum/na=neg_sum/20（0 臂）
    // ⇒ total_def ≈ 20 × total_0（浮点除法回整的紧容差）
    const double expect = 20.0 * static_cast<double>(t_0);
    std::cout << "[G4] t_def=" << t_def << " t_neg0=" << t_0
              << " 20×t_neg0=" << expect << "（缺省 ÷max(0,1)=1、0 臂 ÷na=20）" << std::endl;
    DEBUG_EXPECT_TRUE(t_def > t_0);
    DEBUG_EXPECT_TRUE(std::fabs(static_cast<double>(t_def) - expect) <= 1e-4 * expect + 1e-6);
}

// ═════════════════════════════════════════════════════════════════════════════
// 专项：生产链路指纹区分度 + batch>1（用户点名缺口）
// ═════════════════════════════════════════════════════════════════════════════

namespace {

// 「污染可见」对照（assigner 直调，绕过 loss 的换仓钩子 —— 模拟换仓失败的世界）：
// 手工 8×8 网格输入（同 test_yolov8_assign_state 直调先例），gtA 建记忆后
// 直接 assign(gtB) 不 switch ⇒ 与全新实例 assign(gtB) 的记忆读数必不同。
// 该对照证明「同 key 记忆污染必不等」的红绿判据真实有区分力。
void fingerprint_contamination_control() {
    const int H = 8, W = 8;
    std::vector<std::pair<float, float>> centers;
    std::vector<std::array<float, 4>> boxes;
    for (int h = 0; h < H; ++h) {
        for (int w = 0; w < W; ++w) {
            const float cx = (w + 0.5f) * 8.0f;
            const float cy = (h + 0.5f) * 8.0f;
            centers.emplace_back(cx, cy);
            boxes.push_back({cx - 30.0f, cy - 30.0f, cx + 30.0f, cy + 30.0f});
        }
    }
    std::vector<std::vector<float>> scores(centers.size(), {0.0f});
    const std::vector<training::Target> gtA = {training::Target{0, 6.f, 6.f, 32.f, 32.f}};
    const std::vector<training::Target> gtB = {training::Target{0, 38.f, 38.f, 61.f, 61.f}};

    CqglwTaaAssigner warm;
    for (int k = 0; k < 4; ++k) {
        auto r = warm.assign(centers, boxes, scores, gtA);
        DEBUG_EXPECT_TRUE(r.ok());
    }
    DEBUG_EXPECT_TRUE(warm.q_ema_at(9) > 0.0f);   // (12,12) 在 gtA 内 ⇒ 记忆建立

    // 污染臂：拷贝活跃记忆、不切仓直接跑 B
    CqglwTaaAssigner contam = warm;
    auto rc = contam.assign(centers, boxes, scores, gtB);
    DEBUG_EXPECT_TRUE(rc.ok());
    // 干净臂：全新实例直接跑 B
    CqglwTaaAssigner fresh;
    auto rf = fresh.assign(centers, boxes, scores, gtB);
    DEBUG_EXPECT_TRUE(rf.ok());
    // 「同 key 记忆污染必不等」实证：idx9 在 gtB 中为负，污染臂带 A 的 q>0 记忆
    DEBUG_EXPECT_TRUE(contam.q_ema_at(9) != fresh.q_ema_at(9));
    DEBUG_EXPECT_TRUE(contam.q_ema_at(9) > 0.0f);
    DEBUG_EXPECT_TRUE(fresh.q_ema_at(9) == 0.0f);
    std::cout << "[S1-CTRL] q_ema[9] contam=" << contam.q_ema_at(9)
              << " fresh=" << fresh.q_ema_at(9) << "（污染可见对照 ✓）" << std::endl;
}

} // namespace

// 专项1. 指纹灵敏度矩阵：cls/l/t/r/b 逐字段单独变异都必须触发换仓。
//     每字段独立红绿：① loss：warm(A)→compute(B_f) 与干净实例 compute(B_f) 位级相等；
//     ② q_ema 全列位级相等（换仓失败时活跃记忆延续 A ⇒ 该断言必红 —— 即使该字段
//     变异在 loss 层不可见，q 层也有区分力）。前置：污染可见对照（若污染本身
//     不可见则整个判据族失效）。
DEBUG_TEST_F(yolov8_loss_tgd_fixture, spec_fingerprint_sensitivity_matrix) {
    ensure_cqglw_registered();
    // ① 红绿对照：污染可见（同 key 记忆污染必不等）
    fingerprint_contamination_control();

    const Tensor pred = make_mid_pred();
    const std::vector<float> baseA = {0.0f, 0.1f, 0.1f, 0.5f, 0.5f};

    struct FieldCase { const char* name; int field; float value; };
    // cls 语义不变变异（0→0.5：nc=1 下 int(0.5)=0，GT 语义相同 ⇒ 孤立测指纹本身）；
    // 几何四字段变异出「A 正锚在 B 中为负」的不相交成分 ⇒ loss 层也有区分力
    const FieldCase cases[] = {
        {"cls", 0, 0.5f},
        {"l",   1, 0.30f},
        {"t",   2, 0.30f},
        {"r",   3, 0.25f},
        {"b",   4, 0.25f},
    };
    size_t all_green = 0;
    for (const auto& fc : cases) {
        std::vector<float> rowB = baseA;
        rowB[fc.field] = fc.value;
        DEBUG_EXPECT_TRUE(rowB[1] < rowB[3] && rowB[2] < rowB[4]);   // 几何合法性
        const Tensor targetB = make_target(rowB);

        // warm 实例：喂 A 两对建记忆
        Yolov8Loss warm;
        DEBUG_EXPECT_TRUE(warm.setup(mid_params("cqglw_taa")).ok());
        for (int k = 0; k < 2; ++k) {
            DEBUG_EXPECT_TRUE(warm.compute(pred, make_target(baseA)).ok());
            DEBUG_EXPECT_TRUE(warm.gradient(pred, make_target(baseA)).ok());
        }
        auto* cq_w = dynamic_cast<CqglwTaaAssigner*>(warm.assigner().get());
        DEBUG_EXPECT_TRUE(cq_w != nullptr);
        if (!cq_w) continue;
        bool any_q = false;
        for (size_t i = 0; i < kMidAnchors; ++i)
            if (cq_w->q_ema_at(i) > 0.0f) { any_q = true; break; }
        DEBUG_EXPECT_TRUE(any_q);   // A 记忆前提

        // 变异 B：warm→compute(B) 与干净 compute(B) 对照
        auto b_warm = warm.compute(pred, targetB);
        DEBUG_EXPECT_TRUE(b_warm.ok());
        Yolov8Loss fresh;
        DEBUG_EXPECT_TRUE(fresh.setup(mid_params("cqglw_taa")).ok());
        auto b_clean = fresh.compute(pred, targetB);
        DEBUG_EXPECT_TRUE(b_clean.ok());
        auto* cq_f = dynamic_cast<CqglwTaaAssigner*>(fresh.assigner().get());
        if (!cq_f) continue;

        const bool loss_eq = b_warm.value() == b_clean.value();          // ① 位级
        size_t q_mism = 0;
        for (size_t i = 0; i < kMidAnchors; ++i)
            if (cq_w->q_ema_at(i) != cq_f->q_ema_at(i)) ++q_mism;      // ② 位级
        const bool q_eq = (q_mism == 0);

        DEBUG_EXPECT_TRUE(loss_eq);     // 该字段换仓后无污染（换仓失败⇒红，几何字段）
        DEBUG_EXPECT_TRUE(q_eq);        // 该字段换仓后记忆同源（换仓失败⇒恒红，全字段）
        if (loss_eq && q_eq) ++all_green;
        std::cout << "[FP-MATRIX] field=" << fc.name
                  << " loss_equal=" << (loss_eq ? "GREEN" : "RED")
                  << " q_equal=" << (q_eq ? "GREEN" : "RED")
                  << " | warmB=" << hex_of(b_warm.value())
                  << " cleanB=" << hex_of(b_clean.value())
                  << " q_mism=" << q_mism << std::endl;
    }
    DEBUG_EXPECT_EQ(static_cast<int>(all_green), 5);   // 五字段红绿独立且全绿
}

// 专项2. 同图跨步同 key：target 指纹不变 ⇒ 永不换仓 ⇒ 记忆跨步持久累积。
//     6 对 compute→gradient：invoke 线性 = 步数（每样本每步恰 1 次 assign）；
//     正锚 q_ema 与候选 q_align 读数逐步非降（EMA β/λ=0.9 收敛，切仓清零会立跌）
//     —— 同时承担 D 组「同 target 跨步不切」语义。
DEBUG_TEST_F(yolov8_loss_tgd_fixture, spec_same_target_cross_step_memory) {
    ensure_cqglw_registered();
    Yolov8Loss l;
    DEBUG_EXPECT_TRUE(l.setup(mid_params("cqglw_taa")).ok());
    const Tensor pred = make_mid_pred();
    const Tensor target = target_multi();   // 同一「样本」跨 6 步（内容恒定）

    const size_t probe = cls_index(0, 0, 0, false);   // scale0 (8,8)：gt1 正锚
    float prev_q = -1.0f, prev_qa = -1.0f;
    bool q_monotone = true, qa_monotone = true;
    for (int step = 0; step < 6; ++step) {
        DEBUG_EXPECT_TRUE(l.compute(pred, target).ok());
        DEBUG_EXPECT_TRUE(l.gradient(pred, target).ok());
        // 每样本每步恰 1 次 assign（invoke 线性 ⇒ 无假命中、无双计）
        DEBUG_EXPECT_EQ(static_cast<int>(l.assign_invoke_count()), step + 1);
        auto* cq = dynamic_cast<CqglwTaaAssigner*>(l.assigner().get());
        DEBUG_EXPECT_TRUE(cq != nullptr);
        if (!cq) return;
        const float q = cq->q_ema_at(probe);
        const float qa = cq->q_align_at(probe);
        if (step > 0) {
            if (q < prev_q) q_monotone = false;        // 非降（切仓清零 ⇒ 立跌必红）
            if (qa < prev_qa) qa_monotone = false;
        }
        prev_q = q;
        prev_qa = qa;
        std::cout << "[S2] step" << step << " invoke=" << l.assign_invoke_count()
                  << " q_ema=" << q << " q_align=" << qa << std::endl;
    }
    DEBUG_EXPECT_TRUE(prev_q > 0.0f);      // 记忆确实建立
    DEBUG_EXPECT_TRUE(prev_qa > 0.0f);
    DEBUG_EXPECT_TRUE(q_monotone);         // 跨步累积、从未被清
    DEBUG_EXPECT_TRUE(qa_monotone);
}

// 专项3. 真实双图数据路径：只读 4.ndjson 标注文本（严禁读取图片），取两条 train
//     样本的框转 [cls,l,t,r,b] target，验证真实数据上的换仓等价（warm→B == 干净 B）。
//     文件不可解析时回退构造两条真实感 target（并在输出注明，报告说明）。
DEBUG_TEST_F(yolov8_loss_tgd_fixture, spec_ndjson_dual_sample_targets) {
    ensure_cqglw_registered();

    // ── 只读标注文本（多候选路径；不触碰 images/ 目录任何文件）──
    std::vector<std::vector<float>> rows;
    std::string used_path = "<fallback>";
    const std::string candidates[] = {
#ifdef SOURCE_DIR
        std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/datasets/4.ndjson",
#endif
        "build/bin/Release/yolov8_demo/res/datasets/4.ndjson",
        "bin/Release/yolov8_demo/res/datasets/4.ndjson",
        "../../bin/Release/yolov8_demo/res/datasets/4.ndjson",
        "../../../bin/Release/yolov8_demo/res/datasets/4.ndjson",
    };
    auto parse_file = [&](const std::string& path) {
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs.is_open()) return false;
        std::string line;
        std::vector<std::vector<float>> out;
        while (std::getline(ifs, line)) {
            if (line.find("\"type\":\"image\"") == std::string::npos) continue;
            if (line.find("\"split\":\"train\"") == std::string::npos) continue;
            const auto bp = line.find("\"boxes\":[[");   // 4.ndjson 实际无空格
            if (bp == std::string::npos) continue;
            size_t p = line.find("[[", bp);
            if (p == std::string::npos) continue;
            p += 2;
            std::vector<float> nums;
            while (p < line.size()) {
                while (p < line.size() && (line[p] == ',' || line[p] == ' ')) ++p;
                if (p >= line.size() || line[p] == ']') break;
                char* end = nullptr;
                const float v = std::strtof(line.c_str() + p, &end);
                if (end == line.c_str() + p) break;
                nums.push_back(v);
                p = static_cast<size_t>(end - line.c_str());
            }
            if (nums.size() >= 5) {
                const float c = nums[0], cx = nums[1], cy = nums[2], w = nums[3], h = nums[4];
                out.push_back({c, cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2});
            }
        }
        rows = std::move(out);
        return rows.size() >= 2;
    };
    for (const auto& cand : candidates) {
        if (parse_file(cand)) { used_path = cand; break; }
    }
    // P2-3：回退分支不再静默——4.ndjson 是仓内资产，解析失败=环境异常（路径
    // 失配/文件损坏）而非可接受降级。used_fallback 置位后末位断言必红，禁止
    // 借硬编码常量判绿（旧实现回退仍 PASS ⇒ 数据链路断裂不可见）。
    bool used_fallback = false;
    if (used_path == "<fallback>") {
        // 回退：两条真实感 target（不同 GT 布局；值取自 4.ndjson 两条 train 标注
        // 手工换算的已知常量 —— 仍不读任何图片）
        rows = {{0.0f, 0.445255f, 0.789265f, 0.555985f, 0.898715f},
                {0.0f, 0.553795f, 0.713390f, 0.659765f, 0.831590f}};
        used_fallback = true;
        std::cout << "[S3] ndjson 不可解析，回退构造两条真实感 target（报告注明）" << std::endl;
    }
    DEBUG_EXPECT_TRUE(rows.size() >= 2);

    const Tensor target1 = make_target(rows[0]);
    const Tensor target2 = make_target(rows[1]);
    // 标注合法性（归一化 ltrb）
    for (const auto& r : {rows[0], rows[1]}) {
        DEBUG_EXPECT_TRUE(r[1] >= 0.0f && r[3] <= 1.0f);
        DEBUG_EXPECT_TRUE(r[2] >= 0.0f && r[4] <= 1.0f);
        DEBUG_EXPECT_TRUE(r[1] < r[3] && r[2] < r[4]);
    }
    // 指纹必不同（两条不同标注）
    DEBUG_EXPECT_TRUE(std::memcmp(rows[0].data(), rows[1].data(),
                                  5 * sizeof(float)) != 0);
    std::cout << "[S3] 来源=" << used_path
              << " | t1=(" << rows[0][1] << "," << rows[0][2] << "," << rows[0][3] << ","
              << rows[0][4] << ") t2=(" << rows[1][1] << "," << rows[1][2] << ","
              << rows[1][3] << "," << rows[1][4] << ")" << std::endl;

    const Tensor pred = make_mid_pred();
    // warm t1 两对（真实数据建记忆）→ compute(t2) 对照干净 compute(t2)
    Yolov8Loss warm;
    DEBUG_EXPECT_TRUE(warm.setup(mid_params("cqglw_taa")).ok());
    for (int k = 0; k < 2; ++k) {
        DEBUG_EXPECT_TRUE(warm.compute(pred, target1).ok());
        DEBUG_EXPECT_TRUE(warm.gradient(pred, target1).ok());
    }
    auto b1 = warm.compute(pred, target2);
    Yolov8Loss fresh;
    DEBUG_EXPECT_TRUE(fresh.setup(mid_params("cqglw_taa")).ok());
    auto b2 = fresh.compute(pred, target2);
    DEBUG_EXPECT_TRUE(b1.ok() && b2.ok());
    DEBUG_EXPECT_TRUE(std::isfinite(b1.value()) && std::isfinite(b2.value()));
    std::cout << "[S3] warm(t1)→B=" << b1.value() << " (" << hex_of(b1.value())
              << ") cleanB=" << b2.value() << " (" << hex_of(b2.value()) << ")" << std::endl;
    DEBUG_EXPECT_TRUE(b1.value() == b2.value());   // 真实数据换仓同样位级无污染
    // q 全列同源
    auto* cq_w = dynamic_cast<CqglwTaaAssigner*>(warm.assigner().get());
    auto* cq_f = dynamic_cast<CqglwTaaAssigner*>(fresh.assigner().get());
    if (cq_w && cq_f) {
        size_t mism = 0;
        for (size_t i = 0; i < kMidAnchors; ++i)
            if (cq_w->q_ema_at(i) != cq_f->q_ema_at(i)) ++mism;
        DEBUG_EXPECT_EQ(static_cast<int>(mism), 0);
    }
    // P2-3 末位断言：数据集是仓内资产，回退=环境异常 ⇒ 必须红（不允许借
    // 硬编码常量静默判绿）
    DEBUG_EXPECT_TRUE(!used_fallback);
}

// 专项4. batch>1 模拟生产 trainer 循环（dag_trainer.cpp:1507-1527 同款）：
//     pred_slice 循环外分配一次 ⇒ data() 指针跨样本恒定，逐样本 std::copy 内容 +
//     逐样本 target（两个 target 对象同时存活 ⇒ target 指针必不同）。
//     断言：R2a 缓存不跨样本假命中（每样本每对 invoke 恰 +1 ⇒ 4 对 = 4）、
//     换样本切仓正确（s1 正锚 q_ema 在 s2 记忆中为 0、s2 正锚 >0）、
//     批内记忆互不污染 + 切回恢复（s1 记忆持久还原）
DEBUG_TEST_F(yolov8_loss_tgd_fixture, spec_batch_gt1_slice_loop) {
    ensure_cqglw_registered();
    // 两样本内容不同、几何不相交
    const Tensor content1 = make_mid_pred(1.0f);
    const Tensor content2 = make_mid_pred(-0.5f);
    const Tensor target1 = make_target({0.0f, 0.05f, 0.05f, 0.35f, 0.35f});  // 正锚 (8,8)…
    const Tensor target2 = make_target({0.0f, 0.55f, 0.55f, 0.90f, 0.90f});  // 正锚 (40,40)…
    const size_t probe1 = cls_index(0, 0, 0, false);   // scale0 (8,8)：s1 正 / s2 负
    const size_t probe2 = cls_index(0, 2, 2, false);   // scale0 (40,40)：s2 正 / s1 负

    Yolov8Loss l;
    DEBUG_EXPECT_TRUE(l.setup(mid_params("cqglw_taa")).ok());

    // pred_all = 两样本拼接（生产整批输出），pred_slice 循环外只分配一次
    std::vector<float> all(kMidTotal * 2, 0.0f);
    std::memcpy(all.data(), content1.values().data(), kMidTotal * sizeof(float));
    std::memcpy(all.data() + kMidTotal, content2.values().data(), kMidTotal * sizeof(float));
    Tensor pred_slice({kMidTotal});   // 唯一切片 Tensor：data() 指针跨样本恒定

    auto run_sample = [&](size_t s, const Tensor& target, int expect_invoke) {
        std::memcpy(pred_slice.data(), all.data() + s * kMidTotal, kMidTotal * sizeof(float));
        auto lv = l.compute(pred_slice, target);
        DEBUG_EXPECT_TRUE(lv.ok());
        DEBUG_EXPECT_TRUE(std::isfinite(lv.value()));
        // R2a：同一 pred 指针、不同 target 指针 ⇒ 每样本 compute 恰 +1（假命中则不增）
        DEBUG_EXPECT_EQ(static_cast<int>(l.assign_invoke_count()), expect_invoke);
        auto gs = l.gradient(pred_slice, target);
        DEBUG_EXPECT_TRUE(gs.ok());
        DEBUG_EXPECT_EQ(gs.value().size(), kMidTotal);
        DEBUG_EXPECT_EQ(static_cast<int>(l.assign_invoke_count()), expect_invoke);  // 配对不双计
        const auto& gv = gs.value().values();
        bool finite = true;
        for (size_t i = 0; i < gv.size(); ++i) if (!std::isfinite(gv[i])) { finite = false; break; }
        DEBUG_EXPECT_TRUE(finite);
    };

    auto* cq = dynamic_cast<CqglwTaaAssigner*>(l.assigner().get());
    DEBUG_EXPECT_TRUE(cq != nullptr);
    if (!cq) return;

    // ── 批步 1：样本 s1 → s2 ──
    run_sample(0, target1, 1);
    DEBUG_EXPECT_TRUE(cq->q_ema_at(probe1) > 0.0f);    // s1 记忆建立
    run_sample(1, target2, 2);                          // 换样本切仓（指纹变）
    // 切仓正确性：活跃已是 s2 自己的全新记忆 ⇒ s1 正锚在 s2 记忆中为 0（隔离）
    DEBUG_EXPECT_TRUE(cq->q_ema_at(probe1) == 0.0f);
    DEBUG_EXPECT_TRUE(cq->q_ema_at(probe2) > 0.0f);     // s2 自己的正锚记忆

    // ── 批步 2：再次 s1 → s2（生产每 epoch 循环）──
    run_sample(0, target1, 3);                          // 回 s1：切回恢复
    DEBUG_EXPECT_TRUE(cq->q_ema_at(probe1) > 0.0f);    // s1 记忆持久还原（非清空）
    run_sample(1, target2, 4);
    DEBUG_EXPECT_TRUE(cq->q_ema_at(probe1) == 0.0f);    // 再切 s2：双向隔离
    DEBUG_EXPECT_TRUE(cq->q_ema_at(probe2) > 0.0f);

    std::cout << "[S4] 批循环 4 对后 invoke=" << l.assign_invoke_count()
              << " q_ema[probe1]=" << cq->q_ema_at(probe1)
              << " q_ema[probe2]=" << cq->q_ema_at(probe2)
              << "（指针恒定跨样本无假命中 + 切仓双向隔离 ✓）" << std::endl;
    DEBUG_EXPECT_EQ(static_cast<int>(l.assign_invoke_count()), 4);
}

// 专项5. clamped DFL 分支覆盖（问题③修复后金标钉，P2-4）：
//     金标=官方 clamp-then-CE（问题③ 2026-10-05 修复：前向删 skip 照算 DFL CE、
//     反向删线性常数项走 CE，yolov8_loss.cpp:819-826）。若有人把前向 clamped
//     skip（原 :828 一带）加回来，本钉必红——①loss 缺 clamped 两项与手算 ΣCE
//     失配；②clamped bin 的 FD 变 0 而解析梯度非 0，对拍超噪声底。
//     场景（与 test_yolov8_ciou_probe 用例4 同几何、targeted 自身夹具重建）：
//     GT 像素 [9,10,30,30]，echo 桩把 anchor0 置正（scale0 中心 (8,8)、stride16）
//     ⇒ DFL raw 目标 l=(8-9)/16=-0.0625、t=(8-10)/16=-0.125 越 0 格界 → clamp
//     到 0；r=b=(30-8)/16=1.375 ∈[0,15] 不越界 —— 恰好两 clamped + 两非 clamp。
DEBUG_TEST_F(yolov8_loss_tgd_fixture, spec_dfl_clamped_branch_gold) {
    ensure_tg_stubs_registered();
    const Tensor pred = make_mid_pred();
    // GT 归一化 ltrb（像素/64）：像素 [9,10,30,30]
    const Tensor target = make_target({0.0f, 9.0f / kMidSPx, 10.0f / kMidSPx,
                                       30.0f / kMidSPx, 30.0f / kMidSPx});
    // dfl-only 臂（echo 桩 w=1、num_pos=1、wsum=1 ⇒ loss = Σ_4coord CE，
    // 与探针用例4 同款权重组合）
    auto p = mid_params("tg_echo_stub");
    p["box_weight"] = 0.0f;
    p["cls_weight"] = 0.0f;
    p["dfl_weight"] = 1.0f;

    // ── clamp 状态按实现判据（yolov8_loss.cpp:819-821 同式）复算 ──
    const float cx = 8.0f, cy = 8.0f, sf = 16.0f;   // anchor0 中心 / scale0 stride
    const float tl = target.data()[1] * kMidSPx, tt = target.data()[2] * kMidSPx;
    const float tr = target.data()[3] * kMidSPx, tb = target.data()[4] * kMidSPx;
    const float raw[4] = { (cx - tl) / sf, (cy - tt) / sf, (tr - cx) / sf, (tb - cy) / sf };
    float tpos[4];
    bool clamped[4];
    for (int c = 0; c < 4; ++c) {
        tpos[c] = std::max(0.0f, std::min(15.0f, raw[c]));
        clamped[c] = (raw[c] != tpos[c]);
    }
    std::cout << "[S5] dfl_gt=[" << raw[0] << "," << raw[1] << "," << raw[2] << ","
              << raw[3] << "] clamp=[" << clamped[0] << clamped[1]
              << clamped[2] << clamped[3] << "]" << std::endl;
    DEBUG_EXPECT_TRUE(clamped[0] && clamped[1] && !clamped[2] && !clamped[3]);

    // ── 金标①（前向）：loss 含 clamped CE 项，与手算 Σ_4coord CE 一致 ──
    // CE 手算复刻 dfl_true_grad（yolov8_loss.cpp:388-412 丢梯度段，仅取 loss）：
    // clamped 坐标 target_pos=0 ⇒ CE = −log(softmax_0)（边界 bin 官方同型）。
    auto dfl_ce_hand = [](const float* logits, int reg_max, float target_pos) {
        float mx = logits[0];
        for (int i = 1; i < reg_max; ++i) if (logits[i] > mx) mx = logits[i];
        float sum = 0.0f;
        float probs[64];
        for (int i = 0; i < reg_max; ++i) { probs[i] = std::exp(logits[i] - mx); sum += probs[i]; }
        for (int i = 0; i < reg_max; ++i) probs[i] /= std::max(sum, 1e-10f);
        int lo = static_cast<int>(std::floor(target_pos));
        int hi = std::min(lo + 1, reg_max - 1);
        lo = std::max(0, std::min(lo, reg_max - 1));
        const float r = target_pos - static_cast<float>(lo);
        return -((1.0f - r) * std::log(std::max(probs[lo], 1e-10f)) +
                 r * std::log(std::max(probs[hi], 1e-10f)));
    };
    Yolov8Loss loss;
    DEBUG_EXPECT_TRUE(loss.setup(p).ok());
    auto c0 = loss.compute(pred, target);
    DEBUG_EXPECT_TRUE(c0.ok());
    double hand_all = 0.0, hand_clamped = 0.0;
    for (int c = 0; c < 4; ++c) {
        float reg[16];
        for (int j = 0; j < 16; ++j) reg[j] = pred.data()[reg_index(0, 0, 0, c, j, false)];
        const double ce = dfl_ce_hand(reg, 16, tpos[c]);
        hand_all += ce;
        if (clamped[c]) hand_clamped += ce;
    }
    std::cout << "[S5] 手算: ΣCE(全部4coord)=" << hand_all
              << " ΣCE(clamped l+t)=" << hand_clamped
              << " | 实际 loss=" << c0.value() << std::endl;
    // clamped CE 项确实 >0 且计入（修复前前向 skip ⇒ loss 缺这 2 项 ⇒ 此处失配必红）
    DEBUG_EXPECT_TRUE(hand_clamped > 1e-6);
    DEBUG_EXPECT_TRUE(std::isfinite(c0.value()) && c0.value() > 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(static_cast<float>(c0.value()), static_cast<float>(hand_all), 1e-3f);

    // ── 金标②（反向）：中央差分 vs 解析梯度在 clamped bin 收敛噪声底 ──
    // 探针 worst≤2e-3 参考（h=1e-3 float32 噪声底）；修复前 clamped 坐标 FD=0
    // 而解析走 CE ⇒ |FD-ana| ≈ CE 梯度量级远超 2e-3 ⇒ 必红。
    auto g = loss.gradient(pred, target);
    DEBUG_EXPECT_TRUE(g.ok());
    if (g.ok()) {
        const auto& gv = g.value().values();
        Tensor sp({pred.size()}), sm({pred.size()});
        double worst_all = 0.0, worst_clamped = 0.0;
        for (int c = 0; c < 4; ++c) {
            double max_c = 0.0;
            for (int j = 0; j < 16; ++j) {
                const size_t idx = reg_index(0, 0, 0, c, j, false);
                std::memcpy(sp.data(), pred.data(), pred.size() * sizeof(float));
                std::memcpy(sm.data(), pred.data(), pred.size() * sizeof(float));
                sp.data()[idx] = pred.data()[idx] + 1e-3f;
                sm.data()[idx] = pred.data()[idx] - 1e-3f;
                auto fp = loss.compute(sp, target);
                auto fm = loss.compute(sm, target);
                DEBUG_EXPECT_TRUE(fp.ok() && fm.ok());
                if (!fp.ok() || !fm.ok()) continue;
                const double num = (static_cast<double>(fp.value()) - static_cast<double>(fm.value())) /
                                   2.0e-3;
                const double d = std::fabs(num - gv[idx]);
                if (d > max_c) max_c = d;
                if (c < 2 && j < 4)
                    std::cout << "  c" << c << "j" << j << " FD=" << num
                              << " ana=" << gv[idx] << " |FD-ana|=" << d << std::endl;
            }
            if (max_c > worst_all) worst_all = max_c;
            if (clamped[c] && max_c > worst_clamped) worst_clamped = max_c;
            std::cout << "[S5] c" << c << " clamped=" << clamped[c]
                      << " max|FD-ana|=" << max_c << std::endl;
        }
        std::cout << "[S5] worst_all=" << worst_all << " worst_clamped=" << worst_clamped
                  << "  (修复后金标: 全 coord 收敛中央差分噪声底 ≤2e-3)" << std::endl;
        DEBUG_EXPECT_TRUE(worst_all <= 2e-3);
        DEBUG_EXPECT_TRUE(worst_clamped <= 2e-3);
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

