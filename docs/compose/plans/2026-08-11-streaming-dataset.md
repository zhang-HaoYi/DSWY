# Streaming Dataset Loading + Preview Window Fix

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 改 dataset 加载为流式（按 batch 按需加载），消除一次性加载全部图像的内存峰值；修复 Dataset Preview 窗口显示经过预处理的当前训练数据。

**Architecture:** 新增 `streaming_dataset` 类继承 `dataset_base`，在 `get()` 时按需加载+预处理图像。`train_loop()` 改为按 batch 索引加载。预览窗口改为显示第一个 batch 的预处理结果。

**Tech Stack:** C++20, stb_image, OpenCV (preview only)

## Global Constraints

- 全中文注释
- 不改变 `dataset_base` 接口
- `fit()` 签名不变（仍接收 `vector<vector<float>>`）
- 编译器 MSVC 14.44, C++20

---

## File Changes

| 操作 | 文件 | 职责 |
|------|------|------|
| 新建 | `include/AI/network/api/streaming_dataset.h` | 流式数据集：按需加载+预处理 |
| 修改 | `include/AI/network/api/full_trainer.h` | `prepare_data()` 返回流式数据集 |
| 修改 | `include/AI/network/api/network.h` | `train_loop()` 按 batch 加载；预览窗口修复 |
| 修改 | `tests/CMakeLists.txt` | 添加 streaming 测试目标 |
| 新建 | `tests/test_streaming_dataset.cpp` | 流式数据集单元测试 |

---

### Task 1: streaming_dataset 实现

**Files:**
- Create: `include/AI/network/api/streaming_dataset.h`
- Create: `tests/test_streaming_dataset.cpp`
- Modify: `tests/CMakeLists.txt`

**Interfaces:**
- Consumes: `dataset_base` interface, `stbi_load`, letterbox preprocessing from `full_trainer::prepare_data`
- Produces: `streaming_dataset` class usable as `dataset_base*`

- [ ] **Step 1: 创建 streaming_dataset.h**

