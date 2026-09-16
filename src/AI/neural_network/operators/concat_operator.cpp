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
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/gpu/shaders/concat_shader.h"
#include "mylib/result.hpp"

#include <sstream>
#include <algorithm>
#include <numeric>

namespace AI::neural_network::operators {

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
    auto cpu_fallback = [&]() -> mylib::result<gpu::ComputeOutput> {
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

    // 分配输出 GPU 缓冲
    gpu::GpuTensor gpu_out;
    if (!ctx.allocate_gpu_tensor(gpu_out, total_elems, LayoutKind::image)) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, "concat forward_multi_device: 输出分配失败");
    }

    // 设置 shader
    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    cfg.shader_source = (ctx.backend() == rhi::backend_type::directx12)
        ? gpu::shaders::k_concat_forward_hlsl
        : gpu::shaders::k_concat_forward_glsl;
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.name = (ctx.backend() == rhi::backend_type::directx12)
        ? "concat_forward_hlsl"     // 与 GLSL 变体**分开命名**：shader 缓存键只认 name
        : "concat_forward_gl";      // （compute_shader.h:218）⇒ 同名会在「不 shutdown 就地
                                    // 切后端」时静默复用错误管线（当前安全，但属未来陷阱）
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
