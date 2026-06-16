# 07 — 统一 API 层

> PyTorch/Keras 风格链式接口、`network`/`trainer`/`inference`/`data_loader`/`metrics`

## API 入口

**头文件**: `api/api.h`
**命名空间**: `AI::network::api`

```cpp
namespace api {
    std::string get_api_version();    // "1.0.0"
    std::string get_api_info();       // 完整 API 信息
    void initialize();                // 初始化 API
}
```

---

## 网络构建

### `network_base` — 网络抽象基类

```cpp
class network_base {
public:
    enum class network_type { NATIVE, BLACKBOX, HYBRID };

    virtual std::string name() const = 0;
    virtual network_type type() const = 0;
    virtual std::vector<float> forward(const std::vector<float>& input, int batch_size) = 0;
    virtual void backward(const std::vector<float>& loss_grad, int batch_size) = 0;
    virtual void update_weights(float learning_rate) = 0;
    virtual int get_total_params() const = 0;
    virtual void print_structure() const = 0;
    virtual bool save_model(const std::string& filename) const = 0;
    virtual bool load_model(const std::string& filename) = 0;
};
```

### `network` — 链式网络构建器

```cpp
class network : public network_base {
public:
    enum class activate_type {
        _RELU, _SIGMOID, _TANH, _LEAKY_RELU, _LINEAR
    };
    enum class optimizer_type {
        _SGD, _MOMENTUM, _ADAM, _ADAMW
    };

    // 链式 API
    network& add_dense(int in_size, int out_size,
                       activate_type act = activate_type::_RELU,
                       bool use_bias = true);
    network& activate(activate_type type);
    network& optimizer(optimizer_type type, float lr = 0.001f);

    // 训练
    std::vector<float> forward(const std::vector<float>& input, int batch_size) override;
    void backward(const std::vector<float>& loss_grad, int batch_size) override;
    void update_weights(float learning_rate) override;

    // 信息
    int get_total_params() const override;
    void print_structure() const override;

    // 序列化
    bool save_model(const std::string& filename) const override;
    bool load_model(const std::string& filename) override;
};
```

### `native_network` — 原生网络适配器

```cpp
class native_network : public network_base {
public:
    native_network();
    native_network(std::unique_ptr<models::ann_network> net);

    network_type type() const override;  // NATIVE
    models::ann_network& get_underlying();
    // ... 其他接口同 network_base
};
```

**使用示例**:

```cpp
// 链式构建
api::network net;
net.add_dense(784, 256, api::network::activate_type::_RELU)
   .add_dense(256, 128, api::network::activate_type::_RELU)
   .add_dense(128, 10, api::network::activate_type::_SIGMOID)
   .optimizer(api::network::optimizer_type::_ADAM, 0.001f);

// 信息
net.print_structure();
std::cout << "总参数: " << net.get_total_params() << std::endl;

// 序列化
net.save_model("model.json");
net.load_model("model.json");
```

---

## 训练器

**头文件**: `api/trainer.h`
**命名空间**: `AI::network::api`

```cpp
class trainer {
public:
    struct train_result {
        std::vector<float> loss_history;    // 每 epoch 损失
        float final_loss;                   // 最终损失
        int epochs_trained;                 // 训练 epoch 数
    };

    trainer(network_base& net);

    // 训练
    train_result fit(const std::vector<std::vector<float>>& train_data,
                     const std::vector<std::vector<float>>& labels,
                     int epochs, int batch_size = 32, float lr = 0.001f);

    // 评估
    float evaluate(const std::vector<std::vector<float>>& test_data,
                   const std::vector<std::vector<float>>& labels);

    // 配置
    void set_loss_function(const std::string& name);
    void set_optimizer(const std::string& name, float lr);
};
```

**支持的损失函数**:

| 名称 | 说明 |
|------|------|
| `"mse"` | 均方误差（回归） |
| `"cross_entropy"` | 交叉熵（分类） |
| `"binary_cross_entropy"` | 二元交叉熵（二分类） |

**使用示例**:

```cpp
api::network net;
net.add_dense(784, 128, api::network::activate_type::_RELU)
   .add_dense(128, 10, api::network::activate_type::_SIGMOID);

api::trainer trainer(net);
trainer.set_loss_function("cross_entropy");

auto result = trainer.fit(train_data, labels, 100, 32, 0.001f);

std::cout << "训练完成: " << result.epochs_trained << " epochs" << std::endl;
std::cout << "最终损失: " << result.final_loss << std::endl;

// 绘制损失曲线
for (float loss : result.loss_history) {
    std::cout << loss << " ";
}
```

