// full_trainer.h - 黑盒式完整训练器
//
// 功能：
// - 从 YAML 配置构建网络（MLP，维度由 YAML 缩放因子推导）
// - 加载 NDJSON 数据集（自动转换 COCO + 智能缓存）
// - 执行完整训练循环（前向/反向/优化/验证）
// - 自动保存最佳模型
// - 生成损失曲线 BMP
// - 未检测到测试集时自动随机抽取训练图片绘制检测框标定图
//
// 使用方式：
//   full_training_config cfg;
//   cfg.dataset_path = "path/to/data.ndjson";
//   cfg.yaml_path = "res/yolov8.yaml";
//   cfg.device = "cpu";
//   cfg.epochs = 50;
//   auto result = full_trainer::run(cfg);

#pragma once

#include "training_types.h"
#include "data_loader.h"
#include "dataset_paths.h"
#include "ndjson_converter.h"
#include "message/print.hpp"
#include "file/path.hpp"
#include "AI/network/Compatible/yolov8/yolov8.h"
#include "AI/network/Compatible/compatible_gpu_backend.h"
#include "rhi/force_register_all.h"
#include "parser/json/json_value.h"

#include <filesystem>
#include <fstream>
#include <random>
#include <algorithm>
#include <numeric>
#include <chrono>
#include <array>
#include <cstring>
#include <cmath>
#include <limits>

// stb_image 前向声明（实现在调用者的 TU 中）
// 调用者需要在包含本头文件之前先定义 STB_IMAGE_IMPLEMENTATION 并 include stb_image.h

namespace AI {
namespace network {

// 前向声明 network 类（避免循环依赖）
class network;

namespace api {

// 完整训练结果
struct full_train_result {
    bool success = false;
    float final_loss = 0.0f;
    float best_loss = 0.0f;
    int best_epoch = 0;
    int epochs_completed = 0;
    float total_time_seconds = 0.0f;
    std::string model_path;
    std::string loss_curve_path;
    std::string output_dir;
    training_history history;
    std::string error_message;
};

class full_trainer {
public:
    // 运行完整训练流程（黑盒式入口）- 实现在 network.h 中
    static full_train_result run(const full_training_config& config);

private:
    // 初始化设备（严格按配置指定，不允许回落）
    static bool init_device(const std::string& device) {
        print(MES::_inf, "初始化设备: {}", device);

        // CPU 模式：跳过所有 GPU 初始化，强制纯 CPU
        if (device == "cpu") {
            print(MES::_inf, "实际生效设备: CPU（纯 CPU 模式，不初始化 GPU）");
            return true;
        }

        // GPU 模式：注册 RHI 后端并初始化
        int registered = rhi::force_register_all();
        print(MES::_inf, "已注册 RHI 后端: {}", registered);

        // 初始化底层 GPU 计算管理器（conv_layer 等使用）
        AI::network::gpu::gpu_backend_type preferred = AI::network::gpu::gpu_backend_type::none;
        if (device == "rhi-dx12") {
            preferred = AI::network::gpu::gpu_backend_type::directx12;
        } else if (device == "rhi-gl") {
            preferred = AI::network::gpu::gpu_backend_type::opengl;
        } else {
            print(MES::_err, "未知设备: {}", device);
            return false;
        }

        auto& gpu_mgr = AI::network::gpu::gpu_compute_manager::instance();
        if (!gpu_mgr.is_initialized()) {
            auto r = gpu_mgr.initialize(preferred);
            if (!r.ok()) {
                print(MES::_war, "底层 GPU 计算管理器初始化失败，将回退到 CPU: {}", r.error_string());
            } else {
                print(MES::_inf, "底层 GPU 计算管理器初始化成功");
            }
        }

        // 初始化兼容层 GPU 管理器（C2f/SPPF/Detect 等使用）
        AI::network::compatible::compatible_gpu_config cfg;
        cfg.auto_fallback = false;
        cfg.preferred_backend = preferred;

        bool ok = AI::network::compatible::compatible_gpu_manager::instance().initialize(cfg);
        if (!ok) {
            print(MES::_err, "兼容层 GPU 设备初始化失败: {}", device);
            return false;
        }

        auto actual = AI::network::compatible::compatible_gpu_manager::instance().get_backend_type();
        std::string actual_name;
        switch (actual) {
            case AI::network::gpu::gpu_backend_type::opengl:    actual_name = "OpenGL"; break;
            case AI::network::gpu::gpu_backend_type::directx12: actual_name = "DirectX12"; break;
            default:                                              actual_name = "Unknown"; break;
        }
        print(MES::_inf, "实际生效设备: {}", actual_name);
        return true;
    }

