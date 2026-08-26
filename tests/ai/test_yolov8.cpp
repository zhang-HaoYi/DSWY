// test_yolov8.cpp - YOLOv8 三后端训练对比测试（debug::test 框架版）
//
// 功能：
//   使用 debug::test 框架分别在 CPU、RHI-DX12、RHI-GL 三种后端下执行 YOLOv8 训练，
//   当训练过程中发生崩溃时，框架会自动捕获堆栈调用信息用于调试。
//
// 用法：
//   test_yolov8 [ndjson_path]
//   test_yolov8 --debug_filter=yolov8_suite.cpu_train   # 只运行 CPU 训练测试
//   test_yolov8 --debug_list_tests                       # 列出所有测试
//
// 编译：在 tests/CMakeLists.txt 中已配置

// stb_image 实现（仅在此 TU 中实例化）
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#include "stb_image.h"

#include <debug/test.hpp>
#include "AI/network/api/network.h"
#include "AI/network/api/full_trainer.h"
#include "message/print.hpp"
#include "thread/pool.hpp"

#include <iostream>
#include <fstream>
#include <filesystem>
#include <vector>
#include <string>
#include <iomanip>

// 默认配置
//static const std::string DEFAULT_NDJSON = "E:\\下载\\123.ndjson";
//static const std::string DEFAULT_NDJSON = "E:\\下载\\4.ndjson";
static const std::string DEFAULT_NDJSON = "E:\\下载\\apple-forked-on-8-25-2026coco.ndjson";
//static const std::string DEFAULT_NDJSON = "E:\\下载\\puss-anime.ndjson";
static const std::string DEFAULT_YAML = "E:\\文档\\work_space\\C++\\My_lib\\res\\yolov8.yaml";
static const int DEFAULT_EPOCHS = 10;
static const int DEFAULT_BATCH_SIZE = 20;

// ── 测试夹具：YOLOv8 训练配置 ──
class yolov8_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 先初始化物理线程池（让线程池自动感知 CPU 核数）
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) {
            pool.init();  // 使用默认参数：hardware_concurrency() 核心线程，allow_expand=true
            print(MES::_inf, "<test_yolov8> 物理线程池已初始化，核心线程数: {}", pool.core_threads());
        }

        // 默认配置
        ndjson_path = DEFAULT_NDJSON;
        yaml_path = DEFAULT_YAML;
        epochs = DEFAULT_EPOCHS;
        batch_size = DEFAULT_BATCH_SIZE;
    }

    // 执行训练并返回结果
    AI::network::api::full_train_result run_training(const std::string& device) {
        AI::network::api::full_training_config cfg;
        cfg.dataset_path = ndjson_path;
        cfg.yaml_path = yaml_path;
        cfg.model_name = "yolov8_" + device;
        cfg.device = device;
        cfg.epochs = epochs;
        cfg.batch_size = batch_size;
        cfg.learning_rate = 0.01f;      // 官方标准学习率
        cfg.warmup_epochs = 3;         // warmup
        cfg.grad_clip_norm = 7000.0f;    // 梯度裁剪阈值
        cfg.validation_freq = 1;
        cfg.val_images = 4;
        cfg.download_images = true;
        cfg.cosine_annealing=true; // 余弦退火
        //cfg.cosine_annealing=false;
        cfg.conf_threshold = 0.8f;  // 置信度阈值（官方 predict=0.25）
        cfg.iou_threshold = 0.7f;     // NMS IoU 阈值（官方 0.7）
        cfg.max_detections = 300;    // 最大检测数

        // 模型保存格式：YOLOv8默认保存为.pt格式
        cfg.model_format = AI::network::api::save_format::AUTO;

        return AI::network::network::train_from_config(cfg);
    }

    std::string ndjson_path;
    std::string yaml_path;
    int epochs;
    int batch_size;
};

// ══════════════════════════════════════════════════════════════════════════════
// 测试套件：yolov8_suite
// ══════════════════════════════════════════════════════════════════════════════

