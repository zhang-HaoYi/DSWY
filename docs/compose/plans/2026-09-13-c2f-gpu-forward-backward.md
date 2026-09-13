# C2f 复合算子 GPU 前向+反向 实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让 `C2fOperator` 具备 GPU 驻留的前向与反向，把 YOLOv8n 的 GPU 计算覆盖从约 13% 提升到约 90%。

**Architecture:** 仿已落地的 `SPPFOperator` 模板（`CompositeOperator + gpu::GpuOperator` 多继承、`forward_device` 子链委托、分支缓冲 GPU 驻留、`sync_cpu_backward_cache_from_gpu` 惰性回填）；在此基础上新增两个 GPU 原语（`_channel_slice` 通道区间拷贝、`_elementwise_add` 逐元素加），新增 `GpuOperator::backward_gpu_tensor`（GPU 张量进出的反向），并给 `DAGTrainer` 反向循环补一条设备感知路径（CPU 路径一行不改）。

**Tech Stack:** C++20 / MSVC 2026 / CMake；RHI 计算着色器（GLSL 430 + DX12 HLSL 双份）；`compute_shader_dispatcher`；`debug::test` 测试框架。

**Spec:** `docs/compose/specs/2026-09-13-c2f-gpu-forward-backward-design.md`（锚点 S0–S11）

## Global Constraints

- 只改 `include/AI/neural_network/`、`src/AI/neural_network/`、`tests/ai/neural_network/`。**`include/AI/network/` 与 `src/ai_network/` 是已停止维护的旧分支，一行都不许动。**
- 新算子必须经 `OperatorRegistry::register_operator` 注册到 `src/AI/neural_network/registry/builtin_registry.cpp`，并由 `CompositeOperator::create_sub` 构造——不硬编码、不 `new` 内联对象。
- 着色器必须 **GLSL + HLSL 双份**；DX12 一律直接用原生 HLSL（不依赖 GLSL→HLSL 翻译器）。
- GLSL uniform / HLSL cbuffer 变量名统一为 `push_constant_1_N`，**全部为 `int`**；HLSL buffer 用 `register(uN)`、cbuffer 用 `register(b0)`、入口 `main` + `[numthreads(256,1,1)]`。
- 每个 GPU 用例开头必须有 `if (!ctx.available()) { ... DEBUG_EXPECT_TRUE(true); return; }` 跳过保护。
- 断言宏只有 `DEBUG_EXPECT_TRUE/FALSE/EQ/NE/LT/LE/GT/GE`、`DEBUG_EXPECT_FLOAT_EQ(a,b,eps)`、`DEBUG_EXPECT_STREQ`。**`DEBUG_EXPECT_NEAR` 不存在。**
- 新增 `.cpp` 必须同步加入 `src/AI/neural_network/CMakeLists.txt` 的 `AI_NEURAL_NETWORK_SOURCES`（该列表是**显式列举**，不是 glob）。
- 测试不要依赖 cwd 读 `examples/...`（`add_test` 未设 `WORKING_DIRECTORY`）。
- CPU 代码路径行为必须保持不变。

---

## File Structure

**新建**

| 文件 | 职责 |
|---|---|
| `include/AI/neural_network/gpu/shaders/channel_slice_shader.h` | 通道区间拷贝 shader（GLSL + HLSL） |
| `include/AI/neural_network/gpu/shaders/elementwise_add_shader.h` | 逐元素加 shader（GLSL + HLSL，含 NaN/inf 防护） |
| `include/AI/neural_network/operators/channel_slice_operator.h` | `_channel_slice` 算子声明 |
| `src/AI/neural_network/operators/channel_slice_operator.cpp` | `_channel_slice` 算子实现（CPU + GPU） |
| `include/AI/neural_network/operators/elementwise_add_operator.h` | `_elementwise_add` 算子声明 |
| `src/AI/neural_network/operators/elementwise_add_operator.cpp` | `_elementwise_add` 算子实现（CPU + GPU + 静态 GPU 加法助手） |
| `tests/ai/neural_network/test_gpu_channel_slice.cpp` | 切片原语对拍测试 |
| `tests/ai/neural_network/test_gpu_elementwise_add.cpp` | 逐元素加对拍测试 |
| `tests/ai/neural_network/test_gpu_c2f.cpp` | C2f 前向+反向对拍测试 |

**修改**

| 文件 | 改动 |
|---|---|
| `src/AI/neural_network/CMakeLists.txt` | `AI_NEURAL_NETWORK_SOURCES` 追加 2 个新 .cpp |
| `src/AI/neural_network/registry/builtin_registry.cpp` | include 2 个新头文件 + 注册 2 个新类型 |
| `include/AI/neural_network/gpu/gpu_operator.h` | 新增 `backward_gpu_tensor` 虚函数（默认 failure） |
| `include/AI/neural_network/operators/conv2d_operator.h` | 新增 `backward_gpu_tensor` 声明 |
| `src/AI/neural_network/operators/conv2d_operator.cpp` | 抽出 `backward_gpu_tensor`，`backward_gpu_impl` 改为其包装 |
| `include/AI/neural_network/operators/batch_norm_operator.h` | 同上 |
| `src/AI/neural_network/operators/batch_norm_operator.cpp` | 同上 |
| `include/AI/neural_network/operators/silu_operator.h` | 同上 |
| `src/AI/neural_network/operators/silu_operator.cpp` | 同上 |
| `include/AI/neural_network/operators/c2f_operator.h` | 多继承 `gpu::GpuOperator`，新增 GPU 成员与 override |
| `src/AI/neural_network/operators/c2f_operator.cpp` | `forward_device` + `backward_gpu_tensor` + `sync_cpu_backward_cache_from_gpu` |
| `src/AI/neural_network/training/dag_trainer.cpp` | `backward_once` 增加设备感知 GPU 路径 |
| `tests/ai/neural_network/CMakeLists.txt` | 追加 3 个测试目标（GPU 五件套） |
| `tests/ai/CMakeLists.txt:569` | `test_ai` 聚合列表追加 3 个目标名 |

---

### Task 1: `_channel_slice` GPU 原语

**Covers:** S2

**Files:**
- Create: `include/AI/neural_network/gpu/shaders/channel_slice_shader.h`
- Create: `include/AI/neural_network/operators/channel_slice_operator.h`
- Create: `src/AI/neural_network/operators/channel_slice_operator.cpp`
- Modify: `src/AI/neural_network/CMakeLists.txt:53`（在 `operators/attention_operator.cpp` 后追加一行）
- Modify: `src/AI/neural_network/registry/builtin_registry.cpp`（include + 注册）
- Test: `tests/ai/neural_network/test_gpu_channel_slice.cpp`

**Interfaces:**
- Consumes: `operator.h`（`OperatorBase` / `OperatorConfig`）、`gpu_operator.h`、`compute_context.h`、`gpu_tensor.h`、`rhi/compute_shader.h`
- Produces:
  - `operators::ChannelSliceOperator`，公有方法 `void set_slice(size_t src_off, size_t dst_off, size_t count);`
  - 注册类型名 `"_channel_slice"`
  - `forward_device(const gpu::ComputeInput&) -> mylib::result<gpu::ComputeOutput>`：输入 `[B, C_src, H, W]`，输出 `[B, C_dst, H, W]`，满足 `dst[b, dst_off + c, h, w] = src[b, src_off + c, h, w]`，`c ∈ [0, count)`

- [ ] **Step 1: 新建 shader 头文件**

Create `include/AI/neural_network/gpu/shaders/channel_slice_shader.h`:

```cpp
// channel_slice_shader.h - 通道区间拷贝 GPU 计算着色器（GLSL + HLSL）
//
// 职责：把 src 的通道区间 [src_off, src_off+count) 拷贝到 dst 的 [dst_off, dst_off+count)
//   dst[b, dst_off + c, h, w] = src[b, src_off + c, h, w]    c ∈ [0, count)
// 一个原语同时覆盖：前向 chunk 拆分、前向 cat 写入、反向梯度拆分、反向梯度回填。
//
// 【约束】GLSL uniform 必须命名为 push_constant_1_N，全部为 int

#pragma once

namespace AI::neural_network::gpu::shaders {

// binding: [0]=src, [1]=dst
// push_constants: [0]=B, [1]=C_src, [2]=C_dst, [3]=HW, [4]=src_off, [5]=dst_off, [6]=count, [7]=total(B*count*HW)
inline const char* k_channel_slice_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer Src { float d[]; } src;
layout(std430, binding = 1) buffer Dst { float d[]; } dst;

uniform int push_constant_1_0;  // B
uniform int push_constant_1_1;  // C_src
uniform int push_constant_1_2;  // C_dst
uniform int push_constant_1_3;  // HW
uniform int push_constant_1_4;  // src_off
uniform int push_constant_1_5;  // dst_off
uniform int push_constant_1_6;  // count
uniform int push_constant_1_7;  // total = B*count*HW

void main() {
    uint gid = gl_GlobalInvocationID.x;
    if (gid >= uint(push_constant_1_7)) return;

    int HW = push_constant_1_3;
    int per_b = push_constant_1_6 * HW;
    int b = int(gid) / per_b;
    int r = int(gid) % per_b;
    int c = r / HW;
    int s = r % HW;

    int src_idx = b * push_constant_1_1 * HW + (push_constant_1_4 + c) * HW + s;
    int dst_idx = b * push_constant_1_2 * HW + (push_constant_1_5 + c) * HW + s;
    dst.d[dst_idx] = src.d[src_idx];
}
)";

// HLSL（DX12 原生）：binding u0=src, u1=dst
// push_constants: [0]=B,[1]=C_src,[2]=C_dst,[3]=HW,[4]=src_off,[5]=dst_off,[6]=count,[7]=total
inline const char* k_channel_slice_hlsl = R"(
RWStructuredBuffer<float> src_buf : register(u0);
RWStructuredBuffer<float> dst_buf : register(u1);

cbuffer ChannelSliceParams : register(b0) {
    int push_constant_1_0;  // B
    int push_constant_1_1;  // C_src
    int push_constant_1_2;  // C_dst
    int push_constant_1_3;  // HW
    int push_constant_1_4;  // src_off
    int push_constant_1_5;  // dst_off
    int push_constant_1_6;  // count
    int push_constant_1_7;  // total
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint gid = DTid.x;
    if (gid >= uint(push_constant_1_7)) return;

    int HW = push_constant_1_3;
    int per_b = push_constant_1_6 * HW;
    int b = int(gid) / per_b;
    int r = int(gid) % per_b;
    int c = r / HW;
    int s = r % HW;

    int src_idx = b * push_constant_1_1 * HW + (push_constant_1_4 + c) * HW + s;
    int dst_idx = b * push_constant_1_2 * HW + (push_constant_1_5 + c) * HW + s;
    dst_buf[dst_idx] = src_buf[src_idx];
}
)";

} // namespace AI::neural_network::gpu::shaders
```

- [ ] **Step 2: 新建算子头文件**

Create `include/AI/neural_network/operators/channel_slice_operator.h`:

```cpp
// channel_slice_operator.h - 通道区间拷贝算子（内部算子，供复合算子编排使用）
//
// 语义：输出 dst[b, dst_off + c, h, w] = 输入 src[b, src_off + c, h, w]，c ∈ [0, count)
// 用途：C2f 的 chunk 拆分 / cat 写入 / 梯度拆分 / 梯度回填，四者共用同一原语（只换偏移）
//
// 设计说明：
// - 内部算子，经 registry 注册为 "_channel_slice"，由 CompositeOperator::create_sub 构造
// - 偏移由 set_slice 在每次调用前设定（复合算子顺序执行，可安全复用同一实例）
// - CPU 路径 forward 仅用于数值对拍与 GPU 不可用时回退
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/gpu/compute_io.h"
#include "AI/neural_network/gpu/gpu_tensor.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <vector>
#include <random>

namespace AI::neural_network::operators {

class ChannelSliceOperator : public OperatorBase, public gpu::GpuOperator {
public:
    ChannelSliceOperator() = default;
    ~ChannelSliceOperator() override = default;

    // 设定本次切片参数（src 通道偏移 / dst 通道偏移 / 通道数）
    void set_slice(size_t src_channel_offset, size_t dst_channel_offset, size_t channel_count);

    mylib::result<void> setup(const OperatorConfig& config);

    mylib::result<Tensor> forward(const Tensor& input) override;
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    const std::vector<Parameter*>& parameters() override { return parameters_; }
    std::string type() const override { return "_channel_slice"; }
    mylib::result<void> init_params(std::mt19937& /*rng*/) override {
        return mylib::result<void>::success();
    }
    mylib::result<std::string> serialize() const override {
        return mylib::result<std::string>::success("{}");
    }
    mylib::result<void> deserialize(const std::string& /*data*/) override {
        return mylib::result<void>::success();
    }

    bool supports_gpu() const override { return true; }
    mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;

private:
    size_t src_off_ = 0;
    size_t dst_off_ = 0;
    size_t count_ = 0;
    std::vector<Parameter*> parameters_;
};

} // namespace AI::neural_network::operators
```

- [ ] **Step 3: 写失败测试**

Create `tests/ai/neural_network/test_gpu_channel_slice.cpp`:

