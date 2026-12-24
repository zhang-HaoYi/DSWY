// detect_head_operator.cpp - YOLOv8 检测头复合算子实现
// 实现 DetectHeadOperator 的 setup、forward_multi、dfl_decode、nms 和注册
//
// 实现要点：
// - setup 从 OperatorConfig 读取 in_channels_list/num_classes/reg_max/branch_depth
//   并为每个尺度创建分类头和回归头：
//     ├─ branch_depth=1（默认，位级保旧）：两个 1x1 Conv2d 头（与历史实现逐位一致）
//     └─ branch_depth=3（官方 YOLOv8 detect 头）：每分支
//        Conv3x3-BN-SiLU → Conv3x3-BN-SiLU → Conv1x1（末层无激活），
//        中间通道由 reg_branch_channels / cls_branch_channels 逐尺度配置，
//        缺省公式：reg = max(16, in_ch/4, reg_max)；cls = max(in_ch, min(num_classes, 100))
// - forward_multi：训练模式，将每个尺度输入通过对应 cls/reg 头，
//   拼接所有尺度的 flatten 输出为单个 Tensor
// - forward_multi_device（N2 阶段 1）：全 GPU 输入时 6 个 1x1 头经
//   forward_device 驻留 + detect_assemble shader 组装；非全 GPU / GPU 失败
//   回退纯 CPU 多输入（C1），不改 loss 公式 / TAA 语义
// - backward_gpu_multi_tensor：GPU 常驻多输出反向——disassemble 拆分 +
//   6 链 GPU 反向 + add_gpu 求和；失败回退 CPU backward_multi
// - dfl_decode：对 reg_max 维分布做 softmax 加权求和，解码为 bbox 坐标
// - nms：标准非极大值抑制（按 class_id 分组，IoU 抑制）
// - 全程 mylib::result，不抛异常

#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/operators/conv_bn_silu_operator.h"
#include "AI/neural_network/operators/elementwise_add_operator.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "AI/neural_network/gpu/shaders/detect_assemble_shader.h"
// P2：fp16/fp32 变体三轴选择（name 独立纪律收口）
#include "AI/neural_network/gpu/shaders/fp16_select.h"
// T4-R2：6 分支链线程并行（库内同款 runtime 线程池，禁止自建线程/async）
#include "thread/pool.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <any>
#include <exception>
#include <map>
#include <optional>
#include <sstream>

namespace AI::neural_network::operators {

// 反例实验静态开关：默认开（true）；false 时 supports_gpu 回落 false
bool DetectHeadOperator::gpu_enabled_for_test_ = true;

// ==============================================================================
// 配置参数提取辅助
// ==============================================================================

namespace {

// 从 OperatorConfig 提取 vector<int>
std::vector<int> get_int_vector_param(
    const OperatorConfig& config, const std::string& key,
    const std::vector<int>& default_val)
{
    auto it = config.params.find(key);
    if (it == config.params.end()) return default_val;
    try {
        if (auto p = std::any_cast<std::vector<int>>(&it->second)) {
            return *p;
        }
    } catch (...) {}
    return default_val;
}

// 从 OperatorConfig 提取 int
int get_int_param(
    const OperatorConfig& config, const std::string& key, int default_val)
{
    auto it = config.params.find(key);
    if (it == config.params.end()) return default_val;
    try {
        if (auto p = std::any_cast<int>(&it->second)) {
            return *p;
        }
        if (auto p = std::any_cast<double>(&it->second)) {
            return static_cast<int>(*p);
        }
    } catch (...) {}
    return default_val;
}

} // anonymous namespace

// ==============================================================================
// depth=3 分支容器（仅 setup 内使用，不对外暴露）
// ==============================================================================

namespace {

// 检测分支容器：持有 CBS(3x3)→CBS(3x3)→Conv1x1(无激活) 层链的复合算子。
// - CPU forward/backward：继承 CompositeOperator 默认链式逻辑（按序前向/逆序反向）
// - GPU forward_device：逐层转发（层间 GPU 张量 share_buffer 流转，层内自管理传输）；
//   任一中间层降级 CPU（无 GPU buffer）即整体失败，交由外层 detect head 回退纯 CPU
// - 参数收集/初始化/训练态级联：CompositeOperator 递归下沉（CBS 自身也是复合算子）
// - GPU 钩子（prologue/epilogue/sync）：递归下沉到各带参层
// - 全程 mylib::result，不抛异常
class BranchCompositeOperator : public CompositeOperator, public gpu::GpuOperator {
public:
    // 追加分支层（setup 构建期调用）
    void append_layer(std::shared_ptr<OperatorBase> layer) {
        add_sub_operator(std::move(layer));
    }

    std::string type() const override { return "detect_branch"; }

    // ── GPU 阶段 1：逐层 forward_device 转发 ──
    bool supports_gpu() const override { return true; }
    bool gpu_kernel_supported() const override { return true; }
    mylib::result<gpu::ComputeOutput> forward_device(
        const gpu::ComputeInput& in) override {
        const bool want_gpu = (compute_device() == compute::compute_device::RHI)
            && compute::compute_context::instance().available();
        const auto& subs = sub_operators();
        if (!want_gpu || subs.empty()) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::unavailable, "DetectBranch GPU 路径不可用或未构建");
        }
        // 设备一致性：目标设备下发给各层（层内按后层自管理传输）
        for (auto& sub : subs) {
            if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
                gop->set_compute_device(compute_device());
            }
        }
        // 逐层转发：中间层输出须保持 GPU（降级 CPU ⇒ 整链失败，外层统一回退）
        gpu::ComputeInput cur = in;
        for (size_t i = 0; i < subs.size(); ++i) {
            auto r = subs[i]->forward_device(cur);
            if (!r.ok()) {
                return mylib::result<gpu::ComputeOutput>::failure(
                    r.error(), "DetectBranch GPU: 层[" + std::to_string(i) +
                    "] 前向失败: " + r.message());
            }
            if (i + 1 == subs.size()) return r;   // 末层结果即分支输出
            if (!r.value().has_gpu()) {
                return mylib::result<gpu::ComputeOutput>::failure(
                    mylib::error_code::invalid_argument,
                    "DetectBranch GPU: 层[" + std::to_string(i) +
                    "] 降级 CPU（中间层须保持 GPU）");
            }
            cur = gpu::ComputeInput::from_gpu(r.value().gpu, r.value().layout);
        }
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, "DetectBranch GPU: 空层链");
    }

    // ── GPU 钩子递归下沉（各层为 CBS / Conv2d，均实现对应钩子）──
    void warm_prologue_params(LayoutKind layout) override {
        for (auto& sub : sub_operators()) {
            if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
                gop->warm_prologue_params(layout);
            }
        }
    }
    void flush_param_grads_to_parameters() override {
        for (auto& sub : sub_operators()) {
            if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
                gop->flush_param_grads_to_parameters();
            }
        }
    }
    void collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) override {
        for (auto& sub : sub_operators()) {
            if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
                gop->collect_pending_param_grads(out);
            }
        }
    }
    void finish_pending_param_grads(bool ok) override {
        for (auto& sub : sub_operators()) {
            if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
                gop->finish_pending_param_grads(ok);
            }
        }
    }
    void clear_pending_param_grads() override {
        for (auto& sub : sub_operators()) {
            if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
                gop->clear_pending_param_grads();
            }
        }
    }
    bool sync_cpu_backward_cache_from_gpu() override {
        for (auto& sub : sub_operators()) {
            if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
                if (!gop->sync_cpu_backward_cache_from_gpu()) return false;
            }
        }
        return true;
    }

    // ── GPU 常驻反向：逆序子链委托（照 ConvBnSiLU 模式）──
    // 不需自身 gpu_input_cache_：子链各自持有前向缓存；参数梯度由各层写 GPU
    // pending，经本容器钩子递归 collect/flush。任一层无 GPU 或失败即整体失败。
    mylib::result<gpu::GpuTensor> backward_gpu_tensor(
        const gpu::GpuTensor& grad_output) override {
        auto& ctx = compute::compute_context::instance();
        if (!ctx.available()) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::unavailable, "DetectBranch GPU 反向: 上下文不可用");
        }
        if (!grad_output.has_gpu_buffer() || grad_output.element_count() == 0) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::invalid_argument,
                "DetectBranch GPU 反向: grad_output 无有效 GPU 缓冲");
        }
        const auto& subs = sub_operators();
        if (subs.empty()) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::invalid_argument, "DetectBranch GPU 反向: 算子未构建");
        }
        // 设备一致性：与 forward_device 同向下发（反向入口不过 gpu_enabled() 门）
        for (auto& sub : subs) {
            if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
                gop->set_compute_device(compute_device());
            }
        }
        // 逆序委托：末层 → 首层；返回最终 g = 分支输入侧梯度
        auto g = grad_output;
        for (size_t ri = subs.size(); ri-- > 0;) {
            auto* gop = dynamic_cast<gpu::GpuOperator*>(subs[ri].get());
            if (!gop) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::unavailable,
                    "DetectBranch GPU 反向: 层[" + std::to_string(ri) + "] 不支持 GPU");
            }
            auto r = gop->backward_gpu_tensor(g);
            if (!r.ok()) {
                return mylib::result<gpu::GpuTensor>::failure(
                    r.error(), "DetectBranch GPU 反向: 层[" + std::to_string(ri) +
                    "] 失败: " + r.message());
            }
            if (!r.value().has_gpu_buffer()) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::invalid_argument,
                    "DetectBranch GPU 反向: 层[" + std::to_string(ri) +
                    "] 返回非 GPU 张量");
            }
            g = std::move(r).value();
        }
        return mylib::result<gpu::GpuTensor>::success(std::move(g));
    }
};

} // anonymous namespace

