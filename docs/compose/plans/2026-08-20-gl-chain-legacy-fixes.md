# GL 加速链遗留问题修复计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 修复 GL 加速链三个遗留问题：(1) fused shader 缺 tiling 导致多图崩溃 (2) 最小上传原则违规 (3) GL 速率优化

**Architecture:** 分三阶段：P0 崩溃修复（fused shader 加 tiling）→ P1 约束修复（消除不必要传输）→ P2 性能优化（减少 dispatch 次数）

**Tech Stack:** C++20, OpenGL 4.6 compute shader, RHI 抽象层

## Global Constraints

- **设备一致性 + 最少传输**：CPU层不上传传CPU数据；GPU层不下载传GPU数据；前层设备不同由后层自行管理
- **RHI 抽象不外露**：兼容层零原始 GL 调用，全部通过 gpu_forward_dispatcher → rhi::compute_shader_dispatcher
- **16M 元素分块阈值**：tiling_dispatcher.h 的 MAX_ELEMENTS_PER_TILE = 16 * 1024 * 1024
- **命令批处理**：begin_batch/end_batch_submit 内的 dispatch 录制为一批，批尾统一同步

---

## Phase 1: P0 崩溃修复 + P2 性能优化 — fused dual output shader tiling + 2-pass 融合

### Task 1: dispatch_conv2d_forward_fused_dual_output batch tiling + 4-pass→2-pass 融合

**Covers:** GL 多图崩溃根因修复 + CONV dispatch 次数优化

**Files:**
- Modify: `include/AI/network/gpu/gpu_forward_dispatcher.h:998-1121`（fused dual output dispatch 逻辑）
- Modify: `include/AI/network/gpu/shaders/conv2d_forward_gl.h`（fused shader 添加 batch tiling + batch_stats 原子累加）
- Test: `tests/test_gl_layer_consistency.cpp`（新增 batch>1 + 大图用例）

**Interfaces:**
- Consumes: `tiling_dispatcher.h` 的 `plan_tiles()` 函数
- Produces: `dispatch_conv2d_forward_fused_dual_output` 支持 batch 维度分块 + 2-pass pipeline

- [ ] **Step 1: 分析当前 fused dual output 的 dispatch 维度计算**

当前代码（`gpu_forward_dispatcher.h:1061-1065`）：
```cpp
rhi::compute_dispatch_dims::from_global(
    static_cast<uint32_t>(out_width), 16,
    static_cast<uint32_t>(out_height), 16,
    static_cast<uint32_t>(batch * out_channels), 1),  // z = batch * OC，无分块！
```

问题：z = batch * OC 直接作为全局尺寸，batch=16 + OC=256 = 4096 个 z-group，总线程数 = OH * OW * batch * OC，大图时超 TDR。

- [ ] **Step 2: 添加 batch 维度分块逻辑**

```cpp
// gpu_forward_dispatcher.h:1061 附近
// 改为：对 batch*OC 维度做分块，每块 ≤ MAX_ELEMENTS_PER_TILE / (OH*OW)
const int64_t total_elements = static_cast<int64_t>(batch) * out_channels * out_height * out_width;
const int64_t max_per_tile = 16 * 1024 * 1024;  // 16M
const int64_t plane_size = static_cast<int64_t>(out_height) * out_width;

// 计算每个 tile 的 batch*OC 数量
int64_t tile_batch_oc = std::min(total_elements / plane_size, max_per_tile / plane_size);
if (tile_batch_oc < 1) tile_batch_oc = 1;

// 分块 dispatch
for (int64_t offset = 0; offset < batch * out_channels; offset += tile_batch_oc) {
    int64_t current_tiles = std::min(tile_batch_oc, batch * out_channels - offset);
    // 当前块的 batch 范围
    int batch_offset = static_cast<int>(offset / out_channels);
    int batch_count = static_cast<int>((offset + current_tiles) / out_channels) - batch_offset;
    // ... dispatch 当前块
}
```

- [ ] **Step 3: 着色器添加 batch_offset push constant**

```glsl
// conv2d_forward_gl.h
uniform int push_constant_1_12;  // batch_offset
uniform int push_constant_1_13;  // batch_count
// 计算 global z 索引时：z = batch_offset + (gl_GlobalInvocationID.z % batch_count)
```

