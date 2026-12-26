// train_session.cpp - T1 训练执行体实现（driver 单形态前向 + plan 反向序）
//
// 语义基准：train::TrainRunner(ForwardMode::sequential) 的前向取入序、梯度槽口径与反向
// 累积顺序。逐条差异只剩梯度缓冲每步清零（见头注）：前向驱动只有单一 driver 形态
// （调用线程按前向序整节点执行），本类与 TrainRunner 之间不存在两种驱动形态的线程差异。
//
// 块内核禁用：本文件只调 plan.operators[i]->forward / forward_multi 整节点执行，不走
// 执行器的 conv2d 块拆分段；块内核不填 cached_input_ / cached_col_，而 conv2d 的 CPU
// backward 硬依赖这两个前向缓存，误用会读到旧缓存或失败。训练侧结构性关闭。
//
// T8 一期（计算设备）：set_device(RHI) 后按 compile::build_gpu_device_plan 的逐节点路由
// 把前向投到 forward_device / forward_multi_device。
// T8-3（GPU 常驻前向+反向，2026-12-16 用户裁定 B）：前向输出驻留 gpu_slots_，反向改走
// backward_gpu_tensor（单输入）/ backward_gpu_multi_tensor（多输入），输入梯度留在
// gpu_grads_ 由 ElementwiseAdd::add_gpu 在 GPU 侧累加，只在真 CPU 消费者（loss、
// optimizer、CPU 回退节点）边界上传/下载；参数梯度在本轮反向末尾统一
// flush_param_grads_to_parameters 读回。复合算子 c2f/sppf/detect_head 与多输入 concat
// 自 T8-3 起重新路由到 DX12（A2 的 composite_cpu_boundary 排除已移除）。
// 本文件的两条铁律：
// ① CPU 设备下与改动前逐位相同 —— 全部 GPU 分支的首要判断是 gpu_active_，CPU 时它恒 false，
//    连 compute_context 都不查；
// ② 任何 GPU→CPU 回退都落到 node_devices_ 的一行原因与 gpu_stats_ 的一个计数上，并由
//    write_gpu_diag_csv() 落到独立产物（v3_train_gpu.csv），不静默。
// T5（2026-12-19 逐样本 GPU 档提速）：节点级命令批（单个 GPU 前向节点内
// begin_batch/end_batch_submit，批尾合并读回该节点 BN 挂起统计）+ 反向末尾全网 pending
// 参数梯度一次 multi 下载（fence 3N→3）再统一 finish；两项各有 A/B 开关
// （MYLIB_V3_TRAIN_CMD_BATCH / MYLIB_V3_TRAIN_GRAD_EPILOGUE，=0 回到旧行为）。
// T13（fp16 路线 A）：本类不自行开精度 scope，精度由上层 Trainer 整 run 持有；
// upload_grad 的 GPU 梯度缓冲按 compute_context::active_dtype() 分配（OFF 轨 fp32
// 逐位不变，ON 轨 fp16 存储）。MYLIB_V3_TRAIN_GPU_BWD=0 保留 T8 一期
// 的算子级 GPU 反向 + CPU 边界对照档（只作 A/B 诊断）。

#include "AI/neural_network/v3/run/train_session.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "AI/neural_network/core/cpu_dispatch.h"
#include "AI/neural_network/core/gemm.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/gpu/compute_io.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/operators/elementwise_add_operator.h"
#include "AI/neural_network/v3/train/train_profile.h"
#include "rhi/device.h"
#include "rhi/force_register_all.h"

// T1 修复轮（质量轮窄例外）：批反向 GPU 成功路径的输入梯度保存在 gouts（GpuTensor）里，
// 不能复用按 CPU Tensor::values() 计字节的 V3TPROF_GRAD_BYTES_ADD，故补一个只计
// GpuTensor::size_bytes() 的调试层局部宏；MYLIB_V3_PROFILE=0 时与其余 V3TPROF 宏一样展开为空。
#if MYLIB_V3_PROFILE
#  define V3TPROF_GRAD_BYTES_ADD_GPU_TENSORS(var, grads)                        \
       for (const auto& v3tprof_g : (grads)) {                                  \
           var += static_cast<std::uint64_t>(v3tprof_g.size_bytes());           \
       }
#else
#  define V3TPROF_GRAD_BYTES_ADD_GPU_TENSORS(var, grads) ((void)0)
#endif

namespace AI::neural_network::v3::run {

namespace {

constexpr std::size_t kNoGradSlot = static_cast<std::size_t>(-1);

// 与 V1 InferenceEngine::predict 及执行器内联路径同口径：调用线程上的算子内并行提示
int intraop_hint_threads() noexcept {
    unsigned hw = std::thread::hardware_concurrency();
    if (hw == 0) hw = 1;
    return static_cast<int>(hw);
}

std::string err(const char* code, const std::string& detail) {
    return std::string(code) + " " + detail;
}

// A2 第 3 步：惰性 CPU 镜像白名单。与 gpu_executor::op_gpu_path_never_needs_cpu_input
// 同源（那些算子成功路径只读 GPU 缓冲，不读 ci.cpu）；白名单外的算子在调 GPU 前必须先
// 把输入槽的 CPU 镜像物化，保持改前 eager 语义。逐条依据见 gpu_executor.cpp:177 的审计。
bool op_gpu_path_never_needs_cpu_input(const std::string& op_key) {
    static const std::set<std::string> kAudited = {
        "conv2d", "batch_norm", "silu", "dense", "concat", "upsample", "max_pool2d",
        "c2f", "sppf", "detect_head", "pose_head", "_channel_slice", "_elementwise_add",
        "conv_bn_silu",
    };
    return kAudited.count(op_key) != 0;
}

// 反向是否走 GPU 反向（MYLIB_V3_TRAIN_GPU_BWD，缺省开；只认 "0"/"1"，
// 拼写错误不静默换档）。=1 走 T8-3 的 GPU 常驻反向（backward_gpu_tensor /
// backward_gpu_multi_tensor）；=0 回到 T8 一期的算子级 GPU 反向 + CPU 边界对照档。
bool gpu_bwd_enabled() noexcept {
    static const bool enabled = []() {
        const char* e = std::getenv("MYLIB_V3_TRAIN_GPU_BWD");
        if (e == nullptr) return true;
        const std::string v(e);
        if (v == "0") return false;
        return true;
    }();
    return enabled;
}

// T5 归因开关（同一二进制内 A/B；只认 "0"/"1"，缺省见下，拼写错误不静默换档）：
//   MYLIB_V3_TRAIN_CMD_BATCH   节点级命令批（缺省 1 = 开：同窗 A/B 实测逐样本档
//                              中位 ms/图 524→496、592→545，约 −6%；整段跨节点批已实测
//                              显著变慢，不采用）
//   MYLIB_V3_TRAIN_GRAD_EPILOGUE 批尾合并读回（缺省 1 = 开：同窗 A/B 实测 backward
//                              阶段约 −7%，语义为只改 fence 分组，数值逐位不变）
// 两开关同时为 0 = 改动前逐位行为。
bool env_switch_on(const char* name, bool default_on) noexcept {
    const char* e = std::getenv(name);
    if (e == nullptr) return default_on;
    return std::string(e) != "0";
}

bool gpu_cmd_batch_enabled() noexcept {
    return env_switch_on("MYLIB_V3_TRAIN_CMD_BATCH", true);
}

bool gpu_grad_epilogue_enabled() noexcept {
    return env_switch_on("MYLIB_V3_TRAIN_GRAD_EPILOGUE", true);
}

// ── T10（纯拷贝/定向清零）归因开关（同一二进制内 A/B；只认 "0"/"1"；每次调用读 env）──
//   MYLIB_V3_TRAIN_STACK_DIRECT   批输入栈化从 samples 一趟直拷（缺省 1；=0 回到
//                                 parts 中转的旧两拷路径，逐位同值）
//   MYLIB_V3_TRAIN_CLEAR_DIRTY    clear_grads 只清上一步 vgrad_size_>0 的脏槽（缺省 1；
//                                 =0 回到全 arena 清零；只省清零，不改任何读数）
//   MYLIB_V3_TRAIN_LAST_VALUE_GRADS  last_value_grads_ 值梯度快照（缺省 1 = 开，测试
//                                 依赖 value_grads()；=0 跳过快照拷贝，仅归因用）
//   MYLIB_V3_TRAIN_COPY_STATS     =1 时在 clear_grads 末尾打印拷贝/清零累计字节（只读诊断）
bool stack_direct_enabled() noexcept {
    return env_switch_on("MYLIB_V3_TRAIN_STACK_DIRECT", true);
}
bool clear_dirty_enabled() noexcept {
    return env_switch_on("MYLIB_V3_TRAIN_CLEAR_DIRTY", true);
}
bool last_value_grads_enabled() noexcept {
    return env_switch_on("MYLIB_V3_TRAIN_LAST_VALUE_GRADS", true);
}
bool copy_stats_enabled() noexcept {
    const char* e = std::getenv("MYLIB_V3_TRAIN_COPY_STATS");
    return e != nullptr && std::string(e) == "1";
}
// MYLIB_V3_TRAIN_MATERIALIZE_DIRECT  GPU 结果直写 CPU 镜像 Tensor（缺省 1 = 开：
//   download_from_gpu_into 直接写入 Tensor::data()，消除 host_data_ 中间镜像的二次拷贝；
//   仅精确 "0" 回退到 download_from_gpu + Tensor(shape, host) 的旧两拷路径，逐位同值）
bool materialize_direct_enabled() noexcept {
    return env_switch_on("MYLIB_V3_TRAIN_MATERIALIZE_DIRECT", true);
}

// T10 诊断计数（只在 copy_stats_enabled() 时打印；累加本身无锁、单线程执行体）。
struct T10CopyStats {
    std::uint64_t stack_direct_calls = 0;
    std::uint64_t stack_legacy_calls = 0;
    std::uint64_t stack_stack_bytes = 0;     // 栈化目标张量的那一次 memcpy
    std::uint64_t stack_parts_bytes = 0;     // 旧路径 parts 中转的 Tensor 拷贝（直拷档恒 0）
    std::uint64_t snapshot_bytes = 0;        // last_value_grads_ 快照拷贝字节
    std::uint64_t snapshot_skipped_bytes = 0; // 开关关时跳过的快照字节
    std::uint64_t clear_calls = 0;
    std::uint64_t clear_full_bytes = 0;      // 旧路径每次全量清零的 arena+动态槽字节
    std::uint64_t clear_dirty_bytes = 0;     // 定向清零实际写的字节
    std::uint64_t clear_skipped_bytes = 0;   // 定向清零跳过的未写槽字节
};
T10CopyStats& t10_copy_stats() noexcept {
    static T10CopyStats s;
    return s;
}

}  // namespace
const char* grad_policy_name(GradPolicy p) noexcept {
    switch (p) {
        case GradPolicy::clear: return "clear";
        case GradPolicy::accumulate: return "accumulate";
    }
    return "unknown";
}

// ── 批维栈化的 env 门（缺省 1 = 批化；只认 "0" 关，拼写错误不静默换档）──────────
// 用途：同一二进制、同一窗口内做前后 A/B 归因。置 0 时走逐样本路径，数值与改动前逐位相同。
// 为什么每次读 env 而不是 static 缓存一次：A/B 归因要求「同一个进程内」切档（用例与 bench
// 都靠 _putenv_s 在两次训练之间切换）。缓存一次会让第一次调用之后再也切不动，A/B 变成
// 假绿。调用点是每批一次（不是每样本），getenv 的开销相对一批前向可忽略。
bool TrainSession::batch_enabled() noexcept {
    const char* e = std::getenv("MYLIB_V3_TRAIN_BATCH");
    if (e == nullptr) return true;
    const std::string v(e);
    if (v == "0") return false;
    return true;
}

bool TrainSession::batch_gpu_enabled() noexcept {
    const char* e = std::getenv("MYLIB_V3_TRAIN_BATCH_GPU");
    if (e == nullptr) return true;
    return !(e[0] == '0' && e[1] == '\0');
}

// ── 支持集（A1）─────────────────────────────────────────────────────────────
// 纪律：只有被对拍证明「N=n 一次调用 ≡ N=1 连续 n 次调用（逐元素位级相同）」的算子键，
// 才允许把 n 放进它的支持集。证据见 tests/ai/neural_network/v3/test_v3_train_batch.cpp
// 的参数化矩阵（n ∈ {1,2,3,4,8}），检查点与手册 train.md 记录同一张表。
//
// 为什么这些键能原生批执行（每条都有结构性理由）：
//   conv2d   —— forward/backward 都显式按 dim0 逐样本循环（im2col+GEMM 逐 n），
//               权重梯度是跨样本累加 total_dw，N=n 与 n 次 N=1 的累加链同序 ⇒ 位级同。
//   silu     —— 逐元素映射，无归约、无跨样本耦合。
//   upsample —— nearest 逐元素复制，无归约。
//   max_pool2d —— argmax 逐 (n,c) 独立，无跨样本耦合。
//   concat   —— 沿 dim!=0 拼接，dim0 是样本维，逐样本独立。
// 为什么不进支持集的键：
//   batch_norm —— 训练态统计是「每通道跨 N×spatial 归约」，N=n 会把 n 个样本混在一起，
//                 与逐样本统计数值不同（A1 的核心语义要求：BN 必须逐样本统计）。
//                 故它一律走通用切片回退（n 次 N=1 调用），统计天然逐样本、EMA 次数
//                 与逐样本前向完全一致。不给共享算子加「按样本统计」模式分支：
//                 对数值零收益，却给 v1 冻结面增加风险（用户 2026-12-13 裁决）。
//   c2f / sppf / detect_head —— 内部含 BN 子算子（c2f 有 cv1/cv2/bottleneck 的 BN，
//                 sppf 有 cv1/cv2 的 BN，detect_head 的 branch_depth=3 分支含 BN），
//                 整链缓存只保最近一次前向 ⇒ 一律回退，直到对拍逐个证明整链可批。
//   其它未登记的键（dropout 等）—— 未取证即回退，默认安全侧。
TrainBatchSupport::TrainBatchSupport() {
    // 本轮取证范围 = {1,2,3,4,8}（n=3 抓非 2 的幂、n=8 抓 > 生产 batch）。
    // n > 8 未取证，登记为未覆盖项，不写成「任意 n 都成立」。
    const std::vector<std::size_t> kN = {1, 2, 3, 4, 8};
    table_["conv2d"] = kN;
    table_["silu"] = kN;
    table_["upsample"] = kN;
    table_["max_pool2d"] = kN;
    table_["concat"] = kN;
    // batch_norm / c2f / sppf / detect_head 故意不入表（空集 ⇒ 恒回退）
}

bool TrainBatchSupport::supports(const std::string& op_key, std::size_t n) const {
    auto it = table_.find(op_key);
    if (it == table_.end()) return false;   // 未登记 = 空集 = 一律回退
    return std::find(it->second.begin(), it->second.end(), n) != it->second.end();
}

const std::vector<std::size_t>& TrainBatchSupport::supported_n(const std::string& op_key) const {
    static const std::vector<std::size_t> kEmpty;
    auto it = table_.find(op_key);
    return (it == table_.end()) ? kEmpty : it->second;
}

std::string TrainBatchSupport::summary() const {
    std::ostringstream oss;
    oss << "batch-support:";
    for (const auto& kv : table_) {
        oss << " " << kv.first << "={";
        for (std::size_t i = 0; i < kv.second.size(); ++i) {
            if (i) oss << ",";
            oss << kv.second[i];
        }
        oss << "}";
    }
    oss << " fallback-always={batch_norm,c2f,sppf,detect_head,<unregistered>}"
        << " covered_n={1,2,3,4,8} uncovered_n=>8";
    return oss.str();
}

std::string TrainBatchStats::summary() const {
    std::ostringstream oss;
    oss << "batched=" << (batched ? 1 : 0) << " n=" << batch_size
        << " batch_calls=" << batch_calls
        << " batch_native_nodes=" << batch_native_nodes
        << " batch_fallback_nodes=" << batch_fallback_nodes;
    return oss.str();
}

std::string TrainSession::batch_support_summary() const { return batch_support_.summary(); }

TrainSession::TrainSession(const train::TrainPlan& plan) : plan_(plan) {
    init();
}

TrainSession::~TrainSession() {
    if (!node_timing_) {
        if (!gpu_diag_csv_.empty() && !node_devices_.empty()) {
            (void)write_gpu_diag_csv();
        }
        return;
    }
    // T5 逐节点诊断：按节点打印前向/反向累计均值（ms/次），供算子/内核层归因
    print(MES::_inf, "<TrainSession> 节点计时(ms/次, 次数): ");
    for (std::size_t i = 0; i < node_fwd_ms_.size(); ++i) {
        const char* name = (i < plan_.plan.nodes.size()) ? plan_.plan.nodes[i].name.c_str() : "?";
        const std::string key = (i < plan_.plan.nodes.size()) ? plan_.plan.nodes[i].op_key : "?";
        const double fwd = node_fwd_count_[i] > 0 ? node_fwd_ms_[i] / node_fwd_count_[i] : 0.0;
        const double bwd = node_bwd_count_[i] > 0 ? node_bwd_ms_[i] / node_bwd_count_[i] : 0.0;
        print(MES::_inf, "<TrainSession> node={} op={} fwd={:.3f}x{} bwd={:.3f}x{}", name, key,
              fwd, node_fwd_count_[i], bwd, node_bwd_count_[i]);
    }
    if (!gpu_diag_csv_.empty() && !node_devices_.empty()) {
        (void)write_gpu_diag_csv();
    }
}

void TrainSession::note_node_timing(std::size_t ni, double ms, bool forward) {
    if (!node_timing_) return;
    if (forward) {
        if (ni < node_fwd_ms_.size()) {
            node_fwd_ms_[ni] += ms;
            ++node_fwd_count_[ni];
        }
    } else if (ni < node_bwd_ms_.size()) {
        node_bwd_ms_[ni] += ms;
        ++node_bwd_count_[ni];
    }
}

std::string TrainGpuStats::summary() const {
    std::ostringstream oss;
    oss << "device=" << (device_ready ? backend : std::string("none"))
        << " requested=" << (device_requested ? "RHI" : "CPU")
        << " plan_gpu=" << plan_gpu_nodes << " plan_cpu=" << plan_cpu_nodes
        << " fwd_gpu=" << fwd_gpu_nodes << " fwd_plan_cpu=" << fwd_cpu_plan_nodes
        << " fwd_operator_cpu=" << fwd_operator_cpu_nodes
        << " fwd_gpu_failed=" << fwd_gpu_failed_nodes
        << " fwd_batch_cpu=" << fwd_batch_cpu_nodes
        << " bwd_gpu=" << bwd_gpu_nodes << " bwd_gpu_multi=" << bwd_gpu_multi_nodes
        << " bwd_cpu=" << bwd_cpu_nodes
        << " bwd_no_gpu_impl=" << bwd_no_gpu_impl_nodes
        << " bwd_plan_cpu=" << bwd_plan_cpu_nodes
        << " bwd_fwd_cpu=" << bwd_fwd_cpu_nodes
        << " bwd_gpu_failed=" << bwd_gpu_failed_nodes
        << " bwd_sync_failed=" << bwd_sync_failed_nodes
        << " bwd_batch_cpu=" << bwd_batch_cpu_nodes
        << " up_bytes=" << upload_bytes << " down_bytes=" << download_bytes
        << " param_resync=" << param_resync_calls << "/" << param_resync_bytes << "B"
        << " batch_rejected=" << batch_rejected_calls
        << " lazy_mirror_downloads=" << lazy_mirror_downloads
        << " gpu_grad_add=" << gpu_grad_add_gpu_calls
        << " gpu_grad_dl=" << gpu_grad_downloads
        << " gpu_grad_ul=" << gpu_grad_uploads
        << " param_flush=" << param_flush_calls
        << " cmd_batches=" << command_batch_submits
        << " param_readbacks=" << param_readback_batches;
    return oss.str();
}

// ── 设备建立与逐节点路由（device=RHI 的唯一入口）────────────────────────────
// 口径照 v1 训练体（examples/model/train/start_training.cpp:59-81 与
// tests/.../bench_train_baseline.cpp:302-319）：force_register_all → 已初始化则复用 →
// 否则 initialize(directx12) → 硬校验后端真是 directx12。回退到 GL 时设备虽在，但不是
// DX12，不得登记为 GPU 训练（一次性确定性错误码，不回退当 GPU 报数）。
mylib::result<void> TrainSession::set_device(compute::compute_device device) {
    if (!valid()) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument, error_);
    }
    if (forward_calls_ != 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            err(kErrDeviceUnavailable, "已跑过前向，不允许再切计算设备"));
    }
    if (device == device_ && (device == compute::compute_device::CPU || gpu_active_)) {
        return mylib::result<void>::success();
    }
    device_ = device;
    gpu_stats_ = TrainGpuStats{};
    if (device == compute::compute_device::CPU) {
        gpu_active_ = false;
        return mylib::result<void>::success();
    }
    gpu_stats_.device_requested = true;
    auto r = route_device();
    if (!r.ok()) {
        gpu_active_ = false;
        return r;
    }
    return mylib::result<void>::success();
}

