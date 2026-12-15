// dag_trainer.cpp - DAG 训练流水线实现
//
// 训练流程：
// build(): DAGBuilder::build(config) → 算子实例化 + 拓扑排序 → LossRegistry 创建 loss_fn
//          同时保存 connections 和 name→index 映射，供 run() 做 DAG 拓扑路由
// run():   创建 Optimizer + LRScheduler → 逐 epoch/batch:
//          前向：按拓扑序，用 connections 查依赖，从 router 取多输入，forward 存 router
//          反向：按逆拓扑序，用 connections 查依赖，从 router 取梯度，backward 存 router
//
// 设计说明：
// - 前向/反向完全按 DAG 拓扑执行，支持 skip connection 多输入
// - TensorRouter 管理各算子的输出张量和梯度张量
// - 全程 mylib::result，不抛异常
//
// 注意：include 顺序很重要 — loss_registry.h 已在 dag_trainer.h 中 include，
//       在 AI::neural_network::runtime 命名空间被引入之前，确保类型正确解析。

#include "AI/neural_network/training/dag_trainer.h"

// dag_builder.h 定义了 AI::neural_network::runtime 命名空间 + DAGBuilder + DAGBuildResult
// 必须在 loss_registry.h 之后 include（后者已在 dag_trainer.h 中处理）
#include "AI/neural_network/runtime/dag_builder.h"

#include "AI/neural_network/training/optimizer.h"
#include "AI/neural_network/training/lr_scheduler.h"
// 混合精度 P1：动态 loss scaler（GradScaler 式，纯 fp32 可测；autocast=0 ⇒ S≡1 短路）
#include "AI/neural_network/training/grad_scaler.h"
#include "AI/neural_network/versioning/checkpoint_io.h"

// ConcatOperator 有多输入接口
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/data/detect_dataset.h"
// GPU 算子基类：用于 dynamic_cast 下发计算设备（gpu::GpuOperator）
#include "AI/neural_network/gpu/gpu_operator.h"
// Task 6（S6）反向设备感知路径：
// - gpu_operator.h 同款包含（已在上一行存在；#pragma once ⇒ 重复包含无害，与 plan Task 6 Step 1 一致）
// - elementwise_add_operator.h：提供 ElementwiseAddOperator::add_gpu（GPU 侧梯度累加助手）
#include "AI/neural_network/operators/elementwise_add_operator.h"
// Task 7（S7）静默回退可见化 + 新块命中计数（Step 1b 运行时门禁）
#include "AI/neural_network/compute/gpu_path_telemetry.h"
// 混合精度精度状态管道（compute::precision_scope / compute_context 单例；
// 此前经 gpu_operator.h 传递可见，run 入口直接使用故显式 include）
#include "AI/neural_network/compute/compute_context.h"
#include "message/print.hpp"
#include "AI/neural_network/data/batch_visualizer.h"
#include "AI/neural_network/registry/dataset_registry.h"
#include "AI/neural_network/inference/post_processor.h"
#include "AI/neural_network/models/model_manager.h"

#ifdef USE_OPENCV
#include <opencv2/highgui.hpp>
#endif
#include "AI/neural_network/loss/yolov8_loss.h"

#include "AI/neural_network/training/training_metrics_collector.h"
// [VAL-VIS] 数值仪器化复用其静态 ltrb IoU（ConfusionMatrixCalculator::compute_iou），
// 避免在本文件重复造一份交并比实现
#include "AI/neural_network/training/confusion_matrix_calculator.h"
#include "AI/neural_network/training/training_visualizer.h"
#include "AI/neural_network/training/model_exporter.h"
// P3-A 批预取双缓冲：工作线程（runtime::thread_pool 单例；注意本文件处于
// AI::neural_network::training 内，引用全局池须写 ::runtime::）
#include "runtime/thread_pool.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <random>
#include <algorithm>
#include <map>
#include <filesystem>
#include <sstream>
#include <iomanip>
#include <limits>
#include <atomic>

namespace AI::neural_network::training {

// ==============================================================================
// DAGState 定义（PIMPL：DAGBuildResult 在此处完整可见，避免头文件命名空间冲突）
// ==============================================================================
struct DAGTrainer::DAGState {
    std::unique_ptr<runtime::DAGBuildResult> dag;
    std::vector<Connection> connections;           ///< DAG 连接关系
    std::map<std::string, int> name_to_index;     ///< 算子名 → 索引映射
    runtime::TensorRouter grad_router;             ///< 反向传播梯度路由表
};

// ==============================================================================
// 辅助：字符串 → OptimizerKind
// ==============================================================================
namespace {
OptimizerKind resolve_optimizer_kind(const std::string& name) {
    if (name == "adam")  return OptimizerKind::Adam;
    if (name == "adamw") return OptimizerKind::AdamW;
    return OptimizerKind::SGD;  // 默认 SGD
}

LRSchedulerKind resolve_lr_kind(const std::string& name) {
    if (name == "cosine")      return LRSchedulerKind::Cosine;
    if (name == "step")        return LRSchedulerKind::Step;
    if (name == "exponential") return LRSchedulerKind::Exponential;
    return LRSchedulerKind::None;  // 默认固定学习率
}

// ── R9 未计时段归因：区域墙钟「独占计时」RAII（纯观测，零语义）──
// 口径：析构时记 wall(整段墙钟)，再扣除「区间内除本键外全部分段键的累计增量」，
// 差值记入本键 ⇒ 本键只装该区域内既有键未覆盖的时间。
// 嵌套安全性：内层键析构先入账，外层快照（同一把遥测锁）自动可见并扣除 ⇒
// 任意嵌套下 Σ全部分段键 ≈ 覆盖区域墙钟，收口探针的 remainder 不会重复计。
// 硬约束：不移动任何既有稳定键计时器位置（R8 基线可比）；不改控制流/同步/数据。
struct attr_segment_timer {
    const char* key_;
    std::chrono::steady_clock::time_point t0_;
    std::map<std::string, uint64_t> s0_;
    explicit attr_segment_timer(const char* key)
        : key_(key),
          t0_(std::chrono::steady_clock::now()),
          s0_(diagnostics::gpu_segment_ms()) {}
    ~attr_segment_timer() {
        const auto wall = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0_).count();
        const auto s1 = diagnostics::gpu_segment_ms();
        uint64_t inner = 0;
        for (const auto& kv : s1) {
            if (kv.first == key_) continue;  // 本键自身历史累计不参与扣除
            auto it = s0_.find(kv.first);
            const uint64_t before = (it == s0_.end()) ? 0ull : it->second;
            if (kv.second > before) inner += kv.second - before;
        }
        const uint64_t w = wall > 0 ? static_cast<uint64_t>(wall) : 0ull;
        // 毫秒截断误差下 inner 偶可略超 wall ⇒ 下钳 0（粒度 1ms，不影响归因量级）
        diagnostics::note_segment_ms(key_, w > inner ? w - inner : 0ull);
    }
    attr_segment_timer(const attr_segment_timer&) = delete;
    attr_segment_timer& operator=(const attr_segment_timer&) = delete;
};

// ── T5-R0 归因：拆批站点（动态键 "split_<site>"）耗时独立累计（纯观测）──
// 口径：wall = 该站点 end_batch_submit 整段墙钟（与 close_drain 计时器同一窗口）；
//       wait = 窗口内 batch_tail fence 等待 µs 增量（批尾阻塞部分，读 RHI 既有
//       计数的耗时侧，次数口径零改动）。
// **刻意不入 diagnostics::segment_ms**：close_drain（R8 纯累加稳定键）已完整包含
// 本窗口，入图会双计 ⇒ 探针 Σ分段键与 remainder 零影响；归因侧按
// "close_drain = Σsplit_wall + 残差、Σsplit_wait = 关批窗口批尾阻塞" 做扣除
//（等价于 T4 独占口径的「同一时间只装一处」，只是扣除发生在分析侧而非键侧）。
struct t5_split_stat {
    uint64_t wall_us = 0;  // end_batch_submit 整段墙钟（µs）
    uint64_t wait_us = 0;  // 窗口内 batch_tail fence 等待（µs）
    uint64_t calls = 0;    // 该站点真实关批次数（≡ note_batch_split 同口径）
};
std::map<std::string, t5_split_stat>& t5_split_stats() {
    static std::map<std::string, t5_split_stat> s;
    return s;
}
// 单次入账（训练主线程调用；与 note_batch_split 同点、同「真实关批」守卫）
void t5_note_split(const char* site, uint64_t wall_us, uint64_t wait_us) {
    auto& st = t5_split_stats()[site];
    st.wall_us += wall_us;
    st.wait_us += wait_us;
    ++st.calls;
}

// ── 验证期 eval 数值口径守卫（evaluate_loss / run_inference_vis_ 专用，RAII）──
// WHY：训练中验证此前从未切 eval——全仓无 DAGTrainer 侧 set_training 调用，BN 以
// training_ 缺省 true + batch=1 统计前向，与生产推理（run_yolov8 / InferenceEngine
// 统一 set_training(false)、用 running 统计）不同口径 ⇒ val_loss / VAL-VIS 系统性
// 失真（把模型泛化冤枉成死刑）。构造时整表 set_training(false)，析构恢复
// set_training(true)——前提：现有生产代码从未在训练器侧置过 false（训练缺省即 true），
// 恢复 true 即回到训练状态；所有退出路径（含 early return）由 RAII 保证成对。
// 与 inference_mode_（no_grad：不清 router、不累积梯度）职责不同，两者并存。
// 已知暖机效应（不加开关，YAGNI）：running 统计以 momentum=0.1 的 EMA 洗掉初值 0/1
// 需数十轮——小数据集（如 12 batch/epoch）下**早期 epoch 的 val 数字仍可能偏怪**，
// 属 BN 标准语义、与官方一致，随训练推进收敛。
class eval_training_guard {
public:
    explicit eval_training_guard(std::vector<std::shared_ptr<OperatorBase>>& ops)
        : ops_(ops) {
        for (auto& op : ops_) {
            if (op) op->set_training(false);
        }
    }
    ~eval_training_guard() {
        for (auto& op : ops_) {
            if (op) op->set_training(true);
        }
    }
    eval_training_guard(const eval_training_guard&) = delete;
    eval_training_guard& operator=(const eval_training_guard&) = delete;

private:
    std::vector<std::shared_ptr<OperatorBase>>& ops_;
};
} // anonymous namespace

// ==============================================================================
// DAGTrainer 构造 / 析构（需要完整 DAGState 类型）
// ==============================================================================
DAGTrainer::DAGTrainer() = default;
DAGTrainer::~DAGTrainer() = default;

// ==============================================================================
// P3-A 批预取双缓冲（切片 S4）：BatchPrefetcher + 开关判据 + 堆叠单源核心
// 方案：docs/compose/plans/2026-10-20-cpu-mixed-precision-pipeline-overlap.md §6.1
// ==============================================================================
namespace {
// ── 整批堆叠核心（stack_batch_inputs 与预取工作线程**单源共用**）──
// 检查语义、拷贝序、Tensor 构造完全一致 ⇒ 预取/同步两路产物位级同源（C1）。
// 工作线程路径不触碰任何共享状态：错误信息经 err 返回，由主线程消费后写入
// result.message（worker 绝不并发改写 run() 的共享 result）。
bool stack_batch_core(const data::Batch& batch, Tensor& out, std::string& err) {
    const size_t B = batch.inputs.size();
    if (B == 0) { out = Tensor(); return true; }
    const Tensor& first = batch.inputs[0];
    if (first.ndim() != 3) {
        err = "DAGTrainer::run: 整批前向要求输入为 3D [C,H,W]";
        return false;
    }
    const size_t C = first.dim(0), H = first.dim(1), W = first.dim(2);
    const size_t chw = C * H * W;
    for (size_t s = 0; s < B; ++s) {
        const Tensor& t = batch.inputs[s];
        if (t.ndim() != 3 || t.dim(0) != C || t.dim(1) != H || t.dim(2) != W) {
            err = "DAGTrainer::run: 批内输入形状不一致，无法整批堆叠";
            return false;
        }
    }
    core::aligned_vector<float> buf(B * chw);
    for (size_t s = 0; s < B; ++s) {
        std::copy(batch.inputs[s].data(), batch.inputs[s].data() + chw,
                  buf.data() + s * chw);
    }
    out = Tensor({B, C, H, W}, std::move(buf));
    return true;
}
}  // anonymous namespace

bool batch_prefetch_allowed() {
    // env 故障回退键（MYLIB_GEMM_MT 同款，不进 TrainConfig —— C1b）：
    // 精确匹配 {"0","off","OFF"} 才关闭；其余值（含未设/on/未知值）不干预内部启发式
    // （首字符匹配会把 on/ON 误判为 OFF，与"其余值不干预"注释相悖 —— RHI_* 精确匹配同款）
    const char* e = std::getenv("MYLIB_BATCH_PREFETCH");
    if (e && (std::string(e) == "0" || std::string(e) == "off" ||
              std::string(e) == "OFF")) {
        return false;
    }
    if (::runtime::in_pool_task()) return false;  // 嵌套防过载（同 gemm_mt 降级先例）
    if (!::runtime::get_pool().is_initialized()) return false;  // 池未初始化
    return true;
}

struct BatchPrefetcher::Impl {
    const std::vector<data::Batch>* batches = nullptr;
    bool enabled = false;
    // 单影子槽双缓冲：同刻至多一个在途任务（消费批 bi 时预取 bi+1）。
    // worker 写 shadow/pending_err；主线程仅在 token 阻塞取得同步（future 的
    // happens-before）之后读二者 —— 无数据竞争。
    Tensor shadow;
    std::string pending_err;
    std::unique_ptr<::runtime::task_token<void>> token;
    static constexpr size_t kNone = static_cast<size_t>(-1);
    size_t pending = kNone;
};

BatchPrefetcher::BatchPrefetcher(const std::vector<data::Batch>& batches, bool enabled)
    : impl_(std::make_unique<Impl>()) {
    impl_->batches = &batches;
    // 构造期再核一次池态（防调用方在池未初始化/in_pool 上下文误开）
    impl_->enabled = enabled && ::runtime::get_pool().is_initialized()
                     && !::runtime::in_pool_task();
}

BatchPrefetcher::~BatchPrefetcher() {
    // 收尾守卫：析构前必须等待在途任务（不得留下悬挂 shadow 写者）
    if (impl_ && impl_->token) {
        try { impl_->token->wait(); } catch (...) {}
        impl_->token.reset();
    }
}

bool BatchPrefetcher::active() const { return impl_ && impl_->enabled; }

bool BatchPrefetcher::submit(size_t index) {
    if (!active()) return false;
    auto& im = *impl_;
    if (index >= im.batches->size()) {
        return false;  // 越界（含 epoch 末批 bi+1）：不做跨轮预取，调用方同步兜底
    }
    // 契约外防御：上一任务尚未收割 ⇒ 先等其完成再复用影子槽（结果丢弃）
    if (im.token) {
        try { im.token->wait(); } catch (...) {}
        im.token.reset();
        im.pending = Impl::kNone;
    }
    const data::Batch* batch = &(*im.batches)[index];
    Tensor* shadow = &im.shadow;
    std::string* perr = &im.pending_err;
    try {
        im.token = std::make_unique<::runtime::task_token<void>>(
            ::runtime::get_pool().submit([batch, shadow, perr]() {
                perr->clear();
                std::string err;
                if (!stack_batch_core(*batch, *shadow, err)) {
                    *perr = err;  // 失败信息主线程消费（同步兜底将重放同款错误）
                }
            }));
    } catch (...) {
        im.token.reset();
        return false;  // 提交异常 ⇒ 调用方同步兜底（正确性优先）
    }
    im.pending = index;
    return true;
}

bool BatchPrefetcher::wait_take(size_t index, Tensor& out) {
    if (!active()) return false;
    auto& im = *impl_;
    if (!im.token || im.pending == Impl::kNone) return false;  // 无在途任务
    const size_t want = im.pending;
    bool ok = false;
    try {
        im.token->get();  // 阻塞至完成（future 同步 ⇒ 之后读 shadow/perr 合法）
        ok = (want == index) && im.pending_err.empty();
    } catch (...) {
        ok = false;  // 任务异常 ⇒ 调用方同步兜底
    }
    im.token.reset();
    im.pending = Impl::kNone;
    if (!ok) return false;
    out = std::move(im.shadow);
    im.shadow = Tensor();
    return true;
}

// ─── P3-B 区（自 P3-A 区移出；批内 TAA 前半流水，切片 S4 后半）───
// 内部启发式/故障回退面（不进 TrainConfig —— C1b）：env MYLIB_TAA_PIPELINE 精确
// 匹配 {"0","off","OFF"} 才关（MYLIB_BATCH_PREFETCH 同款逐字符口径）；缺省 =
// 池可用即开（P3-A 先例；位级中性是前提——流水只改「何时算」，逐元素表达式
// 形状、样本序、compute/assign 串行节拍完全不变）。
bool taa_pipeline_allowed() {
    const char* e = std::getenv("MYLIB_TAA_PIPELINE");
    if (e && (std::string(e) == "0" || std::string(e) == "off" ||
              std::string(e) == "OFF")) {
        return false;
    }
    if (::runtime::in_pool_task()) return false;  // 嵌套防过载（gemm_mt/P3-A 同款降级）
    if (!::runtime::get_pool().is_initialized()) return false;  // 池未初始化
    return true;
}

// P3-B 流水激活观测钩子（测试/诊断用，非 TrainConfig 键、非分段计时键 —— C1b/C7）：
// 池任务路径真实执行梯度清洗的次数（relaxed 原子 fetch_add，与数值路径无关 ⇒ 位级
// 中性 C1）；缺省 0。复位钩子仅供单测 ON/OFF 臂间隔离，不进任何生产数值路径。
static std::atomic<size_t> g_taa_pool_clean_count{0};
size_t taa_pipeline_pool_clean_count() {
    return g_taa_pool_clean_count.load(std::memory_order_relaxed);
}
void taa_pipeline_pool_clean_reset() {
    g_taa_pool_clean_count.store(0, std::memory_order_relaxed);
}
// 池任务清洗计数点：仅在池任务 lambda 内 fetch_add；同步兜底/收割重放不计。
inline void taa_count_pool_clean() {
    g_taa_pool_clean_count.fetch_add(1, std::memory_order_relaxed);
}

// P3-B 逐元素阈值（内部启发式）：样本切片元素数低于阈值时，池任务开销
// （submit + future 同步 ≈ 数 µs）超过可重叠的拷贝/清洗成本 ⇒ 保持串行旧路径
// （nb==1 走既有零拷贝路径，零改动面在调用点判据之外）。
constexpr size_t kTaaPipeMinElems = 4096;

// P3-B 梯度清洗单源 helper：同步串行路径与池流水路径**共用同一份源码形态**
// （保 codegen 一致）。NaN/inf 置 0 防污染整批；×1/nb 批均值化（mul_nb=false
// ⇔ nb==1，不乘保单样本位级）。逐元素表达式形状与 R8/T-P3-3 旧内联循环逐语句
// 同款：无重结合、无 FMA 改写 ⇒ 位级中性（C1）。
inline void taa_clean_grad_slot(const float* gsrc, float* gdst,
                                size_t total_per, float inv_nb, bool mul_nb) {
    for (size_t k = 0; k < total_per; ++k) {
        float v = gsrc[k];
        if (!std::isfinite(v)) {
            v = 0.0f;
        } else if (mul_nb) {
            v *= inv_nb;
        }
        gdst[k] = v;
    }
}

// P3-B 测量门（MYLIB_TAA_PIPELINE_DEBUG，debug-only 观测面）：stderr 打印无状态段
// （pred 切片拷贝 / isfinite+×1/nb 清洗）µs/批——不新增任何分段计时键（C7）。
bool taa_pipeline_debug() {
    static const bool on = []() {
        const char* e = std::getenv("MYLIB_TAA_PIPELINE_DEBUG");
        return e && !(std::string(e) == "0" || std::string(e) == "off" ||
                      std::string(e) == "OFF");
    }();
    return on;
}

// ==============================================================================
// DAGTrainer::build
// ==============================================================================
mylib::result<void> DAGTrainer::build(const NetworkConfig& config,
                                      const data::Dataset* dataset) {
    // 0. 保存原始配置（供 run(cfg) 自动创建数据集 + num_classes 推断）
    config_ = config;
    NetworkConfig resolved_config = config;
    if (dataset) {
        // 尝试从 dataset 获取 num_classes（通过 dynamic_cast）
        if (auto* detect_ds = dynamic_cast<const data::DetectDataset*>(dataset)) {
            int actual_nc = detect_ds->num_classes();
            print(MES::_inf, "DAGTrainer::build: dynamic_cast OK, actual_nc={}", actual_nc);
            if (actual_nc <= 0) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "DAGTrainer::build: 数据集类别数为 0");
            }
            // 遍历算子配置，替换 detect_head 的 num_classes="auto" → 实际值
            for (auto& op : resolved_config.operators) {
                if (op.type == "detect_head") {
                    auto it = op.params.find("num_classes");
                    if (it != op.params.end()) {
                        // nc="auto" 或 nc=-1 意为 auto：从数据集推断
                        bool is_auto = false;
                        if (auto* i = std::any_cast<int>(&it->second)) {
                            is_auto = (*i == -1);
                        } else if (auto* s = std::any_cast<std::string>(&it->second)) {
                            is_auto = (*s == "auto");
                        } else if (auto* d = std::any_cast<double>(&it->second)) {
                            is_auto = (*d < 0);
                        }
                        if (is_auto) {
                            it->second = actual_nc;
                            print(MES::_inf, "DAGTrainer: num_classes 'auto' → {} (从数据集推断)", actual_nc);
                        }
                    }
                }
            }
        }
    }

    // 0.5 若 detect_head 仍为 num_classes<=0（无数据集或数据集非 DetectDataset），移除 detect_head
    {
        auto it = resolved_config.operators.begin();
        while (it != resolved_config.operators.end()) {
            if (it->type == "detect_head") {
                auto nc_it = it->params.find("num_classes");
                if (nc_it != it->params.end()) {
                    int nc = -1;
                    if (auto* p = std::any_cast<int>(&nc_it->second)) nc = *p;
                    else if (auto* p = std::any_cast<double>(&nc_it->second)) nc = static_cast<int>(*p);
                    else if (auto* p = std::any_cast<std::string>(&nc_it->second)) {
                        if (*p == "auto") nc = -1; else nc = 0;
                    }
                    if (nc <= 0) {
                        print(MES::_war, "DAGTrainer: detect_head num_classes={} 无法解析，移除该算子", nc);
                        // 移除相关 connections
                        auto conn_it = resolved_config.connections.begin();
                        while (conn_it != resolved_config.connections.end()) {
                            if (conn_it->from == it->name || conn_it->to == it->name)
                                conn_it = resolved_config.connections.erase(conn_it);
                            else
                                ++conn_it;
                        }
                        it = resolved_config.operators.erase(it);
                        continue;
                    }
                }
            }
            ++it;
        }
    }

    // 1. 调用 DAGBuilder::build 创建 DAG
    auto dag_result = runtime::DAGBuilder::build(resolved_config);
    if (!dag_result.ok()) {
        return mylib::result<void>::failure(dag_result.error(),
            "DAGTrainer::build: DAG 构建失败（" + dag_result.message() + "）");
    }
    dag_state_ = std::make_unique<DAGState>();
    dag_state_->dag = std::move(dag_result.value());

    // 2. 保存 connections 和 name→index 映射
    // 必须以融合后的生效 connections 为准（与 DAG 算子集一致，避免"前向路由缺失"）
    dag_state_->connections = dag_state_->dag->connections;
    for (int i = 0; i < static_cast<int>(dag_state_->dag->operator_names.size()); ++i) {
        dag_state_->name_to_index[dag_state_->dag->operator_names[i]] = i;
    }
    // 保存 resolve 后配置（nc 实测值 + detect_head 移除，融合前结构）——
    // ONNX 导出时经 OnnxSaveContext 写入 mylib_config（A 方案），供推理侧缺
    // 外部 _config.json 时重建 DAG；与 config_（原始配置）区分
    resolved_config_ = resolved_config;

    // 3. 从 config.loss 通过 LossRegistry 创建 loss_fn
    if (resolved_config.loss.type.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "DAGTrainer::build: 损失函数类型为空");
    }
    auto loss_result = registry::LossRegistry::create(resolved_config.loss.type);
    if (!loss_result.ok()) {
        return mylib::result<void>::failure(loss_result.error(),
            "DAGTrainer::build: 损失函数创建失败 '" + resolved_config.loss.type +
            "'（" + loss_result.message() + "）");
    }
    loss_fn_ = loss_result.value();

    // 4. 传递损失函数参数（从 config.loss.params + detect head 的 num_classes）
    auto setup_params = resolved_config.loss.params;
    // 自动将 detect head 的 num_classes 注入 loss params
    for (const auto& op : resolved_config.operators) {
        if (op.type == "detect_head") {
            auto it = op.params.find("num_classes");
            if (it != op.params.end()) {
                if (auto* i = std::any_cast<int>(&it->second)) {
                    setup_params["num_classes"] = *i;
                } else if (auto* d = std::any_cast<double>(&it->second)) {
                    setup_params["num_classes"] = static_cast<int>(*d);
                }
            }
            auto it2 = op.params.find("reg_max");
            if (it2 != op.params.end()) {
                if (auto* i = std::any_cast<int>(&it2->second)) {
                    setup_params["reg_max"] = *i;
                }
            }
            break;
        }
    }
    auto setup_result = loss_fn_->setup(setup_params);
    if (!setup_result.ok()) {
        return mylib::result<void>::failure(setup_result.error(),
            "DAGTrainer::build: 损失函数 setup 失败（" + setup_result.message() + "）");
    }

    return mylib::result<void>::success();
}

