// executor.cpp - V3 并行执行器实现（T4 / C18）
//
// 结构（见 executor.h 与 docs/开发手册/ai/neural_network/v3/executor.md）：
// - Impl 持有 plan 的只读视图：每节点块数（plan.schedule）、依赖边（plan.values
//   的 producer/consumers）、每 value 的内存计划槽（plan.memory.slots）。
// - 就绪队列 + 每帧依赖计数 + 每节点块完成计数；所有块任务提交到
//   ::runtime::get_pool()（复用，不 init、不新建池）。
// - 提交即回退：块任务体内不等待任何其它块任务；节点完成回调只做
//   「递减消费者依赖 / 推入就绪队列 / 让出线程」三件事，绝不递归执行下游节点。
// - **驱动线程内联执行单块节点**（2026-11-15 用户裁定，方案 §7）：在途上限 == 1
//   （单帧延迟模式）时，单块、无块内核的节点不投池，而是进「内联就绪队列」，由 API
//   调用线程（非池任务上下文）在 run_frame / try_take / wait_take 的等待循环里内联
//   执行，并在 forward 外层套 `core::intraop_subtask_scope(hardware_concurrency)`
//   （与 V1 InferenceEngine::predict 同口径）⇒ 复合节点内部的 conv/pooling/concat
//   获得算子内 intraop 并行。该形态「只提交执行、不等待」：inline_waits 不计；在途
//   > 1（吞吐模式）时节点仍走池任务，保留帧间并行。
// - 单帧在途时「谁推进帧」的契约：内联节点只由 API 驱动线程执行，故帧推进由调用方
//   的 run_frame/try_take/wait_take 驱动（与既有「池任务回调推进」并存，互不重复）。
// - 同步等待只发生在调用方线程（run_frame / wait_take）；从池任务内进入同步等待
//   会被计数到 inline_waits（反例检测，测试专用形态）。
// - conv2d 块内核：按**空间列轴（N 维）**切分——每块只对自己的列范围做
//   im2col，再串行做「M×K × K×n」gemm + bias；块与块写互不重叠的输出列区间，
//   无跨块归约。块界落在 16 列边界（或全局尾部余数）上，gemm 对每列的微核
//   FMA / 标量尾余数路径与解释器整段 gemm 逐列一致 ⇒ 位级 memcmp 全等。
//   切分口径与 v1 Conv2dOperator 的算子内并行（conv_col_slice，
//   conv2d_operator.cpp:86-102 的论证）同轴：单帧内即获得与 V1 同级的算子内
//   并行度，且不重复全量 im2col。其余算子走整节点前向（块计数完整、
//   不重复计算）。
//
// 红线（C4/C5/C18）：不引用 v1 图构建器 / intraop_scheduler；执行期无图变换、
// 无 JSON/ONNX 解析、无并行度启发式；thread_pool.* 零改动。

#include "AI/neural_network/v3/run/executor.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <utility>

#include "AI/neural_network/core/gemm.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/v3/run/profile_layer.h"  // 关闭态整段为空（C1）
#include "runtime/thread_pool.hpp"

namespace AI::neural_network::v3::run {

const char* delivery_policy_name(DeliveryPolicy p) noexcept {
    switch (p) {
        case DeliveryPolicy::ordered: return "ordered";
        case DeliveryPolicy::latest: return "latest";
    }
    return "unknown";
}

const char* inline_policy_name(InlinePolicy p) noexcept {
    switch (p) {
        case InlinePolicy::auto_single_frame: return "auto_single_frame";
        case InlinePolicy::always: return "always";
        case InlinePolicy::never: return "never";
    }
    return "unknown";
}

namespace {

using Clock = std::chrono::steady_clock;

// ── conv2d 块内核的几何（值语义；指针指向计划算子参数、帧内输入/输出槽）──
struct ConvGeom {
    int n = 0, c = 0, h = 0, w = 0;
    int k = 0, s = 0, p = 0;
    int hout = 0, wout = 0;
    int out_spatial = 0;
    int cout = 0;
    int col_k = 0;             // c*k*k
    bool is3d = false;
    const float* in = nullptr;
    const float* weight = nullptr;
    const float* bias = nullptr;
    float* out = nullptr;
    std::vector<std::size_t> out_shape;
};

// 由输入张量 + conv2d 计划算子构造几何；失败给确定性错误（V3R1012）
bool make_conv_geom(const Tensor& in, operators::Conv2dOperator& op, ConvGeom& g,
                    std::string& err) {
    if (in.ndim() != 3 && in.ndim() != 4) {
        err = "V3R1012 conv2d 块内核要求 3D/4D 输入";
        return false;
    }
    g.is3d = (in.ndim() == 3);
    g.n = g.is3d ? 1 : static_cast<int>(in.dim(0));
    g.c = static_cast<int>(g.is3d ? in.dim(0) : in.dim(1));
    g.h = static_cast<int>(g.is3d ? in.dim(1) : in.dim(2));
    g.w = static_cast<int>(g.is3d ? in.dim(2) : in.dim(3));
    g.k = static_cast<int>(op.get_kernel_size());
    g.s = static_cast<int>(op.get_stride());
    g.p = static_cast<int>(op.get_padding());
    g.cout = static_cast<int>(op.get_out_channels());
    if (g.c != static_cast<int>(op.get_in_channels()) || g.cout <= 0 || g.k <= 0 ||
        g.s <= 0) {
        err = "V3R1012 conv2d 块内核算子参数与输入不匹配";
        return false;
    }
    g.hout = (g.h + 2 * g.p - g.k) / g.s + 1;
    g.wout = (g.w + 2 * g.p - g.k) / g.s + 1;
    if (g.hout <= 0 || g.wout <= 0) {
        err = "V3R1012 conv2d 块内核输出尺寸非法";
        return false;
    }
    g.out_spatial = g.hout * g.wout;
    g.col_k = g.c * g.k * g.k;
    const auto& ps = op.parameters();
    if (ps.size() < 2 || !ps[0] || !ps[1]) {
        err = "V3R1012 conv2d 计划算子缺 weight/bias 参数";
        return false;
    }
    const auto& wv = ps[0]->value();
    const auto& bv = ps[1]->value();
    if (wv.size() != static_cast<std::size_t>(g.cout) * static_cast<std::size_t>(g.col_k) ||
        bv.size() != static_cast<std::size_t>(g.cout)) {
        err = "V3R1012 conv2d 权重形状与几何不匹配";
        return false;
    }
    g.weight = wv.data();
    g.bias = bv.data();
    g.in = in.data();
    if (g.is3d) {
        g.out_shape = {static_cast<std::size_t>(g.cout), static_cast<std::size_t>(g.hout),
                       static_cast<std::size_t>(g.wout)};
    } else {
        g.out_shape = {static_cast<std::size_t>(g.n), static_cast<std::size_t>(g.cout),
                       static_cast<std::size_t>(g.hout), static_cast<std::size_t>(g.wout)};
    }
    return true;
}

// 单样本内任意列区间 [j0, j0+ncols) 的 im2col：只写本块的列范围。
// 列布局与 Conv2dOperator::forward 一致（行 = (c*k+kh)*k+kw，列 = oh*Wout+ow）；
// 行步长 = ncols（本块列数）⇒ 本块列缓冲独占、块间零共享写。
// 按「行段」遍历列区间（段 = 同一 oh 内的一段连续 ow）：除法只在段边界发生，
// 内层与 v1 im2col 同形（srow[iw] 连续访问），不做逐元素整数除法。
void im2col_cols_into(const ConvGeom& g, int j0, int ncols, float* col) {
    const float* src = g.in;  // 块内核只处理单样本（n == 1；多批量退回整节点前向）
    for (int ci = 0; ci < g.c; ++ci) {
        for (int kh = 0; kh < g.k; ++kh) {
            for (int kw = 0; kw < g.k; ++kw) {
                float* dst = col + static_cast<std::size_t>((ci * g.k + kh) * g.k + kw) *
                                       static_cast<std::size_t>(ncols);
                const int ih0 = -g.p + kh;
                const int iw_base = -g.p + kw;
                int t = 0;
                while (t < ncols) {
                    const int j = j0 + t;
                    const int oh = j / g.wout;
                    const int ow = j % g.wout;
                    const int len = std::min(ncols - t, g.wout - ow);
                    const int ih = ih0 + oh * g.s;
                    if (ih < 0 || ih >= g.h) {
                        std::memset(dst + t, 0, static_cast<std::size_t>(len) * sizeof(float));
                    } else {
                        const float* srow = src + (static_cast<std::size_t>(ci) * g.h +
                                                   static_cast<std::size_t>(ih)) *
                                                      g.w;
                        const int iw0 = iw_base + ow * g.s;
                        for (int u = 0; u < len; ++u) {
                            const int iw = iw0 + u * g.s;
                            dst[t + u] = (iw >= 0 && iw < g.w) ? srow[iw] : 0.0f;
                        }
                    }
                    t += len;
                }
            }
        }
    }
}

// 块 = 单样本内的一段输出列区间 [j0, j0+ncols)：im2col（只写本块列范围）→
// 单线程 gemm → bias。位级口径（块界由 dispatch 侧按「16 列 tile / 尾部单列」
// 单元划分，保证与解释器整段 gemm 对每列的路径一致）：
// - 块 [j0, j0+16k) 且 j0 为 16 的倍数：整段走 AVX 微核 FMA 链；
// - 块跨 tile 区与尾部（长度 16k+r，r<16）：前 16k 列向量、末 r 列标量余数——
//   与解释器整段 gemm 的列分类相同；
// - 块全在尾部（长度 <16）：全标量余数，与解释器的尾部列逐列同序。
// 逐列 K 序归约不变 ⇒ 与解释器逐位相等（parity 的 memcmp 断言即此口径）。
bool conv_col_chunk(const ConvGeom& g, int j0, int ncols, std::string& err) {
    if (ncols <= 0) return true;  // 空块（plan 块数 > 可用列块）：纯完成令牌
    // 每块一份**本块列范围**的列缓冲（K × ncols，行步长 ncols）；
    // 块间总内存 = K × out_spatial（与整节点全量列缓冲同级），不按块数翻倍。
    // im2col 会写满整块（K 行 × ncols 列），故不做零初始化（省一遍写带宽）。
    std::unique_ptr<float[]> col(new float[static_cast<std::size_t>(g.col_k) *
                                           static_cast<std::size_t>(ncols)]);
    im2col_cols_into(g, j0, ncols, col.get());
    float* out = g.out;  // 单样本：输出起点即 g.out
    const core::gemm_result gr = core::gemm(
        g.cout, ncols, g.col_k, g.weight, g.col_k, col.get(), ncols,
        out + j0, g.out_spatial);
    if (!gr.success) {
        err = "V3R1013 conv2d 块内核 gemm 失败: " + gr.error_msg;
        return false;
    }
    for (int co = 0; co < g.cout; ++co) {
        const float b = g.bias[co];
        float* row = out + static_cast<std::size_t>(co) * g.out_spatial + j0;
        for (int t = 0; t < ncols; ++t) row[t] += b;
    }
    return true;
}

}  // namespace

// ════════════════════════════════════════════════════════════════════════════
// Session::Impl
// ════════════════════════════════════════════════════════════════════════════

class Session::Impl {
public:
    Impl(const ExecPlan& plan, const SessionOptions& opts) : plan_(plan), opts_(opts) {
        init();
    }

