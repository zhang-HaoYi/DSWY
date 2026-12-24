// c2f_operator.cpp - C2f 复合算子实现
// 实现 C2fOperator 的 setup、forward 和注册
//
// 实现要点（YOLOv8 C2f 模块）：
// - setup: 从 OperatorConfig 读取 in_channels/out_channels/n/shortcut，
//          创建 cv1(Conv2d+BN+SiLU)、n 个 Bottleneck、cv2(Conv2d+BN+SiLU)
// - forward: 统一 4D [N,C,H,W] 整批处理（子算子 Conv2d/BN/SiLU 原生支持 4D）：
//   1. cv1 → [N, out_channels, H, W]
//   2. chunk(2) 沿通道维 → 2 个 [N, hidden, H, W]（hidden = out_channels/2）
//   3. n 个 Bottleneck 各自处理 + shortcut（如有）
//   4. cat 沿通道维 → [N, (n+2)*hidden, H, W]
//   5. cv2 → [N, out_channels, H, W]
// - backward: 接收 4D 梯度并回传 4D 梯度，经 cv2 → 拆分 → bottleneck 分支 → merge → cv1
// - Split/Concat 在 forward/backward 中用 Tensor 数据操作实现
// - 全程 mylib::result，不抛异常

#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/compute/compute_context.h"
// 静默回退可见化（spec S7）：C2f 的 CPU 回退发生在**算子内部**，DAG 层观察不到 ⇒ 在此埋点
#include "AI/neural_network/compute/gpu_path_telemetry.h"
// T8：融合拆分核 + sanitize 全零缓冲批内清零核
#include "AI/neural_network/gpu/shaders/channel_slice_shader.h"
#include "AI/neural_network/gpu/shaders/fill_zero_shader.h"
#include "AI/neural_network/gpu/shaders/fp16_select.h"

#include <algorithm>
#include <any>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>

namespace AI::neural_network::operators {

// ==============================================================================
// 参数读取辅助
// ==============================================================================

namespace {

size_t get_uint_param(const OperatorConfig& config, const std::string& key, size_t default_val) {
    auto it = config.params.find(key);
    if (it == config.params.end()) return default_val;
    try {
        if (auto p = std::any_cast<int>(&it->second))    return static_cast<size_t>(*p);
        if (auto p = std::any_cast<double>(&it->second))  return static_cast<size_t>(*p);
        if (auto p = std::any_cast<float>(&it->second))   return static_cast<size_t>(*p);
    } catch (...) {}
    return default_val;
}

bool get_bool_param(const OperatorConfig& config, const std::string& key, bool default_val) {
    auto it = config.params.find(key);
    if (it == config.params.end()) return default_val;
    try {
        if (auto p = std::any_cast<bool>(&it->second))   return *p;
        if (auto p = std::any_cast<int>(&it->second))    return (*p) != 0;
    } catch (...) {}
    return default_val;
}

// ==============================================================================
// c2f 内部构成探针（env 门控 MYLIB_C2F_PROFILE=1；纯只读计时，不改数值/顺序）
// 未设该环境变量时：不读时钟、不打印、无任何行为变化。
// ==============================================================================

struct C2fProfAccum {
    double conv_ms = 0.0;  size_t conv_n = 0;
    double bn_ms   = 0.0;  size_t bn_n   = 0;
    double silu_ms = 0.0;  size_t silu_n = 0;
    double other_ms = 0.0; size_t other_n = 0;
};

// thread_local：c2f 内部是串行算子链，但不同线程可同时前向不同样本
thread_local C2fProfAccum g_c2f_prof;

inline bool c2f_prof_enabled() {
    static const bool on = []() {
        const char* v = std::getenv("MYLIB_C2F_PROFILE");
        return v != nullptr && v[0] == '1';
    }();
    return on;
}

// enabled=false 时构造/析构都不读 steady_clock
struct C2fProfTimer {
    bool on;
    std::chrono::steady_clock::time_point t0;
    explicit C2fProfTimer(bool enabled) : on(enabled) {
        if (on) t0 = std::chrono::steady_clock::now();
    }
    double stop_ms() const {
        if (!on) return 0.0;
        return std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t0).count();
    }
};

// ==============================================================================
// T8：c2f 反向减分配 A/B 开关（MYLIB_V3_C2F_BWD_* 系列）
//
// 纪律仿 conv2d_operator.cpp:42-67（MYLIB_V3_CONV_BWD_GEMM 等）：
// - **每调用读 getenv**（不缓存 static）⇒ 同进程可切，`bench_train_perf --ab-env`
//   的奇偶配对 A/B 才有效；
// - 只认**精确** "0"/"1"：缺省（未设）与拼写错误值一律走缺省档，不静默换档到别的档位；
// - 极性：①②③ 为「缺省开、"0" 关」（与 conv_bwd_gemm 同型）；④ SANITIZE 为「缺省关、
//   "1" 开」——其收益只在首建（每 C2fOperator 实例一次、落在 bench epoch0 预热轮），
//   batch8 门协议（丢弃 epoch0）无法证明缺省开不劣 ⇒ 按 D1「中间态优先」保持旧路径为
//   缺省，需显式 "1" 开启（见修复轮检查点与 c2f_operator.md §5.5）。
// ==============================================================================

// T8-①：grad_f/grad_cv1 拆分/合并目标缓冲跨调用驻留复用（消除每节点 (n+2)+1 次
// allocate_gpu_tensor）。只改「分配来源」，split/merge 的 dispatch 与数值逐位不变。
inline bool c2f_bwd_resident_enabled() {
    const char* e = std::getenv("MYLIB_V3_C2F_BWD_RESIDENT");
    return !(e != nullptr && e[0] == '0' && e[1] == '\0');
}

// T8-②：add 累加 in-place（结果写回 grad_f 槽本身，dst==src），消除 2n 次新缓冲分配。
// shader 逐元素同索引读写（线程 i 只碰下标 i）⇒ dst==a 位级等价于出点分配版。
inline bool c2f_bwd_add_inplace_enabled() {
    const char* e = std::getenv("MYLIB_V3_C2F_BWD_ADD_INPLACE");
    return !(e != nullptr && e[0] == '0' && e[1] == '\0');
}

// T8-③：拆分/合并结果缓冲固定复用（split 的 n+2 个目标 + merge 的 grad_cv1 固定槽，
// 与 ① 同槽但独立开关：① 管「跨调用驻留」，③ 管「本调用内固定槽不换缓冲」）。
inline bool c2f_bwd_slice_fixed_enabled() {
    const char* e = std::getenv("MYLIB_V3_C2F_BWD_SLICE_FIXED");
    return !(e != nullptr && e[0] == '0' && e[1] == '\0');
}

// T14 修复轮：fp16 融合拆分的独立开关（缺省由 13-epoch 同窗 3 次配对的证据定）。
// 仅精确 "0" 关闭；只影响 fp16 packed 存储，fp32 语义/路径不变。
inline bool c2f_fp16_slice_fused_enabled() {
    const char* e = std::getenv("MYLIB_V3_FP16_C2F_SLICE_FUSED");
    return !(e != nullptr && e[0] == '0' && e[1] == '\0');
}

// T8-④：全零缓冲首建改批内清零核（不关批、不上传）。仅精确 "1" 开启；缺省关 = 原 T-P2
// 关批上传路径（见上方极性说明）。
inline bool c2f_bwd_sanitize_enabled() {
    const char* e = std::getenv("MYLIB_V3_C2F_BWD_SANITIZE");
    return e != nullptr && e[0] == '1' && e[1] == '\0';
}

// T8 归因探针（MYLIB_C2F_BWD_TRACE，缺省关）：GPU 反向按阶段切分打点到 stderr。
//   =1：每阶段末**关批同步一次**（sanitize 首建同法）⇒ 该阶段 wall = 录制 + 本阶段
//        GPU 执行 + 一次批尾同步；
//   =2：不同步 ⇒ 该阶段 wall 纯 CPU 录制（GPU 执行统一发生在节点收口）。
// 两档差值 = 本阶段 GPU 执行 + 同步开销。未设/其他值 = 零行为变化。
inline int c2f_bwd_trace_mode() {
    const char* v = std::getenv("MYLIB_C2F_BWD_TRACE");
    if (v == nullptr || v[1] != '\0') return 0;
    if (v[0] == '1') return 1;
    if (v[0] == '2') return 2;
    return 0;
}

// T8-④ 辅助：把已分配的 GPU 存储缓冲**就地清零**（批内计算段 dispatch，不关批、不上传）。
// 用于 sanitize 全零加数首建，替代 T-P2 的「关批 → host 上传 → 开批」同步路径。
// 返回 true = 已清零；false = 失败（调用方回退原关批上传路径，行为与改前一致）。
// 屏障安全性：本 dispatch 绑定该缓冲 ⇒ 记录进 dirty 集；随后 sanitize 的读 dispatch
// 命中 dirty 才插 UAV barrier（compute_shader.h record_batch_dispatch 缩窄逻辑），
// 批内写→读顺序有保证；批尾 submit_and_wait 后内容持久，后续批次只读不写。
inline bool c2f_fill_zero_gpu(compute::compute_context& ctx, gpu::GpuTensor& t) {
    if (!t.has_gpu_buffer() || t.size_bytes() == 0) return false;
    auto* disp = ctx.dispatcher();
    if (!disp) return false;
    const size_t bytes = t.size_bytes();
    const size_t words = (bytes + 3) / 4;  // 按 32 位字清零（fp32 与 fp16 打包均被覆盖）
    rhi::compute_shader_config cfg;
    {
        // 清零核与存储精度无关（0 的位型在 fp32/fp16 下都是 0）⇒ 四个变体同源；
        // name 仍按 dtype 轴由 pick_shader 加后缀，避免与别的核共名错命中缓存。
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_fill_zero_glsl, gpu::shaders::k_fill_zero_glsl,
            gpu::shaders::k_fill_zero_hlsl, gpu::shaders::k_fill_zero_hlsl,
            "c2f_fill_zero", ctx.backend() == rhi::backend_type::directx12, t.dtype());
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = {static_cast<uint32_t>(words), 0, 0, 0};
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0}};
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) return false;
    disp->bind_buffer(0, &t.buffer(), rhi::descriptor_type::storage_buffer);
    auto dr = disp->dispatch_global(static_cast<uint32_t>(words), 1, 1);
    return dr.success;
}

} // anonymous namespace

// ==============================================================================
// setup: 构建 cv1 + n × Bottleneck + cv2 子算子链
// ==============================================================================

