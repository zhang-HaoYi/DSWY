# thread-pool-core-bitmap

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-11-04T10:20:45.385Z
> 会话：session-2d430b82-a28c-420f-b471-89392e6bb664
> 路线裁定：路线 1（全部任务共享 thread_pool / runtime_device 模块，交叉依赖强）：T0 → T1 → T2 → T3 → T4 → T5 严格串行，每任务「实现轮 → 只读质量轮 →（未过时）修复轮 → 修复审查轮」；A 段全部通过后进最终质量轮（全量编译 + 基准复跑 + 跨模块对比）作为整体验收关口。T0 必须最先（基线先于任何调度改动），T1 是 T2 的前置（拓扑来源），T4 必须在 T2/T3 之后。

---

## 0. 目标与范围

为 runtime 线程池引入「全大核计算位图 + 物理核优先的定向投递 + 亲和性绑定」，并在 runtime/device 补齐硬件能力查询（LP→物理核拓扑、处理器组、NUMA、效率等级、异构判定）。现状态：线程池为单 FIFO 队列 + 单 mutex + 两条 CV，worker 抢队列；无任何亲和性、无核位图；无参 init 默认 std::thread::hardware_concurrency() 且无硬件上限校验；硬件查询只有聚合计数（Linux physical_cores 因 atol 遇 ':' 恒为 1）；每个任务执行前还打一条日志（吞吐基准的主要噪声源）。目标状态：① 新增单一取数口 logical_thread_count()（Windows GetActiveProcessorCount(ALL_PROCESSOR_GROUPS) 回退 hardware_concurrency），无参 init 默认值与「主核心上限」同源，core_threads 超限夹紧并 warn；② 线程池侧新增公开只读 compute_bitmap（lp_class 保留异构字段、lp_order 为物理核优先序：核按首 LP 升序、第 r 轮取每核第 r 个 LP，16C32T 即 0,2,...,30,1,3,...,31）；③ 核心线程 i 绑定 lp_order[i]（Windows SetThreadGroupAffinity，失败/异构/查询失败自动退化）；④ 提交改为 CAS 定向投递三层（物理核空闲 → 该核已有一个线程忙、SMT 兄弟空闲 → 额外线程/共享溢出队列），每 worker 槽深 1，保持提交不阻塞、不拒绝任务；⑤ 每任务日志默认关闭（MYLIB_THREAD_POOL_LOG=1 恢复）；⑥ 新建 tests/runtime/bench_thread_pool.cpp 三场景基准，先记录改造前基线，再验证不劣化 ±5% 与物理核优先分布的核采样证据；⑦ runtime 侧手册同步，thread/03 加迁移横幅。Linux 侧只留接口 TODO（不绑定、拓扑返回 invalid → 走旧路径）。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 对外接口只增不改** | init 前三个参数顺序与默认语义保留，只允许末尾追加带默认值参数（enable_affinity）；submit/submit_lightweight/task_token/get_pool/in_pool_task/core_threads 签名不变；include/thread/pool.hpp 的别名转发继续有效；仓内既有调用点不需要改一行即可编译。 | git diff include/runtime/thread_pool.hpp 仅见新增成员/新增末尾默认参数；grep 既有调用点（examples/、tests/、src/rhi/webui）无编译错误；test_thread / test_thread_pool / test_runtime_integration 全绿。 |
| **C2 默认行为可控且可关** | 无参 init 默认线程数改为与「主核心上限」同源的逻辑线程数；core_threads 超过该上限时夹紧并打一条 warn（不抛异常）；新增 enable_affinity 末尾参数（默认 true）与 MYLIB_THREAD_POOL_LOG 环境变量；异构机（效率等级种类>1）、拓扑查询失败、绑定失败三种情况自动退化到改造前的共享队列行为。 | 单测覆盖：init(64) 在 32 逻辑线程机夹紧为 32 并 warn；enable_affinity=false 与异构/失败注入下 affinity_enabled()==false 且线程池功能与改造前一致；env 开关开/关各跑一次基准。 |
| **C3 提交不阻塞、不拒绝** | 提交方只做有限次原子 CAS（候选数≤线程数）与短暂互斥（量级不超过现状入队临界区），绝不等待空闲线程、绝不因池满丢弃任务；任务最终要么执行完，要么在 shut_down 时被计数对账。 | 忙池场景下 1e6 次提交无超时、无异常；shut_down 前后 submitted/executed 计数对账；代码审查确认提交路径无循环等待、无 sleep、无线程创建失败外抛（沿用现有降级打印）。 |
| **C4 正确性零回归** | 共享队列旧路径完整保留作为退化分支；定向投递模式下每个 worker 内 FIFO；in_pool_task 嵌套语义、异常隔离、shut_down 收敛、临时线程空闲自杀规则均不变；FIFO 的全局顺序变化只发生在 affinity 模式（用户已确认可接受）。 | tests/runtime 全量 + tests/ai/neural_network 并行相关用例（test_intra_op_parallel、test_parallel_inference、test_async_parallel）全绿；并发正确性用例重复跑 20 次无失败；shut_down 压力用例（边提交边关）无挂起、无丢任务。 |
| **C5 平台边界：仅 Windows 实现亲和性与拓扑** | Windows 用 SetThreadGroupAffinity/GetLogicalProcessorInformationEx/GetActiveProcessorCount 实现；Linux/macOS 保留同名接口但返回 invalid/不绑定（走旧路径），并以 TODO 标注后续实现点；不得因非 Windows 分支引入编译错误。 | Windows 全量编译 + 基准通过；非 Windows 分支走 #if 预处理后接口签名一致；在 Linux 侧 `cmake --build` 至少不引入新的编译错误（若无法本机验证，记录未验证项）。 |
| **C6 基准口径一致、日志不干扰** | 每任务日志默认关闭（env 可恢复），基准前后都用同一口径（Release、log 关）；基线先于任何调度改动采集。 | MYLIB_THREAD_POOL_LOG 未设置时基准输出不含每任务日志；T0 基线数据在 T2/T3 改动前已落检查点；T4 对比与基线同机、同构建类型、同参数。 |
| **C7 性能验收可判据** | 原判据「相对改造前基线不劣化 ±5%」在实测环境噪声下不可判定（进程间极差 1.4%~7.5%，且会被其它会话的构建/测试放大，见 B1）。**2026-11-04 用户确认改为**：同进程、同二进制、块交替配对（ABBA）的 `enable_affinity` on/off（或新路径 vs 等价退化臂）配对差判据 —— ≥10 对、取配对差中位数 + MAD，门限 \|中位配对差\| ≤ max(2%, 3×MAD)；并行臂必须按「平均并发度 + 单迭代 CPU」标注 LP 态，只在同态内比墙钟；禁止跨批次拿绝对值中位数硬比。同时仍须给出物理核优先的可观测证据（任务内 GetCurrentProcessorNumber 采样直方图）。 | bench_thread_pool 的配对 A/B 段输出配对差中位数与 MAD、每轮并发度/单迭代 CPU 标注、核分布直方图；测量期须有窗口自检证据（无并发构建/测试进程、串行臂 285–290 ms、build 产物时间戳冻结）；劣化超门限必须有归因并回报用户裁决。 |
| **C8 文档同步** | runtime 侧 03_api_thread_pool.md、05_api_device.md、01_architecture_and_design.md、README 同步更新；thread/03_api_thread_pool.md 加「已迁移至 runtime/03」横幅；不得留下「每任务日志默认开启」「init 默认 hardware_concurrency」等过时表述。 | 手册中签名/字段/默认值与头文件逐项对应；grep 手册无过时表述；文档含 16C32T 位图序列示例与三种退化条件表。 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| 无参 init 的线程数来源 | init(core_threads = std::thread::hardware_concurrency(), ...)，无硬件上限校验，传 64 就建 64 个核心线程 | 单一取数口 logical_thread_count()（Windows GetActiveProcessorCount(ALL_PROCESSOR_GROUPS) 回退 hardware_concurrency）；无参默认与之同源；core_threads 超限夹紧并 warn；max_threads 仍为 0→core*2 |
| 线程亲和性 | 完全不存在（全仓无 SetThreadAffinityMask/sched_setaffinity/CPU_SET）；core_thread_busy_ 只是忙碌标记数组 | 核心线程 i 绑定 lp_order[i]（Windows SetThreadGroupAffinity 单 LP）；16C32T 即 0,2,...,30,1,3,...,31；额外线程不绑核；失败/异构/查询失败自动不绑定 |
| 任务调度 | 单 std::queue + 单 mutex + cv_.notify_one()，所有核心/临时线程抢同一队列，无优先级、无定向 | 每个核心线程一个原子任务槽（深度 1，CAS 投递）+ 自有 mutex/cv；提交按三层：物理核空闲 → 该核已忙一个线程（SMT 兄弟空闲） → 额外线程/共享溢出队列；tier 内 round-robin；非 affinity 模式保留旧共享队列路径 |
| 计算位图接口 | 无（AI::network::bitmap_manager 是任务计数滑窗，不是核位图；rhi/multi_gpu.h 的 affinity_mask 是从未读写的死字段） | 线程池侧公开只读 compute_bitmap：lp_class（1=大核/可用，0=小核，异构字段保留）、lp_order（物理核优先序）、logical_threads、physical_cores、valid、heterogeneous；16C32T 示例序列进手册 |
| 硬件能力查询 | cpu_info 仅聚合 hw_threads/physical_cores；无 LP→物理核拓扑、无处理器组、无 NUMA、无效率等级；Linux physical_cores 因 atol(line+11) 遇 ':' 恒为 1 | 新增 runtime::device::cpu_topology（valid、logical_threads、physical_cores、processor_groups、heterogeneous、cores[{core_id, group, numa_node, efficiency_class, lps}]，核按首 LP 升序，进程内缓存）；Windows 用 GetLogicalProcessorInformationEx；Linux 返回 invalid 并留 TODO；顺修 Linux physical_cores 计数 bug |
| 每任务日志 | worker 每执行一个任务打一条 print（thread_pool.cpp:258/262），是基准吞吐的主要噪声 | 默认关闭，MYLIB_THREAD_POOL_LOG=1 恢复；初始化/关闭/异常日志保留 |
| 基准测试 | tests/runtime 无基准：test_thread_pool 无断言框架只打印耗时；test_thread_pool_lightweight 靠 sleep 弱判据；无亲和性/位图/上限覆盖 | 新建 tests/runtime/bench_thread_pool.cpp（Release）：① submit 吞吐 ② 固定计算核并行扩展比 ③ affinity on/off 对照 + GetCurrentProcessorNumber 采样直方图；先跑改造前基线再对比 |
| 性能验收 | 无量化基线 | 吞吐与单任务提交延迟相对基线不劣化超过 5%；并行扩展比不低于基线；位图模式下首批任务落在不同物理核（可观测） |
| 测试覆盖 | 线程数上限、亲和性、核位图、拓扑零覆盖；test_device 只断言 hw_threads>=1 | 新增 test_cpu_topology（拓扑完整性/覆盖无重复/失败返回 invalid）与线程池用例（位图序列、上限夹紧、退化路径、核采样、并发正确性） |
| 文档 | runtime/03 只描述 init/submit；无位图/亲和性/退化说明；thread/03 是迁移前旧文档且失真（int 参数、detach、无 submit_lightweight） | runtime 03/05/01/README 同步新 API、调度层级、退化条件、16C32T 序列示例；thread/03 顶部加迁移横幅 |

