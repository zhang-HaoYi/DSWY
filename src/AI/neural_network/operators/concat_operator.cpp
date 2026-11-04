// concat_operator.cpp - 通道拼接算子实现
// 实现 ConcatOperator 的前向传播、反向传播和注册
//
// 支持沿指定维度拼接多个输入张量
//
// 实现说明：
// - forward_multi 沿 dim 拼接多个输入张量
// - backward_multi 按原尺寸沿 dim split 梯度
// - 无训练参数，parameters() 返回空
// - 全程 mylib::result，不抛异常

#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/core/intraop_parallel.h"
// T4c：算子内并行宽度由「负载/规模感知决策器」给出（decide_intraop/run_intraop_decided/
// note_intraop_decision），取代旧的静态元素阈值
#include "AI/neural_network/core/intraop_scheduler.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "AI/neural_network/gpu/shaders/concat_shader.h"
// intra-op 提示（core::intraop_subtasks，线程局部）
#include "AI/neural_network/core/gemm.h"
// P2：fp16/fp32 变体三轴选择（name 独立纪律收口）
#include "AI/neural_network/gpu/shaders/fp16_select.h"
#include "mylib/result.hpp"

#include <cstring>
#include <sstream>
#include <vector>
#include <algorithm>
#include <numeric>

namespace AI::neural_network::operators {

namespace {

// ==============================================================================
// T4b：concat 算子内多线程内核（按输出行切分）
// ==============================================================================
//
// 切分方式：把输出按「行」展开 —— 一行 = 在拼接维 dim 上取定一个 (p, d) 之后的一整段
// 连续 suffix 个元素（suffix = dim 之后各维乘积；p = dim 之前各维的扁平下标）。
// 输出行数 rows = prefix * total_dim。块 = 一段连续输出行；块内逐行做**一次 memcpy**：
//   输入 i 的起点 = (p * dim_size[i] + d) * suffix，输出起点 = r * suffix。
// 行与行在输出上互不重叠（本来就是逐切片复制），块间因此没有任何共享写。
//
// 累加顺序：concat 是纯搬运、**没有任何归约**——每个输出字节都只来自唯一一个输入元素，
// memcpy 与原逐元素 `=` 赋值的字节完全相同 ⇒ 与单线程**逐位一致**（比 ≤1e-5 更强）。
// 不变量：维度校验/缓存更新（cached_input_shape_ / cached_split_sizes_）仍全部在
// 派发前完成（单线程语义），块体只写输出缓冲，不碰算子成员。
//
// 池任务上下文（`runtime::in_pool_task()`）：块执行器检测到即退化为单线程内联执行并
// 计入 `intraop_op_stats::fallback_in_pool`；绝不「提交 + 同步等待」（死锁防护）。
//
// 线程局部 intra-op 提示：concat 不调 gemm，但块体仍以 block_hint=0 显式置位
// （与 conv2d/pooling 同口径），保证「块内不再派生并行」这条不变量在三类算子上一致。

// T4c：旧的静态阈值 `kConcatMinElemsPerBlock = 16384`（每块至少 16384 个输出元素）已
// 删除——它只看形状、不看负载与实测开销，@160 下 suffix一大就切出「每块几 µs」的碎片块
// （纯 memcpy 的块根本压不过派发/收割开销），是单帧延迟净退步的根因之一。切块数现由
// `core::decide_intraop` 给出：
//   归一化工作量 work_units = 输出元素数（纯搬运，一次 copy 一个 float）；
//   可切分单元 total_units  = 输出行数 prefix*total_dim（切分方式仍按输出行，逐位同源）。
// 见 core/intraop_scheduler.h 与 docs/开发手册/ai/neural_network/core/intraop_scheduler.md。

struct ConcatRowBlockCtx {
    std::vector<const float*> src;      ///< 每个输入的只读基址
    std::vector<long long> off;         ///< 每个输入在 dim 维上的输出起始偏移（累积）
    std::vector<long long> dim_size;    ///< 每个输入在 dim 维上的大小
    float* out = nullptr;               ///< 输出基址
    long long suffix = 1;               ///< dim 之后各维的元素数（一行的长度）
    long long total_dim = 0;            ///< 拼接后 dim 维总长
    long long rows = 0;                 ///< 输出行数 = prefix * total_dim
    int blocks = 1;                     ///< 本次切分的块数
};

// 单行：定位来源输入与偏移后整段 memcpy
void concat_row(const ConcatRowBlockCtx& c, long long r) {
    const long long p = r / c.total_dim;
    const long long rem = r % c.total_dim;
    // 定位输入 i（输入个数通常 2~8，线性扫描比二分更快且无分支预测代价）
    size_t i = 0;
    for (; i + 1 < c.dim_size.size(); ++i) {
        if (rem < c.off[i] + c.dim_size[i]) break;
    }
    const long long d = rem - c.off[i];
    const long long in_start = (p * c.dim_size[i] + d) * c.suffix;
    const long long out_start = r * c.suffix;
    std::memcpy(c.out + static_cast<size_t>(out_start),
                c.src[i] + static_cast<size_t>(in_start),
                static_cast<size_t>(c.suffix) * sizeof(float));
}

// 块体：块号区间 [begin, end) → 行区间（按块号均分 rows，末块吃余数）
void concat_row_block(void* raw, int begin, int end) {
    auto& c = *static_cast<ConcatRowBlockCtx*>(raw);
    for (int b = begin; b < end; ++b) {
        const long long r0 = c.rows * b / c.blocks;
        const long long r1 = c.rows * (b + 1) / c.blocks;
        for (long long r = r0; r < r1; ++r) concat_row(c, r);
    }
}

} // namespace

// ==============================================================================
// 构造函数
// ==============================================================================

ConcatOperator::ConcatOperator()
    : dim_(1) {}

ConcatOperator::ConcatOperator(int dim)
    : dim_(dim) {}

// ==============================================================================
// 参数访问
// ==============================================================================

const std::vector<Parameter*>& ConcatOperator::parameters() {
    return parameters_;
}

std::string ConcatOperator::type() const {
    return "concat";
}

// ==============================================================================
// 序列化 / 反序列化
// ==============================================================================

mylib::result<std::string> ConcatOperator::serialize() const {
    std::ostringstream oss;
    oss << "{\"dim\":" << dim_ << "}";
    return mylib::result<std::string>::success(oss.str());
}

mylib::result<void> ConcatOperator::deserialize(const std::string& data) {
    // 简单解析 dim 字段
    auto pos = data.find("\"dim\"");
    if (pos != std::string::npos) {
        auto colon = data.find(':', pos);
        if (colon != std::string::npos) {
            // 跳过空白
            auto start = colon + 1;
            while (start < data.size() && data[start] == ' ') ++start;
            // 读取数字
            std::string num;
            while (start < data.size() && (std::isdigit(data[start]) || data[start] == '-')) {
                num += data[start++];
            }
            if (!num.empty()) {
                dim_ = std::stoi(num);
            }
        }
    }
    return mylib::result<void>::success();
}

// ==============================================================================
// 前向传播
// ==============================================================================

mylib::result<Tensor> ConcatOperator::forward(const Tensor& input) {
    // 兼容接口：仅返回输入本身（单输入时 concat 无意义）
    cached_input_shape_ = input.shape();
    cached_split_sizes_ = {input.dim(dim_)};
    return mylib::result<Tensor>::success(input);
}

mylib::result<Tensor> ConcatOperator::forward_multi(const std::vector<Tensor>& inputs) {
    if (inputs.empty()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "concat forward_multi: 输入列表为空");
    }