mylib::result<void> C2fOperator::setup(const OperatorConfig& config) {
    in_channels_  = get_uint_param(config, "in_channels", 0);
    out_channels_ = get_uint_param(config, "out_channels", 0);
    n_            = get_uint_param(config, "n", 0);
    shortcut_     = get_bool_param(config, "shortcut", false);

    if (in_channels_ == 0 || out_channels_ == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "C2fOperator::setup: in_channels 和 out_channels 不能为 0");
    }
    if (out_channels_ % 2 != 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "C2fOperator::setup: out_channels 必须为偶数（chunk(2) 需要等分）");
    }

    const size_t hidden = out_channels_ / 2;

    // ── cv1: Conv2d(in_channels, out_channels, 1, 1, 0) + BN + SiLU ──
    {
        OperatorConfig conv_cfg;
        conv_cfg.type = "conv2d";
        conv_cfg.params["in_channels"]  = static_cast<int>(in_channels_);
        conv_cfg.params["out_channels"] = static_cast<int>(out_channels_);
        conv_cfg.params["kernel_size"]  = 1;
        conv_cfg.params["stride"]       = 1;
        conv_cfg.params["padding"]      = 0;
        auto r = create_sub("conv2d", conv_cfg);
        if (!r.ok()) return mylib::result<void>::failure(r.error(),
            "C2fOperator::setup: cv1 conv2d 创建失败: " + r.error_string());
        cv1_ops_.push_back(r.value());
        add_sub_operator(r.value());
    }
    {
        OperatorConfig bn_cfg;
        bn_cfg.type = "batch_norm";
        bn_cfg.params["num_features"] = static_cast<int>(out_channels_);
        auto r = create_sub("batch_norm", bn_cfg);
        if (!r.ok()) return mylib::result<void>::failure(r.error(),
            "C2fOperator::setup: cv1 batch_norm 创建失败: " + r.error_string());
        cv1_ops_.push_back(r.value());
        add_sub_operator(r.value());
    }
    {
        auto r = create_sub("silu", OperatorConfig{});
        if (!r.ok()) return mylib::result<void>::failure(r.error(),
            "C2fOperator::setup: cv1 silu 创建失败: " + r.error_string());
        cv1_ops_.push_back(r.value());
        add_sub_operator(r.value());
    }

    // ── n 个 Bottleneck: 每个 = Conv2d(hidden,hidden,3,1,1)+BN+SiLU+Conv2d(hidden,hidden,3,1,1)+BN+SiLU ──
    bottleneck_ops_.resize(n_);
    for (size_t i = 0; i < n_; ++i) {
        auto& bops = bottleneck_ops_[i];

        // 第一个 Conv2d + BN + SiLU
        {
            OperatorConfig conv_cfg;
            conv_cfg.type = "conv2d";
            conv_cfg.params["in_channels"]  = static_cast<int>(hidden);
            conv_cfg.params["out_channels"] = static_cast<int>(hidden);
            conv_cfg.params["kernel_size"]  = 3;
            conv_cfg.params["stride"]       = 1;
            conv_cfg.params["padding"]      = 1;
            auto r = create_sub("conv2d", conv_cfg);
            if (!r.ok()) return mylib::result<void>::failure(r.error(),
                "C2fOperator::setup: bottleneck conv1 创建失败: " + r.error_string());
            bops.push_back(r.value());
            add_sub_operator(r.value());
        }
        {
            OperatorConfig bn_cfg;
            bn_cfg.type = "batch_norm";
            bn_cfg.params["num_features"] = static_cast<int>(hidden);
            auto r = create_sub("batch_norm", bn_cfg);
            if (!r.ok()) return mylib::result<void>::failure(r.error(),
                "C2fOperator::setup: bottleneck bn1 创建失败: " + r.error_string());
            bops.push_back(r.value());
            add_sub_operator(r.value());
        }
        {
            auto r = create_sub("silu", OperatorConfig{});
            if (!r.ok()) return mylib::result<void>::failure(r.error(),
                "C2fOperator::setup: bottleneck silu1 创建失败: " + r.error_string());
            bops.push_back(r.value());
            add_sub_operator(r.value());
        }

        // 第二个 Conv2d + BN + SiLU
        {
            OperatorConfig conv_cfg;
            conv_cfg.type = "conv2d";
            conv_cfg.params["in_channels"]  = static_cast<int>(hidden);
            conv_cfg.params["out_channels"] = static_cast<int>(hidden);
            conv_cfg.params["kernel_size"]  = 3;
            conv_cfg.params["stride"]       = 1;
            conv_cfg.params["padding"]      = 1;
            auto r = create_sub("conv2d", conv_cfg);
            if (!r.ok()) return mylib::result<void>::failure(r.error(),
                "C2fOperator::setup: bottleneck conv2 创建失败: " + r.error_string());
            bops.push_back(r.value());
            add_sub_operator(r.value());
        }
        {
            OperatorConfig bn_cfg;
            bn_cfg.type = "batch_norm";
            bn_cfg.params["num_features"] = static_cast<int>(hidden);
            auto r = create_sub("batch_norm", bn_cfg);
            if (!r.ok()) return mylib::result<void>::failure(r.error(),
                "C2fOperator::setup: bottleneck bn2 创建失败: " + r.error_string());
            bops.push_back(r.value());
            add_sub_operator(r.value());
        }
        {
            auto r = create_sub("silu", OperatorConfig{});
            if (!r.ok()) return mylib::result<void>::failure(r.error(),
                "C2fOperator::setup: bottleneck silu2 创建失败: " + r.error_string());
            bops.push_back(r.value());
            add_sub_operator(r.value());
        }
    }

    // ── cv2: Conv2d((n+2)*hidden, out_channels, 1, 1, 0) + BN + SiLU ──
    const size_t cv2_in = (n_ + 2) * hidden;
    {
        OperatorConfig conv_cfg;
        conv_cfg.type = "conv2d";
        conv_cfg.params["in_channels"]  = static_cast<int>(cv2_in);
        conv_cfg.params["out_channels"] = static_cast<int>(out_channels_);
        conv_cfg.params["kernel_size"]  = 1;
        conv_cfg.params["stride"]       = 1;
        conv_cfg.params["padding"]      = 0;
        auto r = create_sub("conv2d", conv_cfg);
        if (!r.ok()) return mylib::result<void>::failure(r.error(),
            "C2fOperator::setup: cv2 conv2d 创建失败: " + r.error_string());
        cv2_ops_.push_back(r.value());
        add_sub_operator(r.value());
    }
    {
        OperatorConfig bn_cfg;
        bn_cfg.type = "batch_norm";
        bn_cfg.params["num_features"] = static_cast<int>(out_channels_);
        auto r = create_sub("batch_norm", bn_cfg);
        if (!r.ok()) return mylib::result<void>::failure(r.error(),
            "C2fOperator::setup: cv2 batch_norm 创建失败: " + r.error_string());
        cv2_ops_.push_back(r.value());
        add_sub_operator(r.value());
    }
    {
        auto r = create_sub("silu", OperatorConfig{});
        if (!r.ok()) return mylib::result<void>::failure(r.error(),
            "C2fOperator::setup: cv2 silu 创建失败: " + r.error_string());
        cv2_ops_.push_back(r.value());
        add_sub_operator(r.value());
    }

    // ── GPU 编排子算子：通道切片 + 逐元素加 ──
    // 经 registry 构造（配置驱动，不硬编码 new）：两者均无 setup 通路，
    // 配置入口分别是 set_slice() 与「恰好 2 输入」的 forward_multi_device。
    {
        auto r = create_sub("_channel_slice", OperatorConfig{});
        if (!r.ok()) {
            return mylib::result<void>::failure(r.error(),
                "C2fOperator::setup: _channel_slice 创建失败: " + r.error_string());
        }
        slice_op_ = std::dynamic_pointer_cast<ChannelSliceOperator>(r.value());
        if (!slice_op_) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                "C2fOperator::setup: _channel_slice 类型转换失败");
        }
    }
    {
        auto r = create_sub("_elementwise_add", OperatorConfig{});
        if (!r.ok()) {
            return mylib::result<void>::failure(r.error(),
                "C2fOperator::setup: _elementwise_add 创建失败: " + r.error_string());
        }
        add_op_ = std::dynamic_pointer_cast<ElementwiseAddOperator>(r.value());
        if (!add_op_) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                "C2fOperator::setup: _elementwise_add 类型转换失败");
        }
    }

    return mylib::result<void>::success();
}

// ==============================================================================
// 辅助函数: chunk_along_channels — 沿通道维（dim 1）将4D [N,C,H,W] 等分为 n_chunks 份
// ==============================================================================

std::vector<Tensor> C2fOperator::chunk_along_channels(const Tensor& t, size_t n_chunks) {
    const size_t N = t.dim(0);
    const size_t C = t.dim(1);
    const size_t H = t.dim(2);
    const size_t W = t.dim(3);
    const size_t spatial = H * W;
    const size_t chunk_c = C / n_chunks;

    std::vector<Tensor> result;
    result.reserve(n_chunks);
    for (size_t i = 0; i < n_chunks; ++i) {
        Tensor out({N, chunk_c, H, W});
        float* dst = out.data();
        // 每个样本内取连续 chunk_c 个通道（内存连续，可直接批量复制）
        for (size_t n = 0; n < N; ++n) {
            std::copy(t.data() + (n * C + i * chunk_c) * spatial,
                      t.data() + (n * C + (i + 1) * chunk_c) * spatial,
                      dst + n * chunk_c * spatial);
        }
        result.push_back(std::move(out));
    }
    return result;
}

// ==============================================================================
// 辅助函数: cat_along_channels — 沿通道维（dim 1）将多个4D [N,Ci,H,W] 拼接为一个
// ==============================================================================

Tensor C2fOperator::cat_along_channels(const std::vector<Tensor>& tensors) {
    if (tensors.empty()) return Tensor();

    const size_t N = tensors[0].dim(0);
    const size_t H = tensors[0].dim(2);
    const size_t W = tensors[0].dim(3);
    const size_t spatial = H * W;
    size_t total_c = 0;
    for (auto& t : tensors) total_c += t.dim(1);

    Tensor out({N, total_c, H, W});
    float* dst = out.data();
    // 逐样本拼接各张量的通道块
    for (size_t n = 0; n < N; ++n) {
        size_t offset = 0;
        for (auto& t : tensors) {
            const size_t ci = t.dim(1);
            std::copy(t.data() + n * ci * spatial,
                      t.data() + (n + 1) * ci * spatial,
                      dst + (n * total_c + offset) * spatial);
            offset += ci;
        }
    }
    return out;
}

// ==============================================================================
// 辅助函数: sanitize_grad — 梯度 NaN/inf 防护（原地置 0）
// ==============================================================================

void C2fOperator::sanitize_grad(Tensor& g) {
    float* d = g.data();
    size_t count = 0;
    for (size_t i = 0; i < g.size(); ++i) {
        if (!std::isfinite(d[i])) { d[i] = 0.0f; ++count; }
    }
    if (count > 0) {
        print(MES::_war, "C2fOperator::sanitize_grad: 梯度中存在 {} 个 NaN/inf，已置零", count);
    }
}

// ==============================================================================
// 辅助函数: run_chain — 顺序执行算子链
// ==============================================================================

