// test_cqglw_taa_targeted.cpp - CQGLW_TAA 目标分配器针对性单元测试
//
// 与 test_assigner.cpp（30 个 cqglw 用例）互补：本文件按 6 组做**逐值精确断言**
// （手算金标，DEBUG_EXPECT_FLOAT_EQ 容差 1e-6 量级），不写趋势断言：
//   A. 数值金标组   —— align 公式 / 阶段A soft 双分支跨 r* / w_geo 边界 /
//                      阶段B soft 三档与 w 比 / 负样本 w 旧 q_ema 时序 / 兜底 w=1
//   B. 状态机时序组 —— 开头 EMA 更新、结尾 negMax 写回、精确切换轮次、
//                      选择键 score vs q_align 滑窗
//   C. 配置守卫矩阵 —— 15 键默认值 / 合法值生效 / 非法值拒收保默认（有守卫的键）
//   D. 记忆与身份组 —— switch_sample_memory 幂等/切回/新开仓、q_align 纯衰减、
//                      reset 完全复位、q_ema 整列重挂
//   E. 输入防御组   —— 输入长度不一致、空 pred、GT class 越界、退化 GT、topk 边界
//   F. 多 GT 竞争组 —— 重叠区归属（序号小者先占）、饥饿 GT 贪心兜底、R3b 豁免
//
// align 的读数通道：align_ema=0（合法=关闭滑窗）时 q_align 更新式
//   q = 0×旧 + 1×本轮代表 align ⇒ 首轮 assign 后 q_align_at(i) 即 align_i 本身。
//
// 修复轮（质量门 P1/P2 + 边界补测）：
//   P1-1 E1 改偏置框——原 box=GT 几何下「正常路径」与「回退失效落兜底」输出恒等
//        零区分力，改后两子用例合取覆盖三种回退错误实现；
//   P1-2 E5 补 q_align 越界守卫判别读数（守卫移除时垃圾 score ⇒ align 偏离必红）；
//   P2-3 C3-C6 改「先注入合法非默认值再喂非法」强判别（区分「拒收保默认」与
//        「拒收保当前」）；P2-4 C9 / P2-6 F4 仅注释诚实化；P2-5 D4 挂载断言精确金标；
//   P2-7 monitor_interval 行为不修（登记于报告）；
//   新增边界用例：B6 阶段A 积累开门衔接、B7 B→A→B 回切、D8 记忆容量逐出、
//        E9 score 按 gt.class_id 取列、F5 多 GT q_align 代表值取 max。

#include "debug/test.hpp"
#include "AI/neural_network/registry/assigner_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/training/assigner.h"
#include "AI/neural_network/training/cqglw_taa_assigner.h"
// P4 r1 W3③：half round-trip 贴线锚对照（F10 用例）
#include "AI/neural_network/core/fp16.h"

#include <vector>
#include <array>
#include <string>
#include <memory>
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <any>

using namespace AI::neural_network;
using namespace AI::neural_network::training;
using namespace AI::neural_network::registry;

// ==============================================================================
// 测试夹具
// ==============================================================================

class cqglw_targeted_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 每个测试前清空注册表，避免测试间干扰（对齐 test_assigner 夹具）
        AssignerRegistry::get_registry().clear();
    }
    void tear_down() override {}
};

namespace {

// ── 通用小工具 ──

// 居中于 (0.5,0.5) 的正方形 ltrb 框：pred ⊂ GT(0.4..0.6) 时 IoU = side²/0.04
std::array<float, 4> centered_box(float side) {
    const float h = side * 0.5f;
    return {0.5f - h, 0.5f - h, 0.5f + h, 0.5f + h};
}

// 单 GT 场景：GT = (0.4,0.4,0.6,0.6)，类 0，面积 0.04，对角线² = 0.08
const std::vector<Target> kGt = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};

} // namespace

// ==============================================================================
// A 组：数值金标组
// ==============================================================================

// A1. align 公式 (score+eps)^α·(iou+eps)^β 逐值金标（读数通道：align_ema=0
//     ⇒ 首轮 assign 后 q_align_at(i) == align_i）：
//   ① 正常锚 score=0.5(iou=1)：align = (0.5+1e-9)^0.5 × (1+1e-9)^6 ≈ sqrt(0.5)
//      = 0.70710678（float 下 eps 加不进 0.5/1.0，等价 sqrt(0.5)×1）
//   ② score=0 边界（logit=-60 ⇒ sigmoid≈8.76e-27≈0）：eps 主导
//      align = sqrt(1e-9) = 3.1622777e-5 —— 若实现漏 eps（score^α 直接 0）读 0 必红
//   ③ α/β 注入：α=1,β=0 ⇒ align=(score+eps)^1·(iou+eps)^0 = 0.5（iou 消失）；
//      α=0,β=2,iou=0.5 ⇒ align=(iou+eps)^2 = 0.25（score 消失）
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_a_align_formula_golden) {
    // ① + ②：λ=0 读 align 本身
    {
        CqglwTaaAssigner a;
        std::map<std::string, std::any> p;
        p["align_ema"] = 0.0;   // 0 合法 = 关闭滑窗 ⇒ q_align 更新 = 本轮 align
        a.configure(p);

        // 正常锚：logit 0 → score 0.5、box=GT → iou=1
        std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}};
        std::vector<std::array<float, 4>> b = {{0.4f, 0.4f, 0.6f, 0.6f}};
        std::vector<std::vector<float>> s = {{0.0f}};
        auto r = a.assign(c, b, s, kGt);
        DEBUG_EXPECT_TRUE(r.ok());
        DEBUG_EXPECT_EQ(r.value().num_pos, 1);
        // (0.5+eps)^0.5 × (1+eps)^6 —— double 手算 0.70710678…，float 计算 0.70710677
        DEBUG_EXPECT_FLOAT_EQ(a.q_align_at(0), 0.70710678f, 1e-6f);
    }
    {
        // score=0 边界锚：logit=-60 → sigmoid≈8.76e-27，+eps 后 1e-9 主导
        CqglwTaaAssigner a;
        std::map<std::string, std::any> p;
        p["align_ema"] = 0.0;
        a.configure(p);
        std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}};
        std::vector<std::array<float, 4>> b = {{0.4f, 0.4f, 0.6f, 0.6f}};
        std::vector<std::vector<float>> s = {{-60.0f}};
        auto r = a.assign(c, b, s, kGt);
        DEBUG_EXPECT_TRUE(r.ok());
        DEBUG_EXPECT_EQ(r.value().num_pos, 1);
        // sqrt(0+eps)×(1+eps)^6 = sqrt(1e-9) = 3.16227766e-5；漏 eps 实现 → ~9e-14 必红
        DEBUG_EXPECT_FLOAT_EQ(a.q_align_at(0), 3.1622777e-5f, 1e-10f);
    }
    // ③ α=1, β=0：align = score+eps = 0.5（iou^0=1 消失）
    {
        CqglwTaaAssigner a;
        std::map<std::string, std::any> p;
        p["align_ema"] = 0.0;
        p["alpha"] = 1.0;
        p["beta"] = 0.0;
        a.configure(p);
        std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}};
        std::vector<std::array<float, 4>> b = {centered_box(std::sqrt(0.036f))}; // iou 0.9
        std::vector<std::vector<float>> s = {{0.0f}};
        auto r = a.assign(c, b, s, kGt);
        DEBUG_EXPECT_TRUE(r.ok());
        DEBUG_EXPECT_FLOAT_EQ(a.q_align_at(0), 0.5f, 1e-6f); // α 生效且 β=0 消去 iou
    }
    // ④ α=0, β=2, iou=0.5：align = (iou+eps)^2 = 0.25（score^0=1 消失）
    {
        CqglwTaaAssigner a;
        std::map<std::string, std::any> p;
        p["align_ema"] = 0.0;
        p["alpha"] = 0.0;
        p["beta"] = 2.0;
        a.configure(p);
        std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}};
        std::vector<std::array<float, 4>> b = {centered_box(std::sqrt(0.02f))}; // iou 0.5
        std::vector<std::vector<float>> s = {{0.0f}};
        auto r = a.assign(c, b, s, kGt);
        DEBUG_EXPECT_TRUE(r.ok());
        DEBUG_EXPECT_FLOAT_EQ(a.q_align_at(0), 0.25f, 1e-6f); // α 生效（未生效读 0.1768）
    }
}

// A2. 阶段A soft 双分支跨主导权交叉点 r* = floor^(1/(γ-1)) = 0.5^(1/5) ≈ 0.8706
//     （floor=0.5、γ=6）：
//     三候选 IoU = 0.95(best) / 0.836(r=0.88>r*) / 0.817(r=0.86<r*)
//       锚0：max(幂律 0.95, 下限 0.475) = 0.95           （最佳锚 = 自己的 IoU）
//       锚1：幂律 0.88^6×0.95 = 0.4411839 vs 下限 0.5×0.836 = 0.418 → 取 0.4411839
//             （纯下限实现读 0.418 必红；判别间距 0.023）
//       锚2：幂律 0.86^6×0.95 = 0.3843389 vs 下限 0.5×0.817 = 0.4085 → 取 0.4085
//             （纯幂律实现读 0.3843389 必红；判别间距 0.024）
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_a_phase_a_soft_dual_branch_r_star) {
    // GT 面积 0.04；pred 居中 ⇒ IoU = side²/0.04，故 side² = 0.04×iou
    //   iou 0.95 → side²=0.038；0.836 → 0.03344；0.817 → 0.03268
    std::vector<std::pair<float, float>> c = {
        {0.47f, 0.47f}, {0.53f, 0.53f}, {0.45f, 0.55f}};   // 均 ∈ GT
    std::vector<std::array<float, 4>> b = {
        centered_box(std::sqrt(0.038f)),
        centered_box(std::sqrt(0.03344f)),
        centered_box(std::sqrt(0.03268f)),
    };
    std::vector<std::vector<float>> s = {{0.0f}, {0.0f}, {0.0f}};   // 键平局，topk 全选

    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["topk"] = 3;   // 三候选全入选；γ=6、floor=0.5 走默认
    a.configure(p);
    auto r = a.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 3);
    // best 锚：ratio=1 幂律恒占优 → soft = 自己的 IoU = 0.95
    DEBUG_EXPECT_FLOAT_EQ(res.target_scores[0], 0.95f, 1e-4f);
    // r=0.88 > r*：幂律分支 0.88^6×0.95 = 0.4411839（双精度手算）
    DEBUG_EXPECT_FLOAT_EQ(res.target_scores[1], 0.4411839f, 1e-4f);
    // r=0.86 < r*：下限分支 0.5×0.817 = 0.4085（幂律 0.3843389 被 max 淘汰）
    DEBUG_EXPECT_FLOAT_EQ(res.target_scores[2], 0.4085f, 1e-4f);
}

// A3. soft_floor=0 关闭下限 → 逐位退化 R4 纯幂律：同 A2 几何，锚2 读 0.86^6×0.95
//     = 0.3843389（默认 floor 下读 0.4085 → 本断言判别 floor 确被关闭）；
//     锚1 幂律本就占优，值不变 0.4411839（旁证）。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_a_phase_a_soft_floor_zero_pure_power) {
    std::vector<std::pair<float, float>> c = {
        {0.47f, 0.47f}, {0.53f, 0.53f}, {0.45f, 0.55f}};
    std::vector<std::array<float, 4>> b = {
        centered_box(std::sqrt(0.038f)),
        centered_box(std::sqrt(0.03344f)),
        centered_box(std::sqrt(0.03268f)),
    };
    std::vector<std::vector<float>> s = {{0.0f}, {0.0f}, {0.0f}};

    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["topk"] = 3;
    p["soft_floor"] = 0.0;   // 0 合法 = 关闭下限
    a.configure(p);
    DEBUG_EXPECT_FLOAT_EQ(a.soft_floor(), 0.0f, 1e-6f);
    auto r = a.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 3);
    DEBUG_EXPECT_FLOAT_EQ(res.target_scores[0], 0.95f, 1e-4f);
    DEBUG_EXPECT_FLOAT_EQ(res.target_scores[1], 0.4411839f, 1e-4f);   // 幂律本就占优
    DEBUG_EXPECT_FLOAT_EQ(res.target_scores[2], 0.3843389f, 1e-4f);   // 纯幂律（floor 读 0.4085 必红）
}

// A6. w_geo = clamp(1−ρ²/gt_diag²,0,1) 边界金标：
//   ① pred 中心在 GT 角（ρ² = gt_diag²/4）→ 精确 0.75（GT 内下界紧界）
//   ② pred 中心在 GT 中心（ρ=0）→ 精确 1.0
//   ③ pred 中心偏出（ρ²/gt_diag²=2.25>1）→ clamp 到精确 0
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_a_w_geo_boundary_golden) {
    CqglwTaaAssigner a;   // 默认：首轮阶段A，正样本 w = w_geo

    // ① + ②：双锚。a0 box=GT（中心重合 ρ=0）；a1 box=(0.3,0.3,0.5,0.5) 中心 (0.4,0.4)
    //   恰为 GT 左上角：ρ²=2×0.1²=0.02 = 0.08/4 ⇒ w = 1−0.25 = 0.75
    {
        std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}, {0.45f, 0.45f}};
        std::vector<std::array<float, 4>> b = {
            {0.4f, 0.4f, 0.6f, 0.6f},     // iou=1，中心重合
            {0.3f, 0.3f, 0.5f, 0.5f},     // iou=1/7≈0.1429>0，中心在角
        };
        std::vector<std::vector<float>> s = {{0.0f}, {0.0f}};
        auto r = a.assign(c, b, s, kGt);
        DEBUG_EXPECT_TRUE(r.ok());
        const auto& res = r.value();
        DEBUG_EXPECT_EQ(res.num_pos, 2);
        DEBUG_EXPECT_FLOAT_EQ(res.target_weights[0], 1.0f, 1e-6f);    // ρ=0
        DEBUG_EXPECT_FLOAT_EQ(res.target_weights[1], 0.75f, 1e-6f);   // 角上紧界
    }

    // ③ 偏出压 0：a0 center (0.5,0.5) ∈ GT（候选前提），box=(0.5,0.5,1.1,1.1)
    //   中心 (0.8,0.8)：ρ²=2×0.3²=0.18，0.18/0.08=2.25>1 ⇒ clamp 0；
    //   IoU：inter=(0.6−0.5)²=0.01，union=0.36+0.04−0.01=0.39 ⇒ 0.0256>0 确为候选
    {
        std::vector<std::pair<float, float>> c2 = {{0.5f, 0.5f}};
        std::vector<std::array<float, 4>> b2 = {{0.5f, 0.5f, 1.1f, 1.1f}};
        std::vector<std::vector<float>> s2 = {{0.0f}};
        auto r2 = a.assign(c2, b2, s2, kGt);
        DEBUG_EXPECT_TRUE(r2.ok());
        DEBUG_EXPECT_EQ(r2.value().num_pos, 1);
        DEBUG_EXPECT_FLOAT_EQ(r2.value().target_weights[0], 0.0f, 1e-6f);
    }
}

// A8. 退化 GT（gt_diag² ≤ eps）→ w_geo = 1（不门控）：
//     GT (0.5,0.5,0.50001,0.50001) ⇒ diag²=2e-10 ≤ 1e-9；
//     pred 中心偏移使正常公式给出 clamp(1−4.9e-7/2e-10) = 0 —— 判别用例：
//     读 1.0 ⇒ 退化分支生效；读 0 ⇒ 实现走了正常公式（必红）。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_a_w_geo_degenerate_gt_returns_one) {
    CqglwTaaAssigner a;
    std::vector<Target> gt = {Target{0, 0.5f, 0.5f, 0.5f + 1e-5f, 0.5f + 1e-5f}};
    // anchor 中心 ∈ GT（含边界）；pred 中心 (0.5005,0.5005) 偏离 GT 中心 (0.500005,…)
    std::vector<std::pair<float, float>> c = {{0.500005f, 0.500005f}};
    std::vector<std::array<float, 4>> b = {{0.5f, 0.5f, 0.501f, 0.501f}};
    std::vector<std::vector<float>> s = {{0.0f}};

    auto r = a.assign(c, b, s, gt);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_EQ(r.value().num_pos, 1);   // IoU≈9.99e-5 > 0 确为候选
    // 退化分支直接返回 1.0f（精确）；正常公式会得 0
    DEBUG_EXPECT_FLOAT_EQ(r.value().target_weights[0], 1.0f, 0.0f);
}

