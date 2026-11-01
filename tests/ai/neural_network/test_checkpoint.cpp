// test_checkpoint.cpp - 检查点三格式 save/load 回环一致性测试
// 覆盖：json / yaml / onnx 三种格式各自 save→load 后权重数组一致

#include "debug/test.hpp"
#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/versioning/onnx/onnx_network_config.h"   // T1：单 onnx 重建入口
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/config/yolov8_presets.h"                 // T1：整图重建用例的配置源
#include "AI/neural_network/inference/inference_engine.h"             // T1：重建后前向一致性
#include "AI/neural_network/runtime/dag_builder.h"                    // T1：与训练导出同路径建 DAG
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/conv_bn_silu_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "parser/onnx/onnx_parser.h"
#include "parser/onnx/onnx_writer.h"

#include <vector>
#include <string>
#include <memory>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>
#include <functional>
#include <algorithm>
#include <filesystem>
#include <random>

using namespace AI::neural_network;

// 顶层存在同名 runtime 命名空间：显式限定避免与 ::runtime 歧义（T1 单 onnx 重建用例）
namespace nn_runtime = AI::neural_network::runtime;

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

// 清理本测试文件产出的 tmp_ckpt* 临时文件（写在 CWD；不清理会残留仓库根/build）
static void cleanup_tmp_ckpt_files() {
    std::error_code ec;
    std::vector<std::filesystem::path> victims;
    for (const auto& e : std::filesystem::directory_iterator(".", ec)) {
        std::error_code ec2;
        if (e.is_regular_file(ec2)) {
            const std::string name = e.path().filename().string();
            if (name.rfind("tmp_ckpt", 0) == 0) victims.push_back(e.path());
        }
    }
    for (const auto& p : victims) {
        std::error_code rc;
        std::filesystem::remove(p, rc);
    }
}

class checkpoint_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override { cleanup_tmp_ckpt_files(); }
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

// 用例：save 后 ONNX 里能找到 op_1_bn_0_running_mean/_var（新名，树内 1 BN ⇒ k=0）且值一致；load 回新实例后恢复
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
            const auto* t_mean = g->get_initializer("op_1_bn_0_running_mean");
            const auto* t_var = g->get_initializer("op_1_bn_0_running_var");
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
        // 本版 save 对顶层 BN（树内 1 个）写新名 op_1_bn_0_running_*——删 var 模拟独缺
        inits.erase(std::remove_if(inits.begin(), inits.end(),
                                   [](const parser::onnx::tensor& t) {
                                       return t.name == "op_1_bn_0_running_var";
                                   }),
                    inits.end());
        DEBUG_EXPECT_TRUE(parser::onnx::to_file(m, path).ok());

        auto dst = make_bn_ops();
        auto loaded = CheckpointIO::load_into(path, dst);
        DEBUG_EXPECT_TRUE(!loaded.ok());
        DEBUG_EXPECT_TRUE(loaded.error() == mylib::error_code::serialization_error);
    }
}

// ── 复合算子（conv_bn_silu）内部 BN 的 running 统计 ONNX 往返 ──

// 需要注册表（CBS 的 setup 经 create_sub 从注册表建 conv/bn/silu 子算子）
class checkpoint_cbs_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_built_in_registered(); }
    void tear_down() override { cleanup_tmp_ckpt_files(); }
};

// 单节点复合算子链：conv_bn_silu(in=3,out=4,k=3) —— 内部 BN 通道数 4
std::vector<std::shared_ptr<OperatorBase>> make_cbs_ops() {
    OperatorConfig cfg;
    cfg.type = "conv2d";   // CBS setup 只读结构 key，type 字段本身不参与
    cfg.params["in_channels"] = 3;
    cfg.params["out_channels"] = 4;
    cfg.params["kernel_size"] = 3;
    cfg.params["stride"] = 1;
    cfg.params["padding"] = 1;
    std::vector<std::shared_ptr<OperatorBase>> ops;
    auto cbs = std::make_shared<operators::ConvBnSiLUOperator>();
    auto r = cbs->setup(cfg);
    DEBUG_EXPECT_TRUE(r.ok());
    ops.push_back(std::move(cbs));
    return ops;
}

