// batch_norm_operator.cpp - 批归一化算子实现
// 实现 BatchNormOperator 的前向/反向与注册
//
// 实现要点：
// - 输入按通道维（dim 1，C）归一化，形状 [N, C, ...]（含空间维）
// - 训练态：计算每通道 batch 均值/方差 -> 归一化 -> 仿射；更新 running 统计
// - 推理态：用 running_mean/running_var 归一化
// - 反向：dbeta = sum g；dgamma = sum g*xhat；
//         dx = gamma*inv_std*(g - sum(g) - xhat*sum(g*xhat))
//         （纪律：梯度不除以 batch 数，与 GPU 经验一致，纯累积）
// - init_params：gamma=1, beta=0，running_mean=0, running_var=1
// - eps 可经配置 "eps" 键覆盖，缺省 1e-5（保持现值，位级保旧）；
//   转置恒等 BN 场景（γ=1,β=0,mean=0,var=1）设 eps=0 达位级精确

#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/core/cpu_dispatch.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/gpu/shaders/batch_norm_shader.h"
// P3：fp16/fp32 变体三轴选择（name 独立纪律收口，R6）
#include "AI/neural_network/gpu/shaders/fp16_select.h"
// 静默回退可见化（spec S7 / 计划 Task 7 Step 1）：回退台账
#include "AI/neural_network/compute/gpu_path_telemetry.h"

#include <cmath>
#include <any>
#include <random>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <string>

// T8-6：归一化 + 仿射循环已移入 core/cpu_dispatch.cpp 的可路由内核
// bn_normalize_affine（AVX-512F 16 宽 -> AVX2 8 宽 -> 标量，运行时按 CPU 能力选择）。
// 本文件不再包含裸 SIMD 指令；三条实现同算式同阶（mul/sub 分离、无 FMA），
// 与 T6/T8-4 的标量算式逐元素位级一致。T6 的通道 -> 样本 -> 空间连续遍历与
// FMA 收缩隔离（float_control precise）随内核一起迁移到 core/cpu_dispatch.cpp。

namespace AI::neural_network::operators {

namespace {

// 从配置读取整数结构参数（支持 int / double），缺失返回默认值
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

// 从配置读取浮点参数（支持 float / double / int），缺失返回默认值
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

// ── T6 位级哈希探针（诊断用，默认关闭）──
// 只有 MYLIB_BN_HASH 设置为非空且非 "0" 时才启用；未设时 bn_hash_enabled() 首调用即
// 静态 false，前向既不读 env 也不再遍历输出缓冲（零输出、零额外开销）。
// 用途：改前/改后同一参数跑同一图，逐行比对 [bn-hash] 序列，证明归一化循环重写位级不变。
bool bn_hash_enabled() {
    static const bool enabled = [] {
        const char* v = std::getenv("MYLIB_BN_HASH");
        if (v == nullptr || v[0] == '\0') return false;
        // "0" 视为关闭，便于显式关掉
        return !(v[0] == '0' && v[1] == '\0');
    }();
    return enabled;
}

// 64 位 FNV-1a（按字节），对 out 缓冲区做与内容一一对应的稳定哈希
uint64_t fnv1a64_bytes(const void* data, size_t nbytes) {
    const unsigned char* p = static_cast<const unsigned char*>(data);
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < nbytes; ++i) {
        h ^= static_cast<uint64_t>(p[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

} // namespace

BatchNormOperator::BatchNormOperator() = default;

BatchNormOperator::BatchNormOperator(size_t num_features) {
    allocate_params(num_features);
}

void BatchNormOperator::allocate_params(size_t num_features) {
    num_features_ = num_features;
    // 分配 gamma/beta 参数，初始化为单位仿射（gamma=1, beta=0）
    gamma_ = Parameter(Tensor({num_features}));
    beta_ = Parameter(Tensor({num_features}));
    auto& gv = gamma_.value().values();
    std::fill(gv.begin(), gv.end(), 1.0f);
    auto& bv = beta_.value().values();
    std::fill(bv.begin(), bv.end(), 0.0f);

    // running 统计初始为 identity：mean=0, var=1
    running_mean_.assign(num_features, 0.0f);
    running_var_.assign(num_features, 1.0f);

    // 组装参数指针列表
    parameters_.clear();
    parameters_.push_back(&gamma_);
    parameters_.push_back(&beta_);
}

mylib::result<void> BatchNormOperator::setup(const OperatorConfig& config) {
    // 支持多种结构参数 key
    size_t nf = get_uint_param(config, "num_features", 0);
    if (nf == 0) nf = get_uint_param(config, "channels", 0);
    if (nf == 0) nf = get_uint_param(config, "out_channels", 0);
    if (nf == 0) nf = get_uint_param(config, "features", 0);
    if (nf == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "BatchNormOperator::setup: 缺少有效的特征数");
    }
    // 数值稳定项 eps 可经 "eps" 键覆盖（float/double/int 兼容读取），缺省 1e-5 位级保旧
    // 转置恒等 BN 场景（γ=1,β=0,mean=0,var=1）设 eps=0 使 x/sqrt(1+0)=x 位级精确
    const float eps = get_float_param(config, "eps", 1e-5f);
    if (eps < 0.0f) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "BatchNormOperator::setup: eps 必须为非负数");
    }
    allocate_params(nf);
    eps_ = eps;
    return mylib::result<void>::success();
}

mylib::result<Tensor> BatchNormOperator::forward(const Tensor& input) {
    // 结构未配置时失败
    if (num_features_ == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "BatchNormOperator::forward: 算子未配置特征数");
    }

    // P1-3：运行期布局断言
    auto layout_check = check_layout(input);
    if (!layout_check.ok()) {
        return mylib::result<Tensor>::failure(layout_check.error(), layout_check.message());
    }