## 3. 明确不做

- 不做大小核异构机的实际大核筛选/异构位图调度：异构机整机退化为全核无优化（接口保留 core_class 与 heterogeneous 字段）
- 不做 Linux/macOS 的亲和性与拓扑实现（只留同名接口 + TODO，返回 invalid 走旧路径）
- max_threads 语义（2026-11-04 用户裁定后修订）：**按夹紧后的 core 推导**——`max==0` 时取 `allow_expand ? core*2 : core`（core 为夹紧到逻辑线程数之后的值；16C32T 上 init(48,true,0) → core 32 / max 64）；显式 max 不按硬件核数夹紧，只保证 `max>=core`。原「仍 0→core*2（按入参）」的表述作废。不改临时线程空闲自杀规则
- 不把 promise/tuple/std::function 的 submit 封装改成无分配形式；不把溢出队列改成无锁 MPMC（仍用 mutex，量级与现状一致）
- 不做 work-stealing、不做优先级队列、不做任务依赖图；FIFO 全局顺序仅在 affinity 模式下变为 per-worker FIFO
- 不接线 Runtime::init / RuntimeConfig 的死配置（core_threads/allow_expand/max_threads 仍不被读取）
- 不做 NUMA 感知调度与 >64 LP 的跨处理器组迁移优化：只保证每 worker 在自己组内绑定，NUMA 字段仅记录
- 不修 temp_workers_ 只增不减的既有缺陷（仅在新基准中记录其影响）
- 不删除 docs/开发手册/thread/03_api_thread_pool.md（只加迁移横幅），不重写 examples/ 下调用点