```cpp
// test_gpu_channel_slice.cpp - 通道区间拷贝算子 GPU/CPU 数值对拍测试
//
// 验证：
// - ChannelSlice(GPU) 与 CPU 切片结果一致（含 batch>1、偏移非零）
// - GPU 不可用 / 设备=CPU 时静默回退 CPU
//
// 编译：cmake --build build --config Release --target test_gpu_channel_slice

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/operators/channel_slice_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <iostream>
#include <vector>
#include <random>
#include <cmath>

using namespace AI::neural_network;

static constexpr float k_diff_threshold = 1e-6f;

class gpu_channel_slice_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// 构造 [B, C, H, W] 序列化填充（值 = 线性索引，便于校验拷贝位置正确）
static Tensor make_seq(const std::vector<size_t>& shape) {
    Tensor t(shape);
    for (size_t i = 0; i < t.size(); ++i) t.data()[i] = static_cast<float>(i);
    return t;
}

DEBUG_TEST_F(gpu_channel_slice_fixture, slice_gpu_vs_cpu_with_offset) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    // src [2, 6, 2, 2] → 取 [src_off=2, count=3) 写入 dst [2, 4, 2, 2] 的 [dst_off=1, ...)
    operators::ChannelSliceOperator op;
    op.set_slice(2, 1, 3);

    auto in = make_seq({2, 6, 2, 2});

    auto cpu_r = op.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());

    op.set_compute_device(compute::compute_device::RHI);
    auto gpu_r = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());

    auto gt = gpu_r.value().gpu.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
    auto& gpu_out = gt.host_data();

    DEBUG_EXPECT_EQ(gpu_out.size(), cpu_r.value().size());
    float max_diff = 0.0f;
    for (size_t i = 0; i < cpu_r.value().size(); ++i) {
        max_diff = std::max(max_diff, std::fabs(gpu_out[i] - cpu_r.value().data()[i]));
    }
    std::cout << "[ChannelSlice offset] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

DEBUG_TEST_F(gpu_channel_slice_fixture, slice_cpu_fallback) {
    operators::ChannelSliceOperator op;
    op.set_slice(0, 0, 2);
    op.set_compute_device(compute::compute_device::CPU);

    auto in = make_seq({1, 4, 2, 2});
    auto res = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(res.ok());
    DEBUG_EXPECT_TRUE(res.value().has_cpu());
    DEBUG_EXPECT_FALSE(res.value().has_gpu());
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
```

- [ ] **Step 4: 运行测试确认编译失败**

Run: `cmake --build build --config Release --target test_gpu_channel_slice`
Expected: FAIL — `ChannelSliceOperator` 未定义（未实现、未加入 CMake 源列表）

- [ ] **Step 5: 实现算子**

Create `src/AI/neural_network/operators/channel_slice_operator.cpp`:

```cpp
// channel_slice_operator.cpp - 通道区间拷贝算子实现

#include "AI/neural_network/operators/channel_slice_operator.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/gpu/shaders/channel_slice_shader.h"
#include "message/print.hpp"

namespace AI::neural_network::operators {

void ChannelSliceOperator::set_slice(size_t src_channel_offset,
                                     size_t dst_channel_offset,
                                     size_t channel_count) {
    src_off_ = src_channel_offset;
    dst_off_ = dst_channel_offset;
    count_ = channel_count;
}

mylib::result<void> ChannelSliceOperator::setup(const OperatorConfig& config) {
    auto get = [&](const char* k, size_t d) -> size_t {
        auto it = config.params.find(k);
        if (it == config.params.end()) return d;
        if (auto p = std::any_cast<int>(&it->second)) return static_cast<size_t>(*p);
        return d;
    };
    src_off_ = get("src_offset", 0);
    dst_off_ = get("dst_offset", 0);
    count_ = get("count", 0);
    return mylib::result<void>::success();
}

// CPU 路径：dst[b, dst_off+c, :, :] = src[b, src_off+c, :, :]
mylib::result<Tensor> ChannelSliceOperator::forward(const Tensor& input) {
    if (input.ndim() != 4) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice: 输入须为 4D [N,C,H,W]");
    }
    if (count_ == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice: count 未设置");
    }
    const size_t B = input.dim(0);
    const size_t C_src = input.dim(1);
    const size_t H = input.dim(2);
    const size_t W = input.dim(3);
    if (src_off_ + count_ > C_src) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice: src 通道区间越界");
    }
    const size_t C_dst = dst_off_ + count_;
    const size_t HW = H * W;

    Tensor out({B, C_dst, H, W});
    std::fill(out.data(), out.data() + out.size(), 0.0f);
    for (size_t b = 0; b < B; ++b) {
        for (size_t c = 0; c < count_; ++c) {
            const float* s = input.data() + (b * C_src + src_off_ + c) * HW;
            float* d = out.data() + (b * C_dst + dst_off_ + c) * HW;
            std::copy(s, s + HW, d);
        }
    }
    return mylib::result<Tensor>::success(std::move(out));
}

// 反向：把 grad 的 [dst_off, dst_off+count) 回填到 [src_off, src_off+count)，其余通道为 0
mylib::result<Tensor> ChannelSliceOperator::backward(const Tensor& grad_output) {
    if (grad_output.ndim() != 4) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice::backward: 梯度须为 4D");
    }
    const size_t B = grad_output.dim(0);
    const size_t C_dst = grad_output.dim(1);
    const size_t H = grad_output.dim(2);
    const size_t W = grad_output.dim(3);
    if (dst_off_ + count_ > C_dst) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice::backward: dst 通道区间越界");
    }
    const size_t C_src = src_off_ + count_;
    const size_t HW = H * W;

    Tensor out({B, C_src, H, W});
    std::fill(out.data(), out.data() + out.size(), 0.0f);
    for (size_t b = 0; b < B; ++b) {
        for (size_t c = 0; c < count_; ++c) {
            const float* s = grad_output.data() + (b * C_dst + dst_off_ + c) * HW;
            float* d = out.data() + (b * C_src + src_off_ + c) * HW;
            std::copy(s, s + HW, d);
        }
    }
    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<gpu::ComputeOutput> ChannelSliceOperator::forward_device(
    const gpu::ComputeInput& in) {
    auto& ctx = compute::compute_context::instance();
    const bool want_gpu = (compute_device() == compute::compute_device::RHI)
        && ctx.available();
    if (!want_gpu || !in.has_gpu() || count_ == 0) {
        if (!in.has_cpu()) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::unavailable, "ChannelSlice GPU 回退缺少 CPU 输入");
        }
        auto r = forward(in.cpu);
        if (!r.ok()) {
            return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
        }
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::cpu_result(r.value(), in.layout));
    }

    // 形状：优先取 GpuTensor 携带的 shape
    if (!in.gpu.has_shape() || in.gpu.shape().size() != 4) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice: GPU 输入缺少 4D shape");
    }
    const auto& shp = in.gpu.shape();
    const size_t B = shp[0];
    const size_t C_src = shp[1];
    const size_t H = shp[2];
    const size_t W = shp[3];
    if (src_off_ + count_ > C_src) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice: src 通道区间越界");
    }
    const size_t C_dst = dst_off_ + count_;
    const size_t HW = H * W;
    const size_t total = B * count_ * HW;
    if (total == 0) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice: 元素总数为 0");
    }

    gpu::GpuTensor out;
    if (!ctx.allocate_gpu_tensor(out, B * C_dst * HW, in.layout)) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    out.set_shape({B, C_dst, H, W});

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    cfg.shader_source = (ctx.backend() == rhi::backend_type::directx12)
        ? gpu::shaders::k_channel_slice_hlsl
        : gpu::shaders::k_channel_slice_glsl;
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.name = "channel_slice";
    cfg.push_constants = {
        static_cast<uint32_t>(B), static_cast<uint32_t>(C_src),
        static_cast<uint32_t>(C_dst), static_cast<uint32_t>(HW),
        static_cast<uint32_t>(src_off_), static_cast<uint32_t>(dst_off_),
        static_cast<uint32_t>(count_), static_cast<uint32_t>(total)
    };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, "ChannelSlice 着色器设置失败");
    }
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(in.gpu.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &out.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(total), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, "ChannelSlice 调度失败: " + dr.error_message);
    }

    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::gpu_result(std::move(out), in.layout));
}

} // namespace AI::neural_network::operators
```

- [ ] **Step 6: 注册算子并加入 CMake 源列表**

Edit `src/AI/neural_network/CMakeLists.txt` — 在 `operators/attention_operator.cpp`（第 53 行）之后追加两行（Task 2 的第二行此时一并写入）：

```cmake
    operators/channel_slice_operator.cpp
    operators/elementwise_add_operator.cpp
```

Edit `src/AI/neural_network/registry/builtin_registry.cpp` — 在既有 include 区（第 13-27 行）追加：

```cpp
#include "AI/neural_network/operators/channel_slice_operator.h"
#include "AI/neural_network/operators/elementwise_add_operator.h"
```

并在 `_layout_adaptor_seq_to_image` 注册之后（第 118 行 `LayoutKind::image);` 之后）追加：

```cpp
        // 通道区间拷贝（内部算子，供复合算子编排 chunk / cat / 梯度拆分回填）
        OperatorRegistry::register_operator("_channel_slice",
            []() -> std::unique_ptr<OperatorBase> {
                return std::make_unique<operators::ChannelSliceOperator>();
            },
            LayoutKind::image);
```

- [ ] **Step 7: 编译并运行测试**

Run: `cmake --build build --config Release --target test_gpu_channel_slice`
Expected: 编译成功

Run: `build\tests\Release\neural_network\test_gpu_channel_slice.exe`
Expected: `[  PASSED  ] 2`，且 `[ChannelSlice offset] max_diff=0`

- [ ] **Step 8: 验证注册生效**

Run: `Select-String -Path src\AI\neural_network\registry\builtin_registry.cpp -Pattern '_channel_slice'`
Expected: 命中注册调用所在行（`register_operator("_channel_slice", ...)`）

Run: `build\tests\Release\neural_network\test_gpu_channel_slice.exe`
Expected: `[  PASSED  ] 2`

- [ ] **Step 9: 提交**

```bash
git add include/AI/neural_network/gpu/shaders/channel_slice_shader.h \
        include/AI/neural_network/operators/channel_slice_operator.h \
        src/AI/neural_network/operators/channel_slice_operator.cpp \
        src/AI/neural_network/CMakeLists.txt \
        src/AI/neural_network/registry/builtin_registry.cpp \
        tests/ai/neural_network/test_gpu_channel_slice.cpp \
        tests/ai/neural_network/CMakeLists.txt \
        tests/ai/CMakeLists.txt
git commit -m "feat(neural_network): 新增 _channel_slice GPU 原语（通道区间拷贝，双后端 shader + registry 注册）"
```

> 注意：本任务需要先把 `add_test` 目标块加进 `tests/ai/neural_network/CMakeLists.txt`。照抄 Task 1 测试文件同目录既有 GPU 测试的「五件套」写法：

```cmake
mylib_add_executable(
    NAME test_gpu_channel_slice
    SOURCES test_gpu_channel_slice.cpp
    DEPENDS ai_neural_network debug_test rhi
)
target_link_libraries(test_gpu_channel_slice PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_channel_slice PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_channel_slice PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_gpu_channel_slice COMMAND test_gpu_channel_slice)
```

---

### Task 2: `_elementwise_add` GPU 原语

**Covers:** S2, S5

**Files:**
- Create: `include/AI/neural_network/gpu/shaders/elementwise_add_shader.h`
- Create: `include/AI/neural_network/operators/elementwise_add_operator.h`
- Create: `src/AI/neural_network/operators/elementwise_add_operator.cpp`
- Modify: `src/AI/neural_network/registry/builtin_registry.cpp`（include 已在 Task 1 写入，本任务补注册）
- Test: `tests/ai/neural_network/test_gpu_elementwise_add.cpp`

**Interfaces:**
- Consumes: 同 Task 1
- Produces:
  - `operators::ElementwiseAddOperator`，注册类型名 `"_elementwise_add"`
  - `forward_multi_device(const std::vector<gpu::ComputeInput>&) -> mylib::result<gpu::ComputeOutput>`：两输入逐元素加，含 NaN/inf → 0 防护
  - **静态助手** `static mylib::result<gpu::GpuTensor> add_gpu(const gpu::GpuTensor& a, const gpu::GpuTensor& b);`（供 Task 6 的 DAGTrainer 梯度累加复用，无需算子实例）

- [ ] **Step 1: 新建 shader 头文件**

Create `include/AI/neural_network/gpu/shaders/elementwise_add_shader.h`:

```cpp
// elementwise_add_shader.h - 逐元素相加 GPU 计算着色器（GLSL + HLSL）
//
// 职责：out[i] = a[i] + b[i]，并对 NaN/inf 置 0（承接 C2f 反向的 NaN 传播阻断）
// 用途：C2f bottleneck 的 shortcut 前向、以及反向梯度累加 grad += g
//
// 【约束】GLSL uniform 必须命名为 push_constant_1_N，全部为 int

#pragma once

namespace AI::neural_network::gpu::shaders {

// binding: [0]=a, [1]=b, [2]=out
// push_constants: [0]=n（元素总数）
inline const char* k_elementwise_add_glsl = R"(
#version 430
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer A   { float d[]; } a;
layout(std430, binding = 1) buffer B   { float d[]; } b;
layout(std430, binding = 2) buffer Out { float d[]; } o;

uniform int push_constant_1_0;  // n

void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = a.d[i] + b.d[i];
    o.d[i] = (isnan(v) || isinf(v)) ? 0.0 : v;
}
)";

// HLSL（DX12 原生）：u0=a, u1=b, u2=out
// push_constants: [0]=n, [1..3]=padding(16 字节对齐)
inline const char* k_elementwise_add_hlsl = R"(
RWStructuredBuffer<float> a_buf   : register(u0);
RWStructuredBuffer<float> b_buf   : register(u1);
RWStructuredBuffer<float> out_buf : register(u2);

cbuffer ElementwiseAddParams : register(b0) {
    int push_constant_1_0;  // n
    int push_constant_1_1;  // placeholder (alignment)
    int push_constant_1_2;  // placeholder (alignment)
    int push_constant_1_3;  // placeholder (alignment)
}

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint i = DTid.x;
    if (i >= uint(push_constant_1_0)) return;
    float v = a_buf[i] + b_buf[i];
    out_buf[i] = (isnan(v) || isinf(v)) ? 0.0f : v;
}
)";

} // namespace AI::neural_network::gpu::shaders
```