// 取复合算子内部 BN 子算子（subs 顺序 conv/bn/silu，setup 固定）
operators::BatchNormOperator* inner_bn(const std::shared_ptr<OperatorBase>& op) {
    auto* cbs = dynamic_cast<operators::ConvBnSiLUOperator*>(op.get());
    if (!cbs) return nullptr;
    const auto& subs = cbs->sub_operators();
    return subs.size() >= 2 ? dynamic_cast<operators::BatchNormOperator*>(subs[1].get())
                            : nullptr;
}

// ── C2f（多 BN 复合）测试构件 ──
// C2f n=1 结构：cv1(conv,bn,silu) + 1×bottleneck(conv,bn,silu,conv,bn,silu) + cv2(conv,bn,silu)
// ⇒ 树内 4 个 BN（cv1_bn + bn1_1 + bn1_2 + cv2_bn），通道数依次 out=6 / hidden=3×3
std::vector<std::shared_ptr<OperatorBase>> make_c2f_ops() {
    OperatorConfig cfg;
    cfg.type = "c2f";
    cfg.params["in_channels"] = 8;
    cfg.params["out_channels"] = 6;   // 须偶数（chunk(2)）
    cfg.params["n"] = 1;
    std::vector<std::shared_ptr<OperatorBase>> ops;
    auto c2f = std::make_shared<operators::C2fOperator>();
    auto r = c2f->setup(cfg);
    DEBUG_EXPECT_TRUE(r.ok());
    ops.push_back(std::move(c2f));
    return ops;
}

// 按 sub_operators 扁平序收集 C2f 内部 BN——C2f 子算子全为扁平序列（无嵌套复合），
// 该序与 save/load 的 collect_bn_in_tree DFS 序逐一同序（k 对位依赖此等价性）
std::vector<operators::BatchNormOperator*> c2f_inner_bns(
    const std::shared_ptr<OperatorBase>& op) {
    std::vector<operators::BatchNormOperator*> bns;
    auto* c2f = dynamic_cast<operators::C2fOperator*>(op.get());
    if (!c2f) return bns;
    for (const auto& sub : c2f->sub_operators()) {
        if (auto* bn = dynamic_cast<operators::BatchNormOperator*>(sub.get())) {
            bns.push_back(bn);
        }
    }
    return bns;
}

// 非平凡 running 值生成器（按 k、通道 j 区分，mean/var 量纲不同）
core::aligned_vector<float> c2f_bn_mean(size_t k, size_t ch) {
    core::aligned_vector<float> v(ch);
    for (size_t j = 0; j < ch; ++j) v[j] = 0.05f * static_cast<float>((k + 1) * (j + 3));
    return v;
}
core::aligned_vector<float> c2f_bn_var(size_t k, size_t ch) {
    core::aligned_vector<float> v(ch);
    for (size_t j = 0; j < ch; ++j) v[j] = 1.0f + 0.02f * static_cast<float>((k + 1) * (j + 5));
    return v;
}

