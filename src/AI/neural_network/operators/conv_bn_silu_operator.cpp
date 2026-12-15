// conv_bn_silu_operator.cpp - Conv+BN+SiLU 融合算子实现
// 实现 ConvBnSiLUOperator 的 setup 与推理融合前向转发、以及融合单 pass 数学
//
// 实现要点：
// - setup：从原 conv config 读取结构参数，构建 conv/bn/silu 三个子算子
// - forward：训练态委托 CompositeOperator::forward（子链），推理态走 fuse_forward
// - fuse_forward：对卷积输出 z 做 BN+SiLU 单 pass——
//     u = gamma[c] * ((z - running_mean[c]) * inv_std[c]) + beta[c]
//     y = u * sigmoid(u)
//   免去独立 BN 全量归一化与独立 SiLU 全量扫描，中间不落独立 BN 张量
// - backward：继承 CompositeOperator 逆序子链（训练态 forward 已让子缓存就位）

#include "AI/neural_network/operators/conv_bn_silu_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/core/aligned_allocator.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "AI/neural_network/gpu/shaders/cbs_shader.h"
// P2：fp16/fp32 变体选择（name 独立纪律收口；本核只接路线 A 存储变体，无 native 源）
#include "AI/neural_network/gpu/shaders/fp16_select.h"

#include <any>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

namespace AI::neural_network::operators {

namespace {

// 从配置读取整数结构参数（支持 int / double / float），缺失返回默认值
// 与 conv2d/batch_norm 的读取约定保持一致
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

// SiLU：y = x * sigmoid(x)
inline float silu(float x) {
    float sig = 1.0f / (1.0f + std::exp(-x));
    return x * sig;
}

// ── T6：折权缓存键 ──
// FNV-1a 64 混合理由：只做「是否同一版本/同一内容」判等，不参与任何数值计算。
void fold_key_mix(std::uint64_t& h, std::uint64_t v) {
    h ^= v;
    h *= 1099511628211ULL;
}

// 浮点内容哈希（按位，-0.0 与 +0.0 视为不同 ⇒ 最坏是多折一次，不会误用陈旧缓存）
std::uint64_t fold_key_hash_floats(const float* p, std::size_t n) {
    std::uint64_t h = 1469598103934665603ULL;
    fold_key_mix(h, static_cast<std::uint64_t>(n));
    for (std::size_t i = 0; i < n; ++i) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, p + i, sizeof(bits));
        fold_key_mix(h, bits);
    }
    return h;
}

// 缺省启用；MYLIB_CBS_FOLD_CACHE=0 关闭（仅作 A/B 取数，回到「每次重折+重传」）
bool fold_cache_enabled() {
    const char* e = std::getenv("MYLIB_CBS_FOLD_CACHE");
    return !(e != nullptr && e[0] == '0' && e[1] == '\0');
}

} // namespace

mylib::result<void> ConvBnSiLUOperator::setup(const OperatorConfig& config) {
    size_t in = get_uint_param(config, "in_channels", 0);
    size_t out = get_uint_param(config, "out_channels", 0);
    size_t kernel = get_uint_param(config, "kernel_size", 0);
    if (in == 0 || out == 0 || kernel == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "ConvBnSiLUOperator::setup: 缺少有效的 in_channels/out_channels/kernel_size");
    }

    // conv 子算子：复用原 conv 配置（含 stride/padding 等结构参数）
    OperatorConfig conv_cfg;
    conv_cfg.type = "conv2d";
    conv_cfg.params = config.params;

    // bn 子算子：特征数 = 卷积输出通道
    OperatorConfig bn_cfg;
    bn_cfg.type = "batch_norm";
    bn_cfg.params["num_features"] = static_cast<int>(out);

    // silu 子算子：无参数
    OperatorConfig silu_cfg;
    silu_cfg.type = "silu";

    auto conv_sub = create_sub("conv2d", conv_cfg);
    if (!conv_sub.ok()) return mylib::result<void>::failure(conv_sub.error(), conv_sub.message());
    auto bn_sub = create_sub("batch_norm", bn_cfg);
    if (!bn_sub.ok()) return mylib::result<void>::failure(bn_sub.error(), bn_sub.message());
    auto silu_sub = create_sub("silu", silu_cfg);
    if (!silu_sub.ok()) return mylib::result<void>::failure(silu_sub.error(), silu_sub.message());

    conv_sub_ = conv_sub.value();
    bn_sub_ = bn_sub.value();
    silu_sub_ = silu_sub.value();

    add_sub_operator(conv_sub_);
    add_sub_operator(bn_sub_);
    add_sub_operator(silu_sub_);

    return mylib::result<void>::success();
}

