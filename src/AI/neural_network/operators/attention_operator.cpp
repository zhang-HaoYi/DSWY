// attention_operator.cpp - 多头注意力算子实现
// 实现 AttentionOperator 的有状态前向/反向传播（CPU + GPU 驻留）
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
// GPU 常驻（fp32 + fp16 packed 路线 A）：
//   前向：QKV/输出投影复用 dense GEMM 着色器（batch=B*T，dtype 轴=pick_shader）；
//         scores/softmax/context 走 attention 专属 kernel（含 fp16 packed 变体）；
//         中间 QKV/A/Merged 驻留 GPU 供反向（dtype 与输入单轴一致）。
//   反向：dCtx scatter / dA+dV / dsoftmax_jac / dQ+dK / scatter 五段 attention kernel
//         + dense 反向三式（dMerged/dW_out/db_out/dX/dW_qkv/db_qkv）。
//         参数梯度 dW/db 恒 fp32 plain（dense fp16 变体约定）。
//   dropout 训练态：CPU 生成掩码（mt19937(0) 与 CPU 路径同序列）→ 上传 GPU →
//         mask 乘 kernel（前向 A→A_drop 写 scores 槽；反向 dA 原地乘）。
//
// 设计约束：全程 mylib::result，不抛异常。

#include "AI/neural_network/operators/attention_operator.h"
#include "AI/neural_network/core/gemm.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "AI/neural_network/gpu/shaders/attention_shader.h"
#include "AI/neural_network/gpu/shaders/dense_shader.h"
#include "AI/neural_network/gpu/shaders/fp16_select.h"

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

// ── GPU 辅助：按 dense 约定派发一次「Y = X @ W^T + b」GEMM ──
// X [batch, in]、W [out, in]、b [out]、Y [batch, out]
// 复用 dense 着色器（dense 调用点恒 GLSL + DX12 翻译路径；dx12=false）。
// dtype 轴：fp16 时 pick 路线 A packed 变体；forward 接 native（与 dense_operator 对齐）。
mylib::result<void> dispatch_dense_fwd(
    compute::compute_context& ctx,
    gpu::GpuTensor& x, gpu::GpuTensor& w, gpu::GpuTensor& b, gpu::GpuTensor& y,
    uint32_t batch, uint32_t out_f, uint32_t in_f,
    const char* tag, gpu::GpuDType dtype = gpu::GpuDType::fp32) {
    auto* disp = ctx.dispatcher();
    if (!disp) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            std::string(tag) + ": 无 GPU dispatcher");
    }
    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_dense_forward_glsl,
            gpu::shaders::k_dense_forward_fp16_glsl,
            gpu::shaders::k_dense_forward_glsl,
            gpu::shaders::k_dense_forward_fp16_glsl,
            std::string(tag) + "_fwd",
            /*dx12=*/false, dtype,
            gpu::shaders::k_dense_forward_fp16_native_glsl,
            /*native_hlsl=*/nullptr);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = { batch, out_f, in_f };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0},
        {3, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            std::string(tag) + ": dense 前向着色器设置失败");
    }
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(x.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &const_cast<std::shared_ptr<rhi::buffer>&>(w.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &const_cast<std::shared_ptr<rhi::buffer>&>(b.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(3, &y.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(batch * out_f, 1, 1);
    if (!dr.success) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            std::string(tag) + ": dense 前向调度失败: " + dr.error_message);
    }
    return mylib::result<void>::success();
}

// ── GPU 辅助：dX = dY @ W（dense 反向 grad_input）──
// dY [batch, out]、W [out, in] → dX [batch, in]
mylib::result<void> dispatch_dense_bwd_input(
    compute::compute_context& ctx,
    gpu::GpuTensor& dy, gpu::GpuTensor& w, gpu::GpuTensor& dx,
    uint32_t batch, uint32_t out_f, uint32_t in_f,
    const char* tag, gpu::GpuDType dtype = gpu::GpuDType::fp32) {
    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_dense_backward_input_glsl,
            gpu::shaders::k_dense_backward_input_fp16_glsl,
            gpu::shaders::k_dense_backward_input_glsl,
            gpu::shaders::k_dense_backward_input_fp16_glsl,
            std::string(tag) + "_bin",
            /*dx12=*/false, dtype);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = { batch, out_f, in_f };
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            std::string(tag) + ": dense bwd_input 着色器失败");
    }
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(dy.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &const_cast<std::shared_ptr<rhi::buffer>&>(w.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &dx.buffer(), rhi::descriptor_type::storage_buffer);
    auto dr = disp->dispatch_global(batch * in_f, 1, 1);
    if (!dr.success) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            std::string(tag) + ": dense bwd_input 调度失败: " + dr.error_message);
    }
    return mylib::result<void>::success();
}

// ── GPU 辅助：dW = dY^T @ X（dense 反向 grad_weights）──
mylib::result<void> dispatch_dense_bwd_weight(
    compute::compute_context& ctx,
    gpu::GpuTensor& dy, gpu::GpuTensor& x, gpu::GpuTensor& dw,
    uint32_t batch, uint32_t out_f, uint32_t in_f,
    const char* tag, gpu::GpuDType dtype = gpu::GpuDType::fp32) {
    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    {
        // dW 输出恒 fp32 plain（参数梯度 scratch 铁律，dense fp16 变体已内建）
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_dense_backward_weight_glsl,
            gpu::shaders::k_dense_backward_weight_fp16_glsl,
            gpu::shaders::k_dense_backward_weight_glsl,
            gpu::shaders::k_dense_backward_weight_fp16_glsl,
            std::string(tag) + "_bwt",
            /*dx12=*/false, dtype);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = { batch, out_f, in_f };
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            std::string(tag) + ": dense bwd_weight 着色器失败");
    }
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(dy.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &const_cast<std::shared_ptr<rhi::buffer>&>(x.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &dw.buffer(), rhi::descriptor_type::storage_buffer);
    auto dr = disp->dispatch_global(out_f * in_f, 1, 1);
    if (!dr.success) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            std::string(tag) + ": dense bwd_weight 调度失败: " + dr.error_message);
    }
    return mylib::result<void>::success();
}