    // 输入至少 2D（[N, C]）
    if (input.ndim() < 2) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "BatchNormOperator::forward: 输入须至少 2D [N,C,...]");
    }

    // ── 统一为 4D [N,C,H,W] 处理 ──
    // 3D [C,H,W] → 视作 N=1，包装为 [1,C,H,W]；2D [N,C] → 空间维按 1 处理
    //（否则 dim(2)/dim(3)=0 ⇒ spatial=0 ⇒ (idx/spatial) 整数除零；[N,C] 属公有规格
    // 且 sync_cpu_backward_cache 重建路径对 2D 同为 spatial=1，两处口径一致）
    const bool was_3d = (input.ndim() == 3);
    Tensor x_4d = was_3d ? input.unsqueeze(0) : input;

    const size_t N = x_4d.dim(0);
    const size_t C = x_4d.dim(1);
    const size_t H = x_4d.dim(2);
    const size_t W = x_4d.dim(3);

    if (C != num_features_) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "BatchNormOperator::forward: 通道数不匹配 (C=" + std::to_string(C)
            + ", num_features=" + std::to_string(num_features_)
            + ", ndim=" + std::to_string(input.ndim()) + ")");
    }

    const size_t spatial = (x_4d.ndim() == 2) ? size_t{1} : H * W;   // 每通道空间元素数
    const size_t per_chan = N * spatial;     // 每通道统计元素总数

    const float* x = x_4d.data();
    cached_xhat_ = Tensor(x_4d.shape());    // 保存归一化结果，供反向使用
    cached_inv_std_.resize(C);

    const float* gamma = gamma_.value().data();
    const float* beta = beta_.value().data();
    float* xhat = cached_xhat_.data();

    // 确定使用的归一化统计（均值/方差）
    core::aligned_vector<float> batch_mean(C, 0.0f), batch_var(C, 0.0f);
    const core::aligned_vector<float>* use_mean = nullptr;
    const core::aligned_vector<float>* use_var = nullptr;

    if (training_) {
        // ── T8-4：统计量循环改为「通道 → 样本 → 空间」连续遍历 ──
        // 改前每元素做一次 (idx / spatial) % C 的整数除/取模（两次 O(E) 整块扫描，
        // 实测 c2f 内 BN 前向约 70 ms/图）。改后按通道独立累加，无除/取模、无过滤，
        // 且同一通道内部元素到达顺序仍是全局 idx 递增（n 外层、s 内层）⇒ 逐通道
        // 浮点求和顺序与改前逐字相同，batch_mean/batch_var 位级不变。
        for (size_t c = 0; c < C; ++c) {
            float acc = 0.0f;
            for (size_t n = 0; n < N; ++n) {
                const float* xp = x + (n * C + c) * spatial;
                for (size_t s = 0; s < spatial; ++s) acc += xp[s];
            }
            batch_mean[c] = acc / static_cast<float>(per_chan);
        }
        for (size_t c = 0; c < C; ++c) {
            const float mc = batch_mean[c];
            float acc = 0.0f;
            for (size_t n = 0; n < N; ++n) {
                const float* xp = x + (n * C + c) * spatial;
                for (size_t s = 0; s < spatial; ++s) {
                    const float d = xp[s] - mc;
                    acc += d * d;
                }
            }
            batch_var[c] = acc / static_cast<float>(per_chan);
        }
        use_mean = &batch_mean;
        use_var = &batch_var;
    } else {
        use_mean = &running_mean_;
        use_var = &running_var_;
    }

    // 归一化 + 仿射变换：out = gamma * ((x - mean)/sqrt(var+eps)) + beta
    Tensor out(x_4d.shape());
    float* y = out.data();
    // T8-6：归一化 + 仿射循环由 core/cpu_dispatch 的运行时自动分派内核完成
    //（AVX-512F 16 宽 -> AVX2 8 宽 -> 标量；每条路径逐元素位级一致）。
    core::bn_normalize_affine(x, xhat, y, N, C, spatial,
                              use_mean->data(), use_var->data(),
                              gamma, beta, eps_, cached_inv_std_.data());

    // T6 位级探针：MYLIB_BN_HASH 开启时打印输出缓冲哈希（默认零开销）
    // 显示口径注意：H/W 取自 4D 视图的 dim(2)/dim(3)；2D 输入（[N,C]，空间维按 1 处理）
    // 时这两个维不存在、返回 0 ⇒ 该行会打印成 in=[N,C,0,0]，是显示口径而不是形状错误。
    if (bn_hash_enabled()) {
        const uint64_t h = fnv1a64_bytes(y, x_4d.size() * sizeof(float));
        std::printf("[bn-hash] in=[%llu,%llu,%llu,%llu] h=%016llx\n",
                    static_cast<unsigned long long>(N),
                    static_cast<unsigned long long>(C),
                    static_cast<unsigned long long>(H),
                    static_cast<unsigned long long>(W),
                    static_cast<unsigned long long>(h));
    }

    // 训练态更新 running 统计（滑动平均）
    if (training_) {
        for (size_t c = 0; c < C; ++c) {
            running_mean_[c] = (1.0f - momentum_) * running_mean_[c] + momentum_ * batch_mean[c];
            running_var_[c] = (1.0f - momentum_) * running_var_[c] + momentum_ * batch_var[c];
        }
        ++running_update_count_;   // 取证：一次训练态前向恰一次 running 更新
    }

    // 如果输入是 3D，输出也 squeeze 回 3D
    if (was_3d) {
        return mylib::result<Tensor>::success(out.squeeze(0));
    }
    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<Tensor> BatchNormOperator::backward(const Tensor& grad_output) {
    // GPU 前向训练态不再预填充 CPU 反向缓存（避免批内强制同步）。
    // 真正进入 CPU backward 时才从 GPU 驻留统计缓冲惰性下载一次。
    if (cached_xhat_.size() == 0) {
        ensure_cpu_backward_cache_from_gpu_stats();
    }
    if (grad_output.shape() != cached_xhat_.shape()) {
        // 3D backward 兼容：将 3D 梯度 unsqueeze 为 4D 匹配 cached_xhat_
        if (grad_output.ndim() == 3 && cached_xhat_.ndim() == 4) {
            // 通过下面的 unsqueeze 逻辑处理
        } else {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "BatchNormOperator::backward: 梯度形状不匹配");
        }
    }

    // ── 统一为 4D 处理 ──
    const bool was_3d = (grad_output.ndim() == 3);
    Tensor g_4d = was_3d ? grad_output.unsqueeze(0) : grad_output;

    const size_t C = num_features_;
    const size_t N = g_4d.dim(0);
    const size_t H = g_4d.dim(2);
    const size_t W = g_4d.dim(3);
    // 2D [N,C]：空间维按 1（与 forward 的 2D 防护同口径，防 (idx/spatial) 整数除零）
    const size_t spatial = (g_4d.ndim() == 2) ? size_t{1} : H * W;

    const float* g = g_4d.data();
    const float* xhat = cached_xhat_.data();
    const float* gamma = gamma_.value().data();

    const size_t per_chan = N * spatial;
    const float inv_per_chan = 1.0f / static_cast<float>(per_chan);

    core::aligned_vector<float> dgamma(C, 0.0f);
    core::aligned_vector<float> dbeta(C, 0.0f);
    Tensor dx(g_4d.shape());

    // ── T7 C1：反向改为单趟遍历（O(C·E) → O(E)）──
    // 改前的两段形态不同，只有 dx 段是病根：
    //   · 统计段（dgamma/dbeta 累加）改前**已是单趟 O(E)**：idx 从 0 到 E-1 一次走完，
    //     只是每元素多做两次整数除/取模 (idx / spatial) % C 来定通道，没有 C 倍访存；
    //   · dx 段是「外层按通道 × 内层把整张量从头扫一遍再用 (idx / spatial) % C 过滤」，
    //     即 C 遍访存 + C 倍整数除余 ⇒ 成本由 C·E 而非 E 决定（真网实测 BN 反向约 251 s，
    //     占 epoch 约 59%；5 个 C·E 相同而 E 差 4 倍的节点实测耗时相同，反证此点）。
    // 改后：外层按 样本 → 通道 → 空间 连续走位（base = (n * C + c) * spatial），每元素
    //       只碰一次，无过滤、无整数除/取模；数学与逐元素算式一字未改。
    // 位级不变量（只有 dbeta/dgamma 带累加）：改前固定通道 c 的元素按全局 idx 递增顺序
    //       到达；改后同一通道仍按全局 idx 递增顺序到达（样本外层、通道次层、空间内层的
    //       idx 分段连续推进），且每元素仍直接累加到该通道的累加链上（局部量承接上一段
    //       的值，fp32 在 x64 上无扩展精度，等价于逐步写回累加器），故每个通道内部的
    //       浮点求和顺序逐次相同 ⇒ dbeta/dgamma 逐位不变。dx 每元素只写一次、无归约，
    //       遍历序不影响结果；元素算式 gc * inv_std * (g - sum_g - xhat * sum_gx) 保持原序。
    // 边界假设：张量为连续布局，故 g_4d.size() == N * C * spatial（2D 时 spatial 取 1，
    //       3D 已 unsqueeze 成 4D）；因此「每样本 C 段 × 每段 spatial 个元素」恰好整轮
    //       覆盖 N 个样本，末尾不存在不整除的余段。
    {
        const float* gp = g;
        const float* hp = xhat;
        for (size_t n = 0; n < N; ++n) {
            for (size_t c = 0; c < C; ++c) {
                const size_t base = (n * C + c) * spatial;
                float sg = dbeta[c];
                float sgx = dgamma[c];
                for (size_t s = 0; s < spatial; ++s) {
                    const size_t idx = base + s;
                    sg += gp[idx];
                    sgx += gp[idx] * hp[idx];
                }
                dbeta[c] = sg;
                dgamma[c] = sgx;
            }
        }
    }

    // 逐元素反向：通道外层、样本 → 空间内层连续块，同样去掉每元素的整数除/取模。
    // 每个下标恰写一次、写法与求和口径不变，故与改前逐位相同。
    {
        float* dxp = dx.data();
        for (size_t c = 0; c < C; ++c) {
            const float inv_std = cached_inv_std_[c];
            const float gc = gamma[c];
            const float sum_g = dbeta[c] * inv_per_chan;   // (1/N·spatial) * Σg
            const float sum_gx = dgamma[c] * inv_per_chan;  // (1/N·spatial) * Σ(g·x̂)
            for (size_t n = 0; n < N; ++n) {
                const size_t base = (n * C + c) * spatial;
                const float* gp = g + base;
                const float* hp = xhat + base;
                float* dp = dxp + base;
                for (size_t s = 0; s < spatial; ++s) {
                    dp[s] = gc * inv_std *
                        (gp[s] - sum_g - hp[s] * sum_gx);
                }
            }
        }
    }

    // 累积到参数梯度（纯累积，不除以 batch 数）
    gamma_.add_grad_inplace(dgamma);
    beta_.add_grad_inplace(dbeta);

    if (was_3d) {
        return mylib::result<Tensor>::success(dx.squeeze(0));
    }
    return mylib::result<Tensor>::success(std::move(dx));
}

const std::vector<Parameter*>& BatchNormOperator::parameters() {
    return parameters_;
}

std::string BatchNormOperator::type() const { return "batch_norm"; }

mylib::result<void> BatchNormOperator::init_params(std::mt19937& /*rng*/) {
    if (num_features_ == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "BatchNormOperator::init_params: 算子未配置");
    }
    // gamma=1, beta=0
    auto& gv = gamma_.value().values();
    std::fill(gv.begin(), gv.end(), 1.0f);
    auto& bv = beta_.value().values();
    std::fill(bv.begin(), bv.end(), 0.0f);
    return mylib::result<void>::success();
}

mylib::result<std::string> BatchNormOperator::serialize() const {
    return mylib::result<std::string>::success("{}");
}

mylib::result<void> BatchNormOperator::deserialize(const std::string& /*data*/) {
    return mylib::result<void>::success();
}

// ── GPU 快路径 ──

bool BatchNormOperator::gpu_kernel_supported() const {
    return true;
}

