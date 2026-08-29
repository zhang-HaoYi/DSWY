// detect_dataset.cpp - 检测图像数据集实现（懒加载 + COCO 标注解析）
//
// 实现要点：
// - load_annotations_ 用 nlohmann::json 解析 COCO instances.json（仅元数据，不读像素）
// - get(index) 按需用 stb_image 解码 jpg → 双线性缩放 → 归一化 → 构造 [C,H,W]
// - stb_image 实现宏 STB_IMAGE_IMPLEMENTATION 不在本单元定义，只在测试/单个源文件
//   定义一次，避免与 ui_rhi::stb_impl.cpp 的实现重复链接冲突
// - target 为归一化中心框 [xc, yc, w, h]（1x4），供 MSE 回归过拟合

#include "AI/neural_network/data/detect_dataset.h"

#include <fstream>
#include <cmath>
#include <cstdint>
#include <nlohmann/json.hpp>

#include "stb_image.h"   // 仅声明 stbi_load/stbi_image_free（实现宏在别处定义一次）

namespace AI::neural_network::data {

namespace {

// 读整个文件为字符串（读取 instances.json）
mylib::result<std::string> read_text_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return mylib::result<std::string>::failure(
            mylib::error_code::io_error, "DetectDataset: 无法打开文件: " + path.string());
    }
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return mylib::result<std::string>::success(std::move(content));
}

// 双线性缩放 + 通道拆分为 NCHW + 归一化到 [0,1]，输出 [3,out_size,out_size]
// src: RGB 8bit 连续像素 [h][w][3]（stb 默认 bottom-left-first 顺序，此处仅需内容无关）
mylib::result<std::vector<float>> decode_and_preprocess(
    const std::filesystem::path& image_path, size_t out_size) {
    int w = 0, h = 0, ch = 0;
    unsigned char* src = stbi_load(image_path.string().c_str(), &w, &h, &ch, 3);
    if (!src || w <= 0 || h <= 0 || out_size < 1) {
        if (src) stbi_image_free(src);
        return mylib::result<std::vector<float>>::failure(
            mylib::error_code::io_error,
            "DetectDataset: 图像解码失败: " + image_path.string());
    }

    const size_t S = out_size;
    std::vector<float> out(3u * S * S, 0.0f);

    // 缩放比例（映射目标格子到源像素连续坐标）
    // 当 S==1 时取中心像素，避免除零
    const float sx = (S > 1) ? static_cast<float>(w - 1) / static_cast<float>(S - 1) : 0.0f;
    const float sy = (S > 1) ? static_cast<float>(h - 1) / static_cast<float>(S - 1) : 0.0f;

    for (size_t y = 0; y < S; ++y) {
        for (size_t x = 0; x < S; ++x) {
            float fx = (S > 1) ? static_cast<float>(x) * sx : 0.0f;
            float fy = (S > 1) ? static_cast<float>(y) * sy : 0.0f;
            int x0 = static_cast<int>(std::floor(fx));
            int y0 = static_cast<int>(std::floor(fy));
            int x1 = (x0 + 1 < w) ? x0 + 1 : x0;
            int y1 = (y0 + 1 < h) ? y0 + 1 : y0;
            float tx = fx - static_cast<float>(x0);
            float ty = fy - static_cast<float>(y0);

            // 三通道分别做双线性插值，并写入 NCHW 布局 [c][y][x]
            for (int c = 0; c < 3; ++c) {
                float v00 = static_cast<float>(src[(static_cast<size_t>(y0) * w + x0) * 3 + c]);
                float v10 = static_cast<float>(src[(static_cast<size_t>(y0) * w + x1) * 3 + c]);
                float v01 = static_cast<float>(src[(static_cast<size_t>(y1) * w + x0) * 3 + c]);
                float v11 = static_cast<float>(src[(static_cast<size_t>(y1) * w + x1) * 3 + c]);
                float top = v00 + (v10 - v00) * tx;
                float bot = v01 + (v11 - v01) * tx;
                float val = top + (bot - top) * ty;
                out[(static_cast<size_t>(c) * S + y) * S + x] = val / 255.0f;
            }
        }
    }

    stbi_image_free(src);
    return mylib::result<std::vector<float>>::success(std::move(out));
}

} // namespace

mylib::result<DetectDataset> DetectDataset::create(
    const std::filesystem::path& ndjson_path,
    size_t img_size,
    bool download_images) {
    // 经 ndjson_converter 加载/转换：缓存命中则共享旧分支缓存，不重新下载
    auto coco_res = ndjson_converter::load_or_convert(ndjson_path, download_images);
    if (!coco_res.ok()) {
        return mylib::result<DetectDataset>::failure(
            mylib::error_code::io_error,
            "DetectDataset::create: " + coco_res.error_string());
    }

    const std::string dataset_name = ndjson_converter::extract_dataset_name(ndjson_path);
    DetectDataset ds(coco_res.value(), ndjson_converter::get_images_dir(dataset_name), img_size);
    if (ds.size() == 0) {
        return mylib::result<DetectDataset>::failure(
            mylib::error_code::parse_error,
            "DetectDataset::create: COCO annotations 解析为空/失败");
    }
    return mylib::result<DetectDataset>::success(std::move(ds));
}