- [ ] **Step 2: 新建算子头文件**

Create `include/AI/neural_network/operators/elementwise_add_operator.h`:

```cpp
// elementwise_add_operator.h - 逐元素相加算子（内部算子，供复合算子编排使用）
//
// 语义：out = a + b（NaN/inf 置 0）
// 用途：C2f bottleneck shortcut 前向、反向梯度累加
//
// 设计说明：
// - 内部算子，经 registry 注册为 "_elementwise_add"
// - add_gpu 为静态助手，供 DAGTrainer 做 GPU 梯度累加（无需算子实例）
// - 全程 mylib::result，不抛异常

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/gpu/compute_io.h"
#include "AI/neural_network/gpu/gpu_tensor.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <vector>
#include <random>

namespace AI::neural_network::operators {

class ElementwiseAddOperator : public OperatorBase, public gpu::GpuOperator {
public:
    ElementwiseAddOperator() = default;
    ~ElementwiseAddOperator() override = default;

    mylib::result<Tensor> forward(const Tensor& input) override;
    mylib::result<Tensor> forward_multi(const std::vector<Tensor>& inputs) override;
    mylib::result<Tensor> backward(const Tensor& grad_output) override;
    mylib::result<std::vector<Tensor>> backward_multi(const Tensor& grad_output) override;

    const std::vector<Parameter*>& parameters() override { return parameters_; }
    std::string type() const override { return "_elementwise_add"; }
    mylib::result<void> init_params(std::mt19937& /*rng*/) override {
        return mylib::result<void>::success();
    }
    mylib::result<std::string> serialize() const override {
        return mylib::result<std::string>::success("{}");
    }
    mylib::result<void> deserialize(const std::string& /*data*/) override {
        return mylib::result<void>::success();
    }

    bool supports_gpu() const override { return true; }
    mylib::result<gpu::ComputeOutput>
    forward_multi_device(const std::vector<gpu::ComputeInput>& inputs) override;

    // GPU 逐元素相加助手：out = sanitize(a + b)，全程不出 GPU
    static mylib::result<gpu::GpuTensor> add_gpu(const gpu::GpuTensor& a,
                                                 const gpu::GpuTensor& b);

private:
    std::vector<Parameter*> parameters_;
};

} // namespace AI::neural_network::operators
```

- [ ] **Step 3: 写失败测试**

Create `tests/ai/neural_network/test_gpu_elementwise_add.cpp`:

```cpp
// test_gpu_elementwise_add.cpp - 逐元素相加算子 GPU/CPU 数值对拍测试
//
// 验证：
// - ElementwiseAdd(GPU) 与 CPU 结果一致
// - NaN/inf 防护生效（非有限值置 0）
//
// 编译：cmake --build build --config Release --target test_gpu_elementwise_add

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/operators/elementwise_add_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <iostream>
#include <vector>
#include <cmath>
#include <limits>

using namespace AI::neural_network;

static constexpr float k_diff_threshold = 1e-6f;

class gpu_elementwise_add_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

DEBUG_TEST_F(gpu_elementwise_add_fixture, add_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    Tensor a({2, 3, 4, 4});
    Tensor b({2, 3, 4, 4});
    for (size_t i = 0; i < a.size(); ++i) {
        a.data()[i] = static_cast<float>(i) * 0.5f;
        b.data()[i] = static_cast<float>(i) * 0.25f - 1.0f;
    }

    operators::ElementwiseAddOperator op;
    auto cpu_r = op.forward_multi({a, b});
    DEBUG_EXPECT_TRUE(cpu_r.ok());

    op.set_compute_device(compute::compute_device::RHI);
    std::vector<gpu::ComputeInput> ins = {
        gpu::ComputeInput::from_cpu(a, LayoutKind::image),
        gpu::ComputeInput::from_cpu(b, LayoutKind::image)
    };
    auto gpu_r = op.forward_multi_device(ins);
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());

    auto gt = gpu_r.value().gpu.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));

    DEBUG_EXPECT_EQ(gt.host_data().size(), cpu_r.value().size());
    float max_diff = 0.0f;
    for (size_t i = 0; i < cpu_r.value().size(); ++i) {
        max_diff = std::max(max_diff, std::fabs(gt.host_data()[i] - cpu_r.value().data()[i]));
    }
    std::cout << "[ElementwiseAdd] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

DEBUG_TEST_F(gpu_elementwise_add_fixture, add_nan_guard) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    const float nan_v = std::numeric_limits<float>::quiet_NaN();
    const float inf_v = std::numeric_limits<float>::infinity();

    Tensor a({1, 1, 4});
    Tensor b({1, 1, 4});
    a.data()[0] = nan_v;  b.data()[0] = 1.0f;
    a.data()[1] = inf_v;  b.data()[1] = 0.0f;
    a.data()[2] = 2.0f;   b.data()[2] = 3.0f;
    a.data()[3] = nan_v;  b.data()[3] = 1.0f;

    // 静态助手：空输入应失败
    auto bad = operators::ElementwiseAddOperator::add_gpu(gpu::GpuTensor(), gpu::GpuTensor());
    DEBUG_EXPECT_FALSE(bad.ok());

    operators::ElementwiseAddOperator op;
    op.set_compute_device(compute::compute_device::RHI);
    std::vector<gpu::ComputeInput> ins = {
        gpu::ComputeInput::from_cpu(a, LayoutKind::image),
        gpu::ComputeInput::from_cpu(b, LayoutKind::image)
    };
    auto gpu_r = op.forward_multi_device(ins);
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    auto gt = gpu_r.value().gpu.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
    std::cout << "[ElementwiseAdd NaN guard] out=" << gt.host_data()[0] << ","
              << gt.host_data()[1] << "," << gt.host_data()[2] << ","
              << gt.host_data()[3] << std::endl;
    DEBUG_EXPECT_FLOAT_EQ(gt.host_data()[0], 0.0f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(gt.host_data()[1], 0.0f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(gt.host_data()[2], 5.0f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(gt.host_data()[3], 0.0f, 1e-6f);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
```

- [ ] **Step 4: 运行测试确认编译失败**

Run: `cmake --build build --config Release --target test_gpu_elementwise_add`
Expected: FAIL — `ElementwiseAddOperator` 未定义

- [ ] **Step 5: 实现算子**

Create `src/AI/neural_network/operators/elementwise_add_operator.cpp`:

```cpp
// elementwise_add_operator.cpp - 逐元素相加算子实现

#include "AI/neural_network/operators/elementwise_add_operator.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/gpu/shaders/elementwise_add_shader.h"

#include <cmath>

namespace AI::neural_network::operators {

namespace {

// 与 shader 一致的 NaN/inf 防护
inline float sanitize(float v) {
    return (std::isnan(v) || std::isinf(v)) ? 0.0f : v;
}

} // anonymous namespace

mylib::result<Tensor> ElementwiseAddOperator::forward(const Tensor& input) {
    // 单输入语义退化为「逐元素 sanitize」，保持 OperatorBase 契约可用
    Tensor out(input.shape());
    for (size_t i = 0; i < input.size(); ++i) out.data()[i] = sanitize(input.data()[i]);
    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<Tensor> ElementwiseAddOperator::forward_multi(
    const std::vector<Tensor>& inputs) {
    if (inputs.size() != 2) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument, "ElementwiseAdd: 需要恰好 2 个输入");
    }
    if (inputs[0].size() != inputs[1].size()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument, "ElementwiseAdd: 两输入元素数不一致");
    }
    Tensor out(inputs[0].shape());
    for (size_t i = 0; i < out.size(); ++i) {
        out.data()[i] = sanitize(inputs[0].data()[i] + inputs[1].data()[i]);
    }
    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<Tensor> ElementwiseAddOperator::backward(const Tensor& grad_output) {
    return mylib::result<Tensor>::success(grad_output);
}

mylib::result<std::vector<Tensor>> ElementwiseAddOperator::backward_multi(
    const Tensor& grad_output) {
    // add 的两条输入支路梯度均为 grad_output 本身
    std::vector<Tensor> out;
    out.push_back(grad_output);
    out.push_back(grad_output);
    return mylib::result<std::vector<Tensor>>::success(std::move(out));
}

mylib::result<gpu::GpuTensor> ElementwiseAddOperator::add_gpu(
    const gpu::GpuTensor& a, const gpu::GpuTensor& b) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "ElementwiseAdd: GPU 上下文不可用");
    }
    if (!a.has_gpu_buffer() || !b.has_gpu_buffer()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "ElementwiseAdd: 输入缺少 GPU 缓冲");
    }
    const size_t n = a.element_count();
    if (n == 0 || b.element_count() != n) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "ElementwiseAdd: 元素数不匹配");
    }

    gpu::GpuTensor out;
    if (!ctx.allocate_gpu_tensor(out, n, a.layout())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    if (a.has_shape()) out.set_shape(a.shape());

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    cfg.shader_source = (ctx.backend() == rhi::backend_type::directx12)
        ? gpu::shaders::k_elementwise_add_hlsl
        : gpu::shaders::k_elementwise_add_glsl;
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.name = "elementwise_add";
    cfg.push_constants = { static_cast<uint32_t>(n) };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "ElementwiseAdd 着色器设置失败");
    }
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(a.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &const_cast<std::shared_ptr<rhi::buffer>&>(b.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &out.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(n), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "ElementwiseAdd 调度失败: " + dr.error_message);
    }
    return mylib::result<gpu::GpuTensor>::success(std::move(out));
}

mylib::result<gpu::ComputeOutput> ElementwiseAddOperator::forward_multi_device(
    const std::vector<gpu::ComputeInput>& inputs) {
    if (inputs.size() != 2) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, "ElementwiseAdd: 需要恰好 2 个输入");
    }
    auto& ctx = compute::compute_context::instance();
    const bool want_gpu = (compute_device() == compute::compute_device::RHI)
        && ctx.available() && inputs[0].has_gpu() && inputs[1].has_gpu();
    if (!want_gpu) {
        std::vector<Tensor> cpu_inputs;
        for (const auto& in : inputs) {
            if (!in.has_cpu()) {
                return mylib::result<gpu::ComputeOutput>::failure(
                    mylib::error_code::unavailable, "ElementwiseAdd GPU 回退缺少 CPU 输入");
            }
            cpu_inputs.push_back(in.cpu);
        }
        auto r = forward_multi(cpu_inputs);
        if (!r.ok()) {
            return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
        }
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::cpu_result(r.value(), inputs[0].layout));
    }

    auto g = add_gpu(inputs[0].gpu, inputs[1].gpu);
    if (!g.ok()) {
        return mylib::result<gpu::ComputeOutput>::failure(g.error(), g.message());
    }
    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::gpu_result(g.value(), inputs[0].layout));
}

} // namespace AI::neural_network::operators
```

- [ ] **Step 6: 注册算子**

Edit `src/AI/neural_network/registry/builtin_registry.cpp` — 在 `_channel_slice` 注册之后追加：

```cpp
        // 逐元素相加（内部算子，供复合算子编排 shortcut 与梯度累加）
        OperatorRegistry::register_operator("_elementwise_add",
            []() -> std::unique_ptr<OperatorBase> {
                return std::make_unique<operators::ElementwiseAddOperator>();
            },
            LayoutKind::image);
```

- [ ] **Step 7: 追加测试目标并编译运行**

在 `tests/ai/neural_network/CMakeLists.txt` 末尾追加 `test_gpu_elementwise_add` 的「五件套」（照 Task 1 Step 9 的模板替换目标名与源文件名）。

Run: `cmake --build build --config Release --target test_gpu_elementwise_add`
Expected: 编译成功

Run: `build\tests\Release\neural_network\test_gpu_elementwise_add.exe`
Expected: `[  PASSED  ] 2`，且 `[ElementwiseAdd NaN guard] out=0,0,5,0`

- [ ] **Step 8: 提交**

```bash
git add include/AI/neural_network/gpu/shaders/elementwise_add_shader.h \
        include/AI/neural_network/operators/elementwise_add_operator.h \
        src/AI/neural_network/operators/elementwise_add_operator.cpp \
        src/AI/neural_network/registry/builtin_registry.cpp \
        tests/ai/neural_network/test_gpu_elementwise_add.cpp \
        tests/ai/neural_network/CMakeLists.txt
git commit -m "feat(neural_network): 新增 _elementwise_add GPU 原语（NaN/inf 防护 + add_gpu 静态助手）"
```

---

### Task 3: `GpuOperator::backward_gpu_tensor` 与叶子算子 GPU 张量反向

**Covers:** S3

**Files:**
- Modify: `include/AI/neural_network/gpu/gpu_operator.h`
- Modify: `include/AI/neural_network/operators/conv2d_operator.h` + `src/AI/neural_network/operators/conv2d_operator.cpp`
- Modify: `include/AI/neural_network/operators/batch_norm_operator.h` + `src/AI/neural_network/operators/batch_norm_operator.cpp`
- Modify: `include/AI/neural_network/operators/silu_operator.h` + `src/AI/neural_network/operators/silu_operator.cpp`
- Test: `tests/ai/neural_network/test_gpu_backward_tensor.cpp`（新建）

**Interfaces:**
- Consumes: `GpuTensor`、`compute_context`
- Produces: `virtual mylib::result<gpu::GpuTensor> GpuOperator::backward_gpu_tensor(const gpu::GpuTensor& grad_output);` — 默认 `failure(unavailable)`；三个叶子算子 override 后返回 **GPU 上的 dX（不下载）**，参数梯度仍在核内下载并 `add_grad_inplace` 到 `Parameter`