    ~Impl() {
        std::unique_lock<std::mutex> lock(m_);
        stopping_ = true;
        cv_.wait(lock, [this] { return active_tasks_ == 0; });
    }

    bool valid() const noexcept { return valid_; }
    const std::string& error() const noexcept { return error_; }
    const ExecPlan& plan() const noexcept { return plan_; }

    // ── 对外 API ────────────────────────────────────────────────────────────
    mylib::result<std::vector<Tensor>> run_frame(const std::vector<Tensor>& inputs) {
        if (!valid_) {
            return mylib::result<std::vector<Tensor>>::failure(
                mylib::error_code::unavailable, error_);
        }
        // 反例检测：池任务内同步等待自己的子任务 ⇒ inline_waits +1
        if (::runtime::in_pool_task()) {
            std::lock_guard<std::mutex> lock(m_);
            ++inline_waits_;
        }
        std::unique_lock<std::mutex> lock(m_);
        auto sub = submit_locked(inputs);
        if (!sub.ok()) {
            return mylib::result<std::vector<Tensor>>::failure(sub.error(), sub.message());
        }
        const std::uint64_t seq = sub.value();
        // 等待循环：本线程是就绪队列驱动者 ⇒ 等待期间内联执行就绪的单块节点
        // （用户 2026-11-15 裁定）；执行不等待任何子任务，inline_waits 不计。
        while (true) {
            auto wait_it = frames_.find(seq);
            if (stopping_ || wait_it == frames_.end() ||
                (wait_it->second->completed && wait_it->second->active == 0)) {
                break;
            }
            std::uint64_t iseq = 0;
            int inode = 0;
            if (pop_inline_locked(iseq, inode)) {
                lock.unlock();
                execute_inline_job(iseq, inode);
                lock.lock();
                continue;
            }
            cv_.wait(lock, [this, seq] {
                if (stopping_) return true;
                auto it2 = frames_.find(seq);
                if (it2 == frames_.end()) return true;
                if (it2->second->completed && it2->second->active == 0) return true;
                return has_inline_candidate_locked();
            });
        }
        if (stopping_) {
            return mylib::result<std::vector<Tensor>>::failure(
                mylib::error_code::unavailable, error_.empty() ? "V3R1000 执行器已停止" : error_);
        }
        auto it = frames_.find(seq);
        if (it == frames_.end()) {
            return mylib::result<std::vector<Tensor>>::failure(
                mylib::error_code::internal_error, "V3R1000 帧状态丢失");
        }
        Frame& f = *it->second;
        const bool ok = !f.failed;
        std::string err = f.error;
        std::vector<Tensor> out = f.failed ? std::vector<Tensor>() : collect_outputs(f);
        frames_.erase(it);
        if (ok) ++frames_delivered_;
        cv_.notify_all();
        if (!ok) {
            return mylib::result<std::vector<Tensor>>::failure(
                mylib::error_code::internal_error, err);
        }
        return mylib::result<std::vector<Tensor>>::success(std::move(out));
    }

    mylib::result<std::uint64_t> submit(const std::vector<Tensor>& inputs) {
        if (!valid_) {
            return mylib::result<std::uint64_t>::failure(mylib::error_code::unavailable,
                                                         error_);
        }
        std::lock_guard<std::mutex> lock(m_);
        return submit_locked(inputs);
    }

    std::optional<Delivery> try_take() { return take_common(std::chrono::milliseconds(0)); }

    std::optional<Delivery> wait_take(std::chrono::milliseconds timeout) {
        if (::runtime::in_pool_task()) {
            std::lock_guard<std::mutex> lock(m_);
            ++inline_waits_;
        }
        return take_common(timeout);
    }

    std::size_t inflight() const {
        std::lock_guard<std::mutex> lock(m_);
        return frames_.size();
    }

    SessionStats stats() const {
        std::lock_guard<std::mutex> lock(m_);
        SessionStats s;
        s.plan_hash = plan_.plan_hash();
        s.rule_set_version = plan_.rule_set_version;
        s.bitmap_version = plan_.bitmap_version;
        s.delivery_policy = delivery_policy_name(opts_.policy);
        s.inline_policy = inline_policy_name(opts_.inline_policy);
        s.inline_intraop = opts_.inline_intraop;
        s.max_inflight = opts_.max_inflight;
        s.inflight_frames = static_cast<int>(frames_.size());
        s.node_count = static_cast<int>(plan_.nodes.size());
        s.node_blocks = node_blocks_;
        s.block_kernel_nodes = block_kernel_nodes_;
        s.block_kernel_fallback_nodes = block_kernel_fallback_nodes_;
        s.frame_slots = slot_count_;
        s.arena_bytes = plan_.memory.arena_bytes;
        s.blocks_dispatched = blocks_dispatched_;
        s.blocks_completed = blocks_completed_;
        s.inline_waits = inline_waits_;
        s.nodes_inlined = nodes_inlined_;
        s.frames_submitted = frames_submitted_;
        s.frames_completed = frames_completed_;
        s.frames_delivered = frames_delivered_;
        s.frames_dropped = frames_dropped_;
        s.frames_failed = frames_failed_;
        return s;
    }

private:
    // ── 帧状态 ──────────────────────────────────────────────────────────────
    struct Frame {
        std::uint64_t seq = 0;
        std::vector<Tensor> slots;     // 每 value 一套（来自 plan.memory 槽/别名）
        std::vector<char> slot_ready;  // 槽内是否有可消费 Tensor
        std::vector<int> deps;         // 每节点剩余依赖（消费者计数递减）
        std::vector<int> blocks_done;  // 每节点已完成块数
        std::vector<char> compute_done;  // 整节点前向任务是否完成
        std::vector<char> started;
        std::vector<char> done;
        std::vector<char> queued;  // 是否已在就绪队列（防重复入队）
        std::vector<char> ready;   // 是否已就绪（deps==0 且未开始）
        std::vector<char> generic_fallback;  // 块内核节点退回整节点前向时置 1
        int nodes_done = 0;
        bool completed = false;
        bool failed = false;
        // 该帧在飞块任务数：帧 failed 后仍可能有在飞任务引用帧内槽，
        // 交付/擦除前必须等它归零（否则任务写已释放帧 = UAF）。
        int active = 0;
        std::string error;
        Clock::time_point t_submit;
        Clock::time_point t_done;

