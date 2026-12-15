// executor.h - V3 并行执行器（T4）：就绪队列 + 块任务 + 提交即回退 + 交付策略
//
// 方案 §6 T4 / §9 C18（原生算子间/内并发）：
// - **唯一输入是 const ExecPlan&**（C4 执行同源）：节点序、每节点块数、缓冲槽/别名
//   与输出全部来自 plan；执行期零图变换、零 JSON/ONNX 解析、零并行度启发式；
// - 执行模型：节点 = 可调度单元，块 = 线程池任务；就绪队列 + 消费者依赖计数递减 +
//   每节点块完成计数；**提交即回退**——提交块后立即返回，不阻塞、不自旋、不占线程
//   等自己的子任务；节点完成回调只做三件事：递减消费者依赖、把新就绪节点推入
//   就绪队列、让出当前线程（不递归执行下游节点）；
// - 线程池复用 runtime::get_pool()：不新建池、不 init；池未初始化 ⇒ 确定性错误码；
// - 在途帧 N 可配；每帧一套来自 plan.memory 的槽（含别名复用）⇒ 多帧在途不踩踏；
// - 交付策略参数化：ordered（保序，缺省）| latest（丢弃过期帧取最新），单一 API；
// - 同节点跨帧单飞行：算子实例（v1/v2 数值内核）存在可变前向缓存（审计见
//   executor.md §5），故「整节点前向」路径在同一节点的相邻帧间串行（节点保持就绪
//   等待，不引入 per-op mutex）；块内核路径只读权重与帧内缓冲，可跨帧并发；
// - inline_waits：在池任务内进入同步等待（run_frame / wait_take）时计数；
//   生产调用方（非池线程）恒 0，测试用「池任务内等待」反例证明计数有效；
// - **驱动线程内联执行单块节点**（2026-11-15 用户裁定，方案 §7）：
//   在途上限 == 1（单帧延迟模式，InlinePolicy::auto_single_frame）时，**API 调用
//   线程**（就绪队列驱动者，非池任务上下文）在等待期间内联执行「单块且无块内核」
//   的节点（含 c2f / sppf / batch_norm / detect_head 等复合节点），并在该 forward
//   外层套 `core::intraop_subtask_scope(hardware_concurrency)` —— 与 V1
//   `InferenceEngine::predict`（inference_engine.cpp:517）同口径，使算子内
//   intraop 并行生效（复用 AI 层 intraop 封装；runtime 线程池仍只提供线程）。
//   该形态不等待任何子任务（inline_waits 不计），也不改算子数值实现（块/行切分
//   由算子自身 intraop 路径决定，位级口径见 gemm.h 的 intra-op hint 段）。
//   在途 > 1（吞吐模式）时节点仍走池任务，保留帧间并行（实测见 executor.md §10）。
//
// 块内核（T4 引入；哲学修复轮 R1 注册表化，见 executor.md §4）：块内核能力由注册表
// `OperatorDesc::block_kernel_kind` 声明、编译期写进 `PlanNode::block_kernel_kind`；
// 执行器**只按 plan 字段**选择实现（不再按 op_key 字符串硬编码）。目前只有 conv2d
// 声明块内核（空间列轴切分：块界落在 16 列边界/尾部余数 ⇒ 与解释器整段 gemm 逐列
// 一致）。其余节点按「1 个整节点前向 + blocks-1 个完成令牌」派发（不做重复计算）。
// plan 声明 kind 但无实现（或实例类型不符）⇒ 回落整节点前向并计
// `SessionStats::block_kernel_fallback_nodes`。
//
// 确定性错误码（V3R10xx；手册 executor.md §9 为同一张表的展开）：
//   V3R1000 已停止/帧状态丢失        V3R1001 输入数 ≠ 计划输入数
//   V3R1002 值不在内存计划/槽未就绪  V3R1003 节点 forward 失败/异常
//   V3R1005 算子数与节点数不等         V3R1006 train 变体被拒
//   V3R1007 计划含桥                   V3R1008 在途满且无可丢帧（背压）
//   V3R1009 块任务提交失败             V3R1010 线程池未初始化
//   V3R1011 缺调度条目/无节点/无输出   V3R1012 conv2d 块内核几何非法
//   V3R1013 conv2d 块内核 gemm 失败   V3R1014 别名借用不安全（init 期依赖
//           可达性校验失败：新生产者不依赖前一占用者最后消费者）
//   V3R1015 GPU 惰性镜像物化失败（T6 M1，2026-11-22；**抛出方是 gpu_executor**，
//           登记在本表以便 V3R10xx 单表可查，口径见 gpu_backend.md §11.6）：
//           `ensure_cpu_mirror` 的 owner 不符（槽已被别名新值接管）或 D2H 下载失败。
//           它**不混入** `gpu_fail_fallback_nodes`，单独计
//           `GpuFrameStats::mirror_failure_nodes`（三处计入：调 GPU 前保守物化 /
//           回退前物化 / 收输出物化）；失败帧的 report 按 result 契约不返回，故失败帧的
//           可读通道是 `GpuExecSession::last_frame_mirror_failure_nodes()`。
//   V3R1016 GPU 命令批帧末提交失败（T6 M2，2026-11-22；**抛出方是 gpu_executor**）：
//           帧末显式 `end_batch_submit()` 失败 ⇒ 批内 dispatch 未执行/写入对 CPU 不可见，
//           该帧直接失败、**不下载 outputs**。批状态由 RAII `frame_batch` 收口：正常路径
//           先显式关批（清 active，析构不重复提交），任何早退路径由析构兜底关批（兜底
//           失败返回值被丢弃，早退帧已有自己的错误码）。缺省关闭，见 gpu_backend.md §11.7。

