// bench_cpu_operator_microbench.cpp - CPU 侧单算子微基准（office@640 真实形状，两编译态）
//
// 方案：docs/compose/plans/2026-11-21-v3-executor-perf-profiling.md 第 6 节 T11
// （用户裁定 I：不做整网 A/B，只做秒级可重复的算子微基准）。
//
// ── 为什么不做整网 A/B（前车之鉴，结论来自 old/t7_cpu_ab/REPORT.md:19-29）──
// 整网两臂交错跑 12 个 run（每 run 173 到 304 s），6 个对比值中位 1.042、区间
// [0.829, 1.182] 横跨 1.0，窗口 CPU 占用还在 26% 到 77% 之间波动，最终只能写
// 无结论。整网帧时是几十个算子的串行叠加 + 调度 + 分配器抖动，任何单点改动都被
// 窗口噪声吞掉。本基准改为在同一个进程里对单个算子反复取样：每个算子一次
// forward 是毫秒量级，13 轮取样加预热在十几秒内跑完，噪声带宽压到可见范围。
//
// ── 本基准回答什么、不回答什么（硬性口径，读数字前必读）──
// 回答两件事：
//   1 该算子本身在 office@640 真实形状下有多快（direct 臂，直接调 forward）；
//   2 调试层（编译期宏 MYLIB_V3_PROFILE，定义点在 include/debug/debug_config.hpp）
//     给它加了多少开销（session 臂，经 v3 执行器跑单节点计划，比值 = 开态除以关态）。
// 不回答：整网 CPU 收益或损失。微基准的数字不得外推为整网结论，任何整网读数都
// 不属于本基准的结论范围。两臂都只改观测，不改任何算子数值实现。
//
// ── 两编译态（开关是编译期宏，所以是两次构建、两个 exe）──
//   关态：Release 构型缺省（MYLIB_V3_PROFILE 展开为 0），调试层整段代码在预处理期
//         消失，插桩点在 session 臂上展开为空语句；
//   开态：在 include/debug/debug_config.hpp 里把 MYLIB_DEBUG_PROFILE_FORCE 置 1 后
//         重建（不经过 CMake option、不传 -D、不改缓存）。
//         取证完毕必须逐字还原该头文件。
// 本程序启动时打印编译态自证行 [MB-RUN]，build_profile 必须与预期一致，否则读数作废。
//
// ── 两臂的语义差别（这是比值有意义的唯一原因）──
//   direct 臂：直接调算子 forward 或 forward_multi。调试层在这条路径上没有任何
//              插桩点，因此跨两态应当基本不变（比值约 1.00）；它就是该算子的本体成本。
//   session 臂：把该算子包成单节点 ExecPlan，经 v3::run::Session::run_frame 跑。
//              执行器在节点开始时取一次采样句柄、在执行单元进出各取一次时钟，调试层
//              开态下这些都要真花时间。office 生产路径的逐节点 wall_ms 正是这条路径
//              产出的，所以开态除以关态的比值才是调试层的真实加价。
// 两臂都按 office 计划的形态选执行路径：conv2d 在计划里有块内核 ⇒ 走池任务
// （v3_profile.csv 的 path=pool）；其余算子无块内核 ⇒ 在途 1 时由驱动线程内联
// （path=inline）。执行器缺省 inline_intraop=false，与 office 生产缺省一致。
//
// ── 输入形状（不自造小规模占位）──
// 37 个节点全部照 examples/yolov8_demo/res/models/yolov8n-office-old 的配对配置
// 与 office@640 输入推算，逐节点真实形状；算子在 office 图里出现几次就测几个形状，
// 这样占比可以直接由本基准自身归一得到，不依赖历史 CSV。
//
// ── 取样协议（抵消漂移 + 压住计时分辨率）──
// 外层轮次、内层节点：每轮里每个节点各取一次 direct 与一次 session，因此任何窗口
// 漂移对所有算子同向施加，算子之间的相对排序不受影响；每个节点在自己的 R 个样本
// 上取 p50（最近秩）。同一 exe 连跑 3 次，各算子 p50 的散度须不超过 5% 才可用。
//
// 单次迭代口径（压住计时分辨率）：office 里有 5 个节点的单次前向只有 0.1 到 0.3 ms，
// steady_clock 的分辨率与线程唤醒抖动在这个量级上会把散度推到几十个百分点。因此
// 每个样本不是「一次前向」而是「reps 次前向的总耗时除以 reps」：reps 由一次标定
// 决定（目标让每个样本落在 2 ms 量级），从而同一套协议对大算子（c2f、detect_head）
// 与小算子（silu_7）都给出可比的分位读数。reps 随节点打印，便于复核。
// 重复同一前向不改变数值语义：算子对同一输入的前向是确定的，且本基准只取耗时。
//
// ── 用法 ──
//   bench_cpu_operator_microbench [--rounds N] [--warmup N] [--only op_key]
//   --rounds 缺省 13（奇数，中位无歧义）；--warmup 缺省 3
//   stdout 为可解析行（[MB-RUN] / [MB-ROW] / [MB-AGG] / [MB-TOTAL]），退出码 0 表示全跑通。
//   开态构建运行退出时还会由调试层自身写 v3_profile.csv（cwd），可作第三方交叉核对。
//
// ── 注释纪律（STANDARDS 第 3.2 节）──
// 本文件注释不使用 Markdown 加粗标记、行内代码标记、围栏代码块与 emoji。