        bool started_any() const {
            for (const char c : started) {
                if (c) return true;
            }
            return false;
        }
    };

    struct NodeInfo {
        int blocks = 1;
        int deps = 0;
        std::vector<int> consumers;
        std::vector<int> producers;
        bool block_kernel = false;  // plan 声明的块内核 kind 有实现（当前只有 conv2d）
        bool inline_ok = false;     // 单块节点：由驱动线程内联执行（裁定形态）
    };

    // ── 初始化（确定性错误码；构造不抛）────────────────────────────────────
    void init() {
        if (plan_.bridges.size() != 0) {
            error_ = "V3R1007 桥执行未实现（当前 v3 前端产出的计划不含桥）";
            return;
        }
        if (plan_.variant != PlanVariant::infer) {
            error_ = "V3R1006 执行器仅支持 infer 变体（train 计划由 T7 扩展）";
            return;
        }
        if (plan_.nodes.empty()) {
            error_ = "V3R1011 计划无节点";
            return;
        }
        if (plan_.operators.size() != plan_.nodes.size()) {
            error_ = "V3R1005 计划算子数与节点数不等";
            return;
        }
        if (plan_.outputs.empty()) {
            error_ = "V3R1011 计划无输出声明";
            return;
        }
        if (plan_.schedule.size() != plan_.nodes.size()) {
            error_ = "V3R1011 计划的调度条目数与节点数不等（plan.schedule）";
            return;
        }
        if (!::runtime::get_pool().is_initialized()) {
            error_ = "V3R1010 线程池未初始化（执行器复用 runtime::get_pool，不自行 init）";
            return;
        }
        if (opts_.max_inflight < 1) opts_.max_inflight = 1;

        // 内联执行开关（2026-11-15 用户裁定，方案 §7）：单帧延迟模式（在途上限 1）
        // 默认由驱动线程内联执行单块节点，使算子内 intraop 提示生效；多帧在途保持
        // 池任务派发以保留帧间并行。
        inline_mode_ = (opts_.inline_policy == InlinePolicy::always) ||
                       (opts_.inline_policy == InlinePolicy::auto_single_frame &&
                        opts_.max_inflight == 1);

        node_index_.clear();
        for (std::size_t i = 0; i < plan_.nodes.size(); ++i) {
            node_index_[plan_.nodes[i].name] = static_cast<int>(i);
        }

        // 每节点块数 = plan.schedule（执行期不再算宽度，C10/C18）
        node_blocks_.reserve(plan_.nodes.size());
        nodes_.resize(plan_.nodes.size());
        for (std::size_t i = 0; i < plan_.nodes.size(); ++i) {
            NodeInfo& ni = nodes_[i];
            ni.blocks = std::max(1, plan_.schedule[i].blocks);
            // 块内核选择只按 plan.block_kernel_kind（注册表声明 → 编译期进 plan）；
            // 无实现 ⇒ 回落整节点前向并计数。详见 pick_block_kernel。
            ni.block_kernel = pick_block_kernel(i);
            // 内联资格（2026-11-15 用户裁定）：**无块内核**的节点在计划里虽是「一个整节点
            // 前向 + blocks-1 个完成令牌」（令牌不计实际切分，见 dispatch_node_locked），
            // 执行上是单块单元 ⇒ 由驱动线程内联执行，使算子内 intraop 生效。conv2d 有
            // 块内核，保持池派发（块内核路径已位级钉死）。找不到 kind 实现的节点回落为
            // 整节点前向，因此与普通节点一样具备内联资格。
            ni.inline_ok = inline_mode_ && !ni.block_kernel;
            node_blocks_.emplace_back(plan_.nodes[i].name, ni.blocks);
        }

        // 依赖边：value.producer（节点名）→ 消费者节点
        std::map<std::string, int> producer_node;
        for (const auto& v : plan_.values) {
            if (v.producer.empty()) continue;
            auto it = node_index_.find(v.producer);
            if (it != node_index_.end()) producer_node[v.name] = it->second;
        }
        for (std::size_t i = 0; i < plan_.nodes.size(); ++i) {
            std::set<int> ups;
            for (const auto& [port, vname] : plan_.nodes[i].inputs) {
                (void)port;
                auto it = producer_node.find(vname);
                if (it != producer_node.end() && it->second != static_cast<int>(i)) {
                    ups.insert(it->second);
                }
            }
            nodes_[i].producers.assign(ups.begin(), ups.end());
            nodes_[i].deps = static_cast<int>(ups.size());
            for (const int p : nodes_[i].producers) {
                nodes_[p].consumers.push_back(static_cast<int>(i));
            }
        }

        // 槽表：plan.memory.slots（别名已按同 slot 记录）→ 每 value 一个槽号
        int next_slot = 0;
        slot_of_value_.clear();
        for (const auto& s : plan_.memory.slots) {
            slot_of_value_[s.value] = s.slot;
            next_slot = std::max(next_slot, s.slot + 1);
        }
        for (const auto& v : plan_.values) {
            if (slot_of_value_.find(v.name) == slot_of_value_.end()) {
                slot_of_value_[v.name] = next_slot++;
            }
        }
        for (const auto& in : plan_.input_values) {
            if (slot_of_value_.find(in) == slot_of_value_.end()) {
                slot_of_value_[in] = next_slot++;
            }
        }
        for (const auto& o : plan_.outputs) {
            if (slot_of_value_.find(o) == slot_of_value_.end()) {
                slot_of_value_[o] = next_slot++;
            }
        }
        slot_count_ = static_cast<std::size_t>(next_slot);
        if (slot_count_ == 0) slot_count_ = 1;

        // G13：别名借用安全校验（编译期别名 + init 期依赖可达性校验）。
        // 编译期 memory.aliases 只按「上一占用者 last_step < 新生产者 first_step」
        // 生成；这保证「步号」不重叠，但**不保证**执行序不重叠（独立节点是合法
        // 拓扑序）。执行器在 init 对每条别名做确定性校验：新生产者必须可达自前一
        // 占用者的最后消费者（传递依赖）⇒ 前一槽的最后使用一定早于新写入；
        // 否则拒绝（V3R1014），不做带 UAF/踩踏风险的内核。
        if (!validate_alias_safety()) return;

        forward_busy_.assign(plan_.nodes.size(), 0);
        valid_ = true;
    }

