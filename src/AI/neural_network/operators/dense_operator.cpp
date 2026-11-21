// dense_operator.cpp - 全连接算子实现
// 实现 DenseOperator 的前向传播、反向传播和注册
//
// 实现要点（有状态可训练）：
// - weight 形状 [out_features, in_features]，bias 形状 [out_features]
// - 前向：y[b,j] = sum_k input[b,k] * W[j,k] + bias[j]
//   输入为 [batch, in_features]；若为 1D 则视作单样本 [1, in_features]
// - 反向：dw[j,k] = sum_b grad[b,j]*input[b,k]；db[j] = sum_b grad[b,j]
//         dx[b,k] = sum_j grad[b,j]*W[j,k]
// - init_params 用 He 初始化（std = sqrt(2/in_features)），bias 归零
// - 梯度纯累积写入 Parameter，不除 batch，不抛异常

#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "AI/neural_network/gpu/shaders/dense_shader.h"
// P2：fp16/fp32 变体三轴选择（name 独立纪律收口）
#include "AI/neural_network/gpu/shaders/fp16_select.h"

#include <cmath>
#include <any>
#include <random>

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

} // namespace

DenseOperator::DenseOperator() = default;

DenseOperator::DenseOperator(size_t in_features, size_t out_features) {
    allocate_params(in_features, out_features);
}

void DenseOperator::allocate_params(size_t in_features, size_t out_features) {
    in_features_ = in_features;
    out_features_ = out_features;
    // 分配权重 [out, in] 与偏置 [out]，默认填零
    weight_ = Parameter(Tensor({out_features, in_features}));
    bias_ = Parameter(Tensor({out_features}));
    // 组装参数指针列表
    parameters_.clear();
    parameters_.push_back(&weight_);
    parameters_.push_back(&bias_);
}

mylib::result<void> DenseOperator::setup(const OperatorConfig& config) {
    size_t in = get_uint_param(config, "in_features", 0);
    size_t out = get_uint_param(config, "out_features", 0);
    if (in == 0 || out == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "DenseOperator::setup: 缺少有效的 in_features/out_features");
    }
    allocate_params(in, out);
    return mylib::result<void>::success();
}

mylib::result<Tensor> DenseOperator::forward(const Tensor& input) {
    // 结构未配置时直接失败
    if (in_features_ == 0 || out_features_ == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "DenseOperator::forward: 算子未配置 in_features/out_features");
    }

    // P1-3：运行期布局断言
    auto layout_check = check_layout(input);
    if (!layout_check.ok()) {
        return mylib::result<Tensor>::failure(layout_check.error(), layout_check.message());
    }

    // 解析输入形状：1D 视作单样本
    size_t batch = 1;
    size_t features = 0;
    if (input.ndim() == 1) {
        features = input.dim(0);
    } else if (input.ndim() == 2) {
        batch = input.dim(0);
        features = input.dim(1);
    } else {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "DenseOperator::forward: 输入维度须为 1D 或 2D");
    }

    if (features != in_features_) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "DenseOperator::forward: 输入特征数不匹配");
    }

    // 缓存输入（统一扩展为 [batch, in] 形状）
    if (input.ndim() == 1) {
        cached_input_ = Tensor({batch, features}, input.values());
    } else {
        cached_input_ = input;
    }

    const float* W = weight_.value().data();
    const float* b = bias_.value().data();
    const float* x = cached_input_.data();

    // 输出 [batch, out]
    Tensor out({batch, out_features_});
    float* y = out.data();
    for (size_t j = 0; j < out_features_; ++j) {
        float bias_val = b[j];
        for (size_t bi = 0; bi < batch; ++bi) {
            float acc = bias_val;
            for (size_t k = 0; k < in_features_; ++k) {
                acc += x[bi * in_features_ + k] * W[j * in_features_ + k];
            }
            y[bi * out_features_ + j] = acc;
        }
    }

    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<Tensor> DenseOperator::backward(const Tensor& grad_output) {
    // 提取缓存输入形状
    size_t batch = cached_input_.ndim() == 2 ? cached_input_.dim(0) : 1;

    // 校验梯度形状
    if (grad_output.ndim() != 2 ||
        grad_output.dim(0) != batch ||
        grad_output.dim(1) != out_features_) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "DenseOperator::backward: 梯度形状不匹配");
    }

    const float* x = cached_input_.data();
    const float* g = grad_output.data();
    const float* W = weight_.value().data();

    // 计算 dw（[out, in]）与 dx（[batch, in]）
    core::aligned_vector<float> dw(out_features_ * in_features_, 0.0f);
    core::aligned_vector<float> db(out_features_, 0.0f);
    Tensor dx({batch, in_features_});
    float* pdx = dx.data();
    std::fill(pdx, pdx + dx.size(), 0.0f);

    for (size_t bi = 0; bi < batch; ++bi) {
        for (size_t j = 0; j < out_features_; ++j) {
            float gj = g[bi * out_features_ + j];
            db[j] += gj;
            for (size_t k = 0; k < in_features_; ++k) {
                dw[j * in_features_ + k] += gj * x[bi * in_features_ + k];
                pdx[bi * in_features_ + k] += gj * W[j * in_features_ + k];
            }
        }
    }

    // 累积到参数梯度（纯累积，不除 batch）
    weight_.add_grad_inplace(dw);
    bias_.add_grad_inplace(db);

    return mylib::result<Tensor>::success(std::move(dx));
}

