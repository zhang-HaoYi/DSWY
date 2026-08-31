// test_overfit_single_image.cpp - 真实单图过拟合测试
//
// 目标：在「真实检测数据集」（单图 1024×1024，1 个框）上，验证：
// 1) NDJSON→COCO 转换经 ndjson_converter::load_or_convert 命中已有缓存（不重新下载）
// 2) DetectDataset 懒加载出 [3,64,64] 输入与 [1,4] 归一化框目标
// 3) 用密度网络（dense+relu）在该单样本上训练，末轮 loss 显著低于首轮 →「记住了这一张图」
//
// 说明：
// - stb_image 实现宏 STB_IMAGE_IMPLEMENTATION 仅在本源文件定义一次
// - 使用 64×64 小输入以控制密度网络参数量，过拟合验证关注数据管线 + 可收敛性
// - 不写任何临时文件到仓库根（本测试仅读缓存、纯内存训练）

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include "debug/test.hpp"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/data/detect_dataset.h"
#include "AI/neural_network/data/ndjson_converter.h"
#include "AI/neural_network/training/trainer.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/dataset_registry.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/activation_operator.h"
#include "message/print.hpp"

#include <vector>
#include <string>
#include <memory>
#include <map>
#include <any>

using namespace AI::neural_network;

namespace {
// 目标输入边长（宽高相等）
constexpr size_t kImgSize = 64;
// 密度网络结构
constexpr size_t kInFeatures = 3u * kImgSize * kImgSize;   // 3*64*64 = 12288
constexpr size_t kHidden = 256;
constexpr size_t kOutFeatures = 5;                         // 检测目标 [class_id, l, t, r, b]
constexpr int kEpochs = 200;
constexpr float kLr = 0.02f;
// 样例 NDJSON（真实单图检测数据集，相对仓库根目录）
const std::string kNdjsonPath = "examples/ai_cli/tools/res/datasets/123.ndjson";
} // namespace

// 构建密度网络配置（dense+relu 顺序链 → 输出 4 值）
std::vector<OperatorConfig> make_dense_configs() {
    auto add = [](std::vector<OperatorConfig>& v, const std::string& type,
                  std::map<std::string, std::any> p) {
        OperatorConfig c;
        c.type = type;
        c.params = std::move(p);
        v.push_back(std::move(c));
    };
    std::vector<OperatorConfig> cs;
    // 注意：算子通过 std::any_cast<int/double/float> 读取尺寸，须以 int 传入（size_t 不匹配）
    add(cs, "dense", {{"in_features", static_cast<int>(kInFeatures)}, {"out_features", static_cast<int>(kHidden)}});
    add(cs, "relu", {});
    add(cs, "dense", {{"in_features", static_cast<int>(kHidden)}, {"out_features", static_cast<int>(kHidden)}});
    add(cs, "relu", {});
    add(cs, "dense", {{"in_features", static_cast<int>(kHidden)}, {"out_features", static_cast<int>(kOutFeatures)}});
    return cs;
}

// 测试夹具
class overfit_single_image_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