// GPU 核：BatchNorm forward
// 训练态：batch_stats_forward → bn_output
// 推理态：直接用 running stats 做 bn_output
mylib::result<gpu::GpuTensor> BatchNormOperator::forward_gpu_impl(
    const gpu::GpuTensor& input) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }

    // ── P3：原 P2「fp16 ⇒ unavailable」守卫已由真 fp16 变体取代（方案 §5/§10 P3）——
    // 变体按 input.dtype() 单轴选择（pick_shader：fp32 现状版 / fp16 packed 版），
    // 两轴组合全覆盖 ⇒ 前向无需回退守卫；统计/参数小缓冲恒 plain fp32（§5.2），
    // 与激活系 dtype 正交。分支隔离：OFF 轨输入恒 fp32 ⇒ 选中 fp32 版、分配字节与
    // 改前逐位一致（C1 铁律）。──

    // 假设输入为 4D [B,C,H,W]
    if (input.element_count() == 0 || num_features_ == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "输入或参数为空");
    }

    size_t C = num_features_;
    size_t EC = input.element_count();
    // 从 GpuTensor 形状信息推算 B, C, H, W
    size_t B = 1, HxW = 1;
    if (input.has_shape() && input.shape().size() == 4) {
        B = input.shape()[0];
        HxW = input.shape()[2] * input.shape()[3];
    } else {
        // 无形状信息时的保守回退
        HxW = EC / C;
    }

    // T-P2：gamma/beta 走版本缓存（version/尺寸未变零重传；此前每步前向无条件
    // upload_vec(gamma/beta) 是 batch_io_up 的主要热点之一）
    auto params_r = ensure_params_on_gpu(input.layout());
    if (!params_r.ok()) {
        return mylib::result<gpu::GpuTensor>::failure(params_r.error(), params_r.message());
    }
    gpu::GpuTensor& gpu_gamma = gpu_gamma_cache_;
    gpu::GpuTensor& gpu_beta = gpu_beta_cache_;

    auto* disp = ctx.dispatcher();

    if (training_) {
        // 训练态：2-pass
        // Pass 1: batch_stats_forward → mean, var, std_dev, normalized
        // 统计/归一化结果驻留 GPU 成员缓冲，前向不做任何下载（最小传输）：
        //   GPU backward 直接绑定复用（零重传）；CPU backward 回退时才惰性下载一次。
        // P3 分配口径（§5.2 存储分工）：mean/var/std 统计小缓冲恒显式 fp32；
        // x̂（normalized）与输出为激活系，随输入 dtype（OFF=fp32 与改前逐位一致）
        if (!ctx.allocate_gpu_tensor(gpu_stats_mean_, C, input.layout(),
                                     gpu::GpuDType::fp32) ||
            !ctx.allocate_gpu_tensor(gpu_stats_var_, C, input.layout(),
                                     gpu::GpuDType::fp32) ||
            !ctx.allocate_gpu_tensor(gpu_xhat_, EC, input.layout(), input.dtype())) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "BN 中间缓冲分配失败");
        }
        gpu::GpuTensor& gpu_mean = gpu_stats_mean_;
        gpu::GpuTensor& gpu_var = gpu_stats_var_;
        gpu::GpuTensor& gpu_normalized = gpu_xhat_;
        // std_dev 仅 shader 中间产物（binding 3），无需驻留；恒 plain fp32（§5.2）
        gpu::GpuTensor gpu_std_dev;
        if (!ctx.allocate_gpu_tensor(gpu_std_dev, C, input.layout(),
                                     gpu::GpuDType::fp32)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "BN 中间缓冲分配失败");
        }

        // epsilon bits
        uint32_t eps_bits;
        std::memcpy(&eps_bits, &eps_, sizeof(float));

        // T5：fp32 走空间并行统计（多段部分和 + 归约 + 元素并行归一化）；fp16 与
        // MYLIB_V3_BN_FAST=0 时保持旧单通道线程路径（开关用于同窗 A/B 与逐位对照）。
        const char* fast_env = std::getenv("MYLIB_V3_BN_FAST");
        // T >= 4096 才值得走 3 次 dispatch 的空间并行路径；小空间层旧单通道路径更快
        // （旧版每通道 1 线程，T 小则无瓶颈，而多出的 dispatch 反而贵）。
        const bool d12 = (ctx.backend() == rhi::backend_type::directx12);
        // T14：DX12 下 fp16 也走空间并行（packed half 读写变体；统计/归约/eps 恒 fp32）。
        // 仅路线 B（非 LEGACY 且 native 可用）生效：路线 A 保留 T13 旧单通道路径与
        // 其两遍方差口径（路线 A 行为/轨迹不变）。
        const bool bn_fp16_fast = (input.dtype() == gpu::GpuDType::fp16) && d12 &&
                                  gpu::shaders::fp16_native_route(true);
        const bool bn_fast = ((input.dtype() == gpu::GpuDType::fp32) || bn_fp16_fast) &&
                             (EC / C) >= 4096 &&
                             !(fast_env != nullptr && std::string(fast_env) == "0");
        if (bn_fast) {
            static constexpr std::size_t kLocal = 256;
            const std::size_t T = EC / C;   // 每通道元素数 = B*H*W
            std::size_t G = (T + 2047) / 2048;   // 每段约 2048 元素
            if (G < 1) G = 1;
            if (G > 64) G = 64;
            gpu::GpuTensor part;
            if (!ctx.allocate_gpu_tensor(part, 2 * C * G, input.layout(),
                                         gpu::GpuDType::fp32)) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error, "BN 部分和缓冲分配失败");
            }
            // A：部分和（每通道 G 段，每段 256 线程组）
            {
                rhi::compute_shader_config cfg;
                cfg.shader_source = bn_fp16_fast
                                        ? gpu::shaders::k_bn_stats_partial_fp16_hlsl
                                        : (d12 ? gpu::shaders::k_bn_stats_partial_hlsl
                                               : gpu::shaders::k_bn_stats_partial_glsl);
                cfg.name = bn_fp16_fast ? "bn_stats_partial_fp16_hlsl"
                                        : (d12 ? "bn_stats_partial_hlsl" : "bn_stats_partial_gl");
                cfg.entry_point = "main";
                cfg.local_size_x = static_cast<uint32_t>(kLocal);
                cfg.push_constants = {static_cast<uint32_t>(C), static_cast<uint32_t>(EC),
                                      static_cast<uint32_t>(HxW), static_cast<uint32_t>(G)};
                std::vector<rhi::descriptor_binding> bd = {
                    {0, rhi::descriptor_type::storage_buffer, 1, 0},
                    {1, rhi::descriptor_type::storage_buffer, 1, 0}};
                if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bd)) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        mylib::error_code::internal_error, "BN 统计部分和着色器设置失败");
                }
                disp->bind_buffer(0,
                    &const_cast<std::shared_ptr<rhi::buffer>&>(input.buffer()),
                    rhi::descriptor_type::storage_buffer);
                disp->bind_buffer(1, &part.buffer(), rhi::descriptor_type::storage_buffer);
                auto dr = disp->dispatch_global(
                    static_cast<uint32_t>(C * G * kLocal), 1, 1);
                if (!dr.success) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        mylib::error_code::internal_error,
                        "BN 统计部分和调度失败: " + dr.error_message);
                }
            }
            // B：按段序归约 → mean/var/inv_std
            {
                rhi::compute_shader_config cfg;
                cfg.shader_source = d12 ? gpu::shaders::k_bn_stats_finalize_hlsl
                                        : gpu::shaders::k_bn_stats_finalize_glsl;
                cfg.name = d12 ? "bn_stats_finalize_hlsl" : "bn_stats_finalize_gl";
                cfg.entry_point = "main";
                cfg.local_size_x = static_cast<uint32_t>(kLocal);
                cfg.push_constants = {static_cast<uint32_t>(C), static_cast<uint32_t>(G),
                                      static_cast<uint32_t>(T), eps_bits};
                std::vector<rhi::descriptor_binding> bd = {
                    {0, rhi::descriptor_type::storage_buffer, 1, 0},
                    {1, rhi::descriptor_type::storage_buffer, 1, 0},
                    {2, rhi::descriptor_type::storage_buffer, 1, 0},
                    {3, rhi::descriptor_type::storage_buffer, 1, 0}};
                if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bd)) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        mylib::error_code::internal_error, "BN 统计归约着色器设置失败");
                }
                disp->bind_buffer(0, &part.buffer(), rhi::descriptor_type::storage_buffer);
                disp->bind_buffer(1, &gpu_mean.buffer(), rhi::descriptor_type::storage_buffer);
                disp->bind_buffer(2, &gpu_var.buffer(), rhi::descriptor_type::storage_buffer);
                disp->bind_buffer(3, &gpu_std_dev.buffer(), rhi::descriptor_type::storage_buffer);
                auto dr = disp->dispatch_global(static_cast<uint32_t>(C), 1, 1);
                if (!dr.success) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        mylib::error_code::internal_error,
                        "BN 统计归约调度失败: " + dr.error_message);
                }
            }
            // C：元素并行归一化（写入驻留 xhat 缓冲）
            {
                rhi::compute_shader_config cfg;
                cfg.shader_source = bn_fp16_fast
                                        ? gpu::shaders::k_bn_normalize_fp16_hlsl
                                        : (d12 ? gpu::shaders::k_bn_normalize_hlsl
                                               : gpu::shaders::k_bn_normalize_glsl);
                cfg.name = bn_fp16_fast ? "bn_normalize_fp16_hlsl"
                                        : (d12 ? "bn_normalize_hlsl" : "bn_normalize_gl");
                cfg.entry_point = "main";
                cfg.local_size_x = static_cast<uint32_t>(kLocal);
                cfg.push_constants = {static_cast<uint32_t>(C), static_cast<uint32_t>(EC),
                                      static_cast<uint32_t>(HxW)};
                std::vector<rhi::descriptor_binding> bd = {
                    {0, rhi::descriptor_type::storage_buffer, 1, 0},
                    {1, rhi::descriptor_type::storage_buffer, 1, 0},
                    {2, rhi::descriptor_type::storage_buffer, 1, 0},
                    {3, rhi::descriptor_type::storage_buffer, 1, 0}};
                if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bd)) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        mylib::error_code::internal_error, "BN 归一化着色器设置失败");
                }
                disp->bind_buffer(0,
                    &const_cast<std::shared_ptr<rhi::buffer>&>(input.buffer()),
                    rhi::descriptor_type::storage_buffer);
                disp->bind_buffer(1, &gpu_mean.buffer(), rhi::descriptor_type::storage_buffer);
                disp->bind_buffer(2, &gpu_std_dev.buffer(), rhi::descriptor_type::storage_buffer);
                disp->bind_buffer(3, &gpu_normalized.buffer(),
                                  rhi::descriptor_type::storage_buffer);
                auto dr = disp->dispatch_global(static_cast<uint32_t>(EC), 1, 1);
                if (!dr.success) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        mylib::error_code::internal_error,
                        "BN 归一化调度失败: " + dr.error_message);
                }
            }
        } else {
        rhi::compute_shader_config cfg1;
        {
            // P3：三轴选择（backend × 存储精度）；fp16 name 自动带 `_fp16` 后缀（R6）
            const auto pick = gpu::shaders::pick_shader(
                gpu::shaders::k_bn_stats_forward_glsl,
                gpu::shaders::k_bn_stats_forward_fp16_glsl,
                gpu::shaders::k_bn_stats_forward_hlsl,
                gpu::shaders::k_bn_stats_forward_fp16_hlsl,
                "bn_stats_forward",
                ctx.backend() == rhi::backend_type::directx12, input.dtype());
            cfg1.shader_source = pick.source;
            cfg1.name = pick.name;
        }
        cfg1.entry_point = "main";
        cfg1.local_size_x = 256;
        cfg1.push_constants = {
            static_cast<uint32_t>(C),
            static_cast<uint32_t>(EC),
            static_cast<uint32_t>(HxW),
            static_cast<uint32_t>(B),
            eps_bits
        };

        std::vector<rhi::descriptor_binding> bindings1 = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0},
            {2, rhi::descriptor_type::storage_buffer, 1, 0},
            {3, rhi::descriptor_type::storage_buffer, 1, 0},
            {4, rhi::descriptor_type::storage_buffer, 1, 0}
        };
        if (!disp->set_shader(cfg1)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "设置 BN stats 着色器失败");
        }
        if (!disp->create_and_bind_descriptor_set(bindings1)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "创建 BN stats 描述符集失败");
        }
        disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(input.buffer()),
                          rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(1, &gpu_mean.buffer(), rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(2, &gpu_var.buffer(), rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(3, &gpu_std_dev.buffer(), rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(4, &gpu_normalized.buffer(), rhi::descriptor_type::storage_buffer);

        auto dr1 = disp->dispatch_global(static_cast<uint32_t>(C), 1, 1);
        if (!dr1.success) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "BN stats GPU 调度失败: " + dr1.error_message);
        }
        }

        // Pass 2: bn_output = gamma * normalized + beta
        // P3：输出为激活系，随输入 dtype（gamma/beta 缓冲恒 plain fp32，§5.2）
        gpu::GpuTensor out;
        if (!ctx.allocate_gpu_tensor(out, EC, input.layout(), input.dtype())) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }

        rhi::compute_shader_config cfg2;
        {
            const auto pick = gpu::shaders::pick_shader(
                gpu::shaders::k_bn_output_glsl,
                gpu::shaders::k_bn_output_fp16_glsl,
                gpu::shaders::k_bn_output_hlsl,
                gpu::shaders::k_bn_output_fp16_hlsl,
                "bn_output",
                ctx.backend() == rhi::backend_type::directx12, input.dtype());
            cfg2.shader_source = pick.source;
            cfg2.name = pick.name;
        }
        cfg2.entry_point = "main";
        cfg2.local_size_x = 256;
        cfg2.push_constants = {
            static_cast<uint32_t>(C),
            static_cast<uint32_t>(EC),
            static_cast<uint32_t>(HxW)
        };

        std::vector<rhi::descriptor_binding> bindings2 = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0},
            {2, rhi::descriptor_type::storage_buffer, 1, 0},
            {3, rhi::descriptor_type::storage_buffer, 1, 0}
        };
        if (!disp->set_shader(cfg2)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "设置 BN output 着色器失败");
        }
        if (!disp->create_and_bind_descriptor_set(bindings2)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "创建 BN output 描述符集失败");
        }
        disp->bind_buffer(0, &gpu_normalized.buffer(), rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(1, &gpu_gamma.buffer(), rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(2, &gpu_beta.buffer(), rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(3, &out.buffer(), rhi::descriptor_type::storage_buffer);

        auto dr2 = disp->dispatch_global(static_cast<uint32_t>(EC), 1, 1);
        if (!dr2.success) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "BN output GPU 调度失败: " + dr2.error_message);
        }

        // 驻留标记：mean/var/x̂ 保留在 GPU 成员缓冲，供 backward 直接绑定复用（零重传）。
        // CPU 反向缓存（cached_xhat_/cached_batch_*/cached_inv_std_）不在前向填充，
        // 由 backward 回退 CPU 时经 ensure_cpu_backward_cache_from_gpu_stats() 惰性下载，
        // 避免批量录制批次中间被强制 GPU→CPU 同步打断。
        gpu_xhat_.set_shape(input.shape());  // 形状随驻留，惰性下载后 cached_xhat_ 形状与梯度匹配
        gpu_bwd_buffers_valid_ = true;

        // 但必须让**上一轮**的 CPU 反向缓存失效：本算子的 GPU 前向是唯一「不写 CPU 反向缓存」的
        // 形态，若不清空，sync_cpu_backward_cache_from_gpu() 与 backward() 的惰性入口会以
        // 「cached_xhat_ 非空」早退 ⇒ 退化为一次性闩锁 ⇒ 连续两个 batch 时第 2 个 batch 会沿用
        // 第 1 个 batch **输入**的 x̂/inv_std/统计量来对本轮梯度求导 ⇒ 静默陈旧梯度。
        // 契约与 conv2d/silu 的「每轮前向重置」一致（CPU 前向本就无条件刷新这些缓存）。
        // 只失效 CPU 缓存、不动 gpu_* 驻留缓冲：GPU 反向走 resident_ok 分支（只读
        // gpu_xhat_/gpu_stats_mean_/gpu_stats_var_），故 GPU 链零传输复用不受影响。
        // 失败路径**不**清（失败将回退 CPU 前向，此时保留上一轮的缓存才是可用的）。
        cached_xhat_ = Tensor();
        cached_inv_std_.clear();
        cached_batch_mean_.clear();
        cached_batch_var_.clear();

        // ── running EMA 挂起/回写（修复 GPU 训练路径从不更新 running）──
        // 本批 batch 统计驻留 gpu_stats_mean_/var_（下一步前向会覆写它们），宿主侧
        // running 必须在覆写前完成 EMA：批录制中挂起 pending（由 epilogue 的
        // collect/finish 与参数梯度一并 multi 下载、或 flush_param_grads_to_parameters
        // 批尾读回——批内禁止 GPU→CPU 下载的铁律不破）；非批录制（单算子直调/测试）
        // 立即读回。公式与 CPU 训练态 running 更新逐位同式；本分支只在 training_ 走到，
        // eval 前向绝不更新；GPU 失败回退 CPU 时由 CPU 自己更新（pending 只在成功路径置位，
        // 不会双更新）。
        pending_running_stats_ = true;
        running_stats_host_ready_ = false;
        if (!disp || !disp->is_batching()) {
            flush_pending_running_stats();
        }

        // 输出携带形状，供 GPU→GPU 链后算子解析
        out.set_shape(input.shape());
        return mylib::result<gpu::GpuTensor>::success(std::move(out));
    } else {
        // 推理态：单 pass 归一化 y = gamma * (x - running_mean) / sqrt(running_var + eps) + beta
        // 上传 running_mean / running_var（gamma/beta 已经 ensure_params_on_gpu 驻留）
        auto upload_vec = [&](const core::aligned_vector<float>& v) -> mylib::result<gpu::GpuTensor> {
            gpu::GpuTensor gt;
            // P3：running_* 统计小缓冲恒显式 fp32（§5.2，不随精度状态）
            if (!ctx.allocate_gpu_tensor(gt, v.size(), input.layout(),
                                         gpu::GpuDType::fp32)) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error, ctx.last_error());
            }
            gt.set_host(v, input.layout());
            {
                diagnostics::upload_site_scope site("bn_running_stats");
                if (!ctx.upload_to_gpu(gt)) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        mylib::error_code::internal_error, ctx.last_error());
                }
            }
            return mylib::result<gpu::GpuTensor>::success(std::move(gt));
        };
        auto gpu_rm = upload_vec(running_mean_);
        if (!gpu_rm.ok()) return mylib::result<gpu::GpuTensor>::failure(gpu_rm.error(), gpu_rm.message());
        auto gpu_rv = upload_vec(running_var_);
        if (!gpu_rv.ok()) return mylib::result<gpu::GpuTensor>::failure(gpu_rv.error(), gpu_rv.message());

        // 分配输出 GPU 缓冲（P3：输出为激活系，随输入 dtype）
        gpu::GpuTensor out;
        if (!ctx.allocate_gpu_tensor(out, EC, input.layout(), input.dtype())) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }

        // epsilon bits
        uint32_t eps_bits;
        std::memcpy(&eps_bits, &eps_, sizeof(float));

        rhi::compute_shader_config cfg;
        {
            const auto pick = gpu::shaders::pick_shader(
                gpu::shaders::k_bn_inference_forward_glsl,
                gpu::shaders::k_bn_inference_forward_fp16_glsl,
                gpu::shaders::k_bn_inference_forward_hlsl,
                gpu::shaders::k_bn_inference_forward_fp16_hlsl,
                "bn_inference_forward",
                ctx.backend() == rhi::backend_type::directx12, input.dtype());
            cfg.shader_source = pick.source;
            cfg.name = pick.name;
        }
        cfg.entry_point = "main";
        cfg.local_size_x = 256;
        cfg.push_constants = {
            static_cast<uint32_t>(C),
            static_cast<uint32_t>(EC),
            static_cast<uint32_t>(HxW),
            eps_bits
        };

        // 6 bindings: input, gamma, beta, running_mean, running_var, output
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0},
            {2, rhi::descriptor_type::storage_buffer, 1, 0},
            {3, rhi::descriptor_type::storage_buffer, 1, 0},
            {4, rhi::descriptor_type::storage_buffer, 1, 0},
            {5, rhi::descriptor_type::storage_buffer, 1, 0}
        };
        if (!disp->set_shader(cfg)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "设置 BN inference 着色器失败");
        }
        if (!disp->create_and_bind_descriptor_set(bindings)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "创建 BN inference 描述符集失败");
        }
        disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(input.buffer()),
                          rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(1, &gpu_gamma.buffer(), rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(2, &gpu_beta.buffer(), rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(3, &gpu_rm.value().buffer(), rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(4, &gpu_rv.value().buffer(), rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(5, &out.buffer(), rhi::descriptor_type::storage_buffer);

        auto dr = disp->dispatch_global(static_cast<uint32_t>(EC), 1, 1);
        if (!dr.success) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "BN inference GPU 调度失败: " + dr.error_message);
        }

        // 输出携带形状，供 GPU→GPU 链后算子解析
        out.set_shape(input.shape());
        return mylib::result<gpu::GpuTensor>::success(std::move(out));
    }
}

