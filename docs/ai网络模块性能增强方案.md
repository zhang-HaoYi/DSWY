# YOLOv8 兼容层 CPU 并行优化完整方案

> 基于 `test_yolov8.cpp` → YOLOv8 兼容层完整调用链分析

---

## 0. 术语

| 术语 | 含义 |
|------|------|
| **Inter-op** | 算子间并行 — DAG 中无依赖的层同时执行 |
| **Intra-op** | 算子内并行 — 单层内部将计算沿通道/batch 维度分片到多线程 |
| **DAG** | 有向无环图 — YOLOv8 网络层的拓扑依赖关系 |
| **Subtask** | `dag_scheduler` 的子任务单位，节点内细粒度并行切片 |
| **bitmap_manager** | `ai_scheduler` 的位图管理器，实时追踪 intra-op 堆积量，指导切片决策 |

---

## 1. 当前调用链与瓶颈分析

### 1.1 完整调用链

```
test_yolov8.cpp::cpu_train (DEBUG_TEST_F)
  → AI::network::network::train_from_config(cfg)
    → api::full_trainer::run(config)
      → yolov8_network::build_from_config(cfg, 640, 640)
        └─ build_backbone()  ── 10 层 [Conv×5, C2f×4, SPPF×1]
        └─ build_head()      ── 13 层 [Conv×2, C2f×4, Upsample×2, Concat×4, Detect×1]
        └─ init_layers() + compute_layer_shapes()
      → train_loop()
        → yolov8_network::train() [重载, L1404]
          ┌─ [阶段1] forward_batch(inputs, batch_size, op_threads)
          │    ├─ 拼接 N×[C,H,W] → [N,C,H,W] 连续内存
          │    ├─ build_dag_dependencies(deps)
          │    ├─ dag_scheduler_.init(N, deps)
          │    ├─ 注册 DAG 节点 (23层 → 6 种 type 分派)
          │    │   ├─ CONV     → register_dag_forward_conv()   ← 唯一有 subtask
          │    │   ├─ C2F      → register_dag_forward_c2f()    ← 无 subtask
          │    │   ├─ SPPF     → register_dag_forward_sppf()   ← 无 subtask
          │    │   ├─ UPSAMPLE → register_dag_forward_upsample()← 无 subtask
          │    │   ├─ CONCAT   → register_dag_forward_concat()  ← 无 subtask
          │    │   └─ DETECT   → register_dag_forward_detect()  ← 无 subtask
          │    ├─ dag_scheduler_.execute() + wait()
          │    └─ 按 batch 拆分为 N×[output]
          ├─ [阶段2] Loss 计算
          │    └─ detect_head::compute_yolov8_loss_batch_with_raw()
          ├─ [阶段3] 反向传播 (逆拓扑序 for 循环)
          │    └─ 逐层 backward() — 仅 CONV 有通道级并行
          └─ [阶段4] 权重更新 (串行 for 循环)
               └─ 逐层 update_weights()
```

### 1.2 YOLOv8n 网络拓扑 (23 层, 640×640 输入)

