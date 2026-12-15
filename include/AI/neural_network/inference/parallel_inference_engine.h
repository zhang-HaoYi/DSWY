// parallel_inference_engine.h - 并行推理引擎（V2：单引擎内多帧流水线）
//
// 功能：
// - 实现 IInferenceEngine 全部契约（前向 / DAG / 统一 predict / 权重 / 设备 / 后处理）。
// - **单引擎 + 单套算子对象 + 单份只读权重**（方案 C5）：DAG 只构建一次，算子对象与
//   权重不按帧复制——复制算子会连 `Parameter`（按值持 Tensor）一起复制。
// - **每帧独立的路由与执行状态**：每帧一个 `runtime::TensorRouter` + 一份依赖计数 /
//   就绪队列 / 完成计数（现有 `RuntimeScheduler` 的 st_ 无锁、`TensorRouter` 是裸
//   std::map 且入口无条件 clear()，多帧共用必互踩 ⇒ 两者都不共用）。
// - **帧间流水线**：多帧可同时在引擎内推进（帧 N 的算子与帧 N+1 的算子重叠执行），
//   重叠来自相机取帧节奏，不另造人为错位。
// - **帧内 inter-op**：DAG 内互不依赖的节点由驱动线程投到**既有**全局
//   `runtime::thread_pool`（**绝不 init**：进程内只能 init 一次），驱动线程自己也
//   内联执行一个就绪节点（work-sharing）。
// - **每算子使用守卫**：算子 `forward` 期间独占一把互斥量——前向结果级缓存
//   （`gpu_input_cache_` / `gpu_output_cache_` / `cached_input_` / `cached_col_` /
//   `gpu_weight_cache_`）不能被另一帧踩踏。
// - **输出以句柄交接**：节点输出在守卫内交接给本帧 router（CPU 为 Tensor 值拷贝，
//   GPU 为 `gpu::ComputeOutput` 持 `shared_ptr<rhi::buffer>` 引用计数）⇒ 守卫释放后
//   另一帧覆写算子成员缓存不会破坏已交接的数据。
// - **算子内并行第一步**：DAG 节点声明 `num_subtasks`（dag_builder 的
//   `BuildOptions::declare_intraop_subtasks`），帧执行器把它作为线程局部 intra-op
//   提示传给算子内 GEMM（`core::intraop_subtask_scope` → `gemm()` → `gemm_mt`），
//   分块按 M 行块、累加顺序固定 ⇒ 与单线程**逐位一致**（C3 的落地依据）。
//
// 能力边界（**显式退化，不静默降级**，全部进 `Stats` 并在日志里各报一次）：
// - 驱动线程是池任务（`runtime::in_pool_task()`）或池未初始化 ⇒ 本帧帧内 inter-op
//   退化为串行（`interop_degraded_frames`），绝不嵌套「提交+等待」（死锁防护）。
// - 设备=RHI：**T5 后**帧级串行只保留在 GL 后端（`serial_frames` 仅 GL 累计，
//   上下文线程亲和 + 并发正确性未验）；DX12 由 T5 多槽批提交 + 按帧 fence 解除——
//   每帧 acquire 一个 compute_shader 帧槽、帧内一次 begin_batch→end_batch_submit、
//   DetectHead 多输入 get_as_cpu_multi 合并读回、缓冲池按在途帧 epoch 回收。
// - GL 后端不适用（上下文线程亲和）；工厂/调用方应在 GL 下选择 V1（T6 接线）。
//
// 设计约束：
// - 配置（build_dag / load / set_postprocess_config / set_training / set_device）
//   必须在帧在飞前完成；运行期只调 predict/forward_dag。
// - 解码仍留在**调用线程**（方案 C1：V2 不改解码位置）。
// - 禁止拷贝/移动；析构前调用方必须已停止一切 predict（帧在飞时析构是未定义行为）。
// - 零新增第三方依赖；不二次 init 线程池。

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "AI/neural_network/inference/i_inference_engine.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/compute/compute_device.h"