- [ ] **Step 1: 在 GpuOperator 中新增虚函数**

Edit `include/AI/neural_network/gpu/gpu_operator.h` — 在 `run_gpu_backward`（第 103-110 行）之后追加：

```cpp
    // ── backward GPU 张量入口（与 run_gpu_backward 并存，职责分离）──
    // grad_output 已在 GPU 上时使用：全程不出 GPU，返回 GPU 上的 dX。
    // 参数梯度（权重/偏置/BN 的 gamma,beta）仍在核内下载并累积到 Parameter。
    // 默认不实现 → 调用方回退 CPU 路径。
    virtual mylib::result<GpuTensor> backward_gpu_tensor(const GpuTensor& /*grad_output*/) {
        return mylib::result<GpuTensor>::failure(
            mylib::error_code::unavailable, "算子无 GPU 张量反向实现");
    }
```

- [ ] **Step 2: 写失败测试**

Create `tests/ai/neural_network/test_gpu_backward_tensor.cpp`（骨架照抄 `test_gpu_conv2d.cpp` 的头部与夹具）：

```cpp
// test_gpu_backward_tensor.cpp - GpuOperator::backward_gpu_tensor 对拍测试
//
// 验证 conv2d / silu 的 GPU 张量反向（dX 不出 GPU）与 CPU backward 一致
//
// 编译：cmake --build build --config Release --target test_gpu_backward_tensor

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/basic/parameter.h"

#include <iostream>
#include <vector>
#include <random>
#include <cmath>

using namespace AI::neural_network;

static constexpr float k_diff_threshold = 1e-3f;

class gpu_backward_tensor_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

static Tensor make_input(const std::vector<size_t>& shape, unsigned seed = 42) {
    Tensor t(shape);
    std::mt19937 rng(seed);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = (static_cast<float>(rng() % 2000) / 1000.0f) - 1.0f;
    }
    return t;
}

// 把 CPU Tensor 上传为 GpuTensor（带 shape）
static bool to_gpu_tensor(gpu::GpuTensor& out, const Tensor& t) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.allocate_gpu_tensor(out, t.size(), LayoutKind::image)) return false;
    out.set_host(t.values(), LayoutKind::image);
    if (t.ndim() > 0) out.set_shape(t.shape());
    return ctx.upload_to_gpu(out);
}

// 下载 GpuTensor 并逐元素对比 CPU Tensor
static float max_diff_vs_cpu(const gpu::GpuTensor& g, const Tensor& cpu) {
    auto& ctx = compute::compute_context::instance();
    gpu::GpuTensor dl = g.share_buffer();
    if (!ctx.download_from_gpu(dl)) return 1e30f;
    float md = 0.0f;
    const size_t n = std::min(dl.host_data().size(), cpu.size());
    for (size_t i = 0; i < n; ++i) {
        md = std::max(md, std::fabs(dl.host_data()[i] - cpu.data()[i]));
    }
    return md;
}

DEBUG_TEST_F(gpu_backward_tensor_fixture, silu_backward_gpu_tensor_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::SiluOperator op_c;
    operators::SiluOperator op_g;

    auto in = make_input({2, 3, 4, 4}, 7);
    auto grad = make_input({2, 3, 4, 4}, 11);

    DEBUG_EXPECT_TRUE(op_c.forward(in).ok());
    auto cpu_dx = op_c.backward(grad);
    DEBUG_EXPECT_TRUE(cpu_dx.ok());

    op_g.set_compute_device(compute::compute_device::RHI);
    auto fwd = op_g.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(fwd.ok());

    gpu::GpuTensor gpu_grad;
    DEBUG_EXPECT_TRUE(to_gpu_tensor(gpu_grad, grad));

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op_g);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    auto gpu_dx = gop->backward_gpu_tensor(gpu_grad);
    DEBUG_EXPECT_TRUE(gpu_dx.ok());
    DEBUG_EXPECT_TRUE(gpu_dx.value().has_gpu_buffer());

    const float md = max_diff_vs_cpu(gpu_dx.value(), cpu_dx.value());
    std::cout << "[Silu backward_gpu_tensor] max_diff=" << md << std::endl;
    DEBUG_EXPECT_TRUE(md < k_diff_threshold);
}

DEBUG_TEST_F(gpu_backward_tensor_fixture, conv2d_backward_gpu_tensor_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::Conv2dOperator op_c(3, 8, 3, 1, 1);
    operators::Conv2dOperator op_g(3, 8, 3, 1, 1);
    std::mt19937 r1(2024), r2(2024);
    op_c.init_params(r1);
    op_g.init_params(r2);

    auto in = make_input({1, 3, 8, 8}, 55);
    auto grad = make_input({1, 8, 8, 8}, 9);

    DEBUG_EXPECT_TRUE(op_c.forward(in).ok());
    auto cpu_dx = op_c.backward(grad);
    DEBUG_EXPECT_TRUE(cpu_dx.ok());

    op_g.set_compute_device(compute::compute_device::RHI);
    auto fwd = op_g.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(fwd.ok());

    gpu::GpuTensor gpu_grad;
    DEBUG_EXPECT_TRUE(to_gpu_tensor(gpu_grad, grad));

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op_g);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    auto gpu_dx = gop->backward_gpu_tensor(gpu_grad);
    DEBUG_EXPECT_TRUE(gpu_dx.ok());

    const float md = max_diff_vs_cpu(gpu_dx.value(), cpu_dx.value());
    std::cout << "[Conv2d backward_gpu_tensor] grad_input max_diff=" << md << std::endl;
    DEBUG_EXPECT_TRUE(md < k_diff_threshold);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
```

- [ ] **Step 3: 运行测试确认失败**

Run: `cmake --build build --config Release --target test_gpu_backward_tensor`
Expected: 编译通过，但运行 FAIL——缺省 `backward_gpu_tensor` 返回 `failure("算子无 GPU 张量反向实现")`，`DEBUG_EXPECT_TRUE(gpu_dx.ok())` 失败

- [ ] **Step 4: 重构 conv2d —— 抽出 GPU 张量反向核**

Edit `include/AI/neural_network/operators/conv2d_operator.h` — 在 `sync_cpu_backward_cache_from_gpu` 声明之后追加：

```cpp
    // GPU 张量反向（dX 不出 GPU）；参数梯度仍在核内下载并累积
    mylib::result<gpu::GpuTensor> backward_gpu_tensor(
        const gpu::GpuTensor& grad_output) override;
```

Edit `src/AI/neural_network/operators/conv2d_operator.cpp` — 把 `backward_gpu_impl`（第 946-1148 行）拆成两个函数：

**(a) 新增 `backward_gpu_tensor`**：把原 `backward_gpu_impl` 的函数体整体搬入，只做三处改动：
1. 签名改为 `mylib::result<gpu::GpuTensor> Conv2dOperator::backward_gpu_tensor(const gpu::GpuTensor& grad_output)`
2. 删掉原有的 `upload(gpu_dy, grad_output)`，因为入参已是 GPU 张量——改为在其形状解析处优先用入参 shape：
```cpp
    size_t B = cached_batch_n_ > 0 ? cached_batch_n_ : 1;
    int OC = static_cast<int>(out_channels_);
    int OH = out_h_;
    int OW = out_w_;
    if (grad_output.has_shape() && grad_output.shape().size() == 4) {
        B  = grad_output.shape()[0];
        OC = static_cast<int>(grad_output.shape()[1]);
        OH = static_cast<int>(grad_output.shape()[2]);
        OW = static_cast<int>(grad_output.shape()[3]);
    }
    gpu::GpuTensor gpu_dy = grad_output.share_buffer();   // 已在 GPU，零传输
```
3. **保留**全部的 `ensure_params_on_gpu`、`gpu_x`（来自 `gpu_input_cache_`）、三步 dispatch、`download_from_gpu(gpu_dw/gpu_db)` + `weight_/bias_.add_grad_inplace`；**删除**结尾对 `gpu_dx` 的 `download_from_gpu` 与 `Tensor result(...)` 构造，改为：
```cpp
    return mylib::result<gpu::GpuTensor>::success(std::move(gpu_dx));
```

**(b) `backward_gpu_impl` 重写为薄包装**：

```cpp
mylib::result<Tensor> Conv2dOperator::backward_gpu_impl(const Tensor& grad_output) {
    print(MES::_log, "<Conv2d> [DIAG] entering backward_gpu_impl");
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    gpu::GpuTensor gpu_dy;
    if (!ctx.allocate_gpu_tensor(gpu_dy, grad_output.size(), LayoutKind::image)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "backward GPU 上传失败");
    }
    gpu_dy.set_host(grad_output.values(), LayoutKind::image);
    if (grad_output.ndim() > 0) gpu_dy.set_shape(grad_output.shape());
    if (!ctx.upload_to_gpu(gpu_dy)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "backward GPU 上传失败");
    }

    auto dx = backward_gpu_tensor(gpu_dy);
    if (!dx.ok()) {
        return mylib::result<Tensor>::failure(dx.error(), dx.message());
    }

    gpu::GpuTensor dl = dx.value().share_buffer();
    if (!ctx.download_from_gpu(dl)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "backward GPU 下载 grad_input 失败");
    }
    Tensor result(grad_output.ndim() > 0 ? grad_output.shape()
                                         : std::vector<size_t>{dl.host_data().size()});
    std::copy(dl.host_data().begin(), dl.host_data().end(), result.data());
    return mylib::result<Tensor>::success(std::move(result));
}
```

- [ ] **Step 5a: 重构 silu（完整代码）**

Edit `include/AI/neural_network/operators/silu_operator.h` — 在 `sync_cpu_backward_cache_from_gpu` 声明之后追加：

```cpp
    // GPU 张量反向（dX 不出 GPU）
    mylib::result<gpu::GpuTensor> backward_gpu_tensor(
        const gpu::GpuTensor& grad_output) override;
```

Edit `src/AI/neural_network/operators/silu_operator.cpp` — 把原 `backward_gpu_impl`（第 208-282 行）整体替换为下面两个函数：

```cpp
// GPU 张量反向核（dX 不出 GPU）：复用前向的 GPU 输入缓存
mylib::result<gpu::GpuTensor> SiluOperator::backward_gpu_tensor(
    const gpu::GpuTensor& grad_output) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    const size_t n = grad_output.element_count();
    if (n == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "SiLU backward: 梯度为空");
    }
    // 反向所需的输入必须来自前向的 GPU 输入缓存（零重传）；缺失则交由调用方回退 CPU
    if (!gpu_input_cache_.has_gpu_buffer()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "SiLU backward GPU: 缺少前向 GPU 输入缓存");
    }

    gpu::GpuTensor gpu_x = gpu_input_cache_.share_buffer();
    gpu::GpuTensor gpu_dx;
    if (!ctx.allocate_gpu_tensor(gpu_dx, n, LayoutKind::image)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    if (grad_output.has_shape()) gpu_dx.set_shape(grad_output.shape());

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    cfg.shader_source = (ctx.backend() == rhi::backend_type::directx12)
        ? gpu::shaders::k_elementwise_silu_backward_hlsl
        : gpu::shaders::k_elementwise_silu_backward_glsl;
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.name = "silu_backward";
    cfg.push_constants = { static_cast<uint32_t>(n) };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "SiLU backward 着色器设置失败");
    }
    disp->bind_buffer(0, &gpu_x.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &const_cast<std::shared_ptr<rhi::buffer>&>(grad_output.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &gpu_dx.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(n), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "SiLU backward 调度失败: " + dr.error_message);
    }
    return mylib::result<gpu::GpuTensor>::success(std::move(gpu_dx));
}

// CPU 边界包装：上传梯度 → 调 GPU 张量反向核 → 下载 dX
mylib::result<Tensor> SiluOperator::backward_gpu_impl(const Tensor& grad_output) {
    print(MES::_log, "<Silu> [DIAG] entering backward_gpu_impl");
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    gpu::GpuTensor gpu_dy;
    if (!ctx.allocate_gpu_tensor(gpu_dy, grad_output.size(), LayoutKind::image)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    gpu_dy.set_host(grad_output.values(), LayoutKind::image);
    if (grad_output.ndim() > 0) gpu_dy.set_shape(grad_output.shape());
    if (!ctx.upload_to_gpu(gpu_dy)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "SiLU backward GPU 上传失败");
    }

    auto dx = backward_gpu_tensor(gpu_dy);
    if (!dx.ok()) {
        return mylib::result<Tensor>::failure(dx.error(), dx.message());
    }
    gpu::GpuTensor dl = dx.value().share_buffer();
    if (!ctx.download_from_gpu(dl)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "SiLU backward GPU 下载 grad_input 失败");
    }
    Tensor result(grad_output.ndim() > 0 ? grad_output.shape()
                                        : std::vector<size_t>{dl.host_data().size()});
    std::copy(dl.host_data().begin(), dl.host_data().end(), result.data());
    return mylib::result<Tensor>::success(std::move(result));
}
```

- [ ] **Step 5b: 重构 batch_norm（完整代码）**

Edit `include/AI/neural_network/operators/batch_norm_operator.h` — 追加：

```cpp
    // GPU 张量反向（dX 不出 GPU）；gamma/beta 梯度仍在核内下载累积
    mylib::result<gpu::GpuTensor> backward_gpu_tensor(
        const gpu::GpuTensor& grad_output) override;
```

Edit `src/AI/neural_network/operators/batch_norm_operator.cpp` — 把原 `backward_gpu_impl`（第 564-702 行）拆成两函数，**改动点仅下述四处**：

