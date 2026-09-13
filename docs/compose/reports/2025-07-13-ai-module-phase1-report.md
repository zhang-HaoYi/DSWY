# AI模块三方向调研 — Phase 1 报告

> 日期: 2025-07-13
> 范围: 新神经网络分支内存泄漏排查 + 旧分支显存管理迁移评估 + DX12路径启用差距分析

---

## 一、内存泄漏排查（17 个问题）

### 1.1 高风险（5 个）— 必须修复

#### H1. compute_context::vram_mon_ void* 泄漏
- **文件**: `include/AI/neural_network/compute/compute_context.h:257`, `src/AI/neural_network/compute/compute_context_vram.cpp:21`
- **问题**: `vram_mon_` 通过 `new gl_vram_monitor()` 分配，`release_vram_monitor()` 能正确 delete。但 `shutdown()` 是唯一调用 `release_vram_monitor()` 的入口 — 而 `shutdown()` 仅在测试文件中调用（grep 确认 14 处全在 tests/ 目录下，生产代码 0 处）。析构函数 `~compute_context() = default` 不触发释放。
- **修复**: 析构函数中释放 `vram_mon_`：
  ```cpp
  ~compute_context() { release_vram_monitor(); }
  ```

#### ~~H2. compute_context 全局 GPU 资源未释放~~ — **已排除**
- ~~`context_`(unique_ptr)、`device_`(shared_ptr)、`dispatcher_`(unique_ptr)~~
- **排除理由**: RAII 类型，`~compute_context()` 默认析构自动释放。`~dx12_context()` 已调用 `shutdown()`（含 `wait_for_gpu()` + 正确释放顺序），无需手动干预。

#### H3. TensorRouter::store_compute() 双重存储 CPU 数据
- **文件**: `src/AI/neural_network/runtime/tensor_router.cpp:32-41`
- **问题**: `store_compute()` 同时存入 `compute_outputs_[name]` 和 `tensors_[name]`（行 35-36）。类型确认：`ComputeOutput::cpu` 为 `Tensor` 值类型，`Tensor` 内部为 `core::aligned_vector<float>` — 均非 shared_ptr，赋值为**深拷贝**。同一份 CPU 数据在两个 map 中各存一份完整 float 数组，内存翻倍。GPU 数据路径正确延迟（行 38-40），但 CPU 路径未统一。
- **修复**: 移除行 35-36 的立即同步，统一延迟到 `get_as_cpu()` 按需从 `compute_outputs_` 获取

#### H4. Conv2dOperator GPU backward 未复用 forward 权重缓存
- **文件**: `src/AI/neural_network/operators/conv2d_operator.cpp:968-978`
- **问题**: `backward_gpu_impl()` 中 `upload(gpu_w, weight_.value())` 每次反向都重新分配+上传完整权重，而 forward 路径的 `ensure_params_on_gpu()` 已实现版本号缓存（行 458-500）。backward 完全未利用该缓存。
- **修复**: backward 中直接引用 `gpu_weight_cache_`

#### H5. Conv2dOperator CPU backward 逐样本临时缓冲分配
- **文件**: `src/AI/neural_network/operators/conv2d_operator.cpp:254-303`
- **问题**: CPU `backward()` 循环体内每个 batch 样本分配 `colT`、`dw`、`grad_col` 三个 aligned_vector。batch=4 时反复分配释放，峰值内存压力显著。参照旧分支修复方案 #6。
- **修复**: 将 `colT`、`dw`、`grad_col` 提升到 backward 函数作用域预分配，循环内复用

### 1.2 中风险（8 个）