| idx | 类型 | 参数 | 输入来源 | 输出空间 | FLOPs (估算) |
|-----|------|------|---------|---------|-------------|
| 0 | Conv 3→64 k3s2 | C=64,K=3,S=2 | -1 | 320 | 353M |
| 1 | Conv 64→128 k3s2 | C=128,K=3,S=2 | -1 | 160 | 755M |
| 2 | C2f 128→128 r=3 | hidden=64 | -1 | 160 | 1.1G |
| 3 | Conv 128→256 k3s2 | C=256,K=3,S=2 | -1 | 80 | 755M |
| 4 | C2f 256→256 r=6 | hidden=128 | -1 | 80 | 2.2G |
| 5 | Conv 256→512 k3s2 | C=512,K=3,S=2 | -1 | 40 | 755M |
| 6 | C2f 512→512 r=6 | hidden=256 | -1 | 40 | 2.2G |
| 7 | Conv 512→1024 k3s2 | C=1024,K=3,S=2 | -1 | 20 | 755M |
| 8 | C2f 1024→1024 r=3 | hidden=512 | -1 | 20 | 2.2G |
| 9 | SPPF 1024→1024 k5 | pool k=5 | -1 | 20 | 378M |
| 10 | Upsample ×2 | nearest | -1 | 40 | 0.6M |
| 11 | **Concat** | [-1, 6] → 1536ch | 40 | 0 | 0 |
| 12 | C2f 1536→512 r=3 | hidden=256 | -1 | 40 | 1.1G |
| 13 | Upsample ×2 | nearest | -1 | 80 | 0.6M |
| 14 | **Concat** | [-1, 4] → 768ch | 80 | 0 | 0 |
| 15 | C2f 768→256 r=3 | hidden=128 | -1 | 80 | 1.1G |
| 16 | Conv 256→256 k3s2 | C=256,K=3,S=2 | -1 | 40 | 377M |
| 17 | **Concat** | [-1, 12] → 768ch | 40 | 0 | 0 |
| 18 | C2f 768→512 r=3 | hidden=256 | -1 | 40 | 1.1G |
| 19 | Conv 512→512 k3s2 | C=512,K=3,S=2 | -1 | 20 | 377M |
| 20 | **Concat** | [-1, 9] → 1536ch | 20 | 0 | 0 |
| 21 | C2f 1536→1024 r=3 | hidden=512 | -1 | 20 | 1.1G |
| 22 | **Detect** [15,18,21] | 80cls, reg_max=16 | — | — | 252M |

**总计**: ~18.5 GFLOPs (单样本 forward)

### 1.3 当前并行利用率

| 瓶颈 | 描述 | 涉及层数 | 影响阶段 |
|------|------|---------|---------|
| 非 CONV 层无 intra-op 并行 | C2f/SPPF/Upsample/Concat/Detect 的 forward 全部串行 | 13/23 | forward |
| max_pool 完全串行 | SPPF 中四重嵌套循环无任何并行 | 1 | forward |
| Loss 计算全串行 | 三尺度 decode + TAA + CIoU/DFL/BCE 单线程 | 1 (Detect) | loss |
| Backward 全串行 | 仅 CONV 有并行，其余逐层单线程 | 全部 | backward |
| Weight-update 串行 | 各层依次更新权重 | 全部 | weight-update |
| inter-op 未加权 | DAG 就绪队列 FIFO，无优先级调度 | 全部 | 全阶段 |

**估算 CPU 利用率**: ~25% (batch=16, 8核)

---

## 2. 并行优化总体方案

### 设计原则

1. **零第三方依赖** — 不使用 OpenMP/TBB 等，纯 C++17 + 编译器内置函数
2. **复用已有基础设施** — `thread::pool` + `ai_scheduler::bitmap_manager` + `dag_scheduler`
3. **线程安全无锁** — 所有并行分片写不相交内存区间，无需业务层锁
4. **分层实施** — 三阶段渐进，每阶段可独立验证

### 三阶段路线

| 阶段 | 名称 | 目标 | 核心改动量 | 预期加速(单batch) |
|------|------|------|-----------|-----------------|
| **P1** | 非 CONV 层 DAG subtask 化 | forward 1.7× | ~370 行 (层内切片) | 105ms→70ms |
| **P2** | 缓存局部性优化 | forward 额外 1.4× | ~120 行 (conv 内) | 70ms→53ms |
| **P3** | backward/weight-update DAG 化 | 端到端 1.7×叠加 | ~145 行 (DAG 调度) | 53ms→39ms |
| **叠加总计** | | **端到端 2.7×** | **~635 行** | **105ms→39ms** |

### 基础设施唯一新增

`thread::pool::submit_lightweight()` — 轻量级 fire-and-forget 提交，不创建 promise/future。

```cpp
// pool.hpp 新增 public 方法
void submit_lightweight(std::function<void()> task);
```