namespace AI::neural_network {

// 前向声明必须留在 `inference` **之外**：若写进 `inference`，会创造出
// `inference::core` 这个不存在的命名空间并**遮蔽** `AI::neural_network::core`
// ⇒ 本文件里所有 `core::` 引用（intraop_subtask_scope / aligned_vector / ...）全部失配。
namespace core { struct intraop_quota_ledger; }

namespace inference {

// 并行推理引擎（V2）
class ParallelInferenceEngine : public IInferenceEngine {
public:
    // 构建选项
    struct Options {
        // 同时可在引擎内推进的帧数上限（帧间流水线深度）。
        // T2 起缺省 3：与真实在途（AsyncParallelEngine::Options::max_inflight，缺省 3，
        // async_parallel_engine.h:77）对齐。旧缺省 4 是「声明 4 实际 3」——demo 的
        // DemoAsyncLayer 对 V2 不传 Options（走缺省）、而在途层用 AsyncParallelEngine
        // 的缺省 3 ⇒ 引擎侧声明 4 而真帧数恒 3，多出的 1 份声明在「宽度 = hw / 帧数」
        // 的旧式下是恒定的 8 核浪费（32/4=8 而非 32/3≈10）；在 T2 的新式（宽度取物理
        // 并行度）下它影响的是帧级并发门与 RHI 帧槽请求数，同样没有理由比真实在途大。
        // 直接调用方若确实要多帧，显式传更大的值即可（本缺省只对「不传」生效）。
        size_t max_concurrent_frames = 3;
        // 算子内并行宽度（每帧声明的子任务数上限）。
        // 0 = 自动 = **物理并行度**（优先 thread_pool 的 core_threads，池未初始化时退化到
        // std::thread::hardware_concurrency()）。
        // T2 起与在途帧数**解耦**：不再除以 max_concurrent_frames。声明宽、实际块数由
        // intraop_scheduler 的负载预算按「池线程数 − 有效负载，再除以在途帧数」动态收缩
        // （见 core/intraop_scheduler.cpp 的 decide_intraop ③ 与头文件的预算式）。
        size_t intraop_subtasks = 0;
        // 帧内 inter-op 开关（缺省开）。关闭即整帧串行（诊断/对照用），并计入退化统计。
        bool enable_interop = true;
        // ── T8 / S1-b：算子内 continuation（缺省 **false** 灰度）──
        // 开启后，**叶子 conv2d 节点**改走 `Conv2dOperator::begin_forward_async` +
        // `run_intraop_blocks_async`：驱动线程只提交块、不干活、不等待，最后一块在池线程
        // 上触发 `finish` + `complete_node_` 推进 DAG。目的是消除帧驱动线程上的「等块」
        // 时间，从而消除「先到帧一次吃掉全部块额度、后到帧整帧单线程」的饥饿链。
        //
        // 为什么缺省关（灰度）：
        //   · 它是**帧驱动线程**形态的改造，只有「驱动线程不是池任务」时才成立
        //     （`!runtime::in_pool_task()`，见 S1 启用判据），而 bench 的 V1 臂正在池任务里；
        //   · **C1** 要求 V1 位级不变：V1 不传本 Option ⇒ 结构上关，且本 Option 只影响
        //     V2 的 `parallel_inference_engine.cpp`，`inference_engine.cpp` 零 diff。
        // 打开后的启用判据（全部满足才异步，缺一不可）：
        //   enable_intraop_continuation && !runtime::in_pool_task()
        //   && device_ == CPU && deps.size() == 1 && 算子是 Conv2dOperator
        bool enable_intraop_continuation = false;
    };

