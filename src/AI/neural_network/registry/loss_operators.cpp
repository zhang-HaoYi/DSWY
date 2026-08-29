// loss_operators.cpp - 内置损失函数实现
// 实现 MSE、CrossEntropy、Ciou、Dfl 四个损失函数并注册到 LossRegistry
//
// 功能：
// - MseLoss：均方误差，compute 返回 mean((pred-target)^2)，gradient 返回 2*(pred-target)/N
// - CrossEntropyLoss：多分类交叉熵（配合 softmax 使用，pred 为各类 logits）
// - CiouLoss：YOLOv8 边界框回归（1-CIoU），pred/target 为 [N,4] 或 [4]（cx,cy,w,h）
// - DflLoss：YOLOv8 分布聚焦损失，pred [N,reg_max]，target [N,1]（连续位置）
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
    return mylib::result<float>::success(static_cast<float>(acc / static_cast<double>(n)));
}

mylib::result<Tensor> MseLoss::gradient(const Tensor& pred, const Tensor& target) {
    const size_t n = pred.size();
    if (target.size() != n) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "MseLoss::gradient: pred 与 target 尺寸不一致");
    }
    std::vector<float> g((n > 0) ? n : 0, 0.0f);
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
    return mylib::result<float>::success(static_cast<float>(-log_softmax));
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
    std::vector<float> g(n, 0.0f);
    for (size_t i = 0; i < n; ++i) {
        float soft = static_cast<float>(std::exp(static_cast<double>(p[i]) - maxv) / sum_exp);
        g[i] = soft - (i == static_cast<size_t>(label) ? 1.0f : 0.0f);
    }
    return mylib::result<Tensor>::success(Tensor(pred.shape(), g));
}

mylib::result<std::string> CrossEntropyLoss::serialize_config() const {
    return mylib::result<std::string>::success(R"({"type":"cross_entropy"})");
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
    return mylib::result<float>::success(static_cast<float>(acc / static_cast<double>(n)));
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
    std::vector<float> g(p, 0.0f);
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
    std::vector<float> probs(reg_max);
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
    return mylib::result<float>::success(static_cast<float>(acc / static_cast<double>(n)));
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
    std::vector<float> g(total, 0.0f);
    const float inv_n = 1.0f / static_cast<float>(n);
    std::vector<float> probs(reg_max);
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
        std::vector<float> target_p(reg_max, 0.0f);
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
    }
};

static LossRegistrar loss_registrar;

} // namespace AI::neural_network::operators