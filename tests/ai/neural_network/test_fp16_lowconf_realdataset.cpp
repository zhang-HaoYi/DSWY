// test_fp16_lowconf_realdataset.cpp - P2-前置闸门 G-2：真实数据集终端 logits OFF vs ON 分桶对拍
//
// ── 背景与定位 ──
//   方案 §10「P2-前置」+ P4 拆解计划 `2026-10-14-p4-breakdown-fp16.md` §4
//   （数据集 / 入口 / 对拍协议 / 分桶模板 / 分支流程）+ §3.4（G-1/G-2/G-3 门定义）。
//   合成链 preflight（`test_fp16_ops::terminal_logits_lowconf_preflight`）= G-1 已过
//   （envelope_ok=yes）；本文件 = G-2 真实 YOLOv8 全链版：
//   同 seed 同初始权重、同固定样本集，OFF（精度 scope 关）与 ON（`precision_scope(true)`）
//   双臂**纯前向**（不做训练），收集终端 logits 后按「幅值轴 + conf 轴」分桶对拍。
//
//   断言分两层，绝不混读：
//     · 硬断言只覆盖**数学包络**（分桶行 `k_dot_eps` 口径同 preflight；包络裁决
//       envelope_ok 自 2026-10-14 起为绝对口径 ≤1.85 校准，见 §硬断言）与**协议自证**
//       （位级同权重 / 尺寸自洽 / 全有限 / ON 臂确实 ON）；
//     · **业务级「有无显著偏移」的判读归用户** —— 分桶表即交付物。
//   分支（本轮只到「表交用户」为止）：判无显著偏移 → 才放开 P4 三闸/探针真机 ON 臂；
//   判偏移 → 先上「终端 logits 强制 fp32」开关再重过闸（该条件改动本轮绝对不做）。
//
// ── 对拍协议（计划 §4.1 逐条）──
//   ① 同初始权重：两臂各自 `DAGBuilder::build` 后用**同 seed** 的 `std::mt19937`
//      依次 `op->init_params(rng)`（口径同 `dag_trainer.cpp:314-323`），随后
//      **逐参数位级相同断言**（`memcmp` 全量 float 位型）—— 不同即打印归因并停，
//      不进分桶表。
//   ② 同数据：固定索引**不 shuffle** —— train split 原序前 N + val split 全部；
//      以 `DataLoader(batch, shuffle=false)` 逐窗取批（内存只驻一批，避免 139×4.9MB
//      整集驻留），批内样本序即索引序，两臂逐批共用同一份输入张量。
//   ③ 前向：复刻 `DAGTrainer::forward_impl_`（`dag_trainer.cpp:2070-2204`）的
//      device-aware 路由（device=RHI、`begin_batch`/`end_batch_submit`、多输入
//      `forward_multi_device`、单输入 `forward_device`、GPU 失败回退 CPU、
//      router 逐算子 store）；终端读口径同 `dag_trainer.cpp:1541` ——
//      `end_batch_submit()` 之后 `diagnostics::note_terminal_prediction_read(mid_batch)`
//      + `download_site_scope("terminal_pred")` + `router.get_as_cpu(last_name)`。
//      OFF 臂 scope 关、ON 臂 `precision_scope(true)`，两臂**各自 DAG**
//      （权重/缓冲不共享，避免 fp16 参数缓存串臂）。
//   ④ 分桶对照输出：两个轴 × 两个人群（全样本 / 含小目标 GT 样本）。
//   **不做训练**（预检只需前向分布，免训练非确定性混杂）；训练全程版由三闸承担。
//
// ── 分桶口径（计划 §4.1 分桶表模板）──
//   幅值轴（**全体**终端元素，按 |OFF logit|）：5 桶同 preflight ——
//     <0.1 / 0.1-0.5 / 0.5-1.0 / 1.0-4.0 / ≥4.0。
//   conf 轴（**仅 cls 通道**逐元素，按 conf = sigmoid(OFF logit)）：4 桶 ——
//     <0.01 / 0.01-0.05 / 0.05-0.25 / ≥0.25。
//     cls 通道范围按 detect_head 输出布局复刻 loss 端解析口径（`yolov8_loss.cpp:726-750`：
//     每尺度 [cls 块 nc·H·W][reg 块 64·H·W] 顺序拼接、块内 CHW，block_order 缺省
//     `cls_first`）；尺度尺寸 = img_size / strides（strides 缺省 {8,16,32}，单一事实源
//     `detect_head_operator.cpp:202`），并以「预测总长 == 实测 pred.size()/B」硬断言
//     自校验 —— 布局假设不符即红，不猜。
//   每桶输出：`n / mean|diff| / max|diff| / max_ratio(=max|diff|/tol) / max_rel /
//     OFF 分位数 vs ON 分位数（p50/p90）`。
//     分位数取**确定性子采样**（幅值轴每 16 个元素取 1、conf 轴每 4 个 cls 元素取 1，
//     计数器全局推进 ⇒ 子样本在桶内均匀）；n / mean / max / ratio 为**全量精确值**。
//   小目标人群：样本内任一 GT 框在 letterbox 画布上面积 < 32² px（COCO small 口径，
//     面积 = (l+r)·(t+b)·img_size²，`DetectDataset::Box` 为画布系归一化 ltrb）即打标
//     small。该人群每桶元素是全量人群同桶的**子集** ⇒ 包络断言只对全量人群做即可覆盖。
//
// ── 硬断言（= 数学包络 + 协议自证；业务判读不在此层）──
//   · `tol = k_dot_eps × (1 + min(hi_logit, 4.0))`，`k_dot_eps = 5e-3`
//     （内积类包络推导见 `test_fp16_ops.cpp:88-94`；幅值轴 hi 取桶上界，与
//      preflight `:1125` 逐式相同；conf 轴 hi 取该 conf 区间经 sigmoid 逆推的
//     |logit| 上界并同样封顶 4）。
//   · 超限即红、逐超限归因（打印 max_abs_off / max_rel，供按
//     「fp16 存储随机游走 ≈ √N × 2⁻¹¹」模型反推隐含轮数），**禁静默放宽**。
//   · 位级同权重 / pred 尺寸自洽 / 全有限 / ON 臂终端 dtype==fp16 且 OFF 臂==fp32。
//   · 分桶行 max_ratio 仍按 k_dot_eps 计算（不动）；**全链包络裁决 envelope_ok
//     自 2026-10-14 起改绝对口径 |ON−OFF| ≤ 1.85**（换算见 run_p2_gate 断言处）。
//
// ── G-2.5 归因记录（2026-10-14 落档，逐字照抄，一字不改）──
//   G-2.5 离群归因（2026-10-14，test_fp16_lowconf_realdataset outlier_attrib 用例）：diff≥0.5 元素 GL 37/DX12 134，全 37 层三分量恒等分解 0 个 SELF-DOMINANT，终端差 99%+ = 上游输入差×fp32 增益；ON 终端 100% 半格点、串道/双写签名全 0；结论 A=链放大可解释；全链包络建议 1.85（worst 0.9245×2）。
//   ① 这是用户裁决的唯一一次 ×2 校准（2026-10-14），后续禁止再放宽（任何其它断言/容差一律不动）。
//   ② 原 k_dot_eps=5e-3 是单内积 K≤1024 推导域、对 37 算子端到端链超域（低估~74×）。
//   ③ 引用口径=diff≥0.5 实测 GL 37/DX12 134 个（4.8e-7/1.7e-6），worst 0.9245。
//
// ── 输出交付物 ──
//   (a) 分桶表打到测试运行日志（stdout），并落 md 到
//        `<SOURCE_DIR>/build/tests/Release/neural_network/p2_gate_buckets_<数据集>_<后端>.md`；
//   (b) 控制台 `[P2-GATE]` 摘要行（数据集/样本数/后端/位级金标/包络裁决/低 conf 关键数字）。
//
// ── 后端与显示环境 ──
//   GL 与 DX12 各一个用例（同文件同协议）。任一后端不可用 = 显示/驱动环境阻塞口径：
//   打印 `[P2-GATE] 后端不可用（显示环境阻塞，不判代码失败）` 并保持绿，另一臂照常出表。
//
// ── 生产代码零改动 ──
//   本文件只 include 既有头；`src/`、`include/` 一行未动。

#include "debug/test.hpp"
#include "rhi/force_register_all.h"

#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/dataset_registry.h"
#include "AI/neural_network/registry/assigner_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
// 顺序坑：registry 头必须在 dag_builder.h 之前 include（同 attrib / gen-gap 探针）
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/data/detect_dataset.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/core/fp16.h"   // G-2.5 归因探针：半格点往返（RNE 单源）

#include "message/print.hpp"
#include "thread/pool.hpp"

#include <algorithm>
#include <any>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using namespace AI::neural_network;
// 全局另有同名 runtime 命名空间（include/runtime/*.hpp）⇒ 裸写 runtime:: 会二义；本文件统一用别名 nnrt 指向 AI::neural_network::runtime。
namespace nnrt = AI::neural_network::runtime;

