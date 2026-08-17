# GL Backward 性能优化实现计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将 GL backward 性能从 ~17.5s/epoch 优化至接近或优于 CPU ~8s/epoch，通过缓存 weights upload 和批量 dispatch 两种手段。

**Architecture:** 在 yolov8_network 内维护 per-conv-layer 的 GPU weights 缓存（仅 GPU 路径使用），避免每个 batch 重复上传权重。同时将 dispatcher 的 batch 循环从 yolov8_network 移入 dispatcher 内部，一次 dispatch 处理整个 batch。

**Tech Stack:** C++20, GLSL 430, OpenGL compute shader, RHI compute_shader_dispatcher

## Global Constraints

- weights_cache_ 仅在 GPU 路径使用，CPU 路径不涉及
- GLSL shader uniform 必须用 `push_constant_1_N` 命名格式
- 所有 uniform 参数类型必须为 `int`，浮点值用 `intBitsToFloat()` 转换
- `gpu_tensor` 不可拷贝，只能 move
- backward_sequential 串行执行各层，不使用 DAG 并行

## 文件清单

| 操作 | 文件 |
|------|------|
| 修改 | `include/AI/network/gpu/gpu_backward_dispatcher.h` |
| 修改 | `include/AI/network/Compatible/yolov8/yolov8_network.h` |
| 修改 | `tests/test_gpu_data_flow.cpp` |

---

### Task 1: Dispatcher 新增 batch-aware dispatch 方法

**Covers:** 方向B（批量 dispatch）

**Files:**
- Modify: `include/AI/network/gpu/gpu_backward_dispatcher.h:280-404`

**接口:**
- Consumes: 现有 `dispatch_conv2d_backward` 签名
- Produces: 新增 `dispatch_conv2d_backward_batched` 方法，接受 `int batch` 参数，处理整个 batch

- [ ] **Step 1: 在 gpu_backward_dispatcher.h 中添加 batch-aware 的 dispatch 方法**

在 `dispatch_conv2d_backward` 方法之前（约 line 227），添加新方法声明：

```cpp
// 批量 dispatch：一次处理整个 batch，减少 dispatch 次数
// 不复用 weights buffer，由调用方提供（通过 weights_buf 参数）
result<void> dispatch_conv2d_backward_batched(
    const gpu_tensor& weights_buf,  // 预上传的权重 buffer
    const std::vector<float>& input,
    const std::vector<float>& weights,
    const std::vector<float>& grad_output,
    std::vector<float>& grad_input,
    std::vector<float>& grad_weights,
    std::vector<float>& grad_bias,
    int batch, int in_channels, int out_channels,
    int height, int width, int kernel_size, int stride, int padding,
    int out_height, int out_width
);
```

- [ ] **Step 2: 实现 dispatch_conv2d_backward_batched**

在现有 `dispatch_conv2d_backward` 方法之后（约 line 404）添加实现。关键区别：
1. im2col 对整个 batch 展开：grad_input 的 im2col_G 是 `[OC*K*K, B*OH*OW]`，im2col_X 是 `[IC*K*K, B*OH*OW]`
2. 上传 3 个 buffer（weights 复用、im2col_G、im2col_X_T）+ 1 个 grad_output
3. 下载 grad_input（大小 `B*IC*K*K*OH*OW`）、grad_weights、grad_bias
4. shader 参数中 `N = B * OH*OW`（合并 batch 维度到 N 维）