    if (inputs.size() == 1) {
        cached_input_shape_ = inputs[0].shape();
        cached_split_sizes_ = {inputs[0].dim(dim_)};
        return mylib::result<Tensor>::success(inputs[0]);
    }

    // 验证所有输入的形状（除 dim 维外必须相同）
    const auto& ref_shape = inputs[0].shape();
    if (dim_ < 0 || static_cast<size_t>(dim_) >= ref_shape.size()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "concat forward_multi: dim 超出维度范围");
    }

    for (size_t i = 1; i < inputs.size(); ++i) {
        if (inputs[i].ndim() != ref_shape.size()) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "concat forward_multi: 输入维度数不一致");
        }
        for (size_t d = 0; d < ref_shape.size(); ++d) {
            if (d != static_cast<size_t>(dim_) && inputs[i].dim(d) != ref_shape[d]) {
                return mylib::result<Tensor>::failure(
                    mylib::error_code::invalid_argument,
                    "concat forward_multi: 输入形状在非拼接维度上不一致");
            }
        }
    }

    // 缓存信息（用于 backward）
    cached_input_shape_ = ref_shape;
    cached_split_sizes_.clear();
    for (const auto& inp : inputs) {
        cached_split_sizes_.push_back(inp.dim(dim_));
    }

    // 计算输出形状
    std::vector<size_t> out_shape = ref_shape;
    size_t total_dim = 0;
    for (const auto& sz : cached_split_sizes_) {
        total_dim += sz;
    }
    out_shape[dim_] = total_dim;

    // 计算 dim 维之前的元素数（前缀乘积）
    size_t prefix = 1;
    for (int d = 0; d < dim_; ++d) {
        prefix *= ref_shape[d];
    }

    // 计算 dim 维之后的元素数（后缀乘积）
    size_t suffix = 1;
    for (size_t d = static_cast<size_t>(dim_) + 1; d < ref_shape.size(); ++d) {
        suffix *= ref_shape[d];
    }

    // 创建输出张量
    Tensor output(out_shape);

    // ── T4c：算子内并行宽度由「负载/规模感知决策器」给出（按输出行切分；论证见
    //    本文件「concat 算子内多线程内核」段）。提示 <= 1（缺省 0 = V1 / 训练链 /
    //    num_subtasks 缺省 0）时**整段不询问决策器**，直接走下面的原单线程逐元素
    //    复制，零开销、零行为变化（C1）。blocks >= 2 才切块并行（块内 block_hint=0），
    //    blocks == 1 则记账后走原单线程路径 ──
    const long long out_rows = static_cast<long long>(prefix) * static_cast<long long>(total_dim);
    core::intraop_decision sched;
    {
        const int hint = static_cast<int>(core::intraop_subtasks());
        if (hint > 1) {
            core::intraop_work_desc wd;
            wd.kind = core::intraop_op_kind::concat;
            // 归一化工作量 = 输出元素数 = 输出行数 × suffix（每行一次整段 memcpy）
            wd.work_units = out_rows * static_cast<long long>(suffix);
            wd.total_units = out_rows;
            wd.hint = hint;
            sched = core::decide_intraop(wd);
        }
    }
    const int row_blocks = sched.blocks;

    if (row_blocks >= 2) {
        ConcatRowBlockCtx ctx;
        ctx.out = output.data();
        ctx.suffix = static_cast<long long>(suffix);
        ctx.total_dim = static_cast<long long>(total_dim);
        ctx.rows = out_rows;
        ctx.blocks = row_blocks;
        ctx.src.resize(inputs.size());
        ctx.off.resize(inputs.size());
        ctx.dim_size.resize(inputs.size());
        long long acc = 0;
        for (size_t i = 0; i < inputs.size(); ++i) {
            ctx.src[i] = inputs[i].data();
            ctx.off[i] = acc;
            ctx.dim_size[i] = static_cast<long long>(cached_split_sizes_[i]);
            acc += ctx.dim_size[i];
        }
        core::run_intraop_decided(sched, /*block_hint=*/0, &concat_row_block, &ctx);
        return mylib::result<Tensor>::success(std::move(output));
    }

    core::note_intraop_decision(sched);   // 拒绝路径记账（hint <= 1 时 sched 保持缺省、不计）
    // T4c：单线程成本采样（hint>1 才计时；V1 零开销）——决策器算真加速比的唯一来源
    core::intraop_serial_timer serial_time(sched);

    // 拼接数据：逐 "切片" 复制
    // 对于每个前缀索引 p 和每个后缀索引 s，
    // 将每个输入在 dim 维上的数据复制到输出的对应位置
    size_t out_offset = 0;
    for (size_t i = 0; i < inputs.size(); ++i) {
        size_t dim_size = cached_split_sizes_[i];
        for (size_t p = 0; p < prefix; ++p) {
            for (size_t d = 0; d < dim_size; ++d) {
                for (size_t s = 0; s < suffix; ++s) {
                    size_t in_idx = p * dim_size * suffix + d * suffix + s;
                    size_t out_idx = p * total_dim * suffix + out_offset * suffix + d * suffix + s;
                    output.data()[out_idx] = inputs[i].data()[in_idx];
                }
            }
        }
        out_offset += dim_size;
    }

    return mylib::result<Tensor>::success(std::move(output));
}