// T8-4：detect_head 内部构成探针（env 门控 MYLIB_DH_PROFILE=1；纯只读计时，
// 不改数值/顺序；未设该环境变量时不读时钟、不打印）。字段：
//   forward：各尺度 cls/reg 头前向 ms（两链各自整链）；backward：拆分/分支反向/求和 ms。
namespace {

inline bool dh_prof_enabled() {
    static const bool on = []() {
        const char* v = std::getenv("MYLIB_DH_PROFILE");
        return v != nullptr && v[0] == '1';
    }();
    return on;
}

// T9：阶段 C 头 dx 就地融合加开关（每调用读 env，缺省关、仅精确 "1" 开；按 T8 SANITIZE
// 先例，batch8 同窗 A/B 未能证明缺省开不劣：off 124.304 / on 124.471，+0.13% 噪声）。
// =1 且 DX12 + fp32 + 1..4 尺度时一次 dispatch 覆盖 ns 个尺度的 cls_dx += reg_dx（就地
// 写回 cls 缓冲，result 复用，省 ns 次分配与 ns-1 次 dispatch）；条件不满足或未开（缺省）
// 回退既有逐尺度 ElementwiseAddOperator::add_gpu(cls, reg) 新分配路径。
inline bool dh_bwd_add_fused_enabled() {
    const char* e = std::getenv("MYLIB_DH_BWD_ADD_FUSED");
    return e != nullptr && e[0] == '1' && e[1] == '\0';
}

struct DhProfTimer {
    bool on;
    std::chrono::steady_clock::time_point t0;
    explicit DhProfTimer(bool enabled) : on(enabled) {
        if (on) t0 = std::chrono::steady_clock::now();
    }
    double stop_ms() const {
        if (!on) return 0.0;
        return std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t0).count();
    }
};

} // anonymous namespace

// ==============================================================================
// setup：创建所有子算子
// ==============================================================================

mylib::result<void> DetectHeadOperator::setup(const OperatorConfig& config) {
    // 读取配置参数
    in_channels_list_ = get_int_vector_param(config, "in_channels_list", {});
    num_classes_ = get_int_param(config, "num_classes", 0);
    reg_max_ = get_int_param(config, "reg_max", 16);

    // 配置驱动：各尺度步长与 raw 输出块顺序（与 Yolov8Loss 解析同读，单一事实源）
    strides_ = get_int_vector_param(config, "strides", {8, 16, 32});
    auto bo_it = config.params.find("block_order");
    if (bo_it != config.params.end()) {
        try {
            if (auto s = std::any_cast<std::string>(&bo_it->second)) block_order_ = *s;
        } catch (...) {}
    }
    if (block_order_ != "reg_first" && block_order_ != "cls_first") {
        block_order_ = "cls_first";  // 未知顺序回退为历史布局
    }

    // 分支深度：1 = 单层 1x1 头（默认，位级保旧）；3 = 官方三层分支结构
    // （Conv3x3-BN-SiLU → Conv3x3-BN-SiLU → Conv1x1，末层无激活）。
    // 其他取值回退 1（静默降级语义：不报错，保持旧行为，避免阻塞加载）。
    branch_depth_ = get_int_param(config, "branch_depth", 1);
    if (branch_depth_ != 1 && branch_depth_ != 3) {
        branch_depth_ = 1;  // 非 1/3 一律回退单层 1x1（保旧）
    }

    // depth=3 时各尺度分支中间通道数（逐尺度）；缺省按官方公式逐尺度计算
    reg_branch_channels_ = get_int_vector_param(config, "reg_branch_channels", {});
    cls_branch_channels_ = get_int_vector_param(config, "cls_branch_channels", {});

    // 验证参数
    if (in_channels_list_.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::setup: in_channels_list 为空");
    }
    if (num_classes_ <= 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::setup: num_classes 必须 > 0");
    }
    if (reg_max_ <= 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::setup: reg_max 必须 > 0");
    }

    cls_heads_.clear();
    reg_heads_.clear();

    // 为每个尺度创建分类头和回归头
    for (size_t i = 0; i < in_channels_list_.size(); ++i) {
        size_t in_ch = static_cast<size_t>(in_channels_list_[i]);
        if (in_ch == 0) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "DetectHeadOperator::setup: in_channels_list[" +
                std::to_string(i) + "] 为 0");
        }

        if (branch_depth_ == 1) {
            // ── depth=1（默认，位级保旧）：单层 1x1 头 ──

            // 分类头：Conv2d(in_ch → num_classes, 1x1, stride=1, padding=0)
            // 使用无参构造 + setup(OperatorConfig) 路径，以注入 bias 初始化值
            // bias_init = -log((1-prior)/prior) ≈ -4.595（prior = 0.01）
            auto cls_head = std::make_shared<Conv2dOperator>();
            OperatorConfig cls_cfg;
            cls_cfg.params["in_channels"] = static_cast<int>(in_ch);
            cls_cfg.params["out_channels"] = num_classes_;
            cls_cfg.params["kernel_size"] = 1;
            cls_cfg.params["stride"] = 1;
            cls_cfg.params["padding"] = 0;
            cls_cfg.has_bias_init = true;
            cls_cfg.bias_init_value = -std::log((1.0f - 0.01f) / 0.01f);  // ≈ -4.5951
            auto cls_setup = cls_head->setup(cls_cfg);
            if (!cls_setup.ok()) {
                return mylib::result<void>::failure(
                    cls_setup.error(),
                    "DetectHeadOperator::setup: cls_head[" + std::to_string(i) +
                    "] setup 失败: " + cls_setup.error_string());
            }
            cls_heads_.push_back(cls_head);
            add_sub_operator(cls_head);

            // 回归头：Conv2d(in_ch → reg_max*4, 1x1, stride=1, padding=0)
            auto reg_head = std::make_shared<Conv2dOperator>(
                in_ch, static_cast<size_t>(reg_max_ * 4), 1, 1, 0);
            reg_heads_.push_back(reg_head);
            add_sub_operator(reg_head);
        } else {
            // ── depth=3（官方 YOLOv8 detect 头）：3x3-BN-SiLU → 3x3-BN-SiLU → 1x1 ──
            // 中间通道逐尺度解析（缺省公式见文件头说明）；长度不足处按公式补算
            auto resolve_ch = [i](std::vector<int>& ch_list, int fallback) -> int {
                if (static_cast<size_t>(i) < ch_list.size() && ch_list[i] > 0) {
                    return ch_list[i];
                }
                // 长度不足（或该尺度值非法）：按缺省公式补算并就地扩展
                if (ch_list.size() <= i) ch_list.resize(i + 1, fallback);
                else ch_list[i] = fallback;
                return fallback;
            };
            const int reg_ch = resolve_ch(reg_branch_channels_,
                std::max({16, static_cast<int>(in_ch) / 4, reg_max_}));
            const int cls_ch = resolve_ch(cls_branch_channels_,
                std::max(static_cast<int>(in_ch), std::min(num_classes_, 100)));

            // 分类分支容器：CBS(3x3, in→cls_ch) → CBS(3x3, cls_ch→cls_ch)
            //              → Conv1x1(cls_ch→num_classes，末层无激活，保留 bias 注入)
            // CBS 自身是 CompositeOperator（parameters()/set_training/init_params 递归），
            // 直接 append 进容器即可；容器再 add_sub_operator 注册到本算子（参数/
            // GPU 钩子经容器递归下沉）。forward_multi 的 heads[i]->forward 即整链展开。
            auto cls_branch = std::make_shared<BranchCompositeOperator>();
            {
                OperatorConfig cbs1_cfg;
                cbs1_cfg.params["in_channels"] = static_cast<int>(in_ch);
                cbs1_cfg.params["out_channels"] = cls_ch;
                cbs1_cfg.params["kernel_size"] = 3;
                cbs1_cfg.params["stride"] = 1;
                cbs1_cfg.params["padding"] = 1;
                auto cbs1 = std::make_shared<ConvBnSiLUOperator>();
                auto cbs1_r = cbs1->setup(cbs1_cfg);
                if (!cbs1_r.ok()) {
                    return mylib::result<void>::failure(
                        cbs1_r.error(),
                        "DetectHeadOperator::setup: cls_head[" + std::to_string(i) +
                        "] cbs1 setup 失败: " + cbs1_r.error_string());
                }
                cls_branch->append_layer(cbs1);

                OperatorConfig cbs2_cfg;
                cbs2_cfg.params["in_channels"] = cls_ch;
                cbs2_cfg.params["out_channels"] = cls_ch;
                cbs2_cfg.params["kernel_size"] = 3;
                cbs2_cfg.params["stride"] = 1;
                cbs2_cfg.params["padding"] = 1;
                auto cbs2 = std::make_shared<ConvBnSiLUOperator>();
                auto cbs2_r = cbs2->setup(cbs2_cfg);
                if (!cbs2_r.ok()) {
                    return mylib::result<void>::failure(
                        cbs2_r.error(),
                        "DetectHeadOperator::setup: cls_head[" + std::to_string(i) +
                        "] cbs2 setup 失败: " + cbs2_r.error_string());
                }
                cls_branch->append_layer(cbs2);

                // 末层 1x1（无激活）：Conv2d 经 setup(OperatorConfig) 注入 bias 初始化
                // bias_init = -log((1-prior)/prior) ≈ -4.595（prior = 0.01）
                auto cls_tail = std::make_shared<Conv2dOperator>();
                OperatorConfig cls_tail_cfg;
                cls_tail_cfg.params["in_channels"] = cls_ch;
                cls_tail_cfg.params["out_channels"] = num_classes_;
                cls_tail_cfg.params["kernel_size"] = 1;
                cls_tail_cfg.params["stride"] = 1;
                cls_tail_cfg.params["padding"] = 0;
                cls_tail_cfg.has_bias_init = true;
                cls_tail_cfg.bias_init_value = -std::log((1.0f - 0.01f) / 0.01f);  // ≈ -4.5951
                auto cls_tail_r = cls_tail->setup(cls_tail_cfg);
                if (!cls_tail_r.ok()) {
                    return mylib::result<void>::failure(
                        cls_tail_r.error(),
                        "DetectHeadOperator::setup: cls_head[" + std::to_string(i) +
                        "] tail setup 失败: " + cls_tail_r.error_string());
                }
                cls_branch->append_layer(cls_tail);
            }
            cls_heads_.push_back(cls_branch);
            add_sub_operator(cls_branch);

            // 回归分支容器：CBS(3x3, in→reg_ch) → CBS(3x3, reg_ch→reg_ch)
            //              → Conv1x1(reg_ch→reg_max*4，末层无激活，无 bias 注入)
            auto reg_branch = std::make_shared<BranchCompositeOperator>();
            {
                OperatorConfig rbs1_cfg;
                rbs1_cfg.params["in_channels"] = static_cast<int>(in_ch);
                rbs1_cfg.params["out_channels"] = reg_ch;
                rbs1_cfg.params["kernel_size"] = 3;
                rbs1_cfg.params["stride"] = 1;
                rbs1_cfg.params["padding"] = 1;
                auto rbs1 = std::make_shared<ConvBnSiLUOperator>();
                auto rbs1_r = rbs1->setup(rbs1_cfg);
                if (!rbs1_r.ok()) {
                    return mylib::result<void>::failure(
                        rbs1_r.error(),
                        "DetectHeadOperator::setup: reg_head[" + std::to_string(i) +
                        "] cbs1 setup 失败: " + rbs1_r.error_string());
                }
                reg_branch->append_layer(rbs1);

                OperatorConfig rbs2_cfg;
                rbs2_cfg.params["in_channels"] = reg_ch;
                rbs2_cfg.params["out_channels"] = reg_ch;
                rbs2_cfg.params["kernel_size"] = 3;
                rbs2_cfg.params["stride"] = 1;
                rbs2_cfg.params["padding"] = 1;
                auto rbs2 = std::make_shared<ConvBnSiLUOperator>();
                auto rbs2_r = rbs2->setup(rbs2_cfg);
                if (!rbs2_r.ok()) {
                    return mylib::result<void>::failure(
                        rbs2_r.error(),
                        "DetectHeadOperator::setup: reg_head[" + std::to_string(i) +
                        "] cbs2 setup 失败: " + rbs2_r.error_string());
                }
                reg_branch->append_layer(rbs2);

                auto reg_tail = std::make_shared<Conv2dOperator>(
                    static_cast<size_t>(reg_ch), static_cast<size_t>(reg_max_ * 4), 1, 1, 0);
                reg_branch->append_layer(reg_tail);
            }
            reg_heads_.push_back(reg_branch);
            add_sub_operator(reg_branch);
        }
    }

    return mylib::result<void>::success();
}