mylib::result<void> TrainSession::route_device() {
    auto& ctx = compute::compute_context::instance();
    rhi::force_register_all();
    if (!ctx.available()) {
        if (!ctx.initialize(rhi::backend_type::directx12)) {
            return mylib::result<void>::failure(
                mylib::error_code::unavailable,
                err(kErrDeviceUnavailable,
                    "compute_context.initialize(directx12) 失败: " + ctx.last_error()));
        }
    }
    if (!ctx.available()) {
        return mylib::result<void>::failure(
            mylib::error_code::unavailable,
            err(kErrDeviceUnavailable,
                "compute_context 不可用（初始化后仍无设备）: " + ctx.last_error()));
    }
    if (ctx.backend() != rhi::backend_type::directx12) {
        return mylib::result<void>::failure(
            mylib::error_code::unavailable,
            err(kErrDeviceUnavailable,
                std::string("后端不是 directx12（实际 ") + compute::backend_label(ctx.backend()) +
                    "）⇒ 本会话不得当 GPU 训练登记"));
    }

    // T2：训练会话提高 DX12 缓冲池每桶驻留预算（只改显存驻留，不改数值/控制流）。
    // 背景：复合算子（c2f/detect_head）一个节点内同时活跃多个中间缓冲，节点批尾退役时
    // 按 64MB/桶上限被驱逐，下一节点/下一轮又重新创建资源，形成池抖动。同窗 A/B
    // （后端缺省 64MB -> 512MB）median_ms_per_img 约降 20%。回退：环境变量
    // MYLIB_V3_TRAIN_POOL_BUDGET_MB=0 或很小值（保持后端缺省）。
    {
        const char* e = std::getenv("MYLIB_V3_TRAIN_POOL_BUDGET_MB");
        long mb = 512;
        if (e != nullptr) mb = std::atol(e);
        if (mb > 0) {
            (void)ctx.set_buffer_pool_bucket_budget(static_cast<size_t>(mb) * 1024u * 1024u);
        }
    }

    // 逐节点路由（本类自建，形制与 compile::build_gpu_device_plan / gpu_executor 一致）。
    // 为什么不自接那个函数：它住在 v3 执行器库里，训练库不依赖执行器库（T1 起就不给
    // 既有 target 追加 DEPENDS）；路由判据只有三条，复制判据比新增跨库依赖更可控。
    //   ① 设备不是 DX12          ⇒ 整段 CPU（上面已硬失败，走不到这里）
    //   ② 编译期后端未声明 dx12  ⇒ CPU（plan_backend=…）
    //   ③ 算子无 GPU 入口        ⇒ CPU（no_gpu_entry）
    //   ④ 否则                   ⇒ dx12
    const ExecPlan& p = plan_.plan;
    rhi::device_info info{};
    if (ctx.device()) {
        try {
            info = ctx.device()->get_device_info();
        } catch (...) {
        }
    }
    {
        std::ostringstream oss;
        oss << "backend=" << compute::backend_label(ctx.backend()) << " adapter=\""
            << info.device_name << "\""
            << " cached_adapter=\"" << ctx.device_limits().device_name << "\""
            << " feature_level=" << info.feature_level
            << " compute_queue=" << info.compute_queue_count
            << " ssbo=" << info.max_storage_buffer_size;
        gpu_stats_.device_summary = oss.str();
    }
    gpu_stats_.device_ready = true;
    gpu_stats_.backend = compute::backend_label(ctx.backend());

    node_devices_.clear();
    node_devices_.resize(plan_.plan.nodes.size());
    for (std::size_t i = 0; i < node_devices_.size(); ++i) {
        node_devices_[i].node = static_cast<int>(i);
        node_devices_[i].name = plan_.plan.nodes[i].name;
        node_devices_[i].op_key = plan_.plan.nodes[i].op_key;
        node_devices_[i].fwd_backend = "-";
        node_devices_[i].bwd_backend = "-";
    }
    route_dx12_.assign(plan_.plan.nodes.size(), 0);
    route_reason_.assign(plan_.plan.nodes.size(), std::string());

    // 前向区间：路由 + 计数；计划 CPU 的节点把路由原因记进 route_reason_（逐样本落到
    // node_devices_ 的 fwd_reason 上，见 run_forward_node 尾部）
    for (std::size_t i = 0; i < forward_nodes_ && i < p.nodes.size(); ++i) {
        const PlanNode& pn = p.nodes[i];
        const std::string plan_backend = pn.backend.empty() ? std::string("cpu") : pn.backend;
        const OperatorBase* op =
            (i < p.operators.size() && p.operators[i]) ? p.operators[i].get() : nullptr;
        const bool gpu_entry =
            op != nullptr && op->supports_gpu() &&
            dynamic_cast<const gpu::GpuOperator*>(op) != nullptr;
        if (plan_backend != "dx12") {
            route_reason_[i] = "plan_backend=" + plan_backend;
            ++gpu_stats_.plan_cpu_nodes;
        } else if (!gpu_entry) {
            route_reason_[i] = "no_gpu_entry";
            ++gpu_stats_.plan_cpu_nodes;
        } else {
            // T8-3：A2 的 composite_cpu_boundary 排除已移除。c2f/sppf/detect_head 的
            // GPU 常驻反向可用，复合算子重新路由到 dx12（反向失败再按确定性原因回退）。
            route_dx12_[i] = 1;
            ++gpu_stats_.plan_gpu_nodes;
        }
    }

    // 逐算子下发设备（路由 dx12 ⇒ RHI；其余显式 CPU，防上一会话遗留的 RHI 标记让
    // 非计划的 run_gpu_backward 门通过 —— 该入口只看 device_ 与 kernel 支持）。
    // T3.5 修复：训练计划的 nodes 在 train_plan 段 3 追加了损失节点（op_key=loss_det，
    // 由 LossBridge 执行、没有算子实例），因此 nodes 恒比 operators 多出损失节点数，
    // 不能按 nodes.size() 索引 operators——越界读到的堆垃圾会被 dynamic_cast 打成
    // 访问违例并以 std::__non_rtti_object 冒出（历史上表现为启动期 0xC0000409）。
    // 按 operators 边界截断，与同函数上一循环及 gpu_device_plan 的参照实现同口径。
    for (std::size_t i = 0; i < plan_.plan.nodes.size() &&
                            i < plan_.plan.operators.size(); ++i) {
        auto& op = plan_.plan.operators[i];
        if (!op) continue;
        auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get());
        if (!gop) continue;
        gop->set_compute_device((i < route_dx12_.size() && route_dx12_[i])
                                    ? compute::compute_device::RHI
                                    : compute::compute_device::CPU);
    }

    gpu_slots_.clear();
    gpu_slots_.resize(plan_.plan.values.size());
    gpu_grads_.clear();
    gpu_grads_.resize(plan_.plan.values.size());
    gpu_grad_size_.assign(plan_.plan.values.size(), 0);
    value_shape_.assign(plan_.plan.values.size(), {});
    cpu_ready_.assign(plan_.plan.values.size(), 0);
    gpu_mirror_downloads_ = 0;
    gpu_active_ = true;
    weights_uploaded_ = false;
    note_gpu_transfers();  // 起点快照：本会话的传输字节从这里起算
    return upload_weights_once();
}

// 权重编译期一次驻留（等价 v1 warm_prologue_params：version 未变则 0 字节）
mylib::result<void> TrainSession::upload_weights_once() {
    if (!gpu_active_ || weights_uploaded_) return mylib::result<void>::success();
    for (std::size_t i = 0; i < forward_nodes_; ++i) {
        if (i >= route_dx12_.size() || !route_dx12_[i]) continue;
        auto& op = plan_.plan.operators[i];
        if (!op) continue;
        auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get());
        if (!gop) continue;
        // 失败不在这里判死：算子 forward 内的 ensure 会再试，仍失败则由节点级回退计数
        gop->warm_prologue_params(LayoutKind::image);
    }
    weights_uploaded_ = true;
    note_gpu_transfers();
    return mylib::result<void>::success();
}

// 优化器 step 后的参数重传（v1 机制：按 Parameter::version 判失效，未变则 0 字节）
mylib::result<void> TrainSession::sync_params_to_gpu() {
    if (!gpu_active_) return mylib::result<void>::success();
    ++gpu_stats_.param_resync_calls;
    const std::uint64_t up0 = AI::neural_network::diagnostics::gpu_bytes_up();
    for (std::size_t i = 0; i < forward_nodes_; ++i) {
        if (i >= route_dx12_.size() || !route_dx12_[i]) continue;
        auto& op = plan_.plan.operators[i];
        if (!op) continue;
        auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get());
        if (!gop) continue;
        gop->warm_prologue_params(LayoutKind::image);
    }
    const std::uint64_t up1 = AI::neural_network::diagnostics::gpu_bytes_up();
    gpu_stats_.param_resync_bytes += (up1 - up0);
    note_gpu_transfers();
    return mylib::result<void>::success();
}

// 传输字节只取 compute 侧计数增量（含算子内部自传/自下载，不估算、不重复记账）
void TrainSession::note_gpu_transfers() {
    if (!gpu_active_) return;
    const std::uint64_t up = AI::neural_network::diagnostics::gpu_bytes_up();
    const std::uint64_t down = AI::neural_network::diagnostics::gpu_bytes_down();
    if (up >= last_bytes_up_) gpu_stats_.upload_bytes += (up - last_bytes_up_);
    if (down >= last_bytes_down_) gpu_stats_.download_bytes += (down - last_bytes_down_);
    last_bytes_up_ = up;
    last_bytes_down_ = down;
}

// GPU 结果的 CPU 镜像物化（训练侧的 CPU 边界：值槽恒持一份新鲜 CPU 张量，
// 反向、损失与 CPU 消费者都读它）。下载失败是硬失败（没有下一档，不静默错值）。
// T10：缺省走 compute_context::download_from_gpu_into 直接写入按 shape 构造的 Tensor，
// 不再经 GpuTensor::host_data_ 中间镜像二次拷贝；MYLIB_V3_TRAIN_MATERIALIZE_DIRECT=0
// 回退旧两拷路径（逐位同值，计数面见 gpu_stats().materialize_*）。
mylib::result<void> TrainSession::materialize_cpu_mirror(std::size_t value_index,
                                                         gpu::GpuTensor& g) {
    auto& ctx = compute::compute_context::instance();
    if (materialize_direct_enabled()) {
        const std::size_t n = g.element_count();
        std::vector<std::size_t> shape;
        if (g.has_shape()) shape = g.shape();
        std::size_t expected = 1;
        for (std::size_t d : shape) expected *= d;
        if (shape.empty() || expected != n) shape = {n};
        Tensor t(shape);
        if (!ctx.download_from_gpu_into(g, t.data(), t.size())) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                err(kErrGpuOutput, "值 " + plan_.plan.values[value_index].name +
                                      " 的 GPU 结果下载失败: " + ctx.last_error()));
        }
        ++gpu_stats_.materialize_direct_calls;
        gpu_stats_.materialize_direct_bytes +=
            static_cast<std::uint64_t>(n) * sizeof(float);
        slots_[value_index] = std::move(t);
    } else {
        if (!ctx.download_from_gpu(g)) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                err(kErrGpuOutput, "值 " + plan_.plan.values[value_index].name +
                                      " 的 GPU 结果下载失败: " + ctx.last_error()));
        }
        const std::vector<float>& host = g.host_data();
        std::vector<std::size_t> shape;
        if (g.has_shape()) shape = g.shape();
        std::size_t expected = 1;
        for (std::size_t d : shape) expected *= d;
        if (shape.empty() || expected != host.size()) shape = {host.size()};
        ++gpu_stats_.materialize_legacy_calls;
        gpu_stats_.materialize_copy_bytes +=
            static_cast<std::uint64_t>(host.size()) * sizeof(float);
        slots_[value_index] = Tensor(shape, host);
    }
    cpu_ready_[value_index] = 1;
    ++gpu_mirror_downloads_;
    gpu_stats_.lazy_mirror_downloads = gpu_mirror_downloads_;
    note_gpu_transfers();
    return mylib::result<void>::success();
}

// A2 惰性物化入口：仅当该槽尚无新鲜 CPU 镜像且有 GPU 缓冲时才下载一次。
// 成功下载后 cpu_ready_[vi]=1；后续 CPU 消费者直接读 slots_[vi]，零重复 D2H。
mylib::result<void> TrainSession::ensure_cpu_mirror(std::size_t value_index) {
    if (!gpu_active_ || value_index >= cpu_ready_.size()) {
        return mylib::result<void>::success();
    }
    if (cpu_ready_[value_index]) return mylib::result<void>::success();
    if (value_index >= gpu_slots_.size() || !gpu_slots_[value_index].has_gpu_buffer()) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            err(kErrGpuOutput, "值 " + plan_.plan.values[value_index].name +
                                   " 需 CPU 镜像但 GPU 缓冲为空"));
    }
    return materialize_cpu_mirror(value_index, gpu_slots_[value_index]);
}

// 写独立 GPU 诊断产物（v3_train_gpu.csv）。与训练 profile 的 schema 不共用文件名、
// 不共用表头；只在调用方显式给了路径时写。
mylib::result<void> TrainSession::write_gpu_diag_csv() {
    if (gpu_diag_csv_.empty()) return mylib::result<void>::success();
    std::FILE* f = std::fopen(gpu_diag_csv_.c_str(), "w");
    if (f == nullptr) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            err(kErrGpuOutput, "GPU 诊断 CSV 打开失败: " + gpu_diag_csv_));
    }
    std::fprintf(f, "kind,node,name,op_key,exec_backend,reason\n");
    for (const auto& nd : node_devices_) {
        std::fprintf(f, "fwd,%d,%s,%s,%s,%s\n", nd.node, nd.name.c_str(), nd.op_key.c_str(),
                     nd.fwd_backend.c_str(), nd.fwd_reason.c_str());
        std::fprintf(f, "bwd,%d,%s,%s,%s,%s\n", nd.node, nd.name.c_str(), nd.op_key.c_str(),
                     nd.bwd_backend.c_str(), nd.bwd_reason.c_str());
    }
    const TrainGpuStats& s = gpu_stats_;
    auto row = [&](const char* key, const std::string& value) {
        std::fprintf(f, "stat,%s,%s\n", key, value.c_str());
    };
    row("device_requested", s.device_requested ? "RHI" : "CPU");
    row("device_ready", s.device_ready ? "true" : "false");
    row("backend", s.backend);
    row("device_summary", s.device_summary);
    row("plan_gpu_nodes", std::to_string(s.plan_gpu_nodes));
    row("plan_cpu_nodes", std::to_string(s.plan_cpu_nodes));
    row("fwd_gpu_nodes", std::to_string(s.fwd_gpu_nodes));
    row("fwd_cpu_plan_nodes", std::to_string(s.fwd_cpu_plan_nodes));
    row("fwd_operator_cpu_nodes", std::to_string(s.fwd_operator_cpu_nodes));
    row("fwd_gpu_failed_nodes", std::to_string(s.fwd_gpu_failed_nodes));
    row("fwd_batch_cpu_nodes", std::to_string(s.fwd_batch_cpu_nodes));
    row("bwd_gpu_nodes", std::to_string(s.bwd_gpu_nodes));
    row("bwd_gpu_multi_nodes", std::to_string(s.bwd_gpu_multi_nodes));
    row("bwd_cpu_nodes", std::to_string(s.bwd_cpu_nodes));
    row("bwd_no_gpu_impl_nodes", std::to_string(s.bwd_no_gpu_impl_nodes));
    row("bwd_plan_cpu_nodes", std::to_string(s.bwd_plan_cpu_nodes));
    row("bwd_fwd_cpu_nodes", std::to_string(s.bwd_fwd_cpu_nodes));
    row("bwd_gpu_failed_nodes", std::to_string(s.bwd_gpu_failed_nodes));
    row("bwd_sync_failed_nodes", std::to_string(s.bwd_sync_failed_nodes));
    row("bwd_batch_cpu_nodes", std::to_string(s.bwd_batch_cpu_nodes));
    row("upload_bytes", std::to_string(s.upload_bytes));
    row("download_bytes", std::to_string(s.download_bytes));
    row("param_resync_calls", std::to_string(s.param_resync_calls));
    row("param_resync_bytes", std::to_string(s.param_resync_bytes));
    row("lazy_mirror_downloads", std::to_string(s.lazy_mirror_downloads));
    row("batch_rejected_calls", std::to_string(s.batch_rejected_calls));
    row("gpu_grad_add", std::to_string(s.gpu_grad_add_gpu_calls));
    row("gpu_grad_dl", std::to_string(s.gpu_grad_downloads));
    row("gpu_grad_ul", std::to_string(s.gpu_grad_uploads));
    row("param_flush_calls", std::to_string(s.param_flush_calls));
    row("command_batch_submits", std::to_string(s.command_batch_submits));
    row("param_readback_batches", std::to_string(s.param_readback_batches));
    row("forward_calls", std::to_string(forward_calls_));
    row("steps", std::to_string(steps_));
    std::fclose(f);
    gpu_diag_written_ = true;
    return mylib::result<void>::success();
}

// ── 构造期校验（确定性错误码；不抛异常）──────────────────────────────────
void TrainSession::init() {
    // T8-7：直连 TrainSession 的调用方（训练测试、探针）也要使能运行时 CPU 能力
    // 自动分派；init 幂等，且须在下面的张量槽分配之前完成（同时设置全局对齐值）。
    core::CPUDispatch::instance().init();
    const ExecPlan& p = plan_.plan;
    if (p.variant != PlanVariant::train) {
        error_ = err(kErrNotTrainPlan, "计划不是 train 变体");
        return;
    }
    if (p.nodes.empty() || plan_.forward_node_count == 0 ||
        plan_.forward_node_count > p.nodes.size()) {
        error_ = err(kErrNotTrainPlan,
                     "前向节点数非法（节点数 " + std::to_string(p.nodes.size()) +
                         "，前向节点数 " + std::to_string(plan_.forward_node_count) + "）");
        return;
    }
    if (p.operators.size() < plan_.forward_node_count) {
        // train 计划的算子实例只覆盖前向节点（损失节点由损失模块计算，无算子实例）
        error_ = err(kErrNotTrainPlan,
                     "计划算子数与前向节点数不符（算子 " + std::to_string(p.operators.size()) +
                         "，前向节点 " + std::to_string(plan_.forward_node_count) + "）");
        return;
    }
    if (plan_.losses.empty()) {
        error_ = err(kErrNotTrainPlan, "train 计划没有损失节点");
        return;
    }
    if (p.backward_order.empty()) {
        error_ = err(kErrNotTrainPlan, "train 计划没有反向序（plan.backward_order 为空）");
        return;
    }
    for (std::size_t i = 0; i < p.values.size(); ++i) value_idx_[p.values[i].name] = i;
    for (std::size_t i = 0; i < p.nodes.size(); ++i) node_idx_[p.nodes[i].name] = i;
    slots_.resize(p.values.size());
    forward_nodes_ = plan_.forward_node_count;
    {
        // T5 节点计时诊断（MYLIB_V3_TRAIN_NODE_TIMING=1 开；缺省关，计时分支不执行）
        const char* e = std::getenv("MYLIB_V3_TRAIN_NODE_TIMING");
        node_timing_ = (e != nullptr && std::string(e) == "1");
        if (node_timing_) {
            node_fwd_ms_.assign(forward_nodes_, 0.0);
            node_bwd_ms_.assign(forward_nodes_, 0.0);
            node_fwd_count_.assign(forward_nodes_, 0);
            node_bwd_count_.assign(forward_nodes_, 0);
        }
    }

    // ── 梯度槽：唯一来源 = plan.grad_buffers + plan.memory 的 grad/<value> 槽 ──
    grad_slot_of_value_.assign(p.values.size(), kNoGradSlot);
    std::map<std::string, const MemorySlot*> mem_slot_of;
    for (const auto& s : p.memory.slots) mem_slot_of[s.value] = &s;
    if (plan_.grad_buffers.empty()) {
        error_ = err(kErrNotTrainPlan, "train 计划没有梯度缓冲（plan.memory 无 grad 槽）");
        return;
    }
    std::size_t arena_floats = 0;
    for (const auto& gb : plan_.grad_buffers) {
        auto mit = mem_slot_of.find(gb.value);
        if (mit == mem_slot_of.end() || mit->second->slot != gb.slot ||
            mit->second->size_bytes != gb.bytes) {
            error_ = err(kErrNotTrainPlan,
                         "梯度缓冲 " + gb.value + " 不在内存计划槽中（槽号/字节不符）");
            return;
        }
        TrainGradSlot v;
        v.value = gb.value;
        v.slot = gb.slot;
        v.bytes = gb.bytes;
        if (gb.bytes > 0) {
            v.offset = arena_floats;
            v.count = static_cast<std::size_t>(gb.bytes) / sizeof(float);
            arena_floats += v.count;
        } else {
            v.dynamic = true;
        }
        grad_slots_.push_back(std::move(v));
    }
    grad_arena_.assign(arena_floats, 0.0f);
    dyn_grads_.resize(grad_slots_.size());
    for (std::size_t i = 0; i < grad_slots_.size(); ++i) {
        grad_slot_of_name_[grad_slots_[i].value] = i;
        const std::string& gname = grad_slots_[i].value;
        if (gname.rfind("grad/", 0) == 0) {
            auto vit = value_idx_.find(gname.substr(5));
            if (vit != value_idx_.end()) grad_slot_of_value_[vit->second] = i;
        }
    }
    gpu_grad_ready_.assign(p.values.size(), 0);
    cpu_grad_ready_.assign(p.values.size(), 0);
    gpu_grad_size_.assign(p.values.size(), 0);
    value_grad_shape_.assign(p.values.size(), {});
    grad_capacity_n_ = std::max<std::size_t>(grad_capacity_n_, 1);
    vgrad_size_.assign(slots_.size(), 0);

    // ── 参数登记（去重：同一 Parameter* 只登一次；名字口径与 TrainRunner 一致）──
    std::vector<Parameter*> uniq;
    for (std::size_t i = 0; i < forward_nodes_; ++i) {
        auto& op = p.operators[i];
        if (!op) continue;
        for (auto* prm : op->parameters()) {
            if (std::find(uniq.begin(), uniq.end(), prm) != uniq.end()) continue;
            uniq.push_back(prm);
            params_.push_back(prm);
            param_names_.push_back(p.nodes[i].name + "/param" + std::to_string(params_.size()));
        }
    }
    if (params_.empty()) {
        error_ = err(kErrNotTrainPlan, "train 计划没有可训练参数");
        return;
    }

    build_dependency();
}

