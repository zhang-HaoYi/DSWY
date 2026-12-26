// trainer.cpp - T3 生产训练器实现：装配管线 + A/B/C 段批循环 + 验证 + 检查点
//
// 本文件的实现口径与出处见 trainer.h 的文件头；这里只记实现层面的三个要点：
// 1) 图输入形状声明：v3 JSON 前端不携带形状（lower_network_config 只建 value 名/类型），
//    而 TrainSession 的输入校验与 plan.memory 的静态槽规划要用输入形状，故训练器在
//    lower_json_config 之后按数据集画布补声明输入形状 {1,3,img,img}。这是本类唯一改写
//    IR 的地方，属训练前提（不是图变换）。
// 2) 参数梯度由执行体原地累积：TrainSession 用 GradPolicy::accumulate
//    （见 train_session.h），算子 backward 的 add_grad_inplace 跨样本原地累加，
//    批末直接交 Optimizer::step。本类不再持有全参数梯度副本（已删除）。
// 3) 检查点二进制格式自描述（魔数 + 版本 + 优化器键 + 参数名/长度/数值 + 尾标），载入前
//    全量校验通过才应用，失败不留半恢复状态。
// 4) 节拍是单次前向（R1 2026-12-12）：每样本一次 forward 同时喂出 loss 与 dPred，
//    两遍协议与 C 段重新前向都已删除（理由见 loss_bridge.h 文件头）。

#include "AI/neural_network/v3/train/trainer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <random>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "AI/neural_network/core/cpu_dispatch.h"
#include "AI/neural_network/data/detect_dataset.h"
#include "AI/neural_network/data/dswy_dataset.h"
#include "AI/neural_network/loss/yolov8_loss.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/json/frontend_json.h"
#include "AI/neural_network/v3/frontend/onnx/export_ir.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/train/train_profile.h"
#include "message/print.hpp"
#include "rhi/device.h"
#include "rhi/fp16_env.h"
// T4 批次预览：复用 data::batch_visualizer 绘制（与 v1 DAGTrainer 同一实现，不新写
// 绘图）。无 OpenCV 构建下只保留触发计数与日志，绘制/窗口段整段被宏门控剔除。
#ifdef USE_OPENCV
#include <opencv2/highgui.hpp>
#include "AI/neural_network/data/batch_visualizer.h"
#endif