    // 加载 NDJSON 数据集（实现在 network.h 中）
    static std::shared_ptr<dataset_base> load_dataset(const full_training_config& config);

    // 从 YAML 配置和数据集构建网络（实现在 network.h 中）
    static AI::network::network build_network(
        const AI::network::compatible::yolov8::parser::model_config& model_cfg,
        dataset_base* ds_ptr,
        const full_training_config& cfg
    );

    // 准备训练数据
    static void prepare_data(
        dataset_base* ds,
        std::vector<std::vector<float>>& inputs,
        std::vector<std::vector<float>>& targets,
        int max_samples,
        const std::string& dataset_path = "",
        int target_height = 640,
        int target_width = 640
    ) {
        size_t total = (max_samples > 0)
            ? std::min<size_t>(ds->size(), static_cast<size_t>(max_samples))
            : ds->size();

        print(MES::_inf, "[prepare_data] 开始准备数据 total={}", total);

        inputs.clear();
        targets.clear();

        // 防御性检查：限制最大样本数
        const size_t MAX_SAMPLES = 10000;
        if (total > MAX_SAMPLES) {
            print(MES::_war, "[prepare_data] 样本数超过上限，限制为 {}", MAX_SAMPLES);
            total = MAX_SAMPLES;
        }

        inputs.reserve(total);
        targets.reserve(total);

        const int target_channels = 3;
        const int flat_size = target_channels * target_height * target_width;

        // 检测 COCO 格式并加载图像信息
        bool is_coco = false;
        std::vector<coco_image_val> coco_imgs;
        std::filesystem::path imgs_dir;

        if (!dataset_path.empty()) {
            std::string dset_name = dataset_paths::extract_dataset_name(dataset_path);
            imgs_dir = dataset_paths::get_images_dir(dset_name);
            auto coco_p = dataset_paths::get_coco_annotations_path(dset_name);
            coco_imgs = load_coco_images(coco_p, static_cast<int>(total));
            if (!coco_imgs.empty()) {
                is_coco = true;
            }
        }

        for (size_t i = 0; i < total; ++i) {
            auto s = ds->get(i);
            if (s.input.size() < 3 || s.target.size() < 5) continue;

            // COCO 格式：input = [image_id, width, height]
            if (is_coco && s.input.size() == 3) {
                int img_id = static_cast<int>(s.input[0]);

                // 找到对应的图像信息
                const coco_image_val* img_info = nullptr;
                for (const auto& ci : coco_imgs) {
                    if (ci.id == img_id) {
                        img_info = &ci;
                        break;
                    }
                }

                if (img_info && !img_info->file_name.empty()) {
                    auto ip = imgs_dir / img_info->file_name;
                    if (std::filesystem::exists(ip)) {
                        int w, h, ch;
                        unsigned char* px = stbi_load(ip.string().c_str(), &w, &h, &ch, 3);
                        if (px) {
                            // YOLOv8 标准 letterbox：保持宽高比 + padding
                            float lb_scale = static_cast<float>(target_width) / std::max(w, h);
                            int new_w = static_cast<int>(w * lb_scale);
                            int new_h = static_cast<int>(h * lb_scale);
                            int pad_x = (target_width - new_w) / 2;
                            int pad_y = (target_height - new_h) / 2;

                            std::vector<float> resized(flat_size, 114.0f / 255.0f);  // 灰色 padding（对齐官方 Ultralytics gray=114）
                            for (int c = 0; c < target_channels; ++c) {
                                for (int nh = 0; nh < new_h; ++nh) {
                                    int sh = nh * h / new_h;
                                    for (int nw = 0; nw < new_w; ++nw) {
                                        int sw = nw * w / new_w;
                                        int src_idx = (sh * w + sw) * 3 + c;
                                        int dst_idx = c * target_height * target_width
                                                    + (nh + pad_y) * target_width + (nw + pad_x);
                                        if (src_idx < w * h * 3) {
                                            resized[dst_idx] = px[src_idx] / 255.0f;
                                        }
                                    }
                                }
                            }
                            inputs.push_back(std::move(resized));
                            stbi_image_free(px);

                            // 目标 bbox 变换：COCO 像素坐标 → letterbox 模型空间（像素 0-640）
                            // compute_yolov8_loss_with_raw 中 pred_boxes 是像素空间，targets 必须匹配
                            // DIAG: 打印 letterbox 参数（前3个样本）
                            if (i < 3) {
                                print(MES::_inf, "[DIAG-LB] sample{}: orig={}x{} scale={:.4f} new={}x{} pad=({},{})",
                                      i, w, h, lb_scale, new_w, new_h, pad_x, pad_y);
                            }
                            float orig_cx = s.target[1] + s.target[3] / 2.0f;
                            float orig_cy = s.target[2] + s.target[4] / 2.0f;
                            float bbox_w = s.target[3];
                            float bbox_h = s.target[4];
                            float new_cx = orig_cx * lb_scale + pad_x;
                            float new_cy = orig_cy * lb_scale + pad_y;
                            float new_bw = bbox_w * lb_scale;
                            float new_bh = bbox_h * lb_scale;
                            targets.push_back({s.target[0], new_cx, new_cy, new_bw, new_bh});
                            continue;
                        }
                    }
                }

                // 图像加载失败 → 生成占位噪声图像（确定性，随样本索引变化）
                // 使训练流水线可继续，避免因远程图像服务器不可用导致空数据
                std::vector<float> placeholder(flat_size, 0.0f);
                for (int c = 0; c < target_channels; ++c) {
                    for (int th = 0; th < target_height; ++th) {
                        for (int tw = 0; tw < target_width; ++tw) {
                            int idx = c * target_height * target_width + th * target_width + tw;
                            float val = ((i * 31 + c * 17 + th * 7 + tw * 3) % 256) / 255.0f;
                            placeholder[idx] = val;
                        }
                    }
                }
                print(MES::_war, "使用占位图像（样本 {}/{}，源图像缺失）", i + 1, total);
                inputs.push_back(std::move(placeholder));
                targets.push_back(s.target);
                continue;
            }

            // 传统特征数据：输出绝对像素坐标 [class_id, cx, cy, w, h]
            // 与 COCO 路径保持一致，供 compute_yolov8_loss_with_raw 使用
            int cat_id = static_cast<int>(s.target[0]);
            float x_min = s.target[1];
            float y_min = s.target[2];
            float bbox_w = s.target[3];
            float bbox_h = s.target[4];

            // 中心点坐标（绝对像素）
            float cx = x_min + bbox_w / 2.0f;
            float cy = y_min + bbox_h / 2.0f;

            inputs.push_back({s.input[0] / 1000.0f,
                              std::max(1.0f, s.input[1]) / 1000.0f,
                              std::max(1.0f, s.input[2]) / 1000.0f});
            targets.push_back({
                static_cast<float>(cat_id),
                cx,
                cy,
                bbox_w,
                bbox_h
            });
        }
    }

