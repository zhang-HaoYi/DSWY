// test_onnx_standard_export.cpp - T2 标准算子图双形态导出验收测试
//
// 覆盖方案 T2 的五条质量门（对应 `2026-11-01-infer-v1v2-parallel-and-onnx-protocol.md`
// §6 T2）：
// 1. **标准图能被自家 parser 完整读回，节点拓扑有序**
//    → `standard_graph_parses_and_is_topological`：落盘 → `parser::onnx::parse_from_file`
//      读回 → 用测试侧**独立实现**的「每条边的源节点先于汇节点」扫描（不依赖被测模块的
//      自校验函数）+ `graph_ir::validate_standard_graph` 双向确认；并断言每个节点引用的
//      张量都有提供者、每个 initializer 都有节点引用；
// 2. **算子类型直方图落在允许集合内 / 总参数量 / DFL 锚点**
//    → `ultralytics_histogram_param_accounting_and_dfl_anchor`：与仓内真实
//      `tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx` 对拍；允许集合的依据写
//      在 `graph_ir::allowed_std_ops()` 与 `onnx_export.md §3.4`；参数量断言写成对**本模型
//      自己**的结构恒等式（不是把数字调松），并逐项断言与源的差额账（§8.1 的每个 delta
//      与引用的源节点号都在这里机器校验）；
// 3. **权重重排后与源 ultralytics 张量逐位相等**
//    → `weights_bit_equal_to_source_ultralytics`：用自家 parser 读源 initializer，
//      与本模型标准图按名字抽样逐位（std::memcmp）比对；
// 4. **映射表 config 声明与真实导出行为绑定**（质量轮观察③）
//    → `config_requirement_matches_real_export_behavior`：人工期望表 vs
//      `op_expand_rule::required_config`；并对 direct 类型真实调用导出（ctx=nullptr）
//      证明只有 activation(leaky_relu) 与 c2f 必须读 config，其余不读；
// 5. **双形态并存不破坏 T1 断言**
//    → `dual_form_keeps_fused_form_and_forward`：融合图仍可 `load_network_config_from_onnx`
//      重建 → 建网 → 载权重 → 前向；与「直接用原 config」的前向输出 ≤1e-5；
// 6. **展开规则不漂移**（T2 自身的一致性要求，非质量门原文）
//    → `expand_sequence_matches_every_emitted_node`：逐内部算子比对实际产出的标准算子
//      序列与 `graph_ir::expand_sequence`；
//    → `rule_table_covers_all_types_and_unsupported_fail_loudly`：映射表覆盖 T1 属性表的
//      全部内部类型；unsupported 类型给确定性错误（不静默丢弃）。
//
// 全部用例只读仓内样板文件、零外部依赖（方案 C6：不引入 onnxruntime），临时产物写在
// CWD（`tmp_onnx_std*`），tear_down 清理。
//
// **真实模型依赖与 skip 语义**：上面第 2、3 条用例读的 `yolov8n.onnx` 与 office 模型目录
// 位于 `.gitignore` 的 `res/` 规则下，**不入库**（clean clone 必然没有）。缺失时这两个用例
// 打印 `[SKIP] 真实模型不存在：<路径>（该文件未入库，需要时从备份/训练产物放入）` 后
// return（不执行断言），并由 `main` 统一返回「资产缺失跳过码」77
// （见 asset_skip.h）：`tests/ai/neural_network/CMakeLists.txt` 对该目标设了
// `SKIP_RETURN_CODE 77` ⇒ CTest 记 **Skipped**（既非 Passed 也非 Failed）。
// 置位 `MYLIB_REQUIRE_ASSETS`（任意非空值）时同一缺失情形改为返回失败码 1 并打印
// `[REQUIRE-ASSETS]` 原因 ⇒ CTest 记 **Failed**。资产就位时照旧跑完全部断言。

#include "debug/test.hpp"
#include "asset_skip.h"

#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/channel_slice_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/operators/elementwise_add_operator.h"
#include "AI/neural_network/operators/pooling_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/versioning/onnx/graph_ir.h"
#include "AI/neural_network/versioning/onnx/onnx_network_config.h"
#include "AI/neural_network/versioning/onnx/onnx_selfdesc.h"
#include "AI/neural_network/versioning/onnx/standard_exporter.h"
#include "parser/onnx/onnx_parser.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace AI::neural_network;

// 标准图子模块（顶层另有 ::runtime / ::parser 命名空间，统一用别名避免歧义）
namespace onnx_std = AI::neural_network::versioning::onnx;
namespace nn_runtime = AI::neural_network::runtime;

// ==============================================================================
// 夹具
// ==============================================================================

static void cleanup_tmp_onnx_std_files() {
    std::error_code ec;
    std::vector<std::filesystem::path> victims;
    for (const auto& e : std::filesystem::directory_iterator(".", ec)) {
        std::error_code ec2;
        if (e.is_regular_file(ec2)) {
            const std::string name = e.path().filename().string();
            if (name.rfind("tmp_onnx_std", 0) == 0) victims.push_back(e.path());
        }
    }
    for (const auto& p : victims) {
        std::error_code rc;
        std::filesystem::remove(p, rc);
    }
}

class onnx_std_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_built_in_registered(); }
    void tear_down() override { cleanup_tmp_onnx_std_files(); }
};