// ==============================================================================
// DAGTrainer::run
// ==============================================================================
mylib::result<TrainResult> DAGTrainer::run(const data::Dataset& dataset,
                                            const TrainConfig& cfg) {
    TrainResult result;

    // 前置检查
    if (!dag_state_ || !dag_state_->dag) {
        result.message = "DAGTrainer::run: DAG 未构建，请先调用 build()";
        return mylib::result<TrainResult>::success(std::move(result));
    }
    if (!loss_fn_) {
        result.message = "DAGTrainer::run: 损失函数未初始化";
        return mylib::result<TrainResult>::success(std::move(result));
    }
    if (dag_state_->dag->operators.empty()) {
        result.message = "DAGTrainer::run: DAG 无算子";
        return mylib::result<TrainResult>::success(std::move(result));
    }

    // T5 归因台账是进程级静态（同进程多次 run 会跨轮累计）：run 入口清零，
    // 使 [t5r0-attr] 始终报告「本次 run 的增量」（单跑探针本无感，防复用场景）
    t5_split_stats().clear();

    // ── 混合精度精度 scope（P0）：autocast 仅 GPU 路径激活；CPU 设备打告警后 no-op ──
    // scope 生命周期覆盖整个 run（析构复位 fp16_storage_）；autocast=0（缺省）
    // ⇒ activate=false ⇒ 全程 fp16_storage_ 恒 false ⇒ 与现状位级一致（C1 铁律）。
    const bool autocast_gpu = cfg.autocast && cfg.device != compute::compute_device::CPU;
    if (cfg.autocast && cfg.device == compute::compute_device::CPU) {
        print(MES::_war, "DAGTrainer::run: autocast 仅 GPU 路径生效，本设备 no-op");
    }
    compute::precision_scope precision_scope(autocast_gpu);

    // ── loss scaling 状态（P1，run 入口一次性初始化）──
    // 门与 precision_scope 同源：仅 autocast 且非 CPU 生效；autocast=0（缺省）
    // ⇒ enabled=false ⇒ S≡1 恒等 ⇒ 下方缩放两处 `if (S!=1)` 与解除点 `if (enabled)`
    // 整段短路 ⇒ OFF 轨运算顺序与改前逐位一致、零额外浮点运算（C1 铁律）。
    // autocast=1 && CPU：precision_scope 已打告警 no-op，scaler 同步不启用
    // ⇒ 训练结果与 autocast=0 逐位一致（P2-③ 告警用例在盯）。
    internal::GradScaler grad_scaler;
    grad_scaler.configure(cfg.loss_scale_init, cfg.loss_scale_growth_interval,
                          autocast_gpu);

    auto& operators = dag_state_->dag->operators;

    // ── ONNX 导出结构上下文（A+D）：config = resolve 后配置（融合前结构 + nc 实测值），
    // operator_names/connections = 融合后生效拓扑（与 operators 向量一一对应）——
    // 导出图连线必须用融合后序，不能用原始 config.operators 序（融合/移除会错位）──
    OnnxSaveContext onnx_ctx;
    onnx_ctx.config = &resolved_config_;
    onnx_ctx.operator_names = &dag_state_->dag->operator_names;
    onnx_ctx.connections = &dag_state_->connections;

    // 配置驱动分配器：将 cfg 的可选显式覆盖 + assigner_params 下发到 Yolov8Loss。
    // 优先级 = cfg.assigner_params（程序最高）> cfg 可选字段（显式覆盖，仅本次）
    // > 网络 JSON loss.params（配置权威，build 期已 setup）> 模块内建默认。
    // 无显式覆盖时（optional 为空）不写这些键 ⇒ JSON 配置全程生效，不会被
    // 结构体默认值反向覆盖（数值穿透方向修正：配置文件是权威）。
    if (auto* yl = dynamic_cast<loss::Yolov8Loss*>(loss_fn_.get())) {
        std::map<std::string, std::any> p;
        if (cfg.assigner) p["assigner_type"] = *cfg.assigner;
        if (cfg.top_boost_negmax) p["top_boost_negmax"] = *cfg.top_boost_negmax;
        if (cfg.top_boost_ema) p["top_boost_ema"] = *cfg.top_boost_ema;
        if (cfg.top_boost_gtmin) p["top_boost_gtmin"] = *cfg.top_boost_gtmin;
        if (cfg.boost_ema) p["boost_ema"] = *cfg.boost_ema;
        if (cfg.soft_gamma) p["soft_gamma"] = *cfg.soft_gamma;   // 阶段A soft 质量分层幂次 γ（可选注入）
        if (cfg.soft_floor) p["soft_floor"] = *cfg.soft_floor;   // 阶段A soft 线性下限（可选注入）
        if (cfg.align_ema) p["align_ema"] = *cfg.align_ema;           // 阶段B 选样键滑窗惯性 λ（可选注入）
        if (cfg.falloff_boost) p["falloff_boost"] = *cfg.falloff_boost; // 负样本 q_ema 加权系数 k（可选注入）
        // cfg.assigner_params 最后覆盖 ⇒ 显式参数优先于上述可选字段
        for (const auto& kv : cfg.assigner_params) p[kv.first] = kv.second;
        // 注：Yolov8Loss::setup 对 assigner_type/白名单键均为累积语义（缺键保留旧值），
        // 故 p 为空 map 时二次 setup 也不改变 build 期 JSON 的配置。
        yl->setup(p);
    }

    // ── 权重初始化（根因修复） ──
    // DAGBuilder/DAGTrainer 构建网络时，各算子 setup() 仅分配结构参数，不会填随机权重；
    // Tensor(shape) 默认全 0，导致 conv2d/c2f/sppf/detect 头权重恒 0 → backbone 输出全 0
    // → 检测头输入全 0 → DFL 恒 uniform，回归损失无法下降。此处训练前统一随机初始化。
    {
        std::mt19937 init_rng(static_cast<unsigned>(cfg.seed));
        for (auto& op : operators) {
            auto ir = op->init_params(init_rng);
            if (!ir.ok()) {
                result.message = "DAGTrainer::run: 权重初始化失败（" + ir.message() + "）";
                return mylib::result<TrainResult>::success(std::move(result));
            }
        }
    }

    // ── 设备下发：将 cfg.device 下发给可转换为 GPU 算子的算子 ──
    // 说明：算子树已在 build() 中构建完毕，此处位于训练循环之前，每轮 run() 下发一次，
    //       保证 run(cfg) 因 num_classes 重建 DAG 后仍生效。仅设置目标设备，
    //       不改动任何 forward()/backward() 调用，CPU 训练行为完全不变。
    device_ = cfg.device;
    for (auto& op : operators) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get())) {
            gop->set_compute_device(cfg.device);
        }
    }

    // ── 创建 Optimizer ──
    OptimizerConfig ocfg;
    ocfg.kind = resolve_optimizer_kind(cfg.optimizer);
    ocfg.learning_rate = cfg.learning_rate;
    ocfg.momentum = cfg.momentum;
    ocfg.weight_decay = cfg.weight_decay;
    ocfg.max_grad_norm = cfg.max_grad_norm;
    Optimizer optimizer(ocfg);

    // 注册所有算子的可训练参数到 Optimizer
    // P1：同一份指针同步收集进 train_params，供 loss scaler 解除点 ÷S/扫描/置零消费
    //（与 optimizer.step 消费的注册表同源，防两清单漂移）
    std::vector<Parameter*> train_params;
    for (auto& op : operators) {
        const std::vector<Parameter*>& op_params = op->parameters();
        auto added = optimizer.add_parameters(op_params);
        if (!added.ok()) {
            result.message = "DAGTrainer::run: 参数注册失败（" + added.message() + "）";
            return mylib::result<TrainResult>::success(std::move(result));
        }
        train_params.insert(train_params.end(), op_params.begin(), op_params.end());
    }

    // ── 创建 LRScheduler ──
    LRSchedulerConfig lrcfg;
    lrcfg.kind = resolve_lr_kind(cfg.lr_scheduler_type);
    lrcfg.initial_lr = cfg.learning_rate;
    lrcfg.final_lr = cfg.final_lr;
    lrcfg.total_epochs = cfg.epochs;
    lrcfg.warmup_epochs = cfg.warmup_epochs;
    lrcfg.warmup_initial_lr = cfg.warmup_lr;
    LRScheduler lr_scheduler(lrcfg);

    // ── 加载批次（按 train split 过滤；无 split 标记时回退全集）──
    data::DataLoader loader(cfg.batch_size, /*shuffle=*/true, cfg.seed);
    auto train_idx = dataset.indices_by_split("train");
    mylib::result<std::vector<data::Batch>> batches_result;
    if (!train_idx.empty()) {
        batches_result = loader.load_batches(dataset, train_idx);
    } else {
        batches_result = loader.load_batches(dataset);
    }
    if (!batches_result.ok()) {
        result.message = "DAGTrainer::run: 批次加载失败（" + batches_result.message() + "）";
        return mylib::result<TrainResult>::success(std::move(result));
    }
    auto batches = std::move(batches_result.value());
    const size_t batch_count = batches.size();
    if (batch_count == 0) {
        result.message = "DAGTrainer::run: 数据集为空";
        return mylib::result<TrainResult>::success(std::move(result));
    }

    // ── 复用步骤：按 DAG 拓扑执行一次前向（T-P1A 三段式 + 最少传输架构）──
    // 设备一致性 + 最少传输：
    //   CPU 层 → 不上传，传 CPU 数据
    //   GPU 层 → 不下载，传 GPU 数据
    //   前层设备不同 → 后层自行管理（GPU 层自传，CPU 层自下载）
    // T-P1A 三段式（Compute 段禁止 PCIe IO，见方案 §3）：
    //   Prologue  — begin_batch **之前**：① 源输入仅 CPU 且将走 GPU → 上传一次；
    //               ② warm_prologue_params（ensure_params_on_gpu，version 未变 0 字节）
    //   Compute   — begin_batch … end_batch_submit：仅 GPU↔GPU；缺省按 C2 本侧自传；
    //               禁止 download / 权重 upload（batch_io 应趋 0；参数梯度 dl 已由 T-P1B 消除）
    //   Epilogue  — end_batch **之后**：终端预测 get_as_cpu（调用方在 forward_once 返回后）
    const bool use_gpu = (cfg.device == compute::compute_device::RHI);
    auto forward_once = [&](const Tensor& input_4d, std::string& out_last) -> bool {
        // R9 归因：前向整段独占计时（内部 prologue_upload/close_drain/compute_batch
        // 等既有键自动扣除 ⇒ 本键只装前向「未计时段」）
        attr_segment_timer attr_fwd("fwd_overhead");
        if (!inference_mode_) {
            dag_state_->dag->router.clear();
            dag_state_->grad_router.clear();
        }

        // T-P1C：批段控制 —— 中间层 get_as_cpu / 可能 download 的 CPU 回退**必须**先关批，
        // 下载落在批外（不记 batch_io_dl/flush）；随后若还有 GPU 算子再开新批。
        // 终端预测 get_as_cpu(last_name) 仅允许在 end_batch_submit 之后（Epilogue 唯一 CPU 边界）。
        // DX2 惰性开批：初始未开批；首个 GPU 算子在此 begin（关批后重开同理）。
        bool batch_ended_early = false;
        auto ensure_batch_for_gpu = [&]() {
            if (!use_gpu) return;
            auto& ctx = compute::compute_context::instance();
            if (!ctx.available() || !ctx.dispatcher()) return;
            if (!ctx.dispatcher()->is_batching()) {
                ctx.dispatcher()->begin_batch();
                batch_ended_early = false;
            }
        };
        auto end_batch_for_cpu = [&](const char* site) {
            if (!use_gpu) return;
            auto& ctx = compute::compute_context::instance();
            if (ctx.available() && ctx.dispatcher() && ctx.dispatcher()->is_batching()) {
                // R8：关批（含批尾 submit_and_wait）计入 close_drain
                diagnostics::segment_timer seg("close_drain");
                // T5-R0：拆批站点墙钟 + 窗口内 batch_tail 等待增量（独立累计，
                // 不入 segment_ms ⇒ remainder 守恒；见 t5_split_stat 注释）
                const uint64_t fw0 =
                    rhi::fence_wait_us(rhi::fence_wait_kind::batch_tail);
                const auto tw0 = std::chrono::steady_clock::now();
                ctx.dispatcher()->end_batch_submit();
                const auto tw1 = std::chrono::steady_clock::now();
                const uint64_t fw1 =
                    rhi::fence_wait_us(rhi::fence_wait_kind::batch_tail);
                t5_note_split(site,
                              static_cast<uint64_t>(std::chrono::duration_cast<
                                  std::chrono::microseconds>(tw1 - tw0).count()),
                              fw1 >= fw0 ? fw1 - fw0 : 0);
                // DX2：一次真实关批 = 一次拆批（Prologue 防御关批不经本 lambda，不计）
                // N3：split_site 分桶 —— 记录具体调用点（先测后改）
                diagnostics::note_batch_split(site);
                batch_ended_early = true;
            }
        };
        // ── T-P2 / P2-4：关批窗口预上传（前层仅 CPU 时批外上传一次再开批）──
        // 守 C2：仅「本层将走 GPU 且前层无 GPU」时上传；批已打开则返回 false 由调用方兜底。
        auto preupload_cpu_dep_to_gpu = [&](const std::string& dep_name,
                                            const Tensor& cpu_t,
                                            LayoutKind layout) -> bool {
            if (!use_gpu) return false;
            auto& ctx = compute::compute_context::instance();
            if (!ctx.available()) return false;
            auto* disp = ctx.dispatcher();
            if (disp && disp->is_batching()) return false;
            if (cpu_t.size() == 0 || cpu_t.ndim() == 0) return false;
            gpu::GpuTensor gt;
            // P2：预传 dep 是链路入口之一 ⇒ 存储随精度状态（OFF 恒 fp32 零变化）
            if (!ctx.allocate_gpu_tensor(gt, cpu_t.size(), layout, ctx.active_dtype())) return false;
            gt.set_host(cpu_t.values(), layout);
            gt.set_shape(std::vector<size_t>(cpu_t.shape().begin(), cpu_t.shape().end()));
            {
                // R3：单条预传也包 upload_batch_scope —— 外层若已开窗则本 scope
                // no-op（嵌套安全），多上游循环由外层一次 flush；孤立单传自成窗口。
                compute::compute_context::upload_batch_scope one(ctx);
                diagnostics::upload_site_scope site("prologue_dep");
                if (!ctx.upload_to_gpu(gt)) return false;
            }
            dag_state_->dag->router.store_compute(
                dep_name, gpu::ComputeOutput::gpu_result(gt, layout));
            return true;
        };

        // ══════════════════════════════════════════════════════════════════
        // Prologue（begin_batch **之前** —— 唯一允许输入/权重上行的窗口）
        // ══════════════════════════════════════════════════════════════════
        gpu::GpuTensor input_gpu;
        bool input_on_gpu = false;
        if (use_gpu) {
            auto& ctx = compute::compute_context::instance();
            if (ctx.available()) {
                // 防御：上一轮错误路径残留的批（begin_batch 忽略已激活批）——先清干净
                if (ctx.dispatcher() && ctx.dispatcher()->is_batching()) {
                    ctx.dispatcher()->end_batch_submit();
                }
                // ① 源输入 + ② 权重预热：同处 **DX1 批量上传窗口**（RAII 内层作用域）——
                //    DX12 上多次 upload 只入队，窗口关闭时「过渡→拷贝→回迁」三段各
                //    一次 fence wait（此前每次 ensure 的 weight+bias 各 3 次 wait，
                //    57+ 层 × 30ep 为 Prologue 固定成本大头）。GL 等后端 begin/end
                //    为 no-op，逐条 map/memcpy 不变（不劣化）。C2：version 未变仍 0 字节。
                //    ⚠ 作用域必须在 begin_batch **之前**结束：end_upload_batch 负责
                //    flush pending，必须先于 Compute 段开批。
                {
                    diagnostics::segment_timer seg("prologue_upload");
                    compute::compute_context::upload_batch_scope batch_uploads(ctx);
                    diagnostics::prologue_upload_scope prologue_scope;
                    bool source_will_gpu = false;
                    for (size_t oi = 0; oi < operators.size(); ++oi) {
                        auto deps = runtime::DAGBuilder::get_dependencies(
                            dag_state_->dag->operator_names[oi], dag_state_->connections);
                        if (deps.empty() && operators[oi]->supports_gpu()) {
                            source_will_gpu = true;
                            break;
                        }
                    }
                    if (source_will_gpu && input_4d.size() > 0) {
                        // P2：源输入上传是全链入口（转换收口①消费点）⇒ 存储随精度状态
                        if (ctx.allocate_gpu_tensor(input_gpu, input_4d.size(),
                                                    LayoutKind::image,
                                                    ctx.active_dtype())) {
                            input_gpu.set_host(input_4d.values(), LayoutKind::image);
                            if (input_4d.ndim() > 0) {
                                std::vector<size_t> shape(input_4d.shape().begin(),
                                                          input_4d.shape().end());
                                input_gpu.set_shape(shape);
                            }
                            // 批外上传：只记 bytes_up，不记 batch_io（Prologue 合法窗口）
                            input_on_gpu = ctx.upload_to_gpu(input_gpu);
                        }
                    }

                    // ② 对将走 GPU 的带参算子预热权重驻留（version 未变 → 0 字节；
                    //    optimizer.step 后 version++ → 本步 Prologue 真传一次，仍在批外）。
                    for (size_t oi = 0; oi < operators.size(); ++oi) {
                        if (!operators[oi]->supports_gpu()) continue;
                        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(operators[oi].get())) {
                            gop->warm_prologue_params(operators[oi]->layout());
                        }
                    }
                }  // ← end_upload_batch：pending 全部提交且可见

                // DX2 惰性开批：Prologue **不** begin_batch —— 首个 GPU 算子经
                // ensure_batch_for_gpu 再开。避免「开批后立刻被首个 CPU 边界关掉」
                // 造成空拆批（batch_split 虚高）；上传窗口与 Compute 段边界不变。
            }
        }

        // 存储初始输入（CPU；同时写 compute 侧 GPU 源供 source 零传输复用）
        dag_state_->dag->router.store("input", input_4d);
        if (input_on_gpu) {
            dag_state_->dag->router.store_compute(
                "input", gpu::ComputeOutput::gpu_result(input_gpu, LayoutKind::image));
        }

        for (size_t oi = 0; oi < operators.size(); ++oi) {
            const std::string& op_name = dag_state_->dag->operator_names[oi];
            auto& op = operators[oi];
            auto deps = runtime::DAGBuilder::get_dependencies(op_name, dag_state_->connections);

            // 多输入算子：GPU 路径走 forward_multi_device，否则 CPU forward_multi
            if (deps.size() > 1) {
                bool all_dep_gpu = true;
                if (use_gpu && op->supports_gpu()) {
                    // T-P2：非全 GPU 输入 → 关批窗口预上传缺失的 dep（批外），再开批
                    {
                        bool any_cpu_dep = false;
                        for (auto& d : deps) {
                            if (!dag_state_->dag->router.has(d)) {
                                result.message = "DAGTrainer::run: 前向路由缺失 '" + d + "'";
                                return false;
                            }
                            bool d_gpu = dag_state_->dag->router.has_compute(d) &&
                                dag_state_->dag->router.get_compute(d).has_gpu();
                            if (!d_gpu) { any_cpu_dep = true; break; }
                        }
                        if (any_cpu_dep) {
                            end_batch_for_cpu("fwd_multi_preupload");
                            // R3：整段多上游预传一个 upload_batch_scope —— 本窗全部
                            // 待传张量一次 flush（R1 后仅 1 次终点 wait）；内层
                            // preupload 的 scope 因嵌套安全自动 no-op。
                            // ⚠ 作用域必须在下方 ensure_batch_for_gpu **之前**结束。
                            {
                                auto& mctx = compute::compute_context::instance();
                                compute::compute_context::upload_batch_scope batch_uploads(mctx);
                                for (auto& d : deps) {
                                    bool d_gpu = dag_state_->dag->router.has_compute(d) &&
                                        dag_state_->dag->router.get_compute(d).has_gpu();
                                    if (d_gpu) continue;
                                    LayoutKind dl = LayoutKind::image;
                                    const Tensor* cpu_p = nullptr;
                                    if (dag_state_->dag->router.has_compute(d)) {
                                        const auto& pc = dag_state_->dag->router.get_compute(d);
                                        if (pc.has_cpu()) { cpu_p = &pc.cpu; dl = pc.layout; }
                                    } else {
                                        cpu_p = &dag_state_->dag->router.get(d);
                                    }
                                    if (cpu_p) (void)preupload_cpu_dep_to_gpu(d, *cpu_p, dl);
                                }
                            }  // ← end_upload_batch：pending 全部提交且可见
                        }
                    }
                    ensure_batch_for_gpu();
                    // 构造 ComputeInput 列表（优先复用前层 GPU 数据）
                    std::vector<gpu::ComputeInput> multi_ci;
                    for (auto& d : deps) {
                        if (!dag_state_->dag->router.has(d)) {
                            result.message = "DAGTrainer::run: 前向路由缺失 '" + d + "'";
                            return false;
                        }
                        gpu::ComputeInput ci;
                        if (dag_state_->dag->router.has_compute(d)) {
                            const auto& prev_co = dag_state_->dag->router.get_compute(d);
                            if (prev_co.has_gpu()) {
                                ci = gpu::ComputeInput::from_gpu(prev_co.gpu, prev_co.layout);
                            } else {
                                all_dep_gpu = false;
                                ci = gpu::ComputeInput::from_cpu(prev_co.cpu, prev_co.layout);
                            }
                        } else {
                            all_dep_gpu = false;
                            ci = gpu::ComputeInput::from_cpu(
                                dag_state_->dag->router.get(d), LayoutKind::image);
                        }
                        multi_ci.push_back(std::move(ci));
                    }
                    // T-P1C：非全 GPU 输入时 forward_multi_device 的 cpu_fallback 会批内
                    // download —— 先关批，下载落批外（违 C2 的「为安全无条件 get_as_cpu」改走
                    // 下方唯一 CPU 出口且批外执行）。
                    // DX2：仅当确有 GPU 输入会被 fallback 下载时才关批（全 CPU 输入无下载）。
                    if (!all_dep_gpu) {
                        bool any_gpu_input = false;
                        for (auto& ci : multi_ci) {
                            if (ci.has_gpu()) { any_gpu_input = true; break; }
                        }
                        if (any_gpu_input) end_batch_for_cpu("fwd_multi_fallback");
                    }
                    auto fwd_r = op->forward_multi_device(multi_ci);
                    if (fwd_r.ok()) {
                        dag_state_->dag->router.store_compute(op_name, fwd_r.value());
                        continue;
                    }
                    // GPU 失败 → 回退 CPU（下方关批后再取）
                    // T-P3-2：静默 CPU 回退可见化（forward_multi_device 已尝试但失败）
                    diagnostics::note_gpu_fallback(
                        op->type().c_str(),
                        "forward_multi_device 失败 → 整段 CPU 多输入", fwd_r.message());
                } else if (use_gpu && deps.size() > 1) {
                    // T-P3-2：supports_gpu==false 的多输入算子（如 DetectHead）在 GPU
                    // 训练下恒走整段 CPU —— 记入台账，避免「GPU 链路却多输入全 CPU」无告警。
                    diagnostics::note_gpu_fallback(
                        op->type().c_str(),
                        "forward_multi: 算子无 GPU 支持 → 整段 CPU 多输入");
                }
                // T-P1C：中间层 CPU 读（含 GPU 失败回退）**必须**批外 —— 先 end_batch 再 get_as_cpu，
                // 否则批内 download 会 flush 拆批并计入 batch_io_dl。
                // DX2：多输入合并读回 —— 仅当至少一个 dep 需要 GPU→CPU 下载才关批
                //（全部已在 CPU ⇒ 无下载、不拆批）；需下载时一次 multi readback。
                {
                    bool any_dl = false;
                    for (auto& d : deps) {
                        if (dag_state_->dag->router.needs_gpu_download(d)) { any_dl = true; break; }
                    }
                    if (any_dl) end_batch_for_cpu("fwd_multi_cpu");
                }
                std::vector<Tensor> multi_inputs;
                {
                    diagnostics::download_site_scope site("fwd_multi_cpu");
                    for (auto& d : deps) {
                        if (!dag_state_->dag->router.has(d)) {
                            result.message = "DAGTrainer::run: 前向路由缺失 '" + d + "'";
                            return false;
                        }
                    }
                    // DX2：≥2 张需下载时走合并读回（Detect 三图）；否则逐名取（语义等价）
                    multi_inputs = dag_state_->dag->router.get_as_cpu_multi(deps);
                }
                auto r = op->forward_multi(multi_inputs);
                if (!r.ok()) {
                    result.message = "DAGTrainer::run: " + op_name + " forward 失败: " + r.message();
                    return false;
                }
                dag_state_->dag->router.store(op_name, r.value());
                continue;
            }

            // 单输入算子
            if (deps.empty()) {
                // source 算子：使用初始输入
                // GPU 路由：优先复用 Prologue 已上传的 GPU 源（零传输）；否则 from_cpu
                //（此时若仍在 Compute 段会记 batch_io("upload") —— Prologue 未命中才发生）。
                if (use_gpu && op->supports_gpu()) {
                    // T-P2：源输入未在 Prologue 上传时先关批预上传（批外）
                    if (!(dag_state_->dag->router.has_compute("input") &&
                          dag_state_->dag->router.get_compute("input").has_gpu())) {
                        end_batch_for_cpu("fwd_source_preupload");
                        (void)preupload_cpu_dep_to_gpu("input", input_4d, LayoutKind::image);
                    }
                    ensure_batch_for_gpu();
                    gpu::ComputeInput ci;
                    if (dag_state_->dag->router.has_compute("input") &&
                        dag_state_->dag->router.get_compute("input").has_gpu()) {
                        const auto& in_co = dag_state_->dag->router.get_compute("input");
                        ci = gpu::ComputeInput::from_gpu(in_co.gpu, in_co.layout);
                    } else {
                        ci = gpu::ComputeInput::from_cpu(input_4d, LayoutKind::image);
                    }
                    auto fwd_r = op->forward_device(ci);
                    if (fwd_r.ok()) {
                        // GPU 成功：存储 ComputeOutput（保持 GPU 数据，不下载）
                        dag_state_->dag->router.store_compute(op_name, fwd_r.value());
                        continue;
                    }
                    // GPU 失败 → 回退 CPU（下方关批）
                }
                end_batch_for_cpu("fwd_source_cpu");
                auto fwd = op->forward(input_4d);
                if (!fwd.ok()) {
                    result.message = "DAGTrainer::run: " + op_name + " 前向传播失败（" + fwd.message() + "）";
                    return false;
                }
                dag_state_->dag->router.store(op_name, fwd.value());
            } else {
                // 非 source 算子：从 router 获取输入
                const std::string& dep_name = deps[0];
                if (!dag_state_->dag->router.has(dep_name)) {
                    result.message = "DAGTrainer::run: 前向路由缺失 '" + dep_name + "'";
                    return false;
                }

                // GPU 路径：最少传输
                if (use_gpu && op->supports_gpu()) {
                    // T-P2：前层无 GPU → 先在关批窗口预上传（批外），再开批 from_gpu
                    {
                        bool dep_has_gpu = false;
                        bool dep_has_cpu = false;
                        LayoutKind dep_layout = LayoutKind::image;
                        if (dag_state_->dag->router.has_compute(dep_name)) {
                            const auto& prev_co = dag_state_->dag->router.get_compute(dep_name);
                            dep_has_gpu = prev_co.has_gpu();
                            if (!dep_has_gpu && prev_co.has_cpu()) {
                                dep_has_cpu = true;
                                dep_layout = prev_co.layout;
                            }
                        } else if (dag_state_->dag->router.has(dep_name)) {
                            dep_has_cpu = true;
                        }
                        if (!dep_has_gpu && dep_has_cpu) {
                            end_batch_for_cpu("fwd_preupload");  // 批已开着则先关，保证预上传在批外
                            const Tensor& cpu_dep = dag_state_->dag->router.has_compute(dep_name)
                                ? dag_state_->dag->router.get_compute(dep_name).cpu
                                : dag_state_->dag->router.get(dep_name);
                            (void)preupload_cpu_dep_to_gpu(dep_name, cpu_dep, dep_layout);
                        }
                    }
                    ensure_batch_for_gpu();
                    // 构造 ComputeInput：优先复用前层 GPU 数据（零传输）
                    gpu::ComputeInput ci;
                    bool dep_gpu = false;
                    if (dag_state_->dag->router.has_compute(dep_name)) {
                        const auto& prev_co = dag_state_->dag->router.get_compute(dep_name);
                        if (prev_co.has_gpu()) {
                            // 前层 GPU → 本层 GPU：零传输
                            ci = gpu::ComputeInput::from_gpu(prev_co.gpu, prev_co.layout);
                            dep_gpu = true;
                        } else {
                            // 前层 CPU → 本层 GPU：本层自行上传（1 次；预上传失败兜底）
                            ci = gpu::ComputeInput::from_cpu(prev_co.cpu, prev_co.layout);
                        }
                    } else {
                        // 前层只有 CPU 数据 → 本层自行上传（1 次）
                        ci = gpu::ComputeInput::from_cpu(
                            dag_state_->dag->router.get(dep_name), LayoutKind::image);
                    }

                    // T-P1C/T-P2：前层无 GPU 时 from_cpu 自传若在批内记 batch_io("upload")；
                    // 已由上方 preupload 在关批窗口消除主要来源，残余保持批内 C2 自传（可审计）。
                    (void)dep_gpu;
                    auto fwd_r = op->forward_device(ci);
                    if (fwd_r.ok()) {
                        // GPU 成功：存储 ComputeOutput（保持 GPU 数据，不下载）
                        dag_state_->dag->router.store_compute(op_name, fwd_r.value());
                        continue;
                    }
                    // GPU 失败 → 回退 CPU（下方关批后再 get_as_cpu）
                }

                // CPU 路径：获取 CPU 数据（如果前层是 GPU 则下载）—— T-P1C：**先关批**，
                // 终端/中间层读均不得在 Compute 段内 download（upsample 等 !supports_gpu 层
                // 是主要残余来源之一）。
                // DX2：仅当本层输入真需要 GPU→CPU 下载才关批（已在 CPU ⇒ 不拆批）。
                if (dag_state_->dag->router.needs_gpu_download(dep_name)) {
                    end_batch_for_cpu("fwd_single_cpu");
                }
                Tensor fwd_input;
                {
                    diagnostics::download_site_scope site("fwd_single_cpu");
                    fwd_input = dag_state_->dag->router.get_as_cpu(dep_name);
                }
                auto fwd = op->forward(fwd_input);
                if (!fwd.ok()) {
                    result.message = "DAGTrainer::run: " + op_name + " 前向传播失败（" + fwd.message() + "）";
                    return false;
                }
                dag_state_->dag->router.store(op_name, fwd.value());
            }
        }
        // ══════════════════════════════════════════════════════════════════
        // Epilogue（end_batch_submit **之后**）：Compute 段结束，一次同步已提交。
        // 终端预测的 get_as_cpu(last_name) 由调用方在本 lambda 返回后执行
        //（run() 检测/通用分支均在 forward_once 成功返回后才取预测）——
        // 整段下载落在 Epilogue，不进批。T-P1C 守卫：调用点 note_terminal_prediction_read。
        // ══════════════════════════════════════════════════════════════════
        if (use_gpu) {
            auto& ctx = compute::compute_context::instance();
            if (ctx.available() && ctx.dispatcher() && ctx.dispatcher()->is_batching()) {
                // R8：批尾 end_batch_submit 的 submit_and_wait 计入 compute_batch
                diagnostics::segment_timer seg("compute_batch");
                ctx.dispatcher()->end_batch_submit();
            }
        }
        out_last = dag_state_->dag->operator_names.back();
        return dag_state_->dag->router.has(out_last);
    };

    // ── 复用步骤：按逆拓扑执行一次反向（整批或单样本梯度，由 grad_router[终端] 决定）──
    // device=RHI 时尝试 GPU backward（仅单输入、有 backward_gpu_impl 的算子）
    // T-P1A 三段式：
    //   Prologue — begin_batch 之前：终端梯度若仅 CPU 且首层反向将走 GPU → 上传一次；
    //              权重驻留已在同步 forward Prologue 预热（optimizer.step 尚未发生，
    //              version 未变 ⇒ 批内 ensure 为 0 字节）
    //   Compute  — 批内仅 GPU↔GPU / C2 自传；参数梯度只写 GPU scratch，批内禁 download（T-P1B）
    //   Epilogue — end_batch 之后：① flush_param_grads_to_parameters（参数梯度批尾 readback）
    //              ② optimizer.step（CPU）
    auto backward_once = [&](const std::string& last_name) -> bool {
        // R9 归因：反向整段独占计时（内部 close_drain/compute_batch/grad_epilogue
        // 等既有键自动扣除；反向 Prologue 终端梯度上行此前本就无键 ⇒ 归入本键）
        attr_segment_timer attr_bwd("bwd_overhead");
        // T-P1C：与 forward_once 同构的批段控制 —— 中间层 get_as_cpu / run_gpu_backward
        // 的 dX 下载 / sync_cpu_backward_cache 一律先关批再取，下载落批外。
        // DX2 惰性开批：与前向对称，初始未开批。
        bool batch_ended_early_b = false;
        auto ensure_batch_for_gpu_b = [&]() {
            if (!use_gpu) return;
            auto& ctx = compute::compute_context::instance();
            if (!ctx.available() || !ctx.dispatcher()) return;
            if (!ctx.dispatcher()->is_batching()) {
                ctx.dispatcher()->begin_batch();
                batch_ended_early_b = false;
            }
        };
        auto end_batch_for_cpu_b = [&](const char* site) {
            if (!use_gpu) return;
            auto& ctx = compute::compute_context::instance();
            if (ctx.available() && ctx.dispatcher() && ctx.dispatcher()->is_batching()) {
                // R8：关批（含批尾 submit_and_wait）计入 close_drain
                diagnostics::segment_timer seg("close_drain");
                // T5-R0：拆批站点墙钟 + 窗口内 batch_tail 等待增量（同前向 lambda）
                const uint64_t fw0 =
                    rhi::fence_wait_us(rhi::fence_wait_kind::batch_tail);
                const auto tw0 = std::chrono::steady_clock::now();
                ctx.dispatcher()->end_batch_submit();
                const auto tw1 = std::chrono::steady_clock::now();
                const uint64_t fw1 =
                    rhi::fence_wait_us(rhi::fence_wait_kind::batch_tail);
                t5_note_split(site,
                              static_cast<uint64_t>(std::chrono::duration_cast<
                                  std::chrono::microseconds>(tw1 - tw0).count()),
                              fw1 >= fw0 ? fw1 - fw0 : 0);
                // DX2：与前向同口径记拆批；N3：split_site 分桶
                diagnostics::note_batch_split(site);
                batch_ended_early_b = true;
            }
        };

        // ══════════════════════════════════════════════════════════════════
        // Prologue（begin_batch **之前**）
        // ══════════════════════════════════════════════════════════════════
        { // R9 归因（第二轮细拆）：反向启动准备段独占计时——清残批/终端梯度上行/
          // 权重再确认/消费者表构建/辅助 lambda 构造；至循环前闭合。
            attr_segment_timer attr_bpro("bwd_prologue");
        if (use_gpu) {
            auto& ctx = compute::compute_context::instance();
            if (ctx.available()) {
                // 防御：残留批（上一轮 early-return）先清
                if (ctx.dispatcher() && ctx.dispatcher()->is_batching()) {
                    ctx.dispatcher()->end_batch_submit();
                }
                // T-P1B：新一轮反向开始前丢弃任何未 flush 的残留 pending
                //（防御：上一轮 backward_once 若 early-return 未走到 Epilogue）
                for (auto& op : operators) {
                    if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get())) {
                        gop->clear_pending_param_grads();
                    }
                }

                // 终端梯度：loss 产出后仅存 CPU（run() 的 grad_router.store）。
                // 若末端算子将走 GPU 常驻反向，先上传一次，避免批内首层 upload。
                // 末端是 CPU 算子（如 DetectHead）时 get_as_cpu 优先命中 CPU map，
                // 预上传不改变其取数路径（C1 安全）；故仅在「无 GPU 梯度且将走 GPU」时传。
                bool end_will_gpu = false;
                {
                    auto& ops = dag_state_->dag->operators;
                    if (!ops.empty()) {
                        const std::string& en = dag_state_->dag->operator_names.back();
                        auto edeps = runtime::DAGBuilder::get_dependencies(
                            en, dag_state_->connections);
                        if (edeps.size() <= 1 && ops.back()->supports_gpu()) {
                            end_will_gpu = true;
                        }
                    }
                }
                if (end_will_gpu && dag_state_->grad_router.has(last_name) &&
                    (!dag_state_->grad_router.has_compute(last_name) ||
                     !dag_state_->grad_router.get_compute(last_name).has_gpu())) {
                    // DX1：终端梯度预传 + 权重再确认同处批量窗口（与前向 Prologue 对称）
                    compute::compute_context::upload_batch_scope batch_uploads(ctx);
                    diagnostics::prologue_upload_scope prologue_scope;
                    const Tensor& g_cpu = dag_state_->grad_router.get(last_name);
                    if (g_cpu.size() > 0 && g_cpu.ndim() > 0) {
                        gpu::GpuTensor g_gpu;
                        // P2：终端梯度（fp32 清洗 + ×S 后）上传进反向链 ⇒ 存储随精度
                        // 状态（ON 时转换收口①：fp32×S → packed fp16，方案 §3.1/§4）
                        if (ctx.allocate_gpu_tensor(g_gpu, g_cpu.size(), LayoutKind::image,
                                                    ctx.active_dtype())) {
                            g_gpu.set_host(g_cpu.values(), LayoutKind::image);
                            g_gpu.set_shape(
                                std::vector<size_t>(g_cpu.shape().begin(),
                                                    g_cpu.shape().end()));
                            // 批外上传：只记 bytes_up，不记 batch_io
                            if (ctx.upload_to_gpu(g_gpu)) {
                                dag_state_->grad_router.store_compute(
                                    last_name,
                                    gpu::ComputeOutput::gpu_result(g_gpu, LayoutKind::image));
                                // 保留 CPU 侧：get_as_cpu 优先命中 CPU ⇒ 末端若回退
                                // CPU 仍读到原值（不 erase，与 store_compute 成对无强制）
                            }
                        }
                    }
                    // 权重再确认（forward Prologue 已热；此处幂等，version 未变 0 字节）
                    for (auto& op : operators) {
                        if (!op->supports_gpu()) continue;
                        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get())) {
                            gop->warm_prologue_params(op->layout());
                        }
                    }
                } else {
                    // 无终端梯度预传：仍做幂等权重再确认；同处批量窗口（version 未变 0 字节）
                    compute::compute_context::upload_batch_scope batch_uploads(ctx);
                    diagnostics::prologue_upload_scope prologue_scope;
                    for (auto& op : operators) {
                        if (!op->supports_gpu()) continue;
                        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get())) {
                            gop->warm_prologue_params(op->layout());
                        }
                    }
                }
                // DX2 惰性开批：Prologue 不 begin_batch —— 首个 GPU 反向经
                // ensure_batch_for_gpu_b 再开（与前向对称，避免空拆批）。
            }
        }
        }  // ← R9 bwd_prologue 计时结束（辅助 lambda/消费者表在本 scope 外定义，
            //    供循环内引用；其构造耗时归入 bwd_overhead 残差）

        // ── GPU 权威写回的唯一出口（X1 修复）──
        // 原因：`TensorRouter::get_as_cpu()` 的取数顺序是「先 CPU map（size()>0 即返回）、缺失才用
        // compute 侧（下载 GPU / 取 cpu 字段）」。而本反向循环的 GPU 常驻路径**只写 compute 侧**；
        // 同一个上游名字若早先被 CPU 路径算子写过（yolov8 里 name「6」被 Concat(node11，多输入⇒CPU)
        // 与 conv2d(node7，有 backward_gpu_tensor⇒GPU) 先后消费，反向降序使 CPU 写在前），CPU 侧
        // 就残留旧值并在后续 `get_as_cpu` 中**优先命中** ⇒ 少累加、静默丢梯度（不报错、不崩溃）。
        // 故「以 GPU 为权威写回」必须同时让 CPU 侧失效：`erase_cpu` 只删 CPU 条目，compute 侧（权威
        // GPU 值）不动 ⇒ `has()`（= tensors_ || compute_outputs_）保持为真，反向路径的 has() 门不受影响。
        // 收进单一 lambda 的用意：`store_compute` 与 `erase_cpu` 是**成对不变量**，三处写回点无法只做一半
        // （此前 X1 正是"只写一半"的形态：写回点遗漏失效 ⇒ 语义无声退化为"读到旧值"）。
        // CPU 写回路径（下方 `store(...)` + `store_compute(cpu_result(...))`）不经过本出口：权威天然回到 CPU 侧。
        auto store_gpu_authoritative = [&](const std::string& name,
                                           const gpu::ComputeOutput& co) {
            dag_state_->grad_router.store_compute(name, co);
            dag_state_->grad_router.erase_cpu(name);
        };

        // ── N3 合并：关批窗口内「上游仅 CPU 梯度」的一次性批量预传 ──
        // 反向从高到低扫：凡 GPU 常驻候选（单输入 + supports_gpu + GpuOperator + 本层有梯度）
        // 且其上游已有 CPU 权威、尚无 GPU 梯度 ⇒ 在**同一已关批窗口**内全部上传。
        // 随后这些算子的累加命中 case1（上游已有 GPU），不再逐个 end_batch（原 bwd_accum）。
        // 批已开时不扫（upload 违 C2 批内禁 IO）；上传失败的条目留给算子内 case2 兜底。
        // 时点：多输入 CPU 算子（Concat/Detect）在反向更早把 CPU 梯度写进各上游之后、
        // 首个 GPU 常驻算子开批之前 —— 此刻一次扫即可覆盖其后整段 GPU 链。
        auto drain_preupload_cpu_upstream_grads = [&]() {
            // R9 归因（第二轮细拆）：drain 搬运（候选扫描 + CPU→GPU 梯度上行）按调用累计
            attr_segment_timer attr_drain("bwd_drain");
            if (!use_gpu) return;
            auto& dctx = compute::compute_context::instance();
            if (!dctx.available() || !dctx.dispatcher() || dctx.dispatcher()->is_batching()) {
                return;  // 仅在已关批窗口执行（开批中 upload 违 C2）
            }
            // R3：本窗全部待传上游梯度一个 upload_batch_scope —— 一次 flush（R1 后 1 次终点 wait）
            compute::compute_context::upload_batch_scope drain_scope(dctx);
            for (int di = static_cast<int>(operators.size()) - 1; di >= 0; --di) {
                const std::string& dop_name = dag_state_->dag->operator_names[di];
                auto& dop = operators[di];
                if (!dop->supports_gpu()) continue;
                if (dynamic_cast<gpu::GpuOperator*>(dop.get()) == nullptr) continue;
                auto ddeps = runtime::DAGBuilder::get_dependencies(
                    dop_name, dag_state_->connections);
                if (ddeps.size() != 1) continue;
                // N3：不查 has(dop_name) —— 本层自身梯度可能尚未由下游写入，
                // 但上游（deps[0]）的 CPU 权威梯度往往已由更早的 CPU 消费者写好；
                // 此刻预传即可让该算子到达时命中 case1。
                const std::string& up = ddeps[0];
                if (dag_state_->grad_router.has_compute(up) &&
                    dag_state_->grad_router.get_compute(up).has_gpu()) {
                    continue;  // 上游已在 GPU：case1，无需预传
                }
                if (!dag_state_->grad_router.has(up)) continue;  // 两侧皆无：③ 首次写入
                const Tensor up_cpu = dag_state_->grad_router.get_as_cpu(up);
                if (up_cpu.size() == 0 || up_cpu.ndim() == 0) continue;
                gpu::GpuTensor up_gpu;
                // P2：drain 预传（消费者未定）⇒ 存储随精度状态；与某消费者锚不一致
                // 时由该算子 backward_gpu_tensor 的 dtype 守卫回退 CPU（安全不静默）
                if (!dctx.allocate_gpu_tensor(up_gpu, up_cpu.size(), LayoutKind::image,
                                              dctx.active_dtype())) continue;
                up_gpu.set_host(up_cpu.values(), LayoutKind::image);
                up_gpu.set_shape(up_cpu.shape());
                {
                    diagnostics::upload_site_scope site("bwd_accum_drain");
                    if (!dctx.upload_to_gpu(up_gpu)) continue;
                }
                // 保留 CPU 侧：与②同型；后续 store_gpu_authoritative 会 erase_cpu
                dag_state_->grad_router.store_compute(
                    up, gpu::ComputeOutput::gpu_result(up_gpu, LayoutKind::image));
            }
        };

        // ── R6：关批窗内预下载「消费者均已处理」的 GPU-only 梯度 ──
        // 反向拓扑下，到达 oi 时 index>oi 的算子（当前算子的全部消费者）已完成。
        // 对 ki<oi：仅当 name_ki 的**全部**消费者 index 都 > oi 时，grad[ki] 已终态，
        // 可安全 get_as_cpu+store 到 CPU map ⇒ 后续 needs_gpu_download==false，
        // 不再因 bwd_grad_in 关批（减少 open→close 次数）。
        // 未满足消费者条件的名字**不**预取（可能仍被 index∈(ki,oi] 的消费者累加）。
        // 必须在已关批窗口调用（download 违 batch_io 若在批内）。
        std::vector<std::vector<int>> consumers_of(operators.size());
        for (size_t ci = 0; ci < operators.size(); ++ci) {
            auto cdeps = runtime::DAGBuilder::get_dependencies(
                dag_state_->dag->operator_names[ci], dag_state_->connections);
            for (const auto& d : cdeps) {
                for (size_t si = 0; si < operators.size(); ++si) {
                    if (dag_state_->dag->operator_names[si] == d) {
                        consumers_of[si].push_back(static_cast<int>(ci));
                        break;
                    }
                }
            }
        }
        auto drain_download_completed_gpu_grads = [&](int current_oi) {
            // R9 归因（第二轮细拆）：终态 GPU-only 梯度取回（get_as_cpu 下载）按调用累计
            attr_segment_timer attr_drain("bwd_drain");
            if (!use_gpu) return;
            auto& dctx = compute::compute_context::instance();
            if (!dctx.available() || !dctx.dispatcher() || dctx.dispatcher()->is_batching()) {
                return;  // 仅已关批窗口
            }
            for (int ki = 0; ki <= current_oi; ++ki) {
                const std::string& kn = dag_state_->dag->operator_names[ki];
                if (!dag_state_->grad_router.needs_gpu_download(kn)) continue;
                bool all_consumers_done = true;
                for (int c : consumers_of[ki]) {
                    if (c <= current_oi) { all_consumers_done = false; break; }
                }
                if (!all_consumers_done) continue;
                const Tensor g = dag_state_->grad_router.get_as_cpu(kn);
                if (g.size() > 0 && g.ndim() > 0) {
                    // 同时写 CPU map：needs_gpu_download 查 tensors_ 优先 ⇒ 之后不再关批
                    dag_state_->grad_router.store(kn, g);
                }
            }
        };

        for (int oi = static_cast<int>(operators.size()) - 1; oi >= 0; --oi) {
            const std::string& op_name = dag_state_->dag->operator_names[oi];
            auto& op = operators[oi];
            if (!dag_state_->grad_router.has(op_name)) continue;

            // ── GPU 常驻反向路径（Task 6 / S6「DAGTrainer 反向设备感知路径」）──
            // 设备一致性契约：GPU 算子假设前/后层都是 GPU —— 上游梯度优先复用 GPU 数据（零传输），
            // GPU 侧缺失时本层自行从 CPU 侧上传一次；两侧皆无 ⇒ 本层无梯度需求，落到下方既有 CPU
            // 路径（不静默 continue、不报错）。输出侧以 store_compute 把 dX 写回上游，使反向链
            // 保持 GPU 驻留（梯度不出 GPU）。
            // use_gpu == false 时整段不执行 ⇒ 纯 CPU 训练行为与改动前逐位一致（见 D2 不变性证明：
            // get_as_cpu 第一步即查 CPU map、有则直接返回，而 use_gpu==false 时 compute 侧恒空）。
            //
            // 位置：必须在下面 `grad_in` 取值**之前**（否则新路径会先把 GPU 侧梯度下载一次，违背
            //       最少传输）、在 has() 门**之后**、在既有 run_gpu_backward 分支（"算完下载回 CPU"
            //       的旧形态）之前 —— 优先"不出 GPU"的新形态，失败再落到旧形态。
            // ⚠️ deps 必须在**本块内**自行声明：既有 `deps` 的声明位于本插入点之后（run_gpu_backward
            //    分支前），直接引用会 C2065；故此处命名 deps_g 以区分。
            auto deps_g = runtime::DAGBuilder::get_dependencies(op_name, dag_state_->connections);
            // P1-A G1（2026-10-20）：条件 `== 1` → `<= 1`，deps==0 的**源算子**也走 GPU
            // 常驻反向。旧 T-P3-1 曾以 `==1` 避开 deps_g 空下标与 fan-out 计数门：
            // ① 空下标——本刀在下方两处 deps_g[0] 消费点补 `size()==1` 守卫；
            // ② 源算子语义——dX 无上游可写，旧通道 deps==0 分支本就直接丢弃 dX；
            //    常驻路径跳过上游累加即同语义（gpu_dx 随局部量释放）。参数梯度两侧
            //    同为 pending→epilogue 读回（conv2d 的 backward_gpu_impl 本就是
            //    upload dy + backward_gpu_tensor + download dX 的包装，源层改常驻 =
            //    纯删除 dy 往返上传与「算完即弃」的 dX 下载，同核位级一致）；
            // ③ fan-out 计数门期望 64→96（源层 c1 也进新块，精确值断言语义不变）。
            // Phase 0 取证：源层 run_gpu_backward = bwd_oc_run_conv2d 186.5 ms/步（A 轨）。
            { // R9 归因（第二轮细拆）：GPU 常驻反向路径独占计时（dy 解析/自上传/
              // backward_gpu_tensor 录制/上游累加；内部 bwd_drain/close_drain 自动扣除）
                attr_segment_timer attr_gpu("bwd_gpu_core");
            if (use_gpu && deps_g.size() <= 1 && op->supports_gpu()) {
                if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get())) {
                    auto& ctx = compute::compute_context::instance();
                    gpu::GpuTensor g_grad;
                    bool have_grad = false;

                    // ① 设备一致性（复用）：上游梯度已在 GPU 上 → 零传输共享
                    if (ctx.available() && dag_state_->grad_router.has_compute(op_name)) {
                        const auto& co = dag_state_->grad_router.get_compute(op_name);
                        if (co.has_gpu()) {
                            g_grad = co.gpu.share_buffer();
                            have_grad = true;
                        }
                    }
                    // ② 设备一致性（自上传）：GPU 侧无 → **关批窗口**预上传（批外，P2-4）
                    if (!have_grad && ctx.available() && dag_state_->grad_router.has(op_name)) {
                        const Tensor& g_cpu = dag_state_->grad_router.get(op_name);
                        // P2：dy 存储随本算子反向锚（与 backward_gpu_tensor 同轴——
                        // 前向驻留缓存 dtype / 否则精度状态；OFF 恒 fp32 零变化）
                        const gpu::GpuDType gdt = gop->backward_anchor_dtype();
                        if (g_cpu.size() > 0 && g_cpu.ndim() > 0 &&
                            ctx.allocate_gpu_tensor(g_grad, g_cpu.size(), LayoutKind::image, gdt)) {
                            g_grad.set_host(g_cpu.values(), LayoutKind::image);
                            g_grad.set_shape(g_cpu.shape());
                            // 先确保批关闭（Prologue 后未开批 / 上一算子关批后），上传不进 batch_io
                            end_batch_for_cpu_b("bwd_grad");
                            {
                                // R3：单条自传也包 scope（批外；内层若已有外窗则 no-op）
                                compute::compute_context::upload_batch_scope one(ctx);
                                diagnostics::upload_site_scope site("bwd_grad_prologue");
                                have_grad = ctx.upload_to_gpu(g_grad);
                            }
                            if (have_grad) {
                                // 驻留到 grad_router.compute，后续同名梯度零传输复用
                                dag_state_->grad_router.store_compute(
                                    op_name,
                                    gpu::ComputeOutput::gpu_result(g_grad, LayoutKind::image));
                                // 保留 CPU 侧：与 Prologue 终端梯度同型（不 erase）
                            }
                        }
                    }
                    // ③ 两侧皆无（have_grad 仍为 false）⇒ 落到下方既有路径，不 continue、不报错

                    // N3 合并入口：当前批已关 ⇒ 一次性预传**后续全部** GPU 候选的仅 CPU 上游梯度，
                    // 使整段 GPU 链的累加命中 case1（批外共享同一关批窗口，不再逐算子 end_batch）。
                    // 批已开则跳过（开批中不得 upload）；本算子仍有单算子 pre 兜底。
                    drain_preupload_cpu_upstream_grads();

                    // 单算子兜底：drain 未覆盖（批曾开 / drain 之后才出现的 CPU 梯度）
                    // P1-A G1：deps_g 空（源算子）无上游可预传，整段跳过（deps_g[0] 守卫）
                    if (have_grad && deps_g.size() == 1) {
                        const std::string& upstream_pre = deps_g[0];
                        const bool upstream_gpu =
                            dag_state_->grad_router.has_compute(upstream_pre) &&
                            dag_state_->grad_router.get_compute(upstream_pre).has_gpu();
                        if (!upstream_gpu && dag_state_->grad_router.has(upstream_pre)) {
                            // 批开时先关一次（本拆批不可避免），再 drain 全量（不只本上游）
                            // —— 关窗后一次扫完，后续算子不再重复 bwd_accum_pre。
                            end_batch_for_cpu_b("bwd_accum_pre");  // 批已关则 no-op 不计
                            drain_preupload_cpu_upstream_grads();
                            // drain 覆盖失败时仍上传本上游（保持正确性兜底）
                            const bool up2_gpu =
                                dag_state_->grad_router.has_compute(upstream_pre) &&
                                dag_state_->grad_router.get_compute(upstream_pre).has_gpu();
                            if (!up2_gpu) {
                                const Tensor up_cpu =
                                    dag_state_->grad_router.get_as_cpu(upstream_pre);
                                gpu::GpuTensor up_gpu;
                                // P2：预传的上游梯度将与本层 gpu_dx 在 add_gpu 配对累加
                                // ⇒ 存储随 g_grad（=本层反向锚），防双操作数 dtype 错配
                                if (up_cpu.size() > 0 && up_cpu.ndim() > 0 &&
                                    ctx.allocate_gpu_tensor(up_gpu, up_cpu.size(),
                                                             LayoutKind::image,
                                                             g_grad.dtype())) {
                                    up_gpu.set_host(up_cpu.values(), LayoutKind::image);
                                    up_gpu.set_shape(up_cpu.shape());
                                    bool up_ok = false;
                                    {
                                        // R3：单条兜底预传包 scope（批外；已有外窗则 no-op）
                                        compute::compute_context::upload_batch_scope one(ctx);
                                        diagnostics::upload_site_scope site("bwd_accum_pre");
                                        up_ok = ctx.upload_to_gpu(up_gpu);
                                    }
                                    if (up_ok) {
                                        dag_state_->grad_router.store_compute(
                                            upstream_pre,
                                            gpu::ComputeOutput::gpu_result(up_gpu,
                                                                           LayoutKind::image));
                                    }
                                }
                            }
                        }
                    }

                    ensure_batch_for_gpu_b();
                    if (have_grad) {
                        auto gb = gop->backward_gpu_tensor(g_grad);
                        // 遥测（Task 7 Step 1b 运行时门禁）：记录「GPU 常驻反向」入口**确实被走到**
                        // 及其成败。这是「新路径被走到」与「静默回退到 CPU」唯一可断言的运行时分界：
                        // dispatch 计数是粗粒度代理（无法区分本块与下方旧 run_gpu_backward 通道，
                        // 后者同样会 dispatch），参数梯度/loss 对拍又无法察觉"换条路也算对"。
                        diagnostics::note_gpu_resident_backward(op->type().c_str(), gb.ok());
                        if (gb.ok()) {
                            auto gpu_dx = gb.value();
                            if (deps_g.empty()) {
                                // P1-A G1：源算子（deps==0）——dX 无上游可写，与旧通道
                                // deps==0 分支同语义（dX 直接丢弃，GPU 缓冲随局部量释放）；
                                // 参数梯度已写 pending，由 Epilogue 统一读回。批保持开启
                                // 交还主循环（与 deps==1 成功路径不拆批同型）。
                                continue;
                            }
                            const std::string& upstream_name = deps_g[0];

                            // 上游累加（反向是**累加**语义：一个名字可被多条路径消费），按设备方向三态：
                            //  ① 上游已有 GPU 梯度 → 在 GPU 上累加（零传输）
                            //  ② 上游只有 CPU 侧梯度 → 本层上传后累加（保持"GPU 算子传出 GPU 数据"）
                            //  ③ 上游两侧皆无 → 首次写入（既有梯度存在时**绝不覆盖**，见下）
                            //
                            // ⚠️ 三态写回**全部是 GPU 权威写回**（走 `store_gpu_authoritative`：写
                            //    compute 侧 + 让 CPU 侧失效）。漏掉失效 = X1（见该 lambda 上方说明）。
                            bool accumulated = false;
                            if (dag_state_->grad_router.has_compute(upstream_name) &&
                                dag_state_->grad_router.get_compute(upstream_name).has_gpu()) {
                                const auto& prev = dag_state_->grad_router.get_compute(upstream_name);
                                auto sum = operators::ElementwiseAddOperator::add_gpu(prev.gpu, gpu_dx);
                                if (sum.ok()) {
                                    store_gpu_authoritative(upstream_name,
                                        gpu::ComputeOutput::gpu_result(sum.value(), prev.layout));
                                    accumulated = true;
                                }
                            }
                            if (!accumulated && dag_state_->grad_router.has(upstream_name)) {
                                // CPU 优先取值（get_as_cpu 第一步查 CPU map、缺失才从 GPU 取回一次）
                                // T-P1C/DX2：get_as_cpu 可能 download、随后 upload_to_gpu 必须批外
                                // —— 上传前必关批（仅 CPU 命中时也不得把 upload 留在 Compute 段）。
                                end_batch_for_cpu_b("bwd_accum");
                                const Tensor up_cpu = [&]() {
                                    diagnostics::download_site_scope site("bwd_case2_accum");
                                    return dag_state_->grad_router.get_as_cpu(upstream_name);
                                }();
                                gpu::GpuTensor up_gpu;
                                // P2：case2 上传的上游梯度与 gpu_dx 在 add_gpu 配对
                                // ⇒ 存储随 gpu_dx（防双操作数 dtype 错配）
                                if (up_cpu.size() > 0 && up_cpu.ndim() > 0 &&
                                    ctx.allocate_gpu_tensor(up_gpu, up_cpu.size(),
                                                             LayoutKind::image,
                                                             gpu_dx.dtype())) {
                                    up_gpu.set_host(up_cpu.values(), LayoutKind::image);
                                    up_gpu.set_shape(up_cpu.shape());
                                    {
                                        // R3：单条 case2 累加前自传包 scope（批外；已有外窗则 no-op）
                                        compute::compute_context::upload_batch_scope one(ctx);
                                        diagnostics::upload_site_scope site("bwd_case2_accum");
                                        if (ctx.upload_to_gpu(up_gpu)) {
                                            auto sum = operators::ElementwiseAddOperator::add_gpu(up_gpu, gpu_dx);
                                            if (sum.ok()) {
                                                store_gpu_authoritative(upstream_name,
                                                    gpu::ComputeOutput::gpu_result(sum.value(), LayoutKind::image));
                                                accumulated = true;
                                            }
                                        }
                                    }
                                }
                            }
                            if (!accumulated) {
                                // ③ 首次写入：**仅当**该名字两侧皆无梯度时才写。
                                //    has() 为真而 ①/② 均失败（分配/上传/累加失败）说明已有梯度存在 ——
                                //    此时直接 store_compute 会把既有梯度**覆盖**掉（= 静默少累加），
                                //    故保留旧值 + 告警，绝不用新值覆盖。
                                if (!dag_state_->grad_router.has(upstream_name)) {
                                    // 首次写入 ⇒ CPU 侧本无条目，erase_cpu 为幂等空操作；仍走同一出口，
                                    // 使"每个 GPU 权威写回点都失效 CPU 侧"这一不变量无例外。
                                    store_gpu_authoritative(upstream_name,
                                        gpu::ComputeOutput::gpu_result(gpu_dx, LayoutKind::image));
                                } else {
                                    print(MES::_war, "DAGTrainer: " + upstream_name +
                                          " GPU 梯度累加失败（既有梯度保留，本层贡献未合并）");
                                }
                            }
                            continue;   // GPU 路径成功 → 跳过下方既有 CPU 路径（含旧 run_gpu_backward 通道）
                        }
                        // 新块入口已命中（上面 note_gpu_resident_backward 记了一次失败尝试）但
                        // `backward_gpu_tensor` 失败 ⇒ 落到下方既有路径。
                        // T-P1B C1：丢弃本层（复合含子树）已写入的 pending 参数梯度，
                        // 防「GPU 部分成功 pending + 随后 CPU 再累加」双重累加。
                        gop->clear_pending_param_grads();
                        // 回退可见化（S7）：按 (算子, 类别) 首次打印 + 累计计数。
                        diagnostics::note_gpu_fallback(
                            op->type().c_str(), "backward_once: backward_gpu_tensor 失败 → 既有路径",
                            gb.message());
                    } else {
                        // 结构上适用（单输入 + supports_gpu + 是 GpuOperator + has() 门通过）却
                        // **梯度两侧都不可用** ⇒ 本层 GPU 常驻反向无法进行，静默落到下方既有路径。
                        // 这正是「GPU 覆盖率上不去但零告警」的典型形态 ⇒ 记入回退台账（按组合去重）。
                        diagnostics::note_gpu_fallback(
                            op->type().c_str(), "backward_once: GPU 常驻反向不可用（梯度两侧均无）");
                    }
                    // GPU 路径不可用/失败 → 落到下方既有路径（含既有 run_gpu_backward 通道）
                }
            }
            }  // ← R9 bwd_gpu_core 计时结束

            { // R9 归因（第二轮细拆）：CPU 反向路径独占计时——grad_in 取回/旧
              // run_gpu_backward 通道/CPU backward_multi 与上游梯度合并（内部
              // bwd_drain/close_drain 自动扣除）。R4 P2-④：其间的 GPU 多输出常驻
              // 反向段已另立独占键 bwd_gpu_multi（本作用域内嵌套，析构自动扣除
              // ⇒ 本桶残差不再吞 GPU 多输出段；既有键零挪动）。
                attr_segment_timer attr_cpu("bwd_cpu_path");
            // CPU 侧取值：CPU 优先，CPU 侧无则自行从 GPU 侧取回一次（get_as_cpu）。
            // 值语义（非引用）：get_as_cpu 可能返回下载得到的临时张量。
            // D2 契约：`has()` 同时覆盖两侧而 `get()` 只查 CPU map ⇒ store_compute 之后
            // has 为真而 get 返回空张量（静默错值），故此处必须用 get_as_cpu。
            // T-P1C：dy 仅 GPU 时本读会批内 download —— 先关批（GPU 常驻路径失败后的
            // 中间层读/无 backward_gpu_tensor 算子的主要残余来源）。
            // DX2：仅当梯度真需要 GPU→CPU 下载才关批（CPU 已权威 ⇒ 不拆批）。
            // R6：关批后预下载终态 GPU-only 梯度，降低后续 bwd_grad_in 拆批次数。
            if (dag_state_->grad_router.needs_gpu_download(op_name)) {
                end_batch_for_cpu_b("bwd_grad_in");
                drain_download_completed_gpu_grads(oi);
            }
            const Tensor grad_in = [&]() {
                // R9 归因（第三轮细拆）：本层梯度读回独占计时（get_as_cpu 下载/取值；
                // 关批段在 close_drain、终态预下载在 bwd_drain，均已在别键入账）
                attr_segment_timer attr_fetch("bwd_grad_fetch");
                diagnostics::download_site_scope site("bwd_grad_in");
                return dag_state_->grad_router.get_as_cpu(op_name);
            }();

            // 反向策略：优先 GPU backward（根因修复后可用且不崩），失败回退精确 CPU。
            // 根因说明：原先 conv/silu 的 GPU forward 不填充自身 CPU 反向缓存
            //       (cached_input_/cached_col_/sigmoid/output)，导致 GPU backward
            //       上传空缓存必然失败 → 回退 CPU backward 又读空 cached_col_ 越界崩。
            //       现 GPU forward 已缓存输入镜像并补齐 CPU 反向缓存，两边都安全。
            // 注：GPU 反向求和顺序与 CPU(AVX gemm/FMA) 不同，其浮点舍入差会在单图
            //       过拟合的确定性混沌下被逐轮放大，使末轮 loss 相对 CPU 有偏差（实测
            //       ≈9.8 vs 8.68）；这是异构浮点路径的固有精度差异，非崩溃/功能缺陷。
            auto deps = runtime::DAGBuilder::get_dependencies(op_name, dag_state_->connections);
            { // R9 归因（第三轮细拆）：旧通道段——run_gpu_backward（GPU 算完 dX 下载
              // 回 CPU + 上游合并）。P1-A（2026-10-20）后本段客源收口：G1 使 deps==0
              // 源算子改走 bwd_gpu_core 常驻（成功即 continue 不再进本段）；G2 把
              // sync_cpu_backward_cache_from_gpu 迁至下方 !gpu_multi_done 真回退点
              // ⇒ 生产全 GPU 命中时本键趋 0；仅 run_gpu_backward 失败回退型残留。
                attr_segment_timer attr_old("bwd_old_channel");
            if (use_gpu && deps.size() <= 1 && op->supports_gpu()) {
                auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get());
                if (gop) {
                    // P1-A 取证分桶（动态键，纯增量，T4-R0 同款）：旧通道客源按算子类型
                    // 拆耗时 —— "bwd_oc_run_<type>" 装 run_gpu_backward 本体（GPU 算 +
                    // 下载），嵌套于 bwd_old_channel 自动扣除 ⇒ 父键降为残差、
                    // Σ分段键守恒。桶串须活到 attr 析构之后（裸指针 key_ 约定）。
                    const std::string oc_run_bucket = "bwd_oc_run_" + op->type();
                    // T-P1C：旧通道 run_gpu_backward 的 dX download 已在上方关批后执行
                    auto gpu_bwd = [&]() {
                        attr_segment_timer attr_oc(oc_run_bucket.c_str());
                        diagnostics::download_site_scope site("bwd_run_gpu");
                        return gop->run_gpu_backward(grad_in);
                    }();
                    if (gpu_bwd.ok()) {
                        // GPU backward 成功，结果已下载为 CPU Tensor
                        auto grad_input = gpu_bwd.value();
                        if (deps.size() == 1) {
                            const std::string& upstream_name = deps[0];
                            if (dag_state_->grad_router.has(upstream_name)) {
                                // D2 契约：CPU 优先取值、CPU 侧无则从 GPU 取回一次
                                diagnostics::download_site_scope site("bwd_upstream_add");
                                // D2「权威标记」：一个上游名字的梯度可能被 GPU 算子与 CPU 算子
                                // 同时累加（yolov8 head 区的 Concat/C2f 混合即此结构）。CPU 侧
                                // store 只写 CPU map，compute 侧的旧 GPU 值仍在 ⇒ 后续 GPU 算子
                                // 读该上游会命中 has_gpu() 分支、拿到不含本次 CPU 贡献的旧值
                                // ⇒ 少累加。故写 CPU 的同时把同一张量标为 compute 侧权威值
                                // （后续 GPU 读取走"从 CPU 上传后累加"的分支，得到正确合并值）。
                                // use_gpu == false 时不执行 ⇒ 纯 CPU 训练逐位不变。
                                // P1-B（2026-10-20）merge 去深拷贝：upstream 已在 CPU map
                                //（get_cpu_mut 命中）⇒ 原地 add_inplace 消 get_as_cpu 按值
                                // 拷贝 + add 临时分配；store 回写省略（map 条目即权威、
                                // 同值覆盖等价）。位级前提与失败语义同 bwd_cpu_merge；
                                // 未命中（仅 compute 侧 / size()==0 空条目）走下方旧路径。
                                if (auto* up_mut = dag_state_->grad_router.get_cpu_mut(upstream_name)) {
                                    if (up_mut->add_inplace(grad_input).ok()) {
                                        if (use_gpu) {
                                            dag_state_->grad_router.store_compute(
                                                upstream_name,
                                                gpu::ComputeOutput::cpu_result(*up_mut));
                                        }
                                    }
                                } else {
                                    auto add_r = dag_state_->grad_router.get_as_cpu(upstream_name).add(grad_input);
                                    if (add_r.ok()) {
                                        dag_state_->grad_router.store(upstream_name, add_r.value());
                                        if (use_gpu) {
                                            dag_state_->grad_router.store_compute(
                                                upstream_name,
                                                gpu::ComputeOutput::cpu_result(add_r.value()));
                                        }
                                    }
                                }
                            } else {
                                dag_state_->grad_router.store(upstream_name, grad_input);
                                if (use_gpu) {
                                    dag_state_->grad_router.store_compute(
                                        upstream_name,
                                        gpu::ComputeOutput::cpu_result(grad_input));
                                }
                            }
                            // N3：旧通道成功写出 cpu_result 后同样收口 + drain
                            if (use_gpu) {
                                end_batch_for_cpu_b("bwd_cpu_grad_write");
                                drain_preupload_cpu_upstream_grads();
                            }
                        }
                        continue;
                    }
                    // GPU backward 失败 → 回退到精确 CPU
                    // T-P1B C1：丢弃本层 pending（run_gpu_backward 内可能已写 scratch 后失败）
                    gop->clear_pending_param_grads();
                    // 回退可见化（S7 / Task 2 复审 Minor 4）：该处此前不打印失败原因就回落 CPU
                    //（算子级硬失败 ≠ 框架级显式报错）⇒ 记入台账（首次打印时带出具体消息）。
                    diagnostics::note_gpu_fallback(
                        op->type().c_str(), "backward_once: run_gpu_backward 失败 → 精确 CPU backward",
                        gpu_bwd.message());
                }
            }
            // P1-A G2（2026-10-20）：sync_cpu_backward_cache_from_gpu 已从本处迁出。
            // 旧位置在 gpu_multi 尝试**之前**无条件执行，违反 gpu_operator.h 契约
            //（「仅在真正回退 CPU backward 时才发生这一次下载」）：多输入算子
            //（detect_head/concat 等）每步都先同步整棵子树 CPU 反向缓存、随后
            // backward_gpu_multi_tensor 成功又根本不用 —— Phase 0 取证
            // bwd_oc_sync_detect_head = 463.8 ms/步（A 轨，旧通道窗口 70.5%），100% 白传。
            // 新落点见下方 `if (!gpu_multi_done)` 内（真正回退 CPU backward 之前）。
            }  // ← R9 bwd_old_channel 计时结束

            // ── GPU 多输出常驻反向尝试（concat 等多输入算子）──
            // 位置：CPU backward_multi 块之前；失败（基类默认接口/守卫/dispatch）落到
            // 下方 CPU 路径从头算（GPU 侧未写出任何上游 ⇒ 无双重累加）。
            // use_gpu==false 时整段不执行 ⇒ 纯 CPU 训练行为零变化。
            bool gpu_multi_done = false;
            { // R4 P2-④ 归因桶纯度：GPU 多输出常驻反向段独占计时键 bwd_gpu_multi
              //（嵌套于 bwd_cpu_path 内、析构自动扣除 ⇒ 本桶残差不再吞 GPU 多输出段；
              // 纯观测零语义，既有键位置零挪动，R9 纪律）。
                attr_segment_timer attr_multi("bwd_gpu_multi");
            if (use_gpu && op->supports_gpu()) {
                if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get())) {
                    auto& ctx = compute::compute_context::instance();
                    gpu::GpuTensor g_grad;
                    bool have_grad = false;

                    // ① 设备一致性（复用）：本层梯度已在 GPU 上 → 零传输共享
                    //（与单输入路径 ① 同构；多输入算子 deps>1，但本层自身梯度仍是单份）
                    if (ctx.available() && dag_state_->grad_router.has_compute(op_name)) {
                        const auto& co = dag_state_->grad_router.get_compute(op_name);
                        if (co.has_gpu()) {
                            g_grad = co.gpu.share_buffer();
                            have_grad = true;
                        }
                    }
                    // ② 设备一致性（自上传）：GPU 侧无 → **关批窗口**预上传（对齐单输入路径 ②）
                    // P2-① 台账噪声门：仅多输入（deps>1）才自上传——单输入双通道失败者
                    // 仍可试 backward_gpu_multi_tensor（基类默认失败零成本），但不再做
                    // 白白自上传（单输入的梯度自上传已由单输入路径 ② 负责）。
                    if (deps.size() > 1 && !have_grad && ctx.available() &&
                        dag_state_->grad_router.has(op_name)) {
                        const Tensor& g_cpu = dag_state_->grad_router.get(op_name);
                        const gpu::GpuDType gdt = gop->backward_anchor_dtype();
                        if (g_cpu.size() > 0 && g_cpu.ndim() > 0 &&
                            ctx.allocate_gpu_tensor(g_grad, g_cpu.size(), LayoutKind::image, gdt)) {
                            g_grad.set_host(g_cpu.values(), LayoutKind::image);
                            g_grad.set_shape(g_cpu.shape());
                            end_batch_for_cpu_b("bwd_multi_grad");
                            {
                                compute::compute_context::upload_batch_scope one(ctx);
                                diagnostics::upload_site_scope site("bwd_multi_grad");
                                have_grad = ctx.upload_to_gpu(g_grad);
                            }
                            if (have_grad) {
                                // 驻留到 grad_router.compute，后续同名梯度零传输复用；
                                // 保留 CPU 侧（与单输入路径 ② 同型，不 erase）
                                dag_state_->grad_router.store_compute(
                                    op_name,
                                    gpu::ComputeOutput::gpu_result(g_grad, LayoutKind::image));
                            }
                        }
                    }
                    // ③ 两侧皆无 ⇒ 落到下方 CPU backward_multi，不 continue、不报错
                    if (have_grad) {
                        ensure_batch_for_gpu_b();
                        auto gbm = gop->backward_gpu_multi_tensor(g_grad);
                        diagnostics::note_gpu_resident_backward(
                            (op->type() + "_multi").c_str(), gbm.ok());
                        if (gbm.ok()) {
                            // 逐份写回上游：三态同单输入路径，但全部走 GPU 权威写回
                            //（store_gpu_authoritative = store_compute + erase_cpu，X1 成对不变量）
                            auto& parts = gbm.value();
                            const size_t n_parts = std::min(parts.size(), deps.size());
                            // R-Q P2-2：份数被 min 截断说明算子返回梯度份数与上游数不符，
                            // 未覆盖的上游将静默无梯度 —— 告警可见化（CPU 路径 :1646 同语义为既有行为）。
                            if (parts.size() < deps.size()) {
                                print(MES::_war,
                                      "DAGTrainer: " + op_name + " GPU 多输出反向返回梯度份数(" +
                                      std::to_string(parts.size()) + ") < 上游数(" +
                                      std::to_string(deps.size()) + ")，部分上游未写入梯度");
                            }
                            for (size_t pi = 0; pi < n_parts; ++pi) {
                                const std::string& upstream_name = deps[pi];
                                auto& part = parts[pi];
                                bool accumulated = false;
                                if (dag_state_->grad_router.has_compute(upstream_name) &&
                                    dag_state_->grad_router.get_compute(upstream_name).has_gpu()) {
                                    const auto& prev =
                                        dag_state_->grad_router.get_compute(upstream_name);
                                    auto sum = operators::ElementwiseAddOperator::add_gpu(
                                        prev.gpu, part);
                                    if (sum.ok()) {
                                        store_gpu_authoritative(upstream_name,
                                            gpu::ComputeOutput::gpu_result(sum.value(), prev.layout));
                                        accumulated = true;
                                    }
                                }
                                if (!accumulated && dag_state_->grad_router.has(upstream_name)) {
                                    // 上游仅 CPU 权威：关批取回 + 上传 + GPU 累加（同单输入 case2）
                                    end_batch_for_cpu_b("bwd_multi_accum");
                                    // R4 P2-③：下载站点台账对齐单输入对应点（:1299-1301 的
                                    // bwd_case2_accum 惯例），记为 bwd_multi_case2。
                                    const Tensor up_cpu = [&]() {
                                        diagnostics::download_site_scope site("bwd_multi_case2");
                                        return dag_state_->grad_router.get_as_cpu(upstream_name);
                                    }();
                                    gpu::GpuTensor up_gpu;
                                    if (up_cpu.size() > 0 && up_cpu.ndim() > 0 &&
                                        ctx.allocate_gpu_tensor(up_gpu, up_cpu.size(),
                                                                 LayoutKind::image, part.dtype())) {
                                        up_gpu.set_host(up_cpu.values(), LayoutKind::image);
                                        up_gpu.set_shape(up_cpu.shape());
                                        {
                                            compute::compute_context::upload_batch_scope one(ctx);
                                            diagnostics::upload_site_scope site("bwd_multi_accum");
                                            if (ctx.upload_to_gpu(up_gpu)) {
                                                auto sum = operators::ElementwiseAddOperator::add_gpu(
                                                    up_gpu, part);
                                                if (sum.ok()) {
                                                    store_gpu_authoritative(upstream_name,
                                                        gpu::ComputeOutput::gpu_result(
                                                            sum.value(), LayoutKind::image));
                                                    accumulated = true;
                                                }
                                            }
                                        }
                                    }
                                }
                                if (!accumulated) {
                                    // ④ 首次写入：仅当两侧皆无梯度才写；已有梯度而累加
                                    // 失败则保留旧值 + 告警（同单输入路径；本份数贡献丢弃）
                                    if (!dag_state_->grad_router.has(upstream_name)) {
                                        store_gpu_authoritative(upstream_name,
                                            gpu::ComputeOutput::gpu_result(part, LayoutKind::image));
                                    } else {
                                        print(MES::_war, "DAGTrainer: " + upstream_name +
                                              " GPU 多输出梯度累加失败（既有梯度保留，本层贡献未合并）");
                                    }
                                }
                            }
                            // gbm 成功即提交（与单输入路径同：累加失败只丢该份贡献、不回退
                            // CPU —— 部分份数可能已写出，回退会造成双重累加）
                            gpu_multi_done = true;
                        } else {
                            // T-P1B C1（对齐单输入路径 :1347/:1450 的失败清理语义）：
                            // 丢弃本层已写入的 pending 参数梯度，防「GPU 部分成功
                            // pending + 随后 CPU 再累加」双重累加。当前仅 Concat 覆写
                            // 且无参 ⇒ no-op，护住后续 elementwise_add 等带参实现。
                            gop->clear_pending_param_grads();
                            // 失败：未写出任何上游 ⇒ 落到下方 CPU backward_multi
                            // 从头算（无双重累加）
                            diagnostics::note_gpu_fallback(
                                op->type().c_str(),
                                "backward_once: backward_gpu_multi_tensor 失败 → CPU backward_multi",
                                gbm.message());
                        }
                    }
                }
            }
            }  // ← R4 bwd_gpu_multi 计时结束

            if (!gpu_multi_done) { // GPU 多输出反向未完成 ⇒ 走原 CPU backward_multi 路径
            { // R9 归因（第三轮细拆）：CPU backward_multi 计算 + 上游梯度合并段
              //（关注 DetectHead/Concat 等 CPU 算子的反向计算与梯度加和成本）
                attr_segment_timer attr_cc("bwd_cpu_compute");
            // ── P1-A G2（2026-10-20）：CPU 反向缓存取回（sync）新落点 ──
            // gpu_operator.h 契约：「仅在真正回退 CPU backward 时才发生这一次下载」。
            // 本块 = 真回退点（gpu_multi 未命中/失败/不适用）⇒ 此处 sync 后再
            // backward_multi；gpu_multi 成功则整块跳过、sync 不执行（Phase 0 实测
            // detect_head 提前 sync 463.8 ms/步 A 轨即由此消灭）。
            // 失败语义与旧位置一致：war + 回退台账 + continue 跳过本算子反向。
            if (use_gpu && op->supports_gpu()) {
                if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get())) {
                    // T-P1C/C2：sync 会 download GPU 输入缓存 —— gpu_multi 失败路径可能
                    // 已开批录制（②自上传/ensure_batch），先关批再取回（新拆批站点）。
                    end_batch_for_cpu_b("bwd_cpu_sync");
                    diagnostics::segment_timer seg_sync("bwd_cpu_sync_cache");
                    diagnostics::download_site_scope site("bwd_sync_cache");
                    if (!gop->sync_cpu_backward_cache_from_gpu()) {
                        print(MES::_war, "DAGTrainer: " + op_name + " sync_cpu_backward_cache_from_gpu 失败，跳过该算子 backward");
                        // 台账口径与本条 `_war` 一致（Task 7「执行口径」要求确认两处口径统一）：
                        // 该分支是「静默丢弃整个算子反向」（比回退 CPU 更严重）⇒ 一并计数，可被测试断言。
                        diagnostics::note_gpu_fallback(
                            op->type().c_str(),
                            "backward_once: sync_cpu_backward_cache_from_gpu 失败（跳过该算子 backward）");
                        continue;
                    }
                }
            }
            // CPU backward 路径（精确，与 CPU 基线同算路）
            // T4-R0 归因（纯观测零语义）：backward_multi 计算本体按算子类型分桶——
            // 动态键 "bwd_cpu_multi_<op->type()>"（如 bwd_cpu_multi_detect_head），
            // 独占口径嵌套于 bwd_cpu_compute 内：本粗桶自动降为「原粗桶 − 分桶 − 合并」
            // 的残差，Σ全部分段键守恒（remainder 不变），既有键计时器位置零移动。
            // op_bucket 声明于外层作用域：attr_segment_timer::key_ 是裸指针，
            // 字符串须存活至 attr_op 析构之后（本作用域结束晚于内层 lambda）。
            const std::string op_bucket = "bwd_cpu_multi_" + op->type();
            auto multi_bwd = [&]() {
                attr_segment_timer attr_op(op_bucket.c_str());
                return op->backward_multi(grad_in);
            }();
            if (!multi_bwd.ok()) {
                result.message = "DAGTrainer::run: " + op_name + " 反向传播失败（" + multi_bwd.message() + "）";
                return false;
            }
            { // T4-R0：上游梯度合并循环与 backward_multi 计算结构上可分离 ⇒ 单独成键
                attr_segment_timer attr_merge("bwd_cpu_merge");
                size_t n_parts = std::min(multi_bwd.value().size(), deps.size());
                for (size_t pi = 0; pi < n_parts; ++pi) {
                    const std::string& upstream_name = deps[pi];
                    if (dag_state_->grad_router.has(upstream_name)) {
                        // D2 契约：CPU 优先取值、CPU 侧无则从 GPU 取回一次
                        // T-P1C：已关批后取回（batch 外 download 不记 batch_io_dl）
                        // DX2：仅当真需要下载才关批（CPU 已权威 ⇒ 与上层共用关批窗口、不重复拆）。
                        if (dag_state_->grad_router.needs_gpu_download(upstream_name)) {
                            end_batch_for_cpu_b("bwd_multi_upstream");
                        }
                        diagnostics::download_site_scope site("bwd_multi_upstream");
                        // P1-B（2026-10-20）merge 去深拷贝：upstream 已在 CPU map
                        //（get_cpu_mut 命中，谓词同 get_as_cpu 的 CPU 分支）⇒ 原地
                        // add_inplace——消旧路径 get_as_cpu 按值整张量拷贝 + add 临时
                        // 分配 + store 回写三份拷贝；map 条目即权威 ⇒ store（语义=
                        // 覆盖为同值）省略、位级等价。位级前提：add_inplace 与 add
                        // 同形状守卫（不符拒绝）、逐元素同序累加；失败零变异、静默
                        // 丢本份贡献同旧 add 失败。未命中（仅 compute 侧 / size()==0
                        // 空条目）→ 下方旧值语义路径（取回 → add → store）。
                        const Tensor& part = multi_bwd.value()[pi];
                        if (auto* up_mut = dag_state_->grad_router.get_cpu_mut(upstream_name)) {
                            if (up_mut->add_inplace(part).ok()) {
                                // D2「权威标记」：同上方 GPU backward 成功路径的说明
                                if (use_gpu) {
                                    dag_state_->grad_router.store_compute(
                                        upstream_name,
                                        gpu::ComputeOutput::cpu_result(*up_mut));
                                }
                            }
                        } else {
                            auto add_r = dag_state_->grad_router.get_as_cpu(upstream_name).add(part);
                            if (add_r.ok()) {
                                dag_state_->grad_router.store(upstream_name, add_r.value());
                                // D2「权威标记」：同上方 GPU backward 成功路径的说明
                                if (use_gpu) {
                                    dag_state_->grad_router.store_compute(
                                        upstream_name,
                                        gpu::ComputeOutput::cpu_result(add_r.value()));
                                }
                            }
                        }
                    } else {
                        dag_state_->grad_router.store(upstream_name, multi_bwd.value()[pi]);
                        if (use_gpu) {
                            dag_state_->grad_router.store_compute(
                                upstream_name,
                                gpu::ComputeOutput::cpu_result(multi_bwd.value()[pi]));
                        }
                    }
                }
            }  // ← T4-R0 bwd_cpu_merge 计时结束
            }  // ← R9 bwd_cpu_compute 计时结束
            }  // ← gpu_multi_done 回退包裹结束（GPU 多输出成功时整块跳过）
            // N3 合并：本 CPU 段写出的 cpu_result 上游 —— 批已关（或刚由
            // bwd_grad_in/bwd_multi_upstream 关掉）⇒ 立刻 drain 批量预传到 GPU，
            // 使随后 GPU 常驻链命中 case1，不再逐算子 bwd_accum_pre 拆批。
            if (use_gpu) {
                end_batch_for_cpu_b("bwd_cpu_grad_write");  // 批已关则 no-op 不计
                drain_preupload_cpu_upstream_grads();
            }
            }  // ← R9 bwd_cpu_path 计时结束
        }
        // ══════════════════════════════════════════════════════════════════
        // Epilogue（end_batch_submit **之后**）：Compute 段结束。
        // T-P1B：先 flush 各层 GPU pending 参数梯度（此时 is_batching==false ⇒
        // 下载不记 batch_io_dl/flush），累加进 Parameter 后调用方才 optimizer.step
        //（CPU）→ Parameter::touch → version++，下一步 forward Prologue 再真传权重。
        // ══════════════════════════════════════════════════════════════════
        if (use_gpu) {
            auto& ctx = compute::compute_context::instance();
            if (ctx.available() && ctx.dispatcher() && ctx.dispatcher()->is_batching()) {
                // R8：反向末端批尾 end_batch_submit 计入 compute_batch
                diagnostics::segment_timer seg("compute_batch");
                ctx.dispatcher()->end_batch_submit();
            }
            // T-P1B / N3 Epilogue：全网收集 pending 参数梯度 → **一次** multi 下载
            //（DX12 fence 3N→3，相对逐算子 flush 显著减少 Epilogue fence）→ 统一累加。
            // 语义与逐算子 flush_param_grads_to_parameters 等价：纯累积、不除 batch
            //（R1 起上游写入的梯度已是批均值——检测分支 grad_all×1/nb、非检测分支
            // 每样本 grad×1/nb——epilogue 累积的是均值化后的梯度，本身无需再除）；
            // multi 失败时 finish(false) 丢弃全部 pending（与各层 flush 失败「本步梯度丢弃」同型）。
            if (ctx.available()) {
                diagnostics::segment_timer seg("grad_epilogue");
                std::vector<gpu::GpuTensor*> pending;
                for (auto& op : operators) {
                    if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get())) {
                        gop->collect_pending_param_grads(pending);
                    }
                }
                const bool ok = pending.empty() || ctx.download_from_gpu_multi_ptrs(pending);
                for (auto& op : operators) {
                    if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get())) {
                        gop->finish_pending_param_grads(ok);
                    }
                }
            }
        }
        (void)last_name;
        return true;
    };

    // ── 复用步骤：批内样本堆叠为整批 4D [B,C,H,W]（各样本须同 [C,H,W]）──
    // P3-A：检查+拷贝体下沉 stack_batch_core（与预取工作线程单源共用，位级同源）；
    // 失败语义不变（错误字面量原样，写入 result.message 后返回 false）。
    auto stack_batch_inputs = [&](const data::Batch& batch, Tensor& out) -> bool {
        std::string err;
        if (!stack_batch_core(batch, out, err)) {
            result.message = err;
            return false;
        }
        return true;
    };

    // ── P3-A 批预取双缓冲（切片 S4）：批 N+1 堆叠与批 N 计算重叠 ──
    // 方案 §6.1；裁决①–⑥（实读证据见检查点 T3-p3a-batch-prefetch 与手册 §P3-A）：
    // ① 插桩点：batches 已在 epoch 前一次性全量入内存（DataLoader::load_batches
    //    eager；shuffle 仅在加载期发生一次）⇒ 批循环内可预取面 = 整批堆叠段
    //    （仅 is_detect 路径存在 stack；非检测逐样本路径直接消费 batch.inputs，
    //    无可预取工作，预取器对其关闭）；dataset IO/解码/shuffle 不在预取面。
    // ② 线程安全：工作线程只读 batches[bi+1]（load 后 run() 全程只读）+ 写自有
    //    影子 Tensor；不触碰 dataset/loader/loss/optimizer/diagnostics 任何共享
    //    状态；错误信息不并发改写 result（经 token 同步后主线程消费）。
    // ③ 确定性：堆叠为确定性拷贝（无 RNG；消费序仍 bi=0..N−1；不触碰 TAA/assign
    //    调用序）⇒ 同 seed 与同步路径位级一致（C1，OFF/ON 轨同理）。
    // ④ 双缓冲：单影子槽（同刻至多一个在途任务）；任一失败回退同步堆叠（正确性
    //    优先，两路共用 stack_batch_core 位级同源）；epoch 边界不跨轮预取
    //    （末批 submit 越界被拒 → 下轮首批同步堆叠）。
    // ⑤ 开关：batch_prefetch_allowed() 内部启发式（池可用即开）+ env 故障回退键
    //    MYLIB_BATCH_PREFETCH=0；零新增 TrainConfig/NetworkConfig 键（C1b）。
    // ⑥ 嵌套防护：run() 入口在池任务上下文（in_pool_task）时整段关闭（同 gemm_mt
    //    降级先例）；预取任务体为纯拷贝、不向池再提交任何任务（零嵌套面）。
    BatchPrefetcher prefetch(
        batches,
        batch_prefetch_allowed() && loss_fn_ && loss_fn_->type() == "yolov8");

    // 初始化指标收集器和可视化器
    std::unique_ptr<TrainingMetricsCollector> metrics_collector;
    std::unique_ptr<TrainingVisualizer> visualizer;
    
    if (cfg.vis_cfg.enabled) {
        metrics_collector = std::make_unique<TrainingMetricsCollector>(cfg.vis_cfg);
        visualizer = std::make_unique<TrainingVisualizer>(cfg.vis_cfg);
    }
    
    ModelExporter exporter(cfg.export_cfg);
    // best/final 导出公共参数：名字沿用 cfg.model_name 兜底 config_.name 的惯例，
    // 目录 checkpoint_dir 为空时兜底默认模型目录（与训练结束导出点既有写法一致）
    std::string export_name = cfg.model_name.empty() ? config_.name : cfg.model_name;
    std::string export_dir = cfg.checkpoint_dir.empty()
        ? ModelManager::get_default_base_dir().string() : cfg.checkpoint_dir;
    // best 跟踪基准：该轮 metric（本轮有 val_loss 看 val_loss，否则回退训练 avg_loss）
    // 创新低时立即用当前 operators 覆盖导出 _best；初始取最大值保证首轮必落盘一份 best
    float best_metric = std::numeric_limits<float>::max();
    // 首次 best 导出成功的路径快照（路径恒定，仅记账一次，防 exported_files 重复行）
    std::vector<std::string> best_export_paths;
    auto train_start = std::chrono::steady_clock::now();

    // ── 训练循环 ──
    for (int epoch = 0; epoch < cfg.epochs; ++epoch) {
        auto epoch_start = std::chrono::steady_clock::now();
        // R9 归因：轮级杂务独占计时（批循环与各既有/新增键在内自动扣除 ⇒ 只装
        // epoch 起点调度 + 汇总/检查点/val/best 导出/on_epoch_end 钩子等轮内杂务）
        attr_segment_timer attr_epoch("epoch_misc");

        // 批次日志窗口 epoch 起点清零：防 log_every=0（批行从不打印导致窗口跨
        // epoch 累积）或任何验证残留进入本 epoch 窗口；窗口只服务显示，零梯度影响
        loss_fn_->reset_loss_report_window();

        // 更新学习率
        lr_scheduler.step(optimizer, epoch);

        float epoch_loss = 0.0f;
        size_t total_samples = 0;

        for (size_t bi = 0; bi < batch_count; ++bi) {
            auto batch_start = std::chrono::steady_clock::now();
            const auto& batch = batches[bi];
            // R9 归因：批级杂务独占计时（fwd/bwd/loss/opt 等键在内自动扣除 ⇒ 只装
            // 整批堆叠/终端切片准备/梯度写回 scaler/批日志等批内未计时杂务）
            attr_segment_timer attr_batch("batch_cpu_misc");

            // 可视化：显示每次传入网络的 batch 数据（原图 + GT 框）；visualize_every=0 关闭
            if (cfg.visualize && cfg.visualize_every > 0 && !batch.inputs.empty()) {
                auto inputs = data::to_batch_inputs(batch.inputs);
                auto targets = data::to_batch_targets(batch.targets);
                int flat_per_ch = static_cast<int>(inputs[0].size() / 3);
                int img_size = static_cast<int>(std::sqrt(static_cast<double>(flat_per_ch)));
                auto preview = data::draw_batch_preview(inputs, targets, img_size);
                if (!preview.empty()) {
#ifdef USE_OPENCV
                    cv::imshow("训练样本", preview);
                    cv::waitKey(1);
#endif
                }
            }

            // 检测损失（yolov8）：整批一次前向（标准 BN 语义）→ 逐样本损失/梯度切片 → 整批反向
            const bool is_detect = (loss_fn_ && loss_fn_->type() == "yolov8");

            if (is_detect) {
                // ── 整批输入堆叠 [B,C,H,W]，DAG 一次前向 ──
                Tensor batch_4d;
                // ── P3-A 批预取双缓冲：优先消费影子缓冲（批 bi−1 计算期间工作
                //    线程已堆叠好的批 bi）；未命中/失败 ⇒ 同步堆叠兜底（正确性
                //    优先，两路产物位级同源——同一 stack_batch_core）。──
                bool stacked = false;
                if (prefetch.active()) {
                    // C7：新观测键纯增量（嵌套于 batch_cpu_misc，独占口径自动扣除）
                    diagnostics::segment_timer seg_pf("batch_prefetch");
                    stacked = prefetch.wait_take(bi, batch_4d);
                }
                if (!stacked && !stack_batch_inputs(batch, batch_4d)) {
                    return mylib::result<TrainResult>::success(std::move(result));
                }
                // ── P3-A：提交批 bi+1 堆叠（与本批 forward/backward/opt 重叠）；
                //    epoch 末批提交越界被拒 ⇒ 下轮首批同步堆叠（不跨轮预取）──
                if (prefetch.active()) {
                    prefetch.submit(bi + 1);
                }
                std::string last_name;
                if (!forward_once(batch_4d, last_name)) {
                    return mylib::result<TrainResult>::success(std::move(result));
                }
                // T-P1C 终端预测唯一合法 CPU 边界：get_as_cpu(last_name) 仅允许在
                // end_batch_submit 之后（forward_once 已保证关批；此处记账 + 站点标注）。
                {
                    auto& gctx = compute::compute_context::instance();
                    const bool mid_batch = gctx.available() && gctx.dispatcher() &&
                                           gctx.dispatcher()->is_batching();
                    diagnostics::note_terminal_prediction_read(mid_batch);
                    Tensor pred_all;
                    {
                        // R8：仅 get_as_cpu 本体计入 terminal_dl
                        diagnostics::segment_timer seg_term("terminal_dl");
                        diagnostics::download_site_scope site("terminal_pred");
                        pred_all = dag_state_->dag->router.get_as_cpu(last_name);
                    }
                    const size_t total_all = pred_all.size();
                    const size_t nb = batch.inputs.size();
                    if (nb == 0 || total_all % nb != 0) {
                        result.message = "DAGTrainer::run: 整批输出无法按样本边界切分";
                        return mylib::result<TrainResult>::success(std::move(result));
                    }
                    const size_t total_per = total_all / nb;

                    // ── 逐样本损失 + 梯度切片（TAA 逐图分配语义；按样本聚合，严格等价逐图）──
                    // T-P3-3 拷贝收窄（**不改** loss 公式与 TAA 语义，仅消多余深拷贝）：
                    //   ① bs=1（nb==1）：整批输出即单样本 —— 直接复用 pred_all，**零切片拷贝**
                    //      （旧实现仍 new slice_pred + Tensor 构造再拷一次）；
                    //   ② 多样本：循环外**只分配一次**切片 Tensor，每样本仅向其 data() 做
                    //      必要区间 std::copy（旧实现每样本 aligned_vector 分配 + Tensor 构造
                    //      经 const& 迭代器再拷一次 = 每样本 2 次深拷贝 + 2 次分配）；
                    //   ③ 梯度写回：指针直写 grad_all（含 isfinite 清洗 + R1 批均值化乘
                    //      1/nb），成功路径写满全部 total_all 元素后再 store。
                    core::aligned_vector<float> grad_all(total_all, 0.0f);
                    Tensor pred_slice;   // 仅多样本时使用；单样本走 pred_all
                    if (nb > 1) {
                        pred_slice = Tensor({total_per});
                    }
                    // ── P3-B 测量探针（MYLIB_TAA_PIPELINE_DEBUG 门控，debug-only 观测；
                    //    缺省不打印、不新增任何分段计时键（C7）；批级至多 2 次时钟读取）──
                    const bool p3b_dbg = taa_pipeline_debug();
                    double p3b_copy_us = 0.0, p3b_clean_us = 0.0;
                    bool p3b_two_pass = false;   // 仅供段外测量打印（块内同值）
                    const auto p3b_t0 = p3b_dbg ? std::chrono::steady_clock::now()
                                                : std::chrono::steady_clock::time_point{};
                    {
                    // R8：CPU TAA loss/grad 段（不含下方 backward_once）
                    diagnostics::segment_timer seg_loss("cpu_taa_loss");
                    // ── 批级分母两遍协议（denom_scope="batch"）——【置顶硬约束（原文）】
                    // 任何「只读预跑收集 Σ」方案都是错的——CQGLW 状态（ema/last_neg_max_/q_ema）
                    // 随 assign 顺序推进，浅拷贝预跑会让全批样本面对批前状态 ⇒ 魔改分配器语义
                    // 被破坏。唯一合法路径 = 两遍真实 assign：pass1 compute 收集 Σ + pass2
                    // gradient 消费多槽缓存。
                    // scope=sample（缺省）走下方旧路径，逐位不变（if 分支隔离）；两遍保持
                    // 「每样本每步恰好 1 次 assign」节拍（assign_invoke_count/R2a 探针在盯）：
                    // pass1 每样本真实 assign 写槽，pass2 键匹配消费槽不再 assign。
                    // loss 标量取值仍每样本一次（pass1 返回值）；grad_all 累集与 ×1/nb
                    // 批均值语义两分支同款不动。
                    auto* yl_batch = dynamic_cast<loss::Yolov8Loss*>(loss_fn_.get());
                    const bool two_pass = (yl_batch != nullptr &&
                                           yl_batch->denom_scope() == "batch");
                    p3b_two_pass = two_pass;
                    // ── P3-B 批内 TAA 前半流水（切片 S4 后半，选型 A：仅清洗段池化
                    //    流水）——并行面 = isfinite+×1/nb 清洗（无状态逐元素段），
                    //    按 index 槽位交接任务、主线程按样本序收割；compute/assign/
                    //    Σ 累加与 gradient 调用**保持主线程串行**（C6+C2 红线：
                    //    CQGLW 状态机跨样本串行推进，每样本每步恰 1 次 assign）。
                    //    位级中性：清洗共用 taa_clean_grad_slot 单源（逐元素表达式
                    //    形状不变，无重结合/FMA 改写）；并行只改「何时算」。任务只
                    //    读各自梯度槽（gv 保活于 taa_grads[s]）+ 写 grad_all 不相
                    //    交区间，与主线程无共享可变状态（yolov8_loss 审计：gradient
                    //    返回新分配 Tensor，其缓冲归调用方所有）。
                    //    启用判据（内部启发式，C1b 零新增 TrainConfig 键）：nb>1
                    //    （nb==1 走既有零拷贝路径零改动）∧ 切片 ≥ kTaaPipeMinElems
                    //    （池任务开销数 µs，小于该规模清洗不值得并行）∧
                    //    taa_pipeline_allowed()（env 故障回退 + 池态/嵌套降级）。
                    const bool taa_pipe = nb > 1 &&
                                          total_per >= kTaaPipeMinElems &&
                                          taa_pipeline_allowed();
                    std::vector<Tensor> taa_grads;   // pass2/旧路径梯度按槽保活
                    std::vector<std::unique_ptr<::runtime::task_token<void>>> taa_tokens;
                    if (taa_pipe) {
                        taa_grads.resize(nb);
                        taa_tokens.resize(nb);
                    }
                    // 收割守卫（RAII）：正常路径循环后显式收割；任何早退（compute/
                    // gradient 失败 return）由析构等待在途任务 —— 保证读 taa_grads/
                    // 写 grad_all 的任务不会在缓冲析构后仍运行（声明于全部缓冲之后
                    // ⇒ 析构最先执行）。
                    struct TaaPipeWaiter {
                        std::vector<std::unique_ptr<::runtime::task_token<void>>>& toks;
                        ~TaaPipeWaiter() {
                            for (auto& t : toks) {
                                if (t) { try { t->wait(); } catch (...) {} t.reset(); }
                            }
                        }
                    } taa_waiter{taa_tokens};
                    // P3-B 测量（debug-only）：pred 切片拷贝 / 梯度清洗无状态段计时
                    // 包装（缺省分支零时钟读取，行为位级不变）
                    auto p3b_copy1 = [&](const float* src, float* dst, size_t n) {
                        if (p3b_dbg) {
                            const auto a = std::chrono::steady_clock::now();
                            std::copy(src, src + n, dst);
                            p3b_copy_us += std::chrono::duration<double, std::micro>(
                                std::chrono::steady_clock::now() - a).count();
                        } else {
                            std::copy(src, src + n, dst);
                        }
                    };
                    auto p3b_copy2 = p3b_copy1;
                    auto p3b_clean = [&](const float* gsrc, float* gdst, size_t n,
                                         float inv_nb, bool mul_nb) {
                        if (p3b_dbg) {
                            const auto a = std::chrono::steady_clock::now();
                            taa_clean_grad_slot(gsrc, gdst, n, inv_nb, mul_nb);
                            p3b_clean_us += std::chrono::duration<double, std::micro>(
                                std::chrono::steady_clock::now() - a).count();
                        } else {
                            taa_clean_grad_slot(gsrc, gdst, n, inv_nb, mul_nb);
                        }
                    };
                    if (two_pass) {
                        yl_batch->begin_batch_denoms();
                        // pass1：逐样本 compute —— 真实 assign（写多槽）+ 自动累加 Σ
                        for (size_t s = 0; s < nb; ++s) {
                            const Tensor* pred_ptr = nullptr;
                            if (nb == 1) {
                                pred_ptr = &pred_all;   // 零拷贝：整批 = 单样本
                            } else {
                                p3b_copy1(pred_all.data() + s * total_per,  // P3-B
                                          pred_slice.data(), total_per);
                                pred_ptr = &pred_slice;
                            }
                            const Tensor& target = batch.targets[s];
                            auto lv = loss_fn_->compute(*pred_ptr, target);
                            if (!lv.ok()) {
                                result.message =
                                    "DAGTrainer::run: 损失计算失败（" + lv.message() + "）";
                                return mylib::result<TrainResult>::success(std::move(result));
                            }
                            epoch_loss += lv.value();
                            ++total_samples;
                        }
                        // Σ 集齐 → 开批分母消费门
                        yl_batch->set_batch_denom_ready();
                        // pass2：逐样本 gradient —— 槽键匹配一次性消费（不再 assign）+
                        // 消费批分母；样本序与 pass1 严格一致
                        const float inv_nb = 1.0f / static_cast<float>(nb);
                        for (size_t s = 0; s < nb; ++s) {
                            const Tensor* pred_ptr = nullptr;
                            if (nb == 1) {
                                pred_ptr = &pred_all;
                            } else {
                                p3b_copy2(pred_all.data() + s * total_per,  // P3-B
                                          pred_slice.data(), total_per);
                                pred_ptr = &pred_slice;
                            }
                            const Tensor& target = batch.targets[s];
                            auto gs = loss_fn_->gradient(*pred_ptr, target);
                            if (!gs.ok()) {
                                result.message =
                                    "DAGTrainer::run: 梯度计算失败（" + gs.message() + "）";
                                return mylib::result<TrainResult>::success(std::move(result));
                            }
                            const Tensor& gv = gs.value();
                            if (gv.size() != total_per) {
                                result.message = "DAGTrainer::run: 样本梯度尺寸与输出不匹配";
                                return mylib::result<TrainResult>::success(std::move(result));
                            }
                            // NaN/inf 清洗 + ×1/nb 批均值化（与旧路径逐语句同款：
                            // 非法梯度置 0 防污染整批；nb==1 不乘保单样本位级）
                            if (taa_pipe) {
                                // P3-B 流水：梯度所有权按槽移交 taa_grads[s]，清洗
                                // 任务异步执行（只读该槽 + 写 grad_all 不相交区间），
                                // 主线程继续 s+1 的 gradient；循环后按样本序收割
                                taa_grads[s] = std::move(gs.value());
                                const float* gsrc = taa_grads[s].data();
                                float* gdst = grad_all.data() + s * total_per;
                                try {
                                    taa_tokens[s] = std::make_unique<
                                        ::runtime::task_token<void>>(
                                        ::runtime::get_pool().submit(
                                            [gsrc, gdst, total_per, inv_nb]() {
                                                taa_clean_grad_slot(gsrc, gdst,
                                                                    total_per,
                                                                    inv_nb, true);
                                                taa_count_pool_clean();  // P3-B 激活计数
                                            }));
                                } catch (...) {
                                    taa_tokens[s].reset();
                                    taa_clean_grad_slot(gsrc, gdst, total_per,
                                                        inv_nb, true);  // 同步兜底
                                }
                            } else {
                                p3b_clean(gv.data(), grad_all.data() + s * total_per,
                                          total_per, inv_nb, nb > 1);
                            }
                        }
                        if (taa_pipe) {
                            // P3-B 收割：按样本序 get（future happens-before ⇒
                            // grad_all 全槽写完才进 scaling/store）；任务异常 ⇒
                            // 同步重放该槽清洗（逐元素全量覆写，位级同源）
                            for (size_t s = 0; s < nb; ++s) {
                                if (!taa_tokens[s]) continue;
                                bool ok = true;
                                try { taa_tokens[s]->get(); } catch (...) { ok = false; }
                                taa_tokens[s].reset();
                                if (!ok) {
                                    taa_clean_grad_slot(taa_grads[s].data(),
                                                        grad_all.data() + s * total_per,
                                                        total_per, inv_nb, true);
                                }
                            }
                        }
                    } else {
                    // 旧路径（scope=sample 缺省）：逐样本 compute→gradient，逐位不变
                    for (size_t s = 0; s < nb; ++s) {
                        const Tensor* pred_ptr = nullptr;
                        if (nb == 1) {
                            pred_ptr = &pred_all;   // 零拷贝：整批 = 单样本
                        } else {
                            p3b_copy1(pred_all.data() + s * total_per,  // P3-B
                                      pred_slice.data(), total_per);
                            pred_ptr = &pred_slice;
                        }
                        const Tensor& target = batch.targets[s];

                        auto lv = loss_fn_->compute(*pred_ptr, target);
                        if (!lv.ok()) {
                            result.message = "DAGTrainer::run: 损失计算失败（" + lv.message() + "）";
                            return mylib::result<TrainResult>::success(std::move(result));
                        }
                        epoch_loss += lv.value();
                        ++total_samples;

                        auto gs = loss_fn_->gradient(*pred_ptr, target);
                        if (!gs.ok()) {
                            result.message = "DAGTrainer::run: 梯度计算失败（" + gs.message() + "）";
                            return mylib::result<TrainResult>::success(std::move(result));
                        }
                        const Tensor& gv = gs.value();
                        if (gv.size() != total_per) {
                            result.message = "DAGTrainer::run: 样本梯度尺寸与输出不匹配";
                            return mylib::result<TrainResult>::success(std::move(result));
                        }
                        // NaN/inf 清洗：非法梯度置 0，防污染整批参数更新（与旧语义一致）；
                        // 同循环乘批均值化因子 1/nb（R1）：整批 backward 是各样本梯度之
                        // 和，乘 1/nb 后参数梯度 = 批均值梯度，有效步长与 batch 无关。
                        // nb==1 不乘：单样本路径与改前逐位一致（回归口径）。
                        if (taa_pipe) {
                            // P3-B 流水（同 pass2 模式）：梯度按槽移交 + 清洗任务
                            // 异步；主线程继续 s+1 的 copy→compute→gradient（compute/
                            // assign 仍主线程串行，C6）；循环后按样本序收割
                            taa_grads[s] = std::move(gs.value());
                            const float* gsrc = taa_grads[s].data();
                            float* gdst = grad_all.data() + s * total_per;
                            const float inv_nb = 1.0f / static_cast<float>(nb);
                            try {
                                taa_tokens[s] = std::make_unique<
                                    ::runtime::task_token<void>>(
                                    ::runtime::get_pool().submit(
                                        [gsrc, gdst, total_per, inv_nb]() {
                                            taa_clean_grad_slot(gsrc, gdst,
                                                                total_per,
                                                                inv_nb, true);
                                            taa_count_pool_clean();  // P3-B 激活计数
                                        }));
                            } catch (...) {
                                taa_tokens[s].reset();
                                taa_clean_grad_slot(gsrc, gdst, total_per,
                                                    inv_nb, true);  // 同步兜底
                            }
                        } else {
                            p3b_clean(gv.data(), grad_all.data() + s * total_per,
                                      total_per, 1.0f / static_cast<float>(nb), nb > 1);
                        }
                    }
                    if (taa_pipe) {
                        // P3-B 收割（与 two_pass pass2 同款：样本序 get + 异常同步重放）
                        for (size_t s = 0; s < nb; ++s) {
                            if (!taa_tokens[s]) continue;
                            bool ok = true;
                            try { taa_tokens[s]->get(); } catch (...) { ok = false; }
                            taa_tokens[s].reset();
                            if (!ok) {
                                taa_clean_grad_slot(taa_grads[s].data(),
                                                    grad_all.data() + s * total_per,
                                                    total_per,
                                                    1.0f / static_cast<float>(nb), true);
                            }
                        }
                    }
                    }  // ← two_pass / 旧路径分支结束
                    }  // ← cpu_taa_loss 计时结束

                    // P3-B 测量打印（MYLIB_TAA_PIPELINE_DEBUG 门控；位于 seg_loss 之外
                    // ⇒ 不污染 cpu_taa_loss 键口径，也不新增分段键（C7））
                    if (p3b_dbg) {
                        const double loop_us = std::chrono::duration<double, std::micro>(
                            std::chrono::steady_clock::now() - p3b_t0).count();
                        std::fprintf(stderr,
                            "[P3-B][taa-meas] nb=%zu total_per=%zu two_pass=%d "
                            "loop_us=%.1f copy_us=%.1f clean_us=%.1f\n",
                            nb, total_per, p3b_two_pass ? 1 : 0,
                            loop_us, p3b_copy_us, p3b_clean_us);
                    }

                    // ── loss scaling 缩放点①（P1，唯一）：grad_all 已完成 isfinite
                    //    清洗 + ×1/nb 批均值化，store 前整块 ×S（fp32 一遍扫）。
                    //    S==1（OFF 轨 autocast=0）⇒ if 分支整段短路、零运算，
                    //    与改前逐位一致（C1 铁律）；ON 轨放大后的终端梯度经 Prologue
                    //    上传进入反向链，下溢被 S 抬出 fp16 下溢区（方案 §4）。──
                    if (grad_scaler.scale() != 1.0f) {
                        grad_scaler.scale_buffer(grad_all);
                    }

                    // ── 整批梯度一次反向（R1：grad_all 已乘 1/nb 为批均值梯度，
                    //    参数梯度纯累积语义不变，不再二次除 batch）──
                    dag_state_->grad_router.store(last_name, Tensor({total_all}, std::move(grad_all)));
                    if (!backward_once(last_name)) {
                        return mylib::result<TrainResult>::success(std::move(result));
                    }
                }
            } else {
                // 通用/回归：逐样本前向 + 反向（R1：每样本输出梯度乘 1/nb 均值化，
                // 其余保持原语义）
                for (size_t si = 0; si < batch.inputs.size(); ++si) {
                    const Tensor& input = batch.inputs[si];
                    const Tensor& target = batch.targets[si];

                    Tensor fwd_in = (input.ndim() == 3) ? input.unsqueeze(0) : input;
                    std::string last_name;
                    if (!forward_once(fwd_in, last_name)) {
                        return mylib::result<TrainResult>::success(std::move(result));
                    }
                    // T-P1C 终端预测守卫（与 is_detect 分支同口径）
                    Tensor predictions_raw;
                    {
                        auto& gctx = compute::compute_context::instance();
                        const bool mid_batch = gctx.available() && gctx.dispatcher() &&
                                               gctx.dispatcher()->is_batching();
                        diagnostics::note_terminal_prediction_read(mid_batch);
                        diagnostics::segment_timer seg_term("terminal_dl");
                        diagnostics::download_site_scope site("terminal_pred");
                        predictions_raw = dag_state_->dag->router.get_as_cpu(last_name);
                    }

                    // target 3D 而预测 [1,C,H,W] 时 squeeze
                    Tensor loss_pred = predictions_raw;
                    if (predictions_raw.ndim() == 4 && predictions_raw.dim(0) == 1
                        && target.ndim() == 3) {
                        loss_pred = predictions_raw.squeeze(0);
                    }

                    Tensor grad_4d;
                    {
                    // R8：单样本 loss/grad 段
                    diagnostics::segment_timer seg_loss("cpu_taa_loss");
                    auto lv = loss_fn_->compute(loss_pred, target);
                    if (!lv.ok()) {
                        result.message = "DAGTrainer::run: 损失计算失败（" + lv.message() + "）";
                        return mylib::result<TrainResult>::success(std::move(result));
                    }
                    epoch_loss += lv.value();
                    ++total_samples;

                    auto gs = loss_fn_->gradient(loss_pred, target);
                    if (!gs.ok()) {
                        result.message = "DAGTrainer::run: 梯度计算失败（" + gs.message() + "）";
                        return mylib::result<TrainResult>::success(std::move(result));
                    }
                    grad_4d = gs.value();
                    if (predictions_raw.ndim() == 4 && predictions_raw.dim(0) == 1
                        && target.ndim() == 3 && grad_4d.ndim() == 3) {
                        grad_4d = gs.value().unsqueeze(0);
                    }
                    }  // ← cpu_taa_loss 计时结束（单样本分支）
                    // R1 梯度均值化：本分支逐样本 backward，参数梯度为各样本求和语义
                    // ⇒ 每样本输出梯度乘 1/nb，整批参数梯度 = 批均值梯度。
                    // nb==1 不乘：单样本路径与改前逐位一致（回归口径）。
                    {
                        const size_t nb = batch.inputs.size();
                        if (nb > 1) {
                            const float inv_nb = 1.0f / static_cast<float>(nb);
                            float* gd = grad_4d.data();
                            const size_t gn = grad_4d.size();
                            for (size_t i = 0; i < gn; ++i) gd[i] *= inv_nb;
                        }
                    }
                    // ── loss scaling 缩放点②（P1，唯一，非检测分支）：×1/nb 块之后、
                    //    store 前整块 ×S（fp32 一遍扫）。S==1（OFF 轨）⇒ if 分支
                    //    整段短路、零运算，与改前逐位一致（C1 铁律）。──
                    if (grad_scaler.scale() != 1.0f) {
                        grad_scaler.scale_buffer(grad_4d.data(), grad_4d.size());
                    }
                    dag_state_->grad_router.store(last_name, grad_4d);
                    if (!backward_once(last_name)) {
                        return mylib::result<TrainResult>::success(std::move(result));
                    }
                }
            }

            // ── loss scaling 解除点（P1，唯一）：全部 backward_once 完成后、
            //    optimizer.step() 之前——先 ÷S 再让 step 首部 compute_clip_scale_
            //    做 NaN/inf 置零与 max_grad_norm 范数裁剪，否则裁剪阈值语义被放大
            //    S 倍，且 step 内置零会毁掉 inf 信号（方案 §4.2 硬理由）。
            //    enabled=false（OFF 轨 autocast=0，S≡1）⇒ 整段短路，step 路径
            //    与改前逐位一致（C1 铁律）；ON 轨非有限 → 梯度已全置零 + S 减半，
            //    本步跳过 step（直接 zero_grad）——丢步分支。──
            bool scaler_skip_step = false;
            if (grad_scaler.enabled()) {
                if (!grad_scaler.unscale_and_check(train_params)) {
                    scaler_skip_step = true;
                }
            }

            // ── 优化器更新 ──
            {
                diagnostics::segment_timer seg("opt_step");
                // scaler_skip_step 仅 ON 轨可能为真；OFF 轨恒 false ⇒ step 必执行，
                // 与改前运算顺序逐位一致
                if (!scaler_skip_step) {
                    auto step_result = optimizer.step();
                    if (!step_result.ok()) {
                        result.message = "DAGTrainer::run: 优化器 step 失败（" + step_result.message() + "）";
                        return mylib::result<TrainResult>::success(std::move(result));
                    }
                }
                optimizer.zero_grad();
            }

            // ── 日志（每 N batch） ──
            if (cfg.log_every > 0 && (bi + 1) % cfg.log_every == 0) {
                auto batch_end = std::chrono::steady_clock::now();
                float batch_sec = std::chrono::duration<float>(batch_end - batch_start).count();
                float batch_loss = epoch_loss / static_cast<float>(total_samples);
                print(MES::_inf, "Epoch {}/{} | batch {}/{} | {} | lr= {:.6f} | {:.1f}s",
                    epoch, cfg.epochs,
                    bi + 1, batch_count,
                    // 空窗回退末样本值：本批窗口非空才取加权聚合，空窗（防御态）取
                    // format_loss()，与非 yolov8 基类默认回退行为等价、逐位一致
                    loss_fn_->has_loss_report_window() ? loss_fn_->format_loss_batch()
                                                       : loss_fn_->format_loss(),
                    optimizer.learning_rate(),
                    batch_sec);
                // 消费即清窗：下个窗口从当前批起（非 yolov8 损失为基类 no-op）
                loss_fn_->reset_loss_report_window();
            }
        }

        // ── epoch 汇总 ──
        float avg_loss = (total_samples > 0)
            ? epoch_loss / static_cast<float>(total_samples) : 0.0f;
        result.losses.push_back(avg_loss);
        // 本轮 best 基准用的 val 信息：默认视为本轮无 val（best 回退看训练 avg_loss），
        // 仅当下方 val 评估成功时覆写
        bool has_val_loss = false;
        float val_loss = 0.0f;

        if (metrics_collector) {
            metrics_collector->record_epoch(epoch, avg_loss, 0.0f, optimizer.learning_rate());
        }
        result.learning_rates.push_back(optimizer.learning_rate());

        auto epoch_end = std::chrono::steady_clock::now();
        float epoch_sec = std::chrono::duration<float>(epoch_end - epoch_start).count();
        // 每 epoch 结尾固定输出一行汇总（_inf，不落盘）；batch 行仍受 log_every 门控
        print(MES::_inf, "Epoch {}/{} 汇总 | avg_loss= {:.6f} | lr= {:.6f} | {:.1f}s",
              epoch, cfg.epochs, avg_loss, optimizer.learning_rate(), epoch_sec);
        // ── F3 观测：每 100 epoch 额外打一条 _log 同内容副本（negHi/negMax 落盘）──
        // 原 Epoch 行是 _inf 且受 log_every 门控，用户训练日志只留 LOG 级 → 观测盲；
        // 最小侵入：不改原行，每 100 epoch 在汇总处额外 _log 一条（与 log_every 无关）。
        if ((epoch + 1) % 100 == 0) {
            print(MES::_log, "Epoch {}/{} | batch {}/{} | {} | lr= {:.6f}",
                  epoch, cfg.epochs, batch_count, batch_count,
                  // 空窗回退末样本值：批行若恰在本 epoch 最后一批消费清窗（log_every=1
                  // 必现），窗口已空 → 加权聚合会打出全零元组致 negHi/negMax 观测失真，
                  // 改取 format_loss() 末样本真值；非空则取窗口加权聚合
                  loss_fn_->has_loss_report_window() ? loss_fn_->format_loss_batch()
                                                     : loss_fn_->format_loss(),
                  optimizer.learning_rate());
            // 消费即清窗（epoch 起点另有兜底 reset，见训练循环头部）；
            // 空窗时无物可清，clear() 对空 vector 为 no-op，逻辑保持现状
            loss_fn_->reset_loss_report_window();
        }

        // ── 保存检查点 ──
        if (cfg.save_every > 0 && (epoch + 1) % cfg.save_every == 0
            && !cfg.checkpoint_dir.empty()) {
            // T6-R0：epoch 级事件细键（嵌套于 epoch_misc，独占口径自动扣除）
            attr_segment_timer attr_ckpt("epoch_ckpt_save");
            std::string path = cfg.checkpoint_dir + "/epoch_" +
                               std::to_string(epoch + 1) + ".json";
            auto saved = CheckpointIO::save(operators, path,
                                            CheckpointMetadata{epoch + 1, avg_loss});
            if (!saved.ok()) {
                result.message = "DAGTrainer::run: 检查点保存失败（" + saved.message() + "）";
                return mylib::result<TrainResult>::success(std::move(result));
            }
        }

        // （每 epoch 无条件导出模型已移除：原逻辑会反复覆盖保存几十次，
        //   改为下方 best/final 两次保存语义——_best 创新低即导出、_final 结束导出）

        // ── val 纯推理评估（val_loss）+ 可视化（image 数据集）──
        if (cfg.val_interval > 0 && (epoch + 1) % cfg.val_interval == 0) {
            // 走数据集基类统一接口取划分索引，不特化具体数据集类型
            auto val_idx = dataset.indices_by_split("val");
            // val 为空时回退到训练集抽样
            if (val_idx.empty()) {
                val_idx = dataset.indices_by_split("train");
            }
            if (!val_idx.empty()) {
                std::mt19937 rng(cfg.seed + static_cast<unsigned>(epoch));
                std::shuffle(val_idx.begin(), val_idx.end(), rng);
                if (cfg.val_samples > 0 && val_idx.size() > static_cast<size_t>(cfg.val_samples))
                    val_idx.resize(static_cast<size_t>(cfg.val_samples));

                // 纯推理评估（no_grad）取 val_loss
                {
                    // T6-R0：epoch 级事件细键（嵌套于 epoch_misc）
                    attr_segment_timer attr_val("epoch_val");
                    auto ev = evaluate_loss(dataset, val_idx);
                    if (ev.ok()) {
                        result.val_losses.push_back(ev.value());
                        result.val_epochs.push_back(epoch + 1);
                        // 记录本轮 val_loss 供 best 跟踪判定（val 轮只看 val_loss 基准）
                        has_val_loss = true;
                        val_loss = ev.value();
                        std::printf("[val] Epoch %d | val_loss= %.6f | %zu samples\n",
                            epoch + 1, ev.value(), val_idx.size());
                    } else {
                        result.message = "DAGTrainer::run: val 评估失败（" + ev.message() + "）";
                    }
                }

                // 可视化：绑死 image（检测）数据集，其余类型安全跳过
                if (auto* dds = dynamic_cast<const data::DetectDataset*>(&dataset)) {
                    // T6-R0：epoch 级事件细键（嵌套于 epoch_misc）
                    attr_segment_timer attr_vis("epoch_vis");
                    // 确定保存路径：优先用户指定，其次用 ModelManager 标准路径
                    std::string save_dir = cfg.vis_dir;
                    if (save_dir.empty()) {
                        ModelManager mgr;
                        std::string mname = cfg.model_name.empty() ? config_.name : cfg.model_name;
                        save_dir = mgr.get_validation_dir(mname, epoch + 1).string();
                    }
                    std::filesystem::create_directories(save_dir);
                    std::string save_path = save_dir + "/val_epoch_" + std::to_string(epoch + 1);

                    run_inference_vis_(*dds, val_idx, cfg.val_conf, save_path, "", 0,
                                       metrics_collector.get(), cfg.vis_cfg.per_sample_dump);
                }
            }
        }

        // ── best 模型跟踪导出（每轮至多一次，_best 后缀命名与 full_trainer 约定一致）──
        // 基准选择：本轮成功取得新 val_loss 时只看 val_loss（验证指标更能反映泛化，
        // 也避免同轮 val 与训练 loss 双重导出）；未触发 val / val 集为空 / val 评估
        // 失败时回退训练 avg_loss。metric 创新低时立即用当前 operators 覆盖导出 _best，
        // 不在内存里另存权重副本——磁盘上的 best 始终是历史最优快照
        if (cfg.export_cfg.enabled) {
            float metric = has_val_loss ? val_loss : avg_loss;
            if (metric < best_metric) {
                best_metric = metric;
                // T6-R0：epoch 级事件细键（嵌套于 epoch_misc）
                attr_segment_timer attr_best("epoch_best_export");
                auto exported = exporter.export_all_formats(
                    operators, export_name + "_best", export_dir, &onnx_ctx);
                // best 是增量优化产物：导出失败仅告警不中断训练——中断会让已完成的
                // epoch 全部作废，而后续更低 metric 的轮次仍有机会覆盖出正确的 best
                if (exported.ok()) {
                    // 路径恒定（同名覆盖写），只在首次成功时记账一次：
                    // 每次刷新都 append 会让 exported_files 刷出成片的重复 _best 行
                    if (best_export_paths.empty()) {
                        best_export_paths = std::move(exported.value());
                        result.exported_files.insert(
                            result.exported_files.end(),
                            best_export_paths.begin(),
                            best_export_paths.end());
                    }
                } else {
                    print(MES::_err, "DAGTrainer::run: best 模型导出失败（{}）",
                          exported.message());
                }
            }
        }

        // ── 纯观测钩子（TrainConfig::on_epoch_end，缺省 nullptr 零行为变化）：
        // checkpoint/val/best 导出等 epoch 事件全部完成之后、下一轮开始之前回调 ──
        if (cfg.on_epoch_end) {
            cfg.on_epoch_end(epoch + 1);
        }

        // T4-1：本轮全程墙钟入 timing.epoch_times——本处为唯一 push 点（轮体无
        // continue/break，仅存整函数 early-return；中途 return 不经此点，与
        // total_seconds 只在 run 末尾写入的旧行为一致）。起点取轮头 epoch_start，
        // 覆盖含 checkpoint/val/best 导出/on_epoch_end 钩子在内的全部轮内事件
        result.timing.epoch_times.push_back(
            std::chrono::duration<float>(
                std::chrono::steady_clock::now() - epoch_start).count());

    }

    // ── T4-R0 归因收口（纯观测零语义）：CPU 反向 backward_multi 按算子分桶一览 ──
    // 动态键 "bwd_cpu_multi_<type>" 不进探针 [vram-attr] 的固定字段（探针测试文件
    // 本轮不可改），训练结束一次性打印，供归因日志核对：
    //   Σ分桶 + bwd_cpu_merge + bwd_cpu_compute残差 ≈ 原粗桶（独占口径 Σ守恒）。
    // 无分桶键（如未进入 CPU 反向段的空跑）则不打印，避免纯前向测试多一行噪声。
    {
        const auto seg = diagnostics::gpu_segment_ms();
        uint64_t op_sum = 0;
        std::string buckets;
        for (const auto& kv : seg) {
            if (kv.first.rfind("bwd_cpu_multi_", 0) == 0) {
                op_sum += kv.second;
                if (!buckets.empty()) buckets += ' ';
                buckets += kv.first + '=' + std::to_string(kv.second);
            }
        }
        if (!buckets.empty()) {
            auto get = [&seg](const char* k) -> uint64_t {
                auto it = seg.find(k);
                return it == seg.end() ? 0ull : it->second;
            };
            print(MES::_inf,
                  "[t4-attr] bwd_cpu_multi_sum_ms={} bwd_cpu_merge_ms={} "
                  "bwd_cpu_compute_residual_ms={} | {}",
                  op_sum, get("bwd_cpu_merge"), get("bwd_cpu_compute"), buckets);
            // T4-R1：detect head 反向内部阶段键（"t4_dh_*"，嵌套于
            // bwd_cpu_multi_detect_head 之内 ⇒ 上方 buckets 里该桶值已降为残差，
            // 阶段和 + 残差 ≈ T4-R0 桶值）。同为训练结束一次性打印（纯观测）。
            std::string phases;
            uint64_t phase_sum = 0;
            for (const auto& kv : seg) {
                if (kv.first.rfind("t4_dh_", 0) == 0) {
                    phase_sum += kv.second;
                    if (!phases.empty()) phases += ' ';
                    phases += kv.first + '=' + std::to_string(kv.second);
                }
            }
            if (!phases.empty()) {
                print(MES::_inf, "[t4dh-attr] phase_sum_ms={} | {}",
                      phase_sum, phases);
            }
        }
    }

    // ── T5-R0 归因收口（纯观测零语义）：close_drain 拆批站点 + fence 耗时分项 ──
    // split_<site> 独立累计（不入 segment_ms ⇒ Σ分段键与探针 remainder 零影响）；
    // 归因口径：close_drain ≈ Σsplit_wall + 残差（站点窗口与 close_drain 同窗，
    // 残差=计时器 ms 截断/装配差），窗口内等待=Σsplit_wait（剩余=提交执行+批尾账本）。
    // [t5r0-fence] 只读既有记账（次数口径零改动；µs 累计换算 ms），时点在 epoch 循环
    // 之后、任何收尾评估之前 ⇒ 与探针 epoch=30 行的 fence 计数同刻可比。
    // 无拆批键（如未进入 GPU 关批路径的空跑）不打印，避免纯前向测试多行噪声。
    {
        const auto& ss = t5_split_stats();
        if (!ss.empty()) {
            const auto seg = diagnostics::gpu_segment_ms();
            auto seg_get = [&seg](const char* k) -> uint64_t {
                auto it = seg.find(k);
                return it == seg.end() ? 0ull : it->second;
            };
            uint64_t wall_us = 0, wait_us = 0;
            std::string sites;
            for (const auto& kv : ss) {
                wall_us += kv.second.wall_us;
                wait_us += kv.second.wait_us;
                sites += " split_" + kv.first + "_ms=" +
                         std::to_string(kv.second.wall_us / 1000) +
                         " wait_ms=" + std::to_string(kv.second.wait_us / 1000) +
                         " n=" + std::to_string(kv.second.calls);
            }
            const uint64_t wall_ms = wall_us / 1000;
            const uint64_t wait_ms = wait_us / 1000;
            const uint64_t close_ms = seg_get("close_drain");
            // 残差按 int64 打（close_drain 逐事件 ms 截断 vs µs 汇总，允许 ±个位抖动）
            const int64_t resid =
                static_cast<int64_t>(close_ms) - static_cast<int64_t>(wall_ms);
            print(MES::_inf,
                  "[t5r0-attr] close_drain_ms={} split_sum_ms={} split_wait_ms={} "
                  "split_nonwait_ms={} split_resid_ms={} |{}",
                  close_ms, wall_ms, wait_ms,
                  wall_ms > wait_ms ? wall_ms - wait_ms : 0ull, resid, sites);
            print(MES::_inf,
                  "[t5r0-fence] batch_tail={} batch_tail_ms={} transfer={} "
                  "transfer_ms={} other={} other_ms={} total_ms={}",
                  rhi::fence_wait_count(rhi::fence_wait_kind::batch_tail),
                  rhi::fence_wait_ms(rhi::fence_wait_kind::batch_tail),
                  rhi::fence_wait_count(rhi::fence_wait_kind::transfer),
                  rhi::fence_wait_ms(rhi::fence_wait_kind::transfer),
                  rhi::fence_wait_count(rhi::fence_wait_kind::other),
                  rhi::fence_wait_ms(rhi::fence_wait_kind::other),
                  rhi::fence_wait_ms());
        }
    }

    // 计算高级指标
    if (metrics_collector) {
        if (cfg.vis_cfg.confusion_matrix.enabled) {
            metrics_collector->compute_confusion_matrix(cfg.vis_cfg.confusion_matrix.iou_threshold);
        }
        if (cfg.vis_cfg.pr_curve.enabled) {
            metrics_collector->compute_pr_curve(cfg.vis_cfg.pr_curve.num_thresholds);
        }
        if (cfg.vis_cfg.f1_curve.enabled) {
            metrics_collector->compute_f1_curve(cfg.vis_cfg.f1_curve.num_thresholds);
        }
        metrics_collector->fill_result(result);
    }
    
    // 生成可视化图表
    if (visualizer) {
        std::string output_dir = cfg.vis_cfg.output_dir;
        if (output_dir.empty()) {
            ModelManager mgr;
            std::string mname = cfg.model_name.empty() ? config_.name : cfg.model_name;
            output_dir = mgr.get_model_dir(mname).string();
        }
        std::filesystem::create_directories(output_dir);
        visualizer->generate_all(result, output_dir, 
            cfg.model_name.empty() ? config_.name : cfg.model_name);
    }

    result.ok = true;
    result.final_loss = result.losses.empty() ? 0.0f : result.losses.back();

    // ── test 纯推理评估（test_loss）+ 可视化（image 数据集）──
    if (cfg.test_on_finish) {
        // 走数据集基类统一接口取划分索引，不特化具体数据集类型
        auto test_idx = dataset.indices_by_split("test");
        // test 为空时回退到训练集
        if (test_idx.empty()) {
            test_idx = dataset.indices_by_split("train");
        }
        if (!test_idx.empty()) {
            if (cfg.test_samples > 0 && test_idx.size() > static_cast<size_t>(cfg.test_samples)) {
                std::mt19937 rng(cfg.seed);
                std::shuffle(test_idx.begin(), test_idx.end(), rng);
                test_idx.resize(static_cast<size_t>(cfg.test_samples));
            }
            // 纯推理评估（no_grad）取 test_loss
            auto ev = evaluate_loss(dataset, test_idx);
            if (ev.ok()) {
                result.test_loss = ev.value();
                std::printf("[test] final test_loss= %.6f | %zu samples\n",
                    ev.value(), test_idx.size());
            } else {
                result.message = "DAGTrainer::run: test 评估失败（" + ev.message() + "）";
            }

            // 可视化：绑死 image（检测）数据集，其余类型安全跳过
            if (auto* dds = dynamic_cast<const data::DetectDataset*>(&dataset)) {
                std::string save_dir = cfg.vis_dir;
                if (save_dir.empty()) {
                    ModelManager mgr;
                    std::string mname = cfg.model_name.empty() ? config_.name : cfg.model_name;
                    // test 结果保存到模型根目录
                    save_dir = mgr.get_model_dir(mname).string();
                }
                std::filesystem::create_directories(save_dir);
                std::string save_path = save_dir + "/test_final";
                run_inference_vis_(*dds, test_idx, cfg.test_conf, save_path, "", 0,
                                   nullptr, cfg.vis_cfg.per_sample_dump);
            }
        }
    }

    // 训练结束时导出最终模型（_final，与训练中的 _best 最优快照区分）
    if (cfg.export_cfg.enabled && cfg.export_cfg.export_on_finish) {
        auto exported = exporter.export_all_formats(
            operators, export_name + "_final", export_dir, &onnx_ctx);
        if (exported.ok()) {
            result.exported_files.insert(
                result.exported_files.end(),
                exported.value().begin(),
                exported.value().end());
        }
    }
    
    // 计算耗时统计
    auto train_end = std::chrono::steady_clock::now();
    result.timing.total_seconds = std::chrono::duration<float>(train_end - train_start).count();
    if (!result.timing.epoch_times.empty()) {
        float total_epoch_time = 0;
        for (float t : result.timing.epoch_times) total_epoch_time += t;
        result.timing.avg_epoch_seconds = total_epoch_time / result.timing.epoch_times.size();
        // 每批均摊 = total_seconds / (完成轮数 × 每轮批数)；口径：含 epoch 事件/
        // 验证等全部墙钟的每批均摊（epoch_times 空集时整块跳过，保持 0 旧行为）
        result.timing.avg_batch_seconds = result.timing.total_seconds /
            (static_cast<float>(result.timing.epoch_times.size()) *
             static_cast<float>(batch_count));
    }

    return mylib::result<TrainResult>::success(std::move(result));
}