```cpp
inline result<void> gpu_backward_dispatcher::dispatch_conv2d_backward_batched(
    const gpu_tensor& weights_buf,
    const std::vector<float>& input,
    const std::vector<float>& weights,
    const std::vector<float>& grad_output,
    std::vector<float>& grad_input,
    std::vector<float>& grad_weights,
    std::vector<float>& grad_bias,
    int batch, int in_channels, int out_channels,
    int height, int width, int kernel_size, int stride, int padding,
    int out_height, int out_width) {

    auto start = std::chrono::high_resolution_clock::now();

    int KK = out_channels * kernel_size * kernel_size;
    int OH_OW = out_height * out_width;
    int IC_KK = in_channels * kernel_size * kernel_size;
    int B_OH_OW = batch * OH_OW;  // batch 展开后的 N 维

    // ── Step 1: CPU端预计算整个 batch 的 im2col 矩阵 ──
    // im2col_G: [KK, B*OH*OW] — 每个 sample 的 grad_output 展开并拼接
    std::vector<float> im2col_G(KK * B_OH_OW);
    for (int b = 0; b < batch; ++b) {
        im2col_grad_output(grad_output.data() + b * out_channels * OH_OW,
                          im2col_G.data() + b * KK * OH_OW,
                          out_channels, out_height, out_width, kernel_size);
    }

    // im2col_X_T: [B*OH*OW, IC_KK] — 转置拼接
    std::vector<float> im2col_X(IC_KK * B_OH_OW);
    for (int b = 0; b < batch; ++b) {
        im2col_input(input.data() + b * in_channels * height * width,
                    im2col_X.data() + b * IC_KK * OH_OW,
                    in_channels, height, width, kernel_size, stride, padding, out_height, out_width);
    }
    // 转置
    std::vector<float> im2col_X_T(B_OH_OW * IC_KK);
    for (int r = 0; r < IC_KK; r++)
        for (int c = 0; c < B_OH_OW; c++)
            im2col_X_T[c * IC_KK + r] = im2col_X[r * B_OH_OW + c];

    // ── Step 2: 上传数据（weights 复用，不重新上传） ──
    auto im2col_G_buf = create_and_upload(im2col_G);
    if (!im2col_G_buf.ok()) return result<void>::failure(im2col_G_buf.error());
    auto im2col_X_T_buf = create_and_upload(im2col_X_T);
    if (!im2col_X_T_buf.ok()) return result<void>::failure(im2col_X_T_buf.error());
    auto grad_out_buf = create_and_upload(grad_output);
    if (!grad_out_buf.ok()) return result<void>::failure(grad_out_buf.error());

    // grad_input: [B*IC, OH*OW]
    size_t total_grad_in = static_cast<size_t>(batch) * in_channels * OH_OW;
    gpu_tensor grad_in_buf = device_mgr_->create_buffer(total_grad_in);
    std::fill(grad_in_buf.host_data.begin(), grad_in_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_in_buf); !r.ok()) return r;
    gpu_tensor grad_w_buf = device_mgr_->create_buffer(grad_weights.size());
    std::fill(grad_w_buf.host_data.begin(), grad_w_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_w_buf); !r.ok()) return r;
    gpu_tensor grad_b_buf = device_mgr_->create_buffer(grad_bias.size());
    std::fill(grad_b_buf.host_data.begin(), grad_b_buf.host_data.end(), 0.0f);
    if (auto r = device_mgr_->upload_to_gpu(grad_b_buf); !r.ok()) return r;

    constexpr int TILE = 16;

    // 1. grad_input: C[IC, B*OH*OW] = W^T[IC, OC*K*K] × im2col_G[OC*K*K, B*OH*OW]
    {
        std::string shader = shaders::get_conv2d_backward_input_shader();
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        int grid_x = (B_OH_OW + TILE - 1) / TILE;
        int grid_y = (in_channels + TILE - 1) / TILE;
        auto ok = execute_shader(shader, "conv2d_backward_input_batched",
            {static_cast<uint32_t>(in_channels), static_cast<uint32_t>(out_channels),
             static_cast<uint32_t>(kernel_size), static_cast<uint32_t>(B_OH_OW),
             static_cast<uint32_t>(KK), 0u, 0u, 0u, 0u, 0u, 0u, 0u},
            bindings,
            {&weights_buf.value(), &im2col_G_buf.value(), &grad_in_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(grid_x), TILE, static_cast<uint32_t>(grid_y), TILE, 1, 1), TILE, TILE);
        if (!ok.ok()) { print(MES::_war, "<GPU_Backward_Dispatcher> grad_input batched失败: {}", ok.error_string()); stats_.cpu_fallbacks++; }
        stats_.total_tiles++;
    }

    // 2. grad_weights: dW[OC, IC*K*K] = G^T[OC, B*OH*OW] × im2col_X_T[B*OH*OW, IC*K*K]
    {
        std::string shader = shaders::get_conv2d_backward_weights_shader();
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        int grid_x = (IC_KK + TILE - 1) / TILE;
        int grid_y = (out_channels + TILE - 1) / TILE;
        auto ok = execute_shader(shader, "conv2d_backward_weights_batched",
            {static_cast<uint32_t>(out_channels), static_cast<uint32_t>(in_channels),
             static_cast<uint32_t>(kernel_size), static_cast<uint32_t>(B_OH_OW),
             static_cast<uint32_t>(IC_KK), 0u, 0u, 0u, 0u, 0u, 0u, 0u},
            bindings,
            {&grad_out_buf.value(), &im2col_X_T_buf.value(), &grad_w_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(grid_x), TILE, static_cast<uint32_t>(grid_y), TILE, 1, 1), TILE, TILE);
        if (!ok.ok()) { print(MES::_war, "<GPU_Backward_Dispatcher> grad_weights batched失败: {}", ok.error_string()); stats_.cpu_fallbacks++; }
        stats_.total_tiles++;
    }

    // 3. grad_bias
    {
        std::string shader = shaders::get_conv2d_backward_bias_shader();
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };
        auto ok = execute_shader(shader, "conv2d_backward_bias_batched",
            {static_cast<uint32_t>(out_channels), static_cast<uint32_t>(out_height),
             static_cast<uint32_t>(out_width), static_cast<uint32_t>(batch * out_height * out_width)},
            bindings, {&grad_out_buf.value(), &grad_b_buf},
            rhi::compute_dispatch_dims::from_global(static_cast<uint32_t>(out_channels), 1, 1, 1, 1, 1), 256);
        if (!ok.ok()) { print(MES::_war, "<GPU_Backward_Dispatcher> grad_bias batched失败: {}", ok.error_string()); stats_.cpu_fallbacks++; }
    }

    // 下载结果
    if (auto r = device_mgr_->download_from_gpu(grad_in_buf); !r.ok()) return r;
    if (auto r = device_mgr_->download_from_gpu(grad_w_buf); !r.ok()) return r;
    if (auto r = device_mgr_->download_from_gpu(grad_b_buf); !r.ok()) return r;

    grad_input = grad_in_buf.host_data;
    grad_weights = grad_w_buf.host_data;
    grad_bias = grad_b_buf.host_data;

    auto end = std::chrono::high_resolution_clock::now();
    float elapsed = std::chrono::duration<float, std::milli>(end - start).count();
    stats_.total_gpu_time_ms += elapsed;
    stats_.total_dispatches += 3;

    return result<void>::success();
}
```

