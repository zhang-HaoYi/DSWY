# c2f_operator

> 模块文件：include/AI/neural_network/operators/c2f_operator.h（声明）+ src/AI/neural_network/operators/c2f_operator.cpp（实现）
> 职责：YOLOv8 C2f 复合算子，cv1（Conv2d+BN+SiLU）→ chunk(2) → n 个 Bottleneck（带可选 shortcut）→ cat → cv2，前反向均按 4D batch 处理，带 GPU 快路径。
> 交叉链接：[../README.md](../README.md)、[composite_operator.md](composite_operator.md)、[conv2d_operator.md](conv2d_operator.md)、[batch_norm_operator.md](batch_norm_operator.md)、[silu_operator.md](silu_operator.md)、[channel_slice_operator.md](channel_slice_operator.md)、[elementwise_add_operator.md](elementwise_add_operator.md)、[../registry/operator_registry.md](../registry/operator_registry.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

C2fOperator 继承 `CompositeOperator` 与 `gpu::GpuOperator`，把 YOLOv8 的 C2f 结构打包成单个 DAG 节点。内部子算子经 registry 的 `create_sub` 构造，参数由 `parameters()` 聚合（继承自 [composite_operator.md](composite_operator.md)）。

内部拓扑（`hidden = out_channels / 2`）：

```text
input [N, in_channels, H, W]
├── cv1: Conv2d(in→out, k1 s1 p0) + BN + SiLU            → [N, out, H, W]
├── chunk(2)                                             → f0, f1 各 [N, hidden, H, W]
├── for i in 0..n-1:
│     t = Conv2d(hidden→hidden, k3 s1 p1) + BN + SiLU
│         + Conv2d(hidden→hidden, k3 s1 p1) + BN + SiLU  （吃 flows[i+1]）
│     f_{i+2} = shortcut ? t + flows[i+1] : t
├── cat(f0 .. f_{n+1})                                   → [N, (n+2)*hidden, H, W]
└── cv2: Conv2d((n+2)*hidden→out, k1 s1 p0) + BN + SiLU  → [N, out, H, W]
```

设计要点：

1. 统一 4D 约束，forward 整批 `[N,C,H,W]`，backward 接收并回传 4D 梯度，batch>1 与逐张等价。
2. Split 与 Cat 用 `chunk_along_channels` / `cat_along_channels` 的 Tensor 数据操作实现，不依赖 ConcatOperator。
3. backward 按分支拓扑累计梯度，shortcut 打开时 `flows[i+1]` 的梯度是 bottleneck 路径与恒等分支之和。
4. 反向链尾对 grad_input 做 NaN/inf 防护（`sanitize_grad`），参数梯度不做 sanitize。
5. GPU 路径分支缓冲全程 GPU 驻留，子链任一环节失败即整体 failure，由 DAG 回退 CPU。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/operators/c2f_operator.h"
```

头文件内部引入树：

```text
c2f_operator.h
├── #include "AI/neural_network/operators/composite_operator.h"      → CompositeOperator / create_sub
├── #include "AI/neural_network/operators/channel_slice_operator.h"  → ChannelSliceOperator（GPU 编排）
├── #include "AI/neural_network/operators/elementwise_add_operator.h"→ ElementwiseAddOperator（GPU 编排）
├── #include "AI/neural_network/core/tensor.h"                       → Tensor
├── #include "AI/neural_network/basic/parameter.h"                   → Parameter
├── #include "AI/neural_network/gpu/gpu_operator.h"                  → gpu::GpuOperator / GpuTensor / ComputeInput / ComputeOutput
└── #include <vector> <memory> <string> <random>
```

实现文件追加引入：

```text
c2f_operator.cpp
├── #include "AI/neural_network/operators/c2f_operator.h"
├── #include "AI/neural_network/registry/operator_registry.h"
├── #include "AI/neural_network/operators/conv2d_operator.h"
├── #include "AI/neural_network/operators/batch_norm_operator.h"
├── #include "AI/neural_network/operators/silu_operator.h"
├── #include "AI/neural_network/compute/compute_context.h"
├── #include "AI/neural_network/compute/gpu_path_telemetry.h"
└── #include <algorithm> <any> <cmath> <random> <string>
```

链接目标为静态库 `mylib_ai_neural_network`。子算子经类型串 `"conv2d"`、`"batch_norm"`、`"silu"`、`"_channel_slice"`、`"_elementwise_add"` 从注册表构造，不硬编码 new。

## 3. 类型定义

本模块不定义独立类型。`setup` 配置键：

| 键 | 期望类型 | 缺省 | 说明 |
|---|---|---|---|
| `in_channels` | `size_t` / `double` / `float` | 0 | 输入通道数，0 报错 |
| `out_channels` | 同上 | 0 | 输出通道数，必须为偶数，0 报错 |
| `n` | 同上 | 0 | Bottleneck 数量，允许 0 |
| `shortcut` | `bool` | false | Bottleneck 是否带残差相加 |

隐藏宽度 `hidden` 不是配置项，恒为 `out_channels / 2`。

## 4. API 参考

### 4.1 setup

```cpp
mylib::result<void> setup(const OperatorConfig& config);
```

处理流程（与实现一致）：

1. 解析四个配置键。`in_channels` 或 `out_channels` 为 0 返回 `invalid_argument`（"C2fOperator::setup: in_channels 和 out_channels 不能为 0"）。
2. `out_channels` 为奇数返回 `invalid_argument`（"C2fOperator::setup: out_channels 必须为偶数（chunk(2) 需要等分）"）。
3. 依次创建 cv1 的 conv2d（1x1 s1 p0，in→out）、batch_norm（num_features=out）、silu，并 `add_sub_operator` 挂入子算子列表。
4. 创建 n 个 Bottleneck，每个含两个 conv2d（3x3 s1 p1，hidden→hidden）+ batch_norm + silu 共 6 个子算子。
5. 创建 cv2 的 conv2d（1x1 s1 p0，(n+2)*hidden→out）、batch_norm、silu。
6. 创建 GPU 编排算子 `_channel_slice` 与 `_elementwise_add`，存入 `slice_op_` / `add_op_`，刻意不进 `subs_`。

任一子算子创建失败返回其错误码，消息形如 "C2fOperator::setup: cv1 conv2d 创建失败: …"、"… bottleneck 创建失败: …"、"… cv2 conv2d 创建失败: …"、"… _channel_slice 创建失败: …"。动态类型转换失败返回 `internal_error`（"C2fOperator::setup: _channel_slice 类型转换失败" / "_elementwise_add 类型转换失败"）。

> ⚠️ `setup` 会重建全部子算子，重复调用丢弃已训练的子算子参数。

### 4.2 forward

```cpp
mylib::result<Tensor> forward(const Tensor& input) override;
```

输入 `[N, in_channels, H, W]`，输出 `[N, out_channels, H, W]`。失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 输入非 4D | `invalid_argument` | C2fOperator::forward: 输入须为 4D [N,C,H,W] |
| 未 setup 或子算子为空 | `not_initialized` | C2fOperator::forward: 未调用 setup 或子算子为空 |
| 通道数不等于 in_channels | `invalid_argument` | C2fOperator::forward: 输入通道数不匹配 |
| cv1 链失败 | 透传子算子错误 | C2fOperator::forward: cv1 失败: … |
| bottleneck[i] 链失败 | 透传子算子错误 | C2fOperator::forward: bottleneck[i] 失败: … |
| shortcut 相加失败 | 透传 add 错误 | C2fOperator::forward: bottleneck shortcut add 失败: … |
| cv2 链失败 | 透传子算子错误 | C2fOperator::forward: cv2 失败: … |

流程即 §1 拓扑图：cv1 → chunk(2) 得 f0/f1 → 逐个 Bottleneck 生成 f_{i+2}（shortcut 时与 flows[i+1] 相加）→ 缓存 `cached_flows_` → cat → cv2。`cached_flows_` 保存各分支流输出，是 backward 的“前向已执行”判据。

### 4.3 backward

```cpp
mylib::result<Tensor> backward(const Tensor& grad_output) override;
```

梯度形状 `[N, out_channels, H, W]`。失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 无前向缓存 | `not_initialized` | C2fOperator::backward: 未执行前向或缓存失效 |
| 梯度非 4D | `invalid_argument` | C2fOperator::backward: 期望 4D [N,C,H,W] 梯度 |
| cv2 / bottleneck[i] / cv1 链反向失败 | 透传子算子错误 | C2fOperator::backward: cv2 backward 失败: … 等 |

处理流程（与实现一致）：

1. cv2 逆序反向，得 grad_cat `[N, (n+2)*hidden, H, W]`。
2. `chunk_along_channels(g, n_+2)` 拆成各分支梯度 grad_flows。
3. 逆序遍历 bottleneck：梯度经 bottleneck 链反向后累加到 `grad_flows[i+1]`，shortcut 打开时再累加恒等分支 `grad_flows[i+2]`。
4. `grad_flows[0]` 与 `grad_flows[1]` cat 回 grad_cv1，经 cv1 逆序反向得 grad_input。
5. `sanitize_grad` 把 grad_input 中的 NaN/inf 原地置 0，并计数告警 "C2fOperator::sanitize_grad: 梯度中存在 N 个 NaN/inf，已置零"。

> ⚠️ sanitize 只作用于 grad_input。写入 `Parameter` 的 dgamma/dW 等参数梯度不做置零，注入 NaN 时参数梯度可能含非有限值。

### 4.4 type 与继承接口

```cpp
std::string type() const override;   // "c2f"
```

`parameters()`、`init_params()`、序列化接口继承自 [composite_operator.md](composite_operator.md) 与 [../core/operator.md](../core/operator.md)，遍历 `subs_` 中的全部带参子算子。

### 4.5 GPU 快路径

```cpp
bool supports_gpu() const override { return true; }
mylib::result<gpu::ComputeOutput> forward_device(const gpu::ComputeInput& in) override;
mylib::result<gpu::GpuTensor> backward_gpu_tensor(const gpu::GpuTensor& grad_output) override;
void warm_prologue_params(LayoutKind layout) override;
void flush_param_grads_to_parameters() override;
void collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) override;
void finish_pending_param_grads(bool ok) override;
void clear_pending_param_grads() override;
bool sync_cpu_backward_cache_from_gpu() override;
```

`forward_device` 行为：

1. 入口先清 `cached_flows_` 并置 `gpu_forward_valid_ = false`（防跨 batch 早退读到陈旧缓存）。
2. `compute_device() == RHI`、上下文可用、编排原语与子链齐备时走 GPU 编排：cv1 逐子算子委托 → `_channel_slice` 拆 chunk → n 个 Bottleneck（`_elementwise_add` 做 shortcut）→ `_channel_slice` 组装 cat → cv2。分支缓冲 `gpu_flows_` 与 `gpu_cv1_out_` 全程 GPU 驻留。
3. 接力处校验子算子返回的确是 GPU 结果，子算子内部降级返回 CPU 结果时立即 `failure(invalid_argument)`，不把空 `.gpu` 静默往下传。
4. 入口条件不满足时回退 CPU forward，经 `diagnostics::note_gpu_fallback` 记账；无 CPU 输入返回 `unavailable`（"C2f GPU 回退缺少 CPU 输入"）。

GPU 路径典型失败点：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| GPU 上下文 / 编排原语 / 前向驻留缺失 | `unavailable` | C2f GPU 反向不可用（缺 GPU 上下文 / 编排原语 / 本轮前向驻留） |
| 输入缺 4D shape | `invalid_argument` | C2f GPU: 输入缺少 4D shape（GPU 与 CPU 两侧均无法解析 B/C/H/W） |
| 通道数不匹配 | `invalid_argument` | C2f GPU: 输入通道数与 in_channels 不匹配（…） |
| 尺寸为 0 | `invalid_argument` | C2f GPU: 输入尺寸为 0 |
| grad_output 无缓冲 / 缺 shape / 通道数错 / 元素数错 | `invalid_argument` | C2f GPU 反向: 对应描述 |
| grad_input 元素数与 `[B, in_channels, H, W]` 不一致 | `invalid_argument` | C2f GPU 反向: grad_input 元素数 … 不一致 |
| sanitize 全零缓冲上传失败 | `internal_error` | C2f GPU 反向: sanitize 全零缓冲上传失败 |
| 子算子反向失败 | 透传 `unavailable` / `invalid_argument` / `internal_error` | 消息来自子算子 |

`backward_gpu_tensor` 是 CPU 版 backward 的 GPU 镜像：cv2 逆序 → `_channel_slice` 拆 grad_cat → bottleneck 逆序加 shortcut 累加 → grad_f[0]/grad_f[1] 回填 → cv1 逆序 → grad_input，全程不出 GPU。入口不经 `gpu_enabled()` / `compute_device()` 门，只自检上下文、编排原语与 `gpu_forward_valid_`。返回前经 `sanitize_grad_gpu` 对 grad_input 做一次非有限值置 0（实现为与全零张量做一次 `_elementwise_add`）。

批尾接口递归作用于全部带参子算子：

| 接口 | 行为 |
|---|---|
| `warm_prologue_params` | 递归预热 cv1/bottleneck/cv2 内带参叶子的 GPU 参数驻留 |
| `flush_param_grads_to_parameters` | 递归下载子算子 pending 参数梯度并累加 |
| `collect_pending_param_grads` | 递归收集子算子 scratch 指针 |
| `finish_pending_param_grads(ok)` | 递归按 ok 累加或丢弃 |
| `clear_pending_param_grads` | 递归丢弃未 readback 的 pending，GPU 反向失败回退 CPU 前必调 |
| `sync_cpu_backward_cache_from_gpu` | 下载 `gpu_flows_` 重建 `cached_flows_`，并对 `subs_` 逐个递归 sync |

`sync_cpu_backward_cache_from_gpu` 的早退条件是 `cached_flows_` 非空。这要求每轮 GPU 前向入口必须先清空它，否则第 2 个 batch 起的回退反向会读到已被叶子清空的缓存，SiluOperator 报“缺少前向缓存”，生产链 `dag_trainer` 中止 run()。修复背景见 .cpp 内该函数前的注释块。

## 5. 行为详解

### 5.1 错误码对照表

| 失败点 | 返回错误码 | 说明 |
|---|---|---|
| setup 通道校验 / 子算子配置错 | `invalid_argument` | 含 out_channels 奇数 |
| setup 子算子创建失败 | 透传 registry 错误码 | 消息前缀标出哪一段 |
| setup 动态类型转换失败 | `internal_error` | _channel_slice / _elementwise_add |
| forward 形状或通道错 | `invalid_argument` | 4D 与 in_channels 校验 |
| forward 未 setup | `not_initialized` | 与形状校验分开 |
| backward 无前向缓存 | `not_initialized` | cached_flows_ 为空 |
| GPU 入口条件不满足且无 CPU 输入 | `unavailable` | 回退路径 |
| GPU 形状 / 通道 / 元素数守卫 | `invalid_argument` | 前向与反向对称 |
| GPU 缓冲或调度失败 | `internal_error` | 消息含上下文错误或阶段名 |

### 5.2 分支拓扑梯度

| 拓扑 | flows[i+1] 的梯度组成 |
|---|---|
| `shortcut=false` | 只经 bottleneck 链反传的 g_residual |
| `shortcut=true` | g_residual + grad_flows[i+2]（恒等分支） |

下游梯度靠逆序遍历在 `grad_flows[i+2]` 上累积完成，顺序保证每个分支流拿到全部下游贡献后再往下传。

### 5.3 NaN 语义（CPU 与 GPU 有意分歧）

| 路径 | 置零时机 | 日志 |
|---|---|---|
| CPU | 非有限值传播到链尾 `sanitize_grad(g_cv1)` 统一置 0 | 计数告警 |
| GPU | `_elementwise_add` 在每个 add 累加点早置零 + 链尾 `sanitize_grad_gpu` | 静默 |

两端共享的契约只有“返回的 grad_input 不含非有限值”，中间态不保证一致。参数梯度在两条路径都不做 sanitize，注入 NaN 时参数梯度可含大量非有限值。完整背景见头文件 `backward_gpu_tensor` 声明处的 ⚠️ 注记。

### 5.4 shape 约定

| 阶段 | 形状 |
|---|---|
| 输入 | `[N, in_channels, H, W]` |
| cv1 输出 | `[N, out_channels, H, W]` |
| 分支流 f0..f_{n+1} | 各 `[N, hidden, H, W]` |
| cat 输出 | `[N, (n+2)*hidden, H, W]` |
| 输出 / 梯度 | `[N, out_channels, H, W]` |

GPU 路径在前向与反向都做元素数与 4D shape 的交叉守卫，防止错形梯度静默产出体积不同的结果。

### 5.5 T8 反向减分配与驻留复用（MYLIB_V3_C2F_BWD_*，2026-12-20）

GPU 反向 `backward_gpu_tensor` 的编排开销优化（P0：c2f 反向 440.72 ms，占 backward 50.5%）。
四个开关纪律同 `conv2d_operator.cpp:42-67`：**每调用读 getenv**（同进程可切）；RESIDENT /
ADD_INPLACE / SLICE_FIXED 缺省开、只认精确 `"0"` 关；SANITIZE 缺省关、只认精确 `"1"` 开
（缺省极性由 batch8 同窗配对 A/B 裁定，见下）。

| 开关 | 缺省 | 语义 | 关闭时 |
|---|---|---|---|
| `MYLIB_V3_C2F_BWD_RESIDENT` | 1（开） | `grad_f[0..n+1]` 与 `grad_cv1` 的目标缓冲**跨调用驻留复用**（`bwd_grad_f_slots_` / `bwd_grad_cv1_slot_`；元素数/存储精度/布局匹配才复用，不匹配照旧新分配） | 每次反向新分配 |
| `MYLIB_V3_C2F_BWD_ADD_INPLACE` | 1（开） | 两处 add 累加 `grad_f[i+1] += g_res` / `+= g_out` 结果**写回 grad_f 槽本身**（`ElementwiseAddOperator::add_gpu(a,b,dst)`，dst 可与 a/b 同缓冲） | 结果缓冲新分配（原路径） |
| `MYLIB_V3_C2F_BWD_SLICE_FIXED` | 1（开） | **融合拆分**：grad_cat 的 (n+2) 段一次 dispatch 写入（seg0 直落 grad_cv1 前半 `[0,h)`、seg i≥1 落 `grad_f[i]`），merge 随之缩为 1 段回填；门控 fp32 或（T14 起）DX12 packed fp16 且 count=(n+2)≤8，任一校验/调度失败打 `note_gpu_fallback` 并**回退逐段原路径**（该路径重写全部段，结果与未试融合一致）。T14 的 fp16 变体 `k_channel_split_fused_fp16_hlsl` 是同一纯搬运映射（half→float→half 精确），与 fp32 逐位一致；GL fp16 仍走回退 | 恒走 (n+2) 次 `copy_into_gpu` + 2 次回填 |
| `MYLIB_V3_FP16_C2F_SLICE_FUSED` | 1（开；T14 修复轮新增；3 次 13-epoch 配对中位 −1.7%、2/3 on 更快，保留开） | **仅 fp16 的融合拆分独立开关**（fp32 仍只受 `MYLIB_V3_C2F_BWD_SLICE_FIXED`）：二者都开且 `DX12 && dtype==fp16` 才走 packed half 融合拆分，否则回退逐段；不改 fp32/路线 A 语义 | fp16 恒走逐段 `copy_into_gpu` |
| `MYLIB_V3_C2F_BWD_SANITIZE` | 0（关，2026-12-20 修复轮改） | **=1 时**：sanitize 全零加数首建/尺寸变化时用批内清零核 `k_fill_zero_*`（`c2f_fill_zero_gpu`，计算段 dispatch，不关批、不上传）；失败回退原 T-P2「关批→上传→开批」 | T-P2 关批上传（缺省，与 T8 前一致） |

- **缺省极性（batch8 端到端同窗配对 A/B）**：`bench_train_perf --arms batch --epochs 13
  --ab-env NAME[,NAME...]` 新增非 breakdown 的按 epoch 奇偶配对（epoch0 丢弃；`[bench-ab]`
  报 off/on 中位）。最终构建、Turbo、无并行构建、GPU 空闲窗口 2026-12-20 16:14，n_each=6：
  四开关整组 off 119.736 / on 116.699 ms/图（−2.5%；前一同窗 127.217/124.929，−1.8%）；
  RESIDENT off 115.881 / on 114.285（−1.4%）；ADD_INPLACE 117.532/113.668（−3.3%）；
  SLICE_FIXED 118.880/115.700（−2.7%）⇒ 三项保留缺省开。SANITIZE off 115.323 / on 116.414
  （+0.9%，噪声）：该开关只在**每个 C2fOperator 一次**的全零缓冲首建时生效（落在 epoch0 预热
  轮），epoch0 之后两臂执行同一代码路径，batch8 门协议（丢弃 epoch0）无法证明缺省开不劣 ⇒ 按
  D1「中间态优先」改为缺省 OFF（`=1` 显式开启）。其一次性收益可核：`up_bytes` 392,998,356（开）
  vs 515,878,356（关），约 122.88 MB 主机上传被各 C2fOperator 的批内清零核取代（yolov8n 预设 8 个 C2f 实例，仅首建）。
- **口径**：`--breakdown --ab-env` 强制 `MYLIB_V3_TRAIN_BATCH=0`（逐样本臂、n_each=11），只作
  内核级归因，**不是** batch8 门协议；本次 bench exe 已编入并行未提交的 RHI/debug/data 改动，
  跨窗口与 T7 基线 124.518 的差值不作 T8 归因，T8 归因以同窗 A/B 为准。干净默认构型 batch8
  （默认 = 前三开关开、SANITIZE 关）3 次：115.219 / 119.995 / 116.173 → 中位 116.173 ms/图
  （≤125 硬线；仍 >115 的 D1 必达线，如实记录）。
- **位级等价与正确性（真实 GPU 证据）**：融合拆分与逐段拆分是同一读写映射的纯拷贝；in-place
  add 与出点分配版跑同一 elementwise_add shader（线程 i 只读写下标 i，fp16 打包写的原子只碰
  自己半字），结果位级一致。GPU 实测：`bench_train_perf --arms batch` 的 5 epoch loss 在 T8
  开关开/关下逐位相同（47.2747 / 42.3025 / 41.3352 / 38.5183 / 34.4005）；最终构建默认构型下
  `test_gpu_c2f` 28/28、`test_gpu_elementwise_add` 10/10、`test_gpu_channel_slice` 10/10、
  `test_gpu_parity_ops` ALL PASSED、`test_op_parity_operators` 93 用例 failed=0、
  `test_op_parity_fusion` 15 用例 failed=0、`test_v3_batch_parity` 3/3、`test_v3_train_gpu` 4/4、
  `test_v3_train_batch` 7/7、`test_v3_trainer` 18/18、`test_train_session` 5/5、
  `test_gpu_training_e2e` 1/1、`test_gpu_backward_tensor` 18/18、
  `test_v3_train_cmd_epilogue` 2/2、`test_yolov8_batch_train` 1/1 全 exit=0。`test_dag_trainer`
  走 CPU 路径、不覆盖 T8 的 GPU 开关，且其 `run_injects_assigner_only_when_explicit`（10/11）
  是 T7/HEAD 既有红（assigner 注入路径，非 T8 引入），不能作为 T8 位级证据。
- **NaN 语义（§5.3）不变**：add 累加点仍由 elementwise_add shader 早置零、链尾仍做一次
  `sanitize_grad_gpu`；本轮未增删 sanitize 时机，参数梯度仍不 sanitize。
- **驻留槽安全边界**：`grad_f`/`grad_cv1` 不逃逸出 `backward_gpu_tensor`（只被本层反向读，
  子链输出一律新分配），返回给上层的是 sanitize 输出（仍为新缓冲）。
- **降级项（2026-12-20 修复轮明确记录）**：
  1. 意图④「sanitize 与链尾 add 融合」未实现，且按当前算子结构不可在 T8 范围内等价实施：
     cv1 链为 conv→bn→silu，逆序链尾是 conv2d backward（`c2f_operator.cpp:219-252`），不存在
     可融合的 elementwise add；sanitize 自身已是单次 `add_gpu(g, zero)`（1 dispatch）。再融合
     须改 conv2d backward 的输出写回（跨 T8 范围，且会改变非 c2f 调用点的 NaN 行为，违反
     §5.3 语义不变约束）。④ 的另一半「避免首建关批同步」已实现（`MYLIB_V3_C2F_BWD_SANITIZE=1`
     显式开启，缺省关见上）。
  2. 意图① 的「中间梯度缓冲池驻留」只覆盖 c2f 自有 `grad_f`/`grad_cv1`；子链中间梯度
     （`g_res`/`gc` 等）由 conv/bn/silu backward 内部 `allocate_gpu_tensor` 分配，已走
     `create_gpu_buffer`→`rhi::buffer_pool::acquire`（`compute_context_vram.cpp:157-170`）
     自动池化复用；要由 c2f 驻留需给子算子 backward 增输出目标参数（跨 T8 范围、别名风险）。
     实测 allocate 段中位 0.001–0.002 ms（`trace_add*.log` 882 点），无收益空间。
- **归因探针** `MYLIB_C2F_BWD_TRACE`（缺省关）：=1 每阶段末关批同步（阶段 wall = 录制+GPU 执行）；
  =2 只计 CPU 录制；=3 另在 `ElementwiseAddOperator::add_gpu` 打分段计时（alloc/shader/bind/disp）。
  `steady_clock` 仅在 TRACE=3 时读取；TRACE≠3 时 add_gpu 无计时开销（env 仍按每调用 getenv
  读取，这是开关/探针纪律）。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 构建与前反向

```cpp
#include "AI/neural_network/operators/c2f_operator.h"