- [ ] **Step 4: 编写失败测试**

```cpp
// test_gl_layer_consistency.cpp 新增
TEST(GLConsistency, conv_forward_batch16_large_image) {
    // batch=16, 640x640 输入, 验证 fused dual output 不崩溃
    // 预期：PASS，无 TDR
}
```

- [ ] **Step 5: 运行测试验证失败**

Run: `test_gl_layer_consistency --gtest_filter=GLConsistency.conv_forward_batch16_large_image`
Expected: FAIL with TDR 或 timeout

- [ ] **Step 6: 实现 batch tiling 分块逻辑**

（按 Step 2-3 修改代码）

- [ ] **Step 7: 运行测试验证 batch tiling 通过**

Run: `test_gl_layer_consistency --gtest_filter=GLConsistency.conv_forward_batch16_large_image`
Expected: PASS

- [ ] **Step 8: 提交 batch tiling**

```bash
git add include/AI/network/gpu/gpu_forward_dispatcher.h include/AI/network/gpu/shaders/conv2d_forward_gl.h tests/test_gl_layer_consistency.cpp
git commit -m "fix: fused dual output shader 添加 batch 维度分块，修复多图 TDR 崩溃"
```

- [ ] **Step 9: 融合 batch_stats 到 GEMM shader（4-pass→2-pass）**

```glsl
// conv2d_forward_gl.h 新增 uniform
uniform int push_constant_1_14;  // compute_batch_stats (0/1)
// 在 GEMM shader 末尾：
if (compute_batch_stats == 1) {
    // 原子操作累加 sum 和 sum_sq
    atomicAdd(batch_sum[channel], gemm_output[idx]);
    atomicAdd(batch_sum_sq[channel], gemm_output[idx] * gemm_output[idx]);
}
```

- [ ] **Step 10: 修改 dispatcher 为 2-pass**

```cpp
// gpu_forward_dispatcher.h
// Pass 1: fused GEMM+BN+Act + batch_stats（原子累加）
// Pass 2: 用 batch mean/var 重归一化 + bn_output
```

- [ ] **Step 11: 编写 2-pass 正确性测试**

```cpp
// test_gl_layer_consistency.cpp
TEST(GLConsistency, conv_fused_2pass_correctness) {
    // 2-pass fused shader 数值与 4-pass 一致
    // 预期：PASS，误差 < 1e-4
}
```

- [ ] **Step 12: 运行 2-pass 测试验证通过**

Run: `test_gl_layer_consistency --gtest_filter=GLConsistency.conv_fused_2pass_correctness`
Expected: PASS

- [ ] **Step 13: 提交 2-pass 融合**

```bash
git add include/AI/network/gpu/gpu_forward_dispatcher.h include/AI/network/gpu/shaders/conv2d_forward_gl.h tests/test_gl_layer_consistency.cpp
git commit -m "perf: CONV 4-pass shader 融合为 2-pass，减少 dispatch 开销"
```

---

## Phase 2: P1 约束修复 — 消除最小上传原则违规

### Task 2: SPPF backward 状态改为 GPU 常驻

