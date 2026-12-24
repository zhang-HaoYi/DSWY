// train_session.h - T1 训练执行体：train plan 驱动的前向/反向调度（执行器家族）
//
// 定位：执行器家族里面向训练的执行体，只消费 train::TrainPlan（不变结构、不改权重布局），
// 为上层 Trainer 编排提供按次调用的 forward / inject_dpred / backward 三个动作。
// 与 train::TrainRunner 的关系（零 diff 共存）：
// - TrainRunner 是 T7 的整步实现（前向 + 损失 + 反向 + 优化器更新 + 检查点），保持
//   原样以护住 test_train_plan；本类把它拆成可编排的三段，前向驱动只保留
//   单一 driver 形态（调用线程整节点顺序执行，见下节），反向仍严格按
//   plan.backward_order 顺序。
// - 语义基准（位级对拍对象）是 TrainRunner(ForwardMode::sequential)：前向节点范围、
//   取入序、梯度槽来源、反向累积顺序全部同口径。
//
// 前向驱动形态（唯一形态：driver）：
// ------------------- 分隔线 -------------------
// 调用线程按 plan.nodes[0, forward_node_count) 顺序执行整节点 forward，并在每个节点外层
// 套 core::intraop_subtask_scope(hardware_concurrency)——与 V1 InferenceEngine::predict
// 及执行器内联路径同一口径（同一线程、整节点一次 forward）。同时维护依赖入度/后继表做
// 就绪校验：某节点在前向序上未就绪或前向序跑不完（成环）⇒ 确定性错误码。
// 不提供把整节点投 runtime 线程池的形态：线程池任务上下文里 runtime 侧的池任务标志为真，
// core::decide_intraop 与 gemm_mt 的第一道闸直接判单线程（嵌套防过载，合法且不可绕），
// 「节点投池」与「节点外层取算子内并行」不可能在同一节点上同时生效；且实测该形态单轮
// 超过 9 分钟（同机 driver 7.3 分钟/轮），数据不支持保留，故删除（T6 X4 判死）。
// 反向一律按 plan.backward_order 在调用线程顺序执行（TAA/累积顺序敏感，不并行），
// 每个节点外层套 intraop 作用域。
//
// 结构性禁用 conv2d 块内核（必读理由）：
// 本执行体直接调用 plan.operators[i]->forward / forward_multi 整节点执行，不走执行器的
// 块内核分支。块内核路径（executor.cpp 的 conv2d 块拆分段）不调 op->forward、不填
// cached_input_ / cached_col_，而 conv2d 的 CPU backward 硬依赖这两个前向缓存
// （src/AI/neural_network/operators/conv2d_operator.cpp 的 backward 入口与缓存复用处），
// 误用会读到上一次的旧缓存或直接失败。训练侧必须走到算子的整节点 forward 才能让
// backward 拿到本步缓存，故块内核在训练执行体里结构性关闭，不是运行期开关。
//
// 梯度槽口径（与 TrainRunner 同源）：唯一来源是 plan.memory 里 grad/<value> 槽。
// 静态轴槽（size_bytes > 0）构造期分进单块 arena（offset 为 arena 内 float 偏移），
// 动态轴槽（size_bytes == 0）首次写入按需分配。参数梯度由算子自己的 Parameter::grad
// 承载（本类不建优化器、不更新参数）。
// 与 TrainRunner 的一处刻意差异：本类每次 forward 清空空值梯度槽，并按 GradPolicy
// （见下）决定是否同时清空参数梯度。GradPolicy::clear（缺省）＝一次 forward 配一次
// backward，梯度确定性可复现（TrainRunner 的整步实现里梯度缓冲跨步累积是既有行为，
// 本类不改它也不照搬）；GradPolicy::accumulate 保留参数梯度，供编排层跨样本原地累加。
//
// 梯度保留策略（GradPolicy，X2；缺省 clear 保持既有单步语义与位级对拍不变）：
//   clear      —— 每次 forward 清空值梯度槽 + 参数梯度（原语义，缺省）。
//   accumulate —— 每次 forward 只清值梯度槽（它们按「本步」存在），参数梯度原地累积。
// 值梯度槽在两个策略下都每步清零：它们是输出梯度而不是跨步状态，累积会污染下一步。
// 参数梯度反过来是跨样本状态：编排层要在批内逐样本反向、把整批的 Σ 交给优化器，
// 若每次 forward 清零就必须在调用方另存一份全参数副本（约 12.6MB 的第三份），
// accumulate 消除该副本。
//
// 计算设备（T8 一期；T8-3 改为 GPU 常驻前向 + 反向）：
// 缺省 CPU = 本文档之上全部行为的原样（逐位不变）。set_device(RHI) 后本类按
// compile::build_gpu_device_plan 的逐节点路由把「有 GPU 入口 + 编译期后端为 dx12 + 设备
// 真是 DX12」的节点投到 GPU：前向走 forward_device / forward_multi_device，输出驻留
// gpu_slots_（惰性 CPU 镜像，只在真 CPU 消费者处下载）；反向按 backward_order 走
// backward_gpu_tensor（单输入）/ backward_gpu_multi_tensor（多输入），输入梯度留在
// gpu_grads_ 由 ElementwiseAdd::add_gpu 在 GPU 侧累加；只在 loss/optimizer/CPU 回退节点
// 边界上传或下载梯度；参数梯度由 flush_param_grads_to_parameters 在本轮反向末尾统一读回。
// 复合算子（c2f/sppf/detect_head）与多输入 concat 自 T8-3 起重新路由到 DX12。
// 命令批与合并读回（T5，2026-12-19）：节点级命令批——单个 GPU 前向节点的一次
// forward_device 调用录进一个批（含复合算子子树），批尾 end_batch_submit 之后由
// settle_gpu_node_batch 的 collect_pending_param_grads → download_from_gpu_multi_ptrs →
// finish 把该节点 BN 挂起的 running 统计一次读回；反向末尾把全网 pending 参数梯度收集后
// 一次 multi 下载（fence 3N→3）再统一 finish，不再逐算子 flush。任何批内下载仍自动拆批
// （正确性优先）；批不跨节点（跨节点录制会让逐算子新分配的中间缓冲到批尾都不能回池，
// 实测反而变慢）。CPU 设备下整段不参与。T13：本类本身不配置精度，精度状态由上层
// Trainer（或测试 scope）经 compute::precision_scope 持有；upload_grad 的 GPU 梯度
// 存储按 compute_context::active_dtype() 分配（OFF 轨 fp32 逐位不变；ON 轨路线 A
// 为 fp16 存储），因此 set_device 权重预热、前向、反向与 sync_params_to_gpu 必须落在
// 该 scope 内（Trainer 整 run 持有，见 trainer.cpp）。任何 GPU→CPU
// 回退都按节点记原因并计数（gpu_stats()），退出前打印，绝不静默。设备初始化失败给确定性
// 错误码 V3TR1028，不降级当 GPU 报数。归因开关（缺省 1，=0 回到旧行为）：
// MYLIB_V3_TRAIN_CMD_BATCH、MYLIB_V3_TRAIN_GRAD_EPILOGUE（见 train_session.cpp）。
// 参数重传：优化器 step 之后由编排层调 sync_params_to_gpu()，内部走 v1 同款
// warm_prologue_params → ensure_params_on_gpu（Parameter::version 未变则 0 字节）。
//
// 批维栈化与设备（T3 解除两道门 + T5 C2 GPU 批接入）：device=RHI 下 forward_batch /
// backward 照批节拍执行，n>1 不再被 V3TR1030 拒绝；逐样本逃生开关不变
// （MYLIB_V3_TRAIN_BATCH=0）。T5（C2，用户裁定 C）起批驱动接 GPU 分派：批前向节点
// 整批 [n,...] 调算子 forward_device / forward_multi_device（B=n 一次算完），批反向调
// backward_gpu_tensor / backward_gpu_multi_tensor；输入梯度在 GPU 侧累加，参数梯度挂
// pending 到批反向末尾统一 finish_gpu_pending 读回（与逐样本常驻反向同口径）。GPU 未
// 接住的节点逐节点回落原 CPU 批/回放路径并记 backend=cpu、reason=batch_rhi，计入
// fwd_batch_cpu_nodes / bwd_batch_cpu_nodes；真正走 GPU 的节点记 backend=dx12 并计入
// fwd_gpu_nodes / bwd_gpu_nodes(+multi)（非静默纪律不破，两者之和覆盖全部节点）。
// 开关 MYLIB_V3_TRAIN_BATCH_GPU（缺省开；"0" 回到 T3 的「批化计算全落 CPU」形态，供
// 同窗 A/B 与回退）。语义注意：GPU 批路径下含 BatchNorm 的节点按整批 n 样本统计
// （标准 mini-batch BN），与 T3 CPU 批路径的逐样本 BN 回放不同；对拍用例
// test_v3_batch_parity 按既定容差钉住同输入 loss 与梯度（CPU 批 vs 逐样本为紧容差
// 1e-5；RHI 批 vs 逐样本、RHI 批 vs CPU 批按跨设备相对 5e-2），不要求逐位相同；
// 真实数据 epoch loss 实测差 <1%。
//
// 错误码（确定性前缀 V3TR；构造与执行均不抛异常）：
//   V3TR1006 计划不是 train 变体 / 算子数与节点数不符 / 无损失节点 / 反向序为空 /
//            无梯度缓冲 / 无可训练参数
//   V3TR1007 前向/反向执行失败（含取入失败、端口数不匹配、反向序节点不在计划中）
//   V3TR1009 输入数或张量数与计划不符
//   V3TR1011 前向节点输入值既非图输入也无前向生产者（无就绪节点）
//   V3TR1012 前向依赖成环或就绪集为空（前向节点跑不完）
//   V3TR1013 未先 forward 就 backward / 注入 dPred
//   V3TR1014 dPred 指向的 value 不在计划中、或该 value 无 plan.memory 梯度槽、
//            或静态槽注入尺寸与槽容量不符（超尺寸与欠尺寸同码；动态槽按需扩不受此限）
//   V3TR1028 计算设备不可用（DX12 未建成 / 后端不是 directx12 / 已跑过前向再切设备）
//   V3TR1029 GPU 结果物化（下载 CPU 镜像）失败或 GPU 输出为空（无 CPU 结果可接管）
//   V3TR1030 （T3 起不再产出；常量保留仅为错误码表与既有断言兼容）历史上用于
//            device=RHI 且批维栈化 n>1 的确定性拒绝。批化已放行：RHI 下按批节拍执行、
//            计算落 CPU 并逐节点记账（见 forward_batch 与手册 13.15）
//   （T8 修复轮重编号：原 V3TR1016 与 LossBridge 损失 setup 码冲突、原 V3TR1017 已随
//   两遍协议作废不得复用、原 V3TR1022 与 Trainer::kErrTrainerRuntime 冲突；旧值不再由本类产出）