- [ ] **Step 3: 编译验证**

Run: `cmake --build build --target test_gpu_data_flow`
Expected: 编译通过，无新 error

---

### Task 2: compatible_gpu_backend 暴露 batched dispatch

**Covers:** 方向B（批量 dispatch 透传）

**Files:**
- Modify: `include/AI/network/Compatible/compatible_gpu_backend.h:511-540`

**接口:**
- Consumes: `dispatch_conv2d_backward_batched` 方法
- Produces: `run_conv2d_backward_batched` 方法供 yolov8_network 调用

- [ ] **Step 1: 在 compatible_gpu_backend.h 中添加 batched dispatch 方法**

在 `run_conv2d_backward` 方法之后（约 line 540），添加：

```cpp
// Conv2d 反向传播（batched，一次处理整个 batch）
result<void> run_conv2d_backward_batched(
    const std::vector<float>& input,
    const std::vector<float>& weights,
    const std::vector<float>& grad_output,
    std::vector<float>& grad_input,
    std::vector<float>& grad_weights,
    std::vector<float>& grad_bias,
    int batch, int in_channels, int out_channels,
    int height, int width, int kernel_size, int stride, int padding,
    int out_height, int out_width,
    const gpu_tensor* cached_weights_buf = nullptr  // 可选：预缓存的 weights buffer
) {
    std::lock_guard<std::recursive_mutex> lock(mtx_);
    m_stats.total_ops++;

    auto start = std::chrono::high_resolution_clock::now();

    bool use_gpu = m_gpu_available && m_backward_dispatcher.is_ready();
    bool success = false;

    if (use_gpu) {
        // 如果有缓存的 weights buffer，直接传给 batched dispatcher
        if (cached_weights_buf && cached_weights_buf->buffer) {
            auto r = m_backward_dispatcher.dispatch_conv2d_backward_batched(
                *cached_weights_buf,
                input, weights, grad_output,
                grad_input, grad_weights, grad_bias,
                batch, in_channels, out_channels, height, width,
                kernel_size, stride, padding, out_height, out_width);
            success = r.ok();
            if (!success) {
                print(MES::_war, "<Compatible_GPU> Conv2d batched backward GPU失败: {}", r.error_string());
            }
        } else {
            // 无缓存，回退到逐 batch 调用旧方法
            success = true;
            grad_input.assign(input.size(), 0.0f);
            grad_weights.assign(weights.size(), 0.0f);
            grad_bias.assign(out_channels, 0.0f);
            for (int b = 0; b < batch; ++b) {
                const float* in_b = input.data() + b * in_channels * height * width;
                const float* out_b = grad_output.data() + b * out_channels * out_height * out_width;
                std::vector<float> input_v(in_b, in_b + in_channels * height * width);
                std::vector<float> dout_v(out_b, out_b + out_channels * out_height * out_width);
                std::vector<float> din_tmp(in_channels * height * width, 0.0f);
                std::vector<float> dw_tmp(weights.size(), 0.0f);
                std::vector<float> db_tmp(out_channels, 0.0f);
                auto r = run_conv2d_backward(input_v, weights, dout_v,
                    din_tmp, dw_tmp, db_tmp,
                    1, in_channels, out_channels, height, width,
                    kernel_size, stride, padding, out_height, out_width);
                if (!r.ok()) { success = false; break; }
                std::copy(din_tmp.begin(), din_tmp.end(), grad_input.data() + b * in_channels * height * width);
                for (size_t k = 0; k < dw_tmp.size(); ++k) grad_weights[k] += dw_tmp[k];
                for (size_t k = 0; k < db_tmp.size(); ++k) grad_bias[k] += db_tmp[k];
            }
        }

        if (!success) {
            m_stats.cpu_fallbacks++;
        }
    }

    if (!success) {
        // CPU fallback
        m_stats.cpu_fallbacks++;
        grad_input.assign(input.size(), 0.0f);
        grad_weights.assign(weights.size(), 0.0f);
        grad_bias.assign(out_channels, 0.0f);
        // ... 与现有 CPU fallback 逻辑相同 ...
    }

    auto end = std::chrono::high_resolution_clock::now();
    m_stats.total_time_us += std::chrono::duration_cast<std::chrono::microseconds>(end - start).count();

    return result<void>::success();
}
```

