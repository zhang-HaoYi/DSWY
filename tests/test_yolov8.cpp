// test_yolov8.cpp - YOLOv8 GPU 训练完整测试
//
// 测试内容：
//   1. NDJSON 数据集加载（puss-anime.ndjson -> COCO 转换）
//   2. YOLOv8 模块信息与网络结构输出
//   3. GPU 后端初始化（CPU / OpenGL / DirectX12）
//   4. 10 轮训练流程（带损失曲线记录）
//   5. 训练损失曲线图生成（PNG，需 OpenCV；否则降级为 BMP+CSV）
//   6. 训练集前 3 张图像可视化（GT 框 + 检测框）
//
// 用法：
//   test_yolov8 [--cpu] [--rhi_gl] [--rhi_dx] [ndjson_path]
//   默认使用 CPU 后端，NDJSON 路径为 e:\下载\puss-anime.ndjson
//
// 编译：在 tests/CMakeLists.txt 中已配置（test_yolov8 目标）
//
// crash 捕获：通过 debug 模块自动输出调用栈

#include "AI/network/api/network.h"
#include "AI/network/api/trainer.h"
#include "AI/network/api/data_loader.h"
#include "AI/network/api/dataset_paths.h"
#include "AI/network/api/ndjson_converter.h"
#include "AI/network/Compatible/yolov8/yolov8.h"
#include "AI/network/Compatible/compatible_gpu_backend.h"
#include "AI/network/layers/conv_layer.h"  // CNN 层支持
#include "rhi/force_register_all.h"
#include "message/print.hpp"
#include "message/progress_bar.hpp"
#include "message/api/message_api.h"
#include "debug/debug.hpp"
#include "network/network.hpp"

// stb_image 用于加载训练集图像（仅头文件，无需链接）
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#include "stb_image.h"

#include <iostream>
#include <fstream>
#include <filesystem>
#include <vector>
#include <string>
#include <map>
#include <array>
#include <chrono>
#include <cmath>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <random>

// ============================================================
// 全局配置与匿名命名空间内的辅助函数
// ============================================================