// ── 前向依赖图：入度种子 + 后继表；缺失生产者/成环在构造期定型 ──────────────
void TrainSession::build_dependency() {
    const ExecPlan& p = plan_.plan;
    indeg_seed_.assign(forward_nodes_, 0);
    succ_.assign(forward_nodes_, {});
    std::map<std::string, std::size_t> producer_of;
    for (std::size_t i = 0; i < forward_nodes_; ++i) {
        for (const auto& entry : p.nodes[i].outputs) producer_of[entry.second] = i;
    }
    for (std::size_t i = 0; i < forward_nodes_; ++i) {
        for (const auto& entry : p.nodes[i].inputs) {
            const std::string& vname = entry.second;
            auto pit = producer_of.find(vname);
            if (pit != producer_of.end()) {
                if (pit->second == i) {
                    error_ = err(kErrDependencyCycle,
                                 "节点 " + p.nodes[i].name + " 的输入值由自身生产（依赖成环）: " +
                                     vname);
                    return;
                }
                ++indeg_seed_[i];
                succ_[pit->second].push_back(i);
                continue;
            }
            if (std::find(p.input_values.begin(), p.input_values.end(), vname) !=
                p.input_values.end()) {
                continue;
            }
            error_ = err(kErrNoReadyNode, "节点 " + p.nodes[i].name +
                                              " 的输入值既非图输入也无前向生产者: " + vname);
            return;
        }
    }
    // Kahn 预检：成环 ⇒ 就绪集提前为空，前向节点跑不完
    std::vector<int> indeg = indeg_seed_;
    std::vector<std::size_t> ready;
    for (std::size_t i = 0; i < forward_nodes_; ++i) {
        if (indeg[i] == 0) ready.push_back(i);
    }
    std::size_t done = 0;
    while (!ready.empty()) {
        const std::size_t n = ready.back();
        ready.pop_back();
        ++done;
        for (std::size_t s : succ_[n]) {
            if (--indeg[s] == 0) ready.push_back(s);
        }
    }
    if (done != forward_nodes_) {
        error_ = err(kErrDependencyCycle,
                     "前向依赖成环（就绪集提前为空）：前向节点数 " +
                         std::to_string(forward_nodes_) + "，可执行 " + std::to_string(done));
    }
}

// ── 前向入口：校验 → 清梯度 → 装填图输入 → 顺序驱动 → 标记可反向 ──────────
mylib::result<void> TrainSession::forward_slots(const std::vector<Tensor>& inputs) {
    if (!valid()) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument, error_);
    }
    const ExecPlan& p = plan_.plan;
    if (inputs.size() != p.input_values.size()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            err(kErrInputMismatch, "输入张量数 " + std::to_string(inputs.size()) +
                                       " 与计划输入数 " + std::to_string(p.input_values.size()) +
                                       " 不匹配"));
    }
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        auto vit = value_idx_.find(p.input_values[i]);
        if (vit == value_idx_.end()) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                err(kErrInputMismatch, "计划输入值不在 plan.values 中: " + p.input_values[i]));
        }
        // 声明形状 -1 表示符号维（动态轴），不作校验；其余维度必须逐维相等
        const auto& decl = p.values[vit->second].shape;
        const auto actual = inputs[i].shape();
        bool bad = decl.size() != actual.size();
        for (std::size_t d = 0; !bad && d < decl.size(); ++d) {
            if (decl[d] < 0) continue;
            if (static_cast<std::size_t>(decl[d]) != actual[d]) bad = true;
        }
        if (bad) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                err(kErrInputMismatch,
                    "输入 " + std::to_string(i) + "（" + p.input_values[i] + "）形状与计划不符"));
        }
    }

    // 逐样本路由计数：每次前向重置（与 gpu_executor 的逐帧统计同口径）。
    // 传输字节与参数重传计数是会话累计，不在此清零。
    if (gpu_active_) {
        gpu_stats_.fwd_gpu_nodes = 0;
        gpu_stats_.fwd_cpu_plan_nodes = 0;
        gpu_stats_.fwd_operator_cpu_nodes = 0;
        gpu_stats_.fwd_gpu_failed_nodes = 0;
        gpu_stats_.fwd_batch_cpu_nodes = 0;   // T3：批化落 CPU 计数同为逐前向口径
        for (std::size_t i = 0; i < forward_nodes_ && i < node_devices_.size(); ++i) {
            node_devices_[i].fwd_backend = "-";
            node_devices_[i].fwd_reason.clear();
        }
    }

    // 逐样本路径：把梯度槽容量复位到计划原样（批化跑过之后不能让 n 倍容量泄漏到逐样本
    // 语义里——那会让 inject_dpred 的尺寸门与逐样本基线不一致），并清掉批化状态。
    if (grad_capacity_n_ != 1) {
        auto cap = set_batch_grad_capacity(1);
        if (!cap.ok()) return cap;
    }
    if (batch_n_ != 1 || batch_stats_.batched) {
        batch_n_ = 1;
        batch_stats_.batched = false;
        batch_stats_.batch_size = 1;
        node_batch_native_.assign(forward_nodes_, 0);
        node_batch_reason_.assign(forward_nodes_, std::string());
    }

    clear_grads();
    forward_done_ = false;
    for (auto& s : slots_) s = Tensor();
    // A2 惰性物化：每轮前向开头镜像新鲜度全部失效（值槽已清空，旧镜像不可复用）。
    if (gpu_active_) {
        std::fill(cpu_ready_.begin(), cpu_ready_.end(), 0);
        std::fill(gpu_grad_ready_.begin(), gpu_grad_ready_.end(), 0);
        std::fill(cpu_grad_ready_.begin(), cpu_grad_ready_.end(), 0);
        std::fill(gpu_grad_size_.begin(), gpu_grad_size_.end(), 0);
        for (auto& g : gpu_grads_) g = gpu::GpuTensor();
    }
    value_shape_.assign(plan_.plan.values.size(), {});
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        auto it = value_idx_.find(p.input_values[i]);
        if (it == value_idx_.end()) continue;  // 上面已校验，防御性分支
        slots_[it->second] = inputs[i];
        value_shape_[it->second] = inputs[i].shape();
        // GPU 槽必须失效：本样本的图输入来自数据集，不可复用上一轮同名的驻留缓冲
        if (gpu_active_ && it->second < gpu_slots_.size()) {
            gpu_slots_[it->second] = gpu::GpuTensor();
        }
    }

    auto r = forward_driver();
    if (gpu_active_ && gpu_cmd_batch_enabled()) {
        // T5 节点级命令批的兜底收口（正常路径每个 GPU 节点已在 settle_gpu_node_batch
        // 关批/读回；此处只清错误提前返回可能残留的批与 pending，失败则丢弃不下载）。
        auto closed = close_gpu_command_batch();
        if (r.ok() && !closed.ok()) r = closed;
        finish_gpu_pending(r.ok(), false);
    }
    if (!r.ok()) return r;
    forward_done_ = true;
    ++forward_calls_;
    note_gpu_transfers();
    return mylib::result<void>::success();
}

// ── 单节点整节点前向（与 TrainRunner 的 run_node 同口径；块内核结构性禁用）────
mylib::result<void> TrainSession::run_forward_node(std::size_t ni) {
    const PlanNode& n = plan_.plan.nodes[ni];
    auto& op = plan_.plan.operators[ni];
    if (!op) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error, err(kErrExecFailed, "节点 " + n.name + " 无算子实例"));
    }
    if (n.outputs.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error, err(kErrExecFailed, "节点 " + n.name + " 无输出端口"));
    }
    std::vector<Tensor> in;
    std::vector<std::size_t> inv;  // 与 in 同序的 plan.values 下标（GPU 路由要按值取 GPU 槽）
    in.reserve(n.inputs.size());
    inv.reserve(n.inputs.size());
    for (const auto& entry : n.inputs) {  // map 字典序 = 取入序（与编译期一致）
        const std::string& vname = entry.second;
        auto it = value_idx_.find(vname);
        if (it == value_idx_.end()) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                err(kErrExecFailed, "节点 " + n.name + " 的输入值未知: " + vname));
        }
        inv.push_back(it->second);
        in.push_back(slots_[it->second]);
    }
    if (in.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, err(kErrExecFailed, "节点无输入: " + n.name));
    }
    // GPU 路由（device=RHI 时）：成功则由本分支写值槽；返回 done=false 表示该节点已按
    // 确定性原因落 CPU（计数与原因都记在 node_devices_ 上，不静默）。
    if (gpu_active_ && ni < route_dx12_.size() && route_dx12_[ni]) {
        bool done = false;
        auto gr = run_forward_node_gpu(ni, inv, done);
        if (!gr.ok()) return gr;
        if (done) return mylib::result<void>::success();
    }
    // A2 惰性物化：CPU 消费者（含复合算子整节点回退、GPU 失败的回退节点）执行前，
    // 把它每个输入槽的 GPU 缓冲按需下载成 CPU 镜像。这是「只在 CPU 真要用时下载」的
    // 触发点之一，替代 T8 一期的逐节点 eager 镜像。
    if (gpu_active_) {
        for (std::size_t k = 0; k < inv.size(); ++k) {
            auto m = ensure_cpu_mirror(inv[k]);
            if (!m.ok()) return m;
            in[k] = slots_[inv[k]];  // 镜像刚物化，取入张量要同步更新
        }
    }
    auto f = (in.size() == 1) ? op->forward(in[0]) : op->forward_multi(in);
    if (!f.ok()) {
        return mylib::result<void>::failure(
            f.error(), err(kErrExecFailed, "节点 [" + n.name + "] forward 失败: " + f.message()));
    }
    auto oit = value_idx_.find(n.outputs.begin()->second);
    if (oit == value_idx_.end()) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            err(kErrExecFailed, "节点 " + n.name + " 的输出值不在 plan.values 中"));
    }
    slots_[oit->second] = std::move(f).value();
    value_shape_[oit->second] = slots_[oit->second].shape();
    // CPU 产出的值不能留下上一轮的 GPU 缓冲：否则下一个消费者看到 has_gpu_buffer()
    // 就会拿上一轮同名槽的显存当本轮输入（与 gpu_executor 的别名守卫同一条不变量）
    if (gpu_active_ && oit->second < gpu_slots_.size()) {
        gpu_slots_[oit->second] = gpu::GpuTensor();
    }
    // CPU 产出即新鲜 CPU 镜像：无需再下载。
    if (gpu_active_ && oit->second < cpu_ready_.size()) {
        cpu_ready_[oit->second] = 1;
    }
    if (gpu_active_ && ni < node_devices_.size()) {
        auto& nd = node_devices_[ni];
        if (nd.fwd_backend == "-") {  // 未进 GPU 分支 ⇒ 本节点走的是 CPU 路径
            nd.fwd_backend = "cpu";
            if (nd.fwd_reason.empty()) {
                nd.fwd_reason = (ni < route_reason_.size() && !route_reason_[ni].empty())
                                    ? route_reason_[ni]
                                    : "plan_cpu";
            }
            ++gpu_stats_.fwd_cpu_plan_nodes;
        }
    }
    return mylib::result<void>::success();
}

// ── GPU 前向单节点（路由已在 set_device 定型；本函数只按路由执行并记账）─────────
// 取入口径与 gpu_executor 的 eager 轨道一致：前层有 GPU 缓冲 ⇒ 共享（零传输，并把新鲜
// CPU 镜像随 ci.cpu 一起带上，等价 eager 轨道的 cpu_ready）；否则 from_cpu 由算子自传。
// 投递口径按输入数分流：多输入只能走 forward_multi_device（concat/detect_head 只有它）。
mylib::result<void> TrainSession::run_forward_node_gpu(std::size_t ni,
                                                       const std::vector<std::size_t>& inv,
                                                       bool& done) {
    done = false;
    const PlanNode& n = plan_.plan.nodes[ni];
    auto& op = plan_.plan.operators[ni];
    TrainNodeDevice& nd = node_devices_[ni];
    auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get());
    if (gop == nullptr) {
        // 路由表由 node_has_gpu_entry 定型，走到这里说明计划/记账不自洽 ⇒ 按 CPU 记账
        nd.fwd_backend = "cpu";
        nd.fwd_reason = "no_gpu_entry";
        ++gpu_stats_.fwd_cpu_plan_nodes;
        return mylib::result<void>::success();
    }
    // A2 惰性物化：白名单外算子的成功 GPU 路径可能读 ci.cpu，先按需物化输入镜像；
    // 白名单内算子只读 GPU 缓冲，ci.cpu 仅在该槽已有新鲜镜像时才带（绝不携带陈旧字节）。
    if (!op_gpu_path_never_needs_cpu_input(n.op_key)) {
        for (std::size_t k = 0; k < inv.size(); ++k) {
            auto m = ensure_cpu_mirror(inv[k]);
            if (!m.ok()) return m;
        }
    }
    std::vector<gpu::ComputeInput> cis;
    cis.reserve(inv.size());
    for (std::size_t k = 0; k < inv.size(); ++k) {
        gpu::GpuTensor& g = gpu_slots_[inv[k]];
        if (g.has_gpu_buffer()) {
            gpu::ComputeInput ci = gpu::ComputeInput::from_gpu(g, LayoutKind::image);
            if (inv[k] < cpu_ready_.size() && cpu_ready_[inv[k]]) ci.cpu = slots_[inv[k]];
            cis.push_back(std::move(ci));
        } else {
            cis.push_back(gpu::ComputeInput::from_cpu(slots_[inv[k]], LayoutKind::image));
        }
    }

    mylib::result<gpu::ComputeOutput> out =
        mylib::result<gpu::ComputeOutput>::failure(mylib::error_code::internal_error, "未执行");
    bool threw = false;
    std::string why;
    // T5 节点级命令批：输入镜像/上传都已处理完，此处开批覆盖「本节点一次 forward」的
    // 全部 GPU dispatch（含复合算子子树）；节点收口处 settle_gpu_node_batch 关批并读回
    // 本节点 BN 挂起的 running 统计（合并为一次 multi 下载）。只开在本节点内：跨节点
    // 整段录制会让逐算子新分配的中间缓冲直到批尾不能回池，实测反而变慢。
    open_gpu_command_batch();
    try {
        out = (cis.size() > 1) ? op->forward_multi_device(cis) : op->forward_device(cis[0]);
    } catch (const std::exception& e) {
        threw = true;
        why = std::string("gpu_exception: ") + e.what();
    } catch (...) {
        threw = true;
        why = "gpu_exception: 未知异常";
    }
    if (threw) {
        nd.fwd_backend = "cpu";
        nd.fwd_reason = why;
        ++gpu_stats_.fwd_gpu_failed_nodes;
        (void)settle_gpu_node_batch(ni, false);
        return mylib::result<void>::success();
    }
    if (!out.ok()) {
        nd.fwd_backend = "cpu";
        nd.fwd_reason = "gpu_failure: " + out.message();
        ++gpu_stats_.fwd_gpu_failed_nodes;
        (void)settle_gpu_node_batch(ni, false);
        return mylib::result<void>::success();
    }
    gpu::ComputeOutput& co = out.value();
    if (!co.has_gpu() && !co.has_cpu()) {
        nd.fwd_backend = "cpu";
        nd.fwd_reason = "empty_output";
        ++gpu_stats_.fwd_gpu_failed_nodes;
        (void)settle_gpu_node_batch(ni, false);
        return mylib::result<void>::success();
    }
    auto oit = value_idx_.find(n.outputs.begin()->second);
    if (oit == value_idx_.end()) {
        (void)settle_gpu_node_batch(ni, false);
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            err(kErrExecFailed, "节点 " + n.name + " 的输出值不在 plan.values 中"));
    }
    const std::size_t oidx = oit->second;
    if (co.has_gpu()) {
        // 帧数据 = 返回值（不读 gpu_output_cache_）。A2 惰性物化：GPU 结果只驻留
        // gpu_slots_，不再逐节点下载 CPU 镜像；cpu_ready 清 0 表示本槽尚无新鲜镜像，
        // 等到「CPU 消费者 / plan.outputs / 反向边界」真正需要时才下载一次。
        gpu_slots_[oidx] = co.gpu.share_buffer();
        if (oidx < value_shape_.size()) {
            value_shape_[oidx] = co.gpu.has_shape() ? co.gpu.shape()
                                                    : std::vector<std::size_t>{};
        }
        if (oidx < cpu_ready_.size()) cpu_ready_[oidx] = 0;
        nd.fwd_backend = "dx12";
        nd.fwd_reason.clear();
        ++gpu_stats_.fwd_gpu_nodes;
    } else {
        // 算子内部回退（无 GPU 入口 / 设备条件不满足）：结果本就是 CPU 张量，直接接管
        slots_[oidx] = std::move(co.cpu);
        if (oidx < value_shape_.size()) value_shape_[oidx] = slots_[oidx].shape();
        if (oidx < cpu_ready_.size()) cpu_ready_[oidx] = 1;
        gpu_slots_[oidx] = gpu::GpuTensor();
        nd.fwd_backend = "cpu";
        nd.fwd_reason = "operator_cpu";
        ++gpu_stats_.fwd_operator_cpu_nodes;
    }
    auto settled = settle_gpu_node_batch(ni, true);
    if (!settled.ok()) {
        return mylib::result<void>::failure(settled.error(), settled.message());
    }
    done = true;
    return mylib::result<void>::success();
}

// ── driver：调用线程顺序整节点前向 + 依赖就绪校验 + 每节点 intraop 作用域 ────
mylib::result<void> TrainSession::forward_driver() {
    std::vector<int> indeg = indeg_seed_;
    const int hint = intraop_hint_threads();
    for (std::size_t i = 0; i < forward_nodes_; ++i) {
        if (indeg[i] != 0) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                err(kErrDependencyCycle, "前向节点 " + plan_.plan.nodes[i].name +
                                             " 在执行序上未就绪（依赖成环或生产者不在前向区间）"));
        }
        mylib::result<void> r = mylib::result<void>::success();
        // T6 训练调试层：逐前向节点墙钟（driver 形态一个节点一个执行单元）
        V3TPROF_NODE_DECL(fwd_node, "forward", static_cast<int>(i),
                          plan_.plan.nodes[i].name.c_str());
        std::chrono::steady_clock::time_point nt0;
        if (node_timing_) nt0 = std::chrono::steady_clock::now();
        {
            // 与 V1 predict / 执行器内联路径同口径：调用线程上开算子内并行提示
            const core::intraop_subtask_scope intraop_hint(hint);
            r = run_forward_node(i);
        }
        if (node_timing_) {
            const auto nt1 = std::chrono::steady_clock::now();
            note_node_timing(i, std::chrono::duration<double, std::milli>(nt1 - nt0).count(), true);
        }
        V3TPROF_NODE_END(fwd_node, 1, 1, 0);
        if (!r.ok()) return r;
        for (std::size_t s : succ_[i]) --indeg[s];
    }
    return mylib::result<void>::success();
}

// ── 梯度槽缓冲访问（静态槽落 arena；动态槽按需缓冲）─────────────────────────
float* TrainSession::grad_slot_buffer(std::size_t view) {
    const TrainGradSlot& v = grad_slots_[view];
    if (v.dynamic) return dyn_grads_[view].empty() ? nullptr : dyn_grads_[view].data();
    return grad_arena_.empty() ? nullptr : grad_arena_.data() + v.offset;
}

std::size_t TrainSession::grad_slot_capacity(std::size_t view) const {
    const TrainGradSlot& v = grad_slots_[view];
    // 静态槽容量 = 计划元素数 × 当前批容量倍数（逐样本时倍数为 1 = 计划原样）
    return v.dynamic ? dyn_grads_[view].size() : v.count * grad_capacity_n_;
}

// 把 g 累加到该 value 的 plan.memory 梯度槽（容量：静态按字节，动态按需扩展）
bool TrainSession::add_value_grad(std::size_t value_index, const float* data, std::size_t count) {
    const std::size_t view = grad_slot_of_value_[value_index];
    if (view == kNoGradSlot) return false;
    const std::size_t old = vgrad_size_[value_index];
    if (count > grad_slot_capacity(view)) {
        if (!grad_slots_[view].dynamic) return false;  // 超过内存计划槽字节数
        dyn_grads_[view].assign(std::max(old, count), 0.0f);
    }
    float* dst = grad_slot_buffer(view);
    if (dst == nullptr && count != 0) return false;
    if (count > old) std::memset(dst + old, 0, (count - old) * sizeof(float));
    for (std::size_t i = 0; i < count; ++i) dst[i] += data[i];
    vgrad_size_[value_index] = std::max(old, count);
    return true;
}