const std::vector<Parameter*>& DenseOperator::parameters() {
    return parameters_;
}

std::string DenseOperator::type() const { return "dense"; }

mylib::result<void> DenseOperator::init_params(std::mt19937& rng) {
    if (in_features_ == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "DenseOperator::init_params: 算子未配置");
    }
    // He 初始化（对 ReLU）：std = sqrt(2 / fan_in)
    float std_val = std::sqrt(2.0f / static_cast<float>(in_features_));
    std::normal_distribution<float> dist(0.0f, std_val);
    auto& wval = weight_.value().values();
    for (auto& v : wval) {
        v = dist(rng);
    }
    // bias 归零
    auto& bval = bias_.value().values();
    std::fill(bval.begin(), bval.end(), 0.0f);
    return mylib::result<void>::success();
}

mylib::result<std::string> DenseOperator::serialize() const {
    return mylib::result<std::string>::success("{}");
}

mylib::result<void> DenseOperator::deserialize(const std::string& /*data*/) {
    return mylib::result<void>::success();
}

// ── GPU 快路径 ──

bool DenseOperator::gpu_kernel_supported() const {
    return true;
}

// GPU 权重驻留：权重/偏置常驻 GPU，仅当版本号（优化器更新置脏）、尺寸、布局或
// 存储精度（P2 dtype）变化时重传。首次使用或缓存失效时分配并上传一次；后续前向
// 零传输复用。P2：dtype=fp16 时 GPU 缓存 packed half（主权重仍 fp32 + version 不动）。
mylib::result<void> DenseOperator::ensure_params_on_gpu(
    LayoutKind layout, gpu::GpuDType dtype) {
    auto& ctx = compute::compute_context::instance();
    const uint64_t cur_version = weight_.version() ^ (bias_.version() * 0x9E3779B97F4A7C15ULL);

    // 缓存有效：版本号、尺寸、布局、存储精度均未变 → 零重传
    // （dtype 进有效性：OFF/ON 两轨切换后旧缓存不可复用，否则 fp32/fp16 错读）
    if (gpu_params_valid_ && gpu_params_version_ == cur_version &&
        gpu_weight_cache_.element_count() == weight_.value().size() &&
        gpu_bias_cache_.element_count() == bias_.value().size() &&
        gpu_weight_cache_.layout() == layout &&
        gpu_weight_cache_.dtype() == dtype &&
        gpu_weight_cache_.has_gpu_buffer() && gpu_bias_cache_.has_gpu_buffer()) {
        return mylib::result<void>::success();
    }

    // 权重上传（fp16 时 allocate 带 dtype，upload 内部转换）
    if (!ctx.allocate_gpu_tensor(gpu_weight_cache_, weight_.value().size(), layout, dtype)) {
        gpu_params_valid_ = false;
        return mylib::result<void>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    gpu_weight_cache_.set_host(weight_.value().values(), layout);
    {
        diagnostics::upload_site_scope site("dense_params");
        if (!ctx.upload_to_gpu(gpu_weight_cache_)) {
            gpu_params_valid_ = false;
            return mylib::result<void>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
    }

    // 偏置上传
    if (!ctx.allocate_gpu_tensor(gpu_bias_cache_, bias_.value().size(), layout, dtype)) {
        gpu_params_valid_ = false;
        return mylib::result<void>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    gpu_bias_cache_.set_host(bias_.value().values(), layout);
    {
        diagnostics::upload_site_scope site("dense_params");
        if (!ctx.upload_to_gpu(gpu_bias_cache_)) {
            gpu_params_valid_ = false;
            return mylib::result<void>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
    }

    // T-P0 观测：本次真正重传（version/尺寸失效分支走到这里才算）；
    // 字节 = weight+bias 之和（已含在 compute_context 的 bytes_up 内）
    {
        const uint64_t reup_bytes =
            gpu_weight_cache_.size_bytes() + gpu_bias_cache_.size_bytes();
        diagnostics::note_weight_reupload(reup_bytes);
        // 批内权重上传 = Compute 段违规 IO（仅计数，不改控制流）
        auto* disp = ctx.dispatcher();
        if (disp && disp->is_batching()) {
            diagnostics::note_batch_io("weight_upload", reup_bytes);
        }
    }

    gpu_params_version_ = cur_version;
    gpu_params_valid_ = true;
    return mylib::result<void>::success();
}

// T-P1A Prologue：批前预热（begin_batch 之前由 DAGTrainer 调用）
// 委托 ensure_params_on_gpu：version/尺寸/布局/dtype 未变时 0 字节；optimizer.step
// 后 version++ 才真传。失败不改控制流——Compute 段 forward/backward 内的 ensure 仍会再试。
// P2：预热时点无输入张量 ⇒ dtype 取 active_dtype()（OFF 恒 fp32）；前向输入 dtype
// 不同时 ensure 按 dtype 失效重传（自愈）。
void DenseOperator::warm_prologue_params(LayoutKind layout) {
    (void)ensure_params_on_gpu(
        layout, compute::compute_context::instance().active_dtype());
}

// T-P1B Epilogue：批尾读回 GPU pending 的 dW/db 并累加到 Parameter。
void DenseOperator::flush_param_grads_to_parameters() {
    if (!has_pending_param_grads_) return;
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) return;
    if (!ctx.download_from_gpu(gpu_pending_dw_) || !ctx.download_from_gpu(gpu_pending_db_)) {
        print(MES::_war, "<Dense> flush_param_grads: 下载 dW/db 失败，本步该层 GPU 梯度丢弃");
        clear_pending_param_grads();
        return;
    }
    finish_pending_param_grads(true);
}

// N3：收集 pending 指针供全网一次 multi 下载
void DenseOperator::collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) {
    if (!has_pending_param_grads_) return;
    out.push_back(&gpu_pending_dw_);
    out.push_back(&gpu_pending_db_);
}

// N3：multi 下载完成后累加；ok=false 时丢弃
void DenseOperator::finish_pending_param_grads(bool ok) {
    if (!has_pending_param_grads_) return;
    if (!ok ||
        gpu_pending_dw_.host_data().empty() ||
        gpu_pending_db_.host_data().empty()) {
        if (!ok) clear_pending_param_grads();
        return;
    }
    core::aligned_vector<float> dw_vec(gpu_pending_dw_.host_data().begin(),
                                       gpu_pending_dw_.host_data().end());
    core::aligned_vector<float> db_vec(gpu_pending_db_.host_data().begin(),
                                       gpu_pending_db_.host_data().end());
    weight_.add_grad_inplace(dw_vec);
    bias_.add_grad_inplace(db_vec);
    clear_pending_param_grads();
}

// T-P1B：丢弃未 readback 的 pending（GPU 失败回退 CPU 前 / flush 下载失败时）
void DenseOperator::clear_pending_param_grads() {
    has_pending_param_grads_ = false;
    gpu_pending_dw_ = gpu::GpuTensor();
    gpu_pending_db_ = gpu::GpuTensor();
}

// GPU 核：Dense forward Y = X * W^T + bias
// 输入已持 GPU 缓冲，输出保持在 GPU（不下载）
mylib::result<gpu::GpuTensor> DenseOperator::forward_gpu_impl(
    const gpu::GpuTensor& input) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }

    // 分配输出 GPU 缓冲 [batch, out_features]
    // P2：输出存储随输入 dtype；权重缓存同轴（与着色器变体一致）
    gpu::GpuTensor out;
    size_t batch = input.element_count() / in_features_;
    if (!ctx.allocate_gpu_tensor(out, batch * out_features_, input.layout(),
                                 input.dtype())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }

    // 权重/偏置驻留 GPU：版本号未变则零重传（见 ensure_params_on_gpu）
    auto params_r = ensure_params_on_gpu(input.layout(), input.dtype());
    if (!params_r.ok()) {
        return mylib::result<gpu::GpuTensor>::failure(
            params_r.error(), params_r.message());
    }
    auto& gpu_weight = gpu_weight_cache_;
    auto& gpu_bias = gpu_bias_cache_;

    // CPU 反向缓存（cached_input_）仅在「不下载即可获得」时填充（与 conv2d 模式一致）：
    //   - from_cpu：run_gpu_forward 的 gpu_input_cache_ 持有 host 镜像，直接拷贝（免费）
    //   - from_gpu：前层 GPU 共享，无 host 镜像 → 清空缓存（防陈旧数据污染）；
    //     GPU backward 直接复用 gpu_input_cache_；真正回退 CPU backward 时由
    //     sync_cpu_backward_cache_from_gpu() 下载一次重建。
    if (input.has_host()) {
        cached_input_ = Tensor({batch, in_features_});
        const size_t n_in = std::min(cached_input_.size(), input.host_data().size());
        std::copy(input.host_data().begin(),
                  input.host_data().begin() + static_cast<std::ptrdiff_t>(n_in),
                  cached_input_.data());
    } else {
        cached_input_ = Tensor();
    }

    rhi::compute_shader_config cfg;
    {
        // 【T10.0b】dense 与 conv2d/batch_norm 同构：DX12 走手写原生 HLSL（不再经
        // rhi 的 GLSL→HLSL 翻译——翻译把 `layout(local_size_x)` 就地写成
        // `[numthreads]`，dense GLSL 的该行在 buffer 声明前 ⇒ 属性挂到资源声明，
        // fxc 报 X3000 (3,33) 并抛出。GL 分支仍恒取 GLSL 源（行为零变化）。
        // 【P6-B R2】forward 接 native 源（NV GLSL half 乘 + float 累加 / DX12 DXC
        // cs_6_2 原生 float16_t）。native_hlsl 仅在 DX12 + fp16 且后端 native
        // 可用时被选中（name 追加 _fp16_native ⇒ DXC 分支）。
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_dense_forward_glsl,
            gpu::shaders::k_dense_forward_fp16_glsl,
            gpu::shaders::k_dense_forward_hlsl,
            gpu::shaders::k_dense_forward_fp16_hlsl,
            "dense_forward",
            ctx.backend() == rhi::backend_type::directx12, input.dtype(),
            gpu::shaders::k_dense_forward_fp16_native_glsl,
            gpu::shaders::k_dense_forward_fp16_native_hlsl);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = {
        static_cast<uint32_t>(batch),
        static_cast<uint32_t>(out_features_),
        static_cast<uint32_t>(in_features_)
    };

    auto* disp = ctx.dispatcher();
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0},
        {3, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "设置 Dense 着色器失败");
    }
    if (!disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "创建 Dense 描述符集失败");
    }
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(input.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &gpu_weight.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &gpu_bias.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(3, &out.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(batch * out_features_), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "Dense GPU 调度失败: " + dr.error_message);
    }
    return mylib::result<gpu::GpuTensor>::success(std::move(out));
}