namespace AI::neural_network::v3::train {

namespace {

// pose 训练的默认 loss scale 初值（autocast 开启 + 未显式给合法 scale 时）。默认 2^16
// 与 kpt 权重（pose=12）及反解码 2*stride 相乘后会超出 fp16 上限（65504），GradScaler
// 丢步；取 4 使最坏 x/y 输出梯度 12*4=48、反解码后 48*64=3072，经尾层/CBS 反向
// 逐层放大后仍在 fp16 安全区内。
constexpr float kPoseDefaultLossScaleInit = 4.0f;

// ── 小工具：错误消息统一「确定性前缀 + 说明」形态（与 T1/T2 同款） ──────────────
std::string err(const char* code, const std::string& what) {
    return std::string(code) + " " + what;
}

bool read_int(const std::map<std::string, std::any>& m, const std::string& key, int& out) {
    auto it = m.find(key);
    if (it == m.end()) return false;
    if (auto* p = std::any_cast<int>(&it->second)) {
        out = *p;
        return true;
    }
    if (auto* p = std::any_cast<std::int64_t>(&it->second)) {
        out = static_cast<int>(*p);
        return true;
    }
    if (auto* p = std::any_cast<double>(&it->second)) {
        out = static_cast<int>(*p);
        return true;
    }
    return false;
}

bool read_bool(const std::map<std::string, std::any>& m, const std::string& key,
               bool& out) {
    auto it = m.find(key);
    if (it == m.end()) return false;
    if (auto* p = std::any_cast<bool>(&it->second)) {
        out = *p;
        return true;
    }
    if (auto* p = std::any_cast<int>(&it->second)) {
        out = *p != 0;
        return true;
    }
    if (auto* p = std::any_cast<std::int64_t>(&it->second)) {
        out = *p != 0;
        return true;
    }
    return false;
}

bool read_int_list(const std::map<std::string, std::any>& m, const std::string& key,
                   std::vector<int>& out) {
    auto it = m.find(key);
    if (it == m.end()) return false;
    if (auto* p = std::any_cast<std::vector<int>>(&it->second)) {
        out = *p;
        return true;
    }
    if (auto* p = std::any_cast<std::vector<std::int64_t>>(&it->second)) {
        out.clear();
        out.reserve(p->size());
        for (std::int64_t v : *p) out.push_back(static_cast<int>(v));
        return true;
    }
    if (auto* p = std::any_cast<std::vector<double>>(&it->second)) {
        out.clear();
        out.reserve(p->size());
        for (double v : *p) out.push_back(static_cast<int>(v));
        return true;
    }
    return false;
}

// 配置 loss.params（std::any）→ 计划损失参数表（类型化 ParamValue）。类型不在白名单
// 的键被忽略（不猜值）；同名键由调用方已有 loss_params 覆盖。
void merge_config_loss_params(Params& out, const std::map<std::string, std::any>& in) {
    for (const auto& [k, a] : in) {
        if (auto* p = std::any_cast<int>(&a)) {
            out[k] = static_cast<std::int64_t>(*p);
        } else if (auto* p = std::any_cast<std::int64_t>(&a)) {
            out[k] = *p;
        } else if (auto* p = std::any_cast<double>(&a)) {
            out[k] = *p;
        } else if (auto* p = std::any_cast<float>(&a)) {
            out[k] = static_cast<double>(*p);
        } else if (auto* p = std::any_cast<bool>(&a)) {
            out[k] = *p;
        } else if (auto* p = std::any_cast<std::string>(&a)) {
            out[k] = *p;
        } else if (auto* p = std::any_cast<std::vector<int>>(&a)) {
            std::vector<std::int64_t> v;
            v.reserve(p->size());
            for (int x : *p) v.push_back(x);
            out[k] = std::move(v);
        } else if (auto* p = std::any_cast<std::vector<double>>(&a)) {
            out[k] = *p;
        }
    }
}

// num_classes 的三种状态（与 v1 dag_trainer 的 auto 判定同义：字符串 auto / 负整数 /
// 负浮点；本类把缺键也按 auto 处理，因为 detect_head 的注册表契约要求该键，缺键时由
// 数据集类别数解析是唯一确定性来源）
enum class NcState { fixed, auto_resolve, invalid };

NcState read_nc_state(const std::map<std::string, std::any>& m, int& nc) {
    auto it = m.find("num_classes");
    if (it == m.end()) return NcState::auto_resolve;
    if (auto* p = std::any_cast<int>(&it->second)) {
        if (*p == -1) return NcState::auto_resolve;
        if (*p > 0) {
            nc = *p;
            return NcState::fixed;
        }
        return NcState::invalid;
    }
    if (auto* p = std::any_cast<std::int64_t>(&it->second)) {
        if (*p == -1) return NcState::auto_resolve;
        if (*p > 0) {
            nc = static_cast<int>(*p);
            return NcState::fixed;
        }
        return NcState::invalid;
    }
    if (auto* p = std::any_cast<double>(&it->second)) {
        if (*p < 0.0) return NcState::auto_resolve;
        if (*p > 0.0) {
            nc = static_cast<int>(*p);
            return NcState::fixed;
        }
        return NcState::invalid;
    }
    if (auto* p = std::any_cast<std::string>(&it->second)) {
        if (*p == "auto") return NcState::auto_resolve;
        return NcState::invalid;
    }
    return NcState::invalid;
}

// 优化器/调度器键 → 枚举（键集合与 v1 dag_trainer 的 resolve_optimizer_kind /
// resolve_lr_kind 逐字一致：未识别的键落到缺省值，不报错）
training::OptimizerKind resolve_optimizer_kind(const std::string& name) {
    if (name == "adam") return training::OptimizerKind::Adam;
    if (name == "adamw") return training::OptimizerKind::AdamW;
    return training::OptimizerKind::SGD;
}

training::LRSchedulerKind resolve_lr_kind(const std::string& name) {
    if (name == "cosine") return training::LRSchedulerKind::Cosine;
    if (name == "step") return training::LRSchedulerKind::Step;
    if (name == "exponential") return training::LRSchedulerKind::Exponential;
    return training::LRSchedulerKind::None;
}

const char* optimizer_kind_name(training::OptimizerKind k) {
    switch (k) {
        case training::OptimizerKind::Adam: return "adam";
        case training::OptimizerKind::AdamW: return "adamw";
        case training::OptimizerKind::SGD: return "sgd";
    }
    return "sgd";
}

// 检查点魔数与版本（尾标用于识别写残的文件）
constexpr char kMagic[8] = {'V', '3', 'T', 'R', 'C', 'K', 'P', 'T'};
constexpr std::uint32_t kVersion = 1;
constexpr std::uint32_t kEndMark = 0x5643454Eu;  // "VCEN"
constexpr std::uint32_t kFlagStateful = 1u;
// bit1：检查点不含 v1 分配器状态机（当前恒定置位，如实标注「位精确续训不受支持」）
constexpr std::uint32_t kFlagLossStateMissing = 2u;

// 位精确续训的能力边界说明（保存/载入共用同一份字面量，避免两处口径漂移）
const char* const kExactResumeMissing =
    "位精确续训不支持：检查点只含参数张量、优化器步数与学习率；缺失的有状态部分为 "
    "(1) v1 Yolov8Loss 的 CQGLW-TAA 分配器状态机（ema / last_neg_max / q_ema / q_align），"
    "(2) 有状态优化器的动量缓冲 / 一阶二阶矩 / 时间步。v1 的 Yolov8Loss 与 "
    "training::Optimizer 都没有这两组状态的序列化接口，故参数恢复后继续训练的损失"
    "序列无法与直跑逐位一致。需要参数级恢复请用 load_checkpoint(path) 不带 exact_resume。";

// 验证期评估口径守卫：与 v1 evaluate_loss 的 set_eval_mode(true)/false 成对。
// F2（D6）：v1 的 evaluate_loss 除切损失 eval 门，还把前向置 eval（整表 set_training(false)、
// 用 running 统计）。v3 在此之前只切了损失侧，前向算子仍是训练态（F1 之后确实如此）⇒
// val 的 BN 会用 val 样本的 batch 统计并写 running，污染训练统计、且下一轮训练态需要复原。
// 故本守卫进入时把计划的前向算子置 eval，析构时恢复训练态：任何早退（continue 以外的
// 所有返回路径）都复原，且复原与 F1 的计划语义（train 计划 ⇒ 训练态）一致。
struct EvalModeGuard {
    ::AI::neural_network::loss::Yolov8Loss* loss = nullptr;
    const TrainPlan* plan = nullptr;
    // 进入：损失 eval 门 + 前向算子 eval 态（BN 用 running 统计，不更新）
    void enter_eval(const TrainPlan& p, ::AI::neural_network::loss::Yolov8Loss* l) {
        loss = l;
        if (loss != nullptr) loss->set_eval_mode(true);
        plan = &p;
        for (auto& op : p.plan.operators) {
            if (op) op->set_training(false);
        }
    }
    ~EvalModeGuard() { restore(); }
    // 退出：前向算子恢复训练态 + 损失恢复训练门（先算子后损失，顺序无关，二者独立）
    void restore() {
        if (plan != nullptr) {
            for (auto& op : plan->plan.operators) {
                if (op) op->set_training(true);
            }
            plan = nullptr;
        }
        if (loss != nullptr) {
            loss->set_eval_mode(false);
            loss = nullptr;
        }
    }
};

}  // namespace

// ==============================================================================
// 训练/验证日志显示辅助（T5；纯显示，不触碰训练数值）
// ==============================================================================

namespace trainlog {

LossBreakdown parse_loss_window(const std::string& text) {
    LossBreakdown out;
    auto parse_field = [&text](const char* key, float& dst) -> bool {
        const std::string k(key);
        const std::size_t pos = text.find(k);
        if (pos == std::string::npos) return false;
        const char* begin = text.c_str() + pos + k.size();
        char* end = nullptr;
        const float v = std::strtof(begin, &end);
        if (end == begin) return false;  // 缺值/非数字 ⇒ 确定退化
        dst = v;
        return true;
    };
    float box = 0.0f;
    float cls = 0.0f;
    float dfl = 0.0f;
    if (!parse_field("box=", box) || !parse_field("cls=", cls) ||
        !parse_field("dfl=", dfl)) {
        return out;  // parsed=false，调用方显示 ?
    }
    out.box = box;
    out.cls = cls;
    out.dfl = dfl;
    out.parsed = true;
    return out;
}

std::string progress_bar(std::size_t done, std::size_t total, int width) {
    if (width <= 0) return std::string();
    if (total == 0) return std::string(static_cast<std::size_t>(width), '-');
    const std::size_t w = static_cast<std::size_t>(width);
    std::size_t filled = (done >= total) ? w : (done * w) / total;
    if (filled > w) filled = w;
    return std::string(filled, '#') + std::string(w - filled, '-');
}

std::string format_duration(double seconds) {
    if (!(seconds > 0.0) || !std::isfinite(seconds)) seconds = 0.0;
    const long long total = static_cast<long long>(seconds);
    const long long minutes = total / 60;
    const long long secs = total % 60;
    std::ostringstream oss;
    oss << std::setfill('0') << std::setw(2) << minutes << ':' << std::setw(2) << secs;
    return oss.str();
}

std::string format_epoch_header() {
    // 与 YOLOv8 Python 训练输出形制接近（列头固定一行），按本库 print 行日志输出
    return "[trainer] Epoch  GPU_mem  box_loss  cls_loss  dfl_loss  Instances  Size";
}

std::string format_batch_line(const BatchLine& line) {
    std::ostringstream oss;
    oss << "[trainer] " << line.epoch << '/' << line.epochs << "  " << line.gpu_mem << "  ";
    if (line.has_loss) {
        oss << std::fixed << std::setprecision(3) << line.box << "  " << line.cls << "  "
            << line.dfl;
    } else {
        oss << "?  ?  ?";  // 损失窗口缺失/解析失败：确定退化，不伪造数值
    }
    oss << "  " << line.instances << "  " << line.img_size << ": ";
    const int pct =
        (line.total > 0)
            ? static_cast<int>((line.done * 100) / line.total)
            : 0;
    const double sec_per_it =
        (line.done > 0) ? line.elapsed_seconds / static_cast<double>(line.done) : 0.0;
    const std::size_t left = (line.total > line.done) ? (line.total - line.done) : 0;
    const double remaining = sec_per_it * static_cast<double>(left);
    oss << pct << "%|" << progress_bar(line.done, line.total) << "| " << line.done << '/'
        << line.total << " [" << format_duration(line.elapsed_seconds) << "<"
        << format_duration(remaining) << ", " << std::fixed << std::setprecision(2) << sec_per_it
        << "s/it]";
    return oss.str();
}

}  // namespace trainlog

namespace {

// GPU_mem 列：真实读取 compute_context::query_vram 的 used_bytes（GiB），按实际后端
// （DX12/GL/VK 各自由 query_vram 分派）取值；CPU 或查询不可用显示 "---"，不编造。
// 只在日志开启且 log_every>0 的批行里调用。
std::string gpu_mem_text(compute::compute_device device) {
    if (device == compute::compute_device::CPU) return "---";
    compute::compute_context::vram_info vi;
    if (compute::compute_context::instance().query_vram(vi) && vi.total_bytes > 0) {
        const double gb =
            static_cast<double>(vi.used_bytes) / (1024.0 * 1024.0 * 1024.0);
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(1) << gb << 'G';
        return oss.str();
    }
    return "---";
}

}  // namespace

// ==============================================================================
// 构造与装配
// ==============================================================================

Trainer::Trainer(const NetworkConfig& net, ::AI::neural_network::data::Dataset& ds,
                 const TrainerOptions& opts)
    : train_ds_(&ds), cfg_(opts.train), opts_(opts) {
    init(net);
}

Trainer::Trainer(const NetworkConfig& net, ::AI::neural_network::data::Dataset& train_ds,
                 ::AI::neural_network::data::Dataset& val_ds, const TrainerOptions& opts)
    : train_ds_(&train_ds), val_ds_(&val_ds), cfg_(opts.train), opts_(opts) {
    init(net);
}

mylib::result<std::unique_ptr<Trainer>> Trainer::create(
    const NetworkConfig& net, ::AI::neural_network::data::Dataset& ds,
    const TrainOptions& train, const TrainerOptions& opts) {
    TrainerOptions o = opts;
    o.train = train;
    auto tr = std::make_unique<Trainer>(net, ds, o);
    if (!tr->valid()) {
        return mylib::result<std::unique_ptr<Trainer>>::failure(
            mylib::error_code::invalid_argument, tr->error());
    }
    return mylib::result<std::unique_ptr<Trainer>>::success(std::move(tr));
}

void Trainer::fail(const char* code, const std::string& what) {
    if (!error_.empty()) return;
    code_ = code;
    error_ = err(code, what);
}

bool Trainer::optimizer_stateful() const noexcept {
    const training::OptimizerKind k = resolve_optimizer_kind(cfg_.optimizer);
    if (k != training::OptimizerKind::SGD) return true;
    return cfg_.momentum > 0.0f;
}

const run::TrainGpuStats& Trainer::gpu_stats() const noexcept {
    static const run::TrainGpuStats kEmpty{};
    return session_ ? session_->gpu_stats() : kEmpty;
}

void Trainer::init(const NetworkConfig& net) {
    // T8-7：v3 训练入口使能库的运行时 CPU 能力自动分派。init 幂等，同时设置
    // aligned_allocator 的全局对齐值，必须在任何张量分配之前执行；v1 由
    // RuntimeScheduler::init 初始化，v3 此前没有入口调用它，GEMM 只能落 NAIVE。
    core::CPUDispatch::instance().init();
    // T4 批次预览触发门：从配置装载一次；关态（visualize=false 或 visualize_every<=0）
    // 下批循环每次 tick 只读两个字段即短路，不拷贝、不绘制、不调窗口。
    preview_gate_.enabled = cfg_.visualize;
    preview_gate_.every = cfg_.visualize_every;
    // ── 1) 训练配置校验（全部确定性拒绝，不静默兜底）────────────────────────────
    if (cfg_.epochs < 0) {
        fail(kErrTrainerConfig, "epochs 不能为负（" + std::to_string(cfg_.epochs) + "）");
        return;
    }
    if (cfg_.batch_size == 0) {
        fail(kErrTrainerConfig, "batch_size 不能为 0");
        return;
    }
    if (cfg_.lr < 0.0f) {
        fail(kErrTrainerConfig, "learning_rate 不能为负");
        return;
    }
    if (cfg_.max_grad_norm < 0.0f) {
        fail(kErrTrainerConfig, "max_grad_norm 不能为负（0 = 关闭裁剪）");
        return;
    }
    // 计算设备：T8 一期起支持 RHI（DX12）。非 CPU 时的设备建立、逐节点路由与证据行
    // 全部在 TrainSession::set_device 里做（失败给确定性错误码 V3TR1028，不回退当 GPU）。
    // 这里只拒绝枚举之外的值（当前枚举只有 CPU/RHI，故只需防「不是 CPU 也不是 RHI」）。
    if (cfg_.device != compute::compute_device::CPU &&
        cfg_.device != compute::compute_device::RHI) {
        fail(kErrTrainerConfig, "训练计算设备非法（只支持 CPU 与 RHI）");
        return;
    }
    if (train_ds_ == nullptr) {
        fail(kErrTrainerConfig, "训练集为空指针");
        return;
    }
    if (train_ds_->size() == 0) {
        fail(kErrTrainerConfig, "训练集为空");
        return;
    }

    // ── 2) 画布边长（LossBridge 的 scale_sizes 与输入声明共用同一来源）──────────
    img_size_ = (opts_.img_size > 0) ? opts_.img_size
                                     : static_cast<int>(net.dataset.img_size);
    if (img_size_ <= 0) {
        fail(kErrTrainerConfig,
             "训练画布边长无法解析（opts.img_size 与 net.dataset.img_size 均非正）");
        return;
    }

    // ── 3) detect_head 与 det 布局键（nc / reg_max / branch_depth / strides）─────
    // 只改副本：auto 的类别数解析后写回副本，调用方的 NetworkConfig 不被改写
    NetworkConfig resolved = net;
    OperatorConfig* head = nullptr;
    OperatorConfig* pose_head = nullptr;
    for (auto& op : resolved.operators) {
        if (op.type == "detect_head" && head == nullptr) head = &op;
        if (op.type == "pose_head" && pose_head == nullptr) pose_head = &op;
    }
    if (head == nullptr) {
        fail(kErrTrainerGraph, "NetworkConfig 无 detect_head 算子，无法派生 det 训练任务");
        return;
    }
    if (head->name.empty()) {
        fail(kErrTrainerGraph, "detect_head 算子缺名字（IR 需要节点名作为任务分支节点）");
        return;
    }
    int reg_max = 0;
    if (!read_int(head->params, "reg_max", reg_max) || reg_max <= 0) {
        fail(kErrTrainerGraph, "detect_head 的 reg_max 缺失或非正");
        return;
    }
    int branch_depth = 1;
    if (!read_int(head->params, "branch_depth", branch_depth) || branch_depth < 1) {
        branch_depth = 1;
    }
    std::vector<int> in_channels;
    if (!read_int_list(head->params, "in_channels_list", in_channels) ||
        in_channels.size() != 3) {
        fail(kErrTrainerGraph, "detect_head 的 in_channels_list 缺失或不是三尺度（3 项）");
        return;
    }
    for (int c : in_channels) {
        if (c <= 0) {
            fail(kErrTrainerGraph, "detect_head 的 in_channels_list 必须全为正");
            return;
        }
    }
    std::vector<int> strides;
    if (!read_int_list(head->params, "strides", strides) || strides.size() != 3) {
        strides = {8, 16, 32};  // 与 detect_head 契约的缺省三尺度一致
    }
    for (int s : strides) {
        if (s <= 0) {
            fail(kErrTrainerGraph, "detect_head 的 strides 必须全为正");
            return;
        }
        if (img_size_ % s != 0) {
            fail(kErrTrainerGraph,
                 "训练画布 " + std::to_string(img_size_) + " 不能被 stride " +
                     std::to_string(s) + " 整除，无法派生三档网格");
            return;
        }
    }

    int nc = 0;
    const NcState nc_state = read_nc_state(head->params, nc);
    if (nc_state == NcState::invalid) {
        fail(kErrTrainerGraph,
             "detect_head 的 num_classes 非法（只接受正整数、-1 或 auto，其他值需先修正配置）");
        return;
    }
    if (nc_state == NcState::auto_resolve) {
        // auto 不许留在配置里：必须先解析成真实类别数，解析不出来就确定性拒绝
        if (!train_ds_->class_names().empty()) {
            nc = static_cast<int>(train_ds_->class_names().size());
        } else if (auto* det = dynamic_cast<::AI::neural_network::data::DetectDataset*>(
                       train_ds_)) {
            nc = det->num_classes();
        }
        if (nc <= 0) {
            fail(kErrTrainerGraph,
                 "num_classes 为 auto 但无法从数据集解析类别数（class_names 为空且数据集"
                 "不是 DetectDataset 或类别数为 0）");
            return;
        }
        if (cfg_.log) {
            print(MES::_inf, "[trainer] num_classes auto -> {} (从数据集类别解析)", nc);
        }
    }
    head->params["num_classes"] = nc;

    num_classes_ = nc;
    reg_max_ = reg_max;
    strides_ = strides;
    class_names_ = train_ds_->class_names();

    // ── 3.5) pose_head 事实与 DSWY 元数据（T2：det+kpt 双任务）──────────────────
    // 结构事实（kpt_channels / kpt_shape / strides / branch_depth / decode_folded）取自
    // IR 的 pose_head 算子参数；物种与类别映射取自 DSWY 数据集元数据（protected 与
    // keypoint_slot_by_category）。两者互不覆盖：图声明 kpt_channels 必须等于 3*kpt_shape[0]，
    // head spec 派生通道必须等于图声明（V3T1007，由 apply_task_head_specs 把关）。
    bool pose_active = false;
    int pose_k = 0;
    int pose_kpt_channels = 0;
    std::vector<int> pose_strides;
    int pose_branch_depth = 1;
    std::vector<SpeciesKpt> pose_species;
    std::vector<std::int64_t> pose_class_species;
    if (pose_head != nullptr) {
        if (pose_head->name.empty()) {
            fail(kErrTrainerGraph, "pose_head 算子缺名字（IR 需要节点名作为任务分支节点）");
            return;
        }
        std::vector<int> pose_kpt_shape;
        if (!read_int_list(pose_head->params, "kpt_shape", pose_kpt_shape) ||
            pose_kpt_shape.size() != 2 || pose_kpt_shape[0] < 1 || pose_kpt_shape[1] != 3) {
            fail(kErrTrainerGraph, "pose_head 的 kpt_shape 缺失或不是 [K,3]");
            return;
        }
        pose_k = pose_kpt_shape[0];
        if (!read_int(pose_head->params, "kpt_channels", pose_kpt_channels) ||
            pose_kpt_channels != 3 * pose_k) {
            fail(kErrTrainerGraph, "pose_head 的 kpt_channels 与 3*kpt_shape[0] 不互洽");
            return;
        }
        if (!read_int_list(pose_head->params, "strides", pose_strides) ||
            pose_strides.size() != 3) {
            pose_strides = {8, 16, 32};
        }
        for (int s : pose_strides) {
            if (s <= 0 || img_size_ % s != 0) {
                fail(kErrTrainerGraph,
                     "pose_head 的 strides 非法或训练画布 " + std::to_string(img_size_) +
                         " 不能被 stride " + std::to_string(s) + " 整除");
                return;
            }
        }
        if (!read_int(pose_head->params, "branch_depth", pose_branch_depth) ||
            pose_branch_depth < 1) {
            fail(kErrTrainerGraph, "pose_head 的 branch_depth 非法");
            return;
        }
        bool decode_folded = false;
        if (!read_bool(pose_head->params, "decode_folded", decode_folded) || !decode_folded) {
            fail(kErrTrainerGraph, "pose_head 的 decode_folded 必须为 true（输出已解码，损失不得二次解码）");
            return;
        }
        dswy_ = dynamic_cast<const ::AI::neural_network::data::DswyDataset*>(train_ds_);
        if (dswy_ == nullptr) {
            fail(kErrTrainerGraph,
                 "pose_head 训练需要 DswyDataset 提供 kpt_shape / protected / 槽位元数据"
                 "（当前数据集不是 DswyDataset）");
            return;
        }
        const ::AI::neural_network::data::DswyMeta& meta = dswy_->meta();
        if (static_cast<int>(meta.categories.size()) != nc) {
            fail(kErrTrainerGraph,
                 "DSWY 数据集类别元数据数 " + std::to_string(meta.categories.size()) +
                     " 与训练类别数 nc=" + std::to_string(nc) + " 不一致");
            return;
        }
        if (!meta.kpt_shape.empty()) {
            if (meta.kpt_shape.size() != 2 || meta.kpt_shape[1] != 3 ||
                meta.kpt_shape[0] != pose_k) {
                fail(kErrTrainerGraph,
                     "DSWY 数据集 info.kpt_shape 与 pose_head 图声明 [K,3] 不一致"
                     "（K=" + std::to_string(pose_k) + "）");
                return;
            }
        }
        // 物种：按 DSWY 槽位语义做稀疏分配——模型结构只有一个 K 点关键点张量
        // （kpt_shape=[K,3]，kpt_channels=3K），每个全局 slot 一个单点物种（slot=s），
        // 类别按元数据 keypoint_slot_by_category 指向自己的 slot（保护类/无槽位类 -1）。
        // 这样 class_kpt_offset/class_kpt_channels 让每个类只监督/解码自己的槽位，未
        // 占用 slot 保留为 padding（kpt_channels 仍为 3K）。
        pose_species.clear();
        for (int s = 0; s < pose_k; ++s) {
            SpeciesKpt sp;
            sp.name = "dswy_slot_" + std::to_string(s);
            sp.keypoints = 1;
            sp.crop = false;
            sp.slot = s;
            pose_species.push_back(std::move(sp));
        }
        pose_class_species.assign(static_cast<std::size_t>(nc), -1);
        for (int c = 0; c < nc; ++c) {
            const auto& cat = meta.categories[static_cast<std::size_t>(c)];
            if (cat.protected_flag) continue;
            if (cat.keypoint_slot < 0) {
                if (!cat.keypoints.empty()) {
                    fail(kErrTrainerGraph,
                         "DSWY 类别 " + std::to_string(c) + "（" + cat.name +
                             "）声明了所属关键点但 keypoint_slot_by_category 未给出槽位");
                    return;
                }
                continue;
            }
            if (cat.keypoint_slot >= pose_k) {
                fail(kErrTrainerGraph,
                     "DSWY 类别 " + std::to_string(c) + " 的槽位 " +
                         std::to_string(cat.keypoint_slot) + " 超出 pose_head K=" +
                         std::to_string(pose_k));
                return;
            }
            pose_class_species[static_cast<std::size_t>(c)] = cat.keypoint_slot;
        }
        pose_active = true;
        has_kpt_ = true;
        kpt_strides_ = pose_strides;
        kpt_points_ = pose_k;
        kpt_channels_ = pose_kpt_channels;
        // 验证集关键点目标必须按验证集自身元数据取（evaluate_val 用 vds 的索引）。独立
        // val_ds 不是 DswyDataset 时确定性拒绝，不静默用训练集元数据错配。
        if (val_ds_ != nullptr && val_ds_ != train_ds_ &&
            dynamic_cast<const ::AI::neural_network::data::DswyDataset*>(val_ds_) == nullptr) {
            fail(kErrTrainerConfig,
                 "pose 训练的独立验证集必须是 DswyDataset（关键点目标按 val 数据集元数据取）");
            return;
        }
    }

    // ── 4) 配置 → IR（复用 v1 JSON 语法解析 + v3 canonicalize）─────────────────
    frontend::FrontendDiagnostics diag;
    auto fr = frontend::lower_json_config(resolved, &diag);
    if (!fr.ok()) {
        fail(kErrTrainerGraph, "NetworkConfig→IR 失败（" + fr.message() + "）");
        return;
    }
    Ir ir = std::move(fr).value().ir;

    // ── 5) 声明 det 任务（head spec 由本类按 det 任务语义构造）─────────────────
    const Node* head_node = nullptr;
    for (const auto& n : ir.nodes) {
        if (n.op_key == "detect_head") {
            head_node = &n;
            break;
        }
    }
    if (head_node == nullptr) {
        fail(kErrTrainerGraph, "IR 中没有 detect_head 节点（lowering 未发射该节点）");
        return;
    }
    const auto out_it = head_node->outputs.find("output_00");
    if (out_it == head_node->outputs.end()) {
        fail(kErrTrainerGraph, "detect_head 节点无 output_00 端口声明");
        return;
    }
    const std::string det_value = out_it->second;
    if (std::find(ir.outputs.begin(), ir.outputs.end(), det_value) == ir.outputs.end()) {
        fail(kErrTrainerGraph, "detect_head 输出 " + det_value + " 不是图输出，无法作为损失输入");
        return;
    }

    HeadSpec spec;
    spec.kind = "det";
    spec.branch_node = head_node->name;
    spec.num_classes = nc;
    spec.reg_max = reg_max;
    spec.branch_depth = branch_depth;
    spec.strides.assign(strides.begin(), strides.end());
    spec.outputs = {det_value};
    // 草种表只为满足 head spec 的布局契约：det 任务不使用关键点通道，故每类一个
    // 作物型占位物种（crop=true、keypoints=0）且 class_species 逐类指向自己
    for (int c = 0; c < nc; ++c) {
        SpeciesKpt sp;
        sp.name = "class_" + std::to_string(c);
        sp.keypoints = 0;
        sp.crop = true;
        spec.species.push_back(std::move(sp));
        spec.class_species.push_back(c);
    }
    auto spec_params = head_spec_to_params(spec);
    if (!spec_params.ok()) {
        fail(kErrTrainerGraph, "det head spec 编码失败（" + spec_params.message() + "）");
        return;
    }
    Task det_task;
    det_task.name = "det";
    det_task.kind = "det";
    det_task.outputs = {det_value};
    det_task.head_spec = std::move(spec_params).value();
    det_task.loss = "det";  // 非空 = 该任务声明损失（compile_train 的入口条件）
    std::vector<Task> tasks;
    tasks.push_back(det_task);
    if (pose_active) {
        const Node* pose_node = nullptr;
        for (const auto& n : ir.nodes) {
            if (n.op_key == "pose_head") {
                pose_node = &n;
                break;
            }
        }
        if (pose_node == nullptr) {
            fail(kErrTrainerGraph, "IR 中没有 pose_head 节点（lowering 未发射该节点）");
            return;
        }
        const auto pose_out = pose_node->outputs.find("output_00");
        if (pose_out == pose_node->outputs.end()) {
            fail(kErrTrainerGraph, "pose_head 节点无 output_00 端口声明");
            return;
        }
        const std::string pose_value = pose_out->second;
        if (std::find(ir.outputs.begin(), ir.outputs.end(), pose_value) == ir.outputs.end()) {
            fail(kErrTrainerGraph, "pose_head 输出 " + pose_value + " 不是图输出，无法作为损失输入");
            return;
        }
        HeadSpec kspec;
        kspec.kind = "kpt";
        kspec.branch_node = pose_node->name;
        kspec.num_classes = nc;
        kspec.reg_max = reg_max;
        kspec.branch_depth = pose_branch_depth;
        kspec.strides.assign(pose_strides.begin(), pose_strides.end());
        kspec.species = pose_species;
        kspec.class_species = pose_class_species;
        kspec.embed_dim = 0;
        kspec.outputs = {pose_value};
        auto kspec_params = head_spec_to_params(kspec);
        if (!kspec_params.ok()) {
            fail(kErrTrainerGraph, "kpt head spec 编码失败（" + kspec_params.message() + "）");
            return;
        }
        Task kpt_task;
        kpt_task.name = "kpt";
        kpt_task.kind = "kpt";
        kpt_task.outputs = {pose_value};
        kpt_task.head_spec = std::move(kspec_params).value();
        kpt_task.loss = "kpt";
        tasks.push_back(kpt_task);
    }
    ir.tasks = std::move(tasks);
    auto applied = apply_task_head_specs(ir);
    if (!applied.ok()) {
        fail(kErrTrainerGraph, "任务 head spec 注入失败（" + applied.message() + "）");
        return;
    }

    // ── 6) 图输入形状声明（见文件头要点 1）────────────────────────────────────
    std::size_t input_count = 0;
    for (auto& v : ir.values) {
        if (v.kind != ValueKind::input) continue;
        ++input_count;
        v.shape = {1, 3, static_cast<std::int64_t>(img_size_),
                   static_cast<std::int64_t>(img_size_)};
    }
    if (input_count != 1) {
        fail(kErrTrainerGraph, "训练一期只支持单输入图（当前图输入个数 " +
                                   std::to_string(input_count) + "）");
        return;
    }

    // ── 7) train 计划 ─────────────────────────────────────────────────────────
    // 保留同一份结构 IR（含 head spec 与输入形状）供 save_onnx 派生产物结构：
    // 计划只保存执行面，不保留图结构；导出必须与训练计划同源，故在编译前留一份。
    export_ir_ = ir;
    // 两套注册表都由训练器保证就绪（都是幂等的）：v3 算子契约经 compile 注册；v1 内置
    // 组件（Yolov8Loss / CQGLW-TAA 分配器）经 LossRegistry 由损失桥取用。生产调用方
    // 不需要先做任何注册准备。
    ::AI::neural_network::ensure_built_in_registered();
    registry::Registry reg;
    compile::ensure_builtin_registered(reg);
    compile::CompileOptions copts;
    copts.variant = PlanVariant::train;
    // 计划直接收同一份 TrainOptions（不再逐字段抄到第二个结构）；损失参数表 =
    // 配置 loss.params（std::any → 类型化）+ 调用方显式给的 TrainOptions.loss_params
    // （后者覆盖前者）。head spec 内的 loss_* 键由 compile_train 按任务覆盖。
    TrainOptions lopts = cfg_;
    {
        Params merged_loss;
        merge_config_loss_params(merged_loss, resolved.loss.params);
        for (const auto& [k, v] : cfg_.loss_params) merged_loss[k] = v;
        lopts.loss_params = std::move(merged_loss);
    }
    auto plan_r = compile_train(ir, reg, copts, lopts);
    if (!plan_r.ok()) {
        fail(kErrTrainerPlan, "compile_train 失败（" + plan_r.message() + "）");
        return;
    }
    plan_ = std::make_unique<TrainPlan>(std::move(plan_r).value());
    if (plan_->forward_node_count == 0) {
        fail(kErrTrainerPlan, "train 计划无前向节点");
        return;
    }
    if (plan_->losses.empty()) {
        fail(kErrTrainerPlan, "train 计划无损失节点（任务声明未被消费）");
        return;
    }
    // det / kpt 输出名与下标以计划为权威（与任务声明逐字一致性由计划保证）
    const LossNodeSpec* det_loss = nullptr;
    const LossNodeSpec* kpt_loss = nullptr;
    for (const auto& ln : plan_->losses) {
        if (ln.spec.has_det() && det_loss == nullptr) det_loss = &ln;
        if (ln.spec.has_kpt() && kpt_loss == nullptr) kpt_loss = &ln;
    }
    if (det_loss == nullptr) {
        fail(kErrTrainerPlan, "train 计划没有 det 损失节点（det 任务声明未被消费）");
        return;
    }
    det_value_ = det_loss->pred_value;
    bool det_found = false;
    for (std::size_t i = 0; i < plan_->plan.outputs.size(); ++i) {
        if (plan_->plan.outputs[i] == det_value_) {
            det_output_index_ = i;
            det_found = true;
            break;
        }
    }
    if (!det_found) {
        fail(kErrTrainerPlan, "train 计划的输出表不含 det 输出 " + det_value_);
        return;
    }
    if (has_kpt_) {
        if (kpt_loss == nullptr) {
            fail(kErrTrainerPlan, "train 计划没有 kpt 损失节点（kpt 任务声明未被消费）");
            return;
        }
        kpt_value_ = kpt_loss->pred_value;
        bool kpt_found = false;
        for (std::size_t i = 0; i < plan_->plan.outputs.size(); ++i) {
            if (plan_->plan.outputs[i] == kpt_value_) {
                kpt_output_index_ = i;
                kpt_found = true;
                break;
            }
        }
        if (!kpt_found) {
            fail(kErrTrainerPlan, "train 计划的输出表不含 kpt 输出 " + kpt_value_);
            return;
        }
        kpt_spec_ = kpt_loss->spec;
        // vis 概率口径由 compile_train 依据 pose_head.decode_folded 写入计划节点参数并
        // 派生（Trainer 与 TrainRunner/直接消费 plan 的路径共用），本类不再本地改写。
        if (!kpt_spec_.kpt_vis_is_probability) {
            fail(kErrTrainerPlan,
                 "pose 训练的 kpt 损失未携带概率 vis 口径（kpt_vis_is_probability=false，"
                 "计划派生缺失）");
            return;
        }
        kpt_channels_ = kpt_spec_.kpt_channels();
        kpt_max_k_ = kpt_spec_.max_k;
        if (kpt_channels_ != 3 * kpt_points_) {
            fail(kErrTrainerPlan,
                 "kpt 损失通道数 " + std::to_string(kpt_channels_) + " 与 pose_head kpt_channels " +
                     std::to_string(3 * kpt_points_) + " 不一致");
            return;
        }
        kpt_scale_ws_.clear();
        kpt_scale_hs_.clear();
        kpt_anchors_ = 0;
        for (int s : kpt_strides_) {
            const int ws = img_size_ / s;
            const int hs = img_size_ / s;
            if (ws <= 0 || hs <= 0) {
                fail(kErrTrainerPlan, "kpt 尺度网格为 0（img_size=" + std::to_string(img_size_) +
                                          " stride=" + std::to_string(s) + "）");
                return;
            }
            kpt_scale_ws_.push_back(ws);
            kpt_scale_hs_.push_back(hs);
            kpt_anchors_ += static_cast<std::size_t>(ws) * static_cast<std::size_t>(hs);
        }
        // max_k 是类内最大关键点数（稀疏槽位口径每类 1 个点 => 1），不是图 K（K 是
        // 全局槽位数，kpt_channels=3K）。两者关系由 class_kpt_channels 校验。
        int max_class_pts = 0;
        for (std::int64_t ch : kpt_spec_.class_kpt_channels) {
            if (ch > 0) max_class_pts = std::max(max_class_pts, static_cast<int>(ch / 3));
        }
        if (kpt_max_k_ < 1 || kpt_max_k_ != max_class_pts) {
            fail(kErrTrainerPlan, "kpt 损失 max_k=" + std::to_string(kpt_max_k_) +
                                      " 与 class_kpt_channels 最大类内点数 " +
                                      std::to_string(max_class_pts) + " 不一致");
            return;
        }
    }
    cfg_.loss_params = std::move(lopts.loss_params);

    // ── 7.5) 混合精度（T13/T14）+ 动态 loss scale 配置 ───────────────────────
    // 库侧缺省 autocast=false ⇒ 不构造 scope、不钉路线、scaler enabled=false ⇒
    // 与改动前 fp32 路径逐位一致。CPU 下 autocast 仅告警 no-op（与 v1 同口径）。
    const bool autocast_gpu = cfg_.autocast && cfg_.device != compute::compute_device::CPU;
    if (cfg_.autocast && cfg_.device == compute::compute_device::CPU) {
        print(MES::_war, "[trainer] autocast 仅 GPU（DX12）路径生效，本设备 no-op");
    }
    if (autocast_gpu) {
        // 整 run 精度 scope：这里建立，覆盖后续 session set_device 的权重预热、
        // 每步前向/反向、sync_params_to_gpu 与验证前向；Trainer 析构由成员析构恢复。
        // T14 路线选择（T13 路线 A 仍可回退）：
        //   缺省 = 路线 B（native half 计算，rhi::fp16_legacy_fp32=false）；只有经
        //   fp16_select 审计并接了 `_fp16_native` 源的算子才进入 native 快路，其余
        //   自动回退路线 A 变体（语义不变）。
        //   回退到 T13 路线 A（存储 fp16 + 计算 fp32）：进程 env
        //   `RHI_FP16_LEGACY_FP32=1`（既有全局回退）或 `MYLIB_V3_FP16_NATIVE=0`
        //   （T14 训练专用开关，只认 0/1）。二者任一成立即钉住 legacy=true。
        //   析构 RAII 恢复进入前全局值，不改变 v1 与 v3 推理既有行为。
        const char* native_env = std::getenv("MYLIB_V3_FP16_NATIVE");
        const bool native_forced_off =
            native_env != nullptr && native_env[0] == '0' && native_env[1] == '\0';
        const bool want_route_a = mylib::debug::env_on("RHI_FP16_LEGACY_FP32") || native_forced_off;
        saved_fp16_legacy_ = rhi::fp16_legacy_fp32;
        rhi::fp16_legacy_fp32 = want_route_a;
        route_a_pinned_ = true;
        precision_scope_ = std::make_unique<compute::precision_scope>(true);
        print(MES::_inf, "[trainer] fp16 路线：{}（RHI_FP16_LEGACY_FP32={} MYLIB_V3_FP16_NATIVE={}）",
              want_route_a ? "A（存储 fp16 + 计算 fp32，回退）"
                           : "B（native half 计算，审计白名单算子）",
              mylib::debug::env_on("RHI_FP16_LEGACY_FP32") ? 1 : 0,
              native_forced_off ? 0 : 1);
    }
    fp16_active_ = autocast_gpu;
    // scaler 与 precision scope 同门：仅 autocast 且非 CPU 启用；OFF 轨 S≡1、缩放/解除
    // 两处调用方短路与 v1 对齐。
    // pose 默认 loss scale：缺省 2^16 乘上 kpt 权重（pose=12）与反解码 2*stride 后
    // 在 fp16 梯度缓冲中溢出，GradScaler 会持续丢步。pose 训练未显式给合法 scale 时
    // 用安全默认值（kPoseDefaultLossScaleInit），默认路径不丢步；显式给出的合法值仍
    // 按用户配置生效。
    float scale_init = cfg_.loss_scale_init;
    if (autocast_gpu && has_kpt_ &&
        !(scale_init >= 1.0f && scale_init <= training::internal::GradScaler::kMaxScale)) {
        scale_init = kPoseDefaultLossScaleInit;
        if (cfg_.log) {
            print(MES::_inf, "[trainer] pose 训练默认 loss_scale_init={}（默认 2^16 会使 "
                             "kpt 梯度在 fp16 缓冲溢出丢步）", scale_init);
        }
    }
    grad_scaler_.configure(scale_init, cfg_.loss_scale_growth_interval, autocast_gpu);

    // ── 8) 执行体 + 损失桥 ────────────────────────────────────────────────────
    session_ = std::make_unique<run::TrainSession>(*plan_);
    if (!session_->valid()) {
        fail(kErrTrainerRuntime, "TrainSession 构造失败（" + session_->error() + "）");
        return;
    }
    // 跨样本累加口径：算子 backward 原地累加到 Parameter::grad，批末一次性交优化器。
    // 缺省 clear 的单步语义不受影响（只有本类用 accumulate）。
    session_->set_grad_policy(run::GradPolicy::accumulate);
    // T8 一期：GPU 诊断产物路径（空 = 不写）与计算设备。设备建立失败是构造期硬失败
    // —— 绝不「设备没建成就当 CPU 报数」（v1 的 use_gpu 只看枚举，这里补上硬校验）。
    if (!opts_.gpu_diag_csv.empty()) session_->set_gpu_diag_csv(opts_.gpu_diag_csv);
    if (cfg_.device != compute::compute_device::CPU) {
        auto dev = session_->set_device(cfg_.device);
        if (!dev.ok()) {
            fail(kErrTrainerRuntime, "训练计算设备建立失败（" + dev.message() + "）");
            return;
        }
        auto& ctx = compute::compute_context::instance();
        const auto& limits = ctx.device_limits();
        // 证据行（[gpu-evidence] 前缀）：backend 名、device 指针非空、适配器名三项缺一不可。
        // 打印走 message 模块（训练循环日志同源），而不是退出期的裸 stdio。
        print(MES::_inf,
              "[gpu-evidence] backend={} device={} device_name=\"{}\" plan_gpu_nodes={} "
              "plan_cpu_nodes={}",
              compute::backend_label(ctx.backend()),
              ctx.device() ? "non-null" : "null", limits.device_name,
              session_->gpu_stats().plan_gpu_nodes, session_->gpu_stats().plan_cpu_nodes);
        print(MES::_inf, "[gpu-evidence] device_summary={}", session_->gpu_stats().device_summary);
    }
    LossBridgeConfig bcfg;
    bcfg.det_value = det_value_;
    bcfg.img_size = img_size_;
    bcfg.strides = strides_;
    bridge_ = std::make_unique<LossBridge>(resolved, bcfg);
    if (!bridge_->valid()) {
        fail(kErrTrainerRuntime, "LossBridge 构造失败（" + bridge_->error() + "）");
        return;
    }
    if (bridge_->expected_pred_size() == 0) {
        fail(kErrTrainerRuntime, "LossBridge 的 det 布局总量为 0（预期不可达）");
        return;
    }

    // ── 9) 参数 + 权重初始化 + 优化器/调度器 ──────────────────────────────────
    params_ = session_->parameters();
    param_names_ = session_->parameter_names();
    if (params_.empty()) {
        fail(kErrTrainerPlan, "train 计划无可训练参数");
        return;
    }
    param_elements_ = 0;
    for (std::size_t i = 0; i < params_.size(); ++i) {
        param_elements_ += params_[i]->value().size();
    }
    {
        // 与 v1 dag_trainer.cpp:622 同款：同一个 mt19937(seed) 依次喂给每个算子
        std::mt19937 init_rng(static_cast<unsigned>(cfg_.seed));
        for (auto& op : plan_->plan.operators) {
            if (!op) continue;
            auto ir_res = op->init_params(init_rng);
            if (!ir_res.ok()) {
                fail(kErrTrainerRuntime, "权重初始化失败（" + ir_res.message() + "）");
                return;
            }
        }
        // 设备在第 8 步已建立并预热过参数驻留（那时权重还是构造缺省值）。算子 init_params
        // 直接写 value() 不推进版本号，若此处不 touch，GPU 参数缓存会一直把初始化前的
        // 旧值当作本轮权重（表现为 GPU 前向全零、反向量级失控）。初始化即一次权重更新，
        // 按 Parameter 的版本契约推进版本，让 ensure_params_on_gpu 在首次前向重传。
        for (Parameter* p : params_) {
            if (p != nullptr) p->touch();
        }
    }

    // v1 优化器/调度器接口仍是 float（组件接口，不改其头）；TrainOptions 用 double 存，
    // 故进组件前显式收窄一次，语义不变
    training::OptimizerConfig ocfg;
    ocfg.kind = resolve_optimizer_kind(cfg_.optimizer);
    ocfg.learning_rate = static_cast<float>(cfg_.lr);
    ocfg.momentum = static_cast<float>(cfg_.momentum);
    ocfg.weight_decay = static_cast<float>(cfg_.weight_decay);
    ocfg.max_grad_norm = static_cast<float>(cfg_.max_grad_norm);
    optimizer_ = std::make_unique<training::Optimizer>(ocfg);
    auto added = optimizer_->add_parameters(params_);
    if (!added.ok()) {
        fail(kErrTrainerOptimize, "优化器参数注册失败（" + added.message() + "）");
        return;
    }
    training::LRSchedulerConfig lrcfg;
    lrcfg.kind = resolve_lr_kind(cfg_.lr_scheduler_type);
    lrcfg.initial_lr = static_cast<float>(cfg_.lr);
    lrcfg.final_lr = static_cast<float>(cfg_.final_lr);
    lrcfg.total_epochs = cfg_.epochs;
    lrcfg.warmup_epochs = cfg_.warmup_epochs;
    lrcfg.warmup_initial_lr = static_cast<float>(cfg_.warmup_lr);
    scheduler_ = std::make_unique<training::LRScheduler>(lrcfg);
    optimizer_key_ = optimizer_kind_name(ocfg.kind);

    // ── 10) 批次计划（v1 DataLoader 同法：洗牌一次 + 顺序切块）─────────────────
    std::vector<std::size_t> train_idx;
    if (!opts_.train_split.empty()) {
        train_idx = train_ds_->indices_by_split(opts_.train_split);
    }
    if (train_idx.empty()) {
        train_idx.resize(train_ds_->size());
        for (std::size_t i = 0; i < train_idx.size(); ++i) train_idx[i] = i;
    }
    if (opts_.max_train_samples > 0 && train_idx.size() > opts_.max_train_samples) {
        train_idx.resize(opts_.max_train_samples);
    }
    if (train_idx.empty()) {
        fail(kErrTrainerConfig, "训练样本为空（划分 " +
                                    (opts_.train_split.empty() ? std::string("全集")
                                                               : opts_.train_split) +
                                    "）");
        return;
    }
    auto bb = build_batches(train_idx, cfg_.batch_size, train_batches_);
    if (!bb.ok()) {
        fail(kErrTrainerConfig, "批次划分失败（" + bb.message() + "）");
        return;
    }

    // ── 11) 验证集索引（无 val 划分则不评估）─────────────────────────────────
    if (cfg_.evaluate_val && !opts_.val_split.empty()) {
        ::AI::neural_network::data::Dataset* vds = (val_ds_ != nullptr) ? val_ds_ : train_ds_;
        val_indices_ = vds->indices_by_split(opts_.val_split);
        if (opts_.max_val_samples > 0 && val_indices_.size() > opts_.max_val_samples) {
            val_indices_.resize(opts_.max_val_samples);
        }
    }

    if (cfg_.log) {
        print(MES::_inf,
              "[trainer] 装配完成: nc={} reg_max={} img={} strides={}/{}/{} "
              "batches={} train_samples={} val_samples={} optimizer={} lr={} batch_size={} seed={}",
              num_classes_, reg_max_, img_size_, strides_[0], strides_[1], strides_[2],
              train_batches_.size(), train_idx.size(), val_indices_.size(), cfg_.optimizer,
              cfg_.lr, cfg_.batch_size, cfg_.seed);
    }
}

mylib::result<void> Trainer::build_batches(const std::vector<std::size_t>& indices,
                                          std::size_t batch_size,
                                          std::vector<std::vector<std::size_t>>& out) const {
    if (batch_size == 0) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument,
                                            err(kErrTrainerConfig, "批大小不能为 0"));
    }
    std::vector<std::size_t> work = indices;
    if (opts_.shuffle) {
        // 与 v1 DataLoader::load_batches 逐语句同法：mt19937(seed) + std::shuffle
        std::mt19937 rng(cfg_.seed);
        std::shuffle(work.begin(), work.end(), rng);
    }
    out.clear();
    for (std::size_t begin = 0; begin < work.size(); begin += batch_size) {
        const std::size_t end = std::min(work.size(), begin + batch_size);
        out.emplace_back(work.begin() + static_cast<std::ptrdiff_t>(begin),
                         work.begin() + static_cast<std::ptrdiff_t>(end));
    }
    return mylib::result<void>::success();
}

