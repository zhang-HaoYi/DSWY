// test_dag_trainer.cpp - DAG训练流水线端到端测试
// 覆盖：DAGTrainer::build 成功创建 DAG、Conv→BN→ReLU 在小数据集上训练 1 epoch 损失非零

#include "debug/test.hpp"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/loss_operators.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/runtime/dag_builder.h"   // e2e：重建同构 DAG 承接 load 回读
#include "AI/neural_network/versioning/checkpoint_io.h"
#include "parser/onnx/onnx_parser.h"                 // e2e：解析导出产物 metadata/父边
// P2-③：MES::set_output_callback 捕获 autocast@CPU no-op 告警
#include "message/print.hpp"

// 引入算子头文件，确保静态注册表初始化
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"

#include <nlohmann/json.hpp>

#include <vector>
#include <string>
#include <cmath>
#include <cstdio>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <random>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

using namespace AI::neural_network;

// ==============================================================================
// 强制链接器拉入算子翻译单元
// ==============================================================================
[[maybe_unused]] static void* force_operator_registration = []() {
    operators::Conv2dOperator c; (void)c;
    operators::BatchNormOperator b; (void)b;
    operators::SiluOperator s; (void)s;
    // 强制链接器拉入 loss_operators 翻译单元（触发 MSE 等损失函数的静态注册）
    operators::MseLoss mse; (void)mse;
    return nullptr;
}();

// ==============================================================================
// 合成回归数据集：y = 2x + 1（逐元素）
// ==============================================================================
class SimpleDataset : public data::Dataset {
public:
    explicit SimpleDataset(size_t n, size_t in_channels, size_t out_channels, size_t h, size_t w)
        : n_(n), in_channels_(in_channels), out_channels_(out_channels), h_(h), w_(w) {}

    size_t size() const override { return n_; }

    mylib::result<data::Sample> get(size_t index) const override {
        if (index >= n_) {
            return mylib::result<data::Sample>::failure(
                mylib::error_code::out_of_range, "SimpleDataset: 越界");
        }
        data::Sample s;

        // 输入: [in_channels, H, W]
        size_t total = in_channels_ * h_ * w_;
        std::vector<float> x(total);
        for (size_t k = 0; k < total; ++k) {
            x[k] = static_cast<float>((index * 7 + k * 3) % 100) / 100.0f;
        }
        s.input = Tensor({in_channels_, h_, w_}, x);

        // 目标: [out_channels, H, W]（简单的线性变换模拟）
        size_t out_total = out_channels_ * h_ * w_;
        std::vector<float> t(out_total);
        for (size_t k = 0; k < out_total; ++k) {
            t[k] = 2.0f * x[k % total] + 1.0f;
        }
        s.target = Tensor({out_channels_, h_, w_}, t);

        return mylib::result<data::Sample>::success(std::move(s));
    }

private:
    size_t n_, in_channels_, out_channels_, h_, w_;
};

// ==============================================================================
// eval 口径守卫探针：记录 set_training 调用序列与前向时的训练态快照
//（全局记录器：探针算子写、断言读——算子实例被 trainer 私有持有，测试无法直取）
// ==============================================================================
namespace {
struct EvalGuardRecorder {
    std::vector<char> seq;   // set_training 调用序列（'F'/'T'，按发生序）
    int n_eval_fwd = 0;      // training_==false 时的前向次数（eval 态前向）
    int n_train_fwd = 0;     // training_==true  时的前向次数
    void clear() { seq.clear(); n_eval_fwd = 0; n_train_fwd = 0; }
};
EvalGuardRecorder& eval_guard_rec() {
    static EvalGuardRecorder r;
    return r;
}

class ProbeEvalGuardOp : public OperatorBase {
public:
    void set_training(bool t) override {
        training_ = t;
        eval_guard_rec().seq.push_back(t ? 'T' : 'F');
    }
    mylib::result<Tensor> forward(const Tensor& input) override {
        if (training_) ++eval_guard_rec().n_train_fwd;
        else           ++eval_guard_rec().n_eval_fwd;
        // 恒等透传（深拷贝，避免与 router 持有的输入别名）
        Tensor out(input.shape());
        std::copy(input.data(), input.data() + input.size(), out.data());
        return mylib::result<Tensor>::success(std::move(out));
    }
    mylib::result<Tensor> backward(const Tensor& grad_output) override {
        Tensor out(grad_output.shape());
        std::copy(grad_output.data(), grad_output.data() + grad_output.size(), out.data());
        return mylib::result<Tensor>::success(std::move(out));
    }
    const std::vector<Parameter*>& parameters() override {
        static std::vector<Parameter*> none;
        return none;
    }
    std::string type() const override { return "probe_eval_guard"; }
    mylib::result<void> init_params(std::mt19937&) override {
        return mylib::result<void>::success();
    }
    mylib::result<std::string> serialize() const override {
        return mylib::result<std::string>::success("{}");
    }
    mylib::result<void> deserialize(const std::string&) override {
        return mylib::result<void>::success();
    }

private:
    bool training_ = true;   // 守卫/外部经 set_training 驱动；记录当前态
};

// 全划分索引数据集：indices_by_split 基类默认返回空（SimpleDataset 未 override）
// ⇒ val_idx 恒空、evaluate_loss 永不触发；本子类让 train/val 划分都返回全量索引，
// 使 val_interval 生效（train 侧 load_batches(dataset, train_idx) 同为全量，语义等价）
class ValSplitSimpleDataset : public SimpleDataset {
public:
    using SimpleDataset::SimpleDataset;
    std::vector<size_t> indices_by_split(const std::string&) const override {
        std::vector<size_t> idx(size());
        for (size_t i = 0; i < idx.size(); ++i) idx[i] = i;
        return idx;
    }
};
} // namespace