// 复合算子内部 BN running 往返：set_running 塞非平凡统计 → save_onnx →
// 同构新实例 load_onnx_into → 内部 BN running 与写入逐位一致；且统计不挂节点 input
DEBUG_TEST_F(checkpoint_cbs_fixture, onnx_composite_bn_running_roundtrip) {
    const std::string path = "tmp_ckpt_cbs_bn.onnx";
    auto src = make_cbs_ops();
    DEBUG_EXPECT_EQ(src.size(), static_cast<size_t>(1));
    fill_distinct_weights(src);
    auto* src_bn = inner_bn(src[0]);
    DEBUG_EXPECT_TRUE(src_bn != nullptr);
    if (!src_bn) return;
    DEBUG_EXPECT_TRUE(src_bn->set_running(bn_running_mean(), bn_running_var()).ok());

    DEBUG_EXPECT_TRUE(CheckpointIO::save_onnx(src, path).ok());

    // 标准解析：新名 op_0_bn_0_running_*（树内 1 BN ⇒ k=0）存在且值相等、不挂节点 input
    auto parsed = parser::onnx::parse_from_file(path);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (parsed.ok()) {
        const auto* g = parsed.value().graph.get();
        DEBUG_EXPECT_TRUE(g != nullptr);
        if (g) {
            const auto* t_mean = g->get_initializer("op_0_bn_0_running_mean");
            const auto* t_var = g->get_initializer("op_0_bn_0_running_var");
            DEBUG_EXPECT_TRUE(t_mean != nullptr);
            DEBUG_EXPECT_TRUE(t_var != nullptr);
            if (t_mean && t_var) {
                std::vector<float> mean_vals, var_vals;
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
            }
            // running 统计不得挂进节点 input（否则破坏参数段校验）
            if (!g->node.empty() && g->node[0]) {
                bool has_running_input = false;
                for (const auto& in : g->node[0]->input) {
                    if (in.find("running_") != std::string::npos) has_running_input = true;
                }
                DEBUG_EXPECT_TRUE(!has_running_input);
            }
        }
    }

    // load 回同构新实例：权重与内部 BN running 均恢复
    auto dst = make_cbs_ops();
    DEBUG_EXPECT_TRUE(CheckpointIO::load_into(path, dst).ok());
    DEBUG_EXPECT_TRUE(weights_equal(src, dst));
    auto* dst_bn = inner_bn(dst[0]);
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

// 旧文件兼容（复合算子版）：无 running initializer（两者皆缺）→ 静默跳过，
// 加载成功、权重一致、内部 BN running 保持默认 0/1
DEBUG_TEST_F(checkpoint_cbs_fixture, onnx_composite_bn_missing_running_skips) {
    const std::string path = "tmp_ckpt_cbs_bn_legacy.onnx";
    auto src = make_cbs_ops();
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

        auto dst = make_cbs_ops();
        auto loaded = CheckpointIO::load_into(path, dst);
        DEBUG_EXPECT_TRUE(loaded.ok());
        DEBUG_EXPECT_TRUE(weights_equal(src, dst));
        auto* dst_bn = inner_bn(dst[0]);
        DEBUG_EXPECT_TRUE(dst_bn != nullptr);
        if (dst_bn) {
            DEBUG_EXPECT_FLOAT_EQ(dst_bn->running_mean()[0], 0.0f, 1e-6f);
            DEBUG_EXPECT_FLOAT_EQ(dst_bn->running_var()[0], 1.0f, 1e-6f);
        }
    }
}

