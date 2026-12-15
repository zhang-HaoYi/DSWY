// parallel_inference_engine.cpp - 并行推理引擎（V2）实现
//
// 实现要点（详细设计见开发手册 inference/parallel_inference_engine.md）：
// - DAG 只构建一次：单套算子对象 + 单份只读权重（C5），算子不按帧复制。
// - 每帧独立执行状态：FrameState 自带 TensorRouter / 依赖计数 / 就绪队列 / 完成计数；
//   不共用 DAGBuildResult::router（裸 map、入口 clear()）与 RuntimeScheduler::st_（无锁）。
// - 帧内 inter-op：驱动线程把「除自己以外」的就绪节点 fire-and-forget 投到既有
//   runtime::thread_pool（绝不 init），自己内联执行一个就绪节点（work-sharing）。
//   驱动线程必须不是池任务（否则嵌套「提交+等待」触发死锁防护）——由
//   IInferenceEngine::requires_dedicated_driver_thread() 声明、AsyncParallelEngine 落实；
//   万一仍在池任务里（直接调用方），本帧帧内 inter-op 显式退化为串行并计数。
// - 每算子守卫：节点执行全程持该算子互斥量（含 forward + 输出交接），
//   前向结果级缓存（gpu_input_cache_ / gpu_output_cache_ / cached_input_ / cached_col_ /
//   gpu_weight_cache_）不会被另一帧踩踏；输出在守卫内交接进本帧 router
//   （CPU：Tensor 值拷贝；GPU：ComputeOutput 持 shared_ptr<rhi::buffer>，引用计数保活），
//   守卫释放后另一帧覆写算子成员缓存也不会破坏已交接数据。
// - 算子内并行：节点声明的 num_subtasks 作为线程局部 intra-op 提示包住该节点 forward，
//   core::gemm() 据此改走 gemm_mt（按 M 行块、累加顺序固定 ⇒ 与单线程逐位一致）。
//   池任务上下文内 gemm_mt 自行回落单线程（嵌套防过载），本类计入 intraop_degraded_nodes。
// - 显式退化（T5 后收窄）：设备=RHI(GL 后端) 时**帧级串行**（GL 单上下文线程亲和，
//   并发正确性未验，T6 挂起）；DX12 后端已由 T5 多槽批提交 + 按帧 fence 解除帧级串行
//   （serial_frames 只在 GL 串行时累计，DX12 恒 0）。池未就绪/池任务上下文下帧内
//   inter-op 串行；池拒绝提交时节点内联兜底。全部进 Stats + 各报一次日志，不静默降级。
// - T5：RHI(DX12) 帧入口 acquire 一个 compute_shader 多帧槽 → 本帧一次
//   begin_batch→end_batch_submit（每帧一次批提交+批尾等待，而非逐算子 submit_and_wait），
//   帧内 inter-op 各线程经 TLS 槽绑定录到同一帧槽；DetectHead 多输入改 get_as_cpu_multi
//   合并读回（顺序=录制→end 批→再读回）；帧出口释放槽并收口缓冲池在途帧 epoch。

#include "AI/neural_network/inference/parallel_inference_engine.h"
#include "AI/neural_network/inference/post_processor.h"

// 注意：operator_registry.h 必须在 dag_builder.h 之前包含（命名空间冲突）
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/versioning/checkpoint_io.h"

#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"

#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/core/gemm.h"          // intra-op 提示（intraop_subtask_scope）
// T4c：帧上下文注入（intraop_frame_context_scope）——把「在途帧数 + 本轮就绪节点数」
// 告诉算子内并行宽度决策器（core/intraop_scheduler.h）
#include "AI/neural_network/core/intraop_scheduler.h"
// T8 / S1-b：算子内 continuation（叶子 conv2d 的异步块执行）
#include "AI/neural_network/core/intraop_continuation.h"
#include "AI/neural_network/compute/dispatcher_slot_scope.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
// T5：RHI 多槽批提交（compute_context 访问调度器/缓冲池；buffer_pool 在途帧 epoch）
#include "AI/neural_network/compute/compute_context.h"
#include "rhi/buffer_pool.h"

#include "runtime/thread_pool.hpp"
#include "message/print.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <map>
#include <set>
#include <thread>

namespace AI::neural_network::inference {

namespace {

// 依据配置配置具体算子（与 V1 同名助手同源：setup 不在 OperatorBase 接口中）
mylib::result<void> configure_operator(const std::shared_ptr<OperatorBase>& op,
                                       const OperatorConfig& cfg) {
    if (auto* d = dynamic_cast<operators::DenseOperator*>(op.get())) return d->setup(cfg);
    if (auto* c = dynamic_cast<operators::Conv2dOperator*>(op.get())) return c->setup(cfg);
    if (auto* b = dynamic_cast<operators::BatchNormOperator*>(op.get())) return b->setup(cfg);
    if (auto* s = dynamic_cast<operators::SiluOperator*>(op.get())) {
        (void)s;
        return mylib::result<void>::success();
    }
    if (auto* u = dynamic_cast<operators::UpsampleOperator*>(op.get())) {
        (void)u;
        return mylib::result<void>::success();
    }
    if (auto* co = dynamic_cast<operators::ConcatOperator*>(op.get())) {
        (void)co;
        return mylib::result<void>::success();
    }
    if (auto* c2 = dynamic_cast<operators::C2fOperator*>(op.get())) return c2->setup(cfg);
    if (auto* sp = dynamic_cast<operators::SPPFOperator*>(op.get())) return sp->setup(cfg);
    if (auto* dh = dynamic_cast<operators::DetectHeadOperator*>(op.get())) return dh->setup(cfg);
    return mylib::result<void>::success();
}

// 依据 V1 的排序规则算前置列表（input_index 升序，-1 排最后，stable）
// 与 InferenceEngine::execute_dag_forward_ 的 indexed_deps 排序逐条一致 ⇒ 执行语义一致。
std::vector<std::pair<int, std::string>> ordered_deps(
    const std::string& name, const std::vector<Connection>& connections) {
    std::vector<std::pair<int, std::string>> indexed_deps;
    for (const auto& conn : connections) {
        if (conn.to == name) indexed_deps.emplace_back(conn.input_index, conn.from);
    }
    std::stable_sort(indexed_deps.begin(), indexed_deps.end(),
        [](const auto& a, const auto& b) {
            if (a.first == -1 && b.first == -1) return false;
            if (a.first == -1) return false;
            if (b.first == -1) return true;
            return a.first < b.first;
        });
    return indexed_deps;
}

// ── T5：compute_shader 帧槽 TLS 作用域 —— **T8/S1-b 起提升为公共头** ──
// 原为这里的匿名命名空间局部件；continuation 的算子内块任务同样跑在池线程上、需要同一
// 套绑定语义 ⇒ 移到 `compute/dispatcher_slot_scope.h`，避免第二份实现漂移。
// 语义与 T5 版逐字一致（slot<0 = 不切换，析构恒还原）。
using compute::dispatcher_slot_scope;

// ── T5：帧级 GPU 作用域（DX12）──
// 帧入口：acquire 槽 + TLS 绑定 + 缓冲池在途帧 epoch_begin + begin_batch（每帧一次批）；
// 析构逆序收口：end_batch（早退/失败兜底）→ epoch_end → release_frame_slot → 还原 TLS。
// 声明在 FrameState 之前 ⇒ 析构在 FrameState 之后（先放本帧句柄、后退 epoch/槽）。
struct frame_gpu_scope {
    rhi::compute_shader_dispatcher* disp = nullptr;
    std::shared_ptr<rhi::buffer_pool> pool;
    int slot = -1;
    int prev_slot = 0;
    uint64_t epoch = 0;
    bool batch_open = false;

    // 槽 + TLS 绑定（epoch/batch 由调用方在绑定成功后继续初始化）
    void init(rhi::compute_shader_dispatcher* d, std::shared_ptr<rhi::buffer_pool> p) {
        disp = d;
        pool = std::move(p);
        if (!disp) return;
        prev_slot = rhi::compute_shader_dispatcher::current_slot();
        slot = disp->acquire_frame_slot();
        rhi::compute_shader_dispatcher::set_current_slot(slot);
    }