// ==============================================================================
// 构建 Conv→BN→SiLU 配置
// ==============================================================================
static NetworkConfig make_conv_bn_relu_config() {
    NetworkConfig config;
    config.name = "conv_bn_relu";
    config.version = "1.0";

    config.operators = {
        {"conv2d",    {{"in_channels", 3}, {"out_channels", 16}, {"kernel_size", 3}, {"stride", 1}, {"padding", 1}}, "conv1"},
        {"batch_norm", {{"num_features", 16}}, "bn1"},
        {"silu",      {}, "relu1"}
    };

    config.connections = {
        {"conv1", "bn1"},
        {"bn1",   "relu1"}
    };

    // 损失函数配置（MSE 用于回归测试）
    config.loss.type = "mse";

    return config;
}

// 构建 Conv→BN→探针 配置（探针顶替 silu 作终端，恒等透传，loss 形状语义不变）
static NetworkConfig make_probe_eval_guard_config() {
    NetworkConfig config;
    config.name = "probe_eval_guard_net";
    config.version = "1.0";

    config.operators = {
        {"conv2d",     {{"in_channels", 3}, {"out_channels", 16}, {"kernel_size", 3},
                        {"stride", 1}, {"padding", 1}}, "conv1"},
        {"batch_norm", {{"num_features", 16}}, "bn1"},
        {"probe_eval_guard", {}, "probe1"}
    };
    config.connections = {
        {"conv1", "bn1"},
        {"bn1",   "probe1"}
    };
    config.loss.type = "mse";
    return config;
}

// ==============================================================================
// 测试夹具
// ==============================================================================
class dag_trainer_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// ==============================================================================
// 测试 1：build() 成功创建 DAG
// ==============================================================================
DEBUG_TEST_F(dag_trainer_fixture, build_creates_dag) {
    auto config = make_conv_bn_relu_config();

    training::DAGTrainer trainer;
    auto build_result = trainer.build(config);
    DEBUG_EXPECT_TRUE(build_result.ok());

    // 验证 DAG 已创建（通过 run 可以执行来间接验证）
    SimpleDataset ds(4, 3, 16, 4, 4);  // out_channels=16 匹配 conv 的 out_channels
    training::TrainConfig cfg;
    cfg.epochs = 1;
    cfg.batch_size = 2;
    cfg.log_every = 0;      // 关闭日志
    cfg.seed = 42;

    auto run_result = trainer.run(ds, cfg);
    DEBUG_EXPECT_TRUE(run_result.ok());
    DEBUG_EXPECT_TRUE(run_result.value().ok);
}

// ==============================================================================
// 测试 2：build() 失败 - 未注册的损失类型
// ==============================================================================
DEBUG_TEST_F(dag_trainer_fixture, build_fails_unregistered_loss) {
    NetworkConfig config;
    config.name = "test";
    config.version = "1.0";
    config.operators = {
        {"silu", {}, "node1"}
    };
    config.connections = {};
    config.loss.type = "nonexistent_loss_xyz";

    training::DAGTrainer trainer;
    auto build_result = trainer.build(config);
    DEBUG_EXPECT_FALSE(build_result.ok());
}

// ==============================================================================
// 测试 3：Conv→BN→ReLU 在小数据集上训练 1 epoch，损失非零
// ==============================================================================
DEBUG_TEST_F(dag_trainer_fixture, conv_bn_relu_train_1_epoch) {
    auto config = make_conv_bn_relu_config();

    training::DAGTrainer trainer;
    auto build_result = trainer.build(config);
    DEBUG_EXPECT_TRUE(build_result.ok());

    // 小数据集: 16 个样本, 3 通道输入, 16 通道输出, 4x4
    SimpleDataset ds(16, 3, 16, 4, 4);

    training::TrainConfig cfg;
    cfg.epochs = 1;
    cfg.batch_size = 4;
    cfg.log_every = 0;      // 关闭日志，避免测试输出噪声
    cfg.seed = 42;
    cfg.learning_rate = 0.01f;

    auto run_result = trainer.run(ds, cfg);
    DEBUG_EXPECT_TRUE(run_result.ok());
    DEBUG_EXPECT_TRUE(run_result.value().ok);

    // 验证损失非零
    DEBUG_EXPECT_EQ(run_result.value().losses.size(), static_cast<size_t>(1));
    float final_loss = run_result.value().final_loss;
    DEBUG_EXPECT_TRUE(final_loss > 0.0f);

    // 验证 final_loss 与 losses 尾部一致
    DEBUG_EXPECT_TRUE(run_result.value().losses.back() == final_loss);
}

// ==============================================================================
// 测试 4：多 epoch 训练，损失应有变化
// ==============================================================================
DEBUG_TEST_F(dag_trainer_fixture, multi_epoch_loss_recorded) {
    auto config = make_conv_bn_relu_config();

    training::DAGTrainer trainer;
    auto build_result = trainer.build(config);
    DEBUG_EXPECT_TRUE(build_result.ok());

    SimpleDataset ds(8, 3, 16, 4, 4);

    training::TrainConfig cfg;
    cfg.epochs = 3;
    cfg.batch_size = 4;
    cfg.log_every = 0;
    cfg.seed = 123;
    cfg.learning_rate = 0.01f;

    auto run_result = trainer.run(ds, cfg);
    DEBUG_EXPECT_TRUE(run_result.ok());
    DEBUG_EXPECT_TRUE(run_result.value().ok);

    // 应该有 3 个 epoch 的损失记录
    DEBUG_EXPECT_EQ(run_result.value().losses.size(), static_cast<size_t>(3));

    // 每个 epoch 损失都非零
    for (float l : run_result.value().losses) {
        DEBUG_EXPECT_TRUE(l > 0.0f);
    }
}