#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/compute/compute_device.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/gpu/gpu_tensor.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/v3/train/train_plan.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::run {

// 错误码常量（与上方注释表格一一对应；message 里以字符串前缀形式出现）
inline constexpr const char* kErrNotTrainPlan = "V3TR1006";
inline constexpr const char* kErrExecFailed = "V3TR1007";
inline constexpr const char* kErrInputMismatch = "V3TR1009";
inline constexpr const char* kErrNoReadyNode = "V3TR1011";
inline constexpr const char* kErrDependencyCycle = "V3TR1012";
inline constexpr const char* kErrNoForward = "V3TR1013";
inline constexpr const char* kErrBadDpred = "V3TR1014";
inline constexpr const char* kErrDeviceUnavailable = "V3TR1028";
inline constexpr const char* kErrGpuOutput = "V3TR1029";
inline constexpr const char* kErrDeviceBatch = "V3TR1030";

// 梯度保留策略（见文件头「梯度保留策略」段；缺省 clear = 原单步语义）
enum class GradPolicy { clear, accumulate };

const char* grad_policy_name(GradPolicy p) noexcept;

// ── 批维栈化（A1，2026-12-13）────────────────────────────────────────────────
// 一个 batch 的 N 个样本沿 dim0 栈成 [N,C,H,W] 注入图输入，跑一遍前向驱动；反向仍是一次
// backward()，dPred 用栈化后的批梯度注入。节点调用数由 N×节点数 降到 1×节点数。
//
// 逐节点批能力由「支持集」决定，不是二值开关：support(key) 是一个 n 的集合，n 落在集合里
// 才允许该节点以 N=n 原生执行，否则整节点走通用切片回退（按 dim0 切成 n 份逐份调用，再沿
// dim0 栈回）。支持集只由对拍证明：N=n 一次调用与 N=1 连续 n 次调用的输出必须逐元素位级
// 相同（见 test_v3_train_batch 的参数化矩阵，n ∈ {1,2,3,4,8}）。
//
// 回退是非静默的：batch_native_nodes / batch_fallback_nodes 两个计数 + 逐节点
// batch_native / batch_n / batch_reason 三个字段，另可打印支持集摘要。
//
// RHI 臂口径（T3 解除两道门；T5 接入 GPU 批）：批化在 device=RHI 下先尝试 GPU 批前向/
// 批反向（整批 B=n 调算子 forward_device / backward_gpu_tensor，见文件头「批维栈化与
// 设备」段与 train.md §13.19）；GPU 未接住的节点回落 CPU 批/回放，仍按本支持集判定并
// 记 batch_rhi。MYLIB_V3_TRAIN_BATCH_GPU=0 时回到 T3 形态（CPU 批，逐节点 batch_rhi）。
// 批化 vs 逐样本的 loss/梯度对拍见 tests/ai/neural_network/v3/test_v3_batch_parity.cpp。
struct TrainBatchStats {
    // 本批是否走批化路径（false = 逐样本，即改动前行为）
    bool batched = false;
    std::size_t batch_size = 1;             // 本批样本数 N
    std::uint64_t batch_calls = 0;          // 成功完成批前向的次数
    std::uint64_t batch_native_nodes = 0;   // 本批按 N 原生一次执行的节点数（累加）
    std::uint64_t batch_fallback_nodes = 0; // 本批走切片回退的节点数（累加）
    // 本批逐节点的批化判定（按前向节点下标；与 node_devices() 同序）
    std::vector<char> batch_native;         // 1 = 原生批执行
    std::vector<std::size_t> batch_n;       // 该节点实际执行用的 n
    std::vector<std::string> batch_reason;  // 空 = 原生；否则回退原因
    std::string summary() const;            // 一行可打印摘要
};