namespace {

// ═══════════════════════════════════════════════════════════════════════════
// 常量（全部可复现：种子/批/桶边界固定）
// ═══════════════════════════════════════════════════════════════════════════
constexpr unsigned kSeed = 42;              // 同 demo TrainConfig 默认 seed
constexpr size_t kImgSize = 640;            // letterbox 目标边长（同 demo）
constexpr size_t kCacheSize = 32;           // DetectDataset LRU 容量（同先例）
constexpr size_t kBatch = 4;                // 前向批大小（实测 batch16 单臂前向即把显存打到 97-98% 触发缓冲池溢出模式；双臂同批即公平，改小不影响对拍协议）
constexpr size_t kTrainPrefix = 64;         // train split 取原序前 N（apple ≥64 图要求）
constexpr size_t kSmallAreaPx2 = 1024;      // COCO small：面积 < 32² px
constexpr size_t kMagStride = 16;           // 幅值轴分位数子采样步长
constexpr size_t kConfStride = 4;           // conf 轴分位数子采样步长

// 内积类包络（与 test_fp16_ops.cpp:94 同源同值；推导见该文件 :88-94）
constexpr float k_dot_eps = 5.0e-3f;

// 数据集选择（argv[1]，在 debug::test::init 之前读；init 会整理参数表）
enum class DsKind { apple, zhizhi };
DsKind g_ds_kind = DsKind::apple;
const char* ds_name() { return g_ds_kind == DsKind::zhizhi ? "zhizhi" : "apple"; }

// 数据集根：首选计划 §4.1 指定的 examples 路径；缺失时回退 build 产物内同源目录
// （attrib probe `dataset_root()` 先例），两者 annotations/images 同为 741 图 COCO。
std::string ds_root() {
    const std::string ex = std::string(SOURCE_DIR) +
        "/examples/yolov8_demo/res/datasets/apple-forked-on-8-25-2026coco";
    if (g_ds_kind == DsKind::apple &&
        std::filesystem::exists(ex + "/annotations/instances.json")) {
        return ex;
    }
    if (g_ds_kind == DsKind::zhizhi) {
        return std::string(SOURCE_DIR) +
               "/examples/yolov8_demo/res/datasets/zhizhiworkroom";
    }
    return std::string(SOURCE_DIR) +
           "/build/bin/Release/yolov8_demo/res/datasets/apple-forked-on-8-25-2026coco";
}

// ═══════════════════════════════════════════════════════════════════════════
// 分桶定义与累计器
// ═══════════════════════════════════════════════════════════════════════════
constexpr size_t kMagBuckets = 5;
constexpr size_t kConfBuckets = 4;

const char* const kMagNames[kMagBuckets] = {
    "|l|<0.1 ", "0.1-0.5 ", "0.5-1.0 ", "1.0-4.0 ", ">=4.0   "};
// 幅值轴包络用 |logit| 上界：末桶按 preflight `min(b.hi,4)` 同款封顶 4
const float kMagHi[kMagBuckets] = {0.1f, 0.5f, 1.0f, 4.0f, 4.0f};

const char* const kConfNames[kConfBuckets] = {
    "conf<0.01   ", "0.01-0.05   ", "0.05-0.25   ", ">=0.25      "};
// conf 轴包络用 |logit| 上界：经 sigmoid 逆推 ——
//   conf<0.01 ⇒ |l|≥4.595 → 封顶 4；0.01-0.05 ⇒ |l|≤4.595 → 封顶 4；
//   0.05-0.25 ⇒ |l|≤2.944；≥0.25 ⇒ |l| 无上界 → 封顶 4（与 preflight 封顶口径一致）
const float kConfHiLogit[kConfBuckets] = {4.0f, 4.0f, 2.944f, 4.0f};

struct Bucket {
    const char* name = "";
    float hi = 4.0f;              // 包络用 |logit| 上界
    size_t n = 0;
    double sum_abs = 0.0;
    float max_abs = 0.0f;
    float max_ratio = 0.0f;       // max|diff| / tol（≤1 = 在包络内）
    float max_rel = 0.0f;         // max|diff| / max(|OFF|,1e-6)（归因用，不参与断言）
    float max_abs_off = 0.0f;     // 桶内最大 |OFF|（归因用）
    std::vector<float> s_off;     // 分位数子样本（OFF）
    std::vector<float> s_on;      // 分位数子样本（ON）
};

struct Pop {
    std::vector<Bucket> mag;
    std::vector<Bucket> conf;
    Pop() {
        mag.reserve(kMagBuckets);
        for (size_t i = 0; i < kMagBuckets; ++i) mag.push_back({kMagNames[i], kMagHi[i]});
        conf.reserve(kConfBuckets);
        for (size_t i = 0; i < kConfBuckets; ++i) conf.push_back({kConfNames[i], kConfHiLogit[i]});
    }
};

inline size_t mag_bucket_of(float a) {
    if (a < 0.1f) return 0;
    if (a < 0.5f) return 1;
    if (a < 1.0f) return 2;
    if (a < 4.0f) return 3;
    return 4;
}
inline size_t conf_bucket_of(float c) {
    if (c < 0.01f) return 0;
    if (c < 0.05f) return 1;
    if (c < 0.25f) return 2;
    return 3;
}

// 一次元素入桶（metric = 本轴用于分位数的量：幅值轴 |l|、conf 轴 conf）
void add_to(Bucket& b, float off_metric, float on_metric, float off_val, float on_val,
            bool keep_sample) {
    const float d = std::fabs(on_val - off_val);
    const float a = std::fabs(off_val);
    ++b.n;
    b.sum_abs += static_cast<double>(d);
    if (d > b.max_abs) b.max_abs = d;
    const float tol = k_dot_eps * (1.0f + std::min(b.hi, 4.0f));
    if (tol > 0.0f && d / tol > b.max_ratio) b.max_ratio = d / tol;
    const float rel = d / std::max(a, 1.0e-6f);   // P2-c 适用域（2026-10-14）：比值模型 |diff|/|OFF| 仅在 |OFF|~O(1) 时有意义；近零元素（|OFF|≈1e-6 桶底）比值失效只作参考，判读只看 |diff| 绝对量级（r2 实测 GL |l|<0.1 桶 max_rel=137573 源于 |OFF|≈3.5e-6 近零相消，非真实相对偏差）
    if (rel > b.max_rel) b.max_rel = rel;
    if (a > b.max_abs_off) b.max_abs_off = a;
    if (keep_sample) {
        b.s_off.push_back(off_metric);
        b.s_on.push_back(on_metric);
    }
}

// 子采样分位数（复制后排序，不改动累计器；空桶返回 0；p50/p90 一次排序取两个点，
// 避免对大桶重复拷贝排序）
std::pair<float, float> p50_p90(const std::vector<float>& v) {
    if (v.empty()) return {0.0f, 0.0f};
    std::vector<float> c = v;
    std::sort(c.begin(), c.end());
    const auto at = [&](double p) {
        const double idx = p * static_cast<double>(c.size() - 1);
        return c[static_cast<size_t>(idx)];
    };
    return {at(0.50), at(0.90)};
}

// ═══════════════════════════════════════════════════════════════════════════
// 配置解析与 detect 输出布局
// ═══════════════════════════════════════════════════════════════════════════
// 复刻 DAGTrainer::build:128-148 的 num_classes auto 替换（同判据）
NetworkConfig resolve_config(const NetworkConfig& in, int actual_nc) {
    NetworkConfig cfg = in;
    for (auto& op : cfg.operators) {
        if (op.type != "detect_head") continue;
        auto it = op.params.find("num_classes");
        if (it == op.params.end()) continue;
        bool is_auto = false;
        if (auto* i = std::any_cast<int>(&it->second))        is_auto = (*i == -1);
        else if (auto* s = std::any_cast<std::string>(&it->second)) is_auto = (*s == "auto");
        else if (auto* d = std::any_cast<double>(&it->second)) is_auto = (*d < 0);
        if (is_auto) it->second = actual_nc;
    }
    return cfg;
}

struct DetectMeta {
    bool found = false;
    int num_classes = 0;
    int reg_max = 16;
    std::string block_order = "cls_first";
    std::string op_name;
};
DetectMeta detect_meta_of(const NetworkConfig& cfg) {
    DetectMeta m;
    for (const auto& op : cfg.operators) {
        if (op.type != "detect_head") continue;
        m.found = true;
        m.op_name = op.name;
        if (auto it = op.params.find("num_classes"); it != op.params.end()) {
            try { m.num_classes = std::any_cast<int>(it->second); } catch (...) {}
        }
        if (auto it = op.params.find("reg_max"); it != op.params.end()) {
            try { m.reg_max = std::any_cast<int>(it->second); } catch (...) {}
        }
        if (auto it = op.params.find("block_order"); it != op.params.end()) {
            try { if (auto* s = std::any_cast<std::string>(&it->second)) m.block_order = *s; }
            catch (...) {}
        }
        break;
    }
    return m;
}

// detect 输出每样本分段（复刻 yolov8_loss.cpp:726-750 的解析口径）：
//   每尺度一段 = (nc + reg_max*4) * H * W，段内 cls 块与 reg 块按 block_order 前后；
//   块内 CHW（c*H*W + h*W + w）。cls 块的**连续下标区间**足够做 conf 轴分桶
//   （桶只看值，不看通道/空间排布）。
struct DetectLayout {
    size_t total_per = 0;                       // 每样本终端元素数
    std::vector<std::pair<size_t, size_t>> cls_ranges;  // 样本局部 [begin,end)
    std::vector<size_t> spatial;                // 每尺度 H*W
};

DetectLayout make_layout(const DetectMeta& m, size_t img_size) {
    DetectLayout L;
    // strides 缺省 {8,16,32}（单一事实源 detect_head_operator.cpp:202；YOLOV8N_JSON 未配置）
    const std::vector<int> strides = {8, 16, 32};
    const size_t nc = static_cast<size_t>(m.num_classes);
    const size_t reg = static_cast<size_t>(m.reg_max) * 4;
    const bool reg_first = (m.block_order == "reg_first");
    size_t off = 0;
    for (int st : strides) {
        if (st <= 0 || img_size % static_cast<size_t>(st) != 0) break;
        const size_t H = img_size / static_cast<size_t>(st);
        const size_t sp = H * H;               // 正方形输入 ⇒ H == W
        L.spatial.push_back(sp);
        const size_t cls_size = nc * sp;
        const size_t reg_size = reg * sp;
        const size_t cls_beg = off + (reg_first ? reg_size : 0);
        L.cls_ranges.emplace_back(cls_beg, cls_beg + cls_size);
        off += cls_size + reg_size;
    }
    L.total_per = off;
    return L;
}

// ═══════════════════════════════════════════════════════════════════════════
// 前向：复刻 DAGTrainer::forward_impl_（dag_trainer.cpp:2070-2204）GPU 路由
// ═══════════════════════════════════════════════════════════════════════════
struct FwdStats {
    size_t gpu_ops = 0;
    size_t cpu_ops = 0;
};

bool forward_rhi(nnrt::DAGBuildResult& dag, const Tensor& input_4d, bool on,
                 std::string& out_last, FwdStats& st) {
    auto& ctx = compute::compute_context::instance();
    // 精度 scope：ON 臂置位 fp16 存储；OFF 臂 activate=false 不置位（C1 铁律同款语义）
    compute::precision_scope scope(on);
    if (ctx.available() && ctx.dispatcher()) ctx.dispatcher()->begin_batch();

    dag.router.clear();
    st = FwdStats{};
    const bool use_gpu = true;   // device=RHI（复现关键，不回退 CPU 设备）

    for (size_t oi = 0; oi < dag.operators.size(); ++oi) {
        const std::string& op_name = dag.operator_names[oi];
        auto& op = dag.operators[oi];
        auto deps = nnrt::DAGBuilder::get_dependencies(op_name, dag.connections);

        // 多输入：GPU 走 forward_multi_device，失败回退 CPU forward_multi
        if (deps.size() > 1) {
            bool stored_gpu = false;
            if (use_gpu && op->supports_gpu()) {
                std::vector<gpu::ComputeInput> multi_ci;
                for (auto& d : deps) {
                    if (!dag.router.has(d)) return false;
                    gpu::ComputeInput ci;
                    if (dag.router.has_compute(d)) {
                        const auto& prev = dag.router.get_compute(d);
                        ci = prev.has_gpu()
                            ? gpu::ComputeInput::from_gpu(prev.gpu, prev.layout)
                            : gpu::ComputeInput::from_cpu(prev.cpu, prev.layout);
                    } else {
                        ci = gpu::ComputeInput::from_cpu(dag.router.get(d), LayoutKind::image);
                    }
                    multi_ci.push_back(std::move(ci));
                }
                auto fwd_r = op->forward_multi_device(multi_ci);
                if (fwd_r.ok()) {
                    dag.router.store_compute(op_name, fwd_r.value());
                    ++st.gpu_ops;
                    stored_gpu = true;
                }
            }
            if (stored_gpu) continue;
            std::vector<Tensor> multi_inputs;
            for (auto& d : deps) {
                if (!dag.router.has(d)) return false;
                multi_inputs.push_back(dag.router.get_as_cpu(d));
            }
            auto r = op->forward_multi(multi_inputs);
            if (!r.ok()) return false;
            dag.router.store(op_name, r.value());
            ++st.cpu_ops;
            continue;
        }

        // 单输入
        if (deps.empty()) {
            bool stored_gpu = false;
            if (use_gpu && op->supports_gpu()) {
                auto ci = gpu::ComputeInput::from_cpu(input_4d, LayoutKind::image);
                auto fwd_r = op->forward_device(ci);
                if (fwd_r.ok()) {
                    dag.router.store_compute(op_name, fwd_r.value());
                    ++st.gpu_ops;
                    stored_gpu = true;
                }
            }
            if (stored_gpu) continue;
            auto fwd = op->forward(input_4d);
            if (!fwd.ok()) return false;
            dag.router.store(op_name, fwd.value());
            ++st.cpu_ops;
        } else {
            const std::string& dep_name = deps[0];
            if (!dag.router.has(dep_name)) return false;
            bool stored_gpu = false;
            if (use_gpu && op->supports_gpu()) {
                gpu::ComputeInput ci;
                if (dag.router.has_compute(dep_name)) {
                    const auto& prev = dag.router.get_compute(dep_name);
                    ci = prev.has_gpu()
                        ? gpu::ComputeInput::from_gpu(prev.gpu, prev.layout)
                        : gpu::ComputeInput::from_cpu(prev.cpu, prev.layout);
                } else {
                    ci = gpu::ComputeInput::from_cpu(dag.router.get(dep_name), LayoutKind::image);
                }
                auto fwd_r = op->forward_device(ci);
                if (fwd_r.ok()) {
                    dag.router.store_compute(op_name, fwd_r.value());
                    ++st.gpu_ops;
                    stored_gpu = true;
                }
            }
            if (stored_gpu) continue;
            Tensor fwd_input = dag.router.get_as_cpu(dep_name);
            auto fwd = op->forward(fwd_input);
            if (!fwd.ok()) return false;
            dag.router.store(op_name, fwd.value());
            ++st.cpu_ops;
        }
    }

    if (ctx.available() && ctx.dispatcher()) ctx.dispatcher()->end_batch_submit();

    out_last = dag.operator_names.back();
    return dag.router.has(out_last);
}

// CPU 参考前向（口径同 forward_impl_ 的 CPU 分支 / eval 探针 forward_cpu）：
// 仅用于第 0 批的取证诊断（哪一臂偏离 CPU 真值），不参与分桶与断言。
bool forward_cpu(nnrt::DAGBuildResult& dag, const Tensor& input_4d, std::string& out_last) {
    dag.router.clear();
    for (size_t oi = 0; oi < dag.operators.size(); ++oi) {
        const std::string& op_name = dag.operator_names[oi];
        auto& op = dag.operators[oi];
        auto deps = nnrt::DAGBuilder::get_dependencies(op_name, dag.connections);
        if (deps.size() > 1) {
            std::vector<Tensor> inputs;
            inputs.reserve(deps.size());
            for (const auto& d : deps) {
                if (!dag.router.has(d)) return false;
                inputs.push_back(dag.router.get(d));
            }
            auto r = op->forward_multi(inputs);
            if (!r.ok()) return false;
            dag.router.store(op_name, r.value());
        } else if (deps.empty()) {
            auto r = op->forward(input_4d);
            if (!r.ok()) return false;
            dag.router.store(op_name, r.value());
        } else {
            if (!dag.router.has(deps[0])) return false;
            auto r = op->forward(dag.router.get(deps[0]));
            if (!r.ok()) return false;
            dag.router.store(op_name, r.value());
        }
    }
    out_last = dag.operator_names.back();
    return dag.router.has(out_last);
}

// 终端读：口径同 dag_trainer.cpp:1531-1544（批关之后 + 站点标注 + 合法性记账）
Tensor read_terminal(nnrt::DAGBuildResult& dag, const std::string& last) {
    auto& gctx = compute::compute_context::instance();
    const bool mid_batch = gctx.available() && gctx.dispatcher() &&
                           gctx.dispatcher()->is_batching();
    diagnostics::note_terminal_prediction_read(mid_batch);
    diagnostics::download_site_scope site("terminal_pred");
    return dag.router.get_as_cpu(last);
}

// ═══════════════════════════════════════════════════════════════════════════
// 位级同权重断言（协议 ①；不同即停）
// ═══════════════════════════════════════════════════════════════════════════
struct GoldStat {
    size_t params = 0;
    size_t floats_total = 0;
    size_t mismatch = 0;
    size_t shape_mismatch = 0;
    size_t nonzero = 0;
    std::string first_diff;
};

GoldStat compare_weights(const std::unique_ptr<nnrt::DAGBuildResult>& a,
                         const std::unique_ptr<nnrt::DAGBuildResult>& b) {
    GoldStat g;
    if (a->operators.size() != b->operators.size()) {
        g.mismatch = 1;
        g.first_diff = "算子数不同";
        return g;
    }
    for (size_t i = 0; i < a->operators.size(); ++i) {
        const auto& pa = a->operators[i]->parameters();
        const auto& pb = b->operators[i]->parameters();
        if (pa.size() != pb.size()) {
            ++g.shape_mismatch;
            g.first_diff += a->operator_names[i] + ":param_count ";
            continue;
        }
        for (size_t k = 0; k < pa.size(); ++k) {
            const Tensor& ta = pa[k]->value();
            const Tensor& tb = pb[k]->value();
            ++g.params;
            if (ta.shape() != tb.shape() || ta.size() != tb.size()) {
                ++g.shape_mismatch;
                g.first_diff += a->operator_names[i] + ":shape ";
                continue;
            }
            g.floats_total += ta.size();
            for (size_t e = 0; e < ta.size(); ++e) {
                if (ta.data()[e] != 0.0f) ++g.nonzero;
            }
            if (ta.size() > 0 &&
                std::memcmp(ta.data(), tb.data(), ta.size() * sizeof(float)) != 0) {
                ++g.mismatch;
                if (g.first_diff.empty()) {
                    g.first_diff = a->operator_names[i] + " param#" + std::to_string(k);
                }
            }
        }
    }
    return g;
}

// ═══════════════════════════════════════════════════════════════════════════
// 分桶表渲染
// ═══════════════════════════════════════════════════════════════════════════
std::string fmt_f(double v) {
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%.6g", v);
    return buf;
}

void render_axis(std::vector<std::string>& out, const char* pop_tag, const char* axis,
                 const std::vector<Bucket>& buckets) {
    for (const auto& b : buckets) {
        const double mean = b.n ? b.sum_abs / static_cast<double>(b.n) : 0.0;
        const float tol = k_dot_eps * (1.0f + std::min(b.hi, 4.0f));
        const auto po = p50_p90(b.s_off);
        const auto pn = p50_p90(b.s_on);
        std::string line = "[P2-BUCKET] pop=" + std::string(pop_tag) +
            " axis=" + axis + " bucket=" + b.name +
            " n=" + std::to_string(b.n) +
            " mean|diff|=" + fmt_f(mean) +
            " max|diff|=" + fmt_f(b.max_abs) +
            " tol=" + fmt_f(tol) +
            " max_ratio=" + fmt_f(b.max_ratio) +
            " max_rel=" + fmt_f(b.max_rel) +
            " max|OFF|=" + fmt_f(b.max_abs_off) +
            " OFF_p50=" + fmt_f(po.first) + " OFF_p90=" + fmt_f(po.second) +
            " ON_p50=" + fmt_f(pn.first) + " ON_p90=" + fmt_f(pn.second);
        out.push_back(std::move(line));
    }
}

// 幅值桶 max_ratio 全量扫描（包络裁决入口）
float worst_ratio(const Pop& p) {
    float r = 0.0f;
    for (const auto& b : p.mag) r = std::max(r, b.max_ratio);
    for (const auto& b : p.conf) r = std::max(r, b.max_ratio);
    return r;
}

// ═══════════════════════════════════════════════════════════════════════════
// G-2 主流程（GL / DX12 两用例共用）
// ═══════════════════════════════════════════════════════════════════════════
void run_p2_gate(const char* backend_tag) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[P2-GATE] backend=" << backend_tag
                  << " 不可用（显示/驱动环境阻塞口径，不判代码失败）—— 本臂不出表，"
                     "走另一后端臂" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    // ── 1) 数据集 ──
    const std::string root = ds_root();
    const std::string coco = root + "/annotations/instances.json";
    data::DetectDataset ds(coco, root + "/images",
                           static_cast<size_t>(kImgSize), static_cast<size_t>(kCacheSize));
    const bool ds_ok = ds.size() > 0;
    DEBUG_EXPECT_TRUE(ds_ok);
    if (!ds_ok) {
        std::cout << "[P2-GATE] 数据集加载失败（size=0）: " << coco << std::endl;
        return;
    }