// 回退 CPU backward 前按需取回 CPU 反向缓存（lazy，仅回退时这一次下载）：
// GPU 前向若 from_gpu 共享输入（无 host 镜像），cached_input_ 为空；
// 此处从 gpu_input_cache_ 下载一次重建 [batch, in] 形状的 CPU 输入缓存。
bool DenseOperator::sync_cpu_backward_cache_from_gpu() {
    // CPU 反向缓存已就绪 → 无需取回
    if (cached_input_.size() > 0) return true;
    if (!gpu_input_cache_.has_gpu_buffer()) return false;

    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) return false;

    gpu::GpuTensor copy = gpu_input_cache_.share_buffer();
    if (!ctx.download_from_gpu(copy)) return false;

    // 重建形状：优先用缓存形状，否则按 in_features 推断 [batch, in]
    std::vector<size_t> shape;
    if (gpu_input_cache_.has_shape() && gpu_input_cache_.shape().size() >= 2) {
        shape.assign(gpu_input_cache_.shape().begin(), gpu_input_cache_.shape().end());
    } else {
        shape = {copy.element_count() / in_features_, in_features_};
    }
    cached_input_ = Tensor(shape);
    const size_t n = std::min(cached_input_.size(), copy.host_data().size());
    std::copy(copy.host_data().begin(),
              copy.host_data().begin() + static_cast<std::ptrdiff_t>(n),
              cached_input_.data());
    return true;
}