// 设备感知入口
mylib::result<gpu::ComputeOutput> BatchNormOperator::forward_device(
    const gpu::ComputeInput& in) {
    auto gout = gpu::GpuOperator::run_gpu_forward(in);
    if (gout.ok()) {
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::gpu_result(gout.value(), in.layout));
    }
    if (!in.has_cpu()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, "BN GPU 回退缺少 CPU 输入");
    }
    // 静默回退可见化（spec S7）：同 conv2d —— 仅首次按 (算子, 类别) 打印 + 累计计数
    diagnostics::note_gpu_fallback(
        "batch_norm", "forward_device 回退 → CPU 前向",
        std::string("目标设备=") +
            (compute_device() == compute::compute_device::RHI ? "RHI" : "CPU") +
            " GPU 失败原因=" + gout.message());
    auto r = forward(in.cpu);
    if (!r.ok()) {
        return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
    }
    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::cpu_result(r.value(), in.layout));
}

// ── T-P2：gamma/beta GPU 驻留（仿 conv2d ensure_params_on_gpu）──
// version/尺寸/布局均未变 → 零重传；optimizer.step 后 gamma/beta version++ → 本步真传一次。
// warm_prologue_params 在 Prologue（批外）调用 → Compute 段 forward/backward 内 ensure 命中缓存。
mylib::result<void> BatchNormOperator::ensure_params_on_gpu(LayoutKind layout) {
    auto& ctx = compute::compute_context::instance();
    const uint64_t cur_version = gamma_.version() ^ (beta_.version() * 0x9E3779B97F4A7C15ULL);

    if (gpu_params_valid_ && gpu_params_version_ == cur_version &&
        gpu_gamma_cache_.element_count() == gamma_.value().size() &&
        gpu_beta_cache_.element_count() == beta_.value().size() &&
        gpu_gamma_cache_.layout() == layout &&
        gpu_gamma_cache_.has_gpu_buffer() && gpu_beta_cache_.has_gpu_buffer()) {
        return mylib::result<void>::success();
    }

    {
        diagnostics::upload_site_scope site("bn_params");
        // P3：gamma/beta 为参数小缓冲，恒显式 fp32（§5.2，不随精度状态/dy 轴）
        if (!ctx.allocate_gpu_tensor(gpu_gamma_cache_, gamma_.value().size(), layout,
                                     gpu::GpuDType::fp32)) {
            gpu_params_valid_ = false;
            return mylib::result<void>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
        gpu_gamma_cache_.set_host(gamma_.value().values(), layout);
        if (!ctx.upload_to_gpu(gpu_gamma_cache_)) {
            gpu_params_valid_ = false;
            return mylib::result<void>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
        if (!ctx.allocate_gpu_tensor(gpu_beta_cache_, beta_.value().size(), layout,
                                     gpu::GpuDType::fp32)) {
            gpu_params_valid_ = false;
            return mylib::result<void>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
        gpu_beta_cache_.set_host(beta_.value().values(), layout);
        if (!ctx.upload_to_gpu(gpu_beta_cache_)) {
            gpu_params_valid_ = false;
            return mylib::result<void>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
    }

    const uint64_t reup_bytes =
        gpu_gamma_cache_.size_bytes() + gpu_beta_cache_.size_bytes();
    diagnostics::note_weight_reupload(reup_bytes);
    auto* disp = ctx.dispatcher();
    if (disp && disp->is_batching()) {
        diagnostics::note_batch_io("weight_upload", reup_bytes);
    }

    gpu_params_version_ = cur_version;
    gpu_params_valid_ = true;
    return mylib::result<void>::success();
}

// T-P1A Prologue：批前预热 gamma/beta 驻留（begin_batch 之前调用）
void BatchNormOperator::warm_prologue_params(LayoutKind layout) {
    (void)ensure_params_on_gpu(layout);
}

// GPU 张量反向核（dX 不出 GPU）：dy 已在 GPU，复用前向驻留的 batch 统计/x̂（零重传）；
// T-P1B：gamma/beta 梯度只写 GPU scratch，批尾 flush_param_grads_to_parameters 读回累积
mylib::result<gpu::GpuTensor> BatchNormOperator::backward_gpu_tensor(
    const gpu::GpuTensor& grad_output) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    if (!grad_output.has_gpu_buffer() || grad_output.element_count() == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "backward_gpu_tensor: grad_output 无有效 GPU 缓冲");
    }
    // ── P3：原 P2「fp16 ⇒ unavailable」守卫由真 fp16 变体取代（方案 §5/§10 P3）——
    // 变体按 dy 存储精度单轴选择，驻留 x̂ / 非驻留上传的 dtype 一致性在下方
    // resident_ok 的 dtype 防线处校验（错配=fp32 声明读 packed 静默错值 ⇒ 响亮
    // 失败回退 CPU，保留守卫作回退防线）。OFF 轨 dy 恒 fp32 ⇒ 选中 fp32 版、
    // 分配字节与改前逐位一致（C1 铁律）。──

    // 张量形状交叉校验（与 CPU 路径 `BatchNormOperator::backward` 的形状校验同构）：
    // 通道维必须与 num_features_ 一致，否则归一化统计与梯度通道错位（CPU 路径会拒绝）。
    // GPU 前向驻留的 x̂ 形状可用时再逐维比对（dy 与 x̂ 同形是反向算子被正确编排的前提，
    // 否则 shader 按 dy 的 EC 索引 x̂ 会静默错读）；rank 不同时跳过（3D/4D 兼容由 CPU 路径
    // 的 unsqueeze 规则承担）。成员为 0 / 无 shape 时一并跳过——宁可放行也不能误报打断合法调用。
    if (grad_output.has_shape()) {
        const auto& ds = grad_output.shape();
        const auto mismatch = [&]() {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::invalid_argument,
                "BatchNorm backward GPU 张量反向：梯度形状与算子输出形状不匹配");
        };
        if (num_features_ > 0 &&
            ((ds.size() == 4 && ds[1] != num_features_) ||
             (ds.size() == 3 && ds[0] != num_features_))) {
            return mismatch();
        }
        if (gpu_bwd_buffers_valid_ && gpu_xhat_.has_shape() &&
            gpu_xhat_.shape().size() == ds.size() && gpu_xhat_.shape() != ds) {
            return mismatch();
        }
    }

    size_t C = num_features_;
    size_t EC = grad_output.element_count();
    // spatial = H*W（每样本每通道的空间维）；batch 由 shader 按 EC/(C*S) 反推
    size_t spatial = EC / C;   // 默认退化为 B=1
    if (grad_output.has_shape() && grad_output.shape().size() == 4) {
        spatial = grad_output.shape()[2] * grad_output.shape()[3];
    }

    // P3：反向变体选择与激活系上传的存储精度轴 = dy（与驻留 x̂ 必须同轴）
    const gpu::GpuDType bdt = grad_output.dtype();

    // mean/var 上传恒显式 fp32（§5.2 统计小缓冲，与 dy 轴正交）
    auto upload = [&](gpu::GpuTensor& gt, const core::aligned_vector<float>& v) -> bool {
        if (!ctx.allocate_gpu_tensor(gt, v.size(), LayoutKind::image,
                                     gpu::GpuDType::fp32)) return false;
        gt.set_host(v, LayoutKind::image);
        diagnostics::upload_site_scope site("bn_bwd_cache");
        return ctx.upload_to_gpu(gt);
    };
    // x̂ 上传随 bdt（host fp32 → pack 转换在 upload 收口①内部完成）
    auto upload_tensor = [&](gpu::GpuTensor& gt, const Tensor& t,
                             gpu::GpuDType dt) -> bool {
        if (!ctx.allocate_gpu_tensor(gt, t.size(), LayoutKind::image, dt)) return false;
        gt.set_host(t.values(), LayoutKind::image);
        diagnostics::upload_site_scope site("bn_bwd_cache");
        return ctx.upload_to_gpu(gt);
    };

    // 使用 batch 统计（由 forward 训练态驻留 GPU），而非 running 统计，保证归一化尺度与正向一致
    // 优先复用前向驻留的 x̂/mean/var GPU 缓冲（零重传）；无效时回退上传 CPU 缓存
    const bool resident_shape_ok = gpu_bwd_buffers_valid_ &&
        gpu_xhat_.element_count() == EC &&
        gpu_stats_mean_.element_count() == C && gpu_stats_var_.element_count() == C &&
        gpu_xhat_.has_gpu_buffer() && gpu_stats_mean_.has_gpu_buffer() &&
        gpu_stats_var_.has_gpu_buffer();
    // P3 dtype 防线（原 P2 守卫的回退防线角色保留）：驻留缓冲与 dy 存储精度错配
    // ⇒ 变体（按 dy 单轴选）会以错误声明读缓冲 ⇒ 响亮失败回退 CPU，不静默错值。
    // OFF 轨三方恒 fp32、ON 轨正常链路 x̂=dy=fp16 且 mean/var 恒 fp32 ⇒ 均通过。
    if (resident_shape_ok &&
        (gpu_xhat_.dtype() != bdt ||
         gpu_stats_mean_.dtype() != gpu::GpuDType::fp32 ||
         gpu_stats_var_.dtype() != gpu::GpuDType::fp32)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "BN backward GPU: 驻留缓冲与 dy 存储精度错配（fp16/fp32 混用），回退 CPU");
    }
    const bool resident_ok = resident_shape_ok;
    if (!resident_ok && (cached_batch_mean_.size() != C || cached_batch_var_.size() != C)) {
        // GPU 前向未产生 batch 统计（如未走 GPU 前向），回退 CPU backward
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "BN backward：缺少 GPU 前向 batch 统计，回退 CPU");
    }
    // dy 来自入参（已在 GPU，零传输）；gamma 走版本缓存（version 未变零重传）
    gpu::GpuTensor gpu_dy = grad_output.share_buffer();
    if (!ensure_params_on_gpu(LayoutKind::image).ok()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "backward GPU 上传失败");
    }
    gpu::GpuTensor gpu_gamma = gpu_gamma_cache_.share_buffer();

    gpu::GpuTensor gpu_x, gpu_mean, gpu_var;
    if (resident_ok) {
        // 驻留复用：直接共享前向产出的 GPU 缓冲（零传输；dtype 已过上方防线）
        gpu_x = gpu_xhat_.share_buffer();
        gpu_mean = gpu_stats_mean_.share_buffer();
        gpu_var = gpu_stats_var_.share_buffer();
    } else {
        // CPU 前向链路：上传 CPU 反向缓存一次（x̂ 随 bdt，mean/var 恒 fp32）
        gpu::GpuTensor tmp_x, tmp_mean, tmp_var;
        if (!upload_tensor(tmp_x, cached_xhat_, bdt) ||
            !upload(tmp_mean, cached_batch_mean_) || !upload(tmp_var, cached_batch_var_)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "backward GPU 上传失败");
        }
        gpu_x = std::move(tmp_x);
        gpu_mean = std::move(tmp_mean);
        gpu_var = std::move(tmp_var);
    }

    // 分配输出（P3 §5.2：dX 为激活系随 dy；dgamma/dbeta 参数梯度小缓冲恒显式 fp32）
    gpu::GpuTensor gpu_dx, gpu_dgamma, gpu_dbeta;
    if (!ctx.allocate_gpu_tensor(gpu_dx, EC, LayoutKind::image, bdt) ||
        !ctx.allocate_gpu_tensor(gpu_dgamma, C, LayoutKind::image,
                                 gpu::GpuDType::fp32) ||
        !ctx.allocate_gpu_tensor(gpu_dbeta, C, LayoutKind::image,
                                 gpu::GpuDType::fp32)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "backward GPU 输出分配失败");
    }
    if (grad_output.has_shape()) gpu_dx.set_shape(grad_output.shape());

    auto* disp = ctx.dispatcher();
    uint32_t eps_bits;
    std::memcpy(&eps_bits, &eps_, sizeof(float));

    // T5：fp32 反向走空间并行（部分和 + 归约 + 元素并行 dx）；fp16 与关闭开关保持旧核。
    // T14：DX12 下 fp16 也走空间并行（packed half 读写变体；dgamma/dbeta 恒 fp32）。
    const char* bwd_fast_env = std::getenv("MYLIB_V3_BN_FAST");
    const bool bwd_d12 = (ctx.backend() == rhi::backend_type::directx12);
    const bool bwd_fp16_fast = (bdt == gpu::GpuDType::fp16) && bwd_d12 &&
                               gpu::shaders::fp16_native_route(true);
    const bool bwd_fast = ((bdt == gpu::GpuDType::fp32) || bwd_fp16_fast) &&
                          (EC / C) >= 4096 &&
                          !(bwd_fast_env != nullptr && std::string(bwd_fast_env) == "0");
    if (bwd_fast) {
        static constexpr std::size_t kLocal = 256;
        const std::size_t T = EC / C;
        std::size_t G = (T + 2047) / 2048;
        if (G < 1) G = 1;
        if (G > 64) G = 64;
        gpu::GpuTensor part;
        if (!ctx.allocate_gpu_tensor(part, 2 * C * G, LayoutKind::image,
                                     gpu::GpuDType::fp32)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "BN 反向部分和缓冲分配失败");
        }
        // 部分和：u0=xhat, u1=dy, u2=part
        {
            rhi::compute_shader_config cfg;
            cfg.shader_source = bwd_fp16_fast
                                    ? gpu::shaders::k_bn_bwd_partial_fp16_hlsl
                                    : (bwd_d12 ? gpu::shaders::k_bn_bwd_partial_hlsl
                                               : gpu::shaders::k_bn_bwd_partial_glsl);
            cfg.name = bwd_fp16_fast ? "bn_bwd_partial_fp16_hlsl"
                                     : (bwd_d12 ? "bn_bwd_partial_hlsl" : "bn_bwd_partial_gl");
            cfg.entry_point = "main";
            cfg.local_size_x = static_cast<uint32_t>(kLocal);
            cfg.push_constants = {static_cast<uint32_t>(C), static_cast<uint32_t>(EC),
                                  static_cast<uint32_t>(spatial), static_cast<uint32_t>(G)};
            std::vector<rhi::descriptor_binding> bd = {
                {0, rhi::descriptor_type::storage_buffer, 1, 0},
                {1, rhi::descriptor_type::storage_buffer, 1, 0},
                {2, rhi::descriptor_type::storage_buffer, 1, 0}};
            if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bd)) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error, "BN 反向部分和着色器设置失败");
            }
            disp->bind_buffer(0, &gpu_x.buffer(), rhi::descriptor_type::storage_buffer);
            disp->bind_buffer(1, &gpu_dy.buffer(), rhi::descriptor_type::storage_buffer);
            disp->bind_buffer(2, &part.buffer(), rhi::descriptor_type::storage_buffer);
            auto dr = disp->dispatch_global(static_cast<uint32_t>(C * G * kLocal), 1, 1);
            if (!dr.success) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error,
                    "BN 反向部分和调度失败: " + dr.error_message);
            }
        }
        // 归约：u0=part, u1=dgamma, u2=dbeta
        {
            rhi::compute_shader_config cfg;
            cfg.shader_source = bwd_d12 ? gpu::shaders::k_bn_bwd_finalize_hlsl
                                        : gpu::shaders::k_bn_bwd_finalize_glsl;
            cfg.name = bwd_d12 ? "bn_bwd_finalize_hlsl" : "bn_bwd_finalize_gl";
            cfg.entry_point = "main";
            cfg.local_size_x = static_cast<uint32_t>(kLocal);
            cfg.push_constants = {static_cast<uint32_t>(C), static_cast<uint32_t>(G)};
            std::vector<rhi::descriptor_binding> bd = {
                {0, rhi::descriptor_type::storage_buffer, 1, 0},
                {1, rhi::descriptor_type::storage_buffer, 1, 0},
                {2, rhi::descriptor_type::storage_buffer, 1, 0}};
            if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bd)) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error, "BN 反向归约着色器设置失败");
            }
            disp->bind_buffer(0, &part.buffer(), rhi::descriptor_type::storage_buffer);
            disp->bind_buffer(1, &gpu_dgamma.buffer(), rhi::descriptor_type::storage_buffer);
            disp->bind_buffer(2, &gpu_dbeta.buffer(), rhi::descriptor_type::storage_buffer);
            auto dr = disp->dispatch_global(static_cast<uint32_t>(C), 1, 1);
            if (!dr.success) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error,
                    "BN 反向归约调度失败: " + dr.error_message);
            }
        }
        // dx：u0=xhat, u1=dy, u2=gamma, u3=var, u4=dx, u5=dgamma, u6=dbeta
        {
            rhi::compute_shader_config cfg;
            cfg.shader_source = bwd_fp16_fast
                                    ? gpu::shaders::k_bn_bwd_dx_fp16_hlsl
                                    : (bwd_d12 ? gpu::shaders::k_bn_bwd_dx_hlsl
                                               : gpu::shaders::k_bn_bwd_dx_glsl);
            cfg.name = bwd_fp16_fast ? "bn_bwd_dx_fp16_hlsl"
                                     : (bwd_d12 ? "bn_bwd_dx_hlsl" : "bn_bwd_dx_gl");
            cfg.entry_point = "main";
            cfg.local_size_x = static_cast<uint32_t>(kLocal);
            cfg.push_constants = {static_cast<uint32_t>(C), static_cast<uint32_t>(EC), eps_bits,
                                  static_cast<uint32_t>(spatial)};
            std::vector<rhi::descriptor_binding> bd = {
                {0, rhi::descriptor_type::storage_buffer, 1, 0},
                {1, rhi::descriptor_type::storage_buffer, 1, 0},
                {2, rhi::descriptor_type::storage_buffer, 1, 0},
                {3, rhi::descriptor_type::storage_buffer, 1, 0},
                {4, rhi::descriptor_type::storage_buffer, 1, 0},
                {5, rhi::descriptor_type::storage_buffer, 1, 0},
                {6, rhi::descriptor_type::storage_buffer, 1, 0}};
            if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bd)) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error, "BN 反向 dx 着色器设置失败");
            }
            disp->bind_buffer(0, &gpu_x.buffer(), rhi::descriptor_type::storage_buffer);
            disp->bind_buffer(1, &gpu_dy.buffer(), rhi::descriptor_type::storage_buffer);
            disp->bind_buffer(2, &gpu_gamma.buffer(), rhi::descriptor_type::storage_buffer);
            disp->bind_buffer(3, &gpu_var.buffer(), rhi::descriptor_type::storage_buffer);
            disp->bind_buffer(4, &gpu_dx.buffer(), rhi::descriptor_type::storage_buffer);
            disp->bind_buffer(5, &gpu_dgamma.buffer(), rhi::descriptor_type::storage_buffer);
            disp->bind_buffer(6, &gpu_dbeta.buffer(), rhi::descriptor_type::storage_buffer);
            auto dr = disp->dispatch_global(static_cast<uint32_t>(EC), 1, 1);
            if (!dr.success) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error,
                    "BN 反向 dx 调度失败: " + dr.error_message);
            }
        }
    } else {
    rhi::compute_shader_config cfg;
    {
        // P3：三轴选择（backend × dy 存储精度）；fp16 name 自动带 `_fp16` 后缀（R6）
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_bn_backward_glsl,
            gpu::shaders::k_bn_backward_fp16_glsl,
            gpu::shaders::k_bn_backward_hlsl,
            gpu::shaders::k_bn_backward_fp16_hlsl,
            "bn_backward",
            ctx.backend() == rhi::backend_type::directx12, bdt);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = {
        static_cast<uint32_t>(C), static_cast<uint32_t>(EC), eps_bits, static_cast<uint32_t>(spatial)
    };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0},
        {3, rhi::descriptor_type::storage_buffer, 1, 0},
        {4, rhi::descriptor_type::storage_buffer, 1, 0},
        {5, rhi::descriptor_type::storage_buffer, 1, 0},
        {6, rhi::descriptor_type::storage_buffer, 1, 0},
        {7, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "backward BN 着色器设置失败");
    }
    disp->bind_buffer(0, &gpu_x.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &gpu_dy.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &gpu_gamma.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(3, &gpu_mean.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(4, &gpu_var.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(5, &gpu_dx.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(6, &gpu_dgamma.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(7, &gpu_dbeta.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(C), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "backward BN 调度失败: " + dr.error_message);
    }
    }

    // T-P1B：参数梯度只写 GPU scratch，批内禁止 download（否则首次下载即 flush 拆批）。
    // Epilogue 在 end_batch_submit 之后经 flush_param_grads_to_parameters 统一读回累加。
    gpu_pending_dgamma_ = std::move(gpu_dgamma);
    gpu_pending_dbeta_ = std::move(gpu_dbeta);
    has_pending_param_grads_ = true;

    // dX 不下载：直接返回 GPU 缓冲
    return mylib::result<gpu::GpuTensor>::success(std::move(gpu_dx));
}

// ── running EMA 公式本体：与 CPU forward 的训练态 running 更新逐位同式 ──
//（先完成本批前向，再 running = (1-momentum)*running + momentum*batch_stats）
void BatchNormOperator::apply_running_ema(const float* batch_mean, const float* batch_var) {
    const size_t C = running_mean_.size();
    for (size_t c = 0; c < C; ++c) {
        running_mean_[c] = (1.0f - momentum_) * running_mean_[c] + momentum_ * batch_mean[c];
        running_var_[c] = (1.0f - momentum_) * running_var_[c] + momentum_ * batch_var[c];
    }
    ++running_update_count_;   // 取证：一次训练态前向恰一次 running 更新（GPU 回读路径）
}

// 读回本步 GPU 训练统计并做宿主侧 running EMA（每次 training_ GPU 前向恰一次）。
// 批录制中拒绝返回（批内 GPU→CPU 下载会 flush 拆批——仓库铁律），留给 epilogue；
// 下载/校验失败丢弃本步 pending（与参数梯度丢弃同型，告警不中断训练）。
bool BatchNormOperator::flush_pending_running_stats() {
    if (!pending_running_stats_) return true;
    auto& ctx = compute::compute_context::instance();
    auto* disp = ctx.dispatcher();
    if (disp && disp->is_batching()) return false;   // 批录制中禁止读回，待 epilogue
    if (!ctx.available()) return false;
    // 终态（丢弃/完成）一律收口 ready，防陈旧 host 数据后续被 finish 误用
    running_stats_host_ready_ = false;
    if (gpu_stats_mean_.element_count() != num_features_ ||
        gpu_stats_var_.element_count() != num_features_ ||
        !gpu_stats_mean_.has_gpu_buffer() || !gpu_stats_var_.has_gpu_buffer()) {
        print(MES::_war, "<BatchNorm> flush_running_stats: 驻留统计缓冲无效，本步 running 更新丢弃");
        pending_running_stats_ = false;
        return false;
    }
    // 恒 fp32 统计小缓冲（P3 §5.2），按 fp32 读回；download 不改 GPU 侧内容，
    // 后续 GPU backward 仍可驻留复用同一批统计
    if (!ctx.download_from_gpu(gpu_stats_mean_) || !ctx.download_from_gpu(gpu_stats_var_)) {
        print(MES::_war, "<BatchNorm> flush_running_stats: 统计读回失败，本步 running 更新丢弃");
        pending_running_stats_ = false;
        return false;
    }
    const auto& m = gpu_stats_mean_.host_data();
    const auto& v = gpu_stats_var_.host_data();
    if (m.size() != num_features_ || v.size() != num_features_) {
        print(MES::_war, "<BatchNorm> flush_running_stats: 统计长度与通道数不符，本步 running 更新丢弃");
        pending_running_stats_ = false;
        return false;
    }
    apply_running_ema(m.data(), v.data());
    pending_running_stats_ = false;
    return true;
}

// T-P1B Epilogue：批尾读回 GPU pending 的 dgamma/dbeta 并累加到 Parameter。
void BatchNormOperator::flush_param_grads_to_parameters() {
    // running 统计 pending 与参数梯度共用本逐算子批尾收尾点（本钩子契约= end_batch_submit
    // 之后调用，批录制已关，下载不拆批）；失败/批录制中时 pending 保留或已丢弃，互不干扰。
    if (pending_running_stats_) flush_pending_running_stats();
    if (!has_pending_param_grads_) return;
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) return;
    if (!ctx.download_from_gpu(gpu_pending_dgamma_) || !ctx.download_from_gpu(gpu_pending_dbeta_)) {
        print(MES::_war, "<BatchNorm> flush_param_grads: 下载 dgamma/dbeta 失败，本步该层 GPU 梯度丢弃");
        clear_pending_param_grads();
        return;
    }
    finish_pending_param_grads(true);
}

// N3：收集 pending 指针供全网一次 multi 下载
void BatchNormOperator::collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) {
    if (has_pending_param_grads_) {
        out.push_back(&gpu_pending_dgamma_);
        out.push_back(&gpu_pending_dbeta_);
    }
    // running 统计与参数梯度一并入列：与梯度读回同点合并（multi 下载 fence 3N→3，
    // 2×C float/层的小缓冲不产生新的每步大传输）；批录制中不可达（epilogue 已关批）
    if (pending_running_stats_ &&
        gpu_stats_mean_.has_gpu_buffer() && gpu_stats_var_.has_gpu_buffer() &&
        gpu_stats_mean_.element_count() == num_features_ &&
        gpu_stats_var_.element_count() == num_features_) {
        out.push_back(&gpu_stats_mean_);
        out.push_back(&gpu_stats_var_);
        running_stats_host_ready_ = true;   // multi 下载将覆盖宿主侧 → finish 可 EMA
    }
}