1. **签名与梯度来源**（替换原函数开头到 `gpu_dy` 上传为止）：

```cpp
mylib::result<gpu::GpuTensor> BatchNormOperator::backward_gpu_tensor(
    const gpu::GpuTensor& grad_output) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }

    size_t C = num_features_;
    size_t EC = grad_output.element_count();
    size_t spatial = EC / C;   // 默认退化为 B=1
    if (grad_output.has_shape() && grad_output.shape().size() == 4) {
        spatial = grad_output.shape()[2] * grad_output.shape()[3];
    }
```

2. **`gpu_dy` 改为共享入参**（删除原有的 `upload_tensor(gpu_dy, grad_output)`）：

```cpp
    gpu::GpuTensor gpu_dy = grad_output.share_buffer();   // 已在 GPU，零传输
```

（`gpu_gamma` 仍按原样上传，其余 `resident_ok` 分支、`gpu_x/gpu_mean/gpu_var` 的复用与上传逻辑**原样保留**。）

3. **返回 GPU 张量而非下载**（替换原函数结尾的 `download_from_gpu(gpu_dx)` + 构造 `Tensor result` 段落）：

```cpp
    return mylib::result<gpu::GpuTensor>::success(std::move(gpu_dx));
```

（`download_from_gpu(gpu_dgamma)` / `download_from_gpu(gpu_dbeta)` + `gamma_.add_grad_inplace` / `beta_.add_grad_inplace` 段落**必须保留在 return 之前**。）

4. **新增 `backward_gpu_impl` 包装函数**：

```cpp
mylib::result<Tensor> BatchNormOperator::backward_gpu_impl(const Tensor& grad_output) {
    print(MES::_log, "<BatchNorm> [DIAG] entering backward_gpu_impl");
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    gpu::GpuTensor gpu_dy;
    if (!ctx.allocate_gpu_tensor(gpu_dy, grad_output.size(), LayoutKind::image)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    gpu_dy.set_host(grad_output.values(), LayoutKind::image);
    if (grad_output.ndim() > 0) gpu_dy.set_shape(grad_output.shape());
    if (!ctx.upload_to_gpu(gpu_dy)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "BN backward GPU 上传失败");
    }

    auto dx = backward_gpu_tensor(gpu_dy);
    if (!dx.ok()) {
        return mylib::result<Tensor>::failure(dx.error(), dx.message());
    }
    gpu::GpuTensor dl = dx.value().share_buffer();
    if (!ctx.download_from_gpu(dl)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "BN backward GPU 下载 grad_input 失败");
    }
    Tensor result(grad_output.ndim() > 0 ? grad_output.shape()
                                        : std::vector<size_t>{dl.host_data().size()});
    std::copy(dl.host_data().begin(), dl.host_data().end(), result.data());
    return mylib::result<Tensor>::success(std::move(result));
}
```

- [ ] **Step 5c: conv2d 头文件同步加声明**

Edit `include/AI/neural_network/operators/conv2d_operator.h` — 追加：

```cpp
    // GPU 张量反向（dX 不出 GPU）；权重/偏置梯度仍在核内下载累积
    mylib::result<gpu::GpuTensor> backward_gpu_tensor(
        const gpu::GpuTensor& grad_output) override;
```

- [ ] **Step 6: 运行新测试确认通过**

Run: `cmake --build build --config Release --target test_gpu_backward_tensor`
Expected: 编译成功

Run: `build\tests\Release\neural_network\test_gpu_backward_tensor.exe`
Expected: `[  PASSED  ] 2`，两个 max_diff 均 < 1e-3

- [ ] **Step 7: 回归既有叶子算子测试（重构不得改变对外行为）**

Run: `cmake --build build --config Release --target test_gpu_conv2d`
Expected: 编译成功

Run: `build\tests\Release\neural_network\test_gpu_conv2d.exe`
Expected: `[  PASSED  ] 4`

Run: `cmake --build build --config Release --target test_gpu_batch_norm` 然后运行该 exe
Expected: 全 PASSED

- [ ] **Step 8: 提交**

```bash
git add include/AI/neural_network/gpu/gpu_operator.h \
        include/AI/neural_network/operators/conv2d_operator.h \
        src/AI/neural_network/operators/conv2d_operator.cpp \
        include/AI/neural_network/operators/batch_norm_operator.h \
        src/AI/neural_network/operators/batch_norm_operator.cpp \
        include/AI/neural_network/operators/silu_operator.h \
        src/AI/neural_network/operators/silu_operator.cpp \
        tests/ai/neural_network/test_gpu_backward_tensor.cpp \
        tests/ai/neural_network/CMakeLists.txt
git commit -m "feat(neural_network): GpuOperator::backward_gpu_tensor + conv2d/bn/silu GPU 张量反向（dX 不出 GPU）"
```

---

### Task 4: C2f GPU 前向

**Covers:** S4, S2

**Files:**
- Modify: `include/AI/neural_network/operators/channel_slice_operator.h` + `src/AI/neural_network/operators/channel_slice_operator.cpp`（补 `copy_into_gpu`）
- Modify: `include/AI/neural_network/operators/c2f_operator.h`
- Modify: `src/AI/neural_network/operators/c2f_operator.cpp`
- Test: `tests/ai/neural_network/test_gpu_c2f.cpp`（新建）

**Interfaces:**
- Consumes: `ChannelSliceOperator`（含 `set_slice` / 新增 `copy_into_gpu`）、`ElementwiseAddOperator`、`cv1_ops_` / `bottleneck_ops_` / `cv2_ops_` 各子算子的 `forward_device` / `forward_multi_device`
- Produces:
  - `bool C2fOperator::supports_gpu() const override { return true; }`
  - `mylib::result<gpu::ComputeOutput> C2fOperator::forward_device(const gpu::ComputeInput& in) override;`
  - 成员 `std::shared_ptr<ChannelSliceOperator> slice_op_;` / `std::shared_ptr<ElementwiseAddOperator> add_op_;`
  - 驻留成员 `gpu::ComputeOutput gpu_cv1_out_;` / `std::vector<gpu::ComputeOutput> gpu_flows_;` / `bool gpu_forward_valid_;`

> **关于 `subs_` 的取舍**：`slice_op_` / `add_op_` **不加入 `subs_`**。`subs_` 保持为真实计算链（cv1/各 bottleneck/cv2），以免污染 `parameters()`、`init_params` 与 `sync_cpu_backward_cache_from_gpu` 的遍历；两者的设备下发由 `forward_device` 显式处理。
>
> **关于 `create_sub`**：`CompositeOperator::create_sub`（`composite_operator.cpp:168-221`）对 `setup(config)` 是**按类型名硬编码的 if/else 链**（只认 `conv2d`/`batch_norm`/`dense`）。本计划**不修改它**——两个新算子均通过类型化 setter 配置，与 `silu`/`concat` 无需 setup 的既有先例一致。

- [ ] **Step 1: 给 `ChannelSliceOperator` 补 `copy_into_gpu`**

Edit `include/AI/neural_network/operators/channel_slice_operator.h` — 在 `forward_device` 声明之后追加：

```cpp
    // 把 src 的 [src_off, src_off+count) 通道拷贝进**已分配**的目标缓冲 dst 的
    // [dst_off, dst_off+count) 区间。供复合算子组装 cat 输出，避免为每段新分配缓冲。
    // dst 的通道维必须 ≥ dst_off + count。
    mylib::result<void> copy_into_gpu(const gpu::GpuTensor& src, gpu::GpuTensor& dst,
                                      size_t src_off, size_t dst_off, size_t count,
                                      size_t batch, size_t hw);
```

Edit `src/AI/neural_network/operators/channel_slice_operator.cpp` — 追加实现：

```cpp
mylib::result<void> ChannelSliceOperator::copy_into_gpu(
    const gpu::GpuTensor& src, gpu::GpuTensor& dst,
    size_t src_off, size_t dst_off, size_t count,
    size_t batch, size_t hw) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || !src.has_gpu_buffer() || !dst.has_gpu_buffer()) {
        return mylib::result<void>::failure(
            mylib::error_code::unavailable, "ChannelSlice::copy_into_gpu: GPU 缓冲不可用");
    }
    if (count == 0 || batch == 0 || hw == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice::copy_into_gpu: 尺寸非法");
    }
    if (!src.has_shape() || src.shape().size() != 4) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice::copy_into_gpu: src 缺 4D shape");
    }
    const size_t C_src = src.shape()[1];
    if (src_off + count > C_src) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice::copy_into_gpu: src 区间越界");
    }
    // dst 通道数由元素总数反推（B 与 HW 已知）
    const size_t C_dst = dst.element_count() / (batch * hw);
    if (dst_off + count > C_dst) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, "ChannelSlice::copy_into_gpu: dst 区间越界");
    }
    const size_t total = batch * count * hw;

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    cfg.shader_source = (ctx.backend() == rhi::backend_type::directx12)
        ? gpu::shaders::k_channel_slice_hlsl
        : gpu::shaders::k_channel_slice_glsl;
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.name = "channel_slice_into";
    cfg.push_constants = {
        static_cast<uint32_t>(batch), static_cast<uint32_t>(C_src),
        static_cast<uint32_t>(C_dst), static_cast<uint32_t>(hw),
        static_cast<uint32_t>(src_off), static_cast<uint32_t>(dst_off),
        static_cast<uint32_t>(count), static_cast<uint32_t>(total)
    };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error, "ChannelSlice::copy_into_gpu 着色器设置失败");
    }
    disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(src.buffer()),
                      rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &dst.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(total), 1, 1);
    if (!dr.success) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            "ChannelSlice::copy_into_gpu 调度失败: " + dr.error_message);
    }
    return mylib::result<void>::success();
}
```

同时在 `test_gpu_channel_slice.cpp` 追加一个用例验证 `copy_into_gpu`（写入 `[2,4,2,2]` 的 `[1,3)` 区间，其 `[0]` 通道保持 0）：

```cpp
DEBUG_TEST_F(gpu_channel_slice_fixture, copy_into_gpu_writes_region_only) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto src_cpu = make_seq({2, 6, 2, 2});
    auto dst_cpu = make_seq({2, 4, 2, 2});

    gpu::GpuTensor src_g, dst_g;
    DEBUG_EXPECT_TRUE(ctx.allocate_gpu_tensor(src_g, src_cpu.size(), LayoutKind::image));
    src_g.set_host(src_cpu.values(), LayoutKind::image);
    src_g.set_shape({2, 6, 2, 2});
    DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(src_g));

    DEBUG_EXPECT_TRUE(ctx.allocate_gpu_tensor(dst_g, dst_cpu.size(), LayoutKind::image));
    dst_g.set_host(dst_cpu.values(), LayoutKind::image);
    dst_g.set_shape({2, 4, 2, 2});
    DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(dst_g));

    operators::ChannelSliceOperator op;
    op.set_compute_device(compute::compute_device::RHI);
    auto r = op.copy_into_gpu(src_g, dst_g, /*src_off=*/2, /*dst_off=*/1,
                             /*count=*/3, /*batch=*/2, /*hw=*/4);
    DEBUG_EXPECT_TRUE(r.ok());

    gpu::GpuTensor dl = dst_g.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(dl));
    // 通道 0（每样本 4 个元素）未被写入，应保持原值
    DEBUG_EXPECT_FLOAT_EQ(dl.host_data()[0], dst_cpu.data()[0], 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(dl.host_data()[4], dst_cpu.data()[4], 1e-6f);
    // 通道 1..3 应等于 src 的通道 2..4
    DEBUG_EXPECT_FLOAT_EQ(dl.host_data()[4 * 1], src_cpu.data()[2 * 4], 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(dl.host_data()[4 * 3 + 3], src_cpu.data()[4 * 4 + 3], 1e-6f);
}
```

- [ ] **Step 2: 改造 C2f 头文件**

Edit `include/AI/neural_network/operators/c2f_operator.h`：

1. 类声明改为多继承，并加 include：

```cpp
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/operators/channel_slice_operator.h"
#include "AI/neural_network/operators/elementwise_add_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/basic/parameter.h"
```

2. 类头改为：

```cpp
class C2fOperator : public CompositeOperator, public gpu::GpuOperator {
```

3. 在 `private:` 之前加入 public 段：

```cpp
    // ── GPU 快路径（设备感知入口）──
    bool supports_gpu() const override { return true; }
    mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;
    mylib::result<gpu::GpuTensor> backward_gpu_tensor(
        const gpu::GpuTensor& grad_output) override;
    // 回退 CPU backward 前按需取回：下载驻留 flows 重建 CPU 反向缓存，
    // 并遍历真实子算子调 sync
    bool sync_cpu_backward_cache_from_gpu() override;
```

4. 在 `private:` 段末尾加入：

```cpp
    // ── GPU 编排子算子（经 create_sub 由 registry 构造，配置驱动）──
    // 不加入 subs_：避免污染参数收集与真实子链遍历
    std::shared_ptr<ChannelSliceOperator> slice_op_;
    std::shared_ptr<ElementwiseAddOperator> add_op_;

    // ── GPU 前向驻留缓冲 ──
    gpu::ComputeOutput gpu_cv1_out_;                 // cv1 输出 [B, out_channels, H, W]
    std::vector<gpu::ComputeOutput> gpu_flows_;      // f0..f_{n+1}，各 [B, hidden, H, W]
    gpu::ComputeOutput gpu_cat_;                     // cat 输出 [B, (n+2)*hidden, H, W]
    bool gpu_forward_valid_ = false;
```

- [ ] **Step 3: 在 `setup` 末尾追加编排子算子构造**

Edit `src/AI/neural_network/operators/c2f_operator.cpp` — 在 `setup` 的 `return mylib::result<void>::success();`（第 221 行）之前插入：

