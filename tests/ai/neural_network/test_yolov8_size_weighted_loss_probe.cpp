// test_yolov8_size_weighted_loss_probe.cpp - 尺寸加权赌注（size_weighted_loss）探针
//
// 目的：
//   尺度失配已坐实（小 GT pred/GT ≥10×、大 GT <1×），本探针验收 loss 侧新键
//   size_weighted_loss（0=关缺省位级保旧 / 1=温和 sqrt / 2=激进 area）：
//   正样本 box/cls 项乘尺寸乘子（DFL 一字不动），供 demo 长跑验证。
//
// 假说：
//   给正样本 box/cls 分子乘「均值 1 归一」的 GT 尺寸乘子，可在不改变总损失量级
//   （分母全不动）的前提下抬高大 GT、压低小 GT 的相对梯度权重，缓解尺度失配；
//   且缺省（key=0）与单 GT 样本（面积全等短路）必须逐位保旧——赌注可随时无损关闭。
//
// 断言组（5 组）：
//   1 helper 金标（手算 ≥8）：mode0 全 1 / 双面积 mode1、mode2 / 三面积 / 全等短路
//     精确 {1,1} / 退化 a≤1 守卫 / 非短路案例 mean(out)≈1 / 小面积 out > 大面积 out。
//   2 缺省位级保旧：同一合成样本，无键 vs key=0 → 前向 box/cls/dfl 三值 + 总 loss
//     + 梯度向量逐位相等；且 nGT=1 单 GT 样本开 mode1 → 与 off 逐位相等
//     （min==max 短路保证——本断言钉死「单框不回退」）。
//   3 前向/梯度一致性（key=1，多 GT）：中央差分 vs 解析梯度逐元素对拍——
//     同时钉「m 前向与梯度同乘」（漏乘任一侧即因子失配必红）。
//   4 三臂曲线不同：固定多 GT 合成态手工 SGD（lr 定值、K=10）×（无键 / mode1 /
//     mode2）——步 0 三臂 box 两两不等、步 9 端点两两不等，打印曲线表供人读。
//   5 键校验与回环：configure -1→0、3→0、1→1、2→2、0→0；setup 注入 1 → serialize
//     含 "size_weighted_loss":1 → parse→重建→二次 serialize 逐字节一致 → getter 读回。
//
// 三臂（demo 长跑口径的进程内预演）：off（缺省 0）/ m1（温和 sqrt）/ m2（激进 area）。
//
// 基线保证：FNV 0x7eef06dda455951e（bs1 全权重）由 test_batch_grad_scale 覆盖、
// 父侧回归亲跑——本探针以三重逐位等价（总 loss bits / format_loss 文本 / 梯度
// memcmp）落实同保证，不重复 FNV 指纹。
//
// 框架：debug::test fixture + DEBUG_EXPECT_*；纯 CPU（不碰数据集/GPU，快）。
// 参照：test_yolov8_loss_targeted.cpp 的合成 pred/target 构造与 fdiff 辅助模式
// （抄最小所需，不 include 它）。

#include "debug/test.hpp"
#include "AI/neural_network/loss/yolov8_loss.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/core/tensor.h"

#include <string>
#include <memory>
#include <vector>
#include <map>
#include <any>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <cctype>
#include <sstream>
#include <iostream>
#include <iomanip>

using namespace AI::neural_network;
using namespace AI::neural_network::loss;

class sw_probe_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