// ── C2f 多 BN 正向往返（症状闭环锚）：4 对新名写出 → 载回逐 BN 回填逐位一致 ──
DEBUG_TEST_F(checkpoint_cbs_fixture, onnx_multibn_composite_running_roundtrip) {
    const std::string path = "tmp_ckpt_c2f_bn.onnx";
    auto src = make_c2f_ops();
    auto src_bns = c2f_inner_bns(src[0]);
    // 前提断言：C2f n=1 ⇒ 树内 4 个 BN（结构若变此断言先红，防用例失去区分力）
    DEBUG_EXPECT_EQ(src_bns.size(), static_cast<size_t>(4));
    if (src_bns.size() != 4) return;
    // 按 DFS（=sub 扁平）序逐 BN set_running 非平凡统计
    for (size_t k = 0; k < src_bns.size(); ++k) {
        const size_t ch = src_bns[k]->running_mean().size();
        DEBUG_EXPECT_TRUE(ch > 0);
        DEBUG_EXPECT_TRUE(src_bns[k]->set_running(c2f_bn_mean(k, ch),
                                                  c2f_bn_var(k, ch)).ok());
    }
    fill_distinct_weights(src);

    auto saved = CheckpointIO::save_onnx(src, path);
    DEBUG_EXPECT_TRUE(saved.ok());
    if (!saved.ok()) {
        std::cout << "[C2f] save_onnx 失败: " << saved.message() << std::endl;
        return;
    }

    auto parsed = parser::onnx::parse_from_file(path);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (parsed.ok()) {
        const auto* g = parsed.value().graph.get();
        DEBUG_EXPECT_TRUE(g != nullptr);
        if (g) {
            // 4 对新名 initializer 逐对存在且值 = 设入值
            for (size_t k = 0; k < 4; ++k) {
                const std::string ks = std::to_string(k);
                const auto* tm = g->get_initializer("op_0_bn_" + ks + "_running_mean");
                const auto* tv = g->get_initializer("op_0_bn_" + ks + "_running_var");
                DEBUG_EXPECT_TRUE(tm != nullptr);
                DEBUG_EXPECT_TRUE(tv != nullptr);
                if (tm && tv) {
                    std::vector<float> mv, vv;
                    DEBUG_EXPECT_TRUE(tm->to_floats(mv));
                    DEBUG_EXPECT_TRUE(tv->to_floats(vv));
                    const size_t ch = src_bns[k]->running_mean().size();
                    DEBUG_EXPECT_EQ(mv.size(), ch);
                    DEBUG_EXPECT_EQ(vv.size(), ch);
                    for (size_t j = 0; j < ch && j < mv.size(); ++j) {
                        DEBUG_EXPECT_FLOAT_EQ(mv[j], src_bns[k]->running_mean()[j], 1e-6f);
                    }
                    for (size_t j = 0; j < ch && j < vv.size(); ++j) {
                        DEBUG_EXPECT_FLOAT_EQ(vv[j], src_bns[k]->running_var()[j], 1e-6f);
                    }
                }
            }
            // 本版 save 不再写旧名：断言无 op_0_running_* 残留
            DEBUG_EXPECT_TRUE(g->get_initializer("op_0_running_mean") == nullptr);
            DEBUG_EXPECT_TRUE(g->get_initializer("op_0_running_var") == nullptr);
        }
    }

    // 载回同构 C2f：权重一致 + 按 DFS 序逐 BN running 逐位一致
    auto dst = make_c2f_ops();
    auto loaded = CheckpointIO::load_into(path, dst);
    DEBUG_EXPECT_TRUE(loaded.ok());
    DEBUG_EXPECT_TRUE(weights_equal(src, dst));
    auto dst_bns = c2f_inner_bns(dst[0]);
    DEBUG_EXPECT_EQ(dst_bns.size(), static_cast<size_t>(4));
    for (size_t k = 0; k < 4 && k < dst_bns.size(); ++k) {
        const auto& rm = dst_bns[k]->running_mean();
        const auto& rv = dst_bns[k]->running_var();
        const size_t ch = src_bns[k]->running_mean().size();
        DEBUG_EXPECT_EQ(rm.size(), ch);
        DEBUG_EXPECT_EQ(rv.size(), ch);
        for (size_t j = 0; j < ch && j < rm.size(); ++j) {
            DEBUG_EXPECT_FLOAT_EQ(rm[j], src_bns[k]->running_mean()[j], 1e-6f);
        }
        for (size_t j = 0; j < ch && j < rv.size(); ++j) {
            DEBUG_EXPECT_FLOAT_EQ(rv[j], src_bns[k]->running_var()[j], 1e-6f);
        }
    }
}