// N3：multi 下载完成后累加；ok=false 时丢弃
void BatchNormOperator::finish_pending_param_grads(bool ok) {
    // running 统计：collect 阶段已入列 multi 下载（ready 置位），此处从宿主侧做
    // EMA（恰一次）；下载失败（ok=false）或缓冲无效 → 丢弃本步统计，与梯度丢弃同型。
    // ready 未置位（统计未走本通道，如仅走 flush 直读路径）→ 不动 pending，留给后续钩子。
    // 【已知契约风险·挂账 P2-2，不动实现】ready 只表示「collect 已入列」，依赖调用方
    // 确实执行了 multi 下载并写入 host；若调用方 collect 后未下载即 finish(ok=true)，
    // 会拿旧 host 数据做 EMA。当前调用方（dag_trainer epilogue 三步序 / 逐算子 flush
    // 先自下载）均满足顺序；后续新增调用方须保持「collect→下载→finish」，或改为下载代数判定。
    if (pending_running_stats_ && running_stats_host_ready_) {
        const bool ok_stats = ok &&
            gpu_stats_mean_.element_count() == num_features_ &&
            gpu_stats_var_.element_count() == num_features_ &&
            gpu_stats_mean_.host_data().size() == num_features_ &&
            gpu_stats_var_.host_data().size() == num_features_;
        if (ok_stats) {
            apply_running_ema(gpu_stats_mean_.host_data().data(),
                              gpu_stats_var_.host_data().data());
        } else {
            print(MES::_war, "<BatchNorm> finish_pending: running 统计未完成读回，本步 running 更新丢弃");
        }
        pending_running_stats_ = false;
        running_stats_host_ready_ = false;
    }
    if (!has_pending_param_grads_) return;
    if (!ok ||
        gpu_pending_dgamma_.host_data().empty() ||
        gpu_pending_dbeta_.host_data().empty()) {
        if (!ok) clear_pending_param_grads();
        return;
    }
    core::aligned_vector<float> dg_vec(gpu_pending_dgamma_.host_data().begin(),
                                       gpu_pending_dgamma_.host_data().end());
    core::aligned_vector<float> db_vec(gpu_pending_dbeta_.host_data().begin(),
                                       gpu_pending_dbeta_.host_data().end());
    gamma_.add_grad_inplace(dg_vec);
    beta_.add_grad_inplace(db_vec);
    clear_pending_param_grads();
}

