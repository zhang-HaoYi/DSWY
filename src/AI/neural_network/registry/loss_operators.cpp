// loss_operators.cpp - 内置损失函数实现
// 实现 MSE、CrossEntropy、Ciou、Dfl、BinaryCrossEntropy、Focal、Huber 七个损失函数
//
// 功能：
// - MseLoss：均方误差，compute 返回 mean((pred-target)^2)，gradient 返回 2*(pred-target)/N
// - CrossEntropyLoss：多分类交叉熵（配合 softmax 使用，pred 为各类 logits）
// - CiouLoss：YOLOv8 边界框回归（1-CIoU），pred/target 为 [N,4] 或 [4]（cx,cy,w,h）
// - DflLoss：YOLOv8 分布聚焦损失，pred [N,reg_max]，target [N,1]（连续位置）
// - BinaryCrossEntropyLoss：二元交叉熵，eps 可配置（默认 1e-7）
// - FocalLoss：Focal 损失，alpha/gamma 可配置（默认 0.25/2.0）
// - HuberLoss：Huber 平滑 L1 损失，delta 可配置（默认 1.0）
//
// 全程 mylib::result，不抛异常

#include "AI/neural_network/registry/loss_operators.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/registry/loss_registry.h"

#include <cmath>
#include <algorithm>
#include <vector>

namespace AI::neural_network::operators {

// ─────────────── MSE 均方误差 ───────────────
mylib::result<float> MseLoss::compute(const Tensor& pred, const Tensor& target) {
    const size_t n = pred.size();
    const size_t tn = target.size();
    if (n == 0 || tn != n) {
        return mylib::result<float>::failure(
            mylib::error_code::invalid_argument,
            "MseLoss::compute: pred 与 target 尺寸不一致");
    }
    const float* p = pred.data();
    const float* t = target.data();
    double acc = 0.0;
    for (size_t i = 0; i < n; ++i) {
        double d = static_cast<double>(p[i]) - static_cast<double>(t[i]);
        acc += d * d;
    }
    float result = static_cast<float>(acc / static_cast<double>(n));
    last_value_ = result;
    return mylib::result<float>::success(result);
}

mylib::result<Tensor> MseLoss::gradient(const Tensor& pred, const Tensor& target) {
    const size_t n = pred.size();
    if (target.size() != n) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "MseLoss::gradient: pred 与 target 尺寸不一致");
    }
    core::aligned_vector<float> g((n > 0) ? n : 0, 0.0f);
    if (n > 0) {
        const float* p = pred.data();
        const float* t = target.data();
        const float inv_n = 1.0f / static_cast<float>(n);
        for (size_t i = 0; i < n; ++i) {
            g[i] = 2.0f * (p[i] - t[i]) * inv_n;
        }
    }
    return mylib::result<Tensor>::success(Tensor(pred.shape(), g));
}

mylib::result<std::string> MseLoss::serialize_config() const {
    return mylib::result<std::string>::success(R"({"type":"mse"})");
}

std::string MseLoss::format_loss() const {
    return "loss " + std::to_string(last_value_) + " (mse)";
}

// ─────────────── CrossEntropy 交叉熵（配合 softmax）───────────────
mylib::result<float> CrossEntropyLoss::compute(const Tensor& pred, const Tensor& target) {
    // pred: [N] logits 或 [1, C]；target: [N] 或标量类别索引
    const size_t n = pred.size();
    if (n == 0) {
        return mylib::result<float>::failure(
            mylib::error_code::invalid_argument,
            "CrossEntropyLoss::compute: 空输入");
    }
    // 数值稳定 softmax
    const float* p = pred.data();
    float maxv = p[0];
    for (size_t i = 1; i < n; ++i) maxv = std::fmax(maxv, p[i]);
    double sum_exp = 0.0;
    for (size_t i = 0; i < n; ++i) sum_exp += std::exp(static_cast<double>(p[i]) - maxv);
    // 目标类别
    long label = static_cast<long>(target.size() > 0 ? target.data()[0] : 0.0f);
    label = std::clamp<long>(label, 0, static_cast<long>(n) - 1);
    double log_softmax = (p[label] - maxv) - std::log(sum_exp);
    float result = static_cast<float>(-log_softmax);
    last_value_ = result;
    return mylib::result<float>::success(result);
}

