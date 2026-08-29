// detect_dataset.h - 检测图像数据集（懒加载真实图像）
//
// 功能：
// - 读取 COCO 格式 instances.json（元数据）构建检测数据集
// - 流式/懒加载：构造时只解析标注元数据，get(index) 时才解码对应 jpg
// - 图像解码用 stb_image（实现宏在测试侧或单个源文件内定义一次），缩放到目标
//   尺寸后归一化，输出 [C,H,W]（NCHW）Tensor，与 conv2d 算子一致
// - target 为归一化边界框 [xc, yc, w, h]（中心 xywh，用于 MSE 回归过拟合）
// - 便捷工厂 create(ndjson_path)：经 ndjson_converter::load_or_convert 得到
//   COCO 路径与 images 目录（命中缓存则共享旧分支资源，不重新下载）
//
// 设计约束：
// - 全程 mylib::result，不抛异常
// - 支持 NCHW 布局（C 在最前）

#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

#include "mylib/result.hpp"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/data/ndjson_converter.h"

namespace AI::neural_network::data {

// 检测图像数据集
class DetectDataset : public Dataset {
public:
    // 归一化边界框（中心 xywh，0~1）
    struct Box {
        float xc = 0.0f;   // 中心 x
        float yc = 0.0f;   // 中心 y
        float w = 0.0f;    // 宽
        float h = 0.0f;    // 高
    };

    // 构造：coco_annotations_path 指向 instances.json，images_dir 为图像目录，
    // img_size 为目标输入边长（宽高相等，如 224）。解析失败时 images_ 为空（size()==0）。
    DetectDataset(const std::filesystem::path& coco_annotations_path,
                  const std::filesystem::path& images_dir,
                  size_t img_size = 224);

    // 便捷工厂：从 NDJSON 数据集路径构造。
    // 内部经 ndjson_converter::load_or_convert 得到 COCO 路径与 images 目录，
    // 若缓存命中则直接共享旧分支缓存（不会重新下载）。失败返回错误 result。
    static mylib::result<DetectDataset> create(
        const std::filesystem::path& ndjson_path,
        size_t img_size = 224,
        bool download_images = true);

    ~DetectDataset() override = default;

    // 样本数（= 图像数）
    size_t size() const override;
    // 取第 index 个样本：input 为 [3,img_size,img_size]，target 为 [1,4]（归一化框）
    mylib::result<Sample> get(size_t index) const override;

    // 目标输入边长
    size_t img_size() const { return img_size_; }

private:
    // 解析 instances.json，填充 images_ 元数据与归一化框
    mylib::result<void> load_annotations_(
        const std::filesystem::path& coco_annotations_path);

    // 图像内部条目：文件名 + 尺寸 + 归一化框
    struct ImageEntry {
        std::string file_name;
        int width = 0;    // 原图宽（像素）
        int height = 0;   // 原图高（像素）
        std::vector<Box> boxes;  // 归一化中心 xywh 框
    };

    std::vector<ImageEntry> images_;   // 元数据（不持有像素）
    std::filesystem::path images_dir_; // 图像目录
    size_t img_size_ = 224;            // 目标输入边长
};

} // namespace AI::neural_network::data