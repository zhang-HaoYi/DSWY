// attention_operator.cpp - 多头注意力算子实现
// 实现 AttentionOperator 的有状态前向/反向传播
//
// 数学（行主序 [B,T,C]）：
//   前向：
//     1) QKV 投影：qkv = x @ W_qkv^T + b_qkv（W_qkv 形状 [3E,E]），输出 [B,T,3E]
//     2) 拆分为 q/k/v，各 [B,T,E]；多头 reshape 为 [B,H,T,hd]（hd=E/H）
//     3) 缩放点积注意力：scores = q@k^T/sqrt(hd)，softmax → A
//     4) context = A @ v（[B,H,T,hd]）→ 合并头回 [B,T,E]
//     5) 输出投影：output = context @ W_out^T + b_out（[B,T,E]）
//   反向：对每步实现链式法则，回填 4 参数梯度并返回输入侧梯度 [B,T,E]
//
// 矩阵乘约定（core::gemm）：C[M,N] = A[M,K]*B[K,N]，跳步 lda/ldb/ldc。
//
// 设计约束：全程 mylib::result，不抛异常；不支持 GPU。

#include "AI/neural_network/operators/attention_operator.h"
#include "AI/neural_network/core/gemm.h"

#include <algorithm>
#include <any>
#include <cmath>
#include <limits>
#include <random>

namespace AI::neural_network::operators {

namespace {

// 从配置读取整数结构参数（支持 int / double / float），缺失返回默认值
size_t get_uint_param(const OperatorConfig& config, const std::string& key, size_t default_val) {
    auto it = config.params.find(key);
    if (it == config.params.end()) {
        return default_val;
    }
    try {
        if (auto p = std::any_cast<int>(&it->second)) {
            return static_cast<size_t>(*p);
        }
        if (auto p = std::any_cast<double>(&it->second)) {
            return static_cast<size_t>(*p);
        }
        if (auto p = std::any_cast<float>(&it->second)) {
            return static_cast<size_t>(*p);
        }
    } catch (...) {}
    return default_val;
}

// 从配置读取浮点结构参数（缺失返回默认值）
float get_float_param(const OperatorConfig& config, const std::string& key, float default_val) {
    auto it = config.params.find(key);
    if (it == config.params.end()) {
        return default_val;
    }
    try {
        if (auto p = std::any_cast<float>(&it->second)) {
            return *p;
        }
        if (auto p = std::any_cast<double>(&it->second)) {
            return static_cast<float>(*p);
        }
        if (auto p = std::any_cast<int>(&it->second)) {
            return static_cast<float>(*p);
        }
    } catch (...) {}
    return default_val;
}

} // namespace

AttentionOperator::AttentionOperator() = default;

void AttentionOperator::allocate_params(size_t embed_dim, size_t num_heads) {
    embed_dim_ = embed_dim;
    num_heads_ = num_heads;
    head_dim_ = (num_heads == 0) ? 0 : embed_dim / num_heads;
    // 分配参数：qkv_weight [3E,E]、qkv_bias [3E]、out_weight [E,E]、out_bias [E]
    qkv_weight_ = Parameter(Tensor({3 * embed_dim, embed_dim}));
    qkv_bias_ = Parameter(Tensor({3 * embed_dim}));
    out_weight_ = Parameter(Tensor({embed_dim, embed_dim}));
    out_bias_ = Parameter(Tensor({embed_dim}));
    parameters_.clear();
    parameters_.push_back(&qkv_weight_);
    parameters_.push_back(&qkv_bias_);
    parameters_.push_back(&out_weight_);
    parameters_.push_back(&out_bias_);
}

mylib::result<void> AttentionOperator::setup(const OperatorConfig& config) {
    size_t e = get_uint_param(config, "embed_dim", 0);
    size_t h = get_uint_param(config, "num_heads", 0);
    if (e == 0 || h == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "AttentionOperator::setup: 缺少有效的 embed_dim/num_heads");
    }
    if (e % h != 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "AttentionOperator::setup: embed_dim 必须能被 num_heads 整除");
    }
    float d = get_float_param(config, "dropout", 0.0f);
    allocate_params(e, h);
    dropout_ = d < 0.0f ? 0.0f : d;
    return mylib::result<void>::success();
}