零影响：完全独立于 `submit()`，不影响现有调用者。

---

## 3. Phase 1 — 非 CONV 层 DAG subtask 化

### 3.1 核心模式

所有非 CONV 层当前 `num_subtasks=0`。改为 >0，复用 CONV 已验证的 `prepare_fn + subtask_fn` 模式：

```
prepare_fn(li):   collect_layer_input, 预分配输出 buffer
subtask_fn(s,t):  处理 batch 切片 [b_start, b_end)
                  bitmap_manager::decide_subtask_count() 决定切片数
```

### 3.2 SPPF — max_pool 按 batch 分片

**文件**: `yolov8_network.h` (register_dag_forward_sppf) + `sppf_layer.h` (forward_batch_slice)

**register 侧改动**:

```cpp
auto& sched = AI::network::core::ai_scheduler::get_instance();
int n_sub = sched.bitmap().decide_subtask_count(batch_size);

dag_scheduler_.set_node_fn(li,
    /* prepare_fn */ [this, sppf, li, &layer_outputs, batch_size](int) {
        auto& def = this->layers_[li];
        sppf->input = this->collect_layer_input(def, li, layer_outputs);
        layer_outputs[li+1].resize(
            batch_size * sppf->get_out_channels() *
            sppf->get_output_height() * sppf->get_output_width());
    },
    /* subtask_fn */ [this, sppf, li, &layer_outputs, batch_size](int sid, int total) {
        int bs = (batch_size + total - 1) / total;
        int b0 = sid * bs, b1 = std::min(b0 + bs, batch_size);
        sppf->forward_batch_slice(sppf->input, layer_outputs[li+1], b0, b1);
    },
    n_sub
);
```

**sppf_layer 新增方法**:

```cpp
void forward_batch_slice(const std::vector<float>& input,
                         std::vector<float>& output, int b0, int b1) {
    // cv1 forward (仅处理 b0:b1)
    cv1_->forward_slice_batch(input, cv1_out_, b0, b1);
    // max_pool: 循环范围限定 [b0, b1)
    for (int b = b0; b < b1; ++b)
        for (int c = 0; c < mid_channels_; ++c)
            max_pool_same_single(...);
    // concat + cv2 (仅处理 b0:b1)
    cv2_->forward_slice_batch(concat_buf_, output, b0, b1);
}
```

### 3.3 C2f — split/concat 按 batch 分片

**文件**: `yolov8_network.h` (register_dag_forward_c2f) + `c2f_layer.h` (forward_batch_slice)

```cpp
auto& sched = ...; int n_sub = sched.bitmap().decide_subtask_count(batch_size);

dag_scheduler_.set_node_fn(li,
    [this, c2f, li, &layer_outputs, batch_size](int) {
        auto& def = this->layers_[li];
        c2f->input = this->collect_layer_input(def, li, layer_outputs);
        c2f->cv1_forward(c2f->input, c2f->cv1_out_, batch_size);
        layer_outputs[li+1].resize(
            batch_size * c2f->out_c * c2f->out_h * c2f->out_w);
    },
    [this, c2f, &layer_outputs, batch_size](int sid, int total) {
        int bs = (batch_size + total - 1) / total;
        int b0 = sid * bs, b1 = std::min(b0 + bs, batch_size);
        c2f->forward_batch_slice(c2f->cv1_out_, layer_outputs[li+1], b0, b1);
    },
    n_sub
);
```

**c2f_layer::forward_batch_slice** 内: 取 `cv1_out[b0:b1]` → split → N×bottleneck → concat → cv2_slice。

瓶颈块间有链式数据依赖，但单个 bottleneck 内部的 1×1→3×3 conv GEMM 可共享线程池。

### 3.4 Upsample — 插值按 batch 分片