```cpp
    // ── GPU 编排子算子：通道切片 + 逐元素加（经 registry 构造，配置驱动）──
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
```

- [ ] **Step 4: 写失败测试**

Create `tests/ai/neural_network/test_gpu_c2f.cpp`：

```cpp
// test_gpu_c2f.cpp - C2f 复合算子 GPU 前向/反向对拍测试
//
// 验证：
// - C2f forward_device 输出与 CPU forward 一致
// - C2f backward_gpu_tensor 的 dX 与 CPU backward 一致（Task 5 添加）
//
// 编译：cmake --build build --config Release --target test_gpu_c2f

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/basic/parameter.h"

#include <iostream>
#include <vector>
#include <random>
#include <cmath>

using namespace AI::neural_network;

static constexpr float k_diff_threshold = 1e-3f;

class gpu_c2f_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        ensure_built_in_registered();
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

static Tensor make_input(const std::vector<size_t>& shape, unsigned seed = 42) {
    Tensor t(shape);
    std::mt19937 rng(seed);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = (static_cast<float>(rng() % 2000) / 1000.0f) - 1.0f;
    }
    return t;
}

// 构造 C2f（in=8, out=8, n=2, shortcut=true）。
// 注意：DEBUG_EXPECT_* 断言宏只在 DEBUG_TEST_F 用例体内可用，
// 故此处返回 bool，由调用方在用例体内断言。
static bool build_c2f(operators::C2fOperator& op, std::mt19937& rng) {
    OperatorConfig cfg;
    cfg.type = "c2f";
    cfg.params["in_channels"]  = 8;
    cfg.params["out_channels"] = 8;
    cfg.params["n"]            = 2;
    cfg.params["shortcut"]     = true;
    if (!op.setup(cfg).ok()) return false;
    if (!op.init_params(rng).ok()) return false;
    return true;
}

DEBUG_TEST_F(gpu_c2f_fixture, c2f_forward_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::C2fOperator op_c;
    operators::C2fOperator op_g;
    std::mt19937 r1(77), r2(77);
    DEBUG_EXPECT_TRUE(build_c2f(op_c, r1));
    DEBUG_EXPECT_TRUE(build_c2f(op_g, r2));

    auto in = make_input({1, 8, 8, 8}, 3);

    auto cpu_r = op_c.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());

    op_g.set_compute_device(compute::compute_device::RHI);
    auto gpu_r = op_g.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());

    auto dl = gpu_r.value().gpu.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(dl));

    DEBUG_EXPECT_EQ(dl.host_data().size(), cpu_r.value().size());
    float max_diff = 0.0f;
    for (size_t i = 0; i < cpu_r.value().size(); ++i) {
        max_diff = std::max(max_diff, std::fabs(dl.host_data()[i] - cpu_r.value().data()[i]));
    }
    std::cout << "[C2f forward] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
```

- [ ] **Step 5: 运行测试确认失败**

Run: `cmake --build build --config Release --target test_gpu_c2f`
Expected: FAIL — `C2fOperator::forward_device` / `supports_gpu` 未实现（未 override，`supports_gpu()` 仍为 false，编译器报 `forward_device` 是新的非虚成员或链接错误）

- [ ] **Step 6: 实现 `forward_device`**

Edit `src/AI/neural_network/operators/c2f_operator.cpp` — 在文件末尾（`} // namespace` 之前）追加：

```cpp
// ==============================================================================
// GPU 快路径：子链 forward_device 委托（分支驻留，零冗余传输）
// 对应 CPU 版 forward（本文件第 322-402 行）的 GPU 镜像
// ==============================================================================

mylib::result<gpu::ComputeOutput> C2fOperator::forward_device(
    const gpu::ComputeInput& in) {
    auto& ctx = compute::compute_context::instance();
    const bool want_gpu = (compute_device() == compute::compute_device::RHI)
        && ctx.available() && slice_op_ && add_op_ && in_channels_ > 0
        && (out_channels_ % 2 == 0);
    if (!want_gpu) {
        if (!in.has_cpu()) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::unavailable, "C2f GPU 回退缺少 CPU 输入");
        }
        auto r = forward(in.cpu);
        if (!r.ok()) {
            return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
        }
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::cpu_result(r.value(), in.layout));
    }

    // 设备下发：真实子算子链 + 编排子算子
    auto push_device = [this](OperatorBase* sub) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub)) {
            gop->set_compute_device(compute_device());
        }
    };
    for (auto& sub : subs_) push_device(sub.get());
    push_device(slice_op_.get());
    push_device(add_op_.get());

    // 形状：[B, C_in, H, W]，cv1 为 1x1/1/pad0 → 空间尺寸不变
    if (!in.gpu.has_shape() || in.gpu.shape().size() != 4) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument, "C2f GPU: 输入缺少 4D shape");
    }
    const size_t B = in.gpu.shape()[0];
    const size_t H = in.gpu.shape()[2];
    const size_t W = in.gpu.shape()[3];
    const size_t h = out_channels_ / 2;
    const size_t HW = H * W;

    // ── cv1: conv → bn → silu → cv1_out [B, out_channels, H, W]（GPU 驻留）──
    auto r0 = cv1_ops_[0]->forward_device(in);
    if (!r0.ok()) return mylib::result<gpu::ComputeOutput>::failure(
        r0.error(), "C2f GPU: cv1 conv 失败: " + r0.message());
    auto r1 = cv1_ops_[1]->forward_device(
        gpu::ComputeInput::from_gpu(r0.value().gpu, r0.value().layout));
    if (!r1.ok()) return mylib::result<gpu::ComputeOutput>::failure(
        r1.error(), "C2f GPU: cv1 bn 失败: " + r1.message());
    auto r2 = cv1_ops_[2]->forward_device(
        gpu::ComputeInput::from_gpu(r1.value().gpu, r1.value().layout));
    if (!r2.ok()) return mylib::result<gpu::ComputeOutput>::failure(
        r2.error(), "C2f GPU: cv1 silu 失败: " + r2.message());
    gpu_cv1_out_ = r2.value();
    gpu_cv1_out_.gpu.set_shape({B, out_channels_, H, W});

    // ── chunk(2)：f0 = [0,h)，f1 = [h,2h)（GPU 驻留）──
    gpu_flows_.clear();
    gpu_flows_.resize(n_ + 2);
    {
        slice_op_->set_slice(0, 0, h);
        auto f = slice_op_->forward_device(
            gpu::ComputeInput::from_gpu(gpu_cv1_out_.gpu, gpu_cv1_out_.layout));
        if (!f.ok()) return mylib::result<gpu::ComputeOutput>::failure(
            f.error(), "C2f GPU: chunk f0 失败: " + f.message());
        gpu_flows_[0] = f.value();
        gpu_flows_[0].gpu.set_shape({B, h, H, W});

        slice_op_->set_slice(h, 0, h);
        auto f2 = slice_op_->forward_device(
            gpu::ComputeInput::from_gpu(gpu_cv1_out_.gpu, gpu_cv1_out_.layout));
        if (!f2.ok()) return mylib::result<gpu::ComputeOutput>::failure(
            f2.error(), "C2f GPU: chunk f1 失败: " + f2.message());
        gpu_flows_[1] = f2.value();
        gpu_flows_[1].gpu.set_shape({B, h, H, W});
    }

    // ── n 个 Bottleneck：整批处理 flows.back()，可选 shortcut ──
    for (size_t i = 0; i < n_; ++i) {
        auto& bops = bottleneck_ops_[i];
        auto cur = gpu::ComputeInput::from_gpu(
            gpu_flows_[i + 1].gpu, gpu_flows_[i + 1].layout);
        for (size_t k = 0; k < bops.size(); ++k) {
            auto r = bops[k]->forward_device(cur);
            if (!r.ok()) return mylib::result<gpu::ComputeOutput>::failure(
                r.error(), "C2f GPU: bottleneck[" + std::to_string(i) + "] 第"
                + std::to_string(k) + " 子算子失败: " + r.message());
            cur = gpu::ComputeInput::from_gpu(r.value().gpu, r.value().layout);
        }

        gpu::ComputeOutput bn_out;
        bn_out.device = compute::compute_device::RHI;
        bn_out.layout = gpu_flows_[i + 1].layout;
        bn_out.gpu = cur.gpu;
        bn_out.gpu.set_shape({B, h, H, W});

        if (shortcut_) {
            std::vector<gpu::ComputeInput> add_in = {
                gpu::ComputeInput::from_gpu(bn_out.gpu, bn_out.layout),
                gpu::ComputeInput::from_gpu(gpu_flows_[i + 1].gpu, gpu_flows_[i + 1].layout)
            };
            auto add_r = add_op_->forward_multi_device(add_in);
            if (!add_r.ok()) return mylib::result<gpu::ComputeOutput>::failure(
                add_r.error(), "C2f GPU: bottleneck[" + std::to_string(i)
                + "] shortcut add 失败: " + add_r.message());
            gpu_flows_[i + 2] = add_r.value();
        } else {
            gpu_flows_[i + 2] = bn_out;
        }
        gpu_flows_[i + 2].gpu.set_shape({B, h, H, W});
    }

    // ── cat：把 f0..f_{n+1} 逐段写入 cat 缓冲的 [i*h, (i+1)*h) ──
    const size_t cat_c = (n_ + 2) * h;
    if (!ctx.allocate_gpu_tensor(gpu_cat_.gpu, B * cat_c * HW, in.layout)) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, ctx.last_error());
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

    // ── cv2: conv → bn → silu ──
    auto c0 = cv2_ops_[0]->forward_device(
        gpu::ComputeInput::from_gpu(gpu_cat_.gpu, gpu_cat_.layout));
    if (!c0.ok()) return mylib::result<gpu::ComputeOutput>::failure(
        c0.error(), "C2f GPU: cv2 conv 失败: " + c0.message());
    auto c1 = cv2_ops_[1]->forward_device(
        gpu::ComputeInput::from_gpu(c0.value().gpu, c0.value().layout));
    if (!c1.ok()) return mylib::result<gpu::ComputeOutput>::failure(
        c1.error(), "C2f GPU: cv2 bn 失败: " + c1.message());
    auto c2 = cv2_ops_[2]->forward_device(
        gpu::ComputeInput::from_gpu(c1.value().gpu, c1.value().layout));
    if (!c2.ok()) return mylib::result<gpu::ComputeOutput>::failure(
        c2.error(), "C2f GPU: cv2 silu 失败: " + c2.message());

    gpu_forward_valid_ = true;
    return c2;
}
```

- [ ] **Step 7: 追加测试目标并编译运行**

在 `tests/ai/neural_network/CMakeLists.txt` 末尾追加 `test_gpu_c2f` 的「五件套」（照 Task 1 Step 9 模板替换名称）。

Run: `cmake --build build --config Release --target test_gpu_c2f`
Expected: 编译成功

Run: `build\tests\Release\neural_network\test_gpu_c2f.exe`
Expected: `[  PASSED  ] 1`，`[C2f forward] max_diff` < 1e-3

- [ ] **Step 8: 提交**

```bash
git add include/AI/neural_network/operators/channel_slice_operator.h \
        src/AI/neural_network/operators/channel_slice_operator.cpp \
        tests/ai/neural_network/test_gpu_channel_slice.cpp \
        include/AI/neural_network/operators/c2f_operator.h \
        src/AI/neural_network/operators/c2f_operator.cpp \
        tests/ai/neural_network/test_gpu_c2f.cpp \
        tests/ai/neural_network/CMakeLists.txt
git commit -m "feat(neural_network): C2f GPU 驻留前向（cv1→chunk→bottleneck→cat→cv2 全链子算子委托）"
```

---

### Task 5: C2f GPU 反向（全 GPU 张量编排）

**Covers:** S5, S7

**Files:**
- Modify: `src/AI/neural_network/operators/c2f_operator.cpp`（`backward_gpu_tensor` + `sync_cpu_backward_cache_from_gpu`）
- Test: `tests/ai/neural_network/test_gpu_c2f.cpp`（追加反向用例）

**Interfaces:**
- Consumes: `cv1_ops_`/`bottleneck_ops_`/`cv2_ops_` 各子算子的 `backward_gpu_tensor`（Task 3 产出）、`slice_op_->copy_into_gpu`、`add_op_->forward_multi_device`
- Produces: `mylib::result<gpu::GpuTensor> C2fOperator::backward_gpu_tensor(const gpu::GpuTensor&)` — 返回 GPU 上的 dX；`bool C2fOperator::sync_cpu_backward_cache_from_gpu()`

- [ ] **Step 1: 在测试中追加反向用例**

Edit `tests/ai/neural_network/test_gpu_c2f.cpp` — 在 `main` 之前追加：