// ==============================================================================
// forward：单输入兼容接口（不做实际计算）
// ==============================================================================

mylib::result<Tensor> DetectHeadOperator::forward(const Tensor& /*input*/) {
    return mylib::result<Tensor>::failure(
        mylib::error_code::unsupported,
        "DetectHeadOperator::forward: 请使用 forward_multi 处理多尺度输入");
}

// ==============================================================================
// forward_multi：训练模式前向传播
// ==============================================================================

mylib::result<Tensor> DetectHeadOperator::forward_multi(
    const std::vector<Tensor>& inputs)
{
    // CPU 前向入口：本轮非 GPU 驻留，sync 走「无需取回」分支（C1）
    gpu_forward_valid_ = false;

    // 前置检查
    if (cls_heads_.empty() || reg_heads_.empty()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::forward_multi: 算子未 setup");
    }
    if (inputs.size() != in_channels_list_.size()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::forward_multi: 输入数量(" +
            std::to_string(inputs.size()) + ")与尺度数量(" +
            std::to_string(in_channels_list_.size()) + ")不匹配");
    }

    // 验证输入形状
    for (size_t i = 0; i < inputs.size(); ++i) {
        if (inputs[i].ndim() != 4) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "DetectHeadOperator::forward_multi: 输入须为 4D [N,C,H,W]，" +
                std::to_string(i) + " 维度数为 " +
                std::to_string(inputs[i].ndim()));
        }
        if (static_cast<int>(inputs[i].dim(1)) != in_channels_list_[i]) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "DetectHeadOperator::forward_multi: inputs[" +
                std::to_string(i) + "] 通道数(" +
                std::to_string(inputs[i].dim(1)) + ")与期望(" +
                std::to_string(in_channels_list_[i]) + ")不匹配");
        }
    }

    size_t batch_size = inputs[0].dim(0);
    const bool reg_first = (block_order_ == "reg_first");
    const size_t cls_out = static_cast<size_t>(num_classes_);
    const size_t reg_out = static_cast<size_t>(reg_max_) * 4;

    // 缓存各尺度输入形状 [N,C,H,W]（供 backward 拆分 4D 梯度，消灭尺寸反推）
    cached_input_shapes_.clear();
    for (size_t i = 0; i < inputs.size(); ++i) {
        cached_input_shapes_.push_back({inputs[i].dim(0), inputs[i].dim(1),
                                        inputs[i].dim(2), inputs[i].dim(3)});
    }

    // 1) 逐尺度整 batch 子头前向（depth=1：单层 1x1 Conv；depth=3：BranchComposite
    //    整链自动展开）：[N, C_in, H, W] → cls[N, num_classes, H, W] 与
    //    reg[N, reg_max*4, H, W]（forward 为虚接口，heads_ 装 Conv2d 或分支容器均可）
    const bool dh_prof = dh_prof_enabled();
    double dh_ms_cls = 0.0, dh_ms_reg = 0.0, dh_ms_pack = 0.0;
    std::vector<Tensor> cls_fwd(inputs.size()), reg_fwd(inputs.size());
    std::vector<size_t> spatial_per_scale(inputs.size());
    for (size_t i = 0; i < inputs.size(); ++i) {
        spatial_per_scale[i] = inputs[i].dim(2) * inputs[i].dim(3);
        {
            DhProfTimer tp(dh_prof);
            auto c = cls_heads_[i]->forward(inputs[i]);
            dh_ms_cls += tp.stop_ms();
            if (!c.ok()) {
                return mylib::result<Tensor>::failure(c.error(),
                    "DetectHeadOperator::forward_multi: cls_heads[" + std::to_string(i) +
                    "] forward 失败: " + c.error_string());
            }
            cls_fwd[i] = std::move(c.value());
        }
        {
            DhProfTimer tp(dh_prof);
            auto r = reg_heads_[i]->forward(inputs[i]);
            dh_ms_reg += tp.stop_ms();
            if (!r.ok()) {
                return mylib::result<Tensor>::failure(r.error(),
                    "DetectHeadOperator::forward_multi: reg_heads[" + std::to_string(i) +
                    "] forward 失败: " + r.error_string());
            }
            reg_fwd[i] = std::move(r.value());
        }
    }

    // 2) 按「样本外层 + 尺度内层 + [reg|cls]（按块顺序）」组装 1D 输出
    const size_t per_scale_total = reg_out + cls_out;
    size_t total_per_sample = 0;
    for (size_t i = 0; i < inputs.size(); ++i) {
        total_per_sample += per_scale_total * spatial_per_scale[i];
    }
    core::aligned_vector<float> out_buf(static_cast<size_t>(batch_size) * total_per_sample);
    float* ob = out_buf.data();
    {
        DhProfTimer tp(dh_prof);
        for (size_t n = 0; n < static_cast<size_t>(batch_size); ++n) {
            for (size_t i = 0; i < inputs.size(); ++i) {
                size_t sp = spatial_per_scale[i];
                const float* cs = cls_fwd[i].data() + n * cls_out * sp;
                const float* rs = reg_fwd[i].data() + n * reg_out * sp;
                if (reg_first) {
                    std::copy(rs, rs + reg_out * sp, ob); ob += reg_out * sp;
                    std::copy(cs, cs + cls_out * sp, ob); ob += cls_out * sp;
                } else {
                    std::copy(cs, cs + cls_out * sp, ob); ob += cls_out * sp;
                    std::copy(rs, rs + reg_out * sp, ob); ob += reg_out * sp;
                }
            }
        }
        dh_ms_pack = tp.stop_ms();
    }

    if (dh_prof) {
        std::fprintf(stderr, "[dh-prof] fwd cls=%.3f reg=%.3f pack=%.3f n=%zu\n",
                     dh_ms_cls, dh_ms_reg, dh_ms_pack, inputs.size());
    }

    Tensor output({out_buf.size()}, out_buf);
    return mylib::result<Tensor>::success(std::move(output));
}

// backward：不适用（DetectHead 有 3 个输入，应使用 backward_multi）
mylib::result<Tensor> DetectHeadOperator::backward(
    const Tensor& grad_output)
{
    // DetectHead 是多输入算子，backward 接口无法正确分发梯度到3个上游。
    // DAGTrainer 会直接调用 backward_multi，此方法仅作为接口兼容。
    core::aligned_vector<float> zero_grad(grad_output.size(), 0.0f);
    return mylib::result<Tensor>::success(Tensor(grad_output.shape(), std::move(zero_grad)));
}

// ==============================================================================
// backward_multi：按块顺序将 1D flat 梯度拆分回各尺度特征图的 4D 梯度
// 依赖 forward_multi 缓存的各尺度输入形状（cached_input_shapes_），不再尺寸反推。
// 通过子头 backward（depth=1：单层 1x1 Conv；depth=3：分支容器逆序链）整 batch
// 回传子头权重梯度 + 上游 4D 梯度。
// ==============================================================================