    // 固定索引：train 原序前 N + val 全部，不 shuffle（协议 ②）
    const auto train_idx = ds.indices_by_split("train");
    const auto val_idx = ds.indices_by_split("val");
    std::vector<size_t> idx;
    const size_t n_train = std::min(train_idx.size(), kTrainPrefix);
    idx.insert(idx.end(), train_idx.begin(), train_idx.begin() + n_train);
    idx.insert(idx.end(), val_idx.begin(), val_idx.end());
    DEBUG_EXPECT_GT(idx.size(), static_cast<size_t>(0));
    if (g_ds_kind == DsKind::apple) {
        // 计划 §4.1：apple 至少 64 图
        DEBUG_EXPECT_GT(idx.size(), static_cast<size_t>(64));
    }
    const int nc = ds.num_classes();
    DEBUG_EXPECT_GT(nc, 0);

    // ── 2) 网络配置（YOLOV8N 预设 + demo GPU 分支 operator_fusion=false + nc auto 解析）──
    auto cfg_r = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    DEBUG_ASSERT_TRUE(cfg_r.ok());
    if (!cfg_r.ok()) return;
    NetworkConfig net = cfg_r.value();
    net.operator_fusion = false;   // train_yolov8.cpp:670（GPU 分支）
    const NetworkConfig resolved = resolve_config(net, nc);
    const DetectMeta meta = detect_meta_of(resolved);
    DEBUG_EXPECT_TRUE(meta.found);
    DEBUG_EXPECT_EQ(meta.num_classes, nc);
    if (!meta.found || meta.num_classes != nc) return;

    // 终端算子必须是 detect_head（布局假设的前置条件）
    DEBUG_ASSERT_TRUE(!resolved.operators.empty());
    DEBUG_EXPECT_EQ(resolved.operators.back().type, std::string("detect_head"));
    DEBUG_EXPECT_EQ(resolved.operators.back().name, meta.op_name);

    // ── 3) 两臂 DAG + 同 seed 初始化 + 位级相同断言（协议 ①）──
    auto off_r = nnrt::DAGBuilder::build(resolved);
    DEBUG_ASSERT_TRUE(off_r.ok());
    if (!off_r.ok()) {
        std::cout << "[P2-GATE] OFF 臂 DAG 构建失败: " << off_r.message() << std::endl;
        return;
    }
    auto on_r = nnrt::DAGBuilder::build(resolved);
    DEBUG_ASSERT_TRUE(on_r.ok());
    if (!on_r.ok()) return;
    auto dag_off = std::move(off_r.value());
    auto dag_on = std::move(on_r.value());

    {
        std::mt19937 rng_off(kSeed);
        for (auto& op : dag_off->operators) {
            auto ir = op->init_params(rng_off);
            DEBUG_ASSERT_TRUE(ir.ok());
            if (!ir.ok()) return;
        }
        std::mt19937 rng_on(kSeed);
        for (auto& op : dag_on->operators) {
            auto ir = op->init_params(rng_on);
            DEBUG_ASSERT_TRUE(ir.ok());
            if (!ir.ok()) return;
        }
    }

    const GoldStat gold = compare_weights(dag_off, dag_on);
    const bool gold_ok = (gold.mismatch == 0 && gold.shape_mismatch == 0 &&
                          gold.params > 0 && gold.nonzero > 0);
    std::cout << "[P2-GATE] 位级同权重：params=" << gold.params
              << " floats=" << gold.floats_total
              << " nonzero=" << gold.nonzero
              << " mismatch=" << gold.mismatch
              << " shape_mismatch=" << gold.shape_mismatch
              << " first_diff=" << (gold.first_diff.empty() ? "(none)" : gold.first_diff)
              << std::endl;
    DEBUG_EXPECT_TRUE(gold_ok);
    if (!gold_ok) return;   // 不同即停，不进分桶

