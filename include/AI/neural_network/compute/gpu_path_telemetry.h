// gpu_path_telemetry.h - GPU 路径遥测（「静默回退可见化」+ 常驻路径命中计数）
//
// 背景（spec S7「静默回退可见化」/ 计划 Task 7 Step 1）：
//   GPU 链路的安全策略是「任一步 failure → 该算子整体回退 CPU」，但回退点此前**零告警**
//   （`_log` 级或完全没有日志），导致「GPU 占用≈0、却看不出为什么」的盲区 —— 这正是
//   Task 1-3 定位 C2f 未 GPU 化时耗费最多的那类问题。
//
// 设计取舍（**避免日志洪泛**）：
//   · 回退发生在「每层 × 每 batch」，逐次打印会瞬间淹没日志。故按 **(算子, 回退类别)** 去重：
//     仅**首次**以 `_war`（默认可见）打印一条，此后静默累计；计数每越过 2 的幂再提示一条
//     （长训下仍能看到量级增长，代价是对数条日志）。
//   · 计数器可被测试读取：`gpu_fallback_count*` / `gpu_resident_backward_*` 提供硬门禁
//     （Task 7 Step 1b）—— 「新路径确实被走到」与「静默回退到 CPU」由此可区分。
//   · 纯观测：不影响任何控制流 / 返回语义（调用点均在分支内部、且不使用返回值）。
//   · 线程安全：内部单锁（调用点在训练热路径但仅一次 map 查找，无竞争时开销可忽略）。
//
// 计数语义：
//   · `note_gpu_fallback`          —— 记录一次「本可走 GPU、实际落到 CPU」的回退。
//     T4：回退台账同时记录首次发生点栈（复用 debug::stack_trace），供「回退发生在哪」取证。
//   · `note_gpu_resident_backward` —— 记录一次「GPU 常驻反向」尝试及其成败
//     （`dag_trainer.cpp` 反向循环新块的唯一入口，Task 6 缺运行时证据的那条路径）。
//
// T-P0 观测字段（GPU 常驻训练性能优化 · 方案 §3）：
//   · `note_batch_flush`       —— 批内 flush_batch_if_active 实际触发一次（批曾激活才计）。
//   · `note_bytes_up/down`     —— 经 compute_context 上/下载的字节累计（成功才计；
//     口径 = GpuTensor::size_bytes() = element_count*sizeof(float)，含权重与中间量）。
//   · `note_weight_reupload`   —— ensure_params_on_gpu 因 version/尺寸失效真正上传一次
//     （version 缓存命中零重传不计；字节为 weight+bias 之和，已含在 bytes_up 内）。
//   · `note_batch_io`          —— is_batching()（Compute 段）期间发生 download / 权重 upload /
//     普通 upload（违规传输计数，目标后续为 0；仅观测不改控制流）。
//     kind 稳定字符串："download" | "weight_upload" | "upload"。
//     T-P1A：Prologue 批外上传**不**记 batch_io（upload_to_gpu / ensure_params_on_gpu
//     仅在 is_batching() 时调用 note_batch_io）。
//
// T-P1C 观测字段（终端预测唯一下载守卫 + 残余批内 download 审计）：
//   · `download_site_scope`     —— 线程局部站点标签：批内 download 记账时按 site 分桶
//     （`note_batch_io("download")` 读取当前 site；无 scope 时记 "unscoped"）。
//   · `note_terminal_prediction_read` —— 训练路径 `get_as_cpu(last_name)`（等价终端读）一次：
//     mid_batch=true ⇒ 违规（终端读必须在 end_batch_submit 之后），计入
//     `terminal_dl_mid_batch` 并 `_err` 提示；mid_batch=false ⇒ 合法 Epilogue 终端边界。
//   · 快照新增：`terminal_dl_ok` / `terminal_dl_mid_batch` / `batch_io_dl_sites`。
//
// T-P2 观测字段（同步与批录制减负 · 方案 §3）：
//   · `upload_site_scope`       —— 与 download 对称：批内 upload 记账按 site 分桶
//     （`note_batch_io("upload")` 读取；无 scope ⇒ "unscoped"）。用于定位 batch_io_up 热点。
//   · 快照新增：`batch_io_up_sites`。
//
// 清零：`reset_gpu_telemetry()`（供测试在两轮之间取增量；生产不需要调用）。