// T-P1B：丢弃未 readback 的 pending（GPU 失败回退 CPU 前 / flush 下载失败时）
void BatchNormOperator::clear_pending_param_grads() {
    has_pending_param_grads_ = false;
    gpu_pending_dgamma_ = gpu::GpuTensor();
    gpu_pending_dbeta_ = gpu::GpuTensor();
}

// GPU backward（CPU 梯度通道）：上传 dy → 调 GPU 张量反向核 → 下载 dX
mylib::result<Tensor> BatchNormOperator::backward_gpu_impl(const Tensor& grad_output) {
    print(MES::_log, "<BatchNorm> [DIAG] entering backward_gpu_impl");
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    gpu::GpuTensor gpu_dy;
    // P3：dy 上传按反向锚（=前向驻留缓存 dtype，无驻留取 active_dtype）——
    // 保证 ON 轨选中 fp16 变体且与驻留 x̂ 同轴；OFF 轨锚恒 fp32 与改前逐位一致。
    //（与 dense/conv2d 反向 dy 上传同约定，gpu_operator.h backward_anchor_dtype）
    if (!ctx.allocate_gpu_tensor(gpu_dy, grad_output.size(), LayoutKind::image,
                                 backward_anchor_dtype())) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    gpu_dy.set_host(grad_output.values(), LayoutKind::image);
    if (grad_output.ndim() > 0) gpu_dy.set_shape(grad_output.shape());
    {
        diagnostics::upload_site_scope site("bn_bwd_dy");
        if (!ctx.upload_to_gpu(gpu_dy)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::internal_error, "BN backward GPU 上传失败");
        }
    }

    auto dx = backward_gpu_tensor(gpu_dy);
    if (!dx.ok()) {
        return mylib::result<Tensor>::failure(dx.error(), dx.message());
    }
    gpu::GpuTensor dl = dx.value().share_buffer();
    if (!ctx.download_from_gpu(dl)) {
        // T-P1B：dX 下载失败 ⇒ 本层将回退 CPU；丢弃已写入的参数梯度 pending，防双重累加
        clear_pending_param_grads();
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "BN backward GPU 下载 grad_input 失败");
    }
    Tensor result(grad_output.ndim() > 0 ? grad_output.shape()
                                        : std::vector<size_t>{dl.host_data().size()});
    std::copy(dl.host_data().begin(), dl.host_data().end(), result.data());
    return mylib::result<Tensor>::success(std::move(result));
}