void TrainSession::clear_grads() {
    // T10 定向清零（MYLIB_V3_TRAIN_CLEAR_DIRTY，缺省 1）：只把上一步真正写过的槽
    // （vgrad_size_ > 0）清零，不再每步扫整个 arena（值梯度槽清零口径不变：清零后
    // vgrad_size_ 归 0，后续写入路径本就按「旧长度→新长度」先零后加/覆盖写）。
    // 未写槽的上一步残留只可能来自已被权威位失效的旧数据，任何写路径（add_value_grad
    // 的旧长度后 memset、set_value_grad_copy 的整段 memcpy）都会先覆盖再读，故跳过安全。
    // =0 回到旧的全 arena + 动态槽清零。
    const bool dirty = clear_dirty_enabled();
    std::uint64_t full_bytes = grad_arena_.size() * sizeof(float);
    for (const auto& d : dyn_grads_) full_bytes += d.size() * sizeof(float);
    std::uint64_t dirty_bytes = 0;
    if (dirty) {
        for (std::size_t i = 0; i < vgrad_size_.size(); ++i) {
            const std::size_t cnt = vgrad_size_[i];
            if (cnt == 0) continue;
            const std::size_t view = (i < grad_slot_of_value_.size()) ? grad_slot_of_value_[i]
                                                                      : kNoGradSlot;
            if (view == kNoGradSlot) continue;
            const std::size_t cap = grad_slot_capacity(view);
            const std::size_t nclear = std::min(cnt, cap);
            float* dst = grad_slot_buffer(view);
            if (dst != nullptr && nclear > 0) {
                std::memset(dst, 0, nclear * sizeof(float));
                dirty_bytes += nclear * sizeof(float);
            }
        }
    } else {
        std::fill(grad_arena_.begin(), grad_arena_.end(), 0.0f);
        for (auto& d : dyn_grads_) std::fill(d.begin(), d.end(), 0.0f);
    }
    if (copy_stats_enabled()) {
        T10CopyStats& cs = t10_copy_stats();
        ++cs.clear_calls;
        cs.clear_full_bytes = full_bytes;
        cs.clear_dirty_bytes = dirty_bytes;
        cs.clear_skipped_bytes = dirty ? (full_bytes > dirty_bytes ? full_bytes - dirty_bytes : 0)
                                       : 0;
        std::fprintf(stderr,
                     "[t10-copy] clear=%s full_bytes=%llu cleared_bytes=%llu skipped_bytes=%llu "
                     "stack_direct=%llu stack_legacy=%llu stack_stack_bytes=%llu "
                     "stack_parts_bytes=%llu snapshot_bytes=%llu snapshot_skipped_bytes=%llu "
                     "materialize_direct=%llu materialize_direct_bytes=%llu "
                     "materialize_legacy=%llu materialize_copy_bytes=%llu\n",
                     dirty ? "dirty" : "full", static_cast<unsigned long long>(full_bytes),
                     static_cast<unsigned long long>(dirty_bytes),
                     static_cast<unsigned long long>(cs.clear_skipped_bytes),
                     static_cast<unsigned long long>(cs.stack_direct_calls),
                     static_cast<unsigned long long>(cs.stack_legacy_calls),
                     static_cast<unsigned long long>(cs.stack_stack_bytes),
                     static_cast<unsigned long long>(cs.stack_parts_bytes),
                     static_cast<unsigned long long>(cs.snapshot_bytes),
                     static_cast<unsigned long long>(cs.snapshot_skipped_bytes),
                     static_cast<unsigned long long>(gpu_stats_.materialize_direct_calls),
                     static_cast<unsigned long long>(gpu_stats_.materialize_direct_bytes),
                     static_cast<unsigned long long>(gpu_stats_.materialize_legacy_calls),
                     static_cast<unsigned long long>(gpu_stats_.materialize_copy_bytes));
    }
    // 值梯度「已写长度」口径：批化时容量按 n 放大，但清零后未写长度回到 0
    vgrad_size_.assign(slots_.size(), 0);
    if (gpu_active_) {
        std::fill(gpu_grad_ready_.begin(), gpu_grad_ready_.end(), 0);
        std::fill(cpu_grad_ready_.begin(), cpu_grad_ready_.end(), 0);
        std::fill(gpu_grad_size_.begin(), gpu_grad_size_.end(), 0);
        for (auto& g : gpu_grads_) g = gpu::GpuTensor();
    }
    last_value_grads_.clear();
    // 值梯度槽恒清（它们是本步输出梯度）；参数梯度按策略决定（accumulate 时保留，
    // 由算子 backward 的 add_grad_inplace 原地累积，批末交优化器）。
    if (grad_policy_ == GradPolicy::clear) {
        for (auto* p : params_) p->zero_grad();
    }
}

const TrainGradSlot* TrainSession::grad_slot(const std::string& value) const {
    auto it = grad_slot_of_name_.find(value);
    if (it == grad_slot_of_name_.end()) return nullptr;
    return &grad_slots_[it->second];
}

const float* TrainSession::grad_slot_data(const std::string& value) const {
    auto it = grad_slot_of_name_.find(value);
    if (it == grad_slot_of_name_.end()) return nullptr;
    const std::size_t view = it->second;
    const TrainGradSlot& v = grad_slots_[view];
    if (v.dynamic) return dyn_grads_[view].empty() ? nullptr : dyn_grads_[view].data();
    return grad_arena_.empty() ? nullptr : grad_arena_.data() + v.offset;
}

// ── 对外：只跑前向（诊断/对拍）──────────────────────────────────────────────
mylib::result<std::vector<Tensor>> TrainSession::forward(const std::vector<Tensor>& inputs) {
    auto fw = forward_slots(inputs);
    if (!fw.ok()) {
        return mylib::result<std::vector<Tensor>>::failure(fw.error(), fw.message());
    }
    // A2 惰性物化：plan.outputs 是 CPU 消费者（损失），在帧末统一按需下载一次。
    if (gpu_active_) {
        for (const auto& o : plan_.plan.outputs) {
            auto it = value_idx_.find(o);
            if (it == value_idx_.end()) continue;
            auto m = ensure_cpu_mirror(it->second);
            if (!m.ok()) {
                return mylib::result<std::vector<Tensor>>::failure(m.error(), m.message());
            }
        }
    }
    std::vector<Tensor> out;
    out.reserve(plan_.plan.outputs.size());
    for (const auto& o : plan_.plan.outputs) {
        auto it = value_idx_.find(o);
        if (it == value_idx_.end()) continue;
        out.push_back(slots_[it->second]);
    }
    return mylib::result<std::vector<Tensor>>::success(std::move(out));
}

// ── 对外：前向 + 注入 dPred + 反向一步 ──────────────────────────────────────
mylib::result<void> TrainSession::forward_with_grads(
    const std::vector<Tensor>& inputs,
    const std::map<std::string, std::vector<float>>& dpreds) {
    auto fw = forward(inputs);
    if (!fw.ok()) {
        return mylib::result<void>::failure(fw.error(), fw.message());
    }
    for (const auto& kv : dpreds) {
        auto r = inject_dpred(kv.first, kv.second);
        if (!r.ok()) return r;
    }
    return backward();
}

mylib::result<void> TrainSession::inject_dpred(const std::string& value,
                                               const std::vector<float>& grad) {
    if (!valid()) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument, error_);
    }
    if (!forward_done_) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            err(kErrNoForward, "未先 forward 就注入 dPred: " + value));
    }
    auto vit = value_idx_.find(value);
    if (vit == value_idx_.end()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            err(kErrBadDpred, "dPred 指向的 value 不在计划中: " + value));
    }
    if (grad_slot_of_value_[vit->second] == kNoGradSlot) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            err(kErrBadDpred, "dPred 指向的 value 无 plan.memory 梯度槽: " + value));
    }
    // T2 补充（T1 质量轮遗留项）：静态梯度槽要求注入尺寸精确等于槽容量，超尺寸与
    // 欠尺寸都给同一个确定性错误码。此前欠尺寸会被 Tensor 形状补零后静默接受，
    // 一旦上游 dPred 尺寸口径写错，损失与梯度会在无告警的情况下算错。动态轴槽保持
    // 原口径（首次写入按需分配，容量随用量增长）。
    {
        const std::size_t view = grad_slot_of_value_[vit->second];
        // 静态槽要求注入尺寸精确等于当前槽容量（逐样本 = 计划容量；批化 = 计划容量 × n）。
        // 超尺寸与欠尺寸都给同一个确定性错误码。
        const std::size_t expect = grad_slots_[view].dynamic
                                       ? grad.size()
                                       : grad_slots_[view].count * grad_capacity_n_;
        if (!grad_slots_[view].dynamic && grad.size() != expect) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                err(kErrBadDpred, "dPred 尺寸与梯度槽容量不符: " + value + " 期望 " +
                                      std::to_string(expect) + " 实际 " +
                                      std::to_string(grad.size())));
        }
    }
    if (!add_value_grad(vit->second, grad.data(), grad.size())) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            err(kErrBadDpred, "dPred 数据超过梯度槽字节数: " + value));
    }
    if (gpu_active_ && vit->second < cpu_grad_ready_.size()) {
        cpu_grad_ready_[vit->second] = 1;
    }
    // T10：last_value_grads_ 快照缺省保持开（测试依赖 value_grads()）；仅 opt-out 可关。
    if (last_value_grads_enabled()) {
        if (copy_stats_enabled()) t10_copy_stats().snapshot_bytes += grad.size() * sizeof(float);
        last_value_grads_[value] = grad;
    } else if (copy_stats_enabled()) {
        t10_copy_stats().snapshot_skipped_bytes += grad.size() * sizeof(float);
    }
    return mylib::result<void>::success();
}

// ══════════════════════════════════════════════════════════════════════════════
// 批维栈化（A1）：批前向 / 批反向 / 支持集 / 通用切片回退
// ══════════════════════════════════════════════════════════════════════════════

// 沿 dim0 取第 sample 份（NCHW 通用；不改任何算子）。
// 形状口径（A1 的关键约定，保证回放与逐样本前向拿到完全相同的输入形状）：
//   · 有批维的激活 [n,C,H,W] ⇒ 取第 s 份得 [1,C,H,W]（保留 dim0 但置 1）。
//     逐样本前向时下游拿到的正是 [1,C,H,W]，故回放与它逐字一致。
//   · 无批维的扁平输出 [n*per]（detect_head 的 det 值就是这种）⇒ 切成 [per]。
Tensor TrainSession::slice_dim0(const Tensor& t, std::size_t sample, std::size_t n) {
    if (n == 0 || t.size() == 0) return t;
    const std::size_t per = t.size() / n;
    if (per * n != t.size()) return Tensor();   // 不能整除 ⇒ 调用方按失败处理
    std::vector<std::size_t> shape;
    if (t.ndim() >= 2 && t.dim(0) == n) {
        shape = t.shape();
        shape[0] = 1;                            // 保留批维、置 1
    } else if (t.ndim() == 1) {
        shape = {per};                           // 扁平输出按元素切
    } else {
        shape = t.shape();
    }
    Tensor out(shape);
    std::memcpy(out.data(), t.data() + sample * per, per * sizeof(float));
    return out;
}

// 沿 dim0 栈化（NCHW 通用）。
//   · 各份是 [1,...] ⇒ 沿已有 dim0 拼接成 [n,...]
//   · 各份是一维扁平 ⇒ 直接串接成 [n*per]
//   · 其余（如逐样本 3D 图输入 [3,H,W]）⇒ 在最前插入新 dim0 成 [n,3,H,W]
Tensor TrainSession::stack_dim0(const std::vector<Tensor>& parts) {
    if (parts.empty()) return Tensor();
    const std::size_t n = parts.size();
    const std::size_t per = parts[0].size();
    for (const auto& p : parts) {
        if (p.size() != per) return Tensor();    // 形状不一致 ⇒ 调用方按失败处理
    }
    std::vector<std::size_t> shape;
    if (parts[0].ndim() == 1) {
        shape = {n * per};
    } else if (parts[0].dim(0) == 1) {
        shape = parts[0].shape();
        shape[0] = n;
    } else {
        shape = parts[0].shape();
        shape.insert(shape.begin(), n);
    }
    Tensor out(shape);
    for (std::size_t i = 0; i < n; ++i) {
        std::memcpy(out.data() + i * per, parts[i].data(), per * sizeof(float));
    }
    return out;
}

// 梯度槽容量按 n 放大 / 缩回（计划按 N=1 编译；批化时值梯度是 N 份之和）。
// arena 重分配后 offset 不变（每个槽的起始偏移按原 count 累加），只是每槽可用容量 ×n。
mylib::result<void> TrainSession::set_batch_grad_capacity(std::size_t n) {
    if (n == grad_capacity_n_) return mylib::result<void>::success();
    if (n == 0) n = 1;
    // 重新计算 arena：每个静态槽的容量 = 计划 count × n。
    // 关键：旧数据的读取偏移必须用「旧布局的 offset」，而旧布局是按旧倍数排的。
    // 故先在改写 offset 之前把旧偏移与旧长度抄下来，再重排 arena 并回填。
    struct old_slot {
        std::size_t off = 0;
        std::size_t len = 0;
    };
    std::vector<old_slot> olds(grad_slots_.size());
    std::size_t total = 0;
    for (std::size_t i = 0; i < grad_slots_.size(); ++i) {
        auto& v = grad_slots_[i];
        if (v.dynamic) continue;
        olds[i].off = v.offset;
        olds[i].len = v.count * grad_capacity_n_;   // 旧布局下该槽的可用长度
        total += v.count * n;
    }
    std::vector<float> old;
    old.swap(grad_arena_);
    grad_arena_.assign(total, 0.0f);
    std::size_t off = 0;
    for (std::size_t i = 0; i < grad_slots_.size(); ++i) {
        auto& v = grad_slots_[i];
        if (v.dynamic) continue;
        const std::size_t new_count = v.count * n;
        // 只拷 min(旧可用长度, 新容量) 个元素
        const std::size_t copy_n = std::min(olds[i].len, new_count);
        if (!old.empty() && copy_n > 0 && olds[i].off + copy_n <= old.size()) {
            std::memcpy(grad_arena_.data() + off, old.data() + olds[i].off,
                        copy_n * sizeof(float));
        }
        v.offset = off;
        off += new_count;
    }
    grad_capacity_n_ = n;
    return mylib::result<void>::success();
}

// 逐节点批化判定：按 op_key 与 n 查支持集，写 node_batch_native_ / node_batch_reason_
void TrainSession::decide_batch_nodes(std::size_t n) {
    node_batch_native_.assign(forward_nodes_, 0);
    node_batch_reason_.assign(forward_nodes_, std::string());
    for (std::size_t i = 0; i < forward_nodes_; ++i) {
        const std::string& key = plan_.plan.nodes[i].op_key;
        if (n <= 1) {
            node_batch_native_[i] = 0;
            node_batch_reason_[i] = "n<=1";
            continue;
        }
        if (batch_support_.supports(key, n)) {
            node_batch_native_[i] = 1;
            node_batch_reason_[i].clear();
        } else {
            node_batch_native_[i] = 0;
            const auto& sup = batch_support_.supported_n(key);
            if (sup.empty()) {
                node_batch_reason_[i] = "not_in_support_set:" + key;
            } else {
                node_batch_reason_[i] = "n_not_in_support_set:" + key + "@n=" + std::to_string(n);
            }
        }
    }
}

// 收集每个前向节点子树里的 BN（回放前向会重复 EMA，须快照/还原）
void TrainSession::collect_bns() {
    node_bns_.assign(forward_nodes_, {});
    auto walk = [](OperatorBase* op, std::vector<operators::BatchNormOperator*>& out,
                   auto&& self) -> void {
        if (!op) return;
        if (auto* bn = dynamic_cast<operators::BatchNormOperator*>(op)) {
            out.push_back(bn);
            return;
        }
        if (auto* comp = dynamic_cast<operators::CompositeOperator*>(op)) {
            for (auto& sub : comp->sub_operators()) self(sub.get(), out, self);
        }
    };
    for (std::size_t i = 0; i < forward_nodes_ && i < plan_.plan.operators.size(); ++i) {
        walk(plan_.plan.operators[i].get(), node_bns_[i], walk);
    }
    bn_mean_snap_.assign(forward_nodes_, {});
    bn_var_snap_.assign(forward_nodes_, {});
    bn_count_snap_.assign(forward_nodes_, {});
}

void TrainSession::snapshot_bns(std::size_t ni) {
    if (ni >= node_bns_.size()) return;
    const auto& bns = node_bns_[ni];
    auto& m = bn_mean_snap_[ni];
    auto& v = bn_var_snap_[ni];
    auto& c = bn_count_snap_[ni];
    m.clear(); v.clear(); c.clear();
    m.reserve(bns.size()); v.reserve(bns.size()); c.reserve(bns.size());
    for (auto* bn : bns) {
        m.push_back(bn->running_mean());
        v.push_back(bn->running_var());
        c.push_back(bn->running_update_count());
    }
}

void TrainSession::restore_bns(std::size_t ni) {
    if (ni >= node_bns_.size()) return;
    const auto& bns = node_bns_[ni];
    const auto& m = bn_mean_snap_[ni];
    const auto& v = bn_var_snap_[ni];
    const auto& c = bn_count_snap_[ni];
    for (std::size_t i = 0; i < bns.size() && i < m.size(); ++i) {
        (void)bns[i]->set_running(m[i], v[i]);
        bns[i]->restore_running_update_count(c[i]);
    }
}

// T10：从 samples 一趟直拷栈化（消除 parts 中转的逐样本 Tensor 拷贝）。
// 形状规则与 stack_dim0 完全一致（1D ⇒ [n*per]；dim0==1 ⇒ [n,...]；否则前置 dim0），
// 调用方已校验样本同形；仍保留尺寸不一致的失败返回（行为与 stack_dim0 相同）。
namespace {
Tensor stack_dim0_from_samples(const std::vector<std::vector<Tensor>>& samples, std::size_t k) {
    const std::size_t n = samples.size();
    if (n == 0 || k >= samples[0].size()) return Tensor();
    const Tensor& first = samples[0][k];
    const std::size_t per = first.size();
    for (std::size_t s = 1; s < n; ++s) {
        if (k >= samples[s].size() || samples[s][k].size() != per) return Tensor();
    }
    std::vector<std::size_t> shape;
    if (first.ndim() == 1) {
        shape = {n * per};
    } else if (first.dim(0) == 1) {
        shape = first.shape();
        shape[0] = n;
    } else {
        shape = first.shape();
        shape.insert(shape.begin(), n);
    }
    Tensor out(shape);
    for (std::size_t s = 0; s < n; ++s) {
        std::memcpy(out.data() + s * per, samples[s][k].data(), per * sizeof(float));
    }
    return out;
}
}  // namespace