#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace AI::neural_network::diagnostics {

// 一条 (算子, 回退类别) 的回退台账
struct gpu_fallback_entry {
    std::string op;        ///< 算子类型（或框架层标签，如 "DAGTrainer"/"InferenceEngine"）
    std::string category;  ///< 回退类别（稳定字符串；去重键 = (op, category)）
    std::string detail;    ///< 该类首次出现时的具体消息（仅供打印，不参与去重键）
    std::string stack;     ///< T4：首次发生点栈（复用 debug::stack_trace；不参与去重键）
    uint64_t    count = 0; ///< 该组合累计回退次数
};

// ==============================================================================
// 回退台账
// ==============================================================================

// 记录一次 GPU→CPU 回退（含首次打印。detail 为「可选」的具体消息，会随首次那条一起打印）
void note_gpu_fallback(const char* op, const std::string& category,
                       const std::string& detail = std::string());

// 指定 (op, category) 的累计回退次数（无记录返回 0）
uint64_t gpu_fallback_count(const char* op, const std::string& category);

// 指定算子的全部类别累计回退次数
uint64_t gpu_fallback_count_for_op(const char* op);

// 全进程累计回退次数（所有算子、所有类别）
uint64_t gpu_fallback_total();

// 台账快照（供断言/报告；按 (op, category) 字典序）
std::vector<gpu_fallback_entry> gpu_fallback_snapshot();

// T4：指定 (op, category) 的首次发生点栈（无记录返回空串）；供回退取证与测试断言。
std::string gpu_fallback_stack(const char* op, const std::string& category);

// ==============================================================================
// GPU 常驻路径命中计数（DAGTrainer 反向新块）
// ==============================================================================

// 记录一次「GPU 常驻反向」尝试：op 为算子类型，ok 表示 `backward_gpu_tensor` 是否成功
void note_gpu_resident_backward(const char* op, bool ok);

// 尝试次数（op == nullptr 表示全算子合计）
uint64_t gpu_resident_backward_attempts(const char* op = nullptr);

// 成功次数（op == nullptr 表示全算子合计）
uint64_t gpu_resident_backward_successes(const char* op = nullptr);

// ==============================================================================
// T-P0 观测字段（flush / bytes / weight_reupload / batch_io）
// ==============================================================================

// 一次批内临时同步（flush_batch_if_active 实际执行；调用方须已确认 is_batching）
void note_batch_flush();

// 上传/下载字节累计（仅成功传输后调用）
void note_bytes_up(uint64_t bytes);
void note_bytes_down(uint64_t bytes);

// ensure_params_on_gpu 真正上传一次（version 缓存命中不调用）；
// bytes = 本次 weight+bias 上传字节和（同时计入 bytes_up）
void note_weight_reupload(uint64_t bytes);

// Compute 段违规 IO：is_batching 期间的传输。
// kind 稳定字符串："download" | "weight_upload" | "upload"；bytes 计入对应方向累计。
// kind="download" 时同时按当前 download_site_scope 的 site 分桶（无 scope ⇒ "unscoped"）。
// 首次与 2 的幂次以 _war 打印（与回退可见化同节奏，避免洪泛）。
void note_batch_io(const char* kind, uint64_t bytes);

// 批内 flush 累计次数
uint64_t gpu_flush_count();

// 上传/下载字节累计（口径见文件头）
uint64_t gpu_bytes_up();
uint64_t gpu_bytes_down();

// 权重真上传次数与字节（字节为 bytes_up 的子集）
uint64_t gpu_weight_reupload_count();
uint64_t gpu_weight_reupload_bytes();

// Compute 段违规 IO 次数；kind == nullptr 为全部合计
uint64_t gpu_batch_io_count(const char* kind = nullptr);

