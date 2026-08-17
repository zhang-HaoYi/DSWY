// norm_layer.cpp - 归一化层实现
// 分离自 norm_layer.h（header-only → 独立编译单元）

#include "AI/network/layers/norm_layer.h"
#include <random>
#include <limits>

namespace AI {
namespace network {
namespace layers {

// ========== batch_norm_layer 实现 ==========

batch_norm_layer::batch_norm_layer(int features, float mom, float eps)
    : num_features(features), momentum(mom), epsilon(eps), training(true), spatial_size(1) {

    gamma.resize(num_features, 1.0f);
    beta.resize(num_features, 0.0f);
    running_mean.resize(num_features, 0.0f);
    running_var.resize(num_features, 1.0f);
    dgamma.resize(num_features, 0.0f);
    dbeta.resize(num_features, 0.0f);
}

void batch_norm_layer::set_training(bool mode) {
    training = mode;
}

void batch_norm_layer::forward(const core::aligned_vector<float>& batch_input, int batch_size, int spatial) {
    spatial_size = spatial;

    int total_size = batch_size * num_features * spatial_size;
    if (static_cast<int>(batch_input.size()) != total_size) {
        print(MES::_err, "<AI_NET_BATCHNORM> 前向传播输入大小不匹配");
        return;
    }

    input = batch_input;
    output.resize(total_size);
    normalized.resize(total_size);

    if (training) {
        // training 模式：永远使用当前 batch 的统计量，不区分 batch_size
        std::vector<float> mean(num_features, 0.0f);
        std::vector<float> var(num_features, 0.0f);
        std_dev.resize(num_features);

        int count = batch_size * spatial_size;

        for (int f = 0; f < num_features; ++f) {
            float sum = 0.0f;
            for (int b = 0; b < batch_size; ++b) {
                for (int s = 0; s < spatial_size; ++s) {
                    int idx = b * num_features * spatial_size + f * spatial_size + s;
                    sum += input[idx];
                }
            }
            mean[f] = sum / count;
        }

        for (int f = 0; f < num_features; ++f) {
            float sum_sq = 0.0f;
            for (int b = 0; b < batch_size; ++b) {
                for (int s = 0; s < spatial_size; ++s) {
                    int idx = b * num_features * spatial_size + f * spatial_size + s;
                    float diff = input[idx] - mean[f];
                    sum_sq += diff * diff;
                }
            }
            var[f] = sum_sq / count;
            std_dev[f] = std::sqrt(var[f] + epsilon);
        }

        for (int f = 0; f < num_features; ++f) {
            running_mean[f] = (1.0f - momentum) * running_mean[f] + momentum * mean[f];
            running_var[f] = (1.0f - momentum) * running_var[f] + momentum * var[f];
        }

        for (int b = 0; b < batch_size; ++b) {
            for (int f = 0; f < num_features; ++f) {
                for (int s = 0; s < spatial_size; ++s) {
                    int idx = b * num_features * spatial_size + f * spatial_size + s;
                    normalized[idx] = (input[idx] - mean[f]) / std_dev[f];
                    output[idx] = gamma[f] * normalized[idx] + beta[f];
                }
            }
        }
    } else {
        for (int b = 0; b < batch_size; ++b) {
            for (int f = 0; f < num_features; ++f) {
                float std = std::sqrt(running_var[f] + epsilon);
                for (int s = 0; s < spatial_size; ++s) {
                    int idx = b * num_features * spatial_size + f * spatial_size + s;
                    normalized[idx] = (input[idx] - running_mean[f]) / std;
                    output[idx] = gamma[f] * normalized[idx] + beta[f];
                }
            }
        }
    }
}

void batch_norm_layer::backward(const core::aligned_vector<float>& dout, core::aligned_vector<float>* din, int batch_size) {
    // 推理模式：用 running statistics
    if (!training) {
        if (din) {
            din->resize(dout.size());
            for (size_t i = 0; i < dout.size(); ++i) {
                int f = (i / spatial_size) % num_features;
                (*din)[i] = dout[i] * gamma[f] / std::sqrt(running_var[f] + epsilon);
            }
        }
        return;
    }

    // training 模式：严格使用 forward 保存的 batch 统计量（std_dev, normalized）
    int count = batch_size * spatial_size;

    std::fill(dgamma.begin(), dgamma.end(), 0.0f);
    std::fill(dbeta.begin(), dbeta.end(), 0.0f);

    for (int f = 0; f < num_features; ++f) {
        for (int b = 0; b < batch_size; ++b) {
            for (int s = 0; s < spatial_size; ++s) {
                int idx = b * num_features * spatial_size + f * spatial_size + s;
                dgamma[f] += dout[idx] * normalized[idx];
                dbeta[f] += dout[idx];
            }
        }
    }

    if (din) {
        din->resize(input.size());

        for (int f = 0; f < num_features; ++f) {
            // 标准 BN backward 公式：
            // dL/dx_i = (γ/σ) * (dout_i - (1/N)*Σdout_j - (x̂_i/N)*Σ(dout_j*x̂_j))
            //
            // 其中 N = batch_size * spatial_size
            //      x̂ = normalized (forward 保存)
            //      σ = std_dev (forward 保存)
            //
            // γ/σ clamp：防止 σ 极小时梯度被 316x 放大
            float inv_std = gamma[f] / std_dev[f];
            inv_std = std::max(-10.0f, std::min(10.0f, inv_std));

            // Σ dout_j
            float sum_dout = 0.0f;
            // Σ dout_j * x̂_j
            float sum_dout_xhat = 0.0f;

            for (int b = 0; b < batch_size; ++b) {
                for (int s = 0; s < spatial_size; ++s) {
                    int idx = b * num_features * spatial_size + f * spatial_size + s;
                    sum_dout += dout[idx];
                    sum_dout_xhat += dout[idx] * normalized[idx];
                }
            }

            for (int b = 0; b < batch_size; ++b) {
                for (int s = 0; s < spatial_size; ++s) {
                    int idx = b * num_features * spatial_size + f * spatial_size + s;
                    (*din)[idx] = inv_std * (dout[idx] - sum_dout / count
                                   - normalized[idx] * sum_dout_xhat / count);
                }
            }
        }
    }
}

void batch_norm_layer::update_weights(float learning_rate) {
    for (int f = 0; f < num_features; ++f) {
        gamma[f] -= learning_rate * dgamma[f];
        beta[f] -= learning_rate * dbeta[f];
    }
}

// ========== dropout_layer 实现 ==========

dropout_layer::dropout_layer(float rate) : drop_rate(rate), training(true) {}

void dropout_layer::set_training(bool mode) {
    training = mode;
}

void dropout_layer::forward(const core::aligned_vector<float>& batch_input, int batch_size) {
    output.resize(batch_input.size());

    if (training) {
        mask.resize(batch_input.size());

        std::random_device rd;
        std::mt19937 gen(rd());
        std::bernoulli_distribution dist(1.0 - drop_rate);

        for (size_t i = 0; i < batch_input.size(); ++i) {
            mask[i] = dist(gen) ? (1.0f / (1.0f - drop_rate)) : 0.0f;
            output[i] = batch_input[i] * mask[i];
        }
    } else {
        output = batch_input;
    }
}

void dropout_layer::backward(const core::aligned_vector<float>& dout, core::aligned_vector<float>* din, int batch_size) {
    if (!din) return;

    din->resize(dout.size());

    if (training) {
        for (size_t i = 0; i < dout.size(); ++i) {
            (*din)[i] = dout[i] * mask[i];
        }
    } else {
        *din = dout;
    }
}

} // namespace layers
} // namespace network
} // namespace AI