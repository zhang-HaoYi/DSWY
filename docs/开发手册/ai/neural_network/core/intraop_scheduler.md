# core/intraop_scheduler

> T4c 新增：推理链「负载 / 规模 / **结果**感知的算子内并行宽度决策器」。
> 与 [intraop_parallel.md](./intraop_parallel.md)（块执行器 `run_intraop_blocks`）配套：
> 本模块只决定「切几块、值不值得切」，怎么并行跑块仍由块执行器负责。
> 本手册所有行号为 2026-11-03 实测值（源码为唯一事实来源）。

## 1. 模块定位

T4b 给 conv2d / pooling / concat 接上算子内多线程内核时，「切几块」用的是三处**静态阈值**
（conv2d 每块 ≥256 空间列、pooling 每块 ≥2048 输出元素、concat 每块 ≥16384 输出元素）。
静态阈值只看形状、不看负载、不看实测开销、更不看「并行到底赚没赚」，于是 @160 单帧延迟
净退步 2.7~5.9%（T4b 实测 1.059 / 1.027 / 1.044）。

本模块**取代**那三处阈值（三处常量已从源码删除），宽度与「要不要并行」由四类信息共同决定：

1. **规模**：归一化工作量 → 预计单线程耗时 → 每块最少工作量（grain）；
2. **负载**：在途帧数 + 帧内同批就绪节点数 + 在飞块数（滑窗，削减求稳 / 恢复求快）；
3. **实测开销**：每次并行调用的「派发 + 收割」墙钟（滑窗）；
4. **实测加速比**：单线程预计耗时 / 并行墙钟（滑窗，**结果学习**——这是修 @160 退步的关键）。

与旧实现 `AI::network::core::bitmap_manager` 的关系：**只借鉴构造、绝不复用**（不 include、
不引用、不链接 `AI::network` 任何符号；旧模块与其消费方一行未动）。借鉴的是「高负载按窗口
均值削减、空闲用瞬时值立刻恢复」这一行为学构造，输入与判据全部重写（见 §5.1）。

三条硬约束（与头文件一致）：

- **薄**：只做宽度决策，真正的块派发/收割仍走 `core::run_intraop_blocks` ⇒ 池内退化、
  `MYLIB_INTRAOP=0`、池未初始化、派发失败兜底等既有语义全部保留，**绝不引入新路径的「提交+等待」**；
- **不新增线程池**：算子内（intra-op）与算子间（inter-op）共用同一个 `runtime::get_pool()`，
  `runtime/thread_pool.*` 一个字节未改；
- **不碰 V1**：hint <= 1（V1 / 训练链 / `num_subtasks` 缺省 0）根本不进本模块，零额外开销（C1）。

## 2. 引入与依赖

```cpp
#include "AI/neural_network/core/intraop_scheduler.h"   // 公共头（不含 runtime 细节）
```

| 依赖 | 用途 |
|---|---|
| `core/intraop_parallel.h` | `intraop_op_kind` / `intraop_run_report` / `run_intraop_blocks` |
| `runtime/thread_pool.hpp`（仅 .cpp） | `get_pool().core_threads()`、`in_pool_task()` |
| `core/gemm.h`（仅算子侧） | `intraop_subtasks()` / `intraop_subtask_scope`（线程局部提示） |

实例（滑窗 + 统计）放 .cpp 的函数局部静态 ⇒ 进程级唯一一份，静态库多目标链接不分裂。

## 3. 类型

| 类型 | 位置 | 说明 |
|---|---|---|
| `intraop_work_desc` | `intraop_scheduler.h:91` | 决策输入：`kind` + `work_units`（归一化工作量）+ `total_units`（可切分单元数）+ `hint` |
| `intraop_reject` | `:102` | 拒绝原因枚举（见 §5.4），`kinds = 9` 为计数哨兵 |
| `intraop_decision` | `:122` | 决策结果：`blocks` / `reject` / 规模 / 负载 / 预计收益（`serial_ns`、`save_ns`、`overhead_ns`…） |
| `intraop_serial_timer` | `:217` | RAII：拒绝分支的单线程计时器（唯一真实单线程成本来源；hint<=1 构造即空操作） |
| `intraop_frame_context_scope` | `:180` | RAII：注入线程局部帧上下文（在途帧数 + 本轮就绪节点数） |
| `intraop_sched_stats` | `:233` | 观测面快照 |
| `intraop_sched_tuning` | `:275` | 常量面（手册与测试共用同一份数值） |

## 4. API