// ==============================================================================
// T-P1C：下载站点分桶 + 终端预测唯一 CPU 边界守卫
// ==============================================================================

// RAII：标注随后可能发生的 download 属于哪个调用站点（线程局部）。
// 仅影响 note_batch_io("download") 的 site 分桶，不改变传输控制流。
// 典型 site："terminal_pred" | "fwd_multi_cpu" | "fwd_single_cpu" |
//           "bwd_grad_in" | "bwd_accum" | "bwd_run_gpu" | "op_internal" | "unscoped"
class download_site_scope {
public:
    explicit download_site_scope(const char* site);
    ~download_site_scope();
    download_site_scope(const download_site_scope&) = delete;
    download_site_scope& operator=(const download_site_scope&) = delete;

private:
    const char* prev_;
};

// 终端预测读（训练路径 get_as_cpu(last_name) 等价读）。
// mid_batch=true ⇒ 违规：终端读发生在 Compute 段（end_batch_submit 之前），计数 + _err。
// mid_batch=false ⇒ 合法：Epilogue 终端边界（批外下载不进 batch_io）。
void note_terminal_prediction_read(bool mid_batch);

// 合法终端读累计（批外）
uint64_t gpu_terminal_dl_ok();
// 违规终端读累计（批内；目标恒 0）
uint64_t gpu_terminal_dl_mid_batch();
// 批内 download 的 site→次数分桶（仅 kind="download"）
std::map<std::string, uint64_t> gpu_batch_io_dl_sites();

// ==============================================================================
// T-P2：上传站点分桶（batch_io_up 归零）
// ==============================================================================

// RAII：标注随后可能发生的 upload 属于哪个调用站点（线程局部）。
// 仅影响 note_batch_io("upload") 的 site 分桶，不改变传输控制流。
// 典型 site："bn_params" | "run_gpu_fwd" | "fwd_from_cpu" | "bwd_grad_in" |
//           "bwd_accum" | "op_internal" | "unscoped"
class upload_site_scope {
public:
    explicit upload_site_scope(const char* site);
    ~upload_site_scope();
    upload_site_scope(const upload_site_scope&) = delete;
    upload_site_scope& operator=(const upload_site_scope&) = delete;

private:
    const char* prev_;
};

// 批内 upload 的 site→次数分桶（仅 kind="upload"）
std::map<std::string, uint64_t> gpu_batch_io_up_sites();

// ==============================================================================
// DX2：关批拆分观测（end_batch_for_cpu 实际关闭打开的批一次 = 一次拆批）
// N3：split_site 分桶 —— 每个 end_batch_for_cpu* 调用点带站点标签（先测后改）
// ==============================================================================

// 一次「为 CPU 边界关批」的拆分（调用方已确认此前 is_batching；Prologue 防御关批不计）。
// site：稳定调用点标识（如 fwd_single_cpu / bwd_grad / bwd_accum；nullptr ⇒ "unscoped"）。
void note_batch_split(const char* site = nullptr);

// 累计拆批次数（每训练步 = forward+backward 各次 end_batch_for_cpu 之和）
uint64_t gpu_batch_split_count();

// 拆批按 site 分桶（N3 观测：top 拆批源）
std::map<std::string, uint64_t> gpu_batch_split_sites();

// 批外多缓冲合并读回（Detect 三图等；与逐条 download 区分）
void note_multi_download(uint64_t bytes);
uint64_t gpu_multi_download_count();
uint64_t gpu_multi_download_bytes();

// ==============================================================================
// DX1：Prologue 批量上传观测（次数/字节；仅在 prologue_upload_scope 内计）
// ==============================================================================

// RAII：标注随后 upload_to_gpu 属于 Prologue 批量窗口（线程局部；可嵌套）。
// 仅观测：与 begin/end_upload_batch 控制流解耦；scope 内的上传在成功后计入
// prologue_upload_count/bytes（含源输入 + 各算子 ensure_params_on_gpu）。
class prologue_upload_scope {
public:
    prologue_upload_scope();
    ~prologue_upload_scope();
    prologue_upload_scope(const prologue_upload_scope&) = delete;
    prologue_upload_scope& operator=(const prologue_upload_scope&) = delete;
};