// ==============================================================================
// 单样本取材与前向
// ==============================================================================

mylib::result<::AI::neural_network::data::Sample> Trainer::fetch(
    ::AI::neural_network::data::Dataset& ds, std::size_t index) const {
    auto sample = ds.get(index);
    if (!sample.ok()) {
        return mylib::result<::AI::neural_network::data::Sample>::failure(
            mylib::error_code::invalid_argument,
            err(kErrTrainerSample,
                "样本 " + std::to_string(index) + " 读取失败（" + sample.message() + "）"));
    }
    auto value = std::move(sample).value();
    const auto shape = value.input.shape();
    if (shape.size() != 3 && shape.size() != 4) {
        return mylib::result<::AI::neural_network::data::Sample>::failure(
            mylib::error_code::invalid_argument,
            err(kErrTrainerSample, "样本 " + std::to_string(index) + " 的输入不是 3 或 4 维"));
    }
    const std::size_t h =
        static_cast<std::size_t>(shape[shape.size() == 4 ? 2 : 1]);
    const std::size_t w =
        static_cast<std::size_t>(shape[shape.size() == 4 ? 3 : 2]);
    if (h != static_cast<std::size_t>(img_size_) ||
        w != static_cast<std::size_t>(img_size_)) {
        return mylib::result<::AI::neural_network::data::Sample>::failure(
            mylib::error_code::invalid_argument,
            err(kErrTrainerSample,
                "样本 " + std::to_string(index) + " 的画布 " + std::to_string(h) + "x" +
                    std::to_string(w) + " 与训练画布 " + std::to_string(img_size_) + " 不一致"));
    }
    return mylib::result<::AI::neural_network::data::Sample>::success(std::move(value));
}