    // 设备下发（口径同 dag_trainer.cpp:329-334）
    for (auto& op : dag_off->operators) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get()))
            gop->set_compute_device(compute::compute_device::RHI);
    }
    for (auto& op : dag_on->operators) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get()))
            gop->set_compute_device(compute::compute_device::RHI);
    }

    // ── 4) 布局与终端名自校验 ──
    const DetectLayout layout = make_layout(meta, kImgSize);
    DEBUG_EXPECT_GT(layout.total_per, static_cast<size_t>(0));
    DEBUG_EXPECT_GT(layout.cls_ranges.size(), static_cast<size_t>(0));
    const std::string terminal = dag_off->operator_names.back();
    DEBUG_EXPECT_EQ(terminal, meta.op_name);

    // ── 4b) GT 框面积普查（决定「小目标」打标阈值）──
    //   只读标注（ds.get 会解码图像，K=139 一次，可接受）；本数据集按 COCO-32² 口径
    //   实测小框数为 0（见下方统计）⇒ 阈值取 max(32², 全体框面积 p25)，
    //   保证 SMALL 人群非空且口径在表头写明（业务判读归用户）。
    std::vector<float> box_areas;
    box_areas.reserve(4096);
    for (size_t k = 0; k < idx.size(); ++k) {
        auto sres = ds.get(idx[k]);
        if (!sres.ok()) continue;
        const Tensor& tg = sres.value().target;
        const size_t nb = tg.size() / 5;
        for (size_t j = 0; j < nb; ++j) {
            const float l = tg.data()[j * 5 + 1];
            const float t = tg.data()[j * 5 + 2];
            const float r = tg.data()[j * 5 + 3];
            const float b = tg.data()[j * 5 + 4];
            box_areas.push_back((l + r) * (t + b) *
                                static_cast<float>(kImgSize) * static_cast<float>(kImgSize));
        }
    }
    float area_p25 = 0.0f, area_p50 = 0.0f, area_max = 0.0f;
    size_t n_coco_small = 0;
    if (!box_areas.empty()) {
        std::vector<float> sorted_a = box_areas;
        std::sort(sorted_a.begin(), sorted_a.end());
        area_p25 = sorted_a[sorted_a.size() / 4];
        area_p50 = sorted_a[sorted_a.size() / 2];
        area_max = sorted_a.back();
        for (float a : box_areas) {
            if (a < static_cast<float>(kSmallAreaPx2)) ++n_coco_small;
        }
    }
    const float small_area_thr = std::max(static_cast<float>(kSmallAreaPx2), area_p25);

    // ── 5) 逐批双臂前向 + 分桶 ──
    Pop pop_all, pop_small;
    size_t n_small_samples = 0, n_samples = 0, n_boxes = 0, n_small_boxes = 0;
    size_t non_finite = 0, size_bad = 0, fwd_fail = 0;
    size_t on_gpu_ops = 0, off_gpu_ops = 0, ops_total = 0;
    gpu::GpuDType off_term_dtype = gpu::GpuDType::fp32;
    gpu::GpuDType on_term_dtype = gpu::GpuDType::fp32;
    bool off_term_gpu = false, on_term_gpu = false;
    size_t mag_cnt = 0, conf_cnt = 0;   // 子采样全局计数器（桶内均匀）

    ops_total = dag_off->operators.size();
    const size_t n_batches = (idx.size() + kBatch - 1) / kBatch;

    for (size_t bi = 0; bi < n_batches; ++bi) {
        const size_t begin = bi * kBatch;
        const size_t end = std::min(idx.size(), begin + kBatch);
        std::vector<size_t> window(idx.begin() + begin, idx.begin() + end);
        data::DataLoader loader(window.size(), /*shuffle=*/false, kSeed);
        auto batches_r = loader.load_batches(ds, window);
        DEBUG_ASSERT_TRUE(batches_r.ok());
        if (!batches_r.ok()) return;
        DEBUG_EXPECT_EQ(batches_r.value().size(), static_cast<size_t>(1));
        const data::Batch& batch = batches_r.value()[0];
        const size_t B = batch.inputs.size();
        if (B == 0) continue;

        // 整批堆叠 [B,C,H,W]（口径同 dag_trainer.cpp:1437-1461）
        Tensor batch_4d;
        {
            const Tensor& first = batch.inputs[0];
            if (first.ndim() != 3) { DEBUG_EXPECT_EQ(first.ndim(), static_cast<size_t>(3)); return; }
            const size_t C = first.dim(0), H = first.dim(1), W = first.dim(2);
            const size_t chw = C * H * W;
            core::aligned_vector<float> buf(B * chw);
            bool shape_ok = true;
            for (size_t s = 0; s < B; ++s) {
                const Tensor& t = batch.inputs[s];
                if (t.ndim() != 3 || t.dim(0) != C || t.dim(1) != H || t.dim(2) != W) {
                    shape_ok = false;
                    break;
                }
                std::copy(t.data(), t.data() + chw, buf.data() + s * chw);
            }
            DEBUG_EXPECT_TRUE(shape_ok);
            if (!shape_ok) return;
            batch_4d = Tensor({B, C, H, W}, std::move(buf));
        }

        // 小目标打标（样本级；GT 面积在 letterbox 画布归一化 → ×img² px²）
        std::vector<bool> small_of(B, false);
        for (size_t s = 0; s < B; ++s) {
            const Tensor& tg = batch.targets[s];
            const size_t nb = tg.size() / 5;
            n_boxes += nb;
            for (size_t k = 0; k < nb; ++k) {
                const float l = tg.data()[k * 5 + 1];
                const float t = tg.data()[k * 5 + 2];
                const float r = tg.data()[k * 5 + 3];
                const float b = tg.data()[k * 5 + 4];
                const float area = (l + r) * (t + b) *
                                   static_cast<float>(kImgSize) * static_cast<float>(kImgSize);
                if (area < small_area_thr) {   // 阈值见 4b（max(32², p25)）
                    small_of[s] = true;
                    ++n_small_boxes;
                }
            }
            if (small_of[s]) ++n_small_samples;
        }
        n_samples += B;

        // OFF 臂（scope 关）
        std::string last_off;
        FwdStats st_off;
        if (!forward_rhi(*dag_off, batch_4d, /*on=*/false, last_off, st_off)) {
            ++fwd_fail;
            std::cout << "[P2-GATE] OFF 臂前向失败 batch=" << bi << std::endl;
            DEBUG_EXPECT_TRUE(false);
            break;
        }
        off_gpu_ops += st_off.gpu_ops;
        Tensor off_pred = read_terminal(*dag_off, last_off);
        // 立即捕获终端 dtype（router.clear 会丢 ComputeOutput），随后释放本臂 GPU
        // 中间缓冲 —— 生产同进程只持一臂；双臂并持曾把显存打到 98% 触发缓冲池
        // 溢出模式（新缓冲驻留主机内存），首轮前向读到未写缓冲 = 全零。
        if (bi == 0 && dag_off->router.has_compute(last_off)) {
            off_term_gpu = true;
            off_term_dtype = dag_off->router.get_compute(last_off).gpu.dtype();
        }
        dag_off->router.clear();
        // ON 臂（precision_scope(true)）
        std::string last_on;
        FwdStats st_on;
        if (!forward_rhi(*dag_on, batch_4d, /*on=*/true, last_on, st_on)) {
            ++fwd_fail;
            std::cout << "[P2-GATE] ON 臂前向失败 batch=" << bi << std::endl;
            DEBUG_EXPECT_TRUE(false);
            break;
        }
        on_gpu_ops += st_on.gpu_ops;
        Tensor on_pred = read_terminal(*dag_on, last_on);
        if (bi == 0 && dag_on->router.has_compute(last_on)) {
            on_term_gpu = true;
            on_term_dtype = dag_on->router.get_compute(last_on).gpu.dtype();
        }
        dag_on->router.clear();

        // 尺寸自校验（布局假设的硬闸）
        if (off_pred.size() != B * layout.total_per || on_pred.size() != B * layout.total_per) {
            ++size_bad;
            std::cout << "[P2-GATE] 尺寸不符 batch=" << bi
                      << " expect=" << (B * layout.total_per)
                      << " off=" << off_pred.size() << " on=" << on_pred.size()
                      << " total_per=" << layout.total_per
                      << " cls_ranges=" << layout.cls_ranges.size() << std::endl;
            DEBUG_EXPECT_EQ(off_pred.size(), B * layout.total_per);
            break;
        }

        // ── 取证诊断（仅第 0 批；打印用，不参与分桶与断言）──
        if (bi == 0) {
            const bool same_names = (dag_off->operator_names == dag_on->operator_names);
            const size_t cls_beg = layout.cls_ranges.empty() ? 0 : layout.cls_ranges.front().first;
            const size_t cls_end = layout.cls_ranges.empty() ? 0 : layout.cls_ranges.back().second;
            const float* doff = off_pred.data();
            const float* don = on_pred.data();
            auto zeros_in = [&](const float* p, size_t beg, size_t end) -> size_t {
                size_t z = 0;
                for (size_t i = beg; i < end; ++i) if (p[i] == 0.0f) ++z;
                return z;
            };
            std::cout << "[P2-DIAG] 两臂算子名一致=" << same_names
                      << " terminal_off=" << last_off << " terminal_on=" << last_on
                      << std::endl;
            std::cout << "[P2-DIAG] 第0批 B=" << B << " : OFF 精确零 cls="
                      << zeros_in(doff, cls_beg, cls_end) << "/" << (cls_end - cls_beg)
                      << " 全体=" << zeros_in(doff, 0, B * layout.total_per)
                      << "/" << (B * layout.total_per)
                      << " | ON 精确零 cls=" << zeros_in(don, cls_beg, cls_end)
                      << " 全体=" << zeros_in(don, 0, B * layout.total_per) << std::endl;
            std::cout << "[P2-DIAG] 样本0 cls 段前 10: OFF=";
            for (size_t i = 0; i < 10 && cls_beg + i < cls_end; ++i) std::cout << doff[cls_beg + i] << " ";
            std::cout << "| ON=";
            for (size_t i = 0; i < 10 && cls_beg + i < cls_end; ++i) std::cout << don[cls_beg + i] << " ";
            std::cout << std::endl;

            // CPU 参考前向（设备临时切 CPU 跑第 0 批，跑完切回 RHI）
            for (auto& opx : dag_off->operators)
                if (auto* gx = dynamic_cast<gpu::GpuOperator*>(opx.get()))
                    gx->set_compute_device(compute::compute_device::CPU);
            std::string last_ref;
            const bool ref_ok = forward_cpu(*dag_off, batch_4d, last_ref);
            for (auto& opx : dag_off->operators)
                if (auto* gx = dynamic_cast<gpu::GpuOperator*>(opx.get()))
                    gx->set_compute_device(compute::compute_device::RHI);
            if (ref_ok && dag_off->router.has(last_ref)) {
                const Tensor ref = dag_off->router.get_as_cpu(last_ref);
                if (ref.size() == off_pred.size()) {
                    const float* rf = ref.data();
                    float d_off = 0.0f, d_on = 0.0f;
                    size_t w_off = 0, w_on = 0;
                    for (size_t i = 0; i < ref.size(); ++i) {
                        const float a1 = std::fabs(doff[i] - rf[i]);
                        const float a2 = std::fabs(don[i] - rf[i]);
                        if (a1 > d_off) { d_off = a1; w_off = i; }
                        if (a2 > d_on) { d_on = a2; w_on = i; }
                    }
                    std::cout << "[P2-DIAG] vs CPU 参考: max|OFF-ref|=" << d_off
                              << " (idx=" << w_off << " off=" << doff[w_off]
                              << " ref=" << rf[w_off] << ")"
                              << " max|ON-ref|=" << d_on
                              << " (idx=" << w_on << " on=" << don[w_on]
                              << " ref=" << rf[w_on] << ")" << std::endl;
                    std::cout << "[P2-DIAG] CPU 参考样本0 cls 段前 10: ref=";
                    for (size_t i = 0; i < 10 && cls_beg + i < cls_end; ++i) std::cout << rf[cls_beg + i] << " ";
                    std::cout << std::endl;
                    std::cout << "[P2-DIAG] CPU 参考精确零 cls="
                              << zeros_in(rf, cls_beg, cls_end) << "/" << (cls_end - cls_beg)
                              << " 全体=" << zeros_in(rf, 0, ref.size()) << "/" << ref.size()
                              << std::endl;
                } else {
                    std::cout << "[P2-DIAG] CPU 参考尺寸不符 ref=" << ref.size()
                              << " off=" << off_pred.size() << std::endl;
                }
            } else {
                std::cout << "[P2-DIAG] CPU 参考前向失败 ref_ok=" << ref_ok << std::endl;
            }
        }



        // ── 分桶累计 ──
        for (size_t s = 0; s < B; ++s) {
            const float* o = off_pred.data() + s * layout.total_per;
            const float* n = on_pred.data() + s * layout.total_per;
            const bool small = small_of[s];

            // 幅值轴：全体元素
            for (size_t i = 0; i < layout.total_per; ++i) {
                const float ov = o[i], nv = n[i];
                if (!std::isfinite(ov) || !std::isfinite(nv)) { ++non_finite; continue; }
                const float a = std::fabs(ov);
                const size_t bi_ = mag_bucket_of(a);
                const bool keep = (mag_cnt % kMagStride) == 0;
                ++mag_cnt;
                add_to(pop_all.mag[bi_], a, std::fabs(nv), ov, nv, keep);
                if (small) add_to(pop_small.mag[bi_], a, std::fabs(nv), ov, nv, keep);
            }
            // conf 轴：仅 cls 通道连续区间（block_order 已由 meta 判定）
            for (const auto& rg : layout.cls_ranges) {
                for (size_t i = rg.first; i < rg.second; ++i) {
                    const float ov = o[i], nv = n[i];
                    if (!std::isfinite(ov) || !std::isfinite(nv)) continue;
                    const float co = 1.0f / (1.0f + std::exp(-ov));
                    const float cn = 1.0f / (1.0f + std::exp(-nv));
                    const size_t ci = conf_bucket_of(co);
                    const bool keep = (conf_cnt % kConfStride) == 0;
                    ++conf_cnt;
                    add_to(pop_all.conf[ci], co, cn, ov, nv, keep);
                    if (small) add_to(pop_small.conf[ci], co, cn, ov, nv, keep);
                }
            }
        }
    }

    // ── 6) 分桶表 ──
    std::vector<std::string> lines;
    lines.push_back("# P2-前置 G-2 真实数据集终端 logits OFF vs ON 分桶表");
    lines.push_back("");
    lines.push_back("- 数据集: " + std::string(ds_name()) + "（" + root + "）");
    lines.push_back("- 样本: K=" + std::to_string(n_samples) +
                    "（train 原序前 " + std::to_string(n_train) + " + val 全量 " +
                    std::to_string(val_idx.size()) + "，固定索引不 shuffle）");
    lines.push_back("- 后端: " + std::string(backend_tag) + " / 设备=RHI / 纯前向无训练");
    lines.push_back("- 网络: YOLOV8N_JSON 预设，operator_fusion=false，num_classes=" +
                    std::to_string(nc) + "（auto 从数据集解析），seed=" +
                    std::to_string(kSeed) + "，batch=" + std::to_string(kBatch));
    lines.push_back("- GT: 框数=" + std::to_string(n_boxes) +
                    " 小目标框(COCO<32²px)=" + std::to_string(n_coco_small) +
                    " 面积 p25/p50/max(px²)=" + fmt_f(area_p25) + "/" + fmt_f(area_p50) +
                    "/" + fmt_f(area_max));
    lines.push_back("- SMALL 人群口径: 样本含面积 < " + fmt_f(small_area_thr) +
                    " px² 的 GT 框（= max(32², p25)；本数据集 32² 口径为 0 框故取 p25）" +
                    "，含小目标样本=" + std::to_string(n_small_samples) + "/" +
                    std::to_string(n_samples) + "，小目标框=" + std::to_string(n_small_boxes));
    lines.push_back("- 口径: |diff| = |ON − OFF|（同元素）；分位数取确定性子采样"
                    "（幅值轴 1/" + std::to_string(kMagStride) + "、conf 轴 1/" +
                    std::to_string(kConfStride) + "），n/mean/max/ratio 为全量精确值");
    lines.push_back("- 幅值轴: 5 桶同 preflight；conf 轴: 仅 cls 通道逐元素 conf=sigmoid(OFF logit)，4 桶");
    lines.push_back("- 包络: tol = k_dot_eps(5e-3) × (1 + min(hi_logit, 4))；"
                    "max_ratio = max|diff|/tol，≤1 = 在数学包络内");
    lines.push_back("  2026-10-14 起全链裁决为绝对 |ON−OFF|≤1.85（实测 worst 0.9245×2，"
                    "用户裁决唯一一次校准），max_ratio 列仅诊断。");
    lines.push_back("");
    render_axis(lines, "ALL ", "mag ", pop_all.mag);
    render_axis(lines, "ALL ", "conf", pop_all.conf);
    lines.push_back("");
    lines.push_back("## 小目标 GT 关联样本人群（子集；包络由 ALL 人群覆盖）");
    render_axis(lines, "SMALL", "mag ", pop_small.mag);
    render_axis(lines, "SMALL", "conf", pop_small.conf);
    lines.push_back("");
    lines.push_back("## 协议自证");
    lines.push_back("- 位级同权重: params=" + std::to_string(gold.params) +
                    " floats=" + std::to_string(gold.floats_total) +
                    " mismatch=" + std::to_string(gold.mismatch) +
                    " shape_mismatch=" + std::to_string(gold.shape_mismatch));
    // P2-a（2026-10-14）：协议行改自洽口径 —— 分子分母同为累计量（分母=算子数×批数），
    // 消除「1295/37」分子 35 批累计、分母单批 37 的口径不一致误读；数字本身
    // （off/on_gpu_ops、ops_total、n_batches）与任何断言零改动，仅改打印格式。
    lines.push_back("- 前向算子 GPU/CPU（累计口径，分母=算子数×批数）: OFF gpu=" + std::to_string(off_gpu_ops) +
                    "/" + std::to_string(ops_total * n_batches) + "（" + std::to_string(ops_total) + "算子×" + std::to_string(n_batches) + "批累计） ON gpu=" +
                    std::to_string(on_gpu_ops) + "/" + std::to_string(ops_total * n_batches) + "（" + std::to_string(ops_total) + "算子×" + std::to_string(n_batches) + "批累计）");
    lines.push_back("- 终端 dtype: OFF=" + std::string(off_term_gpu ? (off_term_dtype == gpu::GpuDType::fp16 ? "fp16" : "fp32") : "cpu") +
                    " ON=" + std::string(on_term_gpu ? (on_term_dtype == gpu::GpuDType::fp16 ? "fp16" : "fp32") : "cpu"));
    lines.push_back("- 非有限元素=" + std::to_string(non_finite) +
                    " 尺寸不符批=" + std::to_string(size_bad) +
                    " 前向失败批=" + std::to_string(fwd_fail));

    // 落盘
    const std::string report_dir = std::string(SOURCE_DIR) +
                                   "/build/tests/Release/neural_network";
    std::error_code ec;
    std::filesystem::create_directories(report_dir, ec);
    const std::string report_path = report_dir + "/p2_gate_buckets_" + ds_name() +
                                    "_" + backend_tag + ".md";
    {
        std::ofstream ofs(report_path, std::ios::binary);
        if (ofs.is_open()) {
            for (const auto& l : lines) ofs << l << "\n";
        } else {
            std::cout << "[P2-GATE] 报告写盘失败: " << report_path << std::endl;
        }
    }
    for (const auto& l : lines) std::cout << l << std::endl;

    // ── 7) 摘要行 + 硬断言 ──
    const float worst_all = worst_ratio(pop_all);
    // 全链包络（2026-10-14 用户裁决校准：唯一一次 ×2，后续禁止再放宽）：
    //   幅值轴覆盖全体终端元素（分桶段「幅值轴：全体元素」循环）⇒ 各桶 max_abs 的
    //   最大值即全局 worst |ON−OFF|。裁决值 1.85 = DX12 worst 0.9245 × 2（覆盖 GL
    //   worst 0.729643 × 2）；若按 tol = k_chain × (1+min(hi,4)) 形式折算，等效
    //   k_chain = 1.85 / 5 ≈ 0.37（(1+min(hi,4)) 最大因子 5）。原 k_dot_eps=5e-3
    //   推导域=单内积 K≤1024、对 37 算子端到端链超域（低估 ~74×；r2 实测 worst
    //   比值 GL 86.98 / DX12 123.27）。实现取绝对包络（形式 a）；分桶行 max_ratio
    //   仍按 k_dot_eps 计算零改动。归因记录逐字文案见文件头注「G-2.5 归因记录」。
    float worst_abs = 0.0f;
    for (const auto& b : pop_all.mag) worst_abs = std::max(worst_abs, b.max_abs);
    for (const auto& b : pop_all.conf) worst_abs = std::max(worst_abs, b.max_abs);
    constexpr float k_chain_envelope = 1.85f;
    const bool envelope_ok = (worst_abs <= k_chain_envelope);
    std::cout << "[P2-GATE-VERDICT] dataset=" << ds_name()
              << " K=" << n_samples
              << " backend=" << backend_tag
              << " nc=" << nc
              << " gold_bits=" << (gold_ok ? "same" : "DIFF")
              << " size_ok=" << (size_bad == 0 ? "yes" : "NO")
              << " finite=" << (non_finite == 0 ? "yes" : "NO")
              << " on_engaged=" << ((on_term_gpu && on_term_dtype == gpu::GpuDType::fp16) ? "yes" : "NO")
              << " worst_max_ratio=" << fmt_f(worst_all)
              << " worst_max_abs=" << fmt_f(worst_abs)
              << " envelope=" << fmt_f(k_chain_envelope)
              << " envelope_ok=" << (envelope_ok ? "yes" : "NO")
              << " report=" << report_path << std::endl;
    for (size_t i = 0; i < kConfBuckets; ++i) {
        const auto& b = pop_all.conf[i];
        const double mean = b.n ? b.sum_abs / static_cast<double>(b.n) : 0.0;
        const auto po = p50_p90(b.s_off);
        const auto pn = p50_p90(b.s_on);
        std::cout << "[P2-GATE-LOWCONF] bucket=" << b.name
                  << " n=" << b.n
                  << " mean|diff|=" << fmt_f(mean)
                  << " max|diff|=" << fmt_f(b.max_abs)
                  << " OFF_p50=" << fmt_f(po.first)
                  << " ON_p50=" << fmt_f(pn.first)
                  << " OFF_p90=" << fmt_f(po.second)
                  << " ON_p90=" << fmt_f(pn.second)
                  << std::endl;
    }

    // 归因线索（不改断言、不放宽；超限时按此模型逐超限归因）
    if (!envelope_ok) {
        // 找到 worst_ratio 对应的桶，打印其 max_rel / max|OFF|，供反推 fp16 落盘轮数
        const Bucket* wb = nullptr;
        for (const auto& b : pop_all.mag) if (!wb || b.max_ratio > wb->max_ratio) wb = &b;
        for (const auto& b : pop_all.conf) if (!wb || b.max_ratio > wb->max_ratio) wb = &b;
        const float mr = wb ? wb->max_rel : 0.0f;
        // P2-c 适用域（2026-10-14，仅注释不改计算与输出）：模型 N ≈ (max_rel/2^-11)^2
        // 以 max_rel=|diff|/max(|OFF|,1e-6) 为输入，仅当 |OFF|~O(1) 时有效；近零元素
        // （|OFF|≈1e-6 桶底）比值失效会输出荒谬 N（r2 实测 GL |l|<0.1 桶 max_rel=137573、
        // 极端比值元素 |OFF|≈3.5e-6 ⇒ N≈7.9e16 无物理意义）——此时只看 |diff| 绝对量级。
        const float rounds = (mr > 0.0f) ? (mr / std::ldexp(1.0f, -11)) *
                                           (mr / std::ldexp(1.0f, -11)) : 0.0f;
        std::cout << "[P2-GATE-ATTRIB] 超限归因线索：worst bucket=" << (wb ? wb->name : "?")
                  << " max_ratio=" << fmt_f(worst_all)
                  << " max_rel=" << fmt_f(mr)
                  << " max|OFF|=" << (wb ? fmt_f(wb->max_abs_off) : std::string("0"))
                  << " ；fp16 存储随机游走模型隐含轮数 N ≈ (max_rel / 2^-11)^2 = "
                  << fmt_f(rounds)
                  << "（与 ON 臂 GPU 算子数 " << on_gpu_ops << "/" << ops_total
                  << " 交叉核对；仅归因，不放宽包络）" << std::endl;
    }

    // 硬断言（数学包络 + 协议自证；业务「显著偏移」判读不在本层）
    DEBUG_EXPECT_TRUE(size_bad == 0);
    DEBUG_EXPECT_TRUE(non_finite == 0);
    DEBUG_EXPECT_TRUE(fwd_fail == 0);
    DEBUG_EXPECT_TRUE(on_term_gpu && on_term_dtype == gpu::GpuDType::fp16);
    DEBUG_EXPECT_TRUE(off_term_gpu && off_term_dtype == gpu::GpuDType::fp32);
    DEBUG_EXPECT_TRUE(envelope_ok);
    // 业务级「有无显著偏移」= 用户读 [P2-BUCKET]/[P2-GATE-LOWCONF] 行裁决（计划 §4.1）
    std::cout << "[P2-GATE] 分桶表已交付（" << report_path
              << "）—— 业务判读归用户，判读前不跑三闸/真机 ON 臂" << std::endl;
}