#include "AI/neural_network/core/cpu_dispatch.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/run/executor.h"
#include "AI/neural_network/v3/run/profile_layer.h"
#include "AI/neural_network/v3/run/profile_switch.h"
#include "runtime/thread_pool.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

// 调试层实例：开态构建下它才存在（关态宏展开为空）。必须在命名空间作用域声明，
// 与 tests/ai/neural_network/bench_inference_v1v2.cpp 的挂法同源。开态运行时它的
// 析构会把 v3_profile.csv 写到 cwd，可用来交叉核对本基准的 session 臂读数。
MYLIB_V3_PROFILE_DECLARE_LAYER(g_mb_profile);

using namespace AI::neural_network;
namespace v3ns = AI::neural_network::v3;
namespace v3run = AI::neural_network::v3::run;

namespace {

using clock_type = std::chrono::steady_clock;

double ms_since(clock_type::time_point t0) {
    return std::chrono::duration<double, std::milli>(clock_type::now() - t0).count();
}

// 最近秩 p50（样本数可为偶数：取上中位，口径固定不随样本数漂移）。
double p50_of(std::vector<double> v) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    std::size_t idx = v.size() / 2;
    if (v.size() % 2 == 0 && idx > 0) --idx;
    return v[idx];
}

// 散度 = (p90 - p10) / p50 * 100。用分位区间而不是极差来度量本轮抖动：
// 极差被单次离群（调度抢占、缓存未命中）主导，会让每次跑都「不合格」；
// 分位区间反映主体分布，与 p50 这个判据同口径。跨 exe 复现性另有独立口径
//（同一 exe 连跑 3 次，p50 之间的散度），见手册第 10.4 节。
double spread_pct(const std::vector<double>& v, double p50) {
    if (v.size() < 3 || p50 <= 0.0) return 0.0;
    std::vector<double> s(v);
    std::sort(s.begin(), s.end());
    auto at = [&s](double p) {
        std::size_t i = static_cast<std::size_t>(p * 0.01 * static_cast<double>(s.size() - 1));
        if (i >= s.size()) i = s.size() - 1;
        return s[i];
    };
    return (at(90.0) - at(10.0)) / p50 * 100.0;
}

// ── 节点规格 ────────────────────────────────────────────────────────────────
// ins：该节点在 office@640 下的输入形状（多输入算子按 office 连接序给全）；
// p：结构参数，按 op_key 约定解释（见 make_op）；
// flag：c2f 的 shortcut。
struct node_spec {
    const char* name;
    const char* op_key;
    std::vector<std::vector<size_t>> ins;
    std::vector<int> p;
    bool flag = false;
};