// ── GPU 辅助：db = sum_batch(dY)（dense 反向 grad_bias）──
mylib::result<void> dispatch_dense_bwd_bias(
    compute::compute_context& ctx,
    gpu::GpuTensor& dy, gpu::GpuTensor& db,
    uint32_t batch, uint32_t out_f,
    const char* tag, gpu::GpuDType dtype = gpu::GpuDType::fp32) {
    (void)batch;
    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    {
        // db 输出恒 fp32 plain（参数梯度 scratch 铁律）
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_dense_backward_bias_glsl,
            gpu::shaders::k_dense_backward_bias_fp16_glsl,
            gpu::shaders::k_dense_backward_bias_glsl,
            gpu::shaders::k_dense_backward_bias_fp16_glsl,
            std::string(tag) + "_bbi",
            /*dx12=*/false, dtype);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = { batch, out_f };
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            std::string(tag) + ": dense bwd_bias 着色器失败");
    }
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(dy.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &db.buffer(), rhi::descriptor_type::storage_buffer);
    auto dr = disp->dispatch_global(out_f, 1, 1);
    if (!dr.success) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            std::string(tag) + ": dense bwd_bias 调度失败: " + dr.error_message);
    }
    return mylib::result<void>::success();
}

// ── GPU 辅助：attention 专属 kernel 派发（GLSL/HLSL × fp32/fp16 四变体）──
mylib::result<void> dispatch_attn_kernel(
    compute::compute_context& ctx,
    const char* glsl, const char* fp16_glsl,
    const char* hlsl, const char* fp16_hlsl,
    const std::string& name,
    std::vector<uint32_t> push,
    std::vector<rhi::descriptor_binding> bindings,
    std::vector<std::pair<int, std::shared_ptr<rhi::buffer>*>> binds,
    uint32_t grid_x,
    gpu::GpuDType dtype = gpu::GpuDType::fp32) {
    auto* disp = ctx.dispatcher();
    if (!disp) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error, name + ": 无 dispatcher");
    }
    rhi::compute_shader_config cfg;
    {
        const bool dx12 = (ctx.backend() == rhi::backend_type::directx12);
        const auto pick = gpu::shaders::pick_shader(
            glsl, fp16_glsl, hlsl, fp16_hlsl, name, dx12, dtype);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = std::move(push);
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error, name + ": 着色器设置失败");
    }
    for (auto& [slot, buf] : binds) {
        disp->bind_buffer(slot, buf, rhi::descriptor_type::storage_buffer);
    }
    auto dr = disp->dispatch_global(grid_x, 1, 1);
    if (!dr.success) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            name + ": 调度失败: " + dr.error_message);
    }
    return mylib::result<void>::success();
}

// ── GPU 辅助：dropout 掩码乘法 out[i] = act[i] * mask[i] ──
// mask 恒 fp32 plain；act/out 随 dtype（fp16 时 packed half）。可原地（act 与 out 同缓冲）。
mylib::result<void> dispatch_mask_mul(
    compute::compute_context& ctx,
    gpu::GpuTensor& act, gpu::GpuTensor& mask, gpu::GpuTensor& out,
    uint32_t n, gpu::GpuDType dtype,
    const char* tag) {
    return dispatch_attn_kernel(
        ctx,
        gpu::shaders::k_attn_mask_mul_glsl,
        gpu::shaders::k_attn_mask_mul_fp16_glsl,
        gpu::shaders::k_attn_mask_mul_hlsl,
        gpu::shaders::k_attn_mask_mul_fp16_hlsl,
        std::string(tag),
        { n },
        { {0, rhi::descriptor_type::storage_buffer, 1, 0},
          {1, rhi::descriptor_type::storage_buffer, 1, 0},
          {2, rhi::descriptor_type::storage_buffer, 1, 0} },
        { {0, &act.buffer()},
          {1, &mask.buffer()},
          {2, &out.buffer()} },
        n, dtype);
}

// 辅助：B 的 uint32（避免重复 static_cast）
inline uint32_t uB_from(size_t b) { return static_cast<uint32_t>(b); }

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
    // 结构变化 ⇒ GPU 权重/中间缓存全部失效
    gpu_params_valid_ = false;
    gpu_qkv_cache_ = gpu::GpuTensor();
    gpu_attn_cache_ = gpu::GpuTensor();
    gpu_merged_cache_ = gpu::GpuTensor();
    gpu_mask_cache_ = gpu::GpuTensor();
    clear_pending_param_grads();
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
    // CPU 前向 ⇒ GPU 中间缓存失效（防陈旧 GPU 反向误用）
    gpu_qkv_cache_ = gpu::GpuTensor();
    gpu_attn_cache_ = gpu::GpuTensor();
    gpu_merged_cache_ = gpu::GpuTensor();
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
    // 权重变化 ⇒ GPU 驻留缓存失效
    gpu_params_valid_ = false;
    return mylib::result<void>::success();
}

mylib::result<std::string> AttentionOperator::serialize() const {
    return mylib::result<std::string>::success("{}");
}

mylib::result<void> AttentionOperator::deserialize(const std::string& /*data*/) {
    return mylib::result<void>::success();
}

// ==============================================================================
// GPU 常驻：权重 ensure / 前向 / 反向 / pending / sync
// ==============================================================================

bool AttentionOperator::gpu_kernel_supported() const {
    return embed_dim_ > 0 && num_heads_ > 0 && head_dim_ > 0;
}