// ==============================================================================
// eval 口径守卫（第四轮）：evaluate_loss 期间整表 set_training(false)、退出恢复 true；
// eval 态前向次数 = val_calls × val_samples；训练前向不受守卫影响
// ==============================================================================
DEBUG_TEST_F(dag_trainer_fixture, eval_guard_val_forward_uses_eval_mode) {
    // 注册探针算子（进程级注册幂等）
    if (!registry::OperatorRegistry::is_registered("probe_eval_guard")) {
        auto r = registry::OperatorRegistry::register_operator("probe_eval_guard",
            []() { return std::make_unique<ProbeEvalGuardOp>(); });
        DEBUG_EXPECT_TRUE(r.ok());
        if (!r.ok()) return;
    }

    auto config = make_probe_eval_guard_config();
    training::DAGTrainer trainer;
    auto build_result = trainer.build(config);
    DEBUG_EXPECT_TRUE(build_result.ok());
    if (!build_result.ok()) return;

    // 清记录：只断言 run() 期间（守卫）产生的调用；DAGBuilder 不调 set_training，
    // 此处清空是双保险
    eval_guard_rec().clear();

    ValSplitSimpleDataset ds(8, 3, 16, 4, 4);
    training::TrainConfig cfg;
    cfg.epochs = 2;
    cfg.batch_size = 4;
    cfg.log_every = 0;
    cfg.seed = 42;
    cfg.val_interval = 1;    // 每 epoch 一次 evaluate_loss
    cfg.val_samples = 2;     // 每次 val 前向 2 个样本

    auto run_result = trainer.run(ds, cfg);
    DEBUG_EXPECT_TRUE(run_result.ok());
    if (!run_result.ok()) return;
    DEBUG_EXPECT_TRUE(run_result.value().ok);
    const int val_calls = static_cast<int>(run_result.value().val_losses.size());
    DEBUG_EXPECT_EQ(val_calls, cfg.epochs);   // interval=1 ⇒ 每轮一个 val 点
    for (float v : run_result.value().val_losses) {
        DEBUG_EXPECT_TRUE(std::isfinite(v));
    }

    const auto& rec = eval_guard_rec();
    // 调用序列：守卫是唯一 set_training 调用方 ⇒ 每次 evaluate_loss 恰一对 "FT"
    const std::string seq(rec.seq.begin(), rec.seq.end());
    std::string expect;
    for (int i = 0; i < val_calls; ++i) expect += "FT";
    DEBUG_EXPECT_EQ(seq, expect);
    // eval 态前向 = val_calls × val_samples（evaluate_loss 逐样本前向）
    DEBUG_EXPECT_EQ(rec.n_eval_fwd, val_calls * cfg.val_samples);
    // 训练前向照常（守卫只在 val 窗口内生效，不吞训练前向）
    DEBUG_EXPECT_TRUE(rec.n_train_fwd > 0);
    std::cout << "[eval-guard] seq=" << seq
              << " eval_fwd=" << rec.n_eval_fwd
              << " train_fwd=" << rec.n_train_fwd
              << " val_losses=" << run_result.value().val_losses.size() << std::endl;
}

// ==============================================================================
// 测试 5：run() 未 build 应返回错误
// ==============================================================================
DEBUG_TEST_F(dag_trainer_fixture, run_without_build_fails) {
    training::DAGTrainer trainer;
    SimpleDataset ds(4, 3, 16, 4, 4);

    training::TrainConfig cfg;
    cfg.epochs = 1;
    cfg.batch_size = 2;

    auto run_result = trainer.run(ds, cfg);
    DEBUG_EXPECT_TRUE(run_result.ok());  // result 结构本身是 ok 的
    DEBUG_EXPECT_FALSE(run_result.value().ok);  // 但 ok 标志为 false
    DEBUG_EXPECT_TRUE(!run_result.value().message.empty());  // 有错误信息
}

// ==============================================================================
// 构建 Dense(4→8) → ReLU 配置
// 要点：拓扑序末位算子 relu 语义无参 ⇒ 参数注册表是否「累加」可被端到端观测
// （若 add_parameters 清空既有登记，则 dense1 的参数在注册完 relu 后被清掉）
// ==============================================================================
static NetworkConfig make_dense_relu_config() {
    NetworkConfig config;
    config.name = "dense_relu";
    config.version = "1.0";
    config.operator_fusion = false;  // 保留独立算子，避免融合改变拓扑末位

    config.operators = {
        {"dense", {{"in_features", 4}, {"out_features", 8}}, "dense1"},
        {"relu",  {},                                        "relu1"}
    };

    config.connections = {
        {"dense1", "relu1"}
    };

    config.loss.type = "mse";

    return config;
}

// ==============================================================================
// 定长向量数据集：输入 [in_features]，目标 [out_features]（均为 1D，供 dense 链使用）
// ==============================================================================
class VectorDataset : public data::Dataset {
public:
    VectorDataset(size_t n, size_t in_features, size_t out_features)
        : n_(n), in_features_(in_features), out_features_(out_features) {}

    size_t size() const override { return n_; }

    mylib::result<data::Sample> get(size_t index) const override {
        if (index >= n_) {
            return mylib::result<data::Sample>::failure(
                mylib::error_code::out_of_range, "VectorDataset: 越界");
        }
        data::Sample s;

        std::vector<float> x(in_features_);
        for (size_t k = 0; k < in_features_; ++k) {
            x[k] = static_cast<float>((index * 3 + k * 7) % 11) / 11.0f - 0.5f;
        }
        s.input = Tensor({in_features_}, x);

        // 目标恒为 1：relu 输出非负 ⇒ 残差恒不为零 ⇒ 梯度恒不为零
        std::vector<float> t(out_features_, 1.0f);
        s.target = Tensor({out_features_}, t);

        return mylib::result<data::Sample>::success(std::move(s));
    }

private:
    size_t n_, in_features_, out_features_;
};

