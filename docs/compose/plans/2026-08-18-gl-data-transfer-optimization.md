# GL Forward/Backward 数据传输优化 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 消除 GL forward/backward 路径中不必要的 CPU↔GPU 数据传输，将 GL backward 加速比从 ~1x 提升到 2-3x。

**Architecture:** 在 `backward_sequential` 中维护 GPU 上的梯度链（`gpu_tensor current_grad_gpu`），CONV backward 后 grad_input 保留在 GPU，直接传递给下一层作为 grad_output，避免每次 CONV backward 都 download→upload。Forward 路径中 CONV 的输出保持在 GPU 上，非 CONV 层尽量在 GPU 上执行，减少 download/upload 循环。

**Tech Stack:** C++20, OpenGL Compute Shaders, RHI compute_shader_dispatcher, gpu_backward_dispatcher, gpu_forward_dispatcher

## Global Constraints

- 编译器: MSVC 14.44, C++20
- GL uniform 命名必须为 `push_constant_1_N` 格式（shader_registry.h 约束）
- 所有 uniform 必须声明为 int 类型，float 值在 shader 内用 `intBitsToFloat()` 转换
- GPU 后端通过 RHI 抽象层访问，不直接调用 OpenGL API
- `gpu_tensor` 包含 `host_data`（CPU vector）和 GPU buffer handle
- `aligned_vector<float>` 使用 32 字节对齐分配器
- backward 着色器已有：conv2d_backward_input/weights/bias, pool_backward, activation_backward, norm_backward, elementwise_add

---

## Task 1: backward_sequential 中 CONV Backward GPU 梯度链

**Covers:** P0+P1 优化 — CONV backward grad_input 保留在 GPU，消除连续 CONV 之间的 download→upload 往返

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h` (backward_sequential 方法, ~line 2576-2846)

**Interfaces:**
- Consumes: `gpu_backward_dispatcher::dispatch_conv2d_backward_gpu()` 返回的 `conv2d_backward_gpu_result`（含 grad_input GPU tensor）
- Produces: 修改后的 `backward_sequential`，维护 `gpu_tensor current_grad_gpu` 在 CONV 层间传递

**实现要点:**

当前 backward_sequential 的 CONV backward 流程：
```
1. 收集 dout (CPU)
2. upload dout → GPU (create_and_upload_cached)
3. dispatch_conv2d_backward_gpu → 返回 {grad_input_gpu, grad_weights_gpu, grad_bias_gpu}
4. download grad_input_gpu → CPU din  ← 这里是瓶颈
5. download grad_weights/bias → CPU 累加到层
6. route_gradient_to_prereqs(li, din) → 下一层收集 dout 时从 grad_buffers_ 读取
7. 下一层 CONV: upload dout → GPU  ← 重复上传刚才下载的数据
```

优化后流程：
```
1. 收集 dout (CPU)
2. 如果 current_grad_gpu 已有且匹配: 直接使用（跳过 upload）
   否则: upload dout → GPU