    // 统计快照（任意线程可读；原子快照语义）
    struct Stats {
        // ── 帧级 ──
        uint64_t frames = 0;                  ///< 进入引擎的帧数（forward_dag/predict）
        uint64_t frames_failed = 0;           ///< 失败帧数
        size_t peak_concurrent_frames = 0;    ///< 同时在引擎内推进的帧数峰值
        size_t max_concurrent_frames = 0;     ///< 配置的帧并发上限
        // ── 节点级（帧内 inter-op） ──
        uint64_t node_executions = 0;         ///< 节点执行总次数
        uint64_t interop_node_tasks = 0;      ///< 真正投到全局线程池的节点任务数
        uint64_t inline_node_executions = 0;  ///< 驱动线程内联执行的节点数
        size_t peak_nodes_in_flight = 0;      ///< 引擎内同时执行的节点数峰值（>1 即 inter-op 生效）
        // ── 守卫与句柄交接 ──
        uint64_t guard_contentions = 0;       ///< 算子守卫被占、本帧等待的次数
        uint64_t gpu_handoffs = 0;            ///< 以 shared_ptr<rhi::buffer> 句柄交接的 GPU 输出次数
        // ── 显式退化（诚实报告，不静默） ──
        uint64_t interop_degraded_frames = 0; ///< 帧内 inter-op 退化为串行的帧数（池任务/池未就绪/开关关闭）
        uint64_t intraop_degraded_nodes = 0;  ///< 算子内并行因池任务上下文而回落的节点数
        uint64_t serial_frames = 0;           ///< 因帧级串行而串行执行的帧数（T5 后仅 GL 后端累计，DX12 恒 0）
        // ── T8 / S1-b：continuation ──
        uint64_t continuation_nodes = 0;        ///< 真正走 asynchronous continuation 的节点数
        uint64_t continuation_blocks = 0;       ///< 经 continuation 提交的算子内块总数
        uint64_t continuation_fallbacks = 0;    ///< 判据满足但提交退同步（拿不到额度/池不可用）的次数
        uint64_t continuation_inline = 0;       ///< 提交失败后内联补跑的块数（F3 防线 3 的证据）
        uint64_t continuation_watchdog = 0;     ///< watchdog 触发次数（非 0 ⇒ 曾有挂起被诊断出来）
        // ── 配置 ──
        size_t intraop_subtasks = 0;          ///< 生效的算子内并行宽度（声明上限）
        size_t max_inflight_hint = 0;         ///< = max_concurrent_frames（便于与 AsyncParallelEngine 对齐）
    };

    explicit ParallelInferenceEngine(Options opts = {});

    // 线性链模式（与 V1 构造签名对齐）：create + setup 指定算子链。
    // V2 的线性链没有 DAG 分支可并行 ⇒ 逐算子串行（语义与 V1 相同），
    // 仅为契约完整性保留；并行收益只出现在 DAG 模式。
    explicit ParallelInferenceEngine(const std::vector<OperatorConfig>& ops, Options opts = {});

    ~ParallelInferenceEngine() override;

    ParallelInferenceEngine(const ParallelInferenceEngine&) = delete;
    ParallelInferenceEngine& operator=(const ParallelInferenceEngine&) = delete;
    ParallelInferenceEngine(ParallelInferenceEngine&&) = delete;
    ParallelInferenceEngine& operator=(ParallelInferenceEngine&&) = delete;

    // ─── IInferenceEngine 契约 ───

    mylib::result<Tensor> forward(const Tensor& input) override;
    mylib::result<std::vector<Tensor>> forward_batch(
        const std::vector<Tensor>& inputs) override;
    mylib::result<PostResult> postprocess(const Tensor& output) override;
    mylib::result<void> save(const std::string& path) const override;
    mylib::result<void> load(const std::string& path) override;
    const std::vector<std::shared_ptr<OperatorBase>>& operators() const override;
    void set_training(bool training) override;
    void set_device(compute::compute_device d) override;
    compute::compute_device device() const override { return device_; }
    mylib::result<void> build_dag(const NetworkConfig& config) override;
    mylib::result<std::vector<Tensor>> forward_dag(
        const std::vector<Tensor>& inputs) override;
    mylib::result<std::vector<Detection>> detect(
        const std::vector<Tensor>& inputs,
        const NMSConfig& nms_cfg) override;
    void set_postprocess_config(const PostProcessConfig& config) override;
    const PostProcessConfig& postprocess_config() const override { return post_config_; }
    mylib::result<InferenceResult> predict(const Tensor& input) override;
    mylib::result<InferenceResult> predict_batch(const std::vector<Tensor>& inputs) override;