| 签名 | 位置 | 语义 |
|---|---|---|
| `intraop_decision decide_intraop(const intraop_work_desc&)` | `intraop_scheduler.h:149` | **只读**决策：不写统计、不加样本，可反复调用且结果稳定 |
| `void note_intraop_decision(const intraop_decision&)` | `:153` | 拒绝路径记账（决策数 / 拒绝原因分布 / 负载样本）。**hint<=1 直接返回，不加锁不计数** |
| `intraop_run_report run_intraop_decided(d, block_hint, fn, ctx)` | `:167` | 记账 + 经 `run_intraop_blocks` 派发 + 逐块计时 + 成功时学加速比；`d.blocks < 2` 时只记账不执行 |
| `void set_frame_context(int inflight, int ready)` / `frame_context_inflight/ready` | `:175` | 直接读写线程局部帧上下文（测试用） |
| `class intraop_frame_context_scope(inflight, ready)` | `:180` | RAII 注入，支持嵌套；退出恢复上一层 |
| `void feed_work_sample(kind, work, elapsed_ns)` | `:198` | 喂**单线程**单位成本样本（`intraop_serial_timer` 析构时也走它） |
| `void feed_overhead_sample(elapsed_ns)` | `:201` | 喂一次并行调用的派发+收割开销 |
| `void feed_load_sample(int)` | `:204` | 喂负载瞬时值（测试钩子；生产路径由 `note` 自动喂） |
| `void feed_speedup_sample(kind, double)` | `:209` | 喂实测加速比（测试钩子；生产路径由 `run_intraop_decided` 自动学习） |
| `class intraop_serial_timer(d)` | `:217` | 拒绝分支计时：析构时把 `work/elapsed` 喂进该算子成本滑窗 |
| `intraop_sched_stats get_intraop_sched_stats()` | `:267` | 观测面快照（任意线程可读，加锁取） |
| `void reset_intraop_sched_stats()` | `:270` | 清空统计**与全部滑窗**（测试确定性复现用；运行期不调） |
| `const intraop_sched_tuning& intraop_sched_tuning()` | `:284` | 常量面访问器 |

> ⚠️ 名字共存：结构体 `intraop_sched_tuning` 与同名访问器函数 `intraop_sched_tuning()`
> 共存。头文件里函数声明之后，普通查找里函数名遮蔽同名类型名，.cpp 定义处必须写
> `const struct intraop_sched_tuning& ...`（elaborated-type-specifier）取回类型
> （`intraop_scheduler.cpp:388`）。调用方用 `auto` 接返回值即可，不受影响。

## 5. 行为详解

### 5.1 决策模型（公式逐条）

输入 `desc = {kind, work_units, total_units, hint}`。三类算子的归一化口径：

| 算子 | `work_units` | `total_units`（可切分单元） | 落点 |
|---|---|---|---|
| conv2d | MAC 数 = `N·M·Hout·Wout·K`（K = Cin·k·k） | 行单元 `N·Hout` | `conv2d_operator.cpp:354-356`（work_units）/ `:358`（decide） |
| pooling | 输出元素数 × `k·k`（每输出要扫的窗口元素） | 输出行 `N·C·out_h` | `pooling_operator.cpp:826`（Max）/ `:1462-1464`（Avg work_units）/ `:1466`（Avg decide） |
| concat | 输出元素数（纯搬运） | 输出行 `prefix·total_dim` | `concat_operator.cpp:250-251`（work_units）/ `:253`（decide） |

> 落点列的 work_units 指归一化口径语句本身，decide 指同一函数里的 `decide_intraop`
> 调用行（pooling Max 的 decide 调用在 `pooling_operator.cpp:829`）。

决策顺序（`decide_intraop`，`intraop_scheduler.cpp:483` 起）：