// 当前线程是否处于 Prologue 上传窗口（upload_to_gpu 成功路径读取）
bool in_prologue_upload();

// 窗口内成功上传一次（bytes 计入 prologue_upload_bytes；同时已计入 bytes_up）
void note_prologue_upload(uint64_t bytes);

uint64_t gpu_prologue_upload_count();
uint64_t gpu_prologue_upload_bytes();

// ==============================================================================
// R8：分段墙钟计时（仅观测，不改语义）
// ==============================================================================

// 累计某训练分段的墙钟毫秒。稳定键（benchmark 打印用）：
//   "prologue_upload"  — Prologue 输入/权重上传窗口
//   "compute_batch"    — Compute 批（begin_batch → 批尾 end/flush 内的提交执行）
//   "close_drain"      — 关批 drain（end_batch_for_cpu + 关批窗口预传）
//   "terminal_dl"      — 终端预测下载（get_as_cpu(last_name)）
//   "grad_epilogue"    — 梯度 Epilogue（pending 参数梯度 multi 读回）
//   "cpu_taa_loss"     — CPU TAA loss/grad（含切片与梯度写回）
//   "opt_step"         — optimizer.step + zero_grad
// 以上 7 个为 R8 基线稳定键（累计口径不可变）；R9 未计时段归因新增键（2026-10-15，
// 均为「区域整墙钟 − 区间内其余各键增量」的独占口径，嵌套不重复计）：
//   "fwd_overhead"     — 前向未计时段（forward_once 整墙钟减嵌套键：路由清理/
//                        依赖解析/算子录制/关批外预传/回退下载等）
//   "bwd_overhead"     — 反向未计时段（backward_once 整墙钟减嵌套键：Prologue
//                        终端梯度上行/N3 drain/常驻反向录制与累加/CPU 段等）
//   "batch_cpu_misc"   — 批级杂务（批循环体整墙钟减嵌套键：整批堆叠/终端切片
//                        准备/梯度写回 scaler/批日志等）
//   "epoch_misc"       — 轮级杂务（epoch 体整墙钟减嵌套键：起点调度/汇总打印/
//                        检查点 val best 导出/on_epoch_end 钩子等）
// T6-R0 epoch 级事件细键（2026-10-16；同样独占口径，嵌套于 epoch_misc 自动扣除，
// 旧 7 键与 T2-D 11 键位置零移动）：
//   "epoch_ckpt_save"  — CheckpointIO::save 检查点写盘（save_every 门控）
//   "epoch_val"        — evaluate_loss 纯推理评估（val_interval 门控）
//   "epoch_vis"        — run_inference_vis_ 推理可视化+画图+保存（与 val 同门）
//   "epoch_best_export"— best 模型 export_all_formats（export_cfg.enabled 且 metric 创新低）
// R9 第二轮细拆（bwd_overhead 内部子键，嵌套于 bwd_overhead 自动扣除之）：
//   "bwd_prologue"     — 反向启动准备段（清残批/终端梯度上行/权重再确认；消费者表
//                        构建在本 scope 外，归 bwd_overhead）
//   "bwd_gpu_core"     — GPU 常驻反向路径（dy 解析与自上传/backward_gpu 录制/累加）
//   "bwd_cpu_path"     — CPU 反向路径（grad_in 取回/旧通道/CPU backward_multi 合并）
//   "bwd_drain"        — N3/R6 drain 搬运（候选扫描/梯度上行/终态梯度取回）
// R9 第三轮细拆（bwd_cpu_path 内部子键，嵌套于 bwd_cpu_path 自动扣除之）：
//   "bwd_grad_fetch"   — 本层 grad_in 梯度读回段（关批/终态梯度预下载在 close_drain
//                        与 bwd_drain，不计入本键）
//   "bwd_old_channel"  — 旧通道段（run_gpu_backward + 失败回退 sync 缓存下载）
//   "bwd_cpu_compute"  — CPU backward_multi 计算 + 上游梯度合并段
//   "bwd_gpu_multi"    — GPU 多输出常驻反向尝试段（R4 concat 等；2026-10-17 P2-④
//                        从 bwd_cpu_path 残差独立成键，嵌套于 bwd_cpu_path 自动扣除）
// P1-A 旧通道收口（2026-10-20；独占口径，Σ分段键守恒）：
//   "bwd_oc_run_<op->type()>"  — 旧通道 run_gpu_backward 本体（GPU 算 dX + 下载回 CPU）。
//                        取证定格客源 = deps==0 源算子（Phase 0 A 轨 186.5ms）；G1 修复后
//                        源算子改走 bwd_gpu_core 常驻 ⇒ 生产趋 0，键保留观测 run-fail 残留
//                        （嵌套于 bwd_old_channel 自动扣除）
//   "bwd_oc_sync_<op->type>"   — Phase 0 临时取证桶（提前 sync 本体，detect_head 463.8ms A 轨；
//                        从未进 git HEAD）；随 sync 迁出旧通道（P1-A G2）收口时不再生成
//   "bwd_cpu_sync_cache"      — sync_cpu_backward_cache_from_gpu 新落点（P1-A G2）：
//                        位于 !gpu_multi_done 真回退点、backward_multi 之前（gpu_operator.h
//                        「仅真正回退 CPU 时下载」契约的结构落地）；嵌套于 bwd_cpu_compute
//                        自动扣除，生产全 GPU multi 命中 ⇒ 零执行
// T4-R0 动态分桶键（2026-10-16；同样独占口径，嵌套于 bwd_cpu_compute 之内 ⇒
// bwd_cpu_compute 自动降为残差、Σ全部分段键守恒，T2-D 11 键与旧 7 键位置零移动）：
//   "bwd_cpu_multi_<op->type()>" — backward_multi 计算本体按算子类型分桶；命名规则
//                        一句话：固定前缀 "bwd_cpu_multi_" + Operator::type() 原文
//                        （如 bwd_cpu_multi_detect_head / bwd_cpu_multi_concat /
//                          bwd_cpu_multi_upsample），键数 = 到达 CPU 反向段的算子类型数
//   "bwd_cpu_merge"    — 该段上游梯度合并循环（backward_multi 之后的逐路 add/store；
//                        与计算本体结构上可分离 ⇒ 单独成键）
// T4-R1 detect head 反向内部阶段键（2026-10-16；动态 lap 口径，嵌套于
// bwd_cpu_multi_detect_head 之内 ⇒ 该分桶值自动降为「桶 − 阶段和」的残差，
// 阶段和 + 残差 ≈ T4-R0 桶值，Σ全部分段键守恒、remainder 不变）：
//   "t4_dh_precheck"   — backward_multi 前置校验 + 各尺度规模计算
//   "t4_dh_split"      — 零填充分配 + 1D flat 梯度 → 各尺度 cls/reg 4D 提取拷贝
//   "t4_dh_branch_bwd" — 6 条分支链逆序反向本体（depth=3 时 18 次 conv bwd/步）
//   "t4_dh_sum"        — per-scale 汇合（dx_cls+dx_reg）+ 结果装配
// 计时器实现见 detect_head_operator.cpp 的 t4_dh_watch（亚毫秒微秒携带跨 lap 累计）
// T5-R0 归因键（2026-10-16；dag_trainer 独立累计 + run 末 [t5r0-attr]/[t5r0-fence] 打印）：
//   "split_<site>"    — end_batch_for_cpu* 每站点窗口（end_batch_submit 整段）墙钟
//                        + 窗口内 batch_tail fence 等待（close_drain 的站点级拆解；
//                        <site> = note_batch_split 既有站点名原样，动态键数=真实关批站点数）
// 口径说明（与上两类键的关键差异）：本键**不入 gpu_segment_ms**——close_drain（R8 纯累加
//   稳定键）已完整包含站点窗口，入图会双计 ⇒ Σ分段键与探针 remainder 零影响；
//   扣除发生在归因侧：close_drain = Σsplit_wall + 残差、Σsplit_wait = 关批窗口批尾阻塞
//   （T4 独占口径「同一时间只装一处」的等价表述）。配套 rhi 侧耗时累计：
//   types.h fence_wait_elapsed（µs，按既有 batch_tail/transfer/other kind 分桶，
//   fence_wait_us/fence_wait_ms 读出；reset_fence_wait_count 与计数一并复位；
//   **次数记账口径与位置零改动**）。
void note_segment_ms(const char* segment, uint64_t ms);
std::map<std::string, uint64_t> gpu_segment_ms();