// A9. 阶段B soft = min(1, q_ema/gtmin) 三档金标（β=0.5、gtmin=0.5、negmax=1.01
//     首轮即阶段B；soft 先用截至上一轮的记忆，本轮 IoU 再进记忆）：
//   段1 iou=0.5：轮1 soft=0/0.5=0（记忆未起）→ 轮2 soft=0.25/0.5=0.5（=gtmin 等号档）
//              → 轮3 soft=0.375/0.5=0.75（<gtmin 档）
//   段2 换 box=GT(iou=1)：轮4 soft=0.4375/0.5=0.875 → 轮5 q=0.71875>gtmin
//              ⇒ ratio 1.4375 → 封顶 1.0（>gtmin 档）
//   单锚 w 恒 = w_geo(ρ=0)=1 × align/best(=1) = 1
//   R2 双路径：默认 w_geo_boost_enable=true 时路径2（w_geo≥0.8∧q≥0.1）会把
//   本例居中锚 soft 恒顶为 1，遮蔽路径1 三档公式——本金标关路径2 专测路径1。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_a_phase_b_soft_three_tiers) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["top_boost_negmax"] = 1.01;   // ema 初值 1.0 < 1.01 恒真 ⇒ 首轮阶段B
    p["boost_ema"] = 0.5;           // β=0.5
    p["top_boost_gtmin"] = 0.5;
    p["w_geo_boost_enable"] = false;  // 关路径2，专测路径1 三档公式（R2）
    a.configure(p);

    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}};
    std::vector<std::vector<float>> s = {{0.0f}};
    const std::vector<std::array<float, 4>> b50 = {centered_box(std::sqrt(0.02f))}; // iou 0.5
    const std::vector<std::array<float, 4>> b10 = {{0.4f, 0.4f, 0.6f, 0.6f}};       // iou 1

    auto run = [&](const std::vector<std::array<float, 4>>& bb) {
        return a.assign(c, bb, s, kGt);
    };

    // 段1：iou=0.5
    auto r1 = run(b50);
    DEBUG_EXPECT_TRUE(r1.ok());
    DEBUG_EXPECT_FLOAT_EQ(r1.value().target_scores[0], 0.0f, 1e-6f);      // 首轮记忆未起
    DEBUG_EXPECT_FLOAT_EQ(r1.value().target_weights[0], 1.0f, 1e-6f);     // w_geo×align比=1
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.25f, 1e-6f);                   // 0.5×0+0.5×0.5

    auto r2 = run(b50);
    DEBUG_EXPECT_TRUE(r2.ok());
    DEBUG_EXPECT_FLOAT_EQ(r2.value().target_scores[0], 0.5f, 1e-6f);      // =gtmin 等号档
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.375f, 1e-6f);                  // 0.5×0.25+0.5×0.5

    auto r3 = run(b50);
    DEBUG_EXPECT_TRUE(r3.ok());
    DEBUG_EXPECT_FLOAT_EQ(r3.value().target_scores[0], 0.75f, 1e-6f);     // <gtmin 档
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.4375f, 1e-6f);

    // 段2：换 iou=1（center 不变，仍候选）
    auto r4 = run(b10);
    DEBUG_EXPECT_TRUE(r4.ok());
    DEBUG_EXPECT_FLOAT_EQ(r4.value().target_scores[0], 0.875f, 1e-6f);    // 0.4375/0.5
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.71875f, 1e-6f);                // 0.5×0.4375+0.5×1

    auto r5 = run(b10);
    DEBUG_EXPECT_TRUE(r5.ok());
    DEBUG_EXPECT_FLOAT_EQ(r5.value().target_scores[0], 1.0f, 1e-6f);      // q>gtmin 封顶
    DEBUG_EXPECT_TRUE(a.q_ema_at(0) > 0.5f);                              // 确已越过 gtmin
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.859375f, 1e-6f);               // 0.5×0.71875+0.5
}

// A10. 阶段B w = w_geo × align_i/best_align_gt 金标（双锚居中 w_geo=1、logit 同为 0
//      ⇒ score 因子约掉，比值 = (iou_b/iou_a)^6 = (0.6/0.95)^6 = (12/19)^6
//      = 2985984/47045881 ≈ 0.0634695）：
//      最佳锚 w=1；次优锚 w≈0.0634695。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_a_phase_b_weight_align_ratio_golden) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["top_boost_negmax"] = 1.01;   // 首轮即阶段B
    a.configure(p);

    std::vector<std::pair<float, float>> c = {{0.47f, 0.47f}, {0.53f, 0.53f}};
    std::vector<std::array<float, 4>> b = {
        centered_box(std::sqrt(0.038f)),   // iou 0.95
        centered_box(std::sqrt(0.024f)),   // iou 0.60
    };
    std::vector<std::vector<float>> s = {{0.0f}, {0.0f}};   // score 同 → 比值纯 iou^6

    auto r = a.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 2);
    // 最佳锚（iou 0.95）：align/best = 1、w_geo=1 → w = 1
    DEBUG_EXPECT_FLOAT_EQ(res.target_weights[0], 1.0f, 1e-6f);
    // 次优锚：(12/19)^6 = 2985984/47045881 = 0.063469516…（double 手算）
    DEBUG_EXPECT_FLOAT_EQ(res.target_weights[1], 0.0634695f, 1e-5f);
    // 首轮 q_ema 未起 → soft=0（阶段B 新面孔不顶）
    DEBUG_EXPECT_FLOAT_EQ(res.target_scores[0], 0.0f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(res.target_scores[1], 0.0f, 1e-6f);
}

// A11. 负样本 w_neg = 1+(k−1)·q_ema 用**更新前**旧 q_ema（k=3、β=0.5、iou=1）：
//      轮1-2 正样本建记忆 q: 0→0.5→0.75；
//      轮3 锚移出 GT 且换 box(iou=0) → 掉为负样本：
//        w = 1+(3−1)×0.75 = 2.5（更新前）——若用更新后 0.375 得 1.75 必红；
//      轮4：轮3 末 q 衰减 0.375 ⇒ w = 1+2×0.375 = 1.75（衰减链）。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_a_neg_weight_uses_old_q_ema) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["boost_ema"] = 0.5;        // β=0.5
    p["falloff_boost"] = 3.0;    // k=3
    a.configure(p);

    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}};
    std::vector<std::array<float, 4>> b_in = {{0.4f, 0.4f, 0.6f, 0.6f}};    // iou=1
    std::vector<std::array<float, 4>> b_out = {{0.05f, 0.05f, 0.15f, 0.15f}}; // iou=0（兜底也 0）
    std::vector<std::vector<float>> s = {{0.0f}};

    // 轮1-2：正样本建记忆
    for (int k = 0; k < 2; ++k) {
        auto rr = a.assign(c, b_in, s, kGt);
        DEBUG_EXPECT_TRUE(rr.ok());
        DEBUG_EXPECT_EQ(rr.value().num_pos, 1);
    }
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.75f, 1e-6f);

    // 轮3：center 出 GT → 负样本；box 换远 → 兜底 IoU 全 0 补不进 → num_pos=0
    std::vector<std::pair<float, float>> c_out = {{0.1f, 0.1f}};
    auto r3 = a.assign(c_out, b_out, s, kGt);
    DEBUG_EXPECT_TRUE(r3.ok());
    DEBUG_EXPECT_EQ(r3.value().num_pos, 0);
    DEBUG_EXPECT_EQ(r3.value().target_classes[0], -1);
    DEBUG_EXPECT_FLOAT_EQ(r3.value().target_weights[0], 2.5f, 1e-5f);   // 1+2×0.75（旧 q）
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.375f, 1e-6f);                // 本轮末才衰减

    // 轮4：w 用轮3 末的 0.375
    auto r4 = a.assign(c_out, b_out, s, kGt);
    DEBUG_EXPECT_TRUE(r4.ok());
    DEBUG_EXPECT_FLOAT_EQ(r4.value().target_weights[0], 1.75f, 1e-5f);  // 1+2×0.375
}

// A12. falloff_boost=1（合法=完全关闭）→ 负样本 w 恒 1（q_ema 仍 >0 有判别力）：
//      建记忆至 q=0.75（≠0），配 k=1 后锚掉为负样本 ⇒ w 必须精确 1.0
//      （未关闭实现读 1+4×0.75=4.0 必红）。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_a_neg_weight_k_one_always_one) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["boost_ema"] = 0.5;
    a.configure(p);

    std::vector<std::pair<float, float>> c_in = {{0.5f, 0.5f}};
    std::vector<std::pair<float, float>> c_out = {{0.1f, 0.1f}};
    std::vector<std::array<float, 4>> b_in = {{0.4f, 0.4f, 0.6f, 0.6f}};
    std::vector<std::array<float, 4>> b_out = {{0.05f, 0.05f, 0.15f, 0.15f}};
    std::vector<std::vector<float>> s = {{0.0f}};

    for (int k = 0; k < 2; ++k) {
        auto rr = a.assign(c_in, b_in, s, kGt);
        DEBUG_EXPECT_TRUE(rr.ok());
    }
    // 2 轮正样本后 q = 0.5×0.5+0.5×1 = 0.75（非零前置事实）
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.75f, 1e-6f);

    // 关闭 k=1
    std::map<std::string, std::any> pk;
    pk["falloff_boost"] = 1.0;
    a.configure(pk);

    // 掉为负样本：w 用更新前 q=0.75 —— k=1 ⇒ w 精确 1（k=5 会读 4.0）
    auto r3 = a.assign(c_out, b_out, s, kGt);
    DEBUG_EXPECT_TRUE(r3.ok());
    DEBUG_EXPECT_EQ(r3.value().target_classes[0], -1);
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.375f, 1e-6f);   // 本轮末衰减 0.5×0.75
    DEBUG_EXPECT_FLOAT_EQ(r3.value().target_weights[0], 1.0f, 0.0f);

    // 下一轮 q=0.375 仍非 0，w 仍精确 1（记忆不参与 k=1）
    auto r4 = a.assign(c_out, b_out, s, kGt);
    DEBUG_EXPECT_TRUE(r4.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.1875f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(r4.value().target_weights[0], 1.0f, 0.0f);
}

// A13. 贪心兜底：soft = clamp(iou,0,1)、w = 1.0 **不叠 w_geo**：
//     无候选（center ∉ GT）+ 兜底锚 pred 中心 (0.7,0.7) 使 w_geo=0：
//       IoU = inter(0.04)/union(0.36) = 1/9 = 0.1111111
//       soft = 0.1111111（clamp 后）；w 必须 1.0 —— 若叠 geo → 0，t=0 必红
//     对照 greedy_fallback=false → 零正样本（证明补入来自兜底）。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_a_greedy_fallback_soft_clamp_w_one) {
    std::vector<std::pair<float, float>> c = {{0.1f, 0.1f}};        // ∉ GT → 无候选
    std::vector<std::array<float, 4>> b = {{0.4f, 0.4f, 1.0f, 1.0f}}; // 中心 (0.7,0.7) ρ²=0.08
    std::vector<std::vector<float>> s = {{0.0f}};

    CqglwTaaAssigner on;   // greedy_fallback 默认 true
    auto r = on.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 1);
    DEBUG_EXPECT_EQ(res.target_gt_inds[0], 0);
    DEBUG_EXPECT_EQ(res.target_classes[0], 0);
    DEBUG_EXPECT_FLOAT_EQ(res.target_scores[0], 0.1111111f, 1e-5f);  // 1/9（clamp(iou)）
    DEBUG_EXPECT_FLOAT_EQ(res.target_weights[0], 1.0f, 0.0f);        // w=1 不叠 geo
    // 旁证：该几何 w_geo = 1−0.08/0.08 = 0 —— 叠了必读 0

    CqglwTaaAssigner off;
    std::map<std::string, std::any> p;
    p["greedy_fallback"] = false;
    off.configure(p);
    auto r2 = off.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r2.ok());
    DEBUG_EXPECT_EQ(r2.value().num_pos, 0);   // 关兜底 → 零正样本
    DEBUG_EXPECT_EQ(r2.value().num_neg, 1);
}

// ==============================================================================
// B 组：状态机时序组
// ==============================================================================

// B1. 单轮 EMA 时序金标：assign() **开头** ema_ = α·ema_ + (1−α)·last_neg_max_
//     （α=0.9 默认、用上一轮结尾写回的 last_neg），
//     **结尾** last_neg_max_ = 负锚 max sigmoid。
//     几何：a0 恒正、a1 恒负（logit=2 ⇒ sigmoid=0.88079708）。
//       轮1 开头：ema = 0.9×1.0 + 0.1×1.0 = 1.0（last_neg 还是初值 1.0）
//              —— 若更新误放结尾（本轮算），轮1 读 0.9×1+0.1×0.8808=0.9880797 必红
//       轮2 开头：ema = 0.9×1.0 + 0.1×0.88079708 = 0.9880797
//     同时断言初值保护：assign 前 ema_value()==1.0、首轮阶段A。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_b_single_round_ema_update_order) {
    CqglwTaaAssigner a;   // 默认 α=0.9、阈值 0.5、ema/last_neg 初值 1.0

    // 初值（未 assign）
    DEBUG_EXPECT_FLOAT_EQ(a.ema_value(), 1.0f, 0.0f);
    DEBUG_EXPECT_FALSE(a.in_phase_b());
    DEBUG_EXPECT_EQ(a.phase_switch_count(), 0);

    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}, {0.1f, 0.1f}};
    std::vector<std::array<float, 4>> b = {
        {0.4f, 0.4f, 0.6f, 0.6f},      // a0：候选 → 正样本
        {0.05f, 0.05f, 0.15f, 0.15f},  // a1：center ∉ GT → 恒负
    };
    std::vector<std::vector<float>> s = {{0.0f}, {2.0f}};   // a1 logit=2

    // 轮1：开头 ema 用初值 last_neg=1.0 → 恒 1.0；结尾写回 sigmoid(2)
    auto r1 = a.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r1.ok());
    DEBUG_EXPECT_EQ(r1.value().num_pos, 1);
    DEBUG_EXPECT_EQ(r1.value().num_neg, 1);
    DEBUG_EXPECT_FLOAT_EQ(a.ema_value(), 1.0f, 1e-6f);      // 0.9×1+0.1×1=1.0（开头更新）
    DEBUG_EXPECT_FALSE(a.in_phase_b());                     // 1.0 ≥ 0.5 门关
    DEBUG_EXPECT_EQ(a.phase_a_calls(), 1);

    // 轮2：ema = 0.9×1.0 + 0.1×sigmoid(2)，sigmoid(2)=0.880797077…
    auto r2 = a.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r2.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.ema_value(), 0.9880797f, 1e-6f); // 0.9 + 0.1×0.8807971
    DEBUG_EXPECT_FALSE(a.in_phase_b());
    DEBUG_EXPECT_EQ(a.phase_switch_count(), 0);

    // 轮3：ema = 0.9×0.9880797 + 0.1×0.8807971 = 0.9773514（负样本持续供数）
    auto r3 = a.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r3.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.ema_value(), 0.9773514f, 1e-6f);
}

// B2. 无负样本路径：全正几何每轮结尾 last_neg_max = 0（无负样本=0）→
//     ema 递推 ema_n = 0.9·ema_{n−1}，**精确切换调用号**：
//       轮1 ema=1.0（初值组合）→ 轮2 0.9 → 轮3 0.81 → 轮4 0.729 → 轮5 0.6561
//       → 轮6 0.59049 → 轮7 0.531441（≥0.5 仍 A）→ 轮8 0.4782969（<0.5 首次门开）
//     逐轮断言 ema_value 读数 + 第 8 轮 phase_switch_count==1。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_b_no_negative_ema_drops_exact_switch) {
    CqglwTaaAssigner a;   // 默认参数

    // 全正单锚：num_neg=0 每轮 → last_neg_max 收尾恒 0
    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}};
    std::vector<std::array<float, 4>> b = {{0.4f, 0.4f, 0.6f, 0.6f}};
    std::vector<std::vector<float>> s = {{1.0f}};

    const float expect_ema[8] = {
        1.0f, 0.9f, 0.81f, 0.729f, 0.6561f, 0.59049f, 0.531441f, 0.4782969f};
    for (int call = 1; call <= 8; ++call) {
        auto rr = a.assign(c, b, s, kGt);
        DEBUG_EXPECT_TRUE(rr.ok());
        DEBUG_EXPECT_EQ(rr.value().num_pos, 1);
        DEBUG_EXPECT_EQ(rr.value().num_neg, 0);                     // 全正 → 结尾 last=0
        DEBUG_EXPECT_FLOAT_EQ(a.ema_value(), expect_ema[call - 1], 1e-6f);
        DEBUG_EXPECT_EQ(a.phase_switch_count(), call <= 7 ? 0 : 1); // 第 8 轮精确切换
        DEBUG_EXPECT_EQ(a.in_phase_b(), call >= 8);
    }
    // 阶段计数：前 7 轮 A（phase_b_calls 无公开访问器，以 phase_a_calls=7 +
    // 第 8 轮 in_phase_b/switch 计数组合断言 B 段开始）
    DEBUG_EXPECT_EQ(a.phase_a_calls(), 7);
}

// B3. A→B 多轮切换（自定参数 α=0.5、阈值 0.6，全正几何 last_neg 每轮 0）：
//       轮1 ema = 0.5×1.0+0.5×1.0 = 1.0 → 门关（count=0）
//       轮2 ema = 0.5×1.0+0.5×0   = 0.5 < 0.6 → 首次门开（count=1、in_phase_b）
//       轮3 ema = 0.5×0.5+0.5×0   = 0.25 → 保持 B（count 不再增）
//     断言 ema_value 逐轮读数 + 切换计数 + 阶段计数。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_b_phase_switch_sequence_custom_params) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["top_boost_ema"] = 0.5;   // α=0.5
    p["top_boost_negmax"] = 0.6;   // 阈值 0.6
    a.configure(p);

    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}};
    std::vector<std::array<float, 4>> b = {{0.4f, 0.4f, 0.6f, 0.6f}};
    std::vector<std::vector<float>> s = {{1.0f}};

    // 轮1：ema=1.0 → A
    auto r1 = a.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r1.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.ema_value(), 1.0f, 1e-6f);
    DEBUG_EXPECT_FALSE(a.in_phase_b());
    DEBUG_EXPECT_EQ(a.phase_switch_count(), 0);

    // 轮2：ema=0.5 < 0.6 → 切换
    auto r2 = a.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r2.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.ema_value(), 0.5f, 1e-6f);
    DEBUG_EXPECT_TRUE(a.in_phase_b());
    DEBUG_EXPECT_EQ(a.phase_switch_count(), 1);

    // 轮3：ema=0.25 → 保持 B，计数不增
    auto r3 = a.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r3.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.ema_value(), 0.25f, 1e-6f);
    DEBUG_EXPECT_TRUE(a.in_phase_b());
    DEBUG_EXPECT_EQ(a.phase_switch_count(), 1);
    // 阶段计数：A 只有轮1（phase_b_calls 无公开访问器；轮2/轮3 由 in_phase_b
    // 与 ema 递推 0.5→0.25 断言已处于 B 段）
    DEBUG_EXPECT_EQ(a.phase_a_calls(), 1);
}