3. dispatch_conv2d_backward_gpu → 返回 {grad_input_gpu, ...}
4. 不下载 grad_input_gpu，保存到 current_grad_gpu 供下一层使用
5. download grad_weights/bias → CPU 累加到层
6. 下一层 CONV: current_grad_gpu 直接作为 dout，跳过 upload
```

- [ ] **Step 1: 在 backward_sequential 开头声明 GPU 梯度跟踪变量**

在 `backward_sequential` 函数中，`aligned_grad` 声明之后、逐层循环之前，添加：

```cpp
// GPU 梯度链：连续 CONV 层间保持 grad_input 在 GPU，避免 download→upload 往返
AI::network::gpu::gpu_tensor current_grad_gpu;
bool has_current_grad_gpu = false;
```

- [ ] **Step 2: 修改 CONV backward 的 GPU 路径，优先使用 current_grad_gpu**

将 CONV case 中的 GPU 路径（line 2688-2768）修改为：

```cpp
case layer_type::CONV: {
    auto conv = std::static_pointer_cast<AI::network::layers::conv2d_layer>(layer.layer_ptr);
    aligned_vector<float> dout = collect_backward_gradient(li, batch_size);
    clip_gradient_inplace(dout);
    aligned_vector<float> din;

    // GPU 路径：GPU 常驻 backward dispatch + weights 缓存
    if (use_gpu_backward() && !dout.empty()) {
        auto& gpu_mgr = AI::network::compatible::compatible_gpu_manager::instance();
        auto& bwd_disp = gpu_mgr.get_backward_dispatcher();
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
            // 检查/创建 weights GPU 缓存
            auto cache_it = weights_gpu_cache_.find(li);
            if (cache_it == weights_gpu_cache_.end()) {
                auto weights_buf = bwd_disp.create_and_upload_cached(
                    std::vector<float>(conv->weights.begin(), conv->weights.end()));
                if (weights_buf.ok()) {
                    weights_gpu_cache_.emplace(li, std::move(weights_buf.value()));
                    print(MES::_log, "[backward_seq] CONV[{}] weights 缓存到 GPU ({} floats)", li, conv->weights.size());
                }
            }
            // 检查/创建 forward input GPU 缓存
            auto fwd_in_it = fwd_input_gpu_cache_.find(li);
            if (fwd_in_it == fwd_input_gpu_cache_.end()) {
                auto buf = bwd_disp.create_and_upload_cached(
                    std::vector<float>(fwd_in->begin(), fwd_in->end()));
                if (buf.ok()) fwd_in_it = fwd_input_gpu_cache_.emplace(li, std::move(buf.value())).first;
            }
            // 检查/创建 forward output GPU 缓存
            auto fwd_out_it = fwd_output_gpu_cache_.find(li);
            if (fwd_out_it == fwd_output_gpu_cache_.end()) {
                auto buf = bwd_disp.create_and_upload_cached(
                    std::vector<float>(fwd_out->begin(), fwd_out->end()));
                if (buf.ok()) fwd_out_it = fwd_output_gpu_cache_.emplace(li, std::move(buf.value())).first;
            }

            // === 关键优化：优先使用 GPU 梯度链 ===
            AI::network::gpu::gpu_tensor gpu_dout;
            if (has_current_grad_gpu && current_grad_gpu.host_data.size() == dout.size()) {
                // 上一层 CONV 的 grad_input 直接作为本层的 grad_output
                gpu_dout = std::move(current_grad_gpu);
                has_current_grad_gpu = false;
                print(MES::_log, "[backward_seq] CONV[{}] 使用 GPU 梯度链（跳过 upload）", li);
            } else {
                // 首次或不匹配：upload dout 到 GPU
                auto uploaded = bwd_disp.create_and_upload_cached(
                    std::vector<float>(dout.begin(), dout.end()));
                if (!uploaded.ok()) {
                    print(MES::_war, "[backward_seq] CONV[{}] upload grad_output 失败, 回退CPU", li);
                    goto conv_cpu_fallback;
                }
                gpu_dout = std::move(uploaded.value());
            }

            cache_it = weights_gpu_cache_.find(li);
            fwd_in_it = fwd_input_gpu_cache_.find(li);
            fwd_out_it = fwd_output_gpu_cache_.find(li);
            if (cache_it != weights_gpu_cache_.end()
                && fwd_in_it != fwd_input_gpu_cache_.end()
                && fwd_out_it != fwd_output_gpu_cache_.end()) {
                // GPU 常驻 backward：全程不下载中间结果
                auto r = bwd_disp.dispatch_conv2d_backward_gpu(
                    fwd_in_it->second, cache_it->second, gpu_dout,
                    batch_size, conv->in_channels, conv->out_channels,
                    conv->input_height, conv->input_width,
                    conv->kernel_size, conv->stride, conv->padding,
                    conv->output_height, conv->output_width);
                if (r.ok()) {
                    auto& res = r.value();
                    // === 关键优化：grad_input 保留在 GPU，不下载 ===
                    current_grad_gpu = std::move(res.grad_input);
                    has_current_grad_gpu = true;

                    // 仅下载 grad_weights, grad_bias 并累加到层
                    std::vector<float> dw_tmp, db_tmp;
                    bwd_disp.download_tensor(res.grad_weights, dw_tmp);
                    bwd_disp.download_tensor(res.grad_bias, db_tmp);
                    for (size_t k = 0; k < conv->dw.size() && k < dw_tmp.size(); ++k) conv->dw[k] += dw_tmp[k];
                    for (size_t k = 0; k < conv->db.size() && k < db_tmp.size(); ++k) conv->db[k] += db_tmp[k];
                    print(MES::_log, "[backward_seq] CONV[{}] GPU常驻backward成功, grad_input保留在GPU (batch={})", li, batch_size);
                    // 跳过 route_gradient_to_prereqs —— grad_input 在 GPU 上，下一层直接使用
                    break;
                }
            }
            print(MES::_war, "[backward_seq] CONV[{}] GPU常驻backward失败, 回退CPU: {}", li, r.error_string());
        }
    }
