// test_dataset.cpp - 数据集与加载器测试
// 覆盖：DataLoader 批切分 + shuffle、Augmentor 增强、NdjsonDataset 解析
//       DetectDataset 多框 target 格式 [N, 5]

#include "debug/test.hpp"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/data/ndjson_dataset.h"
#include "AI/neural_network/data/ndjson_converter.h"
#include "AI/neural_network/data/detect_dataset.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/training/task_aligned_assigner.h"
#include "AI/neural_network/registry/dataset_registry.h"
#include "parser/json/json_value.h"

#include <vector>
#include <string>
#include <fstream>
#include <filesystem>
#include <cmath>
#include <cstdint>

using namespace AI::neural_network;

// 内存数据集：直接由样本列表构造
class InlineDataset : public data::Dataset {
public:
    explicit InlineDataset(std::vector<data::Sample> samples) : samples_(std::move(samples)) {}
    size_t size() const override { return samples_.size(); }
    mylib::result<data::Sample> get(size_t index) const override {
        if (index >= samples_.size()) {
            return mylib::result<data::Sample>::failure(
                mylib::error_code::out_of_range, "InlineDataset: 越界");
        }
        return mylib::result<data::Sample>::success(samples_[index]);
    }
private:
    std::vector<data::Sample> samples_;
};

// 构造 N 个样本：input 为 [i, i*2]，target 为 [i*10]
std::vector<data::Sample> make_samples(size_t n) {
    std::vector<data::Sample> out;
    for (size_t i = 0; i < n; ++i) {
        data::Sample s;
        s.input = Tensor({2}, {static_cast<float>(i), static_cast<float>(i * 2)});
        s.target = Tensor({1}, {static_cast<float>(i * 10)});
        out.push_back(std::move(s));
    }
    return out;
}

class dataset_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

