# concat_operator

> 模块文件：include/AI/neural_network/operators/concat_operator.h（声明）+ src/AI/neural_network/operators/concat_operator.cpp（实现）
> 职责：多输入张量沿指定维度拼接，支持多输入前反向与 GPU concat shader 快路径，无训练参数。
> 交叉链接：[../README.md](../README.md)、[../core/operator.md](../core/operator.md)、[../gpu/shaders/concat_shader.md](../gpu/shaders/concat_shader.md)、[../gpu/shaders/fp16_select.md](../gpu/shaders/fp16_select.md)、[../registry/operator_registry.md](../registry/operator_registry.md)

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)
- [8. 反向 GPU 多输出通道](#8-反向-gpu-多输出通道)

## 1. 模块定位

ConcatOperator 把多个张量沿 `dim_` 拼接，反向按前向记录的各输入 dim 大小切回梯度。默认 `dim_ = 1`（通道维），注册类型串 `"concat"`。

职责边界：

| 能力 | 归属 | 说明 |
|---|---|---|
| 拼接与梯度切分 | 本模块 | CPU 循环实现，前缀/后缀乘积定位元素 |
| GPU 拼接核 | [../gpu/shaders/concat_shader.md](../gpu/shaders/concat_shader.md) | `k_concat_forward_*`，最多 8 输入 |
| fp32/fp16 选核 | [../gpu/shaders/fp16_select.md](../gpu/shaders/fp16_select.md) | 按输入存储精度选变体 |

设计要点：

1. 无参数算子，`parameters()` 返回空列表，`init_params` 直接成功。
2. 单输入或 `forward(const Tensor&)` 兼容接口不拼接，原样返回输入。
3. 前向缓存 `cached_split_sizes_` 与 `cached_input_shape_`，`backward_multi` 据此切梯度。
4. GPU 路径要求全部输入在 GPU 且不超过 8 个，其余情形统一 CPU 回退并记账。
5. 全程 `mylib::result`，不抛异常。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/operators/concat_operator.h"
```

头文件内部引入树：

```text
concat_operator.h
├── #include "AI/neural_network/core/operator.h"      → OperatorBase / OperatorConfig
├── #include "AI/neural_network/core/tensor.h"        → Tensor
├── #include "AI/neural_network/gpu/compute_io.h"     → 调度配置类型
├── #include "AI/neural_network/gpu/gpu_tensor.h"     → gpu::GpuTensor
├── #include "AI/neural_network/gpu/gpu_operator.h"   → gpu::GpuOperator / ComputeInput / ComputeOutput
└── #include <vector> <random> <string>
```

实现文件追加引入：

```text
concat_operator.cpp
├── #include "AI/neural_network/operators/concat_operator.h"
├── #include "AI/neural_network/registry/operator_registry.h"
├── #include "AI/neural_network/compute/compute_context.h"
├── #include "AI/neural_network/compute/gpu_path_telemetry.h"
├── #include "AI/neural_network/gpu/shaders/concat_shader.h"
├── #include "AI/neural_network/gpu/shaders/fp16_select.h"
├── #include "mylib/result.hpp"
└── #include <sstream> <algorithm> <numeric>
```

链接目标为静态库 `mylib_ai_neural_network`。

## 3. 类型定义

本模块不定义独立类型。构造与结构状态：

| 成员 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `dim_` | `int` | 1 | 拼接维度，`dim()` 可读 |
| `parameters_` | `std::vector<Parameter*>` | 空 | 无参数 |
| `cached_split_sizes_` | `std::vector<size_t>` | 空 | 各输入在 dim 维的大小 |
| `cached_input_shape_` | `std::vector<size_t>` | 空 | 参考输入形状（非拼接维全同） |

`serialize` 输出 `{"dim":N}`，`deserialize` 用字符串查找解析 `"dim"` 字段后 `std::stoi` 赋值，找不到字段则保持现状并返回成功。

## 4. API 参考

### 4.1 构造

```cpp
ConcatOperator();          // dim = 1
explicit ConcatOperator(int dim);
```

无 setup 通路，拼接维度只由构造函数与 `deserialize` 决定。

### 4.2 forward / forward_multi

```cpp
mylib::result<Tensor> forward(const Tensor& input) override;
mylib::result<Tensor> forward_multi(const std::vector<Tensor>& inputs) override;
```

`forward` 是兼容接口：缓存 `cached_input_shape_` 与 `cached_split_sizes_ = {input.dim(dim_)}` 后原样返回输入。`forward_multi` 失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 输入列表为空 | `invalid_argument` | concat forward_multi: 输入列表为空 |
| `dim_` 越界 | `invalid_argument` | concat forward_multi: dim 超出维度范围 |
| 各输入 rank 不一致 | `invalid_argument` | concat forward_multi: 输入维度数不一致 |
| 非拼接维尺寸不一致 | `invalid_argument` | concat forward_multi: 输入形状在非拼接维度上不一致 |

单元素列表直接返回该输入。多输入时先按参考形状校验，再缓存各输入 dim 大小，输出形状为参考形状把 dim 维换成各输入之和，逐段拷贝拼接。

### 4.3 backward / backward_multi

```cpp
mylib::result<Tensor> backward(const Tensor& grad_output) override;
mylib::result<std::vector<Tensor>> backward_multi(const Tensor& grad_output) override;
```

`backward` 是兼容接口，直接成功返回梯度本身。`backward_multi` 失败分支：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| 无前向缓存 | `invalid_argument` | concat backward_multi: 未找到前向缓存，请先调用 forward_multi |

切分按 `prefix × total_dim × suffix` 的输出线性布局定位：对每个输入 i，把输出区间 `[offset, offset+dim_size)` 段拷进形状为 `cached_input_shape_` 把 dim 维换成 `dim_size` 的新张量。`prefix` 是 dim 之前维的乘积，`suffix` 是 dim 之后维的乘积。

> ⚠️ `backward` 兼容接口不做切分，返回的是完整梯度。多输入场景必须用 `backward_multi`，否则下游拿不到各自形状的梯度。

### 4.4 GPU 多输入前向

```cpp
mylib::result<gpu::ComputeOutput>
forward_multi_device(const std::vector<gpu::ComputeInput>& inputs) override;
bool supports_gpu() const override { return true; }
```

处理流程：

1. 输入列表为空返回 `invalid_argument`（"concat forward_multi_device: 输入列表为空"）。
2. 全部输入带 GPU 缓冲、输入数 ≤ 8、`compute_context` 可用时走 `k_concat_forward_glsl/hlsl` 及 fp16 变体（选核经 fp16_select），分支数据零下载，push 布局见 [../gpu/shaders/concat_shader.md](../gpu/shaders/concat_shader.md)。
3. 其余情形统一走 `cpu_fallback`：经 `diagnostics::note_gpu_fallback` 记账（含 GPU 输入时提示“将触发下载”），GPU-only 输入先下载成 CPU Tensor，再调 `forward_multi`，返回 CPU 结果。
4. dim 维大小收集遇到既无 shape 又无法推断维长的输入时也走同一 `cpu_fallback`，两条路径语义逐字相同。

GPU 路径失败点：

| 失败点 | 返回 | 附带消息 |
|---|---|---|
| GPU 输入下载失败 | `internal_error` | concat forward_multi_device: GPU 输入下载失败 |
| 输入既无 CPU 也无 GPU 数据 | `invalid_argument` | concat forward_multi_device: 输入无数据 |
| 形状信息不足或 dim 越界 | `invalid_argument` | concat forward_multi_device: 形状信息不足 |
| 输出分配失败 | `internal_error` | concat forward_multi_device: 输出分配失败 |
| 着色器设置失败 | `internal_error` | concat forward_multi_device: 设置着色器失败 |
| 描述符集创建失败 | `internal_error` | concat forward_multi_device: 创建描述符集失败 |
| 调度失败 | `internal_error` | 消息含调度器错误 |

### 4.5 无参接口

```cpp
const std::vector<Parameter*>& parameters() override;   // 空
std::string type() const override;                       // "concat"
mylib::result<void> init_params(std::mt19937&) override; // 恒成功
mylib::result<std::string> serialize() const override;   // {"dim":N}
mylib::result<void> deserialize(const std::string&) override;
int dim() const;
```

## 5. 行为详解

### 5.1 错误码对照表

| 失败点 | 返回错误码 |
|---|---|
| forward_multi 输入校验、backward_multi 无缓存、GPU 形状守卫 | `invalid_argument` |
| GPU 下载、分配、着色器、描述符、调度失败 | `internal_error` |
| forward / backward 兼容接口 | 无失败路径 |
| init_params / serialize | 无失败路径 |

### 5.2 兼容接口与多输入接口对照

| 场景 | 正确接口 | 兼容接口行为 |
|---|---|---|
| 多输入拼接 | `forward_multi` | 不适用 |
| 多输入梯度切分 | `backward_multi` | `backward` 返回完整梯度，不切分 |
| 单输入透传 | 两者皆可 | `forward` 原样返回输入 |

### 5.3 GPU 走核条件

| 条件 | 结果 |
|---|---|
| 全部输入有 GPU 缓冲、≤8 个、上下文可用 | concat shader，零传输 |
| 任一输入在 CPU | CPU 回退，GPU 输入下载后拼接 |
| 输入数 > 8 | CPU 回退 |
| 上下文不可用 | CPU 回退 |
| dim 维长不可推断 | CPU 回退 |

shader 的 binding 约束是 8 个输入槽（binding 0-7）加输出（binding 8），未用槽位绑定方式见 [../gpu/shaders/concat_shader.md](../gpu/shaders/concat_shader.md)。各维度长度须小于 2^31，push 常量全 int。

### 5.4 序列化格式

`serialize` 产出 `{"dim":N}`。`deserialize` 不是完整 JSON 解析，只查找 `"dim"` 冒号后的整数（支持负号），格式不符或字段缺失时保持原 `dim_` 并返回成功。

### 5.5 T4b/T4c：算子内多线程内核（按输出行切分）+ 宽度决策器

> 方案 §6 T4b / T4c；公共块执行器 [../core/intraop_parallel.md](../core/intraop_parallel.md)；
> 宽度决策器 [../core/intraop_scheduler.md](../core/intraop_scheduler.md)（T4c 取代静态阈值）。

**触发条件**：`core::intraop_subtasks() > 1`（V2 帧执行器按 `DAGNode::num_subtasks` 置位；
V1/训练链缺省 0 ⇒ 本段整段不进，C1 零变化；`forward` 单输入兼容口不涉及）。

**切分方式**（`src/AI/neural_network/operators/concat_operator.cpp:37-104` 论证 + 内核）：
把输出按「行」展开——一行 = 在拼接维 `dim` 上取定 `(p, d)` 后的一整段
连续 `suffix` 个元素（`suffix` = `dim` 之后各维乘积），输出行数 `rows = prefix * total_dim`。
块 = 一段连续输出行，块内逐行做**一次 `memcpy`**：
输入 `i` 起点 `= (p*dim_size[i] + d) * suffix`，输出起点 `= r * suffix`。

**切几块 / 要不要并行（T4c：静态阈值已删除）**：

| 步骤 | 位置 | 含义 |
|---|---|---|
| `decide_intraop(wd)` | `:253` | `work_units = 输出元素数 = rows × suffix`、`total_units = rows = prefix·total_dim`、`hint`；hint <= 1 时**不询问决策器**（C1 零开销面） |
| `sched.blocks >= 2` ⇒ 并行 | `:275` | `run_intraop_decided(sched, block_hint=0, …)`：按行切块 + 计时 + 学习加速比 |
| 否则 ⇒ 单线程 | `:279-281` | `note_intraop_decision` 记账 → `intraop_serial_timer` 采真实单线程成本 → 逐切片单线程复制 |
| 旧静态阈值 | **已删除** | `kConcatMinElemsPerBlock = 16384` 元素（原 `:55`）与 `choose_intraop_blocks` 调用一并移除 |

**累加顺序**：concat 是纯搬运、**没有任何归约**——每个输出字节只来自唯一一个输入元素，
`memcpy` 与原逐元素 `=` 赋值的字节完全相同 ⇒ 与单线程**逐位一致**。
维度校验与反向缓存（`cached_input_shape_` / `cached_split_sizes_`）仍在派发**前**完成
（单线程语义），块体只写输出缓冲、不碰算子成员。

**池任务上下文退化（死锁防护）**：块执行器在 `runtime::in_pool_task()` 内**退化为单线程内联
执行**并计 `intraop_op_stats.fallback_in_pool`，绝不「提交 + 同步等待」
（`src/AI/neural_network/core/intraop_parallel.cpp:116-126`）。数值不变。
> T4d 修复轮（2026-11-05）：池内 hint>1 的**生产调用**已在决策器 `decide_intraop` ②a 判
> `blocks=1` ⇒ 走算子原单线程路径，不再进执行器；本防线保留给直接调用方（见
> `../core/intraop_scheduler.md` §6.5）。

**线程局部提示**：块体以 `block_hint = 0` 显式置位（与 conv2d/pooling 同口径）。

**实测**：与 conv2d/pooling 共享受益（同一整帧口径）。**T4c 后（2026-11-03 窗口）@160 整帧
0.996/0.995/0.994（intraop 4/8/16），不再退步**；完整表格、采样日期与机器负载见
[conv2d_operator.md](conv2d_operator.md) §5.7。上一窗口（2026-11-02，T4b 静态阈值）
的 1.059/1.027/1.044 仅作历史对照，按 R12 禁止跨窗口相减比较。

> 口径（R12）：性能读数须带采样日期与机器负载；禁止跨窗口比较。

**T4c 验证结论**：@160 上 concat 的 `serial` 只有几十 µs（0.2 ns/元素），恒被判 `grain`
拒绝——这正是 T4b 静态阈值（16384 元素就切块）导致的「碎片块」退步根因；@640 上元素数
够大时仍会并行。整帧口径无法把 concat 单独归因，判据分布见
[../core/intraop_scheduler.md](../core/intraop_scheduler.md) §6 的 `[BENCH-INTRAOP-SCHED]`
行（`rej_grain` / `rej_not_worth` 分布）。

**观测面**：`core::get_intraop_op_stats(core::intraop_op_kind::concat)`。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 通道拼接与梯度切分

```cpp
#include "AI/neural_network/operators/concat_operator.h"

using AI::neural_network::core::Tensor;

int main() {
    // ① 沿通道维（dim=1，默认）拼接
    AI::neural_network::operators::ConcatOperator cat;

    Tensor a({1, 4, 2, 2});
    Tensor b({1, 6, 2, 2});
    std::fill(a.values().begin(), a.values().end(), 1.0f);
    std::fill(b.values().begin(), b.values().end(), 2.0f);

    // ② 前向：输出 [1, 10, 2, 2]
    auto fr = cat.forward_multi({a, b});
    if (!fr.success) return 1;

    // ③ 反向：切回 [1,4,2,2] 与 [1,6,2,2] 两份梯度
    Tensor g(fr.value().shape());
    std::fill(g.values().begin(), g.values().end(), 1.0f);
    auto br = cat.backward_multi(g);
    return br.success ? 0 : 1;
}
```

### 6.2 错误处理范式

```cpp
auto fr = cat.forward_multi(inputs);
if (!fr.success) {
    switch (fr.error) {
        case mylib::error_code::invalid_argument:
            // 列表为空、dim 越界或非拼接维形状不一致
            break;
        default:
            break;
    }
}
```

### 6.3 序列化恢复 dim

```cpp
auto sr = cat.serialize();
// sr.value == "{\"dim\":1}"

AI::neural_network::operators::ConcatOperator cat2(1);
cat2.deserialize("{\"dim\":3}");
// cat2.dim() == 3
```

## 7. 常见问题

**backward 返回的梯度形状为什么不对？**

多输入场景要用 `backward_multi`。`backward` 是兼容接口，直接返回完整梯度，只在单输入透传时有意义。

**输入超过 8 个还能拼接吗？**

CPU 路径可以。GPU shader 只有 8 个输入槽，超过 8 个自动 CPU 回退并经 `diagnostics::note_gpu_fallback` 记账。

**GPU 输入能和 CPU 输入混着传吗？**

可以，但会走 CPU 回退：GPU 输入先下载成 CPU Tensor 再拼接，输出是 CPU 结果。全 GPU 输入才走零传输 shader 路径。

**deserialize 解析失败会报错吗？**

不会。`deserialize` 找不到 `"dim"` 字段时保持原值并返回成功。它不是完整 JSON 解析，只抽取冒号后的整数。

**dim 可以是 0 或负数吗？**

构造函数不校验。`forward_multi` 在 dim 越界时报 `invalid_argument`，`forward` 兼容接口读 `input.dim(dim_)` 时的行为由 Tensor 实现决定。生产配置走通道维 dim=1。

## 8. 反向 GPU 多输出通道

### 8.1 接口契约

`GpuOperator` 基类新增虚接口 `backward_gpu_multi_tensor`（默认返回 `unavailable`，调用方回退 CPU `backward_multi`）：

```cpp
mylib::result<std::vector<gpu::GpuTensor>>
backward_gpu_multi_tensor(const gpu::GpuTensor& grad_output) override;
```

契约：

1. 返回 `vector.size()` 必须与前向输入数一致（`cached_split_sizes_.size()`）。
2. 各 `GpuTensor` 已持 GPU 缓冲、不下载（GPU 常驻反向链，梯度不出 GPU）。
3. 算法是 `forward_multi_device` 的精确逆：同一条 `[p][c][s]` 分解作用在传入梯度上（其布局 = 前向输出布局），由 `c` 定位所属输入后写 `out_i[(p*ds_i + (c-cum))*suffix + s] = grad[gid]`。写侧与前向同为双射（宿主保证 `total_dim == Σ dim_sizes` ⇒ 每线程恰写一个输出元素）。
4. 着色器四变体 `k_concat_backward_{glsl,hlsl,fp16_glsl,fp16_hlsl}` 位于 [../gpu/shaders/concat_shader.md](../gpu/shaders/concat_shader.md) 同名头文件；fp16 写侧照搬前向 fp16 的原子半字 pack 纪律（相邻 dst 与 dst+1 落同一 packed word 的 odd/even 两半，须原子）。
5. shader 缓存键 `concat_backward_*` 与前向 `concat_forward_*` 独立（`pick_shader` 基名不同），勿混。

### 8.2 守卫表

守卫失败一律返回 failure（前缀 `Concat backward`），已分配的部分输出随局部 vector 析构自然释放（无 pending、无双重累加——失败时未写出任何上游）：

| # | 条件 | 错误码 | 消息要点 |
|---|---|---|---|
| 1 | `!ctx.available()` | `unavailable` | GPU 上下文不可用 |
| 2 | `!grad.has_gpu_buffer() \|\| element_count()==0` | `invalid_argument` | grad_output 未持 GPU 缓冲或元素数为 0 |
| 3 | `cached_split_sizes_` 或 `cached_input_shape_` 为空 | `invalid_argument` | 未找到前向缓存（对齐 CPU `backward_multi`） |
| 4 | 输入数 0 或 >8 | `invalid_argument` | 超出 GPU 路径约束（对齐前向 ≤8） |
| 5 | `dim_` 越界 / `prefix*total_dim*suffix != grad.element_count()` | `invalid_argument` | dim 越界 / 元素数与前向缓存不自洽 |
| 6 | 任一份输出分配 / 着色器 / 描述符 / dispatch 失败 | `internal_error` | 具体失败点 |

各输出 dtype 统一随 `grad_output.dtype()`；形状 = `cached_input_shape_` 把 dim 维换成对应 `ds_i`。

### 8.3 push 映射

与前向**同布局**（12 个 int 槽）：

| 槽 | 前向 | 反向 |
|---|---|---|
| [0] | total_elems（输出元素数） | total_elems（= grad 元素数，同值） |
| [1] | num_inputs | num_inputs |
| [2] | total_dim（Σ dim_sizes，宿主算好） | 同 |
| [3] | suffix | suffix |
| [4..11] | dim_sizes[0..7] | 同 |

binding：前向 `[0..7]=输入, [8]=输出`；反向 `[0..7]=各输入梯度输出（未用槽绑 grad 缓冲本体，避免 validation error）, [8]=传入梯度`。dispatch 组数 = total_elems。

### 8.4 trainer 接线（DAGTrainer）

`dag_trainer.cpp` 反向循环内、CPU `backward_multi` 块（`attr_segment_timer attr_cc("bwd_cpu_compute")`）**之前**插入 GPU 多输出尝试：

1. 门：`use_gpu && op->supports_gpu()` 且 `dynamic_cast<gpu::GpuOperator*>` 成功；`use_gpu==false` 零行为变化。
2. 梯度解析复用单输入路径 ①②：① compute 侧已有 GPU 梯度 → `share_buffer` 零传输；② 否则从 CPU map 取值、关批窗口（`end_batch_for_cpu_b` + `upload_batch_scope`）上传后 `store_compute` 驻留。
3. 调用 `backward_gpu_multi_tensor`，记 `note_gpu_resident_backward((type()+"_multi"), ok)`。
4. 成功 → 逐份写回上游：三态同单输入路径（已有 GPU → `add_gpu` 累加；仅 CPU → 关批取回+上传+累加；两侧皆无 → 首次写入），**全部走 `store_gpu_authoritative`**（X1 成对不变量：`store_compute` + `erase_cpu`），置 `gpu_multi_done = true` 跳过 CPU 块。
5. 失败 → `note_gpu_fallback` 台账后落到下方 CPU `backward_multi`（GPU 侧未写出任何上游 ⇒ CPU 从头算，无双重累加）。`gbm.ok()` 后单份累加失败只丢该份贡献 + 告警、**不**回退 CPU（部分份数可能已写出，回退会双重累加）。
6. CPU 块整体包在 `if (!gpu_multi_done)` 内；其后的 N3 关批 + drain 段保持在包裹外（GPU 成功路径同样受益于批窗收口）。