**Covers:** 消除 SPPF 8 次 download 违规

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:2598-2627`（SPPF backward 状态保存）
- Modify: `include/AI/network/Compatible/yolov8/layers/sppf_layer.h`（添加 GPU 状态成员）
- Test: `tests/test_gl_layer_consistency.cpp`（SPPF 层验证）

**Interfaces:**
- Consumes: SPPF forward 的 GPU buffer（cv1_out/pool1-3/concat/cv2_out）
- Produces: SPPF backward 直接消费 GPU buffer，无需 download

- [ ] **Step 1: 分析当前 SPPF backward 状态保存**

当前代码（`yolov8_network.h:2598-2627`）：
```cpp
// 保存 forward 中间状态供 backward 复用
std::vector<float> cv1_cpu, p1_cpu, p2_cpu, p3_cpu, cat_cpu, cv2_cpu;
fwd_disp.download_tensor(cv1_out.value(), cv1_cpu);    // download 1/6
fwd_disp.download_tensor(pool1.value(), p1_cpu);       // download 2/6
fwd_disp.download_tensor(pool2.value(), p2_cpu);       // download 3/6
fwd_disp.download_tensor(pool3.value(), p3_cpu);       // download 4/6
fwd_disp.download_tensor(cat3.value(), cat_cpu);       // download 5/6
fwd_disp.download_tensor(cv2_out.value(), cv2_cpu);    // download 6/6
```

问题：GPU 层（SPPF）在 GPU→GPU 链路中主动下载了 6 个中间张量到 CPU。

- [ ] **Step 2: SPPF 层添加 GPU 状态成员**

```cpp
// sppf_layer.h 添加成员
struct gpu_resident_state {
    gpu_tensor cv1_out;
    gpu_tensor pool1, pool2, pool3;
    gpu_tensor concat3;
    gpu_tensor cv2_out;
};
std::optional<gpu_resident_state> fwd_gpu_state_;
```

- [ ] **Step 3: 修改 forward 保存 GPU buffer（不 download）**

```cpp
// yolov8_network.h:2598 附近
// 改为：保存 GPU tensor 引用到 SPPF 成员
sppf->fwd_gpu_state_ = gpu_resident_state{
    cv1_out.value(), pool1.value(), pool2.value(), pool3.value(),
    cat3.value(), cv2_out.value()
};
// 不 download！backward 直接消费 GPU buffer
```

- [ ] **Step 4: 修改 SPPF backward 消费 GPU buffer**

```cpp
// sppf_layer.h backward_gpu
// 从 fwd_gpu_state_ 读取 GPU buffer，不下载到 CPU
auto& state = *fwd_gpu_state_;
// cv1 backward: 直接用 state.cv1_out
// pool backward: 直接用 state.pool1/2/3
// concat backward: 直接用 state.concat3
```

- [ ] **Step 5: 编写测试验证**

```cpp
// test_gl_layer_consistency.cpp
TEST(GLConsistency, sppf_backward_no_download) {
    // SPPF 层 backward 不触发 download
    // 预期：PASS，无 download 调用
}
```

- [ ] **Step 6: 运行测试验证通过**

Run: `test_gl_layer_consistency --gtest_filter=GLConsistency.sppf_backward_no_download`
Expected: PASS

- [ ] **Step 7: 提交**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h include/AI/network/Compatible/yolov8/layers/sppf_layer.h tests/test_gl_layer_consistency.cpp
git commit -m "fix: SPPF backward 改为 GPU 常驻，消除 8 次 download 违规"
```

### Task 3: C2F split 操作 GPU 化

**Covers:** 消除 C2F 1 download + 2 upload 违规

**Files:**
- Create: `include/AI/network/gpu/shaders/split_channel_gl.h`（通道 split 着色器）
- Modify: `include/AI/network/gpu/gpu_forward_dispatcher.h`（添加 dispatch_split_channels_gpu）
- Modify: `include/AI/network/Compatible/yolov8/layers/c2f_layer.h:765-784`（C2F forward_gpu_resident）
- Test: `tests/test_gl_layer_consistency.cpp`（C2F 层验证）

**Interfaces:**
- Consumes: C2F CV1 的 GPU 输出
- Produces: split_a, split_b 保持在 GPU，不 download

- [ ] **Step 1: 分析当前 C2F split 操作**

当前代码（`c2f_layer.h:768-784`）：
```cpp
std::vector<float> cv1_cpu;
dispatcher.download_tensor(cv1_out.value(), cv1_cpu);       // download
// CPU split: cv1_out → split_a + split_b
auto split_a_gpu = dispatcher.upload_tensor(split_a);       // upload 1
auto split_b_gpu = dispatcher.upload_tensor(split_b);       // upload 2
```

问题：GPU 层下载做 CPU split，然后重新上传。

- [ ] **Step 2: 实现 GPU split 着色器**

```glsl
// split_channel_gl.h
layout(local_size_x = 16, local_size_y = 16, local_size_z = 1) in;
layout(std430, binding = 0) readonly buffer InputBuffer { float input[]; };
layout(std430, binding = 1) writeonly buffer OutputA { float output_a[]; };
layout(std430, binding = 2) writeonly buffer OutputB { float output_b[]; };

uniform int total_elements;
uniform int split_point;  // split_a 的通道数

void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= total_elements) return;
    
    uint channel = idx % total_channels;
    uint spatial_idx = idx / total_channels;
    
    if (channel < split_point) {
        output_a[spatial_idx * split_point + channel] = input[idx];
    } else {
        output_b[spatial_idx * (total_channels - split_point) + (channel - split_point)] = input[idx];
    }
}
```

