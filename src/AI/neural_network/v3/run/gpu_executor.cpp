// gpu_executor.cpp - V3 单帧 GPU 执行器实现（T10.3）
//
// 见头文件与 gpu_backend.md 的承诺；本文件只做「按 plan 路由 + 单一帧内的槽流转」。
//
// 关键实现决策（可证）：
// 1. **帧数据源 = ComputeOutput 返回值 / 显式 GPU 槽**：GPU 节点成功后把
//    `out.gpu.share_buffer()` 写进该输出槽的 `GpuTensor`，并向 CPU 镜像槽下载一份
//    （逐节点对拍 + 回退消费者 + 最终输出都需要 CPU 值）。全程不读
//    `GpuOperator::gpu_output_cache_`（`git grep gpu_output_cache src/.../v3/` 为空）。
// 2. **GPU 槽 = plan.memory 槽号**：`slot_of_value_` 由 `plan.memory.slots` 建；一个
//    槽一份 `Tensor`（CPU）+ 一份 `GpuTensor`（GPU），别名复用沿用计划。
// 3. **按输入数分流**：`arity == 1` ⇒ `forward_device`；`arity > 1` ⇒
//    `forward_multi_device`（concat/detect_head 只有 multi 入口）。计数在
//    `GpuFrameStats::single_device_calls / multi_device_calls`。
// 4. **异常/失败降级**：GPU 分支的 try/catch 覆盖「抛异常」；`failure` 与「结果既无
//    GPU 也无 CPU」也降级；三者都落到同一 CPU 回退（同一 `Tensor&` 语义）并分别计数。
//    回退路径自身再抛异常才是帧失败（V3R1003）——回退没有下一档。
// 5. **逐节点 CPU 参考**：`compare_per_node` 时先跑一遍纯 CPU（与解释器同一
//    forward/forward_multi 路径），按 value 名存快照（槽可能别名复用，不能按槽存），
//    GPU 节点跑完立刻对比并填报告行。
// 6. **惰性 CPU 镜像（T6 M1，缺省）**：GPU 节点成功后只把结果留在 GPU 槽（本来就驻留），
//    CPU 镜像只在「真要读 CPU 值」时物化 —— `plan.outputs`、回退前的输入镜像、
//    `compare_per_node` 对拍。eager 轨道（`eager_downloads` / `MYLIB_V3_GPU_EAGER=1`）
//    保持改前「每节点下载」语义，供同一二进制 A/B。**输出逐字节相同**（见 gpu_executor.h
//    与 `[LAZY-*]` 用例）。
// 7. **命令批（T6 M2，缺省关）**：`batch_effective_`（`batch_kernels` / `MYLIB_V3_GPU_BATCH`）
//    为真时帧初 `begin_batch()`、帧末（④，下载 outputs 之前）`end_batch_submit()`，
//    帧内全部 dispatch 只录制。批内**不得**有 CPU 读回：故惰性轨道在批模式下连
//    `plan.outputs` 的物化也推到关批之后。批是否真合上用 `GpuFrameStats::batch.flushes`
//    取证（目标 0）；回退前镜像物化 / eager 轨道的逐节点下载会强制 flush（结果仍正确）。
//    批状态由 `frame_batch`（RAII）收口，任何早退都不会留下开着的批。
// 8. **子批（T6 M3，缺省关；只在批生效时作用）**：`batch_chunk_effective_ >= 2` 时每 K 个
//    节点做一次 `end_batch_submit()` + `begin_batch()`（**整节点边界**切；末节点后不切，
//    交给 ④）。动机是 M2 的负结果：整帧一批时批内释放的中间缓冲要在批尾才
//    `retire_until(seq-1)`，150–170 个缓冲整帧驻留 ⇒ 显存约翻倍、帧时约 2×。子批让每段
//    结束时退役上一段的缓冲 ⇒ 峰值显存有界。批只改提交时机 ⇒ `outputs` 仍逐字节不变
//    （`[BATCH-D2]` 用 K=0/2/4/8 对拍）；flush 计数口径不变（子批判点不计 flush）。

#include "AI/neural_network/v3/run/gpu_executor.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <sstream>
#include <utility>

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/core/layout.h"
#include "AI/neural_network/gpu/compute_io.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/v3/run/profile_layer.h"  // T2：关闭态整段为空（C1）
#include "rhi/fp16_env.h"

// 开关宏由上面的 profile_layer.h → profile_switch.h 定义，故必须放在它之后。
#if MYLIB_V3_PROFILE
#include <atomic>  // 帧序号进程级取号器（关闭态不引入，C1）
#endif

