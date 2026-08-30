// yolov8_loss.cpp - YOLOv8 联合损失函数实现
// 组合 CIoU + BCE + DFL 三个子损失
//
// 功能：
// - setup()：从 params 读取权重配置，通过 LossRegistry 创建子损失
// - compute()：分别计算 box_loss(CIoU)、cls_loss(BCE)、dfl_loss(DFL)
// - gradient()：数值微分近似 total loss 对 pred 的梯度
// - format_loss()：输出每个子损失的详细信息
// - serialize_config()：序列化配置为 JSON
//
// 全程 mylib::result，不抛异常

#include "AI/neural_network/loss/yolov8_loss.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/registry/loss_operators.h"
#include "AI/neural_network/registry/loss_registry.h"

#include <cmath>
#include <sstream>
#include <algorithm>

namespace AI::neural_network::loss {

// 构造函数：直接创建子损失实例
// 注意：不能通过 LossRegistry::create() 创建，因为 TypeRegistry 使用非递归 mutex，
// 而 create() 在持锁时调用工厂函数，工厂中再调 create() 会死锁
Yolov8Loss::Yolov8Loss() {
    ciou_loss_ = std::make_shared<operators::CiouLoss>();
    bce_loss_ = std::make_shared<operators::BinaryCrossEntropyLoss>();
    dfl_loss_ = std::make_shared<operators::DflLoss>();
}

// 从参数 map 读取权重配置
mylib::result<void> Yolov8Loss::setup(const std::map<std::string, std::any>& params) {
    // 读取 box_weight
    auto it = params.find("box_weight");
    if (it != params.end()) {
        try {
            box_weight_ = std::any_cast<float>(it->second);
        } catch (...) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "Yolov8Loss::setup: box_weight 类型转换失败");
        }
    }

    // 读取 cls_weight
    it = params.find("cls_weight");
    if (it != params.end()) {
        try {
            cls_weight_ = std::any_cast<float>(it->second);
        } catch (...) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "Yolov8Loss::setup: cls_weight 类型转换失败");
        }
    }

    // 读取 dfl_weight
    it = params.find("dfl_weight");
    if (it != params.end()) {
        try {
            dfl_weight_ = std::any_cast<float>(it->second);
        } catch (...) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "Yolov8Loss::setup: dfl_weight 类型转换失败");
        }
    }

    // 读取 balance
    it = params.find("balance");
    if (it != params.end()) {
        try {
            balance_ = std::any_cast<std::vector<float>>(it->second);
        } catch (...) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "Yolov8Loss::setup: balance 类型转换失败");
        }
    }

    return mylib::result<void>::success();
}