// T4-R1 阶段二次打点观察器（纯观测零语义，只加不改语义）：
// 顺序 lap 记录「相邻两个 lap 点之间」的独占耗时，动态键 "t4_dh_<phase>"
// （precheck / split / branch_bwd / sum），嵌套于外层
// bwd_cpu_multi_detect_head（dag_trainer.cpp）之内 ⇒ 外层析构时自动把本键
// 扣成自己的残差，Σ全部分段键守恒、[vram-attr] remainder 不变。
// 口径与 dag_trainer.cpp 的 attr_segment_timer 一致：段墙钟 − 区间内其余
// 分段键增量（本区间为纯 CPU 代码，实际增量恒 0，仍保留扣除以防未来嵌套）。
// 亚毫秒按微秒携带跨 lap 累计（note_segment_ms 是 ms 口径），防止每步不足
// 1ms 的小阶段（split/sum）被逐次截断成 0。注意：precheck 段恒 <1ms，
// 携带值在 run 结束前不足 1ms 时不出现在日志（属预期，非漏账）。
namespace {

struct t4_dh_watch {
    std::chrono::steady_clock::time_point t0_;
    std::map<std::string, uint64_t> s0_;

    t4_dh_watch()
        : t0_(std::chrono::steady_clock::now()),
          s0_(diagnostics::gpu_segment_ms()) {}

    // 记录 [上次 lap, 现在] 区间到 key（独占口径 + 微秒携带）
    void lap(const char* key) {
        const auto t1 = std::chrono::steady_clock::now();
        const auto s1 = diagnostics::gpu_segment_ms();
        const uint64_t wall_us = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0_).count());
        uint64_t inner_us = 0;
        for (const auto& kv : s1) {
            if (kv.first == key) continue;  // 本键自身历史累计不参与扣除
            auto it = s0_.find(kv.first);
            const uint64_t before = (it == s0_.end()) ? 0ull : it->second;
            if (kv.second > before) inner_us += (kv.second - before) * 1000ull;
        }
        const uint64_t excl_us = wall_us > inner_us ? wall_us - inner_us : 0ull;
        // 亚毫秒携带：整毫秒才落账 note_segment_ms，余数留待下一次同键 lap
        static thread_local std::map<std::string, uint64_t> frac_us;
        uint64_t& carry = frac_us[key];
        carry += excl_us;
        const uint64_t note = carry / 1000ull;
        if (note > 0) {
            diagnostics::note_segment_ms(key, note);
            carry -= note * 1000ull;
        }
        t0_ = t1;
        s0_ = diagnostics::gpu_segment_ms();  // 记账后再取快照：下一区间不误扣本键
    }
};

// 链任务 TLS 自嵌套守卫：worker 内若重入 backward_multi，入口据此改走串行，
// 防「池任务内提交-等待」死锁；RAII 保证异常路径也复位（复位缺失只降级为常驻串行）。
struct t_dh_chain_guard {
    bool& flag;
    explicit t_dh_chain_guard(bool& f) : flag(f) { flag = true; }
    ~t_dh_chain_guard() { flag = false; }
};

} // anonymous namespace

mylib::result<std::vector<Tensor>> DetectHeadOperator::backward_multi(
    const Tensor& grad_output)
{
    if (cls_heads_.empty() || reg_heads_.empty()) {
        return mylib::result<std::vector<Tensor>>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::backward_multi: 算子未 setup");
    }
    if (cached_input_shapes_.empty()) {
        return mylib::result<std::vector<Tensor>>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::backward_multi: 需先调用 forward_multi（未缓存输入形状）");
    }

    // T4-R1 阶段打点起点（其上的两个前置校验错误路径不计，属零头）
    t4_dh_watch w;
    const bool dh_prof = dh_prof_enabled();
    double dh_ms_split = 0.0, dh_ms_branch = 0.0, dh_ms_sum = 0.0;
    const auto dh_t0 = std::chrono::steady_clock::now();

    const size_t num_scales = cached_input_shapes_.size();
    const size_t N = cached_input_shapes_[0][0];
    const size_t cls_out = static_cast<size_t>(num_classes_);
    const size_t reg_out = static_cast<size_t>(reg_max_) * 4;
    const bool reg_first = (block_order_ == "reg_first");
    const float* gd = grad_output.data();
    const size_t grad_size = grad_output.size();

    // 各尺度空间大小与期望梯度总长（与 forward_multi 组装布局一致）
    std::vector<size_t> sp(num_scales);
    size_t total = 0;
    for (size_t s = 0; s < num_scales; ++s) {
        sp[s] = cached_input_shapes_[s][2] * cached_input_shapes_[s][3];
        total += N * (cls_out + reg_out) * sp[s];
    }
    if (grad_size < total) {
        return mylib::result<std::vector<Tensor>>::failure(
            mylib::error_code::invalid_argument,
            "DetectHeadOperator::backward_multi: 梯度规模不一致（" +
            std::to_string(grad_size) + " < " + std::to_string(total) + "）");
    }
    w.lap("t4_dh_precheck");  // T4-R1：前置校验 + 各尺度规模计算

    // ===== 阶段1（串行）：各尺度 1D 梯度拆分 → 4D cls/reg 输入梯度 =====
    // 拆分只读 grad_output、只写各尺度私有缓冲 ⇒ 先全部拆完再进链阶段，与原
    // 「逐尺度拆一条跑一条」位级等价（仅时序前移，计算值不变；split 合计 <0.5% 不动）。
    std::vector<Tensor> cls4d_v(num_scales);
    std::vector<Tensor> reg4d_v(num_scales);
    for (size_t s = 0; s < num_scales; ++s) {
        const size_t H = cached_input_shapes_[s][2];
        const size_t W = cached_input_shapes_[s][3];
        const size_t sps = sp[s];
        core::aligned_vector<float> cls_g(N * cls_out * sps, 0.0f);
        core::aligned_vector<float> reg_g(N * reg_out * sps, 0.0f);

        // 从 1D 梯度按「样本外层 + 尺度内层 + [reg|cls]」提取第 s 尺度的 cls/reg 梯度
        size_t pos = 0;
        for (size_t n = 0; n < N; ++n) {
            for (size_t q = 0; q < num_scales; ++q) {
                const size_t qs = sp[q];
                if (q == s) {
                    if (reg_first) {
                        std::copy(gd + pos, gd + pos + reg_out * qs,
                                  reg_g.data() + n * reg_out * qs);
                        std::copy(gd + pos + reg_out * qs, gd + pos + (reg_out + cls_out) * qs,
                                  cls_g.data() + n * cls_out * qs);
                    } else {
                        std::copy(gd + pos, gd + pos + cls_out * qs,
                                  cls_g.data() + n * cls_out * qs);
                        std::copy(gd + pos + cls_out * qs, gd + pos + (cls_out + reg_out) * qs,
                                  reg_g.data() + n * reg_out * qs);
                    }
                }
                pos += (cls_out + reg_out) * qs;
            }
        }
        // 子头整 batch 反向的输入：[N, out_ch, H, W]（装配体与原实现逐 token 一致）
        cls4d_v[s] = Tensor({N, cls_out, H, W}, std::move(cls_g));
        reg4d_v[s] = Tensor({N, reg_out, H, W}, std::move(reg_g));
    }
    w.lap("t4_dh_split");  // T4-R1：零填充分配 + 1D→各尺度 cls/reg 梯度提取拷贝（全尺度合计）
    if (dh_prof) {
        dh_ms_split = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - dh_t0).count();
    }

    // ===== 阶段2：6 条链反向（每尺度 cls 链 + reg 链）—— 池并行，条件不满足即串行兜底 =====
    // 位级等价前提（T4-R1 静态核验）：6 链为完全独立实例、参数梯度私有、链间无共享可变
    // 状态，core::gemm 单线程无内部并行 ⇒ 并行只改「何时跑」，每链计算代码逐 token 不动。
    // 汇合约束：每尺度 dx_cls+dx_reg 求和全部推迟到阶段3（该尺度双链都完成后）串行执行，
    // 顺序与 result 槽位与原实现一致；trainer 的 sync_cpu_backward_cache 预同步在本函数
    // 之前（dag_trainer.cpp:1403），worker 内不会懒下载 GPU。
    // 重入结构保证：本函数唯一调用链 = DAGTrainer::backward_once（主线程串行逆拓扑，
    // dag_trainer.cpp:1429），不会从池 worker 进入；t_dh_in_chain 仅兜底链任务自嵌套重入。
    static thread_local bool t_dh_in_chain = false;
    auto& pool = thread::get_pool();
    const size_t n_chains = num_scales * 2;  // 每尺度 2 链（cls + reg）
    const bool use_parallel = n_chains > 1 && pool.is_initialized() && !t_dh_in_chain;

    std::vector<std::optional<mylib::result<Tensor>>> outs(n_chains);
    std::vector<std::exception_ptr> exs(n_chains);
    size_t submitted = 0;
    if (use_parallel) {
        std::vector<thread::task_token<mylib::result<Tensor>>> tokens;
        tokens.reserve(n_chains);
        try {
            for (size_t i = 0; i < n_chains; ++i) {
                const size_t s = i >> 1;
                const bool is_reg = (i & 1) != 0;
                // 捕获指针而非 move：提交中途失败时输入槽仍可供串行兜底复用
                tokens.push_back(pool.submit(
                    [this, s, is_reg, &cls4d_v, &reg4d_v]() -> mylib::result<Tensor> {
                        t_dh_chain_guard guard(t_dh_in_chain);
                        return is_reg ? reg_heads_[s]->backward(reg4d_v[s])
                                      : cls_heads_[s]->backward(cls4d_v[s]);
                    }));
                ++submitted;
            }
        } catch (...) {
            // 提交失败兜底：已入队任务不可取消、其结果不得丢弃 ⇒ 先收割（防 worker
            // 仍引用本帧局部变量时栈展开悬垂），未入队部分退回下方串行内联。
        }
        for (size_t i = 0; i < submitted; ++i) {
            // 屏障：全部已入队链收割完才进汇合段；worker 异常经 promise 汇入 exs
            // 不吞，按原序在汇合段上抛（原串行语义：异常直接传播出本函数）。
            try {
                outs[i].emplace(tokens[i].get());
            } catch (...) {
                exs[i] = std::current_exception();
            }
        }
    }
    // 串行内联（池未初始化 / 自嵌套重入 / 提交失败的未入队部分）：原序执行、即败即止
    for (size_t i = submitted; i < n_chains; ++i) {
        bool prior_bad = false;
        for (size_t j = 0; j < i; ++j) {
            if (exs[j] || (outs[j] && !outs[j]->ok())) { prior_bad = true; break; }
        }
        if (prior_bad) {
            // 前序链已坏 ⇒ 后续链按原串行语义不再执行；占位仅为槽位完整，
            // 汇合扫描必先命中前序坏槽，本占位分支结构上不可达
            outs[i].emplace(mylib::result<Tensor>::failure(
                mylib::error_code::internal_error, "未执行（前序链已失败）"));
            continue;
        }
        const size_t s = i >> 1;
        const bool is_reg = (i & 1) != 0;
        try {
            outs[i].emplace(is_reg ? reg_heads_[s]->backward(reg4d_v[s])
                                   : cls_heads_[s]->backward(cls4d_v[s]));
        } catch (...) {
            exs[i] = std::current_exception();
        }
    }
    w.lap("t4_dh_branch_bwd");  // T4-R1：6 条分支链逆序反向（并行=屏障墙钟；键与口径不变）
    const auto dh_t1 = std::chrono::steady_clock::now();
    if (dh_prof) {
        dh_ms_branch = std::chrono::duration<double, std::milli>(dh_t1 - dh_t0).count() - dh_ms_split;
    }

    // ===== 阶段3：汇合 —— 逐尺度双链确认 + dx 求和 + result 装配（原序原槽位） =====
    std::vector<Tensor> result;
    result.reserve(num_scales);
    for (size_t s = 0; s < num_scales; ++s) {
        const size_t ic = s * 2;
        const size_t ir = ic + 1;
        // 错误优先序与原实现一致（按尺度升序、先 cls 后 reg，首个失败即报）
        if (exs[ic]) std::rethrow_exception(exs[ic]);
        if (!outs[ic]->ok()) {
            return mylib::result<std::vector<Tensor>>::failure(outs[ic]->error(),
                "DetectHeadOperator::backward_multi: cls_heads[" + std::to_string(s) +
                "] backward 失败: " + outs[ic]->error_string());
        }
        if (exs[ir]) std::rethrow_exception(exs[ir]);
        if (!outs[ir]->ok()) {
            return mylib::result<std::vector<Tensor>>::failure(outs[ir]->error(),
                "DetectHeadOperator::backward_multi: reg_heads[" + std::to_string(s) +
                "] backward 失败: " + outs[ir]->error_string());
        }
        // 该尺度特征图同时是 cls 与 reg 头的输入，上游梯度为二者之和（双链完成后串行）
        auto sum = outs[ic]->value().add(outs[ir]->value());
        if (!sum.ok()) {
            return mylib::result<std::vector<Tensor>>::failure(sum.error(),
                "DetectHeadOperator::backward_multi: dx 累加失败: " + sum.message());
        }
        result.push_back(sum.value());
        w.lap("t4_dh_sum");  // T4-R1：per-scale 汇合（dx_cls+dx_reg）+ 结果装配
    }

    if (dh_prof) {
        dh_ms_sum = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - dh_t1).count();
        std::fprintf(stderr, "[dh-prof] bwd split=%.3f branch=%.3f sum=%.3f\n",
                     dh_ms_split, dh_ms_branch, dh_ms_sum);
    }

    return mylib::result<std::vector<Tensor>>::success(std::move(result));
}