```cpp
// streaming_dataset.h - 流式数据集（按需加载+预处理，内存占用 = batch_size × 单图大小）
//
// 替代 prepare_data() 的一次性全量加载，改为在 get() 时按需加载图像并预处理。
// 内部维护 LRU 缓存（最近 N 张已加载图像），避免重复磁盘 IO。

#pragma once

#include "data_loader.h"
#include "dataset_paths.h"
#include "ndjson_converter.h"
#include "../../../message/print.hpp"

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include <filesystem>
#include <unordered_map>
#include <list>
#include <mutex>
#include <algorithm>
#include <cmath>
#include <random>

namespace AI {
namespace network {
namespace api {

// 流式数据集：按需加载+letterbox预处理
// 继承 dataset_base，可在任何接受 dataset_base* 的地方使用
class streaming_dataset : public dataset_base {
public:
    // @param coco_images  COCO 图像信息列表（从 annotations 解析）
    // @param images_dir   图像文件目录
    // @param img_size     目标图像尺寸（正方形）
    // @param cache_size   LRU 缓存大小（默认8，平衡内存和IO）
    streaming_dataset(
        const std::vector<coco_image_val>& coco_images,
        const std::filesystem::path& images_dir,
        int img_size = 640,
        size_t cache_size = 8
    ) : coco_images_(coco_images),
        images_dir_(images_dir),
        img_size_(img_size),
        cache_size_(cache_size),
        flat_size_(3 * img_size * img_size) {}

    size_t size() const override { return coco_images_.size(); }

    int input_dim() const override { return flat_size_; }
    int output_dim() const override { return 5; }  // cls, cx, cy, w, h

    // 按需加载+预处理单个样本
    sample get(size_t index) const override {
        if (index >= coco_images_.size()) return {};

        // 检查缓存
        {
            std::lock_guard<std::mutex> lock(cache_mutex_);
            auto it = cache_map_.find(index);
            if (it != cache_map_.end()) {
                // 命中：移到 LRU 头部
                cache_list_.splice(cache_list_.begin(), cache_list_, it->second);
                return it->second->second;
            }
        }

        // 缓存未命中：加载+预处理
        auto s = load_and_preprocess(index);

        // 插入缓存
        {
            std::lock_guard<std::mutex> lock(cache_mutex_);
            cache_list_.emplace_front(index, s);
            cache_map_[index] = cache_list_.begin();
            while (cache_map_.size() > cache_size_) {
                auto last = std::prev(cache_list_.end());
                cache_map_.erase(last->first);
                cache_list_.pop_back();
            }
        }

        return s;
    }

    // 获取指定范围的样本（用于 batch 加载）
    std::vector<sample> get_range(size_t start, size_t count) const {
        std::vector<sample> result;
        result.reserve(count);
        for (size_t i = start; i < start + count && i < size(); ++i) {
            result.push_back(get(i));
        }
        return result;
    }

    std::unique_ptr<dataset_base> subset(size_t start, size_t end) const override {
        auto sub = std::make_unique<streaming_dataset>(
            std::vector<coco_image_val>(coco_images_.begin() + start,
                                        coco_images_.begin() + end),
            images_dir_, img_size_, cache_size_);
        return sub;
    }

    // 清空缓存
    void clear_cache() const {
        std::lock_guard<std::mutex> lock(cache_mutex_);
        cache_list_.clear();
        cache_map_.clear();
    }

private:
    // 加载+预处理单张图像
    sample load_and_preprocess(size_t index) const {
        sample s;
        s.index = static_cast<int>(index);

        const auto& ci = coco_images_[index];
        auto ip = images_dir_ / ci.file_name;

        int w, h, ch;
        unsigned char* px = stbi_load(ip.string().c_str(), &w, &h, &ch, 3);
        if (!px) {
            // 加载失败：生成占位噪声
            s.input.resize(flat_size_);
            s.target = {0, 0, 0, 0, 0};
            return s;
        }

        // Letterbox 预处理（与 prepare_data 一致）
        float lb_scale = static_cast<float>(img_size_) / std::max(w, h);
        int new_w = static_cast<int>(w * lb_scale);
        int new_h = static_cast<int>(h * lb_scale);
        int pad_x = (img_size_ - new_w) / 2;
        int pad_y = (img_size_ - new_h) / 2;

        s.input.resize(flat_size_, 114.0f / 255.0f);  // 灰色 padding
        for (int c = 0; c < 3; ++c) {
            for (int nh = 0; nh < new_h; ++nh) {
                int sh = nh * h / new_h;
                for (int nw = 0; nw < new_w; ++nw) {
                    int sw = nw * w / new_w;
                    int src_idx = (sh * w + sw) * 3 + c;
                    int dst_idx = c * img_size_ * img_size_
                                + (nh + pad_y) * img_size_ + (nw + pad_x);
                    if (src_idx < w * h * 3) {
                        s.input[dst_idx] = px[src_idx] / 255.0f;
                    }
                }
            }
        }
        stbi_image_free(px);

        // 目标 bbox 变换（与 prepare_data 一致）
        // COCO 格式 annotations 中的 bbox 是像素坐标
        if (!ci.annotations.empty()) {
            const auto& ann = ci.annotations[0];  // 取第一个标注
            float orig_cx = ann.x_min + ann.width / 2.0f;
            float orig_cy = ann.y_min + ann.height / 2.0f;
            float new_cx = orig_cx * lb_scale + pad_x;
            float new_cy = orig_cy * lb_scale + pad_y;
            float new_bw = ann.width * lb_scale;
            float new_bh = ann.height * lb_scale;
            s.target = {static_cast<float>(ann.category_id), new_cx, new_cy, new_bw, new_bh};
        } else {
            s.target = {0, 0, 0, 0, 0};
        }

        return s;
    }

    std::vector<coco_image_val> coco_images_;
    std::filesystem::path images_dir_;
    int img_size_;
    size_t cache_size_;
    int flat_size_;

    // LRU 缓存（mutable 允许 const get() 修改缓存）
    mutable std::mutex cache_mutex_;
    mutable std::list<std::pair<size_t, sample>> cache_list_;
    mutable std::unordered_map<size_t, decltype(cache_list_)::iterator> cache_map_;
};

} // namespace api
} // namespace network
} // namespace AI
```

- [ ] **Step 2: 创建 test_streaming_dataset.cpp**