```
① hint <= 1                     → reject=hint_off，直接返回（不读窗、不加锁；零开销面）
   work<=0 或 total_units<2     → reject=grain
② 退化上下文
   ②a 池任务内（in_pool_task 且 env 开）
                                 → reject=in_pool_task、blocks=1、width_budget=1
                                   **并行执行不可用是决策的第一道闸**：调用方走拒绝分支
                                   回原单线程路径（intraop_scheduler.cpp:503-520）。
                                   T4d 修复轮（2026-11-05）起生效——修前这里也给名义
                                   宽度，让块执行器在池内单线程内联切块（只有切块开销、
                                   没有并行收益，且绕过 ③~⑥ 价值闸门，bench @160 V1 臂
                                   实测 −25.8% 吞吐 / +35% p50）
   ②b env 关闭 / 池未初始化      → 给名义宽度 min(hint, total_units)，交给块执行器如实
                                   分类（env_off / pool_uninit；:521-531，判据
                                   `nominal_width_context` :263-267。env 先于池内，与
                                   块执行器「env → 池内 → 池未初始化」的判据顺序一致）
③ 负载：load_effective = (瞬时 >= 窗口均值) ? ceil(均值) : 瞬时     ← 削减求稳 / 恢复求快
   width_budget = clamp(池线程数 − load_effective, 1, hint)
④ 规模：serial_ns = work_units × unit_cost_ns[kind]               ← 单线程成本滑窗均值（或冷启动常量）
   grain_blocks  = clamp(floor(serial_ns / min_block_work_ns), 1, total_units)
   blocks        = min(grain_blocks, width_budget, hint, total_units)
   blocks < 2    → reject = (width_budget < 2) ? load_saturated : grain
⑤ 单线程探针：该算子还没有单线程成本样本 且 没有加速比样本
                                 → reject=probe、blocks=1（先跑一次单线程把成本测出来）
   加速比闸门：speedup_mean < min_speedup
                                 → reject=not_worthwhile、blocks=1
   ⑤-机制1 冷启动保护（gate_ready）：加速比窗非空 且 speedup_attempts >= 3 才开闸
                                 （intraop_scheduler.cpp:604；前 3 次并行尝试不参与闸门，
                                   这 3 次只积累样本、不许它们把均值当结论）
   ⑤-机制2 跳过第 1 次冷池唤醒样本：speedup_attempts 计到 1 时不入库
                                 （intraop_scheduler.cpp:699-709，跳过条件在 :702；
                                   进程首次派块要唤醒沉睡的池线程，ms 级样本会把
                                   kMinSpeedup 闸门一击焊死——2026-11-03 合成档 1 个冷
                                   样本 0.577 → 1.079）
   ⑤-机制3 关闭态每 256 次决策再探索：closed_probe 计满 256 放行一次并行尝试后清零
                                 （intraop_scheduler.cpp:606-614；防判死后永久锁死，
                                   结论见 §6.4）
⑥ 收益闸门：save = serial_ns × (1 − 1/blocks) > safety_factor × overhead_ns
                                 → 否则 reject=not_worthwhile、blocks=1
⑦ 否则 blocks 生效、reject=none
```

**加速比学习**（`run_intraop_decided` 成功路径，`intraop_scheduler.cpp` 采样段）：

```
speedup = (work_units × 单线程成本滑窗均值) / 实测并行墙钟(total_ns)   → 推入 speedup[kind] 窗
```

关键点：

- **单线程成本只从拒绝分支采样**（`intraop_serial_timer`）。并行路径测出的
  `max_block / (work/blocks)` 被 4 线程并发争用污染（实测 @160 上它比真实单线程成本高
  ~4.6×），若拿它估单线程，收益估计永远「赚」⇒ 正反馈 ⇒ @160 净退步 14.5%。
  这就是「规模 + 开销」两闸门之外必须再加「结果闸门」的原因。
- **探针只发生 1 次/算子/进程**，且落在预热帧里（基准的 `warmup`/`round_warmup` 丢弃帧
  正好把它吃掉，正式计时帧读到的都是稳态决策）。
- 拒绝分支同时用 `intraop_subtask_scope(0)` 把线程局部提示清零 ⇒ **拒绝时整节点真单线程**
  （连 `gemm_mt` 也关）。实测 @160「全拒绝但保留 gemm_mt」是 1.070，关掉后才回到 ≈1.000
  （`conv2d_operator.cpp` 拒绝分支注释）。块路径（`block_hint=0`）与 `gemm_mt` 的
  「二选一」不变量因此仍然成立。

### 5.2 滑窗（四个，长度均为 8）

| 窗口 | 内容 | 谁喂 | 位置 |
|---|---|---|---|
| `unit_cost[kind]` | **单线程** ns/单位工作量（按算子种类分开） | `intraop_serial_timer` 析构、`feed_work_sample` | `sched_state` |
| `overhead` | 每次并行调用的派发+收割 ns（`total − max_block`） | `run_intraop_decided` 成功路径、`feed_overhead_sample` | 同上 |
| `load` | 负载瞬时值 | `note_intraop_decision`（每次决策）、`feed_load_sample` | 同上 |
| `speedup[kind]` | 实测加速比（单线程预计/并行墙钟） | `run_intraop_decided` 成功路径、`feed_speedup_sample` | 同上 |

窗口长度 `kWindowSize = 8`（`intraop_scheduler.cpp:43`）：单帧内同类算子出现 1~3 次，
8 次既能压住单次抖动（一次被抢占的样本），又能在 2~3 帧内跟上形状变化；比旧 `bitmap_manager`
的固定 5 次略长，因为样本是「耗时」而非「计数」，方差更大。均值 = 有效样本算术平均，
定长数组、无动态分配。

### 5.3 常量取值与理由（`intraop_scheduler.cpp`，手册与测试同源）