    // 并发能力：每帧独立 router + 每算子守卫 ⇒ 同引擎多线程 predict 安全。
    // 是否真并行由设备/池上下文决定，并如实进 Stats（RHI 下帧级串行）。
    bool supports_concurrent_predict() const override { return true; }

    // 帧内 inter-op 需要非池驱动线程（见 i_inference_engine.h 的说明与手册 §4）
    bool requires_dedicated_driver_thread() const override { return true; }

    // ─── 观测面 ───

    Stats stats() const;
    const Options& options() const { return opts_; }
    // 实际生效的算子内并行宽度（Options::intraop_subtasks==0 时由硬件并发推导）
    size_t intraop_subtasks() const { return intraop_subtasks_; }
    // 是否已构建 DAG / 是否处于线性链模式
    bool built() const { return dag_ != nullptr; }
    bool linear_mode() const { return !ops_.empty(); }

private:
    // 帧执行状态（定义在 .cpp，避免头文件引入 runtime 细节）
    struct FrameState;

    // 单帧执行：建帧内状态 → 依赖驱动 → 收集输出（与 V1 同序）
    // @param out_detect_deps 可选：收集本帧第一张 detect_head 的各尺度输入张量
    //        （供 detect() 填 feat_h/w；避免为取元数据再跑一帧）
    mylib::result<std::vector<Tensor>> run_frame_(
        const std::vector<Tensor>& inputs,
        std::vector<Tensor>* out_detect_deps = nullptr);
    // 执行一个节点的前向并把输出交接进本帧 router（每算子守卫在此持有）
    // @param async_started  非空时：节点改走 continuation（只提交块、不等待）则置 true，
    //        此时**不得**由调用方记账（完成记账由最后一块的 on_complete 负责）。
    // @param gpu_frame_slot RHI 帧槽（CPU 路径传 -1 = 不切换 TLS）
    // @param frame_keep     帧的持有者（continuation 的 on_complete 要延后到块跑完，
    //        必须由它保活 FrameState；同步路径可传空）
    mylib::result<void> run_node_(FrameState& frame, int idx,
                                  bool* async_started = nullptr, int gpu_frame_slot = -1,
                                  std::shared_ptr<FrameState> frame_keep = nullptr);
    // 节点收尾：记完成、派生就绪下游、失败则作废未开始节点（池任务与内联共用）
    // @param executed     true = 节点已在别处算完（continuation 的 on_complete），本函数
    //                     只做记账；false = 本函数自己调 run_node_ 算完。
    // @param precomputed  executed==true 时携带那次计算的结果。
    // @param async_started executed==false 时的出口：节点是否被交给 continuation。
    void complete_node_(const std::shared_ptr<FrameState>& frame, int idx,
                        bool executed = false,
                        const mylib::result<void>& precomputed = {},
                        bool* async_started = nullptr);
    // 带配置的批量预测（predict_batch / detect 共用；与 V1 同构）
    mylib::result<InferenceResult> predict_batch_with_config_(
        const std::vector<Tensor>& inputs, const PostProcessConfig& config);
    // 把 device_ 下发给 GPU 算子（构建/改设备时，单线程上下文内调用）
    void apply_device_to_operators_();

    Options opts_;
    PostProcessConfig post_config_;
    compute::compute_device device_ = compute::compute_device::CPU;

    // 线性链模式（与 V1 同名语义；DAG 模式为空）
    std::vector<std::shared_ptr<OperatorBase>> ops_;