    ~frame_gpu_scope() {
        if (disp && batch_open) {
            // 早退/异常兜底：仍开着的批在此提交收口（正常路径已关 ⇒ 空转免费）
            disp->end_batch_submit();
        }
        if (pool && epoch != 0) pool->epoch_end(epoch);
        if (disp && slot >= 0) {
            disp->release_frame_slot(slot);
            rhi::compute_shader_dispatcher::set_current_slot(prev_slot);
        }
    }
    frame_gpu_scope() = default;
    frame_gpu_scope(const frame_gpu_scope&) = delete;
    frame_gpu_scope& operator=(const frame_gpu_scope&) = delete;
};

} // namespace

// ==============================================================================
// DAGState：单套算子 + 单份权重 + 每帧复用的静态拓扑信息
// ==============================================================================
struct ParallelInferenceEngine::DAGState {
    std::unique_ptr<runtime::DAGBuildResult> dag;  // 单套算子对象与权重（不按帧复制）
    NetworkConfig config;
    size_t node_count = 0;
    std::vector<std::vector<int>> deps;          // 每节点前置索引（V1 同序）
    std::vector<std::vector<int>> dependents;    // 反向依赖
    std::vector<int> sources;                    // 无入边节点索引（拓扑序）
};

// ==============================================================================
// FrameState：**每帧独立**的路由与执行状态（不与其它帧共享任何可变状态）
// ==============================================================================
struct ParallelInferenceEngine::FrameState {
    runtime::TensorRouter router;                // 本帧中间张量路由（每帧独立实例）
    std::vector<int> pending_deps;               // 未满足前置数
    std::vector<std::vector<int>> dependents;    // 反向依赖
    std::vector<char> started;                   // 已派发（含已完成）
    std::vector<char> done;                      // 已完成
    std::deque<int> ready;                       // 就绪节点 FIFO
    std::mutex m;                                // 保护下列可变状态
    std::condition_variable cv;                  // 就绪/完成唤醒
    int outstanding = 0;                         // 未完成节点数（归零 ⇒ 本帧结束）
    bool failed = false;
    std::string error;
    // ── 帧内 router 互斥（修复轮 v2-core-race-fix，问题 1）──────────────────
    // 「每帧独立 router」只解决**跨帧**互踩，解决不了**帧内** inter-op：同一帧的多个
    // 就绪节点会在不同线程上并发执行（驱动线程内联 1 个 + 池任务若干），
    // 而 TensorRouter 是两个裸 std::map。并发 `store`/`store_compute`（插入会改红黑树
    // 结构与再平衡）与并发 `find`（get/has/get_as_cpu/get_compute）同时发生即数据竞争
    // ⇒ 未定义行为（潜伏型：实测连跑不崩，但 UB 不能靠「不可复现」判绿）。
    // 故本帧 router 的**每一次**访问（读与写）都必须在 router_m 内做。
    //
    // 锁序（全局唯一，不许反向）：
    //     op_guards_[i]（算子守卫）　→　router_m（本帧路由）
    // 即：先取算子守卫、再取本帧路由锁；任何路径都不得「先持 router_m 再取算子守卫」。
    // 由于守卫是**每节点**一把（单套算子对象，一算子一节点），同一帧内两个线程各持
    // 不同的守卫，最多在 router_m 上短暂排队，不构成环 ⇒ 无死锁。
    // router_m 与 frame->m（帧状态锁）**从不嵌套**：节点执行只持 router_m，
    // complete_node_/驱动循环只持 frame->m，没有「同时持两把」的区间。
    // 代价：CPU 路径上是 map 查找 + 张量值拷贝（微秒级）；GPU 路径的 get_as_cpu 下载
    // 也在锁内（下载路径内部有 compute_context 自己的锁，不会回取 router_m），
    // 而 RHI 下帧级已被 frame_serial_m_ 串行（T5 前），故不额外损失并行度。
    std::mutex router_m;
};

// ==============================================================================
// 构造 / 析构
// ==============================================================================

ParallelInferenceEngine::ParallelInferenceEngine(Options opts) : opts_(opts) {
    // T8 / S1-b 修复轮：continuation 额度账本（实例级；见头文件 quota_ledger_）
    quota_ledger_ = std::make_shared<core::intraop_quota_ledger>();
    if (opts_.max_concurrent_frames == 0) opts_.max_concurrent_frames = 1;
    if (opts_.intraop_subtasks == 0) {
        // ── T2：宽度解耦。宽度取**物理并行度**，不再除以 max_concurrent_frames ──
        // 旧式 `hw / max_concurrent_frames`（32/4 = 8）把「每帧声明的算子内宽度」与
        // 「同时在途的帧数」静态耦合在一起 ⇒ 每帧被永久砍到 1/4 宽度，无论实际有几个
        // 帧在飞。窄了 4 倍的直接后果是单帧前向变慢（方案 §2 基线：V1 ≈355ms 对
        // V2 ≈700~1200ms），而帧级并行度两者本来就相同，于是 V2 反而比 V1 慢。
        //
        // 解耦后的分工：
        //   · 这里只声明**上限**（物理并行度）；「一行代码能占几条线程」交给
        //     intraop_scheduler 的负载预算按在途帧数动态收缩（见决定器 ③ 与 T2 的
        //     超订防线）。声明得宽 + 预算收得紧，比静态砍窄更接近最优。
        //   · 物理并行度优先取 thread_pool 的实际 core_threads（池是本进程真正能跑起来
        //     的线程数；demo/bench 都是 pool.init() 缺省 = hardware_concurrency()），
        //     池未初始化时才退化到 std::thread::hardware_concurrency()。选 core_threads
        //     的理由：声明值经 build_dag → 节点 num_subtasks → 算子内 hint 一路传下去，
        //     最终消费它的是池；与实际池线程数对齐才不会被池截断或反过来超订。
        size_t par = 0;
        {
            auto& pool = ::runtime::get_pool();
            if (pool.is_initialized()) par = pool.core_threads();
        }
        if (par == 0) par = std::thread::hardware_concurrency();
        if (par == 0) par = 1;
        intraop_subtasks_ = par;
    } else {
        intraop_subtasks_ = opts_.intraop_subtasks;
    }
    print(MES::_inf,
          "<ParallelInferenceEngine> V2 就绪：帧并发上限={}，算子内并行宽度={}（T2：取物理并行度，"
          "实际块数由负载预算按在途帧数收缩），帧内 inter-op={}",
          opts_.max_concurrent_frames, intraop_subtasks_,
          opts_.enable_interop ? "启用" : "关闭");
}

ParallelInferenceEngine::ParallelInferenceEngine(const std::vector<OperatorConfig>& cfgs,
                                                 Options opts)
    : ParallelInferenceEngine(opts) {
    // 线性链模式：create + setup，权重保持分配初值（可复现），可被 load() 覆盖
    for (const auto& cfg : cfgs) {
        auto created = registry::OperatorRegistry::create(cfg.type);
        if (!created.ok()) continue;
        auto op = created.value();
        if (configure_operator(op, cfg).ok()) ops_.push_back(std::move(op));
    }
}

ParallelInferenceEngine::~ParallelInferenceEngine() {
    // T8 / S1-b 修复轮：额度寿命闭合（跨配置不串味）。
    // 正常路径下每次授予都在 `on_complete` 的 finish 之后归还 ⇒ 账本恒为空 ⇒ 本调用
    // 无副作用。若仍有残留（违反「收妥方归还」的路径，或调用方在帧在飞时析构 ——
    // 那本身已是未定义行为），这里把余额从**进程级**计数器结清并记一条 `_war`，
    // 绝不让它带进下一个配置（否则新配置一上来 `room≈0` ⇒ 永不授予）。
    if (quota_ledger_) {
        core::close_intraop_quota_ledger(quota_ledger_);
        quota_ledger_.reset();
    }
}

// ==============================================================================
// 设备下发（单线程上下文：build_dag / 改设备时）
// ==============================================================================

void ParallelInferenceEngine::apply_device_to_operators_() {
    auto apply = [this](std::vector<std::shared_ptr<OperatorBase>>& list) {
        for (auto& op : list) {
            if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get())) {
                gop->set_compute_device(device_);
            }
        }
    };
    apply(ops_);
    if (dag_ && dag_->dag) apply(dag_->dag->operators);
}

// ==============================================================================
// DAG 构建：单套算子 + 静态拓扑预计算
// ==============================================================================

mylib::result<void> ParallelInferenceEngine::build_dag(const NetworkConfig& config) {
    if (!ops_.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "ParallelInferenceEngine::build_dag: 线性链模式的引擎不能再构建 DAG");
    }

    // T4a：让节点声明 num_subtasks（算子内并行宽度上限）；V1 走缺省不声明
    runtime::DAGBuilder::BuildOptions bopts;
    bopts.declare_intraop_subtasks = true;
    bopts.intraop_subtask_cap = intraop_subtasks_;

    auto built = runtime::DAGBuilder::build(config, bopts);
    if (!built.ok()) {
        return mylib::result<void>::failure(
            built.error(), "ParallelInferenceEngine::build_dag: " + built.message());
    }

    auto state = std::make_unique<DAGState>();
    state->dag = std::move(built.value());
    state->config = config;
    state->node_count = state->dag->operators.size();

    const auto& names = state->dag->operator_names;
    const auto& connections = state->dag->connections;

    // 名称 → 拓扑索引
    std::map<std::string, int> name_to_index;
    for (int i = 0; i < static_cast<int>(names.size()); ++i) name_to_index[names[i]] = i;

    // 每节点前置索引（V1 同序）
    state->deps.assign(state->node_count, {});
    state->dependents.assign(state->node_count, {});
    for (size_t i = 0; i < names.size(); ++i) {
        for (const auto& [idx, from] : ordered_deps(names[i], connections)) {
            (void)idx;
            auto it = name_to_index.find(from);
            if (it == name_to_index.end()) continue;  // 虚拟 input 节点：不在算子表内
            state->deps[i].push_back(it->second);
            state->dependents[static_cast<size_t>(it->second)].push_back(static_cast<int>(i));
        }
    }

    // 源算子（无入边），按拓扑序（与 V1 的 source_names 同序）
    {
        std::set<std::string> has_incoming;
        for (const auto& conn : connections) has_incoming.insert(conn.to);
        for (size_t i = 0; i < names.size(); ++i) {
            if (has_incoming.find(names[i]) == has_incoming.end()) {
                state->sources.push_back(static_cast<int>(i));
            }
        }
    }

    // 每算子守卫（单套算子对象 ⇒ 一算子一把锁）
    op_guards_.clear();
    op_guards_.reserve(state->node_count);
    for (size_t i = 0; i < state->node_count; ++i) {
        op_guards_.push_back(std::make_unique<std::mutex>());
    }

    // 节点声明的算子内并行宽度（DAGNode::num_subtasks；未声明时为 0 ⇒ 单线程）
    declared_subtasks_.assign(state->node_count, 0);
    for (size_t i = 0; i < state->node_count; ++i) {
        auto node = state->dag->scheduler ? state->dag->scheduler->node(static_cast<int>(i))
                                          : nullptr;
        if (node) declared_subtasks_[i] = node->num_subtasks();
    }

    dag_ = std::move(state);
    apply_device_to_operators_();
    // T5：帧数可配 ≥ max_inflight（设备在 build 后才设的情况由 set_device 再请求一次）
    if (device_ == compute::compute_device::RHI) {
        (void)compute::compute_context::instance().request_frame_count(
            static_cast<unsigned>(opts_.max_concurrent_frames));
    }

    print(MES::_inf,
          "<ParallelInferenceEngine> DAG 构建完成：{} 个节点、{} 个源、算子内并行宽度上限={}",
          dag_->node_count, dag_->sources.size(), intraop_subtasks_);
    return mylib::result<void>::success();
}