| 常量 | 值 | 理由 |
|---|---|---|
| `kWindowSize` | 8 | 见 §5.2 |
| `kSafetyFactor` | 1.8 | 开销滑窗本身有 ±20% 抖动、块间有余数/缓存冷热不平衡，实测单块收益低于理想 1/P；1.8 让「小幅正收益」也让位给「稳定不退步」 |
| `kMinBlockWorkNs` | 150 µs | 每块最少工作量（grain 依据）≈ 空闲池实测开销（8~20 µs）的 5~10 倍、负载下（30 µs+）的 ~5 倍 |
| `kDefaultUnitCostNs` | conv 0.50 / pool 0.50 / concat 0.20 ns | 冷启动兜底（im2col+gemm、窗口扫描、memcpy 的实测量级）；**有单线程样本后即失效** |
| `kDefaultOverheadNs` | 20 µs | 冷启动每次并行开销；有实测样本后以均值为准（实测 10~103 µs） |
| `kMinSpeedup` | **1.25** | 结果闸门门槛，2026-11-03 同进程成对档标定（§6）：@160/@320 实测加速比 0.8~1.0 必须关；@640 约 1.2 要保住（取 1.3 会把它关成 0.995、取 1.1 又让 @160 漏进 1.002）；合成图 3~8× 拦不住 |
| `kMaxUnitCostNs` / `kMaxOverheadNs` | 1e6 / 1e7 | 样本合法区间，防抢占/调度停顿污染滑窗 |

### 5.4 拒绝原因表（`intraop_reject`，索引即 `reject_reason[]` 下标）

| 值 | 名字 | 含义 | 触发处 |
|---|---|---|---|
| 0 | `none` | 真的并行了（blocks > 1） | — |
| 1 | `hint_off` | hint <= 1（V1 / 训练链 / 未声明 num_subtasks） | `decide` ①（防御；算子侧已跳过） |
| 2 | `env_off` | `MYLIB_INTRAOP=0` 故障回退 | 名义宽度 → 块执行器回记 |
| 3 | `pool_uninit` | 线程池未初始化 | 同上 |
| 4 | `in_pool_task` | 池任务上下文：并行会过载/死锁 ⇒ **宽度判 1** | `decide` ②a（`intraop_scheduler.cpp:514-520`；T4d 修复轮起决策层直接判 blocks=1、回原单线程路径，**不再**给名义宽度交块执行器回记；90s 看门狗用例钉死） |
| 5 | `grain` | 切不出 ≥2 块（每块不足 `min_block_work_ns`） | `decide` ④ |
| 6 | `load_saturated` | 负载把预算压到 1 条线程 | `decide` ④ |
| 7 | `not_worthwhile` | 收益闸门不通过，**或**实测加速比 < `kMinSpeedup` | `decide` ⑤/⑥ |
| 8 | `probe` | 单线程探针：先测一次单线程成本（1 次/算子/进程） | `decide` ⑤ |

`rejected_calls` 统计「判不并行」，`rejected_degraded` 统计「判并行但块执行器退化」
（两者互斥）；`reject_reason[]` 在前者由 `note_intraop_decision` 累加、在后者由
`run_intraop_decided` 回记累加。T4d 修复轮（2026-11-05）后**池内不再产生
`rejected_degraded`**——`in_pool_task` 在决策层就判 blocks=1（走前者），`rejected_degraded`
只剩 env 关闭 / 池未初始化两条名义宽度路径（②b）与「派发中途失败」会产生。

### 5.5 帧上下文注入（负载是**自动**的）

生产路径不需要任何人手工喂负载：

- `ParallelInferenceEngine` 在驱动循环里、跑本轮就绪节点**之前**构造
  `core::intraop_frame_context_scope(inflight, ready)`
  （`parallel_inference_engine.cpp` 驱动循环段；投池的节点任务在 lambda 内各注入一份，
  因为线程局部上下文池 worker 看不到驱动线程的值）：
  - `inflight` = `active_frames_`（引擎当前并发执行中的帧数，`std::atomic` 读取——
    驱动循环已持 `frame->m`，不能在锁内再套 `frame_m_`，故把该计数改为原子）；
  - `ready` = 本轮调度的就绪节点数 = `1 + submit.size()`；
- 决策器内部再加 `g_inflight_blocks`（本模块派发中、尚未收割的块数，原子自记账——
  线程池的 busy/idle 计数是 private）；
- `note_intraop_decision` 每次决策把瞬时负载推进 `load` 滑窗。

`load_effective = (瞬时 ≥ 均值) ? ceil(均值) : 瞬时`：高位用均值（不被单次尖峰带偏），
回落时直接用瞬时值（宽度立刻还回去）。**负载只压缩预算、不改任何算式**；RAII 作用域结束
即恢复，不跨池等待、不碰 `op_guards_[i] → router_m` 锁序。

### 5.6 观测面