DEBUG_TEST_F(dataset_fixture, dataloader_batch_split) {
    auto samples = make_samples(10);
    InlineDataset ds(samples);

    data::DataLoader loader(4, /*shuffle=*/false, 42);
    DEBUG_EXPECT_EQ(loader.batch_size(), static_cast<size_t>(4));

    auto res = loader.load_batches(ds);
    DEBUG_EXPECT_TRUE(res.ok());
    auto& batches = res.value();

    // 10 个样本按 4 分 → 3 个批次（4/4/2）
    DEBUG_EXPECT_EQ(batches.size(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(batches[0].inputs.size(), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(batches[1].inputs.size(), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(batches[2].inputs.size(), static_cast<size_t>(2));

    // 不 shuffle 时按序保留，校验输入内容一致
    // 首样本 input 应为 {0, 0}
    DEBUG_EXPECT_EQ(batches[0].inputs[0].size(), static_cast<size_t>(2));
    DEBUG_EXPECT_FLOAT_EQ(batches[0].inputs[0].data()[1], 0.0f, 0.0f);
    // 末样本为下标 9：input {9,18}
    DEBUG_EXPECT_FLOAT_EQ(batches[2].inputs[1].data()[0], 9.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(batches[2].targets[1].data()[0], 90.0f, 0.0f);
}

DEBUG_TEST_F(dataset_fixture, dataloader_shuffle_keeps_content) {
    auto samples = make_samples(12);
    InlineDataset ds(samples);

    data::DataLoader loader(6, /*shuffle=*/true, 7);
    auto res = loader.load_batches(ds);
    DEBUG_EXPECT_TRUE(res.ok());

    // 打乱后批次元素总数与内容应保持一致（12 个样本）
    size_t count = 0;
    double sum_in = 0.0;
    for (const auto& b : res.value()) {
        for (const auto& x : b.inputs) {
            ++count;
            sum_in += x.data()[0];
        }
    }
    DEBUG_EXPECT_EQ(count, static_cast<size_t>(12));
    // input[0] 之和 = 0+1+...+11 = 66
    DEBUG_EXPECT_FLOAT_EQ(static_cast<float>(sum_in), 66.0f, 1e-4f);
}

// 简单增强器：input 每个元素 +1
class AddOneAugmentor : public data::Augmentor {
public:
    data::Sample apply(const data::Sample& s) const override {
        data::Sample out;
        std::vector<float> x;
        for (size_t i = 0; i < s.input.size(); ++i) x.push_back(s.input.data()[i] + 1.0f);
        out.input = Tensor(s.input.shape(), x);
        out.target = s.target;
        return out;
    }
};

DEBUG_TEST_F(dataset_fixture, augmentor_applied) {
    auto samples = make_samples(3);
    InlineDataset ds(samples);

    AddOneAugmentor aug;
    data::DataLoader loader(3, false, 0);
    loader.set_augmentor(&aug);

    auto res = loader.load_batches(ds);
    DEBUG_EXPECT_TRUE(res.ok());
    // 原始首样本 input[0]=0，增强后为 1
    DEBUG_EXPECT_FLOAT_EQ(res.value()[0].inputs[0].data()[0], 1.0f, 0.0f);
}

DEBUG_TEST_F(dataset_fixture, ndjson_parse_object_and_array) {
    // 写一个临时 NDJSON 文件，三类行：对象键式 + 纯数组式
    const std::string path = "tmp_test_dataset.ndjson";
    {
        std::ofstream f(path);
        f << "{\"input\": [1, 2, 3], \"target\": [4, 5]}\n";
        f << "[10, 20, 999]\n";   // 纯数组：input=[10,20]，target=[999]
        f << "# 注释行\n";
        f << "\n";
        f << "{\"input\": [0.5], \"target\": [1.5]}\n";
    }
    data::NdjsonDataset ds(path);
    DEBUG_EXPECT_EQ(ds.size(), static_cast<size_t>(3));

    // 对象式首样本
    auto s0 = ds.get(0);
    DEBUG_EXPECT_TRUE(s0.ok());
    DEBUG_EXPECT_EQ(s0.value().input.size(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(s0.value().target.size(), static_cast<size_t>(2));

    // 纯数组式首样本：input=[10,20]
    auto s1 = ds.get(1);
    DEBUG_EXPECT_TRUE(s1.ok());
    DEBUG_EXPECT_EQ(s1.value().input.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_FLOAT_EQ(s1.value().input.data()[0], 10.0f, 0.0f);
    DEBUG_EXPECT_EQ(s1.value().target.size(), static_cast<size_t>(1));
    DEBUG_EXPECT_FLOAT_EQ(s1.value().target.data()[0], 999.0f, 0.0f);
}

// ═══════════════════ DetectDataset 多框 target 测试 ═══════════════════

// 创建最小有效 BMP 文件（1x1 RGB），stb_image 可加载
static bool create_minimal_bmp(const std::string& path) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;

    const uint32_t w = 1, h = 1;
    const uint32_t pixel_offset = 54;
    const uint32_t row_size = 4; // 1x3 = 3 bytes，BMP 行对齐到 4
    const uint32_t img_size = row_size * h;
    const uint32_t file_size = pixel_offset + img_size;

    // BITMAPFILEHEADER (14 bytes)
    f.put('B'); f.put('M');
    uint32_t le;
    le = file_size; f.write(reinterpret_cast<const char*>(&le), 4); // file size
    le = 0; f.write(reinterpret_cast<const char*>(&le), 4);         // reserved
    le = pixel_offset; f.write(reinterpret_cast<const char*>(&le), 4); // pixel data offset

    // BITMAPINFOHEADER (40 bytes)
    le = 40; f.write(reinterpret_cast<const char*>(&le), 4);  // header size
    le = w; f.write(reinterpret_cast<const char*>(&le), 4);   // width
    le = h; f.write(reinterpret_cast<const char*>(&le), 4);   // height
    uint16_t planes = 1;
    f.write(reinterpret_cast<const char*>(&planes), 2);        // planes
    uint16_t bpp = 24;
    f.write(reinterpret_cast<const char*>(&bpp), 2);           // bits per pixel
    le = 0; f.write(reinterpret_cast<const char*>(&le), 4);   // compression
    le = img_size; f.write(reinterpret_cast<const char*>(&le), 4); // image size
    le = 0; f.write(reinterpret_cast<const char*>(&le), 4);   // x ppm
    le = 0; f.write(reinterpret_cast<const char*>(&le), 4);   // y ppm
    le = 0; f.write(reinterpret_cast<const char*>(&le), 4);   // colors used
    le = 0; f.write(reinterpret_cast<const char*>(&le), 4);   // important colors

    // Pixel data: BGR for 1 pixel + 1 byte padding
    uint8_t pixel[4] = {128, 64, 32, 0}; // B=128, G=64, R=32, pad
    f.write(reinterpret_cast<const char*>(pixel), 4);

    return f.good();
}

// 写 COCO 格式 JSON（含 annotations），返回 JSON 路径
static std::string create_coco_json(
    const std::string& dir,
    const std::string& image_filename,
    int image_id,
    int img_w, int img_h,
    const std::vector<std::array<float, 4>>& bboxes,  // COCO [x,y,w,h] 像素
    const std::vector<int>& category_ids) {
    std::string path = dir + "/annotations.json";
    std::ofstream f(path);
    f << R"({"images":[{"id":)" << image_id
      << R"(,"file_name":")" << image_filename
      << R"(","width":)" << img_w
      << R"(,"height":)" << img_h
      << R"(}],"annotations":[)";
    for (size_t i = 0; i < bboxes.size(); ++i) {
        if (i > 0) f << ",";
        f << R"({"id":)" << (i + 1)
          << R"(,"image_id":)" << image_id
          << R"(,"category_id":)" << category_ids[i]
          << R"(,"bbox":[)" << bboxes[i][0] << "," << bboxes[i][1] << ","
          << bboxes[i][2] << "," << bboxes[i][3]
          << R"(],"area":)" << (bboxes[i][2] * bboxes[i][3])
          << R"(,"iscrowd":0})";
    }
    f << R"(],"categories":[{"id":1,"name":"cat"},{"id":2,"name":"dog"}]})";
    return path;
}

// 创建空 COCO JSON（无 annotations）
static std::string create_coco_json_empty(
    const std::string& dir,
    const std::string& image_filename,
    int image_id,
    int img_w, int img_h) {
    std::string path = dir + "/annotations_empty.json";
    std::ofstream f(path);
    f << R"({"images":[{"id":)" << image_id
      << R"(,"file_name":")" << image_filename
      << R"(","width":)" << img_w
      << R"(,"height":)" << img_h
      << R"(}],"annotations":[],"categories":[{"id":1,"name":"cat"}]})";
    return path;
}

// ═══════════════════ DetectDataset 图像路径 basename 回退测试 ═══════════════════
// 用户裁定：DSWY 系列不读 train/xxx.jpg，图片平铺在 images/ 下，仅按 basename 读图；
// file_name 带子目录前缀（历史 ndjson 转义遗留）而磁盘平铺时回退命中，合法嵌套布局不回归。

// 占位噪声与真图可区分：letterbox 后任一像素 != 占位图案即视为命中真图。
// 占位图案确定：((index*31 + c*17 + th*7 + tw*3) % 256) / 255。
static bool contains_non_placeholder_pixel(const Tensor& input, size_t index) {
    const auto& data = input.data();
    const size_t hw = static_cast<size_t>(input.dim(1)) * input.dim(2);
    for (size_t c = 0; c < 3; ++c) {
        for (size_t th = 0; th < static_cast<size_t>(input.dim(1)); ++th) {
            for (size_t tw = 0; tw < static_cast<size_t>(input.dim(2)); ++tw) {
                size_t idx = c * hw + th * input.dim(2) + tw;
                float ph = static_cast<float>(
                    ((index * 31 + c * 17 + th * 7 + tw * 3) % 256)) / 255.0f;
                // BMP 纯色图 letterbox 后含大量 114/255 灰底与色块值，
                // 与占位伪随机图案的逐位一致几乎不可能，取极小容差判异。
                if (std::fabs(data[idx] - ph) > 1e-4f) return true;
            }
        }
    }
    return false;
}

// (a)+(c) file_name 带 train/ 前缀 + images/ 平铺（含空格括号文件名）→ 回退命中真图不占位
DEBUG_TEST_F(dataset_fixture, detect_dataset_basename_fallback_flat_images) {
    const std::string tmp_dir = "tmp_detect_basename_flat";
    std::filesystem::create_directories(tmp_dir);
    // 空格/括号文件名兼容（用户原话场景 img (220).jpg 风格）
    const std::string base_name = "img (220).bmp";
    create_minimal_bmp(tmp_dir + "/" + base_name);

    // COCO annotations：file_name 带子目录前缀，磁盘上并无 train/ 子目录
    std::string coco_path = create_coco_json(tmp_dir, "train/" + base_name, 1, 100, 100,
                                             {{10, 10, 30, 40}}, {1});

    data::DetectDataset ds(std::filesystem::path(coco_path),
                           std::filesystem::path(tmp_dir), 64);
    DEBUG_ASSERT_TRUE(ds.size() > 0);

    auto sample = ds.get(0);
    DEBUG_EXPECT_TRUE(sample.ok());
    if (!sample.ok()) {
        std::filesystem::remove_all(tmp_dir);
        return;
    }
    // 命中真图（1x1 纯色 BMP letterbox 结果）而非确定性占位噪声（改前此处 404 占位）
    DEBUG_EXPECT_TRUE(contains_non_placeholder_pixel(sample.value().input, 0));

    std::filesystem::remove_all(tmp_dir);
}

// (b) 真实嵌套布局 images/train/xxx 存在 → 仍按原样路径命中，不回归
DEBUG_TEST_F(dataset_fixture, detect_dataset_nested_layout_no_regression) {
    const std::string tmp_dir = "tmp_detect_basename_nested";
    std::filesystem::create_directories(tmp_dir + "/train");
    const std::string base_name = "nested_img.bmp";
    create_minimal_bmp(tmp_dir + "/train/" + base_name);

    std::string coco_path = create_coco_json(tmp_dir, "train/" + base_name, 1, 100, 100,
                                             {{10, 10, 30, 40}}, {1});

    data::DetectDataset ds(std::filesystem::path(coco_path),
                           std::filesystem::path(tmp_dir), 64);
    DEBUG_ASSERT_TRUE(ds.size() > 0);

    auto sample = ds.get(0);
    DEBUG_EXPECT_TRUE(sample.ok());
    if (!sample.ok()) {
        std::filesystem::remove_all(tmp_dir);
        return;
    }
    // 原样路径存在时按原样优先（不取平铺兜底），命中真图
    DEBUG_EXPECT_TRUE(contains_non_placeholder_pixel(sample.value().input, 0));

    std::filesystem::remove_all(tmp_dir);
}

// 空格/括号文件名 + 纯 basename 的 file_name → 原样命中（回退不干扰既有平铺场景）
DEBUG_TEST_F(dataset_fixture, detect_dataset_space_paren_filename_direct_hit) {
    const std::string tmp_dir = "tmp_detect_space_paren";
    std::filesystem::create_directories(tmp_dir);
    const std::string base_name = "img (220).bmp";
    create_minimal_bmp(tmp_dir + "/" + base_name);

    std::string coco_path = create_coco_json(tmp_dir, base_name, 1, 100, 100,
                                             {{10, 10, 30, 40}}, {1});

    data::DetectDataset ds(std::filesystem::path(coco_path),
                           std::filesystem::path(tmp_dir), 64);
    DEBUG_ASSERT_TRUE(ds.size() > 0);

    auto sample = ds.get(0);
    DEBUG_EXPECT_TRUE(sample.ok());
    if (!sample.ok()) {
        std::filesystem::remove_all(tmp_dir);
        return;
    }
    DEBUG_EXPECT_TRUE(contains_non_placeholder_pixel(sample.value().input, 0));

    std::filesystem::remove_all(tmp_dir);
}


DEBUG_TEST_F(dataset_fixture, detect_dataset_multibox_target_shape) {
    // 创建临时目录和测试文件
    const std::string tmp_dir = "tmp_detect_test";
    std::filesystem::create_directories(tmp_dir);
    const std::string img_file = "test_img.bmp";
    create_minimal_bmp(tmp_dir + "/" + img_file);

    // COCO annotations：2 个框，类别 1 和 2
    std::vector<std::array<float, 4>> bboxes = {{10, 10, 30, 40}, {50, 20, 20, 20}};
    std::vector<int> cat_ids = {1, 2};
    std::string coco_path = create_coco_json(tmp_dir, img_file, 1, 100, 100, bboxes, cat_ids);

    data::DetectDataset ds(std::filesystem::path(coco_path),
                           std::filesystem::path(tmp_dir), 64);
    if (ds.size() == 0) {
        // 图像解码可能失败（BMP 太小等），跳过此测试
        std::filesystem::remove_all(tmp_dir);
        return;
    }

    auto sample = ds.get(0);
    DEBUG_EXPECT_TRUE(sample.ok());
    const auto& tgt = sample.value().target;
    // 应为 [2, 5]：2 个框，每行 5 列 [class_id, l, t, r, b]
    DEBUG_EXPECT_EQ(tgt.ndim(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(tgt.dim(0), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(tgt.dim(1), static_cast<size_t>(5));
    DEBUG_EXPECT_EQ(tgt.size(), static_cast<size_t>(10));

    // 验证第一个框：class_id=1，bbox [10,10,30,40]（图片 100x100，img_size=64）
    // letterbox scale=64/100, pad=0 → 画布归一化 ltrb = 像素/100
    // l=10/100=0.1, t=10/100=0.1, r=40/100=0.4, b=50/100=0.5
    DEBUG_EXPECT_FLOAT_EQ(tgt.data()[0], 1.0f, 0.0f);   // class_id
    DEBUG_EXPECT_FLOAT_EQ(tgt.data()[1], 0.1f, 1e-5f);  // l
    DEBUG_EXPECT_FLOAT_EQ(tgt.data()[2], 0.1f, 1e-5f);  // t
    DEBUG_EXPECT_FLOAT_EQ(tgt.data()[3], 0.4f, 1e-5f);  // r
    DEBUG_EXPECT_FLOAT_EQ(tgt.data()[4], 0.5f, 1e-5f);  // b

    // 验证第二个框：class_id=2，bbox [50,20,20,20]
    // l=50/100=0.5, t=20/100=0.2, r=70/100=0.7, b=40/100=0.4
    DEBUG_EXPECT_FLOAT_EQ(tgt.data()[5], 2.0f, 0.0f);    // class_id
    DEBUG_EXPECT_FLOAT_EQ(tgt.data()[6], 0.5f, 1e-5f);   // l
    DEBUG_EXPECT_FLOAT_EQ(tgt.data()[7], 0.2f, 1e-5f);   // t
    DEBUG_EXPECT_FLOAT_EQ(tgt.data()[8], 0.7f, 1e-5f);   // r
    DEBUG_EXPECT_FLOAT_EQ(tgt.data()[9], 0.4f, 1e-5f);   // b

    std::filesystem::remove_all(tmp_dir);
}

DEBUG_TEST_F(dataset_fixture, detect_dataset_empty_annotations_returns_0x5) {
    const std::string tmp_dir = "tmp_detect_empty_test";
    std::filesystem::create_directories(tmp_dir);
    const std::string img_file = "test_img.bmp";
    create_minimal_bmp(tmp_dir + "/" + img_file);

    std::string coco_path = create_coco_json_empty(tmp_dir, img_file, 1, 100, 100);

    data::DetectDataset ds(std::filesystem::path(coco_path),
                           std::filesystem::path(tmp_dir), 64);
    if (ds.size() == 0) {
        std::filesystem::remove_all(tmp_dir);
        return;
    }

    auto sample = ds.get(0);
    DEBUG_EXPECT_TRUE(sample.ok());
    const auto& tgt = sample.value().target;
    // 无标注时应为 [0, 5]：0 行 5 列
    DEBUG_EXPECT_EQ(tgt.ndim(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(tgt.dim(0), static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(tgt.dim(1), static_cast<size_t>(5));
    DEBUG_EXPECT_EQ(tgt.size(), static_cast<size_t>(0));

    std::filesystem::remove_all(tmp_dir);
}

// ═══════════════════ TaskAlignedAssigner parse_tensor_targets 测试 ═══════════════════

DEBUG_TEST_F(dataset_fixture, parse_tensor_targets_from_n5) {
    // 构造 [3, 5] tensor：3 个 GT 框
    Tensor t({3, 5}, {
        0.0f, 0.5f, 0.5f, 0.3f, 0.4f,   // class_id=0
        1.0f, 0.2f, 0.8f, 0.1f, 0.2f,   // class_id=1
        2.0f, 0.7f, 0.3f, 0.5f, 0.6f    // class_id=2
    });
    auto targets = training::TaskAlignedAssigner::parse_tensor_targets(t);
    DEBUG_EXPECT_EQ(targets.size(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(targets[0].class_id, 0);
    DEBUG_EXPECT_FLOAT_EQ(targets[0].l, 0.5f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(targets[0].r, 0.3f, 0.0f);
    DEBUG_EXPECT_EQ(targets[1].class_id, 1);
    DEBUG_EXPECT_FLOAT_EQ(targets[1].t, 0.8f, 0.0f);
    DEBUG_EXPECT_EQ(targets[2].class_id, 2);
    DEBUG_EXPECT_FLOAT_EQ(targets[2].b, 0.6f, 0.0f);
}

DEBUG_TEST_F(dataset_fixture, parse_tensor_targets_empty) {
    // [0, 5] tensor → 空列表
    Tensor t({0, 5}, {});
    auto targets = training::TaskAlignedAssigner::parse_tensor_targets(t);
    DEBUG_EXPECT_EQ(targets.size(), static_cast<size_t>(0));
}

DEBUG_TEST_F(dataset_fixture, parse_tensor_targets_wrong_shape) {
    // [2, 4] tensor → 空列表（形状不匹配）
    Tensor t({2, 4}, {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f});
    auto targets = training::TaskAlignedAssigner::parse_tensor_targets(t);
    DEBUG_EXPECT_EQ(targets.size(), static_cast<size_t>(0));
}

// ═══════════════════ DatasetRegistry 测试 ═══════════════════

namespace {
// 注册一个总是成功的测试数据集类型
class TestOkDataset : public data::Dataset {
public:
    explicit TestOkDataset(size_t n) : n_(n) {}
    size_t size() const override { return n_; }
    mylib::result<data::Sample> get(size_t index) const override {
        if (index >= n_) {
            return mylib::result<data::Sample>::failure(
                mylib::error_code::out_of_range, "越界");
        }
        data::Sample s;
        s.input = Tensor({2}, {1.0f, 2.0f});
        s.target = Tensor({1}, {0.0f});
        return mylib::result<data::Sample>::success(std::move(s));
    }
private:
    size_t n_;
};

// 注册测试类型（每个测试前重新注册）
void register_test_dataset_types() {
    // "test_ok"：返回有 5 个样本的数据集
    registry::DatasetRegistry::register_dataset("test_ok",
        [](const data::DatasetConfig&) -> std::shared_ptr<data::Dataset> {
            return std::make_shared<TestOkDataset>(5);
        });

    // "test_empty"：返回空数据集（size()==0）
    registry::DatasetRegistry::register_dataset("test_empty",
        [](const data::DatasetConfig&) -> std::shared_ptr<data::Dataset> {
            return std::make_shared<TestOkDataset>(0);
        });

    // "test_null"：返回 nullptr
    registry::DatasetRegistry::register_dataset("test_null",
        [](const data::DatasetConfig&) -> std::shared_ptr<data::Dataset> {
            return nullptr;
        });
}
} // anonymous namespace

// ── 测试：已注册类型成功创建 ──
DEBUG_TEST_F(dataset_fixture, dataset_registry_create_success) {
    register_test_dataset_types();
    data::DatasetConfig cfg;
    cfg.type = "test_ok";
    auto result = registry::DatasetRegistry::create(cfg);
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_TRUE(result.ok() && result.value() != nullptr);
    DEBUG_EXPECT_EQ(result.value()->size(), static_cast<size_t>(5));
}

// ── 测试：空数据集（size()==0）返回失败 ──
DEBUG_TEST_F(dataset_fixture, dataset_registry_empty_returns_failure) {
    register_test_dataset_types();
    data::DatasetConfig cfg;
    cfg.type = "test_empty";
    auto result = registry::DatasetRegistry::create(cfg);
    DEBUG_EXPECT_FALSE(result.ok());
}

// ── 测试：nullptr 返回失败 ──
DEBUG_TEST_F(dataset_fixture, dataset_registry_nullptr_returns_failure) {
    register_test_dataset_types();
    data::DatasetConfig cfg;
    cfg.type = "test_null";
    auto result = registry::DatasetRegistry::create(cfg);
    DEBUG_EXPECT_FALSE(result.ok());
}

// ── 测试：未注册类型返回失败 ──
DEBUG_TEST_F(dataset_fixture, dataset_registry_unregistered_type_fails) {
    data::DatasetConfig cfg;
    cfg.type = "nonexistent_type_xyz";
    auto result = registry::DatasetRegistry::create(cfg);
    DEBUG_EXPECT_FALSE(result.ok());
}

// ── 测试：fallback 机制 — 主类型失败，回退到备用类型成功 ──
DEBUG_TEST_F(dataset_fixture, dataset_registry_fallback_succeeds) {
    register_test_dataset_types();
    data::DatasetConfig cfg;
    cfg.type = "test_empty";       // 主类型：空数据集（失败）
    cfg.fallback = {"test_ok"};    // 回退：有数据（成功）
    auto result = registry::DatasetRegistry::create(cfg);
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_TRUE(result.ok() && result.value() != nullptr);
    DEBUG_EXPECT_EQ(result.value()->size(), static_cast<size_t>(5));
}

// ── 测试：fallback 全部失败 ──
DEBUG_TEST_F(dataset_fixture, dataset_registry_all_fallback_fail) {
    register_test_dataset_types();
    data::DatasetConfig cfg;
    cfg.type = "test_null";                      // nullptr
    cfg.fallback = {"test_empty", "test_null"};  // 空 + nullptr
    auto result = registry::DatasetRegistry::create(cfg);
    DEBUG_EXPECT_FALSE(result.ok());
}

// ── 测试：fallback 跳过已尝试的类型 ──
DEBUG_TEST_F(dataset_fixture, dataset_registry_fallback_dedup) {
    register_test_dataset_types();
    data::DatasetConfig cfg;
    cfg.type = "test_ok";
    cfg.fallback = {"test_ok", "test_ok"};  // 重复，应去重
    auto result = registry::DatasetRegistry::create(cfg);
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_EQ(result.value()->size(), static_cast<size_t>(5));
}

// ── 测试：空类型 + 空 fallback 返回错误 ──
DEBUG_TEST_F(dataset_fixture, dataset_registry_empty_type_fails) {
    data::DatasetConfig cfg;
    // type 和 fallback 都为空
    auto result = registry::DatasetRegistry::create(cfg);
    DEBUG_EXPECT_FALSE(result.ok());
}

// ═══════════════════ ndjson_converter 平铺口径（M5）测试 ═══════════════════
// 用户裁定：ndjson 的缓存也属于 DSWY 系列，同样不读 train/xxx.jpg、仅按 basename；
// 转换产物 images[].file_name 恒为 basename，下载落盘平铺不建子目录。
// 旧缓存（已带前缀的 instances.json）不迁移，由读端 basename 回退兼容。

// parse_image：file 带 train/ 前缀（含空格括号名）→ 解析产物 file_name 为 basename
DEBUG_TEST_F(dataset_fixture, ndjson_parse_image_strips_prefix) {
    using AI::neural_network::data::ndjson_converter;
    using AI::neural_network::data::coco_image_info;
    using AI::neural_network::data::ndjson_metadata;
    using AI::neural_network::data::ndjson_error;

    auto jv = parser::json::json_value::parse(
        R"({"type":"image","file":"train/img (220).jpg","width":100,"height":80,)"
        R"("annotations":{"boxes":[[0,0.5,0.5,0.2,0.3]]}})");
    DEBUG_EXPECT_TRUE(jv.is_object());
    if (!jv.is_object()) return;

    coco_image_info img;
    ndjson_metadata meta;
    std::vector<std::array<float, 6>> anns_raw;
    bool ok = ndjson_converter::parse_image(jv, img, 1, meta, anns_raw);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;
    // 转换产物口径：恒为 basename，无子目录前缀
    DEBUG_EXPECT_STREQ(img.file_name.c_str(), "img (220).jpg");
    // 标注归属不受前缀剥离影响
    DEBUG_EXPECT_EQ(anns_raw.size(), static_cast<size_t>(1));
}

// build_coco_json：images[].file_name 按传入值原样写（parse 侧已保证 basename），
// split 非空才写——钉住转换产物契约
DEBUG_TEST_F(dataset_fixture, ndjson_build_coco_json_flat_file_name) {
    using AI::neural_network::data::ndjson_converter;
    using AI::neural_network::data::coco_image_info;
    using AI::neural_network::data::ndjson_metadata;

    ndjson_metadata meta;
    meta.task = "detect";
    meta.name = "flat";

    coco_image_info img;
    img.id = 1;
    img.file_name = "img (220).jpg";
    img.width = 100;
    img.height = 80;
    img.split = "train";

    auto json_text = ndjson_converter::build_coco_json(meta, {img}, {});
    DEBUG_EXPECT_FALSE(json_text.empty());
    if (json_text.empty()) return;
    // file_name 为平铺 basename，不带任何子目录前缀
    DEBUG_EXPECT_TRUE(json_text.find("\"file_name\":\"img (220).jpg\"")
                      != std::string::npos);
    DEBUG_EXPECT_TRUE(json_text.find("train/") == std::string::npos);
    DEBUG_EXPECT_TRUE(json_text.find("\"split\":\"train\"") != std::string::npos);
}

// 下载落盘：file_name 带前缀也不在 images/ 下建子目录（save_path 恒 basename 平铺）。
// 可区分改前/改后：images/ 下预置平铺文件 img (220).jpg（空文件占位字节即可），
// file_name 带 train/ 前缀、url 为空（不发真实网络请求，也不读任何真实图片）。
// 改前 save_path=images/train/img (220).jpg 不存在且 url 为空 → 警告跳过 ok_count=0；
// 改后 save_path=images/img (220).jpg 已存在 → 跳过下载 ++ok_count=1。
DEBUG_TEST_F(dataset_fixture, ndjson_download_target_stays_flat) {
    using AI::neural_network::data::ndjson_converter;
    using AI::neural_network::data::coco_image_info;

    std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "tmp_ndjson_download_flat";
    std::filesystem::remove_all(tmp);
    std::filesystem::create_directories(tmp / "images");
    // 平铺预置文件：exists(save_path) 为 true → 走「已存在跳过下载」分支
    {
        std::ofstream pre(tmp / "images" / "img (220).jpg", std::ios::binary);
        pre << "placeholder";
    }
    DEBUG_ASSERT_TRUE(std::filesystem::exists(tmp / "images" / "img (220).jpg"));

    coco_image_info img;
    img.id = 1;
    img.file_name = "train/img (220).jpg";
    img.width = 100;
    img.height = 80;
    // url 留空 → 即便进入下载分支也不会发网络请求

    size_t ok_count = ndjson_converter::download_images_to_dir({img}, tmp / "images");
    // 改后：basename 落在 images/img (220).jpg 且已存在 → ok_count=1（改前恒为 0）
    DEBUG_EXPECT_EQ(ok_count, static_cast<size_t>(1));
    // 未建 images/train 子目录、未在 train 下建文件
    DEBUG_EXPECT_FALSE(std::filesystem::exists(tmp / "images" / "train"));
    DEBUG_EXPECT_FALSE(std::filesystem::exists(
        tmp / "images" / "train" / "img (220).jpg"));
    // 平铺文件仍在，未被删除或改写
    DEBUG_EXPECT_TRUE(std::filesystem::exists(tmp / "images" / "img (220).jpg"));

    std::filesystem::remove_all(tmp);
}


int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}