namespace AI::neural_network::v3::run {

// T2 性能调试层（关闭态为空 inline；开/关共用同一份源码）
namespace profile = ::AI::neural_network::v3::profile;

namespace {

using compute::compute_device;
namespace gpu_ns = AI::neural_network::gpu;

// T10：CPU 镜像直写开关（与 train_session.cpp 的 env_switch_on 同名同口径：
// 缺省开；仅精确 "0" 回退 download_from_gpu + Tensor(shape, host) 的旧两拷路径）。
bool materialize_direct_enabled() noexcept {
    const char* e = std::getenv("MYLIB_V3_TRAIN_MATERIALIZE_DIRECT");
    if (e == nullptr) return true;
    return std::string(e) != "0";
}

// ── 数值度量（与 tests/ai/neural_network/v3/test_op_parity_common.h 同口径） ──
// 朴素 ULP：fp32 位型到单调整型的映射（跨 0/负数正确）。
std::uint32_t ulp_diff(float a, float b) {
    std::uint32_t ia = 0;
    std::uint32_t ib = 0;
    std::memcpy(&ia, &a, sizeof(ia));
    std::memcpy(&ib, &b, sizeof(ib));
    const auto map = [](std::uint32_t x) -> std::uint32_t {
        return (x & 0x80000000u) ? (0x80000000u - (x & 0x7fffffffu)) : (x | 0x80000000u);
    };
    const std::uint32_t ma = map(ia);
    const std::uint32_t mb = map(ib);
    return ma > mb ? (ma - mb) : (mb - ma);
}

struct Measured {
    bool bit_equal = false;
    bool shape_mismatch = false;
    std::size_t elems = 0;
    std::size_t diff_elems = 0;
    double max_abs = 0.0;
    double max_rel = 0.0;
    std::uint32_t max_ulp = 0;
    std::uint32_t ulp_good = 0;  // |ref| ≥ 5e-2（良态主口径）
};

Measured measure(const Tensor& got, const Tensor& ref) {
    Measured m;
    m.elems = ref.size();
    if (got.size() != ref.size()) {
        m.shape_mismatch = true;
        return m;
    }
    m.bit_equal = ref.size() > 0 &&
                  std::memcmp(got.data(), ref.data(), ref.size() * sizeof(float)) == 0;
    const float* g = got.data();
    const float* r = ref.data();
    for (std::size_t i = 0; i < ref.size(); ++i) {
        const double rr = static_cast<double>(r[i]);
        const double gg = static_cast<double>(g[i]);
        const double d = std::fabs(gg - rr);
        if (d != 0.0) ++m.diff_elems;
        if (d > m.max_abs) m.max_abs = d;
        const std::uint32_t u = ulp_diff(g[i], r[i]);
        if (u > m.max_ulp) m.max_ulp = u;
        const double ar = std::fabs(rr);
        if (ar >= 5e-2 && u > m.ulp_good) m.ulp_good = u;
        if (ar >= 1e-3) {
            const double rel = d / ar;
            if (rel > m.max_rel) m.max_rel = rel;
        }
    }
    return m;
}

mylib::result<Tensor> failure(const std::string& msg) {
    return mylib::result<Tensor>::failure(mylib::error_code::internal_error, msg);
}

// ── 惰性镜像的算子审计闸（显式白名单；白名单外一律保守 = 保持改前的每节点下载）──
//
// 判定对象：某 `op_key` 的**GPU 成功路径**是否会读 `ComputeInput::cpu`（形状/上传/几何）。
// 审计依据（逐条读码，行号为本次改动时点；全部为**成功路径**，不含 GPU 失败后的 CPU 回退）：
//
//   conv2d          conv2d_operator.cpp:1475-1485 — 只走 run_gpu_forward(in)（看 in.gpu）；
//                   in.cpu 仅出现在 `!has_cpu() ⇒ failure` 的回退入口。
//   conv_bn_silu    conv_bn_silu_operator.cpp:487 — 同型（in.cpu 只在回退分支）。
//   batch_norm      batch_norm_operator.cpp:726-733 — 同型。
//   silu            silu_operator.cpp:84-91 — 同型。
//   dense           dense_operator.cpp:487 — 同型。
//   concat          concat_operator.cpp:604-650 — 形状**优先** gpu.has_shape()，`in.cpu`
//                   只是后备（本仓 GPU 链的产生方都会写 shape，见下）；后备缺失时走它
//                   自己的 cpu_fallback()（自带下载）⇒ 结果仍正确，只是不省。
//   upsample        upsample_operator.cpp:336-347 — in.cpu 只填**CPU 反向缓存**；
//                   几何在 forward_gpu_impl:410-417 由 GpuTensor 的 shape 解析（推理无反向）。
//   max_pool2d      pooling_operator.cpp:1065-1075 + forward_gpu_impl:1019-1033 —
//                   形状**优先本轮输入张量的 shape**（A1 修正），in.cpu 仅预填。
//   c2f             c2f_operator.cpp:750-753 — 4D 形状优先 gpu.shape()，cpu 是后备；
//                   :706/:725 的 in.cpu 属于「入口条件不满足 ⇒ CPU 前向」的回退分支。
//   sppf            sppf_operator.cpp:422-473 — 自身只把 `in` 转交 cv1 conv；子链一律
//                   `ComputeInput::from_gpu`（:476-519）⇒ 改前就不带 cpu 镜像。
//   detect_head     detect_head_operator.cpp:1085-1095 — 4D 形状优先 gpu.shape()；
//                   :1126 的 in.cpu 属于 cpu_fallback（自带下载）。
//   channel_slice   channel_slice_operator.cpp:117-170 — GPU 输入只要求
//                   gpu_in.has_shape()（c2f 内部已 set_shape）；:160 的 in.cpu 是后备。
//                   ⚠️ 注册表里的 op_key 是 **`_channel_slice`**（带下划线）。
//   elementwise_add elementwise_add_operator.cpp:294-321 — gpu 输入共享 buffer；
//                   in.cpu 只用于「本就来自 CPU 的操作数」的自传（:298）；:253 属回退分支。
//                   ⚠️ 注册表里的 op_key 是 **`_elementwise_add`**（带下划线）。
//
// 故意**不进**白名单（= 保持改前的每节点下载，宁可少省）：`activation`（v3 键，
// relu/sigmoid/tanh/leaky_relu 同一入口；activation_operator.cpp:165-178 本轮未逐行审计）、
// `avg_pool2d`/`attention`/`_layout_adaptor_*`（v3 未注册或未独立审计）。
// office@640 的 37 个节点无一属于这些键。
//
// 支撑「形状后备不会真的被用到」的**产生方**证据（它们都给 GPU 输出 set_shape）：
//   conv2d:1141/1374、batch_norm:720、silu:128、concat:817、c2f:1106、sppf:582、
//   upsample:486、channel_slice:197、elementwise_add:155、pooling:1057
//   （pooling_operator.cpp:63-66 的注释也把这条写成「本仓 GPU 链上的产生方都会写 shape」）。
//
// 结论：office/YOLO 计划出现的算子都**不在成功路径上依赖 in.cpu** ⇒ 惰性安全。
// 但按「宁可少省几家，也不许出错误结果」：**白名单之外的 op_key 一律保持 eager**
//（本节点输入先物化再调 GPU，等价改前行为）。office@640 的 37 个节点全部命中白名单
//（7 conv2d + 7 batch_norm + 7 silu + 8 c2f + sppf + detect_head + 4 concat + 2 upsample）。
bool op_gpu_path_never_needs_cpu_input(const std::string& op_key) {
    static const std::set<std::string> kAudited = {
        "conv2d",       "batch_norm", "silu",     "dense",      "concat",
        "upsample",     "max_pool2d", "c2f",      "sppf",       "detect_head",
        "pose_head",    "_channel_slice", "_elementwise_add",   "conv_bn_silu",
    };
    return kAudited.count(op_key) != 0;
}


// fp16 两轨的显式钉住（RAII 复原：异常/提前返回都不遗留全局状态）
class fp16_pin_scope {
public:
    fp16_pin_scope(bool fp16, const std::string& track)
        : saved_legacy_(rhi::fp16_legacy_fp32),
          saved_override_(rhi::g_dx12_native_fp16_avail_override.load(
              std::memory_order_relaxed)) {
        if (!fp16) return;
        if (track == "B") {
            // 路线 B：强制 DXC native（cs_6_2）
            rhi::fp16_legacy_fp32 = false;
            rhi::g_dx12_native_fp16_avail_override.store(1, std::memory_order_relaxed);
        } else {
            // 路线 A：fp32 算 + fp16 存（不钉则 DXC 可用时会自动选 native）
            rhi::fp16_legacy_fp32 = true;
        }
        active_ = true;
    }
    ~fp16_pin_scope() {
        if (!active_) return;
        rhi::fp16_legacy_fp32 = saved_legacy_;
        rhi::g_dx12_native_fp16_avail_override.store(saved_override_,
                                                     std::memory_order_relaxed);
    }
    fp16_pin_scope(const fp16_pin_scope&) = delete;
    fp16_pin_scope& operator=(const fp16_pin_scope&) = delete;

private:
    bool saved_legacy_ = false;
    int saved_override_ = -1;
    bool active_ = false;
};

// ── T6 M2：帧级命令批（每帧一次 begin_batch → 帧末 end_batch_submit）──────────────
//
// 为什么必须是 RAII：`run_frame` 有十几处早退（V3R1001/1002/1005/1015…）。**任何**一处
// 早退留下一个还开着的批，都会让下一次 `begin_batch()` 被拒（`compute_shader.h:249-258`
// 打印「存在未等待的延迟提交」/「已在批次录制中」）⇒ 后续帧静默退化成「无批」，且本帧
// 已录制的 dispatch 永远不执行（读到的是**未计算的显存**）。故批的收口只能靠析构兜底，
// 与 `parallel_inference_engine.cpp` 的 `frame_gpu_scope`（batch_open + 析构
// `end_batch_submit`）同型。
//
// 观测口径：`calls`/`submits` 是**真实调用**次数（begin 被拒则 calls=0），
// flush 次数由 `batch_flush_probe` 读 `diagnostics::gpu_flush_count()` 增量得到。
class frame_batch {
public:
    frame_batch(rhi::compute_shader_dispatcher* disp, GpuBatchFrameStats* st)
        : disp_(disp), st_(st) {
        if (!disp_) return;
        // 已有批开着（本进程其它路径遗留）：**不抢别人的批**，静默走逐节点提交。
        // （`begin_batch` 在已开批时只告警不重置，若不先判这里会误认成「自己开的」。）
        if (disp_->is_batching()) return;
        disp_->begin_batch();
        if (disp_->is_batching()) {
            active_ = true;
            if (st_) ++st_->calls;
        }
    }
    ~frame_batch() {
        if (!active_ || !disp_) return;
        if (st_) ++st_->submits;
        (void)disp_->end_batch_submit();  // 早退兜底（正常路径已显式关批 ⇒ 此处不执行）
    }
    frame_batch(const frame_batch&) = delete;
    frame_batch& operator=(const frame_batch&) = delete;

    bool active() const noexcept { return active_; }

    // 显式关批（**下载 outputs 之前**）。false = 批尾提交失败 ⇒ 帧必须失败
    //（提交失败时批内写入对 CPU 不可见，继续下载会交出未计算/半计算的字节）。
    bool submit(std::string& err) {
        if (!active_ || !disp_) return true;
        active_ = false;  // 先清：析构不再重复提交
        if (st_) ++st_->submits;
        const rhi::compute_result r = disp_->end_batch_submit();
        if (!r.success) {
            err = r.error_message.empty() ? std::string("end_batch_submit 失败")
                                          : r.error_message;
            return false;
        }
        return true;
    }