mylib::result<void> AttentionOperator::ensure_params_on_gpu(
    LayoutKind layout, gpu::GpuDType dtype) {
    auto& ctx = compute::compute_context::instance();
    // 四参数版本联合键（任一变化即失效重传）
    const uint64_t cur_version =
        qkv_weight_.version() ^ (qkv_bias_.version() * 0x9E3779B97F4A7C15ULL) ^
        (out_weight_.version() * 0xBF58476D1CE4E5B9ULL) ^
        (out_bias_.version() * 0x94D049BB133111EBULL);

    if (gpu_params_valid_ && gpu_params_version_ == cur_version &&
        gpu_qkv_w_cache_.element_count() == qkv_weight_.value().size() &&
        gpu_qkv_b_cache_.element_count() == qkv_bias_.value().size() &&
        gpu_out_w_cache_.element_count() == out_weight_.value().size() &&
        gpu_out_b_cache_.element_count() == out_bias_.value().size() &&
        gpu_qkv_w_cache_.dtype() == dtype &&
        gpu_qkv_w_cache_.has_gpu_buffer() && gpu_qkv_b_cache_.has_gpu_buffer() &&
        gpu_out_w_cache_.has_gpu_buffer() && gpu_out_b_cache_.has_gpu_buffer()) {
        return mylib::result<void>::success();
    }

    auto upload_one = [&](gpu::GpuTensor& gt, Parameter& p,
                          const char* site) -> mylib::result<void> {
        if (!ctx.allocate_gpu_tensor(gt, p.value().size(), layout, dtype)) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
        gt.set_host(p.value().values(), layout);
        diagnostics::upload_site_scope scope(site);
        if (!ctx.upload_to_gpu(gt)) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
        return mylib::result<void>::success();
    };

    auto r1 = upload_one(gpu_qkv_w_cache_, qkv_weight_, "attn_params");
    if (!r1.ok()) { gpu_params_valid_ = false; return r1; }
    auto r2 = upload_one(gpu_qkv_b_cache_, qkv_bias_, "attn_params");
    if (!r2.ok()) { gpu_params_valid_ = false; return r2; }
    auto r3 = upload_one(gpu_out_w_cache_, out_weight_, "attn_params");
    if (!r3.ok()) { gpu_params_valid_ = false; return r3; }
    auto r4 = upload_one(gpu_out_b_cache_, out_bias_, "attn_params");
    if (!r4.ok()) { gpu_params_valid_ = false; return r4; }

    {
        const uint64_t reup = gpu_qkv_w_cache_.size_bytes() + gpu_qkv_b_cache_.size_bytes() +
                              gpu_out_w_cache_.size_bytes() + gpu_out_b_cache_.size_bytes();
        diagnostics::note_weight_reupload(reup);
        auto* disp = ctx.dispatcher();
        if (disp && disp->is_batching()) {
            diagnostics::note_batch_io("weight_upload", reup);
        }
    }

    gpu_params_version_ = cur_version;
    gpu_params_valid_ = true;
    return mylib::result<void>::success();
}

void AttentionOperator::warm_prologue_params(LayoutKind layout) {
    (void)ensure_params_on_gpu(
        layout, compute::compute_context::instance().active_dtype());
}

void AttentionOperator::flush_param_grads_to_parameters() {
    if (!has_pending_param_grads_) return;
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) return;
    if (!ctx.download_from_gpu(gpu_pending_dwqkv_) ||
        !ctx.download_from_gpu(gpu_pending_dbqkv_) ||
        !ctx.download_from_gpu(gpu_pending_dwo_) ||
        !ctx.download_from_gpu(gpu_pending_dbo_)) {
        print(MES::_war, "<Attention> flush_param_grads: 下载参数梯度失败，本步该层 GPU 梯度丢弃");
        clear_pending_param_grads();
        return;
    }
    finish_pending_param_grads(true);
}

void AttentionOperator::collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) {
    if (!has_pending_param_grads_) return;
    out.push_back(&gpu_pending_dwqkv_);
    out.push_back(&gpu_pending_dbqkv_);
    out.push_back(&gpu_pending_dwo_);
    out.push_back(&gpu_pending_dbo_);
}

void AttentionOperator::finish_pending_param_grads(bool ok) {
    if (!has_pending_param_grads_) return;
    if (!ok ||
        gpu_pending_dwqkv_.host_data().empty() ||
        gpu_pending_dbqkv_.host_data().empty() ||
        gpu_pending_dwo_.host_data().empty() ||
        gpu_pending_dbo_.host_data().empty()) {
        if (!ok) clear_pending_param_grads();
        return;
    }
    core::aligned_vector<float> dwq(gpu_pending_dwqkv_.host_data().begin(),
                                    gpu_pending_dwqkv_.host_data().end());
    core::aligned_vector<float> dbq(gpu_pending_dbqkv_.host_data().begin(),
                                    gpu_pending_dbqkv_.host_data().end());
    core::aligned_vector<float> dwo(gpu_pending_dwo_.host_data().begin(),
                                    gpu_pending_dwo_.host_data().end());
    core::aligned_vector<float> dbo(gpu_pending_dbo_.host_data().begin(),
                                    gpu_pending_dbo_.host_data().end());
    qkv_weight_.add_grad_inplace(dwq);
    qkv_bias_.add_grad_inplace(dbq);
    out_weight_.add_grad_inplace(dwo);
    out_bias_.add_grad_inplace(dbo);
    clear_pending_param_grads();
}

void AttentionOperator::clear_pending_param_grads() {
    has_pending_param_grads_ = false;
    gpu_pending_dwqkv_ = gpu::GpuTensor();
    gpu_pending_dbqkv_ = gpu::GpuTensor();
    gpu_pending_dwo_ = gpu::GpuTensor();
    gpu_pending_dbo_ = gpu::GpuTensor();
}