mylib::result<Tensor> CrossEntropyLoss::gradient(const Tensor& pred, const Tensor& target) {
    const size_t n = pred.size();
    if (n == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "CrossEntropyLoss::gradient: 空输入");
    }
    const float* p = pred.data();
    float maxv = p[0];
    for (size_t i = 1; i < n; ++i) maxv = std::fmax(maxv, p[i]);
    double sum_exp = 0.0;
    for (size_t i = 0; i < n; ++i) sum_exp += std::exp(static_cast<double>(p[i]) - maxv);
    long label = static_cast<long>(target.size() > 0 ? target.data()[0] : 0.0f);
    label = std::clamp<long>(label, 0, static_cast<long>(n) - 1);
    // dL/dp = softmax(p) - onehot(label)
    core::aligned_vector<float> g(n, 0.0f);
    for (size_t i = 0; i < n; ++i) {
        float soft = static_cast<float>(std::exp(static_cast<double>(p[i]) - maxv) / sum_exp);
        g[i] = soft - (i == static_cast<size_t>(label) ? 1.0f : 0.0f);
    }
    return mylib::result<Tensor>::success(Tensor(pred.shape(), g));
}

mylib::result<std::string> CrossEntropyLoss::serialize_config() const {
    return mylib::result<std::string>::success(R"({"type":"cross_entropy"})");
}

std::string CrossEntropyLoss::format_loss() const {
    return "loss " + std::to_string(last_value_) + " (cross_entropy)";
}

// ─────────────── Ciou 边界框回归损失（YOLOv8）───────────────
namespace {

// 圆周率常量（避免依赖平台相关的 M_PI）
constexpr float kPiCiou = 3.14159265358979323846f;
constexpr float kEpsCiou = 1e-7f;

// 单个预测框 vs 单个真值框的 CIoU 损失（1-CIoU）。
// 输入均为 (cx, cy, w, h)。共同映射为 xyxy 计算 IoU、最小外接矩形、宽高比 v 与权重 alpha。
// 数学定义参考旧分支 bbox_utils.h 的 ciou() 与 detect_head.cpp 的 ciou_loss。
float ciou_forward(float px, float py, float pw, float ph,
                   float tx, float ty, float tw, float th) {
    // 转 xyxy
    const float p_x1 = px - pw * 0.5f, p_y1 = py - ph * 0.5f;
    const float p_x2 = px + pw * 0.5f, p_y2 = py + ph * 0.5f;
    const float t_x1 = tx - tw * 0.5f, t_y1 = ty - th * 0.5f;
    const float t_x2 = tx + tw * 0.5f, t_y2 = ty + th * 0.5f;

    // 交集
    const float i_x1 = std::fmax(p_x1, t_x1), i_y1 = std::fmax(p_y1, t_y1);
    const float i_x2 = std::fmin(p_x2, t_x2), i_y2 = std::fmin(p_y2, t_y2);
    const float inter_w = std::fmax(0.0f, i_x2 - i_x1);
    const float inter_h = std::fmax(0.0f, i_y2 - i_y1);
    const float inter = inter_w * inter_h;

    // 并集
    const float p_area = std::fmax(pw * ph, kEpsCiou);
    const float t_area = tw * th;
    const float union_area = p_area + t_area - inter;
    const float iou_val = inter / std::fmax(union_area, kEpsCiou);

    // 最小外接矩形
    const float c_w = std::fmax(std::fmax(p_x2, t_x2) - std::fmin(p_x1, t_x1), kEpsCiou);
    const float c_h = std::fmax(std::fmax(p_y2, t_y2) - std::fmin(p_y1, t_y1), kEpsCiou);
    const float c_diag = c_w * c_w + c_h * c_h;

    // 中心距离
    const float d2 = (px - tx) * (px - tx) + (py - ty) * (py - ty);

    // 宽高比一致性项 v、权重 alpha
    const float theta_diff = std::atan2(pw, ph) - std::atan2(tw, th);
    const float v = 4.0f / (kPiCiou * kPiCiou) * theta_diff * theta_diff;
    const float one_m_iou = std::fmax(1.0f - iou_val, 0.0f);
    const float alpha = v / std::fmax(one_m_iou + v, kEpsCiou);

    const float ciou = iou_val - d2 / std::fmax(c_diag, kEpsCiou) - alpha * v;
    float loss = 1.0f - ciou;
    if (!std::isfinite(loss)) loss = 1.0f;
    return loss;
}

// 对 pred 的 4 个坐标求中心差分数值梯度（梯度即损失对每个坐标的偏导）。
// 说明：CIoU 含 max/min 分段与 alpha 对 iou/v 的耦合，闭式求导易错；
// 采用任务允许的有限差分推导，保证与 compute 前向逐参数一致（rel_error≈0）。
void ciou_gradient_fd(const Tensor& p, const Tensor& t, size_t base,
                      float out_grad[4]) {
    constexpr float h = 1e-3f;
    const float* pp = p.data() + base;
    const float* tt = t.data() + base;
    const float tx = tt[0], ty = tt[1], tw = tt[2], th = tt[3];
    for (int k = 0; k < 4; ++k) {
        float a[4], b[4];
        for (int j = 0; j < 4; ++j) { a[j] = b[j] = pp[j]; }
        a[k] += h;
        b[k] -= h;
        const float fp = ciou_forward(a[0], a[1], a[2], a[3], tx, ty, tw, th);
        const float fm = ciou_forward(b[0], b[1], b[2], b[3], tx, ty, tw, th);
        float g = (fp - fm) / (2.0f * h);
        if (!std::isfinite(g)) g = 0.0f;
        out_grad[k] = g;
    }
}

} // namespace