| # | 问题 | 文件 | 要点 |
|---|------|------|------|
| M1 | dx12_buffer_pool 缺少 LRU/overflow | `dx12_staging_buffer.h:494-656` | 长训练 VRAM 单调膨胀直到 OOM |
| M2 | GL buffer pool 析构依赖 GL context 存活 | `gl_buffer_pool.h:50-60` | 进程退出时可能 GL 驱动错误 |
| M3 | Conv2d `cached_col_` 残留巨大缓冲 | `conv2d_operator.h:127` | 大输入下约 3.5GB 持续占用 |
| M4 | BatchNorm GPU 驻留缓冲 epoch 间不释放 | `batch_norm_operator.cpp:355-357` | 多 BN 层常驻 GPU |
| M5 | SPPFOperator 缓存 4 个 feature map | `sppf_operator.cpp:236-257` | 约 1.6GB 常驻 CPU，类旧分支 #3 |
| M6 | C2fOperator `cached_flows_` 保留中间张量 | `c2f_operator.cpp:388` | 类旧分支 #3 模式 |
| M7 | DAGTrainer batch 间 router 不清理 | `dag_trainer.cpp:339-343` | 2x batch 激活峰值 |
| M8 | `initialize()` 失败路径资源清理不完整 | `compute_context.h:60-63` | 边界条件 |

### 1.3 低风险（4 个）

| # | 问题 | 要点 |
|---|------|------|
| L1 | RHI debug resource_tracker 未集成到训练流程 | 阻碍运行时泄漏检测 |
| L2 | TensorRouter::clear() 不释放 map 容量 | 类旧分支 #2 rehash 模式 |
| L3 | GpuOperator 空 GpuTensor 成员 | CPU 路径微量开销 |
| L4 | shared_ptr 循环引用检查 | ✅ 安全，无循环 |

### 1.4 旧分支 6 个已修复问题对照

| # | 旧分支问题 | 新分支状态 |
|---|-----------|-----------|
| 1 | forward_token budget 过度分配 | ✅ 已规避 |
| 2 | workspace 残留 (rehash) | ⚠️ 相似模式 (L2, M3) |
| 3 | saved_layer_outputs_ 重复 | ⚠️ 相似模式 (M5, M6) |
| 4 | grad_buffers 持久化 | ✅ 已规避 |
| 5 | last_batch_output_ 残留 | ✅ 已规避 |
| 6 | conv_layer backward buffer 常驻 | ⚠️ 部分改善 (H4) |

---

## 二、旧分支显存管理迁移评估

### 2.1 VRAM 监视（DX12 后端接入）
- **旧分支实现**: `include/rhi/directx12/dx12_vram_monitor.h` — DXGI 1.4 QueryVideoMemoryInfo
- **新分支现状**: `compute_context_vram.cpp` 第 19 行硬编码仅 GL，DX12 返回 false
- **适用性**: `dx12_vram_monitor` 与 `gl_vram_monitor` 接口完全同构（`query_usage(total, used) → bool`），可直接复用
- **优先级**: **必须** — DX12 是 Windows 首选后端，VRAM 查询失效导致大图切分保护、溢出模式决策全部失效
- **改动**: compute_context_vram.cpp 增加 DX12 分支（~3 行）

### 2.2 Buffer Pool 机制
- **旧分支 GL**: `gl_buffer_pool.h` — 2幂分桶 + LRU + overflow（85%/80%滞回）+ 代次标记 + 2048对象上限
- **旧分支 DX12**: `dx12_staging_buffer.h:494-656` — 精确尺寸分组 + 延迟退役，无 LRU/overflow
- **新分支现状**: `create_gpu_buffer()` 直接调用 `create_staging_buffer()`，无任何池化。48 处 `allocate_gpu_tensor` 全走直接分配
- **适用性**: **需要封装** — 旧分支 `rhi::buffer_pool` 返回类型 `AI::network::gpu::gpu_tensor` 与新分支 `GpuTensor` 类型不兼容
- **推荐方案**: 在 `compute_context` 层封装，底层复用 RHI pool 实例
- **优先级**: **必须** — 48 处直接分配导致 DX12 反复 CreateCommittedResource 造成显存碎片