`get_intraop_sched_stats()` 返回：`decisions / parallel_calls / rejected_calls /
rejected_degraded`、`reject_reason[9]`、`peak_blocks / peak_width_budget`、
四个滑窗的均值与样本数（`unit_cost_ns[3]`、`overhead_ns`、`load_mean/load_instant`、
`speedup_mean[3]`）、最近一次决策（`last_reject/last_work_units/last_blocks/
last_serial_ns/last_save_ns/last_overhead_ns`）。

与 T4b 的 `get_intraop_op_stats(kind)`（块执行器：`parallel_calls/fallback_calls/
fallback_in_pool/peak_blocks`）**并存**，互不冲突。基准在 intraop 成对档末尾打印
`[BENCH-INTRAOP-SCHED] …`（`bench_inference_v1v2.cpp` run_intraop_tier 尾部）。

### 5.7 `MYLIB_INTRAOP_TUNE` 标定实验

```
MYLIB_INTRAOP_TUNE="safety=1.8;minblock_us=150;overhead_us=20;minspeedup=1.25"
```

- 进程**首次**取 `intraop_sched_tuning()` 时读一次并缓存；不设即用 §5.3 常量；
- 只影响决策器内部阈值，不改任何算子语义 / 切分方式 / 块执行器行为；
- 用法：同一条基准命令、只改这一个环境变量，成对读数即可归因到该旋钮。
  本轮标定即用它做了 `minblock_us=8000`（全拒绝对照）、`minspeedup=1.1 / 1.2 / 1.3`
  三组，最后把 1.25 写回 `kMinSpeedup`。

### 5.8 CPU 并行调度的工作方式（16 / 32 线程与异构核的行为）

**分层**：一个进程一个 `runtime::thread_pool`（无参 `init()` = 自动：`core_threads =
hardware_concurrency()`、`allow_expand=true`、`max = 2×core`；本机 bench 打印
`hw_threads=32 pool_core_threads=32`，等价 32 主 + 32 可扩）。算子间（V2 帧内 inter-op
节点任务）与算子内（本模块的块任务）**共用这一个池**，不新增第二个池；`intra_op` 块
派发与 `inter_op` 节点派发之间没有优先级，先进队列先跑。

**一次并行调用的走法**（块执行器，`intraop_parallel.cpp`）：调用线程跑块 0（work-sharing，
少一次往返），块 1..n−1 投池，调用线程阻塞收割；块体入口统一 `intraop_subtask_scope
(block_hint)`（conv2d/pooling/concat 一律 0 ⇒ 块内不再派生并行）。池任务上下文内**绝不
提交+等待**——这是**块执行器层防线**（`intraop_parallel.cpp` in_pool 分支，服务直接
调用 `run_intraop_blocks` 的调用方与测试），内联退化计入 `fallback_in_pool`，90s 看门狗
用例钉死；**决策器层**（T4d 修复轮 2026-11-05 起）在 `decide_intraop` ②a 就把池内判成
blocks=1，生产路径因此根本不再进这条执行器分支（见 §6.5）。

**宽度怎么定**：`width_budget = clamp(core_threads − load_effective, 1, hint)`，
`blocks = min(grain, total_units, width_budget, hint)`。所以：

| 场景 | 行为 |
|---|---|
| **32 线程（本机）** | 预算上限 32−load；实际宽度由 `hint` 封顶（V2 引擎 auto hint = `hw / max_concurrent_frames`，基准 `--intraop N` 显式指定）。任务管理器在 `--intraop 4` 档看到 4 个逻辑核在干活，是 **hint 封顶的预期行为**，不是池只有 4 个线程（`[BENCH-ENV] pool_core_threads=32` 可自证）。 |
| **16 线程** | 同一公式：预算上限 16−load，hint=8 时最多 8 块。探针与加速比学习测的都是**本机实测值**，门槛 `kMinSpeedup` 是无量纲比值 ⇒ 换机器不需要重标定；只是 16 线程下单块更粗、`grain` 更容易先卡住（`serial/150µs` 与线程数无关，故不敏感）。 |
| **异构核（如 8 大 + 4 小）** | 线程池与本模块都**按 `hardware_concurrency()` 均等对待，不区分 P/E 核、不做亲和性绑定**（非目标）。后果如实推导：块可能被调度到小核 ⇒ 并行墙钟变长 ⇒ 加速比滑窗学到的值变低 ⇒ 更容易判 `not_worthwhile`、收敛到「少并行」——这是**安全方向**（宁可不并行也不冒进）；反之若线程都在大核，学习值高、并行保留。单线程成本探针若落在小核上会把 `serial` 估大，同样只会让 grain/收益判据更保守。已知限制：没有 per-core-type 建模，异构机上的绝对收益未标定。 |

**为什么 @160 上 32 核也「快不起来」**：小图层的实测加速比只有 0.8~1.0（4 线程切块后
每块的缓存/带宽争用 + 派发临界路径盖过节省），所以决策器在学到这一点后把绝大部分调用
判成单线程——**「榨干线程池」在本模块里的含义是「该用时用满、不该用时一个核都不占」**，
而不是无条件把宽度顶到 32。