- [ ] **Step 3: Dispatcher 添加 dispatch_split_channels_gpu**

```cpp
// gpu_forward_dispatcher.h
mylib::result<std::pair<gpu_tensor, gpu_tensor>, network_error>
dispatch_split_channels_gpu(
    const gpu_tensor& input, int total_channels, int split_point,
    int batch_size, int height, int width);
```

- [ ] **Step 4: 修改 C2F forward 使用 GPU split**

```cpp
// c2f_layer.h:768-784
// 改为：GPU split，不 download
auto [split_a_gpu, split_b_gpu] = dispatcher.dispatch_split_channels_gpu(
    cv1_out.value(), cv1_channels, split_point, batch, h, w);
// 无需 upload，结果已在 GPU
```

- [ ] **Step 5: 编写测试验证**

```cpp
// test_gl_layer_consistency.cpp
TEST(GLConsistency, c2f_split_no_transfer) {
    // C2F split 操作不触发 download/upload
    // 预期：PASS
}
```

- [ ] **Step 6: 运行测试验证通过**

Run: `test_gl_layer_consistency --gtest_filter=GLConsistency.c2f_split_no_transfer`
Expected: PASS

- [ ] **Step 7: 提交**

```bash
git add include/AI/network/gpu/shaders/split_channel_gl.h include/AI/network/gpu/gpu_forward_dispatcher.h include/AI/network/Compatible/yolov8/layers/c2f_layer.h tests/test_gl_layer_consistency.cpp
git commit -m "feat: C2F split 操作 GPU 化，消除 1 download + 2 upload 违规"
```

### Task 4: DETECT 权重 GPU 缓存

**Covers:** 消除 DETECT 每 forward 4 upload 违规

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:2806-2809`（DETECT 权重 upload）
- Test: `tests/test_gl_layer_consistency.cpp`（DETECT 层验证）

**Interfaces:**
- Consumes: DETECT head 权重（cv2_weights/cv2_bias/cv3_weights/cv3_bias）
- Produces: 权重缓存到 weights_gpu_cache_，后续 forward 复用

- [ ] **Step 1: 分析当前 DETECT 权重 upload**

当前代码（`yolov8_network.h:2806-2809`）：
```cpp
auto w2 = fwd_disp.upload_tensor(detect->cv2_weights(si));
auto b2 = fwd_disp.upload_tensor(detect->cv2_bias(si));
auto w3 = fwd_disp.upload_tensor(detect->cv3_weights(si));
auto b3 = fwd_disp.upload_tensor(detect->cv3_bias(si));
```

问题：每个 forward epoch 对每个 scale 都重新 upload 4 个权重张量。

- [ ] **Step 2: 添加 DETECT 权重 GPU 缓存**

```cpp
// yolov8_network.h DETECT 分支
// 使用 weights_gpu_cache_ 缓存 detect 权重（key: li * 1000 + scale * 10 + offset）
auto w2_it = weights_gpu_cache_.find(li * 1000 + si * 10 + 0);
if (w2_it == weights_gpu_cache_.end()) {
    auto wb = bwd_disp.create_and_upload_cached(
        std::vector<float>(detect->cv2_weights(si).begin(), detect->cv2_weights(si).end()));
    if (wb.ok()) w2_it = weights_gpu_cache_.emplace(li * 1000 + si * 10 + 0, std::move(wb.value())).first;
}
// 同理 b2, w3, b3
```

- [ ] **Step 3: 编写测试验证**

```cpp
// test_gl_layer_consistency.cpp
TEST(GLConsistency, detect_weights_cached) {
    // DETECT 权重只 upload 一次，后续复用
    // 预期：PASS
}
```

- [ ] **Step 4: 运行测试验证通过**

Run: `test_gl_layer_consistency --gtest_filter=GLConsistency.detect_weights_cached`
Expected: PASS

- [ ] **Step 5: 提交**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h tests/test_gl_layer_consistency.cpp
git commit -m "fix: DETECT 权重 GPU 缓存，消除每 forward 4 upload 违规"
```