```cpp
dag_scheduler_.set_node_fn(li,
    [this, up, li, &layer_outputs, batch_size](int) {
        auto& def = this->layers_[li];
        up->input = this->collect_layer_input(def, li, layer_outputs);
        layer_outputs[li+1].resize(
            batch_size * up->out_c * up->out_h * up->out_w);
    },
    [this, up, &layer_outputs, batch_size](int sid, int total) {
        int bs = (batch_size + total - 1) / total;
        int b0 = sid * bs, b1 = std::min(b0 + bs, batch_size);
        up->forward_batch_slice(up->input, layer_outputs[li+1], b0, b1);
    },
    n_sub
);
```

### 3.5 Concat — 拼接按 batch 分片 (同时做写合并)

```cpp
dag_scheduler_.set_node_fn(li,
    [this, concat, li, &layer_outputs, batch_size](int) {
        layer_outputs[li+1].resize(
            batch_size * concat->out_c * concat->out_h * concat->out_w);
    },
    [this, concat, li, &layer_outputs, batch_size](int sid, int total) {
        int bs = (batch_size + total - 1) / total;
        int b0 = sid * bs, b1 = std::min(b0 + bs, batch_size);
        concat->forward_batch_slice(layer_outputs, li, b0, b1);
    },
    n_sub
);
```

### 3.6 Detect — decode 按 anchor 分片

```cpp
int total_anchors = 0;
for (auto& [c, h, w] : detect->get_input_shapes())
    total_anchors += h * w;
total_anchors *= batch_size;  // YOLOv8n 640: 8400×16=134400

auto& sched = ...; int n_sub = sched.bitmap().decide_subtask_count(total_anchors);

dag_scheduler_.set_node_fn(li,
    [this, detect, li, &layer_outputs, batch_size](int) {
        layer_outputs[li+1].resize(batch_size * DETECT_MAX_OUT, 0);
    },
    [this, detect, li, &layer_outputs, batch_size, total_anchors](int sid, int total) {
        int as = (total_anchors + total - 1) / total;
        int a0 = sid * as, a1 = std::min(a0 + as, total_anchors);
        detect->decode_anchors(layer_outputs, li, a0, a1);
    },
    n_sub
);
```

### 3.7 线程安全性

| 层 | 分片维度 | 写区域 | 竞争 |
|----|---------|--------|------|
| SPPF max_pool | batch | `output[b0:b1]` 独立 | 无 |
| C2f split/concat | batch | `output[b0:b1]` 独立 | 无 |
| Upsample | batch | `output[b0:b1]` 独立 | 无 |
| Concat | batch | `output[b0:b1]` 独立 | 无 |
| Detect decode | anchor | `output[a0:a1]` 独立 | 无 |

**所有 subtask 写互不相交的内存区间 → 完全无锁。**

---

## 4. Phase 2 — 缓存局部性优化

### 4.1 im2col Cache Blocking

**当前状态**: 一次性展开整个 col_buffer，深层(1024ch, 20×20)可达 14MB，远超 L2(256KB-1MB)。

**优化**: 沿输出通道分块，col_buffer 复用小队内存。

```cpp
void conv2d_layer::forward_blocked(const float* input, float* output,
                                    int batch_size) {
    // block_ch = max(16, L2/2 / (K² × C_in × sizeof(float)))
    const int block_ch = compute_block_size();
    std::vector<float> col_block(block_ch * col_cols);  // 常驻 L2

    for (int b = 0; b < batch_size; ++b) {
        for (int oc0 = 0; oc0 < out_channels; oc0 += block_ch) {
            int oc1 = std::min(oc0 + block_ch, out_channels);
            // 小范围 im2col — col_block 常驻 L2
            im2col_partial(input + b * in_c * H * W,
                           col_block.data(), oc0, oc1 - oc0, ...);
            // GEMM — weights[oc0:oc1] 连续行, col_block 在 L2
            gemm(oc1 - oc0, spatial, K² * in_channels,
                 &weights[oc0 * K² * in_channels],
                 col_block.data(),
                 &output[b * out_channels * spatial + oc0 * spatial]);
        }
    }
}
```