// ==============================================================================
// 检查点读取助手：取检查点中首个指定类型算子的首个参数（权重）的扁平数据
// ==============================================================================
static std::vector<float> read_checkpoint_first_param(const std::string& path,
                                                      const std::string& op_type) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) return {};
    nlohmann::json doc;
    try {
        in >> doc;
    } catch (...) {
        return {};
    }
    if (!doc.contains("operators") || !doc["operators"].is_array()) return {};
    for (const auto& jop : doc["operators"]) {
        if (jop.value("type", std::string()) != op_type) continue;
        if (!jop.contains("params") || !jop["params"].is_array() || jop["params"].empty()) return {};
        return jop["params"][0].value("data", std::vector<float>{});
    }
    return {};
}

// 两个扁平数据序列是否存在任一元素差异（含长度差异）
static bool any_element_differs(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return true;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i] != b[i]) return true;
    }
    return false;
}

// ==============================================================================
// 唯一临时目录守卫（M4 硬化）
// 目标：① `ctest -j` 并跑不撞车；② **只删自己创建成功的目录**（绝不破坏性删别人的路径）。
// 做法：目录名 = 固定前缀 + 进程 id + 高精度时间戳 + 进程内自增序号 ⇒ 不重名；
//       只有 `create_directories` **确实由本对象创建**（返回 true 且无错误）才认领并登记；
//       析构时按 `owned_` 条件清理 ⇒ 早退 / 断言失败 / 异常路径同样不留残留。
// ==============================================================================
static unsigned long test_process_id() {
#if defined(_WIN32)
    return static_cast<unsigned long>(::_getpid());
#else
    return static_cast<unsigned long>(::getpid());
#endif
}

class scoped_temp_dir {
public:
    explicit scoped_temp_dir(const std::string& prefix) {
        std::error_code ec;
        std::filesystem::path base = std::filesystem::temp_directory_path(ec);
        if (ec) base = std::filesystem::current_path(ec);  // temp 不可用时的兜底
        static std::atomic<unsigned> seq{0};
        for (int attempt = 0; attempt < 16 && !owned_; ++attempt) {
            const auto stamp = static_cast<unsigned long long>(
                std::chrono::high_resolution_clock::now().time_since_epoch().count());
            std::filesystem::path cand = base / (prefix + std::to_string(test_process_id())
                                                + "_" + std::to_string(stamp)
                                                + "_" + std::to_string(seq.fetch_add(1)));
            std::error_code ec2;
            // 仅当「本调用创建了该目录」才认领：既已存在 ⇒ 循环换名重试（不接管别人的目录）
            if (std::filesystem::create_directories(cand, ec2) && !ec2) {
                path_ = cand;
                owned_ = true;
            }
        }
    }
    // 已知边界（M4，接受此取舍、不改代码）：本析构只在**正常栈展开**的路径上执行 —— 进程被硬杀
    // （TerminateProcess）、崩溃（例如本目标退出期既有的 0xC0000005）或直接 `_exit` 时 RAII 不执行
    // ⇒ 会残留一个临时目录。因目录名唯一（前缀 + pid + 高精度时间戳 + 进程内序号），残留
    // **不影响其它运行、也不会与他人互踩**，只是 `%TEMP%` 下多一份垃圾（可手工或由系统清理）。
    ~scoped_temp_dir() {
        if (owned_) {
            // 只删自己创建的目录（非递归接管他人路径；此处路径自身即由本对象创建）
            std::error_code ec;
            std::filesystem::remove_all(path_, ec);
        }
    }
    scoped_temp_dir(const scoped_temp_dir&) = delete;
    scoped_temp_dir& operator=(const scoped_temp_dir&) = delete;

    bool ok() const { return owned_; }
    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
    bool owned_ = false;
};

// ==============================================================================
// 从检查点目录里按 **epoch 号**取首/末两个 `epoch_<n>.json`
// 动机（M4）：不硬编码文件名 ⇒ 不再耦合 `TrainConfig::save_every` 与 `epoch_%d.json` 命名格式。
// （按数值而非文件名字典序取首/末：`epoch_10.json` 与 `epoch_9.json` 的字典序是反的。）
// ==============================================================================
static std::filesystem::path pick_checkpoint(const std::filesystem::path& dir,
                                             bool want_last,
                                             size_t* found_count = nullptr) {
    std::error_code ec;
    std::filesystem::path best;
    unsigned long long best_epoch = 0;
    bool found = false;
    size_t count = 0;

    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code ec_file;
        if (!std::filesystem::is_regular_file(it->path(), ec_file) || ec_file) continue;
        const std::string name = it->path().filename().string();
        if (it->path().extension() != ".json") continue;
        const std::string kPrefix = "epoch_";
        if (name.rfind(kPrefix, 0) != 0) continue;
        if (name.size() <= kPrefix.size() + 5) continue;  // 需有至少一位数字 + ".json"
        const std::string digits =
            name.substr(kPrefix.size(), name.size() - kPrefix.size() - 5);

        // 手写十进制解析（不抛异常）：非全数字则跳过
        unsigned long long ep = 0;
        bool digits_ok = !digits.empty();
        for (char c : digits) {
            if (c < '0' || c > '9') { digits_ok = false; break; }
            ep = ep * 10ull + static_cast<unsigned long long>(c - '0');
        }
        if (!digits_ok) continue;

        ++count;
        if (!found || (want_last ? ep > best_epoch : ep < best_epoch)) {
            best = it->path();
            best_epoch = ep;
            found = true;
        }
    }
    if (found_count != nullptr) *found_count = count;
    return found ? best : std::filesystem::path();
}