```cpp
DEBUG_TEST_F(gpu_c2f_fixture, c2f_backward_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::C2fOperator op_c;
    operators::C2fOperator op_g;
    std::mt19937 r1(91), r2(91);
    DEBUG_EXPECT_TRUE(build_c2f(op_c, r1));
    DEBUG_EXPECT_TRUE(build_c2f(op_g, r2));

    auto in   = make_input({1, 8, 8, 8}, 21);
    auto grad = make_input({1, 8, 8, 8}, 22);

    // CPU 参考
    DEBUG_EXPECT_TRUE(op_c.forward(in).ok());
    auto cpu_dx = op_c.backward(grad);
    DEBUG_EXPECT_TRUE(cpu_dx.ok());

    // GPU：前向 + 反向
    op_g.set_compute_device(compute::compute_device::RHI);
    auto fwd = op_g.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(fwd.ok());

    gpu::GpuTensor gpu_grad;
    DEBUG_EXPECT_TRUE(ctx.allocate_gpu_tensor(gpu_grad, grad.size(), LayoutKind::image));
    gpu_grad.set_host(grad.values(), LayoutKind::image);
    gpu_grad.set_shape({1, 8, 8, 8});
    DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(gpu_grad));

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op_g);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    auto gpu_dx = gop->backward_gpu_tensor(gpu_grad);
    DEBUG_EXPECT_TRUE(gpu_dx.ok());
    DEBUG_EXPECT_TRUE(gpu_dx.value().has_gpu_buffer());

    auto dl = gpu_dx.value().share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(dl));

    DEBUG_EXPECT_EQ(dl.host_data().size(), cpu_dx.value().size());
    float max_diff = 0.0f;
    for (size_t i = 0; i < cpu_dx.value().size(); ++i) {
        max_diff = std::max(max_diff, std::fabs(dl.host_data()[i] - cpu_dx.value().data()[i]));
    }
    std::cout << "[C2f backward] grad_input max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);

    // 参数梯度仍在核内累积到 Parameter（Optimizer 契约）
    const auto& gp = op_g.parameters();
    DEBUG_EXPECT_TRUE(!gp.empty());
}
```

- [ ] **Step 2: 运行测试确认失败**

Run: `cmake --build build --config Release --target test_gpu_c2f`
Expected: 编译通过；运行 FAIL — `backward_gpu_tensor` 走默认实现返回 `failure`

- [ ] **Step 3: 实现 `backward_gpu_tensor` 与 `sync_cpu_backward_cache_from_gpu`**

Edit `src/AI/neural_network/operators/c2f_operator.cpp` — 在 `forward_device` 之后追加：

```cpp
// ==============================================================================
// GPU 反向：全 GPU 张量编排（对应 CPU 版 backward 的镜像）
// ==============================================================================

mylib::result<gpu::GpuTensor> C2fOperator::backward_gpu_tensor(
    const gpu::GpuTensor& grad_output) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || !slice_op_ || !add_op_ || !gpu_forward_valid_) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "C2f GPU 反向不可用（缺前向驻留或上下文）");
    }
    if (!grad_output.has_shape() || grad_output.shape().size() != 4) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "C2f GPU 反向: 梯度缺少 4D shape");
    }
    const size_t B = grad_output.shape()[0];
    const size_t H = grad_output.shape()[2];
    const size_t W = grad_output.shape()[3];
    const size_t h = out_channels_ / 2;
    const size_t HW = H * W;

    // ── 1. cv2 逆序 backward → grad_cat [B, (n+2)h, H, W] ──
    auto g = grad_output.share_buffer();
    for (auto it = cv2_ops_.rbegin(); it != cv2_ops_.rend(); ++it) {
        auto* gop = dynamic_cast<gpu::GpuOperator*>(it->get());
        if (!gop) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::unavailable, "C2f GPU 反向: cv2 子算子不支持 GPU");
        }
        auto r = gop->backward_gpu_tensor(g);
        if (!r.ok()) return mylib::result<gpu::GpuTensor>::failure(
            r.error(), "C2f GPU 反向: cv2 backward 失败: " + r.message());
        g = r.value().share_buffer();
    }
    const size_t cat_c = (n_ + 2) * h;
    g.set_shape({B, cat_c, H, W});

    // ── 2. 拆分 grad_cat 为 (n+2) 份 ──
    std::vector<gpu::GpuTensor> grad_f(n_ + 2);
    for (size_t i = 0; i < n_ + 2; ++i) {
        if (!ctx.allocate_gpu_tensor(grad_f[i], B * h * HW, LayoutKind::image)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
        grad_f[i].set_shape({B, h, H, W});
        auto w = slice_op_->copy_into_gpu(g, grad_f[i], /*src_off=*/i * h, /*dst_off=*/0,
                                          /*count=*/h, /*batch=*/B, /*hw=*/HW);
        if (!w.ok()) return mylib::result<gpu::GpuTensor>::failure(
            w.error(), "C2f GPU 反向: grad 拆分第 " + std::to_string(i) + " 段失败");
    }

    // ── 3. 逆序 bottleneck（shortcut 恒等分支梯度累加）──
    for (int i = static_cast<int>(n_) - 1; i >= 0; --i) {
        gpu::GpuTensor g_out = grad_f[static_cast<size_t>(i) + 2].share_buffer();

        // 经 bottleneck 路径反传
        auto g_res = g_out.share_buffer();
        for (auto it = bottleneck_ops_[static_cast<size_t>(i)].rbegin();
             it != bottleneck_ops_[static_cast<size_t>(i)].rend(); ++it) {
            auto* gop = dynamic_cast<gpu::GpuOperator*>(it->get());
            if (!gop) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::unavailable,
                    "C2f GPU 反向: bottleneck 子算子不支持 GPU");
            }
            auto r = gop->backward_gpu_tensor(g_res);
            if (!r.ok()) return mylib::result<gpu::GpuTensor>::failure(
                r.error(), "C2f GPU 反向: bottleneck[" + std::to_string(i)
                + "] backward 失败: " + r.message());
            g_res = r.value().share_buffer();
        }
        g_res.set_shape({B, h, H, W});

        // grad_f[i+1] += g_res
        {
            std::vector<gpu::ComputeInput> add_in = {
                gpu::ComputeInput::from_gpu(grad_f[static_cast<size_t>(i) + 1], LayoutKind::image),
                gpu::ComputeInput::from_gpu(g_res, LayoutKind::image)
            };
            auto r = add_op_->forward_multi_device(add_in);
            if (!r.ok()) return mylib::result<gpu::GpuTensor>::failure(
                r.error(), "C2f GPU 反向: grad_f[" + std::to_string(i + 1)
                + "] 累加 bottleneck 梯度失败: " + r.message());
            grad_f[static_cast<size_t>(i) + 1] = r.value().gpu.share_buffer();
            grad_f[static_cast<size_t>(i) + 1].set_shape({B, h, H, W});
        }

        // shortcut 恒等分支：再累加 g_out
        if (shortcut_) {
            std::vector<gpu::ComputeInput> add_in = {
                gpu::ComputeInput::from_gpu(grad_f[static_cast<size_t>(i) + 1], LayoutKind::image),
                gpu::ComputeInput::from_gpu(g_out, LayoutKind::image)
            };
            auto r = add_op_->forward_multi_device(add_in);
            if (!r.ok()) return mylib::result<gpu::GpuTensor>::failure(
                r.error(), "C2f GPU 反向: grad_f[" + std::to_string(i + 1)
                + "] 累加恒等分支梯度失败: " + r.message());
            grad_f[static_cast<size_t>(i) + 1] = r.value().gpu.share_buffer();
            grad_f[static_cast<size_t>(i) + 1].set_shape({B, h, H, W});
        }
    }

    // ── 4. 合并 grad_f[0] / grad_f[1] → grad_cv1 [B, out_channels, H, W] ──
    gpu::GpuTensor grad_cv1;
    if (!ctx.allocate_gpu_tensor(grad_cv1, B * out_channels_ * HW, LayoutKind::image)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    grad_cv1.set_shape({B, out_channels_, H, W});
    for (size_t i = 0; i < 2; ++i) {
        auto w = slice_op_->copy_into_gpu(grad_f[i], grad_cv1, /*src_off=*/0,
                                          /*dst_off=*/i * h, /*count=*/h,
                                          /*batch=*/B, /*hw=*/HW);
        if (!w.ok()) return mylib::result<gpu::GpuTensor>::failure(
            w.error(), "C2f GPU 反向: grad_cv1 合并第 " + std::to_string(i) + " 段失败");
    }

    // ── 5. cv1 逆序 backward → grad_input ──
    auto gc = grad_cv1.share_buffer();
    for (auto it = cv1_ops_.rbegin(); it != cv1_ops_.rend(); ++it) {
        auto* gop = dynamic_cast<gpu::GpuOperator*>(it->get());
        if (!gop) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::unavailable, "C2f GPU 反向: cv1 子算子不支持 GPU");
        }
        auto r = gop->backward_gpu_tensor(gc);
        if (!r.ok()) return mylib::result<gpu::GpuTensor>::failure(
            r.error(), "C2f GPU 反向: cv1 backward 失败: " + r.message());
        gc = r.value().share_buffer();
    }

    return mylib::result<gpu::GpuTensor>::success(std::move(gc));
}

// ==============================================================================
// 回退 CPU backward 前惰性取回：下载驻留 flows + 遍历真实子算子重建 CPU 反向缓存
// ==============================================================================

bool C2fOperator::sync_cpu_backward_cache_from_gpu() {
    // CPU 反向缓存已就绪（CPU 前向）→ 无需取回
    if (!cached_flows_.empty()) return true;
    if (!gpu_forward_valid_ || gpu_flows_.size() != n_ + 2) return false;

    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) return false;

    // 下载各分支缓冲，重建 cached_flows_（仅回退时这一次下载）
    std::vector<Tensor> flows;
    flows.reserve(gpu_flows_.size());
    for (const auto& co : gpu_flows_) {
        if (!co.has_gpu() || !co.gpu.has_shape() || co.gpu.shape().empty()) return false;
        gpu::GpuTensor copy = co.gpu.share_buffer();
        if (!ctx.download_from_gpu(copy)) return false;
        Tensor t(copy.shape());
        const size_t n = std::min(t.size(), copy.host_data().size());
        std::copy(copy.host_data().begin(),
                  copy.host_data().begin() + static_cast<std::ptrdiff_t>(n),
                  t.data());
        flows.push_back(std::move(t));
    }
    cached_flows_ = std::move(flows);

    // 真实子算子 CPU 反向缓存重建（conv 重建 cached_input_/cached_col_，
    // bn 重建 xhat/统计，silu 重建 sigmoid）
    for (auto& sub : subs_) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            if (!gop->sync_cpu_backward_cache_from_gpu()) return false;
        }
    }
    return true;
}
```

- [ ] **Step 4: 运行测试确认通过**

Run: `cmake --build build --config Release --target test_gpu_c2f`
Expected: 编译成功

Run: `build\tests\Release\neural_network\test_gpu_c2f.exe`
Expected: `[  PASSED  ] 2`，`[C2f forward] max_diff` 与 `[C2f backward] grad_input max_diff` 均 < 1e-3

- [ ] **Step 5: 回归 `test_operators`（C2f CPU 路径不得变化）**

Run: `cmake --build build --config Release --target test_operators` 然后运行该 exe
Expected: 全 PASSED（C2f 的 CPU `forward`/`backward` 行为不变）

- [ ] **Step 6: 提交**

```bash
git add src/AI/neural_network/operators/c2f_operator.cpp \
        include/AI/neural_network/operators/c2f_operator.h \
        tests/ai/neural_network/test_gpu_c2f.cpp
git commit -m "feat(neural_network): C2f GPU 反向全张量编排（grad 拆分/回填 + 分支累加，全程不出 GPU）"
```

---

### Task 6: DAGTrainer 反向设备感知路径

**Covers:** S6, S7

**Files:**
- Modify: `src/AI/neural_network/training/dag_trainer.cpp`（`backward_once`，约 486-574 行）

**Interfaces:**
- Consumes: `gpu::GpuOperator::backward_gpu_tensor`（Task 3）、`operators::ElementwiseAddOperator::add_gpu`（Task 2）、`runtime::TensorRouter::store_compute/get_compute/has_compute`（已存在）
- Produces: 反向循环中的 GPU 常驻梯度路径；**`use_gpu == false` 时行为与改动前逐字节一致**

> **改动策略（严格遵守「CPU 路径一行不改」）**：新增分支**插在既有 `const Tensor& grad_in = dag_state_->grad_router.get(op_name);`（第 498 行）之前**，成功即 `continue`，失败则原样落到下方既有代码。既有第 494-574 行**一行都不修改**。因此 `use_gpu == false` 的训练路径完全不受影响。

- [ ] **Step 1: 加 include**

Edit `src/AI/neural_network/training/dag_trainer.cpp` — 在既有 include 区追加：

```cpp
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/operators/elementwise_add_operator.h"
```

> 头文件均带 `#pragma once`，重复包含无害；按原样追加这两行即可。

- [ ] **Step 2: 插入 GPU 常驻反向分支**

Edit `src/AI/neural_network/training/dag_trainer.cpp` — 在 `backward_once` 循环体内、`if (!dag_state_->grad_router.has(op_name)) continue;` **之前**插入：

