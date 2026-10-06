// test_yolov8_train_attrib_probe.cpp - 「多图不学」数据管线定责探针
//
// ── 背景 ──
//   apple 数据集上单图(batch=1)过拟合完美可记忆，多图训练「不学」：
//   val 侧 [VAL-VIS] 恒 nPred=0@conf0.25，但用户观察 train loss 明显下降
//   ⇒ 需区分两种归因：
//     A（学习没发生）：train split 样本推理也全 0 预测；
//     B（学了但泛化失败）：train split 样本推理出现预测（nPred>0）而 val 仍 0。
//   判据落点：train 样本 nPred>0 且 val 恒 0 ⇒ B；train 也全 0 ⇒ A。
//
// ── 评估机制（零生产代码改动，复用既有公开数据面）──
//   生产路径 dag_trainer.cpp:1712-1749 每次 val_interval 触发都无条件调
//   run_inference_vis_（打 [VAL-VIS] 逐样本行 + 拼图 + 逐样本 PNG），
//   无需任何 enabled 开关。run() 取 val 索引流程（dag_trainer.cpp:1714-1723）：
//     indices_by_split("val") → 空则回退 train → shuffle(mt19937(seed+epoch))
//     → val_samples>0 时截断。
//   TrainConfig 默认 val_samples=4、val_conf=0.25、seed=42（dag_trainer.h:79-81），
//   这正是用户 run 每次验证只出 4 行 [VAL-VIS] 的原因——本探针保持
//   val_samples=4 忠实复现（smoke 模式 2）。
//   既有惯例（test_yolov8_train_side_probe.cpp 头注释）：测试内派生
//   DetectDataset 子类覆写 indices_by_split("val") 即可让验证评估覆盖任意
//   索引；"train"/"test" 透传基类保证训练动力学不变。本探针同法：
//   TrainAttribDataset 把 "val" 换成 merged_ = train_vis_(shuffle 前 80)
//   + val_vis_(原序 75)，共 155——shuffle+截断后每次评估混合抽到 train/val
//   两侧样本，控制台按 [VAL-VIS] idx= 归属分组即得 A/B 判据两侧证据。
//
// ── 数据集（用户指定可用格式，只读标注不读图做断言）──
//   COCO 目录 build/bin/Release/yolov8_demo/res/datasets/
//   apple-forked-on-8-25-2026coco（annotations/instances.json + images/ 741 图），
//   instances.json 每张 image 带 split 字段。加载方式照
//   test_yolov8_gen_gap_probe.cpp:240-241 先例：
//   data::DetectDataset ds(coco_path, images_dir)（4 参构造，img_size 640 /
//   cache_size 32，与 demo dataset 配置一致）。
//
// ── 训练配置（忠实复现用户 demo 默认 run）──
//   对照 examples/yolov8_demo/train_yolov8.cpp build_train_config（195-236 行）
//   逐项：epochs=100、batch_size=16、device=RHI（DX12，demo 默认
//   GpuBackendType::DirectX12，照 train_yolov8.cpp:536-555 GPU 后端初始化块：
//   rhi::force_register_all + compute_context.initialize(directx12)）、
//   learning_rate=0.01、weight_decay=0.0005、optimizer="sgd"、
//   lr_scheduler_type="cosine"、warmup_epochs=3、warmup_lr=0.001、
//   final_lr=0.0001、log_every=1、val_interval=10、test_on_finish=false、
//   model_name="yolov8n"（YOLOV8N_JSON 预设，照 train_yolov8.cpp:572-584 选
//   预设 + NetworkConfig 组装；GPU 分支 operator_fusion=false 照 :605-607）、
//   val_samples 保持默认 4、val_conf 保持默认 0.25、seed=42、
//   vis 关闭项按 demo 探针惯例（vis_cfg.enabled=false——它不影响
//   run_inference_vis_ 的无条件调用）。
//   网络构建 build(config, &ds) 走 num_classes auto 推断（apple 标注稠密化后
//   实际 2 类：category_id {2,3}）；assigner/loss 全默认（与 demo 一致）。
//   与 demo 的唯一差异：export_cfg 不开（demo 默认导出 onnx，本探针
//   结构断言不需要产物）——训练动力学无关。
//
// ── smoke 模式 ──
//   argv[1]=="smoke" 时：epochs=2、val_interval=1、val_samples=2（其余不变），
//   用于快速验证；缺省=完整 100 epoch 忠实跑（外层 PowerShell
//   Start-Process -RedirectStandardOutput 抓控制台，本测试不重定向）。
//
// ── 断言全部结构性（不判 IoU 数值大小）──
//   1) split_counts=={train:511, val:75, test:155}（总 741）
//   2) 框数 train 1196 / val 383 / test 767——口径：测试内解析
//      instances.json 的 annotations，按 image_id→split 归属累计
//      （DetectDataset 无公开框计数 API；与独立 Python 复算同口径）
//   3) 原生 train 索引与 val 索引不相交
//   4) 覆写生效：indices_by_split("val").size()==155，成员 ∈train_vis 恰 80、
//      ∈val_vis 恰 75
//   5) 透传不变：indices_by_split("train")/("test") 与基类同参调用逐元素相等
//   6) train_vis 80 个可复现：测试内另一份 mt19937(42)+std::shuffle 独立重算
//      前 80 与构造成员集合一致（双实现对拍，防洗牌顺序 bug）
//   7) run() 返回：smoke losses.size()==2、完整==100；全有限；
//      losses.back()<losses.front()（对应用户「train loss 明显下降」）；
//      val_epochs=={10,20,...,100}（smoke {1,2}）、val_losses 等长且有限
//   8) 覆写只影响评估：run 前 indices_by_split("train").size()==511
//   结束打印一行 `PROBE_DONE losses=N val_points=M` 供外层确认。
//
// ── 运行产物 ──
//   vis 落盘走生产默认路径（vis_dir 空 ⇒ ModelManager validation 目录，
//   model_name="yolov8n"）；本测试不读任何图片文件。

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include "debug/test.hpp"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/dataset_registry.h"
#include "AI/neural_network/registry/assigner_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
// 注意顺序坑：registry 头必须在 dag_builder.h 之前 include（同 train_side 探针）
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/data/detect_dataset.h"
#include "AI/neural_network/compute/compute_context.h"

