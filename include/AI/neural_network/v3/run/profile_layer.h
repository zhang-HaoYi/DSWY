// profile_layer.h - V3 执行器性能调试层（T2）：编译期开关 + 退出期直接 I/O
//
// 方案：docs/compose/plans/2026-11-21-v3-executor-perf-profiling.md §6 T2。
//
// ── 开关形态（用户裁定，方案 §4）────────────────────────────────────────────
// 开关 = 编译期宏 `MYLIB_V3_PROFILE`（定义点已迁至中立头
// include/debug/debug_config.hpp，`profile_switch.h` 只剩兼容 include；缺省
// `_DEBUG ? 1 : 0` —— Debug 构型开、Release 构型关，两态分支兜底）。**不经 CMake
// option、不加 -D、不改缓存**（C7 禁改顶层 CMakeLists / cmake/）：
//   · 关闭（Release 构型缺省 / 显式置 0）：本头的实现声明段与 profile_layer.cpp **整段被 `#if` 剔除**
//     ⇒ schema 串、CSV 表头、JSON 键名、输出文件路径串都不进二进制；
//     执行器侧的插桩点经下面的 **V3PROF_* 宏**展开为空语句/空表达式 ⇒ 连函数名与
//     类型名都不出现在目标文件的任何元数据里（C1「不留函数、不留分支、不留串」）。
//   · 开启：把 profile_switch.h 里的 `MYLIB_V3_PROFILE` 改成 1，重建
//     `mylib_ai_neural_network_v3_executor` 与目标可执行，并在**入口 cpp**（demo /
//     测试的 main 所在 TU）声明一个静态实例：
//         MYLIB_V3_PROFILE_DECLARE_LAYER(g_v3_profile);
//     该实例的**析构函数**在进程退出时写出 JSON+CSV 并打印汇总；不需要调用方显式
//     flush，也没有其它生命周期钩子。
//
// ── 为什么插桩点是宏而不是空 inline 函数（C1 的可证性）──────────────────────
// MSVC Release 用 `/O2 /GL`（全程序优化）：空 inline 函数虽然会被内联掉、不产出
// 指令，但它的**名字仍留在 .obj 的 IL 元数据流里**（`strings` 能查到 mangled 名）。
// 用户裁定是「未定义则整段源码被 #if 剔除，不留函数、不留分支、不留字符串」，因此
// 调用点必须能被预处理掉：所有插桩点一律写成 V3PROF_* 宏，关闭态展开为空语句，
// 源码里唯一还留着的是宏名（宏在预处理期就消失了）。
//
// ── 退出期输出（用户硬裁定）─────────────────────────────────────────────────
// 析构只用 C 标准 I/O（fopen / fwrite / fflush / fclose，直写 stderr 与显式句柄）：
// **绝不调用 message 模块**（print / MES:: 一律禁止）——退出期与线程池/日志静态
// 析构竞态，历史已复现 0xC0000409 与 0xC00005。句柄在 flush_now() 内显式关闭。
//
// ── 采集的四类证据（方案 §6 T2）────────────────────────────────────────────
//  ① 逐算子 CPU 墙钟：内联执行与池任务两条路径**分别**计时（path=inline|pool）；
//  ② 节点内实际并发度：同一 (帧, 节点) 内同时活跃的执行单元**峰值**（真实采样）；
//  ③ 池投递数与任务时长分布：dispatched_tasks / task_ms_mean / p50 / p90；
//  ④ 帧级与传输级分段：submit→帧完成 ms、上传/下载次数与字节。
//
// ── 固定 schema（字段名与顺序冻结，唯一定义在 profile_layer.cpp）────────────
//  逐算子行（JSON rows[] 与 v3_profile.csv 同源同序，数值由同一个格式化函数产出
//  ⇒ 两份输出的同名字段逐字符一致）：
//     frame, node, op_key, backend, path, wall_ms, peak_concurrency,
//     dispatched_tasks, task_ms_mean, task_ms_p50, task_ms_p90,
//     upload_bytes, download_bytes
//  帧级行（JSON frames[] 与 v3_profile_frames.csv）：
//     frame, frame_ms, nodes, dispatched_tasks, upload_bytes, download_bytes
//
// ── 字段口径（质量轮按此复核）──────────────────────────────────────────────
//  · `wall_ms`：该节点**实际计算**墙钟 = 「首个执行单元开始 → 末个执行单元结束」的
//    跨度（不含该节点在池队列里的排队等待）。内联节点只有 1 个执行单元，跨度即
//    forward 调用本身的墙钟。
//  · `peak_concurrency`：该 (帧, 节点) 内同时活跃的执行单元数峰值。内联节点恒为 1
//    （驱动线程单线程执行）；conv 块内核节点应 >1（池内并行）。
//  · `dispatched_tasks`：该节点投递的**执行任务**数——池任务节点 = plan.schedule 的
//    blocks（整节点前向节点含 blocks-1 个纯完成令牌），内联节点 = 1。
//    task_ms_* 只统计**真正执行计算**的执行单元（完成令牌不计）⇒ conv 节点样本数
//    == blocks，整节点前向节点 == 1，内联节点 == 1。
//  · `path`：`inline`（驱动线程内联执行）/ `pool`（线程池任务）/ `gpu_seq`
//    （GPU 执行器的顺序单帧路径）。
//  · `upload_bytes` / `download_bytes`：该节点执行的传输字节（GPU 路径按实际
//    下载量记账；CPU 路径恒 0）。
//  · 帧级行的 nodes / dispatched_tasks / 字节 = 该帧逐算子行的聚合（唯一事实源）。

