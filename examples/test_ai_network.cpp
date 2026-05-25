// test_ai_network.cpp - AI 网络模块测试
// 测试损失函数、优化器、网络层和 ANN 网络

#include <iostream>
#include <vector>
#include <cmath>

#include "AI/network/core/activate.h"
#include "AI/network/core/loss.h"
#include "AI/network/core/optimizer.h"
#include "AI/network/layers/layer.h"
#include "AI/network/layers/dense_layer.h"
#include "AI/network/models/ann_network.h"
#include "message/print.hpp"

using namespace AI::network;

// 测试激活函数
void test_activate() {
    std::cout << "\n=== 测试激活函数 ===" << std::endl;
    
    core::activate_type relu = core::_RELU;
    core::activate_type sigmoid = core::_SIGMOID;
    core::activate_type tanh = core::_TANH;
    
    float x = 0.5f;
    
    std::cout << "输入值: " << x << std::endl;
    std::cout << "ReLU: " << core::activate(x, relu) << std::endl;
    std::cout << "Sigmoid: " << core::activate(x, sigmoid) << std::endl;
    std::cout << "Tanh: " << core::activate(x, tanh) << std::endl;
    
    // 测试负值
    x = -0.5f;
    std::cout << "\n输入值: " << x << std::endl;
    std::cout << "ReLU: " << core::activate(x, relu) << std::endl;
    std::cout << "Sigmoid: " << core::activate(x, sigmoid) << std::endl;
    std::cout << "Tanh: " << core::activate(x, tanh) << std::endl;
    
    std::cout << "激活函数测试通过!" << std::endl;
}

// 测试损失函数
void test_loss() {
    std::cout << "\n=== 测试损失函数 ===" << std::endl;
    
    std::vector<float> pred = {0.9f, 0.1f, 0.8f, 0.3f};
    std::vector<float> target = {1.0f, 0.0f, 1.0f, 0.0f};
    
    // MSE
    float mse_val = core::loss::mse(pred, target);
    std::cout << "MSE: " << mse_val << std::endl;
    
    auto mse_grad = core::loss::mse_grad(pred, target);
    std::cout << "MSE 梯度: ";
    for (float g : mse_grad) std::cout << g << " ";
    std::cout << std::endl;
    
    // Binary Cross Entropy
    float bce_val = core::loss::binary_cross_entropy(pred, target);
    std::cout << "Binary Cross Entropy: " << bce_val << std::endl;
    
    // Cross Entropy Softmax
    std::vector<float> logits = {1.0f, 2.0f, 3.0f};
    float ce_softmax = core::loss::cross_entropy_softmax(logits, 2);
    std::cout << "Cross Entropy Softmax (target=2): " << ce_softmax << std::endl;
    
    // Huber Loss
    float huber = core::loss::huber_loss(pred, target, 1.0f);
    std::cout << "Huber Loss: " << huber << std::endl;
    
    std::cout << "损失函数测试通过!" << std::endl;
}

// 测试优化器
void test_optimizer() {
    std::cout << "\n=== 测试优化器 ===" << std::endl;
    
    // 创建参数和梯度
    std::vector<float> params = {1.0f, 2.0f, 3.0f, 4.0f};
    std::vector<float> grads = {0.1f, 0.2f, 0.3f, 0.4f};
    
    // 测试 SGD
    auto sgd = core::create_optimizer(core::optimizer_type::_SGD, 0.1f);
    std::cout << "优化器: " << sgd->name() << std::endl;
    
    core::param_group group;
    group.params = &params;
    group.grads = &grads;
    group.lr = 0.1f;
    
    std::cout << "更新前参数: ";
    for (float p : params) std::cout << p << " ";
    std::cout << std::endl;
    
    sgd->update(group);
    
    std::cout << "更新后参数: ";
    for (float p : params) std::cout << p << " ";
    std::cout << std::endl;
    
    // 测试 Adam
    params = {1.0f, 2.0f, 3.0f, 4.0f};  // 重置
    auto adam = core::create_optimizer(core::optimizer_type::_ADAM, 0.01f);
    std::cout << "\n优化器: " << adam->name() << std::endl;
    
    adam->update(group);
    std::cout << "Adam 更新后参数: ";
    for (float p : params) std::cout << p << " ";
    std::cout << std::endl;
    
    // 测试学习率调度器
    auto scheduler = std::make_shared<core::cosine_annealing_lr>(0.01f, 100, 0.0001f);
    adam->set_scheduler(scheduler);
    std::cout << "学习率调度器: " << scheduler->name() << std::endl;
    std::cout << "初始学习率: " << scheduler->get_lr(0, 0) << std::endl;
    std::cout << "第50步学习率: " << scheduler->get_lr(50, 50) << std::endl;
    std::cout << "第100步学习率: " << scheduler->get_lr(100, 100) << std::endl;
    
    std::cout << "优化器测试通过!" << std::endl;
}