// 一个算子键的支持集（哪些 n 允许原生批执行）。构造即冻结；查询是纯查表。
class TrainBatchSupport {
public:
    TrainBatchSupport();
    // n 是否在该键的支持集里（未登记的键 ⇒ 空集 ⇒ 一律回退）
    bool supports(const std::string& op_key, std::size_t n) const;
    // 人类可读的整表（哪些键在哪些 n 下原生），供证据行与检查点
    std::string summary() const;
    // 该键的支持集（升序；空 = 该键从未原生）
    const std::vector<std::size_t>& supported_n(const std::string& op_key) const;

private:
    std::map<std::string, std::vector<std::size_t>> table_;
};

// ── 逐节点执行后端记录（T8 一期的取证单元）──────────────────────────────────
// 一个节点一行；前向与反向分别记实际后端与回退原因。空原因 = 无回退。
// 这三种「不是 GPU」的原因必须可区分，否则回退会变成静默：
//   plan_cpu        —— 计划路由本就是 CPU（无 GPU 入口 / 编译期后端非 dx12 / 设备计划不可用）
//   operator_cpu    —— 路由 dx12，但算子自己返回了 CPU 结果（算子内部回退）
//   gpu_failed      —— 路由 dx12 且调了 GPU 入口，调用失败/抛异常 ⇒ 本节点改走 CPU
struct TrainNodeDevice {
    int node = -1;
    std::string name;
    std::string op_key;
    std::string fwd_backend;   // "dx12" | "cpu" | "-"（未执行）
    std::string fwd_reason;    // 空 = 无回退
    std::string bwd_backend;   // "dx12" | "cpu" | "-"（本节点无梯度贡献）
    std::string bwd_reason;    // 空 = 无回退
};