// ==============================================================================
// 单节点执行（每算子守卫 + intra-op 提示 + 输出句柄交接）
//
// 与 V1 InferenceEngine::execute_dag_forward_ 的节点体**成对同构**（同样的
// get/get_as_cpu/store/store_compute 顺序、同样的 GPU→CPU 回退判据）——这是
// C3（≤1e-5 + 框集合一致）的实现依据。V1 是语义锚点：改这里必须同步复核 V1。
//
// ── T8 / S1-b：continuation 分支的位置与形态 ──────────────────────────────
// 单输入分支（② ）里，**叶子 conv2d** 在多一条判据下改走 continuation：
//   驱动线程只「提交块」，不干活、不等待；最后一块在池线程上触发
//   `finish` → 交接 router → `complete_node_(executed=true)` 推进 DAG。
// 其余全部情形（V1 形态、复合算子内部、非叶子、池任务上下文、RHI、Option 关闭）
// 走**逐字未变**的原同步路径 ⇒ C1 是结构保证，不是纪律。
//
// 关键交接点（三处，都在下面标注了）：
//   · 守卫在**并行段之前**由本线程释放（池线程解 `std::mutex` 是 UB）；
//   · 句柄把算子缓存的所有权 **move** 走（否则另一帧会 resize 踩掉）；
//   · 回调里用自己的 `lock_guard` **重新取**守卫做 finish —— 同线程加/解锁，
//     锁序仍是 `op_guard → router_m`，且由「嵌套」变「先后」⇒ 不新增锁序面。
//
// 帧内并发安全（修复轮 v2-core-race-fix）：本函数会被驱动线程与池任务**同时**执行
// （同一帧的不同节点），所有 router 访问都经四个小闭包在 frame.router_m 内完成
// （锁序：op_guards_[i] → router_m，见 FrameState 的注释）。读路径一律取**值**
// （get/get_as_cpu 的返回值、ComputeOutput 拷贝持 shared_ptr），不在锁外长期持有
// router 内部的引用——另一个线程插入新条目会让 map 结构变化。
// ==============================================================================