// ==============================================================================
// 反向传播
// ==============================================================================

mylib::result<Tensor> ConcatOperator::backward(const Tensor& grad_output) {
    // 兼容接口：返回整个梯度（单输入时 split 无意义）
    return mylib::result<Tensor>::success(grad_output);
}

mylib::result<std::vector<Tensor>> ConcatOperator::backward_multi(const Tensor& grad_output) {
    if (cached_split_sizes_.empty() || cached_input_shape_.empty()) {
        return mylib::result<std::vector<Tensor>>::failure(
            mylib::error_code::invalid_argument,
            "concat backward_multi: 未找到前向缓存，请先调用 forward_multi");
    }

    // 计算 dim 维之前的元素数（前缀乘积）
    size_t prefix = 1;
    for (int d = 0; d < dim_; ++d) {
        prefix *= cached_input_shape_[d];
    }

    // 计算 dim 维之后的元素数（后缀乘积）
    size_t suffix = 1;
    for (size_t d = static_cast<size_t>(dim_) + 1; d < cached_input_shape_.size(); ++d) {
        suffix *= cached_input_shape_[d];
    }

    // 计算总 dim 大小
    size_t total_dim = 0;
    for (const auto& sz : cached_split_sizes_) {
        total_dim += sz;
    }

    // 沿 dim split 梯度
    std::vector<Tensor> grads;
    size_t offset = 0;
    for (size_t i = 0; i < cached_split_sizes_.size(); ++i) {
        size_t dim_size = cached_split_sizes_[i];

        // 构造第 i 个输入的形状
        std::vector<size_t> inp_shape = cached_input_shape_;
        inp_shape[dim_] = dim_size;
        Tensor grad_inp(inp_shape);

        for (size_t p = 0; p < prefix; ++p) {
            for (size_t d = 0; d < dim_size; ++d) {
                for (size_t s = 0; s < suffix; ++s) {
                    size_t out_idx = p * total_dim * suffix + offset * suffix + d * suffix + s;
                    size_t in_idx = p * dim_size * suffix + d * suffix + s;
                    grad_inp.data()[in_idx] = grad_output.data()[out_idx];
                }
            }
        }

        grads.push_back(std::move(grad_inp));
        offset += dim_size;
    }

    return mylib::result<std::vector<Tensor>>::success(std::move(grads));
}