// ==============================================================================
// backward_gpu_multi_tensor：GPU 常驻多输出反向（三阶段）
// 阶段 A：disassemble shader 把 flat 梯度拆回各尺度 cls/reg 头梯度（双射全量覆盖）
// 阶段 B：逐尺度 cls/reg 子链 GPU 反向（depth=1 Conv2d / depth=3 BranchComposite）
// 阶段 C：ElementwiseAddOperator::add_gpu 逐尺度求和 → result[s]
// 失败即整体失败（trainer clear_pending 下沉清理已写 pending）；成功返回 ns 份
// 持 GPU 缓冲的输入侧梯度（不下载）。
// ==============================================================================

mylib::result<std::vector<gpu::GpuTensor>>
DetectHeadOperator::backward_gpu_multi_tensor(const gpu::GpuTensor& grad_output) {
    auto fail = [](mylib::error_code ec, const std::string& msg)
        -> mylib::result<std::vector<gpu::GpuTensor>> {
        return mylib::result<std::vector<gpu::GpuTensor>>::failure(ec, msg);
    };

    // ── 守卫（前缀 "DetectHead backward"）──
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return fail(mylib::error_code::unavailable,
                    "DetectHead backward: GPU 上下文不可用");
    }
    if (!grad_output.has_gpu_buffer() || grad_output.element_count() == 0) {
        return fail(mylib::error_code::invalid_argument,
                    "DetectHead backward: grad_output 未持 GPU 缓冲或元素数为 0");
    }
    if (cached_input_shapes_.empty()) {
        return fail(mylib::error_code::invalid_argument,
                    "DetectHead backward: 未找到前向缓存，请先调用 forward_multi");
    }
    if (cls_heads_.empty() || reg_heads_.empty()) {
        return fail(mylib::error_code::invalid_argument,
                    "DetectHead backward: 算子未 setup");
    }
    const size_t n_inputs = cached_input_shapes_.size();
    // disassemble 绑定面 8 头槽（4 尺度，u0=flat + u1..u8），与 assemble 前向
    // ns<=4 对称——本反向路径支持 1..4 尺度，>4 仍回退 CPU backward_multi
    if (n_inputs == 0 || n_inputs > 4) {
        return fail(mylib::error_code::invalid_argument,
                    "DetectHead backward: GPU 多输出反向支持尺度数 1..4，当前 " +
                    std::to_string(n_inputs));
    }

    // 与 CPU backward_multi 同构的几何计算
    const size_t N = cached_input_shapes_[0][0];
    const size_t cls_out = static_cast<size_t>(num_classes_);
    const size_t reg_out = static_cast<size_t>(reg_max_) * 4;
    const bool reg_first = (block_order_ == "reg_first");
    std::vector<size_t> sp(n_inputs);
    size_t total = 0;
    for (size_t s = 0; s < n_inputs; ++s) {
        sp[s] = cached_input_shapes_[s][2] * cached_input_shapes_[s][3];
        total += N * (cls_out + reg_out) * sp[s];
    }
    const size_t grad_size = grad_output.element_count();
    if (grad_size < total) {
        return fail(mylib::error_code::invalid_argument,
                    "DetectHead backward: 梯度规模不一致（" +
                    std::to_string(grad_size) + " < " + std::to_string(total) + "）");
    }
    size_t total_per_sample = 0;
    for (size_t s = 0; s < n_inputs; ++s) {
        total_per_sample += (cls_out + reg_out) * sp[s];
    }
    if (total > 0x7fffffffull) {
        return fail(mylib::error_code::invalid_argument,
                    "DetectHead backward: 梯度总长非法");
    }

    // T9 归因探针（MYLIB_DH_PROFILE=1，缺省不读时钟/不打印）：阶段 A/B/C 的 CPU 录制墙钟
    // 与 dispatch 数增量；纯只读，不改数值/顺序。
    const bool dh_prof_gpu = dh_prof_enabled();
    std::chrono::steady_clock::time_point prof_t0{}, prof_tA{}, prof_tB{}, prof_tC{};
    unsigned long long prof_d0 = 0, prof_dA = 0, prof_dB = 0, prof_dC = 0;
    if (dh_prof_gpu) {
        prof_t0 = std::chrono::steady_clock::now();
        auto* pd0 = ctx.dispatcher();
        prof_d0 = pd0 ? pd0->dispatch_count() : 0;
    }

    // ── 阶段 A：按 n_inputs 分配 ns 对头梯度 + dispatch disassemble ──
    // 双射：assemble 每输出元素恰读一个头元素 ⇒ 逆向每 flat 元素恰写一个头
    // 元素；Σ_{s<ns} N*(co+ro)*sp[s] == total_out ⇒ 头缓冲全量覆盖，无需预清零。
    const gpu::GpuDType dt = grad_output.dtype();
    std::vector<gpu::GpuTensor> cls_g(n_inputs), reg_g(n_inputs);
    for (size_t s = 0; s < n_inputs; ++s) {
        if (!ctx.allocate_gpu_tensor(cls_g[s], N * cls_out * sp[s],
                                     LayoutKind::image, dt)) {
            return fail(mylib::error_code::internal_error,
                        "DetectHead backward: 第 " + std::to_string(s) +
                        " 尺度 cls 头梯度分配失败");
        }
        if (!ctx.allocate_gpu_tensor(reg_g[s], N * reg_out * sp[s],
                                     LayoutKind::image, dt)) {
            return fail(mylib::error_code::internal_error,
                        "DetectHead backward: 第 " + std::to_string(s) +
                        " 尺度 reg 头梯度分配失败");
        }
    }

    auto* disp = ctx.dispatcher();
    if (!disp) {
        return fail(mylib::error_code::unavailable, "DetectHead backward: 无 dispatcher");
    }

    rhi::compute_shader_config cfg;
    {
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_detect_disassemble_glsl,
            gpu::shaders::k_detect_disassemble_fp16_glsl,
            gpu::shaders::k_detect_disassemble_hlsl,
            gpu::shaders::k_detect_disassemble_fp16_hlsl,
            (ctx.backend() == rhi::backend_type::directx12)
                ? "detect_disassemble_hlsl" : "detect_disassemble_gl",
            ctx.backend() == rhi::backend_type::directx12, dt);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    std::vector<uint32_t> sp_pc(4, 0);
    for (size_t i = 0; i < n_inputs && i < 4; ++i) {
        sp_pc[i] = static_cast<uint32_t>(sp[i]);
    }
    // push_constants 与 assemble 完全同 11 槽布局
    cfg.push_constants = {
        static_cast<uint32_t>(total),              // [0]
        static_cast<uint32_t>(N),                  // [1]
        static_cast<uint32_t>(cls_out),            // [2]
        static_cast<uint32_t>(reg_out),            // [3]
        reg_first ? 1u : 0u,                       // [4]
        static_cast<uint32_t>(n_inputs),           // [5]
        static_cast<uint32_t>(total_per_sample),   // [6]
        sp_pc[0], sp_pc[1], sp_pc[2], sp_pc[3]     // [7..10]
    };

    // 绑定：u0=flat（读）、u1..u8=cls0,reg0,cls1,reg1,cls2,reg2,cls3,reg3（写，
    // 共 8 头槽 = 4 尺度；与 assemble u0..u7 头 + u8 输出的 9 绑定面对称）
    std::vector<rhi::descriptor_binding> bindings;
    for (int i = 0; i < 9; ++i) {
        bindings.push_back({static_cast<uint32_t>(i),
                            rhi::descriptor_type::storage_buffer, 1, 0});
    }
    if (!disp->set_shader(cfg)) {
        return fail(mylib::error_code::internal_error,
                    "DetectHead backward: 设置拆分着色器失败");
    }
    if (!disp->create_and_bind_descriptor_set(bindings)) {
        return fail(mylib::error_code::internal_error,
                    "DetectHead backward: 创建拆分描述符集失败");
    }

    // u0 = flat 梯度（只读语义，仍绑 storage_buffer）
    disp->bind_buffer(0,
        &const_cast<std::shared_ptr<rhi::buffer>&>(grad_output.buffer()),
        rhi::descriptor_type::storage_buffer);
    // u1..u8 = 各头梯度；ns<4 的未用槽绑 flat 防 validation（shader 映射不写）
    for (int slot = 1; slot <= 8; ++slot) {
        const size_t scale = static_cast<size_t>(slot - 1) / 2;
        const bool is_reg = ((slot - 1) % 2) == 1;
        gpu::GpuTensor* dst = nullptr;
        if (scale < n_inputs) {
            dst = is_reg ? &reg_g[scale] : &cls_g[scale];
        }
        if (dst && dst->has_gpu_buffer()) {
            disp->bind_buffer(static_cast<uint32_t>(slot),
                &dst->buffer(), rhi::descriptor_type::storage_buffer);
        } else {
            disp->bind_buffer(static_cast<uint32_t>(slot),
                &const_cast<std::shared_ptr<rhi::buffer>&>(grad_output.buffer()),
                rhi::descriptor_type::storage_buffer);
        }
    }

    auto dr = disp->dispatch_global(static_cast<uint32_t>(total), 1, 1);
    if (!dr.success) {
        return fail(mylib::error_code::internal_error,
                    "DetectHead backward: 拆分 dispatch 失败: " + dr.error_message);
    }
    if (dh_prof_gpu) {
        prof_tA = std::chrono::steady_clock::now();
        prof_dA = disp->dispatch_count();
    }

    // ── 阶段 B：逐尺度 ns 对链 GPU 反向（串行提交；GPU 批内 dispatch 本身并行）──
    // depth=1 头为 Conv2d（有 backward_gpu_tensor）；depth=3 为 BranchComposite
    // （本文件内补的逆序子链委托）。任一失败整体失败，trainer 会 clear_pending。
    for (size_t s = 0; s < n_inputs; ++s) {
        auto run_head = [&](OperatorBase* head, const gpu::GpuTensor& g,
                            const char* tag) -> mylib::result<gpu::GpuTensor> {
            auto* gop = dynamic_cast<gpu::GpuOperator*>(head);
            if (!gop) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::unavailable,
                    "DetectHead backward: " + std::string(tag) + "[" +
                    std::to_string(s) + "] 不支持 GPU");
            }
            // 设备一致性：与 forward_multi_device 同向下发
            gop->set_compute_device(compute_device());
            auto r = gop->backward_gpu_tensor(g);
            if (!r.ok()) {
                return mylib::result<gpu::GpuTensor>::failure(
                    r.error(), "DetectHead backward: " + std::string(tag) + "[" +
                    std::to_string(s) + "] 失败: " + r.message());
            }
            if (!r.value().has_gpu_buffer()) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::invalid_argument,
                    "DetectHead backward: " + std::string(tag) + "[" +
                    std::to_string(s) + "] 返回非 GPU 张量");
            }
            return r;
        };
        auto rc = run_head(cls_heads_[s].get(), cls_g[s], "cls_heads");
        if (!rc.ok()) {
            return fail(rc.error(), rc.message());
        }
        auto rr = run_head(reg_heads_[s].get(), reg_g[s], "reg_heads");
        if (!rr.ok()) {
            return fail(rr.error(), rr.message());
        }
        // 暂存回向量（阶段 C 求和）——move 到局部保持缓冲保活
        cls_g[s] = std::move(rc).value();
        reg_g[s] = std::move(rr).value();
    }

    if (dh_prof_gpu) {
        prof_tB = std::chrono::steady_clock::now();
        prof_dB = disp ? disp->dispatch_count() : 0;
    }

    // ── 阶段 C：逐尺度 dx_cls + dx_reg → result[s] ──
    // T9：MYLIB_DH_BWD_ADD_FUSED（缺省开）且 DX12 + fp32 + 各尺度 cls/reg 等长时，用一次
    // k_detect_bwd_add_fused_hlsl dispatch 就地写回 cls 头 dx（cls += reg），result 复用该
    // 缓冲（省 ns 次分配与 ns-1 次 dispatch）；否则按既有逐尺度 add_gpu 新分配路径。
    std::vector<gpu::GpuTensor> result;
    result.reserve(n_inputs);
    // T14：fp16 存储也走同一融合（packed half 变体；cls += reg 与路线 A 逐位一致）
    const bool fused_add_f16 = (dt == gpu::GpuDType::fp16);
    bool fused_add = dh_bwd_add_fused_enabled() &&
                     (ctx.backend() == rhi::backend_type::directx12) &&
                     (dt == gpu::GpuDType::fp32 || fused_add_f16) &&
                     n_inputs >= 1 && n_inputs <= 4;
    size_t dx_total = 0;
    if (fused_add) {
        for (size_t s = 0; s < n_inputs; ++s) {
            if (!cls_g[s].has_gpu_buffer() || !reg_g[s].has_gpu_buffer() ||
                cls_g[s].element_count() != reg_g[s].element_count() ||
                cls_g[s].element_count() == 0) {
                fused_add = false;
                break;
            }
            dx_total += cls_g[s].element_count();
            if (dx_total > 0x7fffffffull) {
                fused_add = false;
                break;
            }
        }
    }
    if (fused_add) {
        std::vector<uint32_t> off_pc(4, 0), cnt_pc(4, 0);
        size_t running = 0;
        for (size_t s = 0; s < n_inputs; ++s) {
            off_pc[s] = static_cast<uint32_t>(running);
            cnt_pc[s] = static_cast<uint32_t>(cls_g[s].element_count());
            running += cls_g[s].element_count();
        }
        rhi::compute_shader_config cfg;
        cfg.shader_source = fused_add_f16 ? gpu::shaders::k_detect_bwd_add_fused_fp16_hlsl
                                          : gpu::shaders::k_detect_bwd_add_fused_hlsl;
        cfg.name = fused_add_f16 ? "detect_bwd_add_fused_fp16" : "detect_bwd_add_fused";
        cfg.entry_point = "main";
        cfg.local_size_x = 256;
        cfg.push_constants = {
            static_cast<uint32_t>(dx_total), static_cast<uint32_t>(n_inputs),
            off_pc[0], off_pc[1], off_pc[2], off_pc[3],
            cnt_pc[0], cnt_pc[1], cnt_pc[2], cnt_pc[3],
            0u, 0u, 0u, 0u, 0u, 0u
        };
        std::vector<rhi::descriptor_binding> bindings;
        for (int i = 0; i < 8; ++i) {
            bindings.push_back({static_cast<uint32_t>(i),
                                rhi::descriptor_type::storage_buffer, 1, 0});
        }
        if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
            return fail(mylib::error_code::internal_error,
                        "DetectHead backward: 设置阶段 C 融合着色器失败");
        }
        // u0..u7 = cls0,reg0,...,cls3,reg3；未用尺度槽绑 cls0（shader 按 cnt 判定不触碰）
        for (int slot = 0; slot < 8; ++slot) {
            const size_t scale = static_cast<size_t>(slot) / 2;
            const bool is_reg = (slot % 2) == 1;
            gpu::GpuTensor* src = nullptr;
            if (scale < n_inputs) {
                src = is_reg ? &reg_g[scale] : &cls_g[scale];
            } else {
                src = &cls_g[0];
            }
            disp->bind_buffer(static_cast<uint32_t>(slot),
                              &src->buffer(), rhi::descriptor_type::storage_buffer);
        }
        auto dr = disp->dispatch_global(static_cast<uint32_t>(dx_total), 1, 1);
        if (!dr.success) {
            return fail(mylib::error_code::internal_error,
                        "DetectHead backward: 阶段 C 融合调度失败: " + dr.error_message);
        }
        for (size_t s = 0; s < n_inputs; ++s) {
            cls_g[s].set_shape(cached_input_shapes_[s]);
            result.push_back(std::move(cls_g[s]));
        }
    } else {
        for (size_t s = 0; s < n_inputs; ++s) {
            auto sum = ElementwiseAddOperator::add_gpu(cls_g[s], reg_g[s]);
            if (!sum.ok()) {
                return fail(sum.error(),
                            "DetectHead backward: 第 " + std::to_string(s) +
                            " 尺度 dx 累加失败: " + sum.message());
            }
            gpu::GpuTensor out = std::move(sum).value();
            // 输出形状与 CPU result 同形（cached_input_shapes_[s]）
            out.set_shape(cached_input_shapes_[s]);
            result.push_back(std::move(out));
        }
    }

    if (dh_prof_gpu) {
        prof_tC = std::chrono::steady_clock::now();
        prof_dC = disp ? disp->dispatch_count() : 0;
        const auto ms = [](auto a, auto b) {
            return std::chrono::duration<double, std::milli>(b - a).count();
        };
        std::fprintf(stderr,
                     "[dh-prof] bwd_gpu disasm=%.3f branch=%.3f sum=%.3f fused_add=%d "
                     "disp=%llu/%llu/%llu\n",
                     ms(prof_t0, prof_tA), ms(prof_tA, prof_tB), ms(prof_tB, prof_tC),
                     fused_add ? 1 : 0,
                     prof_dA - prof_d0, prof_dB - prof_dA, prof_dC - prof_dB);
        std::fflush(stderr);
    }

    return mylib::result<std::vector<gpu::GpuTensor>>::success(std::move(result));
}