// ==============================================================================
// DAGTrainer::forward_impl_ — 纯推理前向（no_grad），供 val/test loss 评估复用
// 与 run() 中 forward_once 逻辑等价，但作为成员方法可复用
// GPU 路由：复用 forward_once 的 device-aware 路由（store_compute + 单输入后层自管理 + 多输入 get_as_cpu）
// ==============================================================================
bool DAGTrainer::forward_impl_(const Tensor& input_4d, std::string& out_last) {
    auto& ops = dag_state_->dag->operators;
    if (!inference_mode_) {
        dag_state_->dag->router.clear();
        dag_state_->grad_router.clear();
    }

    const bool use_gpu = (device_ == compute::compute_device::RHI);

    // 命令批录：开始批次录制（device=RHI 时）
    if (use_gpu) {
        auto& ctx = compute::compute_context::instance();
        if (ctx.available() && ctx.dispatcher()) {
            ctx.dispatcher()->begin_batch();
        }
    }

    for (size_t oi = 0; oi < ops.size(); ++oi) {
        const std::string& op_name = dag_state_->dag->operator_names[oi];
        auto& op = ops[oi];
        auto deps = runtime::DAGBuilder::get_dependencies(op_name, dag_state_->connections);

        // 多输入算子：GPU 路径走 forward_multi_device，否则 CPU forward_multi
        if (deps.size() > 1) {
            if (use_gpu && op->supports_gpu()) {
                std::vector<gpu::ComputeInput> multi_ci;
                for (auto& d : deps) {
                    if (!dag_state_->dag->router.has(d)) {
                        return false;
                    }
                    gpu::ComputeInput ci;
                    if (dag_state_->dag->router.has_compute(d)) {
                        const auto& prev_co = dag_state_->dag->router.get_compute(d);
                        if (prev_co.has_gpu()) {
                            ci = gpu::ComputeInput::from_gpu(prev_co.gpu, prev_co.layout);
                        } else {
                            ci = gpu::ComputeInput::from_cpu(prev_co.cpu, prev_co.layout);
                        }
                    } else {
                        ci = gpu::ComputeInput::from_cpu(
                            dag_state_->dag->router.get(d), LayoutKind::image);
                    }
                    multi_ci.push_back(std::move(ci));
                }
                auto fwd_r = op->forward_multi_device(multi_ci);
                if (fwd_r.ok()) {
                    dag_state_->dag->router.store_compute(op_name, fwd_r.value());
                    continue;
                }
                // GPU 失败 → 回退 CPU
            }
            std::vector<Tensor> multi_inputs;
            for (auto& d : deps) {
                if (!dag_state_->dag->router.has(d)) {
                    return false;
                }
                multi_inputs.push_back(dag_state_->dag->router.get_as_cpu(d));
            }
            auto r = op->forward_multi(multi_inputs);
            if (!r.ok()) return false;
            dag_state_->dag->router.store(op_name, r.value());
            continue;
        }

        // 单输入算子
        if (deps.empty()) {
            // source 算子：使用初始输入
            // GPU 路径：最少传输
            if (use_gpu && op->supports_gpu()) {
                auto ci = gpu::ComputeInput::from_cpu(input_4d, LayoutKind::image);
                auto fwd_r = op->forward_device(ci);
                if (fwd_r.ok()) {
                    // GPU 成功：存储 ComputeOutput（保持 GPU 数据，不下载）
                    dag_state_->dag->router.store_compute(op_name, fwd_r.value());
                    continue;
                }
                // GPU 失败 → 回退 CPU
            }
            auto fwd = op->forward(input_4d);
            if (!fwd.ok()) return false;
            dag_state_->dag->router.store(op_name, fwd.value());
        } else {
            // 非 source 算子：从 router 获取输入
            const std::string& dep_name = deps[0];
            if (!dag_state_->dag->router.has(dep_name)) {
                return false;
            }

            // GPU 路径：最少传输
            if (use_gpu && op->supports_gpu()) {
                // 构造 ComputeInput：优先复用前层 GPU 数据（零传输）
                gpu::ComputeInput ci;
                if (dag_state_->dag->router.has_compute(dep_name)) {
                    const auto& prev_co = dag_state_->dag->router.get_compute(dep_name);
                    if (prev_co.has_gpu()) {
                        // 前层 GPU → 本层 GPU：零传输
                        ci = gpu::ComputeInput::from_gpu(prev_co.gpu, prev_co.layout);
                    } else {
                        // 前层 CPU → 本层 GPU：本层自行上传（1 次）
                        ci = gpu::ComputeInput::from_cpu(prev_co.cpu, prev_co.layout);
                    }
                } else {
                    // 前层只有 CPU 数据 → 本层自行上传（1 次）
                    ci = gpu::ComputeInput::from_cpu(
                        dag_state_->dag->router.get(dep_name), LayoutKind::image);
                }

                auto fwd_r = op->forward_device(ci);
                if (fwd_r.ok()) {
                    // GPU 成功：存储 ComputeOutput（保持 GPU 数据，不下载）
                    dag_state_->dag->router.store_compute(op_name, fwd_r.value());
                    continue;
                }
                // GPU 失败 → 回退 CPU
            }

            // CPU 路径：获取 CPU 数据（如果前层是 GPU 则下载）
            Tensor fwd_input = dag_state_->dag->router.get_as_cpu(dep_name);
            auto fwd = op->forward(fwd_input);
            if (!fwd.ok()) return false;
            dag_state_->dag->router.store(op_name, fwd.value());
        }
    }

    // 命令批录：提交批次（device=RHI 时一次同步）
    if (use_gpu) {
        auto& ctx = compute::compute_context::instance();
        if (ctx.available() && ctx.dispatcher()) {
            ctx.dispatcher()->end_batch_submit();
        }
    }

    out_last = dag_state_->dag->operator_names.back();
    return dag_state_->dag->router.has(out_last);
}

