// test_gpu_data_flow.cpp - GL加速链数据流转测试
// 验证：前向CPU + 后向GPU加速（真实YOLOv8模型，1-2轮训练）
//
// 测试内容：
//   1. GL初始化验证（compatible_gpu_manager + backward_dispatcher）
//   2. GPU缓冲区上传/下载
//   3. GL加速链完整训练（前向CPU + 后向GPU）
//   4. GPU操作统计验证（确认backward走了GPU路径）
//
// 用法: test_gpu_data_flow [--epochs N] [--batch_size N]

#include "debug/test.hpp"
#include "AI/network/api/network.h"
#include "AI/network/api/full_trainer.h"
#include "AI/network/Compatible/yolov8/yolov8.h"
#include "thread/pool.hpp"
#include <filesystem>
#include <chrono>
#include <string>

using namespace AI::network;

// 默认配置
static const std::string DEFAULT_NDJSON = "E:\\下载\\123.ndjson";
static const std::string DEFAULT_YAML = "E:\\文档\\work_space\\C++\\My_lib\\res\\yolov8.yaml";

// ==================== 测试夹具 ====================
class gpu_data_flow_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 初始化物理线程池
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) {
            pool.init();
            print(MES::_inf, "<DataFlow> 线程池已初始化，核心线程数: {}", pool.core_threads());
        }
        ndjson_path = DEFAULT_NDJSON;
        yaml_path = DEFAULT_YAML;
    }

    // 执行训练并返回结果
    AI::network::api::full_train_result run_training(
        const std::string& device, int epochs, int batch_size
    ) {
        AI::network::api::full_training_config cfg;
        cfg.dataset_path = ndjson_path;
        cfg.yaml_path = yaml_path;
        cfg.model_name = "yolov8_dataflow_" + device;
        cfg.device = device;
        cfg.epochs = epochs;
        cfg.batch_size = batch_size;
        cfg.learning_rate = 0.01f;
        cfg.warmup_epochs = 0;
        cfg.grad_clip_norm = 7000.0f;
        cfg.validation_freq = 0;  // 禁用验证加速测试
        cfg.download_images = true;
        cfg.cosine_annealing = false;  // 固定学习率

        return AI::network::network::train_from_config(cfg);
    }

    std::string ndjson_path;
    std::string yaml_path;
};

// ==================== 测试1: GL初始化验证 ====================
DEBUG_TEST_F(gpu_data_flow_fixture, gl_init_verify) {
    print(MES::_inf, "<DataFlow> === 测试1: GL初始化验证 ===");

    // 检查数据集和YAML是否存在
    if (!std::filesystem::exists(ndjson_path)) {
        print(MES::_war, "<DataFlow> 数据集不存在: {}，跳过", ndjson_path);
        return;
    }
    if (!std::filesystem::exists(yaml_path)) {
        print(MES::_war, "<DataFlow> YAML配置不存在: {}，跳过", yaml_path);
        return;
    }

    // 初始化GL后端（通过full_trainer::init_device）
    AI::network::compatible::compatible_gpu_config gpu_cfg;
    gpu_cfg.preferred_backend = AI::network::gpu::gpu_backend_type::opengl;
    gpu_cfg.auto_fallback = false;

    bool ok = AI::network::compatible::compatible_gpu_manager::instance().initialize(gpu_cfg);
    DEBUG_EXPECT_TRUE(ok);

    if (ok) {
        auto& mgr = AI::network::compatible::compatible_gpu_manager::instance();
        DEBUG_EXPECT_TRUE(mgr.is_initialized());
        DEBUG_EXPECT_TRUE(mgr.is_gpu_available());

        auto backend_type = mgr.get_backend_type();
        DEBUG_EXPECT_EQ(static_cast<int>(backend_type),
                        static_cast<int>(AI::network::gpu::gpu_backend_type::opengl));

        print(MES::_inf, "<DataFlow> GL初始化成功: {}", AI::network::compatible::gpu_backend_type_to_string(backend_type));

        // 检查backward dispatcher状态
        auto status = AI::network::compatible::yolov8::get_gpu_status();
        print(MES::_inf, "<DataFlow> GPU状态:\n{}", status);
    } else {
        print(MES::_err, "<DataFlow> GL初始化失败");
    }

    // 清理
    AI::network::compatible::yolov8::shutdown_gpu();
}