```cpp
// test_streaming_dataset.cpp - 流式数据集单元测试
#include <debug/test.hpp>
#include "AI/network/api/streaming_dataset.h"
#include "AI/network/api/dataset_paths.h"
#include "AI/network/api/ndjson_converter.h"
#include "message/print.hpp"

#include <iostream>
#include <string>

static const std::string DEFAULT_NDJSON = "E:\\下载\\123.ndjson";

class streaming_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 转换 NDJSON → COCO
        auto& ds_paths = AI::network::api::dataset_paths;
        std::string dset_name = ds_paths::extract_dataset_name(DEFAULT_NDJSON);
        auto coco_p = ds_paths::get_coco_annotations_path(dset_name);
        imgs_dir_ = ds_paths::get_images_dir(dset_name);

        AI::network::api::ndjson_converter conv;
        auto res = conv.load_or_convert(DEFAULT_NDJSON);
        if (res.ok()) {
            coco_imgs_ = AI::network::api::load_coco_images(coco_p, 10);
            has_data_ = !coco_imgs_.empty();
        }
    }

    std::vector<AI::network::api::coco_image_val> coco_imgs_;
    std::filesystem::path imgs_dir_;
    bool has_data_ = false;
};

// 基本功能测试
DEBUG_TEST_F(streaming_fixture, basic_loading) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] 流式数据集基本加载");
    print(MES::_inf, "========================================");

    if (!has_data_ || coco_imgs_.empty()) {
        print(MES::_war, "  [SKIP] 无可用数据");
        return;
    }

    AI::network::api::streaming_dataset ds(coco_imgs_, imgs_dir_, 640, 4);
    DEBUG_EXPECT_EQ(ds.size(), coco_imgs_.size());
    DEBUG_EXPECT_EQ(ds.input_dim(), 3 * 640 * 640);

    // 加载第一个样本
    auto s = ds.get(0);
    DEBUG_EXPECT_EQ(static_cast<int>(s.input.size()), 3 * 640 * 640);
    DEBUG_EXPECT_EQ(static_cast<int>(s.target.size()), 5);

    // 验证像素值范围 [0, 1]
    bool all_in_range = true;
    for (float v : s.input) {
        if (v < 0.0f || v > 1.0f) { all_in_range = false; break; }
    }
    DEBUG_EXPECT_TRUE(all_in_range);

    print(MES::_inf, "  [PASS] 基本加载成功, input.size={}, target={:.1f},{:.1f},{:.1f},{:.1f},{:.1f}",
          s.input.size(), s.target[0], s.target[1], s.target[2], s.target[3], s.target[4]);
}

// 缓存命中测试
DEBUG_TEST_F(streaming_fixture, cache_hit) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] LRU 缓存命中");
    print(MES::_inf, "========================================");

    if (!has_data_ || coco_imgs_.empty()) {
        print(MES::_war, "  [SKIP] 无可用数据");
        return;
    }

    AI::network::api::streaming_dataset ds(coco_imgs_, imgs_dir_, 640, 4);

    // 第一次加载
    auto s1 = ds.get(0);
    // 第二次加载（应命中缓存）
    auto s2 = ds.get(0);

    // 内容应相同
    DEBUG_EXPECT_EQ(s1.input.size(), s2.input.size());
    bool identical = (s1.input == s2.input);
    DEBUG_EXPECT_TRUE(identical);

    print(MES::_inf, "  [PASS] 缓存命中测试通过");
}

// 批量加载测试
DEBUG_TEST_F(streaming_fixture, range_loading) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] 批量范围加载");
    print(MES::_inf, "========================================");

    if (!has_data_ || coco_imgs_.size() < 3) {
        print(MES::_war, "  [SKIP] 数据不足");
        return;
    }

    AI::network::api::streaming_dataset ds(coco_imgs_, imgs_dir_, 640, 4);
    auto samples = ds.get_range(0, 3);

    DEBUG_EXPECT_EQ(static_cast<int>(samples.size()), 3);
    for (int i = 0; i < 3; ++i) {
        DEBUG_EXPECT_EQ(static_cast<int>(samples[i].input.size()), 3 * 640 * 640);
    }

    print(MES::_inf, "  [PASS] 批量加载 {} 个样本", samples.size());
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    print(MES::_inf, "========================================");
    print(MES::_inf, "  流式数据集单元测试");
    print(MES::_inf, "========================================");
    return debug::test::run_all_tests(config);
}
```