// ==============================================================================
// DAGTrainer::evaluate_loss — 纯推理评估（no_grad）：逐样本前向 + loss 累加平均
// 走 Dataset 基类统一接口，不特化具体数据集类型；不调用 backward、不更新参数
// ==============================================================================
mylib::result<float> DAGTrainer::evaluate_loss(
    const data::Dataset& dataset,
    const std::vector<size_t>& indices) {
    if (indices.empty()) {
        return mylib::result<float>::failure(mylib::error_code::invalid_argument,
            "evaluate_loss: 评估索引为空");
    }
    const bool is_detect = (loss_fn_ && loss_fn_->type() == "yolov8");
    double sum = 0.0;
    size_t count = 0;

    // R2a-2：评估只读 —— Yolov8Loss 走浅拷贝分配器，验证/测试集的 compute
    // 不推进训练状态机（ema_/last_neg_max_/q_ema_/q_align_ 全部保持评估前快照）。
    // 非虚新方法 + dynamic_cast（同 run() 内配置注入先例），LossBase 接口不动。
    // eval 恒 sample 分母口径（denom_scope 不影响评估：逐样本无批上下文，且
    // !eval_mode_ 是批分母消费门之一）——train/val 口径差异已知、有意保留。
    auto* yolov8_loss = dynamic_cast<loss::Yolov8Loss*>(loss_fn_.get());
    if (yolov8_loss) yolov8_loss->set_eval_mode(true);

    inference_mode_ = true;  // no_grad：不清 router，前向不累积梯度
    // eval 数值口径守卫（RAII）：与生产推理（run_yolov8/InferenceEngine 的
    // set_training(false)、running 统计）同口径；职责区别于上面 inference_mode_
    // （no_grad），析构（含循环内 early return）恢复训练缺省 true（见类注释）
    eval_training_guard eval_guard(dag_state_->dag->operators);
    // [VAL-STRATA] 按样本 GT 数分桶累计 val_loss（仅 detect；分层=用户长跑验收口径：
    // 单框 nGT=1 不回退 / 多框 nGT=2-4、nGT≥5 抬起）。非 detect 样本不入桶。
    double strata_sum[3] = {0.0, 0.0, 0.0};   // 桶：nGT=1 / 2-4 / >=5
    size_t strata_n[3] = {0, 0, 0};
    for (auto idx : indices) {
        auto sample = dataset.get(idx);
        if (!sample.ok()) continue;
        const Tensor& input = sample.value().input;
        Tensor input_4d = (input.ndim() == 3) ? input.unsqueeze(0) : input;

        std::string last_name;
        if (!forward_impl_(input_4d, last_name)) continue;
        const Tensor raw = dag_state_->dag->router.get_as_cpu(last_name);

        // pred/target 维度对齐（与 run() 训练循环口径一致）
        Tensor pred = raw;
        if (!is_detect && raw.ndim() == 4 && raw.dim(0) == 1
            && sample.value().target.ndim() == 3) {
            pred = raw.squeeze(0);
        }

        auto lv = loss_fn_->compute(pred, sample.value().target);
        if (!lv.ok()) continue;
        sum += lv.value();
        ++count;
        if (is_detect) {
            const size_t ngt = sample.value().target.size() / 5;   // [N,5] → GT 数
            // 桶标签 nGT=1/2-4/>=5：无 GT（ngt==0）样本不入桶（与 VAL-VIS 分层口径一致）
            if (ngt >= 1) {
                const int b = (ngt == 1) ? 0 : (ngt <= 4 ? 1 : 2);
                strata_sum[b] += lv.value();
                ++strata_n[b];
            }
        }
    }
    inference_mode_ = false;
    if (yolov8_loss) yolov8_loss->set_eval_mode(false);   // 训练态恢复
    dag_state_->dag->router.clear();

    if (count == 0) {
        return mylib::result<float>::failure(mylib::error_code::invalid_argument,
            "evaluate_loss: 无有效样本可评估");
    }
    // [VAL-STRATA] 分层 val_loss 打印（_log 级恒落盘：log_enable=false 也落，
    // 与 [VAL-VIS] summary 同款落盘修复口径）；空桶值打 "-" 且 n=0。
    // 口径 = eval 同函数重算（size_weighted_loss 等 loss 侧键对 val 同源生效，
    // 训练/验证同口径 ⇒ 三臂长跑 val_loss 可比）。
    if (is_detect) {
        auto bstr = [](double s, size_t n) {
            if (n == 0) return std::string("-");
            std::ostringstream os;
            os << std::fixed << std::setprecision(6) << (s / static_cast<double>(n));
            return os.str();
        };
        print(MES::_log,
              "[VAL-STRATA] val_loss nGT=1={}(n={}) | nGT=2-4={}(n={}) | nGT>=5={}(n={})",
              bstr(strata_sum[0], strata_n[0]), strata_n[0],
              bstr(strata_sum[1], strata_n[1]), strata_n[1],
              bstr(strata_sum[2], strata_n[2]), strata_n[2]);
    }
    return mylib::result<float>::success(static_cast<float>(sum / count));
}