## 6. 测试与验证结论（本轮实测）

### 6.1 单元测试

`tests/ai/neural_network/test_intraop_scheduler.cpp`（ctest 目标 `test_intraop_scheduler`，
**9/9 PASSED**），覆盖：

| 用例 | 断言要点 |
|---|---|
| `decide_fields_and_stats_are_observable` | feed 后 `serial_ns/grain/budget/blocks/save/reject` 逐项可复现；`note` 后 `decisions/last_*/peak_*` 计数正确；`decide` 只读不记账 |
| `small_work_is_rejected_as_grain_or_not_worthwhile` | @160 量级小 work ⇒ `grain`；开销 1 ms ⇒ `not_worthwhile`（save ≤ safety×overhead）；负载压满 ⇒ `load_saturated`；三档 `reject_reason` 计数各自 +1 |
| `default_tuning_decision_distribution_on_t4b_shapes` | T4b 那批形状在常量等值样本下的 serial/grain/budget/save/reject 分布打印（手册数字来源） |
| `high_load_compresses_width_budget` | `feed_load_sample(9)` 路径与 `set_frame_context(inflight>1)` 路径都把 budget 从 `threads` 压到 `threads−9`，`peak_width_budget` 留证 |
| `idle_load_recovers_immediately_from_instant` | 窗口均值仍 2 但瞬时回落 0 ⇒ `load_effective=0`、budget 立刻恢复；尖峰时按 `ceil(mean)` 削减 |
| `hint_le_1_is_not_counted` | hint 0/1 与默认 `sched` 的 `decisions` 恒 0；hint=8 后 ≥1（V1 零开销面，C1） |
| `in_pool_task_degenerates_and_never_deadlocks` | 池任务内 hint=8：结果与单线程一致（≤1e-5）、决策层 `rejected_calls>0` + `reject_reason[in_pool_task]>0` + **`rejected_degraded==0`**、块执行器 **`fallback_in_pool==0`** / `parallel_calls==0`（根本没要求切块）；90s 看门狗。断言为 T4d 修复轮（②a 语义）改写：修前是「名义宽度 → 执行器回记」的 `rejected_degraded>0` + `fallback_in_pool>0`，执行器层防线改由 T4b T4 用例直调 `run_intraop_blocks` 钉死 |
| `three_ops_bit_exact_through_decision_path` | conv2d / pooling(max+avg) / concat 各若干形状，喂样本强制并行后与 hint=1 **memcmp 逐位一致**（22 次对拍、非逐位档数 0），且 `parallel_calls>0`、`peak_blocks≥2` |
| `concurrent_decide_and_feed_are_conserved` | 4 线程 × 200 轮 decide/note/feed：`decisions == rejected == grain == unit_samples == overhead_samples == 800`、`load_samples == 1600`（计数守恒） |

定向 ctest（8 目标）**100% passed** 两次留档：T4c 轮 2026-11-03（`[PASSED]` 17 / 14 / 8 /
7 / 5 / 9）；**T4d 修复轮 2026-11-05**（`[PASSED]` test_inference 17、test_async_inference
15、test_async_parallel 8、test_parallel_inference 9、test_intra_op_parallel 5、
test_intraop_scheduler 9，两个 bench smoke 通过）。

> 既有环境噪声：`test_inference` 偶发退出期 `0xC0000005`（线程池×日志析构竞态，改动前
> 二进制同样复现），判红绿以 `[PASSED]` 计数为准。

### 6.2 需要适配的既有用例（行为变更的如实登记）

| 用例 | 变更 | 理由 |
|---|---|---|
| `test_intra_op_parallel` T1/T2/T3 | 每个形状进 hint 循环前 `reset_intraop_sched_stats()` + `feed_work_sample(kind,1000,100000)` | 切块数已由决策器给出（静态阈值删除）。默认常量下这些形状会被判「不值得」，喂样本是把它们**稳定推进决策并行路径**的测试钩子；hint 0/1 仍走原单线程路径参与对拍，逐位一致断言一字未动 |
| `test_parallel_inference` t3 | 观测面由 `intraop_gemm_stats` 改为 `intraop_op_stats`，并喂 cost+speedup 样本 | T4c 后「拒绝 ⇒ 整节点真单线程（连 `gemm_mt` 也关）」「并行 ⇒ `block_hint=0`」，`gemm_mt` 在引擎图里不再出现（二选一的直接后果）；t3 要证明的仍是「intra-op 接线生效」，块执行器统计是同一事实的正确观测面 |
| `test_intraop_scheduler` T6 | 断言由「执行器回记：`fallback_in_pool>0`、`rejected_degraded>0`」改为「决策层拦下：`rejected_calls>0`、`reject_reason[in_pool_task]>0`、`rejected_degraded==0`、`fallback_in_pool==0`、`parallel_calls==0`」 | **语义修正的跟随意图**（T4d 修复轮 ②a）：池内宽度现在由决策器直接判 1 ⇒ 不再产生「判并行再退化」；新增的两条 `==0` 是比修前**更强**的不切块证据，不是放宽 |
| `test_intra_op_parallel` T4 | 拆成两面：① 生产路径面（池内 hint=8 调三算子）断言 `fallback_in_pool==0`、`parallel_calls==0`；② **新增**块执行器直调面（池内 `run_intraop_blocks(8)` × 三 kind）断言 `reason==in_pool_task`、`blocks==1`、块体全覆盖、三 kind `fallback_in_pool>0` | 保住 T4b「执行器池内必须退化单线程、绝不提交+等待」的原始意图与覆盖——决策层收口后生产路径不再进执行器分支，该防线只能由直调面钉死；属意图保留而非放宽 |