// B4. 选择键两阶段对照（同几何两台分配器）：
//     候选 a0：IoU 0.01 + conf≈0.9；a1：IoU 0.64 + conf≈0.1
//       阶段A（默认门关）键=score → topk=1 选 a0
//       阶段B（negmax=1.01 首轮开门）键=q_align（首帧 (1−λ)·align 单调等价 align）
//           → align = sqrt(conf)×(iou+eps)^6：a0≈9.5e-13 vs a1≈0.0217 → 选 a1
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_b_selection_key_a_score_b_q_align) {
    // 两候选几何：GT 类0 = (0.4,0.4,0.6,0.6)
    std::vector<std::pair<float, float>> c = {{0.45f, 0.45f}, {0.55f, 0.55f}};
    std::vector<std::array<float, 4>> b = {
        {0.44f, 0.44f, 0.46f, 0.46},   // a0：0.02×0.02 ⊂ GT ⇒ IoU=0.01
        {0.42f, 0.42f, 0.58f, 0.58},   // a1：0.16×0.16 ⇒ IoU=0.64
    };
    std::vector<std::vector<float>> s = {{2.1972f}, {-2.1972f}};   // conf≈0.9 / 0.1

    // 阶段A：score 键 → a0（高 conf 低 IoU 胜）
    CqglwTaaAssigner a_a;
    std::map<std::string, std::any> pa;
    pa["topk"] = 1;
    a_a.configure(pa);
    auto ra = a_a.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(ra.ok());
    DEBUG_EXPECT_EQ(ra.value().num_pos, 1);
    DEBUG_EXPECT_EQ(ra.value().target_classes[0], 0);
    DEBUG_EXPECT_EQ(ra.value().target_classes[1], -1);
    DEBUG_EXPECT_FALSE(a_a.in_phase_b());

    // 阶段B：q_align（∝align）键 → a1（低 conf 高 IoU 胜）
    CqglwTaaAssigner a_b;
    std::map<std::string, std::any> pb;
    pb["topk"] = 1;
    pb["top_boost_negmax"] = 1.01;
    a_b.configure(pb);
    auto rb = a_b.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(rb.ok());
    DEBUG_EXPECT_EQ(rb.value().num_pos, 1);
    DEBUG_EXPECT_EQ(rb.value().target_classes[1], 0);
    DEBUG_EXPECT_EQ(rb.value().target_classes[0], -1);
    DEBUG_EXPECT_TRUE(a_b.in_phase_b());
}

// B5. 阶段B 选样键 q_align 滑窗稳定（R6 特性 A，2 轮判据）：
//     轮1 高轮（a0 iou 0.90 vs a1 0.30）：首帧 q_align∝align → a0 胜；
//     轮2 翻转轮（a0 iou 0.40 vs a1 0.45）：本轮 align a1 微胜，但
//       λ=0.9 历史主导 → q_align 仍 a0 大 → 胜者 a0（不翻）；
//       λ=0（合法=关闭滑窗）→ 键=本轮 align → 胜者 a1（翻）。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_b_q_align_window_stabilizes_selection) {
    const float s90 = std::sqrt(0.036f);   // iou 0.90
    const float s30 = std::sqrt(0.012f);   // iou 0.30
    const float s40 = std::sqrt(0.016f);   // iou 0.40
    const float s45 = std::sqrt(0.018f);   // iou 0.45
    std::vector<std::pair<float, float>> c = {{0.47f, 0.47f}, {0.53f, 0.53f}};
    std::vector<std::vector<float>> s = {{0.5f}, {-0.5f}};   // conf≈0.622 / 0.378 固定
    const std::vector<std::array<float, 4>> b_hi = {centered_box(s90), centered_box(s30)};
    const std::vector<std::array<float, 4>> b_rot = {centered_box(s40), centered_box(s45)};

    auto run_two_rounds = [&](CqglwTaaAssigner& asg, std::vector<int>& winners) {
        for (int r = 1; r <= 2; ++r) {
            const auto& bb = (r == 1) ? b_hi : b_rot;
            auto rr = asg.assign(c, bb, s, kGt);
            DEBUG_EXPECT_TRUE(rr.ok());
            DEBUG_EXPECT_EQ(rr.value().num_pos, 1);   // topk=1 每轮恰一正
            int win = -1;
            for (size_t i = 0; i < rr.value().target_classes.size(); ++i) {
                if (rr.value().target_classes[i] >= 0) win = static_cast<int>(i);
            }
            DEBUG_EXPECT_TRUE(win >= 0);
            winners.push_back(win);
        }
    };

    // λ=0.9 默认：轮1 a0、轮2 仍 a0（历史主导，本轮翻转被压住）
    CqglwTaaAssigner a_w;
    std::map<std::string, std::any> pw;
    pw["topk"] = 1;
    pw["top_boost_negmax"] = 1.01;
    a_w.configure(pw);
    std::vector<int> win_w;
    run_two_rounds(a_w, win_w);
    DEBUG_EXPECT_EQ(win_w[0], 0);
    DEBUG_EXPECT_EQ(win_w[1], 0);

    // λ=0 关闭滑窗：轮1 a0、轮2 a1（随本轮 align 逐轮翻）
    CqglwTaaAssigner a_0;
    std::map<std::string, std::any> p0;
    p0["topk"] = 1;
    p0["top_boost_negmax"] = 1.01;
    p0["align_ema"] = 0.0;
    a_0.configure(p0);
    std::vector<int> win_0;
    run_two_rounds(a_0, win_0);
    DEBUG_EXPECT_EQ(win_0[0], 0);
    DEBUG_EXPECT_EQ(win_0[1], 1);
}

// B6. 阶段A 门关期积累 q_align → 开门瞬间选样键用上历史（修复轮边界补测）：
//     参数：topk=1（每轮恰一正，胜者可判）、阈值 0.7（top_boost_negmax）、默认 α=0.9。
//     a0（logit 0.5）score 高恒被阶段A 选中、a1（logit −0.5）恒为负样本
//     ⇒ 收尾 last_neg = sigmoid(−0.5) = 0.3775405 每轮供数：
//       ema_n = L + (1−L)·0.9^(n−1)（L=0.3775405、ema_1=1.0）：
//       轮1..7 = 1.0/0.9377541/0.8817327/0.8313135/0.7859362/0.7450966/0.7083410
//         ≥0.7 门关（阶段A——q_align 照常更新，两阶段都更新是 R6 特性 A 的衔接前提）；
//       轮8 ema=0.6752610 <0.7 首次开门 → 选样键切 q_align。
//     几何：轮1..7 a0 iou=0.9/a1 iou=0.3（a0 align ≫ a1，历史偏向 a0）；
//     轮8 翻转为 a0 iou=0.40/a1 iou=0.45（本轮 align a1 微胜——B5 同款翻转几何）。
//     金标：q_align0 轮7 = align_a0×(1−0.9^7) ≈ 0.41929×0.52170 ≈ 0.21874；
//     轮8 q0 = 0.9×0.21874+0.1×align_a0_rot ≈ 0.1972 ≫ q1 ≈ 0.00072 ⇒ 胜者 a0；
//     若阶段A 不更新 q_align（开门时记忆全 0），键退化为 (1−λ)·本轮 align
//     ⇒ q0≈0.00032 < q1≈0.00051 → 胜者翻到 a1 → target_classes 断言必红。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_b_phase_a_accumulates_q_align_for_phase_b) {
    const float s90 = std::sqrt(0.036f);   // iou 0.90
    const float s30 = std::sqrt(0.012f);   // iou 0.30
    const float s40 = std::sqrt(0.016f);   // iou 0.40
    const float s45 = std::sqrt(0.018f);   // iou 0.45
    std::vector<std::pair<float, float>> c = {{0.47f, 0.47f}, {0.53f, 0.53f}};
    std::vector<std::vector<float>> s = {{0.5f}, {-0.5f}};
    const std::vector<std::array<float, 4>> b_hi = {centered_box(s90), centered_box(s30)};
    const std::vector<std::array<float, 4>> b_rot = {centered_box(s40), centered_box(s45)};

    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["topk"] = 1;
    p["top_boost_negmax"] = 0.7;   // 阈值 0.7：负样本恒供数 0.3775 ⇒ 轮8 开门
    a.configure(p);

    // 轮1..7：阶段A（门关）积累 q_align；a0 恒胜（score 键）、a1 恒负
    for (int round = 1; round <= 7; ++round) {
        auto rr = a.assign(c, b_hi, s, kGt);
        DEBUG_EXPECT_TRUE(rr.ok());
        DEBUG_EXPECT_EQ(rr.value().num_pos, 1);
        DEBUG_EXPECT_EQ(rr.value().target_gt_inds[0], 0);   // 阶段A score 键 → a0
        DEBUG_EXPECT_FALSE(a.in_phase_b());                 // 7 轮全门关
        DEBUG_EXPECT_EQ(a.phase_switch_count(), 0);
    }
    // ema 金标（L=0.3775405 递推，轮7 = 0.7083410 ≥0.7 仍门关）
    DEBUG_EXPECT_FLOAT_EQ(a.ema_value(), 0.7083410f, 1e-4f);
    DEBUG_EXPECT_EQ(a.phase_a_calls(), 7);
    // 阶段A 期间 q_align 已积累：q7 = align_a0×(1−0.9^7) ≈ 0.21874（未积累 = 0 必红）；
    // a1 的 align 极小（iou 0.3^6 级）⇒ 记忆同样极小
    DEBUG_EXPECT_FLOAT_EQ(a.q_align_at(0), 0.21874f, 1e-3f);
    DEBUG_EXPECT_FLOAT_EQ(a.q_align_at(1), 0.0002337f, 1e-5f);

    // 轮8：ema=0.6752610 <0.7 开门；本轮几何翻转（本轮 align a1 微胜）
    auto r8 = a.assign(c, b_rot, s, kGt);
    DEBUG_EXPECT_TRUE(r8.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.ema_value(), 0.6752610f, 1e-4f);
    DEBUG_EXPECT_TRUE(a.in_phase_b());
    DEBUG_EXPECT_EQ(a.phase_switch_count(), 1);
    DEBUG_EXPECT_EQ(r8.value().num_pos, 1);
    // 历史主导（阶段A 积累的 q_align 偏 a0）→ 胜者 a0；
    // 若阶段A 未积累（记忆全 0），键=(1−λ)·本轮 align → 胜者 a1 必红
    DEBUG_EXPECT_EQ(r8.value().target_gt_inds[0], 0);
    DEBUG_EXPECT_EQ(r8.value().target_classes[0], 0);
    DEBUG_EXPECT_EQ(r8.value().target_classes[1], -1);
}

// B7. B→A→B 回切（修复轮边界补测）：ema 反弹回门关（B→A 沿，count 不增、
//     in_phase_b false）再降回门开（A→B 沿，phase_switch_count 再 +1 = 2）。
//     参数 α=0.5、阈值 0.6（同 B3）；last_neg 由「全正轮（收尾 =0）/带负轮
//     （负 logit=2 ⇒ 收尾 sigmoid(2)=0.8807971）」交替供给，逐步递推金标：
//       轮1 全正：ema=0.5×1.0+0.5×1.0=1.0                A（count 0），收尾 last=0
//       轮2 全正：ema=0.5                                 B（count 1），收尾 last=0
//       轮3 带负：ema=0.5×0.5+0.5×0=0.25                  B（count 1），收尾 last=0.8807971
//       轮4 带负：ema=0.5×0.25+0.5×0.8807971=0.5653985    B（count 1），收尾 last=0.8807971
//       轮5 带负：ema=0.5×0.5653985+0.5×0.8807971=0.7230978 ≥0.6 → B→A 回切
//                                                   A（count 仍 1），收尾 last=0.8807971
//       轮6 带负：ema=0.5×0.7230978+0.5×0.8807971=0.8019475   A（count 1），收尾 last=0.8807971
//       轮7 全正：ema=0.5×0.8019475+0.5×0.8807971=0.8413723
//           （开头仍用轮6 收尾的 last=0.8807971；本轮收尾 last=0）  A（count 1）
//       轮8 全正：ema=0.5×0.8413723+0.5×0=0.4206861 <0.6 → A→B 回切（count=2 ✓）
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_b_phase_switch_b_a_b_reentry) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["top_boost_ema"] = 0.5;    // α=0.5
    p["top_boost_negmax"] = 0.6; // 阈值 0.6
    a.configure(p);

    // 全正单锚几何（收尾 last=0）
    const std::vector<std::pair<float, float>> c_pos = {{0.5f, 0.5f}};
    const std::vector<std::array<float, 4>> b_pos = {{0.4f, 0.4f, 0.6f, 0.6f}};
    const std::vector<std::vector<float>> s_pos = {{1.0f}};

    // 带负锚几何（负 logit=2 ⇒ 收尾 last=sigmoid(2)=0.8807971）
    const std::vector<std::pair<float, float>> c_mix = {{0.5f, 0.5f}, {0.1f, 0.1f}};
    const std::vector<std::array<float, 4>> b_mix = {
        {0.4f, 0.4f, 0.6f, 0.6f}, {0.05f, 0.05f, 0.15f, 0.15f}};
    const std::vector<std::vector<float>> s_mix = {{1.0f}, {2.0f}};

    auto run = [&](const std::vector<std::pair<float, float>>& c,
                   const std::vector<std::array<float, 4>>& b,
                   const std::vector<std::vector<float>>& s) {
        return a.assign(c, b, s, kGt);
    };

    // 轮1：全正，ema=1.0 门关
    auto r1 = run(c_pos, b_pos, s_pos);
    DEBUG_EXPECT_TRUE(r1.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.ema_value(), 1.0f, 1e-6f);
    DEBUG_EXPECT_FALSE(a.in_phase_b());
    DEBUG_EXPECT_EQ(a.phase_switch_count(), 0);

    // 轮2：全正 ema=0.5 <0.6 首开 B（count=1）
    auto r2 = run(c_pos, b_pos, s_pos);
    DEBUG_EXPECT_TRUE(r2.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.ema_value(), 0.5f, 1e-6f);
    DEBUG_EXPECT_TRUE(a.in_phase_b());
    DEBUG_EXPECT_EQ(a.phase_switch_count(), 1);

    // 轮3：带负 ema=0.25 保持 B；收尾 last=sigmoid(2)=0.8807971
    auto r3 = run(c_mix, b_mix, s_mix);
    DEBUG_EXPECT_TRUE(r3.ok());
    DEBUG_EXPECT_EQ(r3.value().num_pos, 1);
    DEBUG_EXPECT_EQ(r3.value().num_neg, 1);
    DEBUG_EXPECT_FLOAT_EQ(a.ema_value(), 0.25f, 1e-6f);
    DEBUG_EXPECT_TRUE(a.in_phase_b());
    DEBUG_EXPECT_EQ(a.phase_switch_count(), 1);

    // 轮4：ema=0.5×0.25+0.5×0.8807971=0.5653985 <0.6 仍 B
    auto r4 = run(c_mix, b_mix, s_mix);
    DEBUG_EXPECT_TRUE(r4.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.ema_value(), 0.5653985f, 1e-6f);
    DEBUG_EXPECT_TRUE(a.in_phase_b());
    DEBUG_EXPECT_EQ(a.phase_switch_count(), 1);

    // 轮5：ema=0.5×0.5653985+0.5×0.8807971=0.7230978 ≥0.6 回 A（B→A 沿，count 不增）
    auto r5 = run(c_mix, b_mix, s_mix);
    DEBUG_EXPECT_TRUE(r5.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.ema_value(), 0.7230978f, 1e-6f);
    DEBUG_EXPECT_FALSE(a.in_phase_b());            // 沿检测：true→false
    DEBUG_EXPECT_EQ(a.phase_switch_count(), 1);    // B→A 不计切换

    // 轮6：带负 ema=0.5×0.7230978+0.5×0.8807971=0.8019475 仍 A
    auto r6 = run(c_mix, b_mix, s_mix);
    DEBUG_EXPECT_TRUE(r6.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.ema_value(), 0.8019475f, 1e-5f);
    DEBUG_EXPECT_FALSE(a.in_phase_b());
    DEBUG_EXPECT_EQ(a.phase_switch_count(), 1);

    // 轮7：全正——开头 ema 仍用轮6 收尾的 last=0.8807971：
    //      ema=0.5×0.8019475+0.5×0.8807971=0.8413723 仍 A；收尾 last=0
    auto r7 = run(c_pos, b_pos, s_pos);
    DEBUG_EXPECT_TRUE(r7.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.ema_value(), 0.8413723f, 1e-5f);
    DEBUG_EXPECT_FALSE(a.in_phase_b());
    DEBUG_EXPECT_EQ(a.phase_switch_count(), 1);

    // 轮8：ema=0.5×0.8413723+0.5×0=0.4206861 <0.6 回 B（A→B 沿 → count 再 +1 = 2）
    auto r8 = run(c_pos, b_pos, s_pos);
    DEBUG_EXPECT_TRUE(r8.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.ema_value(), 0.4206861f, 1e-5f);
    DEBUG_EXPECT_TRUE(a.in_phase_b());             // 沿检测：false→true
    DEBUG_EXPECT_EQ(a.phase_switch_count(), 2);    // 回切再 +1 ✓
}

// ==============================================================================
// C 组：配置守卫矩阵组（15 键：默认值 / 合法值生效 / 非法值拒收保默认）
// 说明：仅 soft_gamma / soft_floor / align_ema / falloff_boost / monitor_interval /
//       min_pos_iou 六键带值域守卫；其余键（topk/alpha/beta/eps/三 top_boost/boost_ema/
//       两 bool）无值域检查——按实现测「默认 + 合法注入生效」，不虚构守卫。
// ==============================================================================