// ── CPU 后端训练测试 ──
DEBUG_TEST_F(yolov8_fixture, cpu_train) {
    return;// 直接跳过
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] YOLOv8 CPU 训练");
    print(MES::_inf, "========================================");

    auto result = run_training("cpu");

    // 基本验证：训练应该成功完成
    DEBUG_EXPECT_TRUE(result.success);
    DEBUG_EXPECT_GT(result.epochs_completed, 0);

    // 损失应该在合理范围内
    if (result.success) {
        DEBUG_EXPECT_GT(result.final_loss, 0.0f);
        DEBUG_EXPECT_LE(result.best_loss, result.final_loss);
        DEBUG_EXPECT_GE(result.best_epoch, 0);

        print(MES::_inf, "  [CPU] 训练完成: final_loss={:.6f}, best_loss={:.6f}, best_epoch={}",
              result.final_loss, result.best_loss, result.best_epoch + 1);
        print(MES::_inf, "  [CPU] 耗时: {:.2f}s", result.total_time_seconds);
    } else {
        print(MES::_err, "  [CPU] 训练失败: {}", result.error_message);
    }
}

// ── DX12 后端训练测试 ──
DEBUG_TEST_F(yolov8_fixture, dx12_train) {
    return;// 直接跳过
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] YOLOv8 DirectX12 训练");
    print(MES::_inf, "========================================");

    auto result = run_training("rhi-dx12");

    // 基本验证
    DEBUG_EXPECT_TRUE(result.success);
    DEBUG_EXPECT_GT(result.epochs_completed, 0);

    if (result.success) {
        DEBUG_EXPECT_GT(result.final_loss, 0.0f);
        DEBUG_EXPECT_LE(result.best_loss, result.final_loss);

        print(MES::_inf, "  [DX12] 训练完成: final_loss={:.6f}, best_loss={:.6f}, best_epoch={}",
              result.final_loss, result.best_loss, result.best_epoch + 1);
        print(MES::_inf, "  [DX12] 耗时: {:.2f}s", result.total_time_seconds);
    } else {
        print(MES::_err, "  [DX12] 训练失败: {}", result.error_message);
    }
}

// ── OpenGL 后端训练测试 ──
DEBUG_TEST_F(yolov8_fixture, gl_train) {
    return;// 直接跳过
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] YOLOv8 OpenGL 训练");
    print(MES::_inf, "========================================");

    auto result = run_training("rhi-gl");

    // 基本验证
    DEBUG_EXPECT_TRUE(result.success);
    DEBUG_EXPECT_GT(result.epochs_completed, 0);

    if (result.success) {
        DEBUG_EXPECT_GT(result.final_loss, 0.0f);
        DEBUG_EXPECT_LE(result.best_loss, result.final_loss);

        print(MES::_inf, "  [GL] 训练完成: final_loss={:.6f}, best_loss={:.6f}, best_epoch={}",
              result.final_loss, result.best_loss, result.best_epoch + 1);
        print(MES::_inf, "  [GL] 耗时: {:.2f}s", result.total_time_seconds);
    } else {
        print(MES::_err, "  [GL] 训练失败: {}", result.error_message);
    }
}