    // 训练主循环（前向声明，在 network.h 中实现）
    static training_history train_loop(
        AI::network::network& net_ref,
        dataset_base* ds_ptr,
        const full_training_config& cfg,
        const std::filesystem::path& out_dir
    );

    // COCO 图像信息（用于验证标定）
    struct coco_image_val {
        int id = 0;
        std::string file_name;
        int width = 0, height = 0;
        std::vector<std::array<float, 5>> boxes;
    };

    // 从 COCO JSON 加载图像信息
    static std::vector<coco_image_val> load_coco_images(
        const std::filesystem::path& coco_path, int max_count
    ) {
        std::vector<coco_image_val> result;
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

            coco_image_val info;
            info.id = im["id"].is_number() ? static_cast<int>(im["id"].as_number()) : 0;
            info.file_name = im["file_name"].is_string() ? im["file_name"].as_string() : "";
            info.width = im["width"].is_number() ? static_cast<int>(im["width"].as_number()) : 0;
            info.height = im["height"].is_number() ? static_cast<int>(im["height"].as_number()) : 0;

            if (!info.file_name.empty() && info.width > 0 && info.height > 0) {
                result.push_back(info);
                ++count;
            }
        }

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

    // 从 NDJSON 或 COCO 文件解析类别名称
    // NDJSON: type=dataset 行的 class_names 字段
    // COCO:   categories 数组的 {id, name} 条目
    static std::map<int, std::string> load_class_names(const std::filesystem::path& path) {
        std::map<int, std::string> names;
        if (!std::filesystem::exists(path)) return names;

        std::ifstream file(path);
        if (!file.is_open()) return names;

        std::string content((std::istreambuf_iterator<char>(file)),
                             std::istreambuf_iterator<char>());

        // ── 尝试 NDJSON 格式 ──
        {
            std::istringstream stream(content);
            std::string line;
            while (std::getline(stream, line)) {
                if (line.empty()) continue;
                auto first = line.find_first_not_of(" \t\r\n");
                if (first == std::string::npos || line[first] != '{') continue;

                auto jv = parser::json::json_value::parse(line);
                if (jv.is_null() || !jv.is_object()) continue;

                std::string type;
                if (jv["type"].is_string()) type = jv["type"].as_string();
                if (type != "dataset") continue;

                const auto& cn = jv["class_names"];
                if (cn.is_object()) {
                    const auto& obj = cn.as_object();
                    for (const auto& [key, val] : obj) {
                        if (val.is_string()) {
                            try { names[std::stoi(key)] = val.as_string(); } catch (...) {}
                        }
                    }
                }
                return names;  // NDJSON 匹配成功
            }
        }

        // ── 尝试 COCO 格式 ──
        {
            auto root = parser::json::json_value::parse(content);
            if (root.is_object()) {
                const auto& cats = root["categories"];
                if (cats.is_array()) {
                    for (const auto& cat : cats.as_array()) {
                        if (!cat.is_object()) continue;
                        int id = cat["id"].is_number()
                            ? static_cast<int>(cat["id"].as_number()) : -1;
                        std::string name = cat["name"].is_string()
                            ? cat["name"].as_string() : "";
                        if (id >= 0 && !name.empty())
                            names[id] = name;
                    }
                }
            }
        }

        return names;
    }