// C1. 15 键默认值金标（新构造实例逐键读 getter）
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_c_config_defaults_all_15_keys) {
    CqglwTaaAssigner a;
    DEBUG_EXPECT_EQ(a.topk(), 13);
    DEBUG_EXPECT_FLOAT_EQ(a.alpha(), 0.5f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(a.beta(), 6.0f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(a.eps(), 1e-9f, 1e-15f);
    DEBUG_EXPECT_FLOAT_EQ(a.negmax_threshold(), 0.5f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(a.ema_alpha(), 0.9f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(a.gtmin(), 0.5f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(a.boost_ema(), 0.9f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(a.soft_gamma(), 6.0f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(a.soft_floor(), 0.5f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(a.align_ema(), 0.9f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(a.falloff_boost(), 5.0f, 1e-6f);
    DEBUG_EXPECT_TRUE(a.greedy_fallback());
    DEBUG_EXPECT_FALSE(a.falloff_skip_starved_gt());
    DEBUG_EXPECT_EQ(a.monitor_interval(), 0);
    DEBUG_EXPECT_FLOAT_EQ(a.min_pos_iou(), 0.0f, 0.0f);   // 缺省 0=关闭（位级保旧）
    DEBUG_EXPECT_STREQ(a.type().c_str(), "cqglw_taa");
}

// C2. 15 键合法值一次性注入全部生效（数值走 double = JSON number 同型，
//     topk 走 int，bool 走 bool 路径）——逐 getter 精确断言
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_c_config_valid_values_all_15_keys) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["topk"] = 5;
    p["alpha"] = 0.3;
    p["beta"] = 2.5;
    p["eps"] = 1e-7;
    p["top_boost_negmax"] = 0.7;
    p["top_boost_ema"] = 0.8;
    p["top_boost_gtmin"] = 0.6;
    p["boost_ema"] = 0.7;
    p["soft_gamma"] = 3.5;
    p["soft_floor"] = 0.25;
    p["align_ema"] = 0.6;
    p["falloff_boost"] = 2.0;
    p["greedy_fallback"] = false;
    p["falloff_skip_starved_gt"] = true;
    p["monitor_interval"] = 7;
    p["min_pos_iou"] = 0.3;                    // double = JSON number 同型
    a.configure(p);

    DEBUG_EXPECT_EQ(a.topk(), 5);
    DEBUG_EXPECT_FLOAT_EQ(a.alpha(), 0.3f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(a.beta(), 2.5f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(a.eps(), 1e-7f, 1e-14f);
    DEBUG_EXPECT_FLOAT_EQ(a.negmax_threshold(), 0.7f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(a.ema_alpha(), 0.8f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(a.gtmin(), 0.6f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(a.boost_ema(), 0.7f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(a.soft_gamma(), 3.5f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(a.soft_floor(), 0.25f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(a.align_ema(), 0.6f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(a.falloff_boost(), 2.0f, 1e-6f);
    DEBUG_EXPECT_FALSE(a.greedy_fallback());
    DEBUG_EXPECT_TRUE(a.falloff_skip_starved_gt());
    DEBUG_EXPECT_EQ(a.monitor_interval(), 7);
    DEBUG_EXPECT_FLOAT_EQ(a.min_pos_iou(), 0.3f, 1e-6f);

    // float（代码路径）+ int 回退路径补充
    std::map<std::string, std::any> pf;
    pf["alpha"] = 0.4f;
    pf["topk"] = 9;
    pf["min_pos_iou"] = 0.45f;                 // float 路径
    pf["greedy_fallback"] = 1;                    // int → true
    pf["falloff_skip_starved_gt"] = 0;            // int → false
    a.configure(pf);
    DEBUG_EXPECT_FLOAT_EQ(a.alpha(), 0.4f, 1e-6f);
    DEBUG_EXPECT_EQ(a.topk(), 9);
    DEBUG_EXPECT_FLOAT_EQ(a.min_pos_iou(), 0.45f, 1e-6f);
    DEBUG_EXPECT_TRUE(a.greedy_fallback());
    DEBUG_EXPECT_FALSE(a.falloff_skip_starved_gt());
}

// C3. soft_gamma 守卫：≤0 非法拒收保默认 6.0（负值/0 双路径），正值生效。
//     修复轮 P2-3：先注入合法非默认值建立判别基线——若在默认值上直接喂非法，
//     「拒收保默认」与「拒收保当前」读数相同（当前==默认）无法区分；
//     现每个非法路径前都先把当前值拨到 2.0，断言回 6.0（保当前会读 2.0 必红）。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_c_config_soft_gamma_guard) {
    CqglwTaaAssigner a;

    // 基线：合法 2.0 生效（当前值 ≠ 默认值）
    std::map<std::string, std::any> pok;
    pok["soft_gamma"] = 2.0;
    a.configure(pok);
    DEBUG_EXPECT_FLOAT_EQ(a.soft_gamma(), 2.0f, 1e-6f);

    // float 路径负值非法 → 回内建默认 6.0（保当前会读 2.0）
    std::map<std::string, std::any> pn;
    pn["soft_gamma"] = -1.0f;
    a.configure(pn);
    DEBUG_EXPECT_FLOAT_EQ(a.soft_gamma(), 6.0f, 1e-6f);

    // 再拨离默认，喂 double 路径 0 亦非法（γ=0 ⇒ 幂律恒 1 无分层）→ 仍回 6.0
    std::map<std::string, std::any> pok2;
    pok2["soft_gamma"] = 3.5;
    a.configure(pok2);
    DEBUG_EXPECT_FLOAT_EQ(a.soft_gamma(), 3.5f, 1e-6f);
    std::map<std::string, std::any> p0;
    p0["soft_gamma"] = 0.0;
    a.configure(p0);
    DEBUG_EXPECT_FLOAT_EQ(a.soft_gamma(), 6.0f, 1e-6f);
}

// C4. soft_floor 守卫：<0 或 >1 非法拒收保默认 0.5；0 与 1 合法不拒收。
//     修复轮 P2-3：每个非法路径前先把当前值拨到 0.25（≠默认），断言回 0.5
//     （保当前会读 0.25 必红）——原版在默认上调非法值零判别力。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_c_config_soft_floor_guard) {
    CqglwTaaAssigner a;

    // 基线：合法 0.25 生效
    std::map<std::string, std::any> pok;
    pok["soft_floor"] = 0.25;
    a.configure(pok);
    DEBUG_EXPECT_FLOAT_EQ(a.soft_floor(), 0.25f, 1e-6f);

    // <0 非法（负 soft 破坏 t∈[0,1]）→ 回 0.5
    std::map<std::string, std::any> pn;
    pn["soft_floor"] = -0.1;
    a.configure(pn);
    DEBUG_EXPECT_FLOAT_EQ(a.soft_floor(), 0.5f, 1e-6f);

    // 再拨离默认，>1 非法（下限反客为主）→ 仍回 0.5
    std::map<std::string, std::any> pok2;
    pok2["soft_floor"] = 0.75f;
    a.configure(pok2);
    DEBUG_EXPECT_FLOAT_EQ(a.soft_floor(), 0.75f, 1e-6f);
    std::map<std::string, std::any> pb;
    pb["soft_floor"] = 1.5f;
    a.configure(pb);
    DEBUG_EXPECT_FLOAT_EQ(a.soft_floor(), 0.5f, 1e-6f);

    // 0 合法 = 关闭下限
    std::map<std::string, std::any> p0;
    p0["soft_floor"] = 0.0;
    a.configure(p0);
    DEBUG_EXPECT_FLOAT_EQ(a.soft_floor(), 0.0f, 1e-6f);

    // 1 合法（上界闭区间）
    std::map<std::string, std::any> p1;
    p1["soft_floor"] = 1.0f;
    a.configure(p1);
    DEBUG_EXPECT_FLOAT_EQ(a.soft_floor(), 1.0f, 1e-6f);
}

// C5. align_ema 守卫：<0 或 ≥1 非法拒收保默认 0.9；0 合法（关闭滑窗）。
//     修复轮 P2-3：每个非法路径前先把当前值拨到 0.6（≠默认），断言回 0.9
//     （保当前会读 0.6 必红）——原版在默认上调非法值零判别力。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_c_config_align_ema_guard) {
    CqglwTaaAssigner a;

    // 基线：合法 0.6 生效
    std::map<std::string, std::any> pok;
    pok["align_ema"] = 0.6;
    a.configure(pok);
    DEBUG_EXPECT_FLOAT_EQ(a.align_ema(), 0.6f, 1e-6f);

    // <0 非法（负键破坏排序）→ 回 0.9
    std::map<std::string, std::any> pn;
    pn["align_ema"] = -0.1;
    a.configure(pn);
    DEBUG_EXPECT_FLOAT_EQ(a.align_ema(), 0.9f, 1e-6f);

    // 再拨离默认，=1 非法（λ=1 记忆锁死不吸收新 align）→ 仍回 0.9
    std::map<std::string, std::any> pok2;
    pok2["align_ema"] = 0.6;
    a.configure(pok2);
    DEBUG_EXPECT_FLOAT_EQ(a.align_ema(), 0.6f, 1e-6f);
    std::map<std::string, std::any> p1;
    p1["align_ema"] = 1.0;
    a.configure(p1);
    DEBUG_EXPECT_FLOAT_EQ(a.align_ema(), 0.9f, 1e-6f);

    // 再拨离默认，>1 非法（发散放大）→ 仍回 0.9
    std::map<std::string, std::any> pok3;
    pok3["align_ema"] = 0.6;
    a.configure(pok3);
    DEBUG_EXPECT_FLOAT_EQ(a.align_ema(), 0.6f, 1e-6f);
    std::map<std::string, std::any> pb;
    pb["align_ema"] = 1.5;
    a.configure(pb);
    DEBUG_EXPECT_FLOAT_EQ(a.align_ema(), 0.9f, 1e-6f);

    // 0 合法 = 关闭滑窗
    std::map<std::string, std::any> p0;
    p0["align_ema"] = 0.0;
    a.configure(p0);
    DEBUG_EXPECT_FLOAT_EQ(a.align_ema(), 0.0f, 1e-6f);
}

// C6. falloff_boost 守卫：<1 非法拒收保默认 5.0；1 合法（完全关闭）。
//     修复轮 P2-3：每个非法路径前先把当前值拨到 3.0（≠默认），断言回 5.0
//     （保当前会读 3.0 必红）——原版在默认上调非法值零判别力。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_c_config_falloff_boost_guard) {
    CqglwTaaAssigner a;

    // 基线：合法 3.0 生效
    std::map<std::string, std::any> pok;
    pok["falloff_boost"] = 3.0;
    a.configure(pok);
    DEBUG_EXPECT_FLOAT_EQ(a.falloff_boost(), 3.0f, 1e-6f);

    // 0<k<1 非法（压制方向颠倒）→ 回 5.0
    std::map<std::string, std::any> pn;
    pn["falloff_boost"] = 0.5;
    a.configure(pn);
    DEBUG_EXPECT_FLOAT_EQ(a.falloff_boost(), 5.0f, 1e-6f);

    // 再拨离默认，<0 非法（负权重）→ 仍回 5.0
    std::map<std::string, std::any> pok2;
    pok2["falloff_boost"] = 3.0;
    a.configure(pok2);
    DEBUG_EXPECT_FLOAT_EQ(a.falloff_boost(), 3.0f, 1e-6f);
    std::map<std::string, std::any> pn2;
    pn2["falloff_boost"] = -1.0;
    a.configure(pn2);
    DEBUG_EXPECT_FLOAT_EQ(a.falloff_boost(), 5.0f, 1e-6f);

    // 1 合法 = 关闭
    std::map<std::string, std::any> p1;
    p1["falloff_boost"] = 1.0;
    a.configure(p1);
    DEBUG_EXPECT_FLOAT_EQ(a.falloff_boost(), 1.0f, 1e-6f);
}

// C7. monitor_interval 守卫：<0 拒收保 0；0 与正值合法
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_c_config_monitor_interval_guard) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> pn;
    pn["monitor_interval"] = -5;   // 负值非法
    a.configure(pn);
    DEBUG_EXPECT_EQ(a.monitor_interval(), 0);

    std::map<std::string, std::any> pn2;
    pn2["monitor_interval"] = -1;
    a.configure(pn2);
    DEBUG_EXPECT_EQ(a.monitor_interval(), 0);

    std::map<std::string, std::any> p0;
    p0["monitor_interval"] = 0;    // 0 合法 = 关闭
    a.configure(p0);
    DEBUG_EXPECT_EQ(a.monitor_interval(), 0);

    std::map<std::string, std::any> pok;
    pok["monitor_interval"] = 7;   // 正值合法
    a.configure(pok);
    DEBUG_EXPECT_EQ(a.monitor_interval(), 7);

    // 非法拒收后回 0（保内建默认）——先设正值再喂非法
    std::map<std::string, std::any> pn3;
    pn3["monitor_interval"] = -100;
    a.configure(pn3);
    DEBUG_EXPECT_EQ(a.monitor_interval(), 0);
}

// C8. bool 键三类型路径：bool / int / double 均生效（greedy_fallback 与
//     falloff_skip_starved_gt 双键各测一遍）
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_c_config_bool_type_paths) {
    CqglwTaaAssigner a;

    std::map<std::string, std::any> pb;   // bool 路径
    pb["greedy_fallback"] = false;
    pb["falloff_skip_starved_gt"] = true;
    a.configure(pb);
    DEBUG_EXPECT_FALSE(a.greedy_fallback());
    DEBUG_EXPECT_TRUE(a.falloff_skip_starved_gt());

    std::map<std::string, std::any> pi;   // int 回退（0=false、非 0=true）
    pi["greedy_fallback"] = 1;
    pi["falloff_skip_starved_gt"] = 0;
    a.configure(pi);
    DEBUG_EXPECT_TRUE(a.greedy_fallback());
    DEBUG_EXPECT_FALSE(a.falloff_skip_starved_gt());

    std::map<std::string, std::any> pd;   // double 回退（JSON number）
    pd["greedy_fallback"] = 0.0;
    pd["falloff_skip_starved_gt"] = 1.0;
    a.configure(pd);
    DEBUG_EXPECT_FALSE(a.greedy_fallback());
    DEBUG_EXPECT_TRUE(a.falloff_skip_starved_gt());
}

// C9. Registry：ensure_built_in_registered 已内置注册 cqglw_taa（builtin_registry
//     统一注册，无需测试侧手动重复注册）。
//     【P2-4 注释诚实化·结构不动】本用例对调用顺序敏感：夹具 set_up 每例先 clear
//     注册表，而 ensure_built_in_registered 内部是 std::once_flag——本进程内只要
//     其他用例先调用过一次 ensure，本用例再调即为 no-op，clear 后注册表为空 →
//     has_assigner 必红。当前 44 用例中仅 C9 调用 ensure 故恒绿，但这是顺序
//     脆弱性（新增用例若也调 ensure 且先于 C9 执行即破坏），不改结构仅登记。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_c_registry_builtin_registered) {
    ensure_built_in_registered();
    DEBUG_EXPECT_TRUE(AssignerRegistry::has_assigner("cqglw_taa"));
    auto created = AssignerRegistry::create("cqglw_taa");
    DEBUG_EXPECT_TRUE(created.ok());
    DEBUG_EXPECT_STREQ(created.value()->type().c_str(), "cqglw_taa");
}

// C10. min_pos_iou 守卫：值域 [0,1]，<0 / >1 / NaN 非法拒收保 0；0 与 (0,1] 合法。
//      照 C4 soft_floor 判别基线模式：每个非法路径前先把当前值拨到 0.3（≠默认 0），
//      断言回 0（「拒收保当前」实现会读 0.3 必红）。
//      语义依据（手算/推导）：
//        >1（如 1.5）：候选 IoU≤1 恒 < 1.5 ⇒ 全体候选被滤 → 全体 GT 饥饿，无意义；
//        <0：产生与 0 等价的空过滤（iou≥0 > 负阈值）但属输入错误，拒收；
//        NaN：`!(a>=0 && a<=1)` 两比较皆假 → !(假)=真 → 一并拒收（防 NaN 无法自愈）；
//        0：关闭语义本身（缺省位级保旧），必须合法。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_c_config_min_pos_iou_guard) {
    CqglwTaaAssigner a;

    // 基线：合法 0.3 生效（当前值 ≠ 默认 0，建立判别基线）
    std::map<std::string, std::any> pok;
    pok["min_pos_iou"] = 0.3;
    a.configure(pok);
    DEBUG_EXPECT_FLOAT_EQ(a.min_pos_iou(), 0.3f, 1e-6f);

    // <0 非法（double 路径）→ 回 0（保当前会读 0.3 必红）
    std::map<std::string, std::any> pn;
    pn["min_pos_iou"] = -0.1;
    a.configure(pn);
    DEBUG_EXPECT_FLOAT_EQ(a.min_pos_iou(), 0.0f, 0.0f);

    // 再拨离 0，>1 非法（IoU≤1 恒 < 1.5 → 全体候选被滤）→ 仍回 0（float 路径）
    std::map<std::string, std::any> pok2;
    pok2["min_pos_iou"] = 0.3;
    a.configure(pok2);
    DEBUG_EXPECT_FLOAT_EQ(a.min_pos_iou(), 0.3f, 1e-6f);
    std::map<std::string, std::any> pb;
    pb["min_pos_iou"] = 1.5f;
    a.configure(pb);
    DEBUG_EXPECT_FLOAT_EQ(a.min_pos_iou(), 0.0f, 0.0f);

    // NaN 非法（!(a>=0 && a<=1) 模式两比较皆假 → 一并拒收）→ 回 0
    std::map<std::string, std::any> pnan;
    pnan["min_pos_iou"] = std::numeric_limits<double>::quiet_NaN();
    a.configure(pnan);
    DEBUG_EXPECT_FLOAT_EQ(a.min_pos_iou(), 0.0f, 0.0f);

    // 0 合法 = 关闭，不拒收：先拨到 0.3 再喂 0，读 0——判别「0 被改成别的值」
    //（诚实化：0 与拒收目标值同为 0，「接受 0」与「拒收 0→0」读数不可分；
    //  本断言守的是「0 不被误 clamp 成其他值」，如 soft_floor 式回默认值的错误实现）
    std::map<std::string, std::any> pok3;
    pok3["min_pos_iou"] = 0.3;
    a.configure(pok3);
    DEBUG_EXPECT_FLOAT_EQ(a.min_pos_iou(), 0.3f, 1e-6f);
    std::map<std::string, std::any> p0;
    p0["min_pos_iou"] = 0.0;
    a.configure(p0);
    DEBUG_EXPECT_FLOAT_EQ(a.min_pos_iou(), 0.0f, 0.0f);
}

// ==============================================================================
// D 组：记忆与样本身份组
// ==============================================================================

// D1. switch_sample_memory：同 key 幂等 —— 开新样本仓、assign 建记忆后再切同
//     key，活跃记忆必须原样保留（不被 clear、不被空仓覆盖）
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_d_switch_same_key_idempotent) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["boost_ema"] = 0.5;
    a.configure(p);

    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}};
    std::vector<std::array<float, 4>> b = {{0.4f, 0.4f, 0.6f, 0.6f}};
    std::vector<std::vector<float>> s = {{0.0f}};

    a.switch_sample_memory(42);                 // 新样本首访开仓（活跃空）
    DEBUG_EXPECT_EQ(a.q_ema_at(0), -1.0f);      // 未挂载（clear 后 size=0）

    auto r = a.assign(c, b, s, kGt);            // 挂载 + 建记忆
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.5f, 1e-6f);   // 首轮 q=(1−β)×1

    a.switch_sample_memory(42);                 // 同 key 幂等：必须不动
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.5f, 1e-6f);   // 活跃记忆原样

    auto r2 = a.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r2.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.75f, 1e-6f);  // 幂等后继续累积（0.5×0.5+0.5）
}