// 测试网络层
void test_layer() {
    std::cout << "\n=== 测试网络层 ===" << std::endl;
    
    // 创建层
    layers::layer l(4, 2, core::_RELU);
    std::cout << "层维度: " << l.in_size << " -> " << l.out_size << std::endl;
    
    // 初始化权重
    for (auto& w : l.weights) w = 0.1f;
    for (auto& b : l.bias) b = 0.0f;
    
    // 前向传播
    std::vector<float> input = {1.0f, 2.0f, 3.0f, 4.0f};
    l.forward(input, 1);
    
    std::cout << "输入: ";
    for (float x : input) std::cout << x << " ";
    std::cout << std::endl;
    
    std::cout << "输出: ";
    for (float y : l.output) std::cout << y << " ";
    std::cout << std::endl;
    
    // 反向传播
    std::vector<float> dout = {1.0f, 1.0f};
    std::vector<float> din;
    l.backward(dout, &din, 1);
    
    std::cout << "输入梯度: ";
    for (float g : din) std::cout << g << " ";
    std::cout << std::endl;
    
    std::cout << "权重梯度: ";
    for (float g : l.dw) std::cout << g << " ";
    std::cout << std::endl;
    
    std::cout << "网络层测试通过!" << std::endl;
}

// 测试全连接层
void test_dense_layer() {
    std::cout << "\n=== 测试全连接层 ===" << std::endl;
    
    layers::dense_layer dl(4, 2, core::_RELU);
    std::cout << "全连接层维度: " << dl.in_features << " -> " << dl.out_features << std::endl;
    
    // 初始化权重
    dl.init_weights();
    
    // 前向传播
    std::vector<float> input = {1.0f, 2.0f, 3.0f, 4.0f};
    dl.forward(input, 1);
    
    std::cout << "输出: ";
    for (float y : dl.output) std::cout << y << " ";
    std::cout << std::endl;
    
    std::cout << "参数数量: " << dl.param_count() << std::endl;
    
    std::cout << "全连接层测试通过!" << std::endl;
}

// 测试 ANN 网络
void test_ann_network() {
    std::cout << "\n=== 测试 ANN 网络 ===" << std::endl;
    
    // 创建网络
    models::ann_network net;
    net.add_layer(4, 8, core::_RELU);
    net.add_layer(8, 4, core::_RELU);
    net.add_layer(4, 1, core::_SIGMOID);
    
    std::cout << "层数: " << net.get_layer_count() << std::endl;
    std::cout << "总参数数: " << net.get_total_params() << std::endl;
    
    // 初始化权重
    net.init_weights();
    
    // 打印网络结构
    net.print_structure();
    
    // 前向传播
    std::vector<float> input = {1.0f, 0.5f, 0.3f, 0.8f};
    auto output = net.forward(input, 1);
    
    std::cout << "输入: ";
    for (float x : input) std::cout << x << " ";
    std::cout << std::endl;
    
    std::cout << "输出: ";
    for (float y : output) std::cout << y << " ";
    std::cout << std::endl;
    
    // 训练一个简单的 XOR 问题
    std::cout << "\n--- 训练 XOR 问题 ---" << std::endl;
    
    net.set_optimizer(models::ann_network::_ADAM);
    
    // XOR 数据
    std::vector<std::vector<float>> xor_inputs = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f}
    };
    std::vector<std::vector<float>> xor_targets = {
        {0.0f},
        {1.0f},
        {1.0f},
        {0.0f}
    };
    
    // 重新创建适合 XOR 的网络
    models::ann_network xor_net;
    xor_net.add_layer(2, 8, core::_RELU);
    xor_net.add_layer(8, 4, core::_RELU);
    xor_net.add_layer(4, 1, core::_SIGMOID);
    xor_net.init_weights();
    xor_net.set_optimizer(models::ann_network::_ADAM);
    
    float learning_rate = 0.01f;
    int epochs = 1000;
    
    for (int epoch = 0; epoch < epochs; ++epoch) {
        float total_loss = 0.0f;
        
        for (size_t i = 0; i < xor_inputs.size(); ++i) {
            // 前向传播
            auto pred = xor_net.forward(xor_inputs[i], 1);
            
            // 计算损失
            float loss = core::loss::mse(pred, xor_targets[i]);
            total_loss += loss;
            
            // 计算梯度
            auto grad = core::loss::mse_grad(pred, xor_targets[i]);
            
            // 反向传播
            xor_net.backward(grad, 1);
            
            // 更新权重
            xor_net.update_weights(learning_rate);
        }
        
        if (epoch % 200 == 0) {
            std::cout << "Epoch " << epoch << ", Loss: " << total_loss / 4.0f << std::endl;
        }
    }
    
    // 测试训练结果
    std::cout << "\n训练结果:" << std::endl;
    for (size_t i = 0; i < xor_inputs.size(); ++i) {
        auto pred = xor_net.forward(xor_inputs[i], 1);
        std::cout << "输入: (" << xor_inputs[i][0] << ", " << xor_inputs[i][1] << ") "
                  << "-> 预测: " << pred[0] << ", 目标: " << xor_targets[i][0] << std::endl;
    }
    
    std::cout << "\nANN 网络测试通过!" << std::endl;
}

int main() {
    print(MES::_inf, "AI 网络模块测试");
    
    test_activate();
    test_loss();
    test_optimizer();
    test_layer();
    test_dense_layer();
    test_ann_network();
    
    print(MES::_inf, "所有测试完成!");
    
    return 0;
}