namespace {

// ==============================================================================
// 共用场景：中尺寸两尺度网格（抄 test_yolov8_loss_targeted 最小所需）
//   scale {4,4} stride16 + {2,2} stride32，S_px=64；anchors = 16+4 = 20，
//   per_anchor = nc1 + 64 = 65，pred 总长 20×65 = 1300。
// ==============================================================================
const std::vector<std::pair<int, int>> kMidScales = {{4, 4}, {2, 2}};
constexpr size_t kMidTotal = 1300;   // 16×65 + 4×65

// 各尺度块布局偏移（cls_first 通用）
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

// pred 下标 → anchor 序号（scale-major 行主序，与 compute 解析循环一致；-1=不属任何 anchor）
int index_to_anchor(size_t idx) {
    for (const auto& b : mid_blocks()) {
        if (idx < b.off) return -1;
        const size_t rel = idx - b.off;
        if (rel < b.cls_sz + b.reg_sz) {
            return b.cum_anchor + static_cast<int>(rel % b.hw);
        }
    }
    return -1;
}

// 中尺寸场景确定性 pred（抄 loss_targeted：cls 有变化、reg bin1 峰值 ⇒ IoU 非退化）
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

// setup 基础参数（task_aligned 无状态 ⇒ 每次 compute 分配恒同，差分/SGD 确定性）
std::map<std::string, std::any> mid_params(const char* assigner = "task_aligned") {
    std::map<std::string, std::any> p;
    p["num_classes"] = 1;
    p["reg_max"] = 16;
    p["scale_sizes"] = kMidScales;
    p["block_order"] = std::string("cls_first");
    p["assigner_type"] = std::string(assigner);
    return p;
}

Tensor make_target(const std::vector<float>& rows) {
    return Tensor({rows.size() / 5, 5}, rows);
}
// 多 GT（两框不相交、尺寸不同：gt1 面积 0.3²·64²=368.64px²、gt2 面积 0.35²·64²=501.76px²
// ⇒ 面积不等 ⇒ 加权乘子非平凡——三臂区分力的几何前提）
Tensor target_multi() {
    return make_target({0.0f, 0.05f, 0.05f, 0.35f, 0.35f,
                        0.0f, 0.55f, 0.55f, 0.90f, 0.90f});
}
// 单 GT（nGT=1：全部正锚同一 GT ⇒ 面积向量全等 ⇒ min==max 短路 ⇒ 逐位保旧）
Tensor target_single() { return make_target({0.0f, 0.09f, 0.09f, 0.20f, 0.20f}); }

// 浮点位级（bit_cast 等价：memcpy）
uint32_t bits_of(float f) {
    uint32_t u = 0;
    std::memcpy(&u, &f, sizeof(u));
    return u;
}

// 从 format_loss "loss X (box=B cls=C dfl=D pos=P ...)" 解析子项（抄 loss_targeted）
float parse_sub_loss(const std::string& formatted, const std::string& key) {
    auto pos = formatted.find(key);
    if (pos == std::string::npos) return -1.0f;
    pos += key.size();
    while (pos < formatted.size() &&
           (formatted[pos] == ' ' || formatted[pos] == '=')) {
        ++pos;
    }
    size_t end = pos;
    while (end < formatted.size() &&
           (std::isdigit(static_cast<unsigned char>(formatted[end])) || formatted[end] == '.' ||
            formatted[end] == '-' || formatted[end] == 'e' || formatted[end] == '+')) {
        ++end;
    }
    try { return std::stof(formatted.substr(pos, end - pos)); }
    catch (...) { return -1.0f; }
}

// 解析 serialize_config 输出（扁平 JSON；抄 loss_targeted B4 回环用的最小实现：
// 字符串/布尔/数值三类标量，数值按字面形态还原类型——整数 → int）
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
        while (v < json.size() && json[v] == ' ') ++v;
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

// ==============================================================================
// 中差分对拍（抄 loss_targeted fdiff_stateless 最小实现）：
//   compute(base) 快照分配分组 → gradient(base) 解析（缓存命中同源）→ 逐下标
//   compute(base±h·e_i) 中差分。task_aligned 无状态 ⇒ f 为纯函数，差分合法。
//   容差同邻近 A 组 A2 先例（2026-10-05 重标定）：负锚 abs=3e-3 rel=5e-3
//   （数学严格区 + float32 中差分噪声底）、正锚 abs=7.5e-3 rel=1e-1
//   （stop-grad 结构差 + FD 噪声）。size 乘子 m 只依赖 GT 面积（对 pred 常数）
//   ⇒ 不引入新的 stop-grad 结构差，沿用 A2 标定。
// ==============================================================================
struct FdiffOut {
    double max_neg = 0.0, max_pos = 0.0;
    int over_neg = 0, over_pos = 0;
};

FdiffOut fdiff_probe(const char* tag,
                     const std::map<std::string, std::any>& params,
                     const Tensor& base, const Tensor& target,
                     float h = 1e-3f,
                     double a_neg = 3e-3, double r_neg = 5e-3,
                     double a_pos = 7.5e-3, double r_pos = 1e-1) {
    FdiffOut out;
    Yolov8Loss loss;
    DEBUG_EXPECT_TRUE(loss.setup(params).ok());
    auto c0 = loss.compute(base, target);
    DEBUG_EXPECT_TRUE(c0.ok());
    const training::AssignerResult* snap = loss.last_train_assign();
    DEBUG_EXPECT_TRUE(snap != nullptr);
    if (!snap) return out;
    const std::vector<int> cls_t = snap->target_classes;   // 快照（gradient 消费缓存后失效）
    auto g = loss.gradient(base, target);
    DEBUG_EXPECT_TRUE(g.ok());
    if (!g.ok()) return out;
    const auto& gv = g.value().values();
    const auto& bv = base.values();

    Tensor sp({base.size()});
    Tensor sm({base.size()});
    int over_printed = 0;
    for (size_t idx = 0; idx < base.size(); ++idx) {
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
        const int a = index_to_anchor(idx);
        const bool pos_tier = (a >= 0 && a < static_cast<int>(cls_t.size()) && cls_t[a] >= 0);
        const double abs_e = pos_tier ? a_pos : a_neg;
        const double rel_e = pos_tier ? r_pos : r_neg;
        const double tol = abs_e + rel_e * std::max(std::fabs(num), std::fabs(ana));
        if (pos_tier) {
            if (diff > out.max_pos) out.max_pos = diff;
            if (diff > tol) ++out.over_pos;
        } else {
            if (diff > out.max_neg) out.max_neg = diff;
            if (diff > tol) ++out.over_neg;
        }
        if (diff > tol && over_printed < 20) {
            ++over_printed;
            std::cout << "[FDIFF-OVER] " << tag << " idx=" << idx
                      << " anchor=" << a << " tier=" << (pos_tier ? "pos" : "neg")
                      << " num=" << std::scientific << std::setprecision(5) << num
                      << " ana=" << ana << " diff=" << diff << " tol=" << tol << std::endl;
        }
    }
    std::cout << "[FDIFF-" << tag << "] n=" << base.size()
              << " max_neg=" << out.max_neg << " | max_pos=" << out.max_pos
              << " | over_neg=" << out.over_neg << " over_pos=" << out.over_pos
              << std::endl;
    DEBUG_EXPECT_EQ(out.over_neg, 0);
    DEBUG_EXPECT_EQ(out.over_pos, 0);
    return out;
}

} // namespace