// ==============================================================================
// 测试 6：拓扑序末位算子无参时，上游参数仍被更新（P0 回归）
//
// 判据（两条，均不依赖 GPU）：
//   ① loss 轨迹不是逐位不变（存在相邻差异）；
//   ② dense1 的权重在训练后确实改变（经 DAGTrainer 检查点读出，纯公开 API）。
// 反例：若 Optimizer::add_parameters 清空既有登记，则拓扑末位 relu 无参
//       ⇒ 注册表为空 ⇒ loss 逐位不变、权重逐位不变，两条同时变红。
// ==============================================================================
DEBUG_TEST_F(dag_trainer_fixture, tail_parameterless_op_updates_upstream_params) {
    auto config = make_dense_relu_config();

    training::DAGTrainer trainer;
    auto build_result = trainer.build(config);
    DEBUG_EXPECT_TRUE(build_result.ok());
    if (!build_result.ok()) return;

    VectorDataset ds(4, 4, 8);

    // 检查点目录：**唯一临时目录**（M4 硬化）—— 名称含进程 id + 时间戳 + 序号
    // ⇒ ① `ctest -j` 并跑不撞车；② 只删自己创建的目录（不再 remove_all 一个固定路径）。
    scoped_temp_dir ckpt_guard("mylib_test_dag_trainer_ckpt_");
    DEBUG_EXPECT_TRUE(ckpt_guard.ok());
    if (!ckpt_guard.ok()) return;  // 拿不到独占目录 ⇒ 响亮退出，绝不写进他人目录
    const std::filesystem::path ckpt_dir = ckpt_guard.path();
    std::cout << "[P0] 检查点目录（唯一）: " << ckpt_dir.string() << std::endl;

    training::TrainConfig cfg;
    cfg.epochs = 5;
    cfg.batch_size = 4;
    cfg.device = compute::compute_device::CPU;  // 纯 CPU，不引入任何 GPU 依赖
    cfg.log_every = 0;
    cfg.seed = 42;
    cfg.optimizer = "sgd";
    cfg.learning_rate = 0.05f;
    cfg.momentum = 0.0f;
    cfg.weight_decay = 0.0f;
    cfg.max_grad_norm = 0.0f;
    cfg.lr_scheduler_type = "none";  // 固定学习率，避免调度器引入额外变量
    cfg.warmup_epochs = 0;
    cfg.save_every = 1;
    cfg.checkpoint_dir = ckpt_dir.string();

    auto run_result = trainer.run(ds, cfg);
    DEBUG_EXPECT_TRUE(run_result.ok());
    DEBUG_EXPECT_TRUE(run_result.value().ok);

    const auto& losses = run_result.value().losses;
    DEBUG_EXPECT_EQ(losses.size(), static_cast<size_t>(5));
    if (losses.size() < 2) return;  // 早退也由 ckpt_guard 析构清理目录

    // ── 判据 ①：loss 轨迹必须真的在动 ──
    bool loss_moved = false;
    for (size_t i = 1; i < losses.size(); ++i) {
        if (losses[i] != losses[i - 1]) loss_moved = true;
    }
    DEBUG_EXPECT_TRUE(loss_moved);
    DEBUG_EXPECT_TRUE(losses.front() != losses.back());

    // ── 判据 ②：dense1 的权重必须真的改变 ──
    // 不硬编码 `epoch_1.json` / `epoch_5.json`：目录扫描取**首/末** epoch 的检查点。
    size_t ckpt_count = 0;
    const std::filesystem::path ckpt_first =
        pick_checkpoint(ckpt_dir, /*want_last=*/false, &ckpt_count);
    const std::filesystem::path ckpt_last = pick_checkpoint(ckpt_dir, /*want_last=*/true);
    DEBUG_EXPECT_EQ(ckpt_count, static_cast<size_t>(5));  // save_every=1 × 5 epoch ⇒ 恰好 5 份
    DEBUG_EXPECT_FALSE(ckpt_first.empty());
    DEBUG_EXPECT_FALSE(ckpt_last.empty());
    DEBUG_EXPECT_TRUE(ckpt_first != ckpt_last);
    std::cout << "[P0] 检查点扫描: 份数=" << ckpt_count
              << " 首=" << ckpt_first.filename().string()
              << " 末=" << ckpt_last.filename().string() << std::endl;

    std::vector<float> w_first = read_checkpoint_first_param(ckpt_first.string(), "dense");
    std::vector<float> w_last = read_checkpoint_first_param(ckpt_last.string(), "dense");
    DEBUG_EXPECT_EQ(w_first.size(), static_cast<size_t>(8 * 4));  // [out, in]
    DEBUG_EXPECT_EQ(w_last.size(), static_cast<size_t>(8 * 4));
    DEBUG_EXPECT_TRUE(any_element_differs(w_first, w_last));

    std::cout << "[P0] dense1 weight[0] first=" << (w_first.empty() ? -1.0f : w_first[0])
              << " last=" << (w_last.empty() ? -1.0f : w_last[0])
              << " | loss front=" << losses.front()
              << " back=" << losses.back() << std::endl;
}