#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::run {

// ── 交付策略（方案 §4：参数化而非双出口 API） ──────────────────────────────
// ordered：按提交序交付（缺省，保序语义）；latest：只交付最新完成帧，
// 更早的已完成帧计为 dropped（V2 try_take_latest 能力的 policy 承接）。
enum class DeliveryPolicy { ordered, latest };
const char* delivery_policy_name(DeliveryPolicy p) noexcept;

// ── 内联执行策略（2026-11-15 用户裁定，方案 §7）────────────────────────────
// 语义：单块、无块内核的节点由「驱动线程」（API 调用线程）在等待期间内联执行，
// 使算子内 intraop 提示（core::intraop_subtask_scope）生效。
//   · auto_single_frame（缺省）：仅在 `max_inflight == 1`（单帧延迟模式）时内联。
//     在途 > 1 时节点仍走池任务，保留帧间并行（吞吐模式不退化，见 executor.md §10）。
//   · always：总是内联（诊断/对照用；多帧在途会把复合节点串到驱动线程上）。
//   · never：全部走池任务（与裁定前形态逐位等价，对照用）。
enum class InlinePolicy { auto_single_frame, always, never };
const char* inline_policy_name(InlinePolicy p) noexcept;

struct SessionOptions {
    // 在途帧上限（≥1）。超出时：优先丢弃「尚未开始」的最旧帧（计 dropped），
    // 无未开始帧可丢 ⇒ submit 返回确定性错误 V3R1008（调用方背压）。
    int max_inflight = 1;
    DeliveryPolicy policy = DeliveryPolicy::ordered;
    // conv2d 块内核开关（缺省开）。测试可用 false 走「整节点前向」路径做位级对照。
    bool use_block_kernels = true;
    // 内联执行策略（见上方 InlinePolicy；缺省 auto_single_frame）。
    InlinePolicy inline_policy = InlinePolicy::auto_single_frame;
    // 内联节点是否套 AI 层 intraop 提示（core::intraop_subtask_scope，与 V1
    // `predict` 同口径；2026-11-15 用户裁定**允许**复用）。内联执行本身位级等价
    // （同一次 forward 调用、同算子路径），只改「在哪算」；本开关额外决定算子内
    // 是否按列单元切块并行。
    //
    // 位级口径（T4/T6，2026-11-22 定稿）：T4 已把共享 conv2d 算子内并行的块切分从
    // 「行单元（oh 段）」改成「列单元 = 16 列 tile + 尾部单列」，与 gemm 的列分块
    // 同轴 ⇒ 同一列在块内与整段 gemm 里落到同一微核路径，原先的 1~3 ULP 差异根因
    // 已移除。诊断档实测（office 37 节点，160 / 320 / 640 三档，两臂 vs 解释器）：
    // `false` 与 `true` **均 bit_equal=YES、diff=max_abs=max_ulp=0**（640 档
    // elems=1209600、nodes_inlined=30、inline_waits=0）；640 档 `parallel_calls`
    // 单帧 1~46（7 次复跑**全部 >0**，几乎全由 conv2d 贡献）⇒ 不是「空过」。
    // 证据：old/t6_bit640/bit640_report.md。
    // 运行期收益（同窗 A/B：office@640、latency 5 帧、8 跑 4 对交错，env
    // `MYLIB_V3_INLINE_INTRAOP=0/1`）：`p50(true)/p50(false)` 中位 **0.681
    // （V3-manual）/ 0.703（V3-ONNX）**，4 对两臂 8/8 同向、对照臂漂移 ≤8.3%
    // ⇒ 约 −30%。证据：old/t6_ab2_logs/AB2_report.md。
    //
    // **缺省仍为 false**（用户 2026-11-22 裁定：不翻缺省）。翻它会同时改
    // v1/v2/v3 三套默认执行路径，须另立裁定 + 全量回归（13 键对拍、回退位级、
    // plan_hash 台账）。**demo 按同一裁定显式置 true**（`run_yolov8` 的 CPU 臂），
    // 并因此改为 latency 形态（max_inflight=1 + policy=latest），否则内联不生效
    // 且本开关为可证空转（见 docs/开发手册/ai/neural_network/v3/demo.md §3.1）。
    bool inline_intraop = false;
};