// ═══════════════════════════════════════════════════════════════════════════
// 夹具（GL / DX12 各一；同文件同协议）
// ═══════════════════════════════════════════════════════════════════════════
class p2_gate_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
        ensure_built_in_registered();
        rhi::force_register_all();
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// ═══════════════════════════════════════════════════════════════════════════
// G-2.5 离群归因探针（diff≥0.5 逐元素归因；只读取证，不改任何既有断言、不碰生产）
// ═══════════════════════════════════════════════════════════════════════════
// 三段式（用户裁决：对分桶表 diff≥0.5 离群「先深挖再放行」）：
//   Phase A 普查：全 K 双臂纯前向，收集 |ON−OFF|≥0.5 元素集合（键=全局样本序
//     ×total_per+样本内 idx），解码到 尺度(stride)/块(cls|reg)/通道/空间；
//     半格点扫描（ON 全量、OFF 1/16 抽样基线）；±1 与 ±H·W 邻居串道签名；
//     键集落盘 p2_outlier_keys_<tag>.bin（同进程后跑的对端后端做重合交叉）。
//   Phase B 逐层链：最差离群所在批 OFF/ON/CPU 参考三臂全中间层捕获
//     （逐算子 router.get_as_cpu），逐层 max|ON−OFF|/max|OFF−REF|/
//     max|ON−REF|/max|OFF|/cnt≥0.1 链表 + amp（对前缀包络）标跳变层。
//   Phase C 跳变层分解：对 amp 最大层与终端层做 CPU-fp32 复放，逐元素恒等分解
//     (replay(OFF_in)−OFF) + (replay(ON_in)−replay(OFF_in)) + (ON−replay(ON_in))
//     ≡ ON−OFF，分离「上游输入差×本层增益」与「本层自身 fp16 路径」贡献。
// 判读在交付报告做（A=链放大 / B=本层自身主导=疑点 / C=不可定）；本文件只打数据。

// 半格点往返（RNE 单源 core/fp16.h；ON 终端若全命中=fp16 存储落盘的正常形态）
inline float half_rt(float v) {
    return core::half_bits_to_float(core::float_to_half_bits(v));
}

// detect 终端扁平下标 → 尺度/块/通道/空间（布局口径同 make_layout）
struct OutLoc {
    int seg = -1;
    bool reg = false;
    int ch = 0, h = 0, w = 0;
    size_t blk_beg = 0, blk_end = 0;  // 本段本块连续下标区间（±H·W 邻居界）
    size_t sp = 0;                     // 本尺度 H·W（通道跨度）
};

OutLoc decode_flat(const DetectLayout& L, const DetectMeta& m, size_t flat) {
    OutLoc loc;
    const size_t nc = static_cast<size_t>(m.num_classes);
    const size_t regn = static_cast<size_t>(m.reg_max) * 4;
    const bool reg_first = (m.block_order == "reg_first");
    const int strides[3] = {8, 16, 32};
    size_t off = 0;
    for (size_t s = 0; s < L.spatial.size() && s < 3; ++s) {
        const size_t sp = L.spatial[s];
        const size_t cls_sz = nc * sp, reg_sz = regn * sp;
        const size_t seg_sz = cls_sz + reg_sz;
        if (flat < off + seg_sz) {
            const size_t local = flat - off;
            const size_t cls_l = reg_first ? reg_sz : 0;
            const size_t reg_l = reg_first ? 0 : cls_sz;
            const size_t H = kImgSize / static_cast<size_t>(strides[s]);
            loc.seg = static_cast<int>(s);
            loc.sp = sp;
            if (local >= cls_l && local < cls_l + cls_sz) {
                loc.reg = false;
                loc.blk_beg = off + cls_l;
                loc.blk_end = off + cls_l + cls_sz;
                const size_t c = local - cls_l;
                loc.ch = static_cast<int>(c / sp);
                loc.h = static_cast<int>((c % sp) / H);
                loc.w = static_cast<int>(c % H);
            } else {
                loc.reg = true;
                loc.blk_beg = off + reg_l;
                loc.blk_end = off + reg_l + reg_sz;
                const size_t c = local - reg_l;
                loc.ch = static_cast<int>(c / sp);
                loc.h = static_cast<int>((c % sp) / H);
                loc.w = static_cast<int>(c % H);
            }
            return loc;
        }
        off += seg_sz;
    }
    return loc;
}

struct OutRec {
    uint64_t key = 0;  // gsample * total_per + flat（键集跨后端可比）
    float on = 0.0f;
    float off = 0.0f;
};
static_assert(sizeof(OutRec) == 16, "OutRec 紧凑布局（键集二进制格式依赖）");

// 逐算子 CPU 捕获（终端读同款 get_as_cpu；调用时批已关，下载即收口）
std::vector<Tensor> capture_outputs(nnrt::DAGBuildResult& dag) {
    std::vector<Tensor> caps;
    caps.reserve(dag.operator_names.size());
    for (const auto& nm : dag.operator_names) {
        if (dag.router.has(nm)) caps.push_back(dag.router.get_as_cpu(nm));
        else caps.push_back(Tensor());
    }
    return caps;
}

// 固定窗口取一批并堆 [B,C,H,W]（口径同 run_p2_gate 的逐批构造）
bool build_batch_4d(data::DetectDataset& ds, const std::vector<size_t>& window,
                    Tensor& out_4d) {
    data::DataLoader loader(window.size(), /*shuffle=*/false, kSeed);
    auto batches_r = loader.load_batches(ds, window);
    if (!batches_r.ok() || batches_r.value().size() != 1) return false;
    const data::Batch& batch = batches_r.value()[0];
    const size_t B = batch.inputs.size();
    if (B == 0) return false;
    const Tensor& first = batch.inputs[0];
    if (first.ndim() != 3) return false;
    const size_t C = first.dim(0), H = first.dim(1), W = first.dim(2);
    const size_t chw = C * H * W;
    core::aligned_vector<float> buf(B * chw);
    for (size_t s = 0; s < B; ++s) {
        const Tensor& t = batch.inputs[s];
        if (t.ndim() != 3 || t.dim(0) != C || t.dim(1) != H || t.dim(2) != W) return false;
        std::copy(t.data(), t.data() + chw, buf.data() + s * chw);
    }
    out_4d = Tensor({B, C, H, W}, std::move(buf));
    return true;
}

size_t op_index_of(const nnrt::DAGBuildResult& dag, const std::string& nm) {
    for (size_t i = 0; i < dag.operator_names.size(); ++i)
        if (dag.operator_names[i] == nm) return i;
    return static_cast<size_t>(-1);
}