mylib::result<void> Trainer::forward_outputs(const Tensor& input, Tensor& det,
                                               Tensor& kpt) {
    auto out = session_->forward({input});
    if (!out.ok()) {
        return mylib::result<void>::failure(
            out.error(), err(kErrTrainerStep, "前向失败（" + out.message() + "）"));
    }
    auto& outs = out.value();
    if (det_output_index_ >= outs.size()) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            err(kErrTrainerStep, "前向输出个数与计划输出表不符"));
    }
    det = outs[det_output_index_];
    if (has_kpt_) {
        if (kpt_output_index_ >= outs.size()) {
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                err(kErrTrainerStep, "前向输出表缺 kpt 输出"));
        }
        kpt = outs[kpt_output_index_];
    }
    return mylib::result<void>::success();
}

mylib::result<Tensor> Trainer::forward_det(const Tensor& input) {
    Tensor det;
    Tensor kpt;
    auto r = forward_outputs(input, det, kpt);
    if (!r.ok()) {
        return mylib::result<Tensor>::failure(r.error(), r.message());
    }
    const Tensor& pred = det;
    const std::size_t expect = bridge_->expected_pred_size();
    if (pred.size() != expect) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            err(kErrTrainerSample,
                "det 输出元素数 " + std::to_string(pred.size()) + " 与损失布局 " +
                    std::to_string(expect) + " 不一致（检查 strides / img_size / nc / reg_max）"));
    }
    return mylib::result<Tensor>::success(pred);
}

// ==============================================================================
// pose 训练目标与 kpt 损失（v3/loss 自有实现；v1 Yolov8Loss 冻结不支持 kpt）
// ==============================================================================

// 已知限制（T2 质量轮登记，未获裁定前不改分配算法）：每尺度只取 GT 中心点落 1 个
// anchor；同一 anchor 被多个 GT 框命中时后写覆盖前写（last-wins）。辣椒苗数据 640 画布
// 0 冲突、64 画布 32 冲突（e2e 前 8 图的正关键点框未冲突）。冲突时不做确定性重分配。
mylib::result<loss::KptTarget> Trainer::build_kpt_target(
    const Tensor& target, std::size_t index,
    const ::AI::neural_network::data::DswyDataset* ds) const {
    auto fail = [](const std::string& m) {
        return mylib::result<loss::KptTarget>::failure(
            mylib::error_code::invalid_argument, "Trainer kpt 目标: " + m);
    };
    const ::AI::neural_network::data::DswyDataset* src = (ds != nullptr) ? ds : dswy_;
    if (src == nullptr) return fail("数据集不是 DswyDataset");
    if (target.size() % 5 != 0) return fail("目标行数不是 5 的倍数");
    const std::size_t n_gt = target.size() / 5;
    const int K = kpt_max_k_;
    const std::size_t A = kpt_anchors_;
    loss::KptTarget t;
    t.anchors = static_cast<int>(A);
    t.max_k = K;
    t.cls.assign(A, 0.0f);
    t.has.assign(A, 0.0f);
    t.xy.assign(A * 2u * static_cast<std::size_t>(K), 0.0f);
    t.vis.assign(A * static_cast<std::size_t>(K), 0.0f);

    int iw = 0;
    int ih = 0;
    if (!src->image_size(index, iw, ih)) {
        return fail("图像尺寸缺失（样本 " + std::to_string(index) + "）");
    }
    const float scale = static_cast<float>(img_size_) / static_cast<float>(std::max(iw, ih));
    const float pad_x = (static_cast<float>(img_size_) - static_cast<float>(iw) * scale) * 0.5f;
    const float pad_y = (static_cast<float>(img_size_) - static_cast<float>(ih) * scale) * 0.5f;
    const auto keypoints = src->keypoints_for_image(index);
    const float* gt = target.data();

    // 类内压缩目标：每框只填本类自己的槽位（slot = class_kpt_offset/3 起 pts 个点），
    // 目标按类内点序 j=0..pts-1 存放（最大类内点数 = K = kpt_max_k_）。与 loss 循环
    // 的类内 j 索引一致；未占用/他类槽位不进目标。
    std::vector<float> kxy(2u * static_cast<std::size_t>(K), 0.0f);
    std::vector<float> kvis(static_cast<std::size_t>(K), 0.0f);
    std::size_t scale_base = 0;
    for (std::size_t g = 0; g < n_gt; ++g) {
        const int cls = static_cast<int>(gt[g * 5 + 0]);
        if (cls < 0 || cls >= num_classes_) continue;
        const std::int64_t ch = kpt_spec_.class_kpt_channels[static_cast<std::size_t>(cls)];
        if (ch <= 0) continue;
        const std::int64_t off = kpt_spec_.class_kpt_offset[static_cast<std::size_t>(cls)];
        if (off < 0 || off % 3 != 0) continue;
        const int pts = static_cast<int>(ch / 3);
        const int slot0 = static_cast<int>(off / 3);
        std::fill(kxy.begin(), kxy.end(), 0.0f);
        std::fill(kvis.begin(), kvis.end(), 0.0f);
        bool any = false;
        for (const auto& kp : keypoints) {
            if (kp.annotation_index != static_cast<int>(g) || kp.from_generic) continue;
            if (kp.slot < slot0 || kp.slot >= slot0 + pts) continue;  // 只取本类槽位
            if (kp.slot - slot0 >= K) continue;
            if (kp.v == ::AI::neural_network::data::dswy_visibility::absent) continue;
            const std::size_t j = static_cast<std::size_t>(kp.slot - slot0);
            kxy[2u * j + 0] = kp.x * scale + pad_x;
            kxy[2u * j + 1] = kp.y * scale + pad_y;
            kvis[j] = 1.0f;  // v=1（遮挡）与 v=2（准确）均按存在权重 1.0 参与
            any = true;
        }
        if (!any) continue;  // 本框无关键点标注：不参与 kpt 损失
        const float l = gt[g * 5 + 1];
        const float tt = gt[g * 5 + 2];
        const float r = gt[g * 5 + 3];
        const float b = gt[g * 5 + 4];
        const float cx = (l + r) * 0.5f * static_cast<float>(img_size_);
        const float cy = (tt + b) * 0.5f * static_cast<float>(img_size_);
        scale_base = 0;
        for (std::size_t s = 0; s < kpt_strides_.size(); ++s) {
            const int ws = kpt_scale_ws_[s];
            const int hs = kpt_scale_hs_[s];
            const std::size_t sps = static_cast<std::size_t>(ws) * static_cast<std::size_t>(hs);
            const float stride = static_cast<float>(kpt_strides_[s]);
            const int gx = static_cast<int>(cx / stride);
            const int gy = static_cast<int>(cy / stride);
            if (gx >= 0 && gx < ws && gy >= 0 && gy < hs) {
                const std::size_t a = scale_base + static_cast<std::size_t>(gy) *
                                                       static_cast<std::size_t>(ws) +
                                      static_cast<std::size_t>(gx);
                if (a < A) {
                    t.has[a] = 1.0f;
                    t.cls[a] = static_cast<float>(cls);
                    for (int j = 0; j < K; ++j) {
                        t.xy[a * 2u * static_cast<std::size_t>(K) +
                             2u * static_cast<std::size_t>(j) + 0] =
                            kxy[2u * static_cast<std::size_t>(j) + 0];
                        t.xy[a * 2u * static_cast<std::size_t>(K) +
                             2u * static_cast<std::size_t>(j) + 1] =
                            kxy[2u * static_cast<std::size_t>(j) + 1];
                        t.vis[a * static_cast<std::size_t>(K) +
                              static_cast<std::size_t>(j)] =
                            kvis[static_cast<std::size_t>(j)];
                    }
                }
            }
            scale_base += sps;
        }
    }
    return mylib::result<loss::KptTarget>::success(std::move(t));
}

