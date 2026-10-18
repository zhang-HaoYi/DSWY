// test_checkpoint.cpp - 检查点三格式 save/load 回环一致性测试
// 覆盖：json / yaml / onnx 三种格式各自 save→load 后权重数组一致

#include "debug/test.hpp"
#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "parser/onnx/onnx_parser.h"
#include "parser/onnx/onnx_writer.h"

#include <vector>
#include <string>
#include <memory>
#include <cmath>
#include <fstream>
#include <sstream>
#include <functional>
#include <algorithm>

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

// ── BN 推理统计（running_mean/running_var）ONNX 保存/回读 ──

// conv 语义用 dense 代替：dense(3,4) + batch_norm(4)，BN 位于下标 1
std::vector<std::shared_ptr<OperatorBase>> make_bn_ops() {
    std::vector<std::shared_ptr<OperatorBase>> ops;
    ops.push_back(std::make_shared<operators::DenseOperator>(3, 4));
    ops.push_back(std::make_shared<operators::BatchNormOperator>(4));
    return ops;
}

// 非默认 running 统计（mean 递增、var 从 2 起递增），便于断言精确回环
core::aligned_vector<float> bn_running_mean() {
    return core::aligned_vector<float>{0.25f, -0.5f, 1.75f, 0.125f};
}
core::aligned_vector<float> bn_running_var() {
    return core::aligned_vector<float>{2.5f, 3.25f, 0.75f, 1.5f};
}

// 用例：save 后 ONNX 里能找到 op_1_running_mean/_var 且值一致；load 回新实例后恢复
DEBUG_TEST_F(checkpoint_fixture, onnx_bn_running_roundtrip) {
    const std::string path = "tmp_ckpt_bn.onnx";
    auto src = make_bn_ops();
    fill_distinct_weights(src);
    auto* src_bn = dynamic_cast<operators::BatchNormOperator*>(src[1].get());
    DEBUG_EXPECT_TRUE(src_bn != nullptr);
    if (src_bn) {
        DEBUG_EXPECT_TRUE(src_bn->set_running(bn_running_mean(), bn_running_var()).ok());
    }

    DEBUG_EXPECT_TRUE(CheckpointIO::save_onnx(src, path).ok());

    // 标准解析：initializer 中可找到 running 统计且值相等
    auto parsed = parser::onnx::parse_from_file(path);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (parsed.ok()) {
        const auto* g = parsed.value().graph.get();
        DEBUG_EXPECT_TRUE(g != nullptr);
        if (g) {
            const auto* t_mean = g->get_initializer("op_1_running_mean");
            const auto* t_var = g->get_initializer("op_1_running_var");
            DEBUG_EXPECT_TRUE(t_mean != nullptr);
            DEBUG_EXPECT_TRUE(t_var != nullptr);
            if (t_mean && t_var) {
                std::vector<float> mean_vals;
                std::vector<float> var_vals;
                DEBUG_EXPECT_TRUE(t_mean->to_floats(mean_vals));
                DEBUG_EXPECT_TRUE(t_var->to_floats(var_vals));
                DEBUG_EXPECT_EQ(mean_vals.size(), static_cast<size_t>(4));
                DEBUG_EXPECT_EQ(var_vals.size(), static_cast<size_t>(4));
                for (size_t k = 0; k < 4 && k < mean_vals.size(); ++k) {
                    DEBUG_EXPECT_FLOAT_EQ(mean_vals[k], bn_running_mean()[k], 1e-6f);
                }
                for (size_t k = 0; k < 4 && k < var_vals.size(); ++k) {
                    DEBUG_EXPECT_FLOAT_EQ(var_vals[k], bn_running_var()[k], 1e-6f);
                }
                // running 统计不得挂进节点 input（否则破坏参数对应校验）
                const auto* n = g->node.size() > 1 ? g->node[1].get() : nullptr;
                DEBUG_EXPECT_TRUE(n != nullptr);
                if (n) {
                    bool has_running_input = false;
                    for (const auto& in : n->input) {
                        if (in.find("running_") != std::string::npos) has_running_input = true;
                    }
                    DEBUG_EXPECT_TRUE(!has_running_input);
                }
            }
        }
    }

    // load 回新实例：running 统计与权重均恢复
    auto dst = make_bn_ops();
    DEBUG_EXPECT_TRUE(CheckpointIO::load_into(path, dst).ok());
    DEBUG_EXPECT_TRUE(weights_equal(src, dst));
    auto* dst_bn = dynamic_cast<operators::BatchNormOperator*>(dst[1].get());
    DEBUG_EXPECT_TRUE(dst_bn != nullptr);
    if (dst_bn) {
        const auto& rm = dst_bn->running_mean();
        const auto& rv = dst_bn->running_var();
        DEBUG_EXPECT_EQ(rm.size(), static_cast<size_t>(4));
        DEBUG_EXPECT_EQ(rv.size(), static_cast<size_t>(4));
        for (size_t k = 0; k < 4 && k < rm.size(); ++k) {
            DEBUG_EXPECT_FLOAT_EQ(rm[k], bn_running_mean()[k], 1e-6f);
        }
        for (size_t k = 0; k < 4 && k < rv.size(); ++k) {
            DEBUG_EXPECT_FLOAT_EQ(rv[k], bn_running_var()[k], 1e-6f);
        }
    }
}