// ── G-2.5 归因主流程（GL / DX12 各一用例共用；协议口径与 run_p2_gate 全同）──
void run_outlier_attrib(const char* backend_tag) {
    // 进程级时间锚（首调用创建的 marker 文件）：同进程先跑的对端后端键集文件
    // 的 mtime ≥ marker ⇒ 视为新鲜；跨进程陈旧文件跳过（file_time_type 的时钟
    // 无 from_sys 转换口，用同文件系统上的 marker 文件做同源比较）
    static const std::string t_marker = [] {
        const std::string p = std::string(SOURCE_DIR) +
            "/build/tests/Release/neural_network/.p2_attrib_proc_marker";
        std::error_code ecm;
        std::filesystem::create_directories(
            std::filesystem::path(p).parent_path(), ecm);
        std::ofstream ofs(p, std::ios::trunc);
        if (ofs) ofs << "process-start";
        return p;
    }();

    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[P2-ATTRIB] backend=" << backend_tag
                  << " 不可用（显示/驱动环境阻塞口径，不判代码失败）" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    // ── 1) 数据集 / 配置 / 双臂（口径同 run_p2_gate；无 SMALL 人群段）──
    const std::string root = ds_root();
    const std::string coco = root + "/annotations/instances.json";
    data::DetectDataset ds(coco, root + "/images",
                           static_cast<size_t>(kImgSize), static_cast<size_t>(kCacheSize));
    if (ds.size() == 0) {
        std::cout << "[P2-ATTRIB] 数据集加载失败: " << coco << std::endl;
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    const auto train_idx = ds.indices_by_split("train");
    const auto val_idx = ds.indices_by_split("val");
    std::vector<size_t> idx;
    const size_t n_train = std::min(train_idx.size(), kTrainPrefix);
    idx.insert(idx.end(), train_idx.begin(), train_idx.begin() + n_train);
    idx.insert(idx.end(), val_idx.begin(), val_idx.end());
    DEBUG_EXPECT_GT(idx.size(), static_cast<size_t>(0));
    const int nc = ds.num_classes();
    DEBUG_EXPECT_GT(nc, 0);

    auto cfg_r = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    DEBUG_ASSERT_TRUE(cfg_r.ok());
    if (!cfg_r.ok()) return;
    NetworkConfig net = cfg_r.value();
    net.operator_fusion = false;
    const NetworkConfig resolved = resolve_config(net, nc);
    const DetectMeta meta = detect_meta_of(resolved);
    DEBUG_EXPECT_TRUE(meta.found);
    DEBUG_EXPECT_EQ(meta.num_classes, nc);
    if (!meta.found || meta.num_classes != nc) return;
    DEBUG_ASSERT_TRUE(!resolved.operators.empty());
    DEBUG_EXPECT_EQ(resolved.operators.back().type, std::string("detect_head"));

    auto off_r = nnrt::DAGBuilder::build(resolved);
    DEBUG_ASSERT_TRUE(off_r.ok());
    if (!off_r.ok()) return;
    auto on_r = nnrt::DAGBuilder::build(resolved);
    DEBUG_ASSERT_TRUE(on_r.ok());
    if (!on_r.ok()) return;
    auto dag_off = std::move(off_r.value());
    auto dag_on = std::move(on_r.value());
    {
        std::mt19937 rng_off(kSeed);
        for (auto& op : dag_off->operators) {
            auto ir = op->init_params(rng_off);
            DEBUG_ASSERT_TRUE(ir.ok());
            if (!ir.ok()) return;
        }
        std::mt19937 rng_on(kSeed);
        for (auto& op : dag_on->operators) {
            auto ir = op->init_params(rng_on);
            DEBUG_ASSERT_TRUE(ir.ok());
            if (!ir.ok()) return;
        }
    }
    const GoldStat gold = compare_weights(dag_off, dag_on);
    const bool gold_ok = (gold.mismatch == 0 && gold.shape_mismatch == 0 &&
                          gold.params > 0);
    std::cout << "[P2-ATTRIB] 位级同权重：params=" << gold.params
              << " mismatch=" << gold.mismatch
              << " shape_mismatch=" << gold.shape_mismatch << std::endl;
    DEBUG_EXPECT_TRUE(gold_ok);
    if (!gold_ok) return;
    for (auto& op : dag_off->operators)
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get()))
            gop->set_compute_device(compute::compute_device::RHI);
    for (auto& op : dag_on->operators)
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get()))
            gop->set_compute_device(compute::compute_device::RHI);

    const DetectLayout layout = make_layout(meta, kImgSize);
    DEBUG_EXPECT_GT(layout.total_per, static_cast<size_t>(0));
    const size_t ops_total = dag_off->operators.size();

    std::vector<std::string> rep;
    rep.push_back("# G-2.5 离群归因（diff ≥ 0.5）后端=" + std::string(backend_tag));
    rep.push_back("");
    rep.push_back("- 数据集: " + std::string(ds_name()) + " / K=" +
                  std::to_string(idx.size()) + "（train 前 " + std::to_string(n_train) +
                  " + val " + std::to_string(val_idx.size()) + "）/ seed=" +
                  std::to_string(kSeed) + " / batch=" + std::to_string(kBatch) +
                  " / nc=" + std::to_string(nc) + " / total_per=" +
                  std::to_string(layout.total_per));
    rep.push_back("- 协议: 纯前向双臂（OFF scope 关 fp32 / ON precision_scope(true) fp16 存储），"
                  "同 seed 位级同权重；|diff|=|ON−OFF|；离群阈值 0.5");

    // ── 2) Phase A：全量普查 ──
    std::cout << "[P2-ATTRIB] Phase A 普查开始 backend=" << backend_tag << std::endl;
    constexpr float kOutThr = 0.5f;
    std::vector<OutRec> recs;
    recs.reserve(1 << 18);
    uint64_t total_elems = 0;
    uint64_t half_bad_on = 0, half_match_off = 0, off_scan = 0;
    size_t out_cnt[3][2] = {};
    uint64_t pop_cnt[3][2] = {};
    for (size_t s = 0; s < layout.spatial.size() && s < 3; ++s) {
        const size_t sp = layout.spatial[s];
        pop_cnt[s][0] = static_cast<uint64_t>(nc) * sp;
        pop_cnt[s][1] = static_cast<uint64_t>(meta.reg_max) * 4 * sp;
    }
    std::map<uint32_t, uint64_t> ch_hist;   // seg*256 + reg*128 + ch
    uint64_t n_ge02 = 0, n_ge03 = 0, n_ge04 = 0;      // 阈值阶梯（离尾部分布）
    std::vector<OutRec> recs03;                        // ≥0.3 键集（跨后端重合灵敏度）
    std::map<uint32_t, uint64_t> sample_hist03;        // ≥0.3 每样本离群数
    recs03.reserve(1 << 20);
    uint64_t neigh_dir = 0, neigh_out_dir = 0, neigh_on_eq_offne = 0, crosstalk = 0;
    double worst_d = 0.0;
    size_t worst_bi = 0, worst_s = 0, worst_flat = 0;
    float worst_on = 0.0f, worst_off = 0.0f;
    size_t n_samples = 0, fwd_fail = 0, size_bad = 0;
    size_t on_gpu_ops = 0, off_gpu_ops = 0;
    bool on_term_gpu = false, off_term_gpu = false;
    gpu::GpuDType on_dtype = gpu::GpuDType::fp32, off_dtype = gpu::GpuDType::fp32;
    const size_t n_batches = (idx.size() + kBatch - 1) / kBatch;

    for (size_t bi = 0; bi < n_batches; ++bi) {
        const size_t begin = bi * kBatch;
        const size_t end = std::min(idx.size(), begin + kBatch);
        std::vector<size_t> window(idx.begin() + begin, idx.begin() + end);
        Tensor batch_4d;
        if (!build_batch_4d(ds, window, batch_4d)) {
            DEBUG_EXPECT_TRUE(false);
            return;
        }
        const size_t B = batch_4d.dim(0);

        std::string last_off;
        FwdStats st_off;
        if (!forward_rhi(*dag_off, batch_4d, /*on=*/false, last_off, st_off)) {
            ++fwd_fail;
            DEBUG_EXPECT_TRUE(false);
            break;
        }
        off_gpu_ops += st_off.gpu_ops;
        Tensor off_pred = read_terminal(*dag_off, last_off);
        if (bi == 0 && dag_off->router.has_compute(last_off) &&
            dag_off->router.get_compute(last_off).has_gpu()) {
            off_term_gpu = true;
            off_dtype = dag_off->router.get_compute(last_off).gpu.dtype();
        }
        dag_off->router.clear();

        std::string last_on;
        FwdStats st_on;
        if (!forward_rhi(*dag_on, batch_4d, /*on=*/true, last_on, st_on)) {
            ++fwd_fail;
            DEBUG_EXPECT_TRUE(false);
            break;
        }
        on_gpu_ops += st_on.gpu_ops;
        Tensor on_pred = read_terminal(*dag_on, last_on);
        if (bi == 0 && dag_on->router.has_compute(last_on) &&
            dag_on->router.get_compute(last_on).has_gpu()) {
            on_term_gpu = true;
            on_dtype = dag_on->router.get_compute(last_on).gpu.dtype();
        }
        dag_on->router.clear();

        if (off_pred.size() != B * layout.total_per ||
            on_pred.size() != B * layout.total_per) {
            ++size_bad;
            DEBUG_EXPECT_EQ(off_pred.size(), B * layout.total_per);
            break;
        }

        n_samples += B;
        for (size_t s = 0; s < B; ++s) {
            const uint64_t gsample = static_cast<uint64_t>(begin + s);
            const float* o = off_pred.data() + s * layout.total_per;
            const float* n = on_pred.data() + s * layout.total_per;
            for (size_t i = 0; i < layout.total_per; ++i) {
                const float on = n[i], off = o[i];
                ++total_elems;
                if (half_rt(on) != on) ++half_bad_on;            // ON 终端必须全半格点
                if ((off_scan++ % 16) == 0 && half_rt(off) == off) ++half_match_off;
                const float d = std::fabs(on - off);
                if (d >= 0.2f) ++n_ge02;
                if (d >= 0.3f) {
                    ++n_ge03;
                    recs03.push_back({gsample * layout.total_per + i, on, off});
                    ++sample_hist03[static_cast<uint32_t>(gsample)];
                }
                if (d >= 0.4f) ++n_ge04;
                if (d < kOutThr) continue;
                const OutLoc loc = decode_flat(layout, meta, i);
                if (loc.seg >= 0 && loc.seg < 3)
                    ++out_cnt[loc.seg][loc.reg ? 1 : 0];
                ++ch_hist[static_cast<uint32_t>(loc.seg) * 256u +
                          (loc.reg ? 128u : 0u) + static_cast<uint32_t>(loc.ch)];
                recs.push_back({gsample * layout.total_per + i, on, off});
                if (static_cast<double>(d) > worst_d) {
                    worst_d = d;
                    worst_bi = bi;
                    worst_s = s;
                    worst_flat = i;
                    worst_on = on;
                    worst_off = off;
                }
                // 邻居签名：±1（packed half 相邻半字对）与 ±H·W（同块相邻通道）
                auto chk = [&](size_t j) {
                    if (j >= layout.total_per) return;
                    ++neigh_dir;
                    const float dj = std::fabs(n[j] - o[j]);
                    if (dj >= kOutThr) ++neigh_out_dir;
                    if (on == n[j] && off != o[j]) ++neigh_on_eq_offne;      // 双写同值
                    if (on == half_rt(o[j]) && on != half_rt(off)) ++crosstalk; // 串道取值
                };
                if (i >= 1) chk(i - 1);
                if (i + 1 < layout.total_per) chk(i + 1);
                if (loc.seg >= 0 && loc.sp > 0) {
                    if (i >= loc.sp && i - loc.sp >= loc.blk_beg) chk(i - loc.sp);
                    if (i + loc.sp < loc.blk_end) chk(i + loc.sp);
                }
            }
        }
    }

    const double out_rate =
        total_elems ? static_cast<double>(recs.size()) / static_cast<double>(total_elems)
                    : 0.0;
    const bool recs_sorted = std::is_sorted(
        recs.begin(), recs.end(),
        [](const OutRec& a, const OutRec& b) { return a.key < b.key; });

    // ── 键集落盘 + 对端重合 ──
    const std::string report_dir = std::string(SOURCE_DIR) +
                                   "/build/tests/Release/neural_network";
    std::error_code ec_dir;
    std::filesystem::create_directories(report_dir, ec_dir);
    const std::string keys_path =
        report_dir + "/p2_outlier_keys_" + backend_tag + ".bin";
    {
        std::ofstream ofs(keys_path, std::ios::binary);
        if (ofs.is_open()) {
            const uint32_t magic = 0x31413250u;  // 'P2A1'
            const uint64_t tp = layout.total_per;
            const uint64_t cnt = recs.size();
            ofs.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
            ofs.write(reinterpret_cast<const char*>(&tp), sizeof(tp));
            ofs.write(reinterpret_cast<const char*>(&cnt), sizeof(cnt));
            if (!recs.empty()) {
                ofs.write(reinterpret_cast<const char*>(recs.data()),
                          static_cast<std::streamsize>(recs.size() * sizeof(OutRec)));
            }
        }
    }
    const std::string keys3_path = report_dir + "/p2_outlier_keys_" +
                                   backend_tag + "_t03.bin";
    {
        std::ofstream ofs(keys3_path, std::ios::binary);
        if (ofs.is_open()) {
            const uint32_t magic = 0x31413250u;
            const uint64_t tp = layout.total_per;
            const uint64_t cnt = recs03.size();
            ofs.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
            ofs.write(reinterpret_cast<const char*>(&tp), sizeof(tp));
            ofs.write(reinterpret_cast<const char*>(&cnt), sizeof(cnt));
            if (!recs03.empty()) {
                ofs.write(reinterpret_cast<const char*>(recs03.data()),
                          static_cast<std::streamsize>(recs03.size() * sizeof(OutRec)));
            }
        }
    }

    size_t n_common = 0, n_common03 = 0;
    size_t peer_total = 0, peer3_total = 0;
    double d_diff_sum = 0.0, d_diff_max = 0.0, off_x_sum = 0.0, off_x_max = 0.0;
    std::string peer_note;
    {
        const std::string peer_tag =
            (std::string(backend_tag) == "gl") ? "dx12" : "gl";
        auto read_recs = [&](const std::string& path, std::vector<OutRec>& out) -> int {
            std::error_code e;
            if (!std::filesystem::exists(path, e)) return 1;
            const auto mt = std::filesystem::last_write_time(path, e);
            const auto mtm = std::filesystem::last_write_time(t_marker, e);
            if (e || mt < mtm) return 2;
            std::ifstream ifs(path, std::ios::binary);
            uint32_t magic = 0;
            uint64_t tp = 0, cnt = 0;
            ifs.read(reinterpret_cast<char*>(&magic), sizeof(magic));
            ifs.read(reinterpret_cast<char*>(&tp), sizeof(tp));
            ifs.read(reinterpret_cast<char*>(&cnt), sizeof(cnt));
            if (!ifs || magic != 0x31413250u || tp != layout.total_per ||
                cnt > 100000000ull) return 3;
            out.resize(static_cast<size_t>(cnt));
            if (cnt > 0) {
                ifs.read(reinterpret_cast<char*>(out.data()),
                         static_cast<std::streamsize>(cnt * sizeof(OutRec)));
                if (!ifs) return 3;
            }
            return 0;
        };
        auto xi = [&](const std::vector<OutRec>& a, const std::vector<OutRec>& b,
                      size_t& out_n, bool track) {
            size_t ia = 0, ib = 0;
            while (ia < a.size() && ib < b.size()) {
                if (a[ia].key == b[ib].key) {
                    ++out_n;
                    if (track) {
                        const double da = std::fabs((double)a[ia].on - a[ia].off);
                        const double db = std::fabs((double)b[ib].on - b[ib].off);
                        const double dd = std::fabs(da - db);
                        const double od =
                            std::fabs((double)a[ia].off - b[ib].off);
                        d_diff_sum += dd;
                        if (dd > d_diff_max) d_diff_max = dd;
                        off_x_sum += od;
                        if (od > off_x_max) off_x_max = od;
                    }
                    ++ia;
                    ++ib;
                } else if (a[ia].key < b[ib].key) {
                    ++ia;
                } else {
                    ++ib;
                }
            }
        };
        std::vector<OutRec> peer5, peer3;
        const int s5 =
            read_recs(report_dir + "/p2_outlier_keys_" + peer_tag + ".bin", peer5);
        const int s3 = read_recs(report_dir + "/p2_outlier_keys_" + peer_tag +
                                 "_t03.bin", peer3);
        auto st_str = [](int s) {
            if (s == 0) return std::string("ok");
            if (s == 1) return std::string("missing");
            if (s == 2) return std::string("stale");
            return std::string("bad");
        };
        peer_note = "对端=" + peer_tag + " ≥0.5文件:" + st_str(s5) +
                    " ≥0.3文件:" + st_str(s3);
        if (s5 == 0) {
            peer_total = peer5.size();
            xi(recs, peer5, n_common, /*track=*/true);
        }
        if (s3 == 0) {
            peer3_total = peer3.size();
            xi(recs03, peer3, n_common03, /*track=*/false);
        }
    }

    // ── Phase A 汇总行 ──
    auto to_s = [](uint64_t v) { return std::to_string(v); };
    rep.push_back("- Phase A: 批=" + std::to_string(n_batches) +
                  " 样本=" + std::to_string(n_samples) +
                  " 全体元素=" + to_s(total_elems) +
                  " 离群(≥0.5)=" + to_s(recs.size()) +
                  " 占比=" + fmt_f(out_rate) +
                  " worst_d=" + fmt_f(worst_d) +
                  "（batch=" + std::to_string(worst_bi) + " sample=" +
                  std::to_string(worst_s) + " flat=" + std::to_string(worst_flat) +
                  " on=" + fmt_f(worst_on) + " off=" + fmt_f(worst_off) + "）");
    rep.push_back("- 阈值阶梯: ≥0.2=" + to_s(n_ge02) + " ≥0.3=" + to_s(n_ge03) +
                  " ≥0.4=" + to_s(n_ge04) + " ≥0.5=" + to_s(recs.size()) +
                  "（全链尾部分布形状，跨后端重合灵敏度用 ≥0.3 键集）");
    rep.push_back("- 协议: OFF gpu=" + std::to_string(off_gpu_ops) + "/" +
                  std::to_string(ops_total * n_batches) + "（" + std::to_string(ops_total) +
                  "算子×" + std::to_string(n_batches) + "批累计）" +
                  " ON gpu=" + std::to_string(on_gpu_ops) +
                  "/" + std::to_string(ops_total * n_batches) + "（" + std::to_string(ops_total) +
                  "算子×" + std::to_string(n_batches) + "批累计）" +
                  " 终端 dtype OFF=" +
                  (off_term_gpu ? (off_dtype == gpu::GpuDType::fp16 ? "fp16" : "fp32")
                                : "cpu-fallback") +
                  " ON=" +
                  (on_term_gpu ? (on_dtype == gpu::GpuDType::fp16 ? "fp16" : "fp32")
                               : "cpu-fallback") +
                  " 失败批=" + std::to_string(fwd_fail) +
                  " 尺寸不符批=" + std::to_string(size_bad));
    rep.push_back("- 半格点: ON 非半格点=" + to_s(half_bad_on) + "/" +
                  to_s(total_elems) +
                  "（0 = ON 终端全为 fp16 存储落盘的正常形态）; OFF 1/16 抽样命中半格点=" +
                  to_s(half_match_off) + "/" + to_s((off_scan + 15) / 16));
    rep.push_back("- 排序自证: recs_sorted=" + std::string(recs_sorted ? "yes" : "NO"));

    rep.push_back("");
    rep.push_back("## 尺度×块 分布（离群数 / 人口（每样本） / 占比）");
    for (int s = 0; s < 3; ++s) {
        for (int b = 0; b < 2; ++b) {
            const uint64_t pop = pop_cnt[s][b] * static_cast<uint64_t>(n_samples);
            const double rate =
                pop ? static_cast<double>(out_cnt[s][b]) / static_cast<double>(pop) : 0.0;
            rep.push_back("[P2-OUT-BLOCK] seg=" + std::to_string(s) +
                          (s == 0 ? "(stride8)" : s == 1 ? "(stride16)" : "(stride32)") +
                          " block=" + (b ? "reg" : "cls") +
                          " out=" + std::to_string(out_cnt[s][b]) +
                          " pop=" + to_s(pop) + " rate=" + fmt_f(rate));
        }
    }

    // 通道集中度 top16
    {
        std::vector<std::pair<uint32_t, uint64_t>> chs(ch_hist.begin(), ch_hist.end());
        std::sort(chs.begin(), chs.end(),
                  [](const std::pair<uint32_t, uint64_t>& a,
                     const std::pair<uint32_t, uint64_t>& b) {
                      return a.second > b.second;
                  });
        rep.push_back("");
        rep.push_back("## 通道集中度 top16（key=seg*256+reg*128+ch）");
        const size_t nch = std::min<size_t>(16, chs.size());
        for (size_t i = 0; i < nch; ++i) {
            const uint32_t k = chs[i].first;
            rep.push_back("[P2-OUT-CH] seg=" + std::to_string(k / 256u) +
                          " block=" + ((k % 256u) / 128u ? "reg" : "cls") +
                          " ch=" + std::to_string(k % 128u) +
                          " out=" + std::to_string(chs[i].second));
        }
        rep.push_back("[P2-OUT-CH] 不同通道数=" + std::to_string(chs.size()));
    }

    // ≥0.3 离群的样本分布（跨后端样本级重合对照用）
    {
        rep.push_back("");
        rep.push_back("## 离群样本分布（≥0.3，gsample:count）");
        std::string line;
        for (const auto& kv : sample_hist03) {
            if (!line.empty()) line += " ";
            line += std::to_string(kv.first) + ":" + std::to_string(kv.second);
        }
        rep.push_back(line.empty() ? "(空)" : line);
    }

    // worst-16 列表（含解码）
    {
        std::vector<size_t> order(recs.size());
        for (size_t i = 0; i < recs.size(); ++i) order[i] = i;
        const size_t n_top = std::min<size_t>(16, recs.size());
        rep.push_back("");
        rep.push_back("## worst-16 离群（按 |diff|）");
        if (n_top > 0) {
            std::partial_sort(order.begin(), order.begin() + n_top, order.end(),
                              [&](size_t a, size_t b) {
                                  return std::fabs((double)recs[a].on - recs[a].off) >
                                         std::fabs((double)recs[b].on - recs[b].off);
                              });
            for (size_t i = 0; i < n_top; ++i) {
                const OutRec& r = recs[order[i]];
                const uint64_t gs = r.key / layout.total_per;
                const size_t flat = static_cast<size_t>(r.key % layout.total_per);
                const OutLoc loc = decode_flat(layout, meta, flat);
                rep.push_back("[P2-OUT-TOP] gsample=" + std::to_string(gs) +
                              " flat=" + std::to_string(flat) +
                              " seg=" + std::to_string(loc.seg) +
                              (loc.seg == 0 ? "(s8)" : loc.seg == 1 ? "(s16)" : "(s32)") +
                              " block=" + (loc.reg ? "reg" : "cls") +
                              " ch=" + std::to_string(loc.ch) +
                              " hw=(" + std::to_string(loc.h) + "," +
                              std::to_string(loc.w) + ")" +
                              " off=" + fmt_f(r.off) + " on=" + fmt_f(r.on) +
                              " d=" + fmt_f(std::fabs((double)r.on - r.off)));
            }
        } else {
            rep.push_back("(无离群)");
        }
    }

    rep.push_back("");
    rep.push_back("## 写端串道/双写签名（离群邻居检查）");
    rep.push_back("[P2-OUT-NEIGH] 方向检查数=" + to_s(neigh_dir) +
                  " 邻居同为离群=" + to_s(neigh_out_dir) +
                  " ON双写同值(OFF不同)=" + to_s(neigh_on_eq_offne) +
                  " 取值=邻居OFF半格点=" + to_s(crosstalk));

    rep.push_back("");
    rep.push_back("## 双后端键集重合");
    {
        std::string peer_line = "[P2-OUT-PEER] note=" + peer_note +
                                " | ≥0.5: 本端=" + to_s(recs.size()) +
                                " 交集=" + to_s(n_common);
        if (peer_total > 0) {
            const uint64_t uni = static_cast<uint64_t>(recs.size()) +
                                 static_cast<uint64_t>(peer_total) - n_common;
            peer_line += " 对端=" + to_s(peer_total) + " 并集=" + to_s(uni) +
                         " Jaccard=" +
                         fmt_f(uni ? (double)n_common / (double)uni : 0.0);
        }
        if (n_common > 0) {
            peer_line += " 交集上 |dA−dB| mean=" +
                         fmt_f(d_diff_sum / (double)n_common) +
                         " max=" + fmt_f(d_diff_max) +
                         " ; |OFF_A−OFF_B| mean=" +
                         fmt_f(off_x_sum / (double)n_common) +
                         " max=" + fmt_f(off_x_max);
        }
        rep.push_back(std::move(peer_line));
        std::string line03 = "[P2-OUT-PEER03] | ≥0.3: 本端=" + to_s(recs03.size()) +
                             " 交集=" + to_s(n_common03);
        if (peer3_total > 0) {
            const uint64_t uni = static_cast<uint64_t>(recs03.size()) +
                                 static_cast<uint64_t>(peer3_total) - n_common03;
            line03 += " 对端=" + to_s(peer3_total) + " 并集=" + to_s(uni) +
                      " Jaccard=" +
                      fmt_f(uni ? (double)n_common03 / (double)uni : 0.0);
        }
        rep.push_back(std::move(line03));
    }

    // ── 3) Phase B：最差离群批逐层链 ──
    rep.push_back("");
    rep.push_back("## Phase B 逐层放大链（最差离群所在批）");
    std::vector<std::string> verdicts;
    if (recs.empty()) {
        rep.push_back("(无 diff≥0.5 离群，跳过逐层链)");
    } else {
        std::vector<size_t> window(idx.begin() + worst_bi * kBatch,
                                   idx.begin() + std::min(idx.size(),
                                                          worst_bi * kBatch + kBatch));
        Tensor batch_4d;
        if (!build_batch_4d(ds, window, batch_4d)) {
            rep.push_back("Phase B 批重建失败");
            DEBUG_EXPECT_TRUE(false);
            return;
        }
        const size_t B2 = batch_4d.dim(0);

        std::vector<Tensor> off_caps, on_caps, ref_caps;
        bool ok_off = false, ok_on = false, ok_ref = false;
        {
            std::string lo;
            FwdStats so;
            ok_off = forward_rhi(*dag_off, batch_4d, false, lo, so);
            if (ok_off) off_caps = capture_outputs(*dag_off);
            dag_off->router.clear();
        }
        {
            std::string ln;
            FwdStats sn;
            ok_on = forward_rhi(*dag_on, batch_4d, true, ln, sn);
            if (ok_on) on_caps = capture_outputs(*dag_on);
            dag_on->router.clear();
        }
        {
            for (auto& opx : dag_off->operators)
                if (auto* gx = dynamic_cast<gpu::GpuOperator*>(opx.get()))
                    gx->set_compute_device(compute::compute_device::CPU);
            std::string lr;
            ok_ref = forward_cpu(*dag_off, batch_4d, lr);
            if (ok_ref) ref_caps = capture_outputs(*dag_off);
            for (auto& opx : dag_off->operators)
                if (auto* gx = dynamic_cast<gpu::GpuOperator*>(opx.get()))
                    gx->set_compute_device(compute::compute_device::RHI);
            dag_off->router.clear();
        }
        if (!ok_off || !ok_on || !ok_ref ||
            off_caps.size() != ops_total || on_caps.size() != ops_total ||
            ref_caps.size() != ops_total) {
            rep.push_back("Phase B 捕获失败 ok_off=" + std::string(ok_off ? "1" : "0") +
                          " ok_on=" + std::string(ok_on ? "1" : "0") +
                          " ok_ref=" + std::string(ok_ref ? "1" : "0") +
                          " caps=" + std::to_string(off_caps.size()) + "/" +
                          std::to_string(on_caps.size()) + "/" +
                          std::to_string(ref_caps.size()));
        } else {
            struct LStat {
                double mon = 0, mor = 0, mnr = 0, moff = 0, monv = 0;
                uint64_t cnt01 = 0;
                size_t am = 0;
                bool ok = false;
            };
            std::vector<LStat> ls(ops_total);
            for (size_t i = 0; i < ops_total; ++i) {
                const Tensor& A = off_caps[i];
                const Tensor& B = on_caps[i];
                const Tensor& C = ref_caps[i];
                LStat st;
                if (A.size() == 0 || A.size() != B.size() || A.size() != C.size()) {
                    rep.push_back("[P2-LAYER] i=" + std::to_string(i) + " " +
                                  dag_off->operator_names[i] +
                                  " CAPTURE-MISMATCH off=" + std::to_string(A.size()) +
                                  " on=" + std::to_string(B.size()) +
                                  " ref=" + std::to_string(C.size()));
                    ls[i] = st;
                    continue;
                }
                st.ok = true;
                for (size_t e = 0; e < A.size(); ++e) {
                    const float a = A.data()[e], b = B.data()[e], c = C.data()[e];
                    const double d1 = std::fabs((double)b - a);
                    if (d1 > st.mon) {
                        st.mon = d1;
                        st.am = e;
                    }
                    if (d1 >= 0.1) ++st.cnt01;
                    const double d2 = std::fabs((double)c - a);
                    if (d2 > st.mor) st.mor = d2;
                    const double d3 = std::fabs((double)b - c);
                    if (d3 > st.mnr) st.mnr = d3;
                    const double da = std::fabs((double)a);
                    if (da > st.moff) st.moff = da;
                    const double db = std::fabs((double)b);
                    if (db > st.monv) st.monv = db;
                }
                ls[i] = st;
            }
            double env = 1e-12;
            for (size_t i = 0; i < ops_total; ++i) {
                const LStat& st = ls[i];
                if (!st.ok) continue;
                // P2-c 适用域（2026-10-14，仅注释不改计算与输出）：amp=层 max|diff|/上游
                // 累计 max 是层间放大比模型，上游 max~O(1) 时有效；上游近零（首层 env=1e-12
                // 兜底）时比值失效只作相对排序参考，判读只看 max|ON−OFF| 绝对量级。
                const double amp = st.mon / std::max(env, 1e-12);
                std::string line =
                    "[P2-LAYER] i=" + std::to_string(i) + " " +
                    dag_off->operator_names[i] + " elems=" +
                    std::to_string(off_caps[i].size()) +
                    " max|ON−OFF|=" + fmt_f(st.mon) +
                    " argmax=" + std::to_string(st.am) +
                    " cnt≥0.1=" + std::to_string(st.cnt01) +
                    " max|OFF−REF|=" + fmt_f(st.mor) +
                    " max|ON−REF|=" + fmt_f(st.mnr) +
                    " max|OFF|=" + fmt_f(st.moff) +
                    " max|ON|=" + fmt_f(st.monv) +
                    " amp=" + fmt_f(amp);
                if (i + 1 == ops_total) {
                    const size_t gs = st.am / layout.total_per;
                    const size_t flat = st.am % layout.total_per;
                    if (B2 * layout.total_per == off_caps[i].size()) {
                        const OutLoc loc = decode_flat(layout, meta, flat);
                        line += " [终端样本" + std::to_string(gs) + " seg=" +
                                std::to_string(loc.seg) +
                                (loc.seg == 0 ? "(s8)" : loc.seg == 1 ? "(s16)"
                                                                      : "(s32)") +
                                " block=" + (loc.reg ? "reg" : "cls") +
                                " ch=" + std::to_string(loc.ch) + "]";
                    }
                }
                rep.push_back(std::move(line));
                env = std::max(env, st.mon);
            }

            // 跳变层：amp 最大者（层 max≥0.05 的绝对地板，避开噪声放大）
            size_t jump_idx = static_cast<size_t>(-1);
            {
                double best_amp = 0.0;
                double env2 = 1e-12;
                for (size_t i = 1; i < ops_total; ++i) {
                    if (ls[i].ok) {
                        const double amp = ls[i].mon / std::max(env2, 1e-12);
                        if (ls[i].mon >= 0.05 && amp > best_amp) {
                            best_amp = amp;
                            jump_idx = i;
                        }
                        env2 = std::max(env2, ls[i].mon);
                    }
                }
                if (jump_idx == static_cast<size_t>(-1)) jump_idx = ops_total - 1;
                rep.push_back("[P2-LAYER-JUMP] idx=" + std::to_string(jump_idx) +
                              " " + dag_off->operator_names[jump_idx]);
            }

            // ── Phase C 分解 ──
            auto decompose = [&](size_t L, Tensor* keep_ri, Tensor* keep_ro) {
                if (L >= ops_total || !ls[L].ok) return;
                const std::string& nm = dag_off->operator_names[L];
                rep.push_back("[P2-DECOMP] layer#" + std::to_string(L) + " " + nm + " …");
                auto deps = nnrt::DAGBuilder::get_dependencies(nm, dag_off->connections);
                std::vector<Tensor> in_on, in_off;
                if (deps.empty()) {
                    // 源算子：ON 臂链路入口上传按 active_dtype=fp16（gpu_operator.h
                    // run_gpu_forward :76-79）⇒ 复放 ON 输入 = 输入 half 量化（RNE）
                    in_off.push_back(batch_4d);
                    Tensor q(batch_4d.shape());
                    for (size_t e = 0; e < batch_4d.size(); ++e)
                        q.data()[e] = half_rt(batch_4d.data()[e]);
                    in_on.push_back(std::move(q));
                } else {
                    for (const auto& d : deps) {
                        const size_t di = op_index_of(*dag_off, d);
                        if (di == static_cast<size_t>(-1) || di >= off_caps.size() ||
                            on_caps[di].size() == 0) {
                            rep.push_back("[P2-DECOMP] 缺依赖捕获 " + d + "，跳过");
                            return;
                        }
                        in_on.push_back(on_caps[di]);
                        in_off.push_back(off_caps[di]);
                    }
                }
                // CPU-fp32 复放（设备切 CPU，口径同 gate 的参考前向）
                for (auto& opx : dag_off->operators)
                    if (auto* gx = dynamic_cast<gpu::GpuOperator*>(opx.get()))
                        gx->set_compute_device(compute::compute_device::CPU);
                auto replay = [&](const std::vector<Tensor>& ins) -> Tensor {
                    auto& op = *dag_off->operators[L];
                    if (ins.size() > 1) {
                        auto r = op.forward_multi(ins);
                        return r.ok() ? r.value() : Tensor();
                    }
                    auto r = op.forward(ins.front());
                    return r.ok() ? r.value() : Tensor();
                };
                const Tensor ro = replay(in_off);
                const Tensor ri = replay(in_on);
                for (auto& opx : dag_off->operators)
                    if (auto* gx = dynamic_cast<gpu::GpuOperator*>(opx.get()))
                        gx->set_compute_device(compute::compute_device::RHI);
                const Tensor& O = off_caps[L];
                const Tensor& N = on_caps[L];
                if (ro.size() != O.size() || ri.size() != O.size()) {
                    rep.push_back("[P2-DECOMP] 复放失败/尺寸不符 ro=" +
                                  std::to_string(ro.size()) + " ri=" +
                                  std::to_string(ri.size()) + " O=" +
                                  std::to_string(O.size()));
                    return;
                }
                // 输入差 d_in
                double d_in = 0.0;
                if (deps.empty()) {
                    for (size_t e = 0; e < batch_4d.size(); ++e) {
                        const float v = batch_4d.data()[e];
                        const double q = std::fabs((double)half_rt(v) - v);
                        if (q > d_in) d_in = q;
                    }
                } else {
                    for (size_t j = 0; j < in_on.size(); ++j) {
                        const Tensor& a = in_off[j];
                        const Tensor& b = in_on[j];
                        const size_t n = std::min(a.size(), b.size());
                        for (size_t e = 0; e < n; ++e) {
                            const double q = std::fabs((double)b.data()[e] - a.data()[e]);
                            if (q > d_in) d_in = q;
                        }
                    }
                }
                double mon = 0, err_fid = 0, err_in = 0, err_self = 0;
                size_t am = 0;
                for (size_t e = 0; e < O.size(); ++e) {
                    const float o = O.data()[e], n = N.data()[e];
                    const float roi = ro.data()[e], rii = ri.data()[e];
                    const double d1 = std::fabs((double)n - o);
                    if (d1 > mon) {
                        mon = d1;
                        am = e;
                    }
                    const double d2 = std::fabs((double)roi - o);
                    if (d2 > err_fid) err_fid = d2;
                    const double d3 = std::fabs((double)rii - roi);
                    if (d3 > err_in) err_in = d3;
                    const double d4 = std::fabs((double)n - rii);
                    if (d4 > err_self) err_self = d4;
                }
                const double maxN = ls[L].monv;
                const double ulp16 =
                    maxN > 0 ? std::ldexp(1.0, std::ilogb(maxN) - 10) : 0.0;
                const bool self_dom =
                    (err_self >= 0.5 * mon) &&
                    (err_self > std::max(4.0 * ulp16, 10.0 * err_fid));
                const bool in_dom = (err_in >= 0.6 * mon);
                const std::string v = self_dom ? "SELF-DOMINANT(本层自身 fp16 路径主导→疑点)"
                                       : in_dom ? "INPUTxGAIN(输入差×增益=链放大)"
                                                : "MIXED(见数值)";
                verdicts.push_back(nm + ":" + v);
                rep.push_back("[P2-DECOMP] layer#" + std::to_string(L) + " " + nm +
                              " d_in=" + fmt_f(d_in) +
                              " err_input(输入差经fp32映射)=" + fmt_f(err_in) +
                              " err_self(本层自身)=" + fmt_f(err_self) +
                              " err_fid(CPU复放保真)=" + fmt_f(err_fid) +
                              " max|ON−OFF|=" + fmt_f(mon) +
                              " ulp16(max|ON|)=" + fmt_f(ulp16) +
                              " self/ulp=" + fmt_f(ulp16 > 0 ? err_self / ulp16 : 0.0) +
                              " verdict=" + v +
                              (deps.empty() ? "（源算子：ON 复放输入=输入 fp16 量化（链路入口上传口径），err_in 含输入量化、err_self=权重量化+存储/内核）"
                                            : ""));
                // 层内 argmax 元素级恒等分解
                if (am < O.size()) {
                    const double base_p = (double)ro.data()[am] - O.data()[am];
                    const double in_p = (double)ri.data()[am] - ro.data()[am];
                    const double self_p = (double)N.data()[am] - ri.data()[am];
                    const double sum_p = (double)N.data()[am] - O.data()[am];
                    rep.push_back("[P2-DECOMP-ELEM] layer#" + std::to_string(L) +
                                  " argmax=" + std::to_string(am) +
                                  " off=" + fmt_f(O.data()[am]) +
                                  " replay(OFF_in)=" + fmt_f(ro.data()[am]) +
                                  " replay(ON_in)=" + fmt_f(ri.data()[am]) +
                                  " on=" + fmt_f(N.data()[am]) +
                                  " base=" + fmt_f(base_p) +
                                  " input=" + fmt_f(in_p) +
                                  " self=" + fmt_f(self_p) +
                                  " sum=" + fmt_f(sum_p));
                }
                if (keep_ri) *keep_ri = ri;
                if (keep_ro) *keep_ro = ro;
            };

            Tensor term_ri, term_ro;
            const size_t term_i = ops_total - 1;
            for (size_t li = 0; li < ops_total; ++li) {
                decompose(li, li == term_i ? &term_ri : nullptr,
                          li == term_i ? &term_ro : nullptr);
            }
            const Tensor& T_o = off_caps[term_i];
            const Tensor& T_n = on_caps[term_i];
            if (T_o.size() == T_n.size() && T_o.size() > 0) {
                size_t te = 0;
                double ted = 0;
                for (size_t e = 0; e < T_o.size(); ++e) {
                    const double d = std::fabs((double)T_n.data()[e] - T_o.data()[e]);
                    if (d > ted) {
                        ted = d;
                        te = e;
                    }
                }
                const size_t gs = te / layout.total_per;
                const size_t flat = te % layout.total_per;
                const OutLoc loc = decode_flat(layout, meta, flat);
                std::string line =
                    "[P2-TERMINAL-WORST] 本批 argmax=" + std::to_string(te) +
                    " gsample=" + std::to_string(gs) + " flat=" +
                    std::to_string(flat) + " seg=" + std::to_string(loc.seg) +
                    (loc.seg == 0 ? "(s8)" : loc.seg == 1 ? "(s16)" : "(s32)") +
                    " block=" + (loc.reg ? "reg" : "cls") +
                    " ch=" + std::to_string(loc.ch) +
                    " hw=(" + std::to_string(loc.h) + "," + std::to_string(loc.w) + ")" +
                    " off=" + fmt_f(T_o.data()[te]) + " on=" + fmt_f(T_n.data()[te]) +
                    " d=" + fmt_f(ted);
                if (ref_caps[term_i].size() == T_o.size()) {
                    line += " ref=" + fmt_f(ref_caps[term_i].data()[te]);
                }
                rep.push_back(std::move(line));
                // Phase A worst 复现（本批即 worst_bi 批）
                const size_t pgi = worst_s * layout.total_per + worst_flat;
                if (pgi < T_o.size()) {
                    const double d_re =
                        std::fabs((double)T_n.data()[pgi] - T_o.data()[pgi]);
                    rep.push_back("[P2-REPRO] PhaseA worst(sample=" +
                                  std::to_string(worst_s) + ",flat=" +
                                  std::to_string(worst_flat) + ") d_A=" +
                                  fmt_f(worst_d) + " d_B=" + fmt_f(d_re));
                }
                if (term_ri.size() == T_o.size() && term_ro.size() == T_o.size()) {
                    const double base_p = (double)term_ro.data()[te] - T_o.data()[te];
                    const double in_p =
                        (double)term_ri.data()[te] - term_ro.data()[te];
                    const double self_p = (double)T_n.data()[te] - term_ri.data()[te];
                    const double sum_p = (double)T_n.data()[te] - T_o.data()[te];
                    rep.push_back("[P2-TERMINAL-ELEM-DECOMP] argmax=" +
                                  std::to_string(te) +
                                  " base=" + fmt_f(base_p) +
                                  " input=" + fmt_f(in_p) +
                                  " self=" + fmt_f(self_p) +
                                  " sum=" + fmt_f(sum_p) +
                                  "（base+input+self≡on−off）");
                }
            }
        }
    }

    // ── 落盘 + 全量打印 ──
    const std::string report_path = report_dir + "/p2_outlier_census_" +
                                    std::string(backend_tag) + ".md";
    {
        std::ofstream ofs(report_path, std::ios::binary);
        if (ofs.is_open()) {
            for (const auto& l : rep) ofs << l << "\n";
        } else {
            std::cout << "[P2-ATTRIB] 报告写盘失败: " << report_path << std::endl;
        }
    }
    for (const auto& l : rep) std::cout << l << std::endl;

    size_t n_self = 0, n_mix = 0, n_in = 0;
    std::string self_list;
    for (const auto& v : verdicts) {
        if (v.find("SELF-DOMINANT") != std::string::npos) {
            ++n_self;
            if (!self_list.empty()) self_list += ",";
            self_list += v;
        } else if (v.find("MIXED") != std::string::npos) {
            ++n_mix;
        } else {
            ++n_in;
        }
    }
    std::cout << "[P2-ATTRIB-VERDICT] backend=" << backend_tag
              << " outliers=" << recs.size() << "/" << total_elems
              << " rate=" << fmt_f(out_rate)
              << " half_bad_on=" << half_bad_on
              << " peer_common05=" << n_common
              << " peer_common03=" << n_common03
              << " decomp_total=" << verdicts.size()
              << " INPUTxGAIN=" << n_in << " MIXED=" << n_mix
              << " SELF_DOMINANT=" << n_self
              << (n_self ? " [" + self_list + "]" : std::string(" (none)"))
              << " report=" << report_path << std::endl;

    // 协议自证断言（非包络：k_dot_eps 断言不在本探针范围，既有断言零改动）
    DEBUG_EXPECT_TRUE(size_bad == 0);
    DEBUG_EXPECT_TRUE(fwd_fail == 0);
    DEBUG_EXPECT_TRUE(on_term_gpu && on_dtype == gpu::GpuDType::fp16);
    DEBUG_EXPECT_TRUE(off_term_gpu && off_dtype == gpu::GpuDType::fp32);
    DEBUG_EXPECT_TRUE(half_bad_on == 0);   // ON 终端全半格点=fp16 落盘正常形态
    DEBUG_EXPECT_TRUE(recs_sorted);
}

} // namespace

DEBUG_TEST_F(p2_gate_fixture, real_dataset_buckets_gl) {
    compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    run_p2_gate("gl");
}

DEBUG_TEST_F(p2_gate_fixture, real_dataset_buckets_dx12) {
    compute::compute_context::instance().initialize(rhi::backend_type::directx12);
    run_p2_gate("dx12");
}

// G-2.5 离群归因（diff≥0.5 深挖；只读取证，与门用例同文件同协议）
DEBUG_TEST_F(p2_gate_fixture, outlier_attrib_gl) {
    compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    run_outlier_attrib("gl");
}

DEBUG_TEST_F(p2_gate_fixture, outlier_attrib_dx12) {
    compute::compute_context::instance().initialize(rhi::backend_type::directx12);
    run_outlier_attrib("dx12");
}

int main(int argc, char** argv) {
    // 数据集选择须在 debug::test::init 之前（init 会整理参数表）
    if (argc >= 2 && std::string(argv[1]) == "zhizhi") g_ds_kind = DsKind::zhizhi;
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