mylib::result<float> CiouLoss::compute(const Tensor& pred, const Tensor& target) {
    const size_t p = pred.size();
    const size_t t = target.size();
    if (p == 0 || p != t || p % 4 != 0) {
        return mylib::result<float>::failure(
            mylib::error_code::invalid_argument,
            "CiouLoss::compute: pred 与 target 元数须相等且为 4 的倍数");
    }
    const size_t n = p / 4;
    const float* pt = pred.data();
    const float* tt = target.data();
    double acc = 0.0;
    for (size_t i = 0; i < n; ++i) {
        acc += ciou_forward(pt[4*i], pt[4*i+1], pt[4*i+2], pt[4*i+3],
                            tt[4*i], tt[4*i+1], tt[4*i+2], tt[4*i+3]);
    }
    float result = static_cast<float>(acc / static_cast<double>(n));
    last_value_ = result;
    return mylib::result<float>::success(result);
}

mylib::result<Tensor> CiouLoss::gradient(const Tensor& pred, const Tensor& target) {
    const size_t p = pred.size();
    const size_t t = target.size();
    if (p == 0 || p != t || p % 4 != 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "CiouLoss::gradient: pred 与 target 元数须相等且为 4 的倍数");
    }
    const size_t n = p / 4;
    core::aligned_vector<float> g(p, 0.0f);
    const float inv_n = 1.0f / static_cast<float>(n);
    if (n > 0) {
        for (size_t i = 0; i < n; ++i) {
            float grad[4];
            ciou_gradient_fd(pred, target, 4 * i, grad);
            for (int k = 0; k < 4; ++k) g[4*i + static_cast<size_t>(k)] = grad[k] * inv_n;
        }
    }
    return mylib::result<Tensor>::success(Tensor(pred.shape(), g));
}

mylib::result<std::string> CiouLoss::serialize_config() const {
    return mylib::result<std::string>::success(R"({"type":"ciou"})");
}

std::string CiouLoss::format_loss() const {
    return "loss " + std::to_string(last_value_) + " (ciou)";
}