    // 简易位图字体绘制（5x7 像素，支持 ASCII 32-126）
    static void draw_char(unsigned char* rgb, int img_w, int img_h,
                          int cx, int cy, char ch,
                          std::array<unsigned char, 3> color, int scale = 1) {
        // 5x7 位图字体数据（ASCII 32-126）
        static const unsigned char font5x7[][7] = {
            {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // 32 ' '
            {0x04,0x04,0x04,0x04,0x04,0x00,0x04}, // 33 '!'
            {0x0A,0x0A,0x0A,0x00,0x00,0x00,0x00}, // 34 '"'
            {0x0A,0x0A,0x1F,0x0A,0x1F,0x0A,0x0A}, // 35 '#'
            {0x04,0x0F,0x14,0x0E,0x05,0x1E,0x04}, // 36 '$'
            {0x18,0x19,0x02,0x04,0x08,0x13,0x03}, // 37 '%'
            {0x08,0x14,0x14,0x08,0x15,0x12,0x0D}, // 38 '&'
            {0x04,0x04,0x08,0x00,0x00,0x00,0x00}, // 39 '''
            {0x02,0x04,0x08,0x08,0x08,0x04,0x02}, // 40 '('
            {0x08,0x04,0x02,0x02,0x02,0x04,0x08}, // 41 ')'
            {0x00,0x04,0x15,0x0E,0x15,0x04,0x00}, // 42 '*'
            {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}, // 43 '+'
            {0x00,0x00,0x00,0x00,0x00,0x04,0x08}, // 44 ','
            {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}, // 45 '-'
            {0x00,0x00,0x00,0x00,0x00,0x00,0x04}, // 46 '.'
            {0x00,0x01,0x02,0x04,0x08,0x10,0x00}, // 47 '/'
            {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, // 48 '0'
            {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, // 49 '1'
            {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, // 50 '2'
            {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}, // 51 '3'
            {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, // 52 '4'
            {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, // 53 '5'
            {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, // 54 '6'
            {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, // 55 '7'
            {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, // 56 '8'
            {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, // 57 '9'
            {0x00,0x00,0x04,0x00,0x00,0x04,0x00}, // 58 ':'
            {0x00,0x00,0x04,0x00,0x00,0x04,0x08}, // 59 ';'
            {0x02,0x04,0x08,0x10,0x08,0x04,0x02}, // 60 '<'
            {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}, // 61 '='
            {0x08,0x04,0x02,0x01,0x02,0x04,0x08}, // 62 '>'
            {0x0E,0x11,0x01,0x02,0x04,0x00,0x04}, // 63 '?'
            {0x0E,0x11,0x1D,0x15,0x1D,0x10,0x0E}, // 64 '@'
            {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, // 65 'A'
            {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, // 66 'B'
            {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, // 67 'C'
            {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}, // 68 'D'
            {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, // 69 'E'
            {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, // 70 'F'
            {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, // 71 'G'
            {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, // 72 'H'
            {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, // 73 'I'
            {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}, // 74 'J'
            {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, // 75 'K'
            {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, // 76 'L'
            {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, // 77 'M'
            {0x11,0x11,0x19,0x15,0x13,0x11,0x11}, // 78 'N'
            {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, // 79 'O'
            {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, // 80 'P'
            {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, // 81 'Q'
            {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, // 82 'R'
            {0x0E,0x11,0x10,0x0E,0x01,0x11,0x0E}, // 83 'S'
            {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, // 84 'T'
            {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, // 85 'U'
            {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, // 86 'V'
            {0x11,0x11,0x11,0x15,0x15,0x15,0x0A}, // 87 'W'
            {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, // 88 'X'
            {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, // 89 'Y'
            {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, // 90 'Z'
            {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}, // 91 '['
            {0x00,0x10,0x08,0x04,0x02,0x01,0x00}, // 92 '\'
            {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}, // 93 ']'
            {0x04,0x0A,0x11,0x00,0x00,0x00,0x00}, // 94 '^'
            {0x00,0x00,0x00,0x00,0x00,0x00,0x1F}, // 95 '_'
        };

        if (ch < 32 || ch > 95) return;
        int idx = ch - 32;
        const auto& glyph = font5x7[idx];

        for (int row = 0; row < 7; ++row) {
            for (int col = 0; col < 5; ++col) {
                if (glyph[row] & (1 << (4 - col))) {
                    for (int sy = 0; sy < scale; ++sy) {
                        for (int sx = 0; sx < scale; ++sx) {
                            int px = cx + col * scale + sx;
                            int py = cy + row * scale + sy;
                            if (px >= 0 && px < img_w && py >= 0 && py < img_h) {
                                int off = (py * img_w + px) * 3;
                                rgb[off] = color[0];
                                rgb[off+1] = color[1];
                                rgb[off+2] = color[2];
                            }
                        }
                    }
                }
            }
        }
    }

    // 绘制文本字符串
    static void draw_text(unsigned char* rgb, int img_w, int img_h,
                          int x, int y, const std::string& text,
                          std::array<unsigned char, 3> color, int scale = 1) {
        for (size_t i = 0; i < text.size(); ++i) {
            draw_char(rgb, img_w, img_h, x + static_cast<int>(i) * 6 * scale, y, text[i], color, scale);
        }
    }

    // 验证结果结构
    struct validation_result {
        float val_loss = 0.0f;
        int processed = 0;
        int saved_images = 0;
    };

    // 运行验证（声明，实现在 network.h 中，需要完整的 network 类定义）
    static validation_result run_validation(
        AI::network::network& net_ref,
        AI::network::api::dataset_base* ds_ptr,
        const AI::network::api::full_training_config& cfg,
        const std::filesystem::path& out_dir,
        int ep
    );

    // ========== BMP 图像工具 ==========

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

        for (int i = 0; i <= 5; ++i) {
            int y = margin_t + plot_h * i / 5;
            for (int x = margin_l; x <= margin_l + plot_w; x += 4)
                set_px(x, y, 200, 200, 200);
        }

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

                int bres_dx = std::abs(x2 - x), bres_dy = std::abs(y2 - y);
                int sx = x < x2 ? 1 : -1, sy = y < y2 ? 1 : -1;
                int err = bres_dx - bres_dy, cx = x, cy = y;
                while (true) {
                    for (int t = -1; t <= 1; ++t) {
                        set_px(cx + t, cy, 60, 80, 220);
                        set_px(cx, cy + t, 60, 80, 220);
                    }
                    if (cx == x2 && cy == y2) break;
                    int e2 = 2 * err;
                    if (e2 > -bres_dy) { err -= bres_dy; cx += sx; }
                    if (e2 < bres_dx) { err += bres_dx; cy += sy; }
                }
            }
        }

        save_bmp(output_path, img_w, img_h, rgb.data());
        print(MES::_inf, "损失曲线 BMP 已保存: {}", output_path);
    }
};

} // namespace api
} // namespace network
} // namespace AI