#include "rhi/force_register_all.h"
#include "message/print.hpp"
#include "thread/pool.hpp"
#include "parser/json/json_value.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::training;

namespace {

// ── 运行模式（main 里按 argv[1] 初始化，测试体读取）──
struct ProbeMode {
    bool smoke = false;
    int epochs = 100;
    int val_interval = 10;
    int val_samples = 4;
    std::vector<int> expected_val_epochs;  // 完整 {10..100} / smoke {1,2}
};
ProbeMode g_mode;

// GPU 后端初始化结果（fixture set_up 写入，测试体断言；失败禁止静默走 CPU）
bool g_gpu_ok = false;
std::string g_gpu_error;
std::string g_gpu_backend_name;   // 生效后端名（DX12 证据行）

constexpr int kBatchSize = 16;
constexpr int kTrainVisCount = 80;     // train 侧抽样进评估池的样本数
constexpr unsigned kSeed = 42;         // demo TrainConfig 默认 seed

// 数据集根目录（SOURCE_DIR 下 build 产物内的用户可用 COCO 目录；
// 只读 annotations/instances.json + images/ 文件名，测试不打开任何图片）
std::string dataset_root() {
    return std::string(SOURCE_DIR) +
           "/build/bin/Release/yolov8_demo/res/datasets/"
           "apple-forked-on-8-25-2026coco";
}
std::string coco_path() { return dataset_root() + "/annotations/instances.json"; }
std::string images_dir() { return dataset_root() + "/images"; }

// ── 探针专用数据集：评估池换成 train_vis(80) + val(75) ──
//   构造：基类加载完成后（构造体内 images_/split 已就绪——load_annotations_
//   在基类构造体内跑完）取基类 indices_by_split("train") → std::mt19937(42)
//   shuffle → 前 kTrainVisCount 为 train_vis_；val 全量 75 为 val_vis_
//   （基类原序）；merged_ = train_vis_ + val_vis_（顺序固定）。
//   override indices_by_split："val" → merged_；train/test 透传基类
//   ⇒ 训练动力学与原生完全一致，仅评估池被换。
//   仅本探针文件内使用，不改仓库数据集资产、不改生产代码。
class TrainAttribDataset : public data::DetectDataset {
public:
    TrainAttribDataset(const std::filesystem::path& coco,
                       const std::filesystem::path& images,
                       size_t img_size,
                       size_t cache_size)
        : data::DetectDataset(coco, images, img_size, cache_size) {
        // 基类构造已完成，split 索引直接可用
        const auto native_train = data::DetectDataset::indices_by_split("train");
        train_vis_ = native_train;
        std::mt19937 rng(kSeed);
        std::shuffle(train_vis_.begin(), train_vis_.end(), rng);
        if (train_vis_.size() > kTrainVisCount)
            train_vis_.resize(kTrainVisCount);
        val_vis_ = data::DetectDataset::indices_by_split("val");  // 基类原序
        merged_ = train_vis_;
        merged_.insert(merged_.end(), val_vis_.begin(), val_vis_.end());
    }