mylib::result<void> ParallelInferenceEngine::run_node_(FrameState& frame, int idx,
                                                       bool* async_started,
                                                       int gpu_frame_slot,
                                                       std::shared_ptr<FrameState> frame_keep) {
    if (async_started) *async_started = false;

    auto& op = dag_->dag->operators[static_cast<size_t>(idx)];
    const std::string& name = dag_->dag->operator_names[static_cast<size_t>(idx)];
    const std::vector<int>& deps = dag_->deps[static_cast<size_t>(idx)];

    // ── 每算子使用守卫：forward 期间独占 ──
    // 用 try_lock 先探一次：未抢到即计入守卫争用（观测「帧间重叠发生了」与「谁在等」）。
    std::unique_lock<std::mutex> guard(*op_guards_[static_cast<size_t>(idx)], std::try_to_lock);
    if (!guard.owns_lock()) {
        stat_guard_contentions_.fetch_add(1, std::memory_order_relaxed);
        guard.lock();
    }

    // ── 算子内并行（intra-op）提示：包住本节点整个 forward ──
    const int subtasks = declared_subtasks_[static_cast<size_t>(idx)];
    core::intraop_subtask_scope hint(subtasks);
    if (subtasks > 1 && ::runtime::in_pool_task()) {
        // 池任务上下文：gemm_mt 的嵌套防过载会回落单线程 ⇒ 如实计入退化
        stat_intraop_degraded_nodes_.fetch_add(1, std::memory_order_relaxed);
    }

    const bool rhi = (device_ == compute::compute_device::RHI);

    // 输出交接计数：GPU 输出以 shared_ptr<rhi::buffer> 句柄交接（引用计数保活）
    auto note_handoff = [this](const gpu::ComputeOutput& co) {
        if (co.has_gpu()) stat_gpu_handoffs_.fetch_add(1, std::memory_order_relaxed);
    };

    // ── 本帧 router 的三个访问口（全部在 router_m 内；读路径取值/取拷贝）──
    auto router_store = [&frame](const std::string& n, const Tensor& t) {
        std::lock_guard<std::mutex> lk(frame.router_m);
        frame.router.store(n, t);
    };
    auto router_store_compute = [&frame](const std::string& n, const gpu::ComputeOutput& co) {
        std::lock_guard<std::mutex> lk(frame.router_m);
        frame.router.store_compute(n, co);
    };
    auto router_cpu = [&frame](const std::string& n) {
        std::lock_guard<std::mutex> lk(frame.router_m);
        return frame.router.get_as_cpu(n);
    };
    // T3：源输入的**引用出口**（替代原先的 `router_cpu_value` 值返回）。
    // 为什么返回指针而不是引用：引用不能「出闭包」——闭包内持 router_m、出闭包即解锁，
    // 调用方要的是**解锁后**仍可用的地址；指针把「取址在锁内、使用在锁外」这一事实写明。
    // 存活性论证见 ① 源算子分支的注释（容器类型 + 写入时机 + 无 erase/clear）。
    auto router_cpu_ref = [&frame](const std::string& n) -> const Tensor* {
        std::lock_guard<std::mutex> lk(frame.router_m);
        return &frame.router.get(n);
    };

    // ── ① 源算子：input 已由本帧持有并存在本帧 router 的该名下 ──
    //
    // ── T3：本分支的输入改为**引用**（去掉 @640 输入 ≈ 4.9MB 的整体值拷贝）───────
    // 与 V1 同形（inference_engine.cpp:320 `const Tensor& input = router.get(name)`）。
    //
    // 解引用安全性逐条论证（改这里前必读，结论以代码为准）：
    // ① 容器类型：`TensorRouter::tensors_` 是 `std::map<std::string, Tensor>`
    //    （tensor_router.h:62）——**节点式**容器，插入/删除其它键只改指针链接、
    //    不搬动已有元素 ⇒ 指向本元素的引用/指针在插入、再平衡后**仍然有效**。
    //    若换成 unordered_map（rehash 会搬元素）或不连续容器，本引用写法立即失效。
    // ② 本键 `name` 的写入时机只有两处，且都不与本次使用重叠：
    //    (a) 帧首 `run_frame_` 的 `frame->router.store(...)`（:963-964）——那时本帧
    //        尚未派发任何节点（独占，代码注释已写明）；
    //    (b) 本分支 forward 成功后的 `router_store(name, fwd.value())`（:518）
    //        ——发生在 `op->forward(input)` **返回之后**，晚于引用的全部使用点。
    //    `TensorRouter::store` 是 `tensors_[name] = t`（既有元素赋值，不重建节点）。
    // ③ 本帧路径上**没有任何对 router 的 erase/clear**：`TensorRouter::erase_cpu` 与
    //    `clear()` 在本文件零调用点（本文件里唯一的 `.clear()` 是 `op_guards_`、
    //    `frame->ready`、detect 配置的列表）；它们的调用方只有训练路径
    //    （dag_trainer.cpp）与 V1（inference_engine.cpp:258），都不碰 V2 的 FrameState router。
    // ④ 同帧其它节点并发 `store` 别的键：只插入、不失效（见 ①）；且各节点名唯一，
    //    不会有第二个节点写同一键。跨帧更无关——每帧各自一个 router 实例。
    // ⑤ 名字未命中时 `get` 返回函数内 `static const Tensor empty`（tensor_router.cpp:10-17
    //    的实现），C++11 起 magic-static 初始化线程安全 ⇒ 指针不会指向析构中的对象。
    //
    // ⚠ **回退条件（照此改就必须回退成值拷贝，否则是悬垂引用 UB）**：
    //   出现以下**任一**情形 ⇒ 下方 `:502` 的 `const Tensor& input = *router_cpu_ref(name);`
    //   必须改回 `const Tensor input = router_cpu(name);`（值拷贝；GPU 直取块读到
    //   临时量也是安全的，V1 即此形态），或改为「锁内取引用后立即在锁内用完」：
    //     ① `TensorRouter::tensors_` 不再是节点式 `std::map`（换成 `unordered_map` /
    //        `flat_map` / 任何会搬动元素的容器）；
    //     ② 帧内路径引入对 router 的 `erase_cpu` / `clear`（含任何会删除本键的实现）；
    //     ③ 出现**第二个**写同一键的节点（本键从「一处帧首写 + 一处本分支回写」变成
    //        「多处并发写」）。
    //   本写法**没有运行期断言**，也刻意不加（会进热路径）：正确性完全由上面 ①–⑤ 的
    //   **结构性前提**保证，前提一旦被改动就没有任何运行期兜底，只能靠上面这段文字
    //   和手册 parallel_inference_engine.md §2.2.2 拦住。手册与本处必须同步修改。
    //
    // 因此：**无需在锁内完成 forward**（那会串行化整帧），锁只覆盖一次 find。
    if (deps.empty()) {
        const Tensor& input = *router_cpu_ref(name);
        if (rhi && op->supports_gpu()) {
            auto ci = gpu::ComputeInput::from_cpu(input, LayoutKind::image);
            auto fwd_r = op->forward_device(ci);
            if (fwd_r.ok()) {
                note_handoff(fwd_r.value());
                router_store_compute(name, fwd_r.value());
                return mylib::result<void>::success();
            }
        }
        auto fwd = op->forward(input);
        if (!fwd.ok()) {
            return mylib::result<void>::failure(
                fwd.error(), "ParallelInferenceEngine: 算子 [" + name +
                             "] forward 失败: " + fwd.message());
        }
        router_store(name, fwd.value());
        return mylib::result<void>::success();
    }

    // ── ② 单输入算子 ──
    if (deps.size() == 1) {
        const std::string& dep_name = dag_->dag->operator_names[static_cast<size_t>(deps[0])];
        const bool try_gpu = (rhi && op->supports_gpu());
        if (try_gpu) {
            // 构造 ComputeInput：前层有 GPU → 零传输共享；前层仅 CPU → 本层自上传
            gpu::ComputeInput ci;
            {
                std::lock_guard<std::mutex> lk(frame.router_m);
                if (frame.router.has_compute(dep_name)) {
                    const auto& prev_co = frame.router.get_compute(dep_name);
                    if (prev_co.has_gpu()) {
                        ci = gpu::ComputeInput::from_gpu(prev_co.gpu, prev_co.layout);
                    } else {
                        ci = gpu::ComputeInput::from_cpu(prev_co.cpu, prev_co.layout);
                    }
                } else {
                    ci = gpu::ComputeInput::from_cpu(frame.router.get(dep_name),
                                                     LayoutKind::image);
                }
            }
            auto fwd_r = op->forward_device(ci);
            if (fwd_r.ok()) {
                note_handoff(fwd_r.value());
                router_store_compute(name, fwd_r.value());
                return mylib::result<void>::success();
            }
            // GPU 失败 → 回退 CPU（与 V1 同；静默回退可见化：按 (算子, 类别) 去重）
            diagnostics::note_gpu_fallback(
                op->type().c_str(),
                "V2 forward: forward_device 失败 → CPU forward", fwd_r.message());
        }

        Tensor fwd_input = router_cpu(dep_name);

        // ══════════════════════════════════════════════════════════════════════
        // ── T8 / S1-b：continuation 入口 ──
        // ══════════════════════════════════════════════════════════════════════
        // 启用判据（方案 §6.6 + 修复轮用户裁定，**缺一不可**）：
        //   enable_intraop_continuation  引擎 Option，缺省 false 灰度
        //   !::runtime::in_pool_task()   F3 死锁闸。**绝不能删** —— 池 worker 里
        //                                「提交 + 等齐」会占线等自己派出的任务 ⇒ 死锁；
        //                                bench 的 V1 臂/直接调用方的帧就跑在池任务里。
        //   device_ == CPU               RHI 先不做（帧槽/批边界本轮零改动）
        //   deps.size() == 1             单输入（本分支已满足）
        //   *op 是 Conv2dOperator*       只有它有 continuation 入口
        //   *下游数 <= 1*                ★ 修复轮裁定放宽（原「叶子」判据见下）
        //
        // ── 为什么把 leaf 判据放宽为「单输入 + 单下游（或零下游）」────────────
        // 原判据 `dependents[idx].empty()`（零下游）在生产图里**恒不成立**：
        // `yolov8n-office-old_config.json` 的 7 个 conv2d 里，conv_2..conv_7 的下游
        // 各是 bn_2..bn_7（outdeg 全 = 1），全图唯一 outdeg=0 的是 detect ⇒ continuation
        // 在真实图上永不激活（S1 等于死代码）。另注：conv_1 的 indeg=0（直接吃 input），
        // 走的是 ① 源算子分支，本入口到不了它 ⇒ **可触发面是 6 个 conv2d**（conv_2..conv_7）。
        //
        // 输出交接语义（放宽后必须成立的**三条**，缺一则数值/时序错）：
        //   ① **move 回在交接之前**：块体跑完 → `finish_forward_async` 把
        //      `cached_input_`/`cached_col_`/输出缓冲 **move 回算子成员**，并产出输出
        //      Tensor；这一句在下面的 `on_complete` 里**先于** router 写入与
        //      `complete_node_` 执行。
        //   ② **router 写在 move 回之后**：下游读的是 router 里的 Tensor 值，而它正是
        //      finish 的产物 ⇒ 下游无论在哪个线程被驱动，看到的都是完整输出。
        //   ③ **下游驱动在 complete_node_ 之后**：`complete_node_` 递减
        //      `pending_deps[下游]`，归零才把下游压进 ready（并 `cv.notify_all()`）；
        //      而 `complete_node_` 是 `on_complete` 的**最后一句** ⇒ 「输出已写回 + 已
        //      交 router」严格先于「下游就绪」。零下游时该循环自然不执行。
        // 为什么允许 1 个下游而不更多：多下游（广播）节点一次就绪多个后继，语义仍成立，
        // 但会放大「一个 conv 的输出被多个节点同时读」的验证面；本轮按裁定只放到 1 个，
        // 广播/多下游节点**仍走同步路径**（不改既有语义）。
        const size_t n_down = dag_->dependents[static_cast<size_t>(idx)].size();
        const bool cont_candidate =
            opts_.enable_intraop_continuation &&
            !::runtime::in_pool_task() &&
            device_ == compute::compute_device::CPU &&
            n_down <= 1;

        if (cont_candidate && frame_keep) {
            if (auto* conv = dynamic_cast<operators::Conv2dOperator*>(op.get())) {
                // 「序」：句柄把算子缓存（input / col / 输出缓冲）的所有权 move 走。
                // 此刻仍持守卫 ⇒ 与另一帧的 forward 互斥，move 是安全的。
                auto handle = conv->begin_forward_async(fwd_input);
                if (handle) {
                    const int want = operators::conv2d_async_blocks(handle);
                    if (want >= 2) {
                        auto bctx = operators::conv2d_make_block_ctx(handle);
                        if (bctx) {
                            auto group = std::make_shared<core::intraop_block_group>();
                            group->frame = std::static_pointer_cast<void>(frame_keep);
                            group->node = idx;
                            group->slot = gpu_frame_slot;   // CPU 路径恒 <0
                            // 额度归属：记进**本引擎实例**的账（跨配置不串味，见头文件）
                            group->quota = quota_ledger_;

                            // 「收」：跑在**最后一块所在的池线程**上。
                            //   ① 用自己的 lock_guard **重新取**守卫（同线程加/解锁，无 UB）
                            //      做 finish（它写算子成员 cached_input_/cached_col_）；
                            //   ② 归属：把本次授予的额度还回全局 + 本实例的账
                            //      （**finish 之后、complete_node_ 之前**，见 P0-1）；
                            //   ③ 释放守卫后再交 router（锁序 op_guard → router_m，更弱）；
                            //   ④ 最后 complete_node_(executed=true) 推进 DAG（下游只能在此
                            //      之后被驱动，见上面交接语义 ③）。
                            std::mutex* guard_ptr =
                                op_guards_[static_cast<size_t>(idx)].get();
                            group->on_complete =
                                [this, conv, handle, guard_ptr, frame_keep, idx, group]() {
                                mylib::result<void> res;
                                {
                                    std::lock_guard<std::mutex> og(*guard_ptr);
                                    auto out_res = conv->finish_forward_async(handle);
                                    // ── P0-1：额度在 finish 之后、记账之前归还 ──
                                    // 方案 §6.6 要求「finish_node_ 里 fetch_sub」（不是提交完
                                    // 就减，否则整个并行段不计入除数）。放在守卫内、router 前：
                                    // 此时本节点的计算段**确实已结束**，而「并行段登记」正是指
                                    // 这一段 ⇒ 与语义同点。放在守卫外的同一处也等价（归还只碰
                                    // 原子量）；选守卫内是因为「先放额度、再放守卫」能让下一个
                                    // 抢到守卫的帧立刻看到额度已还（少一次无谓退同步）。
                                    // ★ 归还量来自**凭据**（group->granted），不重算、不读全局。
                                    core::release_continuation_blocks(group);
                                    if (!out_res.ok()) {
                                        res = mylib::result<void>::failure(
                                            out_res.error(),
                                            "ParallelInferenceEngine: 算子 continuation "
                                            "finish 失败: " + out_res.message());
                                    } else {
                                        std::lock_guard<std::mutex> rk(frame_keep->router_m);
                                        frame_keep->router.store(
                                            dag_->dag->operator_names[
                                                static_cast<size_t>(idx)],
                                            out_res.value());
                                    }
                                }
                                complete_node_(frame_keep, idx, /*executed=*/true, res);
                            };

                            auto rep = core::run_intraop_blocks_async(
                                group, want, /*hint=*/0, core::intraop_op_kind::conv2d,
                                &operators::conv2d_async_block_entry,
                                operators::conv2d_block_ctx_raw(bctx), bctx,
                                // P0-3：授予后、派发前把 granted 回写进块体上下文
                                // ⇒ `ctx->blocks == granted`（否则末段工作单元无人计算）
                                &operators::conv2d_block_ctx_set_blocks);
                            if (rep.async()) {
                                stat_continuation_nodes_.fetch_add(
                                    1, std::memory_order_relaxed);
                                stat_continuation_blocks_.fetch_add(
                                    static_cast<uint64_t>(rep.blocks),
                                    std::memory_order_relaxed);
                                if (rep.inline_blocks > 0) {
                                    stat_continuation_inline_.fetch_add(
                                        static_cast<uint64_t>(rep.inline_blocks),
                                        std::memory_order_relaxed);
                                }
                                // 完成记账交给 on_complete（executed=true）⇒ 本线程
                                // 绝不能再 complete 一次。
                                if (async_started) *async_started = true;
                                // 块体只碰句柄、不碰算子成员 ⇒ 守卫可在并行段**之前**
                                // 由本线程释放（不是池线程替你解，无 UB）。
                                guard.unlock();
                                return mylib::result<void>::success();
                            }
                            if (rep.completed_inline) {
                                // ── P0-2：**全部块已在当前线程内联跑完** ──
                                // 本线程正持 `op_guards_[idx]`，故执行器**不会**触发
                                // on_complete（那会在同一个非递归 mutex 上重取 ⇒ 自死锁）。
                                // 由这里收口：finish → 归还额度 → 交 router → 正常返回，
                                // 让 `complete_node_`（executed=false）按原路记账。
                                stat_continuation_nodes_.fetch_add(
                                    1, std::memory_order_relaxed);
                                stat_continuation_blocks_.fetch_add(
                                    static_cast<uint64_t>(rep.blocks),
                                    std::memory_order_relaxed);
                                stat_continuation_inline_.fetch_add(
                                    static_cast<uint64_t>(
                                        rep.inline_blocks > 0 ? rep.inline_blocks
                                                              : rep.blocks),
                                    std::memory_order_relaxed);
                                auto out_res = conv->finish_forward_async(handle);
                                // 归还时机同异步分支：finish 之后、记账之前
                                core::release_continuation_blocks(group);
                                if (!out_res.ok()) {
                                    return mylib::result<void>::failure(
                                        out_res.error(),
                                        "ParallelInferenceEngine: 算子 continuation "
                                        "finish 失败: " + out_res.message());
                                }
                                router_store(name, out_res.value());
                                return mylib::result<void>::success();
                            }
                            // ── 退同步（一块都没跑）──
                            // 执行器契约：`async()==false && !completed_inline` ⇒ 块体一块
                            // 都没执行。但句柄已经把算子缓存 move 走了 ⇒ 先把它 move 回去，
                            // 否则随后的 forward() 会看到空的 cached_input_/cached_col_
                            // （那不会错，但会丢掉一次可复用的缓冲，且 backward 依赖
                            // cached_input_ 的语义会由 forward 自己重填 —— 仍然正确，
                            // 只是多一次分配）。为「与从未尝试 continuation 完全等价」，
                            // 这里显式把状态还原。此时也**没有**额度被授予（acquire 失败），
                            // 故无需归还。
                            stat_continuation_fallbacks_.fetch_add(
                                1, std::memory_order_relaxed);
                            (void)conv->finish_forward_async(handle);
                        }
                    } else {
                        // 决策判不值得并行：句柄未创建，什么都没发生
                        stat_continuation_fallbacks_.fetch_add(
                            1, std::memory_order_relaxed);
                    }
                }
            }
        }

        auto fwd = op->forward(fwd_input);
        if (!fwd.ok()) {
            return mylib::result<void>::failure(
                fwd.error(), "ParallelInferenceEngine: 算子 [" + name +
                             "] forward 失败: " + fwd.message());
        }
        router_store(name, fwd.value());
        return mylib::result<void>::success();
    }

    // ── ③ 多输入算子（DetectHead / Concat 走 forward_multi；其它取第一个输入）──
    const bool is_detect =
        (dynamic_cast<operators::DetectHeadOperator*>(op.get()) != nullptr);
    const bool is_concat =
        (dynamic_cast<operators::ConcatOperator*>(op.get()) != nullptr);

    std::vector<Tensor> multi_inputs;
    multi_inputs.reserve(deps.size());
    if (is_detect && rhi) {
        // T5：DetectHead 多尺度输入改 get_as_cpu_multi 合并读回（仅 V2/RHI 路径；
        // V1 锚点 inference_engine.cpp:387-392 逐次 get_as_cpu 不动）：
        //   ① 顺序铁律 = 录制 → end 批 → 再读回：先把本帧已录制命令一次提交
        //     （批尾 submit_and_wait），避免 get_as_cpu_multi 内部触发批内 flush
        //     把「每帧一次提交」拆成两次；detect 是图末节点 ⇒ 批在本节点收口即
        //     等价于帧尾提交（批无后续录制者时 end 后为空批，免费）。
        //   ② 三（多）张量一次三段 fence 合并下载（替代逐个 get_as_cpu 的每张 3 次）。
        auto* disp = compute::compute_context::instance().dispatcher();
        if (disp && disp->is_batching()) {
            disp->end_batch_submit();
        }
        std::vector<std::string> dep_names;
        dep_names.reserve(deps.size());
        for (int d : deps) {
            dep_names.push_back(dag_->dag->operator_names[static_cast<size_t>(d)]);
        }
        std::lock_guard<std::mutex> lk(frame.router_m);
        multi_inputs = frame.router.get_as_cpu_multi(dep_names);
    } else {
        for (int d : deps) {
            multi_inputs.push_back(
                router_cpu(dag_->dag->operator_names[static_cast<size_t>(d)]));
        }
    }

    mylib::result<Tensor> fwd = [&]() -> mylib::result<Tensor> {
        if (is_detect) {
            return dynamic_cast<operators::DetectHeadOperator*>(op.get())
                ->forward_multi(multi_inputs);
        }
        if (is_concat) {
            return dynamic_cast<operators::ConcatOperator*>(op.get())
                ->forward_multi(multi_inputs);
        }
        return op->forward(multi_inputs[0]);
    }();

    if (!fwd.ok()) {
        return mylib::result<void>::failure(
            fwd.error(), "ParallelInferenceEngine: 算子 [" + name +
                         "] forward_multi 失败: " + fwd.message());
    }
    router_store(name, fwd.value());
    return mylib::result<void>::success();
}