    // 别名可达性校验：对每条别名（MemoryPlan.aliases），取同槽的「前一占用者」
    // （按 first_step 排序的前一条），要求新生产节点依赖其最后消费者。
    // 错误码 V3R1014（确定性；携带 value/槽/节点名）。
    bool validate_alias_safety() {
        if (plan_.memory.aliases.empty()) return true;
        std::map<std::string, const MemorySlot*> slot_rec;
        for (const auto& s : plan_.memory.slots) slot_rec[s.value] = &s;
        std::map<std::string, int> producer_of_value;
        for (const auto& v : plan_.values) {
            if (v.producer.empty()) continue;
            auto it = node_index_.find(v.producer);
            if (it != node_index_.end()) producer_of_value[v.name] = it->second;
        }
        // 槽号 → 占用者（first_step, value），按定义步升序 = 编译期分配序
        std::map<int, std::vector<std::pair<int, std::string>>> occupants;
        for (const auto& s : plan_.memory.slots) {
            if (s.dynamic) continue;  // 动态槽不参与复用
            occupants[s.slot].emplace_back(s.first_step, s.value);
        }
        for (auto& entry : occupants) {
            std::sort(entry.second.begin(), entry.second.end());
        }
        for (const auto& [name, slot] : plan_.memory.aliases) {
            auto oit = occupants.find(slot);
            if (oit == occupants.end()) continue;
            const auto& occ = oit->second;
            std::size_t idx = occ.size();
            for (std::size_t i = 0; i < occ.size(); ++i) {
                if (occ[i].second == name) { idx = i; break; }
            }
            if (idx == occ.size() || idx == 0) continue;  // 无前占用者：无可借用冲突
            const auto& prev = occ[idx - 1];
            const auto* prev_rec = slot_rec[prev.second];
            const auto* cur_rec = slot_rec[name];
            if (!prev_rec || !cur_rec) continue;
            // 编译期的合法别名必须满足「前占用者 last_step < 新 first_step」；
            // 不满足说明内存计划自相矛盾（非本校验目标），保守跳过。
            if (!(prev_rec->last_step < cur_rec->first_step)) continue;
            auto pit = producer_of_value.find(name);
            if (pit == producer_of_value.end()) continue;  // 图输入/桥产物：无节点写该槽
            const int new_node = pit->second;
            const int prev_end = prev_rec->last_step;      // 前占用者最后使用步（消费者节点）
            if (prev_end < 0) continue;
            if (!reaches(new_node, prev_end)) {
                error_ = "V3R1014 别名借用不安全: value " + name + " 复用槽 " +
                         std::to_string(slot) + "，但其生产者 " +
                         plan_.nodes[static_cast<std::size_t>(new_node)].name +
                         " 不依赖前一占用者 " + prev.second + " 的最后消费者 " +
                         plan_.nodes[static_cast<std::size_t>(prev_end)].name +
                         "（借用槽可能被提前改写；T5 多分支图需编译 pass 同步保证）";
                return false;
            }
        }
        return true;
    }

    // to 是否可达自 from（沿节点消费者边；from == to 视为可达）。
    bool reaches(int to, int from) const {
        if (from == to) return true;
        std::vector<char> seen(plan_.nodes.size(), 0);
        std::vector<int> stack{from};
        seen[static_cast<std::size_t>(from)] = 1;
        while (!stack.empty()) {
            const int cur = stack.back();
            stack.pop_back();
            for (const int c : nodes_[static_cast<std::size_t>(cur)].consumers) {
                if (c == to) return true;
                if (c < 0 || c >= static_cast<int>(seen.size())) continue;
                if (seen[static_cast<std::size_t>(c)]) continue;
                seen[static_cast<std::size_t>(c)] = 1;
                stack.push_back(c);
            }
        }
        return false;
    }

    // ── 提交（持锁）─────────────────────────────────────────────────────────
    mylib::result<std::uint64_t> submit_locked(const std::vector<Tensor>& inputs) {
        if (stopping_) {
            return mylib::result<std::uint64_t>::failure(
                mylib::error_code::unavailable, error_.empty() ? "V3R1000 执行器已停止" : error_);
        }
        if (inputs.size() != plan_.input_values.size()) {
            return mylib::result<std::uint64_t>::failure(
                mylib::error_code::invalid_argument,
                "V3R1001 输入数 " + std::to_string(inputs.size()) + " 与计划输入数 " +
                    std::to_string(plan_.input_values.size()) + " 不匹配");
        }
        // 在途满：优先丢弃「尚未开始且未完成」的最旧帧（计 dropped）；
        // 无此类帧 ⇒ 确定性失败（调用方背压）。
        if (static_cast<int>(frames_.size()) >= opts_.max_inflight) {
            bool dropped_one = false;
            for (auto it = frames_.begin(); it != frames_.end();) {
                Frame& f = *it->second;
                if (!f.completed && !f.started_any()) {
                    ++frames_dropped_;
                    it = frames_.erase(it);
                    dropped_one = true;
                    break;
                }
                ++it;
            }
            if (!dropped_one) {
                return mylib::result<std::uint64_t>::failure(
                    mylib::error_code::unavailable,
                    "V3R1008 在途帧已达上限 " + std::to_string(opts_.max_inflight) +
                        " 且无未开始帧可丢弃（背压）");
            }
        }

        auto fp = std::make_unique<Frame>();
        Frame& f = *fp;
        f.seq = next_seq_++;
        f.t_submit = Clock::now();
        f.slots.resize(slot_count_);
        f.slot_ready.assign(slot_count_, 0);
        f.deps.resize(plan_.nodes.size());
        f.blocks_done.assign(plan_.nodes.size(), 0);
        f.compute_done.assign(plan_.nodes.size(), 0);
        f.started.assign(plan_.nodes.size(), 0);
        f.done.assign(plan_.nodes.size(), 0);
        f.queued.assign(plan_.nodes.size(), 0);
        f.ready.assign(plan_.nodes.size(), 0);
        f.generic_fallback.assign(plan_.nodes.size(), 0);
        for (std::size_t i = 0; i < plan_.nodes.size(); ++i) f.deps[i] = nodes_[i].deps;

        for (std::size_t i = 0; i < inputs.size(); ++i) {
            auto it = slot_of_value_.find(plan_.input_values[i]);
            if (it == slot_of_value_.end()) {
                return mylib::result<std::uint64_t>::failure(
                    mylib::error_code::internal_error,
                    "V3R1002 输入 value 无内存计划槽: " + plan_.input_values[i]);
            }
            f.slots[static_cast<std::size_t>(it->second)] = inputs[i];
            f.slot_ready[static_cast<std::size_t>(it->second)] = 1;
        }

        const std::uint64_t seq = f.seq;
        frames_.emplace(seq, std::move(fp));
        ++frames_submitted_;
        // 性能调试层（T2）：帧提交登记（帧级 frame_ms 的起点与传输字节的快照）。
        V3PROF_FRAME_SUBMITTED(seq);

        for (std::size_t i = 0; i < plan_.nodes.size(); ++i) {
            if (f.deps[i] == 0) {
                f.ready[i] = 1;
                f.queued[i] = 1;
                ready_.emplace_back(seq, static_cast<int>(i));
            }
        }
        drive_locked();
        return mylib::result<std::uint64_t>::success(seq);
    }

    // ── 交付（持锁）─────────────────────────────────────────────────────────
    std::optional<Delivery> take_common(std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(m_);
        if (!valid_) return std::nullopt;
        drive_locked();
        const auto deadline = Clock::now() + timeout;
        while (true) {
            if (auto d = take_locked()) return d;
            if (frames_.empty() || stopping_) return std::nullopt;
            // 内联执行（用户 2026-11-15 裁定）：本线程持有调度权时先做就绪单块节点。
            // 这是「推进」而不是「等待」⇒ inline_waits 不计，也不占池线程。
            std::uint64_t iseq = 0;
            int inode = 0;
            if (pop_inline_locked(iseq, inode)) {
                lock.unlock();
                execute_inline_job(iseq, inode);
                lock.lock();
                continue;
            }
            if (timeout.count() <= 0) return std::nullopt;
            if (cv_.wait_until(lock, deadline) == std::cv_status::timeout) {
                drive_locked();
                return take_locked();
            }
            drive_locked();
        }
    }