#pragma once

#include "AI/neural_network/v3/run/profile_switch.h"

#include <cstddef>
#include <cstdint>

#if MYLIB_V3_PROFILE
// 标准库头一律在命名空间之前包含（在命名空间内包含 <memory>/<atomic> 会把
// vcruntime 的 operator new 声明拖进本命名空间 ⇒ C2323）。
#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <vector>
#endif

namespace AI::neural_network::v3::profile {

// ── 传输累计（两态都有定义：宏 V3PROF_TRANSFERS() 在关闭态返回全 0 值）─────
struct transfer_totals {
    std::uint64_t up = 0;
    std::uint64_t down = 0;
    std::uint64_t uploads = 0;
    std::uint64_t downloads = 0;
};

#if MYLIB_V3_PROFILE

// ════════════════════════════════════════════════════════════════════════════
// 开启态：完整调试层
// ════════════════════════════════════════════════════════════════════════════

// ── 冻结的 schema 常量（唯一定义点在 .cpp）────────────────────────────────
extern const char* const k_schema_id;
extern const char* const k_row_fields[];      // 13 项，见文件头
extern const std::size_t k_row_field_count;
extern const char* const k_frame_fields[];
extern const std::size_t k_frame_field_count;
extern const char* const k_json_top_keys[];
extern const std::size_t k_json_top_key_count;

// 一条逐算子记录（字段顺序即输出顺序）。
struct op_row {
    std::uint64_t frame = 0;
    int node = -1;
    std::string op_key;
    std::string backend;   // "cpu" | "dx12"
    std::string path;      // "inline" | "pool" | "gpu_seq"
    double wall_ms = 0.0;
    int peak_concurrency = 0;
    int dispatched_tasks = 0;
    double task_ms_mean = 0.0;
    double task_ms_p50 = 0.0;
    double task_ms_p90 = 0.0;
    std::uint64_t upload_bytes = 0;
    std::uint64_t download_bytes = 0;
};

struct frame_row {
    std::uint64_t frame = 0;
    double frame_ms = 0.0;
    int nodes = 0;
    int dispatched_tasks = 0;
    std::uint64_t upload_bytes = 0;
    std::uint64_t download_bytes = 0;
};

// GPU 时间轴标记（镜像 T1 的 rhi::debug::timeline_mark 契约）。
struct timeline_mark {
    std::string label;
    double ms = 0.0;
};

// 采样句柄：只含一个稳定指针（采样单元由层自己持有 ⇒ 已完成的样本不会被派发方
// 的尾部 RAII 触碰成 UAF）。
struct node_probe {
    void* sample = nullptr;
    bool active() const noexcept { return sample != nullptr; }
};
inline constexpr node_probe no_probe{};

// ── GPU 时间轴弱挂接点 ────────────────────────────────────────────────────
// T1 的 include/rhi/debug/perf_timeline.h 提供「与后端无关的时间戳抽象」，但它自己
// 在自己的开关（MYLIB_PERF_TIMELINE）为 0 时整段消失（其 C1 约定）。因此本层不把它
// 拖进头文件：头里只有下面这个后端无关的 timeline_sink 槽 + attach_rhi_timeline()
// 的稳定声明（永远有定义、永远可调）。实现见 profile_layer.cpp：仅当 rhi 头存在
// 且其 MYLIB_PERF_TIMELINE 为真时才编译真实适配段，运行期还要后端报 available()
// 为真才真正挂上；任一前提不满足 ⇒ 恒返回 false，不假装可用。
// 任何后端适配器（或测试桩）都可以经 set_timeline_sink 自行挂入。不挂 ⇒ no-op。
//
// 挂接时机（T10）：本层实例的静态构造早于 rhi 设备创建，构造期解析必然失败；故
// timeline_begin_frame() 在首次帧起点惰性尝试一次 attach_rhi_timeline()，失败就
// 保持未挂接（下一帧再试），挂上之后热路径全程无锁。
struct timeline_sink {
    void* ctx = nullptr;
    const char* (*backend_name)(void*) = nullptr;
    bool (*begin_frame)(void*) = nullptr;
    std::uint32_t (*begin_mark)(void*, const char* label) = nullptr;
    void (*end_mark)(void*, std::uint32_t slot) = nullptr;
    bool (*end_frame)(void*) = nullptr;
    // 取回本轮标记；返回写入 out 的条数。
    std::size_t (*collect)(void*, timeline_mark* out, std::size_t cap) = nullptr;
};

bool set_timeline_sink(const timeline_sink* sink) noexcept;
bool timeline_available() noexcept;
const char* timeline_backend_name() noexcept;
// 尝试挂接 T1 的 rhi 时间轴：成功返回 true。rhi 头不存在、或该构建的
// MYLIB_PERF_TIMELINE 为 0（既没有 MYLIB_PERF_PROFILE，也没有中立头的
// MYLIB_DEBUG_PROFILE）、或后端报不可用 ⇒ 返回 false 且不挂。
bool attach_rhi_timeline() noexcept;

void timeline_begin_frame() noexcept;
std::uint32_t timeline_begin_mark(const char* label) noexcept;
void timeline_end_mark(std::uint32_t slot) noexcept;
void timeline_end_frame() noexcept;

// ── 执行单元 RAII：任务 lambda / 内联 forward **进出各一次** ────────────────
class task_scope {
public:
    explicit task_scope(node_probe probe) noexcept;
    ~task_scope();
    task_scope(const task_scope&) = delete;
    task_scope& operator=(const task_scope&) = delete;
    task_scope(task_scope&& other) noexcept;
    task_scope& operator=(task_scope&&) = delete;

private:
    void finish() noexcept;
    void* sample_ = nullptr;
    std::chrono::steady_clock::time_point t0_{};
};

transfer_totals transfers() noexcept;
void note_upload(std::uint64_t bytes) noexcept;
void note_download(std::uint64_t bytes) noexcept;

// ── 调试层本体（入口 cpp 声明静态实例；析构 = 汇总输出）────────────────────
class layer {
public:
    // dir 为空 ⇒ 输出到当前工作目录（v3_profile.json / v3_profile.csv /
    // v3_profile_frames.csv）。文件只在析构或显式 flush_now 时创建。
    explicit layer(const char* dir = "");
    ~layer();
    layer(const layer&) = delete;
    layer& operator=(const layer&) = delete;