// 设备感知入口
mylib::result<gpu::ComputeOutput> DenseOperator::forward_device(
    const gpu::ComputeInput& in) {
    auto gout = gpu::GpuOperator::run_gpu_forward(in);
    if (gout.ok()) {
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::gpu_result(gout.value(), in.layout));
    }
    if (!in.has_cpu()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, "Dense GPU 回退缺少 CPU 输入");
    }
    auto r = forward(in.cpu);
    if (!r.ok()) {
        return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
    }
    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::cpu_result(r.value(), in.layout));
}

// GPU 张量反向核（dX 不出 GPU）：dy 已在 GPU（零传输），3 步 dispatch（grad_input /
// grad_weights / grad_bias），复用前向的 GPU 输入缓存做零重传。
// 参数梯度（dW/db）只写 GPU scratch pending（T-P1B），批尾 Epilogue flush 读回累加；
// dX 直接以 GPU 缓冲返回，本函数内不下传。
mylib::result<gpu::GpuTensor> DenseOperator::backward_gpu_tensor(
    const gpu::GpuTensor& grad_output) {
    auto& ctx = compute::compute_context::instance();
    // 守卫 1：GPU 上下文可用
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    // 守卫 2：dy 持有有效 GPU 缓冲且非空
    // （set_host 能构造出「有 host、有 element_count、但无 buffer」的合法对象，
    //  若放行会让下面的 bind_buffer 拿到空 shared_ptr）
    const size_t n = grad_output.element_count();
    if (!grad_output.has_gpu_buffer() || n == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "Dense backward: grad_output 无有效 GPU 缓冲");
    }
    // 守卫 3：反向所需输入必须来自前向的 GPU 输入缓存（零重传）；缺失则回退 CPU
    if (!gpu_input_cache_.has_gpu_buffer()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "Dense backward GPU: 缺少前向 GPU 输入缓存");
    }
    // 守卫 4：尺寸一致性——dy 元素数须为 out_features 整数倍（推出 batch），
    // 且输入缓存元素数须等于 batch*in_features。不等说明驻留缓存陈旧/误配，
    // 继续算会越界读或把陈旧输入算出的梯度静默当成本次结果。
    if (out_features_ == 0 || in_features_ == 0 || n % out_features_ != 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "Dense backward GPU: 梯度元素数与算子输出结构不匹配");
    }
    const size_t batch = n / out_features_;
    if (gpu_input_cache_.element_count() != batch * in_features_) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "Dense backward GPU: 前向输入缓存元素数与梯度推出的 batch 不一致");
    }
    // 守卫 5：P2 存储一致性——dy 与前向输入缓存 dtype 不一致（混合链）⇒ 回退 CPU，
    // 不静默错读 packed half/plain float。
    if (gpu_input_cache_.dtype() != grad_output.dtype()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "Dense backward GPU: dy 与前向输入缓存存储精度不一致，回退 CPU");
    }

    // 权重来源：复用前向 ensure_params_on_gpu 的版本缓存（version 未变零重传）。
    // 对齐 Conv2d 的 H4 零重传模式；比旧通道「每反向重传 weight」更省。
    // P2：缓存 dtype 随 dy（与反向着色器变体同轴；OFF 轨恒 fp32）。
    const auto params_r = ensure_params_on_gpu(LayoutKind::image, grad_output.dtype());
    if (!params_r.ok()) {
        return mylib::result<gpu::GpuTensor>::failure(
            params_r.error(), params_r.message());
    }

    // dy / x 共享既有 GPU 缓冲，零传输；dX 分配随 dy 存储精度（P2）
    const gpu::GpuDType bdt = grad_output.dtype();
    gpu::GpuTensor gpu_dy = grad_output.share_buffer();
    gpu::GpuTensor gpu_x = gpu_input_cache_.share_buffer();
    auto* disp = ctx.dispatcher();

    // Step 1: grad_input = dY * W（dY [batch,out] × W [out,in] → [batch,in]）
    // P2：dx 存储随 dy（与反向着色器变体同轴）
    gpu::GpuTensor gpu_dx;
    if (!ctx.allocate_gpu_tensor(gpu_dx, batch * in_features_, LayoutKind::image, bdt)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "backward GPU grad_input 分配失败");
    }

    rhi::compute_shader_config cfg1;
    {
        // 变体按 dy 轴选择；【T10.0b】DX12 走原生 HLSL（GL 仍恒取 GLSL，行为零变化）
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_dense_backward_input_glsl,
            gpu::shaders::k_dense_backward_input_fp16_glsl,
            gpu::shaders::k_dense_backward_input_hlsl,
            gpu::shaders::k_dense_backward_input_fp16_hlsl,
            "dense_backward_input",
            ctx.backend() == rhi::backend_type::directx12, bdt);
        cfg1.shader_source = pick.source;
        cfg1.name = pick.name;
    }
    cfg1.entry_point = "main";
    cfg1.local_size_x = 256;
    cfg1.push_constants = {
        static_cast<uint32_t>(batch),
        static_cast<uint32_t>(out_features_),
        static_cast<uint32_t>(in_features_)
    };

    std::vector<rhi::descriptor_binding> bindings1 = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg1) || !disp->create_and_bind_descriptor_set(bindings1)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "backward grad_input 着色器设置失败");
    }
    disp->bind_buffer(0, &gpu_dy.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &gpu_weight_cache_.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &gpu_dx.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr1 = disp->dispatch_global(static_cast<uint32_t>(batch * in_features_), 1, 1);
    if (!dr1.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            "backward grad_input 调度失败: " + dr1.error_message);
    }

    // Step 2: grad_weights = dY^T * X（dY [batch,out]^T × X [batch,in] → [out,in]）
    // P2：dW = 参数梯度 scratch 保持 fp32（方案 §3.1 铁律，显式钉死）
    gpu::GpuTensor gpu_dw;
    if (!ctx.allocate_gpu_tensor(gpu_dw, out_features_ * in_features_, LayoutKind::image,
                                 gpu::GpuDType::fp32)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "backward grad_weights 分配失败");
    }

    rhi::compute_shader_config cfg2;
    {
        // 变体按 dy 轴选择（fp16 变体读 packed dy/x、写 plain fp32 dW）；
        // 【T10.0b】DX12 走原生 HLSL
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_dense_backward_weight_glsl,
            gpu::shaders::k_dense_backward_weight_fp16_glsl,
            gpu::shaders::k_dense_backward_weight_hlsl,
            gpu::shaders::k_dense_backward_weight_fp16_hlsl,
            "dense_backward_weight",
            ctx.backend() == rhi::backend_type::directx12, bdt);
        cfg2.shader_source = pick.source;
        cfg2.name = pick.name;
    }
    cfg2.entry_point = "main";
    cfg2.local_size_x = 256;
    cfg2.push_constants = {
        static_cast<uint32_t>(batch),
        static_cast<uint32_t>(out_features_),
        static_cast<uint32_t>(in_features_)
    };

    std::vector<rhi::descriptor_binding> bindings2 = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg2) || !disp->create_and_bind_descriptor_set(bindings2)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "backward grad_weights 着色器设置失败");
    }
    disp->bind_buffer(0, &gpu_dy.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &gpu_x.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &gpu_dw.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr2 = disp->dispatch_global(static_cast<uint32_t>(out_features_ * in_features_), 1, 1);
    if (!dr2.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            "backward grad_weights 调度失败: " + dr2.error_message);
    }

    // Step 3: grad_bias = sum_over_batch(dY)
    // P2：db = 参数梯度 scratch 保持 fp32（同 Step 2）
    gpu::GpuTensor gpu_db;
    if (!ctx.allocate_gpu_tensor(gpu_db, out_features_, LayoutKind::image,
                                 gpu::GpuDType::fp32)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "backward grad_bias 分配失败");
    }

    rhi::compute_shader_config cfg3;
    {
        // 【T10.0b】DX12 走原生 HLSL（db 输出 fp32 plain 语义不变）
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_dense_backward_bias_glsl,
            gpu::shaders::k_dense_backward_bias_fp16_glsl,
            gpu::shaders::k_dense_backward_bias_hlsl,
            gpu::shaders::k_dense_backward_bias_fp16_hlsl,
            "dense_backward_bias",
            ctx.backend() == rhi::backend_type::directx12, bdt);
        cfg3.shader_source = pick.source;
        cfg3.name = pick.name;
    }
    cfg3.entry_point = "main";
    cfg3.local_size_x = 256;
    cfg3.push_constants = {
        static_cast<uint32_t>(batch),
        static_cast<uint32_t>(out_features_)
    };

    std::vector<rhi::descriptor_binding> bindings3 = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg3) || !disp->create_and_bind_descriptor_set(bindings3)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "backward grad_bias 着色器设置失败");
    }
    disp->bind_buffer(0, &gpu_dy.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &gpu_db.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr3 = disp->dispatch_global(static_cast<uint32_t>(out_features_), 1, 1);
    if (!dr3.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            "backward grad_bias 调度失败: " + dr3.error_message);
    }

    // T-P1B：参数梯度只写 GPU scratch，批内禁止 download（否则下载即 flush 拆批）。
    // Epilogue 在 end_batch_submit 之后经 flush_param_grads_to_parameters 统一读回累加。
    // 本函数成功返回 ⇒ pending 已就绪；失败路径不设 pending（调用方回退 CPU 时自行累加）。
    gpu_pending_dw_ = std::move(gpu_dw);
    gpu_pending_db_ = std::move(gpu_db);
    has_pending_param_grads_ = true;

    // dX 不下载：带上自己的形状 [batch, in_features] 直接返回（调用方按需读回）
    gpu_dx.set_shape({batch, in_features_});
    return mylib::result<gpu::GpuTensor>::success(std::move(gpu_dx));
}