// ==============================================================================
// GPU 阶段 1：forward_multi_device + Prologue/Epilogue/sync 钩子
// ==============================================================================

// 纯 CPU 多输入回退（唯一出口）：把仍缺的 GPU 输入下载后走 forward_multi。
// 调用方契约（dag_trainer）：非全 GPU 时已 end_batch_for_cpu ⇒ 本函数内下载在批外。
// 全 GPU 时 GPU 路径失败**不得**在此下载（批可能仍开着）—— 由调用方返回 failure
// 后走既有关批 + get_as_cpu_multi 出口。
namespace {

// 从 ComputeInput 解析 4D 形状；成功时 filled=true
bool resolve_input_shape(const gpu::ComputeInput& in, std::vector<size_t>& out) {
    if (in.has_gpu() && in.gpu.has_shape() && in.gpu.shape().size() == 4) {
        out = in.gpu.shape();
        return true;
    }
    if (in.has_cpu() && in.cpu.ndim() == 4) {
        out = {in.cpu.dim(0), in.cpu.dim(1), in.cpu.dim(2), in.cpu.dim(3)};
        return true;
    }
    return false;
}

} // anonymous namespace

mylib::result<gpu::ComputeOutput>
DetectHeadOperator::forward_multi_device(const std::vector<gpu::ComputeInput>& inputs) {
    // 每轮入口重置 GPU 前向判据（C1：不可用上轮闩锁）
    gpu_forward_valid_ = false;

    auto& ctx = compute::compute_context::instance();
    const bool want_gpu = (compute_device() == compute::compute_device::RHI)
        && ctx.available()
        && !cls_heads_.empty() && !reg_heads_.empty()
        && inputs.size() == in_channels_list_.size()
        && num_scales() >= 1 && num_scales() <= 4;

    // 非全 GPU / 入口条件不满足 → 纯 CPU 回退（C1）
    bool all_gpu = !inputs.empty();
    for (auto& in : inputs) {
        if (!in.has_gpu()) { all_gpu = false; break; }
    }

    auto cpu_fallback = [&]() -> mylib::result<gpu::ComputeOutput> {
        diagnostics::note_gpu_fallback(
            "detect_head",
            want_gpu && all_gpu
                ? "forward_multi_device GPU 路径失败 → 纯 CPU 多输入"
                : "forward_multi_device 非全 GPU/入口不满足 → 纯 CPU 多输入");
        std::vector<Tensor> cpu_inputs;
        cpu_inputs.reserve(inputs.size());
        for (auto& in : inputs) {
            if (in.has_cpu()) {
                cpu_inputs.push_back(in.cpu);
            } else if (in.has_gpu()) {
                gpu::GpuTensor copy = in.gpu.share_buffer();
                if (!ctx.download_from_gpu(copy)) {
                    return mylib::result<gpu::ComputeOutput>::failure(
                        mylib::error_code::internal_error,
                        "DetectHead forward_multi_device: GPU 输入下载失败");
                }
                Tensor t;
                if (copy.has_shape() && !copy.shape().empty()) {
                    t = Tensor(copy.shape());
                    const size_t n = std::min(t.size(), copy.host_data().size());
                    if (n > 0) {
                        std::copy(copy.host_data().begin(),
                                  copy.host_data().begin() + static_cast<std::ptrdiff_t>(n),
                                  t.data());
                    }
                } else {
                    t = Tensor({copy.host_data().size()});
                    if (!copy.host_data().empty()) {
                        std::copy(copy.host_data().begin(), copy.host_data().end(),
                                  t.data());
                    }
                }
                cpu_inputs.push_back(std::move(t));
            } else {
                return mylib::result<gpu::ComputeOutput>::failure(
                    mylib::error_code::invalid_argument,
                    "DetectHead forward_multi_device: 输入无数据");
            }
        }
        auto r = forward_multi(cpu_inputs);
        if (!r.ok()) {
            return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
        }
        LayoutKind layout = inputs.empty() ? LayoutKind::image : inputs[0].layout;
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::cpu_result(r.value(), layout));
    };

    if (!want_gpu || !all_gpu) {
        return cpu_fallback();
    }

    // P2 存储一致性守卫：各尺度输入 dtype 必须一致（组装核按单轴读；混合 dtype
    // = 静默按错误布局读）⇒ 归口既有 CPU 回退出口（下载边界自动转换）
    {
        const gpu::GpuDType dt0 = inputs[0].gpu.dtype();
        for (auto& in : inputs) {
            if (in.gpu.dtype() != dt0) return cpu_fallback();
        }
    }

    // ── GPU 路径：全 GPU 输入，设备下发给各尺度 cls/reg 头 ──
    //（heads_ 为 OperatorBase：depth=1 是 Conv2d；depth=3 是分支容器，
    //  push_device 经 dynamic_cast<gpu::GpuOperator*> 下沉设置目标设备）
    auto push_device = [this](OperatorBase* sub) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub)) {
            gop->set_compute_device(compute_device());
        }
    };
    for (auto& h : cls_heads_) push_device(h.get());
    for (auto& h : reg_heads_) push_device(h.get());

    // 形状解析（GPU 链唯一可靠供源 = GpuTensor 携带的 4D shape）
    const size_t n_scales = inputs.size();
    const size_t N = 0; // 从 shape[0] 读，见下
    (void)N;
    std::vector<std::vector<size_t>> shapes(n_scales);
    std::vector<size_t> spatial(n_scales);
    size_t batch = 0;
    for (size_t i = 0; i < n_scales; ++i) {
        if (!resolve_input_shape(inputs[i], shapes[i])) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument,
                "DetectHead GPU: 输入[" + std::to_string(i) + "]缺少 4D shape");
        }
        if (static_cast<int>(shapes[i][1]) != in_channels_list_[i]) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument,
                "DetectHead GPU: 输入[" + std::to_string(i) + "]通道数不匹配");
        }
        if (i == 0) batch = shapes[i][0];
        else if (shapes[i][0] != batch) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument,
                "DetectHead GPU: 各尺度 batch 不一致");
        }
        spatial[i] = shapes[i][2] * shapes[i][3];
        if (batch == 0 || spatial[i] == 0) {
            return mylib::result<gpu::ComputeOutput>::failure(
                mylib::error_code::invalid_argument,
                "DetectHead GPU: 输入尺寸为 0");
        }
    }

    // 逐尺度 cls/reg 头 GPU 前向（forward_device 为虚接口：depth=1 走单层 1x1
    // Conv 驻留前向；depth=3 走分支容器逐层转发，中间层降级 CPU 即整链失败回退）
    std::vector<gpu::GpuTensor> cls_g(n_scales), reg_g(n_scales);
    for (size_t i = 0; i < n_scales; ++i) {
        gpu::ComputeInput ci = gpu::ComputeInput::from_gpu(inputs[i].gpu, inputs[i].layout);
        auto cr = cls_heads_[i]->forward_device(ci);
        if (!cr.ok() || !cr.value().has_gpu()) {
            return mylib::result<gpu::ComputeOutput>::failure(
                cr.ok() ? mylib::error_code::invalid_argument : cr.error(),
                "DetectHead GPU: cls_heads[" + std::to_string(i) + "] 前向失败或降级: "
                + (cr.ok() ? std::string("返回 CPU 结果") : cr.message()));
        }
        cls_g[i] = cr.value().gpu.share_buffer();
        auto rr = reg_heads_[i]->forward_device(ci);
        if (!rr.ok() || !rr.value().has_gpu()) {
            return mylib::result<gpu::ComputeOutput>::failure(
                rr.ok() ? mylib::error_code::invalid_argument : rr.error(),
                "DetectHead GPU: reg_heads[" + std::to_string(i) + "] 前向失败或降级: "
                + (rr.ok() ? std::string("返回 CPU 结果") : rr.message()));
        }
        reg_g[i] = rr.value().gpu.share_buffer();
    }

    // 组装几何：与 CPU forward_multi 同构
    const size_t cls_out = static_cast<size_t>(num_classes_);
    const size_t reg_out = static_cast<size_t>(reg_max_) * 4;
    const bool reg_first = (block_order_ == "reg_first");
    size_t total_per_sample = 0;
    for (size_t i = 0; i < n_scales; ++i) {
        total_per_sample += (cls_out + reg_out) * spatial[i];
    }
    const size_t total_out = batch * total_per_sample;
    if (total_out == 0 || total_out > 0x7fffffffull) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::invalid_argument,
            "DetectHead GPU: 组装输出长度非法");
    }

    // 分配输出 + dispatch 组装 shader
    // P2：终端输出存储随输入 dtype（1x1 头卷积经 conv fp16 变体输出同轴）；
    // 终端 get_as_cpu 下载经转换收口②展开成 fp32 进 loss（方案 §3.1/§7.1）
    gpu::GpuTensor out;
    if (!ctx.allocate_gpu_tensor(out, total_out, inputs[0].layout,
                                 inputs[0].gpu.dtype())) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }

    auto* disp = ctx.dispatcher();
    if (!disp) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::unavailable, "DetectHead GPU: 无 dispatcher");
    }

    rhi::compute_shader_config cfg;
    {
        // 基名沿用后端分名旧约定（shader 缓存键只认 name），fp16 变体再加后缀
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_detect_assemble_glsl,
            gpu::shaders::k_detect_assemble_fp16_glsl,
            gpu::shaders::k_detect_assemble_hlsl,
            gpu::shaders::k_detect_assemble_fp16_hlsl,
            (ctx.backend() == rhi::backend_type::directx12)
                ? "detect_assemble_hlsl" : "detect_assemble_gl",
            ctx.backend() == rhi::backend_type::directx12, inputs[0].gpu.dtype());
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    std::vector<uint32_t> sp_pc(4, 0);
    for (size_t i = 0; i < n_scales && i < 4; ++i) {
        sp_pc[i] = static_cast<uint32_t>(spatial[i]);
    }
    cfg.push_constants = {
        static_cast<uint32_t>(total_out),          // [0]
        static_cast<uint32_t>(batch),              // [1]
        static_cast<uint32_t>(cls_out),            // [2]
        static_cast<uint32_t>(reg_out),            // [3]
        reg_first ? 1u : 0u,                       // [4]
        static_cast<uint32_t>(n_scales),           // [5]
        static_cast<uint32_t>(total_per_sample),   // [6]
        sp_pc[0], sp_pc[1], sp_pc[2], sp_pc[3]     // [7..10]
    };

    std::vector<rhi::descriptor_binding> bindings;
    for (int i = 0; i < 9; ++i) {
        bindings.push_back({static_cast<uint32_t>(i),
                            rhi::descriptor_type::storage_buffer, 1, 0});
    }
    if (!disp->set_shader(cfg)) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error,
            "DetectHead GPU: 设置组装着色器失败");
    }
    if (!disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error,
            "DetectHead GPU: 创建组装描述符集失败");
    }

    // 绑定：u0..u7 = cls0,reg0,cls1,reg1,...；未用槽位绑输出避免 validation error
    for (int slot = 0; slot < 8; ++slot) {
        const size_t scale = static_cast<size_t>(slot) / 2;
        const bool is_reg = (slot % 2) == 1;
        gpu::GpuTensor* src = nullptr;
        if (scale < n_scales) {
            src = is_reg ? &reg_g[scale] : &cls_g[scale];
        }
        if (src && src->has_gpu_buffer()) {
            disp->bind_buffer(static_cast<uint32_t>(slot),
                &const_cast<std::shared_ptr<rhi::buffer>&>(src->buffer()),
                rhi::descriptor_type::storage_buffer);
        } else {
            disp->bind_buffer(static_cast<uint32_t>(slot),
                &out.buffer(),
                rhi::descriptor_type::storage_buffer);
        }
    }
    disp->bind_buffer(8, &out.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(total_out), 1, 1);
    if (!dr.success) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error,
            "DetectHead GPU: 组装 dispatch 失败: " + dr.error_message);
    }

    // 供 CPU 反向拆分 4D 梯度（与 forward_multi 同一缓存）
    cached_input_shapes_ = shapes;
    out.set_shape({total_out});
    gpu_forward_valid_ = true;
    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::gpu_result(std::move(out), inputs[0].layout));
}