    // 立即汇总写出（幂等）。返回 0 成功；非 0 = 输出失败（不抛、不改退出码）。
    // 进程内调用：全程持层互斥量（含 timeline 段），与采样线程互斥。
    int flush_now();

    bool flushed() const noexcept;
    const char* dir() const noexcept;
    static layer* active() noexcept;

    // 采样入口（同 TU 的自由函数）需要摸到 impl；对外不提供其它入口。
    struct impl;
    impl* raw_impl() const noexcept;

private:
    // P6/P7 修复轮：汇总实现的唯一入口。
    //   exit_path == true  ⇒ 退出期（析构）路径：全程持层互斥量，且跳过 timeline
    //                        段的账本锁（见 profile_layer.cpp 的说明）。
    //   exit_path == false ⇒ 进程内显式 flush_now()：持层互斥量 + timeline 段持锁。
    int flush_impl(bool exit_path);

    std::unique_ptr<impl> impl_;
};

// ── 采样入口（无 layer 时全部 no-op；绝不把异常抛进执行器）──────────────────
node_probe begin_node_pool(std::uint64_t frame_seq, int node, const char* op_key,
                           int dispatched_tasks) noexcept;
node_probe begin_node_inline(std::uint64_t frame_seq, int node,
                             const char* op_key) noexcept;
void end_node(node_probe probe) noexcept;
void end_node_frame(std::uint64_t frame_seq, int node) noexcept;
void record_gpu_node(std::uint64_t frame_seq, int node, const char* op_key,
                     const char* backend, double wall_ms,
                     std::uint64_t upload_bytes,
                     std::uint64_t download_bytes) noexcept;
void frame_submitted(std::uint64_t frame_seq) noexcept;
void frame_completed(std::uint64_t frame_seq, double frame_ms) noexcept;

// ════════════════════════════════════════════════════════════════════════════
// 插桩点宏（开启态 → 真实调用）
// ════════════════════════════════════════════════════════════════════════════
#  define V3PROF_NODE_POOL(seq, node, opkey, tasks)                       \
      ::AI::neural_network::v3::profile::begin_node_pool((seq), (node),    \
                                                         (opkey), (tasks))
// 采样句柄的声明与 lambda 捕获（P4 修复轮）：把「变量声明」和「捕获列表」一起吸收进
// 宏，关闭态两者都展开为**不含任何标识符**的文本 ⇒ 源码里连 `prof` 这个名字都不存在，
// 自然不会在 .obj 的 IL 流/元数据里留下 `__prof`（C1）。
//   · 声明：V3PROF_NODE_DECL(prof, seq, node, opkey, tasks)
//   · 捕获：在捕获列表末尾写 V3PROF_CAPTURE(prof)（开启态展开为 `, prof`）
#  define V3PROF_NODE_DECL(var, seq, node, opkey, tasks)                  \
      const auto var = V3PROF_NODE_POOL((seq), (node), (opkey), (tasks))
#  define V3PROF_NODE_DECL_INLINE(var, seq, node, opkey)                  \
      const auto var = V3PROF_NODE_INLINE((seq), (node), (opkey))
#  define V3PROF_CAPTURE(var) , var
#  define V3PROF_NODE_INLINE(seq, node, opkey)                            \
      ::AI::neural_network::v3::profile::begin_node_inline((seq), (node), (opkey))
#  define V3PROF_TASK_SCOPE(probe, var)                                   \
      ::AI::neural_network::v3::profile::task_scope var(probe)
#  define V3PROF_END_NODE(probe) \
      ::AI::neural_network::v3::profile::end_node(probe)
#  define V3PROF_END_NODE_FRAME(seq, node) \
      ::AI::neural_network::v3::profile::end_node_frame((seq), (node))
#  define V3PROF_RECORD_GPU_NODE(seq, node, opkey, backend, ms, up, down)     \
      ::AI::neural_network::v3::profile::record_gpu_node(                     \
          (seq), (node), (opkey), (backend), (ms), (up), (down))
#  define V3PROF_FRAME_SUBMITTED(seq) \
      ::AI::neural_network::v3::profile::frame_submitted(seq)
#  define V3PROF_FRAME_COMPLETED(seq, ms) \
      ::AI::neural_network::v3::profile::frame_completed((seq), (ms))
#  define V3PROF_NOTE_UPLOAD(bytes) \
      ::AI::neural_network::v3::profile::note_upload(bytes)
#  define V3PROF_NOTE_DOWNLOAD(bytes) \
      ::AI::neural_network::v3::profile::note_download(bytes)
#  define V3PROF_TRANSFERS() ::AI::neural_network::v3::profile::transfers()
#  define V3PROF_TL_BEGIN_FRAME() \
      ::AI::neural_network::v3::profile::timeline_begin_frame()
#  define V3PROF_TL_BEGIN_MARK(label) \
      ::AI::neural_network::v3::profile::timeline_begin_mark(label)
#  define V3PROF_TL_END_MARK(slot) \
      ::AI::neural_network::v3::profile::timeline_end_mark(slot)
#  define V3PROF_TL_END_FRAME() \
      ::AI::neural_network::v3::profile::timeline_end_frame()

#else  // !MYLIB_V3_PROFILE

// 关闭态：**只有宏，没有类型、没有函数、没有字符串**。
// 为什么不用空 inline 函数或空类型：MSVC `/O2 /GL` 下它们虽不产出指令，但名字与类型
// 元数据会留在 .obj 的 IL 流里（strings 可查）。用户裁定「未定义 ⇒ 整段源码被 #if
// 剔除，不留函数」，所以插桩点走下面的宏 —— 关闭态展开为字面量（`false` / `(void)0`，
// 连类型名都不出现），预处理期即消失；源码里只剩宏名（宏名不进二进制）。

#  define V3PROF_NODE_POOL(seq, node, opkey, tasks) false
// 关闭态：**不声明变量、不留标识符**（P4）。实参在替换表里不出现 ⇒ 预处理期即被丢弃，
// 连实参里的表达式也不产生任何代码。
#  define V3PROF_NODE_DECL(var, seq, node, opkey, tasks) ((void)0)
#  define V3PROF_NODE_DECL_INLINE(var, seq, node, opkey) ((void)0)
#  define V3PROF_CAPTURE(var)
#  define V3PROF_NODE_INLINE(seq, node, opkey) false
#  define V3PROF_TASK_SCOPE(probe, var) ((void)0)
#  define V3PROF_END_NODE(probe) ((void)0)
#  define V3PROF_END_NODE_FRAME(seq, node) ((void)0)
#  define V3PROF_RECORD_GPU_NODE(seq, node, opkey, backend, ms, up, down) ((void)0)
#  define V3PROF_FRAME_SUBMITTED(seq) ((void)0)
#  define V3PROF_FRAME_COMPLETED(seq, ms) ((void)0)
#  define V3PROF_NOTE_UPLOAD(bytes) ((void)0)
#  define V3PROF_NOTE_DOWNLOAD(bytes) ((void)0)
#  define V3PROF_TRANSFERS() false
#  define V3PROF_TL_BEGIN_FRAME() ((void)0)
#  define V3PROF_TL_BEGIN_MARK(label) (0xFFFFFFFFu)
#  define V3PROF_TL_END_MARK(slot) ((void)0)
#  define V3PROF_TL_END_FRAME() ((void)0)

#endif  // MYLIB_V3_PROFILE

}  // namespace AI::neural_network::v3::profile

// 入口声明宏：关闭态展开为空（C1：不留符号、不留字符串）。
#if MYLIB_V3_PROFILE
#  define MYLIB_V3_PROFILE_DECLARE_LAYER(var) \
      ::AI::neural_network::v3::profile::layer var
#else
#  define MYLIB_V3_PROFILE_DECLARE_LAYER(var)
#endif