// ── GPU 前向核：全程驻留，不下载 ──
mylib::result<gpu::GpuTensor> AttentionOperator::forward_gpu_impl(
    const gpu::GpuTensor& input) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    // 形状：优先 shape，否则由 element_count / E 推 batch*T
    if (!input.has_shape() || input.shape().size() != 3) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "Attention GPU 前向: 输入须带 3D 形状 [B,T,C]");
    }
    const size_t B = input.shape()[0];
    const size_t T = input.shape()[1];
    const size_t C = input.shape()[2];
    const size_t E = embed_dim_;
    const size_t H = num_heads_;
    const size_t hd = head_dim_;
    if (B == 0 || T == 0 || C != E || input.element_count() != B * T * E) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "Attention GPU 前向: 输入形状与算子结构不匹配");
    }
    // fp16 / fp32 单轴：dtype 随输入，中间缓存与 kernel 变体同轴
    const gpu::GpuDType dt = input.dtype();
    if (dt != gpu::GpuDType::fp32 && dt != gpu::GpuDType::fp16) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "Attention GPU 前向: 不支持的存储精度，回退 CPU");
    }

    auto pr = ensure_params_on_gpu(input.layout(), dt);
    if (!pr.ok()) {
        return mylib::result<gpu::GpuTensor>::failure(pr.error(), pr.message());
    }

    const uint32_t bT = static_cast<uint32_t>(B * T);
    const uint32_t uE = static_cast<uint32_t>(E);
    const uint32_t uH = static_cast<uint32_t>(H);
    const uint32_t uT = static_cast<uint32_t>(T);
    const uint32_t uhd = static_cast<uint32_t>(hd);

    const size_t qkv_n = B * T * 3 * E;
    const size_t attn_n = B * H * T * T;
    const size_t merged_n = B * T * E;

    // 训练态 dropout：CPU 生成掩码（与 CPU 路径同 mt19937(0) 序列）并上传 GPU
    const bool use_dropout = (dropout_ > 0.0f) && training_;
    const float keep = 1.0f - dropout_;
    if (use_dropout) {
        cached_mask_.resize(attn_n);
        std::mt19937 rng(0);
        std::uniform_real_distribution<float> ud(0.0f, 1.0f);
        for (auto& m : cached_mask_) {
            m = (ud(rng) < keep) ? (1.0f / keep) : 0.0f;
        }
        if (!ctx.allocate_gpu_tensor(gpu_mask_cache_, attn_n, LayoutKind::image,
                                     gpu::GpuDType::fp32) ||
            !gpu_mask_cache_.has_gpu_buffer()) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error,
                "Attention GPU 前向: dropout 掩码缓冲分配失败");
        }
        gpu_mask_cache_.set_host(cached_mask_, LayoutKind::image);
        if (!ctx.upload_to_gpu(gpu_mask_cache_)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error,
                "Attention GPU 前向: dropout 掩码上传失败");
        }
    } else {
        gpu_mask_cache_ = gpu::GpuTensor();
        cached_mask_.clear();
    }

    // 中间缓冲：QKV [B,T,3E]、Scores/Attn [B,H,T,T]、Merged [B,T,E]（dtype 单轴）
    gpu::GpuTensor gpu_qkv, gpu_scores, gpu_attn, gpu_merged;
    if (!ctx.allocate_gpu_tensor(gpu_qkv, qkv_n, input.layout(), dt) ||
        !ctx.allocate_gpu_tensor(gpu_scores, attn_n, LayoutKind::image, dt) ||
        !ctx.allocate_gpu_tensor(gpu_attn, attn_n, LayoutKind::image, dt) ||
        !ctx.allocate_gpu_tensor(gpu_merged, merged_n, input.layout(), dt)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    gpu_qkv.set_shape({B, T, 3 * E});
    gpu_merged.set_shape({B, T, E});

    // 1) QKV 投影：dense Y = X @ W_qkv^T + b（batch=B*T, out=3E, in=E）
    {
        gpu::GpuTensor x_view = input.share_buffer();
        auto r = dispatch_dense_fwd(ctx, x_view, gpu_qkv_w_cache_, gpu_qkv_b_cache_, gpu_qkv,
                                    bT, 3 * uE, uE, "attn_qkv", dt);
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
    }

    // 2) scores（含 1/sqrt(hd) 缩放）
    {
        auto r = dispatch_attn_kernel(
            ctx,
            gpu::shaders::k_attn_scores_glsl,
            gpu::shaders::k_attn_scores_fp16_glsl,
            gpu::shaders::k_attn_scores_hlsl,
            gpu::shaders::k_attn_scores_fp16_hlsl,
            "attn_scores",
            { uB_from(B), uH, uT, uhd },
            { {0, rhi::descriptor_type::storage_buffer, 1, 0},
              {1, rhi::descriptor_type::storage_buffer, 1, 0} },
            { {0, &const_cast<std::shared_ptr<rhi::buffer>&>(gpu_qkv.buffer())},
              {1, &gpu_scores.buffer()} },
            static_cast<uint32_t>(attn_n), dt);
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
    }

    // 3) 行 softmax（数值稳定减 max）→ 纯 A 入 gpu_attn
    {
        auto r = dispatch_attn_kernel(
            ctx,
            gpu::shaders::k_attn_softmax_glsl,
            gpu::shaders::k_attn_softmax_fp16_glsl,
            gpu::shaders::k_attn_softmax_hlsl,
            gpu::shaders::k_attn_softmax_fp16_hlsl,
            "attn_softmax",
            { uB_from(B), uH, uT, 0u },
            { {0, rhi::descriptor_type::storage_buffer, 1, 0},
              {1, rhi::descriptor_type::storage_buffer, 1, 0} },
            { {0, &gpu_scores.buffer()},
              {1, &gpu_attn.buffer()} },
            static_cast<uint32_t>(B * H * T), dt);
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
    }

    // 3.5) 训练 dropout：A_drop = A * mask 写 scores 槽（attn 缓存保留纯 A）
    gpu::GpuTensor* ctx_src = &gpu_attn;
    if (use_dropout) {
        auto r = dispatch_mask_mul(ctx, gpu_attn, gpu_mask_cache_, gpu_scores,
                                   static_cast<uint32_t>(attn_n), dt, "attn_drop");
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
        ctx_src = &gpu_scores;
    }

    // 4) context → merged [B,T,E]（dropout 时读 A_drop）
    {
        auto r = dispatch_attn_kernel(
            ctx,
            gpu::shaders::k_attn_context_glsl,
            gpu::shaders::k_attn_context_fp16_glsl,
            gpu::shaders::k_attn_context_hlsl,
            gpu::shaders::k_attn_context_fp16_hlsl,
            "attn_context",
            { uB_from(B), uH, uT, uhd, uE },
            { {0, rhi::descriptor_type::storage_buffer, 1, 0},
              {1, rhi::descriptor_type::storage_buffer, 1, 0},
              {2, rhi::descriptor_type::storage_buffer, 1, 0} },
            { {0, &ctx_src->buffer()},
              {1, &const_cast<std::shared_ptr<rhi::buffer>&>(gpu_qkv.buffer())},
              {2, &gpu_merged.buffer()} },
            static_cast<uint32_t>(merged_n), dt);
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
    }

    // 5) 输出投影：dense Y = merged @ W_out^T + b
    gpu::GpuTensor out;
    if (!ctx.allocate_gpu_tensor(out, merged_n, input.layout(), dt)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    out.set_shape({B, T, E});
    {
        auto r = dispatch_dense_fwd(ctx, gpu_merged, gpu_out_w_cache_, gpu_out_b_cache_, out,
                                    bT, uE, uE, "attn_outproj", dt);
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
    }

    // 驻留中间缓存（供反向）；scores 用后即弃（dropout 时 scores=A_drop 已被 context 消费）
    gpu_qkv_cache_ = std::move(gpu_qkv);
    gpu_attn_cache_ = std::move(gpu_attn);
    gpu_merged_cache_ = std::move(gpu_merged);

    // CPU 反向缓存：from_cpu 时 host 镜像免费拷贝；from_gpu 时留空待 sync
    if (input.has_host()) {
        cached_x_ = Tensor({B, T, E});
        const size_t n_in = std::min(cached_x_.size(), input.host_data().size());
        std::copy(input.host_data().begin(),
                  input.host_data().begin() + static_cast<std::ptrdiff_t>(n_in),
                  cached_x_.data());
        // 由 host QKV 重建 q/k/v/attn/merged 代价高；GPU 路径不填这些 CPU 缓存，
        // 回退时走 rebuild_cpu_caches_from_gpu_（下载 GPU 中间量，语义完整）。
        cached_q_ = Tensor();
        cached_k_ = Tensor();
        cached_v_ = Tensor();
        cached_attn_ = Tensor();
        cached_merged_ = Tensor();
        // cached_mask_ 已在上方训练态分支填充（与 CPU 同 RNG），非训练态清空
    } else {
        cached_x_ = Tensor();
        cached_q_ = Tensor();
        cached_k_ = Tensor();
        cached_v_ = Tensor();
        cached_attn_ = Tensor();
        cached_merged_ = Tensor();
    }

    return mylib::result<gpu::GpuTensor>::success(std::move(out));
}

// 设备感知入口：优先 GPU；失败回退 CPU（silu/dense 三岔模式）
mylib::result<gpu::ComputeOutput> AttentionOperator::forward_device(
    const gpu::ComputeInput& in) {
    auto gout = gpu::GpuOperator::run_gpu_forward(in);
    if (gout.ok()) {
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::gpu_result(gout.value(), LayoutKind::sequence));
    }
    if (!in.has_cpu()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, "Attention GPU 回退缺少 CPU 输入");
    }
    diagnostics::note_gpu_fallback(
        "attention", "forward_device 回退 → CPU 前向",
        std::string("目标设备=") +
            (compute_device() == compute::compute_device::RHI ? "RHI" : "CPU") +
            " GPU 失败原因=" + gout.message());
    auto r = forward(in.cpu);
    if (!r.ok()) {
        return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
    }
    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::cpu_result(r.value(), LayoutKind::sequence));
}

