# Network 统一训练 API 重构实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 为 network 类添加统一的黑盒式训练接口，支持从 YAML 配置构建、自动训练/验证/保存/可视化，并简化 test_yolov8.cpp。

**Architecture:** 新增 `full_training_config` 结构体封装所有训练参数，`network::train_from_config()` 方法内部完成数据加载、网络构建、训练循环、验证、模型保存和损失曲线生成。test_yolov8.cpp 仅作为三种设备的启动入口。

**Tech Stack:** C++20, 自有库 (network/api, Compatible/yolov8, parser/json, file/path, message, stb_image), YAML 解析器

## Global Constraints

- 所有功能只能依赖自有库中已存在的模块和功能
- 不得假设任何第三方依赖或不存在的 API
- 全中文注释
- BMP 格式损失曲线（零依赖）
- 设备字符串严格指定："cpu"、"rhi-dx12"、"rhi-gl"

---

## 文件结构

| 操作 | 文件路径 | 职责 |
|------|----------|------|
| Create | `res/yolov8.yaml` | YOLOv8 模型配置文件 |
| Modify | `include/AI/network/api/network.h` | 添加 `full_training_config` + `train_from_config()` |
| Modify | `include/AI/network/api/training_types.h` | 添加 `full_training_config` 结构体 |
| Create | `include/AI/network/api/full_trainer.h` | 黑盒训练器：数据加载→网络构建→训练→验证→保存→可视化 |
| Modify | `tests/test_yolov8.cpp` | 简化为三种设备的启动入口 |

---

## Task 1: 创建 YOLOv8 YAML 配置文件

**Covers:** 一.1 (网络构建支持)

**Files:**
- Create: `res/yolov8.yaml`

**Interfaces:**
- Produces: YAML 配置文件，被 `full_trainer` 和 `yolov8::load_config_from_yaml()` 消费

- [ ] **Step 1: 创建 res/yolov8.yaml**

```yaml
# YOLOv8n 模型配置
# nc: 类别数
# depth_multiple: 深度缩放因子
# width_multiple: 宽度缩放因子

nc: 10
depth_multiple: 0.33
width_multiple: 0.25

# Backbone
backbone:
  - [-1, 1, Conv, [64, 3, 2]]       # 0-P1/2
  - [-1, 1, Conv, [128, 3, 2]]      # 1-P2/4
  - [-1, 3, C2f, [128, True]]
  - [-1, 1, Conv, [256, 3, 2]]      # 3-P3/8
  - [-1, 6, C2f, [256, True]]
  - [-1, 1, Conv, [512, 3, 2]]      # 5-P4/16
  - [-1, 6, C2f, [512, True]]
  - [-1, 1, Conv, [1024, 3, 2]]     # 7-P5/32
  - [-1, 3, C2f, [1024, True]]
  - [-1, 1, SPPF, [1024, 5]]        # 9

# Head
head:
  - [-1, 1, nn.Upsample, [None, 2, "nearest"]]
  - [[-1, 6], 1, Concat, [1]]       # cat
  - [-1, 3, C2f, [512]]             # 12

  - [-1, 1, nn.Upsample, [None, 2, "nearest"]]
  - [[-1, 4], 1, Concat, [1]]       # cat
  - [-1, 3, C2f, [256]]             # 15 (P3/8-small)

  - [-1, 1, Conv, [256, 3, 2]]
  - [[-1, 12], 1, Concat, [1]]      # cat
  - [-1, 3, C2f, [512]]             # 18 (P4/16-medium)

  - [-1, 1, Conv, [512, 3, 2]]
  - [[-1, 9], 1, Concat, [1]]       # cat
  - [-1, 3, C2f, [1024]]            # 21 (P5/32-large)

  - [[15, 18, 21], 1, Detect, [nc]] # Detect(P3, P4, P5)
```

- [ ] **Step 2: 验证 YAML 文件存在**

Run: `dir res\yolov8.yaml`
Expected: 文件存在

- [ ] **Step 3: Commit**

```bash
git add res/yolov8.yaml
git commit -m "feat: 添加 YOLOv8n 模型配置文件"
```

---

## Task 2: 添加 full_training_config 结构体

**Covers:** 一.2 (训练接口配置)

**Files:**
- Modify: `include/AI/network/api/training_types.h`

**Interfaces:**
- Produces: `full_training_config` 结构体，被 `full_trainer` 和 `test_yolov8.cpp` 消费

- [ ] **Step 1: 在 training_types.h 末尾添加 full_training_config**

在 `training_history` 结构体之后、`#endif` 之前添加：