- [ ] **Step 3: 在 tests/CMakeLists.txt 中添加测试目标**

在现有 test_yolov8_memory 目标之后添加：

```cmake
add_executable(test_streaming_dataset test_streaming_dataset.cpp)
target_link_libraries(test_streaming_dataset PRIVATE mylib_ai_network mylib_debug_test mylib_message)
target_include_directories(test_streaming_dataset PRIVATE ${CMAKE_SOURCE_DIR}/include)
```

- [ ] **Step 4: 编译验证**

Run: `cmake --build build --config Release --target test_streaming_dataset`
Expected: 编译成功

- [ ] **Step 5: Commit**

```bash
git add include/AI/network/api/streaming_dataset.h tests/test_streaming_dataset.cpp tests/CMakeLists.txt
git commit -m "feat: 添加 streaming_dataset 按需加载+LRU缓存"
```

---

### Task 2: train_loop 改为流式加载

**Files:**
- Modify: `include/AI/network/api/full_trainer.h:143-299` (`prepare_data`)
- Modify: `include/AI/network/api/network.h:840-1016` (`train_loop`)

**Interfaces:**
- Consumes: `streaming_dataset` from Task 1
- Produces: `train_loop()` 不再一次性加载全部图像

- [ ] **Step 1: 修改 train_loop 使用 streaming_dataset**

在 `network.h` 的 `train_loop()` 函数中（约 line 840），替换一次性加载为流式：

将：
```cpp
std::vector<std::vector<float>> train_inputs, train_targets;
prepare_data(ds_ptr, train_inputs, train_targets, cfg.max_samples, cfg.dataset_path, cfg.img_size, cfg.img_size);
```

替换为：
```cpp
// 流式数据集：按需加载+预处理，内存占用 = cache_size × 单图大小
#include "AI/network/api/streaming_dataset.h"

std::vector<AI::network::api::coco_image_val> coco_imgs;
std::filesystem::path imgs_dir;
{
    auto& ds_paths = AI::network::api::dataset_paths;
    std::string dset_name = ds_paths::extract_dataset_name(cfg.dataset_path);
    imgs_dir = ds_paths::get_images_dir(dset_name);
    auto coco_p = ds_paths::get_coco_annotations_path(dset_name);
    coco_imgs = AI::network::api::load_coco_images(coco_p, cfg.max_samples > 0 ? cfg.max_samples : 10000);
}
AI::network::api::streaming_dataset streaming_ds(coco_imgs, imgs_dir, cfg.img_size, cfg.batch_size * 2);
```

- [ ] **Step 2: 修改 epoch 循环中的 fit() 调用**

将：
```cpp
auto res = net_ref.fit(train_inputs, train_targets, 1, current_lr, cfg.batch_size);
```

替换为按 batch 流式加载：
```cpp
// 流式训练：按 batch 从 streaming_dataset 加载
size_t dataset_size = streaming_ds.size();
std::vector<std::vector<float>> batch_inputs, batch_targets;
batch_inputs.reserve(cfg.batch_size);
batch_targets.reserve(cfg.batch_size);

// 随机打乱索引
std::vector<size_t> indices(dataset_size);
std::iota(indices.begin(), indices.end(), 0);
std::mt19937 rng(epoch + 42);
std::shuffle(indices.begin(), indices.end(), rng);

for (size_t bi = 0; bi < dataset_size; bi += cfg.batch_size) {
    batch_inputs.clear();
    batch_targets.clear();
    size_t bs = std::min(static_cast<size_t>(cfg.batch_size), dataset_size - bi);
    for (size_t j = 0; j < bs; ++j) {
        auto s = streaming_ds.get(indices[bi + j]);
        batch_inputs.push_back(std::move(s.input));
        batch_targets.push_back(std::move(s.target));
    }
    auto res = net_ref.fit(batch_inputs, batch_targets, 1, current_lr, cfg.batch_size);
    train_loss = res.final_loss;
}
```

- [ ] **Step 3: 修改预览窗口显示第一个 batch**

将预览窗口代码（约 line 978-1016）改为显示第一个 batch 的多张图像：

