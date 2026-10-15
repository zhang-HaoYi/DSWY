// grad_scaler.h - 动态 loss scaler（GradScaler 式）——fp16/fp32 混合精度 P1 阶段
//
// 方案依据：docs/compose/plans/2026-10-11-fp16-fp32-mixed-precision.md
//   §4（loss scaling 设计）+ §10「P1 —— loss scaling 先行（与 fp16 解耦，
//   纯 fp32 可测 S=1 恒等与缩放行为）」。
//
// 职责（三件事，全部可独立单测——S 机制与设备解耦，纯 CPU 即可驱动）：
//   1. scale_buffer：唯一缩放点——检测分支 grad_all 与非检测分支 grad_4d 在
//      「isfinite 清洗 + ×1/nb 批均值化」完成之后、store 之前整块 ×S（fp32 一遍扫）；
//   2. unscale_and_check：唯一解除点——全部 backward_once 完成后、optimizer.step()
//      之前 ÷S + 非有限扫描；
//        · 非有限 → 丢弃本步（全部 Parameter::grad 置零）、S←S/2（下限 1）、
//          连续健康计数清零，返回 false（调用方跳过 step 直接 zero_grad）；
//        · 有限   → 连续健康计数++，达 growth_interval → S×2（上限 2^24）、计数清零，
//          返回 true（调用方照常 step）；
//   3. configure：run 入口一次性初始化（仅 autocast 且非 CPU 设备生效）。
//
// ── OFF 轨铁律（C1，硬约束 1）──────────────────────────────────────────────
// autocast=0（缺省）⇒ configure(enabled=false) ⇒ S≡1 恒等：
//   · 缩放点两处：`if (scale_ != 1.0f)` 分支隔离，整段短路 ⇒ 零额外浮点运算；
//   · 解除点：调用方 `if (grad_scaler.enabled())` 整段短路 ⇒ step 路径与改前
//     逐位一致（enabled=false ↔ S≡1 在 OFF 轨是同一枚硬币的两面）。
// 缺省路径禁止任何运算顺序改动（同 denom_scope=sample / size_select_gamma=0 先例）。
//
// ── 解除点必须先于 optimizer.step() 的硬理由（§4.2）────────────────────────
// optimizer.cpp step() 首部 compute_clip_scale_ = NaN/inf 置零防御 + max_grad_norm
// 全局范数裁剪：若不先 ÷S 就裁剪，max_grad_norm 阈值语义被放大 S 倍；且 step 内
// 置零会毁掉本扫描的 inf 信号 ⇒ 丢步/降档判定必须发生在 step 之前。
//
// ── ON 轨 S==1 的扫描保持（防增长死锁，本仓补充设计）──────────────────────
// S 从初值连败衰减到 1（下限）后，÷S 短路但扫描/健康计数/增长保持运行（enabled 门），
// 连续健康达 growth_interval 后可由 1 重新长回 2——否则「扫描也随 S==1 短路」会让
// ON 轨卡死在 S=1 永久失去缩放能力（fp16 下微梯度下溢不可恢复）。
// OFF 轨不受影响：enabled=false 在调用方即整段短路，根本进不到扫描。

#pragma once

#include "AI/neural_network/basic/parameter.h"

#include <cmath>
#include <cstddef>
#include <vector>

namespace AI::neural_network::training::internal {

// 动态 loss scaler（GradScaler 式）
// 无状态依赖、无全局量：实例即状态，run() 局部持有，纯 CPU 可测。
class GradScaler {
public:
    // ── 内建默认（方案 §4.1：PyTorch 同款）──
    static constexpr float kDefaultInitScale = 65536.0f;   ///< 初值 2^16（loss_scale_init=0 时）
    static constexpr int   kDefaultGrowthInterval = 2000;  ///< 连续健康 2000 步翻倍（0 时）
    static constexpr float kMaxScale = 16777216.0f;        ///< 增长上限 2^24