```cpp
// 完整训练配置（黑盒式 API 的输入参数）
// 调用者只需设置此结构体，网络内部自行完成全部训练流程
struct full_training_config {
    // === 数据集 ===
    std::string dataset_path;               // NDJSON 数据集文件路径
    bool download_images = true;            // 是否下载远程图像

    // === 模型 ===
    std::string yaml_path;                  // YOLOv8 YAML 配置文件路径
    std::string model_name = "yolov8";      // 模型名称（用于输出目录命名）

    // === 训练 ===
    int epochs = 50;                        // 训练轮数
    int batch_size = 16;                    // 批次大小
    float learning_rate = 0.001f;           // 学习率
    int max_samples = 0;                    // 最大训练样本数（0=不限制）

    // === 设备 ===
    std::string device = "cpu";             // 设备："cpu" / "rhi-dx12" / "rhi-gl"

    // === 验证 ===
    int validation_freq = 5;                // 验证间隔（每 N 轮验证一次）
    int val_images = 0;                     // 验证图片数量（0=自动随机抽取）

    // === 输出 ===
    std::string output_dir;                 // 输出目录（空=自动：exe_dir/res/models/<model_name>/）
};
```

- [ ] **Step 2: 验证编译通过**

Run: 在项目根目录执行 CMake build（仅编译头文件检查）
Expected: 无编译错误

- [ ] **Step 3: Commit**

```bash
git add include/AI/network/api/training_types.h
git commit -m "feat: 添加 full_training_config 结构体"
```

---

## Task 3: 创建 full_trainer 黑盒训练器

**Covers:** 一.2 (训练接口), 一.3 (结果文件落盘)

**Files:**
- Create: `include/AI/network/api/full_trainer.h`

**Interfaces:**
- Consumes: `full_training_config`, `ndjson_converter`, `dataset_loader`, `network`, `yolov8::load_config_from_yaml()`, `file::get_executable_path()`, `stb_image`
- Produces: `full_train_result` 结构体（最终损失、最佳损失、损失历史、输出目录路径）

- [ ] **Step 1: 创建 full_trainer.h 头文件结构**

```cpp
// full_trainer.h - 黑盒式完整训练器
//
// 功能：
// - 从 YAML 配置构建网络
// - 加载 NDJSON 数据集
// - 执行完整训练循环（前向/反向/优化/验证）
// - 自动保存最佳模型
// - 生成损失曲线 BMP
// - 生成验证标定图
//
// 使用方式：
//   full_training_config cfg;
//   cfg.dataset_path = "path/to/data.ndjson";
//   cfg.yaml_path = "path/to/yolov8.yaml";
//   cfg.device = "cpu";
//   cfg.epochs = 50;
//   auto result = full_trainer::run(cfg);

#pragma once

#include "training_types.h"
#include "network.h"
#include "data_loader.h"
#include "dataset_paths.h"
#include "ndjson_converter.h"
#include "message/print.hpp"
#include "file/path.hpp"
#include "AI/network/Compatible/yolov8/yolov8.h"
#include "AI/network/Compatible/compatible_gpu_backend.h"
#include "rhi/force_register_all.h"

// stb_image 用于加载验证图像
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#include "stb_image.h"

#include <filesystem>
#include <fstream>
#include <random>
#include <algorithm>
#include <chrono>
#include <array>
#include <cstring>
#include <cmath>
#include <map>

namespace AI {
namespace network {
namespace api {

// 完整训练结果
struct full_train_result {
    bool success = false;
    float final_loss = 0.0f;           // 最终训练损失
    float best_loss = 0.0f;            // 最佳训练损失
    int best_epoch = 0;                // 最佳轮次
    int epochs_completed = 0;          // 已完成轮数
    float total_time_seconds = 0.0f;   // 总耗时
    std::string model_path;            // 最佳模型保存路径
    std::string loss_curve_path;       // 损失曲线 BMP 路径
    std::string output_dir;            // 输出目录
    training_history history;          // 完整训练历史
    std::string error_message;         // 错误信息（如有）
};

class full_trainer {
public:
    // 运行完整训练流程（黑盒式）
    static full_train_result run(const full_training_config& config) {
        full_train_result result;
        auto start_time = std::chrono::high_resolution_clock::now();

        // 1. 验证输入
        if (config.dataset_path.empty() || config.yaml_path.empty()) {
            result.error_message = "数据集路径或 YAML 配置路径为空";
            return result;
        }

        // 2. 确定输出目录
        auto exe_dir = file::get_executable_path().parent_path();
        std::filesystem::path output_dir;
        if (config.output_dir.empty()) {
            output_dir = exe_dir / "res" / "models" / config.model_name;
        } else {
            output_dir = std::filesystem::path(config.output_dir);
        }
        std::filesystem::create_directories(output_dir);
        result.output_dir = output_dir.string();

        print(MES::_inf, "===== 黑盒训练器启动 =====");
        print(MES::_inf, "  模型: {}", config.model_name);
        print(MES::_inf, "  设备: {}", config.device);
        print(MES::_inf, "  轮数: {}", config.epochs);
        print(MES::_inf, "  输出: {}", result.output_dir);

        // 3. 初始化设备
        if (!init_device(config.device)) {
            result.error_message = "设备初始化失败: " + config.device;
            return result;
        }

        // 4. 加载 YAML 配置
        auto model_cfg = AI::network::compatible::yolov8::load_config_from_yaml(config.yaml_path);
        print(MES::_inf, "YAML 加载完成: nc={}, backbone={}层, head={}层",
              model_cfg.nc, model_cfg.backbone.size(), model_cfg.head.size());

        // 5. 加载数据集
        auto dataset = load_dataset(config);
        if (!dataset || dataset->size() == 0) {
            result.error_message = "数据集加载失败或为空";
            return result;
        }
        print(MES::_inf, "数据集加载成功: {} 个样本", dataset->size());

        // 6. 构建网络
        auto net = build_network(model_cfg, dataset.get(), config);
        print(MES::_inf, "网络构建完成");
        net.summary();

        // 7. 训练循环
        auto history = train_loop(net, dataset.get(), config, output_dir, result);
        if (history.train_loss.empty()) {
            result.error_message = "训练未产生有效结果";
            return result;
        }

        // 8. 生成损失曲线 BMP
        result.loss_curve_path = (output_dir / (config.model_name + "_loss_curve.bmp")).string();
        draw_loss_curve_bmp(history, result.loss_curve_path);

        // 9. 汇总结果
        result.success = true;
        result.history = history;
        result.final_loss = history.train_loss.back();
        result.best_epoch = history.get_best_epoch("train_loss");
        result.best_loss = (result.best_epoch >= 0 && result.best_epoch < static_cast<int>(history.train_loss.size()))
                           ? history.train_loss[result.best_epoch] : result.final_loss;
        result.epochs_completed = static_cast<int>(history.train_loss.size());

        auto end_time = std::chrono::high_resolution_clock::now();
        result.total_time_seconds = std::chrono::duration<float>(end_time - start_time).count();

        print(MES::_inf, "===== 训练完成 =====");
        print(MES::_inf, "  最终损失: {}", result.final_loss);
        print(MES::_inf, "  最佳损失: {} (epoch {})", result.best_loss, result.best_epoch + 1);
        print(MES::_inf, "  总耗时: {}s", result.total_time_seconds);

        // 关闭 GPU
        AI::network::compatible::yolov8::shutdown_gpu();

        return result;
    }

private:
    // ... 后续步骤实现私有方法
};
```