// ── GPU 反向张量核 ──
mylib::result<gpu::GpuTensor> AttentionOperator::backward_gpu_tensor(
    const gpu::GpuTensor& grad_output) {
    auto& ctx = compute::compute_context::instance();
    // 守卫 1：上下文
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    // 守卫 2：dy 有效缓冲
    const size_t n = grad_output.element_count();
    if (!grad_output.has_gpu_buffer() || n == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "Attention backward GPU: grad_output 无有效 GPU 缓冲");
    }
    // 守卫 3：前向 GPU 输入与中间缓存齐全
    if (!gpu_input_cache_.has_gpu_buffer() ||
        !gpu_qkv_cache_.has_gpu_buffer() ||
        !gpu_attn_cache_.has_gpu_buffer() ||
        !gpu_merged_cache_.has_gpu_buffer()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "Attention backward GPU: 缺少前向 GPU 缓存");
    }
    // 守卫 4：结构
    const size_t E = embed_dim_;
    const size_t H = num_heads_;
    const size_t hd = head_dim_;
    if (E == 0 || H == 0 || hd == 0 || n % E != 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "Attention backward GPU: 梯度元素数与 embed_dim 不匹配");
    }
    const size_t bT = n / E;  // B*T
    if (bT == 0 || gpu_input_cache_.element_count() != n ||
        gpu_qkv_cache_.element_count() != bT * 3 * E ||
        gpu_merged_cache_.element_count() != n) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "Attention backward GPU: 前向缓存元素数与梯度不一致");
    }
    // 守卫 5：B/T 需从 shape 恢复（scores/attn 依赖 B、H、T 分解）
    if (!gpu_input_cache_.has_shape() || gpu_input_cache_.shape().size() != 3) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "Attention backward GPU: 前向输入缓存缺少 3D 形状");
    }
    const size_t B = gpu_input_cache_.shape()[0];
    const size_t T = gpu_input_cache_.shape()[1];
    if (B == 0 || T == 0 || B * T != bT) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "Attention backward GPU: B*T 与梯度元素数不一致");
    }
    if (gpu_attn_cache_.element_count() != B * H * T * T) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "Attention backward GPU: attn 缓存元素数不一致");
    }
    // 守卫 6：dtype 一致性（fp32/fp16 单轴；grad 与前向输入缓存必须同轴）
    const gpu::GpuDType dt = gpu_input_cache_.dtype();
    if (grad_output.dtype() != dt) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "Attention backward GPU: 梯度与前向缓存 dtype 不一致，回退 CPU");
    }
    if (dt != gpu::GpuDType::fp32 && dt != gpu::GpuDType::fp16) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "Attention backward GPU: 不支持的存储精度，回退 CPU");
    }
    // 中间缓存 dtype 单轴一致（P2：前向建立的 qkv/attn/merged 与输入同轴）
    if (gpu_qkv_cache_.dtype() != dt ||
        gpu_attn_cache_.dtype() != dt ||
        gpu_merged_cache_.dtype() != dt) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "Attention backward GPU: 中间缓存 dtype 与前向输入不一致，回退 CPU");
    }
    // 守卫 7：训练态 dropout 需掩码 GPU 驻留（正常由前向建立；缺失则防御回退）
    const bool use_dropout = (dropout_ > 0.0f) && training_;
    if (use_dropout && !gpu_mask_cache_.has_gpu_buffer()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "Attention backward GPU: 缺少 dropout 掩码缓存，回退 CPU");
    }

    const uint32_t uB = static_cast<uint32_t>(B);
    const uint32_t uT = static_cast<uint32_t>(T);
    const uint32_t uE = static_cast<uint32_t>(E);
    const uint32_t uH = static_cast<uint32_t>(H);
    const uint32_t uhd = static_cast<uint32_t>(hd);
    const uint32_t uBT = static_cast<uint32_t>(bT);
    const size_t attn_n = B * H * T * T;
    const size_t head_n = B * H * T * hd;
    const size_t threeE = 3 * E;

    // 权重 ensure（version 未变零重传）
    auto pr = ensure_params_on_gpu(LayoutKind::sequence, dt);
    if (!pr.ok()) {
        return mylib::result<gpu::GpuTensor>::failure(pr.error(), pr.message());
    }

    gpu::GpuTensor gpu_dy = grad_output.share_buffer();
    gpu::GpuTensor gpu_x = gpu_input_cache_.share_buffer();
    gpu::GpuTensor gpu_qkv = gpu_qkv_cache_.share_buffer();
    gpu::GpuTensor gpu_a = gpu_attn_cache_.share_buffer();

    // 分配中间梯度（dtype 随链路单轴）
    gpu::GpuTensor gpu_dmerged, gpu_dctx, gpu_dattn, gpu_dscores, gpu_dv, gpu_dq, gpu_dk, gpu_dqkv;
    if (!ctx.allocate_gpu_tensor(gpu_dmerged, n, LayoutKind::sequence, dt) ||
        !ctx.allocate_gpu_tensor(gpu_dctx, head_n, LayoutKind::image, dt) ||
        !ctx.allocate_gpu_tensor(gpu_dattn, attn_n, LayoutKind::image, dt) ||
        !ctx.allocate_gpu_tensor(gpu_dscores, attn_n, LayoutKind::image, dt) ||
        !ctx.allocate_gpu_tensor(gpu_dv, head_n, LayoutKind::image, dt) ||
        !ctx.allocate_gpu_tensor(gpu_dq, head_n, LayoutKind::image, dt) ||
        !ctx.allocate_gpu_tensor(gpu_dk, head_n, LayoutKind::image, dt) ||
        !ctx.allocate_gpu_tensor(gpu_dqkv, bT * threeE, LayoutKind::sequence, dt)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    gpu_dmerged.set_shape({B, T, E});
    gpu_dctx.set_shape({B, H, T, hd});
    gpu_dqkv.set_shape({B, T, threeE});

    // Step A: dMerged = dOut @ W_out（dense bwd_input：out=E, in=E）
    {
        auto r = dispatch_dense_bwd_input(ctx, gpu_dy, gpu_out_w_cache_, gpu_dmerged,
                                          uBT, uE, uE, "attn_dm", dt);
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
    }

    // Step B: dCtx[b,h,t,d] = dMerged[b,t,h*hd+d]（scatter 通道→多头）
    {
        auto r = dispatch_attn_kernel(
            ctx,
            gpu::shaders::k_attn_bwd_dctx_scatter_glsl,
            gpu::shaders::k_attn_bwd_dctx_scatter_fp16_glsl,
            gpu::shaders::k_attn_bwd_dctx_scatter_hlsl,
            gpu::shaders::k_attn_bwd_dctx_scatter_fp16_hlsl,
            "attn_dctx_scatter",
            { uB, uH, uT, uhd, uE },
            { {0, rhi::descriptor_type::storage_buffer, 1, 0},
              {1, rhi::descriptor_type::storage_buffer, 1, 0} },
            { {0, &gpu_dmerged.buffer()},
              {1, &gpu_dctx.buffer()} },
            static_cast<uint32_t>(head_n), dt);
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
    }

    // Step C: dA = dCtx @ V^T
    {
        auto r = dispatch_attn_kernel(
            ctx,
            gpu::shaders::k_attn_bwd_dattn_glsl,
            gpu::shaders::k_attn_bwd_dattn_fp16_glsl,
            gpu::shaders::k_attn_bwd_dattn_hlsl,
            gpu::shaders::k_attn_bwd_dattn_fp16_hlsl,
            "attn_bwd_dattn",
            { uB, uH, uT, uhd },
            { {0, rhi::descriptor_type::storage_buffer, 1, 0},
              {1, rhi::descriptor_type::storage_buffer, 1, 0},
              {2, rhi::descriptor_type::storage_buffer, 1, 0} },
            { {0, &gpu_dctx.buffer()},
              {1, &const_cast<std::shared_ptr<rhi::buffer>&>(gpu_qkv.buffer())},
              {2, &gpu_dattn.buffer()} },
            static_cast<uint32_t>(attn_n), dt);
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
    }

    // Step C.5: 训练 dropout 反向：dA_masked = dA * mask（原地写回 gpu_dattn）
    if (use_dropout) {
        auto r = dispatch_mask_mul(ctx, gpu_dattn, gpu_mask_cache_, gpu_dattn,
                                   static_cast<uint32_t>(attn_n), dt, "attn_bwd_drop");
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
    }

    // Step D: dV = A^T @ dCtx
    {
        auto r = dispatch_attn_kernel(
            ctx,
            gpu::shaders::k_attn_bwd_dv_glsl,
            gpu::shaders::k_attn_bwd_dv_fp16_glsl,
            gpu::shaders::k_attn_bwd_dv_hlsl,
            gpu::shaders::k_attn_bwd_dv_fp16_hlsl,
            "attn_bwd_dv",
            { uB, uH, uT, uhd },
            { {0, rhi::descriptor_type::storage_buffer, 1, 0},
              {1, rhi::descriptor_type::storage_buffer, 1, 0},
              {2, rhi::descriptor_type::storage_buffer, 1, 0} },
            { {0, &const_cast<std::shared_ptr<rhi::buffer>&>(gpu_a.buffer())},
              {1, &gpu_dctx.buffer()},
              {2, &gpu_dv.buffer()} },
            static_cast<uint32_t>(head_n), dt);
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
    }

    // Step E: dS = softmax_jac(A, dA) * scale
    {
        auto r = dispatch_attn_kernel(
            ctx,
            gpu::shaders::k_attn_bwd_dsoftmax_glsl,
            gpu::shaders::k_attn_bwd_dsoftmax_fp16_glsl,
            gpu::shaders::k_attn_bwd_dsoftmax_hlsl,
            gpu::shaders::k_attn_bwd_dsoftmax_fp16_hlsl,
            "attn_bwd_dsoftmax",
            { uB, uH, uT, uhd },
            { {0, rhi::descriptor_type::storage_buffer, 1, 0},
              {1, rhi::descriptor_type::storage_buffer, 1, 0},
              {2, rhi::descriptor_type::storage_buffer, 1, 0} },
            { {0, &const_cast<std::shared_ptr<rhi::buffer>&>(gpu_a.buffer())},
              {1, &gpu_dattn.buffer()},
              {2, &gpu_dscores.buffer()} },
            static_cast<uint32_t>(B * H * T), dt);
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
    }

    // Step F: dQ = dS @ K
    {
        auto r = dispatch_attn_kernel(
            ctx,
            gpu::shaders::k_attn_bwd_dq_glsl,
            gpu::shaders::k_attn_bwd_dq_fp16_glsl,
            gpu::shaders::k_attn_bwd_dq_hlsl,
            gpu::shaders::k_attn_bwd_dq_fp16_hlsl,
            "attn_bwd_dq",
            { uB, uH, uT, uhd },
            { {0, rhi::descriptor_type::storage_buffer, 1, 0},
              {1, rhi::descriptor_type::storage_buffer, 1, 0},
              {2, rhi::descriptor_type::storage_buffer, 1, 0} },
            { {0, &gpu_dscores.buffer()},
              {1, &const_cast<std::shared_ptr<rhi::buffer>&>(gpu_qkv.buffer())},
              {2, &gpu_dq.buffer()} },
            static_cast<uint32_t>(head_n), dt);
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
    }

    // Step G: dK = dS^T @ Q
    {
        auto r = dispatch_attn_kernel(
            ctx,
            gpu::shaders::k_attn_bwd_dk_glsl,
            gpu::shaders::k_attn_bwd_dk_fp16_glsl,
            gpu::shaders::k_attn_bwd_dk_hlsl,
            gpu::shaders::k_attn_bwd_dk_fp16_hlsl,
            "attn_bwd_dk",
            { uB, uH, uT, uhd },
            { {0, rhi::descriptor_type::storage_buffer, 1, 0},
              {1, rhi::descriptor_type::storage_buffer, 1, 0},
              {2, rhi::descriptor_type::storage_buffer, 1, 0} },
            { {0, &gpu_dscores.buffer()},
              {1, &const_cast<std::shared_ptr<rhi::buffer>&>(gpu_qkv.buffer())},
              {2, &gpu_dk.buffer()} },
            static_cast<uint32_t>(head_n), dt);
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
    }

    // Step H: scatter dQ/dK/dV → dQKV [B,T,3E]
    {
        auto r = dispatch_attn_kernel(
            ctx,
            gpu::shaders::k_attn_bwd_scatter_dqkv_glsl,
            gpu::shaders::k_attn_bwd_scatter_dqkv_fp16_glsl,
            gpu::shaders::k_attn_bwd_scatter_dqkv_hlsl,
            gpu::shaders::k_attn_bwd_scatter_dqkv_fp16_hlsl,
            "attn_bwd_scatter",
            { uB, uH, uT, uhd, uE },
            { {0, rhi::descriptor_type::storage_buffer, 1, 0},
              {1, rhi::descriptor_type::storage_buffer, 1, 0},
              {2, rhi::descriptor_type::storage_buffer, 1, 0},
              {3, rhi::descriptor_type::storage_buffer, 1, 0} },
            { {0, &gpu_dq.buffer()},
              {1, &gpu_dk.buffer()},
              {2, &gpu_dv.buffer()},
              {3, &gpu_dqkv.buffer()} },
            static_cast<uint32_t>(bT * threeE), dt);
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
    }

    // Step I: dW_qkv = dQKV^T @ X → pending；db_qkv = sum dQKV → pending
    gpu::GpuTensor gpu_dwqkv, gpu_dbqkv, gpu_dwo, gpu_dbo;
    if (!ctx.allocate_gpu_tensor(gpu_dwqkv, threeE * E, LayoutKind::image, gpu::GpuDType::fp32) ||
        !ctx.allocate_gpu_tensor(gpu_dbqkv, threeE, LayoutKind::image, gpu::GpuDType::fp32) ||
        !ctx.allocate_gpu_tensor(gpu_dwo, E * E, LayoutKind::image, gpu::GpuDType::fp32) ||
        !ctx.allocate_gpu_tensor(gpu_dbo, E, LayoutKind::image, gpu::GpuDType::fp32)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    {
        auto r = dispatch_dense_bwd_weight(ctx, gpu_dqkv, gpu_x, gpu_dwqkv,
                                           uBT, 3 * uE, uE, "attn_dwqkv", dt);
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
    }
    {
        auto r = dispatch_dense_bwd_bias(ctx, gpu_dqkv, gpu_dbqkv, uBT, 3 * uE, "attn_dbqkv", dt);
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
    }

    // Step J: dW_out = Merged^T @ dOut；db_out = sum dOut
    {
        auto r = dispatch_dense_bwd_weight(ctx, gpu_dy, gpu_merged_cache_, gpu_dwo,
                                           uBT, uE, uE, "attn_dwo", dt);
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
    }
    {
        auto r = dispatch_dense_bwd_bias(ctx, gpu_dy, gpu_dbo, uBT, uE, "attn_dbo", dt);
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
    }

    // Step K: dX = dQKV @ W_qkv（dense bwd_input：out=3E, in=E）
    gpu::GpuTensor gpu_dx;
    if (!ctx.allocate_gpu_tensor(gpu_dx, n, LayoutKind::sequence, gpu::GpuDType::fp32)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    gpu_dx.set_shape({B, T, E});
    {
        auto r = dispatch_dense_bwd_input(ctx, gpu_dqkv, gpu_qkv_w_cache_, gpu_dx,
                                          uBT, 3 * uE, uE, "attn_dx", dt);
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(r.error(), r.message());
        }
    }

    // T-P1B：参数梯度只写 pending，批尾 flush
    gpu_pending_dwqkv_ = std::move(gpu_dwqkv);
    gpu_pending_dbqkv_ = std::move(gpu_dbqkv);
    gpu_pending_dwo_ = std::move(gpu_dwo);
    gpu_pending_dbo_ = std::move(gpu_dbo);
    has_pending_param_grads_ = true;

    return mylib::result<gpu::GpuTensor>::success(std::move(gpu_dx));
}

// GPU backward（CPU 梯度通道）薄包装：上传 dy → backward_gpu_tensor → 下载 dX
mylib::result<Tensor> AttentionOperator::backward_gpu_impl(const Tensor& grad_output) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    gpu::GpuTensor gpu_dy;
    if (!ctx.allocate_gpu_tensor(gpu_dy, grad_output.size(), LayoutKind::sequence,
                                 backward_anchor_dtype())) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "backward GPU 上传失败");
    }
    gpu_dy.set_host(grad_output.values(), LayoutKind::sequence);
    if (grad_output.ndim() > 0) gpu_dy.set_shape(grad_output.shape());
    {
        diagnostics::upload_site_scope site("attn_bwd_dy");
        if (!ctx.upload_to_gpu(gpu_dy)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::internal_error, "backward GPU 上传失败");
        }
    }
    auto dx = backward_gpu_tensor(gpu_dy);
    if (!dx.ok()) {
        return mylib::result<Tensor>::failure(dx.error(), dx.message());
    }
    gpu::GpuTensor dl = dx.value().share_buffer();
    if (!ctx.download_from_gpu(dl)) {
        clear_pending_param_grads();
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "backward GPU 下载 grad_input 失败");
    }
    Tensor result(dl.has_shape() ? dl.shape()
                                 : std::vector<size_t>{dl.host_data().size()});
    std::copy(dl.host_data().begin(), dl.host_data().end(), result.data());
    result.set_layout(LayoutKind::sequence);
    return mylib::result<Tensor>::success(std::move(result));
}