// ═════════════════════════════════════════════════════════════════════════════
// 组 1：helper 金标（手算 ≥8；公式 = compute_size_weights 声明处规格原文）
// ═════════════════════════════════════════════════════════════════════════════
// 手算过程（全部独立于实现输出；ref=16384=128²、mean=Σraw/n、out=raw/mean）：
//   ① mode0 {16384,4096} → 全 1（规格：mode==0 → 全 1.0f）
//   ② {16384,4096} mode1: raw = {sqrt(16384/16384), sqrt(16384/4096)} = {1, 2}
//      mean = 1.5 → out = {1/1.5, 2/1.5} = {2/3, 4/3} = {0.6666667, 1.3333333}
//   ③ {16384,4096} mode2: raw = {16384/16384, 16384/4096} = {1, 4}
//      mean = 2.5 → out = {1/2.5, 4/2.5} = {0.4, 1.6}
//   ④ {16384,4096,4096} mode1: raw = {1,2,2}，mean = 5/3 → out = {3/5, 6/5, 6/5}
//      = {0.6, 1.2, 1.2}
//   ⑤ {5000,5000} mode1: min==max 全等短路 → 精确 {1,1}（容差 0，不走除法）
//   ⑥ {0.5,16384} mode1: a=0.5≤1 退化守卫 raw=1；a=16384 → raw=1；
//      min(0.5)≠max(16384) 不短路 → mean=1 → out={1,1}
// 附加：所有非短路案例 mean(out)≈1（1e-5）；小面积 out > 大面积 out（多组）。
DEBUG_TEST_F(sw_probe_fixture, helper_golden_hand_calc) {
    // ① mode0 → 全 1（关态；长度照常 = 输入长度）
    {
        const auto w = Yolov8Loss::compute_size_weights({16384.0f, 4096.0f}, 0);
        DEBUG_EXPECT_EQ(w.size(), size_t(2));
        if (w.size() == 2) {
            DEBUG_EXPECT_FLOAT_EQ(w[0], 1.0f, 0.0f);
            DEBUG_EXPECT_FLOAT_EQ(w[1], 1.0f, 0.0f);
        }
    }
    // ② {16384,4096} mode1 → {2/3, 4/3}（手算：raw={1,2}、mean=1.5；容差 1e-6）
    //    序关系：面积 4096（下标1）raw=2 > 面积 16384（下标0）raw=1 ⇒ out[1] > out[0]
    {
        const auto w = Yolov8Loss::compute_size_weights({16384.0f, 4096.0f}, 1);
        DEBUG_EXPECT_EQ(w.size(), size_t(2));
        if (w.size() == 2) {
            DEBUG_EXPECT_FLOAT_EQ(w[0], 2.0f / 3.0f, 1e-6f);
            DEBUG_EXPECT_FLOAT_EQ(w[1], 4.0f / 3.0f, 1e-6f);
            const float mean = (w[0] + w[1]) / 2.0f;
            DEBUG_EXPECT_FLOAT_EQ(mean, 1.0f, 1e-5f);   // 均值 1 归一
            DEBUG_EXPECT_TRUE(w[1] > w[0]);             // 小面积乘子更大
        }
    }
    // ③ {16384,4096} mode2 → {0.4, 1.6}（手算，容差 1e-6）
    {
        const auto w = Yolov8Loss::compute_size_weights({16384.0f, 4096.0f}, 2);
        DEBUG_EXPECT_EQ(w.size(), size_t(2));
        if (w.size() == 2) {
            DEBUG_EXPECT_FLOAT_EQ(w[0], 0.4f, 1e-6f);
            DEBUG_EXPECT_FLOAT_EQ(w[1], 1.6f, 1e-6f);
            const float mean = (w[0] + w[1]) / 2.0f;
            DEBUG_EXPECT_FLOAT_EQ(mean, 1.0f, 1e-5f);
            DEBUG_EXPECT_TRUE(w[1] > w[0]);   // 小面积乘子更大
        }
    }
    // ④ {16384,4096,4096} mode1 → {0.6, 1.2, 1.2}（手算，容差 1e-6）
    {
        const auto w = Yolov8Loss::compute_size_weights({16384.0f, 4096.0f, 4096.0f}, 1);
        DEBUG_EXPECT_EQ(w.size(), size_t(3));
        if (w.size() == 3) {
            DEBUG_EXPECT_FLOAT_EQ(w[0], 0.6f, 1e-6f);
            DEBUG_EXPECT_FLOAT_EQ(w[1], 1.2f, 1e-6f);
            DEBUG_EXPECT_FLOAT_EQ(w[2], 1.2f, 1e-6f);
            const float mean = (w[0] + w[1] + w[2]) / 3.0f;
            DEBUG_EXPECT_FLOAT_EQ(mean, 1.0f, 1e-5f);
        }
    }
    // ⑤ {5000,5000} mode1 → 精确 {1,1}（min==max 全等短路，容差 0——单框位级不回退的源头）
    {
        const auto w = Yolov8Loss::compute_size_weights({5000.0f, 5000.0f}, 1);
        DEBUG_EXPECT_EQ(w.size(), size_t(2));
        if (w.size() == 2) {
            DEBUG_EXPECT_FLOAT_EQ(w[0], 1.0f, 0.0f);
            DEBUG_EXPECT_FLOAT_EQ(w[1], 1.0f, 0.0f);
        }
        // 同款：mode2 也必须短路精确 {1,1}
        const auto w2 = Yolov8Loss::compute_size_weights({5000.0f, 5000.0f}, 2);
        DEBUG_EXPECT_EQ(w2.size(), size_t(2));
        if (w2.size() == 2) {
            DEBUG_EXPECT_FLOAT_EQ(w2[0], 1.0f, 0.0f);
            DEBUG_EXPECT_FLOAT_EQ(w2[1], 1.0f, 0.0f);
        }
    }
    // ⑥ {0.5,16384} mode1 → {1,1}（退化 a≤1 守卫：raw=1；min≠max 不短路；mean=1）
    {
        const auto w = Yolov8Loss::compute_size_weights({0.5f, 16384.0f}, 1);
        DEBUG_EXPECT_EQ(w.size(), size_t(2));
        if (w.size() == 2) {
            DEBUG_EXPECT_FLOAT_EQ(w[0], 1.0f, 1e-6f);
            DEBUG_EXPECT_FLOAT_EQ(w[1], 1.0f, 1e-6f);
        }
    }
    // 附加：面积对序关系（多组：小面积 out > 大面积 out）
    {
        const float areas[3][2] = {{16384.0f, 4096.0f}, {9216.0f, 1024.0f}, {4096.0f, 256.0f}};
        for (auto mode : {1, 2}) {
            for (const auto& a : areas) {
                const auto w = Yolov8Loss::compute_size_weights({a[0], a[1]}, mode);
                DEBUG_EXPECT_EQ(w.size(), size_t(2));
                if (w.size() == 2) DEBUG_EXPECT_TRUE(w[1] > w[0]);   // a[1] < a[0]
            }
        }
        // 非短路案例 mean(out)≈1：mode0/短路案例恒 1 自动成立，此处覆盖随机组
        for (const auto& a : areas) {
            const auto w = Yolov8Loss::compute_size_weights({a[0], a[1], 6400.0f}, 1);
            DEBUG_EXPECT_EQ(w.size(), size_t(3));
            if (w.size() == 3) {
                const float mean = (w[0] + w[1] + w[2]) / 3.0f;
                DEBUG_EXPECT_FLOAT_EQ(mean, 1.0f, 1e-5f);
            }
        }
    }
    // 空输入 → 空输出（n==0 规格）；mode0 空输入同样空
    {
        const auto w = Yolov8Loss::compute_size_weights({}, 1);
        DEBUG_EXPECT_TRUE(w.empty());
        const auto w0 = Yolov8Loss::compute_size_weights({}, 0);
        DEBUG_EXPECT_TRUE(w0.empty());
    }
    std::cout << "[G1] helper 金标完成：逐值手算 15 处（①2+②2+③2+④3+⑤4+⑥2）"
              << " + 均值1×5 + 序关系×6 + 空输入×2" << std::endl;
}