// RAII：析构时把本作用域墙钟累加到 segment（steady_clock；不改控制流）
class segment_timer {
public:
    explicit segment_timer(const char* segment);
    ~segment_timer();
    segment_timer(const segment_timer&) = delete;
    segment_timer& operator=(const segment_timer&) = delete;
private:
    const char* segment_;
    std::chrono::steady_clock::time_point t0_;
};

// 观测字段快照（benchmark 一次性读取打印）
struct gpu_observation {
    uint64_t flush_count           = 0;
    uint64_t bytes_up              = 0;
    uint64_t bytes_down            = 0;
    uint64_t weight_reupload_count = 0;
    uint64_t weight_reupload_bytes = 0;
    uint64_t batch_io_count        = 0;  ///< download + weight_upload + upload 合计
    uint64_t batch_io_download     = 0;  ///< kind="download" 次数
    uint64_t batch_io_weight_upload = 0;  ///< kind="weight_upload" 次数
    uint64_t batch_io_upload        = 0;  ///< kind="upload" 次数（T-P1A 非权重批内上传）
    // T-P1C 终端边界 + 下载站点
    uint64_t terminal_dl_ok        = 0;  ///< 批外合法终端预测读
    uint64_t terminal_dl_mid_batch = 0;  ///< 批内违规终端读（目标 0）
    std::map<std::string, uint64_t> batch_io_dl_sites;  ///< 批内 download 按 site 分桶
    // T-P2 上传站点
    std::map<std::string, uint64_t> batch_io_up_sites;  ///< 批内 upload 按 site 分桶
    // DX1 Prologue 批量上传
    uint64_t prologue_upload_count = 0;
    uint64_t prologue_upload_bytes = 0;
    // DX2 关批拆分 + 多缓冲合并读回
    uint64_t batch_split_count     = 0;  ///< end_batch_for_cpu 拆批次数（目标相对改前下降）
    uint64_t multi_download_count  = 0;  ///< 批外多缓冲合并读回次数
    uint64_t multi_download_bytes  = 0;  ///< 合并读回累计字节
    // N3：拆批 site 分桶 + 可选 fence wait 计数
    std::map<std::string, uint64_t> batch_split_sites;  ///< 拆批按调用点分桶
    uint64_t fence_wait_count      = 0;  ///< DX12/gl 批尾 submit_and_wait 等待次数（若易埋）
    // R5：fence wait 分项（batch_tail / transfer / other；分项之和 ≡ fence_wait_count）
    uint64_t fence_wait_batch_tail = 0;
    uint64_t fence_wait_transfer   = 0;
    uint64_t fence_wait_other      = 0;
    // R2：描述符缓存批尾 clear/keep（dispatcher 计数；keep>0 ⇒ 池联动生效）
    uint64_t desc_cache_clear      = 0;
    uint64_t desc_cache_keep       = 0;
    // R8：分段墙钟（ms 累计；键见 note_segment_ms 注释）
    std::map<std::string, uint64_t> segment_ms;
};
gpu_observation gpu_observation_snapshot();

// ==============================================================================
// 公共
// ==============================================================================

// 清零全部计数（含去重状态：下一次 note 会重新打印一条）
void reset_gpu_telemetry();

}  // namespace AI::neural_network::diagnostics