// ── 批前向：N 个样本沿 dim0 栈成 [N,...] 注入，跑一遍驱动 ─────────────────────
mylib::result<std::vector<std::vector<Tensor>>> TrainSession::forward_batch(
    const std::vector<std::vector<Tensor>>& samples) {
    if (!valid()) {
        return mylib::result<std::vector<std::vector<Tensor>>>::failure(
            mylib::error_code::invalid_argument, error_);
    }
    const ExecPlan& p = plan_.plan;
    const std::size_t n = samples.size();
    if (n == 0) {
        return mylib::result<std::vector<std::vector<Tensor>>>::failure(
            mylib::error_code::invalid_argument, err(kErrInputMismatch, "批样本数为 0"));
    }
    // 每样本的输入张量数必须与计划输入数一致
    for (std::size_t s = 0; s < n; ++s) {
        if (samples[s].size() != p.input_values.size()) {
            return mylib::result<std::vector<std::vector<Tensor>>>::failure(
                mylib::error_code::invalid_argument,
                err(kErrInputMismatch, "样本 " + std::to_string(s) + " 的输入张量数 " +
                                           std::to_string(samples[s].size()) + " 与计划输入数 " +
                                           std::to_string(p.input_values.size()) + " 不匹配"));
        }
    }
    // T3（两道门解除）：device=RHI + 批化 n>1 放行。T5（C2，用户裁定 C）起缺省把批前向/
    // 批反向接入 GPU 分派（run_forward_node_batched_gpu 与 backward_batched 的 GPU 分支，
    // 见下方 batch_gpu 判定与 train.md §13.19）。GPU 未接住的节点回落原 CPU 批/回放路径，
    // 计算入口与记账见文件头「批维栈化与设备」段。非静默记账（纪律不破）：CPU 批执行的
    // 节点逐个记 backend=cpu、reason=batch_rhi 并计入 fwd_batch_cpu_nodes /
    // bwd_batch_cpu_nodes（分别在批前向与批反向入口记账），逐前向/逐反向重置口径与
    // forward() / backward() 一致；GPU 节点记 backend=dx12 计入 fwd_gpu_nodes /
    // bwd_gpu_nodes(+multi)。V3TR1030（kErrDeviceBatch）自 T3 起不再产出：常量保留只为
    // 错误码表与既有断言兼容，batch_rejected_calls 同理恒 0。
    // 逐样本逃生开关 MYLIB_V3_TRAIN_BATCH=0 的语义不变（见 batch_enabled 注释）。
    const bool batched = (n > 1) && batch_enabled();
    if (!batched) {
        std::vector<std::vector<Tensor>> out;
        out.reserve(n);
        for (std::size_t s = 0; s < n; ++s) {
            auto r = forward(samples[s]);
            if (!r.ok()) {
                return mylib::result<std::vector<std::vector<Tensor>>>::failure(r.error(),
                                                                               r.message());
            }
            std::vector<Tensor> per;
            per.reserve(r.value().size());
            for (auto& t : r.value()) per.push_back(std::move(t));
            out.push_back(std::move(per));
        }
        batch_n_ = n;
        batch_stats_.batched = false;
        batch_stats_.batch_size = n;
        node_batch_native_.assign(forward_nodes_, 0);
        node_batch_reason_.assign(forward_nodes_, std::string("env:MYLIB_V3_TRAIN_BATCH=0_or_n<=1"));
        return mylib::result<std::vector<std::vector<Tensor>>>::success(std::move(out));
    }

    // ── 批化路径 ──
    // 1) 校验样本间同形（栈化前提）
    for (std::size_t s = 1; s < n; ++s) {
        for (std::size_t k = 0; k < samples[s].size(); ++k) {
            if (samples[s][k].shape() != samples[0][k].shape()) {
                return mylib::result<std::vector<std::vector<Tensor>>>::failure(
                    mylib::error_code::invalid_argument,
                    err(kErrInputMismatch, "批内样本 " + std::to_string(s) + " 的输入 " +
                                               std::to_string(k) + " 形状与样本 0 不一致"));
            }
        }
    }
    // 2) 梯度槽容量按 n 放大（值梯度是 N 份之和）
    auto cap = set_batch_grad_capacity(n);
    if (!cap.ok()) return mylib::result<std::vector<std::vector<Tensor>>>::failure(cap.error(), cap.message());

    // 3) 逐节点判定 + 计数清零
    decide_batch_nodes(n);
    batch_stats_.batched = true;
    batch_stats_.batch_size = n;
    batch_stats_.batch_native_nodes = 0;
    batch_stats_.batch_fallback_nodes = 0;
    batch_stats_.batch_native.assign(forward_nodes_, 0);
    batch_stats_.batch_n.assign(forward_nodes_, n);
    batch_stats_.batch_reason.assign(forward_nodes_, std::string());
    for (std::size_t i = 0; i < forward_nodes_; ++i) {
        batch_stats_.batch_native[i] = node_batch_native_[i];
        batch_stats_.batch_reason[i] = node_batch_reason_[i];
        if (node_batch_native_[i]) {
            ++batch_stats_.batch_native_nodes;
        } else {
            ++batch_stats_.batch_fallback_nodes;
        }
    }
    if (node_bns_.size() != forward_nodes_) collect_bns();

    // RHI 下批化的前向记账（T3 非静默纪律）：重置口径与 forward() 逐前向重置一致。
    // T5（C2）：MYLIB_V3_TRAIN_BATCH_GPU 缺省开时，批前向节点在 device=RHI 下尝试 GPU
    // 分派（run_forward_node_batched_gpu，B=n 一次算完）；节点级记账在节点内完成。
    // 开关关（"0"）时回到 T3 形态：全部批化节点记 CPU/batch_rhi 并计入 fwd_batch_cpu_nodes。
    const bool batch_gpu = gpu_active_ && batch_gpu_enabled();
    if (gpu_active_) {
        gpu_stats_.fwd_gpu_nodes = 0;
        gpu_stats_.fwd_cpu_plan_nodes = 0;
        gpu_stats_.fwd_operator_cpu_nodes = 0;
        gpu_stats_.fwd_gpu_failed_nodes = 0;
        gpu_stats_.fwd_batch_cpu_nodes = 0;
        node_batch_gpu_.assign(forward_nodes_, 0);
        for (auto& nd : node_devices_) {
            nd.fwd_backend = "-";
            nd.fwd_reason.clear();
        }
        if (!batch_gpu) {
            for (std::size_t i = 0; i < forward_nodes_ && i < node_devices_.size(); ++i) {
                node_devices_[i].fwd_backend = "cpu";
                node_devices_[i].fwd_reason = "batch_rhi";
                ++gpu_stats_.fwd_batch_cpu_nodes;
            }
        }
    }

    // 4) 清梯度 + 装填栈化输入
    clear_grads();
    forward_done_ = false;
    for (auto& s : slots_) s = Tensor();
    if (batch_gpu) {
        // 批前向 GPU 状态入口重置（与逐样本 forward() 同口径）：GPU 激活槽与 CPU 镜像
        // 新鲜度清空，防止上一拍摄动/逐样本轨道的残留 GPU 缓冲被当本轮输入。
        for (auto& g : gpu_slots_) g = gpu::GpuTensor();
        std::fill(cpu_ready_.begin(), cpu_ready_.end(), 0);
        for (auto& sh : value_shape_) sh.clear();
        for (auto& sh : value_grad_shape_) sh.clear();
    }
    for (std::size_t k = 0; k < p.input_values.size(); ++k) {
        auto it = value_idx_.find(p.input_values[k]);
        if (it == value_idx_.end()) continue;
        const std::size_t vi = it->second;
        if (stack_direct_enabled()) {
            // T10：一趟直拷（旧路径的 parts 中转 Tensor 拷贝被消除）
            std::uint64_t bytes = 0;
            for (std::size_t s = 0; s < n; ++s) bytes += samples[s][k].size() * sizeof(float);
            if (copy_stats_enabled()) {
                T10CopyStats& cs = t10_copy_stats();
                ++cs.stack_direct_calls;
                cs.stack_stack_bytes += bytes;
            }
            slots_[vi] = stack_dim0_from_samples(samples, k);
        } else {
            std::vector<Tensor> parts;
            parts.reserve(n);
            std::uint64_t bytes = 0;
            for (std::size_t s = 0; s < n; ++s) {
                parts.push_back(samples[s][k]);
                bytes += samples[s][k].size() * sizeof(float);
            }
            if (copy_stats_enabled()) {
                T10CopyStats& cs = t10_copy_stats();
                ++cs.stack_legacy_calls;
                cs.stack_stack_bytes += bytes;
                cs.stack_parts_bytes += bytes;
            }
            slots_[vi] = stack_dim0(parts);
        }
        if (gpu_active_ && vi < gpu_slots_.size()) {
            gpu_slots_[vi] = gpu::GpuTensor();
            // 栈化输入本身就是新鲜 CPU 镜像：无论 GPU 批开关如何都要置位（否则
            // MYLIB_V3_TRAIN_BATCH_GPU=0 的 CPU 批路径在 ensure_cpu_mirror 输入处报
            // V3TR1029「需 CPU 镜像但 GPU 缓冲为空」）
            if (vi < cpu_ready_.size()) cpu_ready_[vi] = 1;
            if (vi < value_shape_.size()) value_shape_[vi] = slots_[vi].shape();
        }
    }

    // 5) 批前向驱动
    auto dr = forward_batch_driver(n);
    if (!dr.ok()) {
        return mylib::result<std::vector<std::vector<Tensor>>>::failure(dr.error(), dr.message());
    }
    forward_done_ = true;
    batch_n_ = n;
    ++forward_calls_;
    ++batch_stats_.batch_calls;
    note_gpu_transfers();

    // 6) 逐样本输出切片（GPU 批前向：计划输出先物化一次 CPU 镜像供损失按样本切片）
    if (batch_gpu) {
        for (const auto& o : p.outputs) {
            auto it = value_idx_.find(o);
            if (it == value_idx_.end()) continue;
            auto m = ensure_cpu_mirror(it->second);
            if (!m.ok()) {
                return mylib::result<std::vector<std::vector<Tensor>>>::failure(m.error(),
                                                                               m.message());
            }
        }
    }
    std::vector<std::vector<Tensor>> out;
    out.reserve(n);
    for (std::size_t s = 0; s < n; ++s) {
        std::vector<Tensor> per;
        per.reserve(p.outputs.size());
        for (const auto& o : p.outputs) {
            auto it = value_idx_.find(o);
            if (it == value_idx_.end()) continue;
            per.push_back(slice_dim0(slots_[it->second], s, n));
        }
        out.push_back(std::move(per));
    }
    return mylib::result<std::vector<std::vector<Tensor>>>::success(std::move(out));
}

// ── 批前向驱动：与 forward_driver 同序，逐节点按 native/fallback 分派 ─────────
mylib::result<void> TrainSession::forward_batch_driver(std::size_t n) {
    std::vector<int> indeg = indeg_seed_;
    const int hint = intraop_hint_threads();
    for (std::size_t i = 0; i < forward_nodes_; ++i) {
        if (indeg[i] != 0) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                err(kErrDependencyCycle, "前向节点 " + plan_.plan.nodes[i].name +
                                             " 在执行序上未就绪（依赖成环或生产者不在前向区间）"));
        }
        mylib::result<void> r = mylib::result<void>::success();
        V3TPROF_NODE_DECL(fwd_node, "forward", static_cast<int>(i),
                          plan_.plan.nodes[i].name.c_str());
        {
            const core::intraop_subtask_scope intraop_hint(hint);
            r = run_forward_node_batched(i, n);
        }
        V3TPROF_NODE_END(fwd_node, 1, 1, 0);
        if (!r.ok()) return r;
        for (std::size_t s : succ_[i]) --indeg[s];
    }
    return mylib::result<void>::success();
}

// ── T5（C2）：单节点批前向的 GPU 分派（device=RHI）──────────────────────────
// 与逐样本 run_forward_node_gpu 同口径，只是输入是栈化批张量 [n,...]：整批交给算子
// forward_device / forward_multi_device（B=n 由算子内核一次算完，调度数不随 n 增长）。
// 与逐样本路径共用 gpu_slots_ / cpu_ready_ / value_shape_（惰性 CPU 镜像）；GPU 成功
// 记 node_batch_gpu_[ni]=1 供批反向走 GPU。GPU 失败/算子内部降级 ⇒ done=false 并清理
// 本节点挂起，交回原 CPU 批/回放路径（数值不静默降级，节点记账由 CPU 路径写）。
mylib::result<void> TrainSession::run_forward_node_batched_gpu(std::size_t ni, std::size_t n,
                                                               bool& done) {
    done = false;
    const PlanNode& node = plan_.plan.nodes[ni];
    auto& op = plan_.plan.operators[ni];
    TrainNodeDevice& nd = node_devices_[ni];
    auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get());
    if (gop == nullptr || node.outputs.empty()) {
        return mylib::result<void>::success();
    }
    auto oit = value_idx_.find(node.outputs.begin()->second);
    if (oit == value_idx_.end()) return mylib::result<void>::success();
    const std::size_t oidx = oit->second;

    // 输入：GPU 槽优先（零传输）；否则 CPU 张量由算子 run_gpu_forward 上传一次。
    // 白名单外算子可能读 CPU 镜像：先按需物化（与逐样本同口径）。
    std::vector<gpu::ComputeInput> cis;
    cis.reserve(node.inputs.size());
    for (const auto& entry : node.inputs) {
        auto it = value_idx_.find(entry.second);
        if (it == value_idx_.end()) return mylib::result<void>::success();  // 交 CPU 路径报错
        const std::size_t vi = it->second;
        if (gpu_slots_[vi].has_gpu_buffer()) {
            gpu::ComputeInput ci = gpu::ComputeInput::from_gpu(gpu_slots_[vi], LayoutKind::image);
            if (vi < cpu_ready_.size() && cpu_ready_[vi] && slots_[vi].size() != 0) {
                ci.cpu = slots_[vi];
            }
            cis.push_back(std::move(ci));
        } else {
            if (slots_[vi].size() == 0) return mylib::result<void>::success();
            cis.push_back(gpu::ComputeInput::from_cpu(slots_[vi], LayoutKind::image));
        }
    }
    if (cis.empty()) return mylib::result<void>::success();

    mylib::result<gpu::ComputeOutput> out =
        mylib::result<gpu::ComputeOutput>::failure(mylib::error_code::internal_error, "未执行");
    bool threw = false;
    std::string why;
    open_gpu_command_batch();
    try {
        out = (cis.size() > 1) ? op->forward_multi_device(cis) : op->forward_device(cis[0]);
    } catch (const std::exception& e) {
        threw = true;
        why = std::string("gpu_exception: ") + e.what();
    } catch (...) {
        threw = true;
        why = "gpu_exception: 未知异常";
    }
    if (threw || !out.ok() || (!out.value().has_gpu() && !out.value().has_cpu())) {
        nd.fwd_backend = "cpu";
        nd.fwd_reason = threw ? why
                              : (out.ok() ? std::string("empty_output")
                                          : std::string("batch_gpu_forward_failure: ") +
                                                out.message());
        ++gpu_stats_.fwd_gpu_failed_nodes;
        auto settled = settle_gpu_node_batch(ni, false);
        if (!settled.ok()) return mylib::result<void>::failure(settled.error(), settled.message());
        return mylib::result<void>::success();
    }
    gpu::ComputeOutput& co = out.value();
    if (co.has_gpu()) {
        gpu_slots_[oidx] = co.gpu.share_buffer();
        value_shape_[oidx] = co.gpu.has_shape() ? co.gpu.shape()
                                                : (slots_[oidx].shape().empty()
                                                       ? std::vector<std::size_t>{n}
                                                       : slots_[oidx].shape());
        if (value_shape_[oidx].empty() || value_shape_[oidx][0] != n) {
            // 算子未带 shape：以元素数/批大小退化（不影响内核，只影响反向形状校验）
            const std::size_t ec = co.gpu.element_count();
            if (ec > 0 && ec % n == 0) value_shape_[oidx] = {n, ec / n};
        }
        slots_[oidx] = Tensor();
        cpu_ready_[oidx] = 0;
        nd.fwd_backend = "dx12";
        nd.fwd_reason.clear();
        node_batch_gpu_[ni] = 1;
        ++gpu_stats_.fwd_gpu_nodes;
    } else {
        slots_[oidx] = std::move(co.cpu);
        value_shape_[oidx] = slots_[oidx].shape();
        cpu_ready_[oidx] = 1;
        gpu_slots_[oidx] = gpu::GpuTensor();
        nd.fwd_backend = "cpu";
        nd.fwd_reason = "operator_cpu";
        node_batch_gpu_[ni] = 0;
        ++gpu_stats_.fwd_operator_cpu_nodes;
    }
    auto settled = settle_gpu_node_batch(ni, true);
    if (!settled.ok()) return mylib::result<void>::failure(settled.error(), settled.message());
    done = true;
    return mylib::result<void>::success();
}

// ── 单节点批前向：native 一次整批；fallback 逐样本切片 + 栈回 ────────────────
mylib::result<void> TrainSession::run_forward_node_batched(std::size_t ni, std::size_t n) {
    // T3 起批化允许在 device=RHI 下执行：本驱动按 native/fallback 调算子 CPU 入口
    // （op->forward / forward_multi），GPU 槽在入口与逐节点处已失效（见 forward_batch
    // 的输入段与下方输出段），节点记账在 forward_batch 的 RHI 批化记账段完成。
    // 此处不再有 V3TR1030 拒绝；旧「批前向驱动不得在 device=RHI 下执行」守卫随两道门
    // 解除一并移除（移除前它会让放行后的第一批再次以同码失败）。
    const PlanNode& node = plan_.plan.nodes[ni];
    auto& op = plan_.plan.operators[ni];
    if (!op) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error, err(kErrExecFailed, "节点 " + node.name + " 无算子实例"));
    }
    if (node.outputs.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error, err(kErrExecFailed, "节点 " + node.name + " 无输出端口"));
    }
    auto oit = value_idx_.find(node.outputs.begin()->second);
    if (oit == value_idx_.end()) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            err(kErrExecFailed, "节点 " + node.name + " 的输出值不在 plan.values 中"));
    }
    const std::size_t oidx = oit->second;

    // T5（C2）：device=RHI + 开关开 ⇒ 先尝试 GPU 批前向（整批一次算子调用）；未完成则回落 CPU。
    if (gpu_active_ && batch_gpu_enabled() && node_batch_gpu_.size() == forward_nodes_ &&
        ni < route_dx12_.size() && route_dx12_[ni]) {
        bool done = false;
        auto gr = run_forward_node_batched_gpu(ni, n, done);
        if (!gr.ok()) return gr;
        if (done) return mylib::result<void>::success();
    }

    // CPU 路径取入前：GPU 产出的输入先物化 CPU 镜像（惰性，每槽至多一次）
    if (gpu_active_) {
        for (const auto& entry : node.inputs) {
            auto it = value_idx_.find(entry.second);
            if (it == value_idx_.end()) continue;
            auto m = ensure_cpu_mirror(it->second);
            if (!m.ok()) return m;
        }
    }

    // 取入（与 run_forward_node 同序：map 字典序）
    std::vector<Tensor> in;
    in.reserve(node.inputs.size());
    for (const auto& entry : node.inputs) {
        auto it = value_idx_.find(entry.second);
        if (it == value_idx_.end()) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                err(kErrExecFailed, "节点 " + node.name + " 的输入值未知: " + entry.second));
        }
        in.push_back(slots_[it->second]);
    }
    if (in.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, err(kErrExecFailed, "节点无输入: " + node.name));
    }

    if (node_batch_native_[ni]) {
        // 原生批执行：一次调用拿到 [N,...]
        auto f = (in.size() == 1) ? op->forward(in[0]) : op->forward_multi(in);
        if (!f.ok()) {
            return mylib::result<void>::failure(
                f.error(), err(kErrExecFailed, "节点 [" + node.name + "] 批 forward 失败: " + f.message()));
        }
        slots_[oidx] = std::move(f).value();
        if (gpu_active_) {
            if (oidx < gpu_slots_.size()) gpu_slots_[oidx] = gpu::GpuTensor();
            if (oidx < cpu_ready_.size()) cpu_ready_[oidx] = 1;
            if (oidx < value_shape_.size()) value_shape_[oidx] = slots_[oidx].shape();
            if (node_batch_gpu_.size() == forward_nodes_) node_batch_gpu_[ni] = 0;
            if (batch_gpu_enabled() && node_batch_gpu_.size() == forward_nodes_ &&
                ni < node_devices_.size()) {
                auto& nd = node_devices_[ni];
                if (nd.fwd_backend != "dx12") {
                    if (nd.fwd_backend == "-") {
                        nd.fwd_backend = "cpu";
                        if (nd.fwd_reason.empty()) nd.fwd_reason = "batch_rhi";
                    }
                    ++gpu_stats_.fwd_batch_cpu_nodes;
                }
            }
        }
        return mylib::result<void>::success();
    }

    // 通用回退：逐样本切片 → 单次调用 → 沿 dim0 栈回
    std::vector<Tensor> outs;
    outs.reserve(n);
    for (std::size_t s = 0; s < n; ++s) {
        std::vector<Tensor> sin;
        sin.reserve(in.size());
        for (const auto& t : in) sin.push_back(slice_dim0(t, s, n));
        auto f = (sin.size() == 1) ? op->forward(sin[0]) : op->forward_multi(sin);
        if (!f.ok()) {
            return mylib::result<void>::failure(
                f.error(), err(kErrExecFailed, "节点 [" + node.name + "] 回退 forward 失败（样本 " +
                                                   std::to_string(s) + "）: " + f.message()));
        }
        outs.push_back(std::move(f).value());
    }
    Tensor st = stack_dim0(outs);
    if (st.size() == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            err(kErrExecFailed, "节点 [" + node.name + "] 回退输出栈化失败（各样本输出形状不一致）"));
    }
    slots_[oidx] = std::move(st);
    if (gpu_active_) {
        if (oidx < gpu_slots_.size()) gpu_slots_[oidx] = gpu::GpuTensor();
        if (oidx < cpu_ready_.size()) cpu_ready_[oidx] = 1;
        if (oidx < value_shape_.size()) value_shape_[oidx] = slots_[oidx].shape();
        if (node_batch_gpu_.size() == forward_nodes_) node_batch_gpu_[ni] = 0;
        if (batch_gpu_enabled() && node_batch_gpu_.size() == forward_nodes_ &&
            ni < node_devices_.size()) {
            auto& nd = node_devices_[ni];
            if (nd.fwd_backend != "dx12") {
                if (nd.fwd_backend == "-") {
                    nd.fwd_backend = "cpu";
                    if (nd.fwd_reason.empty()) nd.fwd_reason = "batch_rhi";
                }
                ++gpu_stats_.fwd_batch_cpu_nodes;
            }
        }
    }
    return mylib::result<void>::success();
}