    std::optional<Delivery> take_locked() {
        // latest：先丢弃所有比已交付最大序号更旧的已完成帧（过期帧）
        if (opts_.policy == DeliveryPolicy::latest && delivered_max_seq_ > 0) {
            for (auto it = frames_.begin(); it != frames_.end();) {
                Frame& f = *it->second;
                if (f.completed && f.active == 0 && f.seq < delivered_max_seq_) {
                    ++frames_dropped_;
                    it = frames_.erase(it);
                    continue;
                }
                ++it;
            }
        }
        Frame* pick = nullptr;
        if (opts_.policy == DeliveryPolicy::ordered) {
            // 保序：只允许交付「当前最小提交序」的那一帧；它未完成（或有在飞块
            // 任务引用帧内槽）则继续等
            auto it = frames_.begin();
            if (it != frames_.end() && it->second->completed && it->second->active == 0) {
                pick = it->second.get();
            }
        } else {
            for (auto& entry : frames_) {
                if (entry.second->completed && entry.second->active == 0) {
                    pick = entry.second.get();
                }
            }
        }
        if (!pick) return std::nullopt;

        Delivery d;
        d.seq = pick->seq;
        d.ok = !pick->failed;
        d.error = pick->error;
        if (d.ok) d.outputs = collect_outputs(*pick);
        d.frame_ms = std::chrono::duration<double, std::milli>(pick->t_done - pick->t_submit)
                         .count();
        const std::uint64_t seq = pick->seq;
        if (opts_.policy == DeliveryPolicy::latest) {
            delivered_max_seq_ = std::max(delivered_max_seq_, seq);
        }
        if (d.ok) ++frames_delivered_;
        for (auto it = frames_.begin(); it != frames_.end();) {
            Frame& f = *it->second;
            const bool stale_completed = (opts_.policy == DeliveryPolicy::latest &&
                                          f.completed && f.active == 0 && f.seq < seq);
            if (f.seq == seq || stale_completed) {
                if (stale_completed) ++frames_dropped_;
                it = frames_.erase(it);
                continue;
            }
            ++it;
        }
        return d;
    }

    std::vector<Tensor> collect_outputs(const Frame& f) const {
        std::vector<Tensor> out;
        out.reserve(plan_.outputs.size());
        for (const auto& name : plan_.outputs) {
            auto it = slot_of_value_.find(name);
            if (it == slot_of_value_.end()) continue;
            out.push_back(f.slots[static_cast<std::size_t>(it->second)]);
        }
        return out;
    }

    // ── 调度循环（持锁）─────────────────────────────────────────────────────
    void drive_locked() {
        if (stopping_) return;
        while (!ready_.empty()) {
            const std::pair<std::uint64_t, int> front = ready_.front();
            ready_.pop_front();
            const std::uint64_t seq = front.first;
            const int node = front.second;
            auto it = frames_.find(seq);
            if (it == frames_.end()) continue;
            Frame& f = *it->second;
            if (f.completed || f.failed) continue;
            if (f.started[node] || f.done[node]) continue;
            f.queued[node] = 0;
            dispatch_node_locked(f, node);
        }
    }

    void dispatch_node_locked(Frame& f, int node) {
        const PlanNode& pn = plan_.nodes[static_cast<std::size_t>(node)];
        NodeInfo& ni = nodes_[static_cast<std::size_t>(node)];
        if (pn.outputs.empty()) {
            fail_frame_locked(f, "V3R1002 节点 " + pn.name + " 无输出端口");
            return;
        }

        // 块内核节点：只需要首输入（单输入算子），且输入槽在帧内稳定 ⇒
        // 直接借用槽 Tensor 的 data 指针（不拷贝帧间大张量）。选择依据是
        // plan.block_kernel_kind（init 期已确认 kind 有实现且实例类型相符），
        // 这里仍保留一次 dynamic_cast 作防御：失败则回落整节点前向。
        if (ni.block_kernel) {
            auto* conv = dynamic_cast<operators::Conv2dOperator*>(
                plan_.operators[static_cast<std::size_t>(node)].get());
            if (conv && !pn.inputs.empty()) {
                const std::string& first_value = pn.inputs.begin()->second;
                auto in_it = slot_of_value_.find(first_value);
                if (in_it == slot_of_value_.end()) {
                    fail_frame_locked(
                        f, "V3R1002 节点 " + pn.name + " 的输入值不在内存计划: " + first_value);
                    return;
                }
                const auto in_slot = static_cast<std::size_t>(in_it->second);
                if (!f.slot_ready[in_slot]) {
                    fail_frame_locked(
                        f, "V3R1002 节点 " + pn.name + " 的输入值未就绪: " + first_value);
                    return;
                }
                const Tensor& in = f.slots[in_slot];
                if (in.size() == 0) {
                    fail_frame_locked(f, "V3R1002 节点 " + pn.name + " 输入张量为空");
                    return;
                }
                ConvGeom g;
                std::string err;
                if (!make_conv_geom(in, *conv, g, err)) {
                    fail_frame_locked(f, err);
                    return;
                }
                auto out_it = slot_of_value_.find(pn.outputs.begin()->second);
                if (out_it == slot_of_value_.end()) {
                    fail_frame_locked(f, "V3R1002 节点 " + pn.name + " 的输出值不在内存计划");
                    return;
                }
                const auto out_slot = static_cast<std::size_t>(out_it->second);
                // 防御：内存计划保证输出槽不与同节点输入槽重叠（严格
                // occupied_until < first_step）；万一重叠、布局非 image 或多批量
                // （n>1，块内核只声明单样本），退回整节点前向（与解释器同一调用
                // 路径），不做带风险的内核。
                if (out_slot == in_slot || in.layout() != LayoutKind::image ||
                    g.n != 1) {
                    // fall through 到整节点前向
                } else {
                    f.slots[out_slot] = Tensor(g.out_shape);
                    g.out = f.slots[out_slot].data();
                    g.in = f.slots[in_slot].data();
                    f.started[node] = 1;
                    const std::uint64_t seq = f.seq;
                    const int blocks = ni.blocks;
                    const int out_spatial = g.out_spatial;
                    // 空间列轴切分（单样本）：列边界必须落在 16 列边界（或全局尾部
                    // 余数区内部）上——gemm 的整 16 列微核 FMA 路径与标量尾余数路径
                    // 才会与解释器整段 gemm 逐列一致 ⇒ 位级 memcmp 全等。
                    // 「单元」= 1 个 16 列 tile，或尾部余数的 1 列（尾部各列在解释器
                    // 里本来就是标量余数路径；按列拆给多个块只是并行化该标量段，
                    // 每列运算与顺序不变）。块按连续单元区间划分：
                    //   · 全在 tile 区 ⇒ 起止都是 16 的倍数（整段向量路径）；
                    //   · 跨 tile 区与尾部 ⇒ 前 16k 列向量 + 末 r 列标量，与解释器同；
                    //   · 全在尾部 ⇒ N<16 ⇒ 全标量，与解释器尾处理同。
                    const int tail = out_spatial % 16;
                    const int nvec = out_spatial - tail;
                    const int ntiles = nvec / 16;
                    const int units = ntiles + tail;
                    // 性能调试层（T2）：本节点一行记录，块任务各自进出 task_scope。
                    // 走 V3PROF_* 宏：关闭态在预处理期展开为空，不留函数/类型/串/变量名
                    // （P4：声明与 lambda 捕获一起吸收进宏，连 `prof` 这个名字都不出现）。
                    V3PROF_NODE_DECL(prof, seq, node, pn.op_key.c_str(), blocks);
                    for (int b = 0; b < blocks; ++b) {
                        int j0 = 0;
                        int ncols = 0;
                        if (units > 0) {
                            const int u0 = static_cast<int>(
                                static_cast<long long>(units) * b / blocks);
                            const int u1 = static_cast<int>(
                                static_cast<long long>(units) * (b + 1) / blocks);
                            const int start = (u0 < ntiles) ? u0 * 16 : nvec + (u0 - ntiles);
                            const int end = (u1 <= ntiles) ? u1 * 16 : nvec + (u1 - ntiles);
                            j0 = start;
                            ncols = end - start;
                        }
                        ++blocks_dispatched_;
                        submit_locked_task([this, seq, node, g, j0, ncols V3PROF_CAPTURE(prof)]() {
                            V3PROF_TASK_SCOPE(prof, prof_scope);
                            std::string err2;
                            if (!conv_col_chunk(g, j0, ncols, err2)) {
                                task_conv_failed(seq, node, err2);
                                return;
                            }
                            task_conv_done(seq, node);
                        }, &f);
                    }
                    return;
                }
            }
            // 计划声明了 conv2d 块内核但实例不是 Conv2dOperator（手工计划）：
            // 退回整节点前向（不回退计数——init 已按 kind 判定，本分支是防御）。
        }

        const std::uint64_t seq = f.seq;
        const int blocks = ni.blocks;
        if (ni.inline_ok) {
            // 单块节点：不投池，进内联就绪队列，由 API 驱动线程在等待期间内联执行
            // （2026-11-15 用户裁定：驱动线程内联执行单块复合节点，复用 AI 层
            // intraop 封装；仍禁 runtime 改动）。输入就绪校验在取走时做。
            f.started[node] = 1;
            inline_ready_.emplace_back(seq, node);
            cv_.notify_all();
            return;
        }
        if (forward_busy_[static_cast<std::size_t>(node)]) {
            deferred_[node].push_back(seq);
            return;
        }
        forward_busy_[static_cast<std::size_t>(node)] = 1;
        f.started[node] = 1;
        f.generic_fallback[node] = 1;

        // 输入就绪校验 + 取入。单输入节点直接借用帧内槽 Tensor（不深拷贝大特征图；
        // 槽的生命周期由 plan 生命周期分析与依赖边保证：本节点完成前该槽不会被
        // 其它节点改写）。多输入节点仍构造 vector<Tensor>（forward_multi 的签名）。
        std::size_t first_slot = 0;
        bool first_found = false;
        std::vector<Tensor> inputs;
        if (pn.inputs.size() > 1) inputs.reserve(pn.inputs.size());
        for (const auto& [port, vname] : pn.inputs) {
            (void)port;
            auto it = slot_of_value_.find(vname);
            if (it == slot_of_value_.end()) {
                forward_busy_[static_cast<std::size_t>(node)] = 0;
                fail_frame_locked(f,
                                  "V3R1002 节点 " + pn.name + " 的输入值不在内存计划: " + vname);
                return;
            }
            const auto slot = static_cast<std::size_t>(it->second);
            if (!f.slot_ready[slot]) {
                forward_busy_[static_cast<std::size_t>(node)] = 0;
                fail_frame_locked(f, "V3R1002 节点 " + pn.name + " 的输入值未就绪: " + vname);
                return;
            }
            if (!first_found) {
                first_slot = slot;
                first_found = true;
            }
            if (pn.inputs.size() > 1) inputs.push_back(f.slots[slot]);
        }
        if (!first_found) {
            forward_busy_[static_cast<std::size_t>(node)] = 0;
            fail_frame_locked(f, "V3R1002 节点 " + pn.name + " 无输入");
            return;
        }

        ++blocks_dispatched_;
        auto op = plan_.operators[static_cast<std::size_t>(node)];
        // 性能调试层（T2）：整节点前向节点一行（path=pool；关闭态为空 inline）。
        V3PROF_NODE_DECL(prof, seq, node, pn.op_key.c_str(), blocks);
        if (inputs.empty()) {
            // 单输入：借用槽 Tensor 指针（帧在本节点完成前不会被擦除/改写该槽）
            const Tensor* in_ptr = &f.slots[first_slot];
            submit_locked_task([this, seq, node, in_ptr, op V3PROF_CAPTURE(prof)]() {
                V3PROF_TASK_SCOPE(prof, prof_scope);
                mylib::result<Tensor> r = mylib::result<Tensor>::failure(
                    mylib::error_code::internal_error, "V3R1003 未执行");
                try {
                    r = op->forward(*in_ptr);
                } catch (const std::exception& e) {
                    task_generic_failed(seq, node,
                                        std::string("V3R1003 前向异常: ") + e.what());
                    return;
                } catch (...) {
                    task_generic_failed(seq, node, "V3R1003 前向未知异常");
                    return;
                }
                if (!r.ok()) {
                    task_generic_failed(seq, node, "V3R1003 节点前向失败: " + r.message());
                    return;
                }
                task_generic_done(seq, node, std::move(r).value());
            }, &f);
        } else {
            submit_locked_task(
                [this, seq, node, inputs = std::move(inputs), op V3PROF_CAPTURE(prof)]() mutable {
                    V3PROF_TASK_SCOPE(prof, prof_scope);
                    mylib::result<Tensor> r = mylib::result<Tensor>::failure(
                        mylib::error_code::internal_error, "V3R1003 未执行");
                    try {
                        r = op->forward_multi(inputs);
                    } catch (const std::exception& e) {
                        task_generic_failed(seq, node,
                                            std::string("V3R1003 前向异常: ") + e.what());
                        return;
                    } catch (...) {
                        task_generic_failed(seq, node, "V3R1003 前向未知异常");
                        return;
                    }
                    if (!r.ok()) {
                        task_generic_failed(seq, node, "V3R1003 节点前向失败: " + r.message());
                        return;
                    }
                    task_generic_done(seq, node, std::move(r).value());
                }, &f);
        }
        for (int b = 1; b < blocks; ++b) {
            ++blocks_dispatched_;
            submit_locked_task([this, seq, node]() { task_account_done(seq, node); }, &f);
        }
    }