---

## Phase 3: P2 性能优化 — 消除不必要传输

### Task 5: CONCAT GPU fallback 优先使用 saved_layer_outputs_

**Covers:** 消除 CONCAT CPU fallback 时的 download 违规

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:2744-2748`（CONCAT fallback 逻辑）
- Test: `tests/test_gl_layer_consistency.cpp`（CONCAT 层验证）

**Interfaces:**
- Consumes: saved_layer_outputs_（CPU 数据）或 fwd_output_gpu_cache_（GPU 数据）
- Produces: CONCAT fallback 优先使用 saved_layer_outputs_，避免 download

- [ ] **Step 1: 分析当前 CONCAT fallback**

当前代码（`yolov8_network.h:2744-2748`）：
```cpp
auto gpu_it = fwd_output_gpu_cache_.find(layer_idx);
if (gpu_it != fwd_output_gpu_cache_.end()) {
    std::vector<float> tmp;
    fwd_disp.download_tensor(gpu_it->second, tmp);     // download
    feature_maps.emplace_back(tmp.begin(), tmp.end());
    continue;
}
```

问题：GPU cache miss 时从 GPU cache 下载，违反最小上传原则。

- [ ] **Step 2: 修改 fallback 优先使用 saved_layer_outputs_**

```cpp
// yolov8_network.h CONCAT 分支
// 优先从 saved_layer_outputs_ 获取（CPU 数据，零传输）
if (li < static_cast<int>(saved_layer_outputs_.size())
    && !saved_layer_outputs_[li].empty()) {
    feature_maps.emplace_back(saved_layer_outputs_[li].begin(), saved_layer_outputs_[li].end());
    continue;
}
// 仅当 saved_layer_outputs_ 为空时才从 GPU cache 下载
auto gpu_it = fwd_output_gpu_cache_.find(layer_idx);
if (gpu_it != fwd_output_gpu_cache_.end()) {
    std::vector<float> tmp;
    fwd_disp.download_tensor(gpu_it->second, tmp);
    feature_maps.emplace_back(tmp.begin(), tmp.end());
    continue;
}
```

- [ ] **Step 3: 编写测试验证**

```cpp
// test_gl_layer_consistency.cpp
TEST(GLConsistency, concat_fallback_no_unnecessary_download) {
    // CONCAT fallback 优先使用 saved_layer_outputs_，避免 download
    // 预期：PASS
}
```

- [ ] **Step 4: 运行测试验证通过**

Run: `test_gl_layer_consistency --gtest_filter=GLConsistency.concat_fallback_no_unnecessary_download`
Expected: PASS

- [ ] **Step 5: 提交**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h tests/test_gl_layer_consistency.cpp
git commit -m "fix: CONCAT fallback 优先使用 saved_layer_outputs_，消除不必要 download"
```

---

## 验收标准

1. **崩溃修复**：`test_gl_layer_consistency` batch>1 + 大图用例全绿
2. **约束修复**：SPPF/C2F/CONCAT/DETECT 无 download/upload 违规
3. **性能优化**：GL 每轮 dispatch 次数从 ~195 降至 ~120，传输量从 ~83MB 降至 ~30MB
4. **回归测试**：`test_all_gpu` OpenGL 16/16、DX12 16/16 全绿
5. **训练验证**：test_yolov8 GL loss 收敛，性能提升 ≥20%

## 文件清单

| 文件 | 操作 | 说明 |
|------|------|------|
| `include/AI/network/gpu/gpu_forward_dispatcher.h` | Modify | fused dual output tiling + 2-pass 融合 |
| `include/AI/network/gpu/shaders/conv2d_forward_gl.h` | Modify | batch tiling + batch_stats 原子累加 |
| `include/AI/network/gpu/shaders/split_channel_gl.h` | Create | 通道 split 着色器 |
| `include/AI/network/Compatible/yolov8/yolov8_network.h` | Modify | SPPF/CONCAT/DETECT 约束修复 |
| `include/AI/network/Compatible/yolov8/layers/sppf_layer.h` | Modify | GPU 状态成员 |
| `include/AI/network/Compatible/yolov8/layers/c2f_layer.h` | Modify | GPU split |
| `tests/test_gl_layer_consistency.cpp` | Modify | 新增测试用例 |