// 旧 ONNX 文件兼容：无 running initializer（两者皆缺）时静默跳过，加载不报错
DEBUG_TEST_F(checkpoint_fixture, onnx_bn_missing_running_skips) {
    const std::string path = "tmp_ckpt_bn_legacy.onnx";
    auto src = make_bn_ops();
    fill_distinct_weights(src);
    DEBUG_EXPECT_TRUE(CheckpointIO::save_onnx(src, path).ok());

    // 手工剔除 running initializer 模拟旧文件，再用 writer 回写
    auto parsed = parser::onnx::parse_from_file(path);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (parsed.ok()) {
        auto& m = parsed.value();
        auto& inits = m.graph->initializer;
        inits.erase(std::remove_if(inits.begin(), inits.end(),
                                   [](const parser::onnx::tensor& t) {
                                       return t.name.find("_running_") != std::string::npos;
                                   }),
                    inits.end());
        DEBUG_EXPECT_TRUE(parser::onnx::to_file(m, path).ok());

        auto dst = make_bn_ops();
        DEBUG_EXPECT_TRUE(CheckpointIO::load_into(path, dst).ok());
        DEBUG_EXPECT_TRUE(weights_equal(src, dst));
        // running 统计保持默认（mean=0, var=1）
        auto* dst_bn = dynamic_cast<operators::BatchNormOperator*>(dst[1].get());
        DEBUG_EXPECT_TRUE(dst_bn != nullptr);
        if (dst_bn) {
            DEBUG_EXPECT_FLOAT_EQ(dst_bn->running_mean()[0], 0.0f, 1e-6f);
            DEBUG_EXPECT_FLOAT_EQ(dst_bn->running_var()[0], 1.0f, 1e-6f);
        }
    }
}

// 只存在一个 running initializer → 文件损坏语义，返回 serialization_error
DEBUG_TEST_F(checkpoint_fixture, onnx_bn_partial_running_fails) {
    const std::string path = "tmp_ckpt_bn_partial.onnx";
    auto src = make_bn_ops();
    fill_distinct_weights(src);
    DEBUG_EXPECT_TRUE(CheckpointIO::save_onnx(src, path).ok());

    auto parsed = parser::onnx::parse_from_file(path);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (parsed.ok()) {
        auto& m = parsed.value();
        auto& inits = m.graph->initializer;
        inits.erase(std::remove_if(inits.begin(), inits.end(),
                                   [](const parser::onnx::tensor& t) {
                                       return t.name == "op_1_running_var";
                                   }),
                    inits.end());
        DEBUG_EXPECT_TRUE(parser::onnx::to_file(m, path).ok());

        auto dst = make_bn_ops();
        auto loaded = CheckpointIO::load_into(path, dst);
        DEBUG_EXPECT_TRUE(!loaded.ok());
        DEBUG_EXPECT_TRUE(loaded.error() == mylib::error_code::serialization_error);
    }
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
    // save_onnx 现为 4 参（末位 ctx 默认）——函数指针类型不再匹配 std::function，
    // 经 lambda 收窄回 3 参（ctx=nullptr，与旧版行为一致）
    run_metadata_roundtrip(path, [](const std::vector<std::shared_ptr<OperatorBase>>& ops,
                                    const std::string& p,
                                    const CheckpointMetadata* m) {
        return CheckpointIO::save_onnx(ops, p, m);
    });
}