// T-P1A Prologue：递归预热带参子算子（depth=1：6 个 1x1 Conv 权重驻留；
// depth=3：经分支容器下沉到各带参层——CBS 的 conv 与末层 Conv）
void DetectHeadOperator::warm_prologue_params(LayoutKind layout) {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->warm_prologue_params(layout);
        }
    }
}

// T-P1B Epilogue：递归 flush 子算子 pending 参数梯度
//（阶段 1 头反向走 CPU 时子算子无 pending；为阶段 2 GPU 反向预留同一出口）
void DetectHeadOperator::flush_param_grads_to_parameters() {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->flush_param_grads_to_parameters();
        }
    }
}

// N3：递归收集 pending 指针（阶段 1 恒空；阶段 2 预留）
void DetectHeadOperator::collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->collect_pending_param_grads(out);
        }
    }
}

// N3：递归完结
void DetectHeadOperator::finish_pending_param_grads(bool ok) {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->finish_pending_param_grads(ok);
        }
    }
}

// T-P1B：递归丢弃子算子 pending 参数梯度
void DetectHeadOperator::clear_pending_param_grads() {
    for (auto& sub : sub_operators()) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            gop->clear_pending_param_grads();
        }
    }
}

// 回退 CPU backward 前按需补各头 CPU 反向缓存。
// 阶段 1：前向 GPU 驻留时头缓存可能为空（from_gpu 无 host 镜像）；
// 由各 Conv2d 从自身 gpu_input_cache_ 惰性下载重建。
bool DetectHeadOperator::sync_cpu_backward_cache_from_gpu() {
    // 本轮前向就是 CPU 路径（forward_multi 已填好各头缓存）→ 无需取回
    if (!gpu_forward_valid_) return true;
    // GPU 前向：cached_input_shapes_ 已在成功分支写入；各头自行 sync
    if (cached_input_shapes_.empty()) return false;
    for (auto& sub : subs_) {
        if (auto* gop = dynamic_cast<gpu::GpuOperator*>(sub.get())) {
            if (!gop->sync_cpu_backward_cache_from_gpu()) return false;
        }
    }
    return true;
}