// ═════════════════════════════════════════════════════════════════════════════
// 组 2：缺省位级保旧（三重逐位：总 loss bits / format_loss 文本 / 梯度 memcmp）
// ═════════════════════════════════════════════════════════════════════════════
// 说明：box/cls/dfl 三子值是私有成员，唯一外露通道 = format_loss() 文本
//（std::to_string 6 位小数）——文本逐字相等 + 总 loss 逐位相等 + 梯度整向量
// memcmp 三重合围。键关路径不调 helper、×1.0f IEEE 逐位不变是被测规格本身。
DEBUG_TEST_F(sw_probe_fixture, default_bitwise_preserved) {
    const Tensor pred = make_mid_pred();

    auto run_arm = [&](const Tensor& target, bool with_key, int key_val) {
        auto p = mid_params();
        if (with_key) p["size_weighted_loss"] = key_val;
        Yolov8Loss l;
        DEBUG_EXPECT_TRUE(l.setup(p).ok());
        auto c = l.compute(pred, target);
        DEBUG_EXPECT_TRUE(c.ok());
        const std::string fmt = l.format_loss();
        auto g = l.gradient(pred, target);
        DEBUG_EXPECT_TRUE(g.ok());
        struct Out {
            float total = 0.0f;
            std::string fmt;
            std::vector<float> grad;
        } o;
        if (c.ok()) o.total = c.value();
        o.fmt = fmt;
        if (g.ok()) {
            // gradient 结果 values 为 aligned_allocator 向量，跨 allocator 不能直接赋值
            const auto& gv = g.value().values();
            o.grad.assign(gv.begin(), gv.end());
        }
        return o;
    };

    // ① 多 GT 混合尺寸：无键 vs 显式 key=0 → 三重逐位相等
    {
        const auto off = run_arm(target_multi(), false, 0);
        const auto k0 = run_arm(target_multi(), true, 0);
        DEBUG_EXPECT_EQ(bits_of(off.total), bits_of(k0.total));       // 总 loss 逐位
        DEBUG_EXPECT_TRUE(off.fmt == k0.fmt);                          // box/cls/dfl 文本逐字
        DEBUG_EXPECT_EQ(off.grad.size(), k0.grad.size());
        if (off.grad.size() == k0.grad.size()) {
            DEBUG_EXPECT_EQ(std::memcmp(off.grad.data(), k0.grad.data(),
                                        off.grad.size() * sizeof(float)), 0);   // 梯度逐位
        }
        std::cout << "[G2] multiGT off vs key=0: total=" << off.total
                  << " fmt_equal=" << (off.fmt == k0.fmt)
                  << " grad_bits_equal=" << (off.grad == k0.grad) << std::endl;
    }

    // ② nGT=1 单 GT 样本：开 mode1 vs off → 逐位相等（min==max 短路 ⇒ 单框不回退）
    {
        const auto off = run_arm(target_single(), false, 0);
        const auto m1 = run_arm(target_single(), true, 1);
        DEBUG_EXPECT_EQ(bits_of(off.total), bits_of(m1.total));
        DEBUG_EXPECT_TRUE(off.fmt == m1.fmt);
        DEBUG_EXPECT_EQ(off.grad.size(), m1.grad.size());
        if (off.grad.size() == m1.grad.size()) {
            DEBUG_EXPECT_EQ(std::memcmp(off.grad.data(), m1.grad.data(),
                                        off.grad.size() * sizeof(float)), 0);
        }
        // m2 同款（area 模式同样必须短路）
        const auto m2 = run_arm(target_single(), true, 2);
        DEBUG_EXPECT_EQ(bits_of(off.total), bits_of(m2.total));
        DEBUG_EXPECT_TRUE(off.fmt == m2.fmt);
        std::cout << "[G2] singleGT off vs mode1/mode2: 逐位相等 total=" << off.total
                  << " fmt=" << off.fmt << std::endl;
    }

    // ③ 反例方向自检：多 GT 开 mode1 必须与 off **不同**（探针区分力——
    //    若 ①② 全等而 ③ 也全等，说明键根本没生效，①② 的「相等」毫无意义）
    {
        const auto off = run_arm(target_multi(), false, 0);
        const auto m1 = run_arm(target_multi(), true, 1);
        DEBUG_EXPECT_TRUE(bits_of(off.total) != bits_of(m1.total));
        DEBUG_EXPECT_TRUE(off.fmt != m1.fmt);
        std::cout << "[G2] multiGT off vs mode1 必须不同: off=" << off.total
                  << " m1=" << m1.total << std::endl;
    }
}