mylib::result<float> Trainer::kpt_loss_step(
    const Tensor& pose_pred, const Tensor& target, std::size_t index,
    std::vector<float>& dpred, float& pose_part, float& vis_part,
    std::uint64_t& positives,
    const ::AI::neural_network::data::DswyDataset* ds) const {
    auto fail = [](const std::string& m) {
        return mylib::result<float>::failure(mylib::error_code::invalid_argument,
                                             "Trainer kpt 损失: " + m);
    };
    if (!has_kpt_) return fail("当前训练没有 kpt 任务");
    const std::size_t kc = static_cast<std::size_t>(kpt_channels_);
    const std::size_t A = kpt_anchors_;
    if (pose_pred.ndim() != 3 || pose_pred.dim(0) != 1 || pose_pred.dim(1) != kc ||
        pose_pred.dim(2) != A) {
        return fail("pose 预测形状与 [1,kc,A] 不符");
    }
    // 预测值布局 [1,kpt_channels,A]（通道主序）→ 损失布局 [A,kpt_channels]（anchor 主序）
    std::vector<float> kpt_pred(A * kc, 0.0f);
    const float* pp = pose_pred.data();
    for (std::size_t c = 0; c < kc; ++c) {
        for (std::size_t a = 0; a < A; ++a) {
            kpt_pred[a * kc + c] = pp[c * A + a];
        }
    }
    auto kt = build_kpt_target(target, index, ds);
    if (!kt.ok()) {
        return mylib::result<float>::failure(kt.error(), kt.message());
    }
    loss::DetTarget dummy;
    dummy.anchors = static_cast<int>(A);
    dummy.nc = kpt_spec_.nc;
    dummy.reg_max = kpt_spec_.reg_max;
    auto lr = loss::compute_loss(kpt_spec_, {}, kpt_pred, dummy, kt.value());
    if (!lr.ok()) {
        return mylib::result<float>::failure(lr.error(), lr.message());
    }
    const auto& res = lr.value();
    pose_part = static_cast<float>(res.parts.at("kpt.pose"));
    vis_part = static_cast<float>(res.parts.at("kpt.vis"));
    positives = static_cast<std::uint64_t>(res.positives);
    const auto it = res.d_outputs.find(kpt_value_);
    if (it == res.d_outputs.end()) return fail("损失结果缺 kpt 输出梯度");
    const auto& ga = it->second;
    if (ga.size() != A * kc) return fail("kpt 输出梯度元素数不符");
    // 损失布局 [A,kc] → 输出 value 布局 [kc,A]（与注入该 value 的梯度槽形状一致）
    dpred.assign(kc * A, 0.0f);
    for (std::size_t c = 0; c < kc; ++c) {
        for (std::size_t a = 0; a < A; ++a) {
            dpred[c * A + a] = ga[a * kc + c];
        }
    }
    return mylib::result<float>::success(static_cast<float>(res.total));
}

// ==============================================================================
// T4 批次预览
// ==============================================================================

// 窗口生命周期收口（T4 修复轮）：预览窗口由 show_batch_preview 开出后必须在训练器
// 析构时销毁，不得带进进程退出段。修复前 src/ 全仓没有任何 destroyAllWindows 调用，
// 「训练样本」窗口一直开到进程退出；退出期 HighGUI 的 onexit 清理
// （ucrtbase!execute_onexit_table 调用栈上的 cvDestroyAllWindows）向窗口派发消息时，
// 消息回调链中的第三方消息钩子模块（取证机为 MyDockFinder 的 dockmod64.dll）抛出的
// 异常逃出窗口回调，进程以 0xC0000409（调试器观测为 0xC000041D 用户回调异常）失败，
// 崩点在全部清理日志（Network cleanup / DX12 关闭 / ShaderLoader 已关闭）之后。
// 析构路径覆盖 train_epoch/fit 的正常收尾与训练失败、提前返回等全部出口（调用方以
// unique_ptr 持有）；未触发过预览则不发任何 GUI 调用（关闭态零开销口径延伸到析构），
// 销毁异常吞掉（析构不得抛出）。
Trainer::~Trainer() {
    // T13：路线 A 钉住必须在任何 return 之前复原（局部 RAII；precision_scope_ 由成员
    // 析构复原，二者独立）。不改变 v1 / v3 推理既有行为。
    struct LegacyPinRestore {
        bool* pinned;
        bool* saved;
        ~LegacyPinRestore() {
            if (pinned != nullptr && *pinned) {
                rhi::fp16_legacy_fp32 = *saved;
                *pinned = false;
            }
        }
    } restore_pin{&route_a_pinned_, &saved_fp16_legacy_};
#ifdef USE_OPENCV
    if (preview_fire_count_ == 0) return;
    try {
        cv::destroyAllWindows();
    } catch (...) {
        // 无 GUI 环境或窗口已由外部关闭：销毁失败不改变训练结果，静默降级
    }
#endif
}

#ifdef USE_OPENCV
namespace {

// T4B：把训练集 GT 所属关键点换算到画布系归一化坐标（与 build_kpt_target 同一
// letterbox 公式：scale = img_size / max(iw, ih)，pad = (img_size - w*scale)/2，
// 画布像素 = x*scale + pad_x，再除以 img_size 归一化）。只收所属点（annotation_index
// 指向 GT 行）、非通识点、可见（v>0）、保护类/无槽位类/无关键点通道类以外的点；
// 非 Dswy 数据集（纯 det 训练）返回空，只影响颜色不影响框绘制。
std::vector<::AI::neural_network::data::PreviewKeypoint> collect_preview_keypoints(
    const ::AI::neural_network::data::DswyDataset* dswy,
    const Tensor& target,
    std::size_t sample_index,
    int img_size,
    int num_classes,
    bool has_kpt,
    const std::vector<std::int64_t>& class_kpt_channels) {
    using ::AI::neural_network::data::dswy_visibility;
    using ::AI::neural_network::data::PreviewKeypoint;
    std::vector<PreviewKeypoint> out;
    if (dswy == nullptr || !has_kpt || img_size <= 0) return out;
    if (target.ndim() != 2 || target.dim(1) != 5 || target.dim(0) == 0) return out;
    int iw = 0;
    int ih = 0;
    if (!dswy->image_size(sample_index, iw, ih) || iw <= 0 || ih <= 0) return out;
    const float scale = static_cast<float>(img_size) / static_cast<float>(std::max(iw, ih));
    const float pad_x =
        (static_cast<float>(img_size) - static_cast<float>(iw) * scale) * 0.5f;
    const float pad_y =
        (static_cast<float>(img_size) - static_cast<float>(ih) * scale) * 0.5f;
    const auto keypoints = dswy->keypoints_for_image(sample_index);
    if (keypoints.empty()) return out;
    const auto& categories = dswy->meta().categories;
    const std::size_t n_gt = target.dim(0);
    const float* gt = target.data();
    out.reserve(keypoints.size());
    for (const auto& kp : keypoints) {
        if (kp.from_generic) continue;
        if (kp.v == dswy_visibility::absent) continue;
        if (kp.slot < 0) continue;
        const std::size_t g = static_cast<std::size_t>(kp.annotation_index);
        if (kp.annotation_index < 0 || g >= n_gt) continue;
        const int cls = static_cast<int>(gt[g * 5 + 0]);
        if (cls < 0 || cls >= num_classes) continue;
        // 保护类/无槽位类不画（数据集元数据判据）；无关键点通道的类同样跳过。
        if (static_cast<std::size_t>(cls) < categories.size()) {
            const auto& cat = categories[static_cast<std::size_t>(cls)];
            if (cat.protected_flag || cat.keypoint_slot < 0) continue;
        }
        if (cls >= static_cast<int>(class_kpt_channels.size()) ||
            class_kpt_channels[static_cast<std::size_t>(cls)] <= 0) {
            continue;
        }
        PreviewKeypoint p;
        p.class_id = cls;
        p.slot = kp.slot;
        p.x = (kp.x * scale + pad_x) / static_cast<float>(img_size);
        p.y = (kp.y * scale + pad_y) / static_cast<float>(img_size);
        p.visibility = static_cast<float>(static_cast<int>(kp.v));
        p.valid = true;  // 坐标越界由绘制层门禁再判
        out.push_back(p);
    }
    return out;
}

} // namespace
#endif

// 当前批次图像网格 + 按类别着色的 GT 框 + GT 关键点（v1 dag_trainer.cpp:2119-2131
// 同款：data::batch_visualizer 绘制 + cv::imshow 独立窗口「训练样本」+ waitKey(1)）。
// 输入是 CPU 侧批数据（取材后、上 GPU 前），实现内不出现 download / 同步等 GPU
// readback 调用。GT 关键点只在本批触发时按数据集下标收集，关态不产生任何缓冲。
// 触发即计数：窗口绘制失败（无头/无窗口环境）降级为告警日志，不中断训练也不回滚计数。
void Trainer::show_batch_preview(const std::vector<Tensor>& inputs,
                                 const std::vector<Tensor>& targets,
                                 const std::vector<std::size_t>& sample_indices,
                                 int epoch, std::size_t batch_no) {
    ++preview_fire_count_;

#ifdef USE_OPENCV
    if (inputs.empty()) return;
    const auto batch_inputs = ::AI::neural_network::data::to_batch_inputs(inputs);
    const auto batch_targets = ::AI::neural_network::data::to_batch_targets(targets);
    if (batch_inputs.empty()) return;
    // 画布边长由数据反推（与 v1 dag_trainer.cpp:2122-2123 同式）：CHW 展平元素数 / 3
    // 开平方；非方图或元素数不足时 draw_batch_preview 返回空图，直接跳过窗口。
    const int flat_per_ch = static_cast<int>(batch_inputs[0].size() / 3);
    const int img_size = static_cast<int>(std::sqrt(static_cast<double>(flat_per_ch)));
    // 关键点与 inputs 逐样本对齐（缺索引/缺 target 的样本留空），只在本批触发时构造。
    std::vector<std::vector<::AI::neural_network::data::PreviewKeypoint>> batch_keypoints;
    batch_keypoints.reserve(inputs.size());
    for (std::size_t s = 0; s < inputs.size(); ++s) {
        if (s < sample_indices.size() && s < targets.size()) {
            batch_keypoints.push_back(collect_preview_keypoints(
                dswy_, targets[s], sample_indices[s], img_size, num_classes_, has_kpt_,
                kpt_spec_.class_kpt_channels));
        } else {
            batch_keypoints.emplace_back();
        }
    }
    for (const auto& sample_keypoints : batch_keypoints) {
        preview_keypoint_count_ += static_cast<std::uint64_t>(sample_keypoints.size());
    }
    const auto preview = ::AI::neural_network::data::draw_batch_preview(
        batch_inputs, batch_targets, img_size, num_classes_, batch_keypoints);
    if (preview.empty()) return;
    try {
        cv::imshow("训练样本", preview);
        cv::waitKey(1);
    } catch (const cv::Exception& e) {
        print(MES::_war, "[trainer] 批次预览窗口打开失败（训练继续）: {}", e.what());
    }
#endif
}

// ==============================================================================
// 单 epoch
// ==============================================================================