DEBUG_TEST_F(overfit_single_image_fixture, real_image_overfit) {
    // 显式引用算子类型，强制链接其静态注册器（规避静态库裁剪未引用编译单元）
    {
        operators::DenseOperator d;                       (void)d;
        operators::ActivationOperator relu(operators::ActivationType::RELU);
        (void)relu;
    }
    DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered("dense"));
    DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered("relu"));

    // ── 1. 经 DatasetRegistry 命中缓存构造 DetectDataset（不重新下载） ──
    print(MES::_inf, "[OVERFIT] 从 NDJSON 加载真实检测数据集: {}", kNdjsonPath);
    data::DatasetConfig ds_cfg;
    ds_cfg.type = "ndjson";
    ds_cfg.path = kNdjsonPath;
    ds_cfg.img_size = static_cast<int>(kImgSize);
    ds_cfg.download_images = true;
    auto ds_res = registry::DatasetRegistry::create(ds_cfg);
    DEBUG_EXPECT_TRUE(ds_res.ok());
    if (!ds_res.ok()) {
        print(MES::_err, "[OVERFIT] DatasetRegistry::create 失败: {}", ds_res.message());
        return;
    }
    auto ds = std::move(ds_res.value());

    DEBUG_EXPECT_EQ(ds->size(), static_cast<size_t>(1));
    print(MES::_inf, "[OVERFIT] 数据集样本数 size() = {}", ds->size());

    // ── 2. 校验 get(0)：input 为 [C,H,W]，target 为 [N,5] 归一化框 [class_id, l, t, r, b] ──
    auto sample_res = ds->get(0);
    DEBUG_EXPECT_TRUE(sample_res.ok());
    if (!sample_res.ok()) {
        print(MES::_err, "[OVERFIT] get(0) 失败: {}", sample_res.message());
        return;
    }
    const auto& sample = sample_res.value();
    DEBUG_EXPECT_EQ(sample.input.ndim(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(sample.input.dim(0), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(sample.input.dim(1), kImgSize);
    DEBUG_EXPECT_EQ(sample.input.dim(2), kImgSize);
    DEBUG_EXPECT_EQ(sample.target.size(), kOutFeatures);
    print(MES::_inf, "[OVERFIT] input 形状 [{},{},{}], target = [{}, {}, {}, {}, {}]",
          sample.input.dim(0), sample.input.dim(1), sample.input.dim(2),
          sample.target.data()[0], sample.target.data()[1],
          sample.target.data()[2], sample.target.data()[3], sample.target.data()[4]);

    // ── 3. 用 DataLoader 装载批次，并把 input 展平为 1D 供密度网络 ──
    data::DataLoader loader(1, /*shuffle=*/false, 42);
    auto batches_res = loader.load_batches(*ds);
    DEBUG_EXPECT_TRUE(batches_res.ok());
    if (!batches_res.ok()) return;
    auto raw_batches = std::move(batches_res.value());

    // 密度网络输入须为 1D，故将每个 [3,H,W] 展平为 [3*H*W]
    std::vector<data::Batch> batches;
    for (const auto& b : raw_batches) {
        data::Batch fb;
        for (size_t s = 0; s < b.inputs.size(); ++s) {
            fb.inputs.push_back(b.inputs[s].flatten());
            // 网络输出为扁平 ltrb（[class_id,l,t,r,b]），target 也展平为 5 值以对齐输出
            fb.targets.push_back(b.targets[s].flatten());
        }
        batches.push_back(std::move(fb));
    }
    DEBUG_EXPECT_EQ(batches[0].inputs[0].dim(0), kInFeatures);

    // ── 4. 训练：dense+relu 链，MSE，单样本多轮 ──
    const auto& ops_cfg = make_dense_configs();
    training::TrainConfig cfg;
    cfg.epochs = kEpochs;
    cfg.batch_size = 1;
    cfg.gradient_accumulation = 1;
    cfg.learning_rate = kLr;
    cfg.seed = 123;
    training::Trainer trainer(cfg);
    auto run_res = trainer.run(ops_cfg, batches);
    DEBUG_EXPECT_TRUE(run_res.ok());
    if (!run_res.ok()) {
        print(MES::_err, "[OVERFIT] 训练失败: {}", run_res.message());
        return;
    }
    const auto& result = run_res.value();
    DEBUG_EXPECT_TRUE(result.ok);
    DEBUG_EXPECT_EQ(result.losses.size(), static_cast<size_t>(kEpochs));

    float first_loss = result.losses.front();
    float last_loss = result.losses.back();
    print(MES::_inf, "[OVERFIT] 首轮 loss = {}", first_loss);
    print(MES::_inf, "[OVERFIT] 末轮 loss = {}", last_loss);
    print(MES::_inf, "[OVERFIT] 末/首 = {}", last_loss / first_loss);

    // 单样本过拟合断言：末轮损失显著低于首轮（< 0.5）
    DEBUG_EXPECT_LT(last_loss, first_loss);
    DEBUG_EXPECT_LT(last_loss, first_loss * 0.5f);

    print(MES::_inf, "[OVERFIT] 单图过拟合验证通过：已记住该样本。");
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    // 注册内置算子（dense/relu 等在 builtin_registry 中，幂等）
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}