const std::vector<Parameter*>& AttentionOperator::parameters() {
    return parameters_;
}

std::string AttentionOperator::type() const { return "attention"; }

mylib::result<Tensor> AttentionOperator::forward(const Tensor& input) {
    if (embed_dim_ == 0 || num_heads_ == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "AttentionOperator::forward: 算子未配置 embed_dim/num_heads");
    }
    // 输入须为 [B, T, C]（C==embed_dim）
    if (input.ndim() != 3 || input.dim(2) != embed_dim_) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "AttentionOperator::forward: 输入须为 [B,T,C] 且 C==embed_dim");
    }
    const size_t B = input.dim(0);
    const int T = static_cast<int>(input.dim(1));
    const int E = static_cast<int>(embed_dim_);
    const int H = static_cast<int>(num_heads_);
    const int hd = static_cast<int>(head_dim_);
    if (T <= 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "AttentionOperator::forward: T 必须为正");
    }

    // ── 缓存输入，计算权重转置（W_qkv^T [E,3E]，W_out^T [E,E]）──
    cached_x_ = input;
    const size_t sE = static_cast<size_t>(E);
    const size_t sT = static_cast<size_t>(T);

    const float* Wqkv = qkv_weight_.value().data();   // [3E, E]
    const float* bqkv = qkv_bias_.value().data();     // [3E]
    const float* Wo = out_weight_.value().data();     // [E, E]
    const float* bo = out_bias_.value().data();       // [E]

    core::aligned_vector<float> WqkvT(sE * sE * 3);   // [E, 3E]
    for (size_t oe = 0; oe < sE * 3; ++oe) {
        for (size_t e = 0; e < sE; ++e) {
            WqkvT[e * sE * 3 + oe] = Wqkv[oe * sE + e];
        }
    }
    core::aligned_vector<float> WoT(sE * sE);         // [E, E]
    for (size_t j = 0; j < sE; ++j) {
        for (size_t e = 0; e < sE; ++e) {
            WoT[e * sE + j] = Wo[j * sE + e];
        }
    }

    // ── 分配前向缓存与输出 ──
    cached_q_ = Tensor({B, static_cast<size_t>(H), sT, static_cast<size_t>(hd)});
    cached_k_ = Tensor({B, static_cast<size_t>(H), sT, static_cast<size_t>(hd)});
    cached_v_ = Tensor({B, static_cast<size_t>(H), sT, static_cast<size_t>(hd)});
    cached_attn_ = Tensor({B, static_cast<size_t>(H), sT, sT});
    cached_merged_ = Tensor({B, sT, sE});
    Tensor out({B, sT, sE});
    const size_t head_buf = sT * static_cast<size_t>(hd);
    const size_t attn_buf = sT * sT;

    const float scale = 1.0f / std::sqrt(static_cast<float>(hd));

    // 预分配逐头临时缓冲
    core::aligned_vector<float> kT(static_cast<size_t>(hd) * sT);   // [hd, T]
    core::aligned_vector<float> scores(attn_buf, 0.0f);             // [T, T]
    core::aligned_vector<float> context(head_buf, 0.0f);            // [T, hd]
    core::aligned_vector<float> qkv_buf(sT * sE * 3, 0.0f);         // 单样本 [T,3E]
    core::aligned_vector<float> out_buf(sT * sE, 0.0f);             // 单样本 [T,E]

    // dropout 掩码（dropout_>0 且训练态生成；否则跳过，mult=1）
    cached_mask_.clear();
    const bool use_dropout = (dropout_ > 0.0f) && training_;
    const float keep = 1.0f - dropout_;
    core::aligned_vector<float> mask_mult;  // [B*H*T*T]，空表示全 1
    if (use_dropout) {
        mask_mult.resize(B * static_cast<size_t>(H) * attn_buf, 1.0f);
        std::mt19937 rng(0);  // 固定种子保证可复现（测试按 dropout=0 对拍）
        std::uniform_real_distribution<float> ud(0.0f, 1.0f);
        for (auto& m : mask_mult) {
            m = (ud(rng) < keep) ? (1.0f / keep) : 0.0f;
        }
        // 缓存完整掩码（反向按 [B*H*T*T] 索引）
        cached_mask_.assign(mask_mult.begin(), mask_mult.end());
    }

    for (size_t b = 0; b < B; ++b) {
        // ── 1) QKV 投影：qkv = x @ W_qkv^T + b_qkv ──
        const float* x_n = input.data() + b * sT * sE;
        auto gr_qkv = core::gemm(T, 3 * E, E,
                                 x_n, E,
                                 WqkvT.data(), 3 * E,
                                 qkv_buf.data(), 3 * E);
        if (!gr_qkv.success) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "AttentionOperator::forward: qkv 投影 gemm 失败: " + gr_qkv.error_msg);
        }
        // 加 bias 并按头 reshape 到 q/k/v
        const size_t base_qkvc = b * static_cast<size_t>(H) * head_buf;
        for (int t = 0; t < T; ++t) {
            for (int e3 = 0; e3 < 3 * E; ++e3) {
                qkv_buf[static_cast<size_t>(t) * (3 * sE) + e3] += bqkv[e3];
            }
            // q / k / v 拆到多头视图（channel e → head=e/hd, local d=e%hd）
            for (int e = 0; e < E; ++e) {
                const int h = e / hd;
                const int d = e % hd;
                const size_t off = static_cast<size_t>(h) * head_buf + static_cast<size_t>(t) * hd + d;
                cached_q_.data()[base_qkvc + off] = qkv_buf[static_cast<size_t>(t) * (3 * sE) + e];
                cached_k_.data()[base_qkvc + off] = qkv_buf[static_cast<size_t>(t) * (3 * sE) + (sE + e)];
                cached_v_.data()[base_qkvc + off] = qkv_buf[static_cast<size_t>(t) * (3 * sE) + (2 * sE + e)];
            }
        }

        // ── 2) 逐样本逐头：scores → softmax → context ──
        for (int h = 0; h < H; ++h) {
            const size_t hoff = (b * static_cast<size_t>(H)) * head_buf + static_cast<size_t>(h) * head_buf;
            const float* q_row = cached_q_.data() + hoff;
            const float* k_row = cached_k_.data() + hoff;
            const float* v_row = cached_v_.data() + hoff;

            // k^T [hd, T]
            for (int d = 0; d < hd; ++d) {
                for (int t = 0; t < T; ++t) {
                    kT[static_cast<size_t>(d) * sT + t] = k_row[static_cast<size_t>(t) * hd + d];
                }
            }
            // scores[T,T] = q[T,hd] @ kT[hd,T]
            auto gr_s = core::gemm(T, T, hd,
                                   q_row, hd,
                                   kT.data(), T,
                                   scores.data(), T);
            if (!gr_s.success) {
                return mylib::result<Tensor>::failure(
                    mylib::error_code::invalid_argument,
                    "AttentionOperator::forward: scores gemm 失败: " + gr_s.error_msg);
            }
            // 缩放 + 行 softmax → A
            float* attn_row = cached_attn_.data() + (b * static_cast<size_t>(H) + static_cast<size_t>(h)) * attn_buf;
            for (int r = 0; r < T; ++r) {
                float mx = -std::numeric_limits<float>::infinity();
                for (int c = 0; c < T; ++c) {
                    mx = std::max(mx, scores[static_cast<size_t>(r) * sT + c] * scale);
                }
                float sum = 0.0f;
                for (int c = 0; c < T; ++c) {
                    float ex = std::exp(scores[static_cast<size_t>(r) * sT + c] * scale - mx);
                    attn_row[static_cast<size_t>(r) * sT + c] = ex;
                    sum += ex;
                }
                for (int c = 0; c < T; ++c) {
                    attn_row[static_cast<size_t>(r) * sT + c] /= sum;
                }
            }
            // dropout（在 softmax 输出上）→ A_drop：存入 scores（不污染 cached_attn_ 中的真 A）
            const float* A_for_ctx = attn_row;
            if (use_dropout) {
                const size_t moff = (b * static_cast<size_t>(H) + static_cast<size_t>(h)) * attn_buf;
                for (size_t i = 0; i < attn_buf; ++i) {
                    scores[i] = attn_row[i] * mask_mult[moff + i];
                }
                A_for_ctx = scores.data();
            }
            // context[T,hd] = A_drop[T,T] @ v[T,hd]
            auto gr_c = core::gemm(T, hd, T,
                                   A_for_ctx, T,
                                   v_row, hd,
                                   context.data(), hd);
            if (!gr_c.success) {
                return mylib::result<Tensor>::failure(
                    mylib::error_code::invalid_argument,
                    "AttentionOperator::forward: context gemm 失败: " + gr_c.error_msg);
            }
            // 合并头到 channel 布局：merged[b][t][h*hd+d]
            const size_t mind_off = b * (sT * sE);
            for (int t = 0; t < T; ++t) {
                for (int d = 0; d < hd; ++d) {
                    const size_t e = static_cast<size_t>(h) * hd + d;
                    cached_merged_.data()[mind_off + static_cast<size_t>(t) * sE + e] =
                        context[static_cast<size_t>(t) * hd + d];
                }
            }
        }

        // ── 3) 输出投影：out = merged @ W_out^T + b_out，填入输出张量 ──
        const float* merged_n = cached_merged_.data() + b * sT * sE;
        auto gr_o = core::gemm(T, E, E,
                               merged_n, E,
                               WoT.data(), E,
                               out_buf.data(), E);
        if (!gr_o.success) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "AttentionOperator::forward: 输出投影 gemm 失败: " + gr_o.error_msg);
        }
        for (size_t t = 0; t < sT; ++t) {
            for (size_t e = 0; e < sE; ++e) {
                out.data()[b * sT * sE + t * sE + e] = out_buf[t * sE + e] + bo[e];
            }
        }
    }
    out.set_layout(LayoutKind::sequence);
    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<Tensor> AttentionOperator::backward(const Tensor& grad_output) {
    // 越界防护：缺少前向缓存无法反向
    if (cached_x_.size() == 0 || embed_dim_ == 0 || num_heads_ == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable,
            "AttentionOperator::backward: 缺少前向缓存");
    }
    const size_t B = cached_x_.dim(0);
    const int T = static_cast<int>(cached_x_.dim(1));
    const int E = static_cast<int>(embed_dim_);
    const int H = static_cast<int>(num_heads_);
    const int hd = static_cast<int>(head_dim_);
    const size_t sT = static_cast<size_t>(T);
    const size_t sE = static_cast<size_t>(E);
    const size_t sH = static_cast<size_t>(H);

    if (grad_output.ndim() != 3 ||
        grad_output.dim(0) != B ||
        grad_output.dim(1) != static_cast<size_t>(T) ||
        grad_output.dim(2) != sE) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "AttentionOperator::backward: 梯度形状须为 [B,T,C]");
    }

    const float* Wqkv = qkv_weight_.value().data();   // [3E, E]
    const float* Wo = out_weight_.value().data();     // [E, E]
    const float scale = 1.0f / std::sqrt(static_cast<float>(hd));
    const size_t head_buf = sT * static_cast<size_t>(hd);
    const size_t attn_buf = sT * sT;

    // ── 参数梯度缓冲 ──
    core::aligned_vector<float> dbqkv(sE * 3, 0.0f);        // [3E]
    core::aligned_vector<float> dWo(sE * sE, 0.0f);         // [E, E]
    core::aligned_vector<float> dbo(sE, 0.0f);              // [E]
    core::aligned_vector<float> dQKV(B * sT * sE * 3, 0.0f);// [B, T, 3E]

    // 逐头临时缓冲
    core::aligned_vector<float> vT(static_cast<size_t>(hd) * sT);  // [hd, T]
    core::aligned_vector<float> attnT(sT * sT);                    // [T, T]
    core::aligned_vector<float> dLast(sT * sT, 0.0f);             // [T, T]
    core::aligned_vector<float> dBuf(sT * sT, 0.0f);              // [T, T]
    core::aligned_vector<float> mergedT(sE * sT);                 // [E, T]
    core::aligned_vector<float> dM(sT * sE, 0.0f);                // 单样本 [T,E]
    core::aligned_vector<float> dCtxBuf(static_cast<size_t>(sH) * head_buf, 0.0f); // [H,T,hd]
    core::aligned_vector<float> dwb(sE * sE, 0.0f);               // [E,E] 单样本累计

    for (size_t b = 0; b < B; ++b) {
        const float* dOut = grad_output.data() + b * sT * sE;
        const float* merged = cached_merged_.data() + b * sT * sE;

        // ── dW_out = merged^T @ dOut；db_out = sum(dOut) ──
        for (size_t e = 0; e < sE; ++e) {
            for (size_t t = 0; t < sT; ++t) {
                mergedT[e * sT + t] = merged[t * sE + e];
            }
        }
        auto gr_wo = core::gemm(E, E, T,
                                mergedT.data(), T,
                                dOut, E,
                                dwb.data(), E);
        if (!gr_wo.success) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "AttentionOperator::backward: dW_out gemm 失败: " + gr_wo.error_msg);
        }
        for (size_t i = 0; i < sE * sE; ++i) dWo[i] += dwb[i];
        for (size_t t = 0; t < sT; ++t) {
            for (size_t e = 0; e < sE; ++e) {
                dbo[e] += dOut[t * sE + e];
            }
        }

        // ── dMerged[B,T,E] = dOut @ Wo ──
        core::aligned_vector<float> tmp(sT * sE, 0.0f);
        auto gr_dm = core::gemm(T, E, E,
                                dOut, E,
                                Wo, E,
                                tmp.data(), E);
        if (!gr_dm.success) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "AttentionOperator::backward: dMerged gemm 失败: " + gr_dm.error_msg);
        }
        // 拆头：dCtx[b][h][t][d] = dMerged[b][t][h*hd+d]
        for (size_t i = 0; i < sT * sE; ++i) dM[i] = tmp[i];
        std::fill(dCtxBuf.begin(), dCtxBuf.end(), 0.0f);
        for (int t = 0; t < T; ++t) {
            for (int h = 0; h < H; ++h) {
                for (int d = 0; d < hd; ++d) {
                    const size_t e = static_cast<size_t>(h) * hd + d;
                    dCtxBuf[static_cast<size_t>(h) * head_buf + static_cast<size_t>(t) * hd + d] =
                        dM[static_cast<size_t>(t) * sE + e];
                }
            }
        }

        // ── 逐头 ├ 梯度 ──
        const size_t base_qkvc = b * sH * head_buf;
        for (int h = 0; h < H; ++h) {
            const size_t hoff = (b * sH) * head_buf + static_cast<size_t>(h) * head_buf;
            const float* q_row = cached_q_.data() + hoff;
            const float* k_row = cached_k_.data() + hoff;
            const float* v_row = cached_v_.data() + hoff;
            const float* attn_row = cached_attn_.data() + (b * sH + static_cast<size_t>(h)) * attn_buf;
            const float* dCtx_row = dCtxBuf.data() + static_cast<size_t>(h) * head_buf;

            // dAttn[T,T] = dCtx @ v^T
            for (int d = 0; d < hd; ++d) {
                for (int t = 0; t < T; ++t) {
                    vT[static_cast<size_t>(d) * sT + t] = v_row[static_cast<size_t>(t) * hd + d];
                }
            }
            auto gr_a = core::gemm(T, T, hd,
                                   dCtx_row, hd,
                                   vT.data(), T,
                                   dLast.data(), T);
            if (!gr_a.success) {
                return mylib::result<Tensor>::failure(
                    mylib::error_code::invalid_argument,
                    "AttentionOperator::backward: dAttn gemm 失败: " + gr_a.error_msg);
            }
            // dV = attn^T @ dCtx → 累积到 dQKV v 通道
            for (int a = 0; a < T; ++a) {
                for (int bb = 0; bb < T; ++bb) {
                    attnT[static_cast<size_t>(a) * sT + bb] = attn_row[static_cast<size_t>(bb) * sT + a];
                }
            }
            core::aligned_vector<float> dV(static_cast<size_t>(hd) * sT, 0.0f);
            auto gr_v = core::gemm(T, hd, T,
                                   attnT.data(), T,
                                   dCtx_row, hd,
                                   dV.data(), hd);
            if (!gr_v.success) {
                return mylib::result<Tensor>::failure(
                    mylib::error_code::invalid_argument,
                    "AttentionOperator::backward: dV gemm 失败: " + gr_v.error_msg);
            }
            // dropout 反向：dA = dAttn * mask（mask 为空→全 1），按 [B,H,T,T] 偏移索引
            const size_t mask_off = (b * sH + static_cast<size_t>(h)) * attn_buf;
            for (size_t i = 0; i < attn_buf; ++i) {
                float m = cached_mask_.empty() ? 1.0f : cached_mask_[mask_off + i];
                dBuf[i] = m * dLast[i];
            }
            // softmax 反向：dS = A ⊙ (dA - sum(A*dA) 每行)
            for (int r = 0; r < T; ++r) {
                float dot = 0.0f;
                for (int c = 0; c < T; ++c) {
                    dot += attn_row[static_cast<size_t>(r) * sT + c] * dBuf[static_cast<size_t>(r) * sT + c];
                }
                for (int c = 0; c < T; ++c) {
                    const float A = attn_row[static_cast<size_t>(r) * sT + c];
                    dBuf[static_cast<size_t>(r) * sT + c] = A * (dBuf[static_cast<size_t>(r) * sT + c] - dot);
                }
            }
            // dZ = dS * scale（raw q@k^T 梯度）
            for (size_t i = 0; i < attn_buf; ++i) {
                dBuf[i] *= scale;
            }
            // dQ = dZ @ k；dK = dZ^T @ q
            core::aligned_vector<float> dQ(static_cast<size_t>(hd) * sT, 0.0f);
            auto gr_q = core::gemm(T, hd, T,
                                   dBuf.data(), T,
                                   k_row, hd,
                                   dQ.data(), hd);
            if (!gr_q.success) {
                return mylib::result<Tensor>::failure(
                    mylib::error_code::invalid_argument,
                    "AttentionOperator::backward: dQ gemm 失败: " + gr_q.error_msg);
            }
            // dZ^T
            for (int a = 0; a < T; ++a) {
                for (int bb = 0; bb < T; ++bb) {
                    attnT[static_cast<size_t>(bb) * sT + a] = dBuf[static_cast<size_t>(a) * sT + bb];
                }
            }
            core::aligned_vector<float> dK(static_cast<size_t>(hd) * sT, 0.0f);
            auto gr_k = core::gemm(T, hd, T,
                                   attnT.data(), T,
                                   q_row, hd,
                                   dK.data(), hd);
            if (!gr_k.success) {
                return mylib::result<Tensor>::failure(
                    mylib::error_code::invalid_argument,
                    "AttentionOperator::backward: dK gemm 失败: " + gr_k.error_msg);
            }
            // 累积到 dQKV（q/k/v 通道）
            for (int t = 0; t < T; ++t) {
                for (int d = 0; d < hd; ++d) {
                    const size_t e = static_cast<size_t>(h) * hd + d;
                    const size_t off = (b * sT + static_cast<size_t>(t)) * (3 * sE);
                    dQKV[off + e] += dQ[static_cast<size_t>(t) * hd + d];
                    dQKV[off + sE + e] += dK[static_cast<size_t>(t) * hd + d];
                    dQKV[off + 2 * sE + e] += dV[static_cast<size_t>(t) * hd + d];
                }
            }
        } // 头循环
    } // batch

    // ── dW_qkv = dQKV^T @ x；db_qkv = sum(dQKV)；dx = dQKV @ W_qkv ──
    const size_t threeE = sE * 3;
    core::aligned_vector<float> dQKVT(threeE * sT);
    core::aligned_vector<float> dwq (threeE * sE, 0.0f);  // [3E,E]
    for (size_t b = 0; b < B; ++b) {
        const float* x_n = cached_x_.data() + b * sT * sE;
        const float* dq_n = dQKV.data() + b * sT * threeE;
        // dQKV^T [3E, T]
        for (size_t oe = 0; oe < threeE; ++oe) {
            for (size_t t = 0; t < sT; ++t) {
                dQKVT[oe * sT + t] = dq_n[t * threeE + oe];
            }
        }
        core::aligned_vector<float> dwb2(threeE * sE, 0.0f);
        auto gr_w = core::gemm(static_cast<int>(threeE), E, T,
                               dQKVT.data(), T,
                               x_n, E,
                               dwb2.data(), E);
        if (!gr_w.success) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "AttentionOperator::backward: dW_qkv gemm 失败: " + gr_w.error_msg);
        }
        for (size_t i = 0; i < threeE * sE; ++i) dwq[i] += dwb2[i];
        for (size_t i = 0; i < sT * threeE; ++i) {
            dbqkv[i % threeE] += dq_n[i];
        }
    }
    // dx = dQKV @ W_qkv
    Tensor dx({B, sT, sE});
    for (size_t b = 0; b < B; ++b) {
        const float* dq_n = dQKV.data() + b * sT * threeE;
        float* dx_n = dx.data() + b * sT * sE;
        core::aligned_vector<float> tb(sT * sE, 0.0f);
        auto gr_dx = core::gemm(T, E, static_cast<int>(threeE),
                                dq_n, static_cast<int>(threeE),
                                Wqkv, E,
                                tb.data(), E);
        if (!gr_dx.success) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "AttentionOperator::backward: dx gemm 失败: " + gr_dx.error_msg);
        }
        for (size_t i = 0; i < sT * sE; ++i) dx_n[i] = tb[i];
    }
    dx.set_layout(LayoutKind::sequence);

    // ── 累积参数梯度（纯累积，不除 batch）──
    qkv_weight_.add_grad_inplace(dwq);
    qkv_bias_.add_grad_inplace(dbqkv);
    out_weight_.add_grad_inplace(dWo);
    out_bias_.add_grad_inplace(dbo);

    return mylib::result<Tensor>::success(std::move(dx));
}