conv_cpu_fallback:
    // CPU 回退（use_gpu_backward() 失败或 GPU dispatch 失败时）
    // 如果有 GPU 梯度，先下载到 CPU
    if (has_current_grad_gpu) {
        std::vector<float> downloaded;
        bwd_disp.download_tensor(current_grad_gpu, downloaded);
        dout = aligned_vector<float>(downloaded.begin(), downloaded.end());
        has_current_grad_gpu = false;
        current_grad_gpu = {};
    }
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

注意：这里使用 `goto conv_cpu_fallback` 来处理 GPU 路径失败的情况。如果项目不允许 goto，可以改用嵌套 if 或 lambda。

- [ ] **Step 3: 修改非 CONV 层，处理 has_current_grad_gpu 的情况**

在 C2F、SPPF、UPSAMPLE 等非 CONV 层的 case 开头，添加 GPU 梯度下载逻辑：

```cpp
case layer_type::C2F: {
    // 如果有 GPU 梯度链，先下载到 CPU
    if (has_current_grad_gpu) {
        std::vector<float> downloaded;
        auto& bwd_disp = AI::network::compatible::compatible_gpu_manager::instance().get_backward_dispatcher();
        bwd_disp.download_tensor(current_grad_gpu, downloaded);
        // 将下载的梯度写入 grad_buffers_[li]
        if (li < static_cast<int>(grad_buffers_.size())) {
            grad_buffers_[static_cast<size_t>(li)].assign(downloaded.begin(), downloaded.end());
        }
        has_current_grad_gpu = false;
        current_grad_gpu = {};
    }
    auto c2f = std::static_pointer_cast<layers::c2f_layer>(layer.layer_ptr);
    aligned_vector<float> dout = collect_backward_gradient(li, batch_size);
    clip_gradient_inplace(dout);
    aligned_vector<float> grad_input;
    c2f->backward(dout, grad_input, batch_size);
    clip_gradient_inplace(grad_input);
    route_gradient_to_prereqs(li, batch_size, grad_input);
    break;
}
```

SPPF 和 UPSAMPLE 同理，在 case 开头检查 `has_current_grad_gpu` 并下载。

- [ ] **Step 4: 在 backward_sequential 结尾处理残留的 GPU 梯度**

在函数末尾清理之前，添加：

```cpp
// 如果最后一个层是 CONV 且 grad_input 还在 GPU，下载它（权重更新需要）
if (has_current_grad_gpu) {
    print(MES::_log, "[backward_seq] 下载最终 GPU 梯度");
    // 不需要 —— 最终层的 grad_input 不会被使用
    has_current_grad_gpu = false;
    current_grad_gpu = {};
}
```

- [ ] **Step 5: 编译验证**

Run: 在项目根目录执行 CMake 构建
```
cmake --build build --config Release
```
Expected: 编译成功，无 error

- [ ] **Step 6: 运行 test_yolov8 验证 backward 正确性**

Run: `./build/tests/test_yolov8 --backend opengl --epochs 2`
Expected: loss 正常收敛，无 crash，日志中出现 "GPU 梯度链" 相关输出

- [ ] **Step 7: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "perf: backward_sequential CONV GPU梯度链，消除连续CONV间download→upload往返"
```

---

## Task 2: forward_gpu_sequential 中 CONV 输出保持在 GPU

**Covers:** P0 优化 — CONV forward 结果不下载到 CPU，直接传递给下一层 GPU 操作

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h` (forward_gpu_sequential 方法, ~line 2148-2570)

**Interfaces:**
- Consumes: `gpu_forward_dispatcher::dispatch_conv2d_forward_fused_gpu()` 返回的 `gpu_tensor`
- Produces: 修改后的 `forward_gpu_sequential`，CONV 输出保持在 GPU 上，非 CONV 层按需 download

**实现要点:**

当前 forward_gpu_sequential 的 CONV 流程：
```
1. GPU forward (fused GEMM+BN+Act) → 返回 gpu_tensor
2. download 到 CPU → 保存到 saved_layer_outputs_  ← 每层都 download！
3. 更新 gpu_data = r (GPU tensor)
```

问题：第2步的 download 是为了 backward 保存 forward 状态。但如果 backward 时也能从 GPU 直接读取，就不需要 download。

优化后流程：
```
1. GPU forward (fused GEMM+BN+Act) → 返回 gpu_tensor
2. 保存 gpu_tensor 引用到 forward_gpu_cache_（不 download）
3. 同时保存 CPU 副本到 saved_layer_outputs_（backward 需要用于非 CONV 层的 forward input）
```

实际上，由于 backward_sequential 中 CONV backward 已经有 weights/fwd_in/fwd_out 的 GPU 缓存机制，这里的关键优化是：**减少非 CONV 层的 download/upload 次数**。

