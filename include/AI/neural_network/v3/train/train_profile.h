// train_profile.h - T6 训练路径性能调试层（与推理调试层同一开关，产物独立）
//
// 方案：docs/compose/plans/2026-12-12-v3执行器train变体生产化.md §6 T6（C7 调试层接线）。
//
// ── 与推理调试层（v3/run/profile_layer.h）的关系 ────────────────────────────
// 开关完全复用推理侧的编译期宏 MYLIB_V3_PROFILE（定义点 include/debug/debug_config.hpp，
// 缺省 _DEBUG ? 1 : 0：Debug 构型开、Release 构型关）。本层不新增任何开关、不加 CMake
// option、不改缓存。但产物与 schema 完全独立：
//   · 推理层：v3_profile.json / v3_profile.csv / v3_profile_frames.csv，13 字段逐算子行；
//   · 训练层（本文件）：v3_train_profile.json / v3_train_profile.csv /
//     v3_train_profile_stages.csv，训练阶段行 + 训练节点行（10 字段）。
// 两者不共用文件名、不共用表头、不共用聚合口径；推理 13 字段 schema 由推理层单方冻结，
// 本层不读写它，也不往它的 JSON 里追加任何键。
//
// ── 关闭态零开销（C7） ─────────────────────────────────────────────────────
// 关闭态（MYLIB_V3_PROFILE == 0）下：本头的类型/函数声明与 train_profile.cpp 的实现段
// 整段被 #if 剔除，train_profile.cpp 编成空 TU；插桩点一律写成 V3TPROF_* 宏，关闭态
// 展开为 (void)0，实参在预处理期即被丢弃（连实参里的字符串字面量与标识符都不进二进制）。
// 故关闭态：无计时、无字符串、无分支、无符号。可证性检查见手册
// executor.md §10.4（关闭态零开销检索口径）与 T6 检查点：
// Release 产物的 train_profile.obj 与训练相关 exe 里搜训练 schema 串 0 命中。
//
// ── 开启态的数据模型 ───────────────────────────────────────────────────────
// 阶段行（stage）五类，名字与顺序冻结在 k_stage_names：
//   data（取一个样本：Dataset::get + 画布校验）
//   forward（一次 session.forward，含全部前向节点）
//   loss（一次 LossBridge::step_sample：assign + loss + dPred）
//   backward（一次 session.backward，含全部反向节点）
//   step（一次 Optimizer::step）
// 节点行（node）逐前向节点与逐反向节点各一行：
//   phase 取 forward / backward；node 为计划节点下标；op_key 为算子键；
//   wall_ms 为该节点在本线程上的实际执行墙钟；concurrency 为该节点投递的执行单元数
//   （driver 是唯一前向形态，恒 1；字段保留以免改冻结 schema）；tasks 为节点执行任务数
//   （恒 1，本执行体一个节点就是一个任务）；grad_bytes 只对反向节点有意义 = 该节点产出
//   的输入梯度总字节数（前向节点恒 0）。
// 冻结字段（顺序即输出顺序，唯一定义在 train_profile.cpp）：
//   节点行：phase, epoch, batch, step, node, op_key, wall_ms, concurrency, tasks, grad_bytes
//   阶段行：stage, calls, samples, nodes, total_ms
// 其中 epoch/batch/step 为该节点所属的训练上下文（由 Trainer 每个样本设置一次；
// step = session 的累计前向次数，即「一次前向 + 一次反向」的步号）。
//
// ── 退出期输出铁律（沿用推理层）────────────────────────────────────────────
// 汇总只走 C 标准 I/O（fopen/fwrite/fflush/fclose 与 stderr），绝不包含 message 模块，
// 也不使用 std::cout / std::cerr：退出期与线程池/日志静态析构竞态，历史已复现
// 0xC0000409 与 0xC00005。
//
// ── 怎么用（入口 TU）──────────────────────────────────────────────────────
// 开启构型下在入口 TU 声明一个实例即可（栈上局部实例亦可，析构即写盘）：
//     MYLIB_TRAIN_PROFILE_DECLARE_LAYER(g_v3_train_profile);
// 需要进程内读产物时调 flush_now()（幂等）。关闭构型下该宏展开为空，调用方的这行
// 不产生任何代码与字符串。

#pragma once

#include "AI/neural_network/v3/run/profile_switch.h"

#include <cstddef>
#include <cstdint>

#if MYLIB_V3_PROFILE
#include <memory>
#include <string>
#include <vector>
#endif