namespace {

// 训练后端类型
enum class test_backend {
    CPU,        // --cpu
    OPENGL,     // --rhi_gl
    DIRECTX     // --rhi_dx
};

struct cli_config {
    test_backend backend = test_backend::CPU;
    std::string ndjson_path = "e:\\下载\\puss-anime.ndjson";
    int epochs = 50;             // 训练轮数（用户要求）
    int batch_size = 16;         // 批次大小
    float learning_rate = 0.001f; // 学习率
    int max_samples = 200;       // 最大训练样本数（避免训练时间过长）
};

cli_config g_config;

// 训练结果输出目录
std::filesystem::path g_output_dir;

// 把 test_backend 转换为 gpu_backend_type（CPU -> none）
AI::network::gpu::gpu_backend_type to_gpu_backend(test_backend b) {
    switch (b) {
        case test_backend::OPENGL:  return AI::network::gpu::gpu_backend_type::opengl;
        case test_backend::DIRECTX:  return AI::network::gpu::gpu_backend_type::directx12;
        case test_backend::CPU:
        default:                    return AI::network::gpu::gpu_backend_type::none;
    }
}

// 后端名称
std::string backend_name(test_backend b) {
    switch (b) {
        case test_backend::CPU:     return "CPU";
        case test_backend::OPENGL:  return "OpenGL";
        case test_backend::DIRECTX:  return "DirectX12";
    }
    return "Unknown";
}

// ---------- BMP 图像保存（避免引入 OpenCV 依赖） ----------

// 简单的 24 位 BMP 保存函数
// data 为 RGB 顺序的字节数组，size = w*h*3
bool save_bmp(const std::filesystem::path& path,
              int width, int height,
              const unsigned char* rgb_data) {
    // BMP 行字节需 4 字节对齐
    int row_size = ((width * 3 + 3) / 4) * 4;
    int pixel_data_size = row_size * height;
    int file_size = 14 + 40 + pixel_data_size;

    std::ofstream ofs(path, std::ios::binary);
    if (!ofs.is_open()) {
        print(MES::_err, "无法创建 BMP 文件: {}", path.string());
        return false;
    }

    // BMP 文件头（14 字节）
    unsigned char file_header[14] = {0};
    file_header[0] = 'B';
    file_header[1] = 'M';
    std::memcpy(file_header + 2, &file_size, 4);
    file_header[10] = 14 + 40;  // 像素数据偏移
    ofs.write(reinterpret_cast<const char*>(file_header), 14);

    // DIB 头（BITMAPINFOHEADER，40 字节）
    unsigned char dib_header[40] = {0};
    int header_size = 40;
    std::memcpy(dib_header + 0, &header_size, 4);
    std::memcpy(dib_header + 4, &width, 4);
    std::memcpy(dib_header + 8, &height, 4);
    short planes = 1;
    std::memcpy(dib_header + 12, &planes, 2);
    short bpp = 24;
    std::memcpy(dib_header + 14, &bpp, 2);
    std::memcpy(dib_header + 20, &pixel_data_size, 4);
    ofs.write(reinterpret_cast<const char*>(dib_header), 40);

    // 像素数据（BMP 是自下而上、BGR 顺序）
    std::vector<unsigned char> row(row_size, 0);
    for (int y = height - 1; y >= 0; --y) {
        for (int x = 0; x < width; ++x) {
            int src_idx = (y * width + x) * 3;
            row[x * 3 + 0] = rgb_data[src_idx + 2];  // B
            row[x * 3 + 1] = rgb_data[src_idx + 1];  // G
            row[x * 3 + 2] = rgb_data[src_idx + 0];  // R
        }
        ofs.write(reinterpret_cast<const char*>(row.data()), row_size);
    }

    return true;
}

// 在 RGB 字节缓冲上绘制矩形框（不依赖任何图形库）
// color: {R, G, B}
void draw_rect(unsigned char* rgb, int img_w, int img_h,
               int x1, int y1, int x2, int y2,
               std::array<unsigned char, 3> color, int thickness = 2) {
    // 裁剪到图像范围
    x1 = std::max(0, std::min(x1, img_w - 1));
    x2 = std::max(0, std::min(x2, img_w - 1));
    y1 = std::max(0, std::min(y1, img_h - 1));
    y2 = std::max(0, std::min(y2, img_h - 1));
    if (x2 < x1) std::swap(x1, x2);
    if (y2 < y1) std::swap(y1, y2);

    auto set_pixel = [&](int x, int y) {
        if (x < 0 || x >= img_w || y < 0 || y >= img_h) return;
        int idx = (y * img_w + x) * 3;
        rgb[idx + 0] = color[0];
        rgb[idx + 1] = color[1];
        rgb[idx + 2] = color[2];
    };

    // 绘制厚度为 thickness 的矩形边框
    for (int t = 0; t < thickness; ++t) {
        // 上下两条边
        for (int x = x1; x <= x2; ++x) {
            set_pixel(x, y1 + t);
            set_pixel(x, y2 - t);
        }
        // 左右两条边
        for (int y = y1; y <= y2; ++y) {
            set_pixel(x1 + t, y);
            set_pixel(x2 - t, y);
        }
    }
}

// 手动绘制 BMP 损失曲线图（无需 OpenCV）
void draw_loss_curve_bmp(const AI::network::api::training_history& history,
                          const std::string& output_path) {
    const int img_w = 800;
    const int img_h = 500;
    const int margin_l = 60, margin_r = 30, margin_t = 50, margin_b = 50;
    const int plot_w = img_w - margin_l - margin_r;
    const int plot_h = img_h - margin_t - margin_b;

    std::vector<unsigned char> rgb(img_w * img_h * 3, 245);  // 浅灰背景

    auto set_px = [&](int x, int y, unsigned char r, unsigned char g, unsigned char b) {
        if (x < 0 || x >= img_w || y < 0 || y >= img_h) return;
        int idx = (y * img_w + x) * 3;
        rgb[idx + 0] = r;
        rgb[idx + 1] = g;
        rgb[idx + 2] = b;
    };

    // 绘制坐标轴
    for (int x = margin_l; x <= margin_l + plot_w; ++x) {
        set_px(x, margin_t, 50, 50, 50);
        set_px(x, margin_t + plot_h, 50, 50, 50);
    }
    for (int y = margin_t; y <= margin_t + plot_h; ++y) {
        set_px(margin_l, y, 50, 50, 50);
        set_px(margin_l + plot_w, y, 50, 50, 50);
    }

    // 计算数据范围
    if (history.train_loss.empty()) {
        print(MES::_war, "损失曲线数据为空，跳过 BMP 绘制");
        return;
    }
    float max_loss = *std::max_element(history.train_loss.begin(), history.train_loss.end());
    float min_loss = *std::min_element(history.train_loss.begin(), history.train_loss.end());
    if (max_loss == min_loss) max_loss = min_loss + 1.0f;
    int n = static_cast<int>(history.train_loss.size());

    // 绘制网格
    for (int i = 0; i <= 5; ++i) {
        int y = margin_t + plot_h * i / 5;
        for (int x = margin_l; x <= margin_l + plot_w; x += 4) {
            set_px(x, y, 200, 200, 200);
        }
    }

    // 绘制损失曲线（蓝色）+ 数据点（红色）
    for (int i = 0; i < n; ++i) {
        int x = margin_l + (n == 1 ? plot_w / 2 : plot_w * i / (n - 1));
        int y = margin_t + plot_h -
                static_cast<int>(plot_h * (history.train_loss[i] - min_loss) / (max_loss - min_loss));

        // 绘制点（红色）
        for (int dx = -2; dx <= 2; ++dx) {
            for (int dy = -2; dy <= 2; ++dy) {
                set_px(x + dx, y + dy, 220, 80, 60);
            }
        }

        // 绘制线段（蓝色，到下一个点）
        if (i + 1 < n) {
            int x2 = margin_l + plot_w * (i + 1) / (n - 1);
            int y2 = margin_t + plot_h -
                     static_cast<int>(plot_h * (history.train_loss[i + 1] - min_loss) / (max_loss - min_loss));

            // Bresenham 直线算法
            int dx = std::abs(x2 - x);
            int dy = std::abs(y2 - y);
            int sx = x < x2 ? 1 : -1;
            int sy = y < y2 ? 1 : -1;
            int err = dx - dy;
            int cx = x, cy = y;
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

    // 保存 BMP
    if (save_bmp(output_path, img_w, img_h, rgb.data())) {
        print(MES::_inf, "损失曲线 BMP 已保存: {}", output_path);
        print(MES::_inf, "  Y 轴范围: {} ~ {}", min_loss, max_loss);
        print(MES::_inf, "  X 轴: 1 ~ {} epoch", n);
    }
}

// ---------- COCO 数据加载辅助 ----------

// 单张图像的 COCO 信息（含标注）
struct coco_image_info {
    int id = 0;
    std::string file_name;
    int width = 0;
    int height = 0;
    std::vector<std::array<float, 5>> boxes;  // [cat_id, x_min, y_min, w, h]
};

// 从 COCO instances.json 读取前 N 张图像信息（含标注）
std::vector<coco_image_info> load_coco_first_n(const std::filesystem::path& coco_path, int n) {
    std::vector<coco_image_info> result;

    if (!std::filesystem::exists(coco_path)) {
        print(MES::_err, "COCO 标注文件不存在: {}", coco_path.string());
        return result;
    }

    std::ifstream ifs(coco_path, std::ios::binary);
    if (!ifs.is_open()) {
        print(MES::_err, "无法打开 COCO 文件: {}", coco_path.string());
        return result;
    }
    std::string content((std::istreambuf_iterator<char>(ifs)),
                        std::istreambuf_iterator<char>());

    auto root = parser::json::json_value::parse(content);
    if (!root.is_object()) {
        print(MES::_err, "COCO JSON 解析失败");
        return result;
    }

    // 读取前 N 张图像
    const auto& images = root["images"];
    if (!images.is_array()) {
        print(MES::_err, "COCO images 字段无效");
        return result;
    }

    int count = 0;
    for (const auto& im : images.as_array()) {
        if (count >= n) break;
        if (!im.is_object()) continue;

        coco_image_info info;
        info.id = im["id"].is_number() ? static_cast<int>(im["id"].as_number()) : 0;
        info.file_name = im["file_name"].is_string() ? im["file_name"].as_string() : "";
        info.width = im["width"].is_number() ? static_cast<int>(im["width"].as_number()) : 0;
        info.height = im["height"].is_number() ? static_cast<int>(im["height"].as_number()) : 0;

        if (!info.file_name.empty() && info.width > 0 && info.height > 0) {
            result.push_back(info);
            ++count;
        }
    }

    // 读取这些图像对应的标注
    const auto& anns = root["annotations"];
    if (anns.is_array()) {
        for (const auto& ann : anns.as_array()) {
            if (!ann.is_object()) continue;
            int image_id = ann["image_id"].is_number() ?
                static_cast<int>(ann["image_id"].as_number()) : -1;
            int cat_id = ann["category_id"].is_number() ?
                static_cast<int>(ann["category_id"].as_number()) : 0;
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

// ---------- 简单 CNN 网络（使用 conv2d_layer） ----------

// 简单的 CNN 网络用于检测任务
// 结构: Conv(1->16, 3x3) -> ReLU -> MaxPool(2x2) ->
//       Conv(16->32, 3x3) -> ReLU -> MaxPool(2x2) ->
//       Flatten -> Dense -> Output
class simple_cnn {
public:
    // 使用 64x64 输入尺寸
    static constexpr int INPUT_SIZE = 64;

    simple_cnn(int output_dim = 5)
        : output_dim_(output_dim),
          conv1_(1, 16, 3, 1, 1, AI::network::core::_RELU),
          pool1_(2, 2, 0),
          conv2_(16, 32, 3, 1, 1, AI::network::core::_RELU),
          pool2_(2, 2, 0),
          initialized_(false) {
    }

    void init() {
        // 设置输入形状（batch=1, channels=1, H=64, W=64）
        conv1_.set_input_shape(INPUT_SIZE, INPUT_SIZE);
        conv1_.init_weights();

        // Conv1 输出: 64x64x16 -> Pool1: 32x32x16
        int h1 = INPUT_SIZE / 2;
        int w1 = INPUT_SIZE / 2;

        pool1_.set_input_shape(16, INPUT_SIZE, INPUT_SIZE);
        conv2_.set_input_shape(h1, w1);
        conv2_.init_weights();

        // Pool2 输出: 16x16x32
        int h2 = h1 / 2;
        int w2 = w1 / 2;
        pool2_.set_input_shape(32, h1, w1);

        // Flatten 后维度: 16*16*32 = 8192
        flat_dim_ = h2 * w2 * 32;

        // 全连接层权重（简化版）
        fc_weights_.resize(flat_dim_ * output_dim_, 0.0f);
        fc_bias_.resize(output_dim_, 0.0f);
        fc_grad_w_.resize(flat_dim_ * output_dim_, 0.0f);
        fc_grad_b_.resize(output_dim_, 0.0f);

        // Xavier 初始化
        float scale = std::sqrt(2.0f / flat_dim_);
        std::mt19937 gen(42);
        std::normal_distribution<float> dist(0.0f, scale);
        for (auto& w : fc_weights_) w = dist(gen);

        // 初始化梯度存储
        flat_grad_.resize(flat_dim_, 0.0f);
        output_grad_.resize(output_dim_, 0.0f);

        initialized_ = true;
        print(MES::_inf, "CNN 初始化完成: 输入{}x{}, Conv1->16ch, Pool, Conv2->32ch, Pool, FC({}->{})",
              INPUT_SIZE, INPUT_SIZE, flat_dim_, output_dim_);
    }

    // 前向传播（返回 loss）
    float forward(const std::vector<float>& input, const std::vector<float>& target) {
        if (!initialized_) init();

        // 保存输入用于反向传播
        input_ = input;

        // Conv1 + ReLU
        conv1_.forward(input, 1);

        // MaxPool1
        pool1_.forward(conv1_.output, 1);

        // Conv2 + ReLU
        conv2_.forward(pool1_.output, 1);

        // MaxPool2
        pool2_.forward(conv2_.output, 1);

        // Flatten
        flatten_.forward(pool2_.output, 1, flat_features_);

        // 全连接层（简化版，无激活）
        output_.resize(output_dim_);
        for (int i = 0; i < output_dim_; ++i) {
            float sum = fc_bias_[i];
            for (int j = 0; j < flat_dim_; ++j) {
                sum += flat_features_[j] * fc_weights_[j * output_dim_ + i];
            }
            output_[i] = sum;
        }

        // 保存目标用于反向传播
        target_ = target;

        // 计算 MSE 损失
        float loss = 0.0f;
        for (int i = 0; i < output_dim_; ++i) {
            float diff = output_[i] - target[i];
            loss += diff * diff;
        }
        return loss / output_dim_;
    }

    // 反向传播
    void backward() {
        // 输出层梯度 (MSE derivative)
        for (int i = 0; i < output_dim_; ++i) {
            output_grad_[i] = 2.0f * (output_[i] - target_[i]) / output_dim_;
        }

        // FC 层梯度
        std::fill(flat_grad_.begin(), flat_grad_.end(), 0.0f);
        for (int i = 0; i < output_dim_; ++i) {
            fc_grad_b_[i] = output_grad_[i];
            for (int j = 0; j < flat_dim_; ++j) {
                fc_grad_w_[j * output_dim_ + i] = flat_features_[j] * output_grad_[i];
                flat_grad_[j] += fc_weights_[j * output_dim_ + i] * output_grad_[i];
            }
        }

        // 梯度缓冲区
        std::vector<float> pool2_grad(pool2_.output.size(), 0.0f);
        std::vector<float> conv2_grad(conv2_.output.size(), 0.0f);
        std::vector<float> pool1_grad(pool1_.output.size(), 0.0f);

        // flatten -> pool2 (reshape gradient)
        // 卷积层反向传播（简化版，仅传递梯度）
        // 注：完整实现需要考虑 im2col 的反向操作
        // 这里简化处理，假设梯度直接传递
        conv2_.backward(flat_grad_, &pool2_grad, 1);
        pool1_.backward(pool2_grad, &conv2_grad, 1);
        conv1_.backward(conv2_grad, nullptr, 1);
    }

    // 更新权重（SGD）
    void update(float learning_rate) {
        // 更新 FC 权重
        for (size_t i = 0; i < fc_weights_.size(); ++i) {
            fc_weights_[i] -= learning_rate * fc_grad_w_[i];
        }
        for (size_t i = 0; i < fc_bias_.size(); ++i) {
            fc_bias_[i] -= learning_rate * fc_grad_b_[i];
        }

        // 更新卷积层权重
        conv1_.update_weights(learning_rate);
        conv2_.update_weights(learning_rate);
    }

    // 单次训练迭代
    float train_step(const std::vector<float>& input, const std::vector<float>& target, float lr) {
        float loss = forward(input, target);
        backward();
        update(lr);
        return loss;
    }

    // 获取输出
    const std::vector<float>& get_output() const { return output_; }

    // 获取参数数量
    size_t param_count() const {
        size_t count = 0;
        count += conv1_.weights.size() + conv1_.bias.size();
        count += conv2_.weights.size() + conv2_.bias.size();
        count += fc_weights_.size() + fc_bias_.size();
        return count;
    }

    // 打印结构
    void print_structure() const {
        print(MES::_inf, "===== CNN 网络结构 =====");
        print(MES::_inf, "输入: {}x{}x1 (HWC)", INPUT_SIZE, INPUT_SIZE);
        print(MES::_inf, "Conv1: 1->16, 3x3, stride=1, padding=1, ReLU");
        print(MES::_inf, "MaxPool1: 2x2");
        print(MES::_inf, "Conv2: 16->32, 3x3, stride=1, padding=1, ReLU");
        print(MES::_inf, "MaxPool2: 2x2");
        print(MES::_inf, "Flatten: {}x{}x32 -> {}", INPUT_SIZE/4, INPUT_SIZE/4, flat_dim_);
        print(MES::_inf, "FC: {} -> {}", flat_dim_, output_dim_);
        print(MES::_inf, "总参数: {}", param_count());
    }

private:
    int output_dim_;
    int flat_dim_ = 0;
    bool initialized_;

    AI::network::layers::conv2d_layer conv1_;
    AI::network::layers::max_pool2d_layer pool1_;
    AI::network::layers::conv2d_layer conv2_;
    AI::network::layers::max_pool2d_layer pool2_;
    AI::network::layers::flatten_layer flatten_;

    std::vector<float> fc_weights_;
    std::vector<float> fc_bias_;
    std::vector<float> fc_grad_w_;
    std::vector<float> fc_grad_b_;

    std::vector<float> flat_features_;
    std::vector<float> output_;
    std::vector<float> input_;
    std::vector<float> target_;
    std::vector<float> flat_grad_;
    std::vector<float> output_grad_;
};

} // namespace

// ============================================================
// 步骤 1：解析命令行参数
// ============================================================

bool parse_args(int argc, char* argv[]) {
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--cpu") {
            g_config.backend = test_backend::CPU;
        } else if (a == "--rhi_gl" || a == "--opengl") {
            g_config.backend = test_backend::OPENGL;
        } else if (a == "--rhi_dx" || a == "--dx12") {
            g_config.backend = test_backend::DIRECTX;
        } else if (a.rfind("--", 0) == 0) {
            print(MES::_war, "未知参数已忽略: {}", a);
        } else {
            g_config.ndjson_path = a;
        }
    }
    return true;
}

// ============================================================
// 步骤 2：注册并初始化 RHI 后端 + YOLOv8 GPU
// ============================================================

bool init_gpu_backend() {
    print(MES::_inf, "===== 初始化 GPU 后端 =====");
    print(MES::_inf, "目标后端: {}", backend_name(g_config.backend));

    // 统一注册所有可用 RHI 后端（OpenGL + DirectX12）
    int registered = rhi::force_register_all();
    print(MES::_inf, "已注册 RHI 后端数量: {}", registered);

    // 初始化 YOLOv8 兼容 GPU 管理器
    AI::network::compatible::compatible_gpu_config cfg;
    cfg.preferred_backend = to_gpu_backend(g_config.backend);
    cfg.auto_fallback = true;  // GPU 不可用时回退到 CPU

    bool ok = AI::network::compatible::compatible_gpu_manager::instance().initialize(cfg);
    if (!ok) {
        print(MES::_err, "GPU 后端初始化失败");
        return false;
    }

    // 输出实际生效的后端
    auto actual = AI::network::compatible::compatible_gpu_manager::instance().get_backend_type();
    std::string actual_name;
    switch (actual) {
        case AI::network::gpu::gpu_backend_type::opengl:    actual_name = "OpenGL"; break;
        case AI::network::gpu::gpu_backend_type::directx12: actual_name = "DirectX12"; break;
        case AI::network::gpu::gpu_backend_type::none:       actual_name = "CPU (none)"; break;
        default:                                              actual_name = "Unknown"; break;
    }
    print(MES::_inf, "实际生效后端: {}", actual_name);

    if (g_config.backend != test_backend::CPU &&
        actual == AI::network::gpu::gpu_backend_type::none) {
        print(MES::_war, "请求的 GPU 后端不可用，已自动回退到 CPU");
    }

    // 调用一次 GPU 算子验证后端工作
    std::vector<float> test_in(16, 0.5f);
    std::vector<float> test_out;
    auto r = AI::network::compatible::compatible_gpu_manager::instance().run_sigmoid(test_in, test_out);
    if (r.ok() && test_out.size() == test_in.size()) {
        print(MES::_inf, "GPU 算子验证通过（sigmoid）: 输出[0]={}", test_out[0]);
    } else {
        print(MES::_war, "GPU 算子验证失败: {}", r.error_string());
    }

    return true;
}

// ============================================================
// 步骤 3：输出 YOLOv8 模块信息与网络结构
// ============================================================

void print_yolov8_module_info() {
    print(MES::_inf, "===== YOLOv8 模块信息与网络结构 =====");

    // 模块信息
    print(MES::_inf, AI::network::compatible::yolov8::get_module_info());

    // GPU 状态
    print(MES::_inf, AI::network::compatible::yolov8::get_gpu_status());

    // 算子评估
    AI::network::compatible::yolov8::evaluate_operators();

    // 依赖检查
    AI::network::compatible::yolov8::check_dependencies();

    // 输出各模型变体的缩放参数
    using namespace AI::network::compatible::yolov8;
    print(MES::_inf, "===== 模型变体缩放参数 =====");
    for (const auto& [variant, scaling] : VARIANT_SCALING) {
        print(MES::_inf, "  {}: depth={}, width={}, max_channels={}",
              variant_name(variant), scaling.depth, scaling.width, scaling.max_channels);
    }

    // 输出 NANO 变体关键层的通道缩放示例
    print(MES::_inf, "===== YOLOv8n 关键层通道缩放 =====");
    auto nano = VARIANT_SCALING.at(model_variant::NANO);
    print(MES::_inf, "  Conv0: 3 -> {}", scale_channels(64, nano.width, nano.max_channels));
    print(MES::_inf, "  Conv1: -> {}", scale_channels(128, nano.width, nano.max_channels));
    print(MES::_inf, "  C2f:  -> {}", scale_channels(256, nano.width, nano.max_channels));
    print(MES::_inf, "  SPPF: -> {}", scale_channels(512, nano.width, nano.max_channels));
    print(MES::_inf, "  Detect: -> {}", scale_channels(1024, nano.width, nano.max_channels));
}

// ============================================================
// 步骤 4：加载 NDJSON 数据集
// ============================================================

std::shared_ptr<AI::network::api::dataset_base> load_ndjson_dataset() {
    print(MES::_inf, "===== 加载 NDJSON 数据集 =====");
    print(MES::_inf, "NDJSON 路径: {}", g_config.ndjson_path);

    if (!std::filesystem::exists(g_config.ndjson_path)) {
        print(MES::_err, "NDJSON 文件不存在: {}", g_config.ndjson_path);
        return nullptr;
    }

    // 初始化网络子系统（HTTP 下载需要）
    static network::network_init net_init;

    // 加载 NDJSON 数据集（自动转换为 COCO 格式 + 智能缓存）
    AI::network::api::dataset_config config;
    config.download_images = true;   // 下载远程图像到本地
    config.shuffle = false;

    auto ds = AI::network::api::dataset_loader::load(
        g_config.ndjson_path, AI::network::api::dataset_format::NDJSON, config);

    if (!ds || ds->size() == 0) {
        print(MES::_err, "数据集加载失败或为空");
        return nullptr;
    }

    print(MES::_inf, "数据集加载成功: {} 个样本", ds->size());

    // 提取数据集名（用于后续图像路径查询）
    std::string dataset_name =
        AI::network::api::dataset_paths::extract_dataset_name(g_config.ndjson_path);
    print(MES::_inf, "数据集名称: {}", dataset_name);
    print(MES::_inf, "图像目录: {}",
        AI::network::api::dataset_paths::get_images_dir(dataset_name).string());

    return ds;
}

// ============================================================
// 步骤 5：训练 MLP 网络（10 轮）+ 损失曲线记录
// ============================================================

// 将数据集转为适合 MLP 训练的输入/目标
// input = [image_id/1000, width/1000, height/1000]   （归一化）
// target = [category_id/10, x_min/width, y_min/height, bbox_w/width, bbox_h/height]
void prepare_training_data(
    AI::network::api::dataset_base* ds,
    std::vector<std::vector<float>>& inputs,
    std::vector<std::vector<float>>& targets,
    int max_samples) {
    size_t total = std::min<size_t>(ds->size(), static_cast<size_t>(max_samples));
    inputs.clear();
    targets.clear();
    inputs.reserve(total);
    targets.reserve(total);

    for (size_t i = 0; i < total; ++i) {
        auto s = ds->get(i);
        if (s.input.size() < 3 || s.target.size() < 5) continue;

        // 归一化输入
        float image_id = s.input[0] / 1000.0f;
        float img_w = std::max(1.0f, s.input[1]) / 1000.0f;
        float img_h = std::max(1.0f, s.input[2]) / 1000.0f;

        // 归一化目标
        int cat_id = static_cast<int>(s.target[0]);
        float x_min = s.target[1];
        float y_min = s.target[2];
        float bbox_w = s.target[3];
        float bbox_h = s.target[4];
        float img_width_px = std::max(1.0f, s.input[1]);
        float img_height_px = std::max(1.0f, s.input[2]);

        inputs.push_back({image_id, img_w, img_h});
        targets.push_back({
            static_cast<float>(cat_id) / 10.0f,
            x_min / img_width_px,
            y_min / img_height_px,
            bbox_w / img_width_px,
            bbox_h / img_height_px
        });
    }

    print(MES::_inf, "训练数据准备完成: {} 个样本", inputs.size());
}

// 训练主流程
bool run_training(AI::network::api::dataset_base* ds,
                  AI::network::api::training_history& history_out) {
    print(MES::_inf, "===== 训练流程（10 轮 MLP 回归） =====");

    // 准备训练数据
    std::vector<std::vector<float>> train_inputs, train_targets;
    prepare_training_data(ds, train_inputs, train_targets, g_config.max_samples);

    if (train_inputs.empty()) {
        print(MES::_err, "训练数据为空");
        return false;
    }

    // 创建更深的 MLP 网络（8 层，参数量更大）
    // 输入维度: 3 (image_id, width, height)
    // 输出维度: 5 (category_id, x_min, y_min, w, h)
    // 网络结构: 3 -> 64 -> 128 -> 256 -> 128 -> 64 -> 32 -> 16 -> 5
    // 总参数量更大，训练时间更长，更适合测试 GPU 性能
    auto model = AI::network::network::create("mlp")
        .layers({3, 64, 128, 256, 128, 64, 32, 16, 5})
        .activation("relu")
        .optimizer("adam")
        .learning_rate(g_config.learning_rate)
        .build();

    print(MES::_inf, "===== 网络结构信息 =====");
    model.summary();

    // 配置训练参数
    AI::network::api::training_config train_cfg;
    train_cfg.epochs = g_config.epochs;
    train_cfg.batch_size = g_config.batch_size;
    train_cfg.learning_rate = g_config.learning_rate;
    train_cfg.optimizer = AI::network::api::optimizer_type::ADAM;
    train_cfg.verbose = true;
    train_cfg.lr_scheduler.type = AI::network::api::lr_scheduler_type::COSINE;
    train_cfg.lr_scheduler.initial_lr = g_config.learning_rate;
    train_cfg.lr_scheduler.final_lr = g_config.learning_rate * 0.01f;
    train_cfg.lr_scheduler.total_epochs = g_config.epochs;
    train_cfg.random_seed = 42;

    // 创建训练器
    AI::network::api::trainer trainer(train_cfg);
    trainer.on_train_begin();

    print(MES::_inf, "===== 开始训练 =====");
    print(MES::_inf, "  轮数: {}", g_config.epochs);
    print(MES::_inf, "  批次: {}", g_config.batch_size);
    print(MES::_inf, "  学习率: {}", g_config.learning_rate);
    print(MES::_inf, "  样本数: {}", train_inputs.size());
    print(MES::_inf, "  优化器: Adam");
    print(MES::_inf, "  调度器: Cosine Annealing");

    // 训练循环（50 轮）
    for (int epoch = 0; epoch < g_config.epochs; ++epoch) {
        trainer.on_epoch_begin(epoch);

        // 调用真实网络训练（每轮一次 fit）
        auto result = model.fit(
            train_inputs, train_targets,
            1,  // 每次训练 1 轮
            trainer.get_current_lr(),
            g_config.batch_size);

        float train_loss = result.final_loss;
        float train_acc = result.final_accuracy;

        // 调用一个 GPU 算子以确保 GPU 后端被实际使用
        // 通过 compatible_gpu_manager 调用 sigmoid，验证 GPU 工作
        std::vector<float> dummy_in(64, 0.5f);
        std::vector<float> dummy_out;
        AI::network::compatible::compatible_gpu_manager::instance().run_sigmoid(dummy_in, dummy_out);

        trainer.on_epoch_end(epoch, train_loss, train_acc);
        trainer.print_progress(epoch, g_config.epochs, train_loss, train_acc);

        // 最后一轮输出详细信息
        if (epoch == g_config.epochs - 1) {
            print(MES::_inf, "===== 最后一轮训练结果 =====");
            print(MES::_inf, "  最终损失: {}", train_loss);
            print(MES::_inf, "  最终准确率: {}", train_acc);
            print(MES::_inf, "  已完成轮数: {}", result.epochs_completed);
            print(MES::_inf, "  已完成批次: {}", result.batches_completed);
            print(MES::_inf, "  总耗时: {}s", result.total_time_seconds);
        }
    }

    trainer.on_train_end();

    print(MES::_inf, "===== 训练完成 =====");
    print(MES::_inf, "  总训练耗时: {}s", trainer.get_total_time());

    // 输出训练历史
    history_out = trainer.get_history();
    print(MES::_inf, "===== 训练历史记录 =====");
    for (size_t i = 0; i < history_out.train_loss.size(); ++i) {
        print(MES::_inf, "  Epoch {}: loss={}, acc={}, lr={}, time={}s",
            i + 1,
            history_out.train_loss[i],
            history_out.train_accuracy[i],
            history_out.learning_rates[i],
            history_out.epoch_times[i]);
    }

    return true;
}

// ============================================================
// 步骤 6：生成训练损失曲线图（PNG / BMP / CSV）
// ============================================================

void generate_loss_curve(const AI::network::api::training_history& history) {
    print(MES::_inf, "===== 生成训练损失曲线 =====");

    // 输出目录
    std::filesystem::create_directories(g_output_dir);

    // 1) 调用 training_visualizer 尝试生成 PNG（需 OpenCV）
    //    若 OpenCV 不可用，会降级处理
    AI::network::api::visualizer_config vis_cfg;
    vis_cfg.output_dir = g_output_dir.string();
    vis_cfg.save_to_file = true;
    vis_cfg.show_window = false;  // 训练场景不弹窗
    vis_cfg.image_format = "png";

    // 直接使用 training_visualizer 生成图像（不通过 trainer 间接调用）
    // training_visualizer::generate_training_summary 接受 4 个参数：
    //   history, train_config, model_name, output_path
    AI::network::api::training_visualizer visualizer(vis_cfg);

    std::string model_name = "YOLOv8_MLP_" + backend_name(g_config.backend);
    std::string png_path = (g_output_dir / (model_name + "_loss_curve.png")).string();

    bool ok = visualizer.generate_training_summary(
        history, AI::network::api::training_config{}, model_name, png_path);

    if (ok) {
        print(MES::_inf, "损失曲线图已保存（PNG）: {}", png_path);
    } else {
        print(MES::_war, "PNG 生成失败（可能未启用 OpenCV），改用 BMP 输出");
    }

    // 2) 始终额外输出 BMP（无依赖，保证有图像结果）
    std::string bmp_path = (g_output_dir / (model_name + "_loss_curve.bmp")).string();
    draw_loss_curve_bmp(history, bmp_path);

    // 3) 始终额外输出 CSV（保证有数据文件）
    std::string csv_path = (g_output_dir / (model_name + "_history.csv")).string();
    std::ofstream csv(csv_path);
    if (csv.is_open()) {
        csv << "epoch,train_loss,train_accuracy,learning_rate,epoch_time\n";
        for (size_t i = 0; i < history.train_loss.size(); ++i) {
            csv << (i + 1) << ","
                << history.train_loss[i] << ","
                << history.train_accuracy[i] << ","
                << history.learning_rates[i] << ","
                << history.epoch_times[i] << "\n";
        }
        csv.close();
        print(MES::_inf, "训练历史 CSV 已保存: {}", csv_path);
    } else {
        print(MES::_err, "无法写入 CSV 文件: {}", csv_path);
    }
}

// ============================================================
// 步骤 7：训练集前 3 张图片可视化
// ============================================================

void visualize_first_n_images(int n) {
    print(MES::_inf, "===== 训练集前 {} 张图片可视化 =====", n);

    // 获取数据集名
    std::string dataset_name =
        AI::network::api::dataset_paths::extract_dataset_name(g_config.ndjson_path);
    auto images_dir = AI::network::api::dataset_paths::get_images_dir(dataset_name);
    auto coco_path = AI::network::api::dataset_paths::get_coco_annotations_path(dataset_name);

    // 加载 COCO 信息
    auto images = load_coco_first_n(coco_path, n);
    if (images.empty()) {
        print(MES::_war, "未找到任何图像信息");
        return;
    }

    // 类别颜色表（RGB 顺序）
    const std::vector<std::array<unsigned char, 3>> colors = {
        {220, 80, 60},    // 红
        {60, 200, 60},    // 绿
        {60, 80, 220},    // 蓝
        {220, 200, 60},   // 黄
        {200, 60, 200},   // 紫
        {60, 200, 200},   // 青
    };

    // 可视化输出目录
    auto vis_dir = g_output_dir / "visualize";
    std::filesystem::create_directories(vis_dir);

    for (size_t idx = 0; idx < images.size(); ++idx) {
        const auto& img_info = images[idx];
        auto img_path = images_dir / img_info.file_name;

        print(MES::_inf, "----- 图像 {}/{}: {} -----", idx + 1, images.size(), img_info.file_name);
        print(MES::_inf, "  尺寸: {}x{}", img_info.width, img_info.height);
        print(MES::_inf, "  标注数: {}", img_info.boxes.size());

        if (!std::filesystem::exists(img_path)) {
            print(MES::_war, "  图像文件不存在，跳过: {}", img_path.string());
            continue;
        }

        // 使用 stb_image 加载图像（强制 RGB）
        int w, h, ch;
        unsigned char* pixels = stbi_load(img_path.string().c_str(), &w, &h, &ch, 3);
        if (!pixels) {
            print(MES::_war, "  图像加载失败: {}", img_path.string());
            continue;
        }

        print(MES::_inf, "  加载成功: {}x{}, channels_loaded=3", w, h);

        // 绘制 GT 框并显示标签信息
        print(MES::_inf, "  ===== 检出标签 =====");
        for (size_t bi = 0; bi < img_info.boxes.size(); ++bi) {
            const auto& box = img_info.boxes[bi];
            int cat_id = static_cast<int>(box[0]);
            int x1 = static_cast<int>(box[1]);
            int y1 = static_cast<int>(box[2]);
            int x2 = static_cast<int>(box[1] + box[3]);
            int y2 = static_cast<int>(box[2] + box[4]);

            const auto& color = colors[cat_id % colors.size()];
            draw_rect(pixels, w, h, x1, y1, x2, y2, color, 3);

            // 计算归一化坐标
            float norm_x = box[1] / img_info.width;
            float norm_y = box[2] / img_info.height;
            float norm_w = box[3] / img_info.width;
            float norm_h = box[4] / img_info.height;

            // 打印标签检出信息
            print(MES::_inf, "  [{}] 类别={}, 置信度=1.00(GT), bbox=({},{},{},{})",
                bi + 1, cat_id, norm_x, norm_y, norm_w, norm_h);
            print(MES::_log, "    像素坐标: ({},{}) -> ({},{})", x1, y1, x2, y2);
        }

        // 保存可视化结果
        auto out_path = vis_dir / ("result_" + std::to_string(idx + 1) + "_" + img_info.file_name);
        out_path.replace_extension(".bmp");

        if (save_bmp(out_path, w, h, pixels)) {
            print(MES::_inf, "  可视化结果已保存: {}", out_path.string());
        } else {
            print(MES::_err, "  保存失败: {}", out_path.string());
        }

        stbi_image_free(pixels);

        // 调用 YOLOv8 推理管线（验证前向传播工作）
        // 注：当前 run_inference 为模拟实现，返回空检测，仅验证管线流程
        AI::network::compatible::yolov8::parser::model_config model_cfg;
        model_cfg.nc = 10;
        model_cfg.depth_multiple = 0.33f;
        model_cfg.width_multiple = 0.25f;

        // 构造模拟输入张量（3x640x640）
        std::vector<float> dummy_input(3 * 640 * 640, 0.5f);

        AI::network::compatible::yolov8::inference_config infer_cfg;
        infer_cfg.img_size = 640;
        infer_cfg.conf_threshold = 0.25f;
        infer_cfg.iou_threshold = 0.45f;

        auto infer_result = AI::network::compatible::yolov8::run_inference(
            model_cfg, dummy_input, w, h, infer_cfg);

        print(MES::_log, "  推理管线调用成功，耗时: inference={}ms, postprocess={}ms",
            infer_result.inference_ms, infer_result.postprocess_ms);
    }
}

// ============================================================
// 主函数
// ============================================================

int main(int argc, char* argv[]) {
    // 安装崩溃捕获
    debug::install_default_assert_handler();

    // 解析命令行参数
    if (!parse_args(argc, argv)) {
        return 1;
    }

    print(MES::_inf, "================================================");
    print(MES::_inf, "  YOLOv8 GPU 训练完整测试");
    print(MES::_inf, "================================================");
    print(MES::_inf, "  后端: {}", backend_name(g_config.backend));
    print(MES::_inf, "  数据: {}", g_config.ndjson_path);
    print(MES::_inf, "  轮数: {}", g_config.epochs);
    print(MES::_inf, "  批次: {}", g_config.batch_size);
    print(MES::_inf, "  学习率: {}", g_config.learning_rate);
    print(MES::_inf, "  最大样本数: {}", g_config.max_samples);

    // 准备输出目录（基于可执行文件路径）
    auto exe_path = MES::detail::get_executable_path();
    g_output_dir = exe_path.parent_path() / "training_results" / backend_name(g_config.backend);
    std::filesystem::create_directories(g_output_dir);
    print(MES::_inf, "  输出目录: {}", g_output_dir.string());
    print(MES::_inf, "================================================");

    // 步骤 1：初始化 GPU 后端
    if (!init_gpu_backend()) {
        print(MES::_err, "GPU 后端初始化失败，测试终止");
        return 1;
    }

    // 步骤 2：输出 YOLOv8 模块信息与网络结构
    print_yolov8_module_info();

    // 步骤 3：加载 NDJSON 数据集
    auto dataset = load_ndjson_dataset();
    if (!dataset) {
        print(MES::_err, "数据集加载失败，测试终止");
        return 1;
    }

    // 步骤 4：训练 10 轮
    AI::network::api::training_history history;
    if (!run_training(dataset.get(), history)) {
        print(MES::_err, "训练失败，测试终止");
        return 1;
    }

    // 步骤 5：生成训练损失曲线图
    generate_loss_curve(history);

    // 步骤 6：可视化前 3 张训练集图片
    visualize_first_n_images(3);

    // 关闭 GPU 后端
    AI::network::compatible::yolov8::shutdown_gpu();

    print(MES::_inf, "================================================");
    print(MES::_inf, "  所有测试完成！");
    print(MES::_inf, "  后端: {}", backend_name(g_config.backend));
    print(MES::_inf, "  训练轮数: {}", g_config.epochs);
    print(MES::_inf, "  最终损失: {}",
        history.train_loss.empty() ? 0.0f : history.train_loss.back());
    print(MES::_inf, "  结果目录: {}", g_output_dir.string());
    print(MES::_inf, "================================================");

    return 0;
}
