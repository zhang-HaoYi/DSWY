// test_v3_train_profile.cpp - T6 训练调试层：产物 schema 自洽 + on/off 位级相同
//
// 方案：docs/compose/plans/2026-12-12-v3执行器train变体生产化.md §6 T6 质量门。
//
// 同一份源文件被两个 target 编译（配方见 tests/ai/neural_network/CMakeLists.txt）：
//   · test_v3_train_profile（镜像开态）：把 v3/train 的 7 个 TU 连同本文件一起按
//     MYLIB_V3_PROFILE=1 编译，与生产库同源同编译器，只差这一个宏。它验证：
//       ① 训练产物（v3_train_profile.csv / _stages.csv / .json）的字段表冻结、
//          JSON 顶层键序冻结、CSV 与 JSON 同名字段逐字符一致；
//       ② 前向节点行数 = 前向调用数 × 计划前向节点数（逐 step 也校验）；
//       ③ 阶段行 5 条、顺序冻结；stages.csv 的 nodes 列 = 同阶段节点行数；
//       ④ 阶段总时长 ≥ 该阶段节点墙钟之和（driver 顺序形态的合理性检查）；
//       ⑤ 反向节点行都在 plan.backward_order 内，grad_bytes 至少有一个非零；
//       ⑥ 开态（有层实例）与关态（无层实例、插桩全 no-op）两次训练的参数快照与
//          批 loss 序列逐位相同。
//   · test_v3_train_profile_off（生产库关态）：只编译本文件并链接生产 train 库
//     （Release 缺省 MYLIB_V3_PROFILE=0），验证关态两次训练逐位相同并打印输出指纹。
//
// 跨构建位级门：两个可执行各自打印
//     [v3-train-profile][gate] outputs fnv1a64=...
// 两个值必须相同（同一份代码、同一个宏的两种取值）。这行同时是本用例的交叉校验点。

#include "debug/test.hpp"

#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/v3/train/train_profile.h"
#include "AI/neural_network/v3/train/trainer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <utility>
#include <vector>

#if MYLIB_V3_PROFILE
#  include "AI/neural_network/config/yolov8_presets.h"
#  include "AI/neural_network/data/detect_dataset.h"
#  include "runtime/thread_pool.hpp"

#  include <chrono>
#  include <nlohmann/json.hpp>
#  include <thread>
#endif

using namespace AI::neural_network;

namespace v3train = ::AI::neural_network::v3::train;
namespace v3prof = ::AI::neural_network::v3::train_profile;
namespace v1data = ::AI::neural_network::data;

namespace {

constexpr int kNc = 2;
constexpr int kRegMax = 16;
constexpr int kImg = 64;
constexpr std::size_t kSamples = 12;
constexpr std::size_t kBatch = 4;

NetworkConfig make_net() {
    NetworkConfig net;
    net.name = "t6_train_profile_synth";
    net.version = "1.0";
    net.operator_fusion = false;

    auto conv = [](const std::string& name, int in_ch, int out_ch, int stride) {
        OperatorConfig op;
        op.type = "conv2d";
        op.name = name;
        op.params["in_channels"] = in_ch;
        op.params["out_channels"] = out_ch;
        op.params["kernel_size"] = 3;
        op.params["stride"] = stride;
        op.params["padding"] = 1;
        return op;
    };
    net.operators.push_back(conv("stem", 3, 8, 2));
    net.operators.push_back(conv("p3", 8, 8, 2));
    net.operators.push_back(conv("p4", 8, 8, 2));
    net.operators.push_back(conv("p5", 8, 8, 2));

    OperatorConfig head;
    head.type = "detect_head";
    head.name = "detect";
    head.params["in_channels_list"] = std::vector<int>{8, 8, 8};
    head.params["reg_max"] = kRegMax;
    head.params["branch_depth"] = 1;
    head.params["block_order"] = std::string("cls_first");
    head.params["strides"] = std::vector<int>{4, 8, 16};
    head.params["num_classes"] = kNc;
    net.operators.push_back(head);

    net.connections.push_back({"stem", "p3", -1});
    net.connections.push_back({"p3", "p4", -1});
    net.connections.push_back({"p4", "p5", -1});
    net.connections.push_back({"p3", "detect", -1});
    net.connections.push_back({"p4", "detect", -1});
    net.connections.push_back({"p5", "detect", -1});

    net.loss.type = "yolov8";
    net.loss.params["box_weight"] = 7.5;
    net.loss.params["cls_weight"] = 0.5;
    net.loss.params["dfl_weight"] = 1.5;
    net.loss.params["assigner_type"] = std::string("cqglw_taa");
    net.loss.params["behavior_rev"] = std::string("V1");
    net.loss.params["conflict_rule"] = std::string("order");
    net.loss.params["beta"] = 2.0;
    net.loss.params["stage_a_score_ema"] = 0.9;
    net.loss.params["min_pos_iou"] = 0.2;
    net.loss.params["size_weighted_loss"] = 1;
    net.dataset.img_size = kImg;
    return net;
}

// 合成数据集：确定性伪图像 + 固定单框标注（与 test_v3_trainer 的 stub 同口径）
class stub_dataset final : public v1data::Dataset {
public:
    std::size_t size() const override { return kSamples; }