namespace AI::neural_network::v3::train_profile {

#if MYLIB_V3_PROFILE

// 冻结的 schema 常量（唯一定义点在 train_profile.cpp）
extern const char* const k_schema_id;
extern const char* const k_node_fields[];      // 10 项，见文件头
extern const std::size_t k_node_field_count;
extern const char* const k_stage_fields[];     // 5 项，见文件头
extern const std::size_t k_stage_field_count;
extern const char* const k_stage_names[];      // data / forward / loss / backward / step
extern const std::size_t k_stage_name_count;
extern const char* const k_json_top_keys[];
extern const std::size_t k_json_top_key_count;

struct node_row {
    std::string phase;   // forward | backward
    std::uint64_t epoch = 0;
    std::uint64_t batch = 0;
    std::uint64_t step = 0;
    int node = -1;
    std::string op_key;
    double wall_ms = 0.0;
    int concurrency = 0;
    int tasks = 0;
    std::uint64_t grad_bytes = 0;
};

struct stage_row {
    std::string stage;
    std::uint64_t calls = 0;
    std::uint64_t samples = 0;
    std::uint64_t nodes = 0;
    double total_ms = 0.0;
};

// 节点采样的句柄：只含一个稳定指针（采样单元由层自己持有）
struct node_probe {
    void* cell = nullptr;
    bool active() const noexcept { return cell != nullptr; }
};

// 调试层本体（入口 TU 构造实例；析构 = 汇总写盘）
class layer {
public:
    // dir 为空 ⇒ 输出到当前工作目录。文件只在析构或显式 flush_now 时创建。
    explicit layer(const char* dir = "");
    ~layer();
    layer(const layer&) = delete;
    layer& operator=(const layer&) = delete;

    // 立即汇总写出（幂等）。返回 0 成功；非 0 = 输出失败（不抛、不改退出码）。
    int flush_now();
    bool flushed() const noexcept;
    const char* dir() const noexcept;
    static layer* active() noexcept;

    struct impl;
    impl* raw_impl() const noexcept;

private:
    int flush_impl(bool exit_path);

    std::unique_ptr<impl> impl_;
};

// 采样入口（无层实例时全部 no-op；绝不把异常抛进训练循环）
std::int64_t now_ns() noexcept;
void set_context(std::uint64_t epoch, std::uint64_t batch, std::uint64_t step) noexcept;
void add_stage(const char* stage, std::int64_t t0_ns, std::uint64_t calls,
               std::uint64_t samples) noexcept;
node_probe begin_node(const char* phase, int node, const char* op_key) noexcept;
void end_node(node_probe probe, int concurrency, int tasks,
              std::uint64_t grad_bytes) noexcept;

// 插桩点宏（开启态 → 真实调用）
#  define V3TPROF_TICK(var) \
      const std::int64_t var = ::AI::neural_network::v3::train_profile::now_ns()
#  define V3TPROF_STAGE(stage, t0, calls, samples) \
      ::AI::neural_network::v3::train_profile::add_stage((stage), (t0), (calls), (samples))
#  define V3TPROF_CONTEXT(epoch, batch, step) \
      ::AI::neural_network::v3::train_profile::set_context((epoch), (batch), (step))
#  define V3TPROF_NODE_DECL(var, phase, node, opkey)                         \
      const auto var = ::AI::neural_network::v3::train_profile::begin_node(   \
          (phase), (node), (opkey))
#  define V3TPROF_NODE_END(var, concurrency, tasks, grad_bytes)              \
      ::AI::neural_network::v3::train_profile::end_node((var), (concurrency), \
                                                        (tasks), (grad_bytes))
#  define V3TPROF_GRAD_BYTES_DECL(var) std::uint64_t var = 0
#  define V3TPROF_GRAD_BYTES_ADD(var, grads)                                  \
      for (const auto& v3tprof_g : (grads)) {                                 \
          var += static_cast<std::uint64_t>(v3tprof_g.values().size()) *      \
                 static_cast<std::uint64_t>(sizeof(float));                   \
      }

#else  // !MYLIB_V3_PROFILE

// 关闭态：只有宏，没有类型、没有函数、没有字符串、没有变量声明。
// 插桩点展开为 (void)0，实参在预处理期被丢弃。
#  define V3TPROF_TICK(var) ((void)0)
#  define V3TPROF_STAGE(stage, t0, calls, samples) ((void)0)
#  define V3TPROF_CONTEXT(epoch, batch, step) ((void)0)
#  define V3TPROF_NODE_DECL(var, phase, node, opkey) ((void)0)
#  define V3TPROF_NODE_END(var, concurrency, tasks, grad_bytes) ((void)0)
#  define V3TPROF_GRAD_BYTES_DECL(var) ((void)0)
#  define V3TPROF_GRAD_BYTES_ADD(var, grads) ((void)0)

#endif  // MYLIB_V3_PROFILE

}  // namespace AI::neural_network::v3::train_profile

// 入口声明宏：关闭态展开为空（C7：不留符号、不留字符串）。
#if MYLIB_V3_PROFILE
#  define MYLIB_TRAIN_PROFILE_DECLARE_LAYER(var) \
      ::AI::neural_network::v3::train_profile::layer var
#else
#  define MYLIB_TRAIN_PROFILE_DECLARE_LAYER(var)
#endif