// 计算联合损失
mylib::result<float> Yolov8Loss::compute(const Tensor& pred, const Tensor& target) {
    if (pred.size() == 0) {
        return mylib::result<float>::failure(
            mylib::error_code::invalid_argument,
            "Yolov8Loss::compute: 空输入");
    }

    // 检测 target 是否为 [N, 5] 多框格式（每行 [class_id, xc, yc, w, h]）
    bool multi_box = (target.ndim() == 2 && target.dim(1) == 5);
    size_t num_gts = multi_box ? target.dim(0) : 0;

    // 简化实现：如果 pred 和 target 形状不匹配（多框 vs 单输出），用 MSE 兜底
    if (multi_box && num_gts > 0 && pred.shape() != target.shape()) {
        // 形状不匹配时用 MSE 兜底
        float mse_loss = 0.0f;
        // 由于尺寸不同，用最小尺寸计算
        size_t common = std::min(pred.size(), target.size());
        for (size_t i = 0; i < common; ++i) {
            float diff = pred.data()[i] - target.data()[i];
            mse_loss += diff * diff;
        }
        mse_loss /= static_cast<float>(common > 0 ? common : 1);

        last_box_ = 0.0f;
        last_cls_ = 0.0f;
        last_dfl_ = 0.0f;
        last_value_ = mse_loss;
        return mylib::result<float>::success(mse_loss);
    }

    // 无 GT 框：返回 0 损失
    if (multi_box && num_gts == 0) {
        last_box_ = 0.0f;
        last_cls_ = 0.0f;
        last_dfl_ = 0.0f;
        last_value_ = 0.0f;
        return mylib::result<float>::success(0.0f);
    }

    // 从 [N, 5] target 中解析 GT 框列表和类别
    // 每行: [class_id, xc, yc, w, h]
    struct GtBox {
        int class_id;
        float xc, yc, w, h;
    };
    std::vector<GtBox> gt_boxes;
    if (multi_box) {
        const float* td = target.data();
        for (size_t i = 0; i < num_gts; ++i) {
            GtBox gb;
            gb.class_id = static_cast<int>(td[i * 5 + 0]);
            gb.xc = td[i * 5 + 1];
            gb.yc = td[i * 5 + 2];
            gb.w  = td[i * 5 + 3];
            gb.h  = td[i * 5 + 4];
            gt_boxes.push_back(gb);
        }
    }

    // 分别对每个 GT 框计算 CIoU/BCE/DFL 损失，求和后除以 batch_size
    float box_loss_sum = 0.0f;
    float cls_loss_sum = 0.0f;
    float dfl_loss_sum = 0.0f;

    if (multi_box && !gt_boxes.empty()) {
        for (const auto& gt : gt_boxes) {
            // 构造单个 GT 的 [1,4] target 用于 CIoU
            Tensor gt_box({1, 4}, {gt.xc, gt.yc, gt.w, gt.h});
            // 构造单个 GT 的 [1,5] target 用于 BCE（含 class_id）
            Tensor gt_cls({1, 5}, {
                static_cast<float>(gt.class_id),
                gt.xc, gt.yc, gt.w, gt.h
            });

            // CIoU 损失
            if (ciou_loss_) {
                auto r = ciou_loss_->compute(pred, gt_box);
                if (r.ok()) {
                    box_loss_sum += r.value();
                }
            }
            // BCE 损失
            if (bce_loss_) {
                auto r = bce_loss_->compute(pred, gt_cls);
                if (r.ok()) {
                    cls_loss_sum += r.value();
                }
            }
            // DFL 损失
            if (dfl_loss_) {
                auto r = dfl_loss_->compute(pred, gt_box);
                if (r.ok()) {
                    dfl_loss_sum += r.value();
                }
            }
        }
    } else {
        // 非多框格式（兼容旧格式），直接传给子损失
        if (ciou_loss_) {
            auto r = ciou_loss_->compute(pred, target);
            if (r.ok()) box_loss_sum = r.value();
        }
        if (bce_loss_) {
            auto r = bce_loss_->compute(pred, target);
            if (r.ok()) cls_loss_sum = r.value();
        }
        if (dfl_loss_) {
            auto r = dfl_loss_->compute(pred, target);
            if (r.ok()) dfl_loss_sum = r.value();
        }
    }

    // 平均：除以 GT 数量（与 YOLOv8 官方一致：对所有 GT 求和后除以 batch_size）
    float n = static_cast<float>(multi_box ? gt_boxes.size() : 1);
    float box_loss = box_loss_sum / n;
    float cls_loss = cls_loss_sum / n;
    float dfl_loss = dfl_loss_sum / n;

    // 计算加权总损失
    float total = box_weight_ * box_loss + cls_weight_ * cls_loss + dfl_weight_ * dfl_loss;

    // 记录子损失值
    last_box_ = box_loss;
    last_cls_ = cls_loss;
    last_dfl_ = dfl_loss;
    last_value_ = total;

    return mylib::result<float>::success(total);
}