mylib::result<EpochStats> Trainer::train_epoch(int epoch) {
    if (!valid()) {
        return mylib::result<EpochStats>::failure(mylib::error_code::invalid_argument, error_);
    }
    if (epoch < 0 || epoch >= cfg_.epochs) {
        return mylib::result<EpochStats>::failure(
            mylib::error_code::invalid_argument,
            err(kErrTrainerConfig, "epoch 超出范围（" + std::to_string(epoch) + " / epochs " +
                                       std::to_string(cfg_.epochs) + "）"));
    }
    if (train_batches_.empty()) {
        return mylib::result<EpochStats>::failure(
            mylib::error_code::invalid_argument, err(kErrTrainerConfig, "无训练批次"));
    }

    const auto epoch_start = std::chrono::steady_clock::now();
    // 学习率推进：与 v1 dag_trainer.cpp:2106 同位置（epoch 起点，写进优化器）
    scheduler_->step(*optimizer_, epoch);
    const float lr = optimizer_->learning_rate();

    EpochStats st;
    st.epoch = epoch;
    st.lr = lr;
    float epoch_loss = 0.0f;
    std::size_t total_samples = 0;
    double kpt_pose_sum = 0.0;
    double kpt_vis_sum = 0.0;
    std::uint64_t kpt_pos_sum = 0;
    std::vector<float> batch_losses;
    batch_losses.reserve(train_batches_.size());

    // T5：日志开关（log 且 log_every>0 才做 YOLOv8 风格批行/进度计算；log_every=0 时
    // 不产生批行、不做进度/损失窗口文本读取等额外工作）。开关在 epoch 内固定。
    const bool train_log_enabled = cfg_.log && cfg_.log_every > 0;
    // 显示用的 epoch 运行均值（按样本数加权；来自 v1 Yolov8Loss 批次窗口的只读解析）
    float log_box_sum = 0.0f;
    float log_cls_sum = 0.0f;
    float log_dfl_sum = 0.0f;
    std::size_t log_loss_weight = 0;
    if (train_log_enabled) {
        print(MES::_inf, "{}", trainlog::format_epoch_header());
    }

    // 批节拍证据的 epoch 级口径（T3）：前向与批前向计数取本 epoch 增量；批化读数取本
    // epoch 最后一个 n>1 批（末批常为 nb=1 的退化批，其 batch_stats 是逐样本态，直接
    // 打末批会误导）。env=0 逃生开关下 saw_batched 恒假，证据行同样自证逐样本。
    const std::uint64_t fwd_calls_epoch_begin = session_->forward_calls();
    const std::uint64_t batch_calls_epoch_begin = session_->batch_stats().batch_calls;
    bool saw_batched = false;
    std::string last_batched_summary;
    std::uint64_t last_batched_gpu_fwd_cpu = 0;

    for (std::size_t bi = 0; bi < train_batches_.size(); ++bi) {
        const auto& idxs = train_batches_[bi];
        const std::size_t nb = idxs.size();
        if (nb == 0) continue;

        float batch_loss = 0.0f;
        std::size_t batch_instances = 0;  // T5 显示：本批 GT 框数（target.size()/5 求和）

        // ── A/B 分档：MYLIB_V3_TRAIN_BATCH=0 走逐样本节拍（改动前行为，逐位相同）──
        // 批化与逐样本是两条完整节拍，不能只把前向换掉：逐样本节拍里每次 forward 都重建
        // 值槽并清梯度，注入的 dPred 只对应最近那一次前向。故这里整段分支，而不是在
        // forward_batch 内部退化。
        if (!run::TrainSession::batch_enabled()) {
            // ── 逐样本节拍（A1 之前的行为，一字不改）──
            // T4 批次预览（逐样本逃生路径同样覆盖）：触发判定在批首做一次；命中批才
            // 分配并复制预览缓冲（取材后、前向之前的数据），关态两个空向量零分配。
            const bool preview_now = preview_gate_.tick();
            std::vector<Tensor> preview_inputs;
            std::vector<Tensor> preview_targets;
            if (preview_now) {
                preview_inputs.reserve(nb);
                preview_targets.reserve(nb);
            }
            for (std::size_t s = 0; s < nb; ++s) {
                V3TPROF_TICK(t_data);
                auto sample = fetch(*train_ds_, idxs[s]);
                if (!sample.ok()) {
                    return mylib::result<EpochStats>::failure(
                        mylib::error_code::invalid_argument, sample.message());
                }
                auto sample_value = std::move(sample).value();
                Tensor input = std::move(sample_value.input);
                Tensor target = std::move(sample_value.target);
                // T5 显示：当前批 GT 框数（逐样本路径按样本累加）
                batch_instances += target.size() / 5;
                if (input.ndim() == 3) input = input.unsqueeze(0);
                V3TPROF_STAGE("data", t_data, 1, 1);
                if (preview_now) {
                    preview_inputs.push_back(input);
                    preview_targets.push_back(target);
                }
                V3TPROF_CONTEXT(static_cast<std::uint64_t>(epoch),
                                static_cast<std::uint64_t>(bi), session_->forward_calls());
                V3TPROF_TICK(t_forward);
                Tensor det_pred;
                Tensor kpt_pred;
                auto fo = forward_outputs(input, det_pred, kpt_pred);
                if (!fo.ok()) {
                    return mylib::result<EpochStats>::failure(
                        mylib::error_code::invalid_argument, fo.message());
                }
                V3TPROF_STAGE("forward", t_forward, 1, 1);
                V3TPROF_TICK(t_loss);
                const std::size_t expect_det = bridge_->expected_pred_size();
                if (det_pred.size() != expect_det) {
                    return mylib::result<EpochStats>::failure(
                        mylib::error_code::invalid_argument,
                        err(kErrTrainerSample,
                            "det 输出元素数 " + std::to_string(det_pred.size()) +
                                " 与损失布局 " + std::to_string(expect_det) + " 不一致"));
                }
                auto step = bridge_->step_sample(det_pred, target);
                if (!step.ok()) {
                    return mylib::result<EpochStats>::failure(
                        mylib::error_code::invalid_argument,
                        err(kErrTrainerStep, "样本损失与梯度失败（" + step.message() + "）"));
                }
                batch_loss += step.value().loss;
                std::vector<float> kpt_dpred;
                if (has_kpt_) {
                    float kp = 0.0f;
                    float kv = 0.0f;
                    std::uint64_t kpos = 0;
                    auto kl = kpt_loss_step(kpt_pred, target, idxs[s], kpt_dpred, kp, kv, kpos);
                    if (!kl.ok()) {
                        return mylib::result<EpochStats>::failure(
                            mylib::error_code::invalid_argument,
                            err(kErrTrainerStep, "kpt 损失与梯度失败（" + kl.message() + "）"));
                    }
                    batch_loss += kl.value();
                    kpt_pose_sum += kp;
                    kpt_vis_sum += kv;
                    kpt_pos_sum += kpos;
                }
                V3TPROF_STAGE("loss", t_loss, 1, 1);
                // T13 loss scaling 缩放点（与 v1 同位置语义：dPred 进反向链之前整块 ×S）：
                // OFF 轨（scaler 未启用）短路，不改 dPred 一个位；ON 轨 S==1 也短路。
                if (grad_scaler_.enabled()) {
                    grad_scaler_.scale_buffer(step.value().dpred.data(), step.value().dpred.size());
                    if (!kpt_dpred.empty()) {
                        grad_scaler_.scale_buffer(kpt_dpred.data(), kpt_dpred.size());
                    }
                }
                auto injected = session_->inject_dpred(det_value_, step.value().dpred);
                if (!injected.ok()) {
                    return mylib::result<EpochStats>::failure(
                        mylib::error_code::invalid_argument,
                        err(kErrTrainerStep, "注入 dPred 失败（" + injected.message() + "）"));
                }
                if (has_kpt_) {
                    auto injected_kpt = session_->inject_dpred(kpt_value_, kpt_dpred);
                    if (!injected_kpt.ok()) {
                        return mylib::result<EpochStats>::failure(
                            mylib::error_code::invalid_argument,
                            err(kErrTrainerStep,
                                "注入 kpt dPred 失败（" + injected_kpt.message() + "）"));
                    }
                }
                V3TPROF_TICK(t_backward);
                auto backward = session_->backward();
                if (!backward.ok()) {
                    return mylib::result<EpochStats>::failure(
                        mylib::error_code::invalid_argument,
                        err(kErrTrainerStep, "反向失败（" + backward.message() + "）"));
                }
                V3TPROF_STAGE("backward", t_backward, 1, 1);
            }
            // 逐样本路径在整批取材完成后出图（与批化路径的批首出图观感一致：窗口
            // 每批刷新一次，内容都是「本批原图 + GT 框 + GT 关键点」）
            if (preview_now) {
                show_batch_preview(preview_inputs, preview_targets, idxs, epoch, bi + 1);
            }
        } else {
        // ── 批维栈化节拍（A1，2026-12-13）───────────────────────────────────
        // 一批 N 个样本沿 dim0 栈成 [N,...] 跑一遍前向（节点调用数 N×节点数 → 1×节点数），
        // 损失仍逐样本在批输出的切片上算，梯度按批归约（sum，不除 nb，与逐样本同口径）。
        V3TPROF_TICK(t_data);
        std::vector<std::vector<Tensor>> batch_inputs;
        std::vector<Tensor> batch_targets;
        batch_inputs.reserve(nb);
        batch_targets.reserve(nb);
        for (std::size_t s = 0; s < nb; ++s) {
            auto sample = fetch(*train_ds_, idxs[s]);
            if (!sample.ok()) {
                return mylib::result<EpochStats>::failure(
                    mylib::error_code::invalid_argument, sample.message());
            }
            auto sample_value = std::move(sample).value();
            Tensor input = std::move(sample_value.input);
            if (input.ndim() == 3) input = input.unsqueeze(0);
            batch_inputs.push_back({std::move(input)});
            batch_targets.push_back(std::move(sample_value.target));
            // T5 显示：当前批 GT 框数（批化路径按样本累加）
            batch_instances += batch_targets.back().size() / 5;
        }
        // 阶段打点口径（V3TPROF_STAGE 的参数序是 calls, samples）：
        //   data   —— 逐样本取材，calls = nb、samples = nb（与逐样本节拍同口径）
        //   forward—— 一次批前向，calls = 1、samples = nb
        //   loss   —— 逐样本算损失，calls = nb、samples = nb
        //   backward—— 一次批反向，calls = 1、samples = nb
        // 于是 R1 门（calls × 批大小 == 样本数）在 data/loss 上是恒等式，在
        // forward/backward 上正是「一次前向吃整批」的新口径。
        V3TPROF_STAGE("data", t_data, nb, nb);
        // T4 批次预览：取材后、上 GPU 前的 CPU 侧批数据直绘（批化路径在批首出图，
        // 与 v1 dag_trainer.cpp:2119-2131 同位置同观感）。触发门每批 tick 一次，
        // 关态只读两个字段即短路；路径内零 GPU readback（无 download/同步调用）。
        if (preview_gate_.tick()) {
            std::vector<Tensor> preview_inputs;
            preview_inputs.reserve(nb);
            for (const auto& slot : batch_inputs) {
                if (!slot.empty()) preview_inputs.push_back(slot.front());
            }
            show_batch_preview(preview_inputs, batch_targets, idxs, epoch, bi + 1);
        }
        V3TPROF_CONTEXT(static_cast<std::uint64_t>(epoch), static_cast<std::uint64_t>(bi),
                        session_->forward_calls());
        V3TPROF_TICK(t_forward);
        auto batch_out = session_->forward_batch(batch_inputs);
        if (!batch_out.ok()) {
            return mylib::result<EpochStats>::failure(
                mylib::error_code::invalid_argument,
                err(kErrTrainerStep, "批前向失败（" + batch_out.message() + "）"));
        }
        V3TPROF_STAGE("forward", t_forward, 1, nb);
        if (nb > 1 && session_->batch_stats().batched) {
            saw_batched = true;
            last_batched_summary = session_->batch_stats().summary();
            last_batched_gpu_fwd_cpu = session_->gpu_stats().fwd_batch_cpu_nodes;
        }

        // ── 逐样本损失（在批输出的切片上算）+ 批梯度栈化 ──
        // dPred 逐样本产出后沿 dim0 栈回成 [N,...]，一次注入一次反向。
        V3TPROF_TICK(t_loss);
        std::vector<float> dpred_parts;
        std::size_t dpred_per = 0;
        std::vector<float> kpt_dpred_parts;
        std::size_t kpt_dpred_per = 0;
        for (std::size_t s = 0; s < nb; ++s) {
            const auto& outs = batch_out.value()[s];
            if (det_output_index_ >= outs.size()) {
                return mylib::result<EpochStats>::failure(
                    mylib::error_code::internal_error,
                    err(kErrTrainerStep, "批前向输出个数与计划输出表不符"));
            }
            const Tensor& pred = outs[det_output_index_];
            const std::size_t expect = bridge_->expected_pred_size();
            if (pred.size() != expect) {
                return mylib::result<EpochStats>::failure(
                    mylib::error_code::invalid_argument,
                    err(kErrTrainerSample,
                        "det 输出元素数 " + std::to_string(pred.size()) + " 与损失布局 " +
                            std::to_string(expect) +
                            " 不一致（检查 strides / img_size / nc / reg_max）"));
            }
            auto step = bridge_->step_sample(pred, batch_targets[s]);
            if (!step.ok()) {
                return mylib::result<EpochStats>::failure(
                    mylib::error_code::invalid_argument,
                    err(kErrTrainerStep, "样本损失与梯度失败（" + step.message() + "）"));
            }
            batch_loss += step.value().loss;
            if (s == 0) {
                dpred_per = step.value().dpred.size();
                dpred_parts.reserve(dpred_per * nb);
            } else if (step.value().dpred.size() != dpred_per) {
                return mylib::result<EpochStats>::failure(
                    mylib::error_code::internal_error,
                    err(kErrTrainerStep, "批内 dPred 元素数不一致（样本 " + std::to_string(s) + "）"));
            }
            dpred_parts.insert(dpred_parts.end(), step.value().dpred.begin(),
                               step.value().dpred.end());
            if (has_kpt_) {
                if (kpt_output_index_ >= outs.size()) {
                    return mylib::result<EpochStats>::failure(
                        mylib::error_code::internal_error,
                        err(kErrTrainerStep, "批前向输出表缺 kpt 输出"));
                }
                std::vector<float> kpt_dpred;
                float kp = 0.0f;
                float kv = 0.0f;
                std::uint64_t kpos = 0;
                auto kl = kpt_loss_step(outs[kpt_output_index_], batch_targets[s], idxs[s],
                                        kpt_dpred, kp, kv, kpos);
                if (!kl.ok()) {
                    return mylib::result<EpochStats>::failure(
                        mylib::error_code::invalid_argument,
                        err(kErrTrainerStep, "kpt 损失与梯度失败（" + kl.message() + "）"));
                }
                batch_loss += kl.value();
                kpt_pose_sum += kp;
                kpt_vis_sum += kv;
                kpt_pos_sum += kpos;
                if (s == 0) {
                    kpt_dpred_per = kpt_dpred.size();
                    kpt_dpred_parts.reserve(kpt_dpred_per * nb);
                } else if (kpt_dpred.size() != kpt_dpred_per) {
                    return mylib::result<EpochStats>::failure(
                        mylib::error_code::internal_error,
                        err(kErrTrainerStep,
                            "批内 kpt dPred 元素数不一致（样本 " + std::to_string(s) + "）"));
                }
                kpt_dpred_parts.insert(kpt_dpred_parts.end(), kpt_dpred.begin(),
                                       kpt_dpred.end());
            }
        }
        V3TPROF_STAGE("loss", t_loss, nb, nb);
        // T13 loss scaling 缩放点（批化节拍）：整批 dPred 栈化之后、注入之前整块 ×S；
        // 与逐样本路径同义（每个样本的 dPred 都放大 S，反向产出的参数梯度同样带 S）。
        if (grad_scaler_.enabled()) {
            grad_scaler_.scale_buffer(dpred_parts.data(), dpred_parts.size());
            if (!kpt_dpred_parts.empty()) {
                grad_scaler_.scale_buffer(kpt_dpred_parts.data(), kpt_dpred_parts.size());
            }
        }
        auto injected = session_->inject_dpred(det_value_, dpred_parts);
        if (!injected.ok()) {
            return mylib::result<EpochStats>::failure(
                mylib::error_code::invalid_argument,
                err(kErrTrainerStep, "注入批 dPred 失败（" + injected.message() + "）"));
        }
        if (has_kpt_) {
            auto injected_kpt = session_->inject_dpred(kpt_value_, kpt_dpred_parts);
            if (!injected_kpt.ok()) {
                return mylib::result<EpochStats>::failure(
                    mylib::error_code::invalid_argument,
                    err(kErrTrainerStep,
                        "注入批 kpt dPred 失败（" + injected_kpt.message() + "）"));
            }
        }
        V3TPROF_TICK(t_backward);
        auto backward = session_->backward();
        if (!backward.ok()) {
            return mylib::result<EpochStats>::failure(
                mylib::error_code::invalid_argument,
                err(kErrTrainerStep, "批反向失败（" + backward.message() + "）"));
        }
        V3TPROF_STAGE("backward", t_backward, 1, nb);
        }

        // ── 批末：已经在 Parameter::grad 里的整批梯度 → step（含裁剪/NaN 防御）→ 清梯度 ──
        // A2：在优化器把 NaN/inf 置零之前，先独立统计本批非有限梯度元素数。
        // 这是「NaN 计数为 0」这条硬门的证据来源，不依赖 loss 数值是否正常。
        {
            std::uint64_t batch_nan = 0;
            for (Parameter* p : session_->parameters()) {
                if (p == nullptr || !p->has_grad()) continue;
                const auto& g = p->grad();
                for (float x : g) {
                    if (!std::isfinite(x)) ++batch_nan;
                }
            }
            st.nan_grad_count += batch_nan;
            if (batch_nan != 0) ++st.nan_batches;
            if (batch_nan != 0) {
                print(MES::_war, "[trainer][nan] epoch {} batch {} 非有限梯度元素={}",
                      epoch, bi + 1, batch_nan);
            }
        }
        // T13：loss scaling 解除点（与 v1 对齐：全部 backward 完成后、optimizer.step
        // 之前；先 ÷S 再让 step 首部裁剪/NaN 防御消费，避免裁剪阈值语义被 S 放大）；
        // 非有限 ⇒ GradScaler 已把全部梯度置零、S 减半，本步丢步（不调用 step）。
        // OFF 轨（autocast=0 / CPU no-op）scaler 未启用，整段短路，步路径逐位不变。
        bool scaler_skip_step = false;
        if (grad_scaler_.enabled() && !grad_scaler_.unscale_and_check(params_)) {
            scaler_skip_step = true;
            ++skipped_steps_;
            if (cfg_.log) {
                print(MES::_war,
                      "[trainer][fp16] epoch {} batch {} 非有限梯度，丢步（loss_scale -> {:.1f}）",
                      epoch, bi + 1, grad_scaler_.scale());
            }
        }
        if (!scaler_skip_step) {
            V3TPROF_TICK(t_step);
            auto stepped = optimizer_->step();
            if (!stepped.ok()) {
                return mylib::result<EpochStats>::failure(
                    mylib::error_code::invalid_argument,
                    err(kErrTrainerOptimize, "优化器 step 失败（" + stepped.message() + "）"));
            }
            V3TPROF_STAGE("step", t_step, 1, nb);
            optimizer_->zero_grad();
            ++steps_;
            // T8 一期：优化器 step 后把改过的参数重传到 GPU（v1 同款 version 判定：未变 0 字节）。
            // CPU 设备下是 no-op。失败即硬失败，绝不带着陈旧 GPU 权重继续训练。
            {
                auto resync = session_->sync_params_to_gpu();
                if (!resync.ok()) {
                    return mylib::result<EpochStats>::failure(
                        mylib::error_code::internal_error,
                        err(kErrTrainerStep, "优化器 step 后参数重传 GPU 失败（" + resync.message() +
                                                 "）"));
                }
            }
        } else {
            // 丢步：梯度已由 unscale_and_check 清零，仍按 v1 语义 zero_grad；参数未更新，
            // 不递增优化器步数，也不需要重传 GPU 权重（version 未变）。
            optimizer_->zero_grad();
        }

        const float batch_mean = batch_loss / static_cast<float>(nb);
        batch_losses.push_back(batch_mean);
        epoch_loss += batch_loss;
        total_samples += nb;

        // ── T5：YOLOv8 风格批行（库侧 print 行日志；显示专用，不改训练数值）──
        // 损失分项从 v1 Yolov8Loss 的批次日志窗口只读解析（format_loss_batch）；
        // 每个批取完立即清窗（不显示也要清，避免窗口随训练无限增长），并在日志开
        // （log && log_every>0）时累计 epoch 运行均值（按样本数加权，覆盖每个批）。
        // 显示用文本读取/解析只在日志开时做；log 关闭或 log_every<=0 时只清窗。
        const bool log_this_batch =
            train_log_enabled &&
            ((bi + 1) % static_cast<std::size_t>(cfg_.log_every) == 0);
        trainlog::LossBreakdown breakdown;
        const LossBase* loss_obj = bridge_->loss();
        if (loss_obj != nullptr) {
            if (train_log_enabled && loss_obj->has_loss_report_window()) {
                breakdown = trainlog::parse_loss_window(loss_obj->format_loss_batch());
            }
            const_cast<LossBase*>(loss_obj)->reset_loss_report_window();
        }
        if (breakdown.parsed) {
            const float w = static_cast<float>(nb);
            log_box_sum += breakdown.box * w;
            log_cls_sum += breakdown.cls * w;
            log_dfl_sum += breakdown.dfl * w;
            log_loss_weight += nb;
        }
        if (log_this_batch) {
            trainlog::BatchLine line;
            line.epoch = epoch + 1;
            line.epochs = cfg_.epochs;
            line.gpu_mem = gpu_mem_text(cfg_.device);
            line.has_loss = log_loss_weight > 0;
            if (line.has_loss) {
                const float w = static_cast<float>(log_loss_weight);
                line.box = log_box_sum / w;
                line.cls = log_cls_sum / w;
                line.dfl = log_dfl_sum / w;
            }
            line.instances = batch_instances;
            line.img_size = img_size_;
            line.done = bi + 1;
            line.total = train_batches_.size();
            line.elapsed_seconds = std::chrono::duration<double>(
                                       std::chrono::steady_clock::now() - epoch_start)
                                       .count();
            print(MES::_inf, "{}", trainlog::format_batch_line(line));
        }
    }

    // 批节拍证据行（T3）：每 epoch 一条，随 cfg_.log 输出。批化档 forward_calls_delta
    // 约等于批数、batch_calls_delta 等于 n>1 批数 ⇒ 一次前向吃整批；MYLIB_V3_TRAIN_BATCH=0
    // 逃生开关下 forward_calls_delta 等于样本数、batch_calls_delta=0 ⇒ 逐样本节拍。
    // last_batched 是本 epoch 最后一个 n>1 批的读数（native/fallback 与批内 GPU 落点）。
    if (cfg_.log) {
        print(MES::_inf,
              "[trainer] epoch {} 批节拍: forward_calls_delta={} batch_calls_delta={} "
              "last_batched={} last_batch_gpu_fwd_cpu={}",
              epoch, session_->forward_calls() - fwd_calls_epoch_begin,
              session_->batch_stats().batch_calls - batch_calls_epoch_begin,
              saw_batched ? last_batched_summary : std::string("none"),
              last_batched_gpu_fwd_cpu);
    }

    st.batches = batch_losses.size();
    st.train_samples = total_samples;
    st.batch_losses = std::move(batch_losses);
    st.train_loss = (total_samples > 0)
                        ? epoch_loss / static_cast<float>(total_samples)
                        : 0.0f;
    if (has_kpt_ && total_samples > 0) {
        st.kpt_pose_loss = static_cast<float>(kpt_pose_sum / static_cast<double>(total_samples));
        st.kpt_vis_loss = static_cast<float>(kpt_vis_sum / static_cast<double>(total_samples));
        st.kpt_positive_anchors = kpt_pos_sum;
    }

    // ── 验证（v1 evaluate_loss 同口径：eval 模式、逐样本前向 + compute、不更新参数）──
    // T5：只控制「何时调用」，evaluate_val 的数值口径/采样语义不变。验证间隔条件：
    // evaluate_val && val_interval>0 && (epoch+1)%val_interval==0（1-based 轮次）；
    // 非验证轮不计算 val_loss（has_val=false），val_available 表示本轮是否具备验证数据。
    st.val_available = !val_indices_.empty() && cfg_.val_interval > 0;
    if (cfg_.evaluate_val && cfg_.val_interval > 0 &&
        ((epoch + 1) % cfg_.val_interval == 0) && !val_indices_.empty()) {
        auto val = evaluate_val();
        if (!val.ok()) {
            return mylib::result<EpochStats>::failure(
                mylib::error_code::invalid_argument, val.message());
        }
        st.val_loss = val.value().first;
        st.val_samples = val.value().second;
        st.has_val = val.value().second > 0;
    }

    st.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - epoch_start).count();

    if (history_.size() <= static_cast<std::size_t>(epoch)) {
        history_.resize(static_cast<std::size_t>(epoch) + 1);
    }
    history_[static_cast<std::size_t>(epoch)] = st;
    if (epoch + 1 > completed_epochs_) completed_epochs_ = epoch + 1;

    if (cfg_.log) {
        if (has_kpt_) {
            if (st.has_val) {
                print(MES::_inf,
                      "[trainer] epoch {}/{} 完成: train_loss={:.6f} val_loss={:.6f} lr={:.6f} "
                      "kpt_pose={:.6f} kpt_vis={:.6f} kpt_pos_anchors={} train_samples={} "
                      "val_samples={} batches={} 耗时={:.3f}s steps={}",
                      epoch, cfg_.epochs, st.train_loss, st.val_loss, st.lr,
                      st.kpt_pose_loss, st.kpt_vis_loss, st.kpt_positive_anchors,
                      st.train_samples, st.val_samples, st.batches, st.seconds, steps_);
            } else {
                print(MES::_inf,
                      "[trainer] epoch {}/{} 完成: train_loss={:.6f} lr={:.6f} "
                      "kpt_pose={:.6f} kpt_vis={:.6f} kpt_pos_anchors={} train_samples={} "
                      "batches={} 耗时={:.3f}s steps={}",
                      epoch, cfg_.epochs, st.train_loss, st.lr, st.kpt_pose_loss,
                      st.kpt_vis_loss, st.kpt_positive_anchors, st.train_samples, st.batches,
                      st.seconds, steps_);
            }
        } else if (st.has_val) {
            print(MES::_inf,
                  "[trainer] epoch {}/{} 完成: train_loss={:.6f} val_loss={:.6f} lr={:.6f} "
                  "train_samples={} val_samples={} batches={} 耗时={:.3f}s steps={}",
                  epoch, cfg_.epochs, st.train_loss, st.val_loss, st.lr, st.train_samples,
                  st.val_samples, st.batches, st.seconds, steps_);
        } else {
            print(MES::_inf,
                  "[trainer] epoch {}/{} 完成: train_loss={:.6f} lr={:.6f} train_samples={} "
                  "batches={} 耗时={:.3f}s steps={}",
                  epoch, cfg_.epochs, st.train_loss, st.lr, st.train_samples, st.batches,
                  st.seconds, steps_);
        }
    }

    // ── 定期检查点（v1 save_every 语义：每 N epoch 存一份）──────────────────────
    if (cfg_.save_every > 0 && !cfg_.checkpoint_dir.empty() &&
        (epoch + 1) % cfg_.save_every == 0) {
        const auto path = std::filesystem::path(cfg_.checkpoint_dir) /
                          ("v3_epoch_" + std::to_string(epoch + 1) + ".ckpt");
        auto saved = save_checkpoint(path);
        if (!saved.ok()) {
            return mylib::result<EpochStats>::failure(mylib::error_code::io_error,
                                                      saved.message());
        }
    }

    return mylib::result<EpochStats>::success(std::move(st));
}