## 4. 关键决策

- 单源逻辑线程数：runtime::device::cpu_topology::logical_threads = Windows GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)，其他平台 std::thread::hardware_concurrency()；thread_pool 无参 init 默认值与主核心上限都取它
- LP 排序规则（位图的定义）：物理核按最小 LP 升序编号；第 r 轮取每个核的第 r 个 LP；16C32T（兄弟相邻）得到 0,2,...,30,1,3,...,31，与用户给的示例一致；若机器编号不是兄弟相邻（如 Linux 常见 0..15/16..31），仍按「每核取一个」优先，序列由拓扑推出而非硬编码
- 位图表达：width = logical_threads，用 vector<uint64_t> 多字实现（>64 LP 不溢出）；lp_class 每 LP 一字节，1=大核/可用、0=小核；本期均质机全 1，异构机整张 valid=false
- 调度分层：core_load（该物理核上 running+已投递未取的任务数）==0 → 优先；==1 → 次选；其余 → 额外线程/溢出队列；tier 内 round-robin 游标防热点固定
- 任务槽（T3 实现定稿为「三态单原子」，替代最初设想的 atomic 槽 + running 标志两个原子）：每个核心线程一个深度 1 的原子槽 `atomic<uintptr_t> state`，0=空闲（槽空且未在跑）、1=忙碌（正在执行、槽空）、>1=槽内 `task_node*`（0/1 是哨兵，对齐堆指针恒 >1；`static_assert(alignof(node)>=2)`；内存序：提交 CAS(node) acq_rel 发布节点内容，worker CAS(node→1) acq_rel 取走，执行完 state=0 release）。为什么合一：两个原子之间会存在「已取走但未置忙碌」的窗口，同一 worker 会被投递第二个任务而别的 worker 空转；合一后窗口从设计上消失。投递失败按候选顺序退化，两层各扫一圈（CAS 尝试次数 ≤ 2×核心线程数）；全部失败进全局溢出 FIFO（既有 mutex），并按「无空闲核心线程」判据扩容临时线程。
- 唤醒：每 worker 自己的 mutex + condition_variable；提交成功投递后在目标线程锁内 notify（持锁 notify 防丢唤醒）；溢出入队后 notify 一个空闲线程
- 额外线程：只消费溢出 FIFO，不绑核、不参与位图分层，空闲即自杀（与现状一致）
- 退化路径：topology.valid==false、heterogeneous==true、enable_affinity==false、或**任一核心线程绑定持久失败**（单线程重试 3 次仍失败；或 2s 启动屏障内汇报不全）→ affinity_enabled=false、位图 valid=false，已绑定线程经 commit 屏障复位为该组全核掩码，提交/worker 全部走改造前的共享队列单路径，行为等价今天
- 日志开关：静态环境变量 MYLIB_THREAD_POOL_LOG（=1/true 开启），默认关闭每任务日志；suppress_log_ 析构抑制逻辑保留
- 基准：Release、固定任务形态与线程数，三场景各 3 次取中位数；改造前基线在 T0 采集并落检查点，T4 同口径对比