**预期**: col_buffer 峰值 14MB → ~512KB, L2 命中率 ~40%→~85%。

### 4.2 权重 CNHW 转置

**当前布局**: `[C_out][C_in][K][K]` — GEMM 跨步 = `C_in × K²`, 缓存行利用率低。

**转置为**: `[C_in][C_out][K][K]` — 同一输出通道权重连续排列，缓存行 100% 利用。

```cpp
void conv2d_layer::reorder_weights_cnhw() {
    std::vector<float> w2(weights.size());
    const int K2 = kernel_size * kernel_size;
    for (int oc = 0; oc < out_channels; ++oc)
        for (int ic = 0; ic < in_channels; ++ic)
            for (int k = 0; k < K2; ++k)
                w2[ic * out_channels * K2 + oc * K2 + k] =
                    weights[oc * in_channels * K2 + ic * K2 + k];
    weights.swap(w2);
}
```

**时机**: `init_weights()` 末尾一次性完成。仅在一次构建/加载权重时触发。

配套修改 `forward_slice` 中的 GEMM 索引: `neww[oc * K2 + k]` 而非 `oldw[oc * in_c * K2 + ic * K2 + k]`。

### 4.3 Concat 写合并

在 Phase 1 的 `forward_batch_slice` 中，对每个 batch 样本，一次遍历所有输入源的对应通道。输出缓冲区只写一次，而非当前每个输入源遍历一次。

```cpp
void concat_layer::forward_batch_slice(..., int b0, int b1) {
    for (int b = b0; b < b1; ++b) {
        float* out_row = &output[b * total_ch * spatial];
        for (size_t i = 0; i < inputs_.size(); ++i) {
            const float* src = inputs_[i].data() + b * chans_[i] * spatial;
            std::copy_n(src, chans_[i] * spatial,
                       out_row + offsets_[i] * spatial);
        }
    }
}
```

### 4.4 权重预取 (`_mm_prefetch`)

在 `register_dag_forward_*` 的 `prepare_fn` 末尾，对后续层权重发起预取：

```cpp
// prepare_fn 末尾
for (int next : dependents_of_[li]) {
    auto& nl = this->layers_[next];
    switch (nl.type) {
        case CONV: {
            auto conv = std::static_pointer_cast<conv2d_layer>(nl.layer_ptr);
            _mm_prefetch((const char*)conv->weights.data(), _MM_HINT_T1);  // → L2
            break;
        }
        case C2F: {
            auto c2f = std::static_pointer_cast<c2f_layer>(nl.layer_ptr);
            _mm_prefetch((const char*)c2f->get_cv1_weights(), _MM_HINT_T1);
            break;
        }
        case SPPF: {
            auto sppf = std::static_pointer_cast<sppf_layer>(nl.layer_ptr);
            _mm_prefetch((const char*)sppf->get_cv1_weights(), _MM_HINT_T1);
            break;
        }
    }
}
```

**依赖**: `dependents_of_` 可在 `build_dag_dependencies()` 时一并缓存。

---

## 5. Phase 3 — Backward & Weight-update DAG 化

### 5.1 Backward DAG

**当前**: 逆拓扑序 for 循环 [L1552-1623]，仅 CONV 有通道级并行。

**改造**: 构建 backward 依赖图（forward 依赖反转），以 DAG 并行执行。