```cpp
#ifdef HAS_OPENCV
    // 显示第一个 batch 的预处理结果
    if (streaming_ds.size() > 0) {
        int display_count = std::min(4, static_cast<int>(cfg.batch_size));
        int cell_h = cfg.img_size, cell_w = cfg.img_size;
        cv::Mat grid(cell_h, cell_w * display_count, CV_8UC3);

        for (int di = 0; di < display_count; ++di) {
            auto s = streaming_ds.get(di);
            if (s.input.size() < 3 * cell_h * cell_w) continue;

            cv::Mat cell(cell_h, cell_w, CV_8UC3);
            for (int y = 0; y < cell_h; ++y) {
                for (int x = 0; x < cell_w; ++x) {
                    float r = s.input[0 * cell_h * cell_w + y * cell_w + x];
                    float g = s.input[1 * cell_h * cell_w + y * cell_w + x];
                    float b = s.input[2 * cell_h * cell_w + y * cell_w + x];
                    cell.at<cv::Vec3b>(y, x) = cv::Vec3b(
                        static_cast<uint8_t>(std::clamp(b * 255.0f, 0.0f, 255.0f)),
                        static_cast<uint8_t>(std::clamp(g * 255.0f, 0.0f, 255.0f)),
                        static_cast<uint8_t>(std::clamp(r * 255.0f, 0.0f, 255.0f))
                    );
                }
            }

            // 画标注框
            if (s.target.size() >= 5) {
                int cls_id = static_cast<int>(s.target[0]);
                float cx = s.target[1], cy = s.target[2], bw = s.target[3], bh = s.target[4];
                int x1 = std::max(0, static_cast<int>(cx - bw / 2));
                int y1 = std::max(0, static_cast<int>(cy - bh / 2));
                int x2 = std::min(cell_w - 1, static_cast<int>(cx + bw / 2));
                int y2 = std::min(cell_h - 1, static_cast<int>(cy + bh / 2));
                cv::rectangle(cell, cv::Point(x1, y1), cv::Point(x2, y2), cv::Scalar(0, 255, 0), 2);
                cv::putText(cell, "cls=" + std::to_string(cls_id),
                            cv::Point(x1, std::max(0, y1 - 5)),
                            cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar(0, 255, 0), 2);
            }

            cell.copyTo(grid(cv::Rect(di * cell_w, 0, cell_w, cell_h)));
        }

        cv::imshow("Dataset Preview - training starts", grid);
        cv::waitKey(1);
    }
#endif
```

- [ ] **Step 4: 移除旧的 train_inputs/train_targets 变量和 prepare_data 调用**

删除 train_loop 中不再使用的 `train_inputs`、`train_targets` 变量和 `prepare_data()` 调用。

- [ ] **Step 5: 编译验证**

Run: `cmake --build build --config Release --target test_yolov8`
Expected: 编译成功

- [ ] **Step 6: Commit**

```bash
git add include/AI/network/api/full_trainer.h include/AI/network/api/network.h
git commit -m "refactor: train_loop 改为流式数据集加载，预览窗口显示 batch 预处理结果"
```

---

### Task 3: 清理旧的 prepare_data 函数

**Files:**
- Modify: `include/AI/network/api/full_trainer.h:143-299`

**Interfaces:**
- Consumes: 无（删除旧代码）
- Produces: 无

- [ ] **Step 1: 标记 prepare_data 为 deprecated**

在 `full_trainer.h` 中，将 `prepare_data()` 函数标记为 `[[deprecated]]`，保留向后兼容：

```cpp
[[deprecated("使用 streaming_dataset 替代，按需加载减少内存占用")]]
static void prepare_data(
    dataset_base* ds,
    std::vector<std::vector<float>>& inputs,
    std::vector<std::vector<float>>& targets,
    int max_samples,
    const std::string& dataset_path = "",
    int target_height = 640,
    int target_width = 640
);
```

- [ ] **Step 2: 编译验证**

Run: `cmake --build build --config Release --target test_yolov8`
Expected: 编译成功（可能有 deprecated 警告，正常）

- [ ] **Step 3: Commit**

```bash
git add include/AI/network/api/full_trainer.h
git commit -m "chore: 标记 prepare_data 为 deprecated，推荐 streaming_dataset"
```
