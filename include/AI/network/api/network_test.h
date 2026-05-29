// network_test.h - 网络模块单元测试
// 测试统一网络类的各项功能
//
// 测试内容：
// - 网络构建测试
// - 训练功能测试
// - 推理功能测试
// - 模型保存/加载测试
// - 指标计算测试

#pragma once

#include "network.h"
#include "message/print.hpp"
#include <cassert>
#include <cmath>
#include <sstream>

namespace AI {
namespace network {
namespace api {
namespace test {

// 测试结果
struct test_result {
    std::string name;
    bool passed;
    std::string message;
    float time_ms;
};

// 测试套件
class test_suite {
public:
    void add_result(const test_result& result) {
        results_.push_back(result);
    }
    
    void print_summary() const {
        int passed = 0;
        int failed = 0;
        
        for (const auto& r : results_) {
            if (r.passed) ++passed;
            else ++failed;
        }
        
        std::ostringstream oss;
        oss << "\n=== 测试结果汇总 ===\n";
        oss << "通过: " << passed << "\n";
        oss << "失败: " << failed << "\n";
        oss << "总计: " << results_.size() << "\n";
        
        if (failed > 0) {
            oss << "\n失败的测试:\n";
            for (const auto& r : results_) {
                if (!r.passed) {
                    oss << "  - " << r.name << ": " << r.message << "\n";
                }
            }
        }
        
        print(MES::_inf, oss.str());
    }
    
private:
    std::vector<test_result> results_;
};

// 测试辅助宏
#define TEST_ASSERT(condition, message) \
    if (!(condition)) { \
        return {test_name, false, message, 0}; \
    }

#define TEST_ASSERT_NEAR(a, b, eps, message) \
    if (std::abs((a) - (b)) > (eps)) { \
        return {test_name, false, message, 0}; \
    }

// ========== 网络构建测试 ==========

test_result test_network_creation() {
    std::string test_name = "网络创建";
    
    auto model = AI::network::network::create("mlp")
        .layers({10, 20, 5})
        .activation("relu")
        .optimizer("adam")
        .build();
    
    TEST_ASSERT(model != nullptr, "网络创建失败");
    TEST_ASSERT(model->get_layer_count() == 2, "层数不正确");
    
    return {test_name, true, "通过", 0};
}

test_result test_mlp_factory() {
    std::string test_name = "MLP工厂方法";
    
    auto model = AI::network::network::mlp({784, 256, 128, 10});
    
    TEST_ASSERT(model.is_initialized(), "MLP初始化失败");
    TEST_ASSERT(model.num_layers() == 3, "MLP层数不正确");
    TEST_ASSERT(model.count_params() > 0, "参数数量为零");
    
    return {test_name, true, "通过", 0};
}

test_result test_network_builder() {
    std::string test_name = "链式构建器";
    
    auto model = AI::network::network::create("test")
        .layers({100, 50, 10})
        .activation("sigmoid")
        .optimizer("sgd")
        .learning_rate(0.01f)
        .build();
    
    TEST_ASSERT(model != nullptr, "链式构建失败");
    
    return {test_name, true, "通过", 0};
}

// ========== 推理测试 ==========

test_result test_single_inference() {
    std::string test_name = "单次推理";
    
    auto model = AI::network::network::mlp({10, 5, 2});
    
    std::vector<float> input(10, 0.5f);
    auto output = model.predict(input);
    
    TEST_ASSERT(!output.empty(), "推理输出为空");
    TEST_ASSERT(output.size() == 2, "输出维度不正确");
    
    return {test_name, true, "通过", 0};
}

test_result test_batch_inference() {
    std::string test_name = "批量推理";
    
    auto model = AI::network::network::mlp({10, 5, 2});
    
    std::vector<std::vector<float>> inputs(5, std::vector<float>(10, 0.5f));
    auto outputs = model.predict(inputs);
    
    TEST_ASSERT(outputs.size() == 5, "批量推理数量不正确");
    TEST_ASSERT(outputs[0].size() == 2, "输出维度不正确");
    
    return {test_name, true, "通过", 0};
}

test_result test_inference_with_config() {
    std::string test_name = "带配置推理";
    
    auto model = AI::network::network::mlp({10, 5, 2});
    
    inference_config config;
    config.preprocess.normalize = true;
    config.preprocess.mean = 0.5f;
    config.preprocess.std = 0.1f;
    config.postprocess.format = output_format::SOFTMAX;
    
    std::vector<float> input(10, 0.5f);
    auto result = model.predict(input, config);
    
    TEST_ASSERT(result.success, "推理失败");
    TEST_ASSERT(!result.output.empty(), "输出为空");
    TEST_ASSERT(result.inference_time_ms >= 0, "推理时间无效");
    
    return {test_name, true, "通过", 0};
}

// ========== 训练测试 ==========

test_result test_simple_training() {
    std::string test_name = "简化训练";
    
    auto model = AI::network::network::mlp({2, 4, 1});
    
    // XOR数据
    std::vector<std::vector<float>> inputs = {
        {0.0f, 0.0f},
        {0.0f, 1.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f}
    };
    std::vector<std::vector<float>> targets = {
        {0.0f},
        {1.0f},
        {1.0f},
        {0.0f}
    };
    
    auto result = model.fit(inputs, targets, 100, 0.1f, 4);
    
    TEST_ASSERT(result.success, "训练失败");
    TEST_ASSERT(result.epochs_completed == 100, "训练轮数不正确");
    TEST_ASSERT(!result.loss_history.empty(), "损失历史为空");
    
    return {test_name, true, "通过", 0};
}

test_result test_training_with_config() {
    std::string test_name = "带配置训练";
    
    auto model = AI::network::network::mlp({2, 4, 1});
    
    std::vector<std::vector<float>> inputs = {
        {0.0f, 0.0f},
        {1.0f, 1.0f}
    };
    std::vector<std::vector<float>> targets = {
        {0.0f},
        {1.0f}
    };
    
    training_config config;
    config.epochs = 10;
    config.batch_size = 2;
    config.learning_rate = 0.1f;
    config.verbose = false;
    
    auto result = model.fit(inputs, targets, config);
    
    TEST_ASSERT(result.success, "训练失败");
    
    return {test_name, true, "通过", 0};
}

// ========== 评估测试 ==========

test_result test_evaluate() {
    std::string test_name = "模型评估";
    
    auto model = AI::network::network::mlp({2, 4, 1});
    
    std::vector<std::vector<float>> inputs = {
        {0.0f, 0.0f},
        {1.0f, 1.0f}
    };
    std::vector<std::vector<float>> targets = {
        {0.0f},
        {1.0f}
    };
    
    auto metrics = model.evaluate(inputs, targets);
    
    TEST_ASSERT(metrics.count("loss") > 0, "缺少损失指标");
    TEST_ASSERT(metrics.count("accuracy") > 0, "缺少准确率指标");
    TEST_ASSERT(metrics["loss"] >= 0, "损失值无效");
    
    return {test_name, true, "通过", 0};
}

// ========== 模型持久化测试 ==========

test_result test_model_save_load() {
    std::string test_name = "模型保存加载";
    
    auto model1 = AI::network::network::mlp({10, 5, 2});
    
    std::string path = "test_model.json";
    bool saved = model1.save(path);
    
    TEST_ASSERT(saved, "模型保存失败");
    
    auto model2 = AI::network::network::load(path);
    
    TEST_ASSERT(model2.is_initialized(), "模型加载失败");
    TEST_ASSERT(model2.num_layers() == model1.num_layers(), "层数不匹配");
    
    return {test_name, true, "通过", 0};
}

// ========== 数据加载器测试 ==========

test_result test_data_loader() {
    std::string test_name = "数据加载器";
    
    std::vector<std::vector<float>> inputs = {
        {1.0f, 2.0f},
        {3.0f, 4.0f},
        {5.0f, 6.0f},
        {7.0f, 8.0f}
    };
    std::vector<std::vector<float>> targets = {
        {0.0f},
        {1.0f},
        {0.0f},
        {1.0f}
    };
    
    auto dataset = std::make_shared<memory_dataset>(inputs, targets);
    
    TEST_ASSERT(dataset->size() == 4, "数据集大小不正确");
    TEST_ASSERT(dataset->input_dim() == 2, "输入维度不正确");
    TEST_ASSERT(dataset->output_dim() == 1, "输出维度不正确");
    
    data_loader_config config;
    config.batch_size = 2;
    config.shuffle = false;
    
    data_loader loader(dataset, config);
    
    TEST_ASSERT(loader.num_batches() == 2, "批次数量不正确");
    
    auto batch = loader.next();
    TEST_ASSERT(batch.size() == 2, "批次大小不正确");
    
    return {test_name, true, "通过", 0};
}

// ========== 指标测试 ==========

test_result test_classification_metrics() {
    std::string test_name = "分类指标";
    
    std::vector<int> predictions = {1, 0, 1, 1, 0};
    std::vector<int> targets = {1, 0, 0, 1, 0};
    
    float acc = classification_metrics::accuracy(predictions, targets);
    TEST_ASSERT_NEAR(acc, 0.8f, 0.01f, "准确率计算错误");
    
    float prec = classification_metrics::precision(predictions, targets);
    TEST_ASSERT(prec >= 0 && prec <= 1, "精确率范围错误");
    
    float rec = classification_metrics::recall(predictions, targets);
    TEST_ASSERT(rec >= 0 && rec <= 1, "召回率范围错误");
    
    float f1 = classification_metrics::f1_score(predictions, targets);
    TEST_ASSERT(f1 >= 0 && f1 <= 1, "F1分数范围错误");
    
    return {test_name, true, "通过", 0};
}

test_result test_regression_metrics() {
    std::string test_name = "回归指标";
    
    std::vector<std::vector<float>> predictions = {{1.0f, 2.0f}, {3.0f, 4.0f}};
    std::vector<std::vector<float>> targets = {{1.1f, 2.1f}, {2.9f, 4.1f}};
    
    float mse = regression_metrics::mse(predictions, targets);
    TEST_ASSERT(mse >= 0, "MSE为负");
    
    float rmse = regression_metrics::rmse(predictions, targets);
    TEST_ASSERT_NEAR(rmse, std::sqrt(mse), 0.001f, "RMSE计算错误");
    
    float mae = regression_metrics::mae(predictions, targets);
    TEST_ASSERT(mae >= 0, "MAE为负");
    
    return {test_name, true, "通过", 0};
}

// ========== 运行所有测试 ==========

inline void run_all_tests() {
    test_suite suite;
    
    print(MES::_inf, "=== 网络模块单元测试 ===\n");
    
    // 网络构建测试
    print(MES::_inf, "运行网络构建测试...");
    suite.add_result(test_network_creation());
    suite.add_result(test_mlp_factory());
    suite.add_result(test_network_builder());
    
    // 推理测试
    print(MES::_inf, "运行推理测试...");
    suite.add_result(test_single_inference());
    suite.add_result(test_batch_inference());
    suite.add_result(test_inference_with_config());
    
    // 训练测试
    print(MES::_inf, "运行训练测试...");
    suite.add_result(test_simple_training());
    suite.add_result(test_training_with_config());
    
    // 评估测试
    print(MES::_inf, "运行评估测试...");
    suite.add_result(test_evaluate());
    
    // 持久化测试
    print(MES::_inf, "运行持久化测试...");
    suite.add_result(test_model_save_load());
    
    // 数据加载器测试
    print(MES::_inf, "运行数据加载器测试...");
    suite.add_result(test_data_loader());
    
    // 指标测试
    print(MES::_inf, "运行指标测试...");
    suite.add_result(test_classification_metrics());
    suite.add_result(test_regression_metrics());
    
    // 打印汇总
    suite.print_summary();
}

} // namespace test
} // namespace api
} // namespace network
} // namespace AI
