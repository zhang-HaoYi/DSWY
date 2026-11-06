# intraop_parallel

> 模块文件：include/AI/neural_network/core/intraop_parallel.h（声明）+ src/AI/neural_network/core/intraop_parallel.cpp（实现）
> 职责：T4b 推理路径「算子内多线程内核」的公共**块执行器**与观测面——把算子自己切好的互不重叠输出块派到既有全局线程池，负责死锁防护、线程局部提示重新置位与计数。
> 交叉链接：[../README.md](../README.md)、[gemm.md](gemm.md)（§4.6.1 intra-op 提示）、[../inference/parallel_inference_engine.md](../inference/parallel_inference_engine.md)、[../operators/conv2d_operator.md](../operators/conv2d_operator.md)、[../operators/pooling_operator.md](../operators/pooling_operator.md)、[../operators/concat_operator.md](../operators/concat_operator.md)

## 1. 模块定位

`core::gemm()` 的 intra-op 接线（T4a）只覆盖 GEMM；T4b 的三类热点算子需要在 GEMM 之外
并行（conv2d 的 im2col/bias、pooling 的窗口扫描、concat 的搬运）。本模块提供它们共用的
**块执行**能力，**不**决定切几块/每块多大（那是各算子自己的策略，避免判据漂移）。

## 2. API

| 接口 | 位置 | 语义 |
|---|---|---|
| `enum class intraop_op_kind {conv2d, pooling, concat, kinds}` | `include/.../intraop_parallel.h:44` | 计数分桶（新增算子在此追加，不改已有值） |
| `enum class intraop_fallback` | `:52` | 未并行原因：`hint_off / env_off / in_pool_task / pool_uninit / too_small / submit_failed` |
| `int choose_intraop_blocks(total_units, min_units_per_block, hint)` | `:80` | `clamp(total_units / min_units, 1, hint)`。**T4c 起三算子不再调用它**（切块数改由 [intraop_scheduler.md](./intraop_scheduler.md) 的 `decide_intraop` 给出，静态阈值已删），本函数保留为公共工具、当前无生产调用方 |
| `intraop_run_report run_intraop_blocks(blocks, block_hint, kind, fn, ctx)` | `:91` | 执行 `blocks` 个块；返回实际块数与原因 |
| `intraop_op_stats get_intraop_op_stats(kind)` / `reset_intraop_op_stats()` | `:105` / `:106` | 观测：`parallel_calls / fallback_calls / fallback_in_pool / peak_blocks` |
| `bool intraop_env_enabled()` | `:109` | env `MYLIB_INTRAOP=0` 是否关断了算子内多线程内核（首调缓存） |

块体签名是裸函数指针 + `void* ctx`（`using intraop_block_fn = void(*)(void*, int begin, int end)`），
不用 `std::function`：避免每次 forward 一次堆分配。

## 3. 执行语义（三条硬约束）

1. **池任务内绝不「提交 + 等待」**：`runtime::in_pool_task()` 为真时**退化为单线程内联执行**
   并计 `fallback_in_pool`（`intraop_parallel.cpp:116-126`）。这与 `gemm_mt` 的嵌套防过载判据
   同源同口径。**不允许**改成「投池不等待」——调用方在本函数返回后立刻要读全部块结果。
   > T4d 修复轮（2026-11-05）：生产路径的池内调用在**决策器** `decide_intraop` ②a 就被判
   > `blocks=1`、回算子原单线程路径，不再进本执行器（池内名义宽度曾绕过全部价值闸门，
   > @160 V1 臂 −25.8% 吞吐）。本条防线**保留**给直接调用方与 `test_intra_op_parallel` T4
   > 的执行器直调面，机制与读数见 `core/intraop_scheduler.md` §6.5。
2. **块间绝不重叠、绝不归约**：块体只写自己那一段输出；每个输出元素的算式与单线程路径
   逐字相同 ⇒ 逐位一致（强于方案要求的 ≤1e-5）。
3. **线程局部提示重新置位**：并行时块 `1..blocks-1` 投池、块 `0` 由调用线程执行（work-sharing，
   少一次往返）；**每个块入口**都用 `core::intraop_subtask_scope(block_hint)` 置位。
   算子统一传 `block_hint = 0`（块内不再派生并行）；不置位会「并行度静默丢失」或「双层并行」。

派发失败（`pool.submit` 抛异常）时：已入队块照常收割（防 workers 引用调用方栈上上下文悬垂），
未入队块由调用线程内联补做，原因计 `submit_failed`。

## 4. 与 num_subtasks / intra-op 提示的关系

```
DAGNode::num_subtasks（dag_builder 按算子类型声明；V1 恒 0）
  → ParallelInferenceEngine::run_node_ 用 intraop_subtask_scope 包住节点 forward
    → core::intraop_subtasks()（thread_local）
      → 算子 forward 判据：> 1 才进本模块
        → run_intraop_blocks(blocks, block_hint=0, ...)
```

`hint <= 1` 的调用**根本不进本模块**（算子直接走原单线程路径）⇒ 本模块的计数只反映
「声明了并行却没能并行」的情形，V1/训练链零额外原子操作（C1 零开销面）。

## 5. 观测与排障

| 现象 | 含义 |
|---|---|
| `parallel_calls > 0`、`peak_blocks >= 2` | 并行真的发生 |
| `fallback_in_pool` 增长 | 调用点在池任务里（如 V2 帧内 inter-op 投池的节点）⇒ 按设计退化单线程 |
| `fallback_calls` 增长而 `parallel_calls` 不涨 | 规模太小（`too_small`）或 env 关断 |
| env `MYLIB_INTRAOP=0` | 三类算子的算子内多线程内核全部关闭（`gemm_mt` 的行块并行不受影响，仍由 `MYLIB_GEMM_MT` 控制） |

## 6. 验证

`tests/ai/neural_network/test_intra_op_parallel.cpp`：三类算子 × hint 0/1/2/4/8/16 逐位对拍、
池任务内退化与不死锁（90 s 看门狗）、并发调用多实例、观测计数自证。