// ── 旧名回兼容（1）：单 BN 树仅含旧名 op_0_running_* → load 回填成功 ──
// 覆盖 HEAD 历史导出（顶层 BN 用旧名）与上一轮未发布单 BN 复合文件。
DEBUG_TEST_F(checkpoint_cbs_fixture, onnx_legacy_single_bn_name_backcompat) {
    const std::string path = "tmp_ckpt_legacy_single.onnx";
    auto src = make_cbs_ops();
    fill_distinct_weights(src);
    auto* src_bn = inner_bn(src[0]);
    DEBUG_EXPECT_TRUE(src_bn != nullptr);
    if (!src_bn) return;
    DEBUG_EXPECT_TRUE(src_bn->set_running(bn_running_mean(), bn_running_var()).ok());
    DEBUG_EXPECT_TRUE(CheckpointIO::save_onnx(src, path).ok());

    // 把新名改回旧名，模拟历史导出文件
    auto parsed = parser::onnx::parse_from_file(path);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    {
        auto& inits = parsed.value().graph->initializer;
        bool ren_mean = false, ren_var = false;
        for (auto& t : inits) {
            if (t.name == "op_0_bn_0_running_mean") {
                t.name = "op_0_running_mean"; ren_mean = true;
            } else if (t.name == "op_0_bn_0_running_var") {
                t.name = "op_0_running_var"; ren_var = true;
            }
        }
        DEBUG_EXPECT_TRUE(ren_mean && ren_var);
        DEBUG_EXPECT_TRUE(parser::onnx::to_file(parsed.value(), path).ok());
    }

    auto dst = make_cbs_ops();
    DEBUG_EXPECT_TRUE(CheckpointIO::load_into(path, dst).ok());
    DEBUG_EXPECT_TRUE(weights_equal(src, dst));
    auto* dst_bn = inner_bn(dst[0]);
    DEBUG_EXPECT_TRUE(dst_bn != nullptr);
    if (dst_bn) {
        for (size_t k = 0; k < 4; ++k) {
            DEBUG_EXPECT_FLOAT_EQ(dst_bn->running_mean()[k], bn_running_mean()[k], 1e-6f);
            DEBUG_EXPECT_FLOAT_EQ(dst_bn->running_var()[k], bn_running_var()[k], 1e-6f);
        }
    }
}

// ── 旧名回兼容（2）：旧名 + 树内 4 BN → 报错（防御手造坏文件，语义同上一轮）──
DEBUG_TEST_F(checkpoint_cbs_fixture, onnx_legacy_multi_bn_name_fails) {
    const std::string path = "tmp_ckpt_legacy_multi.onnx";
    auto src = make_c2f_ops();
    fill_distinct_weights(src);
    DEBUG_EXPECT_TRUE(CheckpointIO::save_onnx(src, path).ok());

    // 删全部新名 running，改挂一对旧名（手造：旧名 + 多 BN 树）
    auto parsed = parser::onnx::parse_from_file(path);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    {
        auto& inits = parsed.value().graph->initializer;
        inits.erase(std::remove_if(inits.begin(), inits.end(),
                                   [](const parser::onnx::tensor& t) {
                                       return t.name.find("_running_") != std::string::npos;
                                   }),
                    inits.end());
        parser::onnx::tensor tm;
        tm.dims.push_back(1);
        tm.data_type = static_cast<int32_t>(parser::onnx::data_type::float_);
        tm.name = "op_0_running_mean";
        tm.has_raw = true;
        tm.raw_data.resize(sizeof(float));
        const float v = 0.5f;
        std::memcpy(tm.raw_data.data(), &v, sizeof(float));
        parser::onnx::tensor tv = tm;
        tv.name = "op_0_running_var";
        inits.push_back(std::move(tm));
        inits.push_back(std::move(tv));
        DEBUG_EXPECT_TRUE(parser::onnx::to_file(parsed.value(), path).ok());
    }

    auto dst = make_c2f_ops();
    auto loaded = CheckpointIO::load_into(path, dst);
    DEBUG_EXPECT_TRUE(!loaded.ok());
    DEBUG_EXPECT_TRUE(loaded.error() == mylib::error_code::serialization_error);
}