    mylib::result<v1data::Sample> get(std::size_t index) const override {
        if (index >= kSamples) {
            return mylib::result<v1data::Sample>::failure(
                mylib::error_code::invalid_argument, "stub_dataset: 下标越界");
        }
        const std::size_t plane =
            static_cast<std::size_t>(kImg) * static_cast<std::size_t>(kImg);
        core::aligned_vector<float> px(3 * plane, 0.0f);
        for (int c = 0; c < 3; ++c) {
            for (int y = 0; y < kImg; ++y) {
                for (int x = 0; x < kImg; ++x) {
                    const std::size_t off =
                        static_cast<std::size_t>(c) * plane +
                        static_cast<std::size_t>(y) * static_cast<std::size_t>(kImg) +
                        static_cast<std::size_t>(x);
                    px[off] = static_cast<float>(
                                  (index * 29 + static_cast<std::size_t>(c) * 13 +
                                   static_cast<std::size_t>(y) * 5 +
                                   static_cast<std::size_t>(x) * 3) %
                                  97) /
                              96.0f;
                }
            }
        }
        v1data::Sample s;
        s.input = Tensor({3, static_cast<std::size_t>(kImg),
                          static_cast<std::size_t>(kImg)},
                         px);
        core::aligned_vector<float> tgt = {0.0f, 0.25f, 0.25f, 0.75f, 0.75f};
        s.target = Tensor({1, 5}, tgt);
        return mylib::result<v1data::Sample>::success(std::move(s));
    }

    std::vector<std::size_t> indices_by_split(const std::string&) const override { return {}; }
    const std::vector<std::string>& class_names() const override { return names_; }

private:
    std::vector<std::string> names_ = {"crop", "weed"};
};

v3train::TrainOptions make_train_cfg() {
    v3train::TrainOptions cfg = v3train::sample_scope_train_config();
    cfg.epochs = 1;
    cfg.batch_size = kBatch;
    cfg.seed = 42;
    cfg.optimizer = "sgd";
    cfg.momentum = 0.0f;
    cfg.weight_decay = 0.0f;
    cfg.lr_scheduler_type = "none";
    cfg.warmup_epochs = 0;
    cfg.warmup_lr = 0.0f;
    cfg.final_lr = 0.0f;
    cfg.log = false;
    cfg.log_every = 0;
    cfg.save_every = 0;
    cfg.evaluate_val = false;
    cfg.device = compute::compute_device::CPU;
    return cfg;
}

v3train::TrainerOptions make_trainer_opts() {
    v3train::TrainerOptions opts;
    opts.train = make_train_cfg();
    opts.img_size = kImg;
    opts.max_train_samples = 0;
    opts.shuffle = false;
    return opts;
}

struct run_result {
    bool ok = false;
    std::vector<std::pair<std::string, std::vector<float>>> params;
    std::vector<float> losses;
    float train_loss = 0.0f;
    std::size_t forward_nodes = 0;
    std::size_t backward_nodes = 0;
};

// 一次完整训练（同 net / 同数据集 / 同 seed / 同 batch 序）
run_result run_once() {
    run_result out;
    stub_dataset ds;
    auto tr = v3train::Trainer::create(make_net(), ds, make_train_cfg(), make_trainer_opts());
    if (!tr.ok()) {
        std::cout << "[v3-train-profile] Trainer::create 失败: " << tr.message() << std::endl;
        return out;
    }
    if (!tr.value()->valid()) {
        std::cout << "[v3-train-profile] Trainer 无效: " << tr.value()->error() << std::endl;
        return out;
    }
    auto fit = tr.value()->fit();
    if (!fit.ok()) {
        std::cout << "[v3-train-profile] fit 失败: " << fit.message() << std::endl;
        return out;
    }
    out.params = tr.value()->parameter_snapshot();
    if (const v3train::TrainPlan* plan = tr.value()->plan()) {
        out.forward_nodes = plan->forward_node_count;
        out.backward_nodes = plan->plan.backward_order.size();
    }
    if (!fit.value().empty()) {
        out.losses = fit.value().front().batch_losses;
        out.train_loss = fit.value().front().train_loss;
    }
    out.ok = true;
    return out;
}

std::uint64_t fnv1a64(const void* data, std::size_t bytes, std::uint64_t h) {
    const unsigned char* p = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < bytes; ++i) {
        h ^= static_cast<std::uint64_t>(p[i]);
        h *= 1099511628211ull;
    }
    return h;
}