// ==============================================================================
// type
// ==============================================================================

std::string DetectHeadOperator::type() const {
    return "detect_head";
}

// ==============================================================================
// serialize / deserialize（复合算子不直接序列化）
// ==============================================================================

mylib::result<std::string> DetectHeadOperator::serialize() const {
    return mylib::result<std::string>::failure(
        mylib::error_code::unsupported,
        "DetectHeadOperator::serialize: 复合算子不支持直接序列化");
}

mylib::result<void> DetectHeadOperator::deserialize(const std::string& /*data*/) {
    return mylib::result<void>::failure(
        mylib::error_code::unsupported,
        "DetectHeadOperator::deserialize: 复合算子不支持直接反序列化");
}

// ==============================================================================
// DFL 解码
// 注：DFL 无权重节点是设计决定——官方 dfl conv [1,16,1,1] 的权重为
// arange(reg_max)/(reg_max-1)，输出 = sum((k/15)·softmax)[k]（归一化坐标）；
// 本实现为 sum(k·softmax)[k]（"格数"单位，未除 (reg_max-1)=15），二者差一个
// (reg_max-1) 常数因子：库内下游（loss/post_processor）以格数单位直接乘 stride 自洽。
// 转置官方权重时丢弃该节点。⚠️ 官方对齐（是否除以 reg_max-1）待研判，
// 若未来需逐位对齐官方输出，须在 dfl_decode 内统一除以 (reg_max-1) 并同步调整下游。
// ==============================================================================

core::aligned_vector<float> DetectHeadOperator::dfl_decode(
    const core::aligned_vector<float>& distribution, int reg_max)
{
    // distribution 大小应为 4 * reg_max
    // 对每个坐标 (cx, cy, w, h)：
    //   dist = distribution[coord * reg_max .. (coord+1) * reg_max]
    //   softmax → prob
    //   加权求和 val = sum(j * prob[j])，j = 0..reg_max-1

    core::aligned_vector<float> result(4, 0.0f);

    if (static_cast<int>(distribution.size()) < 4 * reg_max || reg_max <= 0) {
        return result;
    }

    for (int coord = 0; coord < 4; ++coord) {
        const float* dist = distribution.data() + coord * reg_max;

        // 数值稳定的 softmax
        float max_val = dist[0];
        for (int j = 1; j < reg_max; ++j) {
            if (dist[j] > max_val) max_val = dist[j];
        }

        float sum_exp = 0.0f;
        core::aligned_vector<float> prob(static_cast<size_t>(reg_max));
        for (int j = 0; j < reg_max; ++j) {
            prob[static_cast<size_t>(j)] = std::exp(dist[j] - max_val);
            sum_exp += prob[static_cast<size_t>(j)];
        }
        for (int j = 0; j < reg_max; ++j) {
            prob[static_cast<size_t>(j)] /= sum_exp;
        }

        // 加权求和
        float val = 0.0f;
        for (int j = 0; j < reg_max; ++j) {
            val += static_cast<float>(j) * prob[static_cast<size_t>(j)];
        }
        result[static_cast<size_t>(coord)] = val;
    }

    return result;
}

// ==============================================================================
// NMS（非极大值抑制）
// ==============================================================================

std::vector<DetectHeadOperator::Detection> DetectHeadOperator::nms(
    const std::vector<Detection>& detections, float iou_threshold)
{
    if (detections.empty()) return {};

    // 按分数降序排序
    auto sorted = detections;
    std::sort(sorted.begin(), sorted.end(),
              [](const Detection& a, const Detection& b) {
                  return a.score > b.score;
              });

    std::vector<bool> suppressed(sorted.size(), false);
    std::vector<Detection> result;

    for (size_t i = 0; i < sorted.size(); ++i) {
        if (suppressed[i]) continue;
        result.push_back(sorted[i]);

        for (size_t j = i + 1; j < sorted.size(); ++j) {
            if (suppressed[j]) continue;
            // 只对同一类别做 NMS
            if (sorted[i].class_id != sorted[j].class_id) continue;

            // 计算 IoU（两框均为 ltrb）
            float x1 = std::max(sorted[i].l, sorted[j].l);
            float y1 = std::max(sorted[i].t, sorted[j].t);
            float x2 = std::min(sorted[i].r, sorted[j].r);
            float y2 = std::min(sorted[i].b, sorted[j].b);

            float inter_w = std::max(0.0f, x2 - x1);
            float inter_h = std::max(0.0f, y2 - y1);
            float inter = inter_w * inter_h;

            float area_i = (sorted[i].r - sorted[i].l) * (sorted[i].b - sorted[i].t);
            float area_j = (sorted[j].r - sorted[j].l) * (sorted[j].b - sorted[j].t);
            float union_area = area_i + area_j - inter;
            float iou = (union_area > 1e-7f) ? (inter / union_area) : 0.0f;

            if (iou > iou_threshold) {
                suppressed[j] = true;
            }
        }
    }

    return result;
}

// ==============================================================================
} // namespace AI::neural_network::operators