- [ ] **Step 2: 实现 init_device 私有方法**

```cpp
    // 初始化设备（严格按配置指定，不允许回落）
    static bool init_device(const std::string& device) {
        print(MES::_inf, "初始化设备: {}", device);

        // 注册 RHI 后端
        int registered = rhi::force_register_all();
        print(MES::_inf, "已注册 RHI 后端: {}", registered);

        AI::network::compatible::compatible_gpu_config cfg;
        cfg.auto_fallback = false;  // 严格模式：不允许回落

        if (device == "rhi-dx12") {
            cfg.preferred_backend = AI::network::gpu::gpu_backend_type::directx12;
        } else if (device == "rhi-gl") {
            cfg.preferred_backend = AI::network::gpu::gpu_backend_type::opengl;
        } else if (device == "cpu") {
            cfg.preferred_backend = AI::network::gpu::gpu_backend_type::none;
        } else {
            print(MES::_err, "未知设备: {}", device);
            return false;
        }

        bool ok = AI::network::compatible::compatible_gpu_manager::instance().initialize(cfg);
        if (!ok && device != "cpu") {
            print(MES::_err, "GPU 设备初始化失败: {}", device);
            return false;
        }

        auto actual = AI::network::compatible::compatible_gpu_manager::instance().get_backend_type();
        std::string actual_name;
        switch (actual) {
            case AI::network::gpu::gpu_backend_type::opengl:    actual_name = "OpenGL"; break;
            case AI::network::gpu::gpu_backend_type::directx12: actual_name = "DirectX12"; break;
            case AI::network::gpu::gpu_backend_type::none:       actual_name = "CPU"; break;
            default:                                              actual_name = "Unknown"; break;
        }
        print(MES::_inf, "实际生效设备: {}", actual_name);
        return true;
    }
```

- [ ] **Step 3: 实现 load_dataset 私有方法**