using AI::neural_network::core::Tensor;

int main() {
    AI::neural_network::operators::C2fOperator c2f;

    // ① 配置：32 进 64 出，2 个 Bottleneck，带 shortcut
    AI::neural_network::core::OperatorConfig cfg;
    cfg.params["in_channels"]  = static_cast<size_t>(32);
    cfg.params["out_channels"] = static_cast<size_t>(64);
    cfg.params["n"]            = static_cast<size_t>(2);
    cfg.params["shortcut"]     = true;
    auto sr = c2f.setup(cfg);
    if (!sr.success) return 1;

    // ② 前向：整批 4D
    Tensor x({2, 32, 8, 8});
    std::fill(x.values().begin(), x.values().end(), 0.1f);
    auto fr = c2f.forward(x);

    // ③ 反向：4D 梯度，形状同输出
    if (fr.success) {
        Tensor g(fr.value().shape());
        std::fill(g.values().begin(), g.values().end(), 1.0f);
        auto br = c2f.backward(g);
        return br.success ? 0 : 1;
    }
    return 1;
}
```

### 6.2 错误处理范式

```cpp
auto fr = c2f.forward(x);
if (!fr.success) {
    switch (fr.error) {
        case mylib::error_code::not_initialized:
            // 忘了调 setup
            break;
        case mylib::error_code::invalid_argument:
            // rank 非 4 或通道数不等于 in_channels
            break;
        default:
            // 子算子错误，读 fr.error_string() 中的段名
            break;
    }
}
```

### 6.3 未前向先反向

```cpp
Tensor g({2, 64, 8, 8});
auto br = c2f.backward(g);
// br.success == false
// br.error == mylib::error_code::not_initialized
// br.error_msg == "C2fOperator::backward: 未执行前向或缓存失效"
```

## 7. 常见问题

**setup 报“out_channels 必须为偶数”？**

chunk(2) 要把 cv1 输出等分，`out_channels` 必须能被 2 整除。隐藏宽度恒为 `out_channels / 2`。

**n 可以为 0 吗？**

可以。此时没有 Bottleneck，cat 只拼 f0 与 f1，cv2 输入通道就是 `out_channels`。`setup` 对 n 无额外校验。

**为什么第 2 个 batch 回退 CPU 反向会报“缺少前向缓存”？**

`forward_device` 每轮入口必须清 `cached_flows_`，sync 的早退判据才不会沿用上一轮。叶子算子的 GPU 前向会清空自身 CPU 缓存，跨 batch 复用旧 flows 会让 SiluOperator.backward 拿到空缓存。细节见 §4.5。

**CPU 与 GPU 反向的 NaN 处理一致吗？**

不一致，这是有意分歧。GPU 在 add 累加点早置零，CPU 在链尾统一置零并告警，只有 grad_input 最终无非有限值这一点相同。参数梯度两边都不做 sanitize。

**shortcut 关闭时梯度还有恒等分支吗？**

没有。`shortcut=false` 时 `flows[i+2]` 只是 bottleneck 输出，`grad_flows[i+1]` 只累加 bottleneck 路径的反传结果。

**GPU 子算子降级返回 CPU 结果会怎样？**

`forward_device` 与 `backward_gpu_tensor` 的接力处校验子算子返回类型，发现 CPU 结果立即 `failure(invalid_argument)`，整体回退 CPU，不把空 `.gpu` 往下传。
