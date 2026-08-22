// test_train_diagnostic.cpp - 精简训练诊断：单图片单目标过拟合
#include "AI/network/Compatible/yolov8/yolov8_network.h"
#include "AI/network/Compatible/yolov8/yolov8.h"
#include "AI/network/core/scheduler.h"
#include "message/print.hpp"
#include <cmath>
#include <string>

using namespace AI::network::compatible::yolov8;

int main() {
    auto& sched = AI::network::core::ai_scheduler::get_instance();
    if (!sched.is_initialized()) sched.init();

    // 1. 构建网络
    std::string yaml = "E:\\文档\\work_space\\C++\\My_lib\\res\\yolov8.yaml";
    parser::model_config cfg = load_config_from_yaml(yaml);
    int H = 320, W = 320;
    auto net_result = yolov8_network::build_from_config(cfg, H, W);
    if (!net_result.ok()) { printf("FAIL: build\n"); return 1; }
    auto& network = net_result.value();
    network.set_training_mode(true);

    // 2. 单图片全1输入 + 单目标（归一化坐标，xywh）
    int input_size = 3 * H * W;
    std::vector<std::vector<float>> inputs = { std::vector<float>(input_size, 1.0f) };
    // 目标：[class_id, cx, cy, w, h]（归一化到[0,1]）
    std::vector<std::vector<float>> targets = { {0.0f, 0.5f, 0.5f, 0.3f, 0.3f} };

    // 3. 训练 20 轮
    float lr = 0.0005f;
    int epochs = 20;
    printf("=== 训练诊断：lr=%.4f, epochs=%d ===\n", lr, epochs);
    auto result = network.train(inputs, targets, epochs, lr);
    printf("=== 最终 loss=%.6f ===\n", result.final_loss);

    return 0;
}