// ── 可证观测（C16 + §9.1）：字段全部与 plan 内实际值一致 ────────────────────
struct SessionStats {
    std::string plan_hash;         // == plan.plan_hash()
    std::string rule_set_version;  // == plan.rule_set_version
    std::string bitmap_version;    // == plan.bitmap_version
    std::string delivery_policy;   // "ordered" | "latest"
    std::string inline_policy;     // "auto_single_frame" | "always" | "never"
    bool inline_intraop = false;   // 内联节点是否套 intraop 提示（== SessionOptions）
    int max_inflight = 0;
    int inflight_frames = 0;       // 当前在途（queued + running）
    int node_count = 0;
    // 每节点块数：顺序 == plan.nodes，值 == plan.schedule[i].blocks
    std::vector<std::pair<std::string, int>> node_blocks;
    int block_kernel_nodes = 0;    // 实际走块内核的节点数（kind 有实现且开关开）
    // 哲学修复轮（R1）：plan 声明了 block_kernel_kind 但执行器无该 kind 实现
    // （或实例类型与 kind 不符）⇒ 回落整节点前向的节点数；不是错误，是可证回退。
    int block_kernel_fallback_nodes = 0;
    std::size_t frame_slots = 0;   // 每帧槽数（来自 plan.memory 槽表）
    std::int64_t arena_bytes = 0;  // == plan.memory.arena_bytes
    std::uint64_t blocks_dispatched = 0;
    std::uint64_t blocks_completed = 0;
    std::uint64_t inline_waits = 0;
    std::uint64_t nodes_inlined = 0;   // 由驱动线程内联执行的节点数（裁定放行形态）
    std::uint64_t frames_submitted = 0;
    std::uint64_t frames_completed = 0;
    std::uint64_t frames_delivered = 0;
    std::uint64_t frames_dropped = 0;
    std::uint64_t frames_failed = 0;
};

// ── 交付结果 ────────────────────────────────────────────────────────────────
struct Delivery {
    std::uint64_t seq = 0;          // 提交序（从 1 起）
    bool ok = true;                 // 帧执行是否成功
    std::string error;              // ok=false 时的确定性错误（V3R 前缀）
    std::vector<Tensor> outputs;    // 按 plan.outputs 收集
    double frame_ms = 0.0;          // 帧内耗时（提交→最后节点完成，毫秒）
};

// ── 会话（执行器对外唯一入口）──
class Session {
public:
    // plan 必须比 Session 长寿（只借用，不拷贝、不修改；C5 plan 只读）。
    // 构造不抛异常：失败经 valid()/error() 暴露（确定性错误码）。
    explicit Session(const ExecPlan& plan, const SessionOptions& opts = {});
    ~Session();

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    bool valid() const noexcept;
    const std::string& error() const noexcept;
    const ExecPlan& plan() const noexcept;

    // 同步单帧：提交一帧 → 驱动就绪队列 → 等待该帧完成 → 取走。
    // 从池任务内调用属于「占线程等待自己的子任务」的坏形态：inline_waits 计数 +1
    // （仍走同一路径；测试用它证明计数器有效）。
    // 内联策略生效时，本线程在等待期间内联执行就绪的单块节点（不等待任何子任务）。
    mylib::result<std::vector<Tensor>> run_frame(const std::vector<Tensor>& inputs);

    // 异步提交：返回帧序号（≥1）；失败给 V3R 前缀错误。**不内联执行**（保持提交即返回）。
    mylib::result<std::uint64_t> submit(const std::vector<Tensor>& inputs);

    // 按交付策略取走一个已完成帧；无结果返回 nullopt（不等待结果）。
    // 注意：内联策略生效时，本调用会先执行就绪的内联节点（推进而非等待）。
    std::optional<Delivery> try_take();
    // 按交付策略取走一个已完成帧；最多等待 timeout（驱动调度循环，含内联执行）。
    std::optional<Delivery> wait_take(std::chrono::milliseconds timeout);

    std::size_t inflight() const;
    SessionStats stats() const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace AI::neural_network::v3::run