// ── 批反向：与 backward 同序；native 节点一次整批，fallback 节点逐样本回放前向再反向 ──
// 梯度布局口径（A1 的关键不变量）：
//   · 中间值梯度按样本栈化保存（[N,...]，与激活同形）。算子反向需要逐样本 dy，
//     且 conv2d 的 dW 是跨样本累加、累加序与 n 次 N=1 调用完全同序 ⇒ 位级等价。
//   · 参数梯度（Parameter::grad）由算子内部跨样本累加，本类不额外求和。
//   · 值梯度槽容量在批化时按 n 放大（见 set_batch_grad_capacity）。
mylib::result<void> TrainSession::backward_batched() {
    const ExecPlan& p = plan_.plan;
    const std::size_t n = batch_n_;
    const int hint = intraop_hint_threads();
    // RHI 下批化的反向记账（T3 非静默纪律）：重置口径与 backward() 的逐反向重置一致；
    // 实际执行的节点在循环内记 backend=cpu、reason=batch_rhi 并计入 bwd_batch_cpu_nodes。
    // 批反向不接 GPU 常驻入口：参数梯度由算子 CPU 反向直接写 Parameter::grad，
    // flush_param_grads_to_parameters（GPU pending 读回）在批化路径不会被调用。
    if (gpu_active_) {
        gpu_stats_.bwd_gpu_nodes = 0;
        gpu_stats_.bwd_gpu_multi_nodes = 0;
        gpu_stats_.bwd_cpu_nodes = 0;
        gpu_stats_.bwd_no_gpu_impl_nodes = 0;
        gpu_stats_.bwd_plan_cpu_nodes = 0;
        gpu_stats_.bwd_fwd_cpu_nodes = 0;
        gpu_stats_.bwd_gpu_failed_nodes = 0;
        gpu_stats_.bwd_sync_failed_nodes = 0;
        gpu_stats_.gpu_grad_add_gpu_calls = 0;
        gpu_stats_.gpu_grad_downloads = 0;
        gpu_stats_.gpu_grad_uploads = 0;
        gpu_stats_.param_flush_calls = 0;
        gpu_stats_.bwd_batch_cpu_nodes = 0;
        for (auto& nd : node_devices_) {
            nd.bwd_backend = "-";
            nd.bwd_reason.clear();
        }
    }
    for (const auto& node_name : p.backward_order) {
        auto nit = node_idx_.find(node_name);
        if (nit == node_idx_.end()) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                err(kErrExecFailed, "反向序节点不在计划中: " + node_name));
        }
        const std::size_t ni = nit->second;
        const PlanNode& node = p.nodes[ni];
        if (node.outputs.empty()) continue;
        auto oit = value_idx_.find(node.outputs.begin()->second);
        if (oit == value_idx_.end()) continue;
        const std::size_t oidx = oit->second;
        // T5（C2）：GPU 权威梯度不写 vgrad_size_，有无梯度贡献要同时看两个权威位
        const bool has_out_grad =
            (oidx < gpu_grad_ready_.size() && gpu_grad_ready_[oidx] != 0) ||
            vgrad_size_[oidx] > 0;
        if (!has_out_grad) continue;   // 无梯度贡献 ⇒ 跳过
        if (ni >= p.operators.size() || !p.operators[ni]) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                err(kErrExecFailed, "反向节点 " + node.name + " 无算子实例（反向）"));
        }
        auto& op = p.operators[ni];
        const std::size_t ov = grad_slot_of_value_[oidx];
        if (ov == kNoGradSlot) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                err(kErrExecFailed, "值 " + node.outputs.begin()->second + " 无 plan.memory 梯度槽"));
        }
        const TrainGradSlot& gv = grad_slots_[ov];
        const float* obuf = gv.dynamic
                                ? (dyn_grads_[ov].empty() ? nullptr : dyn_grads_[ov].data())
                                : (grad_arena_.empty() ? nullptr : grad_arena_.data() + gv.offset);
        if (obuf == nullptr &&
            !(gpu_active_ && oidx < gpu_grad_ready_.size() && gpu_grad_ready_[oidx] != 0)) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                err(kErrExecFailed, "值 " + node.outputs.begin()->second + " 的梯度槽缓冲为空"));
        }
        const std::size_t out_count = vgrad_size_[oidx];
        // 输出梯度形状：批化时是 [N, 逐样本形状]
        std::vector<std::size_t> out_shape = slots_[oidx].shape();
        if (out_shape.empty() || out_count % n != 0) {
            out_shape = {out_count};
        }
        // T5（C2）：本节点前向由 GPU 完成 ⇒ 批反向也走 GPU（整批 B=n 的张量反向；输入
        // 梯度在 GPU 侧累加，参数梯度挂 pending 到反向末尾统一 flush）。GPU 反向失败则
        // 清 pending 并回落 CPU 路径（回放前向重建 CPU 反向缓存，不静默降级）。
        // T1 修复轮：节点插桩前移到 GPU 反向块之前，使 GPU 反向内核与该节点命令批
        // close 一并计入节点 wall；grad_bytes 计数声明同步前移。MYLIB_V3_PROFILE=0 时
        // 三个宏展开为空，行为与改前逐位一致。
        V3TPROF_NODE_DECL(bwd_node, "backward", static_cast<int>(ni), node.name.c_str());
        V3TPROF_GRAD_BYTES_DECL(bwd_grad_bytes);
        bool gpu_bwd_done = false;
        const bool node_was_gpu = gpu_active_ && ni < node_batch_gpu_.size() &&
                                  node_batch_gpu_[ni] != 0;
        if (node_was_gpu) {
            auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get());
            if (gop != nullptr) {
                auto gout = fetch_gpu_value_grad(oidx);
                if (gout.ok()) {
                    open_gpu_command_batch();
                    mylib::result<std::vector<gpu::GpuTensor>> multi_r =
                        mylib::result<std::vector<gpu::GpuTensor>>::failure(
                            mylib::error_code::internal_error, "未执行");
                    mylib::result<gpu::GpuTensor> single_r =
                        mylib::result<gpu::GpuTensor>::failure(
                            mylib::error_code::internal_error, "未执行");
                    bool threw = false;
                    std::string why;
                    bool ok = false;
                    try {
                        if (node.inputs.size() == 1) {
                            single_r = gop->backward_gpu_tensor(gout.value());
                            ok = single_r.ok();
                            if (!ok) why = single_r.message();
                        } else {
                            multi_r = gop->backward_gpu_multi_tensor(gout.value());
                            ok = multi_r.ok();
                            if (!ok) why = multi_r.message();
                        }
                    } catch (const std::exception& e) {
                        threw = true;
                        why = std::string("gpu_backward_exception: ") + e.what();
                    } catch (...) {
                        threw = true;
                        why = "gpu_backward_exception: 未知异常";
                    }
                    if (threw) ok = false;
                    if (ok) {
                        std::vector<gpu::GpuTensor> gouts;
                        if (node.inputs.size() == 1) {
                            gouts.push_back(std::move(single_r).value());
                        } else {
                            gouts = std::move(multi_r).value();
                        }
                        if (gouts.size() != node.inputs.size()) {
                            gop->clear_pending_param_grads();
                            node_devices_[ni].bwd_backend = "cpu";
                            node_devices_[ni].bwd_reason =
                                "batch_gpu_backward_bad_output_count";
                            ++gpu_stats_.bwd_gpu_failed_nodes;
                        } else {
                            // GPU 成功路径：输入梯度在 gouts 中，按 GpuTensor 字节数计入
                            // grad_bytes（此时 gin 为空，末尾对 gin 的累加不会重复计数）。
                            V3TPROF_GRAD_BYTES_ADD_GPU_TENSORS(bwd_grad_bytes, gouts);
                            std::size_t k = 0;
                            bool acc_ok = true;
                            std::string acc_msg;
                            for (const auto& entry : node.inputs) {
                                auto iit = value_idx_.find(entry.second);
                                if (iit == value_idx_.end() ||
                                    std::find(p.input_values.begin(), p.input_values.end(),
                                              entry.second) != p.input_values.end()) {
                                    ++k;
                                    continue;
                                }
                                auto ar = accumulate_gpu_grad(iit->second, gouts[k]);
                                if (!ar.ok()) {
                                    acc_ok = false;
                                    acc_msg = ar.message();
                                    break;
                                }
                                ++k;
                            }
                            if (!acc_ok) {
                                gop->clear_pending_param_grads();
                                (void)close_gpu_command_batch();
                                V3TPROF_NODE_END(bwd_node, 1, 1, bwd_grad_bytes);
                                return mylib::result<void>::failure(
                                    mylib::error_code::internal_error,
                                    err(kErrExecFailed,
                                        "节点 [" + node.name + "] GPU 输入梯度累加失败: " +
                                            acc_msg));
                            }
                            node_devices_[ni].bwd_backend = "dx12";
                            node_devices_[ni].bwd_reason.clear();
                            if (node.inputs.size() == 1) {
                                ++gpu_stats_.bwd_gpu_nodes;
                            } else {
                                ++gpu_stats_.bwd_gpu_multi_nodes;
                            }
                            gpu_bwd_done = true;
                        }
                    } else {
                        gop->clear_pending_param_grads();
                        diagnostics::note_gpu_fallback(node.name.c_str(),
                                                       "batch backward_gpu_tensor 失败 → CPU 回退",
                                                       why);
                        node_devices_[ni].bwd_backend = "cpu";
                        node_devices_[ni].bwd_reason = "batch_gpu_backward_failure: " + why;
                        ++gpu_stats_.bwd_gpu_failed_nodes;
                    }
                    auto closed = close_gpu_command_batch();
                    if (!closed.ok()) {
                        finish_gpu_pending(false, false);
                        V3TPROF_NODE_END(bwd_node, 1, 1, bwd_grad_bytes);
                        return mylib::result<void>::failure(closed.error(), closed.message());
                    }
                } else {
                    node_devices_[ni].bwd_backend = "cpu";
                    node_devices_[ni].bwd_reason = "batch_gpu_grad_unavailable: " + gout.message();
                    ++gpu_stats_.bwd_gpu_failed_nodes;
                }
            }
        }
        std::vector<Tensor> gin;
        if (!gpu_bwd_done) {
            // CPU 批反向记账（T3 非静默纪律）：只有确实走 CPU 的节点才计 batch_cpu。
            if (gpu_active_ && ni < node_devices_.size()) {
                node_devices_[ni].bwd_backend = "cpu";
                node_devices_[ni].bwd_reason = "batch_rhi";
                ++gpu_stats_.bwd_batch_cpu_nodes;
            }
            // GPU 权威输出梯度 → CPU 消费者：下载一次并物化到 CPU 梯度槽（权威位切换）。
            if (gpu_active_ && oidx < gpu_grad_ready_.size() && gpu_grad_ready_[oidx]) {
                auto cg = fetch_cpu_value_grad(oidx);
                if (!cg.ok()) {
                    V3TPROF_NODE_END(bwd_node, 1, 1, bwd_grad_bytes);
                    return mylib::result<void>::failure(cg.error(), cg.message());
                }
                if (!set_value_grad_copy(oidx, cg.value().data(), cg.value().size())) {
                    V3TPROF_NODE_END(bwd_node, 1, 1, bwd_grad_bytes);
                    return mylib::result<void>::failure(
                        mylib::error_code::internal_error,
                        err(kErrExecFailed, "值 " + node.outputs.begin()->second +
                                                " 的 CPU 梯度物化失败"));
                }
                if (oidx < value_grad_shape_.size()) value_grad_shape_[oidx] = cg.value().shape();
                gpu_grads_[oidx] = gpu::GpuTensor();
                gpu_grad_ready_[oidx] = 0;
                gpu_grad_size_[oidx] = 0;
                {
                    // 动态槽可能因物化重新分配：刷新梯度槽裸指针，后续 CPU 反向按新地址读
                    const TrainGradSlot& gv2 = grad_slots_[ov];
                    obuf = gv2.dynamic
                               ? (dyn_grads_[ov].empty() ? nullptr : dyn_grads_[ov].data())
                               : (grad_arena_.empty() ? nullptr
                                                      : grad_arena_.data() + gv2.offset);
                }
            }
            // GPU 产出的输入先物化 CPU 镜像（回放/原生 CPU 反向取输入用）
            if (gpu_active_) {
                for (const auto& entry : node.inputs) {
                    auto it = value_idx_.find(entry.second);
                    if (it == value_idx_.end()) continue;
                    auto m = ensure_cpu_mirror(it->second);
                    if (!m.ok()) {
                        V3TPROF_NODE_END(bwd_node, 1, 1, bwd_grad_bytes);
                        return m;
                    }
                }
            }
        {
            const core::intraop_subtask_scope intraop_hint(hint);
            if (node_batch_native_[ni] && !node_was_gpu) {
                // 原生批反向：一次调用，算子内部逐样本累加参数梯度
                Tensor gout(out_shape, std::vector<float>(obuf, obuf + out_count));
                if (node.inputs.size() == 1) {
                    auto r = op->backward(gout);
                    if (!r.ok()) {
                        V3TPROF_NODE_END(bwd_node, 1, 1, bwd_grad_bytes);
                        return mylib::result<void>::failure(
                            r.error(), err(kErrExecFailed, "节点 [" + node.name + "] 批 backward 失败: " + r.message()));
                    }
                    gin.push_back(std::move(r).value());
                } else {
                    auto r = op->backward_multi(gout);
                    if (!r.ok()) {
                        V3TPROF_NODE_END(bwd_node, 1, 1, bwd_grad_bytes);
                        return mylib::result<void>::failure(
                            r.error(), err(kErrExecFailed, "节点 [" + node.name + "] 批 backward_multi 失败: " + r.message()));
                    }
                    gin = std::move(r).value();
                }
            } else {
                // 通用回退：逐样本「回放本节点前向 → 反向」。回放前向会重建算子 cached_*
                // 并把状态推到「该样本」，这正是算子 backward 需要的前置条件。
                // 回放会重复 BN 的 running EMA ⇒ 整段回放窗口前后快照/还原，净增 0 次。
                snapshot_bns(ni);
                const std::size_t per = out_count / n;
                std::vector<std::vector<Tensor>> per_gin;
                per_gin.reserve(n);
                std::size_t grad_off = 0;   // 整批梯度里该样本那一段的起始元素偏移
                for (std::size_t s = 0; s < n; ++s) {
                    // 该样本的输入激活（前向时留在 slots_ 里，按样本切片）
                    std::vector<Tensor> sin;
                    sin.reserve(node.inputs.size());
                    for (const auto& entry : node.inputs) {
                        auto it = value_idx_.find(entry.second);
                        if (it == value_idx_.end()) {
                            V3TPROF_NODE_END(bwd_node, 1, 1, bwd_grad_bytes);
                            return mylib::result<void>::failure(
                                mylib::error_code::invalid_argument,
                                err(kErrExecFailed, "节点 " + node.name + " 的输入值未知: " + entry.second));
                        }
                        sin.push_back(slice_dim0(slots_[it->second], s, n));
                    }
                    auto rf = (sin.size() == 1) ? op->forward(sin[0]) : op->forward_multi(sin);
                    if (!rf.ok()) {
                        V3TPROF_NODE_END(bwd_node, 1, 1, bwd_grad_bytes);
                        return mylib::result<void>::failure(
                            rf.error(), err(kErrExecFailed, "节点 [" + node.name + "] 回放前向失败（样本 " +
                                                               std::to_string(s) + "）: " + rf.message()));
                    }
                    // 该样本梯度的形状必须取「回放前向的实际输出」，不能用整批形状切：
                    // 算子的反向缓存只对应最近一次（单样本）前向，形状不符会越界。
                    const std::size_t per_s = rf.value().size();
                    if (grad_off + per_s > out_count) {
                        restore_bns(ni);
                        V3TPROF_NODE_END(bwd_node, 1, 1, bwd_grad_bytes);
                        return mylib::result<void>::failure(
                            mylib::error_code::internal_error,
                            err(kErrExecFailed, "节点 [" + node.name + "] 逐样本梯度超出整批梯度长度（样本 " +
                                                    std::to_string(s) + "）"));
                    }
                    Tensor gs(rf.value().shape(),
                              std::vector<float>(obuf + grad_off, obuf + grad_off + per_s));
                    grad_off += per_s;
                    if (node.inputs.size() == 1) {
                        auto r = op->backward(gs);
                        if (!r.ok()) {
                            restore_bns(ni);
                            V3TPROF_NODE_END(bwd_node, 1, 1, bwd_grad_bytes);
                            return mylib::result<void>::failure(
                                r.error(), err(kErrExecFailed, "节点 [" + node.name + "] 回退 backward 失败（样本 " +
                                                                   std::to_string(s) + "）: " + r.message()));
                        }
                        per_gin.push_back({std::move(r).value()});
                    } else {
                        auto r = op->backward_multi(gs);
                        if (!r.ok()) {
                            restore_bns(ni);
                            V3TPROF_NODE_END(bwd_node, 1, 1, bwd_grad_bytes);
                            return mylib::result<void>::failure(
                                r.error(), err(kErrExecFailed, "节点 [" + node.name + "] 回退 backward_multi 失败（样本 " +
                                                                   std::to_string(s) + "）: " + r.message()));
                        }
                        per_gin.push_back(std::move(r).value());
                    }
                }
                (void)per;
                restore_bns(ni);   // 净增 0 次 EMA：统计与计数回到回放前
                // 逐端口把 n 份样本梯度沿 dim0 栈回，得到该输入的批梯度
                gin.resize(node.inputs.size());
                for (std::size_t k = 0; k < node.inputs.size(); ++k) {
                    std::vector<Tensor> parts;
                    parts.reserve(n);
                    for (std::size_t s = 0; s < n; ++s) {
                        if (k < per_gin[s].size()) parts.push_back(per_gin[s][k]);
                    }
                    gin[k] = stack_dim0(parts);
                    if (gin[k].size() == 0) {
                        V3TPROF_NODE_END(bwd_node, 1, 1, bwd_grad_bytes);
                        return mylib::result<void>::failure(
                            mylib::error_code::internal_error,
                            err(kErrExecFailed, "节点 [" + node.name + "] 输入梯度栈化失败（端口 " +
                                                    std::to_string(k) + "）"));
                    }
                }
            }
        }
        if (node.inputs.size() > 1 && gin.size() != node.inputs.size()) {
            V3TPROF_NODE_END(bwd_node, 1, 1, bwd_grad_bytes);
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                err(kErrExecFailed, "节点 [" + node.name + "] 输入梯度数 " + std::to_string(gin.size()) +
                                        " != 输入端口数 " + std::to_string(node.inputs.size())));
        }
        // 输入梯度按端口序加回（map 字典序 = 前向取入序），写回 plan.memory 梯度槽。
        // 图输入的梯度无人消费（它就是数据集图像），且其计划梯度槽按 N=1 定容；批化时
        // 栈化梯度是 n 倍大小，写进去会越界。故图输入端口直接跳过——这不改变任何被消费
        // 的梯度，逐样本路径下同样成立（那里 n=1，本来也只是白写一份没人读的缓冲）。
        std::size_t k = 0;
        for (const auto& entry : node.inputs) {
            const bool is_graph_input =
                std::find(p.input_values.begin(), p.input_values.end(), entry.second) !=
                p.input_values.end();
            if (is_graph_input) {
                ++k;
                continue;
            }
            auto iit = value_idx_.find(entry.second);
            if (iit == value_idx_.end()) {
                ++k;
                continue;
            }
            const auto& gvals = gin[k].values();
            if (!add_value_grad(iit->second, gvals.data(), gvals.size())) {
                V3TPROF_NODE_END(bwd_node, 1, 1, bwd_grad_bytes);
                return mylib::result<void>::failure(
                    mylib::error_code::internal_error,
                    err(kErrExecFailed, "值 " + entry.second +
                                            " 无 plan.memory 梯度槽（或超过槽字节数）"));
            }
            ++k;
        }
        }
        V3TPROF_GRAD_BYTES_ADD(bwd_grad_bytes, gin);
        V3TPROF_NODE_END(bwd_node, 1, 1, bwd_grad_bytes);
    }

    // T5（C2）：批反向末尾统一 flush GPU 参数梯度 pending（一次 multi 下载 + 累加到
    // Parameter::grad；语义与逐样本 backward_gpu_resident 的收口一致）。
    if (gpu_active_ && node_batch_gpu_.size() == forward_nodes_) {
        bool any_gpu = false;
        for (char c : node_batch_gpu_) {
            if (c) {
                any_gpu = true;
                break;
            }
        }
        if (any_gpu) {
            auto closed = close_gpu_command_batch();
            if (!closed.ok()) {
                finish_gpu_pending(false, false);
                return mylib::result<void>::failure(closed.error(), closed.message());
            }
            if (gpu_grad_epilogue_enabled()) {
                finish_gpu_pending(true, true);
            } else {
                // 归因对照（MYLIB_V3_TRAIN_GRAD_EPILOGUE=0）：逐算子 flush
                for (std::size_t i = 0; i < forward_nodes_ && i < node_devices_.size(); ++i) {
                    if (node_devices_[i].fwd_backend != "dx12") continue;
                    if (i >= p.operators.size() || !p.operators[i]) continue;
                    auto* g = dynamic_cast<gpu::GpuOperator*>(p.operators[i].get());
                    if (g == nullptr) continue;
                    g->flush_param_grads_to_parameters();
                    ++gpu_stats_.param_flush_calls;
                }
            }
        }
    }

    // 值梯度快照（批化时按栈化梯度记录，元素数为 n × 逐样本；GPU 权威的值不下载）
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        if (vgrad_size_[i] == 0) continue;
        if (gpu_active_ && i < gpu_grad_ready_.size() && gpu_grad_ready_[i]) continue;
        const std::size_t view = grad_slot_of_value_[i];
        if (view == kNoGradSlot) continue;
        const TrainGradSlot& gv = grad_slots_[view];
        const float* buf = gv.dynamic
                               ? (dyn_grads_[view].empty() ? nullptr : dyn_grads_[view].data())
                               : (grad_arena_.empty() ? nullptr : grad_arena_.data() + gv.offset);
        if (buf == nullptr) continue;
        // T10：快照缺省保持开（value_grads() 测试依赖）；MYLIB_V3_TRAIN_LAST_VALUE_GRADS=0 跳过拷贝
        if (!last_value_grads_enabled()) {
            if (copy_stats_enabled()) {
                t10_copy_stats().snapshot_skipped_bytes += vgrad_size_[i] * sizeof(float);
            }
            continue;
        }
        if (copy_stats_enabled()) {
            t10_copy_stats().snapshot_bytes += vgrad_size_[i] * sizeof(float);
        }
        last_value_grads_["grad/" + p.values[i].name] =
            std::vector<float>(buf, buf + vgrad_size_[i]);
    }

    forward_done_ = false;
    ++steps_;
    note_gpu_transfers();
    return mylib::result<void>::success();
}

// ══════════════════════════════════════════════════════════════════════════════
// T8-3：GPU 常驻反向（前向输出与梯度都留在 GPU；不在每节点边界物化）
// ══════════════════════════════════════════════════════════════════════════════
// 与 v1 runtime::TensorRouter 同形制（v3 自建，不改 v1）：
//   · 某 value 的梯度有两个权威位：gpu_grad_ready_（gpu_grads_ 持 GPU 缓冲）与
//     cpu_grad_ready_（plan.memory 梯度槽持 CPU 数据）。同一时刻至多一个权威位为真，
//     切换时另一侧失效（防 v1 的 X1 旧值优先问题在 v3 重演）。
//   · GPU 反向节点成功 ⇒ 输入梯度走 accumulate_gpu_grad（GPU 侧 add_gpu 累加）；
//   · CPU 反向节点（计划 CPU / 前向算子内回退 / GPU 反向失败回退）的结果走
//     accumulate_cpu_grad：上游已有 GPU 权威则上传并在 GPU 侧合并，否则写 CPU 梯度槽；
//   · 只在真边界搬运：GPU 反向节点需要 CPU 权威的输入梯度时上传一次；CPU 反向节点
//     需要 GPU 权威的输出梯度时下载一次；loss/optimizer 读参数梯度由末尾 flush 完成。
// 参数梯度：GPU 反向把 dW/db 写 GPU pending，本轮反向末尾统一 flush_param_grads_to_parameters
// 读回并累加到 Parameter::grad（逐算子一次，不在节点之间 flush，避免拆批/多 fence）。