    struct DAGState;
    std::unique_ptr<DAGState> dag_;

    // 每算子使用守卫（vector<mutex> 不可拷贝/移动 ⇒ unique_ptr 逐元素）
    std::vector<std::unique_ptr<std::mutex>> op_guards_;
    // 每节点声明的算子内并行宽度（来自 DAGNode::num_subtasks；0/1 = 单线程）
    std::vector<int> declared_subtasks_;

    // ── T8 / S1-b 修复轮：continuation 额度的**实例级账本** ──
    // 为什么需要（用户裁定：算子内多线程能力属于引擎，不属于配置）：
    //   `g_cont_inflight` / `g_parallel_sections` 是**进程级**全局量（池是进程里唯一的
    //   物理资源，C6 总量闸只有全局才拦得住）；而 `node idx` 是**每份 NetworkConfig /
    //   每份 DAG 各自的局部编号**。引擎可被重新构造、demo 可切模型 ⇒ 若额度只记在全局，
    //   切换配置会出现 ① 旧配置残留不归还 ⇒ 新配置 `room≈0` ⇒ 永不授予；② 归还按 idx
    //   回查 ⇒ 命中新配置里同名下标的另一个节点。
    // 本账本把「一次授予」的寿命绑到**本实例**：授予时同一次成功里记账、归还时只读块组
    // 凭据并同步结清本实例；析构时把余额从全局计数器结清并记诊断（`_war` + 计数）。
    // 作用域 = 本引擎对象；块组以 shared_ptr 共享持有 ⇒ 块活得比引擎久也不悬空。
    // **不跨实例共享 ⇒ 不串味**（任何一次归还都只减「它自己那次授予」）。
    std::shared_ptr<core::intraop_quota_ledger> quota_ledger_;

    // 帧级并发门（超过 max_concurrent_frames 则阻塞，形成背压）
    mutable std::mutex frame_m_;
    std::condition_variable frame_cv_;
    // 在引擎内推进的帧数（含正在跑 run_frame_ 的自己）。原子：T4c 的帧上下文注入要在
    // **不取 frame_m_** 的情况下读它（驱动循环已持 frame->m，不能在锁内再套 frame_m_
    // ⇒ 新增锁序面）；增减点仍全部在 frame_m_ 保护下，语义不变。
    std::atomic<size_t> active_frames_{0};
    // RHI 帧级串行门（T5 前的诚实退化：RHI 下逐算子 submit_and_wait 不能多帧交错）
    std::mutex frame_serial_m_;

    size_t intraop_subtasks_ = 1;

    // 统计（原子；快照见 stats()）
    mutable std::atomic<uint64_t> stat_frames_{0};
    mutable std::atomic<uint64_t> stat_frames_failed_{0};
    std::atomic<size_t> stat_peak_frames_{0};
    std::atomic<uint64_t> stat_node_executions_{0};
    std::atomic<uint64_t> stat_interop_tasks_{0};
    std::atomic<uint64_t> stat_inline_nodes_{0};
    std::atomic<size_t> stat_nodes_in_flight_{0};
    std::atomic<size_t> stat_peak_nodes_{0};
    std::atomic<uint64_t> stat_guard_contentions_{0};
    std::atomic<uint64_t> stat_gpu_handoffs_{0};
    std::atomic<uint64_t> stat_interop_degraded_frames_{0};
    std::atomic<uint64_t> stat_intraop_degraded_nodes_{0};
    std::atomic<uint64_t> stat_serial_frames_{0};
    // T8 / S1-b：continuation 观测
    std::atomic<uint64_t> stat_continuation_nodes_{0};
    std::atomic<uint64_t> stat_continuation_blocks_{0};
    std::atomic<uint64_t> stat_continuation_fallbacks_{0};
    std::atomic<uint64_t> stat_continuation_inline_{0};
    std::atomic<uint64_t> stat_continuation_watchdog_{0};
};

} // namespace inference
} // namespace AI::neural_network