// ==============================================================================
// 节点收尾（驱动线程与池任务共用）：记完成 → 派生就绪下游 / 失败作废未开始节点
//
// ── T8 / S1-b：`executed` 参数 ─────────────────────────────────────────────
// `executed == false`（缺省，同步路径）：本函数自己调 `run_node_` 把节点算完 ——
//   行为与 T8 之前**逐字相同**。
// `executed == true`（continuation 路径）：调用方（`on_complete` 回调，跑在池线程上）
//   **已经**把节点算完并把输出交接给了 router，这里只做「完成记账 + 派生下游」。
//   为什么这样拆：continuation 的完成时机由最后一块决定，与「谁来记账」不是一回事；
//   把记账留在本函数保证两条路径的 `outstanding`/`done`/失败作废逻辑**是同一段代码**
//   （不复制一份平行实现，避免两套记账漂移）。
// ==============================================================================

void ParallelInferenceEngine::complete_node_(const std::shared_ptr<FrameState>& frame,
                                             int idx, bool executed,
                                             const mylib::result<void>& precomputed,
                                             bool* async_started) {
    stat_node_executions_.fetch_add(1, std::memory_order_relaxed);

    // 在飞节点计数（观测 inter-op：>1 即同引擎内有节点重叠执行）
    const size_t now = stat_nodes_in_flight_.fetch_add(1, std::memory_order_acq_rel) + 1;
    size_t peak = stat_peak_nodes_.load(std::memory_order_relaxed);
    while (now > peak &&
           !stat_peak_nodes_.compare_exchange_weak(peak, now, std::memory_order_relaxed)) {
    }

    mylib::result<void> res;
    if (executed) {
        res = precomputed;
    } else {
        bool started = false;
        // 传入的 gpu 帧槽只对 CPU continuation 有意义（恒 <0）；此处的 RHI 节点必走
        // 同步路径（continuation 判据含 device_==CPU），故传 -1 让块体不切换 TLS。
        res = run_node_(*frame, idx, &started, /*gpu_frame_slot=*/-1, frame);
        if (started) {
            // ── T8 / S1-b：节点已交给 continuation ──
            // 完成记账由最后一块触发的 `on_complete` 负责（它以 executed=true 再进本
            // 函数）。此处**必须什么都不做**：既不能减 outstanding，也不能派生下游，
            // 更不能在失败时作废节点 —— 那些都由那一次调用统一处理。
            stat_nodes_in_flight_.fetch_sub(1, std::memory_order_acq_rel);
            if (async_started) *async_started = true;
            return;
        }
    }

    stat_nodes_in_flight_.fetch_sub(1, std::memory_order_acq_rel);

    {
        std::lock_guard<std::mutex> lk(frame->m);
        frame->done[static_cast<size_t>(idx)] = 1;
        --frame->outstanding;

        if (!res.ok()) {
            if (!frame->failed) {
                frame->failed = true;
                frame->error = res.message();
            }
            // 失败即作废所有「尚未派发」的节点：它们的前置永远不会满足，
            // 若不在这里出清，outstanding 永不归零（驱动线程会死等）。
            for (size_t j = 0; j < frame->started.size(); ++j) {
                if (!frame->started[j]) {
                    frame->started[j] = 1;   // 标记：不会再执行（区别于成功完成由 failed 表达）
                    frame->done[j] = 1;
                    --frame->outstanding;
                }
            }
            frame->ready.clear();
        } else {
            for (int d : frame->dependents[static_cast<size_t>(idx)]) {
                auto& cnt = frame->pending_deps[static_cast<size_t>(d)];
                if (cnt > 0 && --cnt == 0) {
                    frame->ready.push_back(d);
                }
            }
        }
    }
    frame->cv.notify_all();
}