mylib::result<std::vector<EpochStats>> Trainer::fit() {
    if (!valid()) {
        return mylib::result<std::vector<EpochStats>>::failure(
            mylib::error_code::invalid_argument, error_);
    }
    for (int e = completed_epochs_; e < cfg_.epochs; ++e) {
        auto r = train_epoch(e);
        if (!r.ok()) {
            return mylib::result<std::vector<EpochStats>>::failure(r.error(), r.message());
        }
    }
    return mylib::result<std::vector<EpochStats>>::success(history_);
}

// ==============================================================================
// 验证集损失（v1 DAGTrainer::evaluate_loss 同口径）
// ==============================================================================

mylib::result<std::pair<float, std::size_t>> Trainer::evaluate_val() {
    ::AI::neural_network::data::Dataset* vds = (val_ds_ != nullptr) ? val_ds_ : train_ds_;
    if (vds == nullptr) {
        return mylib::result<std::pair<float, std::size_t>>::success({0.0f, 0});
    }
    // eval 口径：v1 用非虚 set_eval_mode 切换 Yolov8Loss 的批分母消费门与分配器状态
    // 记忆，并把前向整表置 eval（BN 用 running 统计）；守卫保证任何早退都恢复训练态。
    // bridge 的损失实例是共用对象，训练器只读借用；compute 为非 const 接口（与 v1
    // dag_trainer 的 loss_fn_->compute 同款），故在此取非 const 指针
    EvalModeGuard guard;
    auto* eval_loss = const_cast<LossBase*>(bridge_->loss());
    guard.enter_eval(*plan_, dynamic_cast<::AI::neural_network::loss::Yolov8Loss*>(eval_loss));

    // 验证集自身的关键点元数据（独立 val_ds 时不能用训练集的 dswy_ 配 vds 的索引）。
    const ::AI::neural_network::data::DswyDataset* vdswy =
        has_kpt_ ? dynamic_cast<const ::AI::neural_network::data::DswyDataset*>(vds) : nullptr;
    double sum = 0.0;
    std::size_t count = 0;
    for (std::size_t idx : val_indices_) {
        auto sample = fetch(*vds, idx);
        if (!sample.ok()) continue;  // 与 v1 evaluate_loss 一致：单样本失败跳过
        auto value = std::move(sample).value();
        Tensor input = std::move(value.input);
        Tensor target = std::move(value.target);
        if (input.ndim() == 3) input = input.unsqueeze(0);
        Tensor det_pred;
        Tensor kpt_pred;
        auto fo = forward_outputs(input, det_pred, kpt_pred);
        if (!fo.ok()) continue;
        auto lv = eval_loss->compute(det_pred, target);
        if (!lv.ok()) continue;
        double sample_loss = static_cast<double>(lv.value());
        if (has_kpt_) {
            std::vector<float> kpt_dpred;
            float kp = 0.0f;
            float kv = 0.0f;
            std::uint64_t kpos = 0;
            auto kl = kpt_loss_step(kpt_pred, target, idx, kpt_dpred, kp, kv, kpos, vdswy);
            if (!kl.ok()) continue;
            sample_loss += static_cast<double>(kl.value());
        }
        sum += sample_loss;
        ++count;
    }
    if (count == 0) {
        return mylib::result<std::pair<float, std::size_t>>::failure(
            mylib::error_code::invalid_argument,
            err(kErrTrainerSample, "验证集无有效样本可评估（全部读取或前向失败）"));
    }
    return mylib::result<std::pair<float, std::size_t>>::success(
        {static_cast<float>(sum / static_cast<double>(count)), count});
}