    void submit_locked_task(std::function<void()> fn, Frame* frame = nullptr) {
        if (frame) ++frame->active;
        ++active_tasks_;
        try {
            ::runtime::get_pool().submit_lightweight(std::move(fn));
        } catch (const std::exception& e) {
            if (frame && frame->active > 0) --frame->active;
            --active_tasks_;
            fail_all_locked(std::string("V3R1009 块任务提交失败: ") + e.what());
        } catch (...) {
            if (frame && frame->active > 0) --frame->active;
            --active_tasks_;
            fail_all_locked("V3R1009 块任务提交失败（未知异常）");
        }
    }

    void fail_all_locked(const std::string& err) {
        stopping_ = true;
        error_ = err;
        valid_ = false;
        for (auto& entry : frames_) {
            Frame& f = *entry.second;
            if (!f.completed) {
                f.failed = true;
                f.completed = true;
                f.error = err;
                f.t_done = Clock::now();
                ++frames_failed_;
            }
        }
        cv_.notify_all();
    }

    // ── 驱动线程内联执行（2026-11-15 用户裁定：单块复合节点）─────────────────
    //
    // 为什么这样能拿到与 V1 同级的算子内并行（落地依据）：
    //   V1 在 InferenceEngine::predict（inference_engine.cpp:517）用
    //   core::intraop_subtask_scope(hardware_concurrency) 给调用线程置「算子内并行
    //   提示」，随后在**同一（非池）线程**上顺序执行算子 ⇒ 算子内的 conv/pooling/
    //   concat 走 core::decide_intraop → 并行块。V3 若把节点投进池任务执行，
    //   runtime::in_pool_task() 为真 ⇒ decide_intraop / gemm_mt 的第一道闸直接判
    //   单线程（嵌套防过载，合法且不可绕）。故在「单帧延迟模式」下把单块节点交给
    //   API 驱动线程内联执行，并在 forward 外层套同一 intraop 作用域——这只是把
    //   「何时/在哪算」放回 V1 的位置，算子数值实现与块切分口径一字未改。
    // 该形态不等待任何子任务（inline_waits 恒 0）；执行期无图变换、无宽度启发式。
    bool has_inline_candidate_locked() const {
        for (const auto& e : inline_ready_) {
            auto fit = frames_.find(e.first);
            if (fit == frames_.end()) continue;
            const Frame& f = *fit->second;
            const int n = e.second;
            if (f.completed || f.failed || f.done[n] || !f.started[n]) continue;
            if (forward_busy_[static_cast<std::size_t>(n)]) continue;
            return true;
        }
        return false;
    }

    // 取一个可执行的内联任务（持锁）：帧失效/已完成/节点已完成的条目直接丢弃。
    // 同节点跨帧单飞行由 forward_busy_ 保证（算子实例有可变前向缓存）。
    bool pop_inline_locked(std::uint64_t& seq, int& node) {
        for (auto it = inline_ready_.begin(); it != inline_ready_.end();) {
            const std::uint64_t s = it->first;
            const int n = it->second;
            auto fit = frames_.find(s);
            if (fit == frames_.end()) {
                it = inline_ready_.erase(it);
                continue;
            }
            Frame& f = *fit->second;
            if (f.completed || f.failed || f.done[n] || !f.started[n]) {
                it = inline_ready_.erase(it);
                continue;
            }
            if (forward_busy_[static_cast<std::size_t>(n)]) {
                ++it;   // 该节点算子实例正在另一线程前向：留给下一次（由完成回调唤醒）
                continue;
            }
            forward_busy_[static_cast<std::size_t>(n)] = 1;
            ++f.active;
            blocks_dispatched_ += static_cast<std::uint64_t>(nodes_[static_cast<std::size_t>(n)].blocks);
            seq = s;
            node = n;
            inline_ready_.erase(it);
            return true;
        }
        return false;
    }