mylib::result<void> AttentionOperator::init_params(std::mt19937& rng) {
    if (embed_dim_ == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "AttentionOperator::init_params: 算子未配置");
    }
    // Xavier 初始化：std = sqrt(2/(fan_in+fan_out))
    std::normal_distribution<float> dist(0.0f, 1.0f);
    auto fill_gauss = [&](Parameter& p, size_t fan_in, size_t fan_out) {
        const float st = std::sqrt(2.0f / (static_cast<float>(fan_in) + static_cast<float>(fan_out)));
        auto& v = p.value().values();
        for (auto& x : v) x = dist(rng) * st;
    };
    fill_gauss(qkv_weight_, 3 * embed_dim_, embed_dim_);
    std::fill(qkv_bias_.value().values().begin(), qkv_bias_.value().values().end(), 0.0f);
    fill_gauss(out_weight_, embed_dim_, embed_dim_);
    std::fill(out_bias_.value().values().begin(), out_bias_.value().values().end(), 0.0f);
    return mylib::result<void>::success();
}

mylib::result<std::string> AttentionOperator::serialize() const {
    return mylib::result<std::string>::success("{}");
}

mylib::result<void> AttentionOperator::deserialize(const std::string& /*data*/) {
    return mylib::result<void>::success();
}

} // namespace AI::neural_network::operators