// test_gpu_data_flow.cpp - GL加速链最小测试
// 验证：前向CPU + 后向GPU加速（真实YOLOv8模型，2轮训练）
#include "debug/test.hpp"
#include "AI/network/api/network.h"
#include "thread/pool.hpp"
#include <filesystem>
#include <chrono>

using namespace AI::network;

// 默认配置（与test_yolov8.cpp一致）
static const std::string DEFAULT_NDJSON = "E:\\下载\\123.ndjson";
static const std::string DEFAULT_YAML = "E:\\文档\\work_space\\C++\\My_lib\\res\\yolov8.yaml";

// ==================== GL加速链测试（前向CPU + 后向GPU） ====================
DEBUG_TEST(GPU_DataFlow, gl_acceleration_chain) {
    print(MES::_inf, "<DataFlow> === GL加速链测试 (前向CPU + 后向GPU) ===");
    
    // 初始化线程池
    auto& pool = thread::get_pool();
    if (!pool.is_initialized()) {
        pool.init();
    }
    
    auto ndjson_path = DEFAULT_NDJSON;
    auto yaml_path = DEFAULT_YAML;
    
    if (!std::filesystem::exists(ndjson_path)) {
        print(MES::_war, "<DataFlow> 数据集不存在: {}", ndjson_path);
        return;
    }
    
    if (!std::filesystem::exists(yaml_path)) {
        print(MES::_war, "<DataFlow> YAML配置不存在: {}", yaml_path);
        return;
    }
    
    // 配置：2轮训练，使用rhi-gl后端
    api::full_training_config cfg;
    cfg.dataset_path = ndjson_path;
    cfg.yaml_path = yaml_path;
    cfg.model_name = "yolov8_gl_test";
    cfg.device = "rhi-gl";  // GL加速链：前向CPU + 后向GPU
    cfg.epochs = 2;
    cfg.batch_size = 4;
    cfg.learning_rate = 0.01f;
    cfg.warmup_epochs = 0;
    cfg.grad_clip_norm = 7000.0f;
    cfg.validation_freq = 0;  // 禁用验证加速测试
    cfg.download_images = true;
    
    print(MES::_inf, "<DataFlow> 开始训练: device={}, epochs={}", cfg.device, cfg.epochs);
    
    auto start_time = std::chrono::high_resolution_clock::now();
    
    // 执行训练
    auto result = AI::network::network::train_from_config(cfg);
    
    auto end_time = std::chrono::high_resolution_clock::now();
    float elapsed = std::chrono::duration<float>(end_time - start_time).count();
    
    // 验证结果
    DEBUG_EXPECT_TRUE(result.success);
    DEBUG_EXPECT_GT(result.epochs_completed, 0);
    
    if (result.success) {
        print(MES::_inf, "<DataFlow> 训练完成:");
        print(MES::_inf, "<DataFlow>   最终损失: {:.6f}", result.final_loss);
        print(MES::_inf, "<DataFlow>   最佳损失: {:.6f} (epoch {})", result.best_loss, result.best_epoch + 1);
        print(MES::_inf, "<DataFlow>   完成轮数: {}", result.epochs_completed);
        print(MES::_inf, "<DataFlow>   总耗时: {:.2f}s", elapsed);
        
        // 验证损失下降或合理范围
        DEBUG_EXPECT_GT(result.final_loss, 0.0f);
        DEBUG_EXPECT_LE(result.best_loss, result.final_loss);
    } else {
        print(MES::_err, "<DataFlow> 训练失败: {}", result.error_message);
    }
}

// ==================== 调试：隔离 GL 初始化 vs CPU 路径差异 ====================
// 假设：GL 初始化（gpu_compute_manager/compatible_gpu_manager）污染状态导致崩溃
// 方案：skip_gpu_init=true，跳过 GL 初始化，保留 set_device(GPU) 路径
// 如果崩溃消失 → GL 初始化是根因
// 如果仍然崩溃 → set_device(GPU) 改变了 CPU 路径行为
DEBUG_TEST(GPU_DataFlow, debug_skip_gl_init) {
    print(MES::_inf, "<Debug> === 隔离测试：跳过 GL 初始化，保留 set_device(GPU) 路径 ===");

    auto& pool = thread::get_pool();
    if (!pool.is_initialized()) {
        pool.init();
    }

    auto ndjson_path = DEFAULT_NDJSON;
    auto yaml_path = DEFAULT_YAML;

    if (!std::filesystem::exists(ndjson_path)) {
        print(MES::_war, "<Debug> 数据集不存在: {}", ndjson_path);
        return;
    }
    if (!std::filesystem::exists(yaml_path)) {
        print(MES::_war, "<Debug> YAML配置不存在: {}", yaml_path);
        return;
    }

    api::full_training_config cfg;
    cfg.dataset_path = ndjson_path;
    cfg.yaml_path = yaml_path;
    cfg.model_name = "yolov8_debug_skip_gl";
    cfg.device = "rhi-gl";           // 走 GL 路径
    cfg.skip_gpu_init = true;         // 但跳过 GL 初始化
    cfg.epochs = 1;                   // 只跑 1 轮
    cfg.batch_size = 4;
    cfg.learning_rate = 0.01f;
    cfg.warmup_epochs = 0;
    cfg.grad_clip_norm = 7000.0f;
    cfg.validation_freq = 0;
    cfg.download_images = true;

    print(MES::_inf, "<Debug> 开始训练: device={}, skip_gpu_init={}, epochs={}",
          cfg.device, cfg.skip_gpu_init, cfg.epochs);

    auto start_time = std::chrono::high_resolution_clock::now();

    auto result = AI::network::network::train_from_config(cfg);

    auto end_time = std::chrono::high_resolution_clock::now();
    float elapsed = std::chrono::duration<float>(end_time - start_time).count();

    if (result.success) {
        print(MES::_inf, "<Debug> ✅ 训练完成（跳过 GL 初始化后无崩溃）:");
        print(MES::_inf, "<Debug>   最终损失: {:.6f}", result.final_loss);
        print(MES::_inf, "<Debug>   耗时: {:.2f}s", elapsed);
        print(MES::_inf, "<Debug>   结论: GL 初始化是崩溃根因");
    } else {
        print(MES::_err, "<Debug> ❌ 训练失败: {}", result.error_message);
        print(MES::_err, "<Debug>   结论: 崩溃不是 GL 初始化导致，需排查 set_device(GPU) 路径");
    }

    DEBUG_EXPECT_TRUE(result.success);
}

int main() {
    return debug::test::run_all_tests();
}