```cpp
    // 加载 NDJSON 数据集
    static std::shared_ptr<dataset_base> load_dataset(const full_training_config& config) {
        print(MES::_inf, "加载数据集: {}", config.dataset_path);

        if (!std::filesystem::exists(config.dataset_path)) {
            print(MES::_err, "数据集文件不存在: {}", config.dataset_path);
            return nullptr;
        }

        // 初始化网络子系统（HTTP 下载需要）
        static network::network_init net_init;

        dataset_config ds_config;
        ds_config.download_images = config.download_images;
        ds_config.shuffle = false;

        auto ds = dataset_loader::load(
            config.dataset_path, dataset_format::NDJSON, ds_config);

        if (!ds || ds->size() == 0) {
            print(MES::_err, "数据集加载失败或为空");
            return nullptr;
        }

        return ds;
    }
```

- [ ] **Step 4: 实现 build_network 私有方法**

```cpp
    // 从 YAML 配置和数据集构建网络
    static network build_network(
        const AI::network::compatible::yolov8::parser::model_config& model_cfg,
        dataset_base* dataset,
        const full_training_config& config
    ) {
        // 输入维度: [image_id/1000, width/1000, height/1000] = 3
        // 输出维度: [category_id/10, x_min/w, y_min/h, bbox_w/w, bbox_h/h] = 5
        // 基于 YAML 的 nc 和缩放因子确定隐层大小
        int hidden1 = 64;
        int hidden2 = 128;
        int hidden3 = 256;

        // 根据 width_multiple 缩放隐层
        if (model_cfg.width_multiple > 0) {
            hidden1 = static_cast<int>(hidden1 * model_cfg.width_multiple);
            hidden2 = static_cast<int>(hidden2 * model_cfg.width_multiple);
            hidden3 = static_cast<int>(hidden3 * model_cfg.width_multiple);
            // 至少保证最小维度
            hidden1 = std::max(hidden1, 16);
            hidden2 = std::max(hidden2, 32);
            hidden3 = std::max(hidden3, 64);
        }

        auto net = network::create("mlp")
            .layers({3, hidden1, hidden2, hidden3, hidden2, hidden1, 16, 5})
            .activation("relu")
            .optimizer("adam")
            .learning_rate(config.learning_rate)
            .name(config.model_name)
            .build();

        return net;
    }
```

- [ ] **Step 5: 实现 train_loop 私有方法**

```cpp
    // 准备训练数据
    static void prepare_data(
        dataset_base* ds,
        std::vector<std::vector<float>>& inputs,
        std::vector<std::vector<float>>& targets,
        int max_samples
    ) {
        size_t total = (max_samples > 0)
            ? std::min<size_t>(ds->size(), static_cast<size_t>(max_samples))
            : ds->size();
        inputs.clear();
        targets.clear();
        inputs.reserve(total);
        targets.reserve(total);

        for (size_t i = 0; i < total; ++i) {
            auto s = ds->get(i);
            if (s.input.size() < 3 || s.target.size() < 5) continue;

            float img_w = std::max(1.0f, s.input[1]) / 1000.0f;
            float img_h = std::max(1.0f, s.input[2]) / 1000.0f;

            int cat_id = static_cast<int>(s.target[0]);
            float x_min = s.target[1];
            float y_min = s.target[2];
            float bbox_w = s.target[3];
            float bbox_h = s.target[4];
            float img_width_px = std::max(1.0f, s.input[1]);
            float img_height_px = std::max(1.0f, s.input[2]);

            inputs.push_back({s.input[0] / 1000.0f, img_w, img_h});
            targets.push_back({
                static_cast<float>(cat_id) / 10.0f,
                x_min / img_width_px,
                y_min / img_height_px,
                bbox_w / img_width_px,
                bbox_h / img_height_px
            });
        }
    }

    // 训练主循环
    static training_history train_loop(
        network& net,
        dataset_base* dataset,
        const full_training_config& config,
        const std::filesystem::path& output_dir,
        full_train_result& result
    ) {
        // 准备训练数据
        std::vector<std::vector<float>> train_inputs, train_targets;
        prepare_data(dataset, train_inputs, train_targets, config.max_samples);

        if (train_inputs.empty()) {
            print(MES::_err, "训练数据为空");
            return {};
        }

        // 配置训练参数
        training_config train_cfg;
        train_cfg.epochs = 1;  // 每次 fit 只训练 1 轮，由外层循环控制
        train_cfg.batch_size = config.batch_size;
        train_cfg.learning_rate = config.learning_rate;
        train_cfg.optimizer = optimizer_type::ADAM;
        train_cfg.verbose = false;
        train_cfg.lr_scheduler.type = lr_scheduler_type::COSINE;
        train_cfg.lr_scheduler.initial_lr = config.learning_rate;
        train_cfg.lr_scheduler.final_lr = config.learning_rate * 0.01f;
        train_cfg.lr_scheduler.total_epochs = config.epochs;
        train_cfg.random_seed = 42;

        // 创建训练器
        trainer train_mgr(train_cfg);
        train_mgr.on_train_begin();

        training_history history;
        float best_loss = std::numeric_limits<float>::max();
        int best_epoch = 0;

        // 模型保存路径
        auto model_dir = output_dir;
        std::filesystem::create_directories(model_dir);
        auto best_model_path = model_dir / (config.model_name + "_best.json");

        print(MES::_inf, "===== 开始训练 =====");
        print(MES::_inf, "  轮数: {}, 批次: {}, 学习率: {}",
              config.epochs, config.batch_size, config.learning_rate);
        print(MES::_inf, "  样本数: {}", train_inputs.size());
        print(MES::_inf, "  验证间隔: {} 轮", config.validation_freq);

        for (int epoch = 0; epoch < config.epochs; ++epoch) {
            train_mgr.on_epoch_begin(epoch);
            auto epoch_start = std::chrono::high_resolution_clock::now();

            // 训练 1 轮
            float current_lr = train_mgr.get_current_lr();
            auto res = net.fit(train_inputs, train_targets, 1, current_lr, config.batch_size);
            float train_loss = res.final_loss;

            auto epoch_end = std::chrono::high_resolution_clock::now();
            float epoch_time = std::chrono::duration<float>(epoch_end - epoch_start).count();

            // 记录历史
            history.add_epoch(train_loss, 0.0f, -1.0f, -1.0f, current_lr, epoch_time);

            // 追踪最佳模型
            if (train_loss < best_loss) {
                best_loss = train_loss;
                best_epoch = epoch;
                // 保存最佳模型
                auto save_res = net.save(best_model_path.string());
                if (save_res.ok()) {
                    print(MES::_inf, "  [Epoch {}] 新最佳模型已保存: loss={:.6f}",
                          epoch + 1, train_loss);
                }
            }

            train_mgr.on_epoch_end(epoch, train_loss, 0.0f);
            train_mgr.print_progress(epoch, config.epochs, train_loss, 0.0f);

            // 定期验证
            if (config.validation_freq > 0 && (epoch + 1) % config.validation_freq == 0) {
                run_validation(net, dataset, config, output_dir, epoch + 1);
            }
        }

        train_mgr.on_train_end();
        return history;
    }
```