bool AttentionOperator::rebuild_cpu_caches_from_gpu_() {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) return false;
    if (!gpu_input_cache_.has_gpu_buffer() ||
        !gpu_qkv_cache_.has_gpu_buffer() ||
        !gpu_attn_cache_.has_gpu_buffer() ||
        !gpu_merged_cache_.has_gpu_buffer()) {
        return false;
    }
    if (!gpu_input_cache_.has_shape() || gpu_input_cache_.shape().size() != 3) {
        return false;
    }
    const size_t B = gpu_input_cache_.shape()[0];
    const size_t T = gpu_input_cache_.shape()[1];
    const size_t E = embed_dim_;
    const size_t H = num_heads_;
    const size_t hd = head_dim_;
    if (E == 0 || H == 0 || hd == 0 || B * T * E != gpu_input_cache_.element_count()) {
        return false;
    }

    gpu::GpuTensor dx_dl = gpu_input_cache_.share_buffer();
    gpu::GpuTensor dqkv_dl = gpu_qkv_cache_.share_buffer();
    gpu::GpuTensor dattn_dl = gpu_attn_cache_.share_buffer();
    gpu::GpuTensor dmerged_dl = gpu_merged_cache_.share_buffer();
    if (!ctx.download_from_gpu(dx_dl) || !ctx.download_from_gpu(dqkv_dl) ||
        !ctx.download_from_gpu(dattn_dl) || !ctx.download_from_gpu(dmerged_dl)) {
        return false;
    }

    cached_x_ = Tensor({B, T, E});
    const size_t n_x = std::min(cached_x_.size(), dx_dl.host_data().size());
    std::copy(dx_dl.host_data().begin(),
              dx_dl.host_data().begin() + static_cast<std::ptrdiff_t>(n_x),
              cached_x_.data());

    // QKV [B,T,3E] → q/k/v 多头视图 [B,H,T,hd]
    cached_q_ = Tensor({B, H, T, hd});
    cached_k_ = Tensor({B, H, T, hd});
    cached_v_ = Tensor({B, H, T, hd});
    const float* qkv = dqkv_dl.host_data().data();
    const size_t head_buf = T * hd;
    for (size_t b = 0; b < B; ++b) {
        for (size_t t = 0; t < T; ++t) {
            for (size_t e = 0; e < E; ++e) {
                const size_t h = e / hd;
                const size_t d = e % hd;
                const size_t off = b * H * head_buf + h * head_buf + t * hd + d;
                const size_t src = (b * T + t) * (3 * E);
                cached_q_.data()[off] = qkv[src + e];
                cached_k_.data()[off] = qkv[src + E + e];
                cached_v_.data()[off] = qkv[src + 2 * E + e];
            }
        }
    }

    cached_attn_ = Tensor({B, H, T, T});
    const size_t n_a = std::min(cached_attn_.size(), dattn_dl.host_data().size());
    std::copy(dattn_dl.host_data().begin(),
              dattn_dl.host_data().begin() + static_cast<std::ptrdiff_t>(n_a),
              cached_attn_.data());

    cached_merged_ = Tensor({B, T, E});
    const size_t n_m = std::min(cached_merged_.size(), dmerged_dl.host_data().size());
    std::copy(dmerged_dl.host_data().begin(),
              dmerged_dl.host_data().begin() + static_cast<std::ptrdiff_t>(n_m),
              cached_merged_.data());

    // 保留已随 GPU 前向缓存的 dropout 掩码；无 GPU 掩码时清空
    if (cached_mask_.empty() && gpu_mask_cache_.has_gpu_buffer()) {
        gpu::GpuTensor m = gpu_mask_cache_.share_buffer();
        if (ctx.download_from_gpu(m)) {
            cached_mask_.assign(m.host_data().begin(), m.host_data().end());
        }
    } else if (!gpu_mask_cache_.has_gpu_buffer()) {
        cached_mask_.clear();
    }
    return true;
}

bool AttentionOperator::sync_cpu_backward_cache_from_gpu() {
    // CPU 反向缓存已就绪（cached_x_ + cached_attn_ 非空）→ 无需取回
    if (cached_x_.size() > 0 && cached_attn_.size() > 0 &&
        cached_merged_.size() > 0 && cached_q_.size() > 0) {
        return true;
    }
    return rebuild_cpu_caches_from_gpu_();
}

} // namespace AI::neural_network::operators