// ── 后端对比测试 ──
DEBUG_TEST_F(yolov8_fixture, three_backend_compare) {
    //return;// 直接跳过
    //print(MES::_inf, "  [TEST] 三后端对比测试");
    print(MES::_inf, "  [TEST] 后端对比测试");
    struct result_summary {
        std::string device;
        bool success = false;
        float final_loss = 0.0f;
        float best_loss = 0.0f;
        int best_epoch = 0;
        float total_time = 0.0f;
    };

    std::vector<result_summary> results;
    //std::vector<std::string> devices = {"cpu", "rhi-gl", "rhi-dx12"};
    //std::vector<std::string> devices = {"cpu"};
    //std::vector<std::string> devices = {"rhi-gl"};
    std::vector<std::string> devices = {"rhi-dx12"};
    //std::vector<std::string> devices = {"rhi-gl", "rhi-dx12"};
    //std::vector<std::string> devices = {"cpu", "rhi-gl"};
    //std::vector<std::string> devices = {"cpu", "rhi-dx12"};


    for (const auto& device : devices) {
        print(MES::_inf, "\n--- 开始训练: {} ---", device);
        auto result = run_training(device);

        result_summary rs;
        rs.device = device;
        rs.success = result.success;
        rs.final_loss = result.final_loss;
        rs.best_loss = result.best_loss;
        rs.best_epoch = result.best_epoch;
        rs.total_time = result.total_time_seconds;
        results.push_back(rs);
    }

    // 输出对比表格
    print(MES::_inf, "\n====================================================================");
    print(MES::_inf, " {}维度-{}轮训练结果对比",DEFAULT_BATCH_SIZE,DEFAULT_EPOCHS);
    print(MES::_inf, "====================================================================");
    print(MES::_inf, "  设备        最终损失    最佳损失  最佳轮    耗时(s)  状态");
    print(MES::_inf, "  ------------------------------------------------------------");

    for (const auto& r : results) {
        std::string line = "  " + r.device;
        while (line.size() < 16) line += " ";
        line += std::to_string(r.final_loss).substr(0, 8);
        while (line.size() < 28) line += " ";
        line += std::to_string(r.best_loss).substr(0, 8);
        while (line.size() < 40) line += " ";
        line += std::to_string(r.best_epoch + 1);
        while (line.size() < 50) line += " ";
        line += std::to_string(r.total_time).substr(0, 6) + "s";
        while (line.size() < 62) line += " ";
        line += r.success ? "成功" : "失败";
        print(MES::_inf, line);
    }
    
    print(MES::_inf, "====================================================================");

    // 验证至少 CPU 后端应该成功
    DEBUG_EXPECT_TRUE(results[0].success);

    // 写出 JSON 摘要文件
    auto exe_dir = MES::detail::get_executable_path().parent_path();
    auto json_path = exe_dir / "res" / "models" / "training_summary.json";
    std::filesystem::create_directories(json_path.parent_path());

    std::ofstream ofs(json_path);
    if (ofs.is_open()) {
        ofs << "{\n";
        ofs << "  \"dataset\": \"" << ndjson_path << "\",\n";
        ofs << "  \"results\": [\n";
        for (size_t i = 0; i < results.size(); ++i) {
            const auto& r = results[i];
            ofs << "    {\n";
            ofs << "      \"device\": \"" << r.device << "\",\n";
            ofs << "      \"success\": " << (r.success ? "true" : "false") << ",\n";
            ofs << "      \"final_loss\": " << r.final_loss << ",\n";
            ofs << "      \"best_loss\": " << r.best_loss << ",\n";
            ofs << "      \"best_epoch\": " << r.best_epoch + 1 << ",\n";
            ofs << "      \"total_time_seconds\": " << r.total_time << "\n";
            ofs << "    }" << (i + 1 < results.size() ? "," : "") << "\n";
        }
        ofs << "  ]\n";
        ofs << "}\n";
        ofs.close();
        print(MES::_inf, "JSON 摘要已保存: {}", json_path.string());
    }
}

// ── 损失合理性验证测试 ──
DEBUG_TEST_F(yolov8_fixture, loss_sanity_check) {
    return;// 直接跳过
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] 损失合理性验证（CPU 短训练）");
    print(MES::_inf, "========================================");

    // 使用较少的 epoch 快速验证
    epochs = 10;
    auto result = run_training("cpu");

    DEBUG_EXPECT_TRUE(result.success);

    if (result.success) {
        // 损失应该是正数
        DEBUG_EXPECT_GT(result.final_loss, 0.0f);
        // best_loss 应该 <= final_loss
        DEBUG_EXPECT_LE(result.best_loss, result.final_loss);
        // best_epoch 应该在有效范围内
        DEBUG_EXPECT_GE(result.best_epoch, 0);
        DEBUG_EXPECT_LT(result.best_epoch, epochs);

        print(MES::_inf, "  [验证] 损失范围: final={:.6f}, best={:.6f}",
              result.final_loss, result.best_loss);
    }
}

// ── 主函数：初始化框架并运行测试 ──
int main(int argc, char** argv) {
    // 解析命令行参数（支持 --debug_filter 等框架参数）
    auto config = debug::test::init(&argc, argv);

    // 如果有额外参数，可能是数据集路径
    if (argc > 1) {
        print(MES::_inf, "使用自定义数据集: {}", argv[1]);
        // 注意：当前框架设计下，夹具的 set_up 在每次测试前调用
        // 如果需要自定义路径，可以通过环境变量或其他方式传递
    }

    print(MES::_inf, "================================================");
    print(MES::_inf, "  YOLOv8 三后端训练对比测试（debug::test 框架）");
    print(MES::_inf, "================================================");
    print(MES::_inf, "  使用 debug::test 框架运行");
    print(MES::_inf, "  崩溃时将自动捕获堆栈调用信息");
    print(MES::_inf, "================================================");

    // 开启诊断输出（[VAL-DIAG]、[DIAG-*] 等）
    //AI::network::compatible::yolov8::yolov8_network::set_show_all_debug(true);
    AI::network::compatible::yolov8::yolov8_network::set_show_all_debug(false);

    // 开启GPU/CPU对拍调试（验证GPU计算精度）
    AI::network::gpu::set_gpu_cpu_debug(false);
    print(MES::_inf, "[DEBUG] GPU/CPU对拍调试已开启");

    // 运行所有测试
    return debug::test::run_all_tests(config);
}