// ==============================================================================
// DAGTrainer::run(cfg) - 自动从 config.dataset 创建数据集
// ==============================================================================
mylib::result<TrainResult> DAGTrainer::run(const TrainConfig& cfg) {
    TrainResult result;

    // 前置检查
    if (!dag_state_ || !dag_state_->dag) {
        result.message = "DAGTrainer::run(cfg): DAG 未构建，请先调用 build()";
        return mylib::result<TrainResult>::success(std::move(result));
    }

    // 1. 从 config_.dataset 通过 DatasetRegistry 创建数据集
    if (config_.dataset.type.empty()) {
        result.message = "DAGTrainer::run(cfg): 未指定数据集类型（config.dataset.type 为空），"
                         "请使用 run(dataset, cfg) 显式传入数据集";
        return mylib::result<TrainResult>::success(std::move(result));
    }

    auto ds_result = registry::DatasetRegistry::create(config_.dataset);
    if (!ds_result.ok()) {
        result.message = "DAGTrainer::run(cfg): 数据集创建失败（" + ds_result.message() + "）";
        return mylib::result<TrainResult>::success(std::move(result));
    }
    auto owned_ds = std::move(ds_result.value());

    // 2. num_classes 推断：如果 detect_head.num_classes 为 auto/-1，从数据集推断并重建 DAG
    bool needs_rebuild = false;
    NetworkConfig resolved_config = config_;
    if (auto* detect_ds = dynamic_cast<const data::DetectDataset*>(owned_ds.get())) {
        int actual_nc = detect_ds->num_classes();
        if (actual_nc > 0) {
            for (auto& op : resolved_config.operators) {
                if (op.type == "detect_head") {
                    auto it = op.params.find("num_classes");
                    if (it != op.params.end()) {
                        // nc="auto" 或 nc=-1 意为 auto：从数据集推断
                        bool is_auto = false;
                        if (auto* i = std::any_cast<int>(&it->second)) {
                            is_auto = (*i == -1);
                        } else if (auto* s = std::any_cast<std::string>(&it->second)) {
                            is_auto = (*s == "auto");
                        } else if (auto* d = std::any_cast<double>(&it->second)) {
                            is_auto = (*d < 0);
                        }
                        if (is_auto) {
                            it->second = actual_nc;
                            needs_rebuild = true;
                            print(MES::_inf,
                                  "DAGTrainer: num_classes 'auto' → {} (从数据集推断)",
                                  actual_nc);
                        }
                    }
                }
            }
        }
    }

    // 3. 如果 num_classes 需要推断，重建 DAG
    if (needs_rebuild) {
        auto build_ok = build(resolved_config, owned_ds.get());
        if (!build_ok.ok()) {
            result.message = "DAGTrainer::run(cfg): 重建 DAG 失败（" + build_ok.message() + "）";
            return mylib::result<TrainResult>::success(std::move(result));
        }
    }

    // 4. 调用原有的 run(dataset, cfg) 执行训练循环
    return run(*owned_ds, cfg);
}