// ─────────────── Dfl 分布聚焦损失（YOLOv8）───────────────
mylib::result<float> DflLoss::compute(const Tensor& pred, const Tensor& target) {
    const size_t total = pred.size();
    if (total == 0) {
        return mylib::result<float>::failure(
            mylib::error_code::invalid_argument, "DflLoss::compute: 空输入");
    }
    const size_t reg_max = pred.dim(1) > 0 ? pred.dim(1) : total;
    const size_t n = reg_max > 0 ? total / reg_max : 0;
    if (n == 0 || target.size() != n) {
        return mylib::result<float>::failure(
            mylib::error_code::invalid_argument,
            "DflLoss::compute: pred/target 尺寸不匹配（pred [N,reg_max], target [N,1]）");
    }
    const float* pt = pred.data();
    const float* tt = target.data();
    core::aligned_vector<float> probs(reg_max);
    double acc = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const float* row = pt + i * reg_max;
        // 数值稳定 softmax
        float maxv = row[0];
        for (size_t j = 1; j < reg_max; ++j) maxv = std::fmax(maxv, row[j]);
        double sum_exp = 0.0;
        for (size_t j = 0; j < reg_max; ++j) sum_exp += std::exp(static_cast<double>(row[j]) - maxv);
        for (size_t j = 0; j < reg_max; ++j) probs[j] = static_cast<float>(std::exp(static_cast<double>(row[j]) - maxv) / sum_exp);
        // 真值连续位置，取邻域两整数区间的加权 CE
        float tl = tt[i];
        long fl = static_cast<long>(std::floor(tl));
        fl = std::clamp<long>(fl, 0, static_cast<long>(reg_max) - 1);
        long fr = std::min<long>(fl + 1, static_cast<long>(reg_max) - 1);
        const float frac = std::fmin(1.0f, std::fmax(0.0f, tl - static_cast<float>(fl)));
        const double ps0 = static_cast<double>(probs[static_cast<size_t>(fl)]);
        const double ps1 = static_cast<double>(probs[static_cast<size_t>(fr)]);
        acc += -((1.0 - static_cast<double>(frac)) * std::log(std::fmax(ps0, 1e-10)) +
                 static_cast<double>(frac) * std::log(std::fmax(ps1, 1e-10)));
    }
    float result = static_cast<float>(acc / static_cast<double>(n));
    last_value_ = result;
    return mylib::result<float>::success(result);
}

mylib::result<Tensor> DflLoss::gradient(const Tensor& pred, const Tensor& target) {
    const size_t total = pred.size();
    if (total == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument, "DflLoss::gradient: 空输入");
    }
    const size_t reg_max = pred.dim(1) > 0 ? pred.dim(1) : total;
    const size_t n = reg_max > 0 ? total / reg_max : 0;
    if (n == 0 || target.size() != n) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "DflLoss::gradient: pred/target 尺寸不匹配（pred [N,reg_max], target [N,1]）");
    }
    const float* pt = pred.data();
    const float* tt = target.data();
    core::aligned_vector<float> g(total, 0.0f);
    const float inv_n = 1.0f / static_cast<float>(n);
    core::aligned_vector<float> probs(reg_max);
    for (size_t i = 0; i < n; ++i) {
        const size_t base = i * reg_max;
        const float* row = pt + base;
        float maxv = row[0];
        for (size_t j = 1; j < reg_max; ++j) maxv = std::fmax(maxv, row[j]);
        double sum_exp = 0.0;
        for (size_t j = 0; j < reg_max; ++j) sum_exp += std::exp(static_cast<double>(row[j]) - maxv);
        for (size_t j = 0; j < reg_max; ++j) probs[j] = static_cast<float>(std::exp(static_cast<double>(row[j]) - maxv) / sum_exp);
        // 软标签目标分布
        float tl = tt[i];
        long fl = static_cast<long>(std::floor(tl));
        fl = std::clamp<long>(fl, 0, static_cast<long>(reg_max) - 1);
        long fr = std::min<long>(fl + 1, static_cast<long>(reg_max) - 1);
        const float frac = std::fmin(1.0f, std::fmax(0.0f, tl - static_cast<float>(fl)));
        core::aligned_vector<float> target_p(reg_max, 0.0f);
        target_p[static_cast<size_t>(fl)] += (1.0f - frac);
        target_p[static_cast<size_t>(fr)] += frac;
        // 交叉熵梯度：softmax - target_distribution
        for (size_t j = 0; j < reg_max; ++j) {
            g[base + j] = (probs[j] - target_p[j]) * inv_n;
            if (!std::isfinite(g[base + j])) g[base + j] = 0.0f;
        }
    }
    return mylib::result<Tensor>::success(Tensor(pred.shape(), g));
}