// D2. switch_sample_memory：切走再切回恢复（记忆按样本身份隔离且跨步保留）：
//     样本 42 assign×2 → q=0.75；切 77 → 活跃 clear(-1) → assign×1 → q=0.5；
//     切回 42 → 恢复 0.75；再切 77 → 恢复 0.5。全程精确等值。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_d_switch_away_and_back_restores) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["boost_ema"] = 0.5;
    a.configure(p);

    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}};
    std::vector<std::array<float, 4>> b = {{0.4f, 0.4f, 0.6f, 0.6f}};
    std::vector<std::vector<float>> s = {{0.0f}};
    auto run = [&](int n) {
        for (int i = 0; i < n; ++i) {
            auto rr = a.assign(c, b, s, kGt);
            DEBUG_EXPECT_TRUE(rr.ok());
        }
    };

    a.switch_sample_memory(42);   // 新开仓
    run(2);                       // q: 0 → 0.5 → 0.75
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.75f, 1e-6f);

    a.switch_sample_memory(77);   // 切走：42 入仓、77 新开（活跃 clear）
    DEBUG_EXPECT_EQ(a.q_ema_at(0), -1.0f);            // 未挂载
    run(1);                       // 77 首轮 → q=0.5
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.5f, 1e-6f);

    a.switch_sample_memory(42);   // 切回 42：恢复 0.75（≠77 的 0.5 判别隔离）
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.75f, 1e-6f);

    a.switch_sample_memory(77);   // 再切 77：恢复 0.5
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.5f, 1e-6f);

    a.switch_sample_memory(42);   // 再切回 42：仍 0.75（重复切换不漂移）
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.75f, 1e-6f);
}

// D3. 新样本新开仓全 0：老样本记忆 0.75 时切新 key 100 → 活跃 clear(-1)；
//     assign 后新样本记忆**从 0 起算**（首轮 q=(1−β)×iou=0.5）——
//     若旧记忆泄漏会读 0.5×0.75+0.5=0.875 必红。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_d_new_sample_fresh_zero) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["boost_ema"] = 0.5;
    a.configure(p);

    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}};
    std::vector<std::array<float, 4>> b = {{0.4f, 0.4f, 0.6f, 0.6f}};
    std::vector<std::vector<float>> s = {{0.0f}};

    // 老样本建记忆 0.75
    a.switch_sample_memory(1);
    for (int i = 0; i < 2; ++i) {
        auto rr = a.assign(c, b, s, kGt);
        DEBUG_EXPECT_TRUE(rr.ok());
    }
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.75f, 1e-6f);

    // 切全新 key → 活跃 clear
    a.switch_sample_memory(100);
    DEBUG_EXPECT_EQ(a.q_ema_at(0), -1.0f);
    DEBUG_EXPECT_EQ(a.q_align_at(0), -1.0f);

    // 新样本首轮：从 0 起算（记忆不跨样本泄漏）
    auto r = a.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.5f, 1e-6f);   // (1−β)×iou=0.5，非 0.875
}

// D4. q_ema_at / q_align_at 越界与未挂载返回 -1；挂载后精确金标。
//     修复轮 P2-5：原挂载断言仅 DEBUG_EXPECT_GE(≥0)（近恒真，全 0 重挂也过）；
//     收紧为精确读数——默认 β=0.9 首轮正样本 iou=1 ⇒ q_ema=(1−0.9)×1=0.1、
//     λ=0.9 首轮 q_align=(1−0.9)×align=0.1×0.70710678≈0.07071068
//     （重挂全 0 或未挂载 -1 均必红）。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_d_q_read_out_of_range_neg_one) {
    CqglwTaaAssigner a;
    // 未挂载（从未 assign）：任何下标 -1
    DEBUG_EXPECT_EQ(a.q_ema_at(0), -1.0f);
    DEBUG_EXPECT_EQ(a.q_ema_at(99), -1.0f);
    DEBUG_EXPECT_EQ(a.q_align_at(0), -1.0f);
    DEBUG_EXPECT_EQ(a.q_align_at(99), -1.0f);

    // 挂载后（size=num_pred=1）：下标 0 有效精确金标、下标 1 越界 -1
    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}};
    std::vector<std::array<float, 4>> b = {{0.4f, 0.4f, 0.6f, 0.6f}};
    std::vector<std::vector<float>> s = {{0.0f}};
    auto r = a.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.1f, 1e-6f);           // (1−β)×iou = 0.1×1
    DEBUG_EXPECT_FLOAT_EQ(a.q_align_at(0), 0.07071068f, 1e-6f);  // (1−λ)×align
    DEBUG_EXPECT_EQ(a.q_ema_at(1), -1.0f);
    DEBUG_EXPECT_EQ(a.q_align_at(1), -1.0f);
}

// D5. q_align 非候选纯衰减 λ·q（λ=0.9 逐值金标）：
//     align = (0.5+eps)^0.5×(1+eps)^6 ≈ 0.70710678；
//     轮1 候选：q = 0.9×0 + 0.1×align = 0.07071068；
//     轮2 center 移出 GT → 非候选：q = 0.9×0.07071068 = 0.06363961（纯衰减）。
//     （轮2 兜底会把该锚捞回正样本，但 q_align 更新基于 is_cand 在选样之前，
//       非候选判据不受兜底影响。）
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_d_q_align_non_cand_pure_decay) {
    CqglwTaaAssigner a;   // align_ema 默认 0.9

    std::vector<std::array<float, 4>> b = {{0.4f, 0.4f, 0.6f, 0.6f}};
    std::vector<std::vector<float>> s = {{0.0f}};
    std::vector<std::pair<float, float>> c_in = {{0.5f, 0.5f}};
    std::vector<std::pair<float, float>> c_out = {{0.1f, 0.1f}};

    // 轮1：候选 → q = 0.1×align
    auto r1 = a.assign(c_in, b, s, kGt);
    DEBUG_EXPECT_TRUE(r1.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.q_align_at(0), 0.07071068f, 1e-6f);   // 0.1×0.70710678

    // 轮2：center 出 GT → 非候选 → 纯衰减
    auto r2 = a.assign(c_out, b, s, kGt);
    DEBUG_EXPECT_TRUE(r2.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.q_align_at(0), 0.06363961f, 1e-6f);   // 0.9×0.07071068
}

// D6. reset_anchor_memory 完全复位（活跃 + 记忆仓 + key 标记全清）：
//     ① 开 42 仓并建记忆 → ② 同 key 幂等保留 → ③ reset 后 -1 →
//     ④ 再 switch(42)：若仓未清会恢复旧记忆（>0），完全复位必须读 -1
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_d_reset_anchor_memory_full) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["boost_ema"] = 0.5;
    a.configure(p);

    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}};
    std::vector<std::array<float, 4>> b = {{0.4f, 0.4f, 0.6f, 0.6f}};
    std::vector<std::vector<float>> s = {{0.0f}};

    a.switch_sample_memory(42);          // ① 新开仓
    auto r = a.assign(c, b, s, kGt);     //    建记忆 0.5
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.5f, 1e-6f);

    a.switch_sample_memory(42);          // ② 同 key 幂等保留
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.5f, 1e-6f);

    a.reset_anchor_memory();             // ③ 完全复位
    DEBUG_EXPECT_EQ(a.q_ema_at(0), -1.0f);
    DEBUG_EXPECT_EQ(a.q_align_at(0), -1.0f);

    a.switch_sample_memory(42);          // ④ 仓已清 → miss → 新开空仓（不恢复 0.5）
    DEBUG_EXPECT_EQ(a.q_ema_at(0), -1.0f);

    // 复位后记忆从头积累（等价全新实例）
    auto r2 = a.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r2.ok());
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.5f, 1e-6f);
}

// D7. q_ema 在 size != num_pred 时整列重挂全 0：
//     轮1 单锚正样本 q=0.5；轮2 anchor 数 1→2（两锚均无候选、关兜底）
//     → 重挂全 0 → 非正样本纯衰减仍 0 —— 若尺寸不同仍沿用旧列会读 0.45 必红。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_d_q_ema_remount_on_size_change) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["boost_ema"] = 0.5;
    p["greedy_fallback"] = false;   // 轮2 不兜底（全锚 iou=0 也补不进，双保险）
    a.configure(p);

    // 轮1：1 锚正样本
    std::vector<std::pair<float, float>> c1 = {{0.5f, 0.5f}};
    std::vector<std::array<float, 4>> b1 = {{0.4f, 0.4f, 0.6f, 0.6f}};
    std::vector<std::vector<float>> s1 = {{0.0f}};
    auto r1 = a.assign(c1, b1, s1, kGt);
    DEBUG_EXPECT_TRUE(r1.ok());
    DEBUG_EXPECT_EQ(r1.value().num_pos, 1);
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.5f, 1e-6f);

    // 轮2：2 锚，center 出 GT 且 box 与 GT 无交叠 → 全负；size 1≠2 → 重挂全 0
    std::vector<std::pair<float, float>> c2 = {{0.1f, 0.1f}, {0.9f, 0.9f}};
    std::vector<std::array<float, 4>> b2 = {
        {0.05f, 0.05f, 0.15f, 0.15f}, {0.85f, 0.85f, 0.95f, 0.95f}};
    std::vector<std::vector<float>> s2 = {{0.0f}, {0.0f}};
    auto r2 = a.assign(c2, b2, s2, kGt);
    DEBUG_EXPECT_TRUE(r2.ok());
    DEBUG_EXPECT_EQ(r2.value().num_pos, 0);
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.0f, 0.0f);   // 重挂（沿用旧列会 0.5×0.5=0.25）
    DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(1), 0.0f, 0.0f);
    // q_align 同款重挂
    DEBUG_EXPECT_FLOAT_EQ(a.q_align_at(0), 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(a.q_align_at(1), 0.0f, 0.0f);
}

// D8. switch_sample_memory 容量逐出（kMaxStoredSamples=1024 私有 → 黑盒行为观测，
//     修复轮边界补测）。两级判定：
//     ① 容量下界：逐个 switch+assign 建满 1024 个 key（各记 q=0.75），再逐个
//        switch 回读——全部命中恢复 0.75（≤1024 不逐出；全 hit 探测不 insert，
//        不触发逐出，结果确定）。容量过小（如 512）时必出现 -1 → 红。
//     ② 超容必丢：插第 1025 个 key（1024）→ 超限逐出 1 条 → 再逐个 switch 回读
//        老 key，断言至少 1 个读 -1（miss ⇒ 活跃清空，记忆已丢）。
//        无容量保护的实现 1025 全命中 → count=0 → 红。
//     局限（如实登记，不硬写弱断言）：mem_store_.erase(begin) 逐出的**具体 key**
//     由 unordered_map 实现定义——MSVC 实测逐出 hash 中间桶的 key（如 399）而
//     非先入先出的 key0（探针：0..1024 插入后恰缺 1 个、缺 399），故无法黑盒
//     断言「被逐出的恰是 key0」或「恰好丢 1 条」（回读 miss 自身会 re-insert
//        并再逐出，级联使计数只可观测下界 ≥1）；只断言「≤1024 全保留」与
//        「1025 后必丢 ≥1」这两个确定性性质。被逐出 key 切回后记忆从头开始
//        （miss 开空仓）由由①②的 -1 读数直接体现。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_d_switch_sample_memory_evicts_beyond_capacity) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["boost_ema"] = 0.5;   // β=0.5：2 轮 0.5→0.75
    a.configure(p);

    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}};
    std::vector<std::array<float, 4>> b = {{0.4f, 0.4f, 0.6f, 0.6f}};
    std::vector<std::vector<float>> s = {{0.0f}};

    // ① 填满 1024 个 key（0..1023），每个建记忆 0.75
    for (uint64_t k = 0; k < 1024; ++k) {
        a.switch_sample_memory(k);
        for (int i = 0; i < 2; ++i) {
            auto rr = a.assign(c, b, s, kGt);
            DEBUG_EXPECT_TRUE(rr.ok());
        }
        DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.75f, 1e-6f);   // 每仓建至 0.75
    }
    // 逐个回读：1024 条全命中（全 hit 无 insert → 不可能逐出，断言确定）
    for (uint64_t k = 0; k < 1024; ++k) {
        a.switch_sample_memory(k);
        DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.75f, 1e-6f);   // 容量内全保留
    }

    // ② 第 1025 个 key → 超限（size>1024）逐出 1 条
    a.switch_sample_memory(1024);

    // 回读老 key：断言 ≥1 个记忆已丢（无容量保护的实现 count=0 → 红）
    int lost = 0;
    for (uint64_t k = 0; k < 1024; ++k) {
        a.switch_sample_memory(k);
        if (a.q_ema_at(0) == -1.0f) {
            ++lost;
            break;   // 找到即止：miss 的 re-insert 会再逐出，避免级联污染计数
        }
    }
    DEBUG_EXPECT_TRUE(lost >= 1);   // 1025 条必逐出 ≥1（「≤1024 全保留」+ 此条 = 恰 1024 容量）
    // 被逐出 key 的记忆从头开始：miss 开空仓 → 活跃未挂载读 -1，assign 后
    // 从 0 起算（β=0.5 首轮 (1−β)×iou=0.5，非恢复路径的 0.75）
    if (lost >= 1) {
        auto r = a.assign(c, b, s, kGt);
        DEBUG_EXPECT_TRUE(r.ok());
        DEBUG_EXPECT_FLOAT_EQ(a.q_ema_at(0), 0.5f, 1e-6f);
    }
}

// ==============================================================================
// E 组：输入防御组（长度不一致 / 空输入 / 越界 / 退化几何 / topk 边界）
// 实现现状：anchor_centers 短于 pred_boxes 时逐锚回退 pred_box 中心（安全）；
//           pred_scores 空或首行空 → num_classes=0 走提前返回全负（安全）；
//           多余的 anchor_centers / pred_scores 行按 num_pred=pred_boxes.size()
//           截断忽略（安全）。本组按实际行为断言。
// ==============================================================================

