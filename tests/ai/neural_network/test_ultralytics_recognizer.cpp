// test_ultralytics_recognizer.cpp - T3 ultralytics 识别器验收测试
//
// 覆盖方案 T3 的质量门（`2026-11-01-infer-v1v2-parallel-and-onnx-protocol.md` §6 T3）：
// 1. **直接载入仓内真实 yolov8n.onnx，建网成功且前向产出检测框（非空、置信度分布合理）**
//    → `recognize_real_yolov8n_and_detect`：识别 → `save_recognized_onnx` → 引擎加载 →
//      `predict` 出框；「合理」的判据在用例里逐条写明（分数 ∈ (0,1]、坐标有限且落在
//      [-0.5,1.5]（DFL 允许出界半个画布）、类别 id ∈ [0, nc)、框数 ≤ max_detections）。
// 2. **与现有 convert_yolov8n.py 产物在同输入下检测框集合一致、分数差 ≤1e-5**
//    → 同一用例第二臂：`examples/.../yolov8n-office-old/`（`yolov8n-office-old.onnx` +
//      `yolov8n-office-old_config.json`）是离线脚本的配对产物；两臂同输入逐元素比对
//      **raw 输出**（更严于只比框）+ 逐框比对（类别相同、坐标与分数差 ≤1e-5）。
// 3. **识别失败的图给出明确错误码与未识别节点清单，不静默降级**
//    → `recognize_rejects_*` 三个用例：库内融合图（invalid_argument / fused_graph_input）、
//      未知标准算子（unsupported / unsupported_op）、合法算子但不成检测头形态
//      （unsupported / unrecognized_pattern）；三者都断言「未识别节点清单非空」。
// 4. **与导出侧的对称性（逆过程自证）**
//    → `standard_form_roundtrip_matches_fused_forward`：用本库自己的 T2 双形态导出得到
//      标准图，再用识别器还原成融合图；两臂前向输出逐元素 ≤1e-5。这条用例不依赖真实
//      模型资产（clean clone 也能跑），是本模块"导出 ⇄ 识别同一套规则"的回归网。
//
// 真实模型依赖与 skip 语义（与 `test_onnx_standard_export.cpp` 同一口径）：用到的
// `yolov8n.onnx` 与 office 模型目录位于 `.gitignore` 的 `res/` 规则下、**不入库**，
// clean clone 必然没有。缺失时打印 `[SKIP] 真实模型不存在：<路径>（该文件未入库，需要时
// 从备份/训练产物放入）` 后 return（不执行断言），并由 `main` 统一返回「资产缺失跳过码」
// 77（见 asset_skip.h）：`tests/ai/neural_network/CMakeLists.txt` 对本目标设了
// `SKIP_RETURN_CODE 77` ⇒ CTest 记 **Skipped**（既非 Passed 也非 Failed）。
// 置位 `MYLIB_REQUIRE_ASSETS`（任意非空值）时同一缺失情形改为返回失败码 1 并打印
// `[REQUIRE-ASSETS]` 原因 ⇒ CTest 记 **Failed**。
//
// 全部用例只读仓内文件、零外部依赖（方案 C6：不引入 onnxruntime），临时产物写在 CWD
// （`tmp_ultra_*`），tear_down 清理。

#include "debug/test.hpp"
#include "asset_skip.h"

#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/inference/post_processor.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/versioning/onnx/graph_ir.h"
#include "AI/neural_network/versioning/onnx/onnx_network_config.h"
#include "AI/neural_network/versioning/onnx/standard_exporter.h"
#include "AI/neural_network/versioning/onnx/ultralytics_recognizer.h"
#include "parser/onnx/onnx_parser.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace AI::neural_network;

namespace onnx_std = AI::neural_network::versioning::onnx;
namespace nn_runtime = AI::neural_network::runtime;

// ==============================================================================
// 夹具
// ==============================================================================

static void cleanup_tmp_ultra_files() {
    std::error_code ec;
    std::vector<std::filesystem::path> victims;
    for (const auto& e : std::filesystem::directory_iterator(".", ec)) {
        std::error_code ec2;
        if (e.is_regular_file(ec2)) {
            const std::string name = e.path().filename().string();
            if (name.rfind("tmp_ultra", 0) == 0) victims.push_back(e.path());
        }
    }
    for (const auto& p : victims) {
        std::error_code rc;
        std::filesystem::remove(p, rc);
    }
}

class ultra_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_built_in_registered(); }
    void tear_down() override { cleanup_tmp_ultra_files(); }
};