### 2.3 延迟回收机制
- **旧分支实现**: `gpu_backend.cpp` 的 `set_pool_linkage()` — advance/retire_all/retire_batch 三回调联动 dispatcher
- **新分支现状**: DAGTrainer 调用了 `begin_batch()`/`end_batch_submit()`，但未调用 `set_pool_linkage()`，dispatcher pool 回调为空
- **适用性**: **必须引入** — 无 advance→retire 链路则池化形同虚设，DX12 上可能 DEVICE_REMOVED
- **改动**: `compute_context::initialize()` 调用 `dispatcher_->set_pool_linkage()`

### 2.4 健康监控
- **旧分支**: `stats_summary()` / `dump_stats()` 已在 GL 和 DX12 pool 中实现
- **新分支**: 随 pool 引入自动获得
- **优先级**: **建议** — `dag_trainer` 每 epoch 调用即可

---

## 三、DX12 路径启用差距

### 3.1 Shader 覆盖情况

> **重要约束**: GLSL→HLSL 自动转换器已挂起不可用，DX12 路径需要手动编写 HLSL 着色器。

新分支 9 个 shader 文件，DX12 HLSL 覆盖：

| Shader 文件 | GLSL 数量 | HLSL 数量 | 缺失 HLSL |
|------------|----------|----------|----------|
| elementwise_shader.h | 4 | **2** (SiLU fwd+bwd) | activation fwd+bwd |
| cbs_shader.h | 1 | **1** | ✅ 已完成 |
| conv2d_shader.h | 4 | 0 | forward, backward_input, backward_weight, backward_bias |
| dense_shader.h | 4 | 0 | forward, backward_input, backward_weight, backward_bias |
| batch_norm_shader.h | 4 | 0 | stats_forward, output, backward, inference_forward |
| pooling_shader.h | 4 | 0 | 2x2, general, maxpool_backward, avgpool_backward |
| concat_shader.h | 1 | 0 | forward |
| conv2d_gemm_shader.h | 2 | 0 | im2col, gemm_tiled |
| layout_adaptor_shader.h | 2 | 0 | image_to_seq, seq_to_image |
| **合计** | **26** | **3** | **23** |

### 3.2 HLSL 编写约束

从现有 HLSL shader 提取的规范：

```cpp
// 1. 命名：k_<name>_hlsl，命名空间 AI::neural_network::gpu::shaders

// 2. 后端选择模式（算子 .cpp 中统一）：
cfg.shader_source = (ctx.backend() == rhi::backend_type::directx12)
    ? gpu::shaders::k_xxx_hlsl
    : gpu::shaders::k_xxx_glsl;

// 3. cbuffer 约束：
//    - 常量命名 push_constant_1_N（与 GLSL 一致）
//    - 16字节对齐，缺口用占位成员补齐
cbuffer Constants {
    int push_constant_1_0;   // 实际参数
    int push_constant_1_9;   // 占位（对齐需要）
    int push_constant_1_10;  // 占位
    int push_constant_1_11;  // 占位
    int push_constant_1_12;  // 实际参数
}

// 4. Binding：register(u0), register(u1)... RWStructuredBuffer<float>
// 5. Thread group：[numthreads(X, Y, 1)] void main(uint3 DTid : SV_DispatchThreadID)
// 6. atomicAdd(float) 不可用 — pool_backward 需用 structured buffer + interlocked 模拟
// 7. "RHI 就繁"：DX12 shader 按后端最优实现，不做 GLSL→HLSL 直译
```

### 3.3 其他 DX12 差距

| 项目 | 状态 | 工作量 |
|------|------|--------|
| VRAM 查询接入 compute_context | 缺失 | S |
| DX12 buffer pool overflow 模式 | 缺失，短期可不加 | M |
| DX12 已知缺损问题（5 个） | 均不影响 AI 训练/推理路径 | 暂不处理 |
| GpuOperator-RHI 交互链路 | **已完整集成** | 无需改动 |
| descriptor set 管理 | **已完整支持**（延迟分配+脏检查+缓存复用） | 无需改动 |

---