    // T6 M3 子批：关批之后重开。false = begin_batch 被拒/失败 —— 此时本帧后续
    // dispatch 会静默退回「逐节点提交」，档位与实际执行不一致 ⇒ 调用方必须判帧失败
    //（与 submit 失败同给 V3R1016，绝不把混合档的读数当子批读数）。
    bool restart(std::string& err) {
        if (!disp_) return false;
        disp_->begin_batch();
        if (!disp_->is_batching()) {
            err = "begin_batch 被拒绝（子批重开失败）";
            return false;
        }
        active_ = true;
        if (st_) ++st_->calls;
        return true;
    }

private:
    rhi::compute_shader_dispatcher* disp_ = nullptr;
    GpuBatchFrameStats* st_ = nullptr;
    bool active_ = false;
};

// 帧内 flush 探针：批内只要发生一次「CPU 读回」被强制同步，`diagnostics::gpu_flush_count()`
// 就 +1（`compute_context.h:402/444/510` 的 `note_batch_flush`）。差值 = 本帧被拆了几次批。
// 只读一个进程级累计计数 ⇒ 不改任何控制流；非批模式不创建（零开销）。
class batch_flush_probe {
public:
    explicit batch_flush_probe(std::uint64_t* out) noexcept
        : out_(out), base_(AI::neural_network::diagnostics::gpu_flush_count()) {}
    ~batch_flush_probe() {
        if (out_) *out_ = delta();
    }
    batch_flush_probe(const batch_flush_probe&) = delete;
    batch_flush_probe& operator=(const batch_flush_probe&) = delete;

    std::uint64_t delta() const noexcept {
        const std::uint64_t now = AI::neural_network::diagnostics::gpu_flush_count();
        return now >= base_ ? now - base_ : 0;
    }

private:
    std::uint64_t* out_ = nullptr;
    std::uint64_t base_ = 0;
};

// T2 修复轮（必修 1）：GPU 帧序号的**进程级取号器**。
//
// 为什么不再是实例成员：`GpuExecSession` 是「一台会话服务多帧」的对象，但 bench 的两
// 条臂/多轮各自 new 一台会话 ⇒ 实例成员从 1 起会让两个会话的帧号撞车，profile 的
// `(frame,node)` 就成了跨会话混叠的键（实测 frames.csv 8 行只有 {1,2,3,4} 四个值，
// frame=1 背了 74 行）。T5 的帧级归因必须建立在**全局唯一**的帧号上。
//
// 形态：函数内 static ⇒ 首次使用时构造、进程退出时销毁，天然避开静态初始化顺序
// 问题（本 TU 里的调用点都在运行期，不在任何静态初始化器里）。fetch_add ⇒ 并发
// 多会话也唯一、无锁、无撕裂。
//
// C1：整段在 `#if MYLIB_V3_PROFILE` 内 ⇒ 关闭态连计数器名都不进 .obj；调用点的宏
// 在关闭态展开为 `((void)0)`，实参（本函数的调用表达式）在预处理期即被丢弃。
#if MYLIB_V3_PROFILE
std::uint64_t next_profile_frame_seq() noexcept {
    static std::atomic<std::uint64_t> counter{1};  // 帧号起点保持 1（既有口径）
    return counter.fetch_add(1, std::memory_order_relaxed);
}
#endif

}  // namespace

// ── 会话实现 ────────────────────────────────────────────────────────────────
class GpuExecSession::Impl {
public:
    Impl(const ExecPlan& plan, const GpuExecOptions& opts) : plan_(plan), opts_(opts) {
        // T6 M1：惰性 CPU 镜像的**有效档位**。优先级：`compare_per_node`（逐节点对拍
        // 必须有每节点 CPU 镜像）> 环境变量（同二进制 A/B，零重建）> 显式选项。
        // env 只认 "0"/"1"：拼写错误不得静默切换口径（宁可报出「没换档」）。
        eager_effective_ = opts_.eager_downloads;
        if (const char* e = std::getenv("MYLIB_V3_GPU_EAGER")) {
            const std::string v(e);
            if (v == "1") eager_effective_ = true;
            else if (v == "0") eager_effective_ = false;
        }
        if (opts_.compare_per_node) eager_effective_ = true;
        // T6 M2：命令批的**有效档位**（构造期定死）。env 覆盖显式选项，只认 "0"/"1"
        //（同 eager 口径：拼写错误不得静默切换档位）。与 eager 档**正交**：eager 轨道
        // 的逐节点下载会在批内强制 flush（结果仍正确，只是收益消失），故这里不强行
        // 互斥 —— 「哪一档生效」由 `effective_eager_downloads()` / 本函数分别自证。
        batch_effective_ = opts_.batch_kernels;
        if (const char* e = std::getenv("MYLIB_V3_GPU_BATCH")) {
            const std::string v(e);
            if (v == "1") batch_effective_ = true;
            else if (v == "0") batch_effective_ = false;
        }
        // T6 M3：子批粒度。env 覆盖显式选项；只认**纯十进制整数**（strtol 全消费），
        // 拼写错误保留选项值（同 eager/batch 的「不得静默换档」口径）。K<=1 归 0
        //（= 整帧批，M2 语义）；K 上限 65536 只为挡住病态输入（实际节点数 ~37–200）。
        batch_chunk_effective_ = opts_.batch_chunk;
        if (const char* e = std::getenv("MYLIB_V3_GPU_BATCH_CHUNK")) {
            const std::string v(e);
            char* end = nullptr;
            const long parsed = std::strtol(v.c_str(), &end, 10);
            if (end && *end == '\0' && !v.empty() && parsed >= 0 && parsed <= 65536) {
                batch_chunk_effective_ = static_cast<int>(parsed);
            }
        }
        if (batch_chunk_effective_ < 2) batch_chunk_effective_ = 0;  // 0/1 = 整帧批
        // 批关 ⇒ 子批无意义：对外档位报 0（帧循环也不会切）。
        if (!batch_effective_) batch_chunk_effective_ = 0;
        auto& ctx = compute::compute_context::instance();
        // G4：AI compute 恒 preferred=directx12（候选链 {dx12, gl}，vk 由
        // compute_context 内部 excluded）；GL 入选 ⇒ 后端计划整体 CPU。
        if (!ctx.initialize(rhi::backend_type::directx12)) {
            error_ = "compute_context 初始化失败: " + ctx.last_error();
        }
        dev_plan_ = compile::build_gpu_device_plan(plan_);
        for (const auto& s : plan_.memory.slots) slot_of_value_[s.value] = s.slot;
        slots_ = plan_.memory.slots.size();

        // 权重驻留前置：路由为 dx12 的算子设 RHI；其余显式置 CPU（防御上一会话遗留）
        for (std::size_t i = 0; i < plan_.nodes.size(); ++i) {
            auto& op = plan_.operators[i];
            if (!op) continue;
            auto* gop = dynamic_cast<gpu_ns::GpuOperator*>(op.get());
            if (!gop) continue;
            const bool gpu_route =
                i < dev_plan_.routes.size() &&
                dev_plan_.routes[i].exec_backend == "dx12";
            gop->set_compute_device(gpu_route ? compute_device::RHI : compute_device::CPU);
        }
    }

    bool available() const noexcept { return dev_plan_.available; }
    const std::string& error() const noexcept { return error_; }
    const std::string& device_summary() const noexcept {
        return dev_plan_.device_summary;
    }
    const compile::GpuDevicePlan& device_plan() const noexcept { return dev_plan_; }
    // T6 M1 修复轮：失败帧的诊断出口（见头文件）。只读、无副作用。
    int last_frame_mirror_failure_nodes() const noexcept { return last_mirror_failure_nodes_; }
    bool effective_eager_downloads() const noexcept { return eager_effective_; }
    bool effective_batch_kernels() const noexcept { return batch_effective_; }
    int effective_batch_chunk() const noexcept { return batch_chunk_effective_; }
    const GpuBatchFrameStats& last_frame_batch() const noexcept { return last_batch_; }

    // 权重驻留：bind_weights 之后逐节点上传（等价 v1 warm_prologue_params），
    // 帧内不再上传、跨帧共享。失败不改变帧语义（算子内 ensure 仍会再试）。
    mylib::result<void> upload_weights() {
        auto& ctx = compute::compute_context::instance();
        if (!dev_plan_.available || !ctx.available()) {
            return mylib::result<void>::success();
        }
        for (std::size_t i = 0; i < plan_.nodes.size(); ++i) {
            if (i >= dev_plan_.routes.size()) break;
            if (dev_plan_.routes[i].exec_backend != "dx12") continue;
            auto& op = plan_.operators[i];
            if (!op) continue;
            auto* gop = dynamic_cast<gpu_ns::GpuOperator*>(op.get());
            if (!gop) continue;
            // 权重驻留失败不在这里判死：算子 forward 内 ensure 会再试一次，
            // 仍失败则由 GPU 分支的 failure 降级为「该节点回退 CPU + 计数」。
            // 性能调试层（T2）P1 修复轮：**传输级证据的真实来源**。权重上传全部经过
            // compute_context::upload_to_gpu（其内 note_bytes_up 记 size_bytes），故这里
            // 取该计数的增量作为本次驻留真实上传字节 —— 不是估算、不重复记账，且
            // 关闭态 `V3PROF_NOTE_UPLOAD` 展开为 ((void)0)。包在 #if 内是为了连取增量
            // 的那两次读（含互斥）都不落在关闭态热路径上。
#if MYLIB_V3_PROFILE
            const std::uint64_t prof_up_before =
                AI::neural_network::diagnostics::gpu_bytes_up();
#endif
            gop->warm_prologue_params(LayoutKind::image);
            ++weight_resident_nodes_;
#if MYLIB_V3_PROFILE
            const std::uint64_t prof_up_after =
                AI::neural_network::diagnostics::gpu_bytes_up();
            if (prof_up_after > prof_up_before) {
                V3PROF_NOTE_UPLOAD(prof_up_after - prof_up_before);
            }
#endif
        }
        weights_uploaded_ = true;
        return mylib::result<void>::success();
    }