// ── 新名缺 k 报错：4 BN 树只留 k=0,1,2 → 缺 bn_3 → 报错且消息含 bn_3 ──
DEBUG_TEST_F(checkpoint_cbs_fixture, onnx_multibn_missing_k_fails) {
    const std::string path = "tmp_ckpt_c2f_missing_k.onnx";
    auto src = make_c2f_ops();
    fill_distinct_weights(src);
    DEBUG_EXPECT_TRUE(CheckpointIO::save_onnx(src, path).ok());

    auto parsed = parser::onnx::parse_from_file(path);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    {
        auto& inits = parsed.value().graph->initializer;
        inits.erase(std::remove_if(inits.begin(), inits.end(),
                                   [](const parser::onnx::tensor& t) {
                                       return t.name == "op_0_bn_3_running_mean" ||
                                              t.name == "op_0_bn_3_running_var";
                                   }),
                    inits.end());
        DEBUG_EXPECT_TRUE(parser::onnx::to_file(parsed.value(), path).ok());
    }

    auto dst = make_c2f_ops();
    auto loaded = CheckpointIO::load_into(path, dst);
    DEBUG_EXPECT_TRUE(!loaded.ok());
    DEBUG_EXPECT_TRUE(loaded.error() == mylib::error_code::serialization_error);
    DEBUG_EXPECT_TRUE(loaded.message().find("bn_3") != std::string::npos);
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

// ── T1：单 onnx 重建 NetworkConfig（无外部 _config.json）与带 json 路径的一致性 ──

// 构造一份 resolved 风格的 yolov8 小网配置（融合前后结构完整、nc 已解析）
NetworkConfig make_rebuild_config(int img_size, int nc) {
    auto parsed = ConfigParser::parse_json(yolov8::presets::YOLOV8_SMALL_JSON);
    DEBUG_EXPECT_TRUE(parsed.ok());
    NetworkConfig cfg = parsed.ok() ? parsed.value() : NetworkConfig{};
    cfg.dataset.img_size = img_size;
    for (auto& op : cfg.operators) {
        if (op.type == "detect_head") op.params["num_classes"] = nc;
    }
    return cfg;
}

// 用固定种子给算子链填非平凡权重（避免全零输出让一致性断言形同虚设）
void seed_operator_weights(const std::vector<std::shared_ptr<OperatorBase>>& ops,
                           unsigned seed) {
    std::mt19937 rng(seed);
    for (auto& op : ops) DEBUG_EXPECT_TRUE(op->init_params(rng).ok());
}

// 一致性比对：逐元素 |a-b| ≤ 1e-5
bool tensors_close(const Tensor& a, const Tensor& b, float tol) {
    if (a.size() != b.size()) return false;
    const auto& va = a.values();
    const auto& vb = b.values();
    for (size_t i = 0; i < va.size(); ++i) {
        if (std::fabs(va[i] - vb[i]) > tol) return false;
    }
    return true;
}

// 删除外部 _config.json 后：单 onnx → load_network_config_from_onnx 重建 → 建图 →
// 加载权重 → 前向；与"带 json 路径"的输出逐元素 ≤1e-5
DEBUG_TEST_F(checkpoint_cbs_fixture, onnx_self_rebuild_without_external_json) {
    const std::string onnx_path = "tmp_ckpt_rebuild.onnx";
    const std::string json_path = "tmp_ckpt_rebuild_config.json";
    const int img_size = 64;
    const int nc = 5;

    // 1. resolved 配置 → 建 DAG（与训练导出同路径）→ 填权重 → 带 ctx 导出 onnx
    NetworkConfig cfg = make_rebuild_config(img_size, nc);
    auto dag_res = nn_runtime::DAGBuilder::build(cfg);
    DEBUG_EXPECT_TRUE(dag_res.ok());
    if (!dag_res.ok()) { std::cout << dag_res.message() << std::endl; return; }
    const auto& dag = *dag_res.value();
    seed_operator_weights(dag.operators, 20261101u);

    OnnxSaveContext ctx;
    ctx.config = &cfg;
    ctx.operator_names = &dag.operator_names;
    ctx.connections = &dag.connections;
    auto saved = CheckpointIO::save_onnx(dag.operators, onnx_path, nullptr, &ctx);
    DEBUG_EXPECT_TRUE(saved.ok());
    if (!saved.ok()) { std::cout << saved.message() << std::endl; return; }

    // 2. 外部结构配置落盘（模拟训练侧 <name>_config.json）
    auto json_res = ConfigParser::to_json(cfg);
    DEBUG_EXPECT_TRUE(json_res.ok());
    if (!json_res.ok()) return;
    {
        std::ofstream out(json_path, std::ios::binary);
        out << json_res.value();
        out.flush();
        DEBUG_EXPECT_TRUE(out.good());
    }

    // 3. 路径 A：带 json 建图 → 载 onnx 权重 → 前向
    auto cfg_a = ConfigParser::parse_network(json_path);
    DEBUG_EXPECT_TRUE(cfg_a.ok());
    if (!cfg_a.ok()) { std::cout << cfg_a.message() << std::endl; return; }
    inference::InferenceEngine engine_a;
    DEBUG_EXPECT_TRUE(engine_a.build_dag(cfg_a.value()).ok());
    engine_a.set_training(false);
    DEBUG_EXPECT_TRUE(engine_a.load(onnx_path).ok());
    Tensor input({1, 3, static_cast<size_t>(img_size), static_cast<size_t>(img_size)});
    auto out_a = engine_a.forward_dag({input});
    DEBUG_EXPECT_TRUE(out_a.ok());
    if (!out_a.ok()) { std::cout << out_a.message() << std::endl; return; }
    DEBUG_EXPECT_EQ(out_a.value().size(), static_cast<size_t>(1));

    // 4. 删除外部 json —— 之后只剩单 onnx
    {
        std::error_code ec;
        DEBUG_EXPECT_TRUE(std::filesystem::remove(json_path, ec));
    }
    DEBUG_EXPECT_TRUE(!std::filesystem::exists(json_path));

    // 5. 路径 B：单 onnx 重建配置 → 建图 → 载权重 → 前向
    auto rebuilt = versioning::onnx::load_network_config_from_onnx(onnx_path);
    DEBUG_EXPECT_TRUE(rebuilt.ok());
    if (!rebuilt.ok()) { std::cout << rebuilt.message() << std::endl; return; }
    DEBUG_EXPECT_EQ(rebuilt.value().operators.size(), cfg.operators.size());
    DEBUG_EXPECT_EQ(rebuilt.value().connections.size(), cfg.connections.size());
    DEBUG_EXPECT_EQ(rebuilt.value().name, cfg.name);

    inference::InferenceEngine engine_b;
    DEBUG_EXPECT_TRUE(engine_b.build_dag(rebuilt.value()).ok());
    engine_b.set_training(false);
    DEBUG_EXPECT_TRUE(engine_b.load(onnx_path).ok());
    auto out_b = engine_b.forward_dag({input});
    DEBUG_EXPECT_TRUE(out_b.ok());
    if (!out_b.ok()) { std::cout << out_b.message() << std::endl; return; }
    DEBUG_EXPECT_EQ(out_b.value().size(), static_cast<size_t>(1));
    if (out_a.value().empty() || out_b.value().empty()) return;

    // 6. 两路径输出一致（≤1e-5）且非平凡（防全零假通过）
    std::cout << "[单 onnx 重建] A.size=" << out_a.value()[0].size()
              << " B.size=" << out_b.value()[0].size() << std::endl;
    DEBUG_EXPECT_TRUE(tensors_close(out_a.value()[0], out_b.value()[0], 1e-5f));
    const auto& va = out_a.value()[0].values();
    bool non_trivial = false;
    for (float v : va) {
        if (std::fabs(v) > 1e-6f) { non_trivial = true; break; }
    }
    DEBUG_EXPECT_TRUE(non_trivial);
}

// 无内嵌 mylib_config（旧版/外部导出）→ 确定性错误，不返回"看似可用"的空配置
DEBUG_TEST_F(checkpoint_cbs_fixture, onnx_load_config_without_embedded_fails) {
    const std::string path = "tmp_ckpt_noconfig.onnx";
    auto ops = make_dense_ops();
    fill_distinct_weights(ops);
    DEBUG_EXPECT_TRUE(CheckpointIO::save_onnx(ops, path).ok());   // 无 ctx ⇒ 无 mylib_config 键

    auto rebuilt = versioning::onnx::load_network_config_from_onnx(path);
    DEBUG_EXPECT_TRUE(!rebuilt.ok());
    DEBUG_EXPECT_TRUE(rebuilt.error() == mylib::error_code::serialization_error);
    DEBUG_EXPECT_TRUE(rebuilt.message().find("mylib_config") != std::string::npos);

    // 文件本身不存在时走 parse_error，而不是崩溃/静默成功
    auto missing = versioning::onnx::load_network_config_from_onnx("tmp_ckpt_no_such_file.onnx");
    DEBUG_EXPECT_TRUE(!missing.ok());
    DEBUG_EXPECT_TRUE(missing.error() == mylib::error_code::parse_error);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
