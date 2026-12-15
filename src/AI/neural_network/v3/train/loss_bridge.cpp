// loss_bridge.cpp - T2 v1 语义桥的实现（配置派生 + 单段逐样本 compute/gradient）
//
// 实现口径：denom_scope=sample 下，v1 的 compute 内部完成 assign 并把结果写进 R2a
// 单槽缓存；紧随其后的 gradient 以「pred/target 数据指针 + 元素数」命中该缓存，
// 不再 assign。故一次 step_sample = 一次真实 assign + 一次损失 + 一次 dPred，
// 且只要求调用方在这一对调用之间不要换张量对象（本类不做拷贝，正是为了保住键）。
// 本文件不实现任何损失数值与分配算法，数值全部来自注册表建出的 v1 实例。

#include "AI/neural_network/v3/train/loss_bridge.h"

#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "AI/neural_network/loss/yolov8_loss.h"
#include "AI/neural_network/registry/loss_registry.h"

namespace AI::neural_network::v3::train {

namespace {

std::string err(const char* code, const std::string& what) {
    return std::string(code) + " " + what;
}

// 从 any 读 int（v1 setup 只认 any_cast<int>，这里同时容忍 double 便于 JSON 配置）
bool read_int(const std::map<std::string, std::any>& m, const char* key, int& out) {
    auto it = m.find(key);
    if (it == m.end()) return false;
    if (auto* p = std::any_cast<int>(&it->second)) {
        out = *p;
        return true;
    }
    if (auto* d = std::any_cast<double>(&it->second)) {
        out = static_cast<int>(*d);
        return true;
    }
    return false;
}

bool read_string(const std::map<std::string, std::any>& m, const char* key, std::string& out) {
    auto it = m.find(key);
    if (it == m.end()) return false;
    if (auto* s = std::any_cast<std::string>(&it->second)) {
        out = *s;
        return true;
    }
    return false;
}

bool read_scale_sizes(const std::map<std::string, std::any>& m,
                      std::vector<std::pair<int, int>>& out) {
    auto it = m.find("scale_sizes");
    if (it == m.end()) return false;
    if (auto* v = std::any_cast<std::vector<std::pair<int, int>>>(&it->second)) {
        out = *v;
        return true;
    }
    return false;
}

// 梯度清洗：只把非有限值置 0（sample 口径无批分母，故没有 v1 的「nb>1 乘 1/nb」那一步）
void clean_grad_slot(const float* src, float* dst, std::size_t n) {
    for (std::size_t k = 0; k < n; ++k) {
        const float v = src[k];
        dst[k] = std::isfinite(v) ? v : 0.0f;
    }
}

}  // namespace

LossBridge::LossBridge(const NetworkConfig& net, LossBridgeConfig cfg) : cfg_(std::move(cfg)) {
    if (cfg_.det_value.empty()) {
        fail(kErrLossSetup, "构造配置缺少 det 输出 value 名");
        return;
    }

    // ── 1) 布局元数据派生：detect_head 算子参数是权威源，缺键回退 loss.params ──
    // 键名以 src/AI/neural_network/loss/yolov8_loss.cpp 的 setup 实际读取者为准
    // （num_classes / reg_max / block_order / scale_sizes），不自创别名。
    const std::map<std::string, std::any>* head = nullptr;
    for (const auto& op : net.operators) {
        if (op.type == "detect_head") {
            head = &op.params;
            break;
        }
    }
    int nc = 0;
    int reg_max = 0;
    std::string block_order;
    std::vector<std::pair<int, int>> scale_sizes;
    bool ok_nc = false;
    bool ok_reg = false;
    if (head != nullptr) {
        ok_nc = read_int(*head, "num_classes", nc);
        ok_reg = read_int(*head, "reg_max", reg_max);
        read_string(*head, "block_order", block_order);
    }
    if (!ok_nc) ok_nc = read_int(net.loss.params, "num_classes", nc);
    if (!ok_reg) ok_reg = read_int(net.loss.params, "reg_max", reg_max);
    if (block_order.empty()) read_string(net.loss.params, "block_order", block_order);
    if (block_order.empty()) block_order = "cls_first";
    if (block_order != "reg_first" && block_order != "cls_first") {
        notes_.push_back("block_order 取值 " + block_order + " 非法，已回退 cls_first");
        block_order = "cls_first";
    }
    if (!ok_nc || nc <= 0) {
        fail(kErrLossSetup,
             "无法从 NetworkConfig 解析 num_classes（detect_head 与 loss.params 均无有效整数）");
        return;
    }
    if (!ok_reg || reg_max <= 0) {
        fail(kErrLossSetup,
             "无法从 NetworkConfig 解析 reg_max（detect_head 与 loss.params 均无有效整数）");
        return;
    }
    if (!read_scale_sizes(net.loss.params, scale_sizes)) {
        // 与 v1 的 scale_sizes 自动推断同源：训练画布边长与三个 stride 直接推出三档网格
        const int img = (cfg_.img_size > 0) ? cfg_.img_size
                                            : static_cast<int>(net.dataset.img_size);
        if (img <= 0) {
            fail(kErrLossSetup, "无法解析训练画布边长（cfg.img_size 与 dataset.img_size 均非正）");
            return;
        }
        if (cfg_.strides.empty()) {
            fail(kErrLossSetup, "构造配置的 strides 为空，无法派生 scale_sizes");
            return;
        }
        for (int s : cfg_.strides) {
            if (s <= 0 || img % s != 0) {
                fail(kErrLossSetup,
                     "画布边长 " + std::to_string(img) + " 不能被 stride " +
                         std::to_string(s) + " 整除，无法派生 scale_sizes");
                return;
            }
            scale_sizes.emplace_back(img / s, img / s);
        }
    }
    if (scale_sizes.empty()) {
        fail(kErrLossSetup, "派生得到的 scale_sizes 为空");
        return;
    }
    num_classes_ = nc;
    reg_max_ = reg_max;
    block_order_ = block_order;
    scale_sizes_ = scale_sizes;

    // det 输出布局总量：每锚点 (nc + 4*reg_max) 个通道，按各尺度网格面积求和
    const std::size_t per_anchor =
        static_cast<std::size_t>(num_classes_) + static_cast<std::size_t>(reg_max_) * 4u;
    std::size_t total = 0;
    for (const auto& hw : scale_sizes_) {
        if (hw.first <= 0 || hw.second <= 0) {
            fail(kErrLossSetup, "scale_sizes 含非正网格尺寸");
            return;
        }
        total += per_anchor * static_cast<std::size_t>(hw.first) *
                 static_cast<std::size_t>(hw.second);
    }
    if (total == 0) {
        fail(kErrLossSetup, "det 输出布局总量为 0（nc / reg_max / scale_sizes 非法）");
        return;
    }
    expected_pred_size_ = total;

    // ── 2) setup 参数表：同一份 NetworkConfig 派生，键名以 v1 读取者为准 ──
    params_ = net.loss.params;
    params_["num_classes"] = num_classes_;
    params_["reg_max"] = reg_max_;
    params_["block_order"] = block_order_;
    params_["scale_sizes"] = scale_sizes_;
    params_["denom_scope"] = std::string(kBridgeDenomScope);
    params_["assigner_type"] = std::string(kBridgeAssignerType);
    // 三个权重组键缺省不在本桥复制 v1 常量：缺键时沿用 Yolov8Loss 成员缺省，
    // 避免双份事实源。配置里显式给了就随 loss.params 原样透传。
    if (net.loss.params.find("box_weight") == net.loss.params.end()) {
        notes_.push_back("loss.params 未给 box_weight，沿用 v1 成员缺省");
    }
    if (net.loss.params.find("cls_weight") == net.loss.params.end()) {
        notes_.push_back("loss.params 未给 cls_weight，沿用 v1 成员缺省");
    }
    if (net.loss.params.find("dfl_weight") == net.loss.params.end()) {
        notes_.push_back("loss.params 未给 dfl_weight，沿用 v1 成员缺省");
    }
    std::string cfg_assigner;
    if (read_string(net.loss.params, "assigner_type", cfg_assigner) &&
        cfg_assigner != kBridgeAssignerType) {
        notes_.push_back("配置的 assigner_type 为 " + cfg_assigner +
                         "，桥按 v1 语义基线强制改写为 " + kBridgeAssignerType);
    }
    std::string cfg_scope;
    if (read_string(net.loss.params, "denom_scope", cfg_scope) &&
        cfg_scope != kBridgeDenomScope) {
        notes_.push_back("配置的 denom_scope 为 " + cfg_scope +
                         "，桥按单段逐样本口径强制改写为 " + kBridgeDenomScope +
                         "（batch 口径需两遍协议，已随方案 1 移除）");
    }

    // ── 3) 损失实例只经注册表创建：不 new、不绕过 v1 的注册与配置解析路径 ──
    if (net.loss.type.empty()) {
        fail(kErrLossCreate, "NetworkConfig.loss.type 为空（未配置损失类型）");
        return;
    }
    auto created = registry::LossRegistry::create(net.loss.type);
    if (!created.ok()) {
        fail(kErrLossCreate,
             "损失类型 " + net.loss.type + " 创建失败（" + created.message() + "）");
        return;
    }
    loss_ = created.value();
    yolo_ = dynamic_cast<::AI::neural_network::loss::Yolov8Loss*>(loss_.get());
    if (yolo_ == nullptr) {
        fail(kErrLossCreate,
             "损失类型 " + net.loss.type + " 不是 v1 Yolov8Loss，单段逐样本无法接入");
        loss_.reset();
        return;
    }
    auto su = loss_->setup(params_);
    if (!su.ok()) {
        fail(kErrLossSetup, "损失 setup 失败（" + su.message() + "）");
        loss_.reset();
        yolo_ = nullptr;
        return;
    }
    // 分配器与分母口径核对：类型与作用域由本桥强制写入，此处只读回实际生效值
    if (yolo_->assigner_type() != kBridgeAssignerType) {
        notes_.push_back(std::string("实际生效分配器类型为 ") + yolo_->assigner_type() +
                         "，与期望的 " + kBridgeAssignerType + " 不一致（分配语义已回退）");
    }
    if (yolo_->denom_scope() != kBridgeDenomScope) {
        notes_.push_back(std::string("实际生效分母口径为 ") + yolo_->denom_scope() +
                         "，与期望的 " + kBridgeDenomScope + " 不一致（单段口径不会生效）");
    }
}

void LossBridge::fail(const char* code, const std::string& what) {
    if (error_.empty()) error_ = err(code, what);
}

// ── 单段：compute（内部 assign + 写单槽缓存）→ 清洗 → gradient（命中缓存，不再 assign）
mylib::result<SampleStep> LossBridge::step_sample(const Tensor& pred, const Tensor& target) {
    if (!valid()) {
        return mylib::result<SampleStep>::failure(mylib::error_code::invalid_argument, error_);
    }
    if (pred.size() != expected_pred_size_) {
        return mylib::result<SampleStep>::failure(
            mylib::error_code::invalid_argument,
            err(kErrSampleShape, "det 输出元素数 " + std::to_string(pred.size()) +
                                     " 与布局推出的 " + std::to_string(expected_pred_size_) +
                                     " 不符"));
    }
    if (target.ndim() != 2 || target.dim(1) != 5) {
        return mylib::result<SampleStep>::failure(
            mylib::error_code::invalid_argument,
            err(kErrSampleShape, "target 不是 [N,5] 布局（v1 检测目标编码）"));
    }
    // 同一对张量对象喂两次：v1 的 R2a 单槽缓存按「数据指针 + 元素数」匹配，
    // 拷贝会改指针 ⇒ 缓存失效 ⇒ 每样本两次 assign。本类因此不持有样本副本。
    auto lv = yolo_->compute(pred, target);
    if (!lv.ok()) {
        return mylib::result<SampleStep>::failure(
            lv.error(), "损失 compute 失败（" + lv.message() + "）");
    }
    auto gs = yolo_->gradient(pred, target);
    if (!gs.ok()) {
        return mylib::result<SampleStep>::failure(
            gs.error(), "损失 gradient 失败（" + gs.message() + "）");
    }
    const Tensor& gv = gs.value();
    if (gv.size() != expected_pred_size_) {
        return mylib::result<SampleStep>::failure(
            mylib::error_code::invalid_argument,
            err(kErrSampleShape, "样本梯度元素数 " + std::to_string(gv.size()) +
                                     " 与布局推出的 " + std::to_string(expected_pred_size_) +
                                     " 不符"));
    }
    SampleStep step;
    step.loss = lv.value();
    step.dpred.assign(gv.size(), 0.0f);
    clean_grad_slot(gv.data(), step.dpred.data(), gv.size());
    return mylib::result<SampleStep>::success(std::move(step));
}

std::size_t LossBridge::assign_invoke_count() const noexcept {
    return yolo_ != nullptr ? yolo_->assign_invoke_count() : 0;
}

const std::string& LossBridge::assigner_type() const noexcept {
    static const std::string kEmpty;
    return yolo_ != nullptr ? yolo_->assigner_type() : kEmpty;
}

const std::string& LossBridge::denom_scope() const noexcept {
    static const std::string kEmpty;
    return yolo_ != nullptr ? yolo_->denom_scope() : kEmpty;
}

}  // namespace AI::neural_network::v3::train