    // 无锁执行一个内联节点（本函数在锁外调用；失败/成功都经 finish_inline_* 回锁收口）。
    void execute_inline_job(std::uint64_t seq, int node) {
        const PlanNode& pn = plan_.nodes[static_cast<std::size_t>(node)];
        // 性能调试层（T2）：内联路径单独计时（path=inline，不与池任务混算）。
        // 关闭态下 V3PROF_NODE_DECL_INLINE 展开为无标识符的空语句（P4 口径）。
        V3PROF_NODE_DECL_INLINE(prof, seq, node, pn.op_key.c_str());
        const Tensor* single_in = nullptr;
        std::vector<Tensor> multi_inputs;
        std::string err;

        {   // 输入快照（锁内取指针；帧不会在此期间被擦除：本节点已 started 且 active>0）
            std::lock_guard<std::mutex> lock(m_);
            auto it = frames_.find(seq);
            if (it == frames_.end()) {
                forward_busy_[static_cast<std::size_t>(node)] = 0;
                return;
            }
            Frame& f = *it->second;
            if (f.completed || f.failed) {
                if (f.active > 0) --f.active;
                forward_busy_[static_cast<std::size_t>(node)] = 0;
                wake_deferred_locked(node);
                return;
            }
            std::size_t first_slot = 0;
            bool first_found = false;
            if (pn.inputs.size() > 1) multi_inputs.reserve(pn.inputs.size());
            for (const auto& [port, vname] : pn.inputs) {
                (void)port;
                auto sit = slot_of_value_.find(vname);
                if (sit == slot_of_value_.end()) {
                    err = "V3R1002 节点 " + pn.name + " 的输入值不在内存计划: " + vname;
                    break;
                }
                const auto slot = static_cast<std::size_t>(sit->second);
                if (!f.slot_ready[slot]) {
                    err = "V3R1002 节点 " + pn.name + " 的输入值未就绪: " + vname;
                    break;
                }
                if (!first_found) {
                    first_slot = slot;
                    first_found = true;
                }
                if (pn.inputs.size() > 1) multi_inputs.push_back(f.slots[slot]);
            }
            if (err.empty() && !first_found) err = "V3R1002 节点 " + pn.name + " 无输入";
            if (err.empty() && pn.inputs.size() == 1) single_in = &f.slots[first_slot];
        }
        if (!err.empty()) {
            finish_inline_failed(seq, node, err);
            return;
        }

        auto op = plan_.operators[static_cast<std::size_t>(node)];
        mylib::result<Tensor> r = mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "V3R1003 未执行");
        {
            // 用户 2026-11-15 裁定：允许复用 AI 层 intraop 封装（与 V1 predict() 同口径）。
            // 缺省关（C2 位级门优先，见 SessionOptions::inline_intraop 注释）：内联执行
            // 本身不改变算子路径；开了 intraop 才走算子的列/行分块并行。
            const core::intraop_subtask_scope intraop_hint(
                opts_.inline_intraop ? static_cast<int>(std::thread::hardware_concurrency())
                                     : 0);
            // 执行单元 RAII：内联 forward 进出各一次（并发峰值恒 1，时长 = forward）。
            // 收口不在这里做——内联与池任务共用 maybe_complete_node_locked 那一个
            // 「节点完成」点（见那里的 V3PROF_END_NODE_FRAME）。
            V3PROF_TASK_SCOPE(prof, prof_scope);
            if (single_in != nullptr) {
                try {
                    r = op->forward(*single_in);
                } catch (const std::exception& e) {
                    finish_inline_failed(seq, node,
                                         std::string("V3R1003 前向异常: ") + e.what());
                    return;
                } catch (...) {
                    finish_inline_failed(seq, node, "V3R1003 前向未知异常");
                    return;
                }
            } else {
                try {
                    r = op->forward_multi(multi_inputs);
                } catch (const std::exception& e) {
                    finish_inline_failed(seq, node,
                                         std::string("V3R1003 前向异常: ") + e.what());
                    return;
                } catch (...) {
                    finish_inline_failed(seq, node, "V3R1003 前向未知异常");
                    return;
                }
            }
        }
        if (!r.ok()) {
            finish_inline_failed(seq, node, "V3R1003 节点前向失败: " + r.message());
            return;
        }
        finish_inline_done(seq, node, std::move(r).value());
    }

    // 内联完成收口：与 task_generic_done 同口径（发布输出、块计数、依赖递减），
    // 但不涉及池任务计数（本线程不在池任务内，也不等待任何子任务）。
    void finish_inline_done(std::uint64_t seq, int node, Tensor result) {
        std::unique_lock<std::mutex> lock(m_);
        auto it = frames_.find(seq);
        const std::size_t nidx = static_cast<std::size_t>(node);
        if (it != frames_.end()) {
            Frame& f = *it->second;
            const PlanNode& pn = plan_.nodes[nidx];
            auto out_it = slot_of_value_.find(pn.outputs.begin()->second);
            if (out_it != slot_of_value_.end()) {
                f.slots[static_cast<std::size_t>(out_it->second)] = std::move(result);
            }
            f.compute_done[node] = 1;
            const int nb = nodes_[nidx].blocks;
            blocks_completed_ += static_cast<std::uint64_t>(nb);
            f.blocks_done[node] += nb;
            ++nodes_inlined_;
            if (f.active > 0) --f.active;
            forward_busy_[nidx] = 0;
            wake_deferred_locked(node);
            maybe_complete_node_locked(f, node);
        } else {
            forward_busy_[nidx] = 0;
            wake_deferred_locked(node);
        }
        cv_.notify_all();
    }

    void finish_inline_failed(std::uint64_t seq, int node, const std::string& err) {
        std::unique_lock<std::mutex> lock(m_);
        const std::size_t nidx = static_cast<std::size_t>(node);
        auto it = frames_.find(seq);
        if (it != frames_.end()) {
            Frame& f = *it->second;
            fail_frame_locked(f, err);
            if (f.active > 0) --f.active;
        }
        forward_busy_[nidx] = 0;
        wake_deferred_locked(node);
        cv_.notify_all();
    }

    // ── 任务完成回调：只做「递减依赖 / 推入就绪 / 让出线程」 ────────────────
    void task_generic_done(std::uint64_t seq, int node, Tensor result) {
        std::unique_lock<std::mutex> lock(m_);
        auto it = frames_.find(seq);
        if (it != frames_.end()) {
            Frame& f = *it->second;
            const PlanNode& pn = plan_.nodes[static_cast<std::size_t>(node)];
            auto out_it = slot_of_value_.find(pn.outputs.begin()->second);
            if (out_it != slot_of_value_.end()) {
                f.slots[static_cast<std::size_t>(out_it->second)] = std::move(result);
            }
            f.compute_done[node] = 1;
            ++blocks_completed_;
            ++f.blocks_done[node];
            if (f.active > 0) --f.active;
            forward_busy_[static_cast<std::size_t>(node)] = 0;
            wake_deferred_locked(node);
            maybe_complete_node_locked(f, node);
        } else {
            forward_busy_[static_cast<std::size_t>(node)] = 0;
            wake_deferred_locked(node);
        }
        finish_task_locked();
        cv_.notify_all();
    }

    void task_generic_failed(std::uint64_t seq, int node, const std::string& err) {
        std::unique_lock<std::mutex> lock(m_);
        auto it = frames_.find(seq);
        if (it != frames_.end()) {
            Frame& f = *it->second;
            fail_frame_locked(f, err);
            if (f.active > 0) --f.active;
        }
        forward_busy_[static_cast<std::size_t>(node)] = 0;
        wake_deferred_locked(node);
        finish_task_locked();
        cv_.notify_all();
    }

    void task_account_done(std::uint64_t seq, int node) {
        std::unique_lock<std::mutex> lock(m_);
        auto it = frames_.find(seq);
        if (it != frames_.end()) {
            Frame& f = *it->second;
            ++blocks_completed_;
            ++f.blocks_done[node];
            if (f.active > 0) --f.active;
            maybe_complete_node_locked(f, node);
        }
        finish_task_locked();
        cv_.notify_all();
    }

    void task_conv_done(std::uint64_t seq, int node) {
        std::unique_lock<std::mutex> lock(m_);
        auto it = frames_.find(seq);
        if (it != frames_.end()) {
            Frame& f = *it->second;
            ++blocks_completed_;
            ++f.blocks_done[node];
            if (f.active > 0) --f.active;
            maybe_complete_node_locked(f, node);
        }
        finish_task_locked();
        cv_.notify_all();
    }