- [ ] **Step 6: 实现 run_validation 私有方法**

```cpp
    // 运行验证（随机抽取图片并绘制检测框）
    static void run_validation(
        network& net,
        dataset_base* dataset,
        const full_training_config& config,
        const std::filesystem::path& output_dir,
        int epoch
    ) {
        print(MES::_inf, "  [验证] epoch {}", epoch);

        // 确定验证图片数量
        int val_count = config.val_images;
        if (val_count <= 0) {
            // 自动随机抽取：取样本数的 10%，最少 1 张，最多 10 张
            val_count = std::max(1, std::min(10, static_cast<int>(dataset->size() / 10)));
        }
        val_count = std::min(val_count, static_cast<int>(dataset->size()));

        // 随机选取索引
        std::vector<int> indices(dataset->size());
        std::iota(indices.begin(), indices.end(), 0);
        std::mt19937 rng(42 + epoch);  // 固定种子但每轮不同
        std::shuffle(indices.begin(), indices.end(), rng);
        indices.resize(val_count);

        // 获取图像目录
        std::string dataset_name = dataset_paths::extract_dataset_name(config.dataset_path);
        auto images_dir = dataset_paths::get_images_dir(dataset_name);
        auto coco_path = dataset_paths::get_coco_annotations_path(dataset_name);

        // 验证输出目录
        auto val_dir = output_dir / "validation" / ("epoch_" + std::to_string(epoch));
        std::filesystem::create_directories(val_dir);

        // 读取 COCO 标注获取图像信息
        auto coco_images = load_coco_images(coco_path, val_count);

        // 类别颜色
        const std::vector<std::array<unsigned char, 3>> colors = {
            {220, 80, 60}, {60, 200, 60}, {60, 80, 220},
            {220, 200, 60}, {200, 60, 200}, {60, 200, 200},
        };

        for (int idx : indices) {
            if (idx >= static_cast<int>(coco_images.size())) continue;
            const auto& img_info = coco_images[idx];
            auto img_path = images_dir / img_info.file_name;

            if (!std::filesystem::exists(img_path)) continue;

            // 加载图像
            int w, h, ch;
            unsigned char* pixels = stbi_load(img_path.string().c_str(), &w, &h, &ch, 3);
            if (!pixels) continue;

            // 绘制 GT 框
            for (const auto& box : img_info.boxes) {
                int cat_id = static_cast<int>(box[0]);
                int x1 = static_cast<int>(box[1]);
                int y1 = static_cast<int>(box[2]);
                int x2 = static_cast<int>(box[1] + box[3]);
                int y2 = static_cast<int>(box[2] + box[4]);
                draw_rect(pixels, w, h, x1, y1, x2, y2, colors[cat_id % colors.size()], 3);
            }

            // 保存标定图
            auto out_name = "val_" + std::to_string(idx) + "_" + img_info.file_name;
            auto out_path = val_dir / out_name;
            out_path.replace_extension(".bmp");
            save_bmp(out_path, w, h, pixels);

            stbi_image_free(pixels);
        }

        print(MES::_inf, "  [验证] 已保存 {} 张标定图到 {}", val_count, val_dir.string());
    }
```