---

## 推理器

**头文件**: `api/inference.h`
**命名空间**: `AI::network::api`

```cpp
class inference {
public:
    inference(network_base& net);

    std::vector<float> predict(const std::vector<float>& input);
    std::vector<std::vector<float>> predict_batch(
        const std::vector<std::vector<float>>& inputs);
    int argmax(const std::vector<float>& output);  // 分类：取最大值索引
};
```

**使用示例**:

```cpp
api::inference engine(net);

// 单样本预测
auto output = engine.predict(test_input);
int predicted_class = engine.argmax(output);

// 批量预测
auto outputs = engine.predict_batch(test_batch);
for (auto& out : outputs) {
    int cls = engine.argmax(out);
    std::cout << "预测类别: " << cls << std::endl;
}
```

---

## 数据加载器

**头文件**: `api/data_loader.h`
**命名空间**: `AI::network::api`

```cpp
class data_loader {
public:
    struct batch_info {
        std::vector<std::vector<float>> inputs;
        std::vector<std::vector<float>> labels;
        size_t batch_index;
        bool is_last;
    };

    data_loader(const std::vector<std::vector<float>>& data,
                const std::vector<std::vector<float>>& labels,
                int batch_size, bool shuffle = true);

    bool has_next();
    batch_info next();
    void reset();  // 新 epoch

    size_t total_batches() const;
    size_t total_samples() const;
};
```

**使用示例**:

```cpp
api::data_loader loader(train_data, labels, 32, true);  // batch_size=32, 随机打乱

for (int epoch = 0; epoch < 100; epoch++) {
    loader.reset();  // 新 epoch 重新打乱
    while (loader.has_next()) {
        auto batch = loader.next();
        // 训练一个 batch
        net.forward(flatten(batch.inputs), batch_size);
        // ... 反向传播 ...
    }
}
```

---

## 模型序列化

**头文件**: `api/model_io.h`
**命名空间**: `AI::network::api`

```cpp
bool save_network(const network_base& net, const std::string& filename);
bool load_network(network_base& net, const std::string& filename);
```

**使用示例**:

```cpp
// 保存
api::save_network(net, "mnist_model.json");

// 加载
api::network loaded_net;
api::load_network(loaded_net, "mnist_model.json");
```

---

## 评估指标

**头文件**: `api/metrics.h`
**命名空间**: `AI::network::api`

| 函数 | 签名 | 说明 |
|------|------|------|
| `accuracy` | `float accuracy(pred, target)` | 分类准确率 |
| `mse` | `float mean_squared_error(pred, target)` | 均方误差 |
| `mae` | `float mean_absolute_error(pred, target)` | 平均绝对误差 |
| `precision` | `float precision(pred, target, class_id)` | 精确率 |
| `recall` | `float recall(pred, target, class_id)` | 召回率 |
| `f1_score` | `float f1_score(pred, target, class_id)` | F1 分数 |

**使用示例**:

```cpp
// 分类评估
auto predictions = engine.predict_batch(test_data);
float acc = api::accuracy(predictions, test_labels);
float prec = api::precision(predictions, test_labels, 0);  // 类别 0 的精确率
float rec = api::recall(predictions, test_labels, 0);
float f1 = api::f1_score(predictions, test_labels, 0);

// 回归评估
float mse_val = api::mean_squared_error(preds, targets);
float mae_val = api::mean_absolute_error(preds, targets);
```

---

## 完整训练示例

```cpp
#include "AI/network/network.h"

using namespace AI::network;

int main() {
    // 初始化 API
    api::initialize();

    // 构建网络
    api::network net;
    net.add_dense(784, 256, api::network::activate_type::_RELU)
       .add_dense(256, 128, api::network::activate_type::_RELU)
       .add_dense(128, 10, api::network::activate_type::_SIGMOID)
       .optimizer(api::network::optimizer_type::_ADAM, 0.001f);

    // 加载数据（假设已准备）
    auto [train_data, train_labels] = load_mnist_train();
    auto [test_data, test_labels] = load_mnist_test();

    // 训练
    api::trainer trainer(net);
    trainer.set_loss_function("cross_entropy");
    auto result = trainer.fit(train_data, train_labels, 10, 32, 0.001f);

    // 评估
    api::inference engine(net);
    float accuracy = api::accuracy(
        engine.predict_batch(test_data), test_labels);
    std::cout << "测试准确率: " << accuracy * 100 << "%" << std::endl;

    // 保存模型
    api::save_network(net, "mnist_model.json");

    return 0;
}
```
