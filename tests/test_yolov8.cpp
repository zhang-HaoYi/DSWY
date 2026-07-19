// test_yolov8.cpp - YOLOv8 三后端训练对比测试
//
// 功能：
//   依次在 CPU、RHI-DX12、RHI-GL 三种后端下执行 YOLOv8 训练，
//   最终输出结构化对比数据。
//
// 用法：
//   test_yolov8 [ndjson_path]
//   默认数据集: E:\下载\puss-anime.ndjson
//
// 编译：在 tests/CMakeLists.txt 中已配置

// stb_image 实现（仅在此 TU 中实例化）
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#include "stb_image.h"

#include "AI/network/api/network.h"
#include "AI/network/api/full_trainer.h"
#include "message/print.hpp"
#include "debug/debug.hpp"

#include <iostream>
#include <fstream>
#include <filesystem>
#include <vector>
#include <string>
#include <iomanip>

// 训练结果汇总
struct backend_result {
    std::string device;
    std::string model_name;
    bool success = false;
    float final_loss = 0.0f;
    float best_loss = 0.0f;
    int best_epoch = 0;
    float total_time = 0.0f;
    std::string output_dir;
};

int main(int argc, char* argv[]) {
    debug::install_default_assert_handler();

    std::string ndjson_path = "E:\\下载\\puss-anime.ndjson";
    if (argc > 1) {
        ndjson_path = argv[1];
    }

    print(MES::_inf, "================================================");
    print(MES::_inf, "  YOLOv8 三后端训练对比测试");
    print(MES::_inf, "================================================");
    print(MES::_inf, "  数据集: {}", ndjson_path);
    print(MES::_inf, "  YAML:   res/yolov8.yaml");
    print(MES::_inf, "================================================");

    std::vector<std::string> devices = {"cpu", "rhi-dx12", "rhi-gl"};
    std::vector<backend_result> results;

    for (const auto& device : devices) {
        print(MES::_inf, "\n================================================");
        print(MES::_inf, "  开始训练: {}", device);
        print(MES::_inf, "================================================");

        AI::network::api::full_training_config cfg;
        cfg.dataset_path = ndjson_path;
        cfg.yaml_path = "res/yolov8.yaml";
        cfg.model_name = "yolov8_" + device;
        cfg.device = device;
        cfg.epochs = 50;
        cfg.batch_size = 16;
        cfg.learning_rate = 0.001f;
        cfg.validation_freq = 5;
        cfg.val_images = 0;
        cfg.download_images = true;

        auto result = AI::network::network::train_from_config(cfg);

        backend_result br;
        br.device = device;
        br.model_name = cfg.model_name;
        br.success = result.success;
        br.final_loss = result.final_loss;
        br.best_loss = result.best_loss;
        br.best_epoch = result.best_epoch;
        br.total_time = result.total_time_seconds;
        br.output_dir = result.output_dir;
        results.push_back(br);
    }

    // 输出结构化对比表格
    print(MES::_inf, "\n================================================");
    print(MES::_inf, "  训练结果对比");
    print(MES::_inf, "================================================");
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
    print(MES::_inf, "================================================");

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
            ofs << "      \"model_name\": \"" << r.model_name << "\",\n";
            ofs << "      \"success\": " << (r.success ? "true" : "false") << ",\n";
            ofs << "      \"final_loss\": " << r.final_loss << ",\n";
            ofs << "      \"best_loss\": " << r.best_loss << ",\n";
            ofs << "      \"best_epoch\": " << r.best_epoch + 1 << ",\n";
            ofs << "      \"total_time_seconds\": " << r.total_time << ",\n";
            ofs << "      \"output_dir\": \"" << r.output_dir << "\"\n";
            ofs << "    }" << (i + 1 < results.size() ? "," : "") << "\n";
        }
        ofs << "  ]\n";
        ofs << "}\n";
        ofs.close();
        print(MES::_inf, "JSON 摘要已保存: {}", json_path.string());
    }

    print(MES::_inf, "\n所有训练完成！");
    return 0;
}