namespace {

// 仓内路径（SOURCE_DIR 由 CMake 以编译定义提供）
std::string source_path(const std::string& rel) {
    return std::string(SOURCE_DIR) + "/" + rel;
}

// 仓内真实 ultralytics 样板（只读；**不在库内**：`.gitignore` 的 `res/` 规则忽略，
// clean clone 必然缺失 ⇒ 依赖它的用例显式 skip，不硬红也不伪造断言）
const char* kSourceUltralytics =
    "tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx";
// 离线脚本 convert_yolov8n.py 的**配对**产物目录（库内融合图 + 库内排序的 config；只读，
// 同样被 `res/` 忽略）。配对口径：同级的 `yolov8n-office/` 现为官方模型直出，只有
// `yolov8n-office.onnx`、没有 config ⇒ 不能配对；只有 `-old/` 两件套齐备。
const char* kOfficeDir = "examples/yolov8_demo/res/models/yolov8n-office-old";
// 配对的两件套，文件名与目录名同前缀
const char* kOfficeOnnx = "yolov8n-office-old.onnx";
const char* kOfficeCfg = "yolov8n-office-old_config.json";

// 真实模型依赖集合（`res/` 被 `/.gitignore` 忽略 ⇒ clean clone 必然缺失）
std::vector<std::string> real_model_paths() {
    return {
        source_path(kSourceUltralytics),
        source_path(std::string(kOfficeDir) + "/" + kOfficeOnnx),
        source_path(std::string(kOfficeDir) + "/" + kOfficeCfg),
    };
}

// 真实模型依赖探测：缺失项由 test_assets::missing_assets 逐条打印后返回 false，
// 调用用例直接 return（不执行断言）。进程级跳过/严格失败语义统一在 main 出口决定。
bool require_real_models() {
    return test_assets::missing_assets(real_model_paths()).empty();
}

// 张量元素数
size_t tensor_elems(const parser::onnx::tensor& t) {
    size_t n = 1;
    for (int64_t d : t.dims) {
        if (d < 0) return 0;
        n *= static_cast<size_t>(d);
    }
    return n;
}

// 图里全部 initializer 的元素数合计
size_t initializer_total(const parser::onnx::graph& g) {
    size_t n = 0;
    for (const auto& t : g.initializer) n += tensor_elems(t);
    return n;
}

// 直方图打印
void dump_histogram(const char* tag, const std::map<std::string, size_t>& hist) {
    std::cout << "[" << tag << "] ";
    for (const auto& kv : hist) std::cout << kv.first << "×" << kv.second << " ";
    std::cout << std::endl;
}

// 算子直方图 ⊆ 允许集合；越界键打印出来（这就是「允许集合的依据」的运行时判据）
void expect_histogram_allowed(const char* tag, const std::map<std::string, size_t>& hist) {
    for (const auto& kv : hist) {
        const bool allowed = onnx_std::is_allowed_std_op(kv.first);
        if (!allowed) std::cout << "[" << tag << "] 越界算子: " << kv.first << std::endl;
        DEBUG_EXPECT_TRUE(allowed);
    }
}

// 测试侧独立实现的拓扑序检查（不调用被测模块的 validate_standard_graph）：
// 顺序扫描节点，维护「已可得张量」，任何输入不在其中即违反拓扑序。
bool topologically_ordered(const parser::onnx::graph& g) {
    std::vector<std::string> available;
    auto has = [&available](const std::string& n) {
        return std::find(available.begin(), available.end(), n) != available.end();
    };
    for (const auto& vi : g.input) available.push_back(vi.name);
    for (const auto& t : g.initializer) available.push_back(t.name);
    for (size_t i = 0; i < g.node.size(); ++i) {
        const auto& n = g.node[i];
        if (!n) return false;
        for (const auto& in : n->input) {
            if (in.empty()) continue;   // 可选入参缺省
            if (!has(in)) {
                std::cout << "[拓扑序违例] 节点 #" << i << " " << n->op_type
                          << " 的输入 " << in << " 尚不可得" << std::endl;
                return false;
            }
        }
        for (const auto& out : n->output) available.push_back(out);
    }
    return true;
}

// 取全部节点引用到的输入名（去重），用于「每个 initializer 都被引用」的检查
std::vector<std::string> referenced_inputs(const parser::onnx::graph& g) {
    std::vector<std::string> refs;
    for (const auto& n : g.node) {
        if (!n) continue;
        for (const auto& in : n->input) {
            if (in.empty()) continue;
            if (std::find(refs.begin(), refs.end(), in) == refs.end()) refs.push_back(in);
        }
    }
    return refs;
}

// ==============================================================================
// 小混合模型（覆盖 direct / silu_pair / conv_bn_silu / c2f / sppf / detect_head）
// ==============================================================================

OperatorConfig oc(const char* type, const char* name) {
    OperatorConfig c;
    c.type = type;
    c.name = name;
    return c;
}

OperatorConfig oc_conv(const char* name, int ic, int oc_, int k, int s, int p) {
    OperatorConfig c = oc("conv2d", name);
    c.params["in_channels"] = ic;
    c.params["out_channels"] = oc_;
    c.params["kernel_size"] = k;
    c.params["stride"] = s;
    c.params["padding"] = p;
    return c;
}

NetworkConfig make_small_cfg(int img_size, int nc) {
    NetworkConfig cfg;
    cfg.name = "std_export_small";
    cfg.operator_fusion = false;   // 保持扁平：conv2d/batch_norm/silu 各自成节点
    cfg.dataset.img_size = img_size;

    cfg.operators.push_back(oc_conv("conv_1", 3, 8, 3, 2, 1));
    {
        OperatorConfig bn = oc("batch_norm", "bn_1");
        bn.params["num_features"] = 8;
        cfg.operators.push_back(bn);
    }
    cfg.operators.push_back(oc("silu", "silu_1"));
    {
        OperatorConfig mp = oc("max_pool2d", "pool_1");
        mp.params["kernel_size"] = 3;
        mp.params["stride"] = 1;
        mp.params["padding"] = 1;
        cfg.operators.push_back(mp);
    }
    {
        OperatorConfig c2f = oc("c2f", "c2f_1");
        c2f.params["in_channels"] = 8;
        c2f.params["out_channels"] = 8;
        c2f.params["n"] = 1;
        c2f.params["shortcut"] = true;
        cfg.operators.push_back(c2f);
    }
    {
        OperatorConfig sppf = oc("sppf", "sppf_1");
        sppf.params["in_channels"] = 8;
        sppf.params["out_channels"] = 8;
        sppf.params["mid_channels"] = 4;
        sppf.params["kernel_size"] = 5;
        cfg.operators.push_back(sppf);
    }
    {
        OperatorConfig up = oc("upsample", "up_1");
        up.params["scale_factor"] = 2;
        up.params["mode"] = std::string("nearest");
        cfg.operators.push_back(up);
    }
    {
        OperatorConfig c2f = oc("c2f", "c2f_2");
        c2f.params["in_channels"] = 8;
        c2f.params["out_channels"] = 8;
        c2f.params["n"] = 2;
        c2f.params["shortcut"] = false;
        cfg.operators.push_back(c2f);
    }
    {
        OperatorConfig dh = oc("detect_head", "detect_1");
        dh.params["in_channels_list"] = std::vector<int>{8};
        dh.params["num_classes"] = nc;
        dh.params["reg_max"] = 16;
        dh.params["branch_depth"] = 3;
        cfg.operators.push_back(dh);
    }

    // 线性链：conv_1 → bn_1 → silu_1 → pool_1 → c2f_1 → sppf_1 → up_1 → c2f_2 → detect_1
    const char* chain[] = {"conv_1", "bn_1", "silu_1", "pool_1", "c2f_1", "sppf_1",
                           "up_1", "c2f_2", "detect_1"};
    for (size_t i = 1; i < 9; ++i) {
        cfg.connections.push_back(Connection{chain[i - 1], chain[i], -1});
    }
    return cfg;
}

// ==============================================================================
// 离线脚本产物 yolov8n-office-old（配对：config + 融合图 + 权重）
// ==============================================================================

struct office_model {
    std::string dir;
    NetworkConfig cfg;
    std::unique_ptr<nn_runtime::DAGBuildResult> dag;

    bool load() {
        dir = source_path(kOfficeDir);
        auto cfg_res = ConfigParser::parse_network(dir + "/" + kOfficeCfg);
        if (!cfg_res.ok()) {
            std::cout << "[office config 解析失败] " << cfg_res.message() << std::endl;
            return false;
        }
        cfg = std::move(cfg_res.value());
        auto dag_res = nn_runtime::DAGBuilder::build(cfg);
        if (!dag_res.ok()) {
            std::cout << "[office DAG 构建失败] " << dag_res.message() << std::endl;
            return false;
        }
        dag = std::move(dag_res.value());
        auto loaded = CheckpointIO::load_into(dir + "/" + kOfficeOnnx, dag->operators);
        if (!loaded.ok()) {
            std::cout << "[office 权重加载失败] " << loaded.message() << std::endl;
            return false;
        }
        return true;
    }
};

// 递归统计「树内全部 BatchNorm 的通道数之和」与「BN 个数」
void walk_bn(OperatorBase& op, size_t& channels, size_t& count) {
    if (dynamic_cast<operators::BatchNormOperator*>(&op)) {
        const auto& bnp = op.parameters();
        if (!bnp.empty() && bnp[0]) {
            channels += bnp[0]->value().values().size();
            ++count;
        }
    }
    if (auto* comp = dynamic_cast<operators::CompositeOperator*>(&op)) {
        for (auto& sub : comp->sub_operators()) {
            if (sub) walk_bn(*sub, channels, count);
        }
    }
}

// 顶层算子的 parameters() 对复合算子**已递归收齐**，故直接求和即全部可训练参数元素数
size_t model_param_elements(const std::vector<std::shared_ptr<OperatorBase>>& ops) {
    size_t n = 0;
    for (const auto& op : ops) {
        if (!op) continue;
        for (const auto* p : op->parameters()) {
            if (p) n += p->value().values().size();
        }
    }
    return n;
}

} // namespace


// ==============================================================================
// 追加助手：源张量读取 / 逐位比较 / 名字后缀 / 单算子 attr_context
// ==============================================================================

namespace {

bool name_ends_with(const std::string& s, const char* suffix) {
    const std::string suf(suffix);
    return s.size() >= suf.size() && s.compare(s.size() - suf.size(), suf.size(), suf) == 0;
}

// 源 ONNX 的 initializer（按名）
const parser::onnx::tensor* src_initializer(const parser::onnx::graph& g, const std::string& name) {
    return g.get_initializer(name);
}

// float 张量逐位相等（按位模式比较，不做浮点容差）
bool bits_equal(const std::vector<float>& a, const float* b, size_t n) {
    return a.size() == n && n > 0 && std::memcmp(a.data(), b, n * sizeof(float)) == 0;
}

// 单个内部算子的属性/配置上下文（与 checkpoint_io 里逐节点解析同名 OperatorConfig 同口径）
onnx_std::attr_context make_node_actx(const NetworkConfig& cfg,
                                      const std::vector<std::string>& names,
                                      const std::string& node_name) {
    onnx_std::attr_context a;
    a.config = &cfg;
    a.operator_names = &names;
    for (const auto& opc : cfg.operators) {
        if (opc.name == node_name) {
            a.config_op = &opc;
            break;
        }
    }
    return a;
}

} // namespace