- [ ] **Step 2: 编译验证**

Run: `cmake --build build --target test_gpu_data_flow`
Expected: 编译通过

---

### Task 3: yolov8_network 添加 weights 缓存 + batched 调用

**Covers:** 方向A（weights 缓存）+ 方向B（批量 dispatch）

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h`
  - 成员变量区域（约 line 300-360）：添加 `weights_gpu_cache_`
  - `backward_sequential` 方法（约 line 2227-2313）：改为 batched 调用

**接口:**
- Consumes: `run_conv2d_backward_batched` 方法、`gpu_tensor` 缓存
- Produces: 清理后的 backward_sequential CONV 分支

- [ ] **Step 1: 在 yolov8_network 类中添加 weights_gpu_cache_ 成员**

在类的成员变量区域（约 line 340 附近），添加：

```cpp
// GPU 路径：per-conv-layer 的 weights GPU 缓存（仅 GPU 路径使用，CPU 不涉及）
// key = layers_ 中的层索引，value = 已上传的 weights gpu_tensor
std::unordered_map<int, gpu::gpu_tensor> weights_gpu_cache_;
```

- [ ] **Step 2: 修改 backward_sequential 的 CONV 分支**

将原来的逐 batch 循环改为一次 batched dispatch。替换 backward_sequential 中 `case layer_type::CONV:` 分支（约 line 2227-2313）：

```cpp
case layer_type::CONV: {
    auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(layer.layer_ptr);
    aligned_vector<float> dout = collect_backward_gradient(li, batch_size);
    clip_gradient_inplace(dout);
    aligned_vector<float> din;

    // GL 路径：GPU batched backward dispatch
    if (backend_ == AI::network::gpu::compute_backend::GPU) {
        auto& gpu_mgr = AI::network::compatible::compatible_gpu_manager::instance();
        if (gpu_mgr.is_initialized() && gpu_mgr.is_gpu_available()
            && gpu_mgr.get_backend_type() == AI::network::gpu::gpu_backend_type::opengl
            && gpu_mgr.get_backward_dispatcher().is_ready()
            && !dout.empty()) {
            // 获取 forward 输入/输出
            const aligned_vector<float>* fwd_in = nullptr;
            const aligned_vector<float>* fwd_out = nullptr;
            auto ws_it = workspace_.find(li);
            if (ws_it != workspace_.end() && ws_it->second.saved_input && ws_it->second.saved_output) {
                fwd_in = ws_it->second.saved_input;
                fwd_out = ws_it->second.saved_output;
            } else if (ws_it != workspace_.end() && !ws_it->second.full_input.empty()) {
                fwd_in = &ws_it->second.full_input;
                fwd_out = &ws_it->second.full_output;
            }
            int per_sample_in = conv->in_channels * conv->input_height * conv->input_width;
            int per_sample_out = conv->out_channels * conv->output_height * conv->output_width;
            if (fwd_in && fwd_out
                && static_cast<int>(fwd_in->size()) == batch_size * per_sample_in
                && static_cast<int>(fwd_out->size()) == batch_size * per_sample_out) {
                // 检查/创建 weights 缓存
                gpu::gpu_tensor* cached_weights = nullptr;
                auto cache_it = weights_gpu_cache_.find(li);
                if (cache_it != weights_gpu_cache_.end()) {
                    cached_weights = &cache_it->second;
                } else {
                    // 首次 backward，上传 weights 并缓存
                    auto weights_buf = gpu_mgr.get_backward_dispatcher().create_and_upload_cached(
                        std::vector<float>(conv->weights.begin(), conv->weights.end()));
                    if (weights_buf.ok()) {
                        auto inserted = weights_gpu_cache_.emplace(li, std::move(weights_buf.value()));
                        cached_weights = &inserted.first->second;
                        print(MES::_log, "[backward_seq] CONV[{}] weights 已缓存到 GPU ({} floats)", li, conv->weights.size());
                    }
                }
                // 一次性 batched dispatch
                din.resize(fwd_in->size(), 0.0f);
                std::vector<float> dw_v(conv->weights.size(), 0.0f);
                std::vector<float> db_v(conv->bias.size(), 0.0f);
                std::vector<float> input_v(fwd_in->begin(), fwd_in->end());
                std::vector<float> weights_v(conv->weights.begin(), conv->weights.end());
                std::vector<float> dout_v(dout.begin(), dout.end());
                std::vector<float> din_tmp(fwd_in->size(), 0.0f);
                std::vector<float> dw_tmp(conv->weights.size(), 0.0f);
                std::vector<float> db_tmp(conv->bias.size(), 0.0f);
                auto r = gpu_mgr.run_conv2d_backward_batched(
                    input_v, weights_v, dout_v,
                    din_tmp, dw_tmp, db_tmp,
                    batch_size, conv->in_channels, conv->out_channels,
                    conv->input_height, conv->input_width,
                    conv->kernel_size, conv->stride, conv->padding,
                    conv->output_height, conv->output_width,
                    cached_weights);
                if (r.ok()) {
                    din = aligned_vector<float>(din_tmp.begin(), din_tmp.end());
                    for (size_t k = 0; k < conv->dw.size(); ++k) conv->dw[k] += dw_tmp[k];
                    for (size_t k = 0; k < conv->db.size(); ++k) conv->db[k] += db_tmp[k];
                    print(MES::_log, "[backward_seq] CONV[{}] GPU batched backward dispatch 成功 (batch={})", li, batch_size);
                    route_gradient_to_prereqs(li, batch_size, din);
                    break;
                }
                print(MES::_war, "[backward_seq] CONV[{}] GPU batched dispatch 失败, 回退CPU", li);
                din.clear();
            }
        }
    }
    // CPU 回退
    {
        auto& bwd_sched = AI::network::core::ai_scheduler::get_instance();
        int bwd_spatial = conv->input_height * conv->input_width;
        int bwd_threads = bwd_sched.bitmap().decide_subtask_count(conv->out_channels, batch_size, bwd_spatial);
        auto ws_it = workspace_.find(li);
        if (ws_it != workspace_.end() && ws_it->second.saved_input && ws_it->second.saved_output) {
            conv->backward(dout, &din, batch_size,
                           *ws_it->second.saved_input, *ws_it->second.saved_output, bwd_threads);
        } else if (ws_it != workspace_.end()) {
            conv->backward(dout, &din, batch_size,
                           ws_it->second.full_input, ws_it->second.full_output, bwd_threads);
        } else {
            conv->backward(dout, &din, batch_size, bwd_threads);
        }
    }
    route_gradient_to_prereqs(li, batch_size, din);
    break;
}
```

- [ ] **Step 3: 在 backward_sequential 结束时清理 weights 缓存**

在 `backward_sequential` 方法末尾（约 line 2355 附近），在 `grad_buffers_.clear()` 之前添加：

```cpp
// GPU 路径：清理 per-conv weights 缓存
if (!weights_gpu_cache_.empty()) {
    print(MES::_log, "[backward_seq] 清理 {} 个 conv weights GPU 缓存", weights_gpu_cache_.size());
    weights_gpu_cache_.clear();
}
```

- [ ] **Step 4: 在 gpu_backward_dispatcher 中添加 create_and_upload_cached 方法**

在 `gpu_backward_dispatcher` 类的 public 区域（约 line 145）添加声明：

```cpp
// 上传并返回可缓存的 gpu_tensor（供调用方缓存 weights）
result<gpu_tensor> create_and_upload_cached(const std::vector<float>& data);
```

实现（在现有 `create_and_upload` 方法之后）：

```cpp
inline result<gpu_tensor> gpu_backward_dispatcher::create_and_upload_cached(
    const std::vector<float>& data) {
    return create_and_upload(data);
}
```

- [ ] **Step 5: 编译验证**

Run: `cmake --build build --target test_gpu_data_flow`
Expected: 编译通过

---

### Task 4: 运行测试验证

**Covers:** 验证 Task 1-3 的正确性

**Files:**
- `tests/test_gpu_data_flow.cpp`

- [ ] **Step 1: 运行 GL 训练测试**

Run: `test_gpu_data_flow.exe --epochs 1 --batch_size 2`
Expected: 训练完成，无 crash，输出 backward GPU dispatch 成功日志

- [ ] **Step 2: 对比优化前后的 epoch 耗时**

检查输出中的 backward 时间，预期从 ~17.5s 降至 ~12-14s（weights 缓存减少 upload，batched dispatch 减少 dispatch 次数）。

- [ ] **Step 3: 提交代码**

```bash
git add include/AI/network/gpu/gpu_backward_dispatcher.h \
        include/AI/network/Compatible/yolov8/yolov8_network.h \
        include/AI/network/Compatible/compatible_gpu_backend.h \
        tests/test_gpu_data_flow.cpp
git commit -m "feat: GL backward 性能优化 - weights 缓存 + batched dispatch"
```
