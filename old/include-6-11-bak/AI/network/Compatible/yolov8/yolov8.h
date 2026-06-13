// yolov8.h - YOLOv8兼容性模块统一入口
// 提供YOLOv8模型支持的完整接口
//
// 使用方式：
//   #include "AI/network/Compatible/yolov8/yolov8.h"
//   auto model = AI::network::compatible::yolov8::load_from_yaml("yolov8n.yaml");

#pragma once

#include "message/print.hpp"

// 兼容层基础
#include "../compatible_base.h"
#include "../compatible_gpu_backend.h"
#include "../operator_evaluator.h"
#include "../component_merger.h"
#include "../third_party_review.h"

// GPU着色器
#include "../gpu/compatible_shaders.h"

// 核心组件
#include "core/silu.h"
#include "core/bbox_utils.h"
#include "core/nms.h"

// YOLOv8特有层
#include "layers/c2f_layer.h"
#include "layers/sppf_layer.h"
#include "layers/upsample_layer.h"
#include "layers/concat_layer.h"
#include "layers/detect_head.h"

// 解析器
#include "parser/yaml_parser.h"

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {

// YOLOv8模型变体
enum class model_variant {
    NANO,        // YOLOv8n
    SMALL,       // YOLOv8s
    MEDIUM,      // YOLOv8m
    LARGE,       // YOLOv8l
    EXTRA_LARGE  // YOLOv8x
};

// 模型缩放参数
struct model_scaling {
    float depth;     // 深度缩放因子
    float width;     // 宽度缩放因子
    int max_channels; // 最大通道数
};

// 预定义缩放参数
const std::map<model_variant, model_scaling> VARIANT_SCALING = {
    {model_variant::NANO,        {0.33f, 0.25f, 1024}},
    {model_variant::SMALL,       {0.33f, 0.50f, 1024}},
    {model_variant::MEDIUM,      {0.67f, 0.75f, 768}},
    {model_variant::LARGE,       {1.00f, 1.00f, 512}},
    {model_variant::EXTRA_LARGE, {1.00f, 1.25f, 512}}
};

// 获取模型变体名称
inline std::string variant_name(model_variant v) {
    switch (v) {
        case model_variant::NANO:        return "yolov8n";
        case model_variant::SMALL:       return "yolov8s";
        case model_variant::MEDIUM:      return "yolov8m";
        case model_variant::LARGE:       return "yolov8l";
        case model_variant::EXTRA_LARGE: return "yolov8x";
        default: return "unknown";
    }
}

// 执行算子评估
inline void evaluate_operators() {
    operator_evaluator evaluator(eval_level::COMPREHENSIVE);
    
    std::vector<std::string> ops = {
        "Conv", "BatchNorm", "SiLU", "MaxPool",
        "C2f", "SPPF", "Upsample", "Concat", "Detect",
        "NMS", "DFL", "Focus"
    };
    
    auto results = evaluator.evaluate_batch(ops);
    
    print(MES::_inf, "=== YOLOv8算子评估报告 ===\n" + evaluator.generate_report());
    
    std::string universal_ops = "普适性算子（建议整合到核心模块）:\n";
    for (const auto& r : results) {
        if (evaluator.is_universal(r)) {
            universal_ops += "  - " + r.name + "\n";
        }
    }
    print(MES::_inf, universal_ops);
}

// 检查第三方库依赖
inline void check_dependencies() {
    third_party_review review;
    
    std::string dep_report = "=== 第三方库依赖检查 ===\n" + review.generate_review_report() + "\n";
    
    if (!review.can_use("yaml-cpp")) {
        dep_report += "yaml-cpp: 使用自有轻量级YAML解析器替代\n";
    }
    
    if (review.can_use("OpenCV")) {
        dep_report += "OpenCV: 已集成，可用于图像预处理\n";
    }
    
    print(MES::_inf, dep_report);
}

// 从YAML文件加载模型配置
inline parser::model_config load_config_from_yaml(const std::string& yaml_path) {
    parser::model_config config;
    parser::yaml_parser parser;
    
    parser::yaml_node root;
    if (!parser.parse(yaml_path, root)) {
        print(MES::_err, "YAML解析错误: " + parser.get_error());
        return config;
    }
    
    if (root.has("nc")) {
        config.nc = root["nc"].as_int();
    }
    if (root.has("depth_multiple")) {
        config.depth_multiple = root["depth_multiple"].as_float();
    }
    if (root.has("width_multiple")) {
        config.width_multiple = root["width_multiple"].as_float();
    }
    
    return config;
}

// 初始化GPU后端
inline bool initialize_gpu(AI::network::gpu::gpu_backend_type preferred = 
                           AI::network::gpu::gpu_backend_type::none) {
    compatible_gpu_config config;
    config.preferred_backend = preferred;
    config.auto_fallback = true;
    
    bool success = compatible_gpu_manager::instance().initialize(config);
    
    if (success) {
        print(MES::_inf, "=== YOLOv8 GPU后端初始化 ===");
        print(MES::_inf, compatible_gpu_manager::instance().get_status());
    }
    
    return success;
}

// 关闭GPU后端
inline void shutdown_gpu() {
    compatible_gpu_manager::instance().shutdown();
}

// 获取GPU状态
inline std::string get_gpu_status() {
    return compatible_gpu_manager::instance().get_status();
}

// 检查GPU是否可用
inline bool is_gpu_available() {
    return compatible_gpu_manager::instance().is_gpu_available();
}

// GPU性能测试
inline std::string benchmark_gpu() {
    return compatible_gpu_manager::instance().benchmark();
}

// 获取模块信息
inline std::string get_module_info() {
    std::ostringstream oss;
    
    oss << "=== YOLOv8兼容性模块 ===\n";
    oss << "版本: 1.1.0\n";
    oss << "支持模型: YOLOv8n/s/m/l/x\n";
    oss << "支持任务: 目标检测、实例分割、姿态估计\n";
    oss << "\n";
    
    oss << "计算后端:\n";
    oss << "  - CPU: 支持\n";
    oss << "  - GPU(DirectX12): ";
    oss << (is_gpu_available() ? "已初始化" : "未初始化") << "\n";
    oss << "  - GPU(OpenGL): ";
    oss << (is_gpu_available() ? "已初始化" : "未初始化") << "\n";
    oss << "\n";
    
    oss << "核心组件:\n";
    oss << "  - SiLU激活函数 (CPU/GPU)\n";
    oss << "  - C2f模块 (CPU/GPU)\n";
    oss << "  - SPPF模块 (CPU/GPU)\n";
    oss << "  - 检测头(DFL解码) (CPU/GPU)\n";
    oss << "  - NMS后处理 (CPU)\n";
    oss << "\n";
    
    oss << "GPU加速操作:\n";
    oss << "  - MaxPool2d (Same Padding)\n";
    oss << "  - Concat (2路/4路)\n";
    oss << "  - DFL解码\n";
    oss << "  - Sigmoid/SiLU激活\n";
    oss << "  - 逐元素加法/乘法\n";
    oss << "\n";
    
    oss << "第三方依赖:\n";
    oss << "  - nlohmann/json (已集成)\n";
    oss << "  - OpenCV (已集成)\n";
    oss << "  - yaml-cpp (自有实现替代)\n";
    
    return oss.str();
}

// 初始化YOLOv8兼容性模块
inline void initialize() {
    print(MES::_inf, get_module_info());
    evaluate_operators();
    check_dependencies();
}

// 完整初始化（包含GPU）
inline void initialize_full() {
    print(MES::_inf, get_module_info());
    initialize_gpu();
    evaluate_operators();
    check_dependencies();
}

} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