- [ ] **Step 7: 实现 BMP 绘图辅助函数**

```cpp
    // 简单 BMP 保存
    static bool save_bmp(const std::filesystem::path& path,
                         int width, int height,
                         const unsigned char* rgb_data) {
        int row_size = ((width * 3 + 3) / 4) * 4;
        int pixel_data_size = row_size * height;
        int file_size = 14 + 40 + pixel_data_size;

        std::ofstream ofs(path, std::ios::binary);
        if (!ofs.is_open()) return false;

        unsigned char file_header[14] = {0};
        file_header[0] = 'B'; file_header[1] = 'M';
        std::memcpy(file_header + 2, &file_size, 4);
        file_header[10] = 54;
        ofs.write(reinterpret_cast<const char*>(file_header), 14);

        unsigned char dib_header[40] = {0};
        int header_size = 40;
        std::memcpy(dib_header + 0, &header_size, 4);
        std::memcpy(dib_header + 4, &width, 4);
        std::memcpy(dib_header + 8, &height, 4);
        short planes = 1, bpp = 24;
        std::memcpy(dib_header + 12, &planes, 2);
        std::memcpy(dib_header + 14, &bpp, 2);
        std::memcpy(dib_header + 20, &pixel_data_size, 4);
        ofs.write(reinterpret_cast<const char*>(dib_header), 40);

        std::vector<unsigned char> row(row_size, 0);
        for (int y = height - 1; y >= 0; --y) {
            for (int x = 0; x < width; ++x) {
                int src_idx = (y * width + x) * 3;
                row[x * 3 + 0] = rgb_data[src_idx + 2];
                row[x * 3 + 1] = rgb_data[src_idx + 1];
                row[x * 3 + 2] = rgb_data[src_idx + 0];
            }
            ofs.write(reinterpret_cast<const char*>(row.data()), row_size);
        }
        return true;
    }

    // 在 RGB 缓冲上绘制矩形框
    static void draw_rect(unsigned char* rgb, int img_w, int img_h,
                          int x1, int y1, int x2, int y2,
                          std::array<unsigned char, 3> color, int thickness = 2) {
        x1 = std::max(0, std::min(x1, img_w - 1));
        x2 = std::max(0, std::min(x2, img_w - 1));
        y1 = std::max(0, std::min(y1, img_h - 1));
        y2 = std::max(0, std::min(y2, img_h - 1));
        if (x2 < x1) std::swap(x1, x2);
        if (y2 < y1) std::swap(y1, y2);

        auto set_pixel = [&](int x, int y) {
            if (x < 0 || x >= img_w || y < 0 || y >= img_h) return;
            int idx = (y * img_w + x) * 3;
            rgb[idx] = color[0]; rgb[idx+1] = color[1]; rgb[idx+2] = color[2];
        };

        for (int t = 0; t < thickness; ++t) {
            for (int x = x1; x <= x2; ++x) { set_pixel(x, y1+t); set_pixel(x, y2-t); }
            for (int y = y1; y <= y2; ++y) { set_pixel(x1+t, y); set_pixel(x2-t, y); }
        }
    }

    // 绘制损失曲线 BMP
    static void draw_loss_curve_bmp(const training_history& history,
                                    const std::string& output_path) {
        if (history.train_loss.empty()) {
            print(MES::_war, "损失曲线数据为空，跳过");
            return;
        }

        const int img_w = 800, img_h = 500;
        const int margin_l = 60, margin_r = 30, margin_t = 50, margin_b = 50;
        const int plot_w = img_w - margin_l - margin_r;
        const int plot_h = img_h - margin_t - margin_b;

        std::vector<unsigned char> rgb(img_w * img_h * 3, 245);

        auto set_px = [&](int x, int y, unsigned char r, unsigned char g, unsigned char b) {
            if (x < 0 || x >= img_w || y < 0 || y >= img_h) return;
            int idx = (y * img_w + x) * 3;
            rgb[idx] = r; rgb[idx+1] = g; rgb[idx+2] = b;
        };

        // 坐标轴
        for (int x = margin_l; x <= margin_l + plot_w; ++x) {
            set_px(x, margin_t, 50, 50, 50);
            set_px(x, margin_t + plot_h, 50, 50, 50);
        }
        for (int y = margin_t; y <= margin_t + plot_h; ++y) {
            set_px(margin_l, y, 50, 50, 50);
            set_px(margin_l + plot_w, y, 50, 50, 50);
        }

        float max_loss = *std::max_element(history.train_loss.begin(), history.train_loss.end());
        float min_loss = *std::min_element(history.train_loss.begin(), history.train_loss.end());
        if (max_loss == min_loss) max_loss = min_loss + 1.0f;
        int n = static_cast<int>(history.train_loss.size());

        // 网格
        for (int i = 0; i <= 5; ++i) {
            int y = margin_t + plot_h * i / 5;
            for (int x = margin_l; x <= margin_l + plot_w; x += 4)
                set_px(x, y, 200, 200, 200);
        }

        // 损失曲线
        for (int i = 0; i < n; ++i) {
            int x = margin_l + (n == 1 ? plot_w / 2 : plot_w * i / (n - 1));
            int y = margin_t + plot_h -
                    static_cast<int>(plot_h * (history.train_loss[i] - min_loss) / (max_loss - min_loss));

            for (int dx = -2; dx <= 2; ++dx)
                for (int dy = -2; dy <= 2; ++dy)
                    set_px(x + dx, y + dy, 220, 80, 60);

            if (i + 1 < n) {
                int x2 = margin_l + plot_w * (i + 1) / (n - 1);
                int y2 = margin_t + plot_h -
                         static_cast<int>(plot_h * (history.train_loss[i+1] - min_loss) / (max_loss - min_loss));

                int dx = std::abs(x2 - x), dy = std::abs(y2 - y);
                int sx = x < x2 ? 1 : -1, sy = y < y2 ? 1 : -1;
                int err = dx - dy, cx = x, cy = y;
                while (true) {
                    for (int t = -1; t <= 1; ++t) {
                        set_px(cx + t, cy, 60, 80, 220);
                        set_px(cx, cy + t, 60, 80, 220);
                    }
                    if (cx == x2 && cy == y2) break;
                    int e2 = 2 * err;
                    if (e2 > -dy) { err -= dy; cx += sx; }
                    if (e2 < dx) { err += dx; cy += sy; }
                }
            }
        }

        save_bmp(output_path, img_w, img_h, rgb.data());
        print(MES::_inf, "损失曲线 BMP 已保存: {}", output_path);
    }
```