## 5. 风险

- 默认开启亲和性 + 单源线程数会同时影响仓内数十处无参 init()（tests/ai/neural_network/*、examples/*、src/rhi/webui），既有 AI 性能基线会漂移；已由 enable_affinity 开关与退化路径兜底，但 T4 对比需注明基线漂移
- CAS 定向投递的候选竞争：并发提交下 tier-1 槽可能被抢空，任务落到 tier-2 或溢出队列，可能抵消部分收益；需在基准中统计各 tier 命中率并据此调优候选顺序/轮转
- 每 worker 独立 mutex+cv 的持锁 notify 可能增加提交端临界区；若争用明显，退化方案是保留全局 cv 唤醒（需在 T3 基准中对比）
- Windows EfficiencyClass 语义在 Win11 24H2+ 可能返回统一值，导致「异构判定」在部分新机上漏判（保守判据：种类>1 才算异构；若漏判则按均质机处理，行为安全但不区分大小核）
- >64 逻辑处理器（多处理器组）下线程只能在组内调度：位图跨组时 worker 绑定到组内 LP，跨组负载不均可能显现；本期不做跨组迁移优化
- shut_down 与定向投递的收敛性：需保证槽/溢出队列清空后 active_thread_count_ 才归零，若遗漏会挂起（T3 用压力用例覆盖）
- temp_workers_ 只增不减的既有缺陷会在长基准中放大内存与线程创建开销，影响吞吐测量；本期不改，只在基准中标注
- Linux 分支虽然只留 TODO，但 cpu_topology 头文件必须对非 Windows 可编译，CMake/预处理器写错会导致其它平台构建失败
- 既有测试弱判据（sleep 等待、无断言框架）可能在定向投递下出现偶发失败，需要区分「真实缺陷」与「时序脆弱」，不得为了让测试变绿而放松断言

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T0 · 基准框架 + 每任务日志默认关闭 + 改造前基线

**路线：** 路线 1
**改动意图：** 新建 tests/runtime/bench_thread_pool.cpp（Release 构建，输出：① submit 吞吐 ops/s ② 单任务提交平均延迟 ns ③ 固定计算核并行扩展比 ④ 任务内 GetCurrentProcessorNumber 采样直方图）；在 tests/runtime/CMakeLists.txt 注册为可执行目标（mylib_add_executable + add_test 不挂 ctest 默认，或在注释中标注手动运行）。改 src/runtime/thread_pool.cpp：把 worker_loop 内每任务 print（:254-264）移到 MYLIB_THREAD_POOL_LOG 环境变量开关之后（默认关），初始化/关闭/异常日志保留。为什么先做：没有基线无法证明不劣化 ±5%，且每任务日志是最大单线程噪声源，必须先归零才能测出位图收益。基线采集时亲和性/位图尚未存在，第三场景先留占位（打印 affinity=n/a）。
**涉及范围：** tests/runtime/bench_thread_pool.cpp（新）、tests/runtime/CMakeLists.txt、src/runtime/thread_pool.cpp、include/runtime/thread_pool.hpp（日志开关字段）

**质量门：**

- [ ] Release 下可构建运行，输出三组主指标（吞吐/单任务提交延迟/并行扩展比）与机器配置（logical_threads、物理核数），格式便于人工对比
- [ ] 同一机器连续 3 次运行同口径，吞吐波动 <5%（否则先查预热/频率/休眠等噪声源并在检查点记录）
- [ ] 默认不打印每任务日志；MYLIB_THREAD_POOL_LOG=1 时恢复，且初始化/关闭/异常日志始终保留
- [ ] 改造前基线原始数据（含三次运行、机器配置、构建类型）写入 T0 实现轮检查点，供 T4 对比

### T1 · runtime/device 拓扑查询 + 单源逻辑线程数 + Linux 物理核数 bug

**路线：** 路线 1
**改动意图：** 新增 include/runtime/device/cpu_topology.hpp 与 src/runtime/device/cpu_topology.cpp：Windows 用 GetLogicalProcessorInformationEx(RelationProcessorCore) 取每核 GROUP_AFFINITY 掩码与 EfficiencyClass、RelationNumaNode 取 NUMA 节点、GetActiveProcessorGroupCount 取组数；结构 cpu_topology{valid, logical_threads, physical_cores, processor_groups, heterogeneous, cores[{core_id, group, numa_node, efficiency_class, lps}]}，核按最小 LP 升序，查询结果进程内缓存。logical_threads = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)，非 Windows 回退 std::thread::hardware_concurrency()；异构判定 = 效率等级取值种类 >1。顺修 src/runtime/device/cpu_info.cpp:77-83 的 Linux physical_cores 解析 bug（atol(line+11) 遇 ':' 即停 → 恒 1），只修计数不做 Linux 拓扑。src/runtime/device/CMakeLists.txt 加入新源文件。
**涉及范围：** include/runtime/device/cpu_topology.hpp（新）、src/runtime/device/cpu_topology.cpp（新）、src/runtime/device/cpu_info.cpp、src/runtime/device/CMakeLists.txt、tests/runtime/test_cpu_topology.cpp（新）、tests/runtime/CMakeLists.txt

**质量门：**

- [ ] 本机实测：logical_threads==32、physical_cores==16、processor_groups==1、heterogeneous==false；每个 LP 恰好属于一个核心且并集==全部 LP，无重复无遗漏
- [ ] 单测 test_cpu_topology 断言上述结构不变量（valid 时 logical>0、1<=physical<=logical、每核 lps 非空、lps 并集覆盖且互不重复）、失败/非 Windows 时 valid==false 且不抛异常
- [ ] runtime_device 目标依赖不变（不新增对 message/runtime 的依赖，无循环）；cpu_info 既有字段（hw_threads/physical_cores/features）语义不变
- [ ] Linux physical_cores 解析修复后不再恒为 1（用构造的 /proc/cpuinfo 文本或等价纯函数单测证明）
- [ ] test_device 既有用例保持绿

### T2 · 计算位图 + 主核心上限 + 亲和性绑定 + 退化路径

**路线：** 路线 1
**改动意图：** thread_pool 侧新增公开只读 compute_bitmap（lp_class 每 LP 一字节：1=大核/可用、0=小核；lp_order 物理核优先序 = 核按首 LP 升序、第 r 轮取每核第 r 个 LP；另有 logical_threads/physical_cores/valid/heterogeneous）。init 末尾追加 enable_affinity=true（前三个参数顺序与默认语义不动）；core_threads 夹紧到 cpu_topology::logical_threads 并打一条 warn；max_threads 语义保持 0→core*2。核心线程 i 绑定 (group, lp_order[i])（Windows SetThreadGroupAffinity 单 LP 掩码），绑定失败 warn 且该线程不绑定；topology.valid==false 或 heterogeneous==true 或 enable_affinity==false → affinity_enabled=false、bitmap.valid=false，全部走旧路径。暴露只读查询：bitmap()/affinity_enabled()/usable_core_threads()。
**涉及范围：** include/runtime/thread_pool.hpp、src/runtime/thread_pool.cpp、tests/runtime/test_thread_pool_affinity.cpp（新）、tests/runtime/CMakeLists.txt

**质量门：**

- [ ] 16C32T 上无参 init：core_threads==32、max_threads==64、lp_order 前 16 项落在 16 个互不相同的物理核、后 16 项为该 16 核的 SMT 兄弟（至少断言「前 N_phys 项两两不同物理核」「第 i 与第 i+N_phys 项同核」）
- [ ] init(64) 在 32 逻辑线程机被夹紧为 32 并输出 warn；init(0) 仍按现状至少 1 个；max_threads 显式值行为不变
- [ ] enable_affinity=false、异构注入、拓扑失败注入三种情况下 affinity_enabled()==false 且线程池正常初始化/提交/关闭，行为等价改造前
- [ ] Windows 下每个 worker 的 GetCurrentProcessorNumber 采样恒等于其绑定 LP（多次采样）；绑定失败时不崩不挂
- [ ] 既有 tests/runtime 全绿（含 test_thread_pool_lightweight 六个用例）

### T3 · 位图分层定向投递 + 共享溢出队列 + 不阻塞提交

**路线：** 路线 1
**改动意图：** 每个核心线程一个深度 1 的三态原子任务槽（`atomic<uintptr_t> state`：0=空闲 / 1=忙碌 / >1=槽内节点指针，取走任务与标记忙碌由一次 CAS 完成）+ 自有 mutex/condition_variable；每物理核维护 core_load 计数（投递前 +1、CAS 失败立即回滚、任务执行完 -1）。submit/submit_lightweight 分派（in-flight 守卫覆盖定向投递与溢出入队两段）：affinity 模式 → ① core_load==0 且该核有空闲 worker（state==0）② core_load==1 且该核另一 worker 空闲 ③ 均失败落全局溢出 FIFO（沿用既有 mutex 量级）并按「无空闲核心线程」判据扩容临时线程；tier 内 round-robin 游标。worker 循环：先取自己槽，再取溢出队列，否则在自己的 cv 上等（提交在目标线程锁内 notify 防丢唤醒）。非 affinity 模式完整保留旧共享队列路径。额外线程只吃溢出队列、不绑核、空闲自杀。in_pool_task 嵌套语义、异常隔离保持不变；shut_down 收敛：stop_ 保持 true 到清理全部完成（关闭中提交直接丢弃并计入 dropped）→ 排空槽/溢出 → active_thread_count_ 归零 → join → 在飞提交归零 → 扫槽/队列计 dropped（须在释放槽数组之前）→ 释放状态 → initialized_=false → 最后 stop_=false。
**涉及范围：** include/runtime/thread_pool.hpp、src/runtime/thread_pool.cpp、tests/runtime/test_thread_pool_dispatch.cpp（新）、tests/runtime/CMakeLists.txt

**质量门：**

- [ ] 16C32T 上提交 1000 个 10ms 任务：按提交序采样显示前 16 个任务落在 16 个不同物理核，第 17 个起才落 SMT 兄弟（有直方图/序列证据）；tier 内 round-robin 使负载不固定压在某一个核
- [ ] 忙池下 1e6 次提交（核心线程全忙）不阻塞、不超时、不丢任务；submitted==executed 对账成立
- [ ] shut_down 在「边提交边关」压力用例下收敛无挂起；任务不丢失（未执行的任务在关闭后计数对账一致）
- [ ] in_pool_task 嵌套回退用例（池内提交+同步等待的 GEMM 行块并行场景）绿；异常任务不打断 worker，异常后仍继续取任务
- [ ] enable_affinity=false 时所有用例行为与改造前一致（现有 tests/runtime + tests/ai/neural_network 并行用例绿）
- [ ] 代码审查：提交路径无循环等待/sleep/无限重试；持锁顺序单一（不交叉持有 per-worker 锁与全局锁）

### T4 · 基准三场景 + 改造后对比与归因

**路线：** 路线 1
**改动意图：** 扩展 tests/runtime/bench_thread_pool.cpp：① submit 吞吐（空任务与短任务两档）② 固定计算核并行扩展比（矩阵/累加核，任务数=线程数×轮数）③ affinity on/off 对照 + GetCurrentProcessorNumber 采样直方图；Release 跑改造后，与 T0 基线同机同口径对比，输出相对差表。劣化超过 5% 必须定位（区分噪声/日志/槽竞争/溢出比例/cv 唤醒延迟）并回报用户裁决。
**涉及范围：** tests/runtime/bench_thread_pool.cpp、tests/runtime/CMakeLists.txt

**质量门：**

- [ ] 三场景数据齐全，原始输出与相对差表（基线 vs 改造后）写入 T4 检查点
- [ ] 吞吐与单任务提交延迟相对基线不劣化超过 5%；并行计算扩展比不低于基线
- [ ] affinity on 模式下首批任务按物理核优先分布（直方图证据）；affinity off 模式恢复 OS 默认分布
- [ ] 基准在 log 关闭口径下运行；若开启日志另记一组说明噪声影响
- [ ] 劣化>5% 的项有归因结论并已回报用户

### T5 · 开发手册与文档同步

**路线：** 路线 1
**改动意图：** 更新 docs/开发手册/runtime/03_api_thread_pool.md（init 新参数、compute_bitmap 接口与 lp_order 规则、三层调度语义、溢出/扩容、退化条件表、主核心上限夹紧、日志开关、16C32T 序列示例）、05_api_device.md（cpu_topology 字段、数据来源、异构判定、Linux TODO）、01_architecture_and_design.md（线程池结构变化）、README（变更记录/版本）；docs/开发手册/thread/03_api_thread_pool.md 顶部加「已迁移至 runtime/03_api_thread_pool.md」横幅并保留原文。
**涉及范围：** docs/开发手册/runtime/03_api_thread_pool.md、05_api_device.md、01_architecture_and_design.md、README.md、docs/开发手册/thread/03_api_thread_pool.md

**质量门：**

- [ ] 手册中每个签名/字段/默认值与头文件逐项一致（含 enable_affinity、bitmap()、affinity_enabled()、cpu_topology 结构字段）
- [ ] 文档含 16C32T 位图序列（0,2,...,30,1,3,...,31）示例、三层调度说明与三种退化条件表
- [ ] thread/03 顶部有迁移横幅，且不再被描述为权威接口文档
- [ ] grep 手册无「init 默认 hardware_concurrency」「每任务打印日志」等过时表述

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）
- [2026-11-04T10:37:59.433Z] T0 收尾（跑 6 次基线 + 冒烟 + 写检查点）已连续两次派给子代理：第一次构建被会话策略拒绝，补构建后第二次子代理直接失败且无产物。剩余工作只是运行已构建好的 exe 与落盘数据，必须由父会话用 pwsh 执行（子代理会话构建/写入受限）。批准后父会话执行 6 次基线 + test_thread_pool_lightweight，并用 longrun checkpoint 记录 T0 实现轮。
- [2026-11-04T15:24:36.430Z] 用户裁定：整体质量「中等偏上」，跳过工作流规定的「最终质量轮」，T5（开发手册与文档同步）与正在进行的 T4 只读质量轮并行完成。记录此偏离以便收尾时说明缺失的最终全量验收关口，并在收尾清单里以 T4 配对结论 + 各任务质量轮结论 + 全量构建替代。

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- T0-bench-log-baseline-实现轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\T0-bench-log-baseline-实现轮.md
- T0-bench-log-baseline-修复轮 → ...\T0-bench-log-baseline-修复轮.md
- T0-bench-log-baseline-2-修复轮 → ...\T0-bench-log-baseline-2-修复轮.md
- T0-bench-log-baseline-3-修复轮 → ...\T0-bench-log-baseline-3-修复轮.md
- T0-freeze-issues-修复审查轮 → ...\T0-freeze-issues-修复审查轮.md
- T1-cpu-topology-实现轮 → ...\T1-cpu-topology-实现轮.md
- T1-cpu-topology-修复轮 → ...\T1-cpu-topology-修复轮.md
- T2-bitmap-affinity-实现轮 → ...\T2-bitmap-affinity-实现轮.md
- T2-bitmap-affinity-修复轮 → ...\T2-bitmap-affinity-修复轮.md
- T3-directed-dispatch-实现轮 → ...\T3-directed-dispatch-实现轮.md
- T3-directed-dispatch-修复轮 → ...\T3-directed-dispatch-修复轮.md
- T4-abba-bench-实现轮 → ...\T4-abba-bench-实现轮.md
- T4-abba-bench-修复轮 → ...\T4-abba-bench-修复轮.md（订正后为最终验收记录；实现轮已加订正横幅）
- T5-docs-sync-实现轮 → 待落盘