// ═════════════════════════════════════════════════════════════════════════════
// 组 3：前向/梯度一致性（key=1，多 GT）——fdiff 同时钉「m 前向与梯度同乘」
// ═════════════════════════════════════════════════════════════════════════════
// 若前向 ×m 而梯度漏乘（或反之），|FD−ana| ≈ |1−m|·|g| 量级远超 A2 容差必红；
// 容差沿用邻近 A2 先例（负 3e-3/5e-3、正 7.5e-3/1e-1）。
DEBUG_TEST_F(sw_probe_fixture, fdiff_key1_forward_grad_consistency) {
    auto p = mid_params();
    p["size_weighted_loss"] = 1;   // 温和 sqrt 臂
    fdiff_probe("SWL-k1", p, make_mid_pred(), target_multi());
}

// ═════════════════════════════════════════════════════════════════════════════
// 组 4：三臂曲线不同（手工 SGD：pred -= lr×grad，lr 定值、K=10）
// ═════════════════════════════════════════════════════════════════════════════
// 三臂 = 无键 / mode1 / mode2；固定多 GT 合成态（同 pred 同 target 同 task_aligned
// 无状态分配 ⇒ 唯一变量是尺寸乘子）。打印 box 分量逐步曲线供人读。
// 断言：步 0 三臂 box 两两不等（乘子直接改写分子）、步 9 端点两两不等
//（梯度不同 ⇒ 轨迹分叉）——容差按实际量级取严格大于 0（打印实测差值）。
DEBUG_TEST_F(sw_probe_fixture, three_arm_sgd_curves_differ) {
    struct Arm {
        const char* name;
        bool with_key;
        int key;
    };
    const Arm arms[3] = {{"off", false, 0}, {"m1", true, 1}, {"m2", true, 2}};
    constexpr int K = 10;
    const float lr = 0.05f;
    const Tensor target = target_multi();

    float curve[3][K + 1] = {};   // [arm][step] 的 box 分量

    for (int a = 0; a < 3; ++a) {
        auto p = mid_params();
        if (arms[a].with_key) p["size_weighted_loss"] = arms[a].key;
        Yolov8Loss loss;
        DEBUG_EXPECT_TRUE(loss.setup(p).ok());
        Tensor pred = make_mid_pred();
        for (int step = 0; step <= K; ++step) {
            auto c = loss.compute(pred, target);
            DEBUG_EXPECT_TRUE(c.ok());
            curve[a][step] = parse_sub_loss(loss.format_loss(), "box=");
            if (step == K) break;
            auto g = loss.gradient(pred, target);
            DEBUG_EXPECT_TRUE(g.ok());
            if (!g.ok()) break;
            const auto& gv = g.value().values();
            for (size_t i = 0; i < pred.size() && i < gv.size(); ++i)
                pred.data()[i] -= lr * gv[i];   // 手工 SGD
        }
    }

    // 曲线表（人读）
    std::cout << "[G4] 三臂 box 分量曲线（lr=" << lr << ", K=" << K << "）" << std::endl;
    std::cout << "  step |        off |         m1 |         m2" << std::endl;
    for (int step = 0; step <= K; ++step) {
        std::cout << "  " << std::setw(4) << step << " | "
                  << std::fixed << std::setprecision(6)
                  << curve[0][step] << " | "
                  << curve[1][step] << " | "
                  << curve[2][step] << std::endl;
    }

    // 步 0：三臂 box 两两不等（乘子改写分子的直接证据）
    const double d01 = std::fabs(static_cast<double>(curve[0][0]) - curve[1][0]);
    const double d02 = std::fabs(static_cast<double>(curve[0][0]) - curve[2][0]);
    const double d12 = std::fabs(static_cast<double>(curve[1][0]) - curve[2][0]);
    std::cout << "[G4] step0 pairwise |diff|: off-m1=" << d01
              << " off-m2=" << d02 << " m1-m2=" << d12 << std::endl;
    DEBUG_EXPECT_TRUE(d01 > 0.0);
    DEBUG_EXPECT_TRUE(d02 > 0.0);
    DEBUG_EXPECT_TRUE(d12 > 0.0);

    // 步 9（K 步末端）：曲线端点两两不等（轨迹分叉）
    const double e01 = std::fabs(static_cast<double>(curve[0][K]) - curve[1][K]);
    const double e02 = std::fabs(static_cast<double>(curve[0][K]) - curve[2][K]);
    const double e12 = std::fabs(static_cast<double>(curve[1][K]) - curve[2][K]);
    std::cout << "[G4] step" << K << " pairwise |diff|: off-m1=" << e01
              << " off-m2=" << e02 << " m1-m2=" << e12 << std::endl;
    DEBUG_EXPECT_TRUE(e01 > 0.0);
    DEBUG_EXPECT_TRUE(e02 > 0.0);
    DEBUG_EXPECT_TRUE(e12 > 0.0);
}