### 6.3 成对基准（R12：同进程逐轮交替、带采样日期与机器负载，**禁止跨窗口比较**）

资产主档 R8 = `tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx`（T3 识别器直读，
本轮回在位）；命令形如
`bench_inference_v1v2 --graphs official --tiers intraop --input-hw <H> --latency-frames <F> --rounds <R> --intraop <N>`。

**T4c 最终读数（`kMinSpeedup=1.25` + 冷启动保护；2026-11-03 22:23–22:29，机器负载 6.8~8.3%）**：

| 档 | T4c ratio（p50 wide/base） | T4b 对照（2026-11-02 窗口） | 判定 |
|---|---|---|---|
| @160 intraop=4（60×3） | **0.996** | 1.059 | ✅ 头号验收：≤1.0（原净退步 5.9%） |
| @160 intraop=8（60×3） | **0.995** | 1.027 | ✅ ≤1.0 |
| @160 intraop=16（60×3） | **0.994** | 1.044 | ✅ ≤1.0 |
| @320 intraop=8（20×2） | **1.000** | 0.989 | ⚠ 与 1.0 打平（收益让渡 ~1pp，无退步） |
| @320 intraop=16（20×2） | **0.998** | 0.990 | ⚠ 同上 |
| @640 intraop=8（6×1 验证档） | **0.987** | 0.950 | ✅ 仍净省 1.3%（收益让渡 1.7pp） |
| 合成档 intraop=4（4×1） | **0.396** | 0.565 | ✅ 优于对照（省 60.4%） |

同窗口决策分布（`[BENCH-INTRAOP-SCHED]`）：@160 `decisions=13926 / parallel_calls=182 / 326 /
127 / rej_grain≈9800 / rej_not_worth≈3900`；@640 `decisions=1650 / parallel_calls=550 /
rej_not_worth=1020`；合成 `decisions=368 / parallel_calls=321 / rej_not_worth=0`——
即「小图不并行、大图并行、合成图全并行」，与设计意图一致。

> R12：上表与 §6.4 的 T4b 对照（2026-11-02）分属不同窗口，只与各自窗口内的 1.0 比，
> 禁止跨窗口相减。机器负载均随读数一并记录（本轮 6.8~8.3%，T4b 窗口 8~11%）。

### 6.4 标定过程留档（`MYLIB_INTRAOP_TUNE` 实验，同窗口）

| 实验 | @160 i4 | @640 i8 | 合成 i4 | 结论 |
|---|---|---|---|---|
| 决策器 v1（只算规模+开销，单位成本取自并行路径） | **1.145** | 0.957 | 0.448 | 单位成本被并发争用污染 ⇒ 永远判「赚」⇒ @160 退步 14.5%，弃用 |
| `minblock_us=8000`（全拒绝对照） | 1.070 | — | 1.043 | 证明「全拒绝但保留 gemm_mt」仍亏 7% ⇒ 拒绝分支必须连 gemm_mt 一起关 |
| + 单线程探针 + 加速比闸门，`minspeedup=1.3` | **0.995** | 0.995 | 0.577 | @160 达标，但 @640 收益被关掉 |
| `minspeedup=1.1` | 1.002 | 0.961 | — | @640 保住，@160 漏进 1.002 |
| `minspeedup=1.2` | 1.002 | 0.960 | 0.559 | 同上 |
| **`kMinSpeedup=1.25`（定值）+ 冷启动保护** | 见 §6.3 | 见 §6.3 | 见 §6.3 | 三档折中，写回常量；冷启动保护修掉「1 个冷样本焊死闸门」 |

### 6.5 T4d 修复轮：池内第一道闸（2026-11-05）