// ==============================================================================
// GPU 多输出常驻反向：把输出梯度按前向同一 [p][c][s] 分解拆回各输入 GPU 梯度
// 前向的精确逆：单次 dispatch，写侧变多输出（binding 0..7=各输入梯度，8=传入梯度）
// 成功返回的各 GpuTensor 已持 GPU 缓冲、不下载；失败（守卫/分配/dispatch）返回
// failure，已分配的部分输出随局部 vector 析构自然释放（无 pending）。
// ==============================================================================

mylib::result<std::vector<gpu::GpuTensor>>
ConcatOperator::backward_gpu_multi_tensor(const gpu::GpuTensor& grad_output) {
    // ── 守卫（前缀 "Concat backward"）──
    auto& ctx = compute::compute_context::instance();
    // 1. GPU 上下文不可用
    if (!ctx.available()) {
        return mylib::result<std::vector<gpu::GpuTensor>>::failure(
            mylib::error_code::unavailable, "Concat backward: GPU 上下文不可用");
    }
    // 2. 传入梯度必须持 GPU 缓冲且非空
    const size_t n = grad_output.element_count();
    if (!grad_output.has_gpu_buffer() || n == 0) {
        return mylib::result<std::vector<gpu::GpuTensor>>::failure(
            mylib::error_code::invalid_argument,
            "Concat backward: grad_output 未持 GPU 缓冲或元素数为 0");
    }
    // 3. 前向缓存缺失（对齐 CPU backward_multi 的同名守卫）
    if (cached_split_sizes_.empty() || cached_input_shape_.empty()) {
        return mylib::result<std::vector<gpu::GpuTensor>>::failure(
            mylib::error_code::invalid_argument,
            "Concat backward: 未找到前向缓存，请先调用 forward_multi");
    }
    // 4. 输入数约束（对齐前向 ≤8 约束；cached_split_sizes_.size() 非空故 ≥1）
    const size_t n_inputs = cached_split_sizes_.size();
    if (n_inputs == 0 || n_inputs > 8) {
        return mylib::result<std::vector<gpu::GpuTensor>>::failure(
            mylib::error_code::invalid_argument,
            "Concat backward: 输入数超出 GPU 路径约束（1..8）");
    }
    // 5. dim 越界 / 元素数自洽：total_dim=Σds、total_elems=prefix*total_dim*suffix 必须 == n
    if (dim_ < 0 || static_cast<size_t>(dim_) >= cached_input_shape_.size()) {
        return mylib::result<std::vector<gpu::GpuTensor>>::failure(
            mylib::error_code::invalid_argument, "Concat backward: dim 超出维度范围");
    }
    size_t prefix = 1;
    for (int d = 0; d < dim_; ++d) prefix *= cached_input_shape_[d];
    size_t suffix = 1;
    for (size_t d = static_cast<size_t>(dim_) + 1; d < cached_input_shape_.size(); ++d) {
        suffix *= cached_input_shape_[d];
    }
    size_t total_dim = 0;
    for (const auto& sz : cached_split_sizes_) total_dim += sz;
    const size_t total_elems = prefix * total_dim * suffix;
    if (total_elems != n) {
        return mylib::result<std::vector<gpu::GpuTensor>>::failure(
            mylib::error_code::invalid_argument,
            "Concat backward: 梯度元素数与前向缓存形状不自洽");
    }

    // ── 分配各输入的梯度输出（6. dtype 统一随 grad_output）──
    const gpu::GpuDType dt = grad_output.dtype();
    std::vector<gpu::GpuTensor> outs;
    outs.reserve(n_inputs);
    for (size_t i = 0; i < n_inputs; ++i) {
        const size_t ds = cached_split_sizes_[i];
        gpu::GpuTensor g;
        if (!ctx.allocate_gpu_tensor(g, prefix * ds * suffix, LayoutKind::image, dt)) {
            return mylib::result<std::vector<gpu::GpuTensor>>::failure(
                mylib::error_code::internal_error,
                "Concat backward: 第 " + std::to_string(i) + " 份梯度分配失败");
        }
        std::vector<size_t> inp_shape = cached_input_shape_;
        inp_shape[dim_] = ds;
        g.set_shape(inp_shape);
        outs.push_back(std::move(g));
    }

    // ── 一次 dispatch（与前向对称）──
    auto* disp = ctx.dispatcher();
    if (!disp) {
        return mylib::result<std::vector<gpu::GpuTensor>>::failure(
            mylib::error_code::unavailable, "Concat backward: 无 GPU 调度器");
    }
    rhi::compute_shader_config cfg;
    {
        // 基名沿用后端分名旧约定（shader 缓存键只认 name），fp16 变体再加后缀；
        // "concat_backward_*" 与前向 "concat_forward_*" 独立，勿混
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_concat_backward_glsl,
            gpu::shaders::k_concat_backward_fp16_glsl,
            gpu::shaders::k_concat_backward_hlsl,
            gpu::shaders::k_concat_backward_fp16_hlsl,
            (ctx.backend() == rhi::backend_type::directx12)
                ? "concat_backward_hlsl" : "concat_backward_gl",
            ctx.backend() == rhi::backend_type::directx12, dt);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    // push_constants 与前向同布局：total_dim 宿主算好（见 shader 注释）
    const uint32_t total_dim_u = static_cast<uint32_t>(total_dim);
    const uint32_t total_elems_u = static_cast<uint32_t>(total_elems);
    const uint32_t suffix_u = static_cast<uint32_t>(suffix);
    cfg.push_constants = {
        total_elems_u,                          // [0]（grad 元素数）
        static_cast<uint32_t>(n_inputs),        // [1]
        total_dim_u,                            // [2]
        suffix_u,                               // [3]
        // [4..11]：dim_sizes[0..7]
        static_cast<uint32_t>(cached_split_sizes_[0]),
        n_inputs > 1 ? static_cast<uint32_t>(cached_split_sizes_[1]) : 0,
        n_inputs > 2 ? static_cast<uint32_t>(cached_split_sizes_[2]) : 0,
        n_inputs > 3 ? static_cast<uint32_t>(cached_split_sizes_[3]) : 0,
        n_inputs > 4 ? static_cast<uint32_t>(cached_split_sizes_[4]) : 0,
        n_inputs > 5 ? static_cast<uint32_t>(cached_split_sizes_[5]) : 0,
        n_inputs > 6 ? static_cast<uint32_t>(cached_split_sizes_[6]) : 0,
        n_inputs > 7 ? static_cast<uint32_t>(cached_split_sizes_[7]) : 0
    };

    // 描述符绑定：0-7=各输入梯度输出, 8=传入梯度
    std::vector<rhi::descriptor_binding> bindings;
    for (int i = 0; i < 8; ++i) {
        bindings.push_back({static_cast<uint32_t>(i), rhi::descriptor_type::storage_buffer, 1, 0});
    }
    bindings.push_back({8, rhi::descriptor_type::storage_buffer, 1, 0});

    if (!disp->set_shader(cfg)) {
        return mylib::result<std::vector<gpu::GpuTensor>>::failure(
            mylib::error_code::internal_error, "Concat backward: 设置着色器失败");
    }
    if (!disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<std::vector<gpu::GpuTensor>>::failure(
            mylib::error_code::internal_error, "Concat backward: 创建描述符集失败");
    }

    // 绑定输出梯度（未用的槽位绑到 grad 缓冲本体，避免 validation error——与前向
    // 「未用输入绑输出」同型纪律）
    for (int i = 0; i < 8; ++i) {
        if (i < static_cast<int>(n_inputs)) {
            disp->bind_buffer(static_cast<uint32_t>(i),
                &outs[i].buffer(), rhi::descriptor_type::storage_buffer);
        } else {
            disp->bind_buffer(static_cast<uint32_t>(i),
                &const_cast<std::shared_ptr<rhi::buffer>&>(grad_output.buffer()),
                rhi::descriptor_type::storage_buffer);
        }
    }
    disp->bind_buffer(8,
        &const_cast<std::shared_ptr<rhi::buffer>&>(grad_output.buffer()),
        rhi::descriptor_type::storage_buffer);

    // dispatch：组数 = grad 元素数（每线程一个梯度元素）
    auto dr = disp->dispatch_global(total_elems_u, 1, 1);
    if (!dr.success) {
        return mylib::result<std::vector<gpu::GpuTensor>>::failure(
            mylib::error_code::internal_error,
            "Concat backward: dispatch 失败: " + dr.error_message);
    }

    // 成功：返回各 GPU 梯度（不下载）
    return mylib::result<std::vector<gpu::GpuTensor>>::success(std::move(outs));
}