## 四、讨论修正（Phase 1 报告商讨后）

### 修正 1：Buffer Pool 封装层级 — 修改 GpuTensor，不改 RHI

**原方案**：compute_context 层封装 buffer_pool + GpuTensor 适配
**修正后**：`buffer_pool::acquire()` 改为返回 `shared_ptr<rhi::buffer>`（通用 RHI 类型），各分支在调用点自行包装：

```
buffer_pool::acquire() → shared_ptr<rhi::buffer>  (RHI 层，纯通用)
    ↓
新分支 adapter: 包装为 GpuTensor (+ LayoutKind + shape)
旧分支 adapter: 包装为 gpu_tensor (+ residency + version)
```

**理由**：`gpu_tensor` 的 `element_count` 和 `host_data` 是 AI 模块特有概念（绘图/通用计算按字节/顶点思考，不按"元素"），不应沉入 RHI。RHI 保持干净。

**GpuTensor 修改点**：
- 新增构造：`GpuTensor(shared_ptr<rhi::buffer> buf, size_t element_count, LayoutKind layout)`
- 与 `buffer_pool` 交互时在 `compute_context` 层做 `buffer → GpuTensor` 包装
- `buffer_pool.h` 去掉对 `AI/network/gpu/gpu_backend.h` 的依赖，`acquire()` 返回 `shared_ptr<rhi::buffer>`

### 修正 2：vram_info 增加 usage_pct

**原 vram_info**：
```cpp
struct vram_info {
    size_t total_bytes = 0;
    size_t used_bytes = 0;
};
```

**修正后**：
```cpp
struct vram_info {
    size_t total_bytes = 0;
    size_t used_bytes = 0;
    int usage_pct = -1;  // 0-100 百分比；-1 表示无法获取
};
```

`query_vram()` 在返回字节的同时计算百分比，上层按需取用（overflow 决策用 pct，日志用 MB）。

### 修正 3：TensorRouter 双重存储澄清

`store_compute()` 中当 `co.has_cpu()` 为 true 时：
1. `compute_outputs_[name] = co` — ComputeOutput 整体存入（含 CPU 数据）
2. `tensors_[name] = co.cpu` — 同一份 CPU 数据又拷贝到 tensors_ map

**两重存储**：同一份 CPU 数据在两个 map 中各存一份。修复方向：移除 `tensors_[name] = co.cpu` 的立即同步，统一由 `get_as_cpu()` 按需从 `compute_outputs_` 获取。

---

## 五、综合实施优先级（修正后）

| 优先级 | 步骤 | 问题/目标 | 工作量 |
|--------|------|----------|--------|
| **P0** | compute_context 析构函数释放 vram_mon_ 裸指针 | H1 | S |
| **P0** | TensorRouter::store_compute() 移除立即同步 | H3 | S |
| **P0** | compute_context_vram.cpp 增加 DX12 VRAM 查询 + vram_info 加 usage_pct | T2-VRAM + 修正2 | S |
| **P1** | Conv2d backward 复用 gpu_weight_cache_ | H4 | S |
| **P1** | Conv2d CPU backward 预分配临时缓冲 | H5 | S |
| **P1** | buffer_pool 接口改用 shared_ptr\<rhi::buffer\> + GpuTensor 适配 | 修正1 + T2-BufferPool | M |
| **P1** | compute_context 引入 pool linkage（延迟回收） | T2-延迟回收 | S |
| **P2** | 复合算子缓存清理（C2f/SPPF backward 后 clear+shrink） | M5+M6 | S |
| **P2** | DAGTrainer batch 间清理 + epoch 结束 BN 缓冲释放 | M4+M7 | S |
| **P3** | 编写缺失的 23 个 HLSL shader | DX12 路径 | L |
| **P3** | resource_tracker 集成到训练流程 | L1 | S |

**预估工作量**: P0-P2 约 5-8 个工作日（纯代码修改），P3（HLSL shader）约 15-20 个工作日。