- [ ] **Step 1: 分析 forward_gpu_sequential 中每个非 CONV 层的 download/upload 模式**

当前每个非 CONV 层的处理：
```
gpu_data (GPU) → download → CPU cpu_input → CPU 处理 → layer_output (CPU) → upload → gpu_data (GPU)
```

优化思路：对于已有 GPU forward shader 的操作（如 UPSAMPLE、CONCAT），直接在 GPU 上执行，不下载。

- [ ] **Step 2: 为 UPSAMPLE 层优化 — 保持 GPU 数据**

修改 UPSAMPLE case（~line 2455-2478）：

```cpp
case layer_type::UPSAMPLE: {
    auto upsample = std::static_pointer_cast<layers::upsample_layer>(layer.layer_ptr);
    // UPSAMPLE 使用 GPU 加速 — 直接使用 gpu_data，不下载
    if (gpu_data.ok()) {
        auto out_gpu = fwd_disp.dispatch_upsample_forward_gpu(
            gpu_data.value(),
            layer.channels,
            upsample->get_input_height(), upsample->get_input_width(),
            upsample->get_output_height(), upsample->get_output_width(),
            upsample->get_scale_factor(), batch_size);
        if (out_gpu.ok()) {
            // 保存 GPU 结果的 CPU 副本到 saved_layer_outputs_
            std::vector<float> out_cpu;
            fwd_disp.download_tensor(out_gpu.value(), out_cpu);
            layer_output.assign(out_cpu.begin(), out_cpu.end());
            // gpu_data 保持为 out_gpu（不重新 upload）
            gpu_data = std::move(out_gpu);
            print(MES::_log, "[DIAG-fwd] UPSAMPLE[{}] GPU加速成功（无额外upload）", li);
            break;
        }
    }
    // GPU 加速失败，回退 CPU
    print(MES::_war, "[fwd_gpu_seq] UPSAMPLE[{}] GPU加速失败, 回退CPU", li);
    // 需要从 saved_layer_outputs_ 获取 CPU 输入
    aligned_vector<float> cpu_input;
    if (gpu_data.ok()) {
        std::vector<float> tmp;
        fwd_disp.download_tensor(gpu_data.value(), tmp);
        cpu_input.assign(tmp.begin(), tmp.end());
    } else {
        cpu_input = saved_layer_outputs_[li];
    }
    upsample->forward(cpu_input, layer_output, batch_size);
    break;
}
```

- [ ] **Step 3: 为 CONCAT 层优化 — 保持 GPU 数据**

修改 CONCAT case（~line 2480-2527），对于 2 路拼接直接在 GPU 上执行：

```cpp
case layer_type::CONCAT: {
    auto concat = std::static_pointer_cast<layers::concat_layer>(layer.layer_ptr);
    std::vector<aligned_vector<float>> feature_maps;
    for (int from_idx : layer.from) {
        int resolved = resolve_from_index(from_idx, li);
        if (resolved >= 0 && static_cast<size_t>(resolved) < saved_layer_outputs_.size()) {
            feature_maps.push_back(saved_layer_outputs_[static_cast<size_t>(resolved)]);
        }
    }
    if (!feature_maps.empty()) {
        // 尝试 GPU 加速（仅支持2路拼接）
        if (feature_maps.size() == 2 && concat->get_input_shapes().size() == 2) {
            auto& shape0 = concat->get_input_shapes()[0];
            auto& shape1 = concat->get_input_shapes()[1];
            int c0 = std::get<0>(shape0);
            int c1 = std::get<0>(shape1);
            int h = std::get<1>(shape0);
            int w = std::get<2>(shape0);

            auto in0_gpu = fwd_disp.upload_tensor(
                std::vector<float>(feature_maps[0].begin(), feature_maps[0].end()));
            auto in1_gpu = fwd_disp.upload_tensor(
                std::vector<float>(feature_maps[1].begin(), feature_maps[1].end()));

            if (in0_gpu.ok() && in1_gpu.ok()) {
                auto out_gpu = fwd_disp.dispatch_concat2_forward_gpu(
                    in0_gpu.value(), c0, in1_gpu.value(), c1, h, w, batch_size);
                if (out_gpu.ok()) {
                    std::vector<float> out_cpu;
                    fwd_disp.download_tensor(out_gpu.value(), out_cpu);
                    layer_output.assign(out_cpu.begin(), out_cpu.end());
                    // gpu_data 保持为 out_gpu
                    gpu_data = std::move(out_gpu);
                    print(MES::_log, "[DIAG-fwd] CONCAT[{}] GPU加速成功(2路)，无额外upload", li);
                    break;
                }
            }
        }
        concat->forward(feature_maps, layer_output, batch_size);
    }
    break;
}
```