// office@640（N=1）逐节点真实形状。推导链：
// 640 -s2-> 320 -s2-> 160 -s2-> 80 -s2-> 40 -s2-> 20，两次 2 倍上采样回到 40 / 80。
// 三个检测尺度是 c2f / conv_6 / conv_7 之后的 80 / 40 / 20。
std::vector<node_spec> make_office_640_specs() {
    const std::size_t n = 1;
    auto sh = [](std::size_t c, std::size_t h, std::size_t w) {
        return std::vector<size_t>{1, c, h, w};
    };
    return {
        {"conv_1", "conv2d", {sh(3, 640, 640)}, {3, 16, 3, 2, 1}},
        {"bn_1", "batch_norm", {sh(16, 320, 320)}, {16}},
        {"silu_1", "silu", {sh(16, 320, 320)}, {}},
        {"conv_2", "conv2d", {sh(16, 320, 320)}, {16, 32, 3, 2, 1}},
        {"bn_2", "batch_norm", {sh(32, 160, 160)}, {32}},
        {"silu_2", "silu", {sh(32, 160, 160)}, {}},
        {"c2f_1", "c2f", {sh(32, 160, 160)}, {32, 32, 1}, true},
        {"conv_3", "conv2d", {sh(32, 160, 160)}, {32, 64, 3, 2, 1}},
        {"bn_3", "batch_norm", {sh(64, 80, 80)}, {64}},
        {"silu_3", "silu", {sh(64, 80, 80)}, {}},
        {"c2f_2", "c2f", {sh(64, 80, 80)}, {64, 64, 2}, true},
        {"conv_4", "conv2d", {sh(64, 80, 80)}, {64, 128, 3, 2, 1}},
        {"bn_4", "batch_norm", {sh(128, 40, 40)}, {128}},
        {"silu_4", "silu", {sh(128, 40, 40)}, {}},
        {"c2f_3", "c2f", {sh(128, 40, 40)}, {128, 128, 2}, true},
        {"conv_5", "conv2d", {sh(128, 40, 40)}, {128, 256, 3, 2, 1}},
        {"bn_5", "batch_norm", {sh(256, 20, 20)}, {256}},
        {"silu_5", "silu", {sh(256, 20, 20)}, {}},
        {"c2f_4", "c2f", {sh(256, 20, 20)}, {256, 256, 1}, true},
        {"sppf", "sppf", {sh(256, 20, 20)}, {256, 256, 5, 128}},
        {"up_1", "upsample", {sh(256, 20, 20)}, {2}},
        {"concat_1", "concat", {sh(256, 40, 40), sh(128, 40, 40)}, {1}},
        {"c2f_5", "c2f", {sh(384, 40, 40)}, {384, 128, 1}, false},
        {"up_2", "upsample", {sh(128, 40, 40)}, {2}},
        {"concat_2", "concat", {sh(128, 80, 80), sh(64, 80, 80)}, {1}},
        {"c2f_6", "c2f", {sh(192, 80, 80)}, {192, 64, 1}, false},
        {"conv_6", "conv2d", {sh(64, 80, 80)}, {64, 64, 3, 2, 1}},
        {"bn_6", "batch_norm", {sh(64, 40, 40)}, {64}},
        {"silu_6", "silu", {sh(64, 40, 40)}, {}},
        {"concat_3", "concat", {sh(64, 40, 40), sh(128, 40, 40)}, {1}},
        {"c2f_7", "c2f", {sh(192, 40, 40)}, {192, 128, 1}, false},
        {"conv_7", "conv2d", {sh(128, 40, 40)}, {128, 128, 3, 2, 1}},
        {"bn_7", "batch_norm", {sh(128, 20, 20)}, {128}},
        {"silu_7", "silu", {sh(128, 20, 20)}, {}},
        {"concat_4", "concat", {sh(128, 20, 20), sh(256, 20, 20)}, {1}},
        {"c2f_8", "c2f", {sh(384, 20, 20)}, {384, 256, 1}, false},
        {"detect", "detect_head",
         {sh(64, 80, 80), sh(128, 40, 40), sh(256, 20, 20)}, {}},
    };
}