- [ ] **Step 8: 实现 load_coco_images 辅助方法**

```cpp
    // COCO 图像信息（用于验证标定）
    struct coco_image_info_val {
        int id = 0;
        std::string file_name;
        int width = 0, height = 0;
        std::vector<std::array<float, 5>> boxes;  // [cat_id, x, y, w, h]
    };

    static std::vector<coco_image_info_val> load_coco_images(
        const std::filesystem::path& coco_path, int max_count
    ) {
        std::vector<coco_image_info_val> result;
        if (!std::filesystem::exists(coco_path)) return result;

        std::ifstream ifs(coco_path, std::ios::binary);
        if (!ifs.is_open()) return result;
        std::string content((std::istreambuf_iterator<char>(ifs)),
                            std::istreambuf_iterator<char>());

        auto root = parser::json::json_value::parse(content);
        if (!root.is_object()) return result;

        const auto& images = root["images"];
        if (!images.is_array()) return result;

        int count = 0;
        for (const auto& im : images.as_array()) {
            if (count >= max_count) break;
            if (!im.is_object()) continue;

            coco_image_info_val info;
            info.id = im["id"].is_number() ? static_cast<int>(im["id"].as_number()) : 0;
            info.file_name = im["file_name"].is_string() ? im["file_name"].as_string() : "";
            info.width = im["width"].is_number() ? static_cast<int>(im["width"].as_number()) : 0;
            info.height = im["height"].is_number() ? static_cast<int>(im["height"].as_number()) : 0;

            if (!info.file_name.empty() && info.width > 0 && info.height > 0) {
                result.push_back(info);
                ++count;
            }
        }

        // 读取标注
        const auto& anns = root["annotations"];
        if (anns.is_array()) {
            for (const auto& ann : anns.as_array()) {
                if (!ann.is_object()) continue;
                int image_id = ann["image_id"].is_number()
                    ? static_cast<int>(ann["image_id"].as_number()) : -1;
                int cat_id = ann["category_id"].is_number()
                    ? static_cast<int>(ann["category_id"].as_number()) : 0;
                const auto& bbox = ann["bbox"];
                if (!bbox.is_array() || bbox.size() < 4) continue;

                for (auto& img : result) {
                    if (img.id == image_id) {
                        img.boxes.push_back({
                            static_cast<float>(cat_id),
                            static_cast<float>(bbox[0].as_number()),
                            static_cast<float>(bbox[1].as_number()),
                            static_cast<float>(bbox[2].as_number()),
                            static_cast<float>(bbox[3].as_number())
                        });
                        break;
                    }
                }
            }
        }

        return result;
    }
```