- [ ] **Step 4: 修改 default case 中的 re-upload 逻辑**

当前 default case（~line 2546-2550）总是 upload：
```cpp
// 重新上传到 GPU
auto& new_out = saved_layer_outputs_.back();
gpu_data = fwd_disp.upload_tensor(
    std::vector<float>(new_out.begin(), new_out.end()));
```

优化：如果 gpu_data 已经被设置（UPSAMPLE/CONCAT GPU 路径已更新），跳过 upload：

```cpp
// 仅在 gpu_data 未被更新时才 upload
if (!gpu_data.ok() || gpu_data.value().host_data.empty()) {
    auto& new_out = saved_layer_outputs_.back();
    gpu_data = fwd_disp.upload_tensor(
        std::vector<float>(new_out.begin(), new_out.end()));
}
```

- [ ] **Step 5: 编译验证**

Run: `cmake --build build --config Release`
Expected: 编译成功

- [ ] **Step 6: 运行测试验证 forward 正确性**

Run: `./build/tests/test_yolov8 --backend opengl --epochs 2`
Expected: loss 正常收敛，日志中出现 "无额外upload" 相关输出

- [ ] **Step 7: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "perf: forward_gpu_sequential UPSAMPLE/CONCAT GPU直连，减少download/upload循环"
```

---

## Task 3: 添加性能计数器验证优化效果

**Covers:** 验证 Task 1+2 的优化效果

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h` (backward_sequential + forward_gpu_sequential)
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h` (统计信息打印)

**Interfaces:**
- Consumes: Task 1+2 修改后的 backward_sequential 和 forward_gpu_sequential
- Produces: 每 epoch 打印 GPU 梯度链命中次数、download/upload 次数

- [ ] **Step 1: 在 yolov8_network 类中添加传输统计成员**

在 `yolov8_network` 类定义中（~line 300 附近）添加：

```cpp
// 数据传输统计
struct transfer_stats {
    size_t fwd_uploads = 0;        // forward upload 次数
    size_t fwd_downloads = 0;      // forward download 次数
    size_t bwd_uploads = 0;        // backward upload 次数
    size_t bwd_downloads = 0;      // backward download 次数
    size_t grad_chain_hits = 0;    // GPU 梯度链命中次数
    size_t grad_chain_misses = 0;  // GPU 梯度链未命中次数
} transfer_stats_;
```

- [ ] **Step 2: 在 backward_sequential 中添加计数**

在 Task 1 修改的代码中，每个 upload/download 处添加计数：

```cpp
// upload 时
transfer_stats_.bwd_uploads++;
// download 时
transfer_stats_.bwd_downloads++;
// 梯度链命中时
transfer_stats_.grad_chain_hits++;
// 梯度链未命中时
transfer_stats_.grad_chain_misses++;
```

- [ ] **Step 3: 在 train 函数中打印统计信息**

在 `train` 函数的 epoch 循环末尾（~line 3575 之后）添加：

```cpp
if (use_gpu_forward() || use_gpu_backward()) {
    print(MES::_log, "[PERF] Forward: uploads={} downloads={} | Backward: uploads={} downloads={} | Grad chain: hits={} misses={}",
          transfer_stats_.fwd_uploads, transfer_stats_.fwd_downloads,
          transfer_stats_.bwd_uploads, transfer_stats_.bwd_downloads,
          transfer_stats_.grad_chain_hits, transfer_stats_.grad_chain_misses);
    transfer_stats_ = {};  // 重置
}
```

- [ ] **Step 4: 编译并运行验证**

Run: `cmake --build build --config Release && ./build/tests/test_yolov8 --backend opengl --epochs 3`
Expected: 日志中出现 `[PERF]` 统计行，grad_chain_hits > 0

- [ ] **Step 5: Commit**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "feat: 添加 GL forward/backward 数据传输统计计数器"
```

---

## 预期效果

| 指标 | 优化前 | 优化后（预期） |
|------|--------|---------------|
| CONV backward download 次数 | N（每层1次） | 1（仅最后一层） |
| CONV backward upload 次数 | N（每层1次） | 0（梯度链传递） |
| UPSAMPLE forward upload | 1次额外 | 0次（GPU直连） |
| CONCAT forward upload | 1次额外 | 0次（GPU直连） |
| 整体 backward 数据传输 | ~2N 次 | ~2 次 |

以 YOLOv8n 为例（~8个CONV层），backward 数据传输从 ~16 次减少到 ~2 次，预期 backward 加速 **2-3x**。