void TrainSession::invalidate_cpu_value_grad(std::size_t value_index) {
    if (value_index < cpu_grad_ready_.size()) cpu_grad_ready_[value_index] = 0;
    if (value_index < vgrad_size_.size()) vgrad_size_[value_index] = 0;
}

std::vector<std::size_t> TrainSession::value_grad_shape(std::size_t value_index) const {
    if (value_index < value_shape_.size() && !value_shape_[value_index].empty()) {
        return value_shape_[value_index];
    }
    if (value_index < value_grad_shape_.size() && !value_grad_shape_[value_index].empty()) {
        return value_grad_shape_[value_index];
    }
    std::size_t cnt = 0;
    if (value_index < gpu_grad_size_.size() && gpu_grad_size_[value_index] > 0) {
        cnt = gpu_grad_size_[value_index];
    } else if (value_index < vgrad_size_.size()) {
        cnt = vgrad_size_[value_index];
    }
    return {cnt};
}

mylib::result<gpu::GpuTensor> TrainSession::upload_grad(const float* data, std::size_t count,
                                                        const std::vector<std::size_t>& shape) {
    auto& ctx = compute::compute_context::instance();
    gpu::GpuTensor g;
    // T13：梯度缓冲存储精度跟随当前链（active_dtype）。OFF 轨（autocast=0）恒 fp32，
    // 与改前逐位一致；路线 A ON 轨为 fp16（packed），upload 边界自动从 CPU fp32 转换，
    // 与算子反向的 dtype 锚（前向输入缓存）一致，避免 upload_grad 硬编码 fp32 触发
    // dtype 守卫失败/节点回退。
    if (!ctx.allocate_gpu_tensor(g, count, LayoutKind::image, ctx.active_dtype())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "梯度上传分配失败: " + ctx.last_error());
    }
    if (count > 0 && data != nullptr) {
        std::vector<float> host(data, data + count);
        g.set_host(host, LayoutKind::image);
    }
    g.set_shape(shape.empty() ? std::vector<std::size_t>{count} : shape);
    if (!ctx.upload_to_gpu(g)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "梯度上传失败: " + ctx.last_error());
    }
    ++gpu_stats_.gpu_grad_uploads;
    note_gpu_transfers();
    return mylib::result<gpu::GpuTensor>::success(std::move(g));
}

bool TrainSession::set_value_grad_copy(std::size_t value_index, const float* data,
                                       std::size_t count) {
    const std::size_t view = grad_slot_of_value_[value_index];
    if (view == kNoGradSlot) return false;
    if (count > grad_slot_capacity(view)) {
        if (!grad_slots_[view].dynamic) return false;
        dyn_grads_[view].assign(count, 0.0f);
    }
    float* dst = grad_slot_buffer(view);
    if (dst == nullptr && count != 0) return false;
    if (count > 0 && data != nullptr) std::memcpy(dst, data, count * sizeof(float));
    vgrad_size_[value_index] = count;
    if (value_index < cpu_grad_ready_.size()) cpu_grad_ready_[value_index] = 1;
    return true;
}

mylib::result<void> TrainSession::accumulate_gpu_grad(std::size_t value_index,
                                                      const gpu::GpuTensor& part) {
    if (value_index >= gpu_grads_.size()) {
        return mylib::result<void>::failure(mylib::error_code::internal_error,
                                            "梯度目标 value 下标越界");
    }
    gpu::GpuTensor p = part.share_buffer();
    if (!p.has_shape()) p.set_shape(value_grad_shape(value_index));
    // CPU 权威 → 上传后与本次 GPU 梯度合并（一次性切换权威位）
    if (!gpu_grad_ready_[value_index] && cpu_grad_ready_[value_index] &&
        vgrad_size_[value_index] > 0) {
        const std::size_t view = grad_slot_of_value_[value_index];
        const float* buf = grad_slot_buffer(view);
        if (buf == nullptr) {
            return mylib::result<void>::failure(mylib::error_code::internal_error,
                                                "CPU 梯度槽缓冲为空（切换 GPU 权威失败）");
        }
        auto up = upload_grad(buf, vgrad_size_[value_index], value_grad_shape(value_index));
        if (!up.ok()) return mylib::result<void>::failure(up.error(), up.message());
        auto sum = operators::ElementwiseAddOperator::add_gpu(up.value(), p);
        if (!sum.ok()) {
            return mylib::result<void>::failure(
                sum.error(), "GPU 梯度累加失败（CPU→GPU 合并）: " + sum.message());
        }
        ++gpu_stats_.gpu_grad_add_gpu_calls;
        gpu_grads_[value_index] = std::move(sum).value();
        gpu_grad_size_[value_index] = gpu_grads_[value_index].element_count();
        gpu_grad_ready_[value_index] = 1;
        invalidate_cpu_value_grad(value_index);
        note_gpu_transfers();
        return mylib::result<void>::success();
    }
    if (gpu_grad_ready_[value_index]) {
        auto sum = operators::ElementwiseAddOperator::add_gpu(gpu_grads_[value_index], p);
        if (!sum.ok()) {
            return mylib::result<void>::failure(
                sum.error(), "GPU 梯度累加失败: " + sum.message());
        }
        ++gpu_stats_.gpu_grad_add_gpu_calls;
        gpu_grads_[value_index] = std::move(sum).value();
        gpu_grad_size_[value_index] = gpu_grads_[value_index].element_count();
        return mylib::result<void>::success();
    }
    // 首次写入：GPU 权威
    gpu_grads_[value_index] = std::move(p);
    gpu_grad_size_[value_index] = gpu_grads_[value_index].element_count();
    gpu_grad_ready_[value_index] = 1;
    return mylib::result<void>::success();
}

mylib::result<void> TrainSession::accumulate_cpu_grad(std::size_t value_index,
                                                      const Tensor& part) {
    if (value_index >= cpu_grad_ready_.size()) {
        return mylib::result<void>::failure(mylib::error_code::internal_error,
                                            "梯度目标 value 下标越界");
    }
    if (gpu_grad_ready_[value_index]) {
        // 上游已有 GPU 权威：把 CPU 梯度上传并在 GPU 侧合并，保持权威位唯一
        auto up = upload_grad(part.data(), part.size(), part.shape());
        if (!up.ok()) return mylib::result<void>::failure(up.error(), up.message());
        gpu::GpuTensor p = up.value();
        if (!p.has_shape()) p.set_shape(part.shape());
        auto sum = operators::ElementwiseAddOperator::add_gpu(gpu_grads_[value_index], p);
        if (!sum.ok()) {
            return mylib::result<void>::failure(
                sum.error(), "GPU 梯度累加失败（CPU 结果合并）: " + sum.message());
        }
        ++gpu_stats_.gpu_grad_add_gpu_calls;
        gpu_grads_[value_index] = std::move(sum).value();
        gpu_grad_size_[value_index] = gpu_grads_[value_index].element_count();
        return mylib::result<void>::success();
    }
    if (!add_value_grad(value_index, part.data(), part.size())) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            "值梯度写回失败（无 plan.memory 梯度槽或超过槽字节数）");
    }
    if (value_index < value_grad_shape_.size()) value_grad_shape_[value_index] = part.shape();
    cpu_grad_ready_[value_index] = 1;
    return mylib::result<void>::success();
}

mylib::result<gpu::GpuTensor> TrainSession::fetch_gpu_value_grad(std::size_t value_index) {
    if (value_index < gpu_grad_ready_.size() && gpu_grad_ready_[value_index] &&
        gpu_grads_[value_index].has_gpu_buffer()) {
        return mylib::result<gpu::GpuTensor>::success(gpu_grads_[value_index].share_buffer());
    }
    if (value_index < cpu_grad_ready_.size() && cpu_grad_ready_[value_index] &&
        vgrad_size_[value_index] > 0) {
        const std::size_t view = grad_slot_of_value_[value_index];
        const float* buf = grad_slot_buffer(view);
        if (buf == nullptr) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "CPU 梯度槽缓冲为空（上传 GPU 失败）");
        }
        auto up = upload_grad(buf, vgrad_size_[value_index], value_grad_shape(value_index));
        if (!up.ok()) {
            return mylib::result<gpu::GpuTensor>::failure(up.error(), up.message());
        }
        gpu_grads_[value_index] = up.value().share_buffer();
        gpu_grad_size_[value_index] = gpu_grads_[value_index].element_count();
        gpu_grad_ready_[value_index] = 1;
        invalidate_cpu_value_grad(value_index);
        return mylib::result<gpu::GpuTensor>::success(gpu_grads_[value_index].share_buffer());
    }
    return mylib::result<gpu::GpuTensor>::failure(
        mylib::error_code::internal_error, "该 value 无可用梯度（GPU/CPU 两侧均空）");
}

mylib::result<Tensor> TrainSession::fetch_cpu_value_grad(std::size_t value_index) {
    if (value_index < cpu_grad_ready_.size() && cpu_grad_ready_[value_index] &&
        vgrad_size_[value_index] > 0) {
        const std::size_t view = grad_slot_of_value_[value_index];
        const float* buf = grad_slot_buffer(view);
        if (buf == nullptr) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::internal_error, "CPU 梯度槽缓冲为空");
        }
        const auto shape = value_grad_shape(value_index);
        return mylib::result<Tensor>::success(
            Tensor(shape, std::vector<float>(buf, buf + vgrad_size_[value_index])));
    }
    if (value_index < gpu_grad_ready_.size() && gpu_grad_ready_[value_index] &&
        gpu_grads_[value_index].has_gpu_buffer()) {
        auto& ctx = compute::compute_context::instance();
        gpu::GpuTensor copy = gpu_grads_[value_index].share_buffer();
        if (materialize_direct_enabled()) {
            // T10：直写目标 Tensor，不再经 copy.host_data() 中间镜像二次拷贝
            const std::size_t n = copy.element_count();
            std::vector<std::size_t> shape = value_grad_shape(value_index);
            std::size_t expected = 1;
            for (std::size_t d : shape) expected *= d;
            if (shape.empty() || expected != n) shape = {n};
            Tensor t(shape);
            if (!ctx.download_from_gpu_into(copy, t.data(), t.size())) {
                return mylib::result<Tensor>::failure(
                    mylib::error_code::internal_error,
                    "GPU 梯度下载失败: " + ctx.last_error());
            }
            ++gpu_stats_.materialize_direct_calls;
            gpu_stats_.materialize_direct_bytes +=
                static_cast<std::uint64_t>(n) * sizeof(float);
            ++gpu_stats_.gpu_grad_downloads;
            note_gpu_transfers();
            return mylib::result<Tensor>::success(std::move(t));
        }
        if (!ctx.download_from_gpu(copy)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::internal_error, "GPU 梯度下载失败: " + ctx.last_error());
        }
        ++gpu_stats_.gpu_grad_downloads;
        note_gpu_transfers();
        const std::vector<float>& host = copy.host_data();
        std::vector<std::size_t> shape = value_grad_shape(value_index);
        std::size_t expected = 1;
        for (std::size_t d : shape) expected *= d;
        if (shape.empty() || expected != host.size()) shape = {host.size()};
        ++gpu_stats_.materialize_legacy_calls;
        gpu_stats_.materialize_copy_bytes +=
            static_cast<std::uint64_t>(host.size()) * sizeof(float);
        return mylib::result<Tensor>::success(Tensor(shape, host));
    }
    return mylib::result<Tensor>::failure(
        mylib::error_code::internal_error, "该 value 无可用梯度（GPU/CPU 两侧均空）");
}

// ── T5 命令批：开批 / 关批 / 节点收口 / 批尾合并读回 ────────────────────────
// v1 DAGTrainer 三段式在 v3 逐样本 GPU 档的落地（CPU 设备下全部 no-op）：
//   Compute 段（批内）只录 GPU→GPU 计算；批内任何 download_from_gpu 会先 flush 拆批
//   （compute_context.h 的门禁），此处不在批内主动排下载——BN 的 running 统计与参数
//   梯度都挂到批尾的合并读回。合并读回把每算子一次的三段 fence 收成全网一次 multi
//   下载（fence 3N→3），下载后 finish 再统一累加/EMA，数值与逐算子 flush 逐位相同。
// 结构决定：批只开在「单个节点的一次 forward/backward」内（settle_gpu_node_batch），
// 不跨节点——跨节点的整段录制会让 v3 逐算子新分配的中间缓冲直到批尾都不能回池
// （compute_shader.h：批内快照保活不回池），实测离态前向反而变慢约 2 倍（T5 A/B 记录）。
void TrainSession::open_gpu_command_batch() {
    if (!gpu_active_ || !gpu_cmd_batch_enabled()) return;
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) return;
    auto* disp = ctx.dispatcher();
    if (disp == nullptr) return;
    if (!disp->is_batching()) disp->begin_batch();
}

mylib::result<void> TrainSession::close_gpu_command_batch() {
    if (!gpu_active_ || !gpu_cmd_batch_enabled()) return mylib::result<void>::success();
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) return mylib::result<void>::success();
    auto* disp = ctx.dispatcher();
    if (disp == nullptr || !disp->is_batching()) return mylib::result<void>::success();
    auto r = disp->end_batch_submit();
    if (!r.success) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            err(kErrExecFailed, "命令批提交失败: " + r.error_message));
    }
    ++gpu_stats_.command_batch_submits;
    return mylib::result<void>::success();
}

void TrainSession::finish_gpu_pending(bool apply, bool count_param_flush) {
    if (!gpu_active_) return;
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) return;
    std::vector<gpu::GpuOperator*> gops;
    std::vector<gpu::GpuTensor*> pending;
    for (std::size_t i = 0; i < forward_nodes_ && i < node_devices_.size(); ++i) {
        if (node_devices_[i].fwd_backend != "dx12") continue;
        if (i >= plan_.plan.operators.size() || !plan_.plan.operators[i]) continue;
        auto* gop = dynamic_cast<gpu::GpuOperator*>(plan_.plan.operators[i].get());
        if (gop == nullptr) continue;
        gops.push_back(gop);
        gop->collect_pending_param_grads(pending);
        if (count_param_flush) ++gpu_stats_.param_flush_calls;
    }
    bool ok = true;
    if (apply && !pending.empty()) {
        ok = ctx.download_from_gpu_multi_ptrs(pending);
        ++gpu_stats_.param_readback_batches;
        if (!ok) {
            print(MES::_war,
                  "<TrainSession> 批尾合并读回失败（{} 个张量），本步挂起的 GPU 梯度/统计丢弃",
                  pending.size());
        }
    }
    // 失败/丢弃路径（apply=false）必须 finish(false)：running 统计只做了 collect 未下载，
    // 此时以 true 收口会拿旧 host 数据做 EMA（batch_norm_operator.cpp 的 P2-2 挂账风险）。
    for (auto* gop : gops) gop->finish_pending_param_grads(apply && ok);
    if (apply) note_gpu_transfers();
}

mylib::result<void> TrainSession::settle_gpu_node_batch(std::size_t ni, bool ok) {
    if (!gpu_active_ || !gpu_cmd_batch_enabled()) return mylib::result<void>::success();
    auto closed = close_gpu_command_batch();
    if (!closed.ok()) {
        finish_gpu_pending(false, false);
        return closed;
    }
    if (!ok) {
        // 节点失败：挂起的 BN running 统计不得落账（与改前「失败不更新」同语义）
        finish_gpu_pending(false, false);
        return mylib::result<void>::success();
    }
    const bool node_dx12 = (ni < node_devices_.size() && node_devices_[ni].fwd_backend == "dx12");
    if (node_dx12) {
        // 本节点（含复合算子子树的 BN）挂起的 running 统计一次合并读回并 EMA
        finish_gpu_pending(true, false);
        return mylib::result<void>::success();
    }
    // GPU 尝试后算子内部回退 CPU：本节点可能留下半截 pending ⇒ 丢弃，防下一步误用陈旧统计
    if (ni < plan_.plan.operators.size() && plan_.plan.operators[ni]) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(plan_.plan.operators[ni].get())) {
            std::vector<gpu::GpuTensor*> pending;
            gop->collect_pending_param_grads(pending);
            gop->finish_pending_param_grads(false);
        }
    }
    return mylib::result<void>::success();
}