// ── A+D 方案：OnnxSaveContext（mylib_config 内嵌 + connections 真实父边）──

// 计算节点的数据输入数（无对应 initializer 的 input，即数据边而非权重）
size_t count_data_inputs(const parser::onnx::node& n, const parser::onnx::graph& g) {
    size_t cnt = 0;
    for (const auto& in : n.input) {
        if (!g.get_initializer(in)) ++cnt;
    }
    return cnt;
}

// 用例 a)：save_onnx 带 ctx → metadata 含 mylib_config，ConfigParser::parse_json
// 重建后 operators/connections/loss/dataset/operator_fusion 等价；权重回读不回归
DEBUG_TEST_F(checkpoint_fixture, onnx_ctx_mylib_config_roundtrip) {
    const std::string path = "tmp_ckpt_ctx.onnx";
    auto src = make_dense_ops();
    fill_distinct_weights(src);

    // resolved 风格 NetworkConfig（与 ops 对应的 2 个 dense + 连接/loss/dataset/融合开关）
    NetworkConfig cfg;
    cfg.name = "ctx_net";
    cfg.version = "1.2.3";
    OperatorConfig o0;
    o0.type = "dense";
    o0.name = "d0";
    o0.params["in_features"] = 3;
    o0.params["out_features"] = 4;
    o0.params["bias"] = true;
    OperatorConfig o1;
    o1.type = "dense";
    o1.name = "d1";
    o1.params["in_features"] = 4;
    o1.params["out_features"] = 2;
    cfg.operators = {o0, o1};
    cfg.connections = {{"input", "d0", -1}, {"d0", "d1", -1}};
    cfg.loss.type = "mse";
    cfg.loss.params["eps"] = 1e-7;
    cfg.dataset.type = "ndjson";
    cfg.dataset.img_size = 640;
    cfg.dataset.path = "data/train.ndjson";
    cfg.operator_fusion = false;

    std::vector<std::string> names = {"d0", "d1"};
    std::vector<Connection> conns = cfg.connections;
    OnnxSaveContext ctx;
    ctx.config = &cfg;
    ctx.operator_names = &names;
    ctx.connections = &conns;

    DEBUG_EXPECT_TRUE(CheckpointIO::save_onnx(src, path, nullptr, &ctx).ok());

    auto parsed = parser::onnx::parse_from_file(path);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (parsed.ok()) {
        const std::string* jc = parsed.value().get_metadata("mylib_config");
        DEBUG_EXPECT_TRUE(jc != nullptr && !jc->empty());
        if (jc) {
            auto back = ConfigParser::parse_json(*jc);
            DEBUG_EXPECT_TRUE(back.ok());
            if (back.ok()) {
                const NetworkConfig& b = back.value();
                DEBUG_EXPECT_EQ(b.name, cfg.name);
                DEBUG_EXPECT_EQ(b.version, cfg.version);
                DEBUG_EXPECT_EQ(b.operators.size(), cfg.operators.size());
                if (b.operators.size() == cfg.operators.size()) {
                    for (size_t k = 0; k < cfg.operators.size(); ++k) {
                        DEBUG_EXPECT_EQ(b.operators[k].name, cfg.operators[k].name);
                        DEBUG_EXPECT_EQ(b.operators[k].type, cfg.operators[k].type);
                        DEBUG_EXPECT_EQ(b.operators[k].params.size(),
                                        cfg.operators[k].params.size());
                    }
                    // 关键字段抽查：int / bool 参数回读类型与值一致
                    auto it0 = b.operators[0].params.find("out_features");
                    DEBUG_EXPECT_TRUE(it0 != b.operators[0].params.end());
                    if (it0 != b.operators[0].params.end()) {
                        auto* v = std::any_cast<int>(&it0->second);
                        DEBUG_EXPECT_TRUE(v != nullptr && *v == 4);
                    }
                    auto it1 = b.operators[0].params.find("bias");
                    DEBUG_EXPECT_TRUE(it1 != b.operators[0].params.end());
                    if (it1 != b.operators[0].params.end()) {
                        auto* vb = std::any_cast<bool>(&it1->second);
                        DEBUG_EXPECT_TRUE(vb != nullptr && *vb == true);
                    }
                }
                DEBUG_EXPECT_EQ(b.connections.size(), cfg.connections.size());
                if (b.connections.size() == cfg.connections.size()) {
                    for (size_t k = 0; k < cfg.connections.size(); ++k) {
                        DEBUG_EXPECT_EQ(b.connections[k].from, cfg.connections[k].from);
                        DEBUG_EXPECT_EQ(b.connections[k].to, cfg.connections[k].to);
                        DEBUG_EXPECT_EQ(b.connections[k].input_index,
                                        cfg.connections[k].input_index);
                    }
                }
                DEBUG_EXPECT_EQ(b.loss.type, cfg.loss.type);
                DEBUG_EXPECT_EQ(b.dataset.type, cfg.dataset.type);
                DEBUG_EXPECT_EQ(b.dataset.img_size, cfg.dataset.img_size);
                DEBUG_EXPECT_EQ(b.dataset.path, cfg.dataset.path);
                // operator_fusion 落盘 + 回读（json_to_config 新增分支）
                DEBUG_EXPECT_TRUE(b.operator_fusion == false);
            }
        }
        // D 同时生效：两节点线性连接下 d1 的数据边 = op_0_out（父边来自 connections）
        const auto* g = parsed.value().graph.get();
        DEBUG_EXPECT_TRUE(g != nullptr && g->node.size() == 2);
        if (g && g->node.size() == 2 && g->node[0] && g->node[1]) {
            DEBUG_EXPECT_EQ(g->node[0]->input[0], std::string("input"));
            DEBUG_EXPECT_EQ(g->node[1]->input[0], std::string("op_0_out"));
        }
    }

    // 权重回读不回归
    auto dst = make_dense_ops();
    DEBUG_EXPECT_TRUE(CheckpointIO::load_into(path, dst).ok());
    DEBUG_EXPECT_TRUE(weights_equal(src, dst));
}