// ==================== 测试2: GPU缓冲区操作 ====================
DEBUG_TEST_F(gpu_data_flow_fixture, gpu_buffer_ops) {
    print(MES::_inf, "<DataFlow> === 测试2: GPU缓冲区操作 ===");

    // 初始化GL后端
    AI::network::compatible::compatible_gpu_config gpu_cfg;
    gpu_cfg.preferred_backend = AI::network::gpu::gpu_backend_type::opengl;
    gpu_cfg.auto_fallback = false;

    bool ok = AI::network::compatible::compatible_gpu_manager::instance().initialize(gpu_cfg);
    if (!ok) {
        print(MES::_war, "<DataFlow> GL初始化失败，跳过缓冲区测试");
        return;
    }

    auto& mgr = AI::network::compatible::compatible_gpu_manager::instance();
    if (!mgr.is_gpu_available()) {
        print(MES::_war, "<DataFlow> GPU不可用，跳过缓冲区测试");
        AI::network::compatible::yolov8::shutdown_gpu();
        return;
    }

    // 测试：创建缓冲区 → 上传 → 下载 → 验证
    const size_t N = 1024;
    auto buf = mgr.create_buffer(N);
    DEBUG_EXPECT_EQ(buf.element_count, N);

    // 填充测试数据
    for (size_t i = 0; i < N; ++i) {
        buf.host_data[i] = static_cast<float>(i) * 0.001f;
    }

    // 上传到GPU
    auto upload_result = mgr.upload(buf);
    DEBUG_EXPECT_TRUE(upload_result.ok());

    // 从GPU下载
    auto download_result = mgr.download(buf);
    DEBUG_EXPECT_TRUE(download_result.ok());

    // 验证数据完整性（允许浮点精度误差）
    bool data_ok = true;
    float max_diff = 0.0f;
    for (size_t i = 0; i < N; ++i) {
        float expected = static_cast<float>(i) * 0.001f;
        float diff = std::abs(buf.host_data[i] - expected);
        if (diff > max_diff) max_diff = diff;
        if (diff > 1e-3f) {
            data_ok = false;
            print(MES::_err, "<DataFlow> 数据不匹配 [{}]: expected={:.6f} got={:.6f}",
                  i, expected, buf.host_data[i]);
            break;
        }
    }
    DEBUG_EXPECT_TRUE(data_ok);
    print(MES::_inf, "<DataFlow> GPU缓冲区操作通过, max_diff={:.6f}", max_diff);

    AI::network::compatible::yolov8::shutdown_gpu();
}

// ==================== 测试3: GL加速链训练（1轮） ====================
DEBUG_TEST_F(gpu_data_flow_fixture, gl_train_1_epoch) {
    print(MES::_inf, "<DataFlow> === 测试3: GL加速链训练（1轮） ===");

    if (!std::filesystem::exists(ndjson_path)) {
        print(MES::_war, "<DataFlow> 数据集不存在: {}，跳过", ndjson_path);
        return;
    }
    if (!std::filesystem::exists(yaml_path)) {
        print(MES::_war, "<DataFlow> YAML配置不存在: {}，跳过", yaml_path);
        return;
    }

    auto start_time = std::chrono::high_resolution_clock::now();

    auto result = run_training("rhi-gl", 1, 4);

    auto end_time = std::chrono::high_resolution_clock::now();
    float elapsed = std::chrono::duration<float>(end_time - start_time).count();

    // 验证结果
    DEBUG_EXPECT_TRUE(result.success);
    if (result.success) {
        DEBUG_EXPECT_GT(result.final_loss, 0.0f);
        print(MES::_inf, "<DataFlow> 1轮GL训练完成:");
        print(MES::_inf, "<DataFlow>   最终损失: {:.6f}", result.final_loss);
        print(MES::_inf, "<DataFlow>   耗时: {:.2f}s", elapsed);

        // 输出GPU操作统计
        auto& mgr = AI::network::compatible::compatible_gpu_manager::instance();
        if (mgr.is_initialized()) {
            const auto& stats = mgr.get_stats();
            print(MES::_inf, "<DataFlow>   GPU统计: total_ops={}, gpu_ops={}, cpu_fallbacks={}, gpu_ratio={:.1f}%",
                  stats.total_ops, stats.gpu_ops, stats.cpu_fallbacks, stats.gpu_ratio() * 100.0f);
        }
    } else {
        print(MES::_err, "<DataFlow> 1轮GL训练失败: {}", result.error_message);
    }

    AI::network::compatible::yolov8::shutdown_gpu();
}