namespace {

// T11-D：三元组融合判定 —— ops[i]=conv2d、ops[i+1]=batch_norm（推理态）、ops[i+2]=silu
// 时返回可融合的 bn，否则返回 nullptr（原链照跑）。
// 只在推理态融合：训练态 bn 会更新 running 统计、且 silu/bn 的 backward 依赖各自前向缓存，
// 一旦跳过其 forward，反向会读到陈旧缓存 ⇒ 训练态必须回落原链。
BatchNormOperator* c2f_fusable_bn(
    const std::vector<std::shared_ptr<OperatorBase>>& ops, std::size_t i)
{
    if (i + 2 >= ops.size()) { return nullptr; }
    if (ops[i]->type() != "conv2d" || ops[i + 1]->type() != "batch_norm"
        || ops[i + 2]->type() != "silu") {
        return nullptr;
    }
    auto* bn = dynamic_cast<BatchNormOperator*>(ops[i + 1].get());
    if (bn == nullptr || bn->training() || bn->parameters().size() < 2) {
        return nullptr;
    }
    return bn;
}

// T11-D：BN(推理态)+SiLU 单 pass，原地写回 conv 输出。
// 算式与 BatchNormOperator 推理态（xh=(x-mean)*inv_std；y=gamma*xh+beta）及
// SiluOperator（y=u/(1+exp(-u))）逐字同源，只把两遍逐元素遍历合成一遍、省掉中间张量与
// silu 的三份缓冲；契约允许浮点末位差（T11-D 接受数值变化，须重定 golden）。
mylib::result<Tensor> c2f_fused_bn_silu(BatchNormOperator& bn, Tensor z)
{
    if (z.ndim() != 4 || z.size() == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "C2fOperator: 融合 BN+SiLU 仅支持非空 4D [N,C,H,W] 卷积输出");
    }
    const std::size_t C = z.dim(1);
    const std::size_t spatial = z.dim(2) * z.dim(3);
    const auto& mean = bn.running_mean();
    const auto& var = bn.running_var();
    if (mean.size() != C || var.size() != C) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "C2fOperator: 融合 BN+SiLU 的运行统计与通道数不一致");
    }
    const float* gamma = bn.parameters()[0]->value().data();
    const float* beta = bn.parameters()[1]->value().data();
    const float eps = bn.eps();

    core::aligned_vector<float> inv_std(C);
    for (std::size_t c = 0; c < C; ++c) {
        inv_std[c] = 1.0f / std::sqrt(var[c] + eps);
    }

    float* y = z.data();
    for (std::size_t idx = 0; idx < z.size(); ++idx) {
        const std::size_t c = (idx / spatial) % C;
        const float u = gamma[c] * ((y[idx] - mean[c]) * inv_std[c]) + beta[c];
        y[idx] = u / (1.0f + std::exp(-u));
    }
    return mylib::result<Tensor>::success(std::move(z));
}

} // anonymous namespace

mylib::result<Tensor> C2fOperator::run_chain(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const Tensor& input)
{
    const bool prof = c2f_prof_enabled();
    auto result = mylib::result<Tensor>::success(input);
    for (std::size_t i = 0; i < ops.size(); ++i) {
        const auto& op = ops[i];
        // T11-D：cv1/bottleneck/cv2 的 [conv2d, batch_norm, silu] 三元组走单 pass 融合，
        // 融合后跳过紧随的 bn 与 silu 两个子算子（i += 2），收益 = 省一次中间张量 + 一次遍历
        // + silu 的两份缓存拷贝；非三元组或训练态自然回落下面的原链。
        if (BatchNormOperator* fbn = c2f_fusable_bn(ops, i)) {
            if (!prof) {
                result = op->forward(result.value());
            } else {
                const C2fProfTimer t(true);
                result = op->forward(result.value());
                g_c2f_prof.conv_ms += t.stop_ms();
                ++g_c2f_prof.conv_n;
            }
            if (!result.ok()) {
                return mylib::result<Tensor>::failure(
                    result.error(),
                    "C2fOperator::run_chain: conv2d forward 失败: "
                    + result.error_string());
            }
            const C2fProfTimer tf(prof);
            auto fused = c2f_fused_bn_silu(*fbn, std::move(result.value()));
            if (prof) {
                g_c2f_prof.other_ms += tf.stop_ms();
                ++g_c2f_prof.other_n;
            }
            if (!fused.ok()) {
                return mylib::result<Tensor>::failure(
                    fused.error(),
                    "C2fOperator::run_chain: 融合 BN+SiLU 失败: "
                    + fused.error_string());
            }
            result = std::move(fused);
            i += 2;
            continue;
        }
        if (!prof) {
            result = op->forward(result.value());
        } else {
            const C2fProfTimer t(true);
            result = op->forward(result.value());
            const double ms = t.stop_ms();
            const std::string ty = op->type();
            if (ty == "conv2d")          { g_c2f_prof.conv_ms  += ms; ++g_c2f_prof.conv_n; }
            else if (ty == "batch_norm") { g_c2f_prof.bn_ms    += ms; ++g_c2f_prof.bn_n;   }
            else if (ty == "silu")       { g_c2f_prof.silu_ms  += ms; ++g_c2f_prof.silu_n; }
            else                         { g_c2f_prof.other_ms += ms; ++g_c2f_prof.other_n; }
        }
        if (!result.ok()) {
            return mylib::result<Tensor>::failure(
                result.error(),
                "C2fOperator::run_chain: " + op->type() + " forward 失败: "
                + result.error_string());
        }
    }
    return result;
}

// ==============================================================================
// forward: C2f 前向传播（统一 4D [N,C,H,W] 整批处理）
// ==============================================================================

mylib::result<Tensor> C2fOperator::forward(const Tensor& input) {
    // 输入校验: 4D [N, C, H, W]
    if (input.ndim() != 4) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "C2fOperator::forward: 输入须为 4D [N,C,H,W]");
    }
    if (cv1_ops_.empty() || cv2_ops_.empty()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::not_initialized,
            "C2fOperator::forward: 未调用 setup 或子算子为空");
    }
    if (input.dim(1) != in_channels_) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "C2fOperator::forward: 输入通道数不匹配");
    }

    const size_t hidden = out_channels_ / 2;

    // ── 探针（env 门控）：未启用时不读时钟、不打印、行为与数值完全不变 ──
    const bool prof = c2f_prof_enabled();
    std::chrono::steady_clock::time_point prof_t0{};
    if (prof) {
        g_c2f_prof = C2fProfAccum{};
        prof_t0 = std::chrono::steady_clock::now();
    }
    double prof_chunk_ms = 0.0;
    double prof_add_ms   = 0.0;
    double prof_cat_ms   = 0.0;

    // 1. cv1: Conv2d + BN + SiLU，整批 4D 输入 → [N, out_channels, H, W]
    auto cv1_result = run_chain(cv1_ops_, input);
    if (!cv1_result.ok()) {
        return mylib::result<Tensor>::failure(
            cv1_result.error(),
            "C2fOperator::forward: cv1 失败: " + cv1_result.error_string());
    }
    Tensor cv1_out = std::move(cv1_result.value());

    // 2. chunk(2): 沿通道维等分 → 2 × [N, hidden, H, W]
    std::vector<Tensor> chunks;
    {
        C2fProfTimer t(prof);
        chunks = chunk_along_channels(cv1_out, 2);
        prof_chunk_ms = t.stop_ms();
    }

    // 3. flows = [chunk[0], chunk[1]]
    std::vector<Tensor> flows;
    flows.push_back(std::move(chunks[0]));
    flows.push_back(std::move(chunks[1]));

    // 4. n 个 Bottleneck: 整批处理 flows[-1]，可选 shortcut
    for (size_t i = 0; i < n_; ++i) {
        const Tensor& residual = flows.back();

        auto bn_result = run_chain(bottleneck_ops_[i], residual);
        if (!bn_result.ok()) {
            return mylib::result<Tensor>::failure(
                bn_result.error(),
                "C2fOperator::forward: bottleneck[" + std::to_string(i) + "] 失败: "
                + bn_result.error_string());
        }
        Tensor bn_out = std::move(bn_result.value());

        // shortcut: 残差连接（4D 逐元素相加）
        if (shortcut_) {
            C2fProfTimer t(prof);
            auto add_result = bn_out.add(residual);
            prof_add_ms += t.stop_ms();
            if (!add_result.ok()) {
                return mylib::result<Tensor>::failure(
                    add_result.error(),
                    "C2fOperator::forward: bottleneck shortcut add 失败: "
                    + add_result.error_string());
            }
            flows.push_back(std::move(add_result.value()));
        } else {
            flows.push_back(std::move(bn_out));
        }
    }

    // 缓存 flows（4D）供 backward 判定前向已完成
    cached_flows_ = flows;

    // 5. cat: 沿通道维拼接 (n+2) 个 [N, hidden, H, W] → [N, (n+2)*hidden, H, W]
    Tensor cat_result;
    {
        C2fProfTimer t(prof);
        cat_result = cat_along_channels(flows);
        prof_cat_ms = t.stop_ms();
    }

    // 6. cv2: Conv2d + BN + SiLU → [N, out_channels, H, W]
    auto cv2_result = run_chain(cv2_ops_, cat_result);
    if (!cv2_result.ok()) {
        return mylib::result<Tensor>::failure(
            cv2_result.error(),
            "C2fOperator::forward: cv2 失败: " + cv2_result.error_string());
    }

    // ── 探针输出：每次 forward 一行到 stderr（不走 message 模块） ──
    if (prof) {
        const double total_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - prof_t0).count();
        std::fprintf(stderr,
            "[c2f-prof] in=[%llu,%llu,%llu,%llu] total_ms=%.3f "
            "conv=%.3f/%llu bn=%.3f/%llu silu=%.3f/%llu "
            "chunk=%.3f add=%.3f/%llu cat=%.3f other=%.3f/%llu\n",
            static_cast<unsigned long long>(input.dim(0)),
            static_cast<unsigned long long>(input.dim(1)),
            static_cast<unsigned long long>(input.dim(2)),
            static_cast<unsigned long long>(input.dim(3)),
            total_ms,
            g_c2f_prof.conv_ms,  static_cast<unsigned long long>(g_c2f_prof.conv_n),
            g_c2f_prof.bn_ms,    static_cast<unsigned long long>(g_c2f_prof.bn_n),
            g_c2f_prof.silu_ms,  static_cast<unsigned long long>(g_c2f_prof.silu_n),
            prof_chunk_ms,
            prof_add_ms,         static_cast<unsigned long long>(shortcut_ ? n_ : 0),
            prof_cat_ms,
            g_c2f_prof.other_ms, static_cast<unsigned long long>(g_c2f_prof.other_n));
        std::fflush(stderr);
    }

    return cv2_result;
}

// ==============================================================================
// backward: C2f 反向传播（统一 4D 梯度，分支拓扑梯度正确实现）
// ==============================================================================