DetectDataset::DetectDataset(const std::filesystem::path& coco_annotations_path,
                             const std::filesystem::path& images_dir,
                             size_t img_size)
    : images_dir_(images_dir), img_size_(img_size) {
    // 构造仅解析元数据；失败时 images_ 为空（size()==0 作为失败标记）
    auto lr = load_annotations_(coco_annotations_path);
    if (!lr.ok()) {
        images_.clear();
    }
}

size_t DetectDataset::size() const {
    return images_.size();
}

mylib::result<Sample> DetectDataset::get(size_t index) const {
    if (index >= images_.size()) {
        return mylib::result<Sample>::failure(
            mylib::error_code::out_of_range, "DetectDataset: 索引越界");
    }

    const ImageEntry& img = images_[index];

    // 按需解码 + 缩放 + 归一化 → [C,H,W]
    auto feat_res = decode_and_preprocess(images_dir_ / img.file_name, img_size_);
    if (!feat_res.ok()) {
        return mylib::result<Sample>::failure(feat_res.error(), feat_res.message());
    }

    Sample sample;
    sample.input = Tensor({3, img_size_, img_size_}, std::move(feat_res.value()));

    // target：归一化中心框 [xc, yc, w, h]（取第一个框；无框则填 0）
    std::vector<float> tgt(4, 0.0f);
    if (!img.boxes.empty()) {
        const Box& b = img.boxes.front();
        tgt[0] = b.xc;
        tgt[1] = b.yc;
        tgt[2] = b.w;
        tgt[3] = b.h;
    }
    sample.target = Tensor({1, 4}, tgt);
    return mylib::result<Sample>::success(std::move(sample));
}

mylib::result<void> DetectDataset::load_annotations_(
    const std::filesystem::path& coco_annotations_path) {
    images_.clear();

    auto txt_res = read_text_file(coco_annotations_path);
    if (!txt_res.ok()) {
        return mylib::result<void>::failure(txt_res.error(), txt_res.message());
    }

    nlohmann::json root;
    try {
        root = nlohmann::json::parse(txt_res.value());
    } catch (const std::exception& e) {
        return mylib::result<void>::failure(
            mylib::error_code::parse_error,
            std::string("DetectDataset: COCO JSON 解析失败: ") + e.what());
    }

    // 先读 images 段（id -> 条目索引），预留给分量
    if (!root.contains("images") || !root["images"].is_array()) {
        return mylib::result<void>::failure(
            mylib::error_code::parse_error, "DetectDataset: COCO 缺少 images 数组");
    }

    // 按 images 数组顺序建立条目，并用 id -> index 建立映射
    std::vector<std::pair<int, size_t>> id_to_index;
    for (const auto& im : root["images"]) {
        if (!im.is_object()) continue;
        ImageEntry e;
        e.file_name = im.value("file_name", std::string());
        e.width = im.value("width", 0);
        e.height = im.value("height", 0);
        if (e.file_name.empty() || e.width <= 0 || e.height <= 0) continue;

        id_to_index.emplace_back(im.value("id", 0), images_.size());
        images_.push_back(std::move(e));
    }

    // 读 annotations，把像素框转成归一化中心框并挂到对应条目
    if (root.contains("annotations") && root["annotations"].is_array()) {
        for (const auto& ann : root["annotations"]) {
            if (!ann.is_object()) continue;
            int image_id = ann.value("image_id", -1);
            // 定位条目
            auto it = std::find_if(id_to_index.begin(), id_to_index.end(),
                                   [&](const auto& p) { return p.first == image_id; });
            if (it == id_to_index.end()) continue;

            ImageEntry& e = images_[it->second];
            if (!ann.contains("bbox") || !ann["bbox"].is_array() ||
                ann["bbox"].size() < 4) {
                continue;
            }
            float x = ann["bbox"][0].get<float>();
            float y = ann["bbox"][1].get<float>();
            float w = ann["bbox"][2].get<float>();
            float h = ann["bbox"][3].get<float>();
            if (w <= 0.0f || h <= 0.0f) continue;

            Box b;
            b.xc = (x + w / 2.0f) / static_cast<float>(e.width);
            b.yc = (y + h / 2.0f) / static_cast<float>(e.height);
            b.w = w / static_cast<float>(e.width);
            b.h = h / static_cast<float>(e.height);
            e.boxes.push_back(b);
        }
    }

    return mylib::result<void>::success();
}

} // namespace AI::neural_network::data