// ==============================================================================
// 单帧执行：帧内 inter-op 驱动循环
// ==============================================================================

mylib::result<std::vector<Tensor>> ParallelInferenceEngine::run_frame_(
    const std::vector<Tensor>& inputs,
    std::vector<Tensor>* out_detect_deps) {
    if (!dag_ || !dag_->dag) {
        return mylib::result<std::vector<Tensor>>::failure(
            mylib::error_code::not_initialized,
            "ParallelInferenceEngine: DAG 未构建（请先调用 build_dag）");
    }

    // ── 帧级并发门：超过 max_concurrent_frames 阻塞（直接调用方多线程 predict 的背压）──
    {
        std::unique_lock<std::mutex> lk(frame_m_);
        frame_cv_.wait(lk, [this]() {
            return active_frames_ < opts_.max_concurrent_frames;
        });
        ++active_frames_;
        const size_t now = active_frames_;
        size_t peak = stat_peak_frames_.load(std::memory_order_relaxed);
        while (now > peak &&
               !stat_peak_frames_.compare_exchange_weak(peak, now, std::memory_order_relaxed)) {
        }
    }
    struct frame_lease {
        ParallelInferenceEngine* self;
        explicit frame_lease(ParallelInferenceEngine* p) : self(p) {}
        ~frame_lease() {
            {
                std::lock_guard<std::mutex> lk(self->frame_m_);
                --self->active_frames_;
            }
            self->frame_cv_.notify_one();
        }
    } lease(this);

    stat_frames_.fetch_add(1, std::memory_order_relaxed);

    // ── RHI 帧级串行（T5 后仅 GL 后端保留：GL 单上下文线程亲和 + 并发正确性未验，
    //    T6 挂起不碰；DX12 由 T5 多槽批提交 + 按帧 fence 解除，serial_frames 恒 0）──
    std::unique_lock<std::mutex> rhi_serial(frame_serial_m_, std::defer_lock);
    if (device_ == compute::compute_device::RHI &&
        compute::compute_context::instance().backend() == rhi::backend_type::opengl) {
        rhi_serial.lock();
        stat_serial_frames_.fetch_add(1, std::memory_order_relaxed);
    }

    // ── T5：帧级 GPU 作用域（DX12）——多帧槽 + 每帧一次批提交 + 缓冲池在途帧 epoch ──
    // 必须先于 FrameState 声明：析构（收口）晚于 FrameState（句柄先放、epoch 后退）。
    frame_gpu_scope gpu_scope;
    if (device_ == compute::compute_device::RHI &&
        compute::compute_context::instance().available()) {
        auto& gctx = compute::compute_context::instance();
        gpu_scope.init(gctx.dispatcher(), gctx.buffer_pool());
        if (gpu_scope.slot >= 0) {
            if (gpu_scope.pool) {
                gpu_scope.epoch = gpu_scope.pool->epoch_begin();
            }
            // 每帧一次 begin_batch（帧内全部算子 dispatch 只录制；批尾一次提交/等待）
            gctx.dispatcher()->begin_batch();
            gpu_scope.batch_open = gctx.dispatcher()->is_batching();
        }
    }

    const size_t n = dag_->node_count;
    if (inputs.size() != dag_->sources.size()) {
        stat_frames_failed_.fetch_add(1, std::memory_order_relaxed);
        return mylib::result<std::vector<Tensor>>::failure(
            mylib::error_code::invalid_argument,
            "ParallelInferenceEngine: 输入数量(" + std::to_string(inputs.size()) +
            ")与 source 算子数量(" + std::to_string(dag_->sources.size()) + ")不匹配");
    }

    // ── 每帧独立的执行状态（router / 依赖计数 / 就绪队列 / 完成计数）──
    auto frame = std::make_shared<FrameState>();
    frame->pending_deps.assign(n, 0);
    frame->dependents = dag_->dependents;
    frame->started.assign(n, 0);
    frame->done.assign(n, 0);
    frame->outstanding = static_cast<int>(n);
    for (size_t i = 0; i < n; ++i) {
        frame->pending_deps[i] = static_cast<int>(dag_->deps[i].size());
    }
    for (size_t i = 0; i < inputs.size(); ++i) {
        // 此时本帧尚无任何节点在跑（未派发）⇒ 独占访问，不必取 frame->router_m
        frame->router.store(dag_->dag->operator_names[static_cast<size_t>(dag_->sources[i])],
                            inputs[i]);
    }
    for (int s : dag_->sources) frame->ready.push_back(s);

    // ── 帧内 inter-op 可行性：需池就绪且驱动线程不是池任务 ──
    const bool pool_ready = ::runtime::get_pool().is_initialized();
    const bool in_pool = ::runtime::in_pool_task();
    const bool use_interop = (opts_.enable_interop && pool_ready && !in_pool);
    if (!use_interop) {
        stat_interop_degraded_frames_.fetch_add(1, std::memory_order_relaxed);
    }

    // ── 驱动循环：投池「其余就绪节点」+ 内联执行「一个就绪节点」（work-sharing）──
    while (true) {
        int mine = -1;
        std::vector<int> submit;
        {
            std::unique_lock<std::mutex> lk(frame->m);
            while (frame->ready.empty() && frame->outstanding > 0) {
                frame->cv.wait(lk);
            }
            if (frame->ready.empty() && frame->outstanding == 0) break;

            mine = frame->ready.front();
            frame->ready.pop_front();
            frame->started[static_cast<size_t>(mine)] = 1;
            if (use_interop) {
                while (!frame->ready.empty()) {
                    const int d = frame->ready.front();
                    frame->ready.pop_front();
                    frame->started[static_cast<size_t>(d)] = 1;
                    submit.push_back(d);
                }
            }
        }

        // ── T4c：帧上下文注入（在跑本轮就绪节点之前）──
        //   inflight = 引擎当前并发执行中的帧数（active_frames_，含本帧自己；决策器里
        //              「第 1 帧自身不算负载」⇒ other_frames = inflight-1）；
        //   ready    = 本轮调度的就绪节点数（自己内联的这一块 + 投池的那些）。
        // 只是线程局部上下文（RAII：作用域结束即恢复上一层），不跨池等待、不碰
        // op_guards_[i] → router_m 的锁序；池 worker 在自己的任务里重新注入一份
        // （线程局部，池 worker 看不到驱动线程的值）。
        const int inflight = static_cast<int>(active_frames_.load(std::memory_order_relaxed));
        const int ready_batch = 1 + static_cast<int>(submit.size());
        core::intraop_frame_context_scope frame_ctx(inflight, ready_batch);

        // 投池：fire-and-forget（**不阻塞等待**；嵌套防过载只禁止「提交+等待」）
        if (!submit.empty()) {
            auto& pool = ::runtime::get_pool();
            const int frame_slot = gpu_scope.slot;   // T5：池任务继承本帧帧槽
            for (int idx : submit) {
                try {
                    pool.submit_lightweight([this, frame, idx, inflight, ready_batch, frame_slot]() {
                        core::intraop_frame_context_scope worker_ctx(inflight, ready_batch);
                        // T5：TLS 绑定本帧槽 ⇒ 录制/is_batching/批尾读到同一 frame_slot
                        dispatcher_slot_scope slot_scope(frame_slot);
                        // T8：池任务里 continuation 判据恒不满足（in_pool_task 闸），
                        // 故这里不需要 async_started，也绝不会「返回而不记账」。
                        complete_node_(frame, idx);
                    });
                    stat_interop_tasks_.fetch_add(1, std::memory_order_relaxed);
                } catch (...) {
                    // 池拒绝（极端情形）：内联兜底，不丢节点、不改语义
                    stat_inline_nodes_.fetch_add(1, std::memory_order_relaxed);
                    complete_node_(frame, idx);
                }
            }
        }

        // 驱动线程自己也执行一个节点：intra-op 只在非池线程上真正生效。
        //
        // ── T8 / S1-b：驱动线程上的两态 ──────────────────────────────────────
        // continuation 只可能出现在**这里**（池任务里被判据挡掉）。故本处必须区分：
        //   · `async_started == false`：节点已在 complete_node_ 内部算完并记账 ⇒ 无事。
        //   · `async_started == true` ：块已提交，**完成记账要等最后一块**在池线程上
        //     触发 `on_complete` → `complete_node_(executed=true)` ⇒ 这里**必须不记账**，
        //     否则同一节点会被 complete 两次（outstanding 提前归零 ⇒ 帧提前收工 ⇒ 读
        //     未完成的 router，且 done[] 被重复递减）。
        // `complete_node_` 的 executed 参数正是为此：把「算」与「记账」的时机解耦，
        // 而不复制一份平行记账逻辑。
        stat_inline_nodes_.fetch_add(1, std::memory_order_relaxed);
        bool async_started = false;
        complete_node_(frame, mine, /*executed=*/false, /*precomputed=*/{},
                       &async_started);
    }

    if (frame->failed) {
        stat_frames_failed_.fetch_add(1, std::memory_order_relaxed);
        return mylib::result<std::vector<Tensor>>::failure(
            mylib::error_code::internal_error, frame->error);
    }

    // ── 收集输出（与 V1 forward_dag 同序：先 detect_head，再返回叶节点）──
    // 此时 outstanding 已归零 ⇒ 本帧所有节点都已返回（驱动循环在 frame->m 内观测），
    // 与各节点的 store 之间有 frame->m 的 release/acquire 边 ⇒ 独占访问，不必取 router_m。
    std::vector<Tensor> outputs;
    for (size_t i = 0; i < n; ++i) {
        if (dynamic_cast<operators::DetectHeadOperator*>(
                dag_->dag->operators[i].get())) {
            const std::string& nm = dag_->dag->operator_names[i];
            if (frame->router.has(nm)) outputs.push_back(frame->router.get(nm));
        }
    }
    if (outputs.empty()) {
        std::set<std::string> has_outgoing;
        for (const auto& conn : dag_->dag->connections) has_outgoing.insert(conn.from);
        for (size_t i = 0; i < n; ++i) {
            const std::string& nm = dag_->dag->operator_names[i];
            if (has_outgoing.find(nm) == has_outgoing.end() && frame->router.has(nm)) {
                outputs.push_back(frame->router.get(nm));
            }
        }
    }

    // detect() 用：第一张 detect_head 的各尺度输入（供 fill_detect_config 取 H/W）
    if (out_detect_deps) {
        out_detect_deps->clear();
        for (size_t i = 0; i < n; ++i) {
            if (!dynamic_cast<operators::DetectHeadOperator*>(
                    dag_->dag->operators[i].get())) {
                continue;
            }
            // T5：多尺度输入合并读回（与 run_node_ 同源 get_as_cpu_multi；run_node_
            // 已下载过 ⇒ 命中 host 缓存，不再产生第二次 fence 等待）
            std::vector<std::string> names;
            {
                std::lock_guard<std::mutex> lk(frame->router_m);
                for (int d : dag_->deps[i]) {
                    const std::string& dn = dag_->dag->operator_names[static_cast<size_t>(d)];
                    if (frame->router.has(dn)) names.push_back(dn);
                }
                if (!names.empty()) {
                    *out_detect_deps = frame->router.get_as_cpu_multi(names);
                }
            }
            break;
        }
    }

    return mylib::result<std::vector<Tensor>>::success(std::move(outputs));
}