```cpp
// 1. 构建 backward 依赖 (forward 的反图)
std::vector<std::vector<int>> bwd_deps(layers_.size());
for (int li = 0; li < layers_.size(); ++li)
    for (int dep : fwd_deps_[li])
        bwd_deps_[dep].push_back(li);  // 反向边

// 2. DAG 初始化
dag_scheduler_.init((int)layers_.size(), bwd_deps);

// 3. 注册节点 (逆序注册, 但 DAG 调度器按依赖执行)
for (int li = (int)layers_.size() - 1; li >= 0; --li) {
    auto& lyr = layers_[li];
    switch (lyr.type) {
        case CONV: {
            auto conv = static_pointer_cast<conv2d_layer>(lyr.layer_ptr);
            auto& sched = AI::network::core::ai_scheduler::get_instance();
            int n_sub = sched.bitmap().decide_subtask_count(conv->out_channels);
            dag_scheduler_.set_node_fn(li,
                [conv, &current_grad, batch_size](int) {
                    conv->backward_prepare(current_grad, batch_size);
                },
                [conv, &current_grad, batch_size](int sid, int total) {
                    conv->backward_slice(sid, total, current_grad, batch_size);
                }, n_sub);
            break;
        }
        // C2F, SPPF, Concat, Upsample, Detect: 按 batch/通道分片 (同 Phase 1 模式)
        // ...
    }
}

// 4. 执行
dag_scheduler_.execute();
dag_scheduler_.wait();
```

**注意**: DETECT 层的梯度来自 `compute_yolov8_loss_batch_with_raw`，必须先完成 loss 计算，再启动 backward DAG。

### 5.2 Weight-update DAG

**当前**: 串行 for 循环 [L1633-1645]。现有代码 [L1342-1378] 已对 CONV 用 DAG 部分实现了 weight-update，但未扩展到 C2F/SPPF。

**改造**: 全并行 DAG (各层间无依赖)：

```cpp
std::vector<std::vector<int>> no_deps(layers_.size());
dag_scheduler_.init((int)layers_.size(), no_deps);

for (int wi = 0; wi < layers_.size(); ++wi) {
    auto& lyr = layers_[wi];
    auto& sched = AI::network::core::ai_scheduler::get_instance();
    switch (lyr.type) {
        case CONV: {
            auto conv = static_pointer_cast<conv2d_layer>(lyr.layer_ptr);
            int n_sub = sched.bitmap().decide_subtask_count(conv->out_channels);
            dag_scheduler_.set_node_fn(wi, nullptr,
                [conv, lr](int sid, int total) {
                    conv->update_weights_slice(lr, sid, total);
                }, n_sub);
            break;
        }
        case C2F: {
            auto c2f = static_pointer_cast<c2f_layer>(lyr.layer_ptr);
            int n_sub = sched.bitmap().decide_subtask_count(c2f->get_max_channels());
            dag_scheduler_.set_node_fn(wi, nullptr,
                [c2f, lr](int sid, int total) {
                    c2f->update_weights_slice(lr, sid, total);
                }, n_sub);
            break;
        }
        case SPPF: {
            auto sppf = static_pointer_cast<sppf_layer>(lyr.layer_ptr);
            int n_sub = sched.bitmap().decide_subtask_count(sppf->get_max_channels());
            dag_scheduler_.set_node_fn(wi, nullptr,
                [sppf, lr](int sid, int total) {
                    sppf->update_weights_slice(lr, sid, total);
                }, n_sub);
            break;
        }
        default:  // Concat/Upsample/Detect: 无参数
            dag_scheduler_.set_node_fn(wi, nullptr, nullptr, 0);
    }
}
dag_scheduler_.execute();
dag_scheduler_.wait();
```

### 5.3 DAG 调度器优先级增强

当前 `dag_scheduler` 就绪节点按 FIFO 提交 (遍历索引顺序)。引入 **计算量加权调度**：

```cpp
// dag_scheduler 新增
void set_node_weight(int node_index, int64_t flops_estimate);

// execute() 中改用优先级队列:
// 计算密集型 (高 FLOPs) 优先调度，尽早开始 subtask 分发
```

**权重映射** (YOLOv8n, batch=16):

| 权重等级 | FLOPs 范围 | 典型层 | 调度优先级 |
|---------|-----------|--------|----------|
| 最高 | >10G | C2f 1024/512, CONV 1024 | 最先 |
| 高 | 1G-10G | C2f 256, CONV 256/512 | 次先 |
| 中 | 100M-1G | SPPF, Detect decode, CONV 128 | 正常 |
| 低 | <100M | Concat, Upsample | 最后 |

---