// 惰性取回 CPU 反向缓存：从 GPU 驻留统计缓冲（训练态 GPU 前向产出）下载
// mean/var/x̂ 并补齐 inv_std。缓存已就绪或 GPU 缓冲无效时不产生传输。
// 仅在真正回退 CPU backward 时触发这一次下载（最少传输）。
bool BatchNormOperator::ensure_cpu_backward_cache_from_gpu_stats() {
    if (cached_xhat_.size() > 0 && !cached_inv_std_.empty()) return true;
    if (!gpu_bwd_buffers_valid_ || !gpu_xhat_.has_gpu_buffer() ||
        !gpu_stats_mean_.has_gpu_buffer() || !gpu_stats_var_.has_gpu_buffer()) {
        return false;
    }
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) return false;

    gpu::GpuTensor mean_copy = gpu_stats_mean_.share_buffer();
    gpu::GpuTensor var_copy = gpu_stats_var_.share_buffer();
    gpu::GpuTensor xhat_copy = gpu_xhat_.share_buffer();
    if (!ctx.download_from_gpu(mean_copy) || !ctx.download_from_gpu(var_copy) ||
        !ctx.download_from_gpu(xhat_copy)) {
        return false;
    }

    const size_t C = num_features_;
    if (mean_copy.element_count() != C || var_copy.element_count() != C) return false;

    cached_batch_mean_.assign(mean_copy.host_data().begin(), mean_copy.host_data().end());
    cached_batch_var_.assign(var_copy.host_data().begin(), var_copy.host_data().end());
    cached_xhat_ = Tensor(xhat_copy.has_shape() ? xhat_copy.shape()
                                                : std::vector<size_t>{xhat_copy.element_count()});
    const size_t n = std::min(cached_xhat_.size(), xhat_copy.host_data().size());
    std::copy(xhat_copy.host_data().begin(),
              xhat_copy.host_data().begin() + static_cast<std::ptrdiff_t>(n),
              cached_xhat_.data());
    cached_inv_std_.resize(C);
    for (size_t c = 0; c < C; ++c) {
        cached_inv_std_[c] = 1.0f / std::sqrt(cached_batch_var_[c] + eps_);
    }
    return true;
}