// 用例 b)：多输入图（3 算子：input→d0, input→d1, d0→d2(idx0), d1→d2(idx1)）→
// concat 类节点 op_2 的数据边数量为 2（非仅 1）；load 按约定名回填兼容
DEBUG_TEST_F(checkpoint_fixture, onnx_multi_input_parent_edges) {
    const std::string path = "tmp_ckpt_multi.onnx";
    std::vector<std::shared_ptr<OperatorBase>> src;
    src.push_back(std::make_shared<operators::DenseOperator>(3, 4));   // op_0 d0
    src.push_back(std::make_shared<operators::DenseOperator>(3, 4));   // op_1 d1
    src.push_back(std::make_shared<operators::DenseOperator>(4, 2));   // op_2 d2（两路输入）
    fill_distinct_weights(src);

    std::vector<std::string> names = {"d0", "d1", "d2"};
    std::vector<Connection> conns = {
        {"input", "d0", -1},
        {"input", "d1", -1},
        {"d0", "d2", 0},
        {"d1", "d2", 1},
    };
    OnnxSaveContext ctx;
    ctx.config = nullptr;          // 只测 D（父边），不写 mylib_config
    ctx.operator_names = &names;
    ctx.connections = &conns;

    DEBUG_EXPECT_TRUE(CheckpointIO::save_onnx(src, path, nullptr, &ctx).ok());

    auto parsed = parser::onnx::parse_from_file(path);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (parsed.ok()) {
        // 无 config → 不写 mylib_config 键（A 与 D 独立）
        DEBUG_EXPECT_TRUE(parsed.value().get_metadata("mylib_config") == nullptr);
        const auto* g = parsed.value().graph.get();
        DEBUG_EXPECT_TRUE(g != nullptr && g->node.size() == 3);
        if (g && g->node.size() == 3 && g->node[0] && g->node[1] && g->node[2]) {
            // 首层两节点：各 1 条数据边（外部 input）
            DEBUG_EXPECT_EQ(count_data_inputs(*g->node[0], *g), static_cast<size_t>(1));
            DEBUG_EXPECT_EQ(count_data_inputs(*g->node[1], *g), static_cast<size_t>(1));
            DEBUG_EXPECT_EQ(g->node[0]->input[0], std::string("input"));
            DEBUG_EXPECT_EQ(g->node[1]->input[0], std::string("input"));
            // 汇合节点 op_2：2 条数据边，按 input_index 升序 = op_0_out, op_1_out
            DEBUG_EXPECT_EQ(count_data_inputs(*g->node[2], *g), static_cast<size_t>(2));
            DEBUG_EXPECT_EQ(g->node[2]->input.size(), static_cast<size_t>(4)); // 2 数据 + 2 权重
            DEBUG_EXPECT_EQ(g->node[2]->input[0], std::string("op_0_out"));
            DEBUG_EXPECT_EQ(g->node[2]->input[1], std::string("op_1_out"));
            DEBUG_EXPECT_EQ(g->node[2]->input[2], std::string("op_2_param_0"));
            DEBUG_EXPECT_EQ(g->node[2]->input[3], std::string("op_2_param_1"));
        }
    }

    // load 兼容：参数回填按约定名、不依赖 input 下标，权重回读一致
    std::vector<std::shared_ptr<OperatorBase>> dst;
    dst.push_back(std::make_shared<operators::DenseOperator>(3, 4));
    dst.push_back(std::make_shared<operators::DenseOperator>(3, 4));
    dst.push_back(std::make_shared<operators::DenseOperator>(4, 2));
    DEBUG_EXPECT_TRUE(CheckpointIO::load_into(path, dst).ok());
    DEBUG_EXPECT_TRUE(weights_equal(src, dst));
}