// 设备与路由计数（程序内可读；退出期另可写独立 CSV，见 set_gpu_diag_csv）
struct TrainGpuStats {
    bool device_requested = false;   // 调用方要的是 RHI
    bool device_ready = false;       // 设备真建成且后端是 directx12
    std::string backend;             // "directx12" / "none"（compute_context::backend 标签）
    std::string device_summary;      // 适配器/feature level 等设备自证串
    int plan_gpu_nodes = 0;          // 计划路由为 dx12 的前向节点数
    int plan_cpu_nodes = 0;          // 计划路由为 CPU 的前向节点数
    std::uint64_t fwd_gpu_nodes = 0;         // 前向结果由 GPU 产出
    std::uint64_t fwd_cpu_plan_nodes = 0;    // 计划 CPU（含路由原因）
    std::uint64_t fwd_operator_cpu_nodes = 0;// 路由 dx12 但算子返回 CPU 结果
    std::uint64_t fwd_gpu_failed_nodes = 0;  // GPU 调用失败/异常 ⇒ 回退 CPU
    std::uint64_t bwd_gpu_nodes = 0;         // 反向由 GPU 常驻入口（backward_gpu_tensor）完成
    std::uint64_t bwd_gpu_multi_nodes = 0;   // 反向由 GPU 多输入常驻入口完成
    std::uint64_t bwd_cpu_nodes = 0;         // 反向走 CPU（含三档原因）
    std::uint64_t bwd_no_gpu_impl_nodes = 0; // 无可用 GPU 反向入口 / env 关闭 GPU 反向
    std::uint64_t bwd_plan_cpu_nodes = 0;    // 计划路由本就是 CPU
    std::uint64_t bwd_fwd_cpu_nodes = 0;     // 路由 dx12 但前向实际落 CPU（算子内回退）⇒ 反向只走 CPU
    std::uint64_t bwd_gpu_failed_nodes = 0;  // GPU 反向失败 ⇒ 回退 CPU
    std::uint64_t bwd_sync_failed_nodes = 0; // CPU 回退前取不回 CPU 反向缓存 ⇒ 跳过该节点
    std::uint64_t upload_bytes = 0;          // 本会话真实上传字节（激活 + 权重）
    std::uint64_t download_bytes = 0;        // 本会话真实下载字节（CPU 镜像 + 梯度边界）
    std::uint64_t param_resync_calls = 0;    // 参数重传调用次数
    std::uint64_t param_resync_bytes = 0;    // 参数重传真实上传字节（version 未变则 0）
    // A2 历史计数：device=RHI + 批化 n>1 被 V3TR1030 拒绝的次数。T3 起批化放行，本字段
    // 不再产出（恒 0），保留仅为诊断 CSV 字段兼容；批化在 RHI 下的 CPU 落点由下方
    // fwd_batch_cpu_nodes / bwd_batch_cpu_nodes 记账。
    std::uint64_t batch_rejected_calls = 0;
    // T3：批化在 device=RHI 下由算子 CPU 入口执行的前向/反向节点数（每前向/每反向重置；
    // 节点级原因 batch_rhi 记在 node_devices_，两者共同构成非静默纪律的计数面）
    std::uint64_t fwd_batch_cpu_nodes = 0;
    std::uint64_t bwd_batch_cpu_nodes = 0;
    std::uint64_t lazy_mirror_downloads = 0; // 惰性物化实际下载次数（vs eager 逐节点下载）
    // T10 materialize 接管：CPU 镜像/梯度读回的直写与旧两拷路径计数（累计，不受 COPY_STATS
    // 开关门控）。直写档 materialize_copy_bytes 恒 0；旧路径（MYLIB_V3_TRAIN_MATERIALIZE_DIRECT=0）
    // 每次物化记一份 host_data -> Tensor 的二次拷贝字节。
    std::uint64_t materialize_direct_calls = 0;
    std::uint64_t materialize_direct_bytes = 0;
    std::uint64_t materialize_legacy_calls = 0;
    std::uint64_t materialize_copy_bytes = 0;
    // T8-3 GPU 常驻反向：GPU 侧梯度累加次数、梯度下载/上传次数、参数梯度读回节点数
    std::uint64_t gpu_grad_add_gpu_calls = 0;
    std::uint64_t gpu_grad_downloads = 0;
    std::uint64_t gpu_grad_uploads = 0;
    std::uint64_t param_flush_calls = 0;
    // T5 命令批：会话累计的 end_batch_submit 次数、epilogue 合并读回批次数、参与合并读回
    // 的算子数（param_flush_calls 的读法：T5 起一次合并读回按参与算子逐个计数）
    std::uint64_t command_batch_submits = 0;
    std::uint64_t param_readback_batches = 0;
    std::string summary() const;             // 一行可打印摘要（不含设备证据串）
};