mylib::result<std::string> DflLoss::serialize_config() const {
    return mylib::result<std::string>::success(R"({"type":"dfl"})");
}

std::string DflLoss::format_loss() const {
    return "loss " + std::to_string(last_value_) + " (dfl)";
}

// ─────────────── BinaryCrossEntropy 二元交叉熵 ───────────────
mylib::result<float> BinaryCrossEntropyLoss::compute(const Tensor& pred, const Tensor& target) {
    const size_t n = pred.size();
    const size_t tn = target.size();
    if (n == 0 || tn != n) {
        return mylib::result<float>::failure(
            mylib::error_code::invalid_argument,
            "BinaryCrossEntropyLoss::compute: pred 与 target 尺寸不一致");
    }
    const float* p = pred.data();
    const float* t = target.data();
    const double eps = static_cast<double>(eps_);
    double acc = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double pi = static_cast<double>(p[i]);
        const double ti = static_cast<double>(t[i]);
        acc += -(ti * std::log(pi + eps) + (1.0 - ti) * std::log(1.0 - pi + eps));
    }
    float result = static_cast<float>(acc / static_cast<double>(n));
    last_value_ = result;
    return mylib::result<float>::success(result);
}

mylib::result<Tensor> BinaryCrossEntropyLoss::gradient(const Tensor& pred, const Tensor& target) {
    const size_t n = pred.size();
    if (target.size() != n) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "BinaryCrossEntropyLoss::gradient: pred 与 target 尺寸不一致");
    }
    core::aligned_vector<float> g(n, 0.0f);
    if (n > 0) {
        const float* p = pred.data();
        const float* t = target.data();
        const float inv_n = 1.0f / static_cast<float>(n);
        for (size_t i = 0; i < n; ++i) {
            const float pi = p[i] + eps_;
            const float one_minus_pi = 1.0f - p[i] + eps_;
            g[i] = -(t[i] / pi - (1.0f - t[i]) / one_minus_pi) * inv_n;
        }
    }
    return mylib::result<Tensor>::success(Tensor(pred.shape(), g));
}

mylib::result<std::string> BinaryCrossEntropyLoss::serialize_config() const {
    // eps 默认 1e-7，非默认时序列化
    if (std::fabs(eps_ - 1e-7f) > 1e-10f) {
        return mylib::result<std::string>::success(
            R"({"type":"binary_cross_entropy","eps":)" + std::to_string(eps_) + "}");
    }
    return mylib::result<std::string>::success(R"({"type":"binary_cross_entropy"})");
}

std::string BinaryCrossEntropyLoss::format_loss() const {
    return "loss " + std::to_string(last_value_) + " (bce)";
}