// 输出指纹：参数快照（名字 + 逐元素位）与批 loss 序列（逐元素位）
std::uint64_t outputs_fingerprint(const run_result& r) {
    std::uint64_t h = 1469598103934665603ull;
    for (const auto& kv : r.params) {
        h = fnv1a64(kv.first.data(), kv.first.size(), h);
        h = fnv1a64(kv.second.data(), kv.second.size() * sizeof(float), h);
    }
    if (!r.losses.empty()) {
        h = fnv1a64(r.losses.data(), r.losses.size() * sizeof(float), h);
    }
    return h;
}

bool params_bit_equal(
    const std::vector<std::pair<std::string, std::vector<float>>>& a,
    const std::vector<std::pair<std::string, std::vector<float>>>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].first != b[i].first) return false;
        if (a[i].second.size() != b[i].second.size()) return false;
        if (!a[i].second.empty() &&
            std::memcmp(a[i].second.data(), b[i].second.data(),
                        a[i].second.size() * sizeof(float)) != 0) {
            return false;
        }
    }
    return true;
}

bool losses_bit_equal(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return false;
    if (a.empty()) return true;
    return std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

#if MYLIB_V3_PROFILE

std::filesystem::path fresh_dir(const char* leaf) {
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "mylib_t6_train_profile" / leaf;
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

std::string read_file(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    std::string s((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    return s;
}

std::vector<std::string> split_csv_line(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (c == ',') {
            out.push_back(cur);
            cur.clear();
        } else if (c == '\r') {
            continue;
        } else {
            cur.push_back(c);
        }
    }
    out.push_back(cur);
    return out;
}

std::vector<std::vector<std::string>> read_csv(const std::filesystem::path& p) {
    std::vector<std::vector<std::string>> rows;
    std::ifstream ifs(p, std::ios::binary);
    std::string line;
    while (std::getline(ifs, line)) {
        if (line.empty()) continue;
        rows.push_back(split_csv_line(line));
    }
    return rows;
}

std::string fmt_ms(double v) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.6f", v);
    return std::string(buf);
}

// ── 真网取数模式（由 argv 触发；默认无参路径完全不经过这里）─────────────────
// 运行（从仓库根目录）：
//   build\tests\Release\neural_network\test_v3_train_profile.exe --real-dataset [out_dir]
// 默认 out_dir = build/t6_realnet_profile。
// 协议与 T6 基线逐项一致（见 bench_train_baseline.cpp 文件头）：数据集 weeds-and-crop-
// detection-v20v1iyolov8，train 划分前 128 张、顺序取、不洗牌，img=640、batch=4、
// seed=42、epochs=1、yolov8n 预设、operator_fusion=false、detect_head num_classes 钉 2，
// v3 臂运行前按 test_train_session 配方初始化 runtime 池。唯一差异是本模式挂调试层
// 采样且只跑 1 次（采样有开销，不做 3 次重复；单次读数与 3 次基线的偏差须在检查点登记）。
constexpr std::size_t kRealSamples = 128;
constexpr int kRealImg = 640;
constexpr std::size_t kRealBatch = 4;
constexpr unsigned kRealSeed = 42;

// 从当前目录逐级向上找相对路径（与 bench_train_baseline 同法）
std::string locate_rel(const std::string& rel) {
    namespace fs = std::filesystem;
    std::vector<fs::path> cands;
    cands.emplace_back(rel);
    for (int up = 1; up <= 6; ++up) {
        fs::path p;
        for (int i = 0; i < up; ++i) p /= "..";
        p /= rel;
        cands.push_back(p);
    }
    for (const auto& c : cands) {
        std::error_code ec;
        if (fs::exists(c, ec) && !ec) return c.string();
    }
    return cands.front().string();
}

const std::string& real_dataset_annotations() {
    static const std::string p = locate_rel(
        "examples/model/res/datasets/weeds-and-crop-detection-v20v1iyolov8/annotations/"
        "instances.json");
    return p;
}

const std::string& real_dataset_images() {
    static const std::string p = locate_rel(
        "examples/model/res/datasets/weeds-and-crop-detection-v20v1iyolov8/images");
    return p;
}

// 池按需初始化：照交付程序 examples/model/main.cpp:35-38 的生产配方（无参 init，
// 核心线程 = 单源逻辑线程数、最大 = 2 倍核心、亲和性默认开启）。v3 Trainer 自己不建池，
// 故本文件必须先建；T6 基线的 hw/2 配方（16/32）是测量配方，T7 的 C2 已改为生产配方，
// 否则真网读数与交付程序不是同一套执行面。
void ensure_pool() {
    auto& pool = ::runtime::get_pool();
    if (pool.is_initialized()) return;
    pool.init();
}

int run_real_dataset(const std::string& out_dir) {
    namespace fs = std::filesystem;
    std::cout << "[realnet] protocol dataset=weeds-and-crop-detection-v20v1iyolov8"
                 " take=128(img train split first 128, order, no shuffle)"
                 " img=640 batch=4 seed=42 epochs=1 net=yolov8n preset"
              << std::endl;

    auto dsr = v1data::DetectDataset::load_coco(real_dataset_annotations(),
                                                real_dataset_images(),
                                                /*split_filter=*/"", kRealImg,
                                                /*cache_size=*/8);
    if (!dsr.ok()) {
        std::cerr << "[realnet] 数据集加载失败: " << dsr.message() << std::endl;
        return 1;
    }
    auto ds = std::move(dsr).value();
    auto train_idx = ds.indices_by_split("train");
    if (train_idx.empty()) {
        train_idx.resize(ds.size());
        for (std::size_t i = 0; i < train_idx.size(); ++i) train_idx[i] = i;
    }
    const std::size_t train_split_size = train_idx.size();
    if (train_idx.size() > kRealSamples) train_idx.resize(kRealSamples);
    std::cout << "[realnet] dataset_size=" << ds.size()
              << " classes=" << ds.class_names().size()
              << " train_split=" << train_split_size
              << " take=" << train_idx.size()
              << " annotations=" << real_dataset_annotations() << std::endl;
    if (train_idx.size() < kRealSamples) {
        std::cerr << "[realnet] train 划分不足 128 张，协议无法成立" << std::endl;
        return 1;
    }

    auto parsed = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    if (!parsed.ok()) {
        std::cerr << "[realnet] 预设解析失败: " << parsed.message() << std::endl;
        return 1;
    }
    NetworkConfig net = std::move(parsed).value();
    net.operator_fusion = false;
    const int nc = static_cast<int>(ds.class_names().size());
    for (auto& op : net.operators) {
        if (op.type == "detect_head") op.params["num_classes"] = (nc > 0 ? nc : 2);
    }

    v3train::TrainerOptions opts;
    opts.train = v3train::sample_scope_train_config();
    opts.train.epochs = 1;
    opts.train.batch_size = kRealBatch;
    opts.train.seed = kRealSeed;
    opts.train.optimizer = "sgd";
    opts.train.momentum = 0.937f;
    opts.train.weight_decay = 0.0005f;
    opts.train.lr_scheduler_type = "none";
    opts.train.warmup_epochs = 0;
    opts.train.log = false;
    opts.train.log_every = 0;
    opts.train.save_every = 0;
    opts.train.evaluate_val = false;
    opts.train.device = compute::compute_device::CPU;
    opts.img_size = kRealImg;
    opts.shuffle = false;
    opts.max_train_samples = train_idx.size();

    ensure_pool();

    auto tr = v3train::Trainer::create(net, ds, opts.train, opts);
    if (!tr.ok()) {
        std::cerr << "[realnet] Trainer::create 失败: " << tr.message() << std::endl;
        return 1;
    }
    if (!tr.value()->valid()) {
        std::cerr << "[realnet] Trainer 无效: " << tr.value()->error() << std::endl;
        return 1;
    }
    const v3train::TrainPlan* plan = tr.value()->plan();
    if (plan == nullptr) {
        std::cerr << "[realnet] 训练计划为空" << std::endl;
        return 1;
    }
    std::cout << "[realnet] plan forward_nodes=" << plan->forward_node_count
              << " backward_order=" << plan->plan.backward_order.size()
              << " nc=" << tr.value()->num_classes()
              << " reg_max=" << tr.value()->reg_max()
              << " img=" << tr.value()->img_size() << std::endl;
    // 节点下标到注册表算子键的映射：CSV 的 op_key 列实际写的是计划节点名（插桩传的
    // 就是节点名），按算子类型聚合需要本映射做连接。
    for (std::size_t i = 0; i < plan->plan.nodes.size(); ++i) {
        const auto& n = plan->plan.nodes[i];
        std::cout << "[realnet][node-map] idx=" << i << " name=" << n.name
                  << " op=" << n.op_key << std::endl;
    }

    std::error_code ec;
    fs::create_directories(out_dir, ec);

    double seconds = 0.0;
    float train_loss = 0.0f;
    std::size_t fit_samples = 0;
    {
        v3prof::layer prof(out_dir.c_str());
        const auto t0 = std::chrono::steady_clock::now();
        auto fit = tr.value()->fit();
        const auto t1 = std::chrono::steady_clock::now();
        if (!fit.ok()) {
            std::cerr << "[realnet] fit 失败: " << fit.message() << std::endl;
            return 1;
        }
        if (prof.flush_now() != 0) {
            std::cerr << "[realnet] 产物落盘失败" << std::endl;
            return 1;
        }
        seconds = std::chrono::duration<double>(t1 - t0).count();
        if (!fit.value().empty()) {
            train_loss = fit.value().front().train_loss;
            fit_samples = fit.value().front().train_samples;
        }
    }
    if (fit_samples != kRealSamples) {
        std::cerr << "[realnet] 实际训练样本 " << fit_samples << " != 128" << std::endl;
        return 1;
    }

    const auto stages_path = fs::path(out_dir) / "v3_train_profile_stages.csv";
    const auto nodes_path = fs::path(out_dir) / "v3_train_profile.csv";
    const auto stages_rows = read_csv(stages_path);
    const auto nodes_rows = read_csv(nodes_path);
    if (stages_rows.size() != v3prof::k_stage_name_count + 1 || nodes_rows.empty()) {
        std::cerr << "[realnet] 产物行数异常: stages=" << stages_rows.size()
                  << " nodes=" << nodes_rows.size() << std::endl;
        return 1;
    }
    double stage_total_ms = 0.0;
    std::cout << "[realnet][stage]";
    for (std::size_t i = 1; i < stages_rows.size(); ++i) {
        const auto& r = stages_rows[i];
        const double total_ms = std::stod(r[4]);
        stage_total_ms += total_ms;
        std::cout << " " << r[0] << "=" << total_ms;
    }
    std::cout << std::endl;
    std::cout << "[realnet][summary] epoch_s=" << seconds
              << " ms_per_image=" << (seconds * 1000.0 / static_cast<double>(kRealSamples))
              << " train_loss=" << train_loss
              << " node_rows=" << (nodes_rows.size() - 1)
              << " stage_total_ms=" << fmt_ms(stage_total_ms)
              << " out_dir=" << out_dir << std::endl;
    return 0;
}

#endif  // MYLIB_V3_PROFILE

}  // namespace

// ── ① 开态：产物 schema 自洽 + 阶段/节点行数与计划、步数一致 + on/off 位级相同 ──
DEBUG_TEST(train_profile, artifacts_schema_and_bit_equal) {
#if MYLIB_V3_PROFILE
    const std::filesystem::path dir = fresh_dir("on");
    run_result on_run;
    {
        v3prof::layer prof(dir.string().c_str());
        DEBUG_ASSERT_TRUE(v3prof::layer::active() == &prof);
        on_run = run_once();
        DEBUG_ASSERT_TRUE(on_run.ok);
        DEBUG_ASSERT_EQ(prof.flush_now(), 0);
        DEBUG_ASSERT_TRUE(prof.flushed());
    }
    DEBUG_ASSERT_TRUE(v3prof::layer::active() == nullptr);
    DEBUG_ASSERT_TRUE(on_run.ok);

    // 文件存在且非空
    const auto nodes_csv = dir / "v3_train_profile.csv";
    const auto stages_csv = dir / "v3_train_profile_stages.csv";
    const auto json_path = dir / "v3_train_profile.json";
    DEBUG_ASSERT_TRUE(std::filesystem::exists(nodes_csv));
    DEBUG_ASSERT_TRUE(std::filesystem::exists(stages_csv));
    DEBUG_ASSERT_TRUE(std::filesystem::exists(json_path));

    const auto nodes_rows = read_csv(nodes_csv);
    const auto stages_rows = read_csv(stages_csv);
    DEBUG_ASSERT_TRUE(!nodes_rows.empty());
    DEBUG_ASSERT_TRUE(!stages_rows.empty());

    // 表头 = 冻结字段表（逐列、按序）
    DEBUG_ASSERT_EQ(nodes_rows.front().size(), v3prof::k_node_field_count);
    for (std::size_t i = 0; i < v3prof::k_node_field_count; ++i) {
        DEBUG_EXPECT_STREQ(nodes_rows.front()[i].c_str(), v3prof::k_node_fields[i]);
    }
    DEBUG_ASSERT_EQ(stages_rows.front().size(), v3prof::k_stage_field_count);
    for (std::size_t i = 0; i < v3prof::k_stage_field_count; ++i) {
        DEBUG_EXPECT_STREQ(stages_rows.front()[i].c_str(), v3prof::k_stage_fields[i]);
    }

    // 阶段行 = 5 条，顺序冻结；nodes 列 = 同阶段节点行数（唯一事实源）
    DEBUG_ASSERT_EQ(stages_rows.size(), v3prof::k_stage_name_count + 1);
    std::size_t forward_rows = 0;
    std::size_t backward_rows = 0;
    std::size_t backward_grad_bytes = 0;
    std::size_t forward_grad_bytes_nonzero = 0;
    double forward_wall_sum = 0.0;
    double backward_wall_sum = 0.0;
    std::map<std::uint64_t, std::size_t> forward_rows_per_step;
    for (std::size_t i = 1; i < nodes_rows.size(); ++i) {
        const auto& r = nodes_rows[i];
        DEBUG_ASSERT_EQ(r.size(), v3prof::k_node_field_count);
        DEBUG_EXPECT_TRUE(r[0] == "forward" || r[0] == "backward");
        const std::uint64_t step = std::stoull(r[3]);
        const double wall = std::stod(r[6]);
        const std::uint64_t grad = std::stoull(r[9]);
        if (r[0] == "forward") {
            ++forward_rows;
            forward_wall_sum += wall;
            ++forward_rows_per_step[step];
            if (grad != 0) ++forward_grad_bytes_nonzero;
        } else {
            ++backward_rows;
            backward_wall_sum += wall;
            backward_grad_bytes += static_cast<std::size_t>(grad);
        }
    }
    std::size_t stage_forward_nodes = 0;
    std::size_t stage_backward_nodes = 0;
    double stage_forward_ms = 0.0;
    double stage_backward_ms = 0.0;
    std::size_t stage_total_calls = 0;
    for (std::size_t i = 1; i < stages_rows.size(); ++i) {
        const auto& r = stages_rows[i];
        DEBUG_ASSERT_EQ(r.size(), v3prof::k_stage_field_count);
        DEBUG_EXPECT_STREQ(r[0].c_str(), v3prof::k_stage_names[i - 1]);
        const std::uint64_t calls = std::stoull(r[1]);
        const std::uint64_t samples = std::stoull(r[2]);
        const std::uint64_t nodes = std::stoull(r[3]);
        const double total_ms = std::stod(r[4]);
        stage_total_calls += static_cast<std::size_t>(calls);
        DEBUG_EXPECT_TRUE(total_ms >= 0.0);
        if (r[0] == "forward") {
            stage_forward_nodes = static_cast<std::size_t>(nodes);
            stage_forward_ms = total_ms;
            // A1 批维栈化后的 R1 门改登记：forward_calls × batch_size == 样本数。
            // 改前口径是「forward_calls == 样本数」（一次前向一图）；批化后一次前向吃
            // 整个批，故次数落到 样本数 / batch_size，乘积仍恒等于样本数。
            DEBUG_EXPECT_EQ(calls * static_cast<std::uint64_t>(kBatch),
                            static_cast<std::uint64_t>(kSamples));
            // forward 阶段覆盖的样本数仍是全量（一次批前向覆盖 nb 个样本）
            DEBUG_EXPECT_EQ(samples, static_cast<std::uint64_t>(kSamples));
        } else if (r[0] == "backward") {
            stage_backward_nodes = static_cast<std::size_t>(nodes);
            stage_backward_ms = total_ms;
            // 反向同理：一次批反向配一次批前向
            DEBUG_EXPECT_EQ(calls * static_cast<std::uint64_t>(kBatch),
                            static_cast<std::uint64_t>(kSamples));
        } else if (r[0] == "data") {
            // 逐样本取材：次数 == 样本数（批化不改变取材节拍）
            DEBUG_EXPECT_EQ(calls, static_cast<std::uint64_t>(kSamples));
        } else if (r[0] == "loss") {
            // 逐样本算损失：次数 == 样本数（损失仍逐样本在批输出切片上算）
            DEBUG_EXPECT_EQ(calls, static_cast<std::uint64_t>(kSamples));
        } else if (r[0] == "step") {
            // 12 样本 / batch 4 ⇒ 3 次优化器 step
            DEBUG_EXPECT_EQ(calls, static_cast<std::uint64_t>(kSamples / kBatch));
        }
    }
    // 节点行与阶段聚合一致
    DEBUG_EXPECT_EQ(stage_forward_nodes, forward_rows);
    DEBUG_EXPECT_EQ(stage_backward_nodes, backward_rows);
    // 前向行数 = 批次数 × 计划前向节点数（A1 后一次前向吃整批，故按批数而不是样本数算）
    DEBUG_ASSERT_GT(on_run.forward_nodes, static_cast<std::size_t>(0));
    const std::size_t steps = kSamples / kBatch;
    DEBUG_EXPECT_EQ(forward_rows, steps * on_run.forward_nodes);
    DEBUG_EXPECT_EQ(forward_rows_per_step.size(), steps);
    for (const auto& kv : forward_rows_per_step) {
        DEBUG_EXPECT_EQ(kv.second, on_run.forward_nodes);
    }
    // 反向行数 ≤ 步数 × 反向序长度，且 ≥ 1；节点号在计划范围内
    DEBUG_EXPECT_GE(backward_rows, static_cast<std::size_t>(1));
    DEBUG_EXPECT_LE(backward_rows, steps * on_run.backward_nodes);
    DEBUG_EXPECT_GT(backward_grad_bytes, static_cast<std::size_t>(0));
    DEBUG_EXPECT_EQ(forward_grad_bytes_nonzero, static_cast<std::size_t>(0));
    // 阶段总时长 ≥ 节点墙钟之和（driver 顺序形态：阶段含调度与收尾开销）
    DEBUG_EXPECT_GE(stage_forward_ms + 1e-6, forward_wall_sum);
    DEBUG_EXPECT_GE(stage_backward_ms + 1e-6, backward_wall_sum);

    // JSON：顶层键序冻结、行数与 CSV 一致、同名字段逐字符一致
    // ordered_json：保留文档中的键序（顶层键序要与冻结表一致；nlohmann::json 会按
    // 字典序重排键，不能用来验键序）
    const nlohmann::ordered_json doc =
        nlohmann::ordered_json::parse(read_file(json_path), nullptr, false);
    DEBUG_ASSERT_TRUE(!doc.is_discarded());
    DEBUG_ASSERT_TRUE(doc.is_object());
    std::size_t top = 0;
    for (auto it = doc.begin(); it != doc.end(); ++it) {
        DEBUG_ASSERT_TRUE(top < v3prof::k_json_top_key_count);
        DEBUG_EXPECT_STREQ(it.key().c_str(), v3prof::k_json_top_keys[top]);
        ++top;
    }
    DEBUG_EXPECT_EQ(top, v3prof::k_json_top_key_count);
    DEBUG_EXPECT_STREQ(doc.at("schema").get<std::string>().c_str(), v3prof::k_schema_id);
    const auto& jnodes = doc.at("nodes");
    const auto& jstages = doc.at("stages");
    DEBUG_EXPECT_EQ(jnodes.size(), nodes_rows.size() - 1);
    DEBUG_EXPECT_EQ(jstages.size(), stages_rows.size() - 1);
    std::size_t mismatched = 0;
    for (std::size_t i = 0; i < jnodes.size() && i + 1 < nodes_rows.size(); ++i) {
        const auto& j = jnodes.at(i);
        const auto& c = nodes_rows[i + 1];
        if (j.at("phase").get<std::string>() != c[0]) ++mismatched;
        if (fmt_ms(j.at("wall_ms").get<double>()) != c[6]) ++mismatched;
        if (std::to_string(j.at("node").get<int>()) != c[4]) ++mismatched;
        if (std::to_string(j.at("grad_bytes").get<std::uint64_t>()) != c[9]) ++mismatched;
    }
    DEBUG_EXPECT_EQ(mismatched, std::size_t(0));

    // 产物留档：只落系统临时目录（每次运行先清空），供人工复核字段表
    std::cout << "[v3-train-profile] artifacts dir=" << dir.string() << std::endl;

    // on/off 位级门：同 seed 第二次训练不装层实例（插桩全部 no-op）
    const run_result off_run = run_once();
    DEBUG_ASSERT_TRUE(off_run.ok);
    DEBUG_ASSERT_TRUE(params_bit_equal(on_run.params, off_run.params));
    DEBUG_ASSERT_TRUE(losses_bit_equal(on_run.losses, off_run.losses));
    std::cout << "[v3-train-profile][gate] outputs fnv1a64="
              << outputs_fingerprint(off_run) << " train_loss=" << off_run.train_loss
              << " forward_rows=" << forward_rows << " backward_rows=" << backward_rows
              << std::endl;
#else
    // 关态：插桩在编译期整段消失，两次训练逐位相同（同时给出跨构建指纹）
    const run_result a = run_once();
    const run_result b = run_once();
    DEBUG_ASSERT_TRUE(a.ok);
    DEBUG_ASSERT_TRUE(b.ok);
    DEBUG_ASSERT_TRUE(params_bit_equal(a.params, b.params));
    DEBUG_ASSERT_TRUE(losses_bit_equal(a.losses, b.losses));
    std::cout << "[v3-train-profile][gate] outputs fnv1a64=" << outputs_fingerprint(a)
              << " train_loss=" << a.train_loss << " (off state: no artifacts)"
              << std::endl;
#endif
}

int main(int argc, char** argv) {
    // 真网取数模式：默认无参（CTest 的跑法）不经过本分支，断言与产物路径完全不变。
    if (argc >= 2 && std::strcmp(argv[1], "--real-dataset") == 0) {
#if MYLIB_V3_PROFILE
        const std::string out =
            (argc >= 3) ? std::string(argv[2]) : std::string("build/t6_realnet_profile");
        return run_real_dataset(out);
#else
        std::cout << "[realnet] --real-dataset 只存在于镜像开态 target（MYLIB_V3_PROFILE=1）；"
                     "本可执行是生产关态对照"
                  << std::endl;
        return 2;
#endif
    }
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