// ==============================================================================
// 验证预览（T2：validation/epoch_N 拼图与检测指标的原始数据源）
// ==============================================================================

mylib::result<std::vector<ValPreviewItem>> Trainer::collect_val_preview(
    int epoch, std::size_t max_samples) {
    std::vector<ValPreviewItem> out;
    if (!valid()) {
        return mylib::result<std::vector<ValPreviewItem>>::failure(
            mylib::error_code::invalid_argument, error_);
    }

    // 取样池：val 划分非空取 val（索引与 evaluate_val 同源），空则回退训练集索引
    // （v1 dag_trainer.cpp:2665-2669 同口径：val 为空时回退到训练集抽样）
    ::AI::neural_network::data::Dataset* vds =
        (val_ds_ != nullptr) ? val_ds_ : train_ds_;
    std::vector<std::size_t> indices;
    if (!val_indices_.empty()) {
        indices = val_indices_;
    } else {
        for (const auto& batch : train_batches_) {
            indices.insert(indices.end(), batch.begin(), batch.end());
        }
    }
    if (vds == nullptr || indices.empty()) {
        return mylib::result<std::vector<ValPreviewItem>>::success(std::move(out));
    }

    // 洗牌与截断：与 v1 dag_trainer.cpp:2671-2674 逐语句同法（seed+epoch 可复现）
    std::mt19937 rng(cfg_.seed + static_cast<unsigned>(epoch));
    std::shuffle(indices.begin(), indices.end(), rng);
    if (max_samples > 0 && indices.size() > max_samples) {
        indices.resize(max_samples);
    }

    // eval 态前向：只切前向算子 eval（BN 用 running 统计），不触损失 eval 门
    // （预览不解码损失）；析构恢复训练态，与 evaluate_val 的守卫同款
    EvalModeGuard guard;
    guard.enter_eval(*plan_, nullptr);

    out.reserve(indices.size());
    for (std::size_t idx : indices) {
        auto sample = fetch(*vds, idx);
        if (!sample.ok()) continue;  // 与 evaluate_val 一致：单样本失败跳过
        auto value = std::move(sample).value();
        Tensor input = std::move(value.input);
        if (input.ndim() == 3) input = input.unsqueeze(0);
        auto pred = forward_det(input);
        if (!pred.ok()) continue;
        ValPreviewItem item;
        item.input = std::move(input);
        item.target = std::move(value.target);
        item.det_raw = std::move(pred).value();
        out.push_back(std::move(item));
    }
    return mylib::result<std::vector<ValPreviewItem>>::success(std::move(out));
}

// ==============================================================================
// 检查点
// ==============================================================================

std::vector<std::pair<std::string, std::vector<float>>> Trainer::parameter_snapshot() const {
    std::vector<std::pair<std::string, std::vector<float>>> out;
    out.reserve(params_.size());
    for (std::size_t i = 0; i < params_.size(); ++i) {
        const auto& v = params_[i]->value().values();
        out.emplace_back(param_names_[i], std::vector<float>(v.begin(), v.end()));
    }
    return out;
}

mylib::result<void> Trainer::save_checkpoint(const std::filesystem::path& path) const {
    if (!valid()) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument, error_);
    }
    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream f(path, std::ios::binary);
    if (!f) {
        return mylib::result<void>::failure(
            mylib::error_code::io_error,
            err(kErrTrainerCheckpoint, "无法写入检查点文件: " + path.string()));
    }
    auto w32 = [&f](std::uint32_t v) {
        f.write(reinterpret_cast<const char*>(&v), sizeof(v));
    };
    auto w64 = [&f](std::uint64_t v) {
        f.write(reinterpret_cast<const char*>(&v), sizeof(v));
    };
    auto wf32 = [&f](float v) {
        f.write(reinterpret_cast<const char*>(&v), sizeof(v));
    };
    auto wi32 = [&f](std::int32_t v) {
        f.write(reinterpret_cast<const char*>(&v), sizeof(v));
    };

    const bool stateful = optimizer_stateful();
    f.write(kMagic, sizeof(kMagic));
    w32(kVersion);
    w32((stateful ? kFlagStateful : 0u) | kFlagLossStateMissing);
    wf32(optimizer_->learning_rate());
    wi32(static_cast<std::int32_t>(completed_epochs_));
    w64(steps_);
    w32(static_cast<std::uint32_t>(params_.size()));
    w32(static_cast<std::uint32_t>(optimizer_key_.size()));
    f.write(optimizer_key_.data(), static_cast<std::streamsize>(optimizer_key_.size()));
    for (std::size_t i = 0; i < params_.size(); ++i) {
        const std::string& name = param_names_[i];
        const auto& values = params_[i]->value().values();
        w32(static_cast<std::uint32_t>(name.size()));
        f.write(name.data(), static_cast<std::streamsize>(name.size()));
        w64(static_cast<std::uint64_t>(values.size()));
        f.write(reinterpret_cast<const char*>(values.data()),
                static_cast<std::streamsize>(values.size() * sizeof(float)));
    }
    w32(kEndMark);
    if (!f) {
        return mylib::result<void>::failure(
            mylib::error_code::io_error,
            err(kErrTrainerCheckpoint, "检查点写入过程中失败: " + path.string()));
    }
    return mylib::result<void>::success();
}

namespace {

// BN 递归出现序（与前端 WeightBundle 的 running_mean/running_var 契约同源：
// BN 自身命中即停，复合算子按 sub_operators() 深度优先；见 frontend.h NodeWeights）
void collect_bn_in_tree(OperatorBase* op, std::vector<operators::BatchNormOperator*>& out) {
    if (!op) return;
    if (auto* bn = dynamic_cast<operators::BatchNormOperator*>(op)) {
        out.push_back(bn);  // BN 自身命中即停（与 bind_frontend_weights 同一遍历契约）
        return;
    }
    if (auto* comp = dynamic_cast<operators::CompositeOperator*>(op)) {
        for (auto& sub : comp->sub_operators()) collect_bn_in_tree(sub.get(), out);
    }
}

}  // namespace

mylib::result<void> Trainer::save_onnx(const std::filesystem::path& path,
                                       const frontend::OnnxExportOptions& opts,
                                       frontend::OnnxExportReport* report) const {
    if (!valid()) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument, error_);
    }
    if (!plan_) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            err(kErrTrainerExport, "训练计划未构建（装配失败），无法导出 ONNX"));
    }
    // 权重按计划节点名配对（= IR canonical 名；前端导出端按同名查表）。
    // 只取前向节点：损失节点没有算子实例，也不在产物图里。
    frontend::WeightBundle bundle;
    const ExecPlan& fp = plan_->plan;
    const std::size_t limit =
        std::min({fp.nodes.size(), fp.operators.size(), plan_->forward_node_count});
    for (std::size_t i = 0; i < limit; ++i) {
        frontend::NodeWeights nw;
        nw.node = fp.nodes[i].name;
        OperatorBase* op = fp.operators[i].get();
        if (op) {
            // params 与算子 parameters() 同序（前端契约，不按名字猜）
            for (Parameter* p : op->parameters()) {
                if (!p) continue;
                frontend::WeightTensor t;
                t.shape.assign(p->value().shape().begin(), p->value().shape().end());
                t.values.assign(p->value().values().begin(), p->value().values().end());
                nw.params.push_back(std::move(t));
            }
            std::vector<operators::BatchNormOperator*> bns;
            collect_bn_in_tree(op, bns);
            for (auto* bn : bns) {
                // shape 先算好再 copy（同一 shape 供 mean/var 两份 Tensor 复用）
                const std::vector<std::size_t> stat_shape{bn->running_mean().size()};
                frontend::WeightTensor m;
                m.shape = stat_shape;
                m.values.assign(bn->running_mean().begin(), bn->running_mean().end());
                nw.running_mean.push_back(std::move(m));
                frontend::WeightTensor v;
                v.shape = stat_shape;
                v.values.assign(bn->running_var().begin(), bn->running_var().end());
                nw.running_var.push_back(std::move(v));
            }
        }
        bundle.nodes.push_back(std::move(nw));
    }
    auto ex = frontend::export_ir_to_onnx(export_ir_, bundle, path, opts, report);
    if (!ex.ok()) {
        return mylib::result<void>::failure(
            ex.error(), err(kErrTrainerExport, "ONNX 导出失败（" + ex.message() + "）"));
    }
    return mylib::result<void>::success();
}

mylib::result<CheckpointInfo> Trainer::load_checkpoint(const std::filesystem::path& path,
                                                      bool exact_resume) {
    if (!valid()) {
        return mylib::result<CheckpointInfo>::failure(mylib::error_code::invalid_argument,
                                                      error_);
    }
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        return mylib::result<CheckpointInfo>::failure(
            mylib::error_code::io_error,
            err(kErrTrainerCheckpoint, "无法打开检查点文件: " + path.string()));
    }
    auto bad = [&](const std::string& what) {
        return mylib::result<CheckpointInfo>::failure(
            mylib::error_code::invalid_argument,
            err(kErrTrainerCheckpoint, "检查点 " + path.string() + " 非法: " + what));
    };
    auto r32 = [&f](std::uint32_t& v) {
        f.read(reinterpret_cast<char*>(&v), sizeof(v));
    };
    auto r64 = [&f](std::uint64_t& v) {
        f.read(reinterpret_cast<char*>(&v), sizeof(v));
    };
    auto rf32 = [&f](float& v) {
        f.read(reinterpret_cast<char*>(&v), sizeof(v));
    };
    auto ri32 = [&f](std::int32_t& v) {
        f.read(reinterpret_cast<char*>(&v), sizeof(v));
    };

    char magic[8] = {};
    f.read(magic, sizeof(magic));
    if (!f || std::memcmp(magic, kMagic, sizeof(kMagic)) != 0) {
        return bad("魔数不符（不是 v3 训练检查点）");
    }
    std::uint32_t version = 0;
    std::uint32_t flags = 0;
    float saved_lr = 0.0f;
    std::int32_t saved_epochs = 0;
    std::uint64_t saved_steps = 0;
    std::uint32_t param_count = 0;
    std::uint32_t key_len = 0;
    r32(version);
    r32(flags);
    rf32(saved_lr);
    ri32(saved_epochs);
    r64(saved_steps);
    r32(param_count);
    r32(key_len);
    if (!f) return bad("头部不完整");
    if (version != kVersion) {
        return bad("版本 " + std::to_string(version) + " 与当前 " +
                   std::to_string(kVersion) + " 不一致");
    }
    if (key_len == 0 || key_len > 32) return bad("优化器键长度非法");
    std::string saved_key(key_len, '\0');
    f.read(saved_key.data(), static_cast<std::streamsize>(key_len));
    if (!f) return bad("优化器键不完整");
    if (saved_key != optimizer_key_) {
        return bad("优化器键不一致（检查点 " + saved_key + " / 当前 " + optimizer_key_ + "）");
    }
    if ((flags & kFlagStateful) != 0) {
        // 如实拒绝：v1 training::Optimizer 无状态序列化接口，动量/Adam 矩/时间步缺失时
        // 续训不保证位精确，宁可确定性失败也不假装支持
        return mylib::result<CheckpointInfo>::failure(
            mylib::error_code::invalid_argument,
            err(kErrTrainerCheckpoint,
                std::string("有状态优化器拒绝续训（optimizer=") + saved_key +
                    (saved_key == "sgd" ? "，momentum>0" : "") +
                    "）：v1 training::Optimizer 不提供动量/一阶二阶矩/时间步的序列化接口，"
                    "检查点只含参数与步数，续训无法位精确；请改用无状态 SGD（momentum=0）"
                    "或先扩展优化器状态接口"));
    }
    if (param_count != static_cast<std::uint32_t>(params_.size())) {
        return bad("参数个数不一致（检查点 " + std::to_string(param_count) + " / 当前 " +
                   std::to_string(params_.size()) + "）");
    }
    // 全量读入并逐项校验，校验通过才应用（失败不留半恢复状态）
    std::vector<std::vector<float>> staged(params_.size());
    for (std::size_t i = 0; i < params_.size(); ++i) {
        std::uint32_t name_len = 0;
        r32(name_len);
        if (!f) return bad("第 " + std::to_string(i) + " 个参数名长度不完整");
        if (name_len != static_cast<std::uint32_t>(param_names_[i].size())) {
            return bad("第 " + std::to_string(i) + " 个参数名长度不一致（检查点 " +
                       std::to_string(name_len) + " / 当前 " +
                       std::to_string(param_names_[i].size()) + "）");
        }
        std::string name(name_len, '\0');
        f.read(name.data(), static_cast<std::streamsize>(name_len));
        if (!f) return bad("第 " + std::to_string(i) + " 个参数名不完整");
        if (name != param_names_[i]) {
            return bad("第 " + std::to_string(i) + " 个参数名不一致（检查点 " + name +
                       " / 当前 " + param_names_[i] + "）");
        }
        std::uint64_t count = 0;
        r64(count);
        const std::size_t expect = params_[i]->value().size();
        if (!f || count != static_cast<std::uint64_t>(expect)) {
            return bad("参数 " + name + " 的元素数不一致（检查点 " + std::to_string(count) +
                       " / 当前 " + std::to_string(expect) + "）");
        }
        staged[i].resize(expect);
        f.read(reinterpret_cast<char*>(staged[i].data()),
               static_cast<std::streamsize>(expect * sizeof(float)));
        if (!f) return bad("参数 " + name + " 的数值不完整");
    }
    std::uint32_t end_mark = 0;
    r32(end_mark);
    if (!f || end_mark != kEndMark) return bad("尾标不符（文件可能被截断）");

    // 位精确续训的能力闸：全部校验已通过、尚未应用任何参数时拒绝（不假装支持）
    if (exact_resume) {
        return mylib::result<CheckpointInfo>::failure(
            mylib::error_code::invalid_argument,
            err(kErrTrainerCheckpoint, kExactResumeMissing));
    }

    for (std::size_t i = 0; i < params_.size(); ++i) {
        auto& values = params_[i]->value().values();
        std::copy(staged[i].begin(), staged[i].end(), values.begin());
        params_[i]->zero_grad();
        // 外部写入权重同样要推进参数版本（与 init_params 后 touch 同一契约）：GPU 参数缓存
        // 按 version 判失效，不 touch 会让续训首步命中载入前的旧 GPU 权重。
        params_[i]->touch();
    }
    steps_ = saved_steps;
    if (saved_epochs >= 0) completed_epochs_ = saved_epochs;
    optimizer_->set_learning_rate(saved_lr);

    CheckpointInfo info;
    info.stateful_optimizer = false;
    info.exact_resume = false;
    info.note = kExactResumeMissing;
    info.optimizer = saved_key;
    info.steps = saved_steps;
    info.completed_epochs = saved_epochs;
    info.lr = saved_lr;
    info.parameters = params_.size();
    info.parameter_elements = param_elements_;
    if (cfg_.log) {
        print(MES::_inf, "[trainer] 检查点载入: {} epoch={} steps={} lr={} params={}",
              path.string(), saved_epochs, saved_steps, saved_lr, params_.size());
    }
    return mylib::result<CheckpointInfo>::success(info);
}

}  // namespace AI::neural_network::v3::train