// ==============================================================================
// 1. 标准图能被自家 parser 完整读回，节点拓扑有序
// ==============================================================================
DEBUG_TEST_F(onnx_std_fixture, standard_graph_parses_and_is_topological) {
    NetworkConfig cfg = make_small_cfg(64, 3);
    auto dag_res = nn_runtime::DAGBuilder::build(cfg);
    DEBUG_EXPECT_TRUE(dag_res.ok());
    if (!dag_res.ok()) { std::cout << dag_res.message() << std::endl; return; }
    auto& dag = *dag_res.value();

    OnnxSaveContext ctx;
    ctx.config = &cfg;
    ctx.operator_names = &dag.operator_names;
    ctx.connections = &dag.connections;

    auto built = onnx_std::build_standard_graph(dag.operators, &ctx);
    DEBUG_EXPECT_TRUE(built.ok());
    if (!built.ok()) { std::cout << built.message() << std::endl; return; }
    const auto& g = built.value();
    DEBUG_EXPECT_TRUE(!g.nodes.empty());
    DEBUG_EXPECT_TRUE(g.nodes.size() > dag.operators.size());   // 展开后节点必然更多

    // ① 模块自校验（拓扑序 + 单产者 + 引用完整 + 输出可得）
    auto self_check = onnx_std::validate_standard_graph(g);
    DEBUG_EXPECT_TRUE(self_check.ok());
    if (!self_check.ok()) std::cout << self_check.message() << std::endl;

    const auto hist_mem = g.op_histogram();
    dump_histogram("标准图直方图(内存)", hist_mem);
    expect_histogram_allowed("内存图", hist_mem);

    // ② 落盘 + 自家 parser 读回
    const std::string std_path = "tmp_onnx_std_small_standard.onnx";
    auto wr = onnx_std::write_standard_graph(g, std_path);
    DEBUG_EXPECT_TRUE(wr.ok());
    if (!wr.ok()) { std::cout << wr.message() << std::endl; return; }

    auto parsed = parser::onnx::parse_from_file(std_path);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (!parsed.ok()) { std::cout << parsed.error_string() << std::endl; return; }
    const auto& m = parsed.value();
    const auto* pg = m.graph.get();
    DEBUG_EXPECT_TRUE(pg != nullptr);
    if (!pg) return;

    DEBUG_EXPECT_EQ(pg->node.size(), g.nodes.size());
    DEBUG_EXPECT_EQ(pg->initializer.size(), g.initializers.size());
    DEBUG_EXPECT_TRUE(!pg->input.empty());
    DEBUG_EXPECT_TRUE(!pg->output.empty());

    // ③ 测试侧**独立实现**的拓扑序扫描（不依赖被测模块的校验函数）
    DEBUG_EXPECT_TRUE(topologically_ordered(*pg));

    std::map<std::string, size_t> hist_parsed;
    for (const auto& n : pg->node) {
        DEBUG_EXPECT_TRUE(n != nullptr);
        if (n) ++hist_parsed[n->op_type];
    }
    dump_histogram("标准图直方图(读回)", hist_parsed);
    expect_histogram_allowed("读回图", hist_parsed);
    DEBUG_EXPECT_EQ(hist_parsed.size(), hist_mem.size());

    // ④ 每个节点输入都有提供者（图输入 / 初始值 / 前序节点输出）
    {
        std::vector<std::string> provided;
        for (const auto& vi : pg->input) provided.push_back(vi.name);
        for (const auto& t : pg->initializer) provided.push_back(t.name);
        for (const auto& n : pg->node) for (const auto& o : n->output) provided.push_back(o);
        for (const auto& n : pg->node) {
            for (const auto& in : n->input) {
                if (in.empty()) continue;
                const bool ok = std::find(provided.begin(), provided.end(), in) != provided.end();
                if (!ok) std::cout << "[缺提供者] " << in << " <- " << n->op_type << std::endl;
                DEBUG_EXPECT_TRUE(ok);
            }
        }
    }
    // ⑤ 每个 initializer 都被引用（不允许写无用权重）
    {
        const auto refs = referenced_inputs(*pg);
        for (const auto& t : pg->initializer) {
            const bool used = std::find(refs.begin(), refs.end(), t.name) != refs.end();
            if (!used) std::cout << "[未被引用的 initializer] " << t.name << std::endl;
            DEBUG_EXPECT_TRUE(used);
        }
    }
    // ⑥ 图输出名与 metadata 形态键
    DEBUG_EXPECT_EQ(pg->output[0].name, std::string("output0"));
    const std::string* form = m.get_metadata("mylib_graph_form");
    DEBUG_EXPECT_TRUE(form != nullptr && *form == onnx_std::kGraphFormStandard);
    DEBUG_EXPECT_TRUE(m.get_metadata("mylib_bn_policy") != nullptr);
    DEBUG_EXPECT_TRUE(m.get_metadata("mylib_conv_weight_layout") != nullptr);
    DEBUG_EXPECT_TRUE(m.get_metadata("mylib_std_schema") != nullptr);

    // ⑦ 标准图里不应出现 mylib 自定义域的节点（纯标准域的判据）
    for (const auto& n : pg->node) {
        DEBUG_EXPECT_TRUE(n->domain.empty());
        DEBUG_EXPECT_TRUE(onnx_std::is_allowed_std_op(n->op_type));
    }
}

// ==============================================================================
// 2. 展开规则不漂移：逐内部算子比对「实际产出序列」与 graph_ir::expand_sequence
// ==============================================================================
DEBUG_TEST_F(onnx_std_fixture, expand_sequence_matches_every_emitted_node) {
    NetworkConfig cfg = make_small_cfg(64, 3);
    auto dag_res = nn_runtime::DAGBuilder::build(cfg);
    DEBUG_EXPECT_TRUE(dag_res.ok());
    if (!dag_res.ok()) return;
    auto& dag = *dag_res.value();

    OnnxSaveContext ctx;
    ctx.config = &cfg;
    ctx.operator_names = &dag.operator_names;
    ctx.connections = &dag.connections;

    auto built = onnx_std::build_standard_graph(dag.operators, &ctx);
    DEBUG_EXPECT_TRUE(built.ok());
    if (!built.ok()) { std::cout << built.message() << std::endl; return; }
    const auto& g = built.value();

    // 按 origin（溯源字段）分组，保持出现序
    std::vector<std::string> origins;
    std::map<std::string, std::vector<std::string>> emitted;
    for (const auto& n : g.nodes) {
        if (emitted.find(n.origin_name) == emitted.end()) origins.push_back(n.origin_name);
        emitted[n.origin_name].push_back(n.op_type);
    }
    DEBUG_EXPECT_EQ(origins.size(), dag.operators.size());

    for (size_t i = 0; i < dag.operators.size() && i < origins.size(); ++i) {
        const std::string& name = dag.operator_names[i];
        DEBUG_EXPECT_EQ(origins[i], name);
        OperatorBase& op = *dag.operators[i];

        const auto actx = make_node_actx(cfg, dag.operator_names, name);
        auto shape = onnx_std::derive_expand_shape(op, actx);
        DEBUG_EXPECT_TRUE(shape.ok());
        if (!shape.ok()) { std::cout << shape.message() << std::endl; continue; }

        auto want = onnx_std::expand_sequence(op.type(), shape.value());
        DEBUG_EXPECT_TRUE(want.ok());
        if (!want.ok()) { std::cout << want.message() << std::endl; continue; }

        const auto& got = emitted[name];
        DEBUG_EXPECT_EQ(got.size(), want.value().size());
        const size_t n = std::min(got.size(), want.value().size());
        for (size_t k = 0; k < n; ++k) {
            if (got[k] != want.value()[k]) {
                std::cout << "[序列漂移] " << name << "(" << op.type() << ") 第 " << k
                          << " 项：导出 " << got[k] << " vs 映射表 " << want.value()[k]
                          << std::endl;
            }
            DEBUG_EXPECT_EQ(got[k], want.value()[k]);
        }
    }
}