mylib::result<Tensor> C2fOperator::backward(const Tensor& grad_output) {
    // 需要前向缓存
    if (cached_flows_.empty() || cv2_ops_.empty() || cv1_ops_.empty()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::not_initialized,
            "C2fOperator::backward: 未执行前向或缓存失效");
    }
    // 上游梯度须为 4D [N, out_channels, H, W]
    if (grad_output.ndim() != 4) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "C2fOperator::backward: 期望 4D [N,C,H,W] 梯度");
    }

    // 1. cv2 逆序 backward: grad_output [N, out, H, W] → grad_cat [N, (n+2)*hidden, H, W]
    Tensor g = grad_output;
    for (auto it = cv2_ops_.rbegin(); it != cv2_ops_.rend(); ++it) {
        auto bwd = (*it)->backward(g);
        if (!bwd.ok()) {
            return mylib::result<Tensor>::failure(bwd.error(),
                "C2fOperator::backward: cv2 backward 失败: " + bwd.error_string());
        }
        g = std::move(bwd.value());
    }
    // g 现在是 grad_cat，4D [(n+2)*hidden, H, W]

    // 2. 拆分 grad_cat 为 (n+2) 个 [N, hidden, H, W]
    auto grad_chunks = chunk_along_channels(g, n_ + 2);
    std::vector<Tensor> grad_flows;
    grad_flows.reserve(n_ + 2);
    for (auto& gc : grad_chunks) grad_flows.push_back(std::move(gc));

    // 3. 逆序遍历 bottleneck，处理 shortcut 恒等分支梯度
    // flows = [flows[0], flows[1], ..., flows[n+1]]
    // flows[0], flows[1] = chunk 的两半
    // flows[i+2] = bottleneck[i](flows[i+1]) + flows[i+1]  (shortcut)
    //            = bottleneck[i](flows[i+1])              (no shortcut)
    // grad_flows[i+2] 是 flows[i+2] 的梯度；由下游（i+1..n-1）处理累积完整。
    // flows[i+1] 的梯度 = 经 bottleneck 路径反传 g_residual
    //                   + (shortcut 时) 经恒等分支直接等于 grad_flows[i+2]
    for (int i = static_cast<int>(n_) - 1; i >= 0; --i) {
        const Tensor& g_out = grad_flows[i + 2];   // flows[i+2] 的总梯度（下游累积完成）

        // 经 bottleneck 路径反传
        Tensor g_residual = g_out;
        for (auto it = bottleneck_ops_[i].rbegin(); it != bottleneck_ops_[i].rend(); ++it) {
            auto bwd = (*it)->backward(g_residual);
            if (!bwd.ok()) {
                return mylib::result<Tensor>::failure(bwd.error(),
                    "C2fOperator::backward: bottleneck[" + std::to_string(i) + "] backward 失败: "
                    + bwd.error_string());
            }
            g_residual = std::move(bwd.value());
        }
        auto add_bn = grad_flows[i + 1].add(g_residual);
        if (add_bn.ok()) grad_flows[i + 1] = std::move(add_bn.value());

        // shortcut 恒等分支：flows[i+1] 梯度还需累加 grad_flows[i+2]
        if (shortcut_) {
            auto add_id = grad_flows[i + 1].add(g_out);
            if (add_id.ok()) grad_flows[i + 1] = std::move(add_id.value());
        }
    }

    // 4. 合并 grad_flows[0] 和 grad_flows[1] → grad_cv1 [N, out_channels, H, W]
    std::vector<Tensor> merge_grads;
    merge_grads.push_back(std::move(grad_flows[0]));
    merge_grads.push_back(std::move(grad_flows[1]));
    Tensor grad_cv1 = cat_along_channels(merge_grads);

    // 5. cv1 逆序 backward: grad_cv1 → grad_input [N, C_in, H, W]
    Tensor g_cv1 = std::move(grad_cv1);
    for (auto it = cv1_ops_.rbegin(); it != cv1_ops_.rend(); ++it) {
        auto bwd = (*it)->backward(g_cv1);
        if (!bwd.ok()) {
            return mylib::result<Tensor>::failure(bwd.error(),
                "C2fOperator::backward: cv1 backward 失败: " + bwd.error_string());
        }
        g_cv1 = std::move(bwd.value());
    }

    // 6. 梯度 NaN/inf 防护
    sanitize_grad(g_cv1);
    return mylib::result<Tensor>::success(std::move(g_cv1));
}

// ==============================================================================
// type
// ==============================================================================

std::string C2fOperator::type() const { return "c2f"; }

// T-P1A Prologue：递归预热带参子算子（cv1/bottleneck/cv2 内的 Conv2d 等）。
// 子算子均已 add_sub_operator 进 subs_，直接遍历即可覆盖全部带参叶子。
void C2fOperator::warm_prologue_params(LayoutKind layout) {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->warm_prologue_params(layout);
        }
    }
}

// T-P1B Epilogue：递归 flush 子算子 pending 参数梯度（批尾统一读回）
void C2fOperator::flush_param_grads_to_parameters() {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->flush_param_grads_to_parameters();
        }
    }
}

// N3：递归收集 pending 指针（全网一次 multi 下载）
void C2fOperator::collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->collect_pending_param_grads(out);
        }
    }
}

// N3：递归完结（下载结果已就绪）
void C2fOperator::finish_pending_param_grads(bool ok) {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->finish_pending_param_grads(ok);
        }
    }
}

// T-P1B：递归丢弃子算子 pending 参数梯度（GPU 反向失败回退 CPU 前调用，
// 防「部分子算子已 pending + 随后 CPU 再累加」双重累加）
void C2fOperator::clear_pending_param_grads() {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->clear_pending_param_grads();
        }
    }
}

// ==============================================================================
// GPU 快路径：子链 forward_device 委托（分支驻留，零冗余传输）
// 对应 CPU 版 forward（本文件上方）的 GPU 镜像：
//   cv1(conv→bn→silu) → chunk 2 路 → n×(bottleneck + shortcut) → cat → cv2(conv→bn→silu)
// 所用原语：_channel_slice（chunk 拆分 / cat 逐段组装）、_elementwise_add（shortcut）
// ==============================================================================