// 执行期梯度槽视图（唯一来源：plan.grad_buffers + plan.memory 的 grad/<value> 槽）
struct TrainGradSlot {
    std::string value;       // grad/<value>（与 plan.grad_buffers 同名）
    int slot = -1;           // plan.memory.slots 槽号（计划权威）
    std::int64_t bytes = 0;  // 计划槽字节数（0 = 动态轴）
    std::size_t offset = 0;  // arena 内 float 偏移（动态轴无效）
    std::size_t count = 0;   // 静态槽元素数 = bytes/4（动态轴 = 0）
    bool dynamic = false;
};

class TrainSession {
public:
    // plan 必须比 session 长寿（只借用；反向通过算子实例改写 Parameter::grad）
    explicit TrainSession(const train::TrainPlan& plan);

    TrainSession(const TrainSession&) = delete;
    TrainSession& operator=(const TrainSession&) = delete;
    ~TrainSession();

    // 写独立 GPU 诊断 CSV（v3_train_gpu.csv；与训练 profile schema 不共用文件、不共用字段）。
    // 空串 = 不写（缺省）。路径在析构与显式 write_gpu_diag_csv() 时各写一次（幂等覆盖）。
    void set_gpu_diag_csv(const std::string& path) { gpu_diag_csv_ = path; }
    mylib::result<void> write_gpu_diag_csv();

    // 切计算设备（构造后、首次 forward 之前调用；缺省 CPU 即改前行为）。
    // device=RHI 时：force_register_all → initialize(directx12) → 硬校验后端为 directx12
    // → 建逐节点路由 → 逐算子 set_compute_device → 权重编译期一次驻留。
    // 失败返回 V3TR1028 且 gpu_stats().device_ready 保持 false（不回退当 GPU 报数）。
    mylib::result<void> set_device(compute::compute_device device);
    compute::compute_device device() const noexcept { return device_; }
    bool gpu_active() const noexcept { return gpu_active_; }
    const TrainGpuStats& gpu_stats() const noexcept { return gpu_stats_; }
    const std::vector<TrainNodeDevice>& node_devices() const noexcept { return node_devices_; }

    // 优化器 step 之后把改过的参数重传到 GPU（v1 同款 version 判定：未变 0 字节）。
    // CPU 设备下为 no-op（返回 success）。
    mylib::result<void> sync_params_to_gpu();

    bool valid() const noexcept { return error_.empty(); }
    const std::string& error() const noexcept { return error_; }
    const train::TrainPlan& plan() const noexcept { return plan_; }
    // 运行期切换梯度保留策略（缺省 clear；编排层跨样本累加时用 accumulate）
    void set_grad_policy(GradPolicy p) noexcept { grad_policy_ = p; }
    GradPolicy grad_policy() const noexcept { return grad_policy_; }
    std::uint64_t steps() const noexcept { return steps_; }
    // 成功前向的累计调用次数（取证用：一次 forward 配一次 backward 的节拍可由它读数）
    std::uint64_t forward_calls() const noexcept { return forward_calls_; }