// ==============================================================================
// T-P1C 终端下载守卫区分力反例
// ==============================================================================
// 判据：
//   ① 故意把终端读标成批内（mid_batch=true）→ terminal_dl_mid_batch 计数上升；
//   ② 批外合法终端读（mid_batch=false）→ terminal_dl_ok 上升且 mid 不再增；
//   ③ download_site_scope 下 note_batch_io("download") → 按 site 分桶可区分。
// 纯遥测路径，无 GPU 依赖；跑完 reset 恢复全局计数（避免污染其它用例）。
DEBUG_TEST_F(dag_trainer_fixture, terminal_download_guard_counterexample) {
    namespace diag = AI::neural_network::diagnostics;
    diag::reset_gpu_telemetry();
    // 反例 ①：模拟「批内 get_as_cpu(last_name)」被守卫记账
    diag::note_terminal_prediction_read(/*mid_batch=*/true);
    DEBUG_EXPECT_TRUE(diag::gpu_terminal_dl_mid_batch() >= 1);
    const uint64_t mid_after_bad = diag::gpu_terminal_dl_mid_batch();
    // 合法路径 ②：批外终端读只增 term_ok，不增 term_mid
    diag::note_terminal_prediction_read(/*mid_batch=*/false);
    DEBUG_EXPECT_TRUE(diag::gpu_terminal_dl_ok() >= 1);
    DEBUG_EXPECT_EQ(diag::gpu_terminal_dl_mid_batch(), mid_after_bad);
    // 站点分桶 ③：scope 内 download 记到指定 site
    {
        diag::download_site_scope site("counterexample");
        diag::note_batch_io("download", 64);
    }
    auto sites = diag::gpu_batch_io_dl_sites();
    auto it = sites.find("counterexample");
    DEBUG_EXPECT_TRUE(it != sites.end() && it->second >= 1);
    std::cout << "[T-P1C] guard counterexample: term_mid=" << mid_after_bad
              << " term_ok=" << diag::gpu_terminal_dl_ok()
              << " site[counterexample]=" << (it == sites.end() ? 0 : it->second)
              << std::endl;
    // T-P2：upload_site_scope 分桶区分力（scope 内 upload 记到指定 site）
    {
        diag::upload_site_scope site("up_counterexample");
        diag::note_batch_io("upload", 128);
    }
    auto up_sites = diag::gpu_batch_io_up_sites();
    auto up_it = up_sites.find("up_counterexample");
    DEBUG_EXPECT_TRUE(up_it != up_sites.end() && up_it->second >= 1);
    std::cout << "[T-P2] upload site counterexample: site[up_counterexample]="
              << (up_it == up_sites.end() ? 0 : up_it->second) << std::endl;
    diag::reset_gpu_telemetry();
}

// ==============================================================================
// 第二修复轮 3（run() 分配器注入路径）：TrainConfig.assigner 等可选字段 = 显式才注入，
// 网络 JSON loss.params 为配置权威（数值穿透方向修正）。
//
// 三跑（同种子 42 同数据集 ⇒ 配置相同必须逐位同 loss）：
//   X: JSON assigner_type=task_aligned + cfg.assigner 空 → 期望 task_aligned 行为
//   Z: JSON assigner_type=cqglw_taa（预设原值）+ cfg.assigner 空 → cqglw 行为
//   Y: JSON=task_aligned + cfg.assigner="cqglw_taa"（显式覆盖）→ cqglw 行为
// 判据：
//   ① X != Z —— 空 cfg 不注入（旧代码无条件注入默认 "cqglw_taa" ⇒ X==Z ⇒ 必红）；
//   ② Y == Z —— 显式覆盖确实注入，且与「JSON 直配 cqglw」等价（逐位一致）。
// ==============================================================================
namespace {

// 合成双样本检测数据集（同 test_yolov8_batch_train 形态）：64×64 输入 + 单归一化框
class SynthDetDataset : public data::Dataset {
public:
    size_t size() const override { return 2; }

    mylib::result<data::Sample> get(size_t index) const override {
        if (index >= 2) {
            return mylib::result<data::Sample>::failure(
                mylib::error_code::out_of_range, "SynthDetDataset: 越界");
        }
        std::mt19937 rng(static_cast<unsigned>(1000 + index * 7));
        std::vector<float> in(3 * 64 * 64);
        for (auto& v : in) v = static_cast<float>(rng() % 1000) / 1000.0f;
        data::Sample s;
        s.input = Tensor({3, 64, 64}, in);
        s.target = (index == 0)
            ? Tensor({1, 5}, {0.0f, 0.2f, 0.2f, 0.8f, 0.8f})
            : Tensor({1, 5}, {0.0f, 0.15f, 0.25f, 0.75f, 0.85f});
        return mylib::result<data::Sample>::success(std::move(s));
    }
};

// 跑一个 (JSON 分配器类型, cfg 可选覆盖) 场景，返回 1 epoch 的 final_loss；
// 构建/训练失败返回 NaN（调用方判 isfinite 响亮失败）
float run_assigner_injection_scenario(const std::string& json_assigner,
                                      const std::optional<std::string>& cfg_assigner) {
    auto config_result = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    if (!config_result.ok()) return std::nan("");
    NetworkConfig config = config_result.value();
    for (auto& op : config.operators) {           // 无 DetectDataset 时 auto 无法推断
        if (op.type == "detect_head") op.params["num_classes"] = 1;
    }
    config.loss.params["assigner_type"] = json_assigner;   // 模拟 JSON 配置权威

    training::DAGTrainer trainer;
    if (!trainer.build(config).ok()) return std::nan("");
    SynthDetDataset ds;
    training::TrainConfig cfg;
    cfg.epochs = 1;
    cfg.batch_size = 2;
    cfg.log_every = 0;
    cfg.learning_rate = 0.001f;
    cfg.seed = 42;                                // 固定种子 ⇒ 同配置逐位同 loss
    if (cfg_assigner) cfg.assigner = *cfg_assigner;   // 仅显式时才注入
    auto r = trainer.run(ds, cfg);
    if (!r.ok() || !r.value().ok) return std::nan("");
    return r.value().final_loss;
}

} // namespace

