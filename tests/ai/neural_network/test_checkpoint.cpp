// test_checkpoint.cpp - 检查点三格式 save/load 回环一致性测试
// 覆盖：json / yaml / onnx 三种格式各自 save→load 后权重数组一致

#include "debug/test.hpp"
#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"

#include <vector>
#include <string>
#include <memory>
#include <cmath>

using namespace AI::neural_network;

// 用一个 dense(3,4)+dense(4,2) 的算子链，权重填非平凡值（用具体类型构造，无需 setup）
std::vector<std::shared_ptr<OperatorBase>> make_dense_ops() {
    std::vector<std::shared_ptr<OperatorBase>> ops;
    ops.push_back(std::make_shared<operators::DenseOperator>(3, 4));
    ops.push_back(std::make_shared<operators::DenseOperator>(4, 2));
    return ops;
}

// 覆写非平凡权重：首层 weight 填 [i^1.5 递增]、bias 填固定值
void fill_distinct_weights(std::vector<std::shared_ptr<OperatorBase>>& ops) {
    float counter = 0.0f;
    for (auto& op : ops) {
        for (auto* p : op->parameters()) {
            auto& v = p->value().values();
            for (auto& x : v) { counter += 0.123f; x = counter; }
        }
    }
}

class checkpoint_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// 对比两链对应参数是否一致
bool weights_equal(const std::vector<std::shared_ptr<OperatorBase>>& a,
                   const std::vector<std::shared_ptr<OperatorBase>>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        const auto& pa = a[i]->parameters();
        const auto& pb = b[i]->parameters();
        if (pa.size() != pb.size()) return false;
        for (size_t j = 0; j < pa.size(); ++j) {
            const auto& va = pa[j]->value().values();
            const auto& vb = pb[j]->value().values();
            if (va.size() != vb.size()) return false;
            for (size_t k = 0; k < va.size(); ++k) {
                if (std::fabs(va[k] - vb[k]) > 1e-4f) return false;
            }
        }
    }
    return true;
}

template<typename FormatSaver>
void run_roundtrip(const std::string& path, FormatSaver&& saver) {
    auto src = make_dense_ops();
    fill_distinct_weights(src);

    auto saved = saver(src, path);
    DEBUG_EXPECT_TRUE(saved.ok());

    // 新建同构链（权重归零）并加载
    auto dst = make_dense_ops();
    auto loaded = CheckpointIO::load_into(path, dst);
    DEBUG_EXPECT_TRUE(loaded.ok());

    DEBUG_EXPECT_TRUE(weights_equal(src, dst));
}

DEBUG_TEST_F(checkpoint_fixture, json_roundtrip) {
    const std::string path = "tmp_ckpt.json";
    run_roundtrip(path, [](const std::vector<std::shared_ptr<OperatorBase>>& ops,
                           const std::string& p) {
        return CheckpointIO::save_json(ops, p);
    });
}

DEBUG_TEST_F(checkpoint_fixture, yaml_roundtrip) {
    const std::string path = "tmp_ckpt.yaml";
    run_roundtrip(path, [](const std::vector<std::shared_ptr<OperatorBase>>& ops,
                           const std::string& p) {
        return CheckpointIO::save_yaml(ops, p);
    });
}

DEBUG_TEST_F(checkpoint_fixture, onnx_roundtrip) {
    const std::string path = "tmp_ckpt.onnx";
    run_roundtrip(path, [](const std::vector<std::shared_ptr<OperatorBase>>& ops,
                           const std::string& p) {
        return CheckpointIO::save_onnx(ops, p);
    });
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}