// 回退 CPU backward 前按需取回 CPU 反向缓存（lazy，仅回退时这一次下载）
// 优先从 GPU 驻留统计缓冲精确取回（ensure_cpu_backward_cache_from_gpu_stats），
// 失败时作为安全回退：从 gpu_input_cache_ 下载原始输入并重建反向缓存。
bool BatchNormOperator::sync_cpu_backward_cache_from_gpu() {
    // 快速路径 1：CPU 反向缓存已就绪
    if (cached_xhat_.size() > 0 && !cached_inv_std_.empty()) return true;

    // 快速路径 2：训练态 GPU 前向产出的驻留统计缓冲仍在 → 精确取回一次
    if (ensure_cpu_backward_cache_from_gpu_stats()) return true;

    // 无 GPU 输入缓存或算子未配置 → 无法取回
    if (!gpu_input_cache_.has_gpu_buffer() || num_features_ == 0) return false;

    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) return false;

    // 下载 GPU 输入到 CPU（重建原始输入镜像，与 pooling/conv2d 模式一致）
    gpu::GpuTensor copy = gpu_input_cache_.share_buffer();
    if (!ctx.download_from_gpu(copy)) return false;

    // 重建输入 Tensor（保持原始形状语义）
    std::vector<size_t> shape;
    if (gpu_input_cache_.has_shape() && gpu_input_cache_.shape().size() >= 2) {
        shape.assign(gpu_input_cache_.shape().begin(), gpu_input_cache_.shape().end());
    } else {
        // 无形状信息时按 [N, C, H, W] 保守推断
        size_t C = num_features_;
        size_t total = copy.element_count();
        size_t HxW = (C > 0) ? total / C : total;
        shape = {1, C, HxW, 1};
    }
    Tensor cpu_input(shape);
    const size_t n = std::min(cpu_input.size(), copy.host_data().size());
    std::copy(copy.host_data().begin(),
              copy.host_data().begin() + static_cast<std::ptrdiff_t>(n),
              cpu_input.data());

    // 基于下载的输入重建反向缓存（不触发 running 统计更新，避免副作用）
    const size_t C = num_features_;
    const size_t input_size = cpu_input.size();

    // 推断空间维度（假设 [N, C, H, W] 或 [N, C]）
    size_t N = 1, spatial = 1;
    if (cpu_input.ndim() == 4) {
        N = cpu_input.dim(0);
        spatial = cpu_input.dim(2) * cpu_input.dim(3);
    } else if (cpu_input.ndim() == 3) {
        N = 1;
        spatial = cpu_input.dim(1) * cpu_input.dim(2);
    } else if (cpu_input.ndim() == 2) {
        N = cpu_input.dim(0);
        spatial = 1;
    }
    const size_t per_chan = N * spatial;
    const float* x = cpu_input.data();

    // 计算 batch 均值/方差（训练态）或使用 running 统计（推理态）
    core::aligned_vector<float> use_mean(C), use_var(C);
    if (training_) {
        core::aligned_vector<float> batch_mean(C, 0.0f), batch_var(C, 0.0f);
        for (size_t idx = 0; idx < input_size; ++idx) {
            size_t c = (idx / spatial) % C;
            batch_mean[c] += x[idx];
        }
        for (size_t c = 0; c < C; ++c) batch_mean[c] /= static_cast<float>(per_chan);
        for (size_t idx = 0; idx < input_size; ++idx) {
            size_t c = (idx / spatial) % C;
            float d = x[idx] - batch_mean[c];
            batch_var[c] += d * d;
        }
        for (size_t c = 0; c < C; ++c) batch_var[c] /= static_cast<float>(per_chan);
        use_mean = batch_mean;
        use_var = batch_var;
        // 同步 batch 统计到 CPU 缓存（供 GPU backward 回退时使用）
        cached_batch_mean_ = batch_mean;
        cached_batch_var_ = batch_var;
    } else {
        use_mean = running_mean_;
        use_var = running_var_;
    }

    // 重建 cached_xhat_ 和 cached_inv_std_
    cached_xhat_ = Tensor(cpu_input.shape());
    cached_inv_std_.resize(C);
    float* xhat = cached_xhat_.data();
    for (size_t c = 0; c < C; ++c) {
        float inv_std = 1.0f / std::sqrt(use_var[c] + eps_);
        cached_inv_std_[c] = inv_std;
        float mc = use_mean[c];
        for (size_t idx = 0; idx < input_size; ++idx) {
            if ((idx / spatial) % C != c) continue;
            xhat[idx] = (x[idx] - mc) * inv_std;
        }
    }

    return true;
}

} // namespace AI::neural_network::operators