// 训练调试 - 最小复现
#include "AI/network/api/network.h"
#include <iostream>
#include <random>
#include <vector>

struct xor_dataset {
    std::vector<std::vector<float>> inputs;
    std::vector<std::vector<float>> targets;
    static xor_dataset create(int samples = 200) {
        xor_dataset data;
        std::random_device rd;
        std::mt19937 gen(rd());
        std::uniform_real_distribution<float> dist(0.0f, 1.0f);
        for (int i = 0; i < samples; ++i) {
            float x = dist(gen) > 0.5f ? 1.0f : 0.0f;
            float y = dist(gen) > 0.5f ? 1.0f : 0.0f;
            float target = (x != y) ? 1.0f : 0.0f;
            data.inputs.push_back({x, y});
            data.targets.push_back({target});
        }
        return data;
    }
};

int main() {
    std::cout << "开始创建数据集..." << std::endl;
    auto data = xor_dataset::create(200);
    std::cout << "数据集创建完成: " << data.inputs.size() << " samples" << std::endl;

    // 打印前几个样本
    std::cout << "前5个样本:" << std::endl;
    for (int i = 0; i < 5 && i < data.inputs.size(); ++i) {
        std::cout << "  [" << data.inputs[i][0] << ", " << data.inputs[i][1] << "] -> " << data.targets[i][0] << std::endl;
    }

    std::cout << "开始创建网络..." << std::endl;
    auto model = AI::network::network::create("mlp")
        .layers({2, 16, 8, 1})  // 增加网络容量
        .activation("tanh")     // 使用 tanh 激活函数，输出范围 [-1, 1]
        .optimizer("adam")
        .build();
    std::cout << "网络创建完成" << std::endl;

    // 测试初始预测
    std::cout << "初始预测测试:" << std::endl;
    auto init_pred = model.predict({0.0f, 1.0f});
    std::cout << "  初始 XOR(0,1) = " << (init_pred.output.empty() ? -999 : init_pred.output[0]) << std::endl;

    std::cout << "开始训练（循环方式，模拟ai_cli）..." << std::endl;
    for (int epoch = 0; epoch < 100; ++epoch) {
        auto result = model.fit(data.inputs, data.targets, 1, 0.1f, 32);  // 提高学习率和批次大小
        if ((epoch + 1) % 10 == 0) {
            std::cout << "  Epoch " << (epoch+1) << "/100 - loss: " << result.final_loss << std::endl;

            // 测试预测
            auto pred = model.predict({0.0f, 1.0f});
            std::cout << "    XOR(0,1) = " << (pred.output.empty() ? -999 : pred.output[0]) << std::endl;
        }
    }
    std::cout << "训练完成" << std::endl;

    std::cout << "测试预测..." << std::endl;
    auto out = model.predict({0.0f, 1.0f});
    std::cout << "XOR(0,1) = " << (out.output.empty() ? -1 : out.output[0]) << std::endl;

    return 0;
}