    std::vector<size_t> indices_by_split(const std::string& split) const override {
        if (split == "val") return merged_;
        return data::DetectDataset::indices_by_split(split);
    }

    // 非虚限定调用基类实现：取原生划分（本 override 已把 "val" 换池）
    std::vector<size_t> native_split(const std::string& split) const {
        return data::DetectDataset::indices_by_split(split);
    }

    // 只读访问器（供结构断言对拍）
    const std::vector<size_t>& train_vis() const { return train_vis_; }
    const std::vector<size_t>& val_vis() const { return val_vis_; }

private:
    std::vector<size_t> train_vis_;   // shuffle(42) 前 80 个原生 train 索引
    std::vector<size_t> val_vis_;     // 原生 val 全量（75，基类原序）
    std::vector<size_t> merged_;      // train_vis_(80) + val_vis_(75)，顺序固定
};

class attrib_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
        ensure_built_in_registered();

        // ── GPU 后端初始化（照 train_yolov8.cpp:536-555 的 demo 块）──
        //   device=RHI 是复现关键：初始化失败时记录错误并不再尝试，
        //   由测试体响亮红并停下（禁止静默改 CPU——那样 A/B 判据全失效）。
        rhi::force_register_all();
        auto& ctx = compute::compute_context::instance();
        if (ctx.available()) {
            g_gpu_ok = true;
            g_gpu_backend_name = (ctx.backend() == rhi::backend_type::directx12)
                ? "directx12" : "other";
        } else if (ctx.initialize(rhi::backend_type::directx12)) {
            g_gpu_ok = true;
            g_gpu_backend_name = (ctx.backend() == rhi::backend_type::directx12)
                ? "directx12" : "other";
        } else {
            g_gpu_ok = false;
            g_gpu_error = ctx.last_error();
        }
    }
    void tear_down() override {}
};

// 解析 instances.json：按 image_id→split 归属累计每 split 框数
// （口径=annotations 全量归 split；DetectDataset 无公开框计数 API，此法与
//  独立 Python 复算完全同源，且不触发任何图像加载）
std::map<std::string, size_t> count_boxes_by_split(const std::string& json_file) {
    std::map<std::string, size_t> boxes;
    std::ifstream ifs(json_file, std::ios::binary);
    if (!ifs.is_open()) return boxes;
    std::string content((std::istreambuf_iterator<char>(ifs)),
                        std::istreambuf_iterator<char>());
    auto root = parser::json::json_value::parse(content);
    if (!root.is_object()) return boxes;

    std::map<int, std::string> split_of;
    if (root["images"].is_array()) {
        for (const auto& im : root["images"].as_array()) {
            if (!im.is_object()) continue;
            const int id = im["id"].is_number()
                ? static_cast<int>(im["id"].as_number()) : -1;
            const std::string sp = im["split"].is_string()
                ? im["split"].as_string() : "";
            split_of[id] = sp;
        }
    }
    if (root["annotations"].is_array()) {
        for (const auto& ann : root["annotations"].as_array()) {
            if (!ann.is_object()) continue;
            const int iid = ann["image_id"].is_number()
                ? static_cast<int>(ann["image_id"].as_number()) : -1;
            auto it = split_of.find(iid);
            if (it != split_of.end()) ++boxes[it->second];
        }
    }
    return boxes;
}