// ==============================================================================
// GPU 多输入前向：使用 concat shader 保持 GPU 零传输拼接
// ==============================================================================

mylib::result<gpu::ComputeOutput>
ConcatOperator::forward_multi_device(const std::vector<gpu::ComputeInput>& inputs) {
    if (inputs.empty()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument,
            "concat forward_multi_device: 输入列表为空");
    }

    auto& ctx = compute::compute_context::instance();

    // CPU 回退的**唯一出口**（两处进入）：
    //   ① 非全 GPU / 输入超过 8 个 / GPU 上下文不可用；
    //   ② dim_sizes 收集遇到「既无可用 shape 又无法推断维长」的输入（见下方 M3 说明）。
    // 抽成 lambda 而非复制代码块，保证两条进入路径的回退语义**逐字相同**。
    // T-P3-2：回退记入台账（全 GPU 输入仍落 CPU 时尤其重要 —— 静默 CPU 回退可见化）。
    auto cpu_fallback = [&]() -> mylib::result<gpu::ComputeOutput> {
        {
            bool any_gpu = false;
            for (auto& in : inputs) {
                if (in.has_gpu()) { any_gpu = true; break; }
            }
            diagnostics::note_gpu_fallback(
                "concat",
                any_gpu ? "forward_multi_device 含 GPU 输入 → CPU 回退（将触发下载）"
                        : "forward_multi_device → CPU 回退");
        }
        std::vector<Tensor> cpu_inputs;
        cpu_inputs.reserve(inputs.size());
        for (auto& in : inputs) {
            if (in.has_cpu()) {
                cpu_inputs.push_back(in.cpu);
            } else if (in.has_gpu()) {
                gpu::GpuTensor copy = in.gpu.share_buffer();
                if (!ctx.download_from_gpu(copy)) {
                    return mylib::result<gpu::ComputeOutput>::failure(
                        mylib::error_code::internal_error, "concat forward_multi_device: GPU 输入下载失败");
                }
                Tensor t;
                if (copy.has_shape() && !copy.shape().empty()) {
                    t = Tensor(copy.shape());
                    std::copy(copy.host_data().begin(), copy.host_data().end(), t.data());
                } else {
                    t = Tensor({copy.host_data().size()});
                    std::copy(copy.host_data().begin(), copy.host_data().end(), t.data());
                }
                cpu_inputs.push_back(std::move(t));
            } else {
                return mylib::result<gpu::ComputeOutput>::failure(
                    mylib::error_code::invalid_argument, "concat forward_multi_device: 输入无数据");
            }
        }
        auto r = forward_multi(cpu_inputs);
        if (!r.ok()) {
            return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
        }
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::cpu_result(r.value(), inputs[0].layout));
    };

    // 检查所有输入是否都在 GPU 上（全 GPU 走 shader 路径）
    bool all_gpu = true;
    for (auto& in : inputs) {
        if (!in.has_gpu()) { all_gpu = false; break; }
    }

    // 不超过 8 个输入才能走 GPU 路径
    if (!all_gpu || inputs.size() > 8 || !ctx.available()) {
        return cpu_fallback();
    }

    // ── GPU shader 路径 ──
    // 从 GpuTensor 的 shape 获取（如果有的话）
    std::vector<size_t> first_shape;
    if (inputs[0].gpu.has_shape()) {
        first_shape = inputs[0].gpu.shape();
    } else if (inputs[0].cpu.ndim() > 0) {
        first_shape = inputs[0].cpu.shape();
    }

    if (first_shape.empty() || dim_ < 0 || static_cast<size_t>(dim_) >= first_shape.size()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, "concat forward_multi_device: 形状信息不足");
    }

    // 计算 prefix / suffix
    size_t prefix = 1;
    for (int d = 0; d < dim_; ++d) prefix *= first_shape[d];
    size_t suffix = 1;
    for (size_t d = static_cast<size_t>(dim_) + 1; d < first_shape.size(); ++d) suffix *= first_shape[d];

    // 收集各输入在 concat 维度的大小
    //
    // ⚠️ 这里**不允许**「部分收集」（旧实现的缺陷）：旧式在 i≥1 的输入既无 shape 又无
    // host 镜像时只 `break`，于是 dim_sizes 比 inputs.size() 短一截、缺失槽位被下面的
    // push constant 打包补 0 ⇒ 该输入的整个数据段被**静默丢弃**（而 total_dim /
    // total_elems / 输出 shape 三者自洽，既不回退也不报错）。现改为：
    //   能取形状 ⇒ 用 shape；取不到 ⇒ 按 prefix*suffix 反推维长（与宿主既有的
    //   host 镜像反推同一条推断式）；**连元素数都不可用/不自洽 ⇒ 走 CPU 回退（同一出口）**。
    std::vector<uint32_t> dim_sizes;
    dim_sizes.reserve(inputs.size());
    bool dim_sizes_ok = true;
    for (auto& in : inputs) {
        // ⚠️ P2b：**非拼接维度一致性校验必须在这里**（已拿到每个输入形状的位置）拦下。
        // WHY：GPU 核只按宿主给出的 `prefix`/`suffix`/`dim_sizes` 定位源元素，而
        //   `prefix`/`suffix`/输出尺寸**一律取自 inputs[0]**，与其余输入的实际元素数无关。
        //   例：in0 [1,4,6,6]（suffix=36）配 in1 [1,4,5,5]（仅 100 元素）⇒ 核内对 in1 取到
        //   `src` 最大 `(0*4+3)*36+35 = 143 > 99` ⇒ **越界读 44 个元素**（未定义数据），
        //   算子却仍返回 success、输出仍在 GPU。⇒ 与「非全 GPU」同归口走 CPU 回退，
        //   由 CPU 前向给出响亮的形状错误（`forward_multi` 的「非拼接维度上不一致」）。
        // 形状**来源**与上面首输入的解析同源（M-1，P2b 质量门修复轮）：`gpu.shape()`
        //   缺失时回退 `cpu.shape()` —— 非首输入的 cpu 形状此前已被解析却从未被本守卫
        //   使用（信息其实可用）。两边都无形状信息（既无 gpu 也无 cpu 形状）的输入仍按
        //   原样**跳过**：它走下面的元素数反推路径，核内上界恒为 `total-1`，
        //   结构上不越界（其不自洽由反推的不整除分支拦下）。
        const std::vector<size_t>* eff_shape = nullptr;
        if (in.gpu.has_shape()) {
            eff_shape = &in.gpu.shape();
        } else if (in.cpu.ndim() > 0) {
            eff_shape = &in.cpu.shape();
        }
        if (eff_shape != nullptr) {
            const auto& shp = *eff_shape;
            if (shp.size() != first_shape.size()) {
                // rank 不同（CPU 路径会报「输入维度数不一致」）
                return cpu_fallback();
            }
            for (size_t d = 0; d < shp.size(); ++d) {
                if (d != static_cast<size_t>(dim_) && shp[d] != first_shape[d]) {
                    return cpu_fallback();
                }
            }
            // ⚠️ I-1（P2b 质量门修复轮）：**形状 × 元素数自洽校验**，与上面两项同一个出口。
            // WHY：上面的比对只看「形状彼此是否一致」，而**全库无任何位置强制**
            //   `prod(shape_) == element_count_` —— `GpuTensor::set_buffer`/`set_host` 与
            //   `set_shape` 互不校验（gpu_tensor.h），`allocate_gpu_tensor` 亦只按调用方
            //   给的 element_count 建缓冲。于是一个「声明形状逐维等于 first_shape、但缓冲
            //   元素数不足」的输入会**通过**上面的比对，又因 `has_shape()` 为真而在下面的
            //   形状分支处 `continue` ⇒ **绕过**元素数反推分支（那条分支恰恰能发现
            //   `total % (prefix * suffix) != 0`）⇒ 核内仍按 first_shape 的 `suffix` 为它
            //   取到越界下标 ⇒ 与「非拼接维度不一致」**完全同形**的「越界读 + 返回 success」。
            //   例：in1 声明 [1,4,6,6]（prod=144）而 element_count 只有 100 ⇒ 核内对 in1
            //   最大取到 `(0*4 + 3)*36 + 35 = 143 > 99`（越界读 44 个 float）。
            // 属**防护性缺口**（触发需上游自身也给出不自洽的元数据），但修法成本与上面两项
            //   同量级 ⇒ 一并归口到**唯一的** CPU 回退出口，由 CPU 前向给出响亮错误。
            // ⚠️ `prod` 用 size_t。**`prod == 0`（某维为 0）时跳过本校验**，其安全性依据是
            //   **读界论证**、**不是**「无信息可判」（后者已被证伪、不得再用）：因非拼接维已逐维
            //   等于 `first_shape`，核内对该输入可读下标的上界恒为 `prod(shp) - 1`；`prod == 0`
            //   时上界为 `-1` ⇒ **该输入零次读**（`dim_sizes[i] = shp[dim_] = 0`，而
            //   `concat_shader.h` 的选中条件 `c < cum + dim_size`（GLSL 与 HLSL 各一份）恒不成立）
            //   ⇒ **不存在可被越界读利用的通道**。
            // ⚠️ 曾用的另一套说法「含 0 维时 `prefix`/`suffix` 亦为 0 ⇒ `total_elems == 0` ⇒
            //   `allocate_gpu_tensor(0)` 直接响亮失败」是**假命题**：`prefix * suffix` = **除 `dim_`
            //   外各维之积**，0 恰落在 `dim_` 这一维时二者均 > 0（反例 `shp = {1,4,0,6}`、
            //   `dim_ = 2` ⇒ `prod == 0` 而 `prefix = 4`、`suffix = 6`、`total_elems = 4 * total_dim * 6 != 0`）。
            // 措辞（相对审查者建议式）：建议式 `prod == 0 || prod != count` 会**多**走一次 CPU
            //   回退，本写法是**少**回退 ⇒ 只可表述为「**行为变化更小**（不改动既有退化形状行为）」，
            //   **不得**写成「比建议式更保守」。
            size_t prod = 1;
            for (size_t s : shp) prod *= s;
            if (prod > 0 && prod != in.gpu.element_count()) {
                return cpu_fallback();
            }
        }
        if (in.gpu.has_shape() && dim_ < static_cast<int>(in.gpu.shape().size())) {
            dim_sizes.push_back(static_cast<uint32_t>(in.gpu.shape()[dim_]));
            continue;
        }
        // 无（可用的）shape ⇒ 反推维长：`dim = total / (prefix * suffix)`
        //   total 取该输入的**可用元素数** —— host 镜像优先（存在即权威数据量），
        //   否则回退到缓冲自带的元素计数（`set_buffer` 的第二个参数；GPU 常驻张量
        //   没有 host 镜像，这条是它们**无 shape** 时的唯一可用信息）。
        size_t per_elem = prefix * suffix;   // 一个 concat-维单元的元素数（各输入相同）
        size_t total = in.gpu.has_host() ? in.gpu.host_data().size() : in.gpu.element_count();
        if (per_elem == 0 || total == 0 || total % per_elem != 0) {
            // 元素数与 [prefix][dim][suffix] 模型不自洽 ⇒ 不猜（旧式会截断成一个错的维长）
            dim_sizes_ok = false;
            break;
        }
        dim_sizes.push_back(static_cast<uint32_t>(total / per_elem));
    }

    // 落后于 inputs.size() 的收集（含上面的 break）= 无法推断某输入的维长 ⇒ 与
    // `all_gpu == false` 同一个 CPU 回退出口；绝不把输入静默丢掉
    if (!dim_sizes_ok || dim_sizes.size() != inputs.size()) {
        return cpu_fallback();
    }

    // 计算总输出大小
    uint32_t total_dim = 0;
    for (auto ds : dim_sizes) total_dim += ds;
    uint32_t total_elems = static_cast<uint32_t>(prefix) * total_dim * static_cast<uint32_t>(suffix);

    // P2 存储一致性守卫：全部输入 dtype 必须一致（着色器按单轴选择；混合 dtype
    // = 静默按错误布局读）⇒ 归口既有 CPU 回退出口（边界转换保证正确性）
    const gpu::GpuDType dt0 = inputs[0].gpu.dtype();
    for (auto& in : inputs) {
        if (in.gpu.dtype() != dt0) return cpu_fallback();
    }
    // 分配输出 GPU 缓冲（输出存储随输入 dtype；OFF 轨恒 fp32 零变化）
    gpu::GpuTensor gpu_out;
    if (!ctx.allocate_gpu_tensor(gpu_out, total_elems, LayoutKind::image, dt0)) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, "concat forward_multi_device: 输出分配失败");
    }

    // 设置 shader
    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    {
        // 基名沿用后端分名旧约定（shader 缓存键只认 name），fp16 变体再加后缀
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_concat_forward_glsl,
            gpu::shaders::k_concat_forward_fp16_glsl,
            gpu::shaders::k_concat_forward_hlsl,
            gpu::shaders::k_concat_forward_fp16_hlsl,
            (ctx.backend() == rhi::backend_type::directx12)
                ? "concat_forward_hlsl" : "concat_forward_gl",
            ctx.backend() == rhi::backend_type::directx12, dt0);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.push_constants = {
        total_elems,                           // [0]
        static_cast<uint32_t>(inputs.size()),  // [1]
        total_dim,                             // [2]（原为 prefix 死槽位 ⇒ 改放 total_dim，
                                               //      核内不再逐线程求和；见 shader 注释）
        static_cast<uint32_t>(suffix),         // [3]
        // [4..11]：dim_sizes[0..7]。上面的收集已保证 dim_sizes.size() == inputs.size() ≥ 1
        // ⇒ 下标 0 必然存在（旧式缺槽位补 0 的静默丢弃路径已封死）
        dim_sizes[0],                          // [4]
        dim_sizes.size() > 1 ? dim_sizes[1] : 0,  // [5]
        dim_sizes.size() > 2 ? dim_sizes[2] : 0,  // [6]
        dim_sizes.size() > 3 ? dim_sizes[3] : 0,  // [7]
        dim_sizes.size() > 4 ? dim_sizes[4] : 0,  // [8]
        dim_sizes.size() > 5 ? dim_sizes[5] : 0,  // [9]
        dim_sizes.size() > 6 ? dim_sizes[6] : 0,  // [10]
        dim_sizes.size() > 7 ? dim_sizes[7] : 0   // [11]
    };

    // 描述符绑定：0-7=输入, 8=输出
    std::vector<rhi::descriptor_binding> bindings;
    for (int i = 0; i < 8; ++i) {
        bindings.push_back({static_cast<uint32_t>(i), rhi::descriptor_type::storage_buffer, 1, 0});
    }
    bindings.push_back({8, rhi::descriptor_type::storage_buffer, 1, 0});

    if (!disp->set_shader(cfg)) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, "concat forward_multi_device: 设置着色器失败");
    }
    if (!disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, "concat forward_multi_device: 创建描述符集失败");
    }

    // 绑定输入缓冲（未用的绑定到输出缓冲避免 validation error）
    for (int i = 0; i < 8; ++i) {
        if (i < static_cast<int>(inputs.size())) {
            disp->bind_buffer(static_cast<uint32_t>(i),
                &const_cast<std::shared_ptr<rhi::buffer>&>(inputs[i].gpu.buffer()),
                rhi::descriptor_type::storage_buffer);
        } else {
            disp->bind_buffer(static_cast<uint32_t>(i),
                &gpu_out.buffer(), rhi::descriptor_type::storage_buffer);
        }
    }
    disp->bind_buffer(8, &gpu_out.buffer(), rhi::descriptor_type::storage_buffer);

    // dispatch
    auto dr = disp->dispatch_global(total_elems, 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error,
            "concat forward_multi_device: dispatch 失败: " + dr.error_message);
    }

    // 缓存信息供 backward 使用
    cached_input_shape_ = first_shape;
    cached_split_sizes_.clear();
    for (auto ds : dim_sizes) cached_split_sizes_.push_back(ds);

    // 设置输出形状
    std::vector<size_t> out_shape = first_shape;
    out_shape[dim_] = total_dim;
    gpu_out.set_shape(out_shape);

    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::gpu_result(std::move(gpu_out), inputs[0].layout));
}

// ==============================================================================
} // namespace AI::neural_network::operators
