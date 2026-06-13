// api.h - AI网络API模块统一入口
// 仿照Python主流AI库风格的统一接口
//
// 包含：
// - 统一网络类 AI::network
// - 训练器与训练配置
// - 推理器与推理配置
// - 数据加载器
// - 模型序列化
// - 性能指标
// - 单元测试

#pragma once

// 核心接口
#include "network_base.h"
#include "message/print.hpp"
#include "network.h"

// 训练相关
#include "trainer.h"

// 推理相关
#include "inference.h"

// 数据相关
#include "data_loader.h"

// 模型持久化
#include "model_io.h"

// 评估指标
#include "metrics.h"

// 可视化图表（混淆矩阵、ROC、PR曲线等）
#include "visualization_charts.h"

// 测试框架（已迁移到 ai_cli）
// #include "network_test.h"  // 已删除，旧测试程序请使用 ai_cli

namespace AI {
namespace network {
namespace api {

// 获取API版本
inline std::string get_api_version() {
    return "1.0.0";
}

// 获取API信息
inline std::string get_api_info() {
    std::ostringstream oss;
    oss << "=== AI::network API ===\n";
    oss << "版本: " << get_api_version() << "\n";
    oss << "风格: PyTorch/Keras兼容\n";
    oss << "\n";
    oss << "核心功能:\n";
    oss << "  - 网络构建 (链式API)\n";
    oss << "  - 训练 (fit)\n";
    oss << "  - 推理 (predict)\n";
    oss << "  - 评估 (evaluate)\n";
    oss << "  - 模型保存/加载 (save/load)\n";
    oss << "\n";
    oss << "支持网络类型:\n";
    oss << "  - 原生网络 (NATIVE)\n";
    oss << "  - 黑盒兼容网络 (BLACKBOX)\n";
    oss << "  - 混合网络 (HYBRID)\n";
    return oss.str();
}

// 初始化API
inline void initialize() {
    print(MES::_inf, get_api_info());
}

// 运行测试（已迁移到 ai_cli）
inline void run_tests() {
    print(MES::_war, "测试框架已迁移到 ai_cli，请使用: ai_cli test");
}

} // namespace api
} // namespace network
} // namespace AI