// GPU backward（CPU 梯度通道）薄包装：上传 dy → 调 GPU 张量反向核 → 下载 dX。
// 核代码唯一实现于 backward_gpu_tensor；本通道只负责 CPU↔GPU 边界转换（消除双份核代码）。
// 失败时 pending 清理：backward_gpu_tensor 仅在成功路径末尾设 pending（失败路径不设，
// 无需重复 clear）；dX 下载失败时清 pending，防调用方回退 CPU 后双重累加（对齐旧通道
// :704-708 失败清理语义）。
mylib::result<Tensor> DenseOperator::backward_gpu_impl(const Tensor& grad_output) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    // 上传 dy（存储随反向锚：驻留前向缓存 dtype / 否则精度状态；OFF 恒 fp32 零变化）
    gpu::GpuTensor gpu_dy;
    if (!ctx.allocate_gpu_tensor(gpu_dy, grad_output.size(), LayoutKind::image,
                                 backward_anchor_dtype())) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "backward GPU 上传失败");
    }
    gpu_dy.set_host(grad_output.values(), LayoutKind::image);
    if (grad_output.ndim() > 0) gpu_dy.set_shape(grad_output.shape());
    {
        diagnostics::upload_site_scope site("dense_bwd_dy");
        if (!ctx.upload_to_gpu(gpu_dy)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::internal_error, "backward GPU 上传失败");
        }
    }

    auto dx = backward_gpu_tensor(gpu_dy);
    if (!dx.ok()) {
        return mylib::result<Tensor>::failure(dx.error(), dx.message());
    }

    // 下载 dX（激活梯度，与参数梯度 pending readback 解耦；旧 CPU 通道需要 CPU 张量）
    gpu::GpuTensor dl = dx.value().share_buffer();
    if (!ctx.download_from_gpu(dl)) {
        // T-P1B：dX 下载失败 ⇒ 本层将回退 CPU；丢弃已写入的参数梯度 pending，防双重累加
        clear_pending_param_grads();
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "backward GPU 下载 grad_input 失败");
    }
    // 形状优先取 dX 自带 shape（[batch, in_features]，由 backward_gpu_tensor 设置）
    Tensor result(dl.has_shape() ? dl.shape()
                                 : std::vector<size_t>{dl.host_data().size()});
    std::copy(dl.host_data().begin(), dl.host_data().end(), result.data());
    return mylib::result<Tensor>::success(std::move(result));
}

} // namespace AI::neural_network::operators