// ─────────────── Focal Loss ───────────────
mylib::result<float> FocalLoss::compute(const Tensor& pred, const Tensor& target) {
    const size_t n = pred.size();
    const size_t tn = target.size();
    if (n == 0 || tn != n) {
        return mylib::result<float>::failure(
            mylib::error_code::invalid_argument,
            "FocalLoss::compute: pred 与 target 尺寸不一致");
    }
    const float* p = pred.data();
    const float* t = target.data();
    const double alpha = static_cast<double>(alpha_);
    const double gamma = static_cast<double>(gamma_);
    constexpr double kEpsFocal = 1e-7;
    double acc = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double pi = std::fmax(static_cast<double>(p[i]), kEpsFocal);
        const double ti = static_cast<double>(t[i]);
        // p_t: 目标类别的预测概率
        // 对于二元标签，p_t = t * pred + (1 - t) * (1 - pred)
        const double pt = ti * pi + (1.0 - ti) * (1.0 - pi);
        const double focal_weight = alpha * std::pow(1.0 - pt, gamma);
        // 标准二元交叉熵项：-(t*log(p) + (1-t)*log(1-p))
        const double bce = -(ti * std::log(pi) + (1.0 - ti) * std::log(1.0 - pi));
        acc += focal_weight * bce;
    }
    float result = static_cast<float>(acc / static_cast<double>(n));
    last_value_ = result;
    return mylib::result<float>::success(result);
}

mylib::result<Tensor> FocalLoss::gradient(const Tensor& pred, const Tensor& target) {
    const size_t n = pred.size();
    if (target.size() != n) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "FocalLoss::gradient: pred 与 target 尺寸不一致");
    }
    core::aligned_vector<float> g(n, 0.0f);
    if (n > 0) {
        const float* p = pred.data();
        const float* t = target.data();
        const float inv_n = 1.0f / static_cast<float>(n);
        constexpr float kEpsFocal = 1e-7f;
        for (size_t i = 0; i < n; ++i) {
            const float pi = std::fmax(p[i], kEpsFocal);
            const float one_minus_pi = std::fmax(1.0f - p[i], kEpsFocal);
            // p_t
            const float pt = t[i] * pi + (1.0f - t[i]) * one_minus_pi;
            const float focal_weight = alpha_ * std::pow(1.0f - pt, gamma_);
            // dFL/dp = alpha * (1-pt)^gamma * [ -gamma * log(p_t) * dpt/dp + (1-pt)^(-1) * dpt/dp * bce ]
            // 简化：对 pred 的导数
            // dpt/dp = t - (1-t)（当 target=1 时 dpt/dp=1，当 target=0 时 dpt/dp=-1）
            const float dpt_dp = t[i] - (1.0f - t[i]);
            // dFL/dp = focal_weight * [ -gamma * log(pt) * dpt_dp / pt ... ]
            // 实际上更精确的推导：
            // FL = alpha * (1-pt)^gamma * BCE
            // dFL/dp = alpha * [ gamma * (1-pt)^(gamma-1) * (-dpt/dp) * BCE + (1-pt)^gamma * dBCE/dp ]
            // dBCE/dp = (t/p) - ((1-t)/(1-p)) = -(t/p - (1-t)/(1-p))（注意BCE = -(t*log(p)+(1-t)*log(1-p))）
            // dBCE/dp = -t/p + (1-t)/(1-p) ... 实际上 dBCE/dp = -t/p + (1-t)/(1-p) 不对
            // BCE = -(t*log(p) + (1-t)*log(1-p))
            // dBCE/dp = -t/p + (1-t)/(1-p)
            // 但我们定义的BCE里已经有了负号，所以：
            // dFL/dp = alpha * (1-pt)^gamma * [ gamma * (-dpt/dp) * log(1-pt) + (-t/p + (1-t)/(1-p)) ]
            // 其中 log(1-pt) 是从 (1-pt)^gamma 的导数来的
            // 简化：
            const float log_one_minus_pt = std::log(std::fmax(1.0f - pt, 1e-10f));
            const float dBCE_dp = -t[i] / pi + (1.0f - t[i]) / one_minus_pi;
            g[i] = focal_weight * (gamma_ * dpt_dp * log_one_minus_pt + dBCE_dp) * inv_n;
            if (!std::isfinite(g[i])) g[i] = 0.0f;
        }
    }
    return mylib::result<Tensor>::success(Tensor(pred.shape(), g));
}