mylib::result<gpu::ComputeOutput> C2fOperator::forward_device(
    const gpu::ComputeInput& in) {
    // ── C1：每轮前向重置回退判据（**不能**靠 cached_flows_ 做一次性闩锁）──
    // 叶子算子的 GPU 前向在「前层 GPU 共享、无 host 镜像」时会主动清空自身 CPU 反向缓存
    // （`conv2d_operator.cpp:655-661`、`silu_operator.cpp:164-168` 的 else 分支：
    // 本轮不填 cached_input_，以免上轮陈旧数据污染本轮回退/反向）。
    // 因此 sync_cpu_backward_cache_from_gpu 必须在**每一轮**前向之后真正重建；
    // 若保留上轮留下的非空 cached_flows_，sync 的早退（`if (!cached_flows_.empty()) return true;`）
    // 会让第 2 个 batch 起的「回退反向」读到已被清空的叶子缓存 →
    // SiluOperator::backward 报「缺少前向缓存」→ dag_trainer 整个 run() 中止。
    // 走下方 CPU 回退分支时 forward(in.cpu) 会自然重填 cached_flows_，语义不变。
    cached_flows_.clear();
    gpu_forward_valid_ = false;
    auto& ctx = compute::compute_context::instance();
    const bool want_gpu = (compute_device() == compute::compute_device::RHI)
        && ctx.available() && slice_op_ && add_op_
        && !cv1_ops_.empty() && !cv2_ops_.empty() && in_channels_ > 0;
    if (!want_gpu) {
        // 设备=RHI 但 GPU 不可用 / setup 未就绪 / 设备=CPU：本层回退 CPU 前向
        // （入口条件不满足才回退；**子链任一环节失败是整体 failure**，见下方各 dispatch）
        if (!in.has_cpu()) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::unavailable, "C2f GPU 回退缺少 CPU 输入");
        }
        // 静默回退可见化（spec S7 的关键点，Task 4 复审 M1 / 计划台账 :2899）：
        // 本层是在**算子内部**返回 success 的 CPU 结果 ⇒ DAG 层（只看返回的 ComputeOutput 是
        // GPU 还是 CPU）**观察不到**这次回退。若只在 DAG 层埋点，「静默回退可见化」会形式上
        // 完成、实质盲区仍在 ⇒ 可见化必须打在**这条分支**上。
        // 去重按 (算子, 类别) 首次打印 + 累计计数（每层每 batch 都会经过此处）。
        // 子原因逐项判定（首次那条日志里带出来），使「设备=CPU（本就该走 CPU）」与
        // 「设备=RHI 却因 ctx/setup/配置不满足而回退」一眼可分。
        std::string c2f_why;
        if (compute_device() != compute::compute_device::RHI) c2f_why = "设备=CPU（非 RHI，本就该走 CPU）";
        else if (!ctx.available())                        c2f_why = "GPU 上下文不可用";
        else if (!slice_op_ || !add_op_)                  c2f_why = "setup 未就绪（编排子算子缺失）";
        else if (cv1_ops_.empty() || cv2_ops_.empty())    c2f_why = "setup 未就绪（cv1/cv2 子链为空）";
        else if (in_channels_ == 0)                       c2f_why = "通道数未配置（in_channels=0）";
        else                                              c2f_why = "入口条件不满足";
        diagnostics::note_gpu_fallback("c2f", "forward_device 回退 → CPU 前向", c2f_why);
        auto r = forward(in.cpu);
        if (!r.ok()) {
            return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
        }
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::cpu_result(r.value(), in.layout));
    }

    // 设备一致性 + 最少传输：将目标设备下发给真实子链与两个编排子算子
    // （后层自管理传输；这就是「gpu 算子假定前层为 gpu 算子、后传 gpu 数据」的落地）
    auto push_device = [this](OperatorBase* sub) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub)) {
            gop->set_compute_device(compute_device());
        }
    };
    for (auto& sub : subs_) push_device(sub.get());
    push_device(slice_op_.get());
    push_device(add_op_.get());

    // ── 输入形状解析（不得因「输入还在 CPU」而整体回退，见 spec S4 与先例
    //    channel_slice_operator.cpp:109-162 / elementwise_add_operator.cpp:153-242）──
    // 优先级：GPU 张量携带的 4D shape → CPU 张量的 ndim==4 shape → 两者皆无则失败。
    // 输入若不携带 GPU 数据，本层**不自行上传**：直接把原 in 交给 cv1 的
    // GpuOperator::run_gpu_forward，由它完成「前层 CPU → 本层上传一次」。
    std::vector<size_t> shape;
    if (in.has_gpu() && in.gpu.has_shape() && in.gpu.shape().size() == 4) {
        shape.assign(in.gpu.shape().begin(), in.gpu.shape().end());
    } else if (in.has_cpu() && in.cpu.ndim() == 4) {
        shape.assign(in.cpu.shape().begin(), in.cpu.shape().end());
    } else {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument,
            "C2f GPU: 输入缺少 4D shape（GPU 与 CPU 两侧均无法解析 B/C/H/W）");
    }
    if (shape[1] != in_channels_) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument,
            "C2f GPU: 输入通道数与 in_channels 不匹配（" + std::to_string(shape[1])
            + " != " + std::to_string(in_channels_) + "）");
    }
    const size_t B = shape[0];
    const size_t H = shape[2];
    const size_t W = shape[3];
    const size_t h = out_channels_ / 2;   // hidden：setup 已校验 out_channels_ 为偶数
    const size_t HW = H * W;
    if (B == 0 || HW == 0 || h == 0) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, "C2f GPU: 输入尺寸为 0");
    }

    // ── I2：接力处校验子算子确实返回了 GPU 结果 ──
    // 子算子按自身契约允许「GPU 核失败但 in.has_cpu() → 降级返回 CPU 结果」
    // （`conv2d_operator.cpp:926-943`、`silu_operator.cpp:79-96` 的 forward_device；
    // `channel_slice_operator.cpp` 的 forward_device 同理）。此时 `.gpu` 是空张量、
    // cpu 侧数据被丢弃：若默默取 `.gpu` 往下传，下一站只会报 internal_error「无输入数据」，
    // 真正原因（上一级静默降级）在 C2f 层不可见。
    // 错误码取 invalid_argument：这是状态/契约问题，不是分配/调度失败。
    // 返回空串 = 通过；否则为失败消息（断言宏/异常均不使用，统一走 mylib::result）。
    auto relay_gpu_error = [](const gpu::ComputeOutput& out, const std::string& stage) {
        std::string e;
        if (!out.has_gpu()) {
            e = "C2f GPU: " + stage + " 返回 CPU 结果（子算子内部降级）";
        }
        return e;
    };

    // ── cv1: conv → bn → silu → cv1_out [B, out_channels, H, W]（GPU 驻留）──
    // 首个子算子负责「CPU 输入 → 本层上传一次」（GpuOperator::run_gpu_forward）
    auto r0 = cv1_ops_[0]->forward_device(in);
    if (!r0.ok()) return mylib::result<gpu::ComputeOutput>::failure(
        r0.error(), "C2f GPU: cv1 conv 失败: " + r0.message());
    if (auto e = relay_gpu_error(r0.value(), "cv1 conv"); !e.empty()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, e);
    }
    auto r1 = cv1_ops_[1]->forward_device(
        gpu::ComputeInput::from_gpu(r0.value().gpu, r0.value().layout));
    if (!r1.ok()) return mylib::result<gpu::ComputeOutput>::failure(
        r1.error(), "C2f GPU: cv1 bn 失败: " + r1.message());
    if (auto e = relay_gpu_error(r1.value(), "cv1 bn"); !e.empty()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, e);
    }
    auto r2 = cv1_ops_[2]->forward_device(
        gpu::ComputeInput::from_gpu(r1.value().gpu, r1.value().layout));
    if (!r2.ok()) return mylib::result<gpu::ComputeOutput>::failure(
        r2.error(), "C2f GPU: cv1 silu 失败: " + r2.message());
    if (auto e = relay_gpu_error(r2.value(), "cv1 silu"); !e.empty()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, e);
    }
    gpu_cv1_out_ = r2.value();
    gpu_cv1_out_.gpu.set_shape({B, out_channels_, H, W});

    // ── chunk(2)：f0 = 通道 [0, h)，f1 = [h, 2h)（GPU 驻留，各为独立缓冲）──
    gpu_flows_.clear();
    gpu_flows_.resize(n_ + 2);
    {
        slice_op_->set_slice(0, 0, h);
        auto f0 = slice_op_->forward_device(
            gpu::ComputeInput::from_gpu(gpu_cv1_out_.gpu, gpu_cv1_out_.layout));
        if (!f0.ok()) return mylib::result<gpu::ComputeOutput>::failure(
            f0.error(), "C2f GPU: chunk f0 失败: " + f0.message());
        if (auto e = relay_gpu_error(f0.value(), "chunk f0"); !e.empty()) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument, e);
        }
        gpu_flows_[0] = f0.value();
        gpu_flows_[0].gpu.set_shape({B, h, H, W});

        slice_op_->set_slice(h, 0, h);
        auto f1 = slice_op_->forward_device(
            gpu::ComputeInput::from_gpu(gpu_cv1_out_.gpu, gpu_cv1_out_.layout));
        if (!f1.ok()) return mylib::result<gpu::ComputeOutput>::failure(
            f1.error(), "C2f GPU: chunk f1 失败: " + f1.message());
        if (auto e = relay_gpu_error(f1.value(), "chunk f1"); !e.empty()) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument, e);
        }
        gpu_flows_[1] = f1.value();
        gpu_flows_[1].gpu.set_shape({B, h, H, W});
    }

    // ── n 个 Bottleneck：整批处理 flows[i+1]，可选 shortcut（与 CPU 版同构）──
    for (size_t i = 0; i < n_; ++i) {
        const auto& bops = bottleneck_ops_[i];
        gpu::ComputeInput cur = gpu::ComputeInput::from_gpu(
            gpu_flows_[i + 1].gpu, gpu_flows_[i + 1].layout);
        for (size_t k = 0; k < bops.size(); ++k) {
            auto r = bops[k]->forward_device(cur);
            if (!r.ok()) return mylib::result<gpu::ComputeOutput>::failure(
                r.error(), "C2f GPU: bottleneck[" + std::to_string(i) + "] 第"
                + std::to_string(k) + " 子算子失败: " + r.message());
            if (auto e = relay_gpu_error(r.value(), "bottleneck[" + std::to_string(i) + "] 第"
                                                     + std::to_string(k) + " 子算子");
                !e.empty()) {
                return mylib::result<gpu::ComputeOutput>::failure(
                    mylib::error_code::invalid_argument, e);
            }
            cur = gpu::ComputeInput::from_gpu(r.value().gpu, r.value().layout);
        }
        // cur.gpu = bottleneck 结果 t（= silu(bn(conv(silu(bn(conv(f_{i+1}))))))）
        if (shortcut_) {
            // shortcut: f_{i+2} = t + f_{i+1}（逐元素加，结果缓冲由 add 原语新分配）
            std::vector<gpu::ComputeInput> add_in = {
                gpu::ComputeInput::from_gpu(cur.gpu, cur.layout),
                gpu::ComputeInput::from_gpu(gpu_flows_[i + 1].gpu, gpu_flows_[i + 1].layout)
            };
            auto add_r = add_op_->forward_multi_device(add_in);
            if (!add_r.ok()) return mylib::result<gpu::ComputeOutput>::failure(
                add_r.error(), "C2f GPU: bottleneck[" + std::to_string(i)
                + "] shortcut add 失败: " + add_r.message());
            if (auto e = relay_gpu_error(add_r.value(), "bottleneck[" + std::to_string(i)
                                                         + "] shortcut add"); !e.empty()) {
                return mylib::result<gpu::ComputeOutput>::failure(
                    mylib::error_code::invalid_argument, e);
            }
            gpu_flows_[i + 2] = add_r.value();
        } else {
            // 无 shortcut：t 直接成为 f_{i+2}（共享同一 GPU 缓冲，零拷贝）
            gpu::ComputeOutput t;
            t.device = compute::compute_device::RHI;
            t.layout = cur.layout;
            t.gpu = cur.gpu;
            gpu_flows_[i + 2] = std::move(t);
        }
        gpu_flows_[i + 2].gpu.set_shape({B, h, H, W});
    }

    // ── cat：把 f0..f_{n+1} 逐段写入 cat 缓冲的通道区间 [i*h, (i+1)*h) ──
    // copy_into_gpu 是**部分写**（区间外保留原值），故各段偏移必须恰好铺满 [0, (n+2)*h)
    // P2：cat 缓冲存储随流 dtype（与 copy_into_gpu 的 src/dst 一致性守卫同轴；
    // 流 dtype = 链路入口 dtype，OFF 恒 fp32 零变化）
    const size_t cat_c = (n_ + 2) * h;
    if (!ctx.allocate_gpu_tensor(gpu_cat_.gpu, B * cat_c * HW, in.layout,
                                 gpu_flows_[0].gpu.dtype())) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error,
            "C2f GPU: cat 缓冲分配失败: " + ctx.last_error());
    }
    gpu_cat_.device = compute::compute_device::RHI;
    gpu_cat_.layout = in.layout;
    gpu_cat_.gpu.set_shape({B, cat_c, H, W});
    for (size_t i = 0; i < n_ + 2; ++i) {
        auto w = slice_op_->copy_into_gpu(gpu_flows_[i].gpu, gpu_cat_.gpu,
                                          /*src_off=*/0, /*dst_off=*/i * h,
                                          /*count=*/h, /*batch=*/B, /*hw=*/HW);
        if (!w.ok()) return mylib::result<gpu::ComputeOutput>::failure(
            w.error(), "C2f GPU: cat 写入第 " + std::to_string(i) + " 段失败: " + w.message());
    }

    // ── cv2: conv → bn → silu → out [B, out_channels, H, W] ──
    auto c0 = cv2_ops_[0]->forward_device(
        gpu::ComputeInput::from_gpu(gpu_cat_.gpu, gpu_cat_.layout));
    if (!c0.ok()) return mylib::result<gpu::ComputeOutput>::failure(
        c0.error(), "C2f GPU: cv2 conv 失败: " + c0.message());
    if (auto e = relay_gpu_error(c0.value(), "cv2 conv"); !e.empty()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, e);
    }
    auto c1 = cv2_ops_[1]->forward_device(
        gpu::ComputeInput::from_gpu(c0.value().gpu, c0.value().layout));
    if (!c1.ok()) return mylib::result<gpu::ComputeOutput>::failure(
        c1.error(), "C2f GPU: cv2 bn 失败: " + c1.message());
    if (auto e = relay_gpu_error(c1.value(), "cv2 bn"); !e.empty()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, e);
    }
    auto c2 = cv2_ops_[2]->forward_device(
        gpu::ComputeInput::from_gpu(c1.value().gpu, c1.value().layout));
    if (!c2.ok()) return mylib::result<gpu::ComputeOutput>::failure(
        c2.error(), "C2f GPU: cv2 silu 失败: " + c2.message());
    if (auto e = relay_gpu_error(c2.value(), "cv2 silu"); !e.empty()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, e);
    }

    gpu_forward_valid_ = true;
    return c2;
}