    mylib::result<GpuFrameReport> run_frame(const std::vector<Tensor>& inputs) {
        // T6 M1 修复轮：失败帧不返回 report ⇒ 镜像物化失败计数另存会话侧快照，
        // 每次入口清零（只描述最近一帧；先于任何早退，避免留下上一帧的残值）。
        last_mirror_failure_nodes_ = 0;
        last_batch_ = GpuBatchFrameStats{};  // T6 M2：同型，只描述最近一帧
        if (plan_.variant != PlanVariant::infer) {
            return mylib::result<GpuFrameReport>::failure(
                mylib::error_code::invalid_argument,
                "V3R1006 GPU 执行器只服务 infer 变体（train 走 T7 训练路径）");
        }
        if (inputs.size() != plan_.input_values.size()) {
            return mylib::result<GpuFrameReport>::failure(
                mylib::error_code::invalid_argument,
                "V3R1001 输入数 " + std::to_string(inputs.size()) + " ≠ 计划输入数 " +
                    std::to_string(plan_.input_values.size()));
        }
        auto& ctx = compute::compute_context::instance();
        GpuFrameReport report;
        report.stats.node_count = static_cast<int>(plan_.nodes.size());
        report.stats.weight_resident_nodes = weight_resident_nodes_;
        if (!dev_plan_.available) ++report.stats.gpu_plan_fallback;

        // 槽表（GPU 槽 = plan.memory 槽号，不引入第二套编号）
        //
        // T6 M1：就绪态拆**双态**（不再只有一个 `ready`）：
        //   ready[s]     = 该槽的**值**已就绪（改前语义；GPU-only 值也算就绪）；
        //   gpu_ready(s) = `gpu_slots[s].has_gpu_buffer()`（本来就按缓冲判，不另立数组）；
        //   cpu_ready[s] = 该槽的 **CPU 镜像**已物化（惰性轨道下多数节点为 0）。
        // 另加两份**按 value 名**的簿记（槽号会因 `plan.memory.slots` 别名复用而串味）：
        //   owner[s]       = 该槽当前承载的 value 名（物化前的别名守卫）；
        //   mirror_done    = 已物化过 CPU 镜像的 value 名集合（幂等键）。
        FrameSlots fs;
        fs.cpu.resize(slots_);
        fs.gpu.resize(slots_);
        fs.ready.assign(slots_, 0);
        fs.cpu_ready.assign(slots_, 0);
        fs.owner.resize(slots_);
        auto& cpu_slots = fs.cpu;
        auto& gpu_slots = fs.gpu;
        auto& ready = fs.ready;
        auto& cpu_ready = fs.cpu_ready;

        // 帧末要交出的值（惰性轨道：这些 value 一产出就必须物化，见下方成功分支）
        std::set<std::string> output_values(plan_.outputs.begin(), plan_.outputs.end());

        for (std::size_t i = 0; i < inputs.size(); ++i) {
            const int slot = slot_of(plan_.input_values[i]);
            if (slot < 0) {
                return mylib::result<GpuFrameReport>::failure(
                    mylib::error_code::invalid_argument,
                    "V3R1002 图输入不在内存计划: " + plan_.input_values[i]);
            }
            const auto s = static_cast<std::size_t>(slot);
            cpu_slots[s] = inputs[i];
            ready[s] = 1;
            cpu_ready[s] = 1;                       // 图输入本来就在 CPU
            fs.owner[s] = plan_.input_values[i];
            fs.mirror_done.insert(plan_.input_values[i]);
        }

        // ① 纯 CPU 参考档（诊断门）：先跑，GPU 状态不参与
        std::map<std::string, Tensor> ref_by_value;
        mylib::result<std::vector<Tensor>> ref_out =
            mylib::result<std::vector<Tensor>>::success(std::vector<Tensor>{});
        if (opts_.compare_per_node) {
            ref_out = run_cpu_pass(inputs, &ref_by_value);
            if (!ref_out.ok()) {
                return mylib::result<GpuFrameReport>::failure(ref_out.error(),
                                                             ref_out.message());
            }
        }

        // ② fp16 轨道钉住（RAII；异常/提前返回都复原）
        const fp16_pin_scope pin(opts_.fp16, opts_.fp16_track);

        // 性能调试层（T2）：帧级登记。GPU 时间轴（T1 的 rhi::debug::perf_timeline）
        // 经本层的弱挂接点消费；未挂接时全部 no-op。关闭态整段在预处理期消失。
#if MYLIB_V3_PROFILE
        const auto prof_frame_t0 = std::chrono::steady_clock::now();
        // 本帧的帧号在**帧首一次性取号**，帧内所有插桩点共用同一个值（同一帧的逐节点行
        // 与帧级行必须落在同一个 frame 上）。取号器是进程级全局的 ⇒ 同一会话的第 N 帧
        // 与新建会话的第 1 帧不会撞号。关闭态本整段消失，取号不发生（C1/零开销）。
        const std::uint64_t prof_frame_seq = next_profile_frame_seq();
#endif
        V3PROF_FRAME_SUBMITTED(prof_frame_seq);
        V3PROF_TL_BEGIN_FRAME();

        // ③ GPU 帧（逐节点顺序；回退在节点内就地发生）
        //
        // T6 M2：**帧初开批**。只在「计划真的进了 GPU」且批档打开时开：整计划 CPU 回退
        // （`dev_plan_.available == false`）时开批毫无意义，只会给帧时加一段空批提交。
        // 声明顺序 = 析构的逆序：probe 先建 ⇒ 后析构 ⇒ 它的最终 flush 计数包含批的收口。
        std::unique_ptr<batch_flush_probe> flush_probe;
        std::unique_ptr<frame_batch> batch;
        if (batch_effective_ && dev_plan_.available) {
            flush_probe = std::make_unique<batch_flush_probe>(&last_batch_.flushes);
            batch = std::make_unique<frame_batch>(ctx.dispatcher(), &last_batch_);
        }
        // T6 M3：子批粒度（0 = 不切）。只有批**真的开起来**才切：batch 为空或
        // begin_batch 被拒（批未激活）时本帧就是逐节点提交，切点无所依附。
        const int chunk_k = (batch && batch->active()) ? batch_chunk_effective_ : 0;
        int nodes_in_chunk = 0;  // 本子批已完成的节点数（按节点计数，不按 dispatch 数）

        // ③ GPU 帧（逐节点顺序；回退在节点内就地发生）
        for (std::size_t i = 0; i < plan_.nodes.size(); ++i) {
            const PlanNode& pn = plan_.nodes[i];
            const compile::GpuRoute& route = dev_plan_.routes[i];
            // T2 调试层：宏形态 ⇒ 关闭态（MYLIB_V3_PROFILE==0）在预处理期整段消失，
            // 连类型名/函数名都不进 .obj 元数据；开启态才是真实计时与打点。
#if MYLIB_V3_PROFILE
            const auto prof_t0 = std::chrono::steady_clock::now();
            const profile::transfer_totals prof_before = V3PROF_TRANSFERS();
            // P1 修复轮：上传字节的**唯一权威来源**是 compute_context 内
            // diagnostics::note_bytes_up（口径 = GpuTensor::size_bytes）。算子的
            // ensure_params_on_gpu / from_cpu 自传都在算子内部完成（本层不可改），
            // 故这里取该计数在**本节点窗口**内的增量 —— 真实发生过的上传，不估算。
            const std::uint64_t prof_up_before =
                AI::neural_network::diagnostics::gpu_bytes_up();
            const std::uint32_t prof_mark = V3PROF_TL_BEGIN_MARK(pn.name.c_str());
#endif
            GpuNodeReport row;
            row.node = static_cast<int>(i);
            row.name = pn.name;
            row.op_key = pn.op_key;
            row.arity = route.arity;
            row.backend = "cpu";
            row.fell_back = true;

            // 取入（端口字典序 = 执行取入序）
            std::vector<int> in_slots;
            in_slots.reserve(pn.inputs.size());
            // 与 in_slots 同序的 value 名：惰性镜像按 **value 名** 记账（槽号会别名复用）
            std::vector<std::string> in_values;
            in_values.reserve(pn.inputs.size());
            std::string in_err;
            for (const auto& [port, vname] : pn.inputs) {
                (void)port;
                const int slot = slot_of(vname);
                if (slot < 0) {
                    in_err = "V3R1002 节点 " + pn.name + " 的输入值不在内存计划: " + vname;
                    break;
                }
                if (!ready[static_cast<std::size_t>(slot)]) {
                    in_err = "V3R1002 节点 " + pn.name + " 的输入值未就绪: " + vname;
                    break;
                }
                in_slots.push_back(slot);
                in_values.push_back(vname);
            }
            if (!in_err.empty()) {
                return mylib::result<GpuFrameReport>::failure(
                    mylib::error_code::invalid_argument, in_err);
            }
            const int out_slot = out_slot_of(pn);
            if (out_slot < 0) {
                return mylib::result<GpuFrameReport>::failure(
                    mylib::error_code::invalid_argument,
                    "V3R1002 节点 " + pn.name + " 的输出值不在内存计划");
            }

            bool gpu_done = false;
            auto op = plan_.operators[i];
            if (!op) {
                return mylib::result<GpuFrameReport>::failure(
                    mylib::error_code::internal_error,
                    "V3R1005 节点 " + pn.name + " 无算子实例");
            }

            if (route.exec_backend == "dx12") {
                // 惰性轨道 + **白名单外**算子：本节点可能读 `in.cpu`（未审计）⇒ 保守起见
                // 先把它每个输入槽的 CPU 镜像物化出来（等价改前行为）。白名单内算子的
                // 「成功路径不依赖 in.cpu」逐条依据见 `op_gpu_path_never_needs_cpu_input`。
                if (!eager_effective_ && !op_gpu_path_never_needs_cpu_input(pn.op_key)) {
                    std::string merr;
                    if (!ensure_input_mirrors(in_slots, in_values, fs, report.stats, merr)) {
                        ++report.stats.mirror_failure_nodes;
                        ++last_mirror_failure_nodes_;
                        return mylib::result<GpuFrameReport>::failure(
                            mylib::error_code::internal_error,
                            "V3R1015 节点 " + pn.name + " 调 GPU 前物化输入镜像失败（未审计算子 "
                            "需 in.cpu）: " + merr);
                    }
                }

                // 多输入必须走 multi 入口（concat/detect_head 只有它）
                std::vector<gpu_ns::ComputeInput> cis;
                cis.reserve(in_slots.size());
                for (int slot : in_slots) {
                    const auto s = static_cast<std::size_t>(slot);
                    if (gpu_slots[s].has_gpu_buffer()) {
                        // 前层 GPU 输出：共享缓冲（零传输）。
                        // T6 M1：`ci.cpu` **只在镜像已物化时**才带上 —— 惰性轨道下多数
                        // 中间槽没有 CPU 镜像，带一个陈旧的 `cpu_slots[s]` 会让算子把
                        // （别名覆盖后的）旧字节当成输入（这是本次改动最危险的一条）。
                        gpu_ns::ComputeInput ci =
                            gpu_ns::ComputeInput::from_gpu(gpu_slots[s], LayoutKind::image);
                        if (cpu_ready[s]) ci.cpu = cpu_slots[s];
                        cis.push_back(std::move(ci));
                    } else {
                        cis.push_back(
                            gpu_ns::ComputeInput::from_cpu(cpu_slots[s], LayoutKind::image));
                    }
                }

                // fp16 覆盖矩阵：13 键同口径 —— 全部按当前精度状态执行并按 `fp16_nodes`
                // 计数；`conv_bn_silu` 自 T6 起有 fp16 存储核（路线 A，无 native 源 ⇒ 只计
                // `fp16_nodes`、不计 native），与 conv2d/dense 的 native 计数互不冲突。
                // 当前无「显式拒绝 fp16」的键 ⇒ `fp16_unsupported_nodes` 恒 0（字段保留，
                // 供未来新增拒绝算子如实记账）；fallback 语义不变（fp16 轨 GPU 失败照常回退）。
                const bool fp16_here = opts_.fp16;
                if (opts_.fp16) {
                    ++report.stats.fp16_nodes;
                    if (pn.op_key == "conv2d" || pn.op_key == "dense") {
                        ++report.stats.fp16_native_nodes;
                    }
                }

                mylib::result<gpu_ns::ComputeOutput> out =
                    mylib::result<gpu_ns::ComputeOutput>::failure(
                        mylib::error_code::internal_error, "V3R1003 未执行");
                bool threw = false;
                std::string why;
                {
                    const compute::precision_scope precision(fp16_here);
                    try {
                        if (route.multi_entry) {
                            ++report.stats.multi_device_calls;
                            out = op->forward_multi_device(cis);
                        } else {
                            ++report.stats.single_device_calls;
                            out = op->forward_device(cis[0]);
                        }
                    } catch (const std::exception& e) {
                        threw = true;
                        why = std::string("gpu_exception: ") + e.what();
                    } catch (...) {
                        threw = true;
                        why = "gpu_exception: 未知异常";
                    }
                }

                if (threw) {
                    // R5：GPU 抛异常 ⇒ 该节点回退 CPU + 计数，绝不崩
                    ++report.stats.gpu_exception_fallback_nodes;
                    row.fallback_reason = why;
                } else if (!out.ok()) {
                    ++report.stats.gpu_fail_fallback_nodes;
                    row.fallback_reason = "gpu_failure: " + out.message();
                } else if (out.value().has_gpu()) {
                    // **帧数据 = 返回值**（不读 gpu_output_cache_）
                    const auto os = static_cast<std::size_t>(out_slot);
                    const std::string& out_value = pn.outputs.begin()->second;
                    gpu_slots[os] = out.value().gpu.share_buffer();
                    ready[os] = 1;  // 值就绪（GPU-only 也算）；CPU 镜像另由 cpu_ready 表示
                    // 该槽现在属于新 value：旧镜像（可能来自别名前驱）必须立刻失效，
                    // 否则 `cpu_ready[os]` 会让后续消费者拿到覆盖前的旧字节。
                    cpu_ready[os] = 0;
                    fs.owner[os] = out_value;
                    fs.mirror_done.erase(out_value);
                    // 惰性轨道：只有「帧末要交出的输出」才立刻物化；其余中间张量留在
                    // GPU 槽（本来就驻留），等真正的 CPU 消费者按需物化。
                    // eager 轨道（含 compare_per_node）恒 true ⇒ 与改前逐节点下载一致。
                    // T6 M2：**批模式下一律不在这里物化**（包括 outputs）—— 此刻批还开着，
                    // `download_from_gpu` 会 `flush_batch_if_active` 强制同步 ⇒ 该节点把
                    // 批拆了（flush+1），批的收益被逐节点同步吃掉。输出的物化统一推迟到
                    // ④ 关批之后（惰性轨道原本就有这条兜底路径，见 ④ 的 `!cpu_ready`）。
                    const bool want_mirror_now =
                        eager_effective_ ||
                        (output_values.count(out_value) != 0 && !batch_effective_);
                    if (!want_mirror_now) {
                        ++report.stats.deferred_nodes;
                        gpu_done = true;
                        row.backend = "dx12";
                        row.gpu = true;
                        row.fell_back = false;
                        ++report.stats.gpu_nodes;
                    } else {
                        std::string derr;
                        if (ensure_cpu_mirror(out_slot, out_value, /*on_demand=*/false, fs,
                                              report.stats, derr)) {
                            gpu_done = true;
                            row.backend = "dx12";
                            row.gpu = true;
                            row.fell_back = false;
                            ++report.stats.gpu_nodes;
                        } else {
                            ++report.stats.gpu_fail_fallback_nodes;
                            row.fallback_reason = "download_failure: " + derr;
                            gpu_slots[os] = gpu_ns::GpuTensor();
                        }
                    }
                } else if (out.value().has_cpu()) {
                    // 算子内部回退（例如本次无 GPU 入口 / 设备条件不满足）
                    ++report.stats.gpu_internal_cpu_nodes;
                    row.fallback_reason = "operator_internal_cpu";
                } else {
                    ++report.stats.gpu_fail_fallback_nodes;
                    row.fallback_reason = "empty_output";
                }
            } else {
                // 计划级 CPU 节点：如实计数（no_gpu_entry / plan_backend=cpu /
                // gpu_plan_fallback）
                if (route.reason == "no_gpu_entry" ||
                    route.reason.rfind("plan_backend=", 0) == 0) {
                    ++report.stats.no_gpu_entry_nodes;
                }
                row.fallback_reason = route.reason.empty() ? "plan_cpu" : route.reason;
            }

            if (!gpu_done) {
                // T6 M1：**回退前先把本节点每个输入槽的 CPU 镜像物化**。回退是「同一
                // `Tensor&` 调 op->forward」语义（:563-570 直接取 `cpu_slots`），惰性轨道下
                // 中间槽没有镜像 ⇒ 不物化就会把陈旧的（别名覆盖后的）张量喂给 CPU 前向。
                // 物化自身可能失败 ⇒ 这一档**没有下一档**，给独立错误码 V3R1015 并单独计数
                // （刻意不混入 gpu_fail_fallback_nodes：它不是「GPU 调用失败」）。
                std::string merr_fb;
                if (!ensure_input_mirrors(in_slots, in_values, fs, report.stats, merr_fb)) {
                    ++report.stats.mirror_failure_nodes;
                    ++last_mirror_failure_nodes_;
                    return mylib::result<GpuFrameReport>::failure(
                        mylib::error_code::internal_error,
                        "V3R1015 节点 " + pn.name + " 回退前物化输入镜像失败: " + merr_fb);
                }
                // 回退路径 = 现 CPU 路径（同一 Tensor& 调 op->forward / forward_multi）
                std::vector<Tensor> cinputs;
                cinputs.reserve(in_slots.size());
                for (int slot : in_slots) {
                    cinputs.push_back(cpu_slots[static_cast<std::size_t>(slot)]);
                }
                mylib::result<Tensor> r = failure("V3R1003 未执行");
                try {
                    r = route.multi_entry ? op->forward_multi(cinputs)
                                          : op->forward(cinputs[0]);
                } catch (const std::exception& e) {
                    // 回退没有下一档 ⇒ 帧失败（与执行器 V3R1003 同语义）
                    return mylib::result<GpuFrameReport>::failure(
                        mylib::error_code::internal_error,
                        "V3R1003 节点 " + pn.name + " CPU 回退前向异常: " + e.what());
                } catch (...) {
                    return mylib::result<GpuFrameReport>::failure(
                        mylib::error_code::internal_error,
                        "V3R1003 节点 " + pn.name + " CPU 回退前向未知异常");
                }
                if (!r.ok()) {
                    return mylib::result<GpuFrameReport>::failure(
                        r.error(), "V3R1003 节点 " + pn.name + " CPU 回退前向失败: " +
                                       r.message());
                }
                const auto os = static_cast<std::size_t>(out_slot);
                const std::string prev_owner = fs.owner[os];
                const std::string out_value = pn.outputs.begin()->second;
                cpu_slots[os] = std::move(r).value();
                ready[os] = 1;
                // CPU 产出的值本来就在 CPU ⇒ 镜像已就绪（按 value 名记，供幂等判定）
                cpu_ready[os] = 1;
                fs.owner[os] = out_value;
                fs.mirror_done.insert(out_value);
                // 别名 + 回退：该槽上一任 value 若留下 GPU 缓冲，必须清掉 —— 否则下一个
                // 消费者看到 `has_gpu_buffer()` 就会拿**上一任 value 的显存**当本值输入。
                // 只在本槽确实换主人时清（非别名场景一行不动，eager 轨道行为不变）。
                if (!prev_owner.empty() && prev_owner != out_value) {
                    gpu_slots[os] = gpu_ns::GpuTensor();
                }
                ++report.stats.cpu_nodes;
            }

            // 逐节点对拍（诊断门；回退档必须 bit_equal）
            if (opts_.compare_per_node && !pn.outputs.empty()) {
                auto it = ref_by_value.find(pn.outputs.begin()->second);
                if (it != ref_by_value.end()) {
                    const Measured m =
                        measure(cpu_slots[static_cast<std::size_t>(out_slot)], it->second);
                    row.compared = true;
                    row.bit_equal = m.bit_equal;
                    row.shape_mismatch = m.shape_mismatch;
                    row.elems = m.elems;
                    row.diff_elems = m.diff_elems;
                    row.max_abs = m.max_abs;
                    row.max_rel = m.max_rel;
                    row.max_ulp = m.max_ulp;
                    row.ulp_good = m.ulp_good;
                }
            }
            // 性能调试层（T2）：本节点一行（path=gpu_seq；backend 取实际执行后端）。
#if MYLIB_V3_PROFILE
            V3PROF_TL_END_MARK(prof_mark);
            const std::string prof_backend = row.backend;
            const std::string prof_op_key = row.op_key;
#endif
            report.rows.push_back(std::move(row));
#if MYLIB_V3_PROFILE
            // P1：把本节点窗口内真实发生的上传计入本层的传输账（g_transfers.up），
            // 这样逐算子行与帧级行都拿到真实值（行级口径 = 本窗口增量）。
            {
                const std::uint64_t prof_up_after =
                    AI::neural_network::diagnostics::gpu_bytes_up();
                if (prof_up_after > prof_up_before) {
                    V3PROF_NOTE_UPLOAD(prof_up_after - prof_up_before);
                }
            }
            const profile::transfer_totals prof_after = V3PROF_TRANSFERS();
            const double prof_ms = std::chrono::duration<double, std::milli>(
                                       std::chrono::steady_clock::now() - prof_t0)
                                       .count();
            V3PROF_RECORD_GPU_NODE(
                prof_frame_seq, static_cast<int>(i), prof_op_key.c_str(),
                prof_backend.c_str(), prof_ms,
                prof_after.up >= prof_before.up ? prof_after.up - prof_before.up : 0,
                prof_after.down >= prof_before.down ? prof_after.down - prof_before.down
                                                    : 0);
#endif

            // ── T6 M3：子批判点（**整节点边界**）────────────────────────────────
            // 为什么放在节点体末尾：此刻该节点的全部 dispatch 已录制、其所需的任何
            // CPU 读回（白名单外算子的输入镜像 / 回退前的镜像物化）都已在本节点体内
            // 发生完毕 ⇒ 关批不会把「录制 → 读回」拆到两个提交上（那才是真拆批）。
            // 为什么末节点后不切：帧末 ④ 本来就要关批，再切一次只是多一次空提交。
            // 批只改提交时机 ⇒ 切点不改变任何 kernel/顺序/数据（[BATCH-D2] 对拍）。
            if (chunk_k >= 2 && batch->active()) {
                ++nodes_in_chunk;
                if (nodes_in_chunk >= chunk_k && i + 1 < plan_.nodes.size()) {
                    std::string berr;
                    if (!batch->submit(berr)) {  // 本段提交（批尾一次 fence 等待 + 池退役）
                        return mylib::result<GpuFrameReport>::failure(
                            mylib::error_code::internal_error,
                            "V3R1016 子批提交失败（第 " + std::to_string(i + 1) +
                                " 个节点后 end_batch_submit）: " + berr);
                    }
                    if (!batch->restart(berr)) {  // 立刻重开下一段
                        return mylib::result<GpuFrameReport>::failure(
                            mylib::error_code::internal_error,
                            "V3R1016 子批重开失败（第 " + std::to_string(i + 1) +
                                " 个节点后 begin_batch）: " + berr);
                    }
                    nodes_in_chunk = 0;
                }
            }
        }

        // ④ 关批（**下载 outputs 之前**）—— T6 M2 的唯一显式批尾
        //
        // `end_batch_submit()` 内部是「队列消费 → 批尾一次 submit_and_wait」⇒ 返回成功即
        // 批内全部写入对 CPU 可见，下面的 `ensure_cpu_mirror` 才读得到有效字节。
        // 提交失败绝不能继续下载（会交出未计算/半计算的显存内容）⇒ 该帧直接失败，
        // 错误码 V3R1016（与 M1 的 V3R1015「镜像物化失败」分开，两者失败面不同）。
        if (batch) {
            std::string berr;
            if (!batch->submit(berr)) {
                return mylib::result<GpuFrameReport>::failure(
                    mylib::error_code::internal_error,
                    "V3R1016 帧末批提交失败（end_batch_submit）: " + berr);
            }
        }
        report.stats.batch.calls = last_batch_.calls;
        report.stats.batch.submits = last_batch_.submits;
        report.stats.batch.flushes = flush_probe ? flush_probe->delta() : 0;
        last_batch_.flushes = report.stats.batch.flushes;

        // ⑤ 收输出（按 plan.outputs 收集；GPU 结果已下载为 CPU 镜像）
        report.outputs.reserve(plan_.outputs.size());
        for (const auto& name : plan_.outputs) {
            const int slot = slot_of(name);
            if (slot < 0 || !ready[static_cast<std::size_t>(slot)]) {
                return mylib::result<GpuFrameReport>::failure(
                    mylib::error_code::internal_error,
                    "V3R1002 输出值不在内存计划或未就绪: " + name);
            }
            const auto os = static_cast<std::size_t>(slot);
            // 惰性轨道兜底：输出本应在产生时就物化（成功分支的 `output_values` 判定）；
            // 这一档只为「同一 value 名多处产出/计划形状异常」等意外留一条**正确**的路
            // （失败同样是 V3R1015，绝不把未物化的空张量当输出交出去）。
            if (!cpu_ready[os]) {
                std::string merr;
                if (!ensure_cpu_mirror(slot, name, /*on_demand=*/true, fs, report.stats,
                                       merr)) {
                    ++report.stats.mirror_failure_nodes;
                    ++last_mirror_failure_nodes_;
                    return mylib::result<GpuFrameReport>::failure(
                        mylib::error_code::internal_error,
                        "V3R1015 收输出时物化镜像失败 value=" + name + ": " + merr);
                }
            }
            report.outputs.push_back(cpu_slots[os]);
        }
        (void)ctx;
        V3PROF_TL_END_FRAME();
#if MYLIB_V3_PROFILE
        const double prof_frame_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                      prof_frame_t0)
                .count();
        V3PROF_FRAME_COMPLETED(prof_frame_seq, prof_frame_ms);
#endif
        return mylib::result<GpuFrameReport>::success(std::move(report));
    }

private:
    // 纯 CPU 参考档：与 V3 解释器同一条 forward/forward_multi 路径（同一算子实例）。
    // 逐值快照（槽可能别名复用，不能按槽存）。
    mylib::result<std::vector<Tensor>> run_cpu_pass(
        const std::vector<Tensor>& inputs, std::map<std::string, Tensor>* by_value) {
        std::vector<Tensor> slots(slots_);
        std::vector<char> ready(slots_, 0);
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            const int slot = slot_of(plan_.input_values[i]);
            if (slot < 0) {
                return mylib::result<std::vector<Tensor>>::failure(
                    mylib::error_code::invalid_argument,
                    "V3R1002 图输入不在内存计划: " + plan_.input_values[i]);
            }
            slots[static_cast<std::size_t>(slot)] = inputs[i];
            ready[static_cast<std::size_t>(slot)] = 1;
        }
        for (std::size_t i = 0; i < plan_.nodes.size(); ++i) {
            const PlanNode& pn = plan_.nodes[i];
            auto op = plan_.operators[i];
            if (!op) {
                return mylib::result<std::vector<Tensor>>::failure(
                    mylib::error_code::internal_error,
                    "V3R1005 节点 " + pn.name + " 无算子实例");
            }
            std::vector<Tensor> cinputs;
            cinputs.reserve(pn.inputs.size());
            for (const auto& [port, vname] : pn.inputs) {
                (void)port;
                const int slot = slot_of(vname);
                if (slot < 0 || !ready[static_cast<std::size_t>(slot)]) {
                    return mylib::result<std::vector<Tensor>>::failure(
                        mylib::error_code::invalid_argument,
                        "V3R1002 节点 " + pn.name + " 的输入值不在内存计划/未就绪: " +
                            vname);
                }
                cinputs.push_back(slots[static_cast<std::size_t>(slot)]);
            }
            const int out_slot = out_slot_of(pn);
            if (out_slot < 0) {
                return mylib::result<std::vector<Tensor>>::failure(
                    mylib::error_code::invalid_argument,
                    "V3R1002 节点 " + pn.name + " 的输出值不在内存计划");
            }
            mylib::result<Tensor> r = failure("V3R1003 未执行");
            try {
                r = cinputs.size() > 1 ? op->forward_multi(cinputs) : op->forward(cinputs[0]);
            } catch (const std::exception& e) {
                return mylib::result<std::vector<Tensor>>::failure(
                    mylib::error_code::internal_error,
                    "V3R1003 节点 " + pn.name + " CPU 参考前向异常: " + e.what());
            } catch (...) {
                return mylib::result<std::vector<Tensor>>::failure(
                    mylib::error_code::internal_error,
                    "V3R1003 节点 " + pn.name + " CPU 参考前向未知异常");
            }
            if (!r.ok()) {
                return mylib::result<std::vector<Tensor>>::failure(
                    r.error(),
                    "V3R1003 节点 " + pn.name + " CPU 参考前向失败: " + r.message());
            }
            slots[static_cast<std::size_t>(out_slot)] = r.value();
            ready[static_cast<std::size_t>(out_slot)] = 1;
            if (by_value && !pn.outputs.empty()) {
                (*by_value)[pn.outputs.begin()->second] =
                    std::move(r).value();  // 快照（值拷贝）
            }
        }
        std::vector<Tensor> outs;
        outs.reserve(plan_.outputs.size());
        for (const auto& name : plan_.outputs) {
            const int slot = slot_of(name);
            if (slot < 0 || !ready[static_cast<std::size_t>(slot)]) {
                return mylib::result<std::vector<Tensor>>::failure(
                    mylib::error_code::internal_error,
                    "V3R1002 输出值不在内存计划或未就绪: " + name);
            }
            outs.push_back(slots[static_cast<std::size_t>(slot)]);
        }
        return mylib::result<std::vector<Tensor>>::success(std::move(outs));
    }

    // ── T6 M1：一帧的槽状态（把「值就绪 / CPU 镜像就绪 / 槽归属」分开记账）────────
    // 为什么需要 owner/mirror_done 两份按 value 名的表：`plan.memory.slots` 允许**别名
    // 复用**（exec_plan.h:117-122）⇒ 「槽号」不是「value」的稳定身份。若只按槽号记
    // 「已物化」，被别名覆盖后的槽会让一个从未物化过的 value 被误判成已物化（读到的
    // 是**前一个 value 的字节**）。owner + mirror_done 一起把这条打出来。
    // 也正因为别名，**不能**把惰性实现成「帧末批量下载所有节点」：到时候被覆盖的槽
    // 已经指向别的 value 了。只做**按需**（消费者驱动）物化。
    struct FrameSlots {
        std::vector<Tensor> cpu;              // CPU 槽（镜像；惰性轨道下可能为空）
        std::vector<gpu_ns::GpuTensor> gpu;   // GPU 槽（中间张量本来就驻留）
        std::vector<char> ready;              // 值已就绪（改前语义）
        std::vector<char> cpu_ready;          // 该槽的 CPU 镜像已物化
        std::vector<std::string> owner;       // 该槽当前承载的 value 名（别名守卫）
        std::set<std::string> mirror_done;    // 已物化过镜像的 value 名（幂等键）
    };

    // 物化 CPU 镜像（幂等）：这是 GPU→CPU 读回的**唯一成功出口**。
    // - **先校验 `owner[slot] == value`（槽归属），再判幂等**（T6 M1 修复轮顺序修正）：
    //   `mirror_done` 是按 value 名的**全局**「曾经物化过」集合，而 `cpu_ready` 是槽级的；
    //   若槽已被 CPU 产出覆盖成另一个 value 且该槽 cpu_ready=1，一个**从未**在本槽物化过
    //   的 value 也可能同时命中 `cpu_ready[s] && mirror_done.count(value)` ⇒ 早退会把
    //   **覆盖后新 value 的字节**当成旧 value 交出去（静默错值）。合法计划撞不到
    //   （活值分析保证消费某 value 前其槽不被复用），但「先证明槽属于 value，再谈已物化」
    //   才是正确的不变量顺序。
    // - 低危说明：合法计划下 owner[s]==value 恒成立 ⇒ 前移只多一次字符串比较，不改变
    //   幂等命中率、不产生/减少任何下载（`downloads`/`download_bytes` 数值口径逐字不变）。
    // - `on_demand=true` 表示「惰性按需」（回退前输入镜像 / 帧末兜底），单独计数；
    // - 字节口径 = `GpuTensor::size_bytes()`（fp16 自动减半，与 compute_context 的
    //   diagnostics 记账同一口径）；
    // - 只有**成功**才 `++downloads` / `+= download_bytes`（与改前 :430-432 一致）。
    bool ensure_cpu_mirror(int slot, const std::string& value, bool on_demand, FrameSlots& fs,
                           GpuFrameStats& stats, std::string& err) {
        const auto s = static_cast<std::size_t>(slot);
        if (s >= fs.cpu.size()) {
            err = "槽号越界: " + std::to_string(slot);
            return false;
        }
        if (fs.owner[s] != value) {
            // 别名覆盖：该槽已经承载别的 value ⇒ 从这里下载得到的字节**不是** value。
            // 计划活值分析若正确，不会走到这里（消费某个 value 前它的槽不应被复用）；
            // 走到这里说明计划/簿记不自洽 ⇒ 响亮失败，绝不静默错值。
            err = "槽 " + std::to_string(slot) + " 当前属于 value '" + fs.owner[s] +
                  "'，不是 '" + value + "'（别名覆盖，拒绝物化）";
            return false;
        }
        // 幂等早退（owner 校验之后）：槽确实属于 value，且该 value 的镜像已物化。
        if (fs.cpu_ready[s] && fs.mirror_done.count(value)) return true;
        gpu_ns::GpuTensor& g = fs.gpu[s];
        if (!g.has_gpu_buffer()) {
            err = "槽 " + std::to_string(slot) + " 无 GPU 缓冲可物化（value " + value + "）";
            return false;
        }
        auto& ctx = compute::compute_context::instance();
        if (materialize_direct_enabled()) {
            // T10：直写 Tensor::data()，不再经 g.host_data() 中间镜像二次拷贝
            const std::size_t n = g.element_count();
            std::vector<size_t> shape;
            if (g.has_shape()) shape = g.shape();
            std::size_t expected = 1;
            for (size_t d : shape) expected *= d;
            if (shape.empty() || expected != n) shape = {n};
            Tensor t(shape);
            if (!ctx.download_from_gpu_into(g, t.data(), t.size())) {
                err = ctx.last_error();
                return false;
            }
            fs.cpu[s] = std::move(t);
        } else {
            if (!ctx.download_from_gpu(g)) {
                err = ctx.last_error();
                return false;
            }
            const std::vector<float>& host = g.host_data();
            std::vector<size_t> shape;
            if (g.has_shape()) shape = g.shape();
            std::size_t expected = 1;
            for (size_t d : shape) expected *= d;
            if (shape.empty() || expected != host.size()) shape = {host.size()};
            fs.cpu[s] = Tensor(shape, host);
        }
        fs.cpu_ready[s] = 1;
        fs.mirror_done.insert(value);
        ++stats.downloads;
        stats.download_bytes += g.size_bytes();
        if (on_demand) ++stats.lazy_mirror_downloads;
        // 性能调试层（T2）P1 修复轮：传输级证据的真实来源（关闭态宏为 ((void)0)）。
        V3PROF_NOTE_DOWNLOAD(g.size_bytes());
        return true;
    }

    // 为某节点的**每个输入槽**物化镜像（回退前 / 白名单外算子调 GPU 前）。
    // 幂等：已物化的输入由 `ensure_cpu_mirror` 的早退命中（eager 轨道下全部命中
    // ⇒ 0 次额外下载）。T6 M1 修复轮：**不再在此处凭 `cpu_ready` 直接跳过**——跳过就绕开了
    // `owner` 校验，而「槽里的字节属于哪个 value」正是这里唯一要证的东西；统一经
    // `ensure_cpu_mirror` 走「owner 校验 → 幂等」，eager 轨道的下载次数与字节不变。
    bool ensure_input_mirrors(const std::vector<int>& in_slots,
                              const std::vector<std::string>& in_values, FrameSlots& fs,
                              GpuFrameStats& stats, std::string& err) {
        for (std::size_t k = 0; k < in_slots.size(); ++k) {
            if (!ensure_cpu_mirror(in_slots[k], in_values[k], /*on_demand=*/true, fs, stats,
                                   err)) {
                return false;
            }
        }
        return true;
    }

    int slot_of(const std::string& value) const {
        auto it = slot_of_value_.find(value);
        return it == slot_of_value_.end() ? -1 : it->second;
    }
    int out_slot_of(const PlanNode& pn) const {
        if (pn.outputs.empty()) return -1;
        return slot_of(pn.outputs.begin()->second);
    }

    const ExecPlan& plan_;
    GpuExecOptions opts_;
    compile::GpuDevicePlan dev_plan_;
    std::map<std::string, int> slot_of_value_;
    std::size_t slots_ = 0;
    std::string error_;
    int weight_resident_nodes_ = 0;
    bool weights_uploaded_ = false;
    // T6 M1：惰性 CPU 镜像的**有效档位**（构造期一次定死；帧内不变）。
    // true = 每个 GPU 节点成功后立刻下载（改前语义 / compare_per_node / env=1）。
    bool eager_effective_ = false;
    // T6 M2：命令批的**有效档位**（构造期一次定死；帧内不变）。
    // true = 每帧 begin_batch → 帧末 end_batch_submit（env MYLIB_V3_GPU_BATCH 可覆盖）。
    bool batch_effective_ = false;
    // T6 M3：子批粒度（构造期一次定死；帧内不变）。0 = 整帧批；K>=2 = 每 K 个节点
    // 关批+重开（env MYLIB_V3_GPU_BATCH_CHUNK 可覆盖）。批关时恒 0。
    int batch_chunk_effective_ = 0;
    // T6 M2：最近一帧的批观测（calls/submits/flushes）。成功帧与 `stats.batch` 同值；
    // 失败帧 report 不返回 ⇒ 这是失败帧的唯一可读通道（每次 run_frame 入口清零）。
    GpuBatchFrameStats last_batch_;
    // T6 M1 修复轮：最近一帧的镜像物化失败计数（失败帧 report 不返回，故另存一份；
    // 每次 run_frame 入口清零）。成功帧恒 0，与 report.stats.mirror_failure_nodes 同值。
    int last_mirror_failure_nodes_ = 0;
    // T2 性能调试层（T2 修复轮 必修 1）：**本类不再持有帧序号**。帧号来自
    // 匿名命名空间里的进程级取号器 next_profile_frame_seq()（见本文件上方）——
    // 每台 GpuExecSession 从 1 重新计数会让跨会话的 (frame,node) 键混叠。
};