    // ── 批维栈化（A1）──────────────────────────────────────────────────────
    // 批前向：把 N 个同形样本沿 dim0 栈成 [N,...] 注入图输入，跑一遍前向驱动。
    // 返回 N 份逐样本输出（按 plan.outputs 序、逐样本切片），供上层逐样本算损失。
    // N=1 或 env MYLIB_V3_TRAIN_BATCH=0 时退化为逐样本语义（逐样本各跑一遍驱动）。
    // 成功后须用 inject_dpred 注入栈化批梯度，再调 backward()（它按本批 N 决定是否切片）。
    mylib::result<std::vector<std::vector<Tensor>>> forward_batch(
        const std::vector<std::vector<Tensor>>& samples);

    // 本会话最近一次批前向的批化读数（未跑批前向时 batched=false）
    const TrainBatchStats& batch_stats() const noexcept { return batch_stats_; }
    // 支持集只读视图（哪些算子键在哪些 n 下允许原生批执行）
    const TrainBatchSupport& batch_support() const noexcept { return batch_support_; }
    // 支持集摘要（一行；证据行与检查点用）
    std::string batch_support_summary() const;
    // env 门 MYLIB_V3_TRAIN_BATCH（缺省 1 = 批化；0 = 回到逐样本，改动前行为）
    static bool batch_enabled() noexcept;
    // T5（C2）：批前向/批反向的 GPU 分派开关（MYLIB_V3_TRAIN_BATCH_GPU，缺省开；"0"=关，
    // 回到 T3 的「批化计算全落 CPU」形态，供同窗 A/B 与回退）
    static bool batch_gpu_enabled() noexcept;

    // 前向：只跑 plan.nodes[0, forward_node_count)，返回 plan.outputs 序张量。
    // 成功后可 inject_dpred 再 backward（诊断/对拍路径）。
    mylib::result<std::vector<Tensor>> forward(const std::vector<Tensor>& inputs);

    // 一次完整的前向 + 反向：清空梯度槽 → 前向 → 按名注入 dPred → 按 backward_order 反向。
    // dpred 的键是 plan.values 的 value 名（损失对每个预测值分路写回的那一组）。
    mylib::result<void> forward_with_grads(
        const std::vector<Tensor>& inputs,
        const std::map<std::string, std::vector<float>>& dpreds);

    // 注入某 value 的输出梯度（累积；要求先成功 forward）
    mylib::result<void> inject_dpred(const std::string& value,
                                     const std::vector<float>& grad);

    // 按 plan.backward_order 顺序跑完一轮反向并累积（要求先成功 forward；一次 forward 一次）
    mylib::result<void> backward();

    // 最近一轮的值梯度（注入的 dPred 名 + grad/<value> 快照；与 TrainRunner 同名同序）
    const std::map<std::string, std::vector<float>>& value_grads() const noexcept {
        return last_value_grads_;
    }
    // 参数梯度快照（位级对拍用；名字口径与 TrainRunner 一致）
    std::vector<std::pair<std::string, std::vector<float>>> param_grad_snapshot() const;

    // 参数视图（供编排层搬运/回载）
    const std::vector<Parameter*>& parameters() const noexcept { return params_; }
    const std::vector<std::string>& parameter_names() const noexcept { return param_names_; }

    // 执行期梯度槽视图与首地址（取证用）
    const std::vector<TrainGradSlot>& grad_slots() const noexcept { return grad_slots_; }
    const TrainGradSlot* grad_slot(const std::string& value) const;
    const float* grad_slot_data(const std::string& value) const;
    const float* grad_arena_base() const noexcept {
        return grad_arena_.empty() ? nullptr : grad_arena_.data();
    }
    std::size_t grad_arena_size() const noexcept { return grad_arena_.size(); }