// ==============================================================================
// GPU 反向：全 GPU 张量编排（CPU 版 backward 的镜像，spec S5/S7）
//
// 数据流（与上方的 CPU backward 逐段对应）：
//   1. cv2 逆序 backward                : grad_output [B, out, H, W] → grad_cat [B, (n+2)h, H, W]
//   2. `_channel_slice` 拆分            : grad_cat → grad_f[0..n+1]，各 [B, h, H, W]
//   3. for i = n-1 … 0                  : bottleneck[i] 逆序 backward → g_res
//                                          grad_f[i+1] += g_res（`_elementwise_add`）
//                                          shortcut 时 grad_f[i+1] += grad_f[i+2]
//   4. 回填 grad_cv1                    : grad_f[0]/grad_f[1] → [B, out_channels, H, W]
//   5. cv1 逆序 backward                : grad_cv1 → grad_input [B, in_channels, H, W]
//   6. 最终 sanitize（I3）              : 非有限值置 0（对应 CPU 版 sanitize_grad）
//
// 全程不出 GPU（零下载/零上传）；参数梯度仍由各子算子核内下载并累积到 Parameter
// （Optimizer 持 Parameter* 的 CPU 契约，这是唯一必需且不可省的 CPU 边界）。
// ==============================================================================

mylib::result<gpu::GpuTensor> C2fOperator::sanitize_grad_gpu(const gpu::GpuTensor& g) {
    auto& ctx = compute::compute_context::instance();
    const size_t n = g.element_count();
    if (n == 0 || !g.has_gpu_buffer()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "C2f GPU 反向: sanitize 输入无有效 GPU 缓冲");
    }
    // 全零加数按（元素数, 布局, 存储精度)缓存：只分配 + 上传一次。该缓冲只被 bind 为**输入**
    // （descriptor binding 0/1），任何 dispatch 都不写它，故一次上传后恒为全零。
    // 元素数/布局/dtype 变化时重建。
    // P2：dtype 必须与 add 对偶 g 一致（elementwise_add 双操作数守卫同轴）
    if (!gpu_sanitize_zero_.has_gpu_buffer()
        || gpu_sanitize_zero_.element_count() != n
        || gpu_sanitize_zero_.layout() != g.layout()
        || gpu_sanitize_zero_.dtype() != g.dtype()) {
        if (!ctx.allocate_gpu_tensor(gpu_sanitize_zero_, n, g.layout(), g.dtype())) {
            gpu_sanitize_zero_ = gpu::GpuTensor();
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error,
                "C2f GPU 反向: sanitize 全零缓冲分配失败: " + ctx.last_error());
        }
        gpu_sanitize_zero_.set_host(std::vector<float>(n, 0.0f), g.layout());
        // T8-④（MYLIB_V3_C2F_BWD_SANITIZE=1）：批内清零核就地初始化，**不关批、不上传**
        // —— 消除首建（或尺寸/精度变化）那次 end_batch_submit 同步。失败即回退下方原路径。
        bool zero_ok = false;
        if (c2f_bwd_sanitize_enabled()) {
            zero_ok = c2f_fill_zero_gpu(ctx, gpu_sanitize_zero_);
        }
        if (!zero_ok) {
            // T-P2：全零加数首建（或尺寸变化）时关批再传，避免 batch_io_up（c2f_sanitize_zero）
            auto* disp = ctx.dispatcher();
            const bool was_batching = disp && disp->is_batching();
            if (was_batching) disp->end_batch_submit();
            bool ok_up = false;
            {
                diagnostics::upload_site_scope site("c2f_sanitize_zero");
                ok_up = ctx.upload_to_gpu(gpu_sanitize_zero_);
            }
            if (was_batching) disp->begin_batch();
            if (!ok_up) {
                gpu_sanitize_zero_ = gpu::GpuTensor();
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error, "C2f GPU 反向: sanitize 全零缓冲上传失败");
            }
        }
    }
    // g + 0 的逐元素结果 == sanitize(g)（shader 内 isnan/isinf → 0），零下载、零新 shader
    auto r = ElementwiseAddOperator::add_gpu(g, gpu_sanitize_zero_);
    if (!r.ok()) {
        return mylib::result<gpu::GpuTensor>::failure(
            r.error(), "C2f GPU 反向: grad_input sanitize 失败: " + r.message());
    }
    return r;
}

// ==============================================================================
// T8-③ 融合拆分（MYLIB_V3_C2F_BWD_SLICE_FIXED）：grad_cat 的 (n+2) 段一次 dispatch
// 写入各自目标，替代 (n+2) 次 slice_op_->copy_into_gpu：
//   seg0        → dst_cv1 的前半 [0, h)（通道步长 2h、基址 0）
//   seg i (i≥1) → grad_f[i]（通道步长 h、基址 0）
// 读写映射与逐段 copy_into_gpu **逐位一致**（纯拷贝、只写本段、区间外不碰）。
// 门控（调用方已检）：count=(n+2)∈[2,8]、fp32；任一前置/调度失败 ⇒ 返回 failure，
// 由调用方回退逐段原路径（该路径会重写全部段，覆盖融合尝试可能已写出的部分）。
// ==============================================================================
mylib::result<void> C2fOperator::split_grad_cat_fused(
    const gpu::GpuTensor& src, gpu::GpuTensor& dst_cv1,
    std::vector<gpu::GpuTensor>& grad_f, size_t B, size_t h, size_t HW, size_t count) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<void>::failure(
            mylib::error_code::unavailable, "C2f 融合拆分: GPU 上下文不可用");
    }
    if (count < 2 || count > 8 || B == 0 || h == 0 || HW == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "C2f 融合拆分: 参数越界（count 需在 [2,8]，B/h/HW 非 0）");
    }
    if (src.dtype() != gpu::GpuDType::fp32 &&
        !(src.dtype() == gpu::GpuDType::fp16 &&
          ctx.backend() == rhi::backend_type::directx12)) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "C2f 融合拆分: 仅支持 fp32 或 DX12 下的 packed fp16 存储");
    }
    if (!src.has_gpu_buffer() || src.element_count() != B * count * h * HW) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, "C2f 融合拆分: src 缓冲与形状不自洽");
    }
    if (!dst_cv1.has_gpu_buffer() || dst_cv1.element_count() != B * 2 * h * HW
        || dst_cv1.dtype() != src.dtype()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, "C2f 融合拆分: grad_cv1 目标缓冲不自洽");
    }
    for (size_t i = 1; i < count; ++i) {
        if (i >= grad_f.size() || !grad_f[i].has_gpu_buffer()
            || grad_f[i].element_count() != B * h * HW || grad_f[i].dtype() != src.dtype()) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "C2f 融合拆分: grad_f[" + std::to_string(i) + "] 目标缓冲不自洽");
        }
    }

    const size_t total = count * B * h * HW;
    auto* disp = ctx.dispatcher();
    if (!disp) {
        return mylib::result<void>::failure(
            mylib::error_code::unavailable, "C2f 融合拆分: 无可用调度器");
    }
    rhi::compute_shader_config cfg;
    if (src.dtype() == gpu::GpuDType::fp16) {
        // T14：packed half 变体（DX12，纯搬运；与 fp32 版同一映射/同一 push_constants）
        cfg.shader_source = gpu::shaders::k_channel_split_fused_fp16_hlsl;
        cfg.name = "channel_split_fused_fp16";
    } else {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_channel_split_fused_glsl,
            gpu::shaders::k_channel_split_fused_glsl,
            gpu::shaders::k_channel_split_fused_hlsl,
            gpu::shaders::k_channel_split_fused_hlsl,
            "channel_split_fused", ctx.backend() == rhi::backend_type::directx12,
            src.dtype());
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    // [0]=B [1]=C_src=count*h [2]=HW [3]=count [4]=total [5]=h [6..7]=占位（16B 对齐）
    cfg.push_constants = {
        static_cast<uint32_t>(B), static_cast<uint32_t>(count * h),
        static_cast<uint32_t>(HW), static_cast<uint32_t>(count),
        static_cast<uint32_t>(total), static_cast<uint32_t>(h), 0, 0};

    // 根签名按 shader 声明的 u0..u8 全量给出（与 concat 的 9 绑定同型）
    std::vector<rhi::descriptor_binding> bindings;
    bindings.reserve(9);
    for (uint32_t i = 0; i <= 8; ++i) {
        bindings.push_back({i, rhi::descriptor_type::storage_buffer, 1, 0});
    }
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error, "C2f 融合拆分: 着色器设置失败");
    }
    // src 为 const&：bind_buffer 只借用 shared_ptr 地址做描述符写入与保活快照（同文件内写法）
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(src.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &dst_cv1.buffer(), rhi::descriptor_type::storage_buffer);
    for (size_t i = 1; i < count; ++i) {
        disp->bind_buffer(static_cast<uint32_t>(1 + i), &grad_f[i].buffer(),
                          rhi::descriptor_type::storage_buffer);
    }
    // 未用到的 dst 槽绑 dst_cv1（根签名要求全部绑定；shader 只在 seg<count 时写对应槽，
    // 未用槽永不写 —— 绑定同一缓冲不产生额外写，屏障脏登记对它是幂等的）
    for (size_t b = count + 1; b <= 8; ++b) {
        disp->bind_buffer(static_cast<uint32_t>(b), &dst_cv1.buffer(),
                          rhi::descriptor_type::storage_buffer);
    }

    auto dr = disp->dispatch_global(static_cast<uint32_t>(total), 1, 1);
    if (!dr.success) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error, "C2f 融合拆分: 调度失败: " + dr.error_message);
    }
    return mylib::result<void>::success();
}

