// intraop_parallel.h - 推理路径「算子内多线程内核」的公共块执行器（T4b）
//
// 背景（方案 §6 T4b）：
// T4a 只把「算子内并行」接到 GEMM 上（`core::gemm()` 在 intra-op 提示 > 1 时走
// `gemm_mt`，按 M 行块切分）。但推理链的热点算子不只是 GEMM：
//   - conv2d ：im2col + gemm + bias 三段，gemm 的 M 维是 out_channels（常常只有 16~64），
//              `gemm_mt` 的 M 行块切分因此只有 2~8 块，吃不满 16~32 核；
//   - pooling：纯逐输出元素计算，压根没有 GEMM 可切；
//   - concat ：纯数据搬运，同样没有 GEMM。
// 本头文件提供它们共用的「互不重叠输出块」执行器：调用方把输出切成 N 段互不重叠的
// 块（每块自己算要处理的区间），本执行器负责把块派到既有的全局线程池并把结果收回来。
//
// 三条硬约束（违反即死锁/结果漂移）：
//
// 1. **绝不在池任务内嵌套「提交 + 等待」**（`runtime::in_pool_task()`）：
//    池 worker 占线等待新任务时，若所有 worker 都这么等就没有线程消化任务 ⇒ 死锁。
//    因此本执行器在池任务上下文内**直接退化为单线程**（块体在调用线程内联执行），
//    并计入 `fallback_in_pool` 观测计数。这与 `gemm_mt` 的嵌套防过载判据同源同口径。
//    退化是安全的：调用方块体本身不做跨块归约，单线程跑完结果逐位相同。
//
// 2. **块间绝不重叠、绝不归约**：块体只写自己那一段输出（每块独立 slice），
//    没有共享累加器 ⇒ 不需要「固定累加顺序」之外的任何同步，也没有顺序敏感面。
//    每个输出元素的算式与单线程路径**逐字相同**（同一段代码、同一循环嵌套），
//    只有「谁在哪个线程上算」变了 ⇒ 与单线程路径**逐位一致**（强于 ≤1e-5）。
//
// 3. **线程局部 intra-op 提示必须重新置位**：`core::intraop_subtasks()` 是
//    `thread_local`（见 gemm.h）。池 worker 看不到调用线程的提示值，若块体内部再调
//    `core::gemm()`，提示会静默丢失（并行度凭空消失）或反过来造成双层并行
//    （外层切块 × 内层 gemm_mt 再切块 ⇒ 超额订阅 + 池惊群）。故块体入口一律用
//    `intraop_subtask_scope(block_hint)` 显式置位：`block_hint = 0` 表示「块内关闭
//    算子内并行」，调用线程自己的那一块也同样置位（它不在池任务里，不会自动退化）。
//
// 分层：本执行器只管「怎么并行跑块」，**切几块、每块多大由各算子自己决定**
// （conv2d 按输出空间列、pooling 按输出行、concat 按输出行段），因为三者的工作粒度
// 差异很大，把策略写在公共层只会让判据漂移。

#pragma once

#include <cstdint>

namespace AI::neural_network::core {

// 使用算子内多线程内核的算子种类（观测面用；新增算子时在此追加，不改已有值）
enum class intraop_op_kind : int {
    conv2d  = 0,
    pooling = 1,
    concat  = 2,
    kinds   = 3   // 哨兵：计数用
};

// 未进并行路径的原因（观测/诊断用；none 表示真的并行了）
enum class intraop_fallback : int {
    none            = 0,  ///< 走了并行（blocks > 1）
    hint_off        = 1,  ///< 调用方 hint <= 1（V1 / 训练链 / 未声明 num_subtasks）
    env_off         = 2,  ///< MYLIB_INTRAOP=0 故障回退
    in_pool_task    = 3,  ///< 池任务上下文：嵌套提交+等待会死锁 ⇒ 退化单线程
    pool_uninit     = 4,  ///< 线程池未初始化
    too_small       = 5,  ///< 按工作粒度切不出 >= 2 块
    submit_failed   = 6   ///< 派发中途失败（已入队块照常收割，其余块内联执行）
};

const char* intraop_fallback_name(intraop_fallback reason);

// 一次块执行的结果
struct intraop_run_report {
    int blocks = 1;                              ///< 实际参与并行的块数（1 = 单线程）
    intraop_fallback reason = intraop_fallback::hint_off;
    bool parallel() const { return blocks > 1; }
};

// 块体签名（不用 std::function：避免每次 forward 一次堆分配）
// @param ctx   调用方上下文指针（块体自己还原成结构体）
// @param begin 本块负责的块号区间 [begin, end)（块号语义由调用方定义）
using intraop_block_fn = void (*)(void* ctx, int begin, int end);

// 按工作粒度选块数：clamp(total_units / min_units_per_block, 1, hint)
// @param total_units        可用工作单元总数（>0）
// @param min_units_per_block 每块最小工作单元数（压过池提交/收割开销，<=0 视为 1）
// @param hint               声明的并行宽度上限（<=1 ⇒ 返回 1）
int choose_intraop_blocks(long long total_units, long long min_units_per_block, int hint);

// 执行 blocks 个互不重叠的输出块（blocks >= 2；调用方已判定要并行）。
//
// 并行时：调用线程执行第 0 块（work-sharing，少一次往返），块 1..blocks-1 投池；
// 池任务上下文 / env 关闭 / 池未初始化 / 派发失败 ⇒ 在调用线程内联执行全部块。
// 无论哪种情况，每个块体入口的线程局部 intra-op 提示都被置为 block_hint
// （0 = 块内不再并行，这是 conv2d 防超额订阅的关键）。
//
// @note 本函数**允许**在非池线程（V2 帧驱动线程 / 测试主线程）里阻塞等待自己派出的块；
//       在池任务里的阻塞等待已被判据拦下并退化，故不存在死锁面。
intraop_run_report run_intraop_blocks(int blocks, int block_hint, intraop_op_kind kind,
                                      intraop_block_fn fn, void* ctx);

// ── 观测面（测试/诊断；进程级累加，原子）──
// 注意：hint <= 1 的调用（V1 / 训练链 / 未声明 num_subtasks）**根本不进本执行器**
// （算子在前置判据处直接走原单线程路径）⇒ 这些计数只反映「声明了并行却没能并行」的
// 情形，V1 路径零额外原子操作（C1 的零开销面）。
struct intraop_op_stats {
    uint64_t parallel_calls = 0;    ///< 真的并行（blocks > 1）的次数
    uint64_t fallback_calls = 0;    ///< 进了执行器但未并行的次数（池内退化 / 规模不足 / env）
    uint64_t fallback_in_pool = 0;  ///< 其中「因池任务上下文退化」的次数（死锁防护证据）
    uint64_t peak_blocks = 0;       ///< 观测到的并行块数峰值（1 = 从未真正并行）
};

intraop_op_stats get_intraop_op_stats(intraop_op_kind kind);
void reset_intraop_op_stats();

// 观测计数：本进程是否因 MYLIB_INTRAOP=0 关闭了算子内多线程内核（首调缓存）
bool intraop_env_enabled();

} // namespace AI::neural_network::core