// E1. anchor_centers 空 → 全部回退 pred_box 中点（修复轮 P1-1：原用例 box=GT 使
//     box 中点 = GT 中心（ρ=0 ⇒ w_geo=1），单锚下正常选择路径与回退失效落入贪心
//     兜底的路径输出恒等——回退错误实现（按 (0,0)/按 GT 中心/视为不在 GT）全过
//     断言零区分力；改用偏置框后以 target_weights 精确金标判别）。
//   子用例① box={0.4,0.4,0.5,0.5}：中点 (0.45,0.45) ∈ GT 但 ≠ GT 中心 (0.5,0.5)。
//     IoU = 0.01/0.04 = 0.25；ρ² = 2×0.05² = 0.005 ⇒ w_geo = 1−0.005/0.08 = 0.9375。
//     正确回退 → 中点 ∈ GT 成候选 → 正常路径 w=0.9375；
//     回退错取 (0,0)/视为不在 GT → 无候选 → 贪心兜底 w=1.0（0.9375 断言必红）。
//     （单锚正常路径 soft = max(1×iou, floor×iou) = iou = 兜底 clamp(iou)，
//       soft 对此不判别——判别通道全在 w；GT 中心回退在此子用例仍成候选
//       输出同正确实现，由子用例②捕获。）
//   子用例② box={0.55,0.55,0.75,0.75}：中点 (0.65,0.65) ∉ GT 但 IoU=0.0025/0.0775
//     ≈ 0.0322581 > 0（仍有效几何）。
//     正确回退 → 中点 ∉ GT → 无候选 → 贪心兜底 w=1.0（不叠 geo，R3a 语义）；
//     回退错取 GT 中心 (0.5,0.5) → ∈ GT 成候选 → 正常路径 w = w_geo = 1−0.045/0.08
//     = 0.4375（1.0 断言必红）。
//   两子用例合取覆盖三种错误实现：(0,0)/不在GT 由①捕获、GT 中心由②捕获。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_e_anchor_centers_empty_fallback_box_center) {
    std::vector<std::vector<float>> s = {{0.0f}};

    // ── 子用例①：中点 ∈ GT 且 ≠ GT 中心 ──
    {
        std::vector<std::array<float, 4>> b = {{0.4f, 0.4f, 0.5f, 0.5f}};

        // 回退路径：centers 空
        CqglwTaaAssigner a_fb;
        auto r_fb = a_fb.assign({}, b, s, kGt);
        DEBUG_EXPECT_TRUE(r_fb.ok());

        // 显式路径：显式传 box 中点 (0.45,0.45)
        CqglwTaaAssigner a_ex;
        std::vector<std::pair<float, float>> c_ex = {{0.45f, 0.45f}};
        auto r_ex = a_ex.assign(c_ex, b, s, kGt);
        DEBUG_EXPECT_TRUE(r_ex.ok());

        // 正确回退金标：候选 → 阶段A 正常路径，soft=iou=0.25、w=w_geo=0.9375
        DEBUG_EXPECT_EQ(r_fb.value().num_pos, 1);
        DEBUG_EXPECT_EQ(r_fb.value().target_gt_inds[0], 0);
        DEBUG_EXPECT_FLOAT_EQ(r_fb.value().target_scores[0], 0.25f, 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(r_fb.value().target_weights[0], 0.9375f, 1e-6f);
        // 与显式传中点逐值一致（回退取的就是 box 中点）
        DEBUG_EXPECT_EQ(r_ex.value().num_pos, 1);
        DEBUG_EXPECT_FLOAT_EQ(r_fb.value().target_scores[0],
                              r_ex.value().target_scores[0], 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(r_fb.value().target_weights[0],
                              r_ex.value().target_weights[0], 1e-6f);
        // 错误回退（(0,0)/不在 GT）→ 兜底 w=1.0 ⇒ 上面 0.9375 断言必红，
        // 此处再显式钉住「与兜底值 1.0 至少差 0.06」（0.9375 vs 1.0 判别间距 0.0625）
        DEBUG_EXPECT_TRUE(std::fabs(r_fb.value().target_weights[0] - 1.0f) > 0.06f);
    }

    // ── 子用例②：中点 ∉ GT、IoU>0 —— 捕获「按 GT 中心回退」错误实现 ──
    {
        std::vector<std::array<float, 4>> b = {{0.55f, 0.55f, 0.75f, 0.75f}};

        CqglwTaaAssigner a_fb;
        auto r_fb = a_fb.assign({}, b, s, kGt);
        DEBUG_EXPECT_TRUE(r_fb.ok());

        CqglwTaaAssigner a_ex;
        std::vector<std::pair<float, float>> c_ex = {{0.65f, 0.65f}};   // = box 中点
        auto r_ex = a_ex.assign(c_ex, b, s, kGt);
        DEBUG_EXPECT_TRUE(r_ex.ok());

        // 正确回退：中点 (0.65,0.65) ∉ GT → 无候选 → 贪心兜底补入：
        //   soft = clamp(iou) = 0.0322581、w = 1.0（R3a 不叠 geo）
        DEBUG_EXPECT_EQ(r_fb.value().num_pos, 1);
        DEBUG_EXPECT_EQ(r_fb.value().target_gt_inds[0], 0);
        DEBUG_EXPECT_FLOAT_EQ(r_fb.value().target_scores[0], 0.0322581f, 1e-5f);
        DEBUG_EXPECT_FLOAT_EQ(r_fb.value().target_weights[0], 1.0f, 0.0f);
        // 与显式传中点逐值一致（同走兜底路径，逐位相同）
        DEBUG_EXPECT_EQ(r_ex.value().num_pos, 1);
        DEBUG_EXPECT_FLOAT_EQ(r_fb.value().target_scores[0],
                              r_ex.value().target_scores[0], 0.0f);
        DEBUG_EXPECT_FLOAT_EQ(r_fb.value().target_weights[0],
                              r_ex.value().target_weights[0], 0.0f);
        // GT 中心错误回退 → 候选 → 正常路径 w_geo = 1−0.045/0.08 = 0.4375
        // ⇒ 上面 w=1.0（0 容差）断言必红；该实现的显式对照路径读 1.0、
        //   回退路径读 0.4375 ⇒ 逐值一致断言同时必红（双重判别）
    }
}

// E2. anchor_centers 短于 pred_boxes（1 < 2）→ 已有行用显式、缺行回退 box 中心，
//     不越界不崩溃、两锚都成候选
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_e_anchor_centers_short_partial_fallback) {
    CqglwTaaAssigner a;
    std::vector<std::pair<float, float>> c = {{0.45f, 0.45f}};   // 只给 1 行
    std::vector<std::array<float, 4>> b = {
        {0.42f, 0.42f, 0.48f, 0.48f},   // a0：显式 center ∈ GT
        {0.4f, 0.4f, 0.6f, 0.6f},       // a1：回退 box 中心 (0.5,0.5) ∈ GT
    };
    std::vector<std::vector<float>> s = {{0.0f}, {0.0f}};
    auto r = a.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_EQ(r.value().num_pos, 2);
    DEBUG_EXPECT_EQ(r.value().target_classes[0], 0);
    DEBUG_EXPECT_EQ(r.value().target_classes[1], 0);
}

// E3. pred_scores 空 / 首行空 → num_classes=0 走提前返回：ok、全负、
//     target_weights 全 1（保持初始化值不填 falloff）、num_neg=num_pred
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_e_pred_scores_empty_all_negative) {
    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}, {0.3f, 0.3f}};
    std::vector<std::array<float, 4>> b = {
        {0.4f, 0.4f, 0.6f, 0.6f}, {0.25f, 0.25f, 0.35f, 0.35f}};

    // ① scores 完全空
    CqglwTaaAssigner a1;
    auto r1 = a1.assign(c, b, {}, kGt);
    DEBUG_EXPECT_TRUE(r1.ok());
    DEBUG_EXPECT_EQ(r1.value().num_pos, 0);
    DEBUG_EXPECT_EQ(r1.value().num_neg, 2);
    for (int cls : r1.value().target_classes) DEBUG_EXPECT_EQ(cls, -1);
    for (float w : r1.value().target_weights) DEBUG_EXPECT_FLOAT_EQ(w, 1.0f, 0.0f);

    // ② 首行空向量（num_classes=0 同路径）
    CqglwTaaAssigner a2;
    auto r2 = a2.assign(c, b, {{}, {}}, kGt);
    DEBUG_EXPECT_TRUE(r2.ok());
    DEBUG_EXPECT_EQ(r2.value().num_pos, 0);
    DEBUG_EXPECT_EQ(r2.value().num_neg, 2);
    for (float w : r2.value().target_weights) DEBUG_EXPECT_FLOAT_EQ(w, 1.0f, 0.0f);
}

// E4. pred_scores 行数(3) > pred_boxes 行数(2) → 多余行忽略，输出按 num_pred=2
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_e_pred_scores_longer_than_boxes) {
    CqglwTaaAssigner a;
    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}, {0.45f, 0.45f}};
    std::vector<std::array<float, 4>> b = {
        {0.4f, 0.4f, 0.6f, 0.6f}, {0.42f, 0.42f, 0.48f, 0.48f}};
    std::vector<std::vector<float>> s = {{0.0f}, {0.0f}, {9.9f}};   // 3 行
    auto r = a.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(r.value().target_classes.size()), 2);   // 按 2 锚
    DEBUG_EXPECT_EQ(r.value().num_pos, 2);
    DEBUG_EXPECT_EQ(r.value().num_neg, 0);
}

// E5. GT class 越界（class_id=7 超出 2 类）→ score 保持 0（守卫挡下）、
//     候选判定不受影响、target_classes 原样输出 7、soft 走阶段A 公式正常。
//     修复轮 P1-2：原断言（num_pos/classes/soft/w）在守卫被移除（pred_scores[i][7]
//     读垃圾 UB、score 矩阵非 0）时同样全过、零判别力；补 q_align 读数断言——
//     首轮默认 λ=0.9：守卫在 ⇒ s=0 ⇒ align = (0+eps)^0.5×(1+eps)^6 = sqrt(1e-9)
//     ≈ 3.1622777e-5 ⇒ q_align = 0.1×align ≈ 3.1622777e-6；
//     守卫失效 ⇒ 垃圾 score ⇒ align 数量级偏离 ⇒ 读数必红。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_e_gt_class_out_of_range_safe) {
    CqglwTaaAssigner a;
    std::vector<Target> gt = {Target{7, 0.4f, 0.4f, 0.6f, 0.6f}};
    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}};
    std::vector<std::array<float, 4>> b = {{0.4f, 0.4f, 0.6f, 0.6f}};
    std::vector<std::vector<float>> s = {{0.3f, 0.8f}};   // 仅 2 类，class 7 越界

    auto r = a.assign(c, b, s, gt);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_EQ(r.value().num_pos, 1);
    DEBUG_EXPECT_EQ(r.value().target_classes[0], 7);      // 越界类 id 原样输出
    // 阶段A soft 只依赖 iou（单候选 best=自身）→ iou=1 ⇒ soft=1
    DEBUG_EXPECT_FLOAT_EQ(r.value().target_scores[0], 1.0f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(r.value().target_weights[0], 1.0f, 1e-6f);   // ρ=0
    // 判别读数：守卫在 ⇒ s=0 ⇒ q_align 首轮 = 0.1×sqrt(1e-9) ≈ 3.1622777e-6；
    // 守卫移除 ⇒ pred_scores[i][7] 垃圾 ⇒ s>0 ⇒ align≥sqrt(s+eps) ≫ sqrt(eps) 必红
    DEBUG_EXPECT_FLOAT_EQ(a.q_align_at(0), 3.1622777e-6f, 1e-10f);
}

// E6. 退化 GT（零尺寸 l==t==r==b）→ center 落在边界可进 in_gt 掩码，但 IoU 恒 0
//     → 无候选；兜底 compute_iou 全 0 → 补不进 → 零正样本安全返回
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_e_degenerate_gt_zero_size_safe) {
    CqglwTaaAssigner a;
    std::vector<Target> gt = {Target{0, 0.5f, 0.5f, 0.5f, 0.5f}};   // 零面积
    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}};
    std::vector<std::array<float, 4>> b = {{0.4f, 0.4f, 0.6f, 0.6f}};
    std::vector<std::vector<float>> s = {{0.0f}};

    auto r = a.assign(c, b, s, gt);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_EQ(r.value().num_pos, 0);   // 无候选且兜底 IoU=0 补不进
    DEBUG_EXPECT_EQ(r.value().num_neg, 1);
    DEBUG_EXPECT_EQ(r.value().target_classes[0], -1);
    DEBUG_EXPECT_FLOAT_EQ(r.value().target_weights[0], 1.0f, 0.0f);
}

// E7. topk 边界：5 候选单 GT
//     topk=1 → 恰 1 正样本且为 score 最高者（logit 5 的 a0）；
//     topk=100（≫ 候选数）→ 全部 5 个入选
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_e_topk_bounds) {
    std::vector<std::pair<float, float>> c = {
        {0.45f, 0.45f}, {0.45f, 0.55f}, {0.55f, 0.45f}, {0.55f, 0.55f}, {0.5f, 0.5f}};
    std::vector<std::array<float, 4>> b(5, {0.4f, 0.4f, 0.6f, 0.6f});   // 全 iou=1
    std::vector<std::vector<float>> s = {
        {5.0f}, {4.0f}, {3.0f}, {2.0f}, {1.0f}};   // score 键 a0 最高

    // topk=1：只选 score 最高的 a0
    CqglwTaaAssigner a1;
    std::map<std::string, std::any> p1;
    p1["topk"] = 1;
    a1.configure(p1);
    auto r1 = a1.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r1.ok());
    DEBUG_EXPECT_EQ(r1.value().num_pos, 1);
    DEBUG_EXPECT_EQ(r1.value().target_classes[0], 0);
    for (int i = 1; i < 5; ++i) DEBUG_EXPECT_EQ(r1.value().target_classes[i], -1);

    // topk=100 ≫ 5：全选
    CqglwTaaAssigner a2;
    std::map<std::string, std::any> p2;
    p2["topk"] = 100;
    a2.configure(p2);
    auto r2 = a2.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r2.ok());
    DEBUG_EXPECT_EQ(r2.value().num_pos, 5);
    DEBUG_EXPECT_EQ(r2.value().num_neg, 0);
    for (int cls : r2.value().target_classes) DEBUG_EXPECT_EQ(cls, 0);
    // 全部 iou=1、best=1 ⇒ 阶段A soft = max(1^6×1, 0.5×1) = 1
    for (float sc : r2.value().target_scores) DEBUG_EXPECT_FLOAT_EQ(sc, 1.0f, 1e-6f);
}

// E8. 空 pred（num_pred=0）+ 非空 GT → 提前返回：ok、size 全 0、
//     q_ema/q_align 未挂载（size 0 → 读 -1）
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_e_empty_pred_safe) {
    CqglwTaaAssigner a;
    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}};
    std::vector<std::vector<float>> s = {{0.0f}};
    auto r = a.assign(c, {}, s, kGt);   // pred_boxes 空
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_EQ(r.value().num_pos, 0);
    DEBUG_EXPECT_EQ(r.value().num_neg, 0);
    DEBUG_EXPECT_TRUE(r.value().target_classes.empty());
    DEBUG_EXPECT_TRUE(r.value().target_weights.empty());
    DEBUG_EXPECT_EQ(a.q_ema_at(0), -1.0f);
    DEBUG_EXPECT_EQ(a.q_align_at(0), -1.0f);
}

// ==============================================================================
// F 组：多 GT 竞争组
// ==============================================================================

// F1. 两 GT 重叠区锚点归属：序号小者先占、已分配跳过（topk=13）：
//     GT0=(0.4..0.6) 类0、GT1=(0.45..0.65) 类1；
//     a0 center (0.5,0.5) 双候选 → 归 GT0（j=0 先处理）；
//     a1 center (0.62,0.62) 仅 GT1 候选 → 归 GT1；
//     a1 的 w 走阶段A 正常公式 w_geo = 1−0.0098/0.08 = 0.8775 ——
//     若 a0 被 GT1 错误重复占用/跳过逻辑坏导致 a1 走兜底（w=1.0）必红。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_f_overlap_anchor_goes_to_lower_gt_index) {
    std::vector<Target> gts = {
        Target{0, 0.4f, 0.4f, 0.6f, 0.6f},
        Target{1, 0.45f, 0.45f, 0.65f, 0.65f},
    };
    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}, {0.62f, 0.62f}};
    std::vector<std::array<float, 4>> b = {
        {0.42f, 0.42f, 0.58f, 0.58f},   // a0：双候选（center ∈ 两 GT）
        {0.58f, 0.58f, 0.66f, 0.66f},   // a1：仅 GT1（center 0.62 > 0.6 ∉ GT0）
    };
    std::vector<std::vector<float>> s = {{0.0f}, {0.0f}};

    CqglwTaaAssigner a;   // 默认 topk=13、首轮阶段A
    auto r = a.assign(c, b, s, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 2);
    DEBUG_EXPECT_EQ(res.num_neg, 0);
    // a0 → GT0（序号小者先占）
    DEBUG_EXPECT_EQ(res.target_gt_inds[0], 0);
    DEBUG_EXPECT_EQ(res.target_classes[0], 0);
    // a1 → GT1（a0 已被占，GT1 正常选择拿 a1 而非兜底）
    DEBUG_EXPECT_EQ(res.target_gt_inds[1], 1);
    DEBUG_EXPECT_EQ(res.target_classes[1], 1);
    // a0 对 GT0：中心 = GT0 中心 → w_geo = 1
    DEBUG_EXPECT_FLOAT_EQ(res.target_weights[0], 1.0f, 1e-6f);
    // a1 对 GT1：中心 (0.62,0.62)、GT1 中心 (0.55,0.55)
    //   ρ² = 2×0.07² = 0.0098、gt_diag²=0.08 ⇒ w = 1−0.1225 = 0.8775
    //   （走兜底会是 1.0 → 本断言判别 a1 确由正常选择产生）
    DEBUG_EXPECT_FLOAT_EQ(res.target_weights[1], 0.8775f, 1e-5f);
}

// F1b. 同几何 topk=1：GT0 先占 a0；GT1 排序 a0 键更高但已占 → skip → 拿 a1
//      （skip 判别同 F1：a1 w=0.8775 走正常路径，兜底会是 1.0）
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_f_assigned_anchor_skipped_topk1) {
    std::vector<Target> gts = {
        Target{0, 0.4f, 0.4f, 0.6f, 0.6f},
        Target{1, 0.45f, 0.45f, 0.65f, 0.65f},
    };
    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}, {0.62f, 0.62f}};
    std::vector<std::array<float, 4>> b = {
        {0.42f, 0.42f, 0.58f, 0.58f},
        {0.58f, 0.58f, 0.66f, 0.66f},
    };
    // a0 对 GT1 的键 = sigmoid(5)=0.993 > a1 的 sigmoid(1)=0.731 → GT1 排序 a0 在前
    std::vector<std::vector<float>> s = {{5.0f, 5.0f}, {0.0f, 1.0f}};

    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["topk"] = 1;
    a.configure(p);
    auto r = a.assign(c, b, s, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 2);
    DEBUG_EXPECT_EQ(res.target_gt_inds[0], 0);   // GT0 键最高 → a0
    DEBUG_EXPECT_EQ(res.target_gt_inds[1], 1);   // GT1 跳过已占 a0 → a1
    DEBUG_EXPECT_FLOAT_EQ(res.target_weights[1], 0.8775f, 1e-5f);   // 正常路径非兜底
}

// F2. 饥饿 GT 触发贪心兜底（R3a per-GT）：GT1 唯一候选 a0 被 GT0 抢占 →
//     正常选择后 GT1 零正样本 → 兜底从全部未占用 anchor 取 IoU 最大者 a1：
//       a1 对 GT1 IoU = 0.0225/0.0575 = 0.3913043 ⇒ soft=clamp(iou)=0.3913043、w=1
//       GT0 正常路径 a0：iou=0.0256/0.04=0.64 ⇒ 阶段A soft=0.64（不受兜底影响）
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_f_starved_gt_triggers_fallback) {
    std::vector<Target> gts = {
        Target{0, 0.4f, 0.4f, 0.6f, 0.6f},
        Target{1, 0.45f, 0.45f, 0.65f, 0.65f},
    };
    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}, {0.7f, 0.7f}};
    std::vector<std::array<float, 4>> b = {
        {0.42f, 0.42f, 0.58f, 0.58f},   // a0：双候选被 GT0 占
        {0.5f, 0.5f, 0.7f, 0.7f},       // a1：center ∉ 两 GT、对 GT1 IoU>0
    };
    std::vector<std::vector<float>> s = {{0.0f}, {0.0f}};

    CqglwTaaAssigner a;   // greedy_fallback 默认 true
    auto r = a.assign(c, b, s, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 2);
    // GT0 正常路径：a0 soft = 单候选 best = 自己 IoU = 0.64、w_geo（中心重合）=1
    DEBUG_EXPECT_EQ(res.target_gt_inds[0], 0);
    DEBUG_EXPECT_FLOAT_EQ(res.target_scores[0], 0.64f, 1e-5f);
    // GT1 饥饿 → 兜底补 a1：soft=clamp(0.3913043)、w=1.0（不叠 geo）
    DEBUG_EXPECT_EQ(res.target_gt_inds[1], 1);
    DEBUG_EXPECT_EQ(res.target_classes[1], 1);
    DEBUG_EXPECT_FLOAT_EQ(res.target_scores[1], 0.3913043f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(res.target_weights[1], 1.0f, 0.0f);
}