// ── 门面 ────────────────────────────────────────────────────────────────────
GpuExecSession::GpuExecSession(const ExecPlan& plan, const GpuExecOptions& opts)
    : impl_(std::make_unique<Impl>(plan, opts)) {}

GpuExecSession::~GpuExecSession() = default;

bool GpuExecSession::available() const noexcept { return impl_->available(); }
const std::string& GpuExecSession::error() const noexcept { return impl_->error(); }
const std::string& GpuExecSession::device_summary() const noexcept {
    return impl_->device_summary();
}
const compile::GpuDevicePlan& GpuExecSession::device_plan() const noexcept {
    return impl_->device_plan();
}
mylib::result<void> GpuExecSession::upload_weights() { return impl_->upload_weights(); }
mylib::result<GpuFrameReport> GpuExecSession::run_frame(
    const std::vector<Tensor>& inputs) {
    return impl_->run_frame(inputs);
}

// T6 M1 修复轮：失败帧的可观测出口（report 不返回，计数从会话侧取）。
int GpuExecSession::last_frame_mirror_failure_nodes() const noexcept {
    return impl_->last_frame_mirror_failure_nodes();
}
bool GpuExecSession::effective_eager_downloads() const noexcept {
    return impl_->effective_eager_downloads();
}
bool GpuExecSession::effective_batch_kernels() const noexcept {
    return impl_->effective_batch_kernels();
}
int GpuExecSession::effective_batch_chunk() const noexcept {
    return impl_->effective_batch_chunk();
}
const GpuBatchFrameStats& GpuExecSession::last_frame_batch() const noexcept {
    return impl_->last_frame_batch();
}

}  // namespace AI::neural_network::v3::run