mylib::result<std::string> FocalLoss::serialize_config() const {
    // alpha 默认 0.25，gamma 默认 2.0，非默认时序列化
    bool alpha_non_default = std::fabs(alpha_ - 0.25f) > 1e-10f;
    bool gamma_non_default = std::fabs(gamma_ - 2.0f) > 1e-10f;
    if (alpha_non_default || gamma_non_default) {
        std::string json = R"({"type":"focal")";
        if (alpha_non_default) json += R"(,"alpha":)" + std::to_string(alpha_);
        if (gamma_non_default) json += R"(,"gamma":)" + std::to_string(gamma_);
        json += "}";
        return mylib::result<std::string>::success(json);
    }
    return mylib::result<std::string>::success(R"({"type":"focal"})");
}

std::string FocalLoss::format_loss() const {
    return "loss " + std::to_string(last_value_) + " (focal)";
}

// ─────────────── Huber 平滑 L1 损失 ───────────────
mylib::result<float> HuberLoss::compute(const Tensor& pred, const Tensor& target) {
    const size_t n = pred.size();
    const size_t tn = target.size();
    if (n == 0 || tn != n) {
        return mylib::result<float>::failure(
            mylib::error_code::invalid_argument,
            "HuberLoss::compute: pred 与 target 尺寸不一致");
    }
    const float* p = pred.data();
    const float* t = target.data();
    const double d = static_cast<double>(delta_);
    double acc = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double diff = static_cast<double>(p[i]) - static_cast<double>(t[i]);
        const double abs_diff = std::fabs(diff);
        if (abs_diff <= d) {
            acc += 0.5 * diff * diff;
        } else {
            acc += d * (abs_diff - 0.5 * d);
        }
    }
    float result = static_cast<float>(acc / static_cast<double>(n));
    last_value_ = result;
    return mylib::result<float>::success(result);
}

mylib::result<Tensor> HuberLoss::gradient(const Tensor& pred, const Tensor& target) {
    const size_t n = pred.size();
    if (target.size() != n) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "HuberLoss::gradient: pred 与 target 尺寸不一致");
    }
    core::aligned_vector<float> g(n, 0.0f);
    if (n > 0) {
        const float* p = pred.data();
        const float* t = target.data();
        const float inv_n = 1.0f / static_cast<float>(n);
        for (size_t i = 0; i < n; ++i) {
            const float diff = p[i] - t[i];
            if (std::fabs(diff) <= delta_) {
                g[i] = diff * inv_n;
            } else {
                g[i] = delta_ * std::copysign(1.0f, diff) * inv_n;
            }
        }
    }
    return mylib::result<Tensor>::success(Tensor(pred.shape(), g));
}

mylib::result<std::string> HuberLoss::serialize_config() const {
    // delta 默认 1.0，非默认时序列化
    if (std::fabs(delta_ - 1.0f) > 1e-10f) {
        return mylib::result<std::string>::success(
            R"({"type":"huber","delta":)" + std::to_string(delta_) + "}");
    }
    return mylib::result<std::string>::success(R"({"type":"huber"})");
}

std::string HuberLoss::format_loss() const {
    return "loss " + std::to_string(last_value_) + " (huber)";
}

// ─────────────── 静态注册 ───────────────
struct LossRegistrar {
    LossRegistrar() {
        registry::LossRegistry::register_loss("mse",
            []() { return std::make_unique<MseLoss>(); });
        registry::LossRegistry::register_loss("cross_entropy",
            []() { return std::make_unique<CrossEntropyLoss>(); });
        registry::LossRegistry::register_loss("ciou",
            []() { return std::make_unique<CiouLoss>(); });
        registry::LossRegistry::register_loss("dfl",
            []() { return std::make_unique<DflLoss>(); });
        registry::LossRegistry::register_loss("binary_cross_entropy",
            []() { return std::make_unique<BinaryCrossEntropyLoss>(); });
        registry::LossRegistry::register_loss("focal",
            []() { return std::make_unique<FocalLoss>(); });
        registry::LossRegistry::register_loss("huber",
            []() { return std::make_unique<HuberLoss>(); });
    }
};

static LossRegistrar loss_registrar;

} // namespace AI::neural_network::operators