**机制修正**：bench 的 V1 臂帧走**池任务**（`async_parallel_engine.cpp:204-207`；V1 `supports_concurrent_predict()==false` ⇒ `dedicated_driver_==false`）⇒ 修前 `decide_intraop` ② 的名义宽度分支（旧 `intraop_scheduler.cpp:498-507`，判据 `nominal_width_context`）在池内直接给 `min(hint, unit_cap)` 块，绕过 ③ 负载 / ④ grain / ⑤ 探针与加速比 / ⑥ 收益全部价值闸门 ⇒ 块执行器在池内**单线程内联切块**（`intraop_parallel.cpp:116-126`，不提交、不等待，但把块体切成 N 段顺序跑完，只有切块开销没有并行收益）⇒ bench official@160 V1 臂 **6.94→5.15 fps（−25.8%）、p50 145.77→196.6 ms（+35%）**（2026-11-05 真二进制实测，两跑自重复 ≤0.12%）。修复 = ②a（`intraop_scheduler.cpp:503-520`）：池内（且 env 开）直接 `blocks=1、width_budget=1、reject=in_pool_task`，调用方走拒绝分支回**原单线程路径**；`nominal_width_context`（`:263-266`）只剩 env 关闭 / 池未初始化两条（②b，行为保持原样）。

**考古结论**：`nominal_width_context` 由 T4c（提交 `eb0b85f8`，2026-11-04）随决策器一起引入，原注释自述「退化上下文……不做收益判定，直接给名义宽度，由块执行器 `run_intraop_blocks` 如实分类（fallback_in_pool / env_off / pool_uninit）」——**纯粹为观测归因服务**；不存在「帧线程预决策后把宽度移交池内执行」的正当用途（`decide_intraop` 与 `run_intraop_decided` 由算子在**同一线程**成对调用，无跨线程移交面）。头文件 `intraop_reject::in_pool_task` 的契约自 T4c 起就写着「并行会过载/死锁 ⇒ **宽度判 1**」（`intraop_scheduler.h` 枚举注释），名义宽度实现与自家文档相悖 ⇒ 本次修复是**契约回归**，不是语义变更。

**测试跟随意图的两处改写**（详见 §6.2 表末两行）：`test_intraop_scheduler` T6 断言改为决策层拦下（新增 `rejected_degraded==0`、`fallback_in_pool==0` 两条**更强**的不切块证据）；`test_intra_op_parallel` T4 拆两面，**新增**块执行器直调面（池内 `run_intraop_blocks(8)`）保住 T4b「执行器池内必须退化单线程」的原始覆盖。

**边界（明确不改）**：池内绝不「提交+等待」的死锁防线留在块执行器（服务直接调用方与 T4 直调面）；env 关闭 / 池未初始化名义宽度保持原样（不在量测面内、无实测退步证据）；锁序、conv2d `block_hint=0` 与 gemm_mt 二选一、V2 帧线程真决策路径不变。**V2 池内节点**（帧内 inter-op 投池的节点，hint=声明值）修后同样在池内判 `blocks=1` ⇒ 走算子原单线程路径（修前是名义宽度内联块体）；两者都是单线程，修后与 V1 语义锚点同路径，`test_parallel_inference` t3/t6/t7 与 ctest 8 目标全绿。

**验证与读数**：ctest 8 目标精确锚定 100%（2026-11-05 两次留档，`[PASSED]` 9/15/9/5/8/17）；A/B 硬门读数（带日期负载）见 `docs/开发手册/ai/neural_network/inference/inference_engine.md` §5.7「机制修正与 A/B 硬门」小节。

## 7. 常见问题

| 问题 | 答案 |
|---|---|
| 为什么 `unit_pool_ns` 在某些档是 0？ | 该算子在本进程里**从没走过拒绝分支**（没有单线程样本）。0 只表示「没有样本」，不参与决策（决策走冷启动常量） |
| `decisions` 为什么比节点数多？ | c2f/sppf/detect_head 等组合算子内部会多次调用 conv/pooling/concat，每次调用都是一次决策 |
| `hint<=1` 时决策器真的零开销吗？ | 是：算子在 `hint > 1` 判据处根本不构造 `decide_intraop`；`note_intraop_decision` 对 `hint<=1` 直接 return（不加锁）；`intraop_serial_timer` 对 `hint<=1` 连时钟都不读 |
| 换一台机器要重新标定吗？ | 不必：`kMinSpeedup` 是无量纲比值，探针/学习值都来自本机实测；只有想复现别人的绝对读数时才需要同机同窗口重测（R12） |
| 为什么拒绝分支要关掉 `gemm_mt`？ | 「不值得并行」的判断是针对整个节点的；保留 `gemm_mt` 会在小图上再亏 7%（@160 全拒绝档 1.070 实测）。块路径 `block_hint=0` 与 `gemm_mt` 的二选一不变量由此在两条分支上都成立 |