    std::size_t forward_node_count() const noexcept { return forward_nodes_; }
    std::size_t backward_node_count() const noexcept {
        return plan_.plan.backward_order.size();
    }

private:
    void init();
    void build_dependency();
    mylib::result<void> forward_slots(const std::vector<Tensor>& inputs);
    mylib::result<void> forward_driver();
    mylib::result<void> run_forward_node(std::size_t ni);
    mylib::result<void> run_forward_node_gpu(std::size_t ni, const std::vector<std::size_t>& inv,
                                             bool& done);
    // T8-3：GPU 常驻反向（前向输出与梯度都留在 GPU，按 backward_order 逐节点调用
    // backward_gpu_tensor / backward_gpu_multi_tensor，输入梯度在 GPU 侧 add_gpu 累加）
    mylib::result<void> backward_gpu_resident();
    // T5 命令批：按需开批（已在批内则 no-op）、关批（未开则 no-op，提交失败返回错误）、
    // 批尾合并读回（apply=false 时只丢弃 pending，不下载；供失败路径清理）。
    void open_gpu_command_batch();
    mylib::result<void> close_gpu_command_batch();
    void finish_gpu_pending(bool apply, bool count_param_flush);
    // T5 节点级命令批收口：关批 + 读回/丢弃本节点的挂起（BN running 统计）。ok=false 时丢弃。
    mylib::result<void> settle_gpu_node_batch(std::size_t ni, bool ok);
    // T5 诊断（MYLIB_V3_TRAIN_NODE_TIMING=1 时启用）：逐前向节点的累计墙钟与次数，
    // 析构时按节点打印（含 op_key），用于算子/内核层归因；缺省关、零开销分支。
    void note_node_timing(std::size_t ni, double ms, bool forward);
    // 记录某 value 的激活形状（GPU 梯度张量需要 shape 才能通过算子的形状校验）
    // T8-3：GPU 权威梯度累加（已有 CPU 梯度则上传合并，CPU 槽失效）
    mylib::result<void> accumulate_gpu_grad(std::size_t value_index, const gpu::GpuTensor& part);
    // T8-3：CPU 侧梯度累加（若该值已有 GPU 权威则上传后在 GPU 合并，否则写 CPU 梯度槽）
    mylib::result<void> accumulate_cpu_grad(std::size_t value_index, const Tensor& part);
    void invalidate_cpu_value_grad(std::size_t value_index);
    std::vector<std::size_t> value_grad_shape(std::size_t value_index) const;
    // T8-3：把 CPU 侧 float 数据上传为 GPU 梯度张量（带 shape）
    mylib::result<gpu::GpuTensor> upload_grad(const float* data, std::size_t count,
                                              const std::vector<std::size_t>& shape);
    // T8-3：写入 CPU 梯度槽（覆盖式；供 GPU→CPU 权威切换）
    bool set_value_grad_copy(std::size_t value_index, const float* data, std::size_t count);
    // T8-3：取某 value 的 CPU 侧梯度（GPU 权威时下载一次，计数 gpu_grad_downloads）
    mylib::result<Tensor> fetch_cpu_value_grad(std::size_t value_index);
    // T8-3：取某 value 的 GPU 侧梯度（CPU 权威时上传一次，计数 gpu_grad_uploads）
    mylib::result<gpu::GpuTensor> fetch_gpu_value_grad(std::size_t value_index);
    float* grad_slot_buffer(std::size_t view);
    std::size_t grad_slot_capacity(std::size_t view) const;
    bool add_value_grad(std::size_t value_index, const float* data, std::size_t count);
    void clear_grads();

    // ── 批维栈化（A1）──
    // 计划是按 N=1 编译的，梯度槽字节数也按 N=1 定。批化时把每个静态槽的可用容量按 n
    // 放大（arena 重分配），批化退出时缩回 1，故逐样本路径的布局与数值逐位不变。
    mylib::result<void> set_batch_grad_capacity(std::size_t n);
    // 逐节点批化判定（按 op_key 与 n 查支持集）；结果写 node_batch_native_ / reason
    void decide_batch_nodes(std::size_t n);
    // 批前向驱动：与 forward_driver 同序，但逐节点按 native/fallback 分派
    mylib::result<void> forward_batch_driver(std::size_t n);
    mylib::result<void> run_forward_node_batched(std::size_t ni, std::size_t n);
    // T5（C2）：device=RHI 时批前向单节点走 GPU——整批 [n,...] 直接调算子 forward_device /
    // forward_multi_device（B=n 一次算完）；done=false 表示本节点交回 CPU 批/回放路径。
    mylib::result<void> run_forward_node_batched_gpu(std::size_t ni, std::size_t n, bool& done);
    // 批反向：与 backward 同序；native 节点一次整批，fallback 节点逐样本重跑前向再反向
    mylib::result<void> backward_batched();
    // 节点子树的 BN 集合（fallback 回放前向会重复 EMA ⇒ 回放前后快照/还原）
    void collect_bns();
    void snapshot_bns(std::size_t ni);
    void restore_bns(std::size_t ni);
    // 沿 dim0 切片 / 沿 dim0 栈化（NCHW 通用，不改任何算子）
    static Tensor slice_dim0(const Tensor& t, std::size_t sample, std::size_t n);
    static Tensor stack_dim0(const std::vector<Tensor>& parts);

    // GPU 路由与传输（device=RHI 时才被调用；CPU 设备下零调用）
    mylib::result<void> route_device();
    mylib::result<void> upload_weights_once();
    mylib::result<void> materialize_cpu_mirror(std::size_t value_index,
                                               gpu::GpuTensor& g);
    // A2 惰性物化：某槽的 GPU 缓冲尚无新鲜 CPU 镜像时按需下载。
    // 只有 CPU 消费者（损失输出 / 反向边界 / 无 GPU 入口的回退算子）需要时才调。
    mylib::result<void> ensure_cpu_mirror(std::size_t value_index);
    void note_gpu_transfers();  // 把 compute 侧计数增量并入 gpu_stats_