// ==============================================================================
// 3. 映射表双向覆盖 + unsupported 明确报错（不静默丢弃）
// ==============================================================================
DEBUG_TEST_F(onnx_std_fixture, rule_table_covers_all_types_and_unsupported_fail_loudly) {
    // ① 属性表（T1）里每个内部类型都必须在展开表登记
    for (const auto& am : onnx_std::op_attr_table()) {
        const auto* rule = onnx_std::find_op_expand_rule(am.op_type);
        if (!rule) std::cout << "[展开表缺登记] " << am.op_type << std::endl;
        DEBUG_EXPECT_TRUE(rule != nullptr);
    }
    // ② 展开表自身自洽：类型都在属性表内、note 非空、非 unsupported 必有标准算子序列
    for (const auto& rule : onnx_std::op_expand_table()) {
        DEBUG_EXPECT_TRUE(onnx_std::find_op_attr_mapping(rule.op_type) != nullptr);
        DEBUG_EXPECT_TRUE(rule.note != nullptr);
        if (rule.form != onnx_std::expand_form::unsupported) {
            DEBUG_EXPECT_TRUE(rule.std_ops != nullptr && rule.std_ops[0] != '\0');
            DEBUG_EXPECT_TRUE(rule.std_ops != std::string(""));
        }
    }
    // ③ 未登记类型 → unsupported（消息含类型名与登记入口）
    auto bad = onnx_std::expand_sequence("no_such_internal_op", onnx_std::expand_shape{});
    DEBUG_EXPECT_TRUE(!bad.ok());
    DEBUG_EXPECT_TRUE(bad.error() == mylib::error_code::unsupported);
    DEBUG_EXPECT_TRUE(bad.message().find("no_such_internal_op") != std::string::npos);
    DEBUG_EXPECT_TRUE(onnx_std::find_op_expand_rule("no_such_internal_op") == nullptr);
    // ④ 反例：允许集合之外的标准算子名判为越界
    DEBUG_EXPECT_TRUE(!onnx_std::is_allowed_std_op("MyCustomOp"));
    DEBUG_EXPECT_TRUE(onnx_std::is_allowed_std_op("Conv"));

    // ⑤ unsupported 形态逐条给出确定性错误
    size_t unsupported = 0;
    for (const auto& rule : onnx_std::op_expand_table()) {
        if (rule.form != onnx_std::expand_form::unsupported) continue;
        ++unsupported;
        auto r = onnx_std::expand_sequence(rule.op_type, onnx_std::expand_shape{});
        DEBUG_EXPECT_TRUE(!r.ok());
        DEBUG_EXPECT_TRUE(r.error() == mylib::error_code::unsupported);
        DEBUG_EXPECT_TRUE(r.message().find(rule.op_type) != std::string::npos);
    }
    DEBUG_EXPECT_GT(unsupported, static_cast<size_t>(0));

    // ⑥ 真导出时 unsupported 算子让整次导出失败（不静默丢弃该节点）
    {
        std::vector<std::shared_ptr<OperatorBase>> ops;
        ops.push_back(std::make_shared<operators::SiluOperator>());
        ops.push_back(std::make_shared<operators::ChannelSliceOperator>());   // unsupported
        auto built = onnx_std::build_standard_graph(ops, nullptr);
        DEBUG_EXPECT_TRUE(!built.ok());
        DEBUG_EXPECT_TRUE(built.error() == mylib::error_code::unsupported);
        if (built.ok() || built.message().find("_channel_slice") == std::string::npos) {
            std::cout << "[错误消息] " << built.message() << std::endl;
        }
        DEBUG_EXPECT_TRUE(built.message().find("_channel_slice") != std::string::npos);
    }
    // ⑦ c2f 缺 config 上下文（shortcut 无法派生）→ invalid_argument，不猜默认值
    {
        std::vector<std::shared_ptr<OperatorBase>> ops;
        auto c2f = std::make_shared<operators::C2fOperator>();
        OperatorConfig cfg;
        cfg.type = "c2f";
        cfg.params["in_channels"] = 8;
        cfg.params["out_channels"] = 8;
        cfg.params["n"] = 1;
        cfg.params["shortcut"] = true;
        DEBUG_EXPECT_TRUE(c2f->setup(cfg).ok());
        ops.push_back(c2f);
        auto built = onnx_std::build_standard_graph(ops, nullptr);
        DEBUG_EXPECT_TRUE(!built.ok());
        DEBUG_EXPECT_TRUE(built.error() == mylib::error_code::invalid_argument);
        DEBUG_EXPECT_TRUE(built.message().find("shortcut") != std::string::npos);
    }
}

// ==============================================================================
// 4. 映射表的 config 声明与真实导出行为绑定（required_config / recognisable）
// ==============================================================================
// 质量轮观察③：`required_config` / `recognisable` 全仓无运行期读取，且 activation 的
// `required_config=false` 与实现（leaky_relu 必须读 config 的 negative_slope）矛盾。
// 本用例把三件事钉死：
//   ① 人工期望表（不读被测表）→ 表字段若再退化成布尔/写错种类，立刻红；
//   ② 真实导出行为：**全部 direct 类型**在无 config 上下文（ctx=nullptr）下必须能导出，
//      唯 activation(leaky_relu) 必须 invalid_argument，补上 config 后成功；
//   ③ c2f：无 config → invalid_argument（shortcut 无法派生），补上 config 后成功。
// 这样「表说不需要、实现却要」或反之的漂移都能被抓到，而不是靠字段自证。
DEBUG_TEST_F(onnx_std_fixture, config_requirement_matches_real_export_behavior) {
    using onnx_std::activation_kind;
    using onnx_std::config_requirement;
    using onnx_std::expand_form;

    // ── ① 人工期望（按类型 + 激活种类；表漂移即红）──
    struct expected_rule {
        const char* type;
        bool need_config;
        activation_kind kind;   // 仅 activation 有意义
    };
    const expected_rule expected[] = {
        {"conv2d", false, activation_kind::none},
        {"batch_norm", false, activation_kind::none},
        {"max_pool2d", false, activation_kind::none},
        {"avg_pool2d", false, activation_kind::none},
        {"concat", false, activation_kind::none},
        {"upsample", false, activation_kind::none},
        {"dense", false, activation_kind::none},
        {"_elementwise_add", false, activation_kind::none},
        {"silu", false, activation_kind::none},
        {"activation", false, activation_kind::relu},
        {"activation", false, activation_kind::sigmoid},
        {"activation", false, activation_kind::tanh},
        {"activation", true, activation_kind::leaky_relu},
        {"conv_bn_silu", false, activation_kind::none},
        {"c2f", true, activation_kind::none},
        {"sppf", false, activation_kind::none},
        {"detect_head", false, activation_kind::none},
    };
    for (const auto& e : expected) {
        const auto* rule = onnx_std::find_op_expand_rule(e.type);
        if (!rule) {
            std::cout << "[期望类型未登记] " << e.type << std::endl;
            DEBUG_EXPECT_TRUE(false);
            continue;
        }
        const bool table_need = onnx_std::expand_needs_config(*rule, e.kind);
        if (table_need != e.need_config) {
            std::cout << "[config 声明漂移] " << e.type
                      << " kind=" << static_cast<int>(e.kind)
                      << " 表=" << onnx_std::config_requirement_name(rule->required_config)
                      << " 期望 need=" << (e.need_config ? "true" : "false") << std::endl;
        }
        DEBUG_EXPECT_EQ(table_need, e.need_config);
    }
    // 表里每个「已登记展开」类型都必须在人工期望表出现：新增类型忘声明 config 语义即红。
    // unsupported 类型不参与展开，恒 never 且不可识别。
    for (const auto& rule : onnx_std::op_expand_table()) {
        if (rule.form == expand_form::unsupported) {
            DEBUG_EXPECT_TRUE(rule.required_config == config_requirement::never);
            DEBUG_EXPECT_TRUE(!rule.recognisable);
            continue;
        }
        DEBUG_EXPECT_TRUE(rule.recognisable);   // 已登记展开 = 计划可反向识别（T3 侧消费）
        bool covered = false;
        for (const auto& e : expected) {
            if (std::string(e.type) == rule.op_type) covered = true;
        }
        if (!covered) std::cout << "[人工期望表缺类型] " << rule.op_type << std::endl;
        DEBUG_EXPECT_TRUE(covered);
    }

    // ── ② 真实导出行为：direct 类型（无 config 上下文）──
    auto expect_no_config_ok = [](const char* label, std::shared_ptr<OperatorBase> op) {
        auto built = onnx_std::build_standard_graph({op}, nullptr);
        if (!built.ok()) {
            std::cout << "[direct 无 config 导出失败] " << label << "：" << built.message()
                      << std::endl;
        }
        DEBUG_EXPECT_TRUE(built.ok());
    };
    expect_no_config_ok("conv2d", std::make_shared<operators::Conv2dOperator>(3, 8, 3, 1, 1));
    expect_no_config_ok("batch_norm", std::make_shared<operators::BatchNormOperator>(8));
    expect_no_config_ok("max_pool2d", std::make_shared<operators::MaxPoolOperator>(3, 1, 1));
    expect_no_config_ok("avg_pool2d", std::make_shared<operators::AvgPoolOperator>(3, 1, 1));
    expect_no_config_ok("concat", std::make_shared<operators::ConcatOperator>(1));
    expect_no_config_ok("upsample", std::make_shared<operators::UpsampleOperator>(2, "nearest"));
    expect_no_config_ok("dense", std::make_shared<operators::DenseOperator>(8, 4));
    expect_no_config_ok("_elementwise_add", std::make_shared<operators::ElementwiseAddOperator>());
    expect_no_config_ok("activation(relu)",
                        std::make_shared<operators::ActivationOperator>(
                            operators::ActivationType::RELU));
    expect_no_config_ok("activation(sigmoid)",
                        std::make_shared<operators::ActivationOperator>(
                            operators::ActivationType::SIGMOID));
    expect_no_config_ok("activation(tanh)",
                        std::make_shared<operators::ActivationOperator>(
                            operators::ActivationType::TANH));

    // ── ③ activation(leaky_relu)：无 config 必须拒绝，补上 config 必须成功 ──
    auto leaky = std::make_shared<operators::ActivationOperator>(
        operators::ActivationType::LEAKY_RELU);
    auto leaky_no_cfg = onnx_std::build_standard_graph({leaky}, nullptr);
    DEBUG_EXPECT_TRUE(!leaky_no_cfg.ok());
    DEBUG_EXPECT_TRUE(leaky_no_cfg.error() == mylib::error_code::invalid_argument);
    if (leaky_no_cfg.ok() || leaky_no_cfg.message().find("negative_slope") == std::string::npos) {
        std::cout << "[leaky 缺 config 的错误消息] " << leaky_no_cfg.message() << std::endl;
    }
    DEBUG_EXPECT_TRUE(leaky_no_cfg.message().find("negative_slope") != std::string::npos);
    {
        NetworkConfig cfg;
        OperatorConfig act_cfg = oc("activation", "act_leaky");
        act_cfg.params["negative_slope"] = 0.1f;
        cfg.operators.push_back(act_cfg);
        std::vector<std::string> names{"act_leaky"};
        std::vector<Connection> conns;
        OnnxSaveContext ctx;
        ctx.config = &cfg;
        ctx.operator_names = &names;
        ctx.connections = &conns;

        auto leaky_ok = onnx_std::build_standard_graph({leaky}, &ctx);
        DEBUG_EXPECT_TRUE(leaky_ok.ok());
        if (leaky_ok.ok()) {
            bool found = false;
            float alpha = -1.0f;
            for (const auto& n : leaky_ok.value().nodes) {
                if (n.op_type != "LeakyRelu") continue;
                found = true;
                for (const auto& a : n.attributes) {
                    if (a.name == "alpha") alpha = a.f;
                }
            }
            DEBUG_EXPECT_TRUE(found);
            DEBUG_EXPECT_FLOAT_EQ(alpha, 0.1f, 1e-6f);
        }
    }

    // ── ④ c2f：required_config=always 的两面（缺 config 拒绝 / 有 config 成功）──
    auto c2f = std::make_shared<operators::C2fOperator>();
    OperatorConfig c2f_cfg = oc("c2f", "c2f_x");
    c2f_cfg.params["in_channels"] = 8;
    c2f_cfg.params["out_channels"] = 8;
    c2f_cfg.params["n"] = 1;
    c2f_cfg.params["shortcut"] = true;
    DEBUG_EXPECT_TRUE(c2f->setup(c2f_cfg).ok());
    auto c2f_no_cfg = onnx_std::build_standard_graph({c2f}, nullptr);
    DEBUG_EXPECT_TRUE(!c2f_no_cfg.ok());
    DEBUG_EXPECT_TRUE(c2f_no_cfg.error() == mylib::error_code::invalid_argument);
    DEBUG_EXPECT_TRUE(c2f_no_cfg.message().find("shortcut") != std::string::npos);
    {
        NetworkConfig cfg;
        cfg.operators.push_back(c2f_cfg);
        std::vector<std::string> names{"c2f_x"};
        std::vector<Connection> conns;
        OnnxSaveContext ctx;
        ctx.config = &cfg;
        ctx.operator_names = &names;
        ctx.connections = &conns;
        auto c2f_ok = onnx_std::build_standard_graph({c2f}, &ctx);
        DEBUG_EXPECT_TRUE(c2f_ok.ok());
        if (!c2f_ok.ok()) std::cout << "[c2f 有 config 仍失败] " << c2f_ok.message() << std::endl;
        if (c2f_ok.ok()) {
            // shortcut=true ⇒ 每 block 一个 Add（n=1 ⇒ Add×1）
            size_t adds = 0;
            for (const auto& n : c2f_ok.value().nodes) {
                if (n.op_type == "Add") ++adds;
            }
            DEBUG_EXPECT_EQ(adds, static_cast<size_t>(1));
        }
    }
}