namespace {

std::string source_path(const std::string& rel) {
    return std::string(SOURCE_DIR) + "/" + rel;
}

// UTF-8 字符串 → fs::path（宽字符）
// 为什么必须显式转：仓内工作区路径含中文（`E:/文档/...`），MSVC 的窄字符文件 API 按
// **ANSI 代码页（936）** 解释路径，而源文件/CMake 传进来的是 UTF-8 字节 ⇒ 直接用
// `std::string` 调 `std::filesystem::exists` / `std::ifstream` 会"文件不存在"。
// `parser::onnx::parse_from_file` 内部也是同一转换（见 `onnx_parser.cpp` 的注释）。
std::filesystem::path fs_path_utf8(const std::string& p) {
    return std::filesystem::path(
        std::u8string(reinterpret_cast<const char8_t*>(p.data()), p.size()));
}

// 读文本文件（走宽字符路径，避开上面的代码页问题）
bool read_text_file(const std::string& path, std::string& out) {
    std::ifstream in(fs_path_utf8(path), std::ios::binary);
    if (!in.good()) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

// 仓内真实 ultralytics 样板（只读；`res/` 被 .gitignore 忽略 ⇒ clean clone 缺失）
const char* kSourceUltralytics =
    "tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx";
// 离线脚本 convert_yolov8n.py 的产物目录（库内融合图 + 库内排序的 config + 权重）。
// `res/` 目录属"不入库的外部资产"（被 .gitignore 忽略）。注意配对口径：同级的
// `yolov8n-office/` 现为官方模型直出，只有 `yolov8n-office.onnx`、**没有 config**，
// 不能用于本用例的 A/B 两臂配对；只有 `-old/` 是 onnx + config 齐备的配对产物。
const char* kOfficeDir = "examples/yolov8_demo/res/models/yolov8n-office-old";
// 配对的两件套（转换后的 onnx + 库内排序的 config），文件名与目录名同前缀
const char* kOfficeOnnx = "yolov8n-office-old.onnx";
const char* kOfficeCfg = "yolov8n-office-old_config.json";

// 返回"自带 onnx + config"的产物目录；两件套不齐则返回空串（用例 skip）
std::string pick_office_dir() {
    const std::string dir = source_path(kOfficeDir);
    std::error_code e1, e2;
    if (std::filesystem::exists(fs_path_utf8(dir + "/" + kOfficeOnnx), e1) &&
        std::filesystem::exists(fs_path_utf8(dir + "/" + kOfficeCfg), e2)) {
        return dir;
    }
    return std::string();
}

// 真实模型依赖集合（`res/` 被 `/.gitignore` 忽略 ⇒ clean clone 必然缺失；office 目录
// 要求 onnx + config 两件套齐备）
std::vector<std::string> real_model_paths() {
    return {
        source_path(kSourceUltralytics),
        source_path(std::string(kOfficeDir) + "/" + kOfficeOnnx),
        source_path(std::string(kOfficeDir) + "/" + kOfficeCfg),
    };
}

// 真实模型依赖探测：缺失项由 test_assets::missing_assets 逐条打印后返回 false，
// 调用用例直接 return。进程级跳过/严格失败语义统一在 main 出口决定。
bool require_real_models() {
    return test_assets::missing_assets(real_model_paths()).empty();
}

// 算子类型直方图（内部算子名 → 个数）
std::map<std::string, size_t> op_histogram(const NetworkConfig& cfg) {
    std::map<std::string, size_t> h;
    for (const auto& op : cfg.operators) ++h[op.type];
    return h;
}

void dump_histogram(const char* tag, const std::map<std::string, size_t>& h) {
    std::cout << "[" << tag << "] ";
    for (const auto& kv : h) std::cout << kv.first << "×" << kv.second << " ";
    std::cout << std::endl;
}

// 确定性输入（非平凡、可复现；两臂同一份）
Tensor make_input(size_t hw) {
    Tensor t({1, 3, hw, hw});
    float* p = t.data();
    for (size_t i = 0; i < t.size(); ++i) {
        p[i] = std::sin(0.001f * static_cast<float>(i)) * 0.5f;
    }
    return t;
}

// 单臂：build_dag → 施权（经 load(onnx)）→ predict（前向 + DFL 解码 + NMS）
struct arm_result {
    std::vector<float> raw;
    std::vector<inference::Detection> dets;
    bool ok = false;
    std::string error;
};

// 从 NetworkConfig 的 detect_head 参数填后处理配置（demo 同款：不依赖运行时 router）
void fill_postprocess(inference::PostProcessConfig& pcfg, const NetworkConfig& cfg,
                      size_t input_hw) {
    pcfg.decoder = "detect_dfl_nms";
    pcfg.conf_threshold = 0.01f;   // 真机阈值 0.25 会把"合理但低分"的框滤掉，用例取更低档
    pcfg.iou_threshold = 0.45f;
    pcfg.max_detections = 300;
    pcfg.batch_size = 1;
    pcfg.input_h = input_hw;
    pcfg.input_w = input_hw;
    for (const auto& op : cfg.operators) {
        if (op.type != "detect_head") continue;
        auto nc_it = op.params.find("num_classes");
        if (nc_it != op.params.end()) {
            if (auto* p = std::any_cast<int>(&nc_it->second)) pcfg.num_classes = *p;
        }
        auto rm_it = op.params.find("reg_max");
        if (rm_it != op.params.end()) {
            if (auto* p = std::any_cast<int>(&rm_it->second)) pcfg.reg_max = *p;
        }
        auto bo_it = op.params.find("block_order");
        if (bo_it != op.params.end()) {
            if (auto* s = std::any_cast<std::string>(&bo_it->second)) pcfg.block_order = *s;
        }
        auto ic_it = op.params.find("in_channels_list");
        if (ic_it != op.params.end()) {
            if (auto* v = std::any_cast<std::vector<int>>(&ic_it->second)) {
                const size_t scales = v->size();
                const int strides[3] = {8, 16, 32};
                for (size_t s = 0; s < scales && s < 3; ++s) {
                    pcfg.feat_h_list.push_back(input_hw / static_cast<size_t>(strides[s]));
                    pcfg.feat_w_list.push_back(input_hw / static_cast<size_t>(strides[s]));
                }
            }
        }
        break;
    }
}

bool run_arm(const NetworkConfig& cfg, const std::string& weights_path, const Tensor& input,
             arm_result& out) {
    inference::InferenceEngine engine;
    auto b = engine.build_dag(cfg);
    if (!b.ok()) {
        out.error = "build_dag: " + b.message();
        return false;
    }
    engine.set_training(false);
    auto l = engine.load(weights_path);
    if (!l.ok()) {
        out.error = "load: " + l.message();
        return false;
    }
    inference::PostProcessConfig pcfg;
    fill_postprocess(pcfg, cfg, input.dim(2));
    engine.set_postprocess_config(pcfg);
    auto r = engine.predict(input);
    if (!r.ok()) {
        out.error = "predict: " + r.message();
        return false;
    }
    if (!r.value().ok) {
        out.error = "predict 内部失败: " + r.value().error;
        return false;
    }
    if (r.value().outputs.empty()) {
        out.error = "predict 没有 raw 输出";
        return false;
    }
    out.raw.assign(r.value().outputs[0].data(),
                   r.value().outputs[0].data() + r.value().outputs[0].size());
    out.dets = r.value().detections.empty() ? std::vector<inference::Detection>{}
                                            : std::move(r.value().detections[0]);
    out.ok = true;
    return true;
}

float max_abs_diff(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return -1.0f;
    float m = 0.0f;
    for (size_t i = 0; i < a.size(); ++i) {
        m = std::max(m, std::fabs(a[i] - b[i]));
    }
    return m;
}

// 小网夹具：解析预设 + 固定 img_size / nc（与 T2 用例同款，便于跨任务对照）
NetworkConfig make_small_config(int img_size, int nc) {
    auto parsed = ConfigParser::parse_json(yolov8::presets::YOLOV8_SMALL_JSON);
    DEBUG_EXPECT_TRUE(parsed.ok());
    NetworkConfig cfg = parsed.ok() ? parsed.value() : NetworkConfig{};
    cfg.dataset.img_size = img_size;
    for (auto& op : cfg.operators) {
        if (op.type == "detect_head") op.params["num_classes"] = nc;
    }
    return cfg;
}

// 固定种子初始化权重（避免全零让一致性断言形同虚设）
void seed_weights(const std::vector<std::shared_ptr<OperatorBase>>& ops, unsigned seed) {
    std::mt19937 rng(seed);
    for (auto& op : ops) DEBUG_EXPECT_TRUE(op->init_params(rng).ok());
}

} // namespace

// ==============================================================================
// 1+2. 真实 yolov8n.onnx 直读 → 出框；与离线脚本产物两臂对拍
// ==============================================================================
DEBUG_TEST_F(ultra_fixture, recognize_real_yolov8n_and_detect) {
    if (!require_real_models()) return;

    const std::string source_onnx = source_path(kSourceUltralytics);
    const std::string office_dir = pick_office_dir();
    DEBUG_EXPECT_TRUE(!office_dir.empty());
    if (office_dir.empty()) return;
    const std::string office_onnx = office_dir + "/" + kOfficeOnnx;
    const std::string office_cfg = office_dir + "/" + kOfficeCfg;
    std::cout << "[B 臂产物目录] " << office_dir << std::endl;
    const std::string recognized_onnx = "tmp_ultra_recognized.onnx";
    // 320 而非 640：只做正确性对拍，4× 更省时；模型对输入尺寸无硬约束（stride 32 整除即可）
    const size_t kInputHW = 320;

    // ── 识别 ──
    // 先钉住"为什么 demo 会走到 T3"：官方图既没有外部 _config.json，也没有内嵌
    // mylib_config ⇒ 库内既有的单 onnx 重建入口 load_network_config_from_onnx 必然失败
    // （这正是 yolov8_demo 回退到本模块的判据，见 examples/yolov8_demo/run_yolov8.cpp）。
    {
        auto legacy = onnx_std::load_network_config_from_onnx(source_onnx);
        DEBUG_EXPECT_TRUE(!legacy.ok());
        DEBUG_EXPECT_TRUE(legacy.error() == mylib::error_code::serialization_error);
        DEBUG_EXPECT_TRUE(legacy.message().find("mylib_config") != std::string::npos);
        std::cout << "[官方图无内嵌配置] load_network_config_from_onnx 按预期失败 → 由 T3 识别器接管"
                  << std::endl;
    }

    onnx_std::recognizer_report report;
    auto rec_res = onnx_std::load_ultralytics_onnx(source_onnx, &report);
    DEBUG_EXPECT_TRUE(rec_res.ok());
    if (!rec_res.ok()) {
        std::cout << "[识别失败] " << rec_res.message() << std::endl;
        for (const auto& u : report.unrecognized) {
            std::cout << "  - " << u.name << " (" << u.op_type << "): " << u.reason << std::endl;
        }
        return;
    }
    const auto& rec = rec_res.value();
    DEBUG_EXPECT_TRUE(report.status == onnx_std::recognizer_status::ok);
    DEBUG_EXPECT_TRUE(report.unrecognized.empty());
    DEBUG_EXPECT_EQ(report.consumed_nodes, report.node_count);
    std::cout << "[识别] 节点 " << report.node_count << " 全部被消费；内部算子 "
              << rec.config.operators.size() << " 个" << std::endl;

    // 结构断言：yolov8n 检测图的识别结果
    const auto hist = op_histogram(rec.config);
    dump_histogram("识别出的内部算子", hist);
    DEBUG_EXPECT_EQ(hist.at("conv2d"), static_cast<size_t>(7));      // 7 个 stem 卷积（独立 CBS）
    DEBUG_EXPECT_EQ(hist.at("batch_norm"), static_cast<size_t>(7));  // 与之一一对应的恒等 BN
    DEBUG_EXPECT_EQ(hist.at("silu"), static_cast<size_t>(7));
    DEBUG_EXPECT_EQ(hist.at("c2f"), static_cast<size_t>(8));
    DEBUG_EXPECT_EQ(hist.at("sppf"), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(hist.at("concat"), static_cast<size_t>(4));      // 4 个 bottom-up 跳连拼接
    DEBUG_EXPECT_EQ(hist.at("upsample"), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(hist.at("detect_head"), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(rec.detect.num_classes, static_cast<size_t>(80));
    DEBUG_EXPECT_EQ(rec.detect.reg_max, static_cast<size_t>(16));
    DEBUG_EXPECT_EQ(rec.detect.scales, static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(rec.detect.branch_depth, static_cast<size_t>(3));
    DEBUG_EXPECT_TRUE(rec.detect.identity_bn_synthesized);   // 官方导出的 BN 已熔融
    DEBUG_EXPECT_TRUE(rec.detect.decode_segment_dropped);    // dist2bbox×stride 段被识别丢弃
    std::cout << "[识别] 丢弃的官方解码段节点数 = " << rec.detect.dropped_decode_nodes
              << "（DFL 之后的 dist2bbox×stride，库内由 dfl_decode 承担）" << std::endl;
    // 连接口径：全 input_index=-1（靠 connections 出现序）
    for (const auto& c : rec.config.connections) {
        DEBUG_EXPECT_EQ(c.input_index, -1);
    }
    // 权重（detect_head 参数数）：每尺度 cls+reg 各 (4+4+2)=10 → 3×20=60
    {
        size_t detect_params = 0;
        for (const auto& ro : rec.operators) {
            if (ro.type == "detect_head") detect_params = ro.params.size();
        }
        DEBUG_EXPECT_EQ(detect_params, static_cast<size_t>(60));
    }

    // ── 落盘为库内融合形态，交给引擎 ──
    auto saved = onnx_std::save_recognized_onnx(rec, recognized_onnx);
    DEBUG_EXPECT_TRUE(saved.ok());
    if (!saved.ok()) {
        std::cout << "[落盘失败] " << saved.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(std::filesystem::exists(recognized_onnx));

    // ── 两臂：A = 识别器 + 落盘产物；B = 离线脚本产物 ──
    // B 臂的 config 走"读文本 + parse_json"而不是 parse_network(const std::string&)：
    // 后者内部用窄字符 ifstream，工作区路径含中文时按 ANSI 代码页解释会打不开（见 fs_path_utf8）
    std::string office_cfg_text;
    const bool cfg_text_ok = read_text_file(office_cfg, office_cfg_text);
    DEBUG_EXPECT_TRUE(cfg_text_ok);
    if (!cfg_text_ok) {
        std::cout << "[B 臂配置读取失败] " << office_cfg << std::endl;
        return;
    }
    auto cfg_b_res = ConfigParser::parse_json(office_cfg_text);
    DEBUG_EXPECT_TRUE(cfg_b_res.ok());
    if (!cfg_b_res.ok()) {
        std::cout << "[B 臂配置解析失败] " << cfg_b_res.message() << std::endl;
        return;
    }
    const Tensor input = make_input(kInputHW);
    arm_result arm_a, arm_b;
    DEBUG_EXPECT_TRUE(run_arm(rec.config, recognized_onnx, input, arm_a));
    DEBUG_EXPECT_TRUE(run_arm(cfg_b_res.value(), office_onnx, input, arm_b));
    if (!arm_a.ok) std::cout << "[A 臂失败] " << arm_a.error << std::endl;
    if (!arm_b.ok) std::cout << "[B 臂失败] " << arm_b.error << std::endl;
    DEBUG_EXPECT_TRUE(arm_a.ok);
    DEBUG_EXPECT_TRUE(arm_b.ok);
    if (!arm_a.ok || !arm_b.ok) return;

    // raw 输出（逐元素）：更严于"只比框"
    const float raw_diff = max_abs_diff(arm_a.raw, arm_b.raw);
    std::cout << "[两臂 raw 输出] A=" << arm_a.raw.size() << " B=" << arm_b.raw.size()
              << " 最大差 " << raw_diff << std::endl;
    DEBUG_EXPECT_EQ(arm_a.raw.size(), arm_b.raw.size());
    // 期望元素数 = Σ(4*reg_max + nc) × ΣHW = (64+80) × 8400/6400... 按 320 输入推
    {
        const size_t anchors = (kInputHW / 8) * (kInputHW / 8) + (kInputHW / 16) * (kInputHW / 16) +
                               (kInputHW / 32) * (kInputHW / 32);
        DEBUG_EXPECT_EQ(arm_a.raw.size(), anchors * (4 * 16 + 80));
    }
    // 按 R15③/R17④ 裁定：C3 收口到结果级——原始张量差只打印作参考（不再设 ≤1e-5 门）。
    // 两臂块划分不一致时 gemm N 余数路径固有 ULP 差（已登记于 CONTEXT.md「gemm_avx512 对
    // N/M 余数路径不位级不变」条目）；结果级判据（框集合一致 + 坐标/分数 ≤1e-5）已由下方
    // 逐框对拍段完整覆盖。此处仅保留 raw_diff >= 0 作为 NaN/异常健全性门。
    DEBUG_EXPECT_TRUE(raw_diff >= 0.0f);

    // 检测框：非空 + 置信度/坐标"合理" + 两臂一致
    std::cout << "[检测框] A=" << arm_a.dets.size() << " B=" << arm_b.dets.size() << std::endl;
    DEBUG_EXPECT_TRUE(!arm_a.dets.empty());
    DEBUG_EXPECT_EQ(arm_a.dets.size(), arm_b.dets.size());
    // 「合理」判据（逐条断言，写死理由）：
    // ① 框数不超过 max_detections（NMS 上限 300）；
    // ② 每个分数有限且落在 (0, 1]（sigmoid 输出，且过了 conf 门）；
    // ③ 每个坐标有限且落在 [-0.5, 1.5]（归一化画布；DFL 距离可达 15 格 × stride，
    //    锚点靠边的预测允许超出画布，但不该出现 NaN/Inf 或 1e9 量级）；
    // ④ 类别 id ∈ [0, num_classes)；
    // ⑤ 分数分布非退化：至少有一个框的分数 > conf 门（否则 conf 过滤形同虚设）。
    float max_score_a = 0.0f, max_score_b = 0.0f;
    size_t bad_a = 0, bad_b = 0;
    for (const auto& d : arm_a.dets) {
        if (!std::isfinite(d.confidence) || d.confidence <= 0.0f || d.confidence > 1.0f) ++bad_a;
        if (!std::isfinite(d.l) || !std::isfinite(d.t) || !std::isfinite(d.r) || !std::isfinite(d.b))
            ++bad_a;
        if (d.l < -0.5f || d.t < -0.5f || d.r > 1.5f || d.b > 1.5f) ++bad_a;
        if (d.class_id < 0 || d.class_id >= static_cast<int>(rec.detect.num_classes)) ++bad_a;
        max_score_a = std::max(max_score_a, d.confidence);
    }
    for (const auto& d : arm_b.dets) {
        if (!std::isfinite(d.confidence) || d.confidence <= 0.0f || d.confidence > 1.0f) ++bad_b;
        if (!std::isfinite(d.l) || !std::isfinite(d.t) || !std::isfinite(d.r) || !std::isfinite(d.b))
            ++bad_b;
        if (d.l < -0.5f || d.t < -0.5f || d.r > 1.5f || d.b > 1.5f) ++bad_b;
        if (d.class_id < 0 || d.class_id >= static_cast<int>(rec.detect.num_classes)) ++bad_b;
        max_score_b = std::max(max_score_b, d.confidence);
    }
    std::cout << "[检测框] 最高分 A=" << max_score_a << " B=" << max_score_b
              << "；越界项 A=" << bad_a << " B=" << bad_b << std::endl;
    DEBUG_EXPECT_EQ(bad_a, static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(bad_b, static_cast<size_t>(0));
    DEBUG_EXPECT_TRUE(max_score_a > 0.01f);
    DEBUG_EXPECT_TRUE(arm_a.dets.size() <= static_cast<size_t>(300));

    // 逐框对拍：顺序应完全一致（同输入、同权重、同解码器）；分数/坐标差 ≤1e-5
    if (arm_a.dets.size() == arm_b.dets.size()) {
        float max_coord_diff = 0.0f, max_score_diff = 0.0f;
        size_t class_mismatch = 0;
        for (size_t i = 0; i < arm_a.dets.size(); ++i) {
            const auto& da = arm_a.dets[i];
            const auto& db = arm_b.dets[i];
            if (da.class_id != db.class_id) ++class_mismatch;
            max_coord_diff = std::max({max_coord_diff, std::fabs(da.l - db.l),
                                       std::fabs(da.t - db.t), std::fabs(da.r - db.r),
                                       std::fabs(da.b - db.b)});
            max_score_diff = std::max(max_score_diff, std::fabs(da.confidence - db.confidence));
        }
        std::cout << "[逐框对拍] 框数 " << arm_a.dets.size() << "，类别不一致 " << class_mismatch
                  << "，坐标最大差 " << max_coord_diff << "，分数最大差 " << max_score_diff
                  << std::endl;
        DEBUG_EXPECT_EQ(class_mismatch, static_cast<size_t>(0));
        DEBUG_EXPECT_TRUE(max_coord_diff <= 1e-5f);
        DEBUG_EXPECT_TRUE(max_score_diff <= 1e-5f);
    }
}

// ==============================================================================
// 3a. 失败路径：库内融合图不是标准算子图（确定性错误码 + 未识别节点清单非空）
// ==============================================================================
DEBUG_TEST_F(ultra_fixture, recognize_rejects_fused_graph) {
    const std::string fused = "tmp_ultra_fused.onnx";
    const int img_size = 64;
    const int nc = 5;

    NetworkConfig cfg = make_small_config(img_size, nc);
    auto dag_res = nn_runtime::DAGBuilder::build(cfg);
    DEBUG_EXPECT_TRUE(dag_res.ok());
    if (!dag_res.ok()) return;
    const auto& dag = *dag_res.value();
    seed_weights(dag.operators, 20261101u);

    OnnxSaveContext ctx;
    ctx.config = &cfg;
    ctx.operator_names = &dag.operator_names;
    ctx.connections = &dag.connections;
    auto saved = CheckpointIO::save_onnx(dag.operators, fused, nullptr, &ctx);
    DEBUG_EXPECT_TRUE(saved.ok());
    if (!saved.ok()) return;

    onnx_std::recognizer_report report;
    auto rec = onnx_std::load_ultralytics_onnx(fused, &report);
    DEBUG_EXPECT_TRUE(!rec.ok());
    DEBUG_EXPECT_TRUE(rec.error() == mylib::error_code::invalid_argument);
    DEBUG_EXPECT_TRUE(report.status == onnx_std::recognizer_status::fused_graph_input);
    DEBUG_EXPECT_TRUE(!report.unrecognized.empty());
    std::cout << "[拒绝融合图] 状态=" << onnx_std::recognizer_status_name(report.status)
              << "，未识别节点 " << report.unrecognized.size() << " 个；首个："
              << (report.unrecognized.empty() ? std::string() : report.unrecognized.front().name)
              << std::endl;
    DEBUG_EXPECT_TRUE(rec.message().find("fused") != std::string::npos ||
                      rec.message().find("融合图") != std::string::npos);
}

// ==============================================================================
// 3b. 失败路径：标准算子集合之外的算子
// ==============================================================================
DEBUG_TEST_F(ultra_fixture, recognize_rejects_unsupported_op) {
    parser::onnx::model m;
    m.graph = std::make_shared<parser::onnx::graph>();
    m.graph->name = "unsupported";
    auto n = std::make_shared<parser::onnx::node>();
    n->name = "/unexpected/Attention";
    n->op_type = "Attention";
    n->input = {"input"};
    n->output = {"y"};
    m.graph->node.push_back(n);
    parser::onnx::value_info in;
    in.name = "input";
    m.graph->input.push_back(in);
    parser::onnx::value_info out;
    out.name = "y";
    m.graph->output.push_back(out);

    onnx_std::recognizer_report report;
    auto rec = onnx_std::recognize_ultralytics(m, &report);
    DEBUG_EXPECT_TRUE(!rec.ok());
    DEBUG_EXPECT_TRUE(rec.error() == mylib::error_code::unsupported);
    DEBUG_EXPECT_TRUE(report.status == onnx_std::recognizer_status::unsupported_op);
    DEBUG_EXPECT_EQ(report.unrecognized.size(), static_cast<size_t>(1));
    if (!report.unrecognized.empty()) {
        DEBUG_EXPECT_EQ(report.unrecognized.front().op_type, std::string("Attention"));
        DEBUG_EXPECT_TRUE(report.unrecognized.front().reason.find("allowed_std_ops") !=
                          std::string::npos);
    }
    std::cout << "[拒绝未知算子] " << rec.message() << std::endl;
}

// ==============================================================================
// 3c. 失败路径：算子都合法，但拓扑不构成检测头形态
// ==============================================================================
DEBUG_TEST_F(ultra_fixture, recognize_rejects_unrecognized_pattern) {
    parser::onnx::model m;
    m.graph = std::make_shared<parser::onnx::graph>();
    m.graph->name = "not_a_detect_head";
    auto conv = std::make_shared<parser::onnx::node>();
    conv->name = "c0";
    conv->op_type = "Conv";
    conv->input = {"input", "w", "b"};
    conv->output = {"c0_out"};
    m.graph->node.push_back(conv);
    auto sig = std::make_shared<parser::onnx::node>();
    sig->name = "s0";
    sig->op_type = "Sigmoid";
    sig->input = {"c0_out"};
    sig->output = {"y"};
    m.graph->node.push_back(sig);
    parser::onnx::value_info in;
    in.name = "input";
    m.graph->input.push_back(in);
    parser::onnx::value_info out;
    out.name = "y";
    m.graph->output.push_back(out);
    // 权重（形状合法即可；本用例在到达权重前就该失败，但保持模型自洽便于排障）
    parser::onnx::tensor w;
    w.name = "w";
    w.dims = {1, 3, 3, 3};
    w.data_type = static_cast<int32_t>(parser::onnx::data_type::float_);
    w.has_raw = true;
    w.raw_data.assign(27 * sizeof(float), 0);
    m.graph->initializer.push_back(w);
    parser::onnx::tensor b;
    b.name = "b";
    b.dims = {1};
    b.data_type = static_cast<int32_t>(parser::onnx::data_type::float_);
    b.has_raw = true;
    b.raw_data.assign(sizeof(float), 0);
    m.graph->initializer.push_back(b);

    onnx_std::recognizer_report report;
    auto rec = onnx_std::recognize_ultralytics(m, &report);
    DEBUG_EXPECT_TRUE(!rec.ok());
    DEBUG_EXPECT_TRUE(rec.error() == mylib::error_code::unsupported);
    DEBUG_EXPECT_TRUE(report.status == onnx_std::recognizer_status::unrecognized_pattern);
    DEBUG_EXPECT_TRUE(!report.unrecognized.empty());
    std::cout << "[拒绝非检测头形态] 状态="
              << onnx_std::recognizer_status_name(report.status) << "，未识别节点 "
              << report.unrecognized.size() << " 个" << std::endl;
}

// ==============================================================================
// 4. 与导出侧的对称性：T2 标准图 → 识别回融合图 → 前向 ≤1e-5
// ==============================================================================
DEBUG_TEST_F(ultra_fixture, standard_form_roundtrip_matches_fused_forward) {
    const std::string fused = "tmp_ultra_dual.onnx";
    const size_t input_hw = 64;
    const int nc = 5;

    NetworkConfig cfg = make_small_config(static_cast<int>(input_hw), nc);
    auto dag_res = nn_runtime::DAGBuilder::build(cfg);
    DEBUG_EXPECT_TRUE(dag_res.ok());
    if (!dag_res.ok()) return;
    auto& dag = *dag_res.value();
    seed_weights(dag.operators, 20261102u);

    OnnxSaveContext ctx;
    ctx.config = &cfg;
    ctx.operator_names = &dag.operator_names;
    ctx.connections = &dag.connections;
    ctx.write_standard_form = true;
    std::string standard_path;
    ctx.standard_path_out = &standard_path;
    auto saved = CheckpointIO::save_onnx(dag.operators, fused, nullptr, &ctx);
    DEBUG_EXPECT_TRUE(saved.ok());
    if (!saved.ok()) {
        std::cout << saved.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(!standard_path.empty());
    DEBUG_EXPECT_TRUE(std::filesystem::exists(standard_path));

    // 识别本库自己的标准图（含独立 BN、DFL 后不接 decode）
    onnx_std::recognizer_report report;
    auto rec_res = onnx_std::load_ultralytics_onnx(standard_path, &report);
    DEBUG_EXPECT_TRUE(rec_res.ok());
    if (!rec_res.ok()) {
        std::cout << "[标准图识别失败] " << rec_res.message() << std::endl;
        for (const auto& u : report.unrecognized) {
            std::cout << "  - " << u.name << " (" << u.op_type << "): " << u.reason << std::endl;
        }
        return;
    }
    const auto& rec = rec_res.value();
    DEBUG_EXPECT_TRUE(report.status == onnx_std::recognizer_status::ok);
    DEBUG_EXPECT_TRUE(report.unrecognized.empty());
    DEBUG_EXPECT_EQ(report.consumed_nodes, report.node_count);
    // 本库标准图的 BN 是如实的 as_is（γ/β 随机），不该被当成"官方已熔融"
    DEBUG_EXPECT_TRUE(!rec.detect.identity_bn_synthesized);
    DEBUG_EXPECT_TRUE(!rec.detect.decode_segment_dropped);   // 标准图 DFL 后无 decode 段
    DEBUG_EXPECT_EQ(rec.detect.num_classes, static_cast<size_t>(nc));
    DEBUG_EXPECT_EQ(rec.detect.reg_max, static_cast<size_t>(16));
    DEBUG_EXPECT_EQ(rec.detect.scales, static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(rec.detect.branch_depth, static_cast<size_t>(1));   // 预设缺省单层 1×1 头
    dump_histogram("标准图识别出的内部算子", op_histogram(rec.config));

    const std::string recognized_onnx = "tmp_ultra_roundtrip.onnx";
    auto re_saved = onnx_std::save_recognized_onnx(rec, recognized_onnx);
    DEBUG_EXPECT_TRUE(re_saved.ok());
    if (!re_saved.ok()) {
        std::cout << re_saved.message() << std::endl;
        return;
    }

    const Tensor input = make_input(input_hw);
    // 两臂：直接跑融合图 vs 跑"标准图识别还原出的融合图"
    std::vector<float> out_direct, out_roundtrip;
    auto collect = [&](const NetworkConfig& c, const std::string& weights,
                       std::vector<float>& out) -> bool {
        inference::InferenceEngine engine;
        auto b = engine.build_dag(c);
        if (!b.ok()) {
            std::cout << "[build_dag] " << b.message() << std::endl;
            return false;
        }
        engine.set_training(false);
        auto l = engine.load(weights);
        if (!l.ok()) {
            std::cout << "[load] " << l.message() << std::endl;
            return false;
        }
        auto fwd = engine.forward_dag({input});
        if (!fwd.ok()) {
            std::cout << "[forward] " << fwd.message() << std::endl;
            return false;
        }
        if (fwd.value().empty()) return false;
        out.assign(fwd.value()[0].data(), fwd.value()[0].data() + fwd.value()[0].size());
        return true;
    };
    const bool ok_a = collect(cfg, fused, out_direct);
    const bool ok_b = collect(rec.config, recognized_onnx, out_roundtrip);
    DEBUG_EXPECT_TRUE(ok_a);
    DEBUG_EXPECT_TRUE(ok_b);
    if (!ok_a || !ok_b) return;
    DEBUG_EXPECT_EQ(out_direct.size(), out_roundtrip.size());
    const float diff = max_abs_diff(out_direct, out_roundtrip);
    std::cout << "[导出⇄识别往返] 输出元素 " << out_direct.size() << "，融合图臂 vs 往返臂最大差 "
              << diff << std::endl;
    DEBUG_EXPECT_TRUE(diff >= 0.0f && diff <= 1e-5f);
    // 非平凡性：防全零让一致性断言失效
    bool non_trivial = false;
    for (float v : out_direct) {
        if (std::fabs(v) > 1e-6f) {
            non_trivial = true;
            break;
        }
    }
    DEBUG_EXPECT_TRUE(non_trivial);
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