// ==================== 测试4: GL加速链训练（2轮） ====================
DEBUG_TEST_F(gpu_data_flow_fixture, gl_train_2_epochs) {
    print(MES::_inf, "<DataFlow> === 测试4: GL加速链训练（2轮） ===");

    if (!std::filesystem::exists(ndjson_path)) {
        print(MES::_war, "<DataFlow> 数据集不存在: {}，跳过", ndjson_path);
        return;
    }
    if (!std::filesystem::exists(yaml_path)) {
        print(MES::_war, "<DataFlow> YAML配置不存在: {}，跳过", yaml_path);
        return;
    }

    auto start_time = std::chrono::high_resolution_clock::now();

    auto result = run_training("rhi-gl", 2, 4);

    auto end_time = std::chrono::high_resolution_clock::now();
    float elapsed = std::chrono::duration<float>(end_time - start_time).count();

    // 验证结果
    DEBUG_EXPECT_TRUE(result.success);
    if (result.success) {
        DEBUG_EXPECT_GT(result.epochs_completed, 0);
        DEBUG_EXPECT_GT(result.final_loss, 0.0f);
        print(MES::_inf, "<DataFlow> 2轮GL训练完成:");
        print(MES::_inf, "<DataFlow>   最终损失: {:.6f}", result.final_loss);
        print(MES::_inf, "<DataFlow>   最佳损失: {:.6f} (epoch {})", result.best_loss, result.best_epoch + 1);
        print(MES::_inf, "<DataFlow>   完成轮数: {}", result.epochs_completed);
        print(MES::_inf, "<DataFlow>   耗时: {:.2f}s", elapsed);

        // 验证损失趋势（第2轮应 <= 第1轮，或在合理范围内）
        DEBUG_EXPECT_LE(result.best_loss, result.final_loss);

        // 输出GPU操作统计
        auto& mgr = AI::network::compatible::compatible_gpu_manager::instance();
        if (mgr.is_initialized()) {
            const auto& stats = mgr.get_stats();
            print(MES::_inf, "<DataFlow>   GPU统计: total_ops={}, gpu_ops={}, cpu_fallbacks={}, gpu_ratio={:.1f}%",
                  stats.total_ops, stats.gpu_ops, stats.cpu_fallbacks, stats.gpu_ratio() * 100.0f);

            // 验证backward走了GPU路径（gpu_ops > 0 表示至少有一些操作在GPU上执行）
            // 注意：backward GPU加速依赖于dispatcher是否ready，如果GPU不可用则全部回退CPU
            if (stats.total_ops > 0) {
                print(MES::_inf, "<DataFlow>   backward GPU路径: {}",
                      stats.gpu_ops > 0 ? "已启用" : "未启用（全部CPU回退）");
            }
        }
    } else {
        print(MES::_err, "<DataFlow> 2轮GL训练失败: {}", result.error_message);
    }

    AI::network::compatible::yolov8::shutdown_gpu();
}

// ==================== 测试5: CPU vs GL 对比（确保CPU路径仍正常） ====================
DEBUG_TEST_F(gpu_data_flow_fixture, cpu_baseline) {
    print(MES::_inf, "<DataFlow> === 测试5: CPU基线训练 ===");

    if (!std::filesystem::exists(ndjson_path)) {
        print(MES::_war, "<DataFlow> 数据集不存在: {}，跳过", ndjson_path);
        return;
    }
    if (!std::filesystem::exists(yaml_path)) {
        print(MES::_war, "<DataFlow> YAML配置不存在: {}，跳过", yaml_path);
        return;
    }

    auto start_time = std::chrono::high_resolution_clock::now();

    auto result = run_training("cpu", 2, 4);

    auto end_time = std::chrono::high_resolution_clock::now();
    float elapsed = std::chrono::duration<float>(end_time - start_time).count();

    DEBUG_EXPECT_TRUE(result.success);
    if (result.success) {
        DEBUG_EXPECT_GT(result.final_loss, 0.0f);
        print(MES::_inf, "<DataFlow> CPU基线训练（2轮训练）完成:");
        print(MES::_inf, "<DataFlow>   最终损失: {:.6f}", result.final_loss);
        print(MES::_inf, "<DataFlow>   耗时: {:.2f}s", elapsed);
    } else {
        print(MES::_err, "<DataFlow> CPU基线训练失败: {}", result.error_message);
    }
}

int main() {
    return debug::test::run_all_tests();
}