std::string ConvBnSiLUOperator::type() const { return "conv_bn_silu"; }

mylib::result<Tensor> ConvBnSiLUOperator::forward(const Tensor& input) {
    if (!conv_sub_ || !bn_sub_ || !silu_sub_) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "ConvBnSiLUOperator::forward: 算子未 setup");
    }

    // ── 训练态处理 ──
    // 训练态 BN 需动态 batch 统计并更新 running，且反向要梯度一致：
    // 走标准子链 conv→bn→silu（CompositeOperator::forward），子算子缓存自然就位，
    // 继承的默认 backward（逆序子链）即可正确委托。这是方案文档认可的"训练分步"边界。
    bool training = true;
    if (auto* bn = dynamic_cast<BatchNormOperator*>(bn_sub_.get())) {
        training = bn->training();
    }
    if (training) {
        return CompositeOperator::forward(input);
    }

    // ── 推理态：融合前向 ──
    auto zr = conv_sub_->forward(input);
    if (!zr.ok()) {
        return mylib::result<Tensor>::failure(zr.error(), zr.message());
    }
    return fuse_forward(zr.value());
}

// BN+SiLU 融合单 pass：对卷积输出逐像素 归一化+仿射+SiLU，无独立 BN/SiLU 中间张量
mylib::result<Tensor> ConvBnSiLUOperator::fuse_forward(const Tensor& conv_out) {
    if (conv_out.ndim() != 3 && conv_out.ndim() != 4) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "ConvBnSiLUOperator::fuse_forward: 卷积输出须为 4D [N,C,H,W] 或 3D [C,H,W]");
    }

    auto* bn = dynamic_cast<BatchNormOperator*>(bn_sub_.get());
    if (!bn) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "ConvBnSiLUOperator::fuse_forward: bn 子算子类型异常");
    }

    const bool was_3d = (conv_out.ndim() == 3);
    const Tensor z4 = was_3d ? conv_out.unsqueeze(0) : conv_out;

    const size_t N = z4.dim(0);
    const size_t C = z4.dim(1);
    const size_t H = z4.dim(2);
    const size_t W = z4.dim(3);
    const size_t spatial = H * W;

    // BN 可训练参数：parameters()[0]=gamma, [1]=beta
    if (bn->parameters().size() < 2) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "ConvBnSiLUOperator::fuse_forward: bn 参数缺失");
    }
    const float* gamma = bn->parameters()[0]->value().data();
    const float* beta = bn->parameters()[1]->value().data();
    const auto& mean = bn->running_mean();
    const auto& var = bn->running_var();
    const float eps = bn->eps();

    if (mean.size() != C || var.size() != C) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "ConvBnSiLUOperator::fuse_forward: bn 运行统计与通道数不一致");
    }

    const float* z = z4.data();
    Tensor out(z4.shape());
    float* y = out.data();

    // 每通道 inv_std 提前算好
    core::aligned_vector<float> inv_std(C);
    for (size_t c = 0; c < C; ++c) {
        inv_std[c] = 1.0f / std::sqrt(var[c] + eps);
    }

    for (size_t idx = 0; idx < z4.size(); ++idx) {
        size_t c = (idx / spatial) % C;
        float u = gamma[c] * ((z[idx] - mean[c]) * inv_std[c]) + beta[c];
        y[idx] = silu(u);
    }

    if (was_3d) {
        return mylib::result<Tensor>::success(out.squeeze(0));
    }
    return mylib::result<Tensor>::success(std::move(out));
}