## 6. 基础设施新增: `submit_lightweight()`

### 6.1 接口定义

**文件**: `thread/pool.hpp`

```cpp
/**
 * @brief 轻量级任务提交 (fire-and-forget)
 *
 * 与 submit() 的区别:
 *   - 不创建 promise/future，无同步开销
 *   - 不可获取任务返回值或异常
 *   - 适用于 DAG subtask 等不需要回调结果的场景
 *
 * 线程安全: 是 (内部 mutex 保护)
 * 零影响:   不修改 submit() 行为, 完全新增接口
 */
void submit_lightweight(std::function<void()> task) {
    if (!initialized_) {
        print(MES::_err, "<Thread_pool> 线程池尚未初始化");
        throw std::runtime_error("Thread pool not initialized");
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        tasks_.emplace(std::move(task));
    }
    cv_.notify_one();

    // 临时线程扩展 (与 submit() 逻辑一致)
    if (allow_expand_ && idle_core_count_ == 0 &&
        busy_threads_ >= core_threads_) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!tasks_.empty() &&
            (core_threads_ + temp_thread_count_) < max_threads_) {
            lock.unlock();
            ++temp_thread_count_;
            ++active_thread_count_;
            std::thread t([this]() {
                this->worker_loop(false, 0);
                --temp_thread_count_;
            });
            temp_workers_.push_back(std::move(t));
        }
    }
}
```

### 6.2 dag_scheduler 适配

`dag_scheduler::submit_node()` 中 subtask 分发路径改用 `submit_lightweight`：

```cpp
// dag_scheduler.cpp L169 (修改点)
for (int s = 0; s < total; ++s) {
    if (state->bitmap_)
        state->bitmap_->on_task_submitted(INTRA_OP);
    // 原: thread::get_pool().submit(...)
    // 改:
    thread::get_pool().submit_lightweight([state, node_index, s, total, counter]() {
        auto& n = state->nodes[node_index];
        if (n->subtask_fn) n->subtask_fn(s, total);
        if (counter->fetch_sub(1, std::memory_order_acq_rel) == 1)
            on_node_complete(state, node_index);
        if (state->bitmap_)
            state->bitmap_->on_task_completed(INTRA_OP);
    });
}
```

**收益**: 每个 subtask 省去 `promise/future` 构造/析构 ~200ns，forward 阶段 ~370 subtasks → ~74μs 节省。

---

## 7. 线程安全矩阵

| 优化 | 共享写资源 | 竞争条件 | 防护方式 |
|------|-----------|---------|---------|
| P1 SPPF slice | `layer_outputs[li+1][b0:b1]` | 互不相交 | 天然无竞争 |
| P1 C2f slice | 同上 | 互不相交 | 天然无竞争 |
| P1 Upsample slice | 同上 | 互不相交 | 天然无竞争 |
| P1 Concat slice | 同上 | 互不相交 | 天然无竞争 |
| P1 Detect slice | `layer_outputs[li+1][a0:a1]` | 互不相交 | 天然无竞争 |
| P2 im2col block | `col_block` (per-thread) | 各 thread 独立 buffer | per-thread buffer 池 |
| P2 CNHW 转置 | `weights` | 构建阶段一次性，之后只读 | 构建时串行 |
| P2 `_mm_prefetch` | 无 (只读) | — | 安全 |
| P3 Backward DAG | `current_grad` 逐层传递 | 数据流依赖由 DAG 图保证 | DAG 拓扑序 |
| P3 Weight-update | 各层 `weights` 独立 | 无跨层权重共享 | 天然无竞争 |
| `submit_lightweight` | `tasks_` 队列 | 多线程入队 | `mutex_` 保护 |

**无需任何业务层锁。**

---

## 8. 预期加速汇总

### 8.1 单 batch 时间线 (batch=16, 8-core, YOLOv8n 640)