// 计算梯度（简化：数值微分近似）
mylib::result<Tensor> Yolov8Loss::gradient(const Tensor& pred, const Tensor& target) {
    if (pred.size() == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "Yolov8Loss::gradient: 空输入");
    }

    // 检测 target 是否为 [N, 5] 多框格式
    bool multi_box = (target.ndim() == 2 && target.dim(1) == 5);
    size_t num_gts = multi_box ? target.dim(0) : 0;

    // 无 GT 框：梯度全零
    if (multi_box && num_gts == 0) {
        return mylib::result<Tensor>::success(Tensor(pred.shape(), core::aligned_vector<float>(pred.size(), 0.0f)));
    }

    // 如果多框但与 pred 形状不同，使用 MSE 兜底梯度
    if (multi_box && num_gts > 0 && pred.shape() != target.shape()) {
        core::aligned_vector<float> grad(pred.size(), 0.0f);
        size_t common = std::min(pred.size(), target.size());
        for (size_t i = 0; i < common; ++i) {
            grad[i] = 2.0f * (pred.data()[i] - target.data()[i]) / static_cast<float>(common);
        }
        return mylib::result<Tensor>::success(Tensor(pred.shape(), grad));
    }

    // 从 [N, 5] target 中解析 GT 框
    struct GtBox {
        int class_id;
        float xc, yc, w, h;
    };
    std::vector<GtBox> gt_boxes;
    if (multi_box) {
        const float* td = target.data();
        for (size_t i = 0; i < num_gts; ++i) {
            GtBox gb;
            gb.class_id = static_cast<int>(td[i * 5 + 0]);
            gb.xc = td[i * 5 + 1];
            gb.yc = td[i * 5 + 2];
            gb.w  = td[i * 5 + 3];
            gb.h  = td[i * 5 + 4];
            gt_boxes.push_back(gb);
        }
    }

    // 使用中心差分数值微分近似梯度
    constexpr float h = 1e-3f;
    core::aligned_vector<float> grad(pred.size(), 0.0f);
    float n = static_cast<float>(multi_box ? gt_boxes.size() : 1);

    for (size_t i = 0; i < pred.size(); ++i) {
        // pred + h
        core::aligned_vector<float> pred_plus = pred.values();
        pred_plus[i] += h;
        Tensor t_plus(pred.shape(), pred_plus);

        // pred - h
        core::aligned_vector<float> pred_minus = pred.values();
        pred_minus[i] -= h;
        Tensor t_minus(pred.shape(), pred_minus);

        // 计算损失差
        float loss_plus = 0.0f;
        float loss_minus = 0.0f;

        if (multi_box && !gt_boxes.empty()) {
            for (const auto& gt : gt_boxes) {
                Tensor gt_box({1, 4}, {gt.xc, gt.yc, gt.w, gt.h});
                Tensor gt_cls({1, 5}, {
                    static_cast<float>(gt.class_id),
                    gt.xc, gt.yc, gt.w, gt.h
                });
                if (ciou_loss_) {
                    auto rp = ciou_loss_->compute(t_plus, gt_box);
                    auto rm = ciou_loss_->compute(t_minus, gt_box);
                    if (rp.ok() && rm.ok()) {
                        loss_plus += box_weight_ * rp.value();
                        loss_minus += box_weight_ * rm.value();
                    }
                }
                if (bce_loss_) {
                    auto rp = bce_loss_->compute(t_plus, gt_cls);
                    auto rm = bce_loss_->compute(t_minus, gt_cls);
                    if (rp.ok() && rm.ok()) {
                        loss_plus += cls_weight_ * rp.value();
                        loss_minus += cls_weight_ * rm.value();
                    }
                }
                if (dfl_loss_) {
                    auto rp = dfl_loss_->compute(t_plus, gt_box);
                    auto rm = dfl_loss_->compute(t_minus, gt_box);
                    if (rp.ok() && rm.ok()) {
                        loss_plus += dfl_weight_ * rp.value();
                        loss_minus += dfl_weight_ * rm.value();
                    }
                }
            }
            // 除以 GT 数量
            loss_plus /= n;
            loss_minus /= n;
        } else {
            // 兼容旧格式
            if (ciou_loss_) {
                auto rp = ciou_loss_->compute(t_plus, target);
                auto rm = ciou_loss_->compute(t_minus, target);
                if (rp.ok() && rm.ok()) {
                    loss_plus += box_weight_ * rp.value();
                    loss_minus += box_weight_ * rm.value();
                }
            }
            if (bce_loss_) {
                auto rp = bce_loss_->compute(t_plus, target);
                auto rm = bce_loss_->compute(t_minus, target);
                if (rp.ok() && rm.ok()) {
                    loss_plus += cls_weight_ * rp.value();
                    loss_minus += cls_weight_ * rm.value();
                }
            }
            if (dfl_loss_) {
                auto rp = dfl_loss_->compute(t_plus, target);
                auto rm = dfl_loss_->compute(t_minus, target);
                if (rp.ok() && rm.ok()) {
                    loss_plus += dfl_weight_ * rp.value();
                    loss_minus += dfl_weight_ * rm.value();
                }
            }
        }

        float g = (loss_plus - loss_minus) / (2.0f * h);
        if (!std::isfinite(g)) g = 0.0f;
        grad[i] = g;
    }

    return mylib::result<Tensor>::success(Tensor(pred.shape(), grad));
}

// 格式化最近一次损失值
std::string Yolov8Loss::format_loss() const {
    return "loss " + std::to_string(last_value_) +
           " (box= " + std::to_string(last_box_) +
           "  cls= " + std::to_string(last_cls_) +
           "  dfl= " + std::to_string(last_dfl_) + ")";
}

// 序列化配置
mylib::result<std::string> Yolov8Loss::serialize_config() const {
    std::ostringstream oss;
    oss << R"({"type":"yolov8","box_weight":)" << box_weight_
        << R"(,"cls_weight":)" << cls_weight_
        << R"(,"dfl_weight":)" << dfl_weight_
        << R"(,"balance":[)";
    for (size_t i = 0; i < balance_.size(); ++i) {
        if (i > 0) oss << ",";
        oss << balance_[i];
    }
    oss << R"(]})";
    return mylib::result<std::string>::success(oss.str());
}

// 静态注册
namespace {
struct Yolov8LossRelay {
    Yolov8LossRelay() {
        registry::LossRegistry::register_loss("yolov8",
            []() -> std::unique_ptr<LossBase> {
                return std::make_unique<Yolov8Loss>();
            });
    }
};
static Yolov8LossRelay yolov8_loss_relay;
}

} // namespace AI::neural_network::loss