```cpp
            // ── GPU 常驻反向路径（新增；失败则原样落到下方既有 CPU 路径）──
            // 语义：梯度已在 GPU 上则零传输复用；否则由 CPU 梯度上传一次。
            // 成功后以 store_compute 写回上游，使 conv→bn→silu→c2f 链保持 GPU 驻留。
            // use_gpu == false 时整段不执行，CPU 训练行为与改动前完全一致。
            if (use_gpu && deps.size() <= 1 && op->supports_gpu()) {
                if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get())) {
                    auto& ctx = compute::compute_context::instance();
                    gpu::GpuTensor g_grad;
                    bool have_grad = false;

                    // 1) 优先复用常驻 GPU 梯度（零传输）
                    if (ctx.available() && dag_state_->grad_router.has_compute(op_name)) {
                        const auto& co = dag_state_->grad_router.get_compute(op_name);
                        if (co.has_gpu()) {
                            g_grad = co.gpu.share_buffer();
                            have_grad = true;
                        }
                    }
                    // 2) 否则从 CPU 梯度上传一次
                    if (!have_grad && ctx.available() && dag_state_->grad_router.has(op_name)) {
                        const Tensor& g_cpu = dag_state_->grad_router.get(op_name);
                        if (g_cpu.size() > 0 && g_cpu.ndim() > 0 &&
                            ctx.allocate_gpu_tensor(g_grad, g_cpu.size(), LayoutKind::image)) {
                            g_grad.set_host(g_cpu.values(), LayoutKind::image);
                            g_grad.set_shape(g_cpu.shape());
                            have_grad = ctx.upload_to_gpu(g_grad);
                        }
                    }

                    if (have_grad) {
                        auto gb = gop->backward_gpu_tensor(g_grad);
                        if (gb.ok() && deps.size() == 1) {
                            auto gpu_dx = gb.value();
                            const std::string& upstream_name = deps[0];

                            // 上游已有 GPU 梯度 → 在 GPU 上累加；否则直接落盘
                            bool accumulated = false;
                            if (dag_state_->grad_router.has_compute(upstream_name)) {
                                const auto& prev =
                                    dag_state_->grad_router.get_compute(upstream_name);
                                if (prev.has_gpu()) {
                                    auto sum = operators::ElementwiseAddOperator::add_gpu(
                                        prev.gpu, gpu_dx);
                                    if (sum.ok()) {
                                        dag_state_->grad_router.store_compute(upstream_name,
                                            gpu::ComputeOutput::gpu_result(
                                                sum.value(), prev.layout));
                                        accumulated = true;
                                    }
                                }
                            }
                            if (!accumulated) {
                                dag_state_->grad_router.store_compute(upstream_name,
                                    gpu::ComputeOutput::gpu_result(gpu_dx, LayoutKind::image));
                            }
                            continue;   // GPU 路径成功，跳过下方既有 CPU 路径
                        }
                    }
                    // GPU 路径不可用/失败 → 落到下方既有 CPU 路径（不改动）
                }
            }

```

- [ ] **Step 3: 编译**

Run: `cmake --build build --config Release --target test_gpu_c2f`
Expected: 编译成功（`dag_trainer.cpp` 属 `mylib_ai_neural_network`，会被一并重编）

- [ ] **Step 4: 断言内部算子已注册且 C2f 声明支持 GPU**

在 `tests/ai/neural_network/test_gpu_c2f.cpp` 追加一个**真实断言**用例：

```cpp
#include "AI/neural_network/registry/operator_registry.h"

DEBUG_TEST_F(gpu_c2f_fixture, internal_ops_registered_and_c2f_gpu_capable) {
    // 新原语已注册（配置驱动：可由 config 按类型引用）
    DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered("_channel_slice"));
    DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered("_elementwise_add"));
    DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered("c2f"));

    // C2f 声明支持 GPU 快路径
    auto created = registry::OperatorRegistry::create("c2f");
    DEBUG_EXPECT_TRUE(created.ok());
    DEBUG_EXPECT_TRUE(created.value()->supports_gpu());

    // 两个新原语同样声明支持 GPU
    auto sl = registry::OperatorRegistry::create("_channel_slice");
    DEBUG_EXPECT_TRUE(sl.ok());
    DEBUG_EXPECT_TRUE(sl.value()->supports_gpu());

    auto ea = registry::OperatorRegistry::create("_elementwise_add");
    DEBUG_EXPECT_TRUE(ea.ok());
    DEBUG_EXPECT_TRUE(ea.value()->supports_gpu());
}
```

> 说明：DAGTrainer 反向设备感知路径的**真实端到端断言**放在 Task 7 Step 3 —— 以 `test_gpu_cpu_benchmark_dx12` 的 `dispatch_count` 增量、GPU 引擎利用率与端到端耗时作为证据。此处只做「注册 + 能力声明」的确定性断言，避免出现不校验任何行为的空转用例。

- [ ] **Step 5: 提交**

```bash
git add src/AI/neural_network/training/dag_trainer.cpp \
        tests/ai/neural_network/test_gpu_c2f.cpp
git commit -m "feat(neural_network): DAGTrainer 反向设备感知路径（GPU 张量梯度常驻 + GPU 累加，CPU 路径不改）"
```

---

### Task 7: 静默回退可见化 + 端到端验收 + 文档同步

**Covers:** S7, S8, S11

**Files:**
- Modify: `src/AI/neural_network/operators/conv2d_operator.cpp`（回退日志）
- Modify: `src/AI/neural_network/operators/batch_norm_operator.cpp`（回退日志）
- Modify: `src/AI/neural_network/operators/silu_operator.cpp`（回退日志）
- Modify: `CONTEXT.md`
- Modify: `docs/开发手册/ai/neural_network/README.md`

- [ ] **Step 1: 给三处静默 CPU 回退补可观测日志**

以 `conv2d_operator.cpp` 为例（`forward_device` 第 926-943 行）——在 CPU 回退分支前加一条 `_war` 级别日志：

```cpp
    if (!in.has_cpu()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, "Conv2d GPU 回退缺少 CPU 输入");
    }
    // 静默回退可见化：记录一次原因，避免「零告警但实际大量回退」的盲区
    print(MES::_war, "<Conv2d> GPU 路径回退 CPU: {}", gout.message());
    auto r = forward(in.cpu);
```

`batch_norm_operator.cpp:544-561` 与 `silu_operator.cpp:79-96` 同法各加一条。

> 注意：`gout` 是 `run_gpu_forward` 的返回值；若局部变量名不同，按实际命名调整。日志级别用 `_war`（默认可见），不要用 `_log`。

- [ ] **Step 2: 编译并对拍数值**

Run: `cmake --build build --config Release --target test_gpu_c2f`
Expected: 编译成功；运行 `test_gpu_c2f.exe` → `[  PASSED  ] 2`

- [ ] **Step 3: 端到端验收（DX12）**

Run: `cmake --build build --config Release --target test_gpu_cpu_benchmark_dx12`
Expected: 编译成功

Run（从仓库根，因测试用 `examples/...` 相对路径）:
```
.\build\tests\Release\neural_network\test_gpu_cpu_benchmark_dx12.exe *> build\bench_dx12_c2f.log
```
Expected（对照改动前基线）：
- `GPU 真实 dispatch 次数` 应显著上升（基线：训练 2250 / 推理融合关 4650）
- GPU 引擎利用率峰值应明显高于基线 15.27%
- **DX12 训练耗时应从基线「慢 1.82x」转为优于 CPU**（基线 CPU 14869 ms / DX12 27124 ms）
- 两端 loss 应**不再完全相同**（异构浮点路径差异显现，这反而是 GPU 真实参与的正面信号）
- 训练 loss 仍稳定下降、有限

- [ ] **Step 4: GPU 利用率复采（与基线同法）**

用 Step 3 的进程级采样命令复测，确认峰值利用率提升：

```powershell
$exe = (Resolve-Path 'build\tests\Release\neural_network\test_gpu_cpu_benchmark_dx12.exe').Path
$p = Start-Process -FilePath $exe -WorkingDirectory (Get-Location).Path -PassThru `
     -RedirectStandardOutput 'build\c2f_probe_out.txt' `
     -RedirectStandardError 'build\c2f_probe_err.txt' -NoNewWindow
$mx = 0.0
while (-not $p.HasExited) {
    try {
        $c = Get-Counter '\GPU Engine(*)\Utilization Percentage' -ErrorAction Stop
        $mine = $c.CounterSamples | Where-Object { $_.InstanceName -like "*pid_$($p.Id)*" }
        if ($mine) { $v = ($mine | Measure-Object CookedValue -Maximum).Maximum; if ($v -gt $mx) { $mx = $v } }
    } catch {}
    Start-Sleep -Milliseconds 400; $p.Refresh()
}
Write-Output ("peak_util={0}" -f [math]::Round($mx,2))
```

Expected: `peak_util` 明显 > 15.27

- [ ] **Step 5: GL 侧回归（共用 `compute_shader.h` 批处理路径）**

Run: `cmake --build build --config Release --target test_gpu_cpu_benchmark`
Expected: 编译成功

Run（仓库根）: `.\build\tests\Release\neural_network\test_gpu_cpu_benchmark.exe *> build\bench_gl_c2f.log`
Expected: 两端均可运行完成，loss 有限且下降；GL 侧输出与 CPU 对拍 max_diff 在阈值内

- [ ] **Step 6: 既有 GPU 测试回归**

Run: 逐个构建：
```
cmake --build build --config Release --target test_gpu_conv2d --target test_gpu_batch_norm --target test_operators
```
Expected: 全部编译成功；运行对应 exe 全 PASSED

- [ ] **Step 7: 更新文档**

Edit `CONTEXT.md` — 在「当前状态/最新版本」与「当前里程碑」中新增本轮里程碑，记录**验收口径修订**（对应 spec S11）：

```markdown
| **C2f 复合算子 GPU 前向+反向（全 GPU 张量编排）** | ✅ | ① 定位：GPU 后端与已有算子 GPU 核确在工作（DX12 dispatch 全成功、GPU 利用率峰值 15.27%），但 YOLOv8n 的 55 个卷积中有 48 个位于未 GPU 化的 C2f 内，GPU 覆盖率仅约 13%——这才是「GPU 占用≈0、速度与 CPU 一致」的根因；② 修复：新增 `_channel_slice`（通道区间拷贝）与 `_elementwise_add`（含 NaN/inf 防护）两个配置驱动原语，`GpuOperator` 新增 `backward_gpu_tensor`（GPU 张量进出），conv2d/bn/silu 实现 GPU 张量反向，`C2fOperator` 改为 `CompositeOperator + gpu::GpuOperator` 多继承并实现 GPU 驻留前向与反向，`DAGTrainer` 反向循环新增设备感知路径（CPU 路径一行不改）；③ 验收口径修订：原记录「训练 CPU/DX12 loss 均 22.8506→14.2169」曾被当作通过依据，实为 GPU 未有效参与的旁证，本轮起改用「GPU 利用率上升 + 端到端优于 CPU + loss 稳定下降」口径 |
```

并在「已知问题」中删除/更新「C2f 复合算子未 GPU 化」条目。

Edit `docs/开发手册/ai/neural_network/README.md` — 在 GPU 算子清单中把 `c2f` 从「未 GPU 化」移入已支持列表，并补充两个新内部算子的说明。

- [ ] **Step 8: 提交**

```bash
git add src/AI/neural_network/operators/conv2d_operator.cpp \
        src/AI/neural_network/operators/batch_norm_operator.cpp \
        src/AI/neural_network/operators/silu_operator.cpp \
        CONTEXT.md docs/开发手册/ai/neural_network/README.md
git commit -m "feat(neural_network): C2f GPU 化验收 + 静默回退可见化 + 文档口径修订"
```

---

## 计划自检

**1. Spec 覆盖**

| Spec 节 | 覆盖任务 |
|---|---|
| [S1] 目标与范围 | Task 4, Task 5（C2f 升级为 `CompositeOperator + GpuOperator`） |
| [S2] 新增 GPU 原语（配置驱动） | Task 1（`_channel_slice`）、Task 2（`_elementwise_add`） |
| [S3] GpuOperator 接口扩展 | Task 3 |
| [S4] C2f GPU 前向 | Task 4 |
| [S5] C2f GPU 反向 | Task 2（NaN 防护下沉）、Task 5 |
| [S6] DAGTrainer 反向设备感知路径 | Task 6 |
| [S7] 边界与回退 | Task 5（`sync_cpu_backward_cache_from_gpu`）、Task 6、Task 7 Step 1 |
| [S8] 验证 | Task 7 Step 2–6 |
| [S9] 风险与缓解 | 各任务内联约束（Global Constraints + 各任务「改动策略」注记） |
| [S10] 非目标 | Global Constraints（不动旧分支、不做 detect_head/upsample） |
| [S11] 验收口径修订提示 | Task 7 Step 7 |

无未覆盖的 spec 节；每个 `Covers:` 均指向真实存在的 spec 锚点。

**2. 占位符扫描**

已扫描：无 `TBD` / `TODO` / `待补` 等占位符；所有步骤均含可直接执行的具体代码或确切命令。

**3. 类型一致性**

- `GpuOperator::backward_gpu_tensor(const GpuTensor&) -> mylib::result<GpuTensor>` —— Task 3 定义，Task 4/5/6 一致使用。
- `ChannelSliceOperator::set_slice(size_t, size_t, size_t)` 与 `copy_into_gpu(const GpuTensor&, GpuTensor&, size_t, size_t, size_t, size_t, size_t) -> mylib::result<void>` —— Task 1 定义（`copy_into_gpu` 在 Task 4 Step 1 补充），Task 4/5 一致使用。
- `ElementwiseAddOperator::add_gpu(const GpuTensor&, const GpuTensor&) -> mylib::result<GpuTensor>` —— Task 2 定义，Task 6 使用。
- `compute_device()` / `set_compute_device()` / `supports_gpu()` 均为 `GpuOperator` / `OperatorBase` 既有成员，命名一致。
- 测试目标名 `test_gpu_channel_slice` / `test_gpu_elementwise_add` / `test_gpu_backward_tensor` / `test_gpu_c2f` 在源文件名、CMake `NAME`/`SOURCES`、`add_test` 三处一致。

**4. 已知计划风险（供实施者留意）**

- `CompositeOperator::create_sub` 的 setup 分派是**按类型名硬编码的 if/else**（`composite_operator.cpp:183-216`）。本计划**不修改它**——两个新算子都无需 setup（Task 4 Step 3 用类型化 setter / 空配置）。若实施者改为依赖 `setup(config)`，**必须**同时在该 if/else 链补分支，否则配置不生效。
- `Sub` 算子不加入 `subs_` 是刻意决定；若加入，`CompositeOperator::forward` 的默认按序执行会错误地把切片/加法算子串进 CPU 链（C2f 虽 override 了 `forward`，但 `parameters()`/`init_params`/`sync` 的遍历语义会被污染）。
- `concat` 类算子 ≤8 输入限制不适用于本计划：C2f 的 cat 用 `copy_into_gpu` 逐段写入，段数无上限。