| 阶段 | Forward | Loss | Backward | Weight-Update | 总时间 | 加速比 |
|------|---------|------|----------|---------------|--------|-------|
| **当前 (baseline)** | **60ms** | **15ms** | **25ms** | **5ms** | **105ms** | 1.0× |
| P1 后 | 35ms | 5ms | 25ms | 5ms | 70ms | 1.5× |
| P1+P2 后 | 25ms | 5ms | 18ms | 5ms | 53ms | 2.0× |
| **P1+P2+P3 后** | **25ms** | **5ms** | **8ms** | **1ms** | **39ms** | **2.7×** |

### 8.2 加速明细

| 优化点 | 生效阶段 | 加速比 | 归因 |
|--------|---------|-------|------|
| C2f forward 按 batch 切片 | forward | 4× (单层) | P1 |
| SPPF max_pool 按 batch 切片 | forward | 5× (单层) | P1 |
| Upsample 按 batch 切片 | forward | 4× (单层) | P1 |
| Concat 按 batch 切片 | forward | 4× (单层) | P1 |
| Detect decode 按 anchor 切片 | loss | 5× | P1 |
| im2col cache blocking | forward (CONV) | 1.8× (CONV内) | P2 |
| 权重 CNHW 转置 | forward (CONV) | 1.3× (GEMM内) | P2 |
| Backward DAG | backward | 3.1× | P3 |
| Weight-update DAG | weight-update | 5× | P3 |

---

## 9. 修改文件清单

| 文件 | 修改类型 | 行数 | 核心改动 |
|------|---------|------|---------|
| `thread/pool.hpp` | 新增方法 | +25 | `submit_lightweight()` |
| `core/dag_scheduler.h` | 新增方法+成员 | +10 | `set_node_weight()`, 优先级队列 |
| `core/dag_scheduler.cpp` | 调整 | +30 | subtask => `submit_lightweight`, 加权调度 |
| `yolov8_network.h` | 修改 6 个 register 函数 | +200 | 非 CONV 层 subtask 模式 |
| `yolov8_network.h` | 新增 backward DAG | +80 | `backward_dag()` |
| `yolov8_network.h` | weight-update DAG 增强 | +40 | 扩展到 C2F/SPPF |
| `layers/c2f_layer.h` | 新增方法 | +50 | `forward_batch_slice()` |
| `layers/sppf_layer.h` | 新增方法 | +40 | `forward_batch_slice()` |
| `layers/upsample_layer.h` | 新增方法 | +20 | `forward_batch_slice()` |
| `layers/concat_layer.h` | 新增方法 | +20 | `forward_batch_slice()` |
| `layers/detect_head.h` | 新增方法 | +40 | `decode_anchors_slice()` |
| `layers/conv_layer.h/cpp` | 新增+修改 | +80 | cache blocking + CNHW 转置 |
| **总计** | | **~635** | |

---

## 10. 实施顺序

| 天数 | 阶段 | 任务 | 验证基准 |
|------|------|------|---------|
| Day 1 | P1 | SPPF forward_batch_slice + register 修改 | sppf 单层正确性测试 |
| Day 2 | P1 | C2f + Upsample + Concat forward_batch_slice + register | 各层单层测试 |
| Day 3 | P1 | Detect decode_anchors_slice + register + 集成测试 | forward_batch 结果与原版一致 |
| Day 4 | P2 | conv2d im2col cache blocking + CNHW 转置 | 卷积输出精度一致，性能基准 |
| Day 5 | P2 | Concat 写合并 + `_mm_prefetch` 集成 | 同前 |
| Day 6 | P3 | `submit_lightweight()` + dag_scheduler 优先级队列 | 单元测试 |
| Day 7 | P3 | backward DAG 化 + weight-update DAG 全并行 | 训练结果 loss 与原版一致 |
| Day 8 | P3 | 集成测试 + 基准对比 | 完整训练流程 + 性能对比 |

**验证方法**: 各阶段检查 `test_yolov8` 训练 loss 曲线与原版一致，forward/backward 逐层结果数值匹配 (epsilon=1e-5)。