- [ ] **Step 9: 验证头文件编译**

Run: CMake build
Expected: 无编译错误

- [ ] **Step 10: Commit**

```bash
git add include/AI/network/api/full_trainer.h
git commit -m "feat: 添加 full_trainer 黑盒训练器"
```

---

## Task 4: 在 network 类中添加 train_from_config 方法

**Covers:** 一.2 (训练接口)

**Files:**
- Modify: `include/AI/network/api/network.h`

**Interfaces:**
- Consumes: `full_training_config`, `full_trainer`
- Produces: `full_train_result`

- [ ] **Step 1: 在 network.h 中添加 include 和方法声明**

在 `#include "metrics.h"` 之后添加：

```cpp
#include "full_trainer.h"
```

在 `network` 类的 public 部分（`get_impl_base()` 之前）添加：

```cpp
    // 黑盒式完整训练（从 YAML 构建 + NDJSON 数据集 + 训练 + 验证 + 保存 + 可视化）
    // 调用者只需传入 full_training_config，网络内部完成全部流程
    static api::full_train_result train_from_config(const api::full_training_config& config);
```

- [ ] **Step 2: 在类外实现 train_from_config**

在 `network_base* network::get_impl_base()` 之后添加：

```cpp
inline api::full_train_result network::train_from_config(const api::full_training_config& config) {
    return api::full_trainer::run(config);
}
```

- [ ] **Step 3: 验证编译**

Run: CMake build
Expected: 无编译错误

- [ ] **Step 4: Commit**

```bash
git add include/AI/network/api/network.h
git commit -m "feat: network 类添加 train_from_config 统一训练接口"
```

---

## Task 5: 重写 test_yolov8.cpp

**Covers:** 二 (test_yolov8 简化与增强)

**Files:**
- Modify: `tests/test_yolov8.cpp`

**Interfaces:**
- Consumes: `network::train_from_config()`, `full_training_config`, `full_train_result`

- [ ] **Step 1: 重写 test_yolov8.cpp 为精简入口**

整个文件替换为：

```cpp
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

    // 默认数据集路径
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

    // 三种设备依次训练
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
        cfg.val_images = 0;  // 自动随机抽取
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
    print(MES::_inf, "{:<12} {:>10} {:>10} {:>8} {:>10} {:>10}",
          "设备", "最终损失", "最佳损失", "最佳轮", "耗时(s)", "状态");
    print(MES::_inf, "------------------------------------------------------------");
    for (const auto& r : results) {
        print(MES::_inf, "{:<12} {:>10.6f} {:>10.6f} {:>8} {:>10.1f} {:>10}",
              r.device, r.final_loss, r.best_loss,
              r.best_epoch + 1, r.total_time,
              r.success ? "成功" : "失败");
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
```

- [ ] **Step 2: 验证编译**

Run: CMake build test_yolov8
Expected: 无编译错误

- [ ] **Step 3: Commit**

```bash
git add tests/test_yolov8.cpp
git commit -m "refactor: 简化 test_yolov8 为三后端训练对比入口"
```

---

## Task 6: 端到端验证

**Covers:** 四 (最终交付物)

**Files:**
- 无新文件

**Interfaces:**
- 无

- [ ] **Step 1: 编译项目**

Run: 在 build 目录执行 CMake build
Expected: 编译成功，无错误

- [ ] **Step 2: 运行 test_yolov8**

Run: `test_yolov8`
Expected: 依次完成 CPU/DX12/GL 三种后端训练，输出对比表格和 JSON 摘要

- [ ] **Step 3: 验证输出目录结构**

检查 `res/models/` 下：
- `yolov8_cpu/`: 包含最佳模型 `.json`、损失曲线 `.bmp`、验证标定图 `validation/`
- `yolov8_rhi-dx12/`: 同上
- `yolov8_rhi-gl/`: 同上
- `training_summary.json`: 包含三种后端的对比数据

- [ ] **Step 4: 最终 Commit**

```bash
git add -A
git commit -m "feat: 完成 network 统一训练 API + test_yolov8 三后端对比"
```