    void task_conv_failed(std::uint64_t seq, int node, const std::string& err) {
        std::unique_lock<std::mutex> lock(m_);
        auto it = frames_.find(seq);
        if (it != frames_.end()) {
            Frame& f = *it->second;
            fail_frame_locked(f, err);
            if (f.active > 0) --f.active;
        }
        finish_task_locked();
        cv_.notify_all();
    }

    void finish_task_locked() {
        if (active_tasks_ > 0) --active_tasks_;
        cv_.notify_all();
    }

    void wake_deferred_locked(int node) {
        auto it = deferred_.find(node);
        if (it == deferred_.end()) return;
        const std::vector<std::uint64_t> seqs = std::move(it->second);
        deferred_.erase(it);
        for (const std::uint64_t seq : seqs) {
            auto fit = frames_.find(seq);
            if (fit == frames_.end()) continue;
            Frame& f = *fit->second;
            if (f.completed || f.failed || f.started[node] || f.done[node] || f.queued[node]) {
                continue;
            }
            f.queued[node] = 1;
            ready_.emplace_back(seq, node);
        }
        drive_locked();
    }

    void maybe_complete_node_locked(Frame& f, int node) {
        if (f.done[node] || f.failed) return;
        const NodeInfo& ni = nodes_[static_cast<std::size_t>(node)];
        if (f.blocks_done[node] < ni.blocks) return;
        // 块内核节点走「块完成计数」；整节点前向路径（含块内核回退）还要求
        // 前向任务已完成，避免完成令牌先到、输出尚未写入时提前完成节点。
        const bool needs_compute = !ni.block_kernel || f.generic_fallback[node];
        if (needs_compute && !f.compute_done[node]) return;
        // 节点完成：发布输出值到内存计划槽，递减消费者依赖
        const PlanNode& pn = plan_.nodes[static_cast<std::size_t>(node)];
        auto out_it = slot_of_value_.find(pn.outputs.begin()->second);
        if (out_it != slot_of_value_.end()) {
            f.slot_ready[static_cast<std::size_t>(out_it->second)] = 1;
        }
        f.done[node] = 1;
        ++f.nodes_done;
        // 性能调试层（T2）：节点收口（每节点恰一行，幂等）——内联与池任务两条路径
        // 都在这里统一出行，避免「两条收口各写一份」的漂移。关闭态为空 inline。
        V3PROF_END_NODE_FRAME(f.seq, node);
        for (const int c : ni.consumers) {
            if (f.done[c]) continue;
            if (--f.deps[c] == 0 && !f.started[c] && !f.queued[c]) {
                f.ready[c] = 1;
                f.queued[c] = 1;
                ready_.emplace_back(f.seq, c);
            }
        }
        if (f.nodes_done == static_cast<int>(plan_.nodes.size()) && !f.completed) {
            f.completed = true;
            f.t_done = Clock::now();
            ++frames_completed_;
            // 性能调试层（T2）帧级收口：frame_ms 与交付侧同口径（submit→最后节点完成）。
            // P2 修复轮：整段（取时 + duration_cast + 变量）必须在 #if 内 —— 关闭态
            // 不再执行 steady_clock::now()，也不留无人使用的 prof_frame_ms。
#if MYLIB_V3_PROFILE
            const double prof_frame_ms =
                std::chrono::duration<double, std::milli>(f.t_done - f.t_submit).count();
            V3PROF_FRAME_COMPLETED(f.seq, prof_frame_ms);
#endif
        }
        // 继续驱动就绪队列（提交即回退：本回调不递归执行下游节点，只入队）
        drive_locked();
        cv_.notify_all();
    }

    void fail_frame_locked(Frame& f, const std::string& err) {
        if (f.failed || f.completed) return;
        f.failed = true;
        f.completed = true;
        f.error = err;
        f.t_done = Clock::now();
        ++frames_failed_;
        ready_.erase(std::remove_if(ready_.begin(), ready_.end(),
                                    [&](const std::pair<std::uint64_t, int>& e) {
                                        return e.first == f.seq;
                                    }),
                     ready_.end());
        cv_.notify_all();
    }

    // 哲学修复轮（R1 / gate 7）：块内核选择 = f(plan.block_kernel_kind, 开关)。
    // **不看 op_key 字符串**：kind 由注册表 OperatorDesc::block_kernel_kind 声明、
    // 编译期写进 plan；当前只实现 "conv2d"（实例必须是 Conv2dOperator）。kind 非空
    // 但执行器找不到该 kind 的实现（或实例类型不符）⇒ 返回 false 让节点走整节点
    // 前向，并计入 block_kernel_fallback_nodes（可证回退，不是错误）。
    bool pick_block_kernel(std::size_t i) {
        const std::string& kind = plan_.nodes[i].block_kernel_kind;
        if (kind.empty() || !opts_.use_block_kernels) return false;
        bool kernel = false;
        if (kind == "conv2d") {
            kernel = dynamic_cast<operators::Conv2dOperator*>(
                         plan_.operators[i].get()) != nullptr;
        }
        if (kernel) {
            ++block_kernel_nodes_;
        } else {
            ++block_kernel_fallback_nodes_;
        }
        return kernel;
    }

    // ── 状态 ────────────────────────────────────────────────────────────────
    const ExecPlan& plan_;
    SessionOptions opts_;
    bool valid_ = false;
    bool stopping_ = false;
    std::string error_;

    std::vector<NodeInfo> nodes_;
    std::map<std::string, int> node_index_;
    std::map<std::string, int> slot_of_value_;
    std::size_t slot_count_ = 0;
    std::vector<std::pair<std::string, int>> node_blocks_;
    int block_kernel_nodes_ = 0;
    // 哲学修复轮（R1）：plan 声明 kind 但无可执行实现 ⇒ 回落整节点前向的节点数。
    int block_kernel_fallback_nodes_ = 0;

    std::map<std::uint64_t, std::unique_ptr<Frame>> frames_;
    std::deque<std::pair<std::uint64_t, int>> ready_;
    // 内联就绪队列：单块节点（裁定放行的「驱动线程内联执行」形态）
    std::deque<std::pair<std::uint64_t, int>> inline_ready_;
    bool inline_mode_ = false;
    std::map<int, std::vector<std::uint64_t>> deferred_;
    std::vector<char> forward_busy_;
    std::uint64_t next_seq_ = 1;
    std::uint64_t delivered_max_seq_ = 0;

    mutable std::mutex m_;
    std::condition_variable cv_;
    std::size_t active_tasks_ = 0;

    std::uint64_t blocks_dispatched_ = 0;
    std::uint64_t blocks_completed_ = 0;
    std::uint64_t inline_waits_ = 0;
    std::uint64_t nodes_inlined_ = 0;
    std::uint64_t frames_submitted_ = 0;
    std::uint64_t frames_completed_ = 0;
    std::uint64_t frames_delivered_ = 0;
    std::uint64_t frames_dropped_ = 0;
    std::uint64_t frames_failed_ = 0;
};

// ════════════════════════════════════════════════════════════════════════════
// Session 转发
// ════════════════════════════════════════════════════════════════════════════

Session::Session(const ExecPlan& plan, const SessionOptions& opts)
    : impl_(std::make_unique<Impl>(plan, opts)) {}

Session::~Session() = default;

bool Session::valid() const noexcept { return impl_->valid(); }

const std::string& Session::error() const noexcept { return impl_->error(); }

const ExecPlan& Session::plan() const noexcept { return impl_->plan(); }

mylib::result<std::vector<Tensor>> Session::run_frame(const std::vector<Tensor>& inputs) {
    return impl_->run_frame(inputs);
}

mylib::result<std::uint64_t> Session::submit(const std::vector<Tensor>& inputs) {
    return impl_->submit(inputs);
}

std::optional<Delivery> Session::try_take() { return impl_->try_take(); }

std::optional<Delivery> Session::wait_take(std::chrono::milliseconds timeout) {
    return impl_->wait_take(timeout);
}

std::size_t Session::inflight() const { return impl_->inflight(); }

SessionStats Session::stats() const { return impl_->stats(); }

}  // namespace AI::neural_network::v3::run
