// dataset.h - 数据集与批处理加载器抽象
//
// 功能：
// - Sample / Batch：单样本与批量数据结构
// - Dataset：数据集抽象接口（按索引取样本）
// - Augmentor：数据增强接口（可选）
// - DataLoader：批处理 + 可选 shuffle + 可选增强，遍历整个数据集
//
// 设计约束：
// - 全程 mylib::result，不抛异常，无裸 new 持有

#pragma once

#include <vector>
#include <cstddef>
#include <random>

#include "mylib/result.hpp"
#include "AI/neural_network/core/tensor.h"

namespace AI::neural_network::data {

// 单个样本：输入 + 目标输出
struct Sample {
    Tensor input;
    Tensor target;
};

// 一个批次：逐样本的输入/目标张量向量
struct Batch {
    std::vector<Tensor> inputs;   // 输入张量列表
    std::vector<Tensor> targets;  // 目标张量列表（与 inputs 一一对应）
};

// 数据集抽象接口
class Dataset {
public:
    virtual ~Dataset() = default;
    virtual size_t size() const = 0;
    virtual mylib::result<Sample> get(size_t index) const = 0;

    // 可视化支持（子类 override 返回 true 后，训练循环可安全调用可视化）
    virtual bool supports_visualization() const { return false; }

    // 按划分（split）获取样本索引列表。
    // 配置驱动：具体划分逻辑由各数据集内部实现（如检测数据集按 train/val/test 过滤），
    // 训练器只调用此统一接口，不做类型特化。默认返回空（无划分概念的数据集安全跳过）。
    virtual std::vector<size_t> indices_by_split(const std::string& /*split*/) const { return {}; }

    // 类别名列表（按 class_id 0..N-1 升序）。数据集无类别名元数据时返回空表
    //（调用方回退显示 cls 数值），子类可 override 提供（如 DetectDataset 从
    // COCO categories 填充）。
    virtual const std::vector<std::string>& class_names() const {
        static const std::vector<std::string> kEmpty;
        return kEmpty;
    }
};

// 数据增强接口（apply 对样本做变换，默认恒等）
class Augmentor {
public:
    virtual ~Augmentor() = default;
    virtual Sample apply(const Sample& sample) const = 0;
};

// 批量加载器：封装批处理 + 可选 shuffle + 可选增强
class DataLoader {
public:
    // batch_size：批大小；shuffle：是否打乱；seed：shuffle 随机种子
    DataLoader(size_t batch_size, bool shuffle, unsigned seed);

    // 遍历整个数据集，返回按批划分的批次列表
    mylib::result<std::vector<Batch>> load_batches(const Dataset& ds) const;

    // 按给定索引列表加载批次（用于 split 过滤后的子集）
    mylib::result<std::vector<Batch>> load_batches(const Dataset& ds,
                                                   const std::vector<size_t>& indices) const;

    // 批大小访问
    size_t batch_size() const { return batch_size_; }

    // 是否打乱
    bool shuffle() const { return shuffle_; }

    // 设置可选增强器（传入 nullptr 表示关闭增强）
    void set_augmentor(const Augmentor* augmentor) { augmentor_ = augmentor; }

private:
    size_t batch_size_;
    bool shuffle_;
    unsigned seed_;
    const Augmentor* augmentor_ = nullptr;   // 可选，默认无
};

} // namespace AI::neural_network::data