mylib::result<gpu::GpuTensor> C2fOperator::backward_gpu_tensor(
    const gpu::GpuTensor& grad_output) {
    auto& ctx = compute::compute_context::instance();
    // 前置条件：GPU 上下文 + 编排原语 + 本轮 GPU 前向驻留（反向的唯一输入源）
    if (!ctx.available() || !slice_op_ || !add_op_ || !gpu_forward_valid_) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "C2f GPU 反向不可用（缺 GPU 上下文 / 编排原语 / 本轮前向驻留）");
    }
    if (!grad_output.has_gpu_buffer() || grad_output.element_count() == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "C2f GPU 反向: grad_output 无有效 GPU 缓冲");
    }
    if (!grad_output.has_shape() || grad_output.shape().size() != 4) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "C2f GPU 反向: 梯度缺少 4D shape（无法解析 B/OC/H/W）");
    }
    const size_t B = grad_output.shape()[0];
    const size_t H = grad_output.shape()[2];
    const size_t W = grad_output.shape()[3];
    const size_t h = out_channels_ / 2;   // hidden：setup 已校验 out_channels_ 为偶数
    const size_t HW = H * W;
    // 形状与算子契约交叉校验（错形梯度会静默产出体积/数值都不同的反向结果）
    if (grad_output.shape()[1] != out_channels_) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "C2f GPU 反向: 梯度通道数与 out_channels 不匹配（"
            + std::to_string(grad_output.shape()[1]) + " != " + std::to_string(out_channels_) + "）");
    }
    if (B == 0 || HW == 0 || h == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "C2f GPU 反向: 输入尺寸为 0");
    }
    if (grad_output.element_count() != B * out_channels_ * HW) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "C2f GPU 反向: 梯度元素数与其 4D shape 不一致");
    }

    // ── I2（与 forward_device 对称）：接力处校验子算子确实返回了 GPU 张量 ──
    // backward_gpu_tensor 入口不过 gpu_enabled() 门（见 gpu_operator.h 的约定），若子算子内部
    // 降级返回 CPU 结果而其 .gpu 为空，默默往下传只会让下一站报「无输入数据」这类
    // 与真因（上一级静默降级）无关的错，故在此逐级校验并**点名阶段与序号**。
    // 错误码取 invalid_argument：这是状态/契约问题，不是分配/调度失败。
    // 返回空串 = 通过；否则为失败消息（统一走 mylib::result，不用断言/异常）。
    auto relay_tensor_error = [](const gpu::GpuTensor& t, const std::string& stage) {
        std::string e;
        if (!t.has_gpu_buffer()) {
            e = "C2f GPU 反向: " + stage + " 返回非 GPU 张量（子算子内部降级）";
        }
        return e;
    };
    // `_elementwise_add` 的 forward_multi_device 在「设备 != RHI」时走 CPU 分支并返回 CPU 结果；
    // 那会让 grad_f 累加链静默断在 CPU 侧，故同级别校验其 ComputeOutput。
    auto relay_output_error = [](const gpu::ComputeOutput& out, const std::string& stage) {
        std::string e;
        if (!out.has_gpu()) {
            e = "C2f GPU 反向: " + stage + " 返回 CPU 结果（子算子内部降级）";
        }
        return e;
    };

    // ── T8 归因探针（env MYLIB_C2F_BWD_TRACE=1；缺省关 ⇒ 未设时零行为变化）──
    // 每阶段末关批同步一次（sanitize 首建的关批同法）⇒ 该阶段 wall = 录制 + 本阶段
    // GPU 执行，可把 440.72ms 拆到 cv2/split/bottleneck/merge/cv1/sanitize 六段。
    const int bwd_trace = c2f_bwd_trace_mode();
    auto* trace_disp = bwd_trace ? ctx.dispatcher() : nullptr;
    std::chrono::steady_clock::time_point trace_t0{};
    std::uint64_t trace_d0 = 0;
    if (bwd_trace) {
        trace_t0 = std::chrono::steady_clock::now();
        trace_d0 = trace_disp ? static_cast<std::uint64_t>(trace_disp->dispatch_count()) : 0;
    }
    auto trace_mark = [&](const char* phase) {
        if (!bwd_trace) return;
        const bool was_batching = trace_disp && trace_disp->is_batching();
        if (bwd_trace == 1 && was_batching) {
            trace_disp->end_batch_submit();
            trace_disp->begin_batch();
        }
        const auto t1 = std::chrono::steady_clock::now();
        const std::uint64_t d1 =
            trace_disp ? static_cast<std::uint64_t>(trace_disp->dispatch_count()) : 0;
        std::fprintf(stderr,
                     "[c2f-bwd-trace] B=%llu OC=%llu n=%llu sc=%d phase=%s ms=%.3f disp=%llu\n",
                     static_cast<unsigned long long>(B),
                     static_cast<unsigned long long>(out_channels_),
                     static_cast<unsigned long long>(n_), shortcut_ ? 1 : 0, phase,
                     std::chrono::duration<double, std::milli>(t1 - trace_t0).count(),
                     static_cast<unsigned long long>(d1 - trace_d0));
        std::fflush(stderr);
        trace_t0 = t1;
        trace_d0 = d1;
    };

    // ── 1. cv2 逆序 backward → grad_cat [B, (n+2)h, H, W] ──
    gpu::GpuTensor g = grad_output.share_buffer();

    {
        size_t k = 0;
        for (auto it = cv2_ops_.rbegin(); it != cv2_ops_.rend(); ++it, ++k) {
            auto* gop = dynamic_cast<gpu::GpuOperator*>(it->get());
            if (!gop) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::unavailable,
                    "C2f GPU 反向: cv2 第 " + std::to_string(k) + " 级（" + (*it)->type()
                    + "）不支持 GPU");
            }
            auto r = gop->backward_gpu_tensor(g);
            if (!r.ok()) {
                return mylib::result<gpu::GpuTensor>::failure(
                    r.error(), "C2f GPU 反向: cv2 第 " + std::to_string(k) + " 级（"
                    + (*it)->type() + "）backward 失败: " + r.message());
            }
            if (auto e = relay_tensor_error(r.value(),
                                            "cv2 第 " + std::to_string(k) + " 级（"
                                                + (*it)->type() + "）");
                !e.empty()) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::invalid_argument, e);
            }
            g = r.value().share_buffer();
        }
    }
    // grad_cat：通道维 = (n+2)h（'copy_into_gpu' 要求 src 带 4D shape，见下方拆分段）
    const size_t cat_c = (n_ + 2) * h;
    g.set_shape({B, cat_c, H, W});
    trace_mark("cv2");

    // ── T8 开关（每调用读 getenv；纪律仿 conv2d_operator.cpp:42-67，只认 "0" = 关，
    //    未设/拼写错误一律缺省档；同进程可切 ⇒ --ab-env 奇偶配对 A/B 有效）──
    const bool t8_resident = c2f_bwd_resident_enabled();
    const bool t8_inplace  = c2f_bwd_add_inplace_enabled();
    const bool t8_fused    = c2f_bwd_slice_fixed_enabled();

    // ── 2-pre. grad_cv1 目标缓冲（融合路径的 seg0 要在拆分期就写它，故提前到拆分前）──
    // P2：存储随 c2f 入口梯度 g（copy_into_gpu 的 src/dst 守卫同轴）
    gpu::GpuTensor grad_cv1;
    {
        const size_t cv1_elems = B * out_channels_ * HW;
        if (t8_resident && bwd_grad_cv1_slot_.has_gpu_buffer()
            && bwd_grad_cv1_slot_.element_count() == cv1_elems
            && bwd_grad_cv1_slot_.dtype() == g.dtype()
            && bwd_grad_cv1_slot_.layout() == LayoutKind::image) {
            grad_cv1 = bwd_grad_cv1_slot_.share_buffer();   // 跨调用驻留复用
        } else {
            if (!ctx.allocate_gpu_tensor(grad_cv1, cv1_elems, LayoutKind::image,
                                         g.dtype())) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error,
                    "C2f GPU 反向: grad_cv1 分配失败: " + ctx.last_error());
            }
            if (t8_resident) bwd_grad_cv1_slot_ = grad_cv1.share_buffer();
        }
        grad_cv1.set_shape({B, out_channels_, H, W});
    }

    // ── 2. 拆分 grad_cat 为 (n+2) 份 [B, h, H, W] ──
    // copy_into_gpu 是**部分写**（区间外保留原值），此处 dst 为目标缓冲、dst_off=0、
    // 通道维恰为 h ⇒ 每段都铺满目标通道维，不存在「未覆盖通道保留未定义值」的风险。
    std::vector<gpu::GpuTensor> grad_f(n_ + 2);
    {
        const size_t felems = B * h * HW;
        for (size_t i = 0; i < n_ + 2; ++i) {
            // T8-①：驻留槽复用（形状/元素数/存储精度匹配才复用，否则照旧新分配）
            if (t8_resident && bwd_grad_f_slots_.size() == n_ + 2
                && bwd_grad_f_slots_[i].has_gpu_buffer()
                && bwd_grad_f_slots_[i].element_count() == felems
                && bwd_grad_f_slots_[i].dtype() == g.dtype()
                && bwd_grad_f_slots_[i].layout() == LayoutKind::image) {
                grad_f[i] = bwd_grad_f_slots_[i].share_buffer();
            } else {
                // P2：grad_f 存储随 c2f 入口梯度 g（与 copy_into_gpu 的 src/dst 守卫同轴）
                if (!ctx.allocate_gpu_tensor(grad_f[i], felems, LayoutKind::image,
                                             g.dtype())) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        mylib::error_code::internal_error,
                        "C2f GPU 反向: grad_f[" + std::to_string(i) + "] 分配失败: "
                        + ctx.last_error());
                }
            }
            grad_f[i].set_shape({B, h, H, W});
        }
        if (t8_resident) {
            bwd_grad_f_slots_.resize(n_ + 2);
            for (size_t i = 0; i < n_ + 2; ++i) {
                bwd_grad_f_slots_[i] = grad_f[i].share_buffer();
            }
        }
    }

    // T8-③：融合拆分（1 次 dispatch 写全部段，seg0 直落 grad_cv1 前半）。
    // 门控：开 + count=(n+2)≤8 + fp32，或 T14 起 DX12 下的 packed fp16（同一纯搬运
    // 融合 shader 的 fp16 变体）。GL fp16 无变体 ⇒ 走回退路径，行为同改前。
    // 任一校验/调度失败 ⇒ 打回退台账并**回退逐段原路径**（该路径会重写全部段，
    // 覆盖融合尝试可能已写出的部分，结果与「从没试过融合」一致）。
    bool fused_done = false;
    if (t8_fused && (n_ + 2) <= 8 &&
        (g.dtype() == gpu::GpuDType::fp32 ||
         (g.dtype() == gpu::GpuDType::fp16 &&
          ctx.backend() == rhi::backend_type::directx12 &&
          c2f_fp16_slice_fused_enabled()))) {
        auto fr = split_grad_cat_fused(g, grad_cv1, grad_f, B, h, HW, n_ + 2);
        if (fr.ok()) {
            fused_done = true;
        } else {
            diagnostics::note_gpu_fallback("c2f_split_fused", fr.message());
        }
    }
    if (!fused_done) {
        for (size_t i = 0; i < n_ + 2; ++i) {
            auto w = slice_op_->copy_into_gpu(g, grad_f[i], /*src_off=*/i * h, /*dst_off=*/0,
                                              /*count=*/h, /*batch=*/B, /*hw=*/HW);
            if (!w.ok()) {
                return mylib::result<gpu::GpuTensor>::failure(
                    w.error(), "C2f GPU 反向: grad 拆分第 " + std::to_string(i) + " 段失败: "
                    + w.message());
            }
        }
    }
    trace_mark("split");

    // ── 3. 逆序 bottleneck（shortcut 恒等分支梯度累加，与 CPU 版同构）──
    // flows = [f0, f1, ..., f_{n+1}]；flows[i+2] = bottleneck[i](flows[i+1]) (+ flows[i+1])
    // grad_f[i+2] 是 flows[i+2] 的总梯度（下游累积完成）；flows[i+1] 的梯度 =
    // 经 bottleneck 路径的 g_res +（shortcut 时）恒等分支的 grad_f[i+2]
    for (int i = static_cast<int>(n_) - 1; i >= 0; --i) {
        const size_t ii = static_cast<size_t>(i);
        gpu::GpuTensor g_out = grad_f[ii + 2].share_buffer();

        // 经 bottleneck 路径反传（conv→bn→silu→conv→bn→silu 逆序）
        gpu::GpuTensor g_res = g_out.share_buffer();
        {
            size_t k = 0;
            for (auto it = bottleneck_ops_[ii].rbegin(); it != bottleneck_ops_[ii].rend();
                 ++it, ++k) {
                auto* gop = dynamic_cast<gpu::GpuOperator*>(it->get());
                if (!gop) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        mylib::error_code::unavailable,
                        "C2f GPU 反向: bottleneck[" + std::to_string(ii) + "] 第 "
                        + std::to_string(k) + " 级（" + (*it)->type() + "）不支持 GPU");
                }
                auto r = gop->backward_gpu_tensor(g_res);
                if (!r.ok()) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        r.error(), "C2f GPU 反向: bottleneck[" + std::to_string(ii) + "] 第 "
                        + std::to_string(k) + " 级（" + (*it)->type() + "）backward 失败: "
                        + r.message());
                }
                if (auto e = relay_tensor_error(
                        r.value(), "bottleneck[" + std::to_string(ii) + "] 第 "
                                       + std::to_string(k) + " 级（" + (*it)->type() + "）");
                    !e.empty()) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        mylib::error_code::invalid_argument, e);
                }
                g_res = r.value().share_buffer();
            }
        }
        g_res.set_shape({B, h, H, W});

        // grad_f[i+1] += g_res（T8-② in-place：结果写回 grad_f[i+1] 槽本身，
        // 消除每次新缓冲分配；否则走原路径（结果缓冲新分配，两输入均只被读））
        {
            const std::string stage = "grad_f[" + std::to_string(ii + 1) + "] 累加 bottleneck 梯度";
            if (t8_inplace) {
                auto r = ElementwiseAddOperator::add_gpu(grad_f[ii + 1], g_res,
                                                         grad_f[ii + 1]);
                if (!r.ok()) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        r.error(), "C2f GPU 反向: " + stage + " 失败: " + r.message());
                }
                // 结果已就地写入 grad_f[ii+1]（缓冲不变、形状由 add_gpu 随 a 幂等重设）
            } else {
                std::vector<gpu::ComputeInput> add_in = {
                    gpu::ComputeInput::from_gpu(grad_f[ii + 1], LayoutKind::image),
                    gpu::ComputeInput::from_gpu(g_res, LayoutKind::image)
                };
                auto r = add_op_->forward_multi_device(add_in);
                if (!r.ok()) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        r.error(), "C2f GPU 反向: " + stage + " 失败: " + r.message());
                }
                if (auto e = relay_output_error(r.value(), stage); !e.empty()) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        mylib::error_code::invalid_argument, e);
                }
                grad_f[ii + 1] = r.value().gpu.share_buffer();
                grad_f[ii + 1].set_shape({B, h, H, W});
            }
        }

        // shortcut 恒等分支：flows[i+1] 的梯度还需累加 flows[i+2] 的梯度（即 g_out）
        if (shortcut_) {
            const std::string stage =
                "grad_f[" + std::to_string(ii + 1) + "] 累加恒等分支梯度";
            if (t8_inplace) {
                // dst=grad_f[ii+1]、b=g_out=grad_f[ii+2]：两槽恒不同缓冲（相邻下标），
                // 线程 i 只读写下标 i ⇒ 位级等价于出点分配版
                auto r = ElementwiseAddOperator::add_gpu(grad_f[ii + 1], g_out,
                                                         grad_f[ii + 1]);
                if (!r.ok()) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        r.error(), "C2f GPU 反向: " + stage + " 失败: " + r.message());
                }
            } else {
                std::vector<gpu::ComputeInput> add_in = {
                    gpu::ComputeInput::from_gpu(grad_f[ii + 1], LayoutKind::image),
                    gpu::ComputeInput::from_gpu(g_out, LayoutKind::image)
                };
                auto r = add_op_->forward_multi_device(add_in);
                if (!r.ok()) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        r.error(), "C2f GPU 反向: " + stage + " 失败: " + r.message());
                }
                if (auto e = relay_output_error(r.value(), stage); !e.empty()) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        mylib::error_code::invalid_argument, e);
                }
                grad_f[ii + 1] = r.value().gpu.share_buffer();
                grad_f[ii + 1].set_shape({B, h, H, W});
            }
        }
    }
    trace_mark("bottleneck");

    // ── 4. 合并 → grad_cv1 [B, out_channels, H, W] ──
    // 两段写入的通道区间 [0, h) 与 [h, 2h) 恰好铺满 C_dst = out_channels_ = 2h（同 cat 的约束）
    // grad_cv1 缓冲已在拆分前获取（2-pre）；融合拆分已把 seg0 直落 [0, h)，
    // 此时只需回填 grad_f[1] → [h, 2h)（1 次 dispatch）；否则维持原两段回填。
    if (fused_done) {
        auto w = slice_op_->copy_into_gpu(grad_f[1], grad_cv1, /*src_off=*/0, /*dst_off=*/h,
                                          /*count=*/h, /*batch=*/B, /*hw=*/HW);
        if (!w.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(
                w.error(), "C2f GPU 反向: grad_cv1 回填第 1 段失败: " + w.message());
        }
    } else {
        for (size_t i = 0; i < 2; ++i) {
            auto w = slice_op_->copy_into_gpu(grad_f[i], grad_cv1, /*src_off=*/0,
                                              /*dst_off=*/i * h,
                                              /*count=*/h, /*batch=*/B, /*hw=*/HW);
            if (!w.ok()) {
                return mylib::result<gpu::GpuTensor>::failure(
                    w.error(), "C2f GPU 反向: grad_cv1 回填第 " + std::to_string(i)
                    + " 段失败: " + w.message());
            }
        }
    }
    trace_mark("merge");

    // ── 5. cv1 逆序 backward → grad_input [B, in_channels, H, W] ──
    gpu::GpuTensor gc = grad_cv1.share_buffer();
    {
        size_t k = 0;
        for (auto it = cv1_ops_.rbegin(); it != cv1_ops_.rend(); ++it, ++k) {
            auto* gop = dynamic_cast<gpu::GpuOperator*>(it->get());
            if (!gop) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::unavailable,
                    "C2f GPU 反向: cv1 第 " + std::to_string(k) + " 级（" + (*it)->type()
                    + "）不支持 GPU");
            }
            auto r = gop->backward_gpu_tensor(gc);
            if (!r.ok()) {
                return mylib::result<gpu::GpuTensor>::failure(
                    r.error(), "C2f GPU 反向: cv1 第 " + std::to_string(k) + " 级（"
                    + (*it)->type() + "）backward 失败: " + r.message());
            }
            if (auto e = relay_tensor_error(r.value(),
                                            "cv1 第 " + std::to_string(k) + " 级（"
                                                + (*it)->type() + "）");
                !e.empty()) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::invalid_argument, e);
            }
            gc = r.value().share_buffer();
        }
    }
    trace_mark("cv1");

    // 形状/元素数守卫：grad_input 必须是 [B, in_channels, H, W]（上层据此解析维度）
    if (gc.element_count() != B * in_channels_ * HW) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument,
            "C2f GPU 反向: grad_input 元素数 " + std::to_string(gc.element_count())
            + " 与 [B, in_channels, H, W] = " + std::to_string(B * in_channels_ * HW)
            + " 不一致");
    }

    // ── 6. 最终 sanitize（I3 硬要求）──
    // 对应 CPU 版 backward 末尾的 sanitize_grad(g_cv1)：非有限值置 0。
    // 必须在此补齐 —— `_elementwise_add` 只覆盖 add 累加点，而 grad_f[0]（只经
    // `_channel_slice`）与 cv1 反向链的输出都不经 add。
    auto sg = sanitize_grad_gpu(gc);
    if (!sg.ok()) {
        return mylib::result<gpu::GpuTensor>::failure(
            sg.error(), "C2f GPU 反向: grad_input 最终 sanitize 失败: " + sg.message());
    }
    gpu::GpuTensor grad_input = sg.value().share_buffer();
    grad_input.set_shape({B, in_channels_, H, W});
    trace_mark("sanitize");
    return mylib::result<gpu::GpuTensor>::success(std::move(grad_input));
}

