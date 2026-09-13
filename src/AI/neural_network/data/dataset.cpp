// dataset.cpp - 批处理加载器实现
//
// 实现要点：
// - 构造可用索引序列，若启用 shuffle 则用固定种子洗牌
// - 按 batch_size 切分批次；末尾不足一整个 batch 时按剩余样本成批
// - 增强器（若设置）在每样本入批前应用

#include "AI/neural_network/data/dataset.h"

namespace AI::neural_network::data {

DataLoader::DataLoader(size_t batch_size, bool shuffle, unsigned seed)
    : batch_size_(batch_size), shuffle_(shuffle), seed_(seed) {}

mylib::result<std::vector<Batch>> DataLoader::load_batches(const Dataset& ds) const {
    const size_t total = ds.size();
    if (total == 0) {
        return mylib::result<std::vector<Batch>>::success(std::vector<Batch>{});
    }
    std::vector<size_t> indices(total);
    for (size_t k = 0; k < total; ++k) indices[k] = k;
    return load_batches(ds, indices);
}

mylib::result<std::vector<Batch>> DataLoader::load_batches(
        const Dataset& ds, const std::vector<size_t>& indices) const {
    std::vector<Batch> batches;

    if (indices.empty()) {
        return mylib::result<std::vector<Batch>>::success(std::move(batches));
    }
    if (batch_size_ == 0) {
        return mylib::result<std::vector<Batch>>::failure(
            mylib::error_code::invalid_argument, "DataLoader: 批大小不能为 0");
    }

    // 可选洗牌（仅洗牌索引顺序，不改变索引值）
    std::vector<size_t> work = indices;
    if (shuffle_) {
        std::mt19937 rng(seed_);
        std::shuffle(work.begin(), work.end(), rng);
    }

    const size_t total = work.size();
    batches.reserve((total + batch_size_ - 1) / batch_size_);
    for (size_t begin = 0; begin < total; begin += batch_size_) {
        size_t end = std::min(total, begin + batch_size_);
        Batch batch;
        batch.inputs.reserve(end - begin);
        batch.targets.reserve(end - begin);
        for (size_t k = begin; k < end; ++k) {
            auto sample_res = ds.get(work[k]);
            if (!sample_res.ok()) {
                return mylib::result<std::vector<Batch>>::failure(
                    sample_res.error(), sample_res.message());
            }
            Sample sample = (augmentor_) ? augmentor_->apply(sample_res.value())
                                         : std::move(sample_res.value());
            batch.inputs.push_back(std::move(sample.input));
            batch.targets.push_back(std::move(sample.target));
        }
        batches.push_back(std::move(batch));
    }

    return mylib::result<std::vector<Batch>>::success(std::move(batches));
}

} // namespace AI::neural_network::data