// ── GPU 快路径：设备感知入口 ──
// 训练态委托子链 forward_device（各子算子复用自身 GPU 核）；推理态走单一 CBS shader。
// GPU 不可用 / 子算子无 GPU 核 / 调度失败 → 回退 CPU（forward）。

// T-P1A Prologue：递归预热带参子算子（conv 子链内的 Conv2d）。
void ConvBnSiLUOperator::warm_prologue_params(LayoutKind layout) {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->warm_prologue_params(layout);
        }
    }
}

// T-P1B Epilogue：递归 flush 子算子 pending 参数梯度（批尾统一读回）
void ConvBnSiLUOperator::flush_param_grads_to_parameters() {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->flush_param_grads_to_parameters();
        }
    }
}

// N3：递归收集 pending 指针（全网一次 multi 下载）
void ConvBnSiLUOperator::collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->collect_pending_param_grads(out);
        }
    }
}

// N3：递归完结
void ConvBnSiLUOperator::finish_pending_param_grads(bool ok) {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->finish_pending_param_grads(ok);
        }
    }
}

// T-P1B：递归丢弃子算子 pending 参数梯度（GPU 反向失败回退 CPU 前调用）
void ConvBnSiLUOperator::clear_pending_param_grads() {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->clear_pending_param_grads();
        }
    }
}

mylib::result<gpu::ComputeOutput> ConvBnSiLUOperator::forward_device(
    const gpu::ComputeInput& in) {
    // 设备一致性 + 最少传输：目标设备=RHI 且 GPU 上下文可用才走 GPU 快路径
    // （融合算子为自定义路由：训练态子链委托 / 推理态 CBS via run_gpu_forward）
    const bool want_gpu = (compute_device() == compute::compute_device::RHI)
        && compute::compute_context::instance().available();
    if (!want_gpu) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::unavailable, "ConvBnSiLU GPU 路径不可用");
    }
    // 训练态判定：与 forward 分支一致（bn 子算子的 training 态）
    bool training_mode = false;
    if (auto* bn = dynamic_cast<BatchNormOperator*>(bn_sub_.get())) {
        training_mode = bn->training();
    }
    if (training_mode) {
        // 训练态：委托子链 forward_device（conv→bn→silu 各自 GPU 核）。
        // 注意：DAG 侧是否折叠融合由 config.operator_fusion 控制——若关闭融合，
        // 本融合算子不会出现在 DAG，训练走独立 conv/bn/silu（各自完整 GPU forward+backward）。
        // 此处仅当 DAG 因其它原因保留下 fusion 节点时，训练态仍委托子链 GPU。
        auto r = training_gpu_forward(in);
        if (!r.ok()) {
            // 子链 GPU 失败 → 回退 CPU 前向
            return fallback_forward(in, "训练态");
        }
        return r;
    }
    // 推理态：run_gpu_forward（内部完成前层 GPU 共享 / CPU 自传上传）→ forward_gpu_impl(CBS)
    auto gout = gpu::GpuOperator::run_gpu_forward(in);
    if (gout.ok()) {
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::gpu_result(gout.value(), in.layout));
    }
    return fallback_forward(in, "推理态");
}

// 训练态：逐子算子 forward_device 委托（输入 GPU 共享流转，输出保持 GPU）
mylib::result<gpu::ComputeOutput> ConvBnSiLUOperator::training_gpu_forward(
    const gpu::ComputeInput& in) {
    if (!conv_sub_ || !bn_sub_ || !silu_sub_) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, "ConvBnSiLU GPU: 算子未 setup");
    }
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }

    // 设备一致性 + 最少传输：将目标设备下发给子算子（后层自管理传输）
    auto push_device = [this](OperatorBase* sub) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub)) {
            gop->set_compute_device(compute_device());
        }
    };
    push_device(conv_sub_.get());
    push_device(bn_sub_.get());
    push_device(silu_sub_.get());

    // conv：输入按后层自管理（前层 GPU→共享；前层 CPU→自上传）
    auto conv_out = conv_sub_->forward_device(in);
    if (!conv_out.ok()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            conv_out.error(), "ConvBnSiLU 训练态 conv 前向失败: " + conv_out.message());
    }
    gpu::ComputeInput in2 = gpu::ComputeInput::from_gpu(conv_out.value().gpu, conv_out.value().layout);
    auto bn_out = bn_sub_->forward_device(in2);
    if (!bn_out.ok()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            bn_out.error(), "ConvBnSiLU 训练态 bn 前向失败: " + bn_out.message());
    }
    gpu::ComputeInput in3 = gpu::ComputeInput::from_gpu(bn_out.value().gpu, bn_out.value().layout);
    auto silu_out = silu_sub_->forward_device(in3);
    if (!silu_out.ok()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            silu_out.error(), "ConvBnSiLU 训练态 silu 前向失败: " + silu_out.message());
    }
    return silu_out;
}