DEBUG_TEST_F(attrib_fixture, train_attrib_pipeline_probe) {
    // ── 0) GPU 后端生效断言（DX12 初始化失败 ⇒ 响亮红并停下，不跑训练）──
    DEBUG_EXPECT_TRUE(g_gpu_ok);
    if (!g_gpu_ok) {
        print(MES::_err, "[attrib-probe] GPU 后端初始化失败（device=RHI 复现关键，"
              "禁止静默走 CPU）：{}", g_gpu_error);
        return;
    }
    print(MES::_inf, "[attrib-probe] GPU 后端生效：backend={} available=1"
          "（demo 默认 DirectX12，device=RHI）", g_gpu_backend_name);
    DEBUG_EXPECT_STREQ(g_gpu_backend_name.c_str(), "directx12");

    // ── 1) 数据集构造 + split_counts 结构断言（金标 1）──
    TrainAttribDataset ds(coco_path(), images_dir(),
                          static_cast<size_t>(640), static_cast<size_t>(32));
    DEBUG_EXPECT_GT(ds.size(), static_cast<size_t>(0));   // 构造失败会静默清空

    const auto counts = ds.split_counts();
    const auto expect_counts = std::map<std::string, size_t>{
        {"train", 511}, {"val", 75}, {"test", 155}};
    DEBUG_EXPECT_EQ(counts.size(), expect_counts.size());
    for (const auto& [sp, n] : expect_counts) {
        auto it = counts.find(sp);
        DEBUG_EXPECT_TRUE(it != counts.end());
        if (it != counts.end()) {
            DEBUG_EXPECT_EQ(it->second, n);
        }
    }
    DEBUG_EXPECT_EQ(ds.size(), static_cast<size_t>(741));
    print(MES::_inf, "[attrib-probe] split_counts：train={} val={} test={} 总={}",
          counts.count("train") ? counts.at("train") : 0,
          counts.count("val") ? counts.at("val") : 0,
          counts.count("test") ? counts.at("test") : 0, ds.size());

    // ── 2) 框数结构断言（金标 2；口径见头注释：annotations 归 split 累计）──
    const auto box_counts = count_boxes_by_split(coco_path());
    DEBUG_EXPECT_EQ(box_counts.count("train") ? box_counts.at("train") : 0,
                    static_cast<size_t>(1196));
    DEBUG_EXPECT_EQ(box_counts.count("val") ? box_counts.at("val") : 0,
                    static_cast<size_t>(383));
    DEBUG_EXPECT_EQ(box_counts.count("test") ? box_counts.at("test") : 0,
                    static_cast<size_t>(767));
    size_t box_total = 0;
    for (const auto& [sp, n] : box_counts) box_total += n;
    DEBUG_EXPECT_EQ(box_total, static_cast<size_t>(2346));
    print(MES::_inf, "[attrib-probe] 框数（annotations 归 split）：train={} val={} "
          "test={} 总={}", box_counts.count("train") ? box_counts.at("train") : 0,
          box_counts.count("val") ? box_counts.at("val") : 0,
          box_counts.count("test") ? box_counts.at("test") : 0, box_total);

    // ── 3) 原生 train / val 索引不相交（金标 3）──
    const auto native_train = ds.native_split("train");
    const auto native_val = ds.native_split("val");
    DEBUG_EXPECT_EQ(native_train.size(), static_cast<size_t>(511));
    DEBUG_EXPECT_EQ(native_val.size(), static_cast<size_t>(75));
    {
        const std::set<size_t> tset(native_train.begin(), native_train.end());
        bool disjoint = true;
        for (size_t v : native_val) {
            if (tset.count(v)) disjoint = false;
        }
        DEBUG_EXPECT_TRUE(disjoint);
    }

    // ── 4) 覆写生效（金标 4）：评估池 155 = train_vis 80 + val 75 ──
    const auto eval_idx = ds.indices_by_split("val");
    DEBUG_EXPECT_EQ(eval_idx.size(), static_cast<size_t>(155));
    DEBUG_EXPECT_EQ(ds.train_vis().size(), static_cast<size_t>(kTrainVisCount));
    DEBUG_EXPECT_EQ(ds.val_vis().size(), static_cast<size_t>(75));
    {
        const std::set<size_t> tvis(ds.train_vis().begin(), ds.train_vis().end());
        const std::set<size_t> vnat(native_val.begin(), native_val.end());
        size_t in_train_vis = 0, in_val = 0;
        for (size_t idx : eval_idx) {
            if (tvis.count(idx)) ++in_train_vis;
            if (vnat.count(idx)) ++in_val;
        }
        DEBUG_EXPECT_EQ(in_train_vis, static_cast<size_t>(80));
        DEBUG_EXPECT_EQ(in_val, static_cast<size_t>(75));
        print(MES::_inf, "[attrib-probe] 评估池覆写生效：merged={} "
              "(∈train_vis={} ∈val={})", eval_idx.size(), in_train_vis, in_val);
    }

    // ── 5) 透传不变（金标 5）：train/test 与基类同参调用逐元素相等 ──
    {
        const auto pass_train = ds.indices_by_split("train");
        const auto base_train = ds.native_split("train");
        DEBUG_EXPECT_TRUE(pass_train == base_train);
        const auto pass_test = ds.indices_by_split("test");
        const auto base_test = ds.native_split("test");
        DEBUG_EXPECT_TRUE(pass_test == base_test);
        DEBUG_EXPECT_EQ(pass_test.size(), static_cast<size_t>(155));
        print(MES::_inf, "[attrib-probe] 透传不变：train {}=={} test {}=={}",
              pass_train.size(), base_train.size(),
              pass_test.size(), base_test.size());
    }

    // ── 6) train_vis 可复现（金标 6）：测试内独立重算 shuffle 前 80 对拍 ──
    {
        std::vector<size_t> recomputed = native_train;
        std::mt19937 rng(kSeed);
        std::shuffle(recomputed.begin(), recomputed.end(), rng);
        if (recomputed.size() > kTrainVisCount)
            recomputed.resize(kTrainVisCount);
        // 集合口径对拍（同 STL 同种子应逐元素同，集合更稳）
        const std::set<size_t> a(recomputed.begin(), recomputed.end());
        const std::set<size_t> b(ds.train_vis().begin(), ds.train_vis().end());
        DEBUG_EXPECT_TRUE(a == b);
        print(MES::_inf, "[attrib-probe] train_vis 独立重算对拍：{} 个元素集合一致={}",
              a.size(), a == b);
    }

    // ── 8) 覆写只影响评估：训练用 train 索引数仍 511（run 前断言）──
    DEBUG_EXPECT_EQ(ds.indices_by_split("train").size(), static_cast<size_t>(511));

    // ── 网络 + 训练配置（照 demo build_train_config / 预设组装）──
    auto cfg_res = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    DEBUG_ASSERT_TRUE(cfg_res.ok());
    if (!cfg_res.ok()) {
        print(MES::_err, "[attrib-probe] 预设解析失败: {}", cfg_res.message());
        return;
    }
    NetworkConfig net = cfg_res.value();
    net.operator_fusion = false;   // demo GPU 分支（train_yolov8.cpp:605-607）

    DAGTrainer trainer;
    auto built = trainer.build(net, &ds);
    DEBUG_ASSERT_TRUE(built.ok());
    if (!built.ok()) {
        print(MES::_err, "[attrib-probe] build 失败: {}", built.message());
        return;
    }

    TrainConfig tc;
    tc.epochs = g_mode.epochs;
    tc.batch_size = kBatchSize;
    tc.device = compute::compute_device::RHI;   // DX12（复现关键，不回退）
    tc.log_every = 1;
    tc.learning_rate = 0.01f;
    tc.weight_decay = 0.0005f;
    tc.optimizer = "sgd";
    tc.seed = kSeed;
    tc.lr_scheduler_type = "cosine";
    tc.warmup_epochs = 3;
    tc.warmup_lr = 0.001f;
    tc.final_lr = 0.0001f;
    tc.val_interval = g_mode.val_interval;
    tc.val_samples = g_mode.val_samples;   // 完整=4 忠实复现 / smoke=2
    tc.val_conf = 0.25f;
    tc.visualize = false;
    tc.vis_cfg.enabled = false;            // 不影响 run_inference_vis_ 无条件调用
    tc.test_on_finish = false;
    tc.model_name = "yolov8n";             // 与 demo 默认一致（ModelManager 路径）

    print(MES::_inf,
          "[attrib-probe] 生效配置：epochs={} batch={} device=RHI(lr 证据见下) "
          "lr={} wd={} opt={} sched={} warmup={} val_interval={} val_samples={} "
          "val_conf={} seed={} smoke={} model_name={}",
          tc.epochs, tc.batch_size, tc.learning_rate, tc.weight_decay,
          tc.optimizer, tc.lr_scheduler_type, tc.warmup_epochs, tc.val_interval,
          tc.val_samples, tc.val_conf, tc.seed, g_mode.smoke, tc.model_name);

    // ── 7) 训练 run ──
    print(MES::_inf, "[attrib-probe] ==================== 训练开始 ====================");
    auto r = trainer.run(ds, tc);
    DEBUG_ASSERT_TRUE(r.ok());
    if (!r.ok()) {
        print(MES::_err, "[attrib-probe] 训练失败: {}", r.message());
        return;
    }
    DEBUG_ASSERT_TRUE(r.value().ok);
    if (!r.value().ok) {
        print(MES::_err, "[attrib-probe] 训练未成功: {}", r.value().message);
        return;
    }
    const auto& res = r.value();

    // 断言 7a：losses 条数 + 全有限
    const size_t expect_epochs = static_cast<size_t>(g_mode.epochs);
    DEBUG_EXPECT_EQ(res.losses.size(), expect_epochs);
    for (size_t i = 0; i < res.losses.size(); ++i) {
        DEBUG_EXPECT_TRUE(std::isfinite(res.losses[i]));
    }
    // 断言 7b：loss 明显下降（对应用户观察；A/B 判据的前提之一）
    DEBUG_EXPECT_GT(res.losses.size(), static_cast<size_t>(1));
    if (res.losses.size() >= 2) {
        DEBUG_EXPECT_TRUE(res.losses.back() < res.losses.front());
        print(MES::_inf, "[attrib-probe] train loss：front={:.6f} back={:.6f} 下降={}",
              res.losses.front(), res.losses.back(),
              res.losses.back() < res.losses.front());
    }

    // 断言 7c：val 点数/epoch 序列 + val_losses 等长且有限
    DEBUG_EXPECT_EQ(res.val_epochs.size(), g_mode.expected_val_epochs.size());
    DEBUG_EXPECT_EQ(res.val_losses.size(), res.val_epochs.size());
    for (size_t i = 0; i < res.val_epochs.size(); ++i) {
        if (i < g_mode.expected_val_epochs.size()) {
            DEBUG_EXPECT_EQ(res.val_epochs[i], g_mode.expected_val_epochs[i]);
        }
        DEBUG_EXPECT_TRUE(std::isfinite(res.val_losses[i]));
    }
    std::string curve;
    for (size_t i = 0; i < res.val_losses.size(); ++i) {
        if (i) curve += " ";
        curve += "e" + std::to_string(i < res.val_epochs.size()
                                      ? res.val_epochs[i] : 0) +
                 "=" + std::to_string(res.val_losses[i]);
    }
    print(MES::_inf, "[attrib-probe] val_loss 曲线（{} 点）：{}",
          res.val_losses.size(), curve);

    // ── 汇总行（外层确认用）──
    std::printf("PROBE_DONE losses=%zu val_points=%zu\n",
                res.losses.size(), res.val_epochs.size());
    print(MES::_inf, "[attrib-probe] ==================== 训练结束 ====================");
}

} // namespace

int main(int argc, char** argv) {
    // smoke 模式判定须在 debug::test::init 之前（init 会整理参数表）
    if (argc >= 2 && std::string(argv[1]) == "smoke") {
        g_mode.smoke = true;
        g_mode.epochs = 2;
        g_mode.val_interval = 1;
        g_mode.val_samples = 2;
        g_mode.expected_val_epochs = {1, 2};
    } else {
        g_mode.expected_val_epochs = {10, 20, 30, 40, 50, 60, 70, 80, 90, 100};
    }
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