// 确定性输入：[-1, 1) 伪随机，同 seed 跨运行同值（跨构建比对才有意义）。
Tensor make_input(const std::vector<size_t>& shape, std::uint32_t seed) {
    Tensor t(shape);
    std::uint32_t s = seed * 2654435761u + 17u;
    float* d = t.data();
    for (std::size_t i = 0; i < t.size(); ++i) {
        s = s * 1664525u + 1013904223u;
        d[i] = (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f) * 2.0f;
    }
    return t;
}

// 按 op_key 构造并 setup 算子。detect_head 的参数照 office 配对配置给全
// （三尺度 64/128/256、80 类、reg_max 16、depth 3、分支通道逐尺度 80/80/80 与 64/64/64）。
// setup 不是 OperatorBase 的虚函数（各具体算子自声明），因此按具体类型在各分支内
// 直接调用，然后再上收到 OperatorBase 指针。结构口径与 office 生产一致。
std::shared_ptr<OperatorBase> make_op(const node_spec& ns, std::mt19937& rng,
                                      std::string& err) {
    OperatorConfig cfg;
    cfg.type = ns.op_key;
    const std::string k(ns.op_key);
    std::shared_ptr<OperatorBase> op;

    // 每个分支：构造具体算子 → setup → 上收。init_params 与 set_training(false)
    // 统一在下面用基类指针完成（两者都是 OperatorBase 的虚函数）。
    if (k == "conv2d") {
        if (ns.p.size() < 5) { err = "conv2d 参数不足"; return nullptr; }
        cfg.params["in_channels"] = ns.p[0];
        cfg.params["out_channels"] = ns.p[1];
        cfg.params["kernel_size"] = ns.p[2];
        cfg.params["stride"] = ns.p[3];
        cfg.params["padding"] = ns.p[4];
        auto c = std::make_shared<operators::Conv2dOperator>();
        auto st = c->setup(cfg);
        if (!st.ok()) { err = "setup 失败: " + st.message(); return nullptr; }
        op = c;
    } else if (k == "batch_norm") {
        if (ns.p.size() < 1) { err = "batch_norm 参数不足"; return nullptr; }
        cfg.params["num_features"] = ns.p[0];
        auto c = std::make_shared<operators::BatchNormOperator>();
        auto st = c->setup(cfg);
        if (!st.ok()) { err = "setup 失败: " + st.message(); return nullptr; }
        op = c;
    } else if (k == "silu") {
        op = std::make_shared<operators::SiluOperator>();   // 激活无结构参数
    } else if (k == "c2f") {
        if (ns.p.size() < 3) { err = "c2f 参数不足"; return nullptr; }
        cfg.params["in_channels"] = ns.p[0];
        cfg.params["out_channels"] = ns.p[1];
        cfg.params["n"] = ns.p[2];
        cfg.params["shortcut"] = ns.flag;
        auto c = std::make_shared<operators::C2fOperator>();
        auto st = c->setup(cfg);
        if (!st.ok()) { err = "setup 失败: " + st.message(); return nullptr; }
        op = c;
    } else if (k == "sppf") {
        if (ns.p.size() < 4) { err = "sppf 参数不足"; return nullptr; }
        cfg.params["in_channels"] = ns.p[0];
        cfg.params["out_channels"] = ns.p[1];
        cfg.params["kernel_size"] = ns.p[2];
        cfg.params["mid_channels"] = ns.p[3];
        auto c = std::make_shared<operators::SPPFOperator>();
        auto st = c->setup(cfg);
        if (!st.ok()) { err = "setup 失败: " + st.message(); return nullptr; }
        op = c;
    } else if (k == "upsample") {
        if (ns.p.size() < 1) { err = "upsample 参数不足"; return nullptr; }
        op = std::make_shared<operators::UpsampleOperator>(ns.p[0], "nearest");
    } else if (k == "concat") {
        if (ns.p.size() < 1) { err = "concat 参数不足"; return nullptr; }
        op = std::make_shared<operators::ConcatOperator>(ns.p[0]);
    } else if (k == "detect_head") {
        cfg.params["in_channels_list"] = std::vector<int>{64, 128, 256};
        cfg.params["num_classes"] = 80;
        cfg.params["reg_max"] = 16;
        cfg.params["branch_depth"] = 3;
        cfg.params["cls_branch_channels"] = std::vector<int>{80, 80, 80};
        cfg.params["reg_branch_channels"] = std::vector<int>{64, 64, 64};
        auto c = std::make_shared<operators::DetectHeadOperator>();
        auto st = c->setup(cfg);
        if (!st.ok()) { err = "setup 失败: " + st.message(); return nullptr; }
        op = c;
    } else {
        err = "未覆盖的 op_key: " + k;
        return nullptr;
    }

    auto ip = op->init_params(rng);
    if (!ip.ok()) { err = "init_params 失败: " + ip.message(); return nullptr; }
    // compile 在生产路径上对每个计划算子调 set_training(false)（compile.cpp:942），
    // 这里照做，否则 BN 会走训练态分支，读数与 office 无关。
    op->set_training(false);
    return op;
}

