# v3/bitmap

> 模块文件：include/AI/neural_network/v3/compile/exec_plan.h（`Bitmap` / `BitmapEntry` / `derive_bitmap` 声明）；实现 src/AI/neural_network/v3/compile/exec_plan.cpp（成本模型 + 派生 + 版本哈希）
> 职责：位图派生（C10）——节点块划分（blocks/width）+ space 声明 + version + hash，全部编译期完成、整数运算、运行期只消费。
> 交叉链接：[compile.md](./compile.md)、[exec_plan.md](./exec_plan.md)、[memory_plan.md](./memory_plan.md)、[registry.md](./registry.md)
> 命名空间：`AI::neural_network::v3`
> 构建目标：`mylib_ai_neural_network_v3`

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 类型定义](#2-类型定义)
- [3. 成本模型与块划分](#3-成本模型与块划分)
- [4. API 参考](#4-api-参考)
- [5. 重建与预算区分口径](#5-重建与预算区分口径)
- [6. 完整示例](#6-完整示例)
- [7. 测试与取证](#7-测试与取证)

## 1. 模块定位

方案 §4 对「位图」在本库的落地定义：**节点块划分（channel/spatial/gemm）+ bitmap_space 声明 + version + hash**。T2 的派生口径：

| 要素 | 来源 | 说明 |
|---|---|---|
| blocks / width | 整数成本模型 ÷ 粒度，clamp 到 [1, thread_budget] | 编译期定，运行期零启发式（C10） |
| space | 节点输出 value 的 `bitmap_space` | 由 IR 声明；注册表 `BlockBitmapRule` 经校验 pass 消费 |
| version | `fnv1a64_hex(规范化文本)`，**含 thread_budget** | 不同预算必产不同版本 |
| 成本 | op_key + typed params 查表/公式 | 全整数、与权重无关、跨进程确定 |

红线：位图只在编译期派生；执行侧（解释器 T2、执行器 T4）只读 `plan.bitmap`。

## 2. 类型定义

| 类型/字段 | 定义位置 | 含义 |
|---|---|---|
| `BitmapEntry` | include/AI/neural_network/v3/compile/exec_plan.h:129 | 单节点条目：node / space / blocks / width / cost |
| `Bitmap` | include/AI/neural_network/v3/compile/exec_plan.h:137 | thread_budget / entries[]（与 plan.nodes 同序）/ version |
| `thread_budget` | include/AI/neural_network/v3/compile/exec_plan.h:138 | 线程预算，clamp 到 [1,64] |
| `version` | include/AI/neural_network/v3/compile/exec_plan.h:140 | 16 位小写 hex，文本含预算（决策 22） |

`BitmapEntry::space` 取自该节点输出 value 的 `BitmapSpace`（none/channel/spatial/gemm，见 [ir.md](./ir.md)）。

## 3. 成本模型与块划分

实现 src/AI/neural_network/v3/compile/exec_plan.cpp:96 的 `node_cost`：

| op_key | 成本公式（整数） |
|---|---|
| conv2d / conv_bn_silu | `in_channels × out_channels × kernel_size²` |
| batch_norm | `num_features × 16` |
| dense | `in_features × out_features` |
| c2f | `in × out × (n+1) / 2 + 4096` |
| sppf | `in × out × 3 + 2048` |
| detect_head | `Σ in_channels_list × 512 + 4096` |
| silu / activation / pooling / upsample / concat | 固定小常数（64/32/16） |
| 其它 | 512 |

块划分（粒度 `kGrain = 4096`，src/AI/neural_network/v3/compile/exec_plan.cpp:94 内）：

```
blocks = clamp(ceil(cost / 4096), 1, thread_budget)
width  = blocks
```

设计约束：全程整数（无浮点 ⇒ 无舍入漂移，检查点决策 22）；成本只依赖 typed params 与 op_key（与权重无关 ⇒ 不进缓存键的成本侧仍可复算）。

**成本模型的登记状态（T12 如实标注）**：上表是 `node_cost` 里**按 op_key 硬编码的编译期分支表**，不是注册表成本声明——`OperatorDesc`/`BlockBitmapRule` 目前没有「成本公式」入口。后果：**新增算子不改这张表 ⇒ 一律落 512 的缺省成本**（blocks 约 1~thread_budget，与真实计算量无关，只影响块数/调度宽度，不影响数值与 hash 语义）。这是已知的设计债：真要按算子声明成本，需要给注册表加成本入口并重定 `bitmap_version` 口径（会改既有 hash 基线，需用户裁定），当前只登记不实施。

## 4. API 参考

| 函数 | 定义位置 | 说明 |
|---|---|---|
| `derive_bitmap(nodes, values, budget)` | src/AI/neural_network/v3/compile/exec_plan.cpp:147 | 由计划结构重派生位图（C10 删除重建的入口） |
| `bitmap_version_of(bm)` | src/AI/neural_network/v3/compile/exec_plan.cpp:178 | 规范化文本（含预算）→ FNV-1a64 hex |

编译期在 P5 调用一次（src/AI/neural_network/v3/compile/compile.cpp:895），随后 P6 直接把 entries 抄进 `plan.schedule`（include/AI/neural_network/v3/compile/exec_plan.h:144 的 `ScheduleEntry`）。

## 5. 重建与预算区分口径

- **删除重建**：`derive_bitmap(plan.nodes, plan.values, budget).version == plan.bitmap.version`——位图不落盘、随计划重算即得（C10）。
- **预算区分**：`version` 文本首行 `budget=<n>`，故 budget 不同 ⇒ `bitmap_version` 必不同 ⇒ `plan_hash`（含 `bitmap_version` 字段）与 `cache_key` 必可区分。
- **确定性**：同预算 + 同结构 ⇒ 同版本，跨进程成立（成本模型无硬件/时间依赖）。

## 6. 完整示例

```cpp
Bitmap bm = derive_bitmap(plan.nodes, plan.values, /*thread_budget=*/8);
for (const auto& e : bm.entries) {
    std::cout << e.node << " space=" << bitmap_space_name(e.space)
              << " blocks=" << e.blocks << " cost=" << e.cost << "\n";
}
std::cout << bm.version << "\n";   // 含预算；删除重建必须复现该串
```

## 7. 测试与取证

| 用例 | 位置 | 覆盖 |
|---|---|---|
| `bitmap_budget_and_rebuild` | tests/ai/neural_network/v3/test_compile_passes.cpp:773 | 预算 1 vs 8：blocks 1↔8、version/plan_hash/cache_key 区分、重建一致、schedule 逐条一致 |
| `budget_distinguishes_bitmap` | tests/ai/neural_network/v3/test_plan_repro.cpp:242 | 预算 3 vs 7 全区分 + 重派生同版本 |
| `office_v1_vs_v3_interpreter_memcmp` | tests/ai/neural_network/v3/test_interpreter_vs_v1.cpp:124 | office 计划位图版本进入 cache_key 实录 |

实测（t2_v3_logs/test_compile_passes.out）：`[bitmap] budget1=07c89ad7b55f2e5f budget8=c63eba056c0951ae blocks 1 vs 8`。