// ═════════════════════════════════════════════════════════════════════════════
// 组 5：键校验与回环（setup 读回守卫 + serialize→parse→重建→逐字节一致）
// ═════════════════════════════════════════════════════════════════════════════
DEBUG_TEST_F(sw_probe_fixture, key_validation_and_serialize_roundtrip) {
    auto mk = [](int v) {
        auto p = mid_params();
        p["size_weighted_loss"] = v;
        return p;
    };
    // ① 枚举校验（getter 读回）：-1→0、3→0（枚举外拒收保 0=关）、1→1、2→2、0→0
    {
        Yolov8Loss l;
        DEBUG_EXPECT_TRUE(l.setup(mk(-1)).ok());
        DEBUG_EXPECT_EQ(l.size_weighted_loss(), 0);
    }
    {
        Yolov8Loss l;
        DEBUG_EXPECT_TRUE(l.setup(mk(3)).ok());
        DEBUG_EXPECT_EQ(l.size_weighted_loss(), 0);
    }
    {
        Yolov8Loss l;
        DEBUG_EXPECT_TRUE(l.setup(mk(1)).ok());
        DEBUG_EXPECT_EQ(l.size_weighted_loss(), 1);
    }
    {
        Yolov8Loss l;
        DEBUG_EXPECT_TRUE(l.setup(mk(2)).ok());
        DEBUG_EXPECT_EQ(l.size_weighted_loss(), 2);
    }
    {
        Yolov8Loss l;
        DEBUG_EXPECT_TRUE(l.setup(mk(0)).ok());
        DEBUG_EXPECT_EQ(l.size_weighted_loss(), 0);
    }
    // ①' 读回兼容 double（JSON number 同型；照 cls_monitor_interval 三型口径）
    {
        auto p = mid_params();
        p["size_weighted_loss"] = 1.0;   // double
        Yolov8Loss l;
        DEBUG_EXPECT_TRUE(l.setup(p).ok());
        DEBUG_EXPECT_EQ(l.size_weighted_loss(), 1);
    }
    // ② 回环（照 loss_targeted B4 模式）：setup 注入 1 → serialize 含
    //    "size_weighted_loss":1 → parse→重建→二次 serialize 逐字节一致 → getter 读回
    {
        Yolov8Loss l1;
        DEBUG_EXPECT_TRUE(l1.setup(mk(1)).ok());
        auto s1 = l1.serialize_config();
        DEBUG_EXPECT_TRUE(s1.ok());
        DEBUG_EXPECT_TRUE(s1.value().find("\"size_weighted_loss\":1") != std::string::npos);
        auto rp = parse_loss_json_flat(s1.value());
        DEBUG_EXPECT_EQ(rp.count("size_weighted_loss"), size_t(1));
        Yolov8Loss l2;
        DEBUG_EXPECT_TRUE(l2.setup(rp).ok());
        auto s2 = l2.serialize_config();
        DEBUG_EXPECT_TRUE(s2.ok());
        DEBUG_EXPECT_TRUE(s2.value() == s1.value());   // 逐字节一致
        DEBUG_EXPECT_EQ(l2.size_weighted_loss(), 1);
        std::cout << "[G5] roundtrip json=" << s1.value() << std::endl;
    }
    // ③ 缺省反向钉子：无键实例 serialize 恒含 size_weighted_loss:0（成员键必写）
    {
        Yolov8Loss l;
        DEBUG_EXPECT_TRUE(l.setup(mid_params()).ok());
        auto s = l.serialize_config();
        DEBUG_EXPECT_TRUE(s.ok());
        DEBUG_EXPECT_TRUE(s.value().find("\"size_weighted_loss\":0") != std::string::npos);
        DEBUG_EXPECT_EQ(l.size_weighted_loss(), 0);
    }
}

// ==============================================================================
// main 入口（与邻测 test_yolov8_loss_targeted 惯例一致）
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}