// 单节点计划：一个图输入或若干输入 → 一个输出。其余字段取执行器 init 要求的最小集合。
std::unique_ptr<v3ns::ExecPlan> make_single_node_plan(const node_spec& ns,
                                                      int blocks, int budget) {
    auto plan = std::make_unique<v3ns::ExecPlan>();
    plan->schema_version = 1;
    plan->ir_hash = std::string("mb-") + ns.name;
    plan->rule_set_version = "mb-rules";
    plan->variant = v3ns::PlanVariant::infer;

    for (std::size_t i = 0; i < ns.ins.size(); ++i) {
        v3ns::Value v;
        v.name = "in_" + std::to_string(i);
        v.kind = v3ns::ValueKind::input;
        v.shape.assign(ns.ins[i].begin(), ns.ins[i].end());
        plan->values.push_back(v);
        plan->input_values.push_back(v.name);

        v3ns::MemorySlot s;
        s.slot = static_cast<int>(i);
        s.value = v.name;
        s.size_bytes = 0;   // 图输入不核算
        s.first_step = -1;
        s.last_step = 0;
        plan->memory.slots.push_back(s);
    }

    v3ns::PlanNode n;
    n.name = ns.name;
    n.op_key = ns.op_key;
    for (std::size_t i = 0; i < ns.ins.size(); ++i) {
        char port[24];
        std::snprintf(port, sizeof(port), "input_%02zu", i);
        n.inputs[port] = "in_" + std::to_string(i);
    }
    n.outputs["output_00"] = "out";
    // 块内核声明照 office 计划：只有 conv2d 声明块内核（其余整节点前向）。
    if (std::string(ns.op_key) == "conv2d") n.block_kernel_kind = "conv2d";
    plan->nodes.push_back(n);

    v3ns::Value out;
    out.name = "out";
    out.kind = v3ns::ValueKind::activation;
    // 输出形状不参与执行器数值路径（只用于槽映射），先按第一路输入形状占位。
    out.shape.assign(ns.ins[0].begin(), ns.ins[0].end());
    out.producer = ns.name;
    plan->values.push_back(out);

    const int in_slots = static_cast<int>(ns.ins.size());
    v3ns::MemorySlot so;
    so.slot = in_slots;
    so.value = "out";
    so.size_bytes = 0;
    so.first_step = 0;
    so.last_step = 0;
    plan->memory.slots.push_back(so);

    v3ns::ScheduleEntry se;
    se.node = ns.name;
    se.blocks = blocks;
    se.width = blocks;
    se.cost = static_cast<std::int64_t>(blocks) * 4096;
    plan->schedule.push_back(se);
    plan->bitmap.entries.push_back(
        {ns.name, v3ns::BitmapSpace::none, blocks, blocks, se.cost});
    plan->bitmap.thread_budget = budget;

    plan->outputs = {"out"};
    // operators 由调用方塞入（算子实例必须比 Session 长寿）。
    return plan;
}

// 一个节点的全部状态（算子、输入、计划、会话）。
struct node_bench {
    const node_spec* spec = nullptr;
    std::shared_ptr<OperatorBase> op;
    std::vector<Tensor> inputs;
    std::unique_ptr<v3ns::ExecPlan> plan;
    std::unique_ptr<v3run::Session> session;
    std::vector<double> direct_ms;
    std::vector<double> session_ms;
    bool multi = false;
    std::string path;   // 预期执行路径（pool / inline），供读数对账
    int reps = 1;       // 每个样本内的前向次数（压住亚毫秒算子的计时分辨率）