// ==============================================================================
// 5. 与源 ultralytics 对拍：直方图允许集 / 参数量差额账 / DFL 锚点
// ==============================================================================
DEBUG_TEST_F(onnx_std_fixture, ultralytics_histogram_param_accounting_and_dfl_anchor) {
    // 依赖真实模型（源 ultralytics + 已转载 office 模型）：缺失时显式 skip（见 require_real_models）
    if (!require_real_models()) return;

    office_model m;
    DEBUG_EXPECT_TRUE(m.load());
    if (!m.dag) return;

    OnnxSaveContext ctx;
    ctx.config = &m.cfg;
    ctx.operator_names = &m.dag->operator_names;
    ctx.connections = &m.dag->connections;

    auto built = onnx_std::build_standard_graph(m.dag->operators, &ctx);
    DEBUG_EXPECT_TRUE(built.ok());
    if (!built.ok()) { std::cout << built.message() << std::endl; return; }
    const auto& g = built.value();

    // ── ① 直方图 ⊆ 允许集合 ──
    const auto ours = g.op_histogram();
    dump_histogram("本模型标准图", ours);
    expect_histogram_allowed("本模型标准图", ours);

    auto src = parser::onnx::parse_from_file(source_path(kSourceUltralytics));
    DEBUG_EXPECT_TRUE(src.ok());
    if (!src.ok()) { std::cout << src.error_string() << std::endl; return; }
    const auto* sgp = src.value().graph.get();
    DEBUG_EXPECT_TRUE(sgp != nullptr);
    if (!sgp) return;
    std::map<std::string, size_t> src_hist;
    for (const auto& n : sgp->node) ++src_hist[n->op_type];
    dump_histogram("源 ultralytics yolov8n.onnx", src_hist);
    expect_histogram_allowed("源 ultralytics", src_hist);

    auto hget = [](const std::map<std::string, size_t>& h, const std::string& k) -> size_t {
        const auto it = h.find(k);
        return it == h.end() ? 0 : it->second;
    };
    // ② 结构同构项：Conv / Softmax / Sigmoid / Split / MaxPool 与源逐项相等
    DEBUG_EXPECT_EQ(hget(ours, "Conv"), hget(src_hist, "Conv"));
    DEBUG_EXPECT_EQ(hget(ours, "Softmax"), hget(src_hist, "Softmax"));
    DEBUG_EXPECT_EQ(hget(ours, "Sigmoid"), hget(src_hist, "Sigmoid"));
    DEBUG_EXPECT_EQ(hget(ours, "Split"), hget(src_hist, "Split"));
    DEBUG_EXPECT_EQ(hget(ours, "MaxPool"), hget(src_hist, "MaxPool"));

    // ── ②' 差异项也写成断言（质量轮观察①：手册 §8.1 的数字一漂移就红）──
    // 已知差额逐项归因到源图 decode/anchor 段（节点号见 onnx_export.md §8.1 与本用例 ②''）：
    //   Mul       −3 = #244/#247（Slice 起止索引算术）+ #259（dbox × strides）
    //   Add       −3 = #240/#252（anchor 索引算术）+ #253（dist2bbox 中心 x1+x2 / y1+y2）
    //   Concat    −1 = #257（dist2bbox 的 cat(c_xy|wh)）
    //   Transpose −1 = #231（DFL 段第二个 Transpose；本图只用一次转置）
    //   Reshape    0（两侧构成相同：6 展平 + DFL 入 #228 + DFL 出 #234）
    // 另加 57 个恒等 BN（源侧 BN 已熔进 Conv，源直方图里 BN 为 0）。
    size_t bn_channels = 0, bn_count = 0;
    for (const auto& op : m.dag->operators) {
        if (op) walk_bn(*op, bn_channels, bn_count);
    }
    DEBUG_EXPECT_TRUE(bn_count > 0);

    size_t ours_total = 0;
    for (const auto& kv : ours) ours_total += kv.second;
    const size_t src_total_nodes = sgp->node.size();
    const size_t src_anchor_family = hget(src_hist, "Constant") + hget(src_hist, "Div") +
                                     hget(src_hist, "Gather") + hget(src_hist, "Shape") +
                                     hget(src_hist, "Slice") + hget(src_hist, "Sub");
    const size_t kMulDelta = 3;
    const size_t kAddDelta = 3;
    const size_t kConcatDelta = 1;
    const size_t kTransposeDelta = 1;
    const size_t kDecodeDeltas = kMulDelta + kAddDelta + kConcatDelta + kTransposeDelta;

    DEBUG_EXPECT_EQ(hget(ours, "Mul"), hget(src_hist, "Mul") - kMulDelta);
    DEBUG_EXPECT_EQ(hget(ours, "Add"), hget(src_hist, "Add") - kAddDelta);
    DEBUG_EXPECT_EQ(hget(ours, "Concat"), hget(src_hist, "Concat") - kConcatDelta);
    DEBUG_EXPECT_EQ(hget(ours, "Transpose"), hget(src_hist, "Transpose") - kTransposeDelta);
    DEBUG_EXPECT_EQ(hget(ours, "Reshape"), hget(src_hist, "Reshape"));
    DEBUG_EXPECT_EQ(hget(ours, "BatchNormalization"), bn_count);
    // 源侧 anchor/stride 生成段本模块不产出 ⇒ 逐个为 0
    DEBUG_EXPECT_EQ(hget(ours, "Constant"), static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(hget(ours, "Div"), static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(hget(ours, "Gather"), static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(hget(ours, "Shape"), static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(hget(ours, "Slice"), static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(hget(ours, "Sub"), static_cast<size_t>(0));
    // 总量账：源 = 本图 − 恒等 BN + anchor 生成段 + decode 差额
    DEBUG_EXPECT_EQ(ours_total + src_anchor_family + kDecodeDeltas, src_total_nodes + bn_count);
    std::cout << "[直方图差额账] 源节点 " << src_total_nodes << " = 本图 " << ours_total
              << " − 恒等 BN " << bn_count << " + anchor 生成段 " << src_anchor_family
              << " + decode 差额 " << kDecodeDeltas << "\n"
              << "  Mul 本图=" << hget(ours, "Mul") << " 源=" << hget(src_hist, "Mul")
              << "（−3 = #244/#247 Slice 索引算术 + #259 dbox×stride）\n"
              << "  Add 本图=" << hget(ours, "Add") << " 源=" << hget(src_hist, "Add")
              << "（−3 = #240/#252/#253）\n"
              << "  Concat 本图=" << hget(ours, "Concat") << " 源=" << hget(src_hist, "Concat")
              << "（−1 = #257 cat(c_xy|wh)）\n"
              << "  Transpose 本图=" << hget(ours, "Transpose")
              << " 源=" << hget(src_hist, "Transpose") << "（−1 = #231 DFL 第二转置）\n"
              << "  Reshape 本图=" << hget(ours, "Reshape")
              << " 源=" << hget(src_hist, "Reshape") << "（两侧构成相同）\n"
              << "  BatchNormalization 本图=" << hget(ours, "BatchNormalization")
              << " 源=0（源 BN 已熔进 Conv）" << std::endl;

    // ②'' 手册 §8.1 引用的源节点号：逐条断言 op_type/name（图一换即红，防文档与图脱节）
    struct cited_node {
        size_t index;
        const char* op;
        const char* name;
    };
    const cited_node cited[] = {
        {228, "Reshape", "/model.22/dfl/Reshape"},
        {229, "Transpose", "/model.22/dfl/Transpose"},
        {231, "Transpose", "/model.22/dfl/Transpose_1"},
        {234, "Reshape", "/model.22/dfl/Reshape_1"},
        {240, "Add", "/model.22/Add"},
        {244, "Mul", "/model.22/Mul"},
        {247, "Mul", "/model.22/Mul_1"},
        {252, "Add", "/model.22/Add_1"},
        {253, "Add", "/model.22/Add_2"},
        {257, "Concat", "/model.22/Concat_2"},
        {259, "Mul", "/model.22/Mul_2"},
    };
    for (const auto& c : cited) {
        if (c.index >= sgp->node.size() || !sgp->node[c.index]) {
            std::cout << "[源节点号越界] #" << c.index << std::endl;
            DEBUG_EXPECT_TRUE(false);
            continue;
        }
        const auto& sn = *sgp->node[c.index];
        if (sn.op_type != c.op || sn.name != c.name) {
            std::cout << "[源节点号漂移] #" << c.index << " 实际 " << sn.op_type << " " << sn.name
                      << "，手册/断言期望 " << c.op << " " << c.name << std::endl;
        }
        DEBUG_EXPECT_EQ(sn.op_type, std::string(c.op));
        DEBUG_EXPECT_EQ(sn.name, std::string(c.name));
    }
    // 两侧 Reshape 构成相同：源 8 个全在 /model.22/（6 展平 + DFL 入 #228 / 出 #234），
    // anchor 生成段无 Reshape；本图也恰为 8。
    size_t src_reshape_inside = 0, src_reshape_outside = 0;
    for (const auto& sn : sgp->node) {
        if (sn->op_type != "Reshape") continue;
        if (sn->name.rfind("/model.22/", 0) == 0) ++src_reshape_inside;
        else ++src_reshape_outside;
    }
    DEBUG_EXPECT_EQ(src_reshape_inside, static_cast<size_t>(8));
    DEBUG_EXPECT_EQ(src_reshape_outside, static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(hget(ours, "Reshape"), src_reshape_inside);

    // ── ③ 参数量：对「本模型自己」的结构恒等式 + 与源的逐项差额账 ──
    const size_t param_elems = model_param_elements(m.dag->operators);

    size_t conv_w = 0, conv_b = 0, bn_tensors = 0, dfl = 0, aux_tensors = 0;
    for (const auto& t : g.initializers) {
        const size_t elems = t.element_count();
        if (t.data_type == static_cast<int32_t>(parser::onnx::data_type::int64)) {
            aux_tensors += elems;    // Reshape 的形状参数（int64）
            continue;
        }
        if (t.name.find(".dfl.") != std::string::npos && name_ends_with(t.name, ".w")) {
            dfl += elems;
            continue;
        }
        if (name_ends_with(t.name, ".w")) { conv_w += elems; continue; }
        if (name_ends_with(t.name, ".b")) { conv_b += elems; continue; }
        if (name_ends_with(t.name, ".scale") || name_ends_with(t.name, ".beta") ||
            name_ends_with(t.name, ".mean") || name_ends_with(t.name, ".var")) {
            bn_tensors += elems;
            continue;
        }
        aux_tensors += elems;        // Resize 的 scales 等
    }
    const size_t our_params = conv_w + conv_b + bn_tensors + dfl;
    const size_t src_total = initializer_total(*sgp);

    // 恒等式 A：标准图参数量 == 模型全部 Parameter + BN running 两份 + DFL 锚点
    DEBUG_EXPECT_EQ(our_params, param_elems + 2 * bn_channels + dfl);
    // 恒等式 B：源文件 == 本模型卷积权重 + 偏置 + DFL 锚点（源侧无独立 BN：已熔进 Conv）
    DEBUG_EXPECT_EQ(src_total, conv_w + conv_b + dfl);
    // 差额账：两式相减只剩恒等 BN 的四元组
    const long long delta = static_cast<long long>(our_params) -
                            static_cast<long long>(src_total);
    DEBUG_EXPECT_EQ(delta, static_cast<long long>(4 * bn_channels));

    std::cout << "[参数量差额账]\n"
              << "  源 ultralytics: " << sgp->initializer.size() << " 个 initializer，合计 "
              << src_total << "\n"
              << "    = 卷积权重 " << conv_w << " + 卷积偏置 " << conv_b << " + DFL 锚点 " << dfl
              << "（源侧无独立 BN —— 导出时已熔进 Conv）\n"
              << "  本模型标准图: 参数类张量合计 " << our_params << "\n"
              << "    = 卷积权重 " << conv_w << " + 卷积偏置 " << conv_b << " + 恒等 BN 四元组 "
              << bn_tensors << "（" << bn_count << " 个 BN × 4 × 通道合计 " << bn_channels
              << "） + DFL 锚点 " << dfl << "\n"
              << "  差额 = " << delta << " = 4 × " << bn_channels
              << "（γ=√(1+1e-5)、β=0、μ=0、σ²=1；恒等 BN 是「标准图仍可独立执行」的代价，"
                 "不引入数值差）\n"
              << "  非参数张量（Reshape 形状 int64 / Resize scales）另计 " << aux_tensors
              << "，不参与参数量比较" << std::endl;

    // ── ④ DFL 锚点存在，且 = arange(0..reg_max-1)＝源 model.22.dfl.conv.weight ──
    int reg_max = 0;
    for (const auto& op : m.dag->operators) {
        if (auto* dh = dynamic_cast<operators::DetectHeadOperator*>(op.get())) reg_max = dh->reg_max();
    }
    DEBUG_EXPECT_TRUE(reg_max > 0);
    size_t anchor_hits = 0;
    std::vector<float> anchor;
    for (const auto& t : g.initializers) {
        if (t.dims.size() != 4) continue;
        if (t.dims[0] == 1 && t.dims[1] == static_cast<int64_t>(reg_max) && t.dims[2] == 1 &&
            t.dims[3] == 1) {
            ++anchor_hits;
            anchor = t.values;
        }
    }
    // 单份 DFL（官方先跨尺度拼接再 DFL）⇒ 锚点只应出现一次
    DEBUG_EXPECT_EQ(anchor_hits, static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(anchor.size(), static_cast<size_t>(reg_max));
    for (size_t i = 0; i < anchor.size(); ++i) DEBUG_EXPECT_EQ(anchor[i], static_cast<float>(i));
    const auto* src_dfl = src_initializer(*sgp, "model.22.dfl.conv.weight");
    DEBUG_EXPECT_TRUE(src_dfl != nullptr);
    if (src_dfl) {
        std::vector<float> sv;
        DEBUG_EXPECT_TRUE(src_dfl->to_floats(sv));
        DEBUG_EXPECT_TRUE(bits_equal(anchor, sv.data(), sv.size()));
        DEBUG_EXPECT_EQ(src_dfl->dims.size(), static_cast<size_t>(4));
        if (src_dfl->dims.size() == 4) {
            DEBUG_EXPECT_EQ(src_dfl->dims[0], static_cast<int64_t>(1));
            DEBUG_EXPECT_EQ(src_dfl->dims[1], static_cast<int64_t>(reg_max));
            DEBUG_EXPECT_EQ(src_dfl->dims[2], static_cast<int64_t>(1));
            DEBUG_EXPECT_EQ(src_dfl->dims[3], static_cast<int64_t>(1));
        }
    }

    // ── ⑤ 图输出形状声明 = [1, 4+nc, anchors]（标准图的官方语义） ──
    DEBUG_EXPECT_EQ(g.outputs.size(), static_cast<size_t>(1));
    if (!g.outputs.empty() && g.outputs[0].type && g.outputs[0].type->tensor) {
        const auto& dims = g.outputs[0].type->tensor->shape.dim;
        DEBUG_EXPECT_EQ(dims.size(), static_cast<size_t>(3));
        if (dims.size() == 3) {
            DEBUG_EXPECT_TRUE(dims[0].dim_value_set && dims[0].dim_value == 1);
            DEBUG_EXPECT_TRUE(dims[1].dim_value_set);
            DEBUG_EXPECT_TRUE(dims[2].dim_param == std::string("anchors"));
        }
    }
}

// ==============================================================================
// 6. 权重重排后与源 ultralytics 张量逐位相等（含 BN 恒等化判据）
// ==============================================================================
DEBUG_TEST_F(onnx_std_fixture, weights_bit_equal_to_source_ultralytics) {
    // 依赖真实模型（源 ultralytics + 已转载 office 模型）：缺失时显式 skip（见 require_real_models）
    if (!require_real_models()) return;

    office_model m;
    DEBUG_EXPECT_TRUE(m.load());
    if (!m.dag) return;

    OnnxSaveContext ctx;
    ctx.config = &m.cfg;
    ctx.operator_names = &m.dag->operator_names;
    ctx.connections = &m.dag->connections;

    auto built = onnx_std::build_standard_graph(m.dag->operators, &ctx);
    DEBUG_EXPECT_TRUE(built.ok());
    if (!built.ok()) { std::cout << built.message() << std::endl; return; }
    const auto& g = built.value();

    auto src = parser::onnx::parse_from_file(source_path(kSourceUltralytics));
    DEBUG_EXPECT_TRUE(src.ok());
    if (!src.ok()) return;
    const auto* sgp = src.value().graph.get();
    DEBUG_EXPECT_TRUE(sgp != nullptr);
    if (!sgp) return;

    // 抽样对拍（覆盖 stem / C2f cv1·bottleneck·cv2 / SPPF / Detect cls·reg 分支末层 / DFL）
    struct name_pair {
        const char* ours;
        const char* src;
    };
    const name_pair pairs[] = {
        {"conv_1.w", "model.0.conv.weight"},
        {"conv_1.b", "model.0.conv.bias"},
        {"c2f_1.cv1.w", "model.2.cv1.conv.weight"},
        {"c2f_1.m0.cv1.w", "model.2.m.0.cv1.conv.weight"},
        {"c2f_1.m0.cv2.w", "model.2.m.0.cv2.conv.weight"},
        {"c2f_1.cv2.b", "model.2.cv2.conv.bias"},
        {"sppf.cv1.w", "model.9.cv1.conv.weight"},
        {"sppf.cv2.b", "model.9.cv2.conv.bias"},
        {"c2f_8.cv2.w", "model.21.cv2.conv.weight"},
        {"detect.s0.cls.c0.w", "model.22.cv3.0.0.conv.weight"},
        {"detect.s0.cls.tail.b", "model.22.cv3.0.2.bias"},
        {"detect.s2.reg.tail.w", "model.22.cv2.2.2.weight"},
        {"detect.dfl.w", "model.22.dfl.conv.weight"},
    };
    size_t checked = 0;
    for (const auto& p : pairs) {
        const auto* ours = g.find_initializer(p.ours);
        if (!ours) {
            std::cout << "[缺本图张量] " << p.ours << std::endl;
            DEBUG_EXPECT_TRUE(false);
            continue;
        }
        const auto* s = src_initializer(*sgp, p.src);
        if (!s) {
            std::cout << "[缺源张量] " << p.src << std::endl;
            DEBUG_EXPECT_TRUE(false);
            continue;
        }
        DEBUG_EXPECT_EQ(ours->dims.size(), s->dims.size());
        const size_t nd = std::min(ours->dims.size(), s->dims.size());
        for (size_t k = 0; k < nd; ++k) DEBUG_EXPECT_EQ(ours->dims[k], s->dims[k]);

        std::vector<float> sv;
        DEBUG_EXPECT_TRUE(s->to_floats(sv));
        DEBUG_EXPECT_EQ(ours->values.size(), sv.size());
        if (ours->values.size() == sv.size()) {
            const bool same = bits_equal(ours->values, sv.data(), sv.size());
            if (!same) std::cout << "[逐位不等] " << p.ours << " vs " << p.src << std::endl;
            DEBUG_EXPECT_TRUE(same);
        }
        ++checked;
    }
    DEBUG_EXPECT_GE(checked, static_cast<size_t>(10));

    // BN：源侧无独立 BN（已熔进 Conv），本图写恒等四元组；判据与 T3 共用同一个 helper
    size_t bn_channels = 0, bn_count = 0;
    for (const auto& op : m.dag->operators) {
        if (op) walk_bn(*op, bn_channels, bn_count);
    }
    size_t bn_checked = 0;
    for (const auto& t : g.initializers) {
        if (!name_ends_with(t.name, ".scale")) continue;
        const std::string base = t.name.substr(0, t.name.size() - 6);   // 去掉 ".scale"
        const auto* beta = g.find_initializer(base + ".beta");
        const auto* mean = g.find_initializer(base + ".mean");
        const auto* var = g.find_initializer(base + ".var");
        if (!beta || !mean || !var) {
            std::cout << "[BN 四元组不完整] " << t.name << std::endl;
            DEBUG_EXPECT_TRUE(false);
            continue;
        }
        DEBUG_EXPECT_TRUE(
            onnx_std::is_identity_bn(t.values, beta->values, mean->values, var->values));
        DEBUG_EXPECT_FLOAT_EQ(t.values[0], onnx_std::bn_identity_gamma(), 1e-6f);
        DEBUG_EXPECT_TRUE(mean->values[0] == 0.0f);
        DEBUG_EXPECT_TRUE(var->values[0] == 1.0f);
        ++bn_checked;
    }
    std::cout << "[BN 恒等化] 本模型 " << bn_count << " 个 BN（通道合计 " << bn_channels
              << "），标准图写出 " << bn_checked << " 组恒等四元组" << std::endl;
    DEBUG_EXPECT_EQ(bn_checked, bn_count);

    // 两种 BN 策略等价性：as_is（默认）与 identity（强制恒等化）产出同一组 BN 张量
    onnx_std::StandardExportOptions id_opt;
    id_opt.bn = onnx_std::bn_export_policy::identity;
    auto built_id = onnx_std::build_standard_graph(m.dag->operators, &ctx, id_opt);
    DEBUG_EXPECT_TRUE(built_id.ok());
    if (built_id.ok()) {
        size_t compared = 0;
        for (const auto& t : g.initializers) {
            if (!name_ends_with(t.name, ".scale")) continue;
            const auto* t2 = built_id.value().find_initializer(t.name);
            DEBUG_EXPECT_TRUE(t2 != nullptr);
            if (!t2) continue;
            DEBUG_EXPECT_EQ(t2->values.size(), t.values.size());
            const size_t n = std::min(t2->values.size(), t.values.size());
            bool same = (n > 0);
            for (size_t i = 0; i < n; ++i) {
                if (std::fabs(t2->values[i] - t.values[i]) > 1e-6f) same = false;
            }
            DEBUG_EXPECT_TRUE(same);
            ++compared;
        }
        DEBUG_EXPECT_EQ(compared, bn_count);
    }
}

// ==============================================================================
// 7. 双形态并存：融合图仍可重建 NetworkConfig 并前向（≤1e-5），标准图同时掉落
// ==============================================================================
DEBUG_TEST_F(onnx_std_fixture, dual_form_keeps_fused_form_and_forward) {
    const std::string fused = "tmp_onnx_std_dual.onnx";
    const size_t input_hw = 64;
    const int nc = 5;

    auto cfg_res = ConfigParser::parse_json(yolov8::presets::YOLOV8_SMALL_JSON);
    DEBUG_EXPECT_TRUE(cfg_res.ok());
    if (!cfg_res.ok()) { std::cout << cfg_res.message() << std::endl; return; }
    NetworkConfig cfg = cfg_res.value();
    cfg.dataset.img_size = static_cast<int>(input_hw);
    for (auto& opc : cfg.operators) {
        if (opc.type == "detect_head") opc.params["num_classes"] = nc;
    }

    auto dag_res = nn_runtime::DAGBuilder::build(cfg);
    DEBUG_EXPECT_TRUE(dag_res.ok());
    if (!dag_res.ok()) { std::cout << dag_res.message() << std::endl; return; }
    auto& dag = *dag_res.value();

    OnnxSaveContext ctx;
    ctx.config = &cfg;
    ctx.operator_names = &dag.operator_names;
    ctx.connections = &dag.connections;
    ctx.write_standard_form = true;
    std::string standard_path;
    ctx.standard_path_out = &standard_path;

    auto saved = CheckpointIO::save_onnx(dag.operators, fused, nullptr, &ctx);
    DEBUG_EXPECT_TRUE(saved.ok());
    if (!saved.ok()) { std::cout << saved.message() << std::endl; return; }

    // 两个文件都落地，且命名约定 = <base>_standard.onnx
    const std::string expect_std = onnx_std::standard_form_path(fused);
    DEBUG_EXPECT_EQ(standard_path, expect_std);
    DEBUG_EXPECT_TRUE(std::filesystem::exists(fused));
    DEBUG_EXPECT_TRUE(std::filesystem::exists(expect_std));

    // 融合图：形态键仍是 fused + 交叉引用键指向标准产物（T1 断言不受影响）
    auto fused_parsed = parser::onnx::parse_from_file(fused);
    DEBUG_EXPECT_TRUE(fused_parsed.ok());
    if (!fused_parsed.ok()) return;
    const auto& fm = fused_parsed.value();
    const std::string* fform = fm.get_metadata("mylib_graph_form");
    DEBUG_EXPECT_TRUE(fform != nullptr && *fform == onnx_std::kGraphFormFused);
    const std::string* cross = fm.get_metadata(onnx_std::kStdFormMetadataKey);
    DEBUG_EXPECT_TRUE(cross != nullptr);
    if (cross) {
        const std::string fn = std::filesystem::path(expect_std).filename().string();
        DEBUG_EXPECT_EQ(*cross, fn);
    }
    DEBUG_EXPECT_TRUE(fm.get_metadata("mylib_config") != nullptr);

    // 标准图：形态键是 standard，且可被自家 parser 读回、拓扑有序
    auto std_parsed = parser::onnx::parse_from_file(expect_std);
    DEBUG_EXPECT_TRUE(std_parsed.ok());
    if (std_parsed.ok() && std_parsed.value().graph) {
        const auto& sm = std_parsed.value();
        const std::string* sform = sm.get_metadata("mylib_graph_form");
        DEBUG_EXPECT_TRUE(sform != nullptr && *sform == onnx_std::kGraphFormStandard);
        DEBUG_EXPECT_TRUE(!sm.graph->node.empty());
        DEBUG_EXPECT_TRUE(topologically_ordered(*sm.graph));
    }

    // 单 onnx 重建 NetworkConfig（T1 路径）
    auto rebuilt = AI::neural_network::versioning::onnx::load_network_config_from_onnx(fused);
    DEBUG_EXPECT_TRUE(rebuilt.ok());
    if (!rebuilt.ok()) { std::cout << rebuilt.message() << std::endl; return; }

    // 输入：确定性非零值（两臂同输入）
    Tensor input({1, 3, input_hw, input_hw});
    {
        float* p = input.data();
        for (size_t i = 0; i < input.size(); ++i) {
            p[i] = std::sin(0.001f * static_cast<float>(i)) * 0.5f;
        }
    }

    auto run_forward = [&](const NetworkConfig& c,
                           std::vector<float>& out) -> bool {
        inference::InferenceEngine eng;
        auto b = eng.build_dag(c);
        if (!b.ok()) { std::cout << "[build_dag] " << b.message() << std::endl; return false; }
        eng.set_training(false);
        auto l = eng.load(fused);
        if (!l.ok()) { std::cout << "[load] " << l.message() << std::endl; return false; }
        auto fwd = eng.forward_dag({input});
        if (!fwd.ok()) { std::cout << "[forward] " << fwd.message() << std::endl; return false; }
        if (fwd.value().empty()) return false;
        const auto& t = fwd.value()[0];
        out.assign(t.data(), t.data() + t.size());
        return true;
    };

    std::vector<float> out_direct, out_rebuilt;
    const bool ok_a = run_forward(cfg, out_direct);
    const bool ok_b = run_forward(rebuilt.value(), out_rebuilt);
    DEBUG_EXPECT_TRUE(ok_a);
    DEBUG_EXPECT_TRUE(ok_b);
    if (!ok_a || !ok_b) return;

    DEBUG_EXPECT_EQ(out_direct.size(), out_rebuilt.size());
    if (out_direct.size() != out_rebuilt.size()) return;
    float max_diff = 0.0f;
    for (size_t i = 0; i < out_direct.size(); ++i) {
        max_diff = std::max(max_diff, std::fabs(out_direct[i] - out_rebuilt[i]));
    }
    std::cout << "[双形态前向] 输出元素 " << out_direct.size() << "，两臂最大差 " << max_diff
              << std::endl;
    DEBUG_EXPECT_TRUE(max_diff <= 1e-5f);

    // 与 T1 的「声明 dims == 真实前向元素数」断言一致
    if (fm.graph && !fm.graph->output.empty() && fm.graph->output[0].type &&
        fm.graph->output[0].type->tensor &&
        fm.graph->output[0].type->tensor->shape.dim.size() == 1) {
        const int64_t declared = fm.graph->output[0].type->tensor->shape.dim[0].dim_value;
        DEBUG_EXPECT_EQ(static_cast<int64_t>(out_direct.size()), declared);
    }
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests();
    if (rc != 0) return rc;   // 真实断言失败优先，绝不被资产跳过码掩盖
    // 资产缺失：默认 → 77（CTest 依据 SKIP_RETURN_CODE 记 Skipped）；
    // MYLIB_REQUIRE_ASSETS 置位 → 1（记 Failed，并打印 [REQUIRE-ASSETS] 原因）
    return test_assets::missing_assets_exit_code(
        test_assets::missing_assets(real_model_paths(), /*verbose=*/false));
}