// ==============================================================================
// DAGTrainer::run_inference_vis_ — 推理可视化（batch 前向 → 解码 → 画图 → 保存）
// ==============================================================================
void DAGTrainer::run_inference_vis_(
    const data::DetectDataset& ds,
    const std::vector<size_t>& indices,
    float conf_threshold,
    const std::string& save_path_prefix,
    const std::string& split_name,
    int epoch,
    TrainingMetricsCollector* metrics_collector,
    bool per_sample_dump)
{
    auto& ops = dag_state_->dag->operators;

    // 内联前向逻辑：复用 forward_impl_（含 GPU 路由，与 run() 中 forward_once 等价）
    auto forward_once_impl = [&](const Tensor& input_4d, std::string& out_last) -> bool {
        return forward_impl_(input_4d, out_last);
    };

    // 构造 PostProcessConfig
    inference::PostProcessConfig pcfg;
    pcfg.decoder = "yolov8_decode";
    pcfg.conf_threshold = conf_threshold;
    pcfg.iou_threshold = 0.45f;
    pcfg.max_detections = 300;

    // 收集推理结果
    std::vector<std::vector<float>> all_inputs;
    std::vector<std::vector<float>> all_targets;
    std::vector<std::vector<std::array<float,6>>> all_dets;
    // 与上面三者三向对齐：只记录「成功走完解码」的样本对应的 dataset idx
    // （for 循环内任何 continue 都不入列，避免 idx 与数据错位）
    std::vector<size_t> used_indices;

    inference_mode_ = true;
    // eval 数值口径守卫（RAII，同 evaluate_loss）：VAL-VIS/PR/F1/混淆矩阵的前向
    // 与生产推理同口径用 running 统计；析构（含循环内 continue 后的各退出路径）
    // 恢复训练缺省 true（见 eval_training_guard 类注释的暖机效应说明）
    eval_training_guard eval_guard(dag_state_->dag->operators);
    for (auto idx : indices) {
        auto sample = ds.get(idx);
        if (!sample.ok()) continue;

        Tensor input_4d = sample.value().input.unsqueeze(0);
        std::string last_name;
        if (!forward_once_impl(input_4d, last_name)) continue;

        const Tensor raw = dag_state_->dag->router.get_as_cpu(last_name);

        // 填充 detect 元数据
        auto get_tensor = [&](const std::string& name, Tensor& t) -> bool {
            if (!dag_state_->dag->router.has(name)) return false;
            t = dag_state_->dag->router.get_as_cpu(name);
            return true;
        };
        pcfg.batch_size = 1;
        inference::fill_detect_config(pcfg, config_, ops,
            dag_state_->dag->operator_names, get_tensor, {input_4d});

        // 解码
        auto dec = inference::PostProcessorRegistry::instance().create("yolov8_decode", pcfg);
        if (!dec.ok()) continue;
        auto result = dec.value()->decode({raw}, pcfg);
        if (!result.ok()) continue;

        // 收集 input/target/detections
        all_inputs.push_back(data::to_batch_inputs({sample.value().input})[0]);
        all_targets.push_back(data::to_batch_targets({sample.value().target})[0]);

        // detections[0] 是单样本结果，转为 array<float,6> 格式（归一化 ltrb）
        std::vector<std::array<float,6>> dets;
        if (!result.value().detections.empty()) {
            for (const auto& det : result.value().detections[0]) {
                dets.push_back({det.l, det.t, det.r, det.b,
                    static_cast<float>(det.class_id), det.confidence});
            }
        }
        all_dets.push_back(std::move(dets));
        used_indices.push_back(idx);   // 三向对齐：与 input/target/det 同步入列
    }
    inference_mode_ = false;
    dag_state_->dag->router.clear();

    // 收集检测指标（如果提供了 metrics_collector）
    if (metrics_collector) {
        std::vector<DetectionResult> det_results;
        std::vector<GroundTruth> gt_results;
        int num_classes = ds.num_classes();

        for (size_t i = 0; i < all_dets.size(); ++i) {
            // 转换检测结果
            for (const auto& d : all_dets[i]) {
                DetectionResult dr;
                dr.l = d[0]; dr.t = d[1]; dr.r = d[2]; dr.b = d[3];
                dr.class_id = static_cast<int>(d[4]);
                dr.confidence = d[5];
                det_results.push_back(dr);
            }

            // 转换 Ground Truth（从 target [cls, l, t, r, b] 格式）
            if (i < all_targets.size()) {
                const auto& tgt = all_targets[i];
                size_t num_boxes = tgt.size() / 5;
                for (size_t b = 0; b < num_boxes; ++b) {
                    GroundTruth gt;
                    gt.class_id = static_cast<int>(tgt[b * 5]);
                    gt.l = tgt[b * 5 + 1];
                    gt.t = tgt[b * 5 + 2];
                    gt.r = tgt[b * 5 + 3];
                    gt.b = tgt[b * 5 + 4];
                    gt_results.push_back(gt);
                }
            }
        }

        metrics_collector->record_detections(det_results, gt_results, num_classes);
    }

    // 画图 → 保存
    if (!all_inputs.empty()) {
        // ── [VAL-VIS] 数值仪器化：逐样本打印「解码 pred vs GT」归一化坐标 + IoU + 中心偏差 ──
        // 目的：用数值一锤定音地裁决「拼图上框偏位」是坐标/可视化 bug 还是模型真偏。
        // 解读口径见 tests/ai/neural_network/test_yolov8_multivis_probe.cpp 头注释。
        auto fmt4 = [](float v) {
            std::ostringstream os;
            os << std::fixed << std::setprecision(4) << v;
            return os.str();
        };
        double summary_sum = 0.0;   // 全样本 best IoU 累加（仅统计有 GT 的样本）
        size_t summary_n = 0;
        // [VAL-STRATA] 按样本 nGT 分桶累计 meanBestIoU 与 nPred（分层=用户长跑验收
        // 口径：单框 nGT=1 不回退 / 多框 nGT=2-4、nGT≥5 抬起）；无 GT 样本不入桶，
        // 与下方 summary 的 summary_n 口径一致。
        double str_iou_sum[3] = {0.0, 0.0, 0.0};   // 桶：nGT=1 / 2-4 / >=5（逐样本 meanBestIoU 之和）
        size_t str_iou_n[3] = {0, 0, 0};
        double str_np_sum[3] = {0.0, 0.0, 0.0};    // 同三桶（逐样本 nPred 之和）
        size_t str_np_n[3] = {0, 0, 0};

        for (size_t i = 0; i < all_inputs.size(); ++i) {
            // used_indices 与 input/target/det 三向对齐入列，正常必等长；
            // 一旦越界说明对齐已被破坏，静默回退 i 会打出错误 idx 日志 —— 告警并终止本轮日志
            if (i >= used_indices.size()) {
                print(MES::_war,
                      "[VAL-VIS] used_indices 长度({}) < 样本数({})，三向对齐破坏，终止逐样本日志",
                      used_indices.size(), all_inputs.size());
                break;
            }
            const size_t ds_idx = used_indices[i];
            const auto& tgt = all_targets[i];
            const auto& dets = all_dets[i];
            const size_t num_gt = tgt.size() / 5;

            // 1) GT 框列表：cls + 画布系归一化 ltrb（无 GT 标 "-"）
            std::ostringstream gt_os;
            if (num_gt == 0) {
                gt_os << "-";
            } else {
                for (size_t g = 0; g < num_gt; ++g) {
                    if (g) gt_os << " ";
                    gt_os << "cls=" << static_cast<int>(tgt[g * 5 + 0])
                          << "[" << fmt4(tgt[g * 5 + 1]) << ","
                          << fmt4(tgt[g * 5 + 2]) << ","
                          << fmt4(tgt[g * 5 + 3]) << ","
                          << fmt4(tgt[g * 5 + 4]) << "]";
                }
            }

            // 2) pred 框列表：cls + conf + ltrb（0 个标 "pred=0"）
            std::ostringstream pred_os;
            if (dets.empty()) {
                pred_os << "pred=0";
            } else {
                for (size_t j = 0; j < dets.size(); ++j) {
                    if (j) pred_os << " ";
                    const auto& d = dets[j];
                    pred_os << "cls=" << static_cast<int>(d[4])
                            << " conf=" << fmt4(d[5])
                            << "[" << fmt4(d[0]) << "," << fmt4(d[1]) << ","
                            << fmt4(d[2]) << "," << fmt4(d[3]) << "]";
                }
            }

            // 3) 每个 GT 的 best IoU（class-agnostic）+ best pred 的 cls/conf + 中心偏差
            std::ostringstream best_os;
            double sample_sum = 0.0;
            size_t sample_n = 0;
            if (num_gt == 0) {
                best_os << "-";
            } else {
                for (size_t g = 0; g < num_gt; ++g) {
                    const float gl = tgt[g * 5 + 1];
                    const float gtop = tgt[g * 5 + 2];
                    const float gr = tgt[g * 5 + 3];
                    const float gb = tgt[g * 5 + 4];
                    if (g) best_os << " ";

                    if (dets.empty()) {
                        // pred 为空的退化情形：IoU/中心偏差按 0 安全输出；
                        // 该 GT 同样计入汇总（IoU 记 0）——否则无 pred 样本的 GT 被剔出
                        // 汇总会让 meanBestIoU 系统性偏高，与「仅统计有 GT 的样本」口径不符
                        best_os << "gt" << g << ":iou=0.0000(no_pred)"
                                << " dcx=0.0000 dcy=0.0000";
                        ++sample_n;   // sample_sum += 0（不改和，只进分母）
                        continue;
                    }

                    // 以 dets[0] 为初值，保证「有 pred 但 IoU 全 0」时仍能给出 best pred
                    size_t best_j = 0;
                    float best_iou = ConfusionMatrixCalculator::compute_iou(
                        gl, gtop, gr, gb, dets[0][0], dets[0][1], dets[0][2], dets[0][3]);
                    for (size_t j = 1; j < dets.size(); ++j) {
                        const float iou = ConfusionMatrixCalculator::compute_iou(
                            gl, gtop, gr, gb, dets[j][0], dets[j][1], dets[j][2], dets[j][3]);
                        if (iou > best_iou) { best_iou = iou; best_j = j; }
                    }

                    const auto& bp = dets[best_j];
                    const float dcx = (bp[0] + bp[2]) * 0.5f - (gl + gr) * 0.5f;
                    const float dcy = (bp[1] + bp[3]) * 0.5f - (gtop + gb) * 0.5f;

                    best_os << "gt" << g << ":iou=" << fmt4(best_iou)
                            << "(cls=" << static_cast<int>(bp[4])
                            << " conf=" << fmt4(bp[5]) << ")"
                            << " dcx=" << (dcx >= 0 ? "+" : "") << fmt4(dcx)
                            << " dcy=" << (dcy >= 0 ? "+" : "") << fmt4(dcy);

                    sample_sum += best_iou;
                    ++sample_n;
                }
            }

            if (sample_n > 0) {
                summary_sum += sample_sum;
                summary_n += sample_n;
                // [VAL-STRATA] 分桶累计（仅 nGT≥1；逐样本 meanBestIoU + nPred）
                const int b = (num_gt == 1) ? 0 : (num_gt <= 4 ? 1 : 2);
                str_iou_sum[b] += sample_sum / static_cast<double>(sample_n);
                ++str_iou_n[b];
                str_np_sum[b] += static_cast<double>(dets.size());
                ++str_np_n[b];
            }

            std::ostringstream line;
            line << "idx=" << ds_idx
                 << " conf_thr=" << fmt4(conf_threshold)
                 << " nGT=" << num_gt
                 << " nPred=" << dets.size()
                 << " GT={" << gt_os.str() << "}"
                 << " pred={" << pred_os.str() << "}"
                 << " best={" << best_os.str() << "}"
                 << " meanBestIoU=" << (sample_n > 0
                        ? fmt4(static_cast<float>(sample_sum / static_cast<double>(sample_n)))
                        : std::string("-"));
            print(MES::_inf, "[VAL-VIS] {}", line.str());
        }
        // summary 落盘修复（用户点名）：_inf → _log（log_enable=false 也落盘；
        // 逐样本 L2489 行 _inf 不动，仅本 summary 行升级）
        print(MES::_log, "[VAL-VIS] summary samples={} gtBoxes={} meanBestIoU={}",
              all_inputs.size(), summary_n,
              summary_n > 0
                  ? fmt4(static_cast<float>(summary_sum / static_cast<double>(summary_n)))
                  : std::string("-"));
        // [VAL-STRATA] 分层 meanBestIoU / nPred 打印（_log 级恒落盘；空桶打 "-"）：
        // 分层=用户长跑验收口径（单框不回退/多框抬起），供三臂长跑逐桶对读。
        {
            auto s4 = [&](double s, size_t n) {
                if (n == 0) return std::string("-");
                return fmt4(static_cast<float>(s / static_cast<double>(n)));
            };
            auto s2 = [&](double s, size_t n) {
                if (n == 0) return std::string("-");
                std::ostringstream os;
                os << std::fixed << std::setprecision(2)
                   << (s / static_cast<double>(n));
                return os.str();
            };
            print(MES::_log,
                  "[VAL-STRATA] meanBestIoU nGT=1={} | nGT=2-4={} | nGT>=5={} || "
                  "nPred均 nGT=1={} | nGT=2-4={} | nGT>=5={}",
                  s4(str_iou_sum[0], str_iou_n[0]),
                  s4(str_iou_sum[1], str_iou_n[1]),
                  s4(str_iou_sum[2], str_iou_n[2]),
                  s2(str_np_sum[0], str_np_n[0]),
                  s2(str_np_sum[1], str_np_n[1]),
                  s2(str_np_sum[2], str_np_n[2]));
        }

        int flat_per_ch = static_cast<int>(all_inputs[0].size() / 3);
        int img_size = static_cast<int>(std::sqrt(static_cast<double>(flat_per_ch)));
        auto canvas = data::draw_inference_preview(all_inputs, all_targets, all_dets, img_size, 1024);
        if (!canvas.empty()) {
            std::string path = save_path_prefix;
            if (!split_name.empty()) path += "_" + split_name;
            path += ".png";
#ifdef USE_OPENCV
            cv::imwrite(path, canvas);
            print(MES::_inf, "DAGTrainer: 推理可视化已保存: {}", path);

            // ── 逐样本原尺寸落盘（与拼图并存；文件名含 dataset idx，天然无冲突）──
            // C11 探针图片禁令开关：per_sample_dump=false 时整段跳过（只留上面的
            // val_epoch_N.png 拼图）；缺省 true 保持现状，既有测试不破
            if (per_sample_dump) {
                auto cells = data::render_inference_cells(all_inputs, all_targets, all_dets, img_size);
                if (cells.size() == all_inputs.size()) {
                    std::string base = save_path_prefix;
                    if (!split_name.empty()) base += "_" + split_name;
                    for (size_t i = 0; i < cells.size(); ++i) {
                        // 同逐样本日志：越界即对齐破坏（i 递增后续必全越界），告警并终止落盘
                        if (i >= used_indices.size()) {
                            print(MES::_war,
                                  "[VAL-VIS] used_indices 长度({}) < 格子数({})，三向对齐破坏，终止逐样本落盘",
                                  used_indices.size(), cells.size());
                            break;
                        }
                        const size_t ds_idx = used_indices[i];
                        std::string p = base + "_s" + std::to_string(ds_idx) + ".png";
                        cv::imwrite(p, cells[i]);
                    }
                    print(MES::_inf, "[VAL-VIS] 逐样本原尺寸 PNG 已保存 {} 张: {}_s<idx>.png",
                          cells.size(), base);
                } else {
                    print(MES::_war, "[VAL-VIS] 渲染格子数({}) != 样本数({})，跳过逐样本落盘",
                          cells.size(), all_inputs.size());
                }
            }
#endif
        }
    }
}

} // namespace AI::neural_network::training