mylib::result<void> TrainSession::backward_gpu_resident() {
    const ExecPlan& p = plan_.plan;
    const int hint = intraop_hint_threads();
    // 逐样本反向计数：每次反向重置（同前向口径）
    gpu_stats_.bwd_gpu_nodes = 0;
    gpu_stats_.bwd_gpu_multi_nodes = 0;
    gpu_stats_.bwd_cpu_nodes = 0;
    gpu_stats_.bwd_no_gpu_impl_nodes = 0;
    gpu_stats_.bwd_plan_cpu_nodes = 0;
    gpu_stats_.bwd_fwd_cpu_nodes = 0;
    gpu_stats_.bwd_gpu_failed_nodes = 0;
    gpu_stats_.bwd_sync_failed_nodes = 0;
    gpu_stats_.bwd_batch_cpu_nodes = 0;   // T3：批化落 CPU 计数同为逐反向口径
    gpu_stats_.gpu_grad_add_gpu_calls = 0;
    gpu_stats_.gpu_grad_downloads = 0;
    gpu_stats_.gpu_grad_uploads = 0;
    gpu_stats_.param_flush_calls = 0;
    for (auto& nd : node_devices_) {
        nd.bwd_backend = "-";
        nd.bwd_reason.clear();
    }
    auto has_grad = [this](std::size_t vi) {
        if (vi < gpu_grad_ready_.size() && gpu_grad_ready_[vi]) return true;
        return vi < cpu_grad_ready_.size() && cpu_grad_ready_[vi] && vgrad_size_[vi] > 0;
    };
    for (const auto& node_name : p.backward_order) {
        auto nit = node_idx_.find(node_name);
        if (nit == node_idx_.end()) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                err(kErrExecFailed, "反向序节点不在计划中: " + node_name));
        }
        const std::size_t ni = nit->second;
        const PlanNode& n = p.nodes[ni];
        std::chrono::steady_clock::time_point nb_t0;
        if (node_timing_) nb_t0 = std::chrono::steady_clock::now();
        if (n.outputs.empty()) continue;
        auto oit = value_idx_.find(n.outputs.begin()->second);
        if (oit == value_idx_.end()) continue;
        const std::size_t oidx = oit->second;
        if (!has_grad(oidx)) continue;   // 无梯度贡献 ⇒ 跳过
        if (ni >= p.operators.size() || !p.operators[ni]) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                err(kErrExecFailed, "反向节点 " + n.name + " 无算子实例（反向）"));
        }
        auto& op = p.operators[ni];
        auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get());
        TrainNodeDevice& nd = node_devices_[ni];
        const bool dx12_route = (ni < route_dx12_.size() && route_dx12_[ni]);
        const bool fwd_was_gpu = dx12_route && nd.fwd_backend == "dx12";
        bool gpu_bwd_done = false;
        bool skip_bwd = false;
        std::vector<Tensor> gin;
        V3TPROF_NODE_DECL(bwd_node, "backward", static_cast<int>(ni), n.name.c_str());
        // 调试层 grad_bytes：GPU 常驻路径在下方直接累加（GPU 张量字节数），CPU 路径用
        // 下面的累加块。关闭态下 V3TPROF_NODE_END 展开为空，该局部未使用不影响行为。
        std::uint64_t bwd_grad_bytes = 0;
        {
            const core::intraop_subtask_scope intraop_hint(hint);
            if (fwd_was_gpu && gop != nullptr) {
                // ── GPU 常驻反向：gout 在 GPU（CPU 权威则上传一次，GPU 权威零传输）──
                auto gout = fetch_gpu_value_grad(oidx);
                if (gout.ok()) {
                    // T5 节点级命令批（反向）：本节点反向的多个 dispatch 录进一个批，
                    // 循环末尾 close_gpu_command_batch 统一提交；参数梯度 pending 保留到
                    // 反向末尾的合并读回。
                    open_gpu_command_batch();
                    mylib::result<std::vector<gpu::GpuTensor>> multi_r =
                        mylib::result<std::vector<gpu::GpuTensor>>::failure(
                            mylib::error_code::internal_error, "未执行");
                    mylib::result<gpu::GpuTensor> single_r =
                        mylib::result<gpu::GpuTensor>::failure(
                            mylib::error_code::internal_error, "未执行");
                    bool threw = false;
                    std::string why;
                    bool ok = false;
                    try {
                        if (n.inputs.size() == 1) {
                            single_r = gop->backward_gpu_tensor(gout.value());
                            ok = single_r.ok();
                            if (!ok) why = single_r.message();
                        } else {
                            multi_r = gop->backward_gpu_multi_tensor(gout.value());
                            ok = multi_r.ok();
                            if (!ok) why = multi_r.message();
                        }
                    } catch (const std::exception& e) {
                        threw = true;
                        why = std::string("gpu_backward_exception: ") + e.what();
                    } catch (...) {
                        threw = true;
                        why = "gpu_backward_exception: 未知异常";
                    }
                    if (ok) {
                        std::vector<gpu::GpuTensor> gouts;
                        if (n.inputs.size() == 1) {
                            gouts.push_back(std::move(single_r).value());
                        } else {
                            gouts = std::move(multi_r).value();
                        }
                        if (gouts.size() != n.inputs.size()) {
                            gop->clear_pending_param_grads();
                            nd.bwd_backend = "cpu";
                            nd.bwd_reason = "gpu_backward_bad_output_count: " +
                                            std::to_string(gouts.size()) + " != " +
                                            std::to_string(n.inputs.size());
                            ++gpu_stats_.bwd_gpu_failed_nodes;
                        } else {
                            std::size_t k = 0;
                            bool acc_ok = true;
                            std::string acc_msg;
                            for (const auto& entry : n.inputs) {
                                auto iit = value_idx_.find(entry.second);
                                if (iit == value_idx_.end()) {
                                    ++k;
                                    continue;
                                }
                                // 图输入的梯度无消费者（就是数据集图像），跳过累加
                                if (std::find(p.input_values.begin(), p.input_values.end(),
                                              entry.second) != p.input_values.end()) {
                                    ++k;
                                    continue;
                                }
                                // 调试层 grad_bytes 口径：GPU 输入梯度字节数（与 CPU 路径
                                // 的 Tensor 梯度字节同口径，不下载 GPU 缓冲）
                                bwd_grad_bytes +=
                                    static_cast<std::uint64_t>(gouts[k].size_bytes());
                                auto ar = accumulate_gpu_grad(iit->second, gouts[k]);
                                if (!ar.ok()) {
                                    acc_ok = false;
                                    acc_msg = ar.message();
                                    break;
                                }
                                ++k;
                            }
                            if (!acc_ok) {
                                return mylib::result<void>::failure(
                                    mylib::error_code::internal_error,
                                    err(kErrExecFailed, "节点 [" + n.name + "] GPU 输入梯度累加失败: " +
                                                            acc_msg));
                            }
                            nd.bwd_backend = "dx12";
                            nd.bwd_reason.clear();
                            if (n.inputs.size() == 1) {
                                ++gpu_stats_.bwd_gpu_nodes;
                            } else {
                                ++gpu_stats_.bwd_gpu_multi_nodes;
                            }
                            gpu_bwd_done = true;
                        }
                    } else {
                        gop->clear_pending_param_grads();
                        // 回退可见化：按 (算子, 类别) 首次打印 + 累计计数（与推理/旧训练同源）
                        diagnostics::note_gpu_fallback(
                            n.op_key.c_str(), "train backward_gpu_tensor 失败 → CPU 回退",
                            why);
                        nd.bwd_backend = "cpu";
                        nd.bwd_reason = "gpu_backward_failure: " + why;
                        ++gpu_stats_.bwd_gpu_failed_nodes;
                    }
                } else {
                    nd.bwd_backend = "cpu";
                    nd.bwd_reason = "gpu_grad_unavailable: " + gout.message();
                    ++gpu_stats_.bwd_gpu_failed_nodes;
                }
                if (!gpu_bwd_done) {
                    // 真回退点：取回 CPU 反向缓存（GPU 前向未填 CPU 反向缓存）
                    if (!gop->sync_cpu_backward_cache_from_gpu()) {
                        nd.bwd_backend = "cpu";
                        nd.bwd_reason += " + sync_cpu_backward_cache_failed(跳过该节点)";
                        ++gpu_stats_.bwd_sync_failed_nodes;
                        skip_bwd = true;
                    }
                }
            } else if (!dx12_route) {
                nd.bwd_backend = "cpu";
                nd.bwd_reason = (ni < route_reason_.size() && !route_reason_[ni].empty())
                                    ? route_reason_[ni]
                                    : "plan_cpu";
                ++gpu_stats_.bwd_plan_cpu_nodes;
            } else if (!fwd_was_gpu) {
                nd.bwd_backend = "cpu";
                nd.bwd_reason = "fwd_was_cpu";
                ++gpu_stats_.bwd_fwd_cpu_nodes;
            } else {
                nd.bwd_backend = "cpu";
                nd.bwd_reason = "no_gpu_entry";
                ++gpu_stats_.bwd_no_gpu_impl_nodes;
            }
            if (!gpu_bwd_done && !skip_bwd) {
                // ── CPU 反向：gout 取 CPU 权威（GPU 权威时下载一次）──
                auto go = fetch_cpu_value_grad(oidx);
                if (!go.ok()) {
                    return mylib::result<void>::failure(
                        mylib::error_code::internal_error,
                        err(kErrExecFailed, "节点 [" + n.name + "] 取 CPU 输出梯度失败: " +
                                                go.message()));
                }
                Tensor gout = std::move(go).value();
                if (n.inputs.size() == 1) {
                    auto r = op->backward(gout);
                    if (!r.ok()) {
                        return mylib::result<void>::failure(
                            r.error(),
                            err(kErrExecFailed, "节点 [" + n.name + "] backward 失败: " + r.message()));
                    }
                    gin.push_back(std::move(r).value());
                } else {
                    auto r = op->backward_multi(gout);
                    if (!r.ok()) {
                        return mylib::result<void>::failure(
                            r.error(),
                            err(kErrExecFailed, "节点 [" + n.name + "] backward_multi 失败: " +
                                                    r.message()));
                    }
                    gin = std::move(r).value();
                    if (gin.size() != n.inputs.size()) {
                        return mylib::result<void>::failure(
                            mylib::error_code::internal_error,
                            err(kErrExecFailed, "节点 [" + n.name + "] 输入梯度数 " +
                                                    std::to_string(gin.size()) + " != 输入端口数 " +
                                                    std::to_string(n.inputs.size())));
                    }
                }
                ++gpu_stats_.bwd_cpu_nodes;
                std::size_t k = 0;
                for (const auto& entry : n.inputs) {
                    auto iit = value_idx_.find(entry.second);
                    if (iit == value_idx_.end()) {
                        ++k;
                        continue;
                    }
                    if (std::find(p.input_values.begin(), p.input_values.end(),
                                  entry.second) != p.input_values.end()) {
                        ++k;
                        continue;
                    }
                    auto ar = accumulate_cpu_grad(iit->second, gin[k]);
                    if (!ar.ok()) {
                        return mylib::result<void>::failure(
                            mylib::error_code::internal_error,
                            err(kErrExecFailed, "节点 [" + n.name + "] CPU 输入梯度累加失败: " +
                                                    ar.message()));
                    }
                    ++k;
                }
            }
        }
        V3TPROF_GRAD_BYTES_ADD(bwd_grad_bytes, gin);
        V3TPROF_NODE_END(bwd_node, 1, 1, bwd_grad_bytes);
        // T5 节点级命令批：本节点结束即提交（不等全网），下个节点重新开批；
        // 参数梯度 pending 不动，留到反向末尾统一合并读回。
        if (gpu_active_ && gpu_cmd_batch_enabled()) {
            auto closed = close_gpu_command_batch();
            if (!closed.ok()) {
                finish_gpu_pending(false, false);
                return mylib::result<void>::failure(closed.error(), closed.message());
            }
        }
        if (node_timing_) {
            const auto nb_t1 = std::chrono::steady_clock::now();
            note_node_timing(ni,
                             std::chrono::duration<double, std::milli>(nb_t1 - nb_t0).count(),
                             false);
        }
    }
    // T5 命令批 Epilogue：先提交本反向录制的批，再把全网 pending（GPU 前向/反向节点的
    // dW/db 与 BN running 统计）收集后一次 multi 下载并统一 finish 累加；语义与逐算子
    // flush_param_grads_to_parameters 等价（纯累积；失败则丢弃本步 pending）。CPU 反向节点
    // 已直接写 Parameter::grad。
    if (gpu_active_) {
        auto closed = close_gpu_command_batch();
        if (!closed.ok()) {
            finish_gpu_pending(false, false);
            return mylib::result<void>::failure(closed.error(), closed.message());
        }
        if (gpu_grad_epilogue_enabled()) {
            finish_gpu_pending(true, true);
        } else {
            // 归因对照（MYLIB_V3_TRAIN_GRAD_EPILOGUE=0）：改动前的逐算子 flush 读回
            for (std::size_t i = 0; i < forward_nodes_ && i < node_devices_.size(); ++i) {
                if (node_devices_[i].fwd_backend != "dx12") continue;
                if (i >= p.operators.size() || !p.operators[i]) continue;
                auto* gop = dynamic_cast<gpu::GpuOperator*>(p.operators[i].get());
                if (gop == nullptr) continue;
                gop->flush_param_grads_to_parameters();
                ++gpu_stats_.param_flush_calls;
            }
        }
    }
    // 值梯度快照：只含 CPU 权威的 value（GPU 权威的中间值不下载，避免把省掉的 D2H 又加回来）
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        if (i >= cpu_grad_ready_.size() || !cpu_grad_ready_[i] || vgrad_size_[i] == 0) continue;
        const std::size_t view = grad_slot_of_value_[i];
        if (view == kNoGradSlot) continue;
        const TrainGradSlot& gv = grad_slots_[view];
        const float* buf = gv.dynamic
                               ? (dyn_grads_[view].empty() ? nullptr : dyn_grads_[view].data())
                               : (grad_arena_.empty() ? nullptr : grad_arena_.data() + gv.offset);
        if (buf == nullptr) continue;
        // T10：快照缺省保持开（value_grads() 测试依赖）；MYLIB_V3_TRAIN_LAST_VALUE_GRADS=0 跳过拷贝
        if (!last_value_grads_enabled()) {
            if (copy_stats_enabled()) {
                t10_copy_stats().snapshot_skipped_bytes += vgrad_size_[i] * sizeof(float);
            }
            continue;
        }
        if (copy_stats_enabled()) {
            t10_copy_stats().snapshot_bytes += vgrad_size_[i] * sizeof(float);
        }
        last_value_grads_["grad/" + p.values[i].name] =
            std::vector<float>(buf, buf + vgrad_size_[i]);
    }
    forward_done_ = false;
    ++steps_;
    note_gpu_transfers();
    return mylib::result<void>::success();
}

// ── 反向：严格按 plan.backward_order 逐节点（TAA/累积顺序敏感，不并行）──────
mylib::result<void> TrainSession::backward() {
    if (!valid()) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument, error_);
    }
    if (!forward_done_) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, err(kErrNoForward, "未先 forward 就 backward"));
    }
    // 批化路径分派：只有「批前向成功且 n>1」才走批反向
    if (batch_stats_.batched && batch_n_ > 1) {
        return backward_batched();
    }
    // T8-3：GPU 常驻反向（缺省档；MYLIB_V3_TRAIN_GPU_BWD=0 时走下方 T8 一期的
    // 算子级 GPU 反向 + CPU 边界对照档）。
    if (gpu_active_ && gpu_bwd_enabled()) {
        return backward_gpu_resident();
    }
    const ExecPlan& p = plan_.plan;
    const int hint = intraop_hint_threads();
    // 逐样本反向计数：每次反向重置（同前向口径）
    if (gpu_active_) {
        gpu_stats_.bwd_gpu_nodes = 0;
        gpu_stats_.bwd_gpu_multi_nodes = 0;
        gpu_stats_.bwd_cpu_nodes = 0;
        gpu_stats_.bwd_no_gpu_impl_nodes = 0;
        gpu_stats_.bwd_plan_cpu_nodes = 0;
        gpu_stats_.bwd_fwd_cpu_nodes = 0;
        gpu_stats_.bwd_gpu_failed_nodes = 0;
        gpu_stats_.bwd_sync_failed_nodes = 0;
        gpu_stats_.bwd_batch_cpu_nodes = 0;   // T3：批化落 CPU 计数同为逐反向口径
        gpu_stats_.gpu_grad_add_gpu_calls = 0;
        gpu_stats_.gpu_grad_downloads = 0;
        gpu_stats_.gpu_grad_uploads = 0;
        gpu_stats_.param_flush_calls = 0;
        for (auto& nd : node_devices_) {
            nd.bwd_backend = "-";
            nd.bwd_reason.clear();
        }
    }
    for (const auto& node_name : p.backward_order) {
        auto nit = node_idx_.find(node_name);
        if (nit == node_idx_.end()) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                err(kErrExecFailed, "反向序节点不在计划中: " + node_name));
        }
        const std::size_t ni = nit->second;
        const PlanNode& n = p.nodes[ni];
        if (n.outputs.empty()) continue;
        auto oit = value_idx_.find(n.outputs.begin()->second);
        if (oit == value_idx_.end()) continue;
        const std::size_t oidx = oit->second;
        if (vgrad_size_[oidx] == 0) continue;  // 无梯度贡献 ⇒ 跳过（与 plan 梯度槽口径一致）

        // A2 惰性物化：反向边界是 CPU 消费者之一。本节点前向若走 GPU 且输出未物化，
        // 这里按需下载一次拿回真实形状（gout 必须按该形状构造，不能用扁平尺寸猜）。
        if (gpu_active_) {
            auto m = ensure_cpu_mirror(oidx);
            if (!m.ok()) {
                return mylib::result<void>::failure(m.error(), m.message());
            }
        }
        const Tensor& out = slots_[oidx];
        std::vector<std::size_t> shape = out.shape();
        if (shape.empty()) shape = {vgrad_size_[oidx]};
        const std::size_t ov = grad_slot_of_value_[oidx];
        if (ov == kNoGradSlot) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                err(kErrExecFailed, "值 " + n.outputs.begin()->second + " 无 plan.memory 梯度槽"));
        }
        const TrainGradSlot& gv = grad_slots_[ov];
        const float* obuf = gv.dynamic
                                ? (dyn_grads_[ov].empty() ? nullptr : dyn_grads_[ov].data())
                                : (grad_arena_.empty() ? nullptr
                                                       : grad_arena_.data() + gv.offset);
        if (obuf == nullptr) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                err(kErrExecFailed, "值 " + n.outputs.begin()->second + " 的梯度槽缓冲为空"));
        }
        Tensor gout(shape, std::vector<float>(obuf, obuf + vgrad_size_[oidx]));
        if (ni >= p.operators.size()) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                err(kErrExecFailed, "反向节点 " + n.name + " 超出算子实例数"));
        }
        auto& op = p.operators[ni];
        if (!op) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                err(kErrExecFailed, "节点 " + n.name + " 无算子实例（反向）"));
        }

        std::vector<Tensor> gin;
        // T6 训练调试层：逐反向节点墙钟与该节点写回输入梯度槽的字节数
        V3TPROF_NODE_DECL(bwd_node, "backward", static_cast<int>(ni), n.name.c_str());
        V3TPROF_GRAD_BYTES_DECL(bwd_grad_bytes);
        bool gpu_bwd_done = false;   // 本节点反向已由算子级 GPU 反向完成
        bool skip_bwd = false;       // 取不回 CPU 反向缓存 ⇒ 跳过该节点（v1 同语义）
        {
            // 与 V1 / 执行器内联路径同口径：调用线程上开算子内并行提示
            const core::intraop_subtask_scope intraop_hint(hint);
            // ── 算子级 GPU 反向 + CPU 边界（一期形态）──
            // 入参是 CPU gout、返回值是已下载的 CPU grad_input（run_gpu_backward 契约）。
            // 参数梯度在核内只写 GPU scratch 成 pending，这里点后立刻 flush 读回累加
            // （本类不用命令批，flush 不拆批）。多输入节点与无 GPU 反向入口的算子在此
            // 明确记账后走 CPU：concat/detect_head/c2f/sppf 只有常驻反向，属后续阶段。
            if (gpu_active_ && ni < route_dx12_.size() && route_dx12_[ni]) {
                TrainNodeDevice& nd = node_devices_[ni];
                auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get());
                if (gop == nullptr) {
                    nd.bwd_backend = "cpu";
                    nd.bwd_reason = "no_gpu_entry";
                    ++gpu_stats_.bwd_no_gpu_impl_nodes;
                } else if (n.inputs.size() > 1) {
                    nd.bwd_backend = "cpu";
                    nd.bwd_reason = "multi_input_cpu_boundary";
                    ++gpu_stats_.bwd_no_gpu_impl_nodes;
                } else if (!gpu_bwd_enabled()) {
                    // 环境开关 MYLIB_V3_TRAIN_GPU_BWD=0：反向整段回到 CPU 边界形态
                    // （V1 兼容的口径：GPU 前向 + CPU 反向，T8 一期的对照档）
                    nd.bwd_backend = "cpu";
                    nd.bwd_reason = "env:MYLIB_V3_TRAIN_GPU_BWD=0";
                    ++gpu_stats_.bwd_no_gpu_impl_nodes;
                } else {
                    auto gb = gop->run_gpu_backward(gout);
                    if (gb.ok()) {
                        gin.push_back(std::move(gb).value());
                        gop->flush_param_grads_to_parameters();
                        nd.bwd_backend = "dx12";
                        nd.bwd_reason.clear();
                        ++gpu_stats_.bwd_gpu_nodes;
                        gpu_bwd_done = true;
                    } else {
                        nd.bwd_backend = "cpu";
                        nd.bwd_reason = "gpu_backward_failure: " + gb.message();
                        ++gpu_stats_.bwd_gpu_failed_nodes;
                        // 丢弃本层 pending，防「GPU 部分成功 + 随后 CPU 再累加」双计
                        gop->clear_pending_param_grads();
                    }
                }
                if (!gpu_bwd_done) {
                    // 真回退点：只在确实要跑 CPU 反向时取回一次 CPU 反向缓存
                    if (!gop->sync_cpu_backward_cache_from_gpu()) {
                        nd.bwd_backend = "cpu";
                        nd.bwd_reason += " + sync_cpu_backward_cache_failed(跳过该节点)";
                        ++gpu_stats_.bwd_sync_failed_nodes;
                        skip_bwd = true;
                    }
                }
            } else if (gpu_active_) {
                TrainNodeDevice& nd = node_devices_[ni];
                nd.bwd_backend = "cpu";
                nd.bwd_reason = (ni < route_reason_.size() && !route_reason_[ni].empty())
                                    ? route_reason_[ni]
                                    : "plan_cpu";
                ++gpu_stats_.bwd_plan_cpu_nodes;
            }
            if (!gpu_bwd_done && !skip_bwd) {
                if (n.inputs.size() == 1) {
                    auto r = op->backward(gout);
                    if (!r.ok()) {
                        return mylib::result<void>::failure(
                            r.error(),
                            err(kErrExecFailed,
                                "节点 [" + n.name + "] backward 失败: " + r.message()));
                    }
                    gin.push_back(std::move(r).value());
                } else {
                    auto r = op->backward_multi(gout);
                    if (!r.ok()) {
                        return mylib::result<void>::failure(
                            r.error(),
                            err(kErrExecFailed,
                                "节点 [" + n.name + "] backward_multi 失败: " + r.message()));
                    }
                    gin = std::move(r).value();
                    if (gin.size() != n.inputs.size()) {
                        return mylib::result<void>::failure(
                            mylib::error_code::internal_error,
                            err(kErrExecFailed,
                                "节点 [" + n.name + "] 输入梯度数 " + std::to_string(gin.size()) +
                                    " != 输入端口数 " + std::to_string(n.inputs.size())));
                    }
                }
                if (gpu_active_ && ni < route_dx12_.size() && route_dx12_[ni]) {
                    ++gpu_stats_.bwd_cpu_nodes;
                }
            }
        }
        // 输入梯度按端口序加回（map 字典序 = 前向取入序），写回 plan.memory 梯度槽
        std::size_t k = 0;
        for (const auto& entry : n.inputs) {
            auto iit = value_idx_.find(entry.second);
            if (iit == value_idx_.end()) {
                ++k;
                continue;
            }
            const auto& gvals = gin[k].values();
            if (!add_value_grad(iit->second, gvals.data(), gvals.size())) {
                return mylib::result<void>::failure(
                    mylib::error_code::internal_error,
                    err(kErrExecFailed, "值 " + entry.second +
                                            " 无 plan.memory 梯度槽（或超过槽字节数）"));
            }
            ++k;
        }
        V3TPROF_GRAD_BYTES_ADD(bwd_grad_bytes, gin);
        V3TPROF_NODE_END(bwd_node, 1, 1, bwd_grad_bytes);
    }

    // 值梯度快照：与 TrainRunner 同名同值（注入的 dPred 名已在注入时登记）
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        if (vgrad_size_[i] == 0) continue;
        const std::size_t view = grad_slot_of_value_[i];
        if (view == kNoGradSlot) continue;
        const TrainGradSlot& gv = grad_slots_[view];
        const float* buf = gv.dynamic
                               ? (dyn_grads_[view].empty() ? nullptr : dyn_grads_[view].data())
                               : (grad_arena_.empty() ? nullptr
                                                      : grad_arena_.data() + gv.offset);
        if (buf == nullptr) continue;
        // T10：快照缺省保持开（value_grads() 测试依赖）；MYLIB_V3_TRAIN_LAST_VALUE_GRADS=0 跳过拷贝
        if (!last_value_grads_enabled()) {
            if (copy_stats_enabled()) {
                t10_copy_stats().snapshot_skipped_bytes += vgrad_size_[i] * sizeof(float);
            }
            continue;
        }
        if (copy_stats_enabled()) {
            t10_copy_stats().snapshot_bytes += vgrad_size_[i] * sizeof(float);
        }
        last_value_grads_["grad/" + p.values[i].name] =
            std::vector<float>(buf, buf + vgrad_size_[i]);
    }

    forward_done_ = false;  // 一次 forward 只允许一次 backward（防重复累积）
    ++steps_;
    note_gpu_transfers();
    return mylib::result<void>::success();
}

std::vector<std::pair<std::string, std::vector<float>>>
TrainSession::param_grad_snapshot() const {
    std::vector<std::pair<std::string, std::vector<float>>> out;
    out.reserve(params_.size());
    for (std::size_t i = 0; i < params_.size(); ++i) {
        const auto& g = params_[i]->grad();
        if (params_[i]->has_grad() && g.size() == params_[i]->value().size()) {
            out.emplace_back(param_names_[i], std::vector<float>(g.begin(), g.end()));
        } else {
            out.emplace_back(param_names_[i],
                             std::vector<float>(params_[i]->value().size(), 0.0f));
        }
    }
    return out;
}

}  // namespace AI::neural_network::v3::run