// F3. 对照：greedy_fallback=false → 饥饿 GT1 保持零正样本（证明 F2 的补入
//     确实来自 per-GT 兜底）
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_f_fallback_off_starved_stays_empty) {
    std::vector<Target> gts = {
        Target{0, 0.4f, 0.4f, 0.6f, 0.6f},
        Target{1, 0.45f, 0.45f, 0.65f, 0.65f},
    };
    std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}, {0.7f, 0.7f}};
    std::vector<std::array<float, 4>> b = {
        {0.42f, 0.42f, 0.58f, 0.58f},
        {0.5f, 0.5f, 0.7f, 0.7f},
    };
    std::vector<std::vector<float>> s = {{0.0f}, {0.0f}};

    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["greedy_fallback"] = false;
    a.configure(p);
    auto r = a.assign(c, b, s, gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 1);                 // 仅 GT0 的 a0
    DEBUG_EXPECT_EQ(res.target_gt_inds[0], 0);
    DEBUG_EXPECT_EQ(res.target_gt_inds[1], -1);      // GT1 饥饿且兜底关 → 全负
    DEBUG_EXPECT_EQ(res.target_classes[1], -1);
}

// F4. R3b falloff_skip_starved_gt：饥饿 GT 中心区负样本豁免 falloff 加权。
//     轮1-2：a0/a1→GT0、a2→GT1（iou=1/9，β=0.5 → q(a2): 0.0556→0.0833333）；
//     轮3：a2 换框与 GT1 无交叠（center 仍在 GT1 内）→ GT1 失去全部候选 → 饥饿
//       （且全锚对 GT1 IoU=0 兜底补不进），a2 掉为负样本：
//       默认关：w = 1+(5−1)×0.0833333 = 1.3333333（更新前 q）
//       开启：a2 ∈ 饥饿 GT1 中心区（in_gt）→ 豁免 → w 精确 1.0
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_f_falloff_skip_starved_gt_exempt) {
    std::vector<Target> gts = {
        Target{0, 0.3f, 0.3f, 0.7f, 0.7f},
        Target{1, 0.2f, 0.2f, 0.21f, 0.21f},   // 微 GT（仅容纳 a2 中心）
    };
    std::vector<std::pair<float, float>> c = {
        {0.4f, 0.4f}, {0.6f, 0.6f}, {0.205f, 0.205f}};
    std::vector<std::vector<float>> s = {
        {0.5f, 0.5f}, {0.5f, 0.5f}, {0.5f, 0.5f}};
    const std::vector<std::array<float, 4>> b12 = {
        {0.35f, 0.35f, 0.65f, 0.65f},   // a0：GT0 候选 iou=0.09/0.16=0.5625
        {0.5f, 0.5f, 0.7f, 0.7f},       // a1：GT0 候选 iou=0.04/0.16=0.25
        {0.19f, 0.19f, 0.22f, 0.22f},   // a2：GT1 候选 iou=1/9
    };
    // 轮3：a2 换框 → 与 GT1 无交叠（IoU=0，center 仍在 GT1 → in_gt=1 非候选）
    std::vector<std::array<float, 4>> b3 = b12;
    b3[2] = {0.5f, 0.5f, 0.55f, 0.55f};

    auto build = [](bool skip) {
        CqglwTaaAssigner asg;
        std::map<std::string, std::any> pp;
        pp["boost_ema"] = 0.5;                     // β=0.5 → q 快速分化
        pp["falloff_skip_starved_gt"] = skip;      // R3b 开关
        asg.configure(pp);
        return asg;
    };
    auto round12 = [&](CqglwTaaAssigner& asg) {
        for (int k = 0; k < 2; ++k) {
            auto rr = asg.assign(c, b12, s, gts);
            DEBUG_EXPECT_TRUE(rr.ok());
            DEBUG_EXPECT_EQ(rr.value().num_pos, 3);   // a0/a1→GT0、a2→GT1
        }
    };

    CqglwTaaAssigner off_a = build(false);
    CqglwTaaAssigner on_a = build(true);
    round12(off_a);
    round12(on_a);
    // q(a2) = β 链收敛：0 → 0.0555556 → 0.0833333（两侧一致）
    DEBUG_EXPECT_FLOAT_EQ(off_a.q_ema_at(2), 0.0833333f, 1e-5f);
    DEBUG_EXPECT_FLOAT_EQ(on_a.q_ema_at(2), 0.0833333f, 1e-5f);

    // 轮3：a2 掉负、GT1 饥饿
    auto r3_off = off_a.assign(c, b3, s, gts);
    auto r3_on = on_a.assign(c, b3, s, gts);
    DEBUG_EXPECT_TRUE(r3_off.ok() && r3_on.ok());
    DEBUG_EXPECT_EQ(r3_off.value().target_classes[2], -1);
    DEBUG_EXPECT_EQ(r3_on.value().target_classes[2], -1);
    DEBUG_EXPECT_EQ(r3_off.value().num_pos, 2);      // GT1 饥饿且兜底补不进
    DEBUG_EXPECT_EQ(r3_on.value().num_pos, 2);
    // 默认关：现行为 w = 1+4×0.0833333 = 1.3333333
    DEBUG_EXPECT_FLOAT_EQ(r3_off.value().target_weights[2], 1.3333333f, 1e-4f);
    // 开启：饥饿 GT 中心区豁免 → w 精确 1.0（判别开关生效）
    DEBUG_EXPECT_FLOAT_EQ(r3_on.value().target_weights[2], 1.0f, 0.0f);
    // 非豁免锚（a0/a1 正样本）两侧行为一致。
    // 【P2-6 注释诚实化·结构不动】近恒真旁证：falloff_skip_starved_gt 只影响
    // 6b 步负样本权重填充，正样本 w 走阶段A 公式与该开关无关——本断言对开关
    // 实现正确与否无判别力（两侧恒等），仅作「开关未越权改动正样本」的回归烟测，
    // 不可当作豁免逻辑本身的证据（豁免逻辑的判别力在上面 w=1.3333333 vs 1.0 对照）。
    DEBUG_EXPECT_FLOAT_EQ(r3_off.value().target_weights[0],
                          r3_on.value().target_weights[0], 0.0f);
}

// E9. score 取列必须按 gt.class_id（修复轮边界补测）：GT 类 id=1、双列分数
//     构造两锚在「列0 排序」与「列1 排序」下胜者相反：
//       a0 {5,1}：sigmoid 列0≈0.993 / 列1≈0.731；a1 {0,4}：列0=0.5 / 列1≈0.982。
//     阶段A 选样键 = score[i][gt.class] = 列1 ⇒ a1（0.982）胜；
//     若实现错用列0 ⇒ a0 胜 → target 断言必红。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_e_score_column_follows_gt_class_id) {
    CqglwTaaAssigner a;
    std::map<std::string, std::any> p;
    p["topk"] = 1;
    a.configure(p);

    std::vector<Target> gt = {Target{1, 0.4f, 0.4f, 0.6f, 0.6f}};   // 类 1
    std::vector<std::pair<float, float>> c = {{0.47f, 0.47f}, {0.53f, 0.53f}};
    // 双锚同 IoU（居中 0.5），选样纯由 score 列决定
    std::vector<std::array<float, 4>> b = {
        centered_box(std::sqrt(0.02f)), centered_box(std::sqrt(0.02f))};
    std::vector<std::vector<float>> s = {{5.0f, 1.0f}, {0.0f, 4.0f}};

    auto r = a.assign(c, b, s, gt);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_EQ(res.num_pos, 1);
    // 按列1（gt.class_id=1）：a1 sigmoid(4)≈0.982 > a0 sigmoid(1)≈0.731 → a1 胜
    DEBUG_EXPECT_EQ(res.target_gt_inds[1], 0);
    DEBUG_EXPECT_EQ(res.target_classes[1], 1);
    DEBUG_EXPECT_EQ(res.target_classes[0], -1);   // 错用列0 会反转 → 必红
}

// F5. 多 GT 下 q_align「代表 align = 对各候选 GT 的 align 最大者」语义
//     （修复轮边界补测）：anchor a0 同时是 GT0/GT1 双候选（center ∈ 两 GT、
//     IoU>0），两 GT 因 IoU 不同且类列 logit 不同给出显著不同的 align。
//     GT0=(0.4..0.6) 类0、GT1=(0.45..0.65) 类1；logit 列值 ⇔ align 对比度
//     由 s=0.5 vs s≈0.0474 与 iou 0.64 vs 0.347 共同拉开（两 align 差 ~2 个数量级，
//     取错必红）。双子用例交换「max 落在首/末候选」，合取覆盖三种错误实现：
//       子A max=GT0（首）：误取末候选/求和必红（取首恰对 → 由子B 捕）；
//       子B max=GT1（末）：误取首候选/求和必红（取末恰对 → 由子A 捕）。
//     λ=0（q_align 直读本轮代表 align）先验金标；再 λ=0.9 验证代表值进滑窗：
//     q = 0.9×0 + 0.1×rep = 0.1×rep。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_f_q_align_rep_is_max_over_candidates) {
    std::vector<Target> gts = {
        Target{0, 0.4f, 0.4f, 0.6f, 0.6f},
        Target{1, 0.45f, 0.45f, 0.65f, 0.65f},
    };
    // 两 GT 对角线² 均 = 0.08；center (0.5,0.5) ∈ 两 GT（双候选前提）
    const double iou_in_gt0 = 0.0256 / 0.04;      // box ⊂ GT0 ⇒ 0.64
    const double iou_out_gt0 = 0.0169 / 0.0487;   // box∩GT0 部分 ⇒ 0.3470226
    const double s_zero = 0.5;                    // sigmoid(0)
    const double s_low = 1.0 / (1.0 + std::exp(3.0));   // sigmoid(-3) ≈ 0.0474259

    auto rep_golden = [](double s, double iou) {
        return std::pow(s, 0.5) * std::pow(iou, 6.0);   // α=0.5、β=6（默认）
    };

    // ── 子A：box ⊂ GT0（iou0=0.64）、列0 高分 ⇒ max = align0（首候选）──
    //   box=(0.42,0.42,0.58,0.58) ⊂ GT0；对 GT1 交叠 (0.45..0.58)²=0.0169
    {
        std::vector<std::array<float, 4>> b = {{0.42f, 0.42f, 0.58f, 0.58f}};
        std::vector<std::vector<float>> s = {{0.0f, -3.0f}};   // 列0 s=0.5、列1 s≈0.0474
        const double a0 = rep_golden(s_zero, iou_in_gt0);      // ≈ 0.048592
        const double a1 = rep_golden(s_low, iou_out_gt0);      // ≈ 0.0003803
        DEBUG_EXPECT_TRUE(a0 > a1 * 100.0);   // 前置：对比度足够，取错必红

        // λ=0：q_align 直读代表 align = max = a0（取末读 a1、求和读 a0+a1 → 红）
        CqglwTaaAssigner a0g;
        std::map<std::string, std::any> p0;
        p0["align_ema"] = 0.0;
        a0g.configure(p0);
        auto r0 = a0g.assign({{0.5f, 0.5f}}, b, s, gts);
        DEBUG_EXPECT_TRUE(r0.ok());
        DEBUG_EXPECT_FLOAT_EQ(a0g.q_align_at(0), static_cast<float>(a0), 1e-5f);
        DEBUG_EXPECT_TRUE(std::fabs(a0g.q_align_at(0) - static_cast<float>(a1)) > 1e-5f);

        // λ=0.9：q = 0.1×rep（首轮全 0 起）
        CqglwTaaAssigner a9;
        std::map<std::string, std::any> p9;
        p9["align_ema"] = 0.9;
        a9.configure(p9);
        auto r9 = a9.assign({{0.5f, 0.5f}}, b, s, gts);
        DEBUG_EXPECT_TRUE(r9.ok());
        DEBUG_EXPECT_FLOAT_EQ(a9.q_align_at(0), static_cast<float>(0.1 * a0), 1e-6f);
    }

    // ── 子B：box ⊂ GT1（iou1=0.64）、列1 高分 ⇒ max = align1（末候选）──
    //   box=(0.47,0.47,0.63,0.63) ⊂ GT1；对 GT0 交叠 (0.47..0.6)²=0.0169
    {
        std::vector<std::array<float, 4>> b = {{0.47f, 0.47f, 0.63f, 0.63f}};
        std::vector<std::vector<float>> s = {{-3.0f, 0.0f}};   // 列0 s≈0.0474、列1 s=0.5
        const double a0 = rep_golden(s_low, iou_out_gt0);      // ≈ 0.0003803（GT0）
        const double a1 = rep_golden(s_zero, iou_in_gt0);      // ≈ 0.048592（GT1）
        DEBUG_EXPECT_TRUE(a1 > a0 * 100.0);

        CqglwTaaAssigner a0g;
        std::map<std::string, std::any> p0;
        p0["align_ema"] = 0.0;
        a0g.configure(p0);
        auto r0 = a0g.assign({{0.5f, 0.5f}}, b, s, gts);
        DEBUG_EXPECT_TRUE(r0.ok());
        // max = 末候选（GT1）：误取首候选读 a0≈0.00038、求和读 a0+a1 → 双必红
        DEBUG_EXPECT_FLOAT_EQ(a0g.q_align_at(0), static_cast<float>(a1), 1e-5f);
        DEBUG_EXPECT_TRUE(std::fabs(a0g.q_align_at(0) - static_cast<float>(a0)) > 1e-5f);
    }
}

// ------------------------------------------------------------------------------
// min_pos_iou 选样过滤金标（修复方向 B：IoU 阈值截断；贪心兜底不过此键过滤）
// 共用几何（三锚全部⊂ GT(0.4..0.6)，GT 面积 0.04，三锚 center 均 ∈ GT）：
//   a0 = (0.42,0.42,0.58,0.58)：∩=0.16²=0.0256 ⇒ IoU = 0.0256/0.04 = 0.64（手算）
//   a1 = (0.50,0.50,0.60,0.60)：∩=0.10²=0.01  ⇒ IoU = 0.01/0.04  = 0.25（手算）
//   a2 = (0.44,0.44,0.56,0.56)：∩=0.12²=0.0144 ⇒ IoU = 0.0144/0.04 = 0.36（手算）
// min_pos_iou=0.3 ⇒ 过滤式 `iou < 0.3` 只掉 a1（0.25<0.3）；0 = 关闭三锚全进。
// ------------------------------------------------------------------------------

// F6. order 分支过滤 + 缺省位级保旧对照：
//   min_pos_iou=0.3 ⇒ num_pos=2（a0/a2）、a1 保持负样本（-1）；
//   阶段A soft 手算（iou_best = 已选正样本 max = 0.64，γ=6、floor=0.5）：
//     a0 = max((0.64/0.64)^6×0.64, 0.5×0.64) = 0.64
//     a2 = max((0.36/0.64)^6×0.64, 0.5×0.36) = max(0.020273…, 0.18) = 0.18（线性下限占优）
//     w：a0/a2 center=(0.5,0.5)=GT 中心 ⇒ ρ²=0 ⇒ w_geo=1
//   对照：显式 0 三锚全进 num_pos=3；未注入实例与显式 0 逐元素位级一致（容差 0）
//   ——「缺省与未加此键逐位一致」的直接证据。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_f_min_pos_iou_filters_order_branch) {
    const std::vector<std::array<float, 4>> b = {
        {0.42f, 0.42f, 0.58f, 0.58f},   // a0 IoU 0.64
        {0.50f, 0.50f, 0.60f, 0.60f},   // a1 IoU 0.25
        {0.44f, 0.44f, 0.56f, 0.56f},   // a2 IoU 0.36
    };
    const std::vector<std::pair<float, float>> c = {
        {0.50f, 0.50f}, {0.55f, 0.55f}, {0.50f, 0.50f}};
    const std::vector<std::vector<float>> s = {{0.0f}, {0.0f}, {0.0f}};

    // 子1：min_pos_iou=0.3 过滤生效（实现漏掉过滤行 → a1 进正样本集 num_pos=3 必红）
    CqglwTaaAssigner af;
    std::map<std::string, std::any> pf;
    pf["min_pos_iou"] = 0.3;
    af.configure(pf);
    auto rf = af.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(rf.ok());
    const auto& resf = rf.value();
    DEBUG_EXPECT_EQ(resf.num_pos, 2);
    DEBUG_EXPECT_EQ(resf.target_gt_inds[0], 0);    // a0（IoU 0.64 ≥ 0.3）保留
    DEBUG_EXPECT_EQ(resf.target_gt_inds[1], -1);   // a1（0.25 < 0.3）被滤
    DEBUG_EXPECT_EQ(resf.target_classes[1], -1);
    DEBUG_EXPECT_EQ(resf.target_gt_inds[2], 0);    // a2（0.36 ≥ 0.3）保留
    DEBUG_EXPECT_FLOAT_EQ(resf.target_scores[0], 0.64f, 1e-5f);   // 手算见上
    DEBUG_EXPECT_FLOAT_EQ(resf.target_scores[2], 0.18f, 1e-5f);   // floor×iou=0.5×0.36 占优
    DEBUG_EXPECT_FLOAT_EQ(resf.target_weights[0], 1.0f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(resf.target_weights[2], 1.0f, 1e-6f);

    // 子2：显式 min_pos_iou=0（关闭）三锚全进
    CqglwTaaAssigner az;
    std::map<std::string, std::any> pz;
    pz["min_pos_iou"] = 0.0;
    az.configure(pz);
    auto rz = az.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(rz.ok());
    DEBUG_EXPECT_EQ(rz.value().num_pos, 3);

    // 子3：缺省（完全未注入）vs 显式 0 —— 逐元素位级一致（保旧铁证）
    CqglwTaaAssigner ad;
    auto rd = ad.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(rd.ok());
    const auto& resd = rd.value();
    const auto& resz = rz.value();
    DEBUG_EXPECT_EQ(resd.num_pos, resz.num_pos);
    DEBUG_EXPECT_EQ(resd.num_neg, resz.num_neg);
    for (size_t i = 0; i < b.size(); ++i) {
        DEBUG_EXPECT_EQ(resd.target_gt_inds[i], resz.target_gt_inds[i]);
        DEBUG_EXPECT_EQ(resd.target_classes[i], resz.target_classes[i]);
        DEBUG_EXPECT_FLOAT_EQ(resd.target_scores[i], resz.target_scores[i], 0.0f);
        DEBUG_EXPECT_FLOAT_EQ(resd.target_weights[i], resz.target_weights[i], 0.0f);
    }
}