    const train::TrainPlan& plan_;
    GradPolicy grad_policy_ = GradPolicy::clear;
    std::vector<Parameter*> params_;
    std::vector<std::string> param_names_;
    std::map<std::string, std::size_t> value_idx_;
    std::map<std::string, std::size_t> node_idx_;
    std::vector<Tensor> slots_;   // 每次前向重建（值槽，按 plan.values 下标）
    std::size_t forward_nodes_ = 0;
    std::vector<int> indeg_seed_;                  // 前向区间的入度种子（依赖就绪校验）
    std::vector<std::vector<std::size_t>> succ_;   // 前向区间的后继表
    std::map<std::string, std::vector<float>> last_value_grads_;
    std::vector<TrainGradSlot> grad_slots_;
    std::vector<float> grad_arena_;
    std::vector<std::vector<float>> dyn_grads_;
    std::vector<std::size_t> grad_slot_of_value_;              // plan.values 下标 → 槽视图
    std::map<std::string, std::size_t> grad_slot_of_name_;     // grad/<value> → 槽视图
    std::vector<std::size_t> vgrad_size_;                      // 本步各 value 的梯度元素数
    bool forward_done_ = false;
    std::uint64_t steps_ = 0;
    std::uint64_t forward_calls_ = 0;
    std::string error_;

    // ── 批维栈化状态（A1）──
    // batch_n_ = 本次前向的批样本数（1 = 逐样本语义，即改动前行为）。
    // 批化路径的逐节点判定、计数与逐样本回放缓存都在这里。
    std::size_t batch_n_ = 1;
    std::size_t grad_capacity_n_ = 1;            // 当前 grad arena 的容量倍数（1 = 计划原样）
    TrainBatchStats batch_stats_;
    TrainBatchSupport batch_support_;
    std::vector<char> node_batch_native_;        // 前向节点 → 1 = 原生批执行
    std::vector<char> node_batch_gpu_;           // 前向节点 → 1 = 批前向由 GPU 完成（批反向走 GPU）
    std::vector<std::string> node_batch_reason_; // 空 = 原生；否则回退原因
    // fallback 节点子树的 BN 集合 + 回放前的 running 快照（还原用，防重复 EMA）
    std::vector<std::vector<operators::BatchNormOperator*>> node_bns_;
    std::vector<std::vector<core::aligned_vector<float>>> bn_mean_snap_;
    std::vector<std::vector<core::aligned_vector<float>>> bn_var_snap_;
    std::vector<std::vector<std::uint64_t>> bn_count_snap_;

    // ── 计算设备与 GPU 状态（CPU 设备下全部保持缺省、零调用）─────────────────
    compute::compute_device device_ = compute::compute_device::CPU;
    bool gpu_active_ = false;             // 路由表已建且设备真为 DX12
    bool weights_uploaded_ = false;       // 权重编译期一次驻留是否已做
    std::vector<char> route_dx12_;        // 前向节点 → 是否路由 dx12
    std::vector<std::string> route_reason_;
    std::vector<gpu::GpuTensor> gpu_slots_;  // 按 plan.values 下标的 GPU 槽（共享缓冲）
    // T8-3：按 plan.values 下标的 GPU 梯度槽（值梯度，GPU 常驻反向期间使用）
    std::vector<gpu::GpuTensor> gpu_grads_;
    std::vector<std::size_t> gpu_grad_size_;
    std::vector<std::vector<std::size_t>> value_shape_;
    // T8-3 梯度权威标记：gpu_grad_ready_ = GPU 侧梯度为权威；cpu_grad_ready_ = CPU 梯度槽为权威
    std::vector<char> gpu_grad_ready_;
    std::vector<char> cpu_grad_ready_;
    std::vector<std::vector<std::size_t>> value_grad_shape_;
    // A2 惰性物化：某槽是否持有本轮新鲜的 CPU 镜像。GPU 产出/CPU 产出/图输入时刷新，
    // 只在真有 CPU 消费者时才下载 GPU 缓冲。CPU 设备下整个向量不参与（恒空）。
    std::vector<char> cpu_ready_;
    std::uint64_t gpu_mirror_downloads_ = 0;  // 本会话按需下载的镜像次数（计数证据）
    std::vector<TrainNodeDevice> node_devices_;
    TrainGpuStats gpu_stats_;
    std::uint64_t last_bytes_up_ = 0;
    std::uint64_t last_bytes_down_ = 0;
    std::string gpu_diag_csv_;
    bool gpu_diag_written_ = false;
    // T5 节点计时诊断（缺省关）
    bool node_timing_ = false;
    std::vector<double> node_fwd_ms_;
    std::vector<double> node_bwd_ms_;
    std::vector<std::uint64_t> node_fwd_count_;
    std::vector<std::uint64_t> node_bwd_count_;
};

}  // namespace AI::neural_network::v3::run
