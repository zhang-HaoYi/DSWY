// test_checkpoint.cpp - 检查点三格式 save/load 回环一致性测试
// 覆盖：json / yaml / onnx 三种格式各自 save→load 后权重数组一致

#include "debug/test.hpp"
#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "parser/onnx/onnx_parser.h"

#include <vector>
#include <string>
#include <memory>
#include <cmath>
#include <fstream>
#include <sstream>
#include <functional>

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

    // 产出必须是标准 ONNX protobuf（首字节 = ir_version 字段 tag 0x08）
    std::ifstream in(path, std::ios::binary);
    std::vector<uint8_t> head(1, 0);
    in.read(reinterpret_cast<char*>(head.data()), 1);
    DEBUG_EXPECT_TRUE(in.gcount() == 1);
    DEBUG_EXPECT_TRUE(parser::onnx::is_onnx_buffer(head));
}

// ── R2：检查点携带训练元数据 {epoch, avg_loss} ──

// 读取整个文件为字符串（供 metadata 内容断言）
std::string read_file_str(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// 元数据断言公共逻辑：epoch/avg_loss 字段值正确
void expect_metadata_fields(const nlohmann::json& doc) {
    DEBUG_EXPECT_TRUE(doc.contains("metadata"));
    DEBUG_EXPECT_TRUE(doc["metadata"]["epoch"] == 7);
    DEBUG_EXPECT_TRUE(std::fabs(doc["metadata"]["avg_loss"].get<float>() - 0.25f) < 1e-6f);
}

// 带 metadata 保存 → 内容断言 + load_into 权重回读不回归 + 旧格式（无 metadata）仍可 load
void run_metadata_roundtrip(
    const std::string& path,
    const std::function<mylib::result<void>(
        const std::vector<std::shared_ptr<OperatorBase>>&,
        const std::string&, const CheckpointMetadata*)>& saver) {
    auto src = make_dense_ops();
    fill_distinct_weights(src);
    const CheckpointMetadata meta{7, 0.25f};

    auto saved = saver(src, path, &meta);
    DEBUG_EXPECT_TRUE(saved.ok());

    // 权重回读：带 metadata 的文件 load_into 不回归
    auto dst = make_dense_ops();
    DEBUG_EXPECT_TRUE(CheckpointIO::load_into(path, dst).ok());
    DEBUG_EXPECT_TRUE(weights_equal(src, dst));

    // 旧格式（缺省不传 metadata）：不写 metadata 键，仍能 load
    const std::string legacy_path = path + ".legacy";
    DEBUG_EXPECT_TRUE(saver(src, legacy_path, nullptr).ok());
    auto dst2 = make_dense_ops();
    DEBUG_EXPECT_TRUE(CheckpointIO::load_into(legacy_path, dst2).ok());
    DEBUG_EXPECT_TRUE(weights_equal(src, dst2));
}

DEBUG_TEST_F(checkpoint_fixture, json_metadata_save_and_load) {
    const std::string path = "tmp_ckpt_meta.json";
    const CheckpointMetadata meta{7, 0.25f};
    auto src = make_dense_ops();
    fill_distinct_weights(src);

    DEBUG_EXPECT_TRUE(CheckpointIO::save_json(src, path, &meta).ok());
    // 直接解析断言 metadata 节点字段值
    expect_metadata_fields(nlohmann::json::parse(read_file_str(path)));
    run_metadata_roundtrip(path, &CheckpointIO::save_json);
}

DEBUG_TEST_F(checkpoint_fixture, yaml_metadata_save_and_load) {
    const std::string path = "tmp_ckpt_meta.yaml";
    const CheckpointMetadata meta{7, 0.25f};
    auto src = make_dense_ops();
    fill_distinct_weights(src);

    DEBUG_EXPECT_TRUE(CheckpointIO::save_yaml(src, path, &meta).ok());
    // 扁平 YAML 文本断言：metadata 键存在且值正确
    const std::string text = read_file_str(path);
    DEBUG_EXPECT_TRUE(text.find("metadata_epoch: 7") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("metadata_avg_loss: 0.25") != std::string::npos);
    run_metadata_roundtrip(path, &CheckpointIO::save_yaml);
}

DEBUG_TEST_F(checkpoint_fixture, onnx_metadata_save_and_load) {
    const std::string path = "tmp_ckpt_meta.onnx";
    const CheckpointMetadata meta{7, 0.25f};
    auto src = make_dense_ops();
    fill_distinct_weights(src);

    DEBUG_EXPECT_TRUE(CheckpointIO::save_onnx(src, path, &meta).ok());
    // 标准 ONNX 解析后从 metadata_props 断言训练元数据
    auto parsed = parser::onnx::parse_from_file(path);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (parsed.ok()) {
        const auto* epoch = parsed.value().get_metadata("epoch");
        DEBUG_EXPECT_TRUE(epoch != nullptr && *epoch == "7");
        const auto* avg_loss = parsed.value().get_metadata("avg_loss");
        DEBUG_EXPECT_TRUE(avg_loss != nullptr);
        if (avg_loss) {
            DEBUG_EXPECT_TRUE(std::fabs(std::stof(*avg_loss) - 0.25f) < 1e-6f);
        }
    }
    run_metadata_roundtrip(path, &CheckpointIO::save_onnx);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}