// F7. 饥饿 GT 贪心兜底照常补入（兜底不过 min_pos_iou 过滤——零正样本安全网）：
//   单 GT、单锚 a0 = centered_box(√0.004) ⊂ GT ⇒ IoU = 0.004/0.04 = 0.1（手算）；
//   min_pos_iou=0.3 ⇒ 唯一候选 0.1 < 0.3 被滤 → 正常选样零正样本（gt_pos_count=0）
//   → greedy_fallback=true 触发兜底，全锚扫描 IoU 最大未占用者 = a0 自身（0.1>0）
//     ⇒ num_pos=1、target=GT0、soft=clamp(iou)=0.1（R3a）、w=1.0（不叠 geo，判别
//     走兜底而非正常路径——正常路径 w=w_geo(中心重合)=1 但 soft=0.64 公式值不同，
//     此处 soft=0.1 即兜底语义的直接判别）；
//   greedy_fallback=false 对照 ⇒ 保持零正样本（证明补入确来自兜底）。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_f_min_pos_iou_starved_falls_back_to_greedy) {
    const std::vector<std::pair<float, float>> c = {{0.5f, 0.5f}};
    const std::vector<std::vector<float>> s = {{0.0f}};
    const std::vector<std::array<float, 4>> b = {centered_box(std::sqrt(0.004f))};   // IoU 0.1（手算）

    // 子1：兜底开 → 补入
    CqglwTaaAssigner aon;
    std::map<std::string, std::any> p1;
    p1["min_pos_iou"] = 0.3;
    aon.configure(p1);
    auto r1 = aon.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r1.ok());
    DEBUG_EXPECT_EQ(r1.value().num_pos, 1);
    DEBUG_EXPECT_EQ(r1.value().target_gt_inds[0], 0);
    DEBUG_EXPECT_EQ(r1.value().target_classes[0], 0);
    DEBUG_EXPECT_FLOAT_EQ(r1.value().target_scores[0], 0.1f, 1e-4f);   // soft=clamp(iou)=0.1（手算）
    DEBUG_EXPECT_FLOAT_EQ(r1.value().target_weights[0], 1.0f, 0.0f);    // 兜底 w=1 不叠 geo

    // 子2：兜底关 → 零正样本
    CqglwTaaAssigner aoff;
    std::map<std::string, std::any> p2;
    p2["min_pos_iou"] = 0.3;
    p2["greedy_fallback"] = false;
    aoff.configure(p2);
    auto r2 = aoff.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(r2.ok());
    DEBUG_EXPECT_EQ(r2.value().num_pos, 0);
    DEBUG_EXPECT_EQ(r2.value().target_gt_inds[0], -1);
    DEBUG_EXPECT_EQ(r2.value().target_classes[0], -1);
}

// F8. conflict_rule="iou" 分支同样过滤（该分支 cand 构建是独立的一份过滤行——
//     删掉 iou 分支的过滤行时本用例必红）：同 F6 三锚几何，
//     min_pos_iou=0.3 ⇒ picks[0] = {a0, a2}（a1 0.25<0.3 不进 picks）⇒ num_pos=2；
//     对照 0 ⇒ 三锚全进 num_pos=3。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_f_min_pos_iou_filters_iou_conflict_branch) {
    const std::vector<std::array<float, 4>> b = {
        {0.42f, 0.42f, 0.58f, 0.58f},   // a0 IoU 0.64
        {0.50f, 0.50f, 0.60f, 0.60f},   // a1 IoU 0.25
        {0.44f, 0.44f, 0.56f, 0.56f},   // a2 IoU 0.36
    };
    const std::vector<std::pair<float, float>> c = {
        {0.50f, 0.50f}, {0.55f, 0.55f}, {0.50f, 0.50f}};
    const std::vector<std::vector<float>> s = {{0.0f}, {0.0f}, {0.0f}};

    CqglwTaaAssigner af;
    std::map<std::string, std::any> pf;
    pf["conflict_rule"] = std::string("iou");
    pf["min_pos_iou"] = 0.3;
    af.configure(pf);
    auto rf = af.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(rf.ok());
    DEBUG_EXPECT_EQ(rf.value().num_pos, 2);
    DEBUG_EXPECT_EQ(rf.value().target_gt_inds[0], 0);
    DEBUG_EXPECT_EQ(rf.value().target_gt_inds[1], -1);   // a1 不进 picks
    DEBUG_EXPECT_EQ(rf.value().target_gt_inds[2], 0);

    CqglwTaaAssigner az;
    std::map<std::string, std::any> pz;
    pz["conflict_rule"] = std::string("iou");
    pz["min_pos_iou"] = 0.0;
    az.configure(pz);
    auto rz = az.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(rz.ok());
    DEBUG_EXPECT_EQ(rz.value().num_pos, 3);
}

// F9. 阶段B（q_align 选样键路径）同样过滤：top_boost_negmax=1.01 ⇒ ema 初值 1.0
//     < 1.01 首轮即阶段B（A9/A10 同款构造法）；过滤只看 iou_m 与选样键无关，
//     故阶段B cand 构建行必须带同一过滤（漏掉 → a1 进正样本集 num_pos=3 必红）：
//     min_pos_iou=0.3 ⇒ num_pos=2（a0/a2）、a1 负样本；对照 0 ⇒ num_pos=3。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_f_min_pos_iou_filters_phase_b) {
    const std::vector<std::array<float, 4>> b = {
        {0.42f, 0.42f, 0.58f, 0.58f},   // a0 IoU 0.64
        {0.50f, 0.50f, 0.60f, 0.60f},   // a1 IoU 0.25
        {0.44f, 0.44f, 0.56f, 0.56f},   // a2 IoU 0.36
    };
    const std::vector<std::pair<float, float>> c = {
        {0.50f, 0.50f}, {0.55f, 0.55f}, {0.50f, 0.50f}};
    const std::vector<std::vector<float>> s = {{0.0f}, {0.0f}, {0.0f}};

    CqglwTaaAssigner af;
    std::map<std::string, std::any> pf;
    pf["top_boost_negmax"] = 1.01;   // ema 初值 1.0 < 1.01 ⇒ 首轮即阶段B
    pf["min_pos_iou"] = 0.3;
    af.configure(pf);
    auto rf = af.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(rf.ok());
    DEBUG_EXPECT_TRUE(af.in_phase_b());            // 前置：确在阶段B（q_align 路径）
    DEBUG_EXPECT_EQ(rf.value().num_pos, 2);
    DEBUG_EXPECT_EQ(rf.value().target_gt_inds[0], 0);
    DEBUG_EXPECT_EQ(rf.value().target_gt_inds[1], -1);   // a1（0.25 < 0.3）被滤
    DEBUG_EXPECT_EQ(rf.value().target_gt_inds[2], 0);

    CqglwTaaAssigner az;
    std::map<std::string, std::any> pz;
    pz["top_boost_negmax"] = 1.01;
    pz["min_pos_iou"] = 0.0;
    az.configure(pz);
    auto rz = az.assign(c, b, s, kGt);
    DEBUG_EXPECT_TRUE(rz.ok());
    DEBUG_EXPECT_TRUE(az.in_phase_b());
    DEBUG_EXPECT_EQ(rz.value().num_pos, 3);
}

// ==============================================================================
// F10（P4 r1 W3③，追加；不动 F6-F9 既有四用例与金标）：
// min_pos_iou=0.3 贴线锚经 half round-trip 后过滤归属对照
// ==============================================================================
//
// 动机（plan §3.3③ 层(a)）：ON 轨分配器输入（pred boxes）经 float→half→float
// 舍入后，IoU 恰在 min_pos_iou=0.3 阈值附近的贴线锚是否发生过滤归属翻转。
// δ 取 half 在 IoU≈0.3 量级的 ulp 折算：坐标 [0.25,0.5) 段 half ulp=2^-12≈
// 2.44e-4；box 边长 ~0.1-0.16 时面积相对扰动 ~2×ulp/边长 ≈ 3~5e-3 ⇒ IoU
// 扰动量级 ~3e-3。构造 IoU ∈ {0.3±0.002, 0.3±0.005, 0.3±0.01} 六点带。
//
// 断言口径（紧容差纪律）：
//   ① 全 fp32 OFF 臂：过滤归属按原始 IoU 与 0.3 比较（手算金标）；
//   ② ON 臂（boxes half round-trip 后）：过滤归属与 OFF 一致，
//      或差异**可归因**——即 OFF IoU 与 ON IoU 位于 0.3 阈值两侧
//      （|IoU_off−0.3| 与 |IoU_on−0.3| 异号，且两侧距离均 ≤ 半 ulp 包络 5e-3）；
//   ③ 远离边界（|IoU−0.3| > 2×ulp 包络 = 0.01）的锚必须无翻转。
//
// 几何：GT = (0.4,0.4,0.6,0.6)（面积 0.04），中心 (0.5,0.5)；
// 居中框 (0.5−s, 0.5−s, 0.5+s, 0.5+s) ⇒ IoU = 4s²/0.04 = 100 s²（⊂GT 时）。
// IoU=0.3 ⇒ s=√0.003≈0.05477226；用 s 微调生成六点带。
DEBUG_TEST_F(cqglw_targeted_fixture, cqglw_f_min_pos_iou_half_roundtrip_boundary) {
    // half RNE round-trip（单源 core/fp16.h）
    auto rt = [](float v) {
        return core::half_bits_to_float(core::float_to_half_bits(v));
    };

    // GT 与锚心（与 F6 同款：中心 ∈ GT）
    const std::vector<Target> gts_one = {
        Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};
    const std::vector<std::pair<float, float>> c = {{0.50f, 0.50f}};
    const std::vector<std::vector<float>> s = {{0.0f}};

    // IoU 目标带：0.3±{0.002, 0.005, 0.01} —— 用 s = sqrt(IoU/100) 生成
    const double targets[] = {0.302, 0.298, 0.305, 0.295, 0.310, 0.290,
                              0.250, 0.360};  // 远端对照（既有 F6 的 a1/a2 同值）
    constexpr size_t kN = sizeof(targets) / sizeof(targets[0]);
    constexpr float kMinPos = 0.3f;
    // half ulp 包络：坐标 ulp≈2.44e-4、边长~0.1 ⇒ IoU 扰动 ≤5e-3（推导见头注）
    constexpr float kUlpEnv = 5.0e-3f;

    int n_flip_attributable = 0;
    int n_flip_far = 0;
    int n_same = 0;

    for (size_t k = 0; k < kN; ++k) {
        const double iou_target = targets[k];
        const float s_len = static_cast<float>(std::sqrt(iou_target / 100.0));
        // 居中框
        const float l = 0.5f - s_len, t = 0.5f - s_len;
        const float r = 0.5f + s_len, b = 0.5f + s_len;
        const std::vector<std::array<float, 4>> boxes = {{l, t, r, b}};

        // OFF 臂：原始 boxes（greedy_fallback=false：纯看过滤，不被兜底补入掩盖）
        // 实测 IoU（与分配器同式 float 语义，测试内独立复算供归因）
        auto iou_of = [&](const std::array<float, 4>& bx) {
            const float ix1 = std::max(bx[0], 0.4f), iy1 = std::max(bx[1], 0.4f);
            const float ix2 = std::min(bx[2], 0.6f), iy2 = std::min(bx[3], 0.6f);
            const float inter = std::max(0.0f, ix2 - ix1) * std::max(0.0f, iy2 - iy1);
            const float aa = std::max((bx[2] - bx[0]) * (bx[3] - bx[1]), 1e-9f);
            const float ba = std::max((0.6f - 0.4f) * (0.6f - 0.4f), 1e-9f);
            const float uni = aa + ba - inter;
            return (uni > 1e-9f) ? (inter / uni) : 0.0f;
        };
        const float iou_off = iou_of(boxes[0]);

        // ON 臂：boxes half round-trip
        const std::array<float, 4> bx_on = {rt(l), rt(t), rt(r), rt(b)};
        const std::vector<std::array<float, 4>> boxes_on = {bx_on};
        const float iou_on = iou_of(bx_on);

        // OFF 分配（greedy_fallback=false：唯一正样本路径 = min_pos_iou 过滤后选样）
        CqglwTaaAssigner a_off;
        std::map<std::string, std::any> p_off;
        p_off["min_pos_iou"] = double(kMinPos);
        p_off["greedy_fallback"] = false;
        a_off.configure(p_off);
        auto r_off = a_off.assign(c, boxes, s, gts_one);
        DEBUG_EXPECT_TRUE(r_off.ok());
        const bool pos_off = r_off.value().target_gt_inds[0] >= 0;

        // ON 分配（同配置）
        CqglwTaaAssigner a_on;
        std::map<std::string, std::any> p_on;
        p_on["min_pos_iou"] = double(kMinPos);
        p_on["greedy_fallback"] = false;
        a_on.configure(p_on);
        auto r_on = a_on.assign(c, boxes_on, s, gts_one);
        DEBUG_EXPECT_TRUE(r_on.ok());
        const bool pos_on = r_on.value().target_gt_inds[0] >= 0;

        // 归因判定
        const bool flip = (pos_off != pos_on);
        const bool off_above = (iou_off >= kMinPos);
        const bool on_above  = (iou_on  >= kMinPos);
        const bool straddle = (off_above != on_above);
        const float d_off = std::fabs(iou_off - kMinPos);
        const float d_on  = std::fabs(iou_on  - kMinPos);
        const bool far_from_boundary =
            (d_off > 2.0f * kUlpEnv) && (d_on > 2.0f * kUlpEnv);

        std::printf("MPIOU_RT k=%zu target=%.3f s=%.7f iou_off=%.9g iou_on=%.9g "
                    "d_off=%.3g d_on=%.3g pos_off=%d pos_on=%d flip=%d "
                    "straddle=%d far=%d\n",
                    k, iou_target, s_len, iou_off, iou_on,
                    d_off, d_on, int(pos_off), int(pos_on), int(flip),
                    int(straddle), int(far_from_boundary));

        if (!flip) {
            ++n_same;
            // ③ 远离边界必须无翻转（已由 !flip 满足，此处额外断言远端过滤语义）
            if (far_from_boundary) {
                // 远端：过滤归属必须与 OFF IoU vs 0.3 的比较一致
                DEBUG_EXPECT_EQ(pos_off, off_above);
                DEBUG_EXPECT_EQ(pos_on,  off_above);
            }
        } else if (straddle && d_off <= kUlpEnv && d_on <= kUlpEnv) {
            // ② 可归因翻转：IoU 跨阈值且两侧距离均在 half ulp 包络内
            ++n_flip_attributable;
        } else {
            // 不可解释翻转 = 红
            ++n_flip_far;
            std::printf("MPIOU_RT_UNEXPLAINED k=%zu iou_off=%.9g iou_on=%.9g\n",
                        k, iou_off, iou_on);
        }
    }

    std::printf("MPIOU_RT_SUMMARY same=%d attributable_flip=%d unexplained=%d\n",
                n_same, n_flip_attributable, n_flip_far);
    // 不可解释翻转必须为 0
    DEBUG_EXPECT_EQ(n_flip_far, 0);
    // 至少覆盖到「有贴线点」（0.3±0.002 段）——若全部 half-exact 也允许，
    // 但需打印归因说明（本构造的 s_len 多为非 half-exact，预期有舍入发生）
    DEBUG_EXPECT_TRUE(n_same + n_flip_attributable == static_cast<int>(kN));

    // ── 手算金标对照（远端两点，与 F6 既有几何同值）──
    // IoU=0.25 < 0.3 ⇒ 被滤（num_pos 后经兜底仍可能=1，看 target_inds）
    // IoU=0.36 ≥ 0.3 ⇒ 保留。此处只断言过滤方向（远端 half 恰好可表示或
    // 舍入后不跨阈值）。
    {
        const float sl025 = std::sqrt(0.25f / 100.0f);
        const std::vector<std::array<float, 4>> b025 = {
            {0.5f - sl025, 0.5f - sl025, 0.5f + sl025, 0.5f + sl025}};
        CqglwTaaAssigner a;
        std::map<std::string, std::any> p;
        p["min_pos_iou"] = 0.3;
        p["greedy_fallback"] = false;  // 关兜底，纯看过滤
        a.configure(p);
        auto r = a.assign(c, b025, s, gts_one);
        DEBUG_EXPECT_TRUE(r.ok());
        DEBUG_EXPECT_EQ(r.value().target_gt_inds[0], -1);  // 0.25 被滤
    }
    {
        const float sl036 = std::sqrt(0.36f / 100.0f);
        const std::vector<std::array<float, 4>> b036 = {
            {0.5f - sl036, 0.5f - sl036, 0.5f + sl036, 0.5f + sl036}};
        CqglwTaaAssigner a;
        std::map<std::string, std::any> p;
        p["min_pos_iou"] = 0.3;
        p["greedy_fallback"] = false;
        a.configure(p);
        auto r = a.assign(c, b036, s, gts_one);
        DEBUG_EXPECT_TRUE(r.ok());
        DEBUG_EXPECT_EQ(r.value().target_gt_inds[0], 0);   // 0.36 保留
    }
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