// ==============================================================================
// 回退 CPU backward 前惰性取回：下载驻留 f0..f_{n+1} + 遍历子算子重建 CPU 反向缓存
//
// **契约（C1）**：本函数必须被**每一轮** forward_device 之后重新调用一次，判据由
//   ① forward_device 顶部无条件重置 `cached_flows_.clear(); gpu_forward_valid_ = false;`
//   ② 成功的 GPU 前向末尾置 `gpu_forward_valid_ = true`
// 共同保证。**这里的早退只能命中「本轮前向走的就是 CPU 回退分支」这一种情形**
// （此时 forward(in.cpu) 已填好 cached_flows_ 与叶子 CPU 缓存，无需取回）。
// 绝不能把 `!cached_flows_.empty()` 当成「本轮前向已就绪」的一次性闩锁：叶子算子的 GPU
// 前向会主动清空自身 CPU 反向缓存（conv2d_operator.cpp:655-661 / silu_operator.cpp:164-168），
// 若沿用上轮的 cached_flows_ 早退，第 2 个 batch 起本函数据将 no-op，而叶子缓存是空的 ⇒
// SiluOperator::backward 报「缺少前向缓存」，回退反向整段失败（生产链见 dag_trainer 中止 run()）。
// ==============================================================================

bool C2fOperator::sync_cpu_backward_cache_from_gpu() {
    // 本轮前向就是 CPU 路径（forward(in.cpu) 已填好本层与叶子的 CPU 缓存）→ 无需取回
    if (!cached_flows_.empty()) return true;
    // 本轮未走过 GPU 前向 → 无可取回的驻留缓冲（CPU 回退不安全）
    if (!gpu_forward_valid_ || gpu_flows_.size() != n_ + 2) return false;

    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) return false;

    // 下载分支缓冲 f0..f_{n+1}，重建本层 backward 的「前向已执行」判据
    // （CPU backward 只判 cached_flows_ 非空；数值仍由梯度链重算）
    std::vector<Tensor> flows;
    flows.reserve(gpu_flows_.size());
    for (auto& co : gpu_flows_) {
        if (!co.has_gpu()) return false;
        gpu::GpuTensor copy = co.gpu.share_buffer();   // 共享 GPU buffer，不拷贝 host
        if (!copy.has_shape() || copy.shape().empty()) return false;
        if (!ctx.download_from_gpu(copy)) return false;
        Tensor t(copy.shape());
        if (t.size() != copy.host_data().size()) return false;   // 长度守卫：形状与数据必须一致
        std::copy(copy.host_data().begin(), copy.host_data().end(), t.data());
        flows.push_back(std::move(t));
    }

    // 子算子 CPU 反向缓存重建：各子算子从自身 GPU 输入缓存惰性下载
    // （conv 重建 cached_input_/cached_col_，bn 从驻留统计重建 xhat/inv_std，silu 重建 sigmoid）
    for (auto& sub : subs_) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            if (!gop->sync_cpu_backward_cache_from_gpu()) return false;
        }
    }

    cached_flows_ = std::move(flows);
    return true;
}

// ==============================================================================
} // namespace AI::neural_network::operators