// 用例 c)：无 ctx 时行为与旧版一致（线性链、无 mylib_config 键）——旧文件兼容
DEBUG_TEST_F(checkpoint_fixture, onnx_no_ctx_is_legacy_linear) {
    const std::string path = "tmp_ckpt_noctx.onnx";
    auto src = make_dense_ops();
    fill_distinct_weights(src);

    DEBUG_EXPECT_TRUE(CheckpointIO::save_onnx(src, path).ok());

    auto parsed = parser::onnx::parse_from_file(path);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (parsed.ok()) {
        DEBUG_EXPECT_TRUE(parsed.value().get_metadata("mylib_config") == nullptr);
        const auto* g = parsed.value().graph.get();
        DEBUG_EXPECT_TRUE(g != nullptr && g->node.size() == 2);
        if (g && g->node.size() == 2 && g->node[0] && g->node[1]) {
            // 线性链：op_0 吃 input、op_1 吃 op_0_out；每节点恰 1 条数据边
            DEBUG_EXPECT_EQ(g->node[0]->input[0], std::string("input"));
            DEBUG_EXPECT_EQ(g->node[1]->input[0], std::string("op_0_out"));
            DEBUG_EXPECT_EQ(count_data_inputs(*g->node[0], *g), static_cast<size_t>(1));
            DEBUG_EXPECT_EQ(count_data_inputs(*g->node[1], *g), static_cast<size_t>(1));
        }
    }

    auto dst = make_dense_ops();
    DEBUG_EXPECT_TRUE(CheckpointIO::load_into(path, dst).ok());
    DEBUG_EXPECT_TRUE(weights_equal(src, dst));
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}