// 推理态 GPU 单 pass：预合成权重后对输入做 conv+SiLU，返回 GPU 缓冲（不下载）
// 作为 GpuOperator 核接口（forward_gpu_impl），由 run_gpu_forward 在推理态调用
// 存储精度随输入 dtype：fp32 ⇒ 与改前逐字一致；fp16 ⇒ packed half 存储
// （路线 A：half 存 + fp32 累加，W'/b' 仍 host fp32 合成后在上传边界转换）
mylib::result<gpu::GpuTensor> ConvBnSiLUOperator::forward_gpu_impl(
    const gpu::GpuTensor& input) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    // ── 存储精度：输入 dtype 是本核唯一权威 ──
    // dtype=fp16 ⇒ packed half 存取变体（路线 A：half 存储 + fp32 累加/计算），
    // 权重/偏置上传按 dtype 转换（host 恒 fp32）；dtype=fp32 ⇒ 与改前逐位一致。
    const gpu::GpuDType in_dtype = input.dtype();

    // 取 conv 结构参数
    auto* conv = dynamic_cast<Conv2dOperator*>(conv_sub_.get());
    auto* bn = dynamic_cast<BatchNormOperator*>(bn_sub_.get());
    if (!conv || !bn) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "ConvBnSiLU GPU: 子算子类型异常");
    }
    const size_t IC = conv->get_in_channels();
    const size_t OC = conv->get_out_channels();
    const size_t K = conv->get_kernel_size();
    const int S = static_cast<int>(conv->get_stride());
    const int P = static_cast<int>(conv->get_padding());

    // 输入形状（batch-major [B,C,H,W]，GPU→GPU 链经 share_buffer 传播）
    size_t B = 0; int IH = 0, IW = 0;
    if (input.has_shape() && input.shape().size() == 4) {
        B = input.shape()[0];
        IH = static_cast<int>(input.shape()[2]);
        IW = static_cast<int>(input.shape()[3]);
    } else {
        size_t HW = input.element_count() / (B > 0 ? B : 1) / IC;
        IW = static_cast<int>(std::sqrt(static_cast<double>(HW)));
        IH = static_cast<int>(HW) / IW;
    }
    if (B == 0 || IH <= 0 || IW <= 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "ConvBnSiLU GPU: 无法推算输入空间尺寸");
    }
    const int OH = (IH + 2 * P - static_cast<int>(K)) / S + 1;
    const int OW = (IW + 2 * P - static_cast<int>(K)) / S + 1;

    // ── 权重预合成（推理态）：W'=γ·inv_std·W, b'=γ·inv_std·(b-μ)+β ──
    const std::vector<Parameter*>& cp = conv->parameters();  // [0]=weight,[1]=bias
    const std::vector<Parameter*>& bp = bn->parameters();    // [0]=gamma,[1]=beta
    if (cp.size() < 2 || bp.size() < 2) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "ConvBnSiLU GPU: 参数缺失");
    }
    const float* W = cp[0]->value().data();
    const float* b = cp[1]->value().data();
    const float* gam = bp[0]->value().data();
    const float* bet = bp[1]->value().data();
    const auto& mean = bn->running_mean();
    const auto& var = bn->running_var();
    const float eps = bn->eps();
    const size_t w_elems = OC * IC * K * K;

    // ── 折权缓存（T6）：版本键命中 ⇒ 复用上次折叠并驻留的 W'/b'（零重算/零上传）──
    // 键口径（详见头文件）：Parameter::version（conv W/b、bn γ/β）+ running mean/var
    // 内容哈希 + eps + 结构（IC/OC/K/stride/padding）+ dtype/layout/后端 + 上下文世代。
    // 缓存只复用「上一次同一公式折叠 + 同一上传路径」的结果 ⇒ 与每次重折逐位一致。
    // T7-fusion-evidence（阻塞2）：世代入键 —— compute_context::generation() 在
    // shutdown()/成功 initialize() 时 +1。上一世代驻留 buffer 属于已销毁设备，
    // 同后端 shutdown→initialize 后即使键的其余成员全部相同也必须重折（世代不同
    // ⇒ 必 miss ⇒ 走重折+新设备上传，杜绝命中悬空/他世代驻留 buffer）。
    const bool cache_on = fold_cache_enabled();
    std::uint64_t cache_key = 0;
    bool cache_serve = false;
    if (cache_on) {
        cache_key = 1469598103934665603ULL;
        // 世代最先入键：任何世代变更 ⇒ 键必变（此前所有成员同值也不命中）
        fold_key_mix(cache_key, ctx.generation());
        fold_key_mix(cache_key, cp[0]->version());
        fold_key_mix(cache_key, cp[1]->version());
        fold_key_mix(cache_key, bp[0]->version());
        fold_key_mix(cache_key, bp[1]->version());
        std::uint32_t eps_bits = 0;
        std::memcpy(&eps_bits, &eps, sizeof(eps_bits));
        fold_key_mix(cache_key, eps_bits);
        fold_key_mix(cache_key, static_cast<std::uint64_t>(IC));
        fold_key_mix(cache_key, static_cast<std::uint64_t>(OC));
        fold_key_mix(cache_key, static_cast<std::uint64_t>(K));
        fold_key_mix(cache_key, static_cast<std::uint64_t>(S));
        fold_key_mix(cache_key, static_cast<std::uint64_t>(P));
        fold_key_mix(cache_key, static_cast<std::uint64_t>(in_dtype));
        fold_key_mix(cache_key, static_cast<std::uint64_t>(input.layout()));
        fold_key_mix(cache_key, static_cast<std::uint64_t>(ctx.backend()));
        fold_key_mix(cache_key, fold_key_hash_floats(mean.data(), mean.size()));
        fold_key_mix(cache_key, fold_key_hash_floats(var.data(), var.size()));
        cache_serve = fold_cache_valid_ && fold_cache_key_ == cache_key &&
            fold_cache_.w.has_gpu_buffer() && fold_cache_.b.has_gpu_buffer() &&
            fold_cache_.w.element_count() == w_elems &&
            fold_cache_.b.element_count() == OC &&
            fold_cache_.w.dtype() == in_dtype &&
            fold_cache_.b.dtype() == in_dtype &&
            fold_cache_.w.layout() == input.layout() &&
            fold_cache_.b.layout() == input.layout();
    }
    gpu::GpuTensor w_gpu;
    gpu::GpuTensor b_gpu;
    if (cache_serve) {
        // 命中：共享驻留缓冲（不拷 host）；键与量纲已在上面校验
        w_gpu = fold_cache_.w.share_buffer();
        b_gpu = fold_cache_.b.share_buffer();
        ++fold_cache_hits_;
    } else {
        core::aligned_vector<float> inv_std(OC);
        core::aligned_vector<float> Wp(w_elems);
        core::aligned_vector<float> bp2(OC);
        for (size_t oc = 0; oc < OC; ++oc) {
            inv_std[oc] = 1.0f / std::sqrt(var[oc] + eps);
        }
        for (size_t oc = 0; oc < OC; ++oc) {
            bp2[oc] = gam[oc] * ((b[oc] - mean[oc]) * inv_std[oc]) + bet[oc];
            const float scale = gam[oc] * inv_std[oc];
            for (size_t ic = 0; ic < IC; ++ic)
                for (size_t k = 0; k < K * K; ++k)
                    Wp[(oc * IC + ic) * K * K + k] = scale * W[(oc * IC + ic) * K * K + k];
        }

        // ── 上传 W'、b' 与输入，分配输出缓冲 ──
        // 存储精度随输入 dtype：fp16 时分配 packed half 缓冲，主数据仍为 host fp32
        // ⇒ upload_to_gpu 在上传边界做 fp32→packed 转换（同 conv2d ensure_params_on_gpu）
        auto upload_vec = [&](const core::aligned_vector<float>& v, size_t n,
                              gpu::GpuDType dtype) -> mylib::result<gpu::GpuTensor> {
            gpu::GpuTensor gt;
            if (!ctx.allocate_gpu_tensor(gt, n, input.layout(), dtype)) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error, ctx.last_error());
            }
            // aligned_vector → host_data 拷贝
            std::vector<float> tmp(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(n));
            gt.set_host(tmp, input.layout());
            {
                diagnostics::upload_site_scope site("cbs_fused_w");
                if (!ctx.upload_to_gpu(gt)) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        mylib::error_code::internal_error, ctx.last_error());
                }
            }
            return mylib::result<gpu::GpuTensor>::success(std::move(gt));
        };
        auto w_r = upload_vec(Wp, Wp.size(), in_dtype);
        if (!w_r.ok()) return w_r;
        auto bp_r = upload_vec(bp2, bp2.size(), in_dtype);
        if (!bp_r.ok()) return bp_r;
        w_gpu = std::move(w_r.value());
        b_gpu = std::move(bp_r.value());

        if (cache_on) {
            // 缓存驻留（share_buffer：不复制 host 镜像）——下一同键 forward 直接复用
            fold_cache_.w = w_gpu.share_buffer();
            fold_cache_.b = b_gpu.share_buffer();
            fold_cache_key_ = cache_key;
            fold_cache_valid_ = true;
            ++fold_cache_misses_;
        }
    }

    gpu::GpuTensor out;
    size_t out_elements = B * OC * OH * OW;
    if (!ctx.allocate_gpu_tensor(out, out_elements, input.layout(), in_dtype)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    {
        // dtype 轴选择：fp32 ⇒ name/source 与改前逐字一致（C1）；
        // fp16 ⇒ 路线 A 存储变体（name 后缀 _fp16，独立缓存键）。
        // 本核暂无 native（路线 B）源 ⇒ native 形参缺省 nullptr，恒走路线 A。
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_conv_bn_silu_forward_glsl,
            gpu::shaders::k_conv_bn_silu_forward_fp16_glsl,
            gpu::shaders::k_conv_bn_silu_forward_hlsl,
            gpu::shaders::k_conv_bn_silu_forward_fp16_hlsl,
            "conv_bn_silu_forward",
            ctx.backend() == rhi::backend_type::directx12, in_dtype);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 16;
    cfg.local_size_y = 16;
    // 注意：cfg.name 由上面的 pick 独占赋值（set_shader 池化键 = name，共名会错命中
    // fp32 管线缓存），此处不得再覆盖。
    cfg.push_constants = {
        static_cast<uint32_t>(OC), static_cast<uint32_t>(IC), static_cast<uint32_t>(K),
        static_cast<uint32_t>(OH), static_cast<uint32_t>(OW), static_cast<uint32_t>(IH),
        static_cast<uint32_t>(IW), static_cast<uint32_t>(S), static_cast<uint32_t>(P),
        0, 0, 0, static_cast<uint32_t>(B)
    };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},  // W'
        {1, rhi::descriptor_type::storage_buffer, 1, 0},  // X
        {2, rhi::descriptor_type::storage_buffer, 1, 0},  // b'
        {3, rhi::descriptor_type::storage_buffer, 1, 0}   // Y
    };
    if (!disp->set_shader(cfg)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "设置 CBS 着色器失败");
    }
    if (!disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "创建 CBS 描述符集失败");
    }
    disp->bind_buffer(0, &w_gpu.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &const_cast<std::shared_ptr<rhi::buffer>&>(input.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &b_gpu.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(3, &out.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(
        static_cast<uint32_t>(OW),
        static_cast<uint32_t>(OH),
        static_cast<uint32_t>(B * OC));
    if (!dr.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "CBS GPU 调度失败: " + dr.error_message);
    }
    out.set_shape({B, OC, static_cast<size_t>(OH), static_cast<size_t>(OW)});
    return mylib::result<gpu::GpuTensor>::success(std::move(out));
}

// GPU 路径失败时的 CPU 回退：调用 CPU forward 并标记 CPU 结果
mylib::result<gpu::ComputeOutput> ConvBnSiLUOperator::fallback_forward(
    const gpu::ComputeInput& in, const std::string& tag) {
    if (!in.has_cpu()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error,
            "ConvBnSiLU GPU 回退缺少 CPU 输入（" + tag + "）");
    }
    auto r = forward(in.cpu);
    if (!r.ok()) {
        return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
    }
    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::cpu_result(r.value(), in.layout));
}