    // 一次 direct 前向；失败返回 false。
    bool forward_once() {
        if (multi) {
            auto r = op->forward_multi(inputs);
            return r.ok();
        }
        auto r = op->forward(inputs[0]);
        return r.ok();
    }

    // 一次 session 前向；失败返回 false。
    bool session_once() {
        auto r = session->run_frame(inputs);
        return r.ok();
    }

    // 一个 direct 样本：reps 次前向的总耗时除以 reps（失败返回 -1）。
    double sample_direct() {
        const auto t0 = clock_type::now();
        for (int k = 0; k < reps; ++k) {
            if (!forward_once()) return -1.0;
        }
        return ms_since(t0) / static_cast<double>(reps);
    }

    // 一个 session 样本：同上，走执行器（office 生产路径）。
    double sample_session() {
        const auto t0 = clock_type::now();
        for (int k = 0; k < reps; ++k) {
            if (!session_once()) return -1.0;
        }
        return ms_since(t0) / static_cast<double>(reps);
    }

    // 标定 reps：让一个样本落在 kTargetSampleMs 量级。
    void calibrate_reps() {
        constexpr double kTargetSampleMs = 2.0;
        constexpr int kMaxReps = 4096;
        const auto t0 = clock_type::now();
        if (!forward_once()) { reps = 1; return; }
        const double one_ms = ms_since(t0);
        if (one_ms <= 0.0) { reps = 64; return; }
        int r = static_cast<int>(kTargetSampleMs / one_ms);
        if (r < 1) r = 1;
        if (r > kMaxReps) r = kMaxReps;
        reps = r;
    }
};

}  // namespace