    // ── run 入口一次性配置/复位 ──
    // enabled=false（autocast=0 缺省，或 autocast=1 但 device=CPU 的 no-op 轨）
    //   ⇒ S≡1 恒等：缩放/解除全部短路，OFF 轨位级铁律由调用方 enabled 门兜底。
    // loss_scale_init <=0 ⇒ 用默认 65536；<1 的非零非法值同样归一到默认
    //   （S<1 会把梯度越缩越小，缩放语义倒挂，拒绝启用）。
    // 非有限（NaN/±inf）或 > kMaxScale ⇒ 归一到默认——inf 会导致 ×inf 出
    // NaN 后 S←S/2 仍为 inf 的永久丢步死锁（与 S=0 同类），必须在入口拦下。
    // growth_interval <=0 ⇒ 用默认 2000。
    void configure(float loss_scale_init, int growth_interval, bool enabled) noexcept {
        enabled_ = enabled;
        healthy_ = 0;
        if (!enabled) {
            scale_ = 1.0f;                       // OFF 轨：S≡1
        } else if (std::isfinite(loss_scale_init) &&
                   loss_scale_init >= 1.0f &&
                   loss_scale_init <= kMaxScale) {
            scale_ = loss_scale_init;
        } else {
            scale_ = kDefaultInitScale;          // 0（默认）与非法值（<1/非有限/超上限）归一
        }
        interval_ = (growth_interval > 0) ? growth_interval : kDefaultGrowthInterval;
    }

    // 门（OFF 轨调用方整段短路用）：仅 autocast 且非 CPU 时为 true
    bool enabled() const noexcept { return enabled_; }
    // 当前缩放倍率 S（OFF 轨恒 1.0f）
    float scale() const noexcept { return scale_; }
    // 连续健康步计数（诊断/单测观察用）
    int healthy_steps() const noexcept { return healthy_; }
    // 增长门槛（诊断/单测观察用）
    int growth_interval() const noexcept { return interval_; }

    // ── 缩放点（store 前，唯一）：S==1 短路（OFF 轨零运算），否则 fp32 一遍扫 ×S ──
    void scale_buffer(core::aligned_vector<float>& g) const noexcept {
        if (scale_ == 1.0f) return;              // S≡1 短路：铁律分支
        for (float& v : g) v *= scale_;
    }
    void scale_buffer(float* g, std::size_t n) const noexcept {
        if (scale_ == 1.0f || g == nullptr) return;
        for (std::size_t i = 0; i < n; ++i) g[i] *= scale_;
    }

    // ── 解除点（全部 backward 完成后、optimizer.step 前，唯一）──
    // ÷S + 非有限扫描；返回 true=健康（照常 step），false=丢本步（梯度已全置零，
    // 调用方跳过 optimizer.step() 直接 zero_grad）。
    // enabled=false（OFF 轨）→ 兜底直接 true 且零触碰（调用方本就短路）。
    bool unscale_and_check(const std::vector<Parameter*>& params) noexcept {
        if (!enabled_) return true;

        // 1. ÷S（S==1 短路）+ 非有限扫描（一次遍历完成两件事）
        bool healthy = true;
        const bool do_divide = (scale_ != 1.0f);
        for (Parameter* p : params) {
            if (p == nullptr) continue;
            core::aligned_vector<float>& g = p->grad();
            if (do_divide) {
                for (float& v : g) {
                    v /= scale_;                 // 除以 S（非乘倒数：S 非 2 幂时不精确）
                    if (!std::isfinite(v)) healthy = false;
                }
            } else {
                for (float v : g) {
                    if (!std::isfinite(v)) { healthy = false; break; }
                }
            }
        }

        if (!healthy) {
            // 2a. 非有限 → 丢弃本步：全部梯度置零（保长度，与 Optimizer::zero_grad 同款）、
            //     S 减半（下限 1）、连续健康计数清零
            for (Parameter* p : params) {
                if (p == nullptr) continue;
                core::aligned_vector<float>& g = p->grad();
                g.assign(g.size(), 0.0f);
            }
            const float half = scale_ * 0.5f;
            scale_ = (half >= 1.0f) ? half : 1.0f;   // S 减半，下限 1（防缩放语义倒挂）
            healthy_ = 0;
            return false;
        }

        // 2b. 有限 → 连续健康计数；达门槛翻倍（上限 2^24）、计数清零
        ++healthy_;
        if (healthy_ >= interval_) {
            healthy_ = 0;
            const float doubled = scale_ * 2.0f;
            scale_ = (doubled > kMaxScale) ? kMaxScale : doubled;
        }
        return true;
    }

private:
    bool enabled_ = false;   ///< 门：仅 autocast 且非 CPU 为 true；false ⇒ S≡1 恒等
    float scale_ = 1.0f;     ///< 缩放倍率 S（OFF 恒 1；ON ≥1，下限 1、上限 2^24）
    int healthy_ = 0;        ///< 连续健康步计数（非有限步清零）
    int interval_ = kDefaultGrowthInterval;  ///< 连续健康 N 步后 S×2
};

} // namespace AI::neural_network::training::internal