DEBUG_TEST_F(dag_trainer_fixture, run_injects_assigner_only_when_explicit) {
    const float loss_x = run_assigner_injection_scenario("task_aligned", std::nullopt);
    const float loss_z = run_assigner_injection_scenario("cqglw_taa",   std::nullopt);
    const float loss_y = run_assigner_injection_scenario("task_aligned",
                                                         std::optional<std::string>("cqglw_taa"));
    DEBUG_EXPECT_TRUE(std::isfinite(loss_x));
    DEBUG_EXPECT_TRUE(std::isfinite(loss_z));
    DEBUG_EXPECT_TRUE(std::isfinite(loss_y));
    if (!std::isfinite(loss_x) || !std::isfinite(loss_z) || !std::isfinite(loss_y)) return;

    // ① 空 cfg 不注入：JSON 的 task_aligned 必须存活（旧无条件注入 ⇒ X==Z ⇒ 红）
    DEBUG_EXPECT_TRUE(loss_x != loss_z);
    // ② 显式覆盖注入：Y 与「JSON 直配 cqglw」逐位一致
    DEBUG_EXPECT_TRUE(loss_y == loss_z);
    std::cout << "[R2-C] run() 注入: X(task_aligned)=" << loss_x
              << " Z(cqglw)=" << loss_z
              << " Y(显式覆盖→cqglw)=" << loss_y
              << " | 期望 X≠Z 且 Y==Z" << std::endl;
}

