// trainer.cpp - 训练器实现
//
// 训练流程：create+setup+init_params 算子 → 逐样本前向 → MSE 损失/梯度 →
// 逆序 backward（累积参数梯度）→ 满 gradient_accumulation 批后 Optimizer.step →
// step 后 zero_grad → 记录每 epoch 平均损失 →（save_every>0 时存检查点）

#include "AI/neural_network/training/trainer.h"
#include "AI/neural_network/training/optimizer.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "message/print.hpp"

#include <random>
#include <memory>

namespace AI::neural_network::training {

namespace {

// 依据配置配置具体算子（setup 不在 OperatorBase 接口中，需按具体类型分发）
mylib::result<void> configure_operator(const std::shared_ptr<OperatorBase>& op,
                                       const OperatorConfig& cfg) {
    if (auto* d = dynamic_cast<operators::DenseOperator*>(op.get())) return d->setup(cfg);
    if (auto* c = dynamic_cast<operators::Conv2dOperator*>(op.get())) return c->setup(cfg);
    if (auto* b = dynamic_cast<operators::BatchNormOperator*>(op.get())) return b->setup(cfg);
    if (auto* s = dynamic_cast<operators::SiluOperator*>(op.get())) {
        (void)s; // 无 setup，直接成功
        return mylib::result<void>::success();
    }
    if (auto* u = dynamic_cast<operators::UpsampleOperator*>(op.get())) {
        (void)u; // 无 setup，通过构造函数配置
        return mylib::result<void>::success();
    }
    if (auto* co = dynamic_cast<operators::ConcatOperator*>(op.get())) {
        (void)co; // 无 setup，通过构造函数配置
        return mylib::result<void>::success();
    }
    if (auto* c2 = dynamic_cast<operators::C2fOperator*>(op.get())) return c2->setup(cfg);
    if (auto* sp = dynamic_cast<operators::SPPFOperator*>(op.get())) return sp->setup(cfg);
    if (auto* dh = dynamic_cast<operators::DetectHeadOperator*>(op.get())) return dh->setup(cfg);
    return mylib::result<void>::success();
}

// MSE 损失：loss = mean((out - target)^2)
float mse_loss(const Tensor& out, const Tensor& target) {
    const size_t n = target.size();
    if (n == 0) return 0.0f;
    const float* o = out.data();
    const float* t = target.data();
    double acc = 0.0;
    for (size_t i = 0; i < n; ++i) {
        double d = static_cast<double>(o[i]) - static_cast<double>(t[i]);
        acc += d * d;
    }
    return static_cast<float>(acc / static_cast<double>(n));
}

// MSE 梯度：对 out 的梯度 = 2*(out - target)/N
Tensor mse_grad(const Tensor& out, const Tensor& target) {
    const size_t n = out.size();
    core::aligned_vector<float> g(n > 0 ? n : 0);
    if (n > 0) {
        const float* o = out.data();
        const float* t = target.data();
        const float inv_n = 1.0f / static_cast<float>(n);
        for (size_t i = 0; i < n; ++i) {
            g[i] = 2.0f * (o[i] - t[i]) * inv_n;
        }
    }
    return Tensor(out.shape(), g);
}

// 检查点格式名 -> 扩展名
std::string format_extension(const std::string& fmt) {
    if (fmt == "yaml")     return "yaml";
    if (fmt == "onnx")     return "onnx";
    return "json";
}

} // namespace

Trainer::Trainer(TrainConfig cfg) : config_(std::move(cfg)) {}

mylib::result<void> Trainer::build_chain_(const std::vector<OperatorConfig>& cfgs) {
    ops_.clear();
    ops_.reserve(cfgs.size());

    // 1) 依配置逐个 create + setup
    for (const auto& cfg : cfgs) {
        auto created = registry::OperatorRegistry::create(cfg.type);
        if (!created.ok()) {
            return mylib::result<void>::failure(
                mylib::error_code::not_found,
                "Trainer: 算子类型未注册: " + cfg.type + "（" + created.message() + "）");
        }
        auto op = created.value();
        auto setup = configure_operator(op, cfg);
        if (!setup.ok()) {
            return mylib::result<void>::failure(setup.error(), setup.message());
        }
        ops_.push_back(std::move(op));
    }

    // 2) 全部 setup 完成后统一随机初始化
    std::mt19937 rng(config_.seed);
    for (auto& op : ops_) {
        auto init = op->init_params(rng);
        if (!init.ok()) {
            return mylib::result<void>::failure(init.error(), init.message());
        }
    }
    return mylib::result<void>::success();
}

mylib::result<Tensor> Trainer::forward_chain_(const Tensor& input) {
    Tensor x = input;
    for (auto& op : ops_) {
        auto fwd = op->forward(x);
        if (!fwd.ok()) {
            return mylib::result<Tensor>::failure(fwd.error(), fwd.message());
        }
        x = std::move(fwd.value());
    }
    return mylib::result<Tensor>::success(std::move(x));
}

mylib::result<Tensor> Trainer::backward_chain_(const Tensor& grad_output) {
    Tensor g = grad_output;
    for (auto it = ops_.rbegin(); it != ops_.rend(); ++it) {
        auto bwd = (*it)->backward(g);
        if (!bwd.ok()) {
            return mylib::result<Tensor>::failure(bwd.error(), bwd.message());
        }
        // 中间各层梯度不再使用（猜用于链式回传的上一层）
        g = std::move(bwd.value());
    }
    return mylib::result<Tensor>::success(std::move(g));
}

mylib::result<TrainResult> Trainer::run(
    const std::vector<OperatorConfig>& ops,
    const std::vector<data::Batch>& batches) {

    TrainResult result;

    // 构建算子链（含 setup + 随机初始化）
    auto build = build_chain_(ops);
    if (!build.ok()) {
        result.message = build.message();
        return mylib::result<TrainResult>::success(std::move(result));
    }

    // 构造优化器（SGD），注册本链所有算子的参数
    OptimizerConfig ocfg;
    ocfg.kind = OptimizerKind::SGD;
    ocfg.learning_rate = config_.learning_rate;
    ocfg.weight_decay = config_.weight_decay;
    ocfg.max_grad_norm = config_.max_grad_norm;
    std::unique_ptr<Optimizer> opt = std::make_unique<Optimizer>(ocfg);
    for (auto& op : ops_) {
        auto added = opt->add_parameters(op->parameters());
        if (!added.ok()) {
            result.message = added.message();
            return mylib::result<TrainResult>::success(std::move(result));
        }
    }

    // 配置驱动损失：cfg.loss.type 非空时经 LossRegistry 创建；否则回退内置 MSE
    std::shared_ptr<LossBase> loss_fn;
    if (!config_.loss.type.empty()) {
        auto created = registry::LossRegistry::create(config_.loss.type);
        if (!created.ok()) {
            result.message = "Trainer: 损失类型未注册 '" + config_.loss.type +
                             "'，回退 MSE（" + created.message() + "）";
        } else {
            loss_fn = created.value();
        }
    }

    const int grad_acc = config_.gradient_accumulation > 0 ? config_.gradient_accumulation : 1;
    int step_counter = 0;
    const size_t batch_count = batches.size();

    for (int epoch = 0; epoch < config_.epochs; ++epoch) {
        float epoch_loss = 0.0f;
        size_t n_samples = 0;

        for (size_t bi = 0; bi < batch_count; ++bi) {
            const auto& batch = batches[bi];

            // 逐样本前向 + 反向（算子为单样本语义，纯 CPU 逐样本循环）
            for (size_t s = 0; s < batch.inputs.size(); ++s) {
                auto fwd = forward_chain_(batch.inputs[s]);
                if (!fwd.ok()) {
                    result.message = fwd.message();
                    return mylib::result<TrainResult>::success(std::move(result));
                }
                const Tensor& out = fwd.value();
                const Tensor& target = batch.targets[s];
                // MSE 兜底路径须校验尺寸一致；配置驱动损失自行校验其输入约定
                if (!loss_fn && target.size() != out.size()) {
                    result.message = "Trainer: 样本输出与目标尺寸不一致";
                    return mylib::result<TrainResult>::success(std::move(result));
                }

                Tensor gout;
                if (loss_fn) {
                    // 配置驱动损失：compute + gradient
                    auto lc = loss_fn->compute(out, target);
                    if (!lc.ok()) {
                        result.message = "Trainer: 损失计算失败（" + lc.message() + "）";
                        return mylib::result<TrainResult>::success(std::move(result));
                    }
                    epoch_loss += lc.value();
                    auto lg = loss_fn->gradient(out, target);
                    if (!lg.ok()) {
                        result.message = "Trainer: 损失梯度失败（" + lg.message() + "）";
                        return mylib::result<TrainResult>::success(std::move(result));
                    }
                    gout = std::move(lg.value());
                } else {
                    epoch_loss += mse_loss(out, target);
                    gout = mse_grad(out, target);
                }
                ++n_samples;

                auto bwd = backward_chain_(gout);
                if (!bwd.ok()) {
                    result.message = bwd.message();
                    return mylib::result<TrainResult>::success(std::move(result));
                }
            }

            // 梯度积累：累计满 grad_acc 批或到末尾时 step 一次
            ++step_counter;
            if (step_counter >= grad_acc || bi + 1 == batch_count) {
                auto step = opt->step();
                if (!step.ok()) {
                    result.message = step.message();
                    return mylib::result<TrainResult>::success(std::move(result));
                }
                opt->zero_grad();
                step_counter = 0;
            }
        }

        // 记录本 epoch 平均损失
        float avg = (n_samples > 0) ? (epoch_loss / static_cast<float>(n_samples)) : 0.0f;
        result.losses.push_back(avg);
        print(MES::_inf, "Epoch {}/{} 汇总 | avg_loss= {:.6f}", epoch, config_.epochs, avg);

        // 周期保存检查点
        if (config_.save_every > 0 && (epoch + 1) % config_.save_every == 0
            && !config_.checkpoint_dir.empty()) {
            std::string path = config_.checkpoint_dir + "/epoch_" +
                               std::to_string(epoch + 1) + "." +
                               format_extension(config_.checkpoint_format);
            // 直接带训练元数据落盘（Trainer::save 旧签名保持不变，供其他调用方使用）
            auto saved = CheckpointIO::save(ops_, path,
                                            CheckpointMetadata{epoch + 1, avg});
            if (!saved.ok()) {
                result.message = saved.message();
                return mylib::result<TrainResult>::success(std::move(result));
            }
        }
    }

    result.ok = true;
    result.final_loss = result.losses.empty() ? 0.0f : result.losses.back();
    return mylib::result<TrainResult>::success(std::move(result));
}

mylib::result<void> Trainer::save(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const std::string& path) const {
    return CheckpointIO::save(ops, path);
}

mylib::result<void> Trainer::load(
    std::vector<std::shared_ptr<OperatorBase>>& ops,
    const std::string& path) const {
    return CheckpointIO::load_into(path, ops);
}

} // namespace AI::neural_network::training