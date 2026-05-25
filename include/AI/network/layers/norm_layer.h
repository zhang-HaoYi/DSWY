#pragma once

#include <vector>
#include <cmath>
#include <algorithm>
#include <numeric>

#include "../../../message/print.hpp"

namespace AI {
namespace network {
namespace layers {

class batch_norm_layer {
public:
    int num_features;
    float momentum;
    float epsilon;
    
    std::vector<float> gamma;
    std::vector<float> beta;
    
    std::vector<float> running_mean;
    std::vector<float> running_var;
    
    std::vector<float> dgamma;
    std::vector<float> dbeta;
    
    std::vector<float> input;
    std::vector<float> output;
    std::vector<float> normalized;
    std::vector<float> std_dev;
    
    bool training;
    int spatial_size;
    
    batch_norm_layer(int features, float mom = 0.1f, float eps = 1e-5f)
        : num_features(features), momentum(mom), epsilon(eps), training(true), spatial_size(1) {
        
        gamma.resize(num_features, 1.0f);
        beta.resize(num_features, 0.0f);
        running_mean.resize(num_features, 0.0f);
        running_var.resize(num_features, 1.0f);
        dgamma.resize(num_features, 0.0f);
        dbeta.resize(num_features, 0.0f);
    }
    
    void set_training(bool mode) {
        training = mode;
    }
    
    void forward(const std::vector<float>& batch_input, int batch_size, int spatial = 1) {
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
    
    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size) {
        if (!training) {
            if (din) {
                for (size_t i = 0; i < dout.size(); ++i) {
                    int f = (i / spatial_size) % num_features;
                    (*din)[i] = dout[i] * gamma[f] / std::sqrt(running_var[f] + epsilon);
                }
            }
            return;
        }
        
        std::fill(dgamma.begin(), dgamma.end(), 0.0f);
        std::fill(dbeta.begin(), dbeta.end(), 0.0f);
        
        int count = batch_size * spatial_size;
        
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
                float dmean = 0.0f;
                float dvar = 0.0f;
                
                for (int b = 0; b < batch_size; ++b) {
                    for (int s = 0; s < spatial_size; ++s) {
                        int idx = b * num_features * spatial_size + f * spatial_size + s;
                        dvar += dout[idx] * gamma[f] * normalized[idx] * (-0.5f) / (std_dev[f] * std_dev[f] * std_dev[f]);
                        dmean += dout[idx] * gamma[f] * (-1.0f) / std_dev[f];
                    }
                }
                
                for (int b = 0; b < batch_size; ++b) {
                    for (int s = 0; s < spatial_size; ++s) {
                        int idx = b * num_features * spatial_size + f * spatial_size + s;
                        dmean += normalized[idx] * dvar * (-2.0f / count);
                    }
                }
                
                for (int b = 0; b < batch_size; ++b) {
                    for (int s = 0; s < spatial_size; ++s) {
                        int idx = b * num_features * spatial_size + f * spatial_size + s;
                        (*din)[idx] = dout[idx] * gamma[f] / std_dev[f] +
                                      dvar * 2.0f * normalized[idx] / count +
                                      dmean / count;
                    }
                }
            }
        }
    }
    
    void update_weights(float learning_rate) {
        for (int f = 0; f < num_features; ++f) {
            gamma[f] -= learning_rate * dgamma[f];
            beta[f] -= learning_rate * dbeta[f];
        }
    }
};

class dropout_layer {
public:
    float drop_rate;
    bool training;
    
    std::vector<float> mask;
    std::vector<float> output;
    
    dropout_layer(float rate = 0.5f) : drop_rate(rate), training(true) {}
    
    void set_training(bool mode) {
        training = mode;
    }
    
    void forward(const std::vector<float>& batch_input, int batch_size) {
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
    
    void backward(const std::vector<float>& dout, std::vector<float>* din, int batch_size) {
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
};

}
}
}