// ==============================================================================
// 前向 / DAG 前向
// ==============================================================================

mylib::result<Tensor> ParallelInferenceEngine::forward(const Tensor& input) {
    if (!dag_ || !dag_->dag) {
        if (ops_.empty()) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::not_initialized,
                "ParallelInferenceEngine: 无算子可执行（请先 build_dag 或提供算子链）");
        }
        // 线性链：无 DAG 分支可并行 ⇒ 逐算子串行（语义与 V1 相同）
        apply_device_to_operators_();
        Tensor x = input;
        for (auto& op : ops_) {
            auto fwd = op->forward(x);
            if (!fwd.ok()) {
                return mylib::result<Tensor>::failure(fwd.error(), fwd.message());
            }
            x = std::move(fwd.value());
        }
        return mylib::result<Tensor>::success(std::move(x));
    }
    auto fwd = run_frame_({input});
    if (!fwd.ok()) {
        return mylib::result<Tensor>::failure(fwd.error(), fwd.message());
    }
    if (fwd.value().size() != 1) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error,
            "ParallelInferenceEngine::forward: DAG 有 " +
                std::to_string(fwd.value().size()) + " 个输出，单输出取用请用 forward_dag");
    }
    return mylib::result<Tensor>::success(std::move(fwd.value()[0]));
}

mylib::result<std::vector<Tensor>> ParallelInferenceEngine::forward_dag(
    const std::vector<Tensor>& inputs) {
    return run_frame_(inputs);
}

mylib::result<std::vector<Tensor>> ParallelInferenceEngine::forward_batch(
    const std::vector<Tensor>& inputs) {
    std::vector<Tensor> outputs;
    outputs.reserve(inputs.size());
    for (const auto& in : inputs) {
        auto fwd = forward(in);
        if (!fwd.ok()) {
            return mylib::result<std::vector<Tensor>>::failure(fwd.error(), fwd.message());
        }
        outputs.push_back(std::move(fwd.value()));
    }
    return mylib::result<std::vector<Tensor>>::success(std::move(outputs));
}

// ==============================================================================
// 后处理（与 V1 同构：softmax + 取最大）
// ==============================================================================

mylib::result<ParallelInferenceEngine::PostResult> ParallelInferenceEngine::postprocess(
    const Tensor& output) {
    core::aligned_vector<float> vals(output.values());

    PostResult pr;
    if (vals.empty()) {
        pr.top_class = -1;
        pr.confidence = 0.0f;
        return mylib::result<PostResult>::success(std::move(pr));
    }

    float m = *std::max_element(vals.begin(), vals.end());
    pr.probabilities.resize(vals.size());
    double sum = 0.0;
    for (size_t i = 0; i < vals.size(); ++i) {
        float e = std::exp(vals[i] - m);
        pr.probabilities[i] = e;
        sum += e;
    }
    size_t best = 0;
    for (size_t i = 0; i < vals.size(); ++i) {
        pr.probabilities[i] = static_cast<float>(pr.probabilities[i] / sum);
        if (pr.probabilities[i] > pr.probabilities[best]) best = i;
    }
    pr.top_class = static_cast<int>(best);
    pr.confidence = pr.probabilities[best];
    return mylib::result<PostResult>::success(std::move(pr));
}

// ==============================================================================
// 权重
// ==============================================================================

mylib::result<void> ParallelInferenceEngine::save(const std::string& path) const {
    // 与 V1 同语义：线性链写 ops_；DAG 模式 ops_ 为空（DAG 存盘用 CheckpointIO::save）
    return CheckpointIO::save(ops_, path);
}

mylib::result<void> ParallelInferenceEngine::load(const std::string& path) {
    if (dag_ && dag_->dag) {
        return CheckpointIO::load_into(path, dag_->dag->operators);
    }
    return CheckpointIO::load_into(path, ops_);
}

// ==============================================================================
// 配置与状态
// ==============================================================================

const std::vector<std::shared_ptr<OperatorBase>>& ParallelInferenceEngine::operators() const {
    static const std::vector<std::shared_ptr<OperatorBase>> kEmpty;
    if (dag_ && dag_->dag) return dag_->dag->operators;
    return ops_.empty() ? kEmpty : ops_;
}

void ParallelInferenceEngine::set_training(bool training) {
    for (auto& op : ops_) {
        if (op) op->set_training(training);
    }
    if (dag_ && dag_->dag) {
        for (auto& op : dag_->dag->operators) {
            if (op) op->set_training(training);
        }
    }
}

