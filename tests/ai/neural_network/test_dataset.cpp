// test_dataset.cpp - 数据集与加载器测试
// 覆盖：DataLoader 批切分 + shuffle、Augmentor 增强、NdjsonDataset 解析

#include "debug/test.hpp"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/data/ndjson_dataset.h"
#include "AI/neural_network/core/tensor.h"

#include <vector>
#include <string>
#include <fstream>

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

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}