int main(int argc, char** argv) {
    int rounds = 13;
    int warmup = 3;
    std::string only;

    for (int i = 1; i < argc; ++i) {
        const std::string a(argv[i]);
        auto next_int = [&](int def) {
            if (i + 1 < argc) return std::atoi(argv[++i]);
            return def;
        };
        if (a == "--rounds") rounds = std::max(1, next_int(13));
        else if (a == "--warmup") warmup = std::max(0, next_int(3));
        else if (a == "--only") { if (i + 1 < argc) only = argv[++i]; }
        else if (a == "--help" || a == "-h") {
            std::printf(
                "用法: bench_cpu_operator_microbench [--rounds N] [--warmup N] "
                "[--only op_key]\n"
                "  office@640 逐节点真实形状的单算子微基准；direct 臂 = 算子本体，\n"
                "  session 臂 = 经 v3 执行器（调试层只在此臂上有插桩点）。\n"
                "  缺省 rounds=13 warmup=3。两编译态各跑一次即为开态除以关态的比值来源。\n");
            return 0;
        }
    }

    // ── 环境 ──
    // 复合算子（c2f / sppf / detect_head）在 setup 内经 CompositeOperator::create_sub
    // 走算子注册表创建子算子，因此必须先登记内置算子表，否则 setup 报「类型未注册」。
    ensure_built_in_registered();
    auto& dispatch = core::CPUDispatch::instance();
    if (!dispatch.is_initialized()) dispatch.init();
    {
        auto& pool = runtime::get_pool();
        if (!pool.is_initialized()) {
            unsigned hw = std::thread::hardware_concurrency();
            if (hw == 0) hw = 4;
            pool.init(hw, /*allow_expand=*/true, static_cast<std::size_t>(hw) * 2);
        }
    }

    const std::vector<node_spec> specs = make_office_640_specs();
#if MYLIB_V3_PROFILE
    const int build_profile = 1;
#else
    const int build_profile = 0;
#endif
    // 预算 2 与 bench_inference_v1v2 的 office 缺省一致（conv2d 块数因此为 2 或 1）。
    const int budget = 2;

    std::printf(
        "[MB-RUN] graph=office input=640x640 nodes=%zu rounds=%d warmup=%d "
        "build_profile=%d debug_profile_macro=%d hw_threads=%u gemm=%s\n",
        specs.size(), rounds, warmup, build_profile,
        static_cast<int>(MYLIB_V3_PROFILE),
        static_cast<unsigned>(std::thread::hardware_concurrency()),
        dispatch.is_initialized() ? core::gemm_impl_to_string(dispatch.best_gemm_impl())
                                  : "cpudispatch-uninit");

    // ── 装配全部节点 ──
    std::vector<std::unique_ptr<node_bench>> nodes;
    nodes.reserve(specs.size());
    for (std::size_t i = 0; i < specs.size(); ++i) {
        const node_spec& ns = specs[i];
        if (!only.empty() && only != ns.op_key) continue;

        auto nb = std::make_unique<node_bench>();
        nb->spec = &ns;
        std::mt19937 rng(static_cast<std::uint32_t>(1000u + i));
        std::string err;
        nb->op = make_op(ns, rng, err);
        if (!nb->op) {
            std::printf("[MB-FAIL] node=%s op=%s reason=%s\n", ns.name, ns.op_key,
                        err.c_str());
            return 1;
        }
        nb->multi = ns.ins.size() > 1;
        for (std::size_t k = 0; k < ns.ins.size(); ++k) {
            nb->inputs.push_back(
                make_input(ns.ins[k], static_cast<std::uint32_t>(7u + i * 13u + k)));
        }

        // 块数照 office 计划的形态：conv2d 有块内核，块数 = 成本除以粒度再按预算截断；
        // 其余节点 1 块（整节点前向 + 完成令牌不改变实际计算）。
        int blocks = 1;
        if (std::string(ns.op_key) == "conv2d") {
            const std::int64_t cost = static_cast<std::int64_t>(ns.p[0]) * ns.p[1] *
                                      ns.p[2] * ns.p[2];
            std::int64_t b = (cost + 4096 - 1) / 4096;
            if (b < 1) b = 1;
            if (b > budget) b = budget;
            blocks = static_cast<int>(b);
        }
        nb->plan = make_single_node_plan(ns, blocks, budget);
        nb->plan->operators.push_back(nb->op);

        v3run::SessionOptions so;
        so.max_inflight = 1;                                  // 单帧延迟模式
        so.policy = v3run::DeliveryPolicy::ordered;
        so.use_block_kernels = true;
        so.inline_policy = v3run::InlinePolicy::auto_single_frame;
        so.inline_intraop = false;                            // office 生产缺省
        nb->session = std::make_unique<v3run::Session>(*nb->plan, so);
        if (!nb->session->valid()) {
            std::printf("[MB-FAIL] node=%s op=%s session=%s\n", ns.name, ns.op_key,
                        nb->session->error().c_str());
            return 1;
        }
        const v3run::SessionStats st = nb->session->stats();
        nb->path = (st.block_kernel_nodes > 0) ? "pool" : "inline";

        // 标定 reps（在预热之前做：标定本身也是热机的一部分）。
        nb->calibrate_reps();

        // 预热：两臂各跑 warmup 次丢弃（消除首次分配的冷启动趋势）。
        for (int w = 0; w < warmup; ++w) {
            if (nb->sample_direct() < 0.0) {
                std::printf("[MB-FAIL] node=%s op=%s direct warmup 失败\n", ns.name,
                            ns.op_key);
                return 1;
            }
            if (nb->sample_session() < 0.0) {
                std::printf("[MB-FAIL] node=%s op=%s session warmup 失败\n", ns.name,
                            ns.op_key);
                return 1;
            }
        }
        nb->direct_ms.reserve(static_cast<std::size_t>(rounds));
        nb->session_ms.reserve(static_cast<std::size_t>(rounds));
        nodes.push_back(std::move(nb));
    }

    if (nodes.empty()) {
        std::printf("[MB-FAIL] --only %s 未匹配任何 office 节点\n", only.c_str());
        return 1;
    }

    // ── 取样：外层轮次、内层节点（交错执行以抵消窗口漂移）──
    for (int r = 0; r < rounds; ++r) {
        for (auto& nb : nodes) {
            const double d = nb->sample_direct();
            if (d < 0.0) {
                std::printf("[MB-FAIL] node=%s direct 第 %d 轮失败\n",
                            nb->spec->name, r + 1);
                return 1;
            }
            nb->direct_ms.push_back(d);
            const double s = nb->sample_session();
            if (s < 0.0) {
                std::printf("[MB-FAIL] node=%s session 第 %d 轮失败\n",
                            nb->spec->name, r + 1);
                return 1;
            }
            nb->session_ms.push_back(s);
        }
    }

    // ── 逐节点读数 ──
    // 每节点同时报自身散度（本轮 R 个样本的 (max-min)/p50），以及进程级噪声哨兵。
    // 散度门槛 5% 是方案 T11 质量门的口径；超过它的节点按「不可用」打印，读数保留
    // 但不得作为结论（避免把宿主抖动当成算子差异）。
    constexpr double kSpreadGatePct = 5.0;
    double direct_sum = 0.0;
    double session_sum = 0.0;
    int low_confidence_nodes = 0;
    std::map<std::string, double> op_direct;
    std::map<std::string, double> op_session;
    std::map<std::string, int> op_count;
    for (const auto& nb : nodes) {
        const double dp = p50_of(nb->direct_ms);
        const double sp = p50_of(nb->session_ms);
        const double dsp = spread_pct(nb->direct_ms, dp);
        const double ssp = spread_pct(nb->session_ms, sp);
        direct_sum += dp;
        session_sum += sp;
        const std::string op(nb->spec->op_key);
        op_direct[op] += dp;
        op_session[op] += sp;
        op_count[op] += 1;
        const double worst = std::max(dsp, ssp);
        const bool ok = worst <= kSpreadGatePct;
        if (!ok) ++low_confidence_nodes;
        std::printf(
            "[MB-ROW] node=%-9s op=%-12s path=%-6s reps=%-5d direct_p50_ms=%9.4f "
            "session_p50_ms=%9.4f spread_pct=%6.2f confidence=%s\n",
            nb->spec->name, nb->spec->op_key, nb->path.c_str(), nb->reps, dp, sp, worst,
            ok ? "ok" : "low");
    }

    // ── 逐算子聚合与占比 ──
    // 占比分母 = 本基准自身 37 节点 session 臂 p50 之和，口径与 v3_profile.csv 的
    // 逐算子 wall_ms 归一一致（executor.md 第 10.1 节；那里是逐帧逐节点一行，
    // 这里是同形状单节点反复取样的 p50 再求和，两者都不含驱动/提交/排队开销）。
    // 注意：百分比之和恒为 100%，它是本基准的口径，不是整网帧时的分解。
    std::printf(
        "[MB-AGG] op=%-12s nodes=%d direct_sum_p50_ms=%9.4f "
        "session_sum_p50_ms=%9.4f share_pct=%6.2f\n",
        "ALL", static_cast<int>(nodes.size()), direct_sum, session_sum, 100.0);
    for (const auto& kv : op_session) {
        const std::string& op = kv.first;
        const double ss = kv.second;
        const double ds = op_direct[op];
        const double share = (session_sum > 0.0) ? (ss * 100.0 / session_sum) : 0.0;
        std::printf(
            "[MB-AGG] op=%-12s nodes=%d direct_sum_p50_ms=%9.4f "
            "session_sum_p50_ms=%9.4f share_pct=%6.2f\n",
            op.c_str(), op_count[op], ds, ss, share);
    }
    // 噪声哨兵：本次跑有多少节点的散度越过 5% 门。跨 exe 比较前先看这一行：
    // 同一 exe 连跑 3 次同臂的 p50 散度才是复现性口径（见手册第 10.4 节），
    // 本行只说明「本次 13 轮内部是否稳定」。low_confidence_nodes 越小越好。
    std::printf(
        "[MB-TOTAL] nodes=%d direct_sum_p50_ms=%.4f session_sum_p50_ms=%.4f "
        "low_confidence_nodes=%d spread_gate_pct=%.1f\n",
        static_cast<int>(nodes.size()), direct_sum, session_sum, low_confidence_nodes,
        kSpreadGatePct);
    return 0;
}