void ParallelInferenceEngine::set_device(compute::compute_device d) {
    device_ = d;
    apply_device_to_operators_();
    // T5 收口：RHI(DX12) 不再帧级串行——多槽批提交 + 按帧 fence 由 dispatcher 保障；
    // GL 后端仍帧级串行（run_frame_ 内按后端判定，serial_frames 只在 GL 累计）。
    // inter-op 不因 RHI 关闭（F 收口裁定：文档/日志原「关闭且串行」措辞与代码不符，
    // 由 T5 多槽+fence 保障正确性，改为如实描述；见 parallel_inference_engine.md §8）。
    if (d == compute::compute_device::RHI) {
        auto& ctx = compute::compute_context::instance();
        // 帧数可配 ≥ max_inflight（DX12 交换链/帧槽；GL 等后端返回 false 忽略）
        (void)ctx.request_frame_count(static_cast<unsigned>(opts_.max_concurrent_frames));
        print(MES::_log,
              "<ParallelInferenceEngine> 设备=RHI：T5 多槽批提交已启用（每帧一次"
              " begin_batch→end_batch_submit + 按帧 fence 等待；帧内 inter-op 按"
              " use_interop 条件生效）；帧数配置={}（≥max_inflight 口径，后端支持时生效）",
              ctx.frame_count());
    }
}

void ParallelInferenceEngine::set_postprocess_config(const PostProcessConfig& config) {
    post_config_ = config;
}

// ==============================================================================
// 统一预测接口（前向 + 解码；解码**留在调用线程**，方案 C1）
// ==============================================================================

mylib::result<InferenceResult> ParallelInferenceEngine::predict(const Tensor& input) {
    auto t0 = std::chrono::high_resolution_clock::now();
    InferenceResult result;

    if (dag_ && dag_->dag) {
        std::vector<Tensor> input_vec = {input};
        auto fwd = run_frame_(input_vec);
        auto t1 = std::chrono::high_resolution_clock::now();
        result.elapsed_ms = std::chrono::duration<float, std::milli>(t1 - t0).count();

        if (!fwd.ok()) {
            result.ok = false;
            result.error = fwd.message();
            return mylib::result<InferenceResult>::failure(fwd.error(), result.error);
        }
        result.outputs = std::move(fwd.value());
    } else {
        auto fwd = forward(input);
        auto t1 = std::chrono::high_resolution_clock::now();
        result.elapsed_ms = std::chrono::duration<float, std::milli>(t1 - t0).count();

        if (!fwd.ok()) {
            result.ok = false;
            result.error = fwd.message();
            return mylib::result<InferenceResult>::failure(fwd.error(), result.error);
        }
        result.outputs.push_back(std::move(fwd.value()));
    }
    result.ok = true;

    // 查找并调用解码器（与 V1 同源；解码在调用线程）
    const auto& cfg = post_config_;
    if (cfg.decoder != "none") {
        auto decoder_result = PostProcessorRegistry::instance().create(cfg.decoder, cfg);
        if (decoder_result.ok()) {
            auto decode_result = decoder_result.value()->decode(result.outputs, cfg);
            if (decode_result.ok()) {
                result.detections = std::move(decode_result.value().detections);
            }
        }
    }

    return mylib::result<InferenceResult>::success(std::move(result));
}

mylib::result<InferenceResult> ParallelInferenceEngine::predict_batch(
    const std::vector<Tensor>& inputs) {
    return predict_batch_with_config_(inputs, post_config_);
}

mylib::result<InferenceResult> ParallelInferenceEngine::predict_batch_with_config_(
    const std::vector<Tensor>& inputs, const PostProcessConfig& config) {
    auto t0 = std::chrono::high_resolution_clock::now();
    mylib::result<std::vector<Tensor>> fwd;
    if (dag_ && dag_->dag) {
        fwd = run_frame_(inputs);
    } else {
        fwd = forward_batch(inputs);
    }
    auto t1 = std::chrono::high_resolution_clock::now();

    InferenceResult result;
    result.elapsed_ms = std::chrono::duration<float, std::milli>(t1 - t0).count();

    if (!fwd.ok()) {
        result.ok = false;
        result.error = fwd.message();
        return mylib::result<InferenceResult>::failure(fwd.error(), result.error);
    }

    result.outputs = std::move(fwd.value());
    result.ok = true;

    if (config.decoder != "none") {
        auto decoder_result = PostProcessorRegistry::instance().create(
            config.decoder, config);
        if (decoder_result.ok()) {
            auto decode_result = decoder_result.value()->decode(result.outputs, config);
            if (decode_result.ok()) {
                result.detections = std::move(decode_result.value().detections);
            }
        }
    }

    return mylib::result<InferenceResult>::success(std::move(result));
}

// ==============================================================================
// 检测后处理（DFL decode + NMS）
//
// 与 V1 detect() 的差别（如实登记）：V1 在**前向之前**用共享 router 里上一次前向的
// 残留张量填 feat_h/w；V2 的 router 是每帧独立且帧结束即回收 ⇒ 改为用**本帧实际产出**
// 的 detect_head 输入尺寸填元数据（更准，且首次调用即有值）。解码口径不变。
// ==============================================================================

mylib::result<std::vector<Detection>> ParallelInferenceEngine::detect(
    const std::vector<Tensor>& inputs, const NMSConfig& nms_cfg) {
    PostProcessConfig detect_cfg;
    detect_cfg.decoder = "yolov8_decode";
    detect_cfg.conf_threshold = nms_cfg.conf_threshold;
    detect_cfg.iou_threshold = nms_cfg.iou_threshold;
    detect_cfg.max_detections = nms_cfg.max_detections;

    if (!dag_ || !dag_->dag) {
        return mylib::result<std::vector<Detection>>::failure(
            mylib::error_code::not_initialized,
            "ParallelInferenceEngine::detect: DAG 未构建（请先调用 build_dag）");
    }

    // 先跑一帧，同时收集本帧 detect_head 的各尺度输入（只此一次前向）
    std::vector<Tensor> detect_deps;
    auto fwd = run_frame_(inputs, &detect_deps);
    if (!fwd.ok()) {
        return mylib::result<std::vector<Detection>>::failure(fwd.error(), fwd.message());
    }

    // 用配置 + 算子 + 本帧尺度特征填检测元数据
    auto get_tensor = [](const std::string&, Tensor&) { return false; };
    fill_detect_config(detect_cfg, dag_->config, dag_->dag->operators,
                       dag_->dag->operator_names, get_tensor, inputs);
    if (!detect_deps.empty()) {
        detect_cfg.feat_h_list.clear();
        detect_cfg.feat_w_list.clear();
        for (const auto& t : detect_deps) {
            if (t.ndim() == 4) {
                detect_cfg.feat_h_list.push_back(t.dim(2));
                detect_cfg.feat_w_list.push_back(t.dim(3));
            }
        }
    }

    InferenceResult result;
    result.outputs = std::move(fwd.value());
    result.ok = true;

    if (detect_cfg.decoder != "none") {
        auto decoder_result = PostProcessorRegistry::instance().create(
            detect_cfg.decoder, detect_cfg);
        if (decoder_result.ok()) {
            auto decode_result = decoder_result.value()->decode(result.outputs, detect_cfg);
            if (decode_result.ok()) {
                result.detections = std::move(decode_result.value().detections);
            }
        }
    }

    std::vector<Detection> flat;
    for (const auto& sample : result.detections) {
        flat.insert(flat.end(), sample.begin(), sample.end());
    }
    return mylib::result<std::vector<Detection>>::success(std::move(flat));
}

// ==============================================================================
// 统计快照
// ==============================================================================

ParallelInferenceEngine::Stats ParallelInferenceEngine::stats() const {
    Stats s;
    s.frames = stat_frames_.load(std::memory_order_relaxed);
    s.frames_failed = stat_frames_failed_.load(std::memory_order_relaxed);
    s.peak_concurrent_frames = stat_peak_frames_.load(std::memory_order_relaxed);
    s.max_concurrent_frames = opts_.max_concurrent_frames;
    s.node_executions = stat_node_executions_.load(std::memory_order_relaxed);
    s.interop_node_tasks = stat_interop_tasks_.load(std::memory_order_relaxed);
    s.inline_node_executions = stat_inline_nodes_.load(std::memory_order_relaxed);
    s.peak_nodes_in_flight = stat_peak_nodes_.load(std::memory_order_relaxed);
    s.guard_contentions = stat_guard_contentions_.load(std::memory_order_relaxed);
    s.gpu_handoffs = stat_gpu_handoffs_.load(std::memory_order_relaxed);
    s.interop_degraded_frames = stat_interop_degraded_frames_.load(std::memory_order_relaxed);
    s.intraop_degraded_nodes = stat_intraop_degraded_nodes_.load(std::memory_order_relaxed);
    s.serial_frames = stat_serial_frames_.load(std::memory_order_relaxed);
    // T8 / S1-b：continuation 观测（引擎侧 = 本引擎实际走了异步的节点；
    // 全局面另有 core::get_intraop_continuation_stats()，含全局在飞峰值与公平份额）
    s.continuation_nodes = stat_continuation_nodes_.load(std::memory_order_relaxed);
    s.continuation_blocks = stat_continuation_blocks_.load(std::memory_order_relaxed);
    s.continuation_fallbacks = stat_continuation_fallbacks_.load(std::memory_order_relaxed);
    s.continuation_inline = stat_continuation_inline_.load(std::memory_order_relaxed);
    s.continuation_watchdog = stat_continuation_watchdog_.load(std::memory_order_relaxed);
    s.intraop_subtasks = intraop_subtasks_;
    s.max_inflight_hint = opts_.max_concurrent_frames;
    return s;
}

} // namespace AI::neural_network::inference