// ==============================================================================
// P2-③（混合精度方案 §2.2 / §10 P0 测试门 + P1 验收）：
//   autocast=1 && device=CPU ⇒ ① 打一次「autocast 仅 GPU 路径生效，本设备 no-op」
//   告警（MES::_war）；② precision_scope 不激活 + loss scaler enabled=false（S≡1）
//   ⇒ 训练结果与 autocast=0 **逐位一致**（CPU 轨零行为变化）。
// 判据：
//   ① 两跑（OFF/ON）均成功、epoch 数一致；
//   ② ON 跑期间回调捕获到含 "autocast" 的 _war 行 ≥1，OFF 跑期间 0（区分力）；
//   ③ ON 跑逐 epoch loss 与 OFF 跑逐位相等（==，非容差）。
// ==============================================================================
DEBUG_TEST_F(dag_trainer_fixture, autocast_cpu_warns_and_matches_off) {
    // 输出回调捕获（RAII 复位：断言早退也不污染其它用例的控制台回调）
    struct callback_guard {
        std::vector<std::string> war_lines;
        std::function<void(MES::print_type, const std::string&)> prev;
        callback_guard() {
            prev = MES::get_output_callback();
            MES::set_output_callback([this](MES::print_type t, const std::string& s) {
                if (t == MES::_war) war_lines.push_back(s);
            });
        }
        ~callback_guard() { MES::set_output_callback(prev); }
    } guard;

    auto run_cpu = [](bool autocast) -> std::vector<float> {
        auto config = make_conv_bn_relu_config();
        training::DAGTrainer trainer;
        if (!trainer.build(config).ok()) return {};
        SimpleDataset ds(8, 3, 16, 4, 4);
        training::TrainConfig cfg;
        cfg.epochs = 2;
        cfg.batch_size = 4;
        cfg.log_every = 0;
        cfg.seed = 42;
        cfg.learning_rate = 0.01f;
        cfg.device = compute::compute_device::CPU;   // P2-③ 明确钉在 CPU 轨
        cfg.autocast = autocast;
        auto r = trainer.run(ds, cfg);
        if (!r.ok() || !r.value().ok) return {};
        return r.value().losses;
    };

    // OFF 跑：不得出现 autocast 告警（区分力下界）
    const std::vector<float> losses_off = run_cpu(/*autocast=*/false);
    const size_t war_after_off = guard.war_lines.size();
    // ON 跑：必须出现 autocast no-op 告警
    const std::vector<float> losses_on = run_cpu(/*autocast=*/true);

    DEBUG_EXPECT_EQ(losses_off.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(losses_on.size(), static_cast<size_t>(2));
    if (losses_off.size() != 2 || losses_on.size() != 2) return;

    size_t autocast_war_off = 0;
    for (size_t i = 0; i < war_after_off; ++i) {
        if (guard.war_lines[i].find("autocast") != std::string::npos) ++autocast_war_off;
    }
    size_t autocast_war_on = 0;
    for (size_t i = war_after_off; i < guard.war_lines.size(); ++i) {
        if (guard.war_lines[i].find("autocast") != std::string::npos) ++autocast_war_on;
    }
    DEBUG_EXPECT_EQ(autocast_war_off, static_cast<size_t>(0));  // OFF 跑零告警
    DEBUG_EXPECT_TRUE(autocast_war_on >= 1);                    // ON 跑至少一条

    // 逐 epoch loss 位级一致（== 而非容差：CPU 轨零行为变化是硬契约）
    for (size_t i = 0; i < losses_off.size(); ++i) {
        DEBUG_EXPECT_TRUE(losses_on[i] == losses_off[i]);
    }
    std::cout << "[P2-3] autocast@CPU: war_off=" << autocast_war_off
              << " war_on=" << autocast_war_on
              << " | off[0]=" << (losses_off.empty() ? -1.0f : losses_off[0])
              << " on[0]=" << (losses_on.empty() ? -1.0f : losses_on[0])
              << " | 期望 war_on>=1 且 loss 逐位相等" << std::endl;
}

// ==============================================================================
// A+D 方案 e2e：DAGTrainer 导出 ONNX 携带 mylib_config（A）+ connections 真实父边（D）
// 判据：
//   ① t_export_final.onnx metadata 含 mylib_config，ConfigParser::parse_json 重建后
//      name/operators/connections/operator_fusion 与传入 build 的配置等价；
//   ② 图父边来自 connections（dense1→relu1 ⇒ op_1 数据输入=op_0_out，非线性链臆写）；
//   ③ 用 DAGBuilder 重建同构 DAG 承接 load_into 回读成功且权重非零
//      （D 改动后 load 按约定名回填，在真实导出产物上仍然兼容）。
// ==============================================================================
DEBUG_TEST_F(dag_trainer_fixture, export_onnx_embeds_config_and_parent_edges) {
    auto config = make_dense_relu_config();   // operator_fusion=false，2 算子线性链

    training::DAGTrainer trainer;
    auto build_result = trainer.build(config);
    DEBUG_EXPECT_TRUE(build_result.ok());
    if (!build_result.ok()) return;

    VectorDataset ds(4, 4, 8);

    scoped_temp_dir out_guard("mylib_test_dag_export_");
    DEBUG_EXPECT_TRUE(out_guard.ok());
    if (!out_guard.ok()) return;

    training::TrainConfig cfg;
    cfg.epochs = 1;
    cfg.batch_size = 4;
    cfg.device = compute::compute_device::CPU;
    cfg.log_every = 0;
    cfg.seed = 42;
    cfg.optimizer = "sgd";
    cfg.learning_rate = 0.01f;
    cfg.lr_scheduler_type = "none";
    cfg.save_every = 0;                        // 只测 onnx 导出（best+final 两点）
    cfg.checkpoint_dir = out_guard.path().string();
    cfg.model_name = "t_export";
    cfg.export_cfg.enabled = true;
    cfg.export_cfg.formats = {"onnx"};

    auto run_result = trainer.run(ds, cfg);
    DEBUG_EXPECT_TRUE(run_result.ok());
    if (!run_result.ok()) return;
    DEBUG_EXPECT_TRUE(run_result.value().ok);

    const auto onnx_path = out_guard.path() / "t_export_final.onnx";
    DEBUG_EXPECT_TRUE(std::filesystem::exists(onnx_path));
    if (!std::filesystem::exists(onnx_path)) return;

    auto parsed = parser::onnx::parse_from_file(onnx_path.string());
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (!parsed.ok()) return;

    // ① mylib_config 内嵌 + parse_json 等价回读
    const std::string* jc = parsed.value().get_metadata("mylib_config");
    DEBUG_EXPECT_TRUE(jc != nullptr && !jc->empty());
    if (!jc || jc->empty()) return;
    auto back = ConfigParser::parse_json(*jc);
    DEBUG_EXPECT_TRUE(back.ok());
    if (!back.ok()) return;
    const NetworkConfig& b = back.value();
    DEBUG_EXPECT_EQ(b.name, config.name);
    DEBUG_EXPECT_EQ(b.operators.size(), config.operators.size());
    DEBUG_EXPECT_EQ(b.connections.size(), config.connections.size());
    if (b.operators.size() == config.operators.size()) {
        for (size_t k = 0; k < config.operators.size(); ++k) {
            DEBUG_EXPECT_EQ(b.operators[k].name, config.operators[k].name);
            DEBUG_EXPECT_EQ(b.operators[k].type, config.operators[k].type);
        }
    }
    if (b.connections.size() == config.connections.size()) {
        for (size_t k = 0; k < config.connections.size(); ++k) {
            DEBUG_EXPECT_EQ(b.connections[k].from, config.connections[k].from);
            DEBUG_EXPECT_EQ(b.connections[k].to, config.connections[k].to);
            DEBUG_EXPECT_EQ(b.connections[k].input_index, config.connections[k].input_index);
        }
    }
    DEBUG_EXPECT_TRUE(b.operator_fusion == config.operator_fusion);

    // ② 父边来自 connections：op_0 吃外部 input、op_1 吃 op_0_out
    const auto* g = parsed.value().graph.get();
    DEBUG_EXPECT_TRUE(g != nullptr && g->node.size() == config.operators.size());
    if (g && g->node.size() == 2 && g->node[0] && g->node[1]) {
        DEBUG_EXPECT_EQ(g->node[0]->input[0], std::string("input"));
        DEBUG_EXPECT_EQ(g->node[1]->input[0], std::string("op_0_out"));
        // 数据边计数：各节点恰 1 条（relu 无参、dense 权重挂 input 但均有 initializer）
        DEBUG_EXPECT_EQ(g->node[1]->input.size(), static_cast<size_t>(1));
        DEBUG_EXPECT_EQ(g->node[0]->input.size(), static_cast<size_t>(3)); // 1 数据 + 2 权重
    }

    // ③ 重建同构 DAG 承接 load 回读，权重非零（回填真实生效）
    // （全限定避免 runtime 与 mylib::runtime 命名空间撞名歧义）
    auto dag2 = AI::neural_network::runtime::DAGBuilder::build(config);
    DEBUG_EXPECT_TRUE(dag2.ok());
    if (!dag2.ok()) return;
    auto lr = CheckpointIO::load_into(onnx_path.string(), dag2.value()->operators);
    DEBUG_EXPECT_TRUE(lr.ok());
    if (!lr.ok()) return;
    bool any_nonzero = false;
    for (auto& op : dag2.value()->operators) {
        for (auto* p : op->parameters()) {
            for (float v : p->value().values()) {
                if (v != 0.0f) { any_nonzero = true; break; }
            }
        }
    }
    DEBUG_EXPECT_TRUE(any_nonzero);
    std::cout << "[A+D] export: mylib_config=" << (jc ? jc->size() : 0)
              << "B ops=" << b.operators.size() << " conns=" << b.connections.size()
              << " load_ok weights_nonzero=" << any_nonzero << std::endl;
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    // 注册内置算子/损失（conv2d/batch_norm/silu/mse 等在 builtin_registry 中，幂等）
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}