// ── T-P3-1：训练态 GPU 常驻反向（逆序子链委托）──
// 与 training_gpu_forward 对称：silu → bn → conv 逐级 backward_gpu_tensor。
// 各子算子的参数梯度只写 GPU pending（T-P1B），本层 Epilogue 递归 flush 读回。
mylib::result<gpu::GpuTensor> ConvBnSiLUOperator::backward_gpu_tensor(
    const gpu::GpuTensor& grad_output) {
    if (!conv_sub_ || !bn_sub_ || !silu_sub_) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "ConvBnSiLU GPU 反向: 算子未 setup");
    }
    // 推理态融合单 pass 不产生子链反向缓存 —— 响亮失败（调用方回退 CPU / 跳过）
    bool training_mode = true;
    if (auto* bn = dynamic_cast<BatchNormOperator*>(bn_sub_.get())) {
        training_mode = bn->training();
    }
    if (!training_mode) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "ConvBnSiLU GPU 反向: 推理态融合路径无训练反向（需训练态子链前向）");
    }
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    if (!grad_output.has_gpu_buffer() || grad_output.element_count() == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "ConvBnSiLU GPU 反向: grad_output 无有效 GPU 缓冲");
    }

    // 设备一致性：与 forward 同向下发（反向入口不过 gpu_enabled() 门，漏下发会
    // 出现「前向干净回退、反向却照跑」——见 gpu_operator.h 契约注释）
    auto push_device = [this](OperatorBase* sub) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub)) {
            gop->set_compute_device(compute_device());
        }
    };
    push_device(conv_sub_.get());
    push_device(bn_sub_.get());
    push_device(silu_sub_.get());

    // 逆序委托：silu → bn → conv；任一环失败即整体失败（清 pending 由调用方做）
    auto run_level = [](OperatorBase* sub, const gpu::GpuTensor& g,
                        const char* stage) -> mylib::result<gpu::GpuTensor> {
        auto* gop = dynamic_cast<gpu::GpuOperator*>(sub);
        if (!gop) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::unavailable,
                std::string("ConvBnSiLU GPU 反向: ") + stage + " 不支持 GPU");
        }
        auto r = gop->backward_gpu_tensor(g);
        if (!r.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(
                r.error(), std::string("ConvBnSiLU GPU 反向: ") + stage + " 失败: "
                               + r.message());
        }
        if (!r.value().has_gpu_buffer()) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::invalid_argument,
                std::string("ConvBnSiLU GPU 反向: ") + stage + " 返回非 GPU 张量（子算子内部降级）");
        }
        return r;
    };

    auto g = run_level(silu_sub_.get(), grad_output, "silu");
    if (!g.ok()) return g;
    g = run_level(bn_sub_.get(), g.value(), "bn");
    if (!g.ok()) return g;
    g = run_level(conv_sub_.get(), g.value(), "conv");
    return g;
}

// 回退 CPU backward 前递归同步子算子 CPU 反向缓存（conv 重建 input/col，bn 取回统计，silu 重建 sigmoid）
bool ConvBnSiLUOperator::sync_cpu_backward_cache_from_gpu() {
    if (!conv_sub_ || !bn_sub_ || !silu_sub_) return false;
    for (auto& sub : subs_) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            if (!gop->sync_cpu_backward_cache_from_gpu()) return false;
        }
    }
    return true;
}

} // namespace AI::neural_network::operators