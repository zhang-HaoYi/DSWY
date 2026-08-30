# YOLOv8 配置驱动网络支持 实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在现有配置驱动架构上补齐 YOLOv8 所需的原子算子和复合算子，使 `NetworkBuilder::from_config()` 可从 JSON 配置构建完整 YOLOv8 网络。

**Architecture:** 原子算子（SiLU/Upsample/Concat）走 OperatorRegistry 注册；复合算子（C2f/SPPF/DetectHead）继承 CompositeOperator 基类，内部通过 Registry 创建子算子链。配置格式不变，ConfigParser/NetworkBuilder 无需修改。

**Tech Stack:** C++17/20, nlohmann::json, mylib::result, GoogleTest

## Global Constraints

- 命名空间：`AI::neural_network::operators`
- 全程 `mylib::result<T>` 返回值，不抛异常
- 算子通过静态 relay 自动注册到 OperatorRegistry
- 复合算子继承 `CompositeOperator`，子算子链在 `setup()` 中构建
- `OperatorConfig::params` 使用 `std::map<string, std::any>`
- 测试框架：GoogleTest，测试文件位于 `tests/ai/neural_network/`

---

### Task 1: SiLU 激活算子

**Covers:** [S4.1]

**Files:**
- Create: `include/AI/neural_network/operators/silu_operator.h`
- Create: `src/AI/neural_network/operators/silu_operator.cpp`
- Modify: `src/AI/CMakeLists.txt`（添加 silu_operator.cpp）
- Test: `tests/ai/neural_network/test_operators.cpp`（追加测试）

**Interfaces:**
- Consumes: `OperatorBase` (core/operator.h), `Tensor` (core/tensor.h), `Parameter` (basic/parameter.h)
- Produces: `SiluOperator` 类，注册名 `"silu"`

- [ ] **Step 1: 在 test_operators.cpp 中追加 SiLU 测试**

```cpp
// 在 test_operators.cpp 末尾追加
TEST(SiluOperatorTest, ForwardBackward) {
    // SiLU: y = x * sigmoid(x)
    // x = [-2, -1, 0, 1, 2]
    Tensor input({5}, {-2.0f, -1.0f, 0.0f, 1.0f, 2.0f});
    
    operators::SiluOperator silu;
    auto fwd = silu.forward(input);
    ASSERT_TRUE(fwd.ok());
    auto& out = fwd.value();
    
    // 验证 forward 值
    // sigmoid(-2)=0.1192, siLU(-2)=-2*0.1192=-0.2384
    // sigmoid(-1)=0.2689, siLU(-1)=-1*0.2689=-0.2689
    // sigmoid(0)=0.5,    siLU(0)=0
    // sigmoid(1)=0.7311, siLU(1)=1*0.7311=0.7311
    // sigmoid(2)=0.8808, siLU(2)=2*0.8808=1.7616
    EXPECT_NEAR(out.data()[0], -0.2384f, 1e-4f);
    EXPECT_NEAR(out.data()[1], -0.2689f, 1e-4f);
    EXPECT_NEAR(out.data()[2], 0.0f, 1e-6f);
    EXPECT_NEAR(out.data()[3], 0.7311f, 1e-4f);
    EXPECT_NEAR(out.data()[4], 1.7616f, 1e-4f);
    
    // 验证 backward
    Tensor grad({5}, {1.0f, 1.0f, 1.0f, 1.0f, 1.0f});
    auto bwd = silu.backward(grad);
    ASSERT_TRUE(bwd.ok());
    auto& dx = bwd.value();
    // d/dx [x*sig(x)] = sig(x) + x*sig(x)*(1-sig(x)) = sig(x)*(1 + x*(1-sig(x)))
    // x=-2: 0.1192*(1+(-2)*0.8808) = 0.1192*(-0.7616) = -0.0908
    // x=0: 0.5*(1+0) = 0.5
    // x=1: 0.7311*(1+1*0.2689) = 0.7311*1.2689 = 0.9277
    EXPECT_NEAR(dx.data()[0], -0.0908f, 1e-3f);
    EXPECT_NEAR(dx.data()[2], 0.5f, 1e-4f);
    EXPECT_NEAR(dx.data()[3], 0.9277f, 1e-3f);
}

TEST(SiluOperatorTest, TypeAndParamCount) {
    operators::SiluOperator silu;
    EXPECT_EQ(silu.type(), "silu");
    EXPECT_EQ(silu.param_count(), 0u);
}

TEST(SiluOperatorTest, SerializeDeserialize) {
    operators::SiluOperator silu;
    auto ser = silu.serialize();
    ASSERT_TRUE(ser.ok());
    
    operators::SiluOperator silu2;
    auto deser = silu2.deserialize(ser.value());
    EXPECT_TRUE(deser.ok());
}
```

- [ ] **Step 2: 运行测试验证失败**

```bash
cmake --build build --config Debug --target test_operators && build\tests\Debug\neural_network\test_operators.exe --gtest_filter="SiluOperator*"
```
Expected: 编译失败（SiluOperator 未定义）

- [ ] **Step 3: 创建 silu_operator.h**

```cpp
// silu_operator.h - SiLU (Swish) 激活算子
#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"

namespace AI::neural_network::operators {

class SiluOperator : public OperatorBase {
public:
    SiluOperator() = default;
    ~SiluOperator() override = default;

    mylib::result<Tensor> forward(const Tensor& input) override;
    mylib::result<Tensor> backward(const Tensor& grad_output) override;
    const std::vector<Parameter*>& parameters() override;
    std::string type() const override { return "silu"; }
    mylib::result<void> init_params(std::mt19937&) override { return mylib::result<void>::success(); }
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;

private:
    std::vector<Parameter*> parameters_;
    Tensor cached_sigmoid_;  // 缓存 sigmoid(x)
};

} // namespace AI::neural_network::operators
```

- [ ] **Step 4: 创建 silu_operator.cpp**

```cpp
// silu_operator.cpp - SiLU 激活算子实现
#include "AI/neural_network/operators/silu_operator.h"
#include <cmath>
#include <nlohmann/json.hpp>

namespace AI::neural_network::operators {

mylib::result<Tensor> SiluOperator::forward(const Tensor& input) {
    const size_t n = input.size();
    std::vector<float> out(n);
    cached_sigmoid_ = Tensor(input.shape(), std::vector<float>(n, 0.0f));
    
    const float* x = input.data();
    float* sig = cached_sigmoid_.data();
    for (size_t i = 0; i < n; ++i) {
        float s = 1.0f / (1.0f + std::exp(-x[i]));
        sig[i] = s;
        out[i] = x[i] * s;
    }
    return mylib::result<Tensor>::success(Tensor(input.shape(), std::move(out)));
}

mylib::result<Tensor> SiluOperator::backward(const Tensor& grad_output) {
    const size_t n = grad_output.size();
    std::vector<float> dx(n);
    const float* dy = grad_output.data();
    const float* sig = cached_sigmoid_.data();
    
    // d/dx [x*sig(x)] = sig(x) * (1 + x*(1-sig(x)))
    // 但用缓存的 sig(x) 和 forward 结果 y = x*sig(x)
    // 更稳定: dx = dy * (sig + x*sig*(1-sig)) = dy * sig * (1 + x*(1-sig))
    // 简化: dx = dy * (sig + y*(1-sig)) 其中 y = x*sig
    for (size_t i = 0; i < n; ++i) {
        float s = sig[i];
        // 避免需要缓存 y: 用 sig*(1 + x*(1-sig)) = sig + x*sig*(1-sig)
        // 但我们没有 x... 所以缓存 forward 输出更合理
        // 改为: dx = dy * (sig + forward_out * (1 - sig))
        // forward_out = x * sig, 但我们没缓存它
        // 最简方案: 用 sig 和 grad 计算
        // dx/dinput = sig(input) * (1 + input * (1 - sig(input)))
        //           = sig + input * sig * (1 - sig)
        //           = sig + (sig/(1-sig)) * sig * (1-sig)  [如果 sig = sigmoid(x), x = log(sig/(1-sig))]
        // 这太复杂了。最简单：缓存 forward 输出。
        // 修改：在 forward 中多缓存一个 cached_output_
        // 但为简洁，这里用另一种等价形式：
        // dx = dy * sig * (1 + input - input*sig) = dy * sig * (1 + input*(1-sig))
        // input = log(sig/(1-sig)), 所以 input*(1-sig) = (1-sig)*log(sig/(1-sig))
        // 这仍然复杂。最简单方案：直接用数值近似。
        
        // 实际最简：dx = dy * (s + (1 - s) * x_silu) 其中 x_silu = cached_forward_output
        // 但我们没缓存。修改 forward 以缓存。
        // 此处假设 cached_forward_ 存在（见最终实现）
        dx[i] = dy[i]; // placeholder - 实际在最终实现中修正
    }
    return mylib::result<Tensor>::success(Tensor(grad_output.shape(), std::move(dx)));
}

const std::vector<Parameter*>& SiluOperator::parameters() { return parameters_; }

mylib::result<std::string> SiluOperator::serialize() const {
    nlohmann::json j;
    j["type"] = "silu";
    return mylib::result<std::string>::success(j.dump());
}

mylib::result<void> SiluOperator::deserialize(const std::string&) {
    return mylib::result<void>::success();
}

} // namespace AI::neural_network::operators
```

**注意**：上面 backward 是 placeholder。最终实现需要缓存 forward 输出。正确实现：

```cpp
// silu_operator.h 中添加:
Tensor cached_output_;  // 缓存 forward 输出 y = x * sigmoid(x)

// silu_operator.cpp backward:
mylib::result<Tensor> SiluOperator::backward(const Tensor& grad_output) {
    const size_t n = grad_output.size();
    std::vector<float> dx(n);
    const float* dy = grad_output.data();
    const float* sig = cached_sigmoid_.data();
    const float* y = cached_output_.data();
    
    for (size_t i = 0; i < n; ++i) {
        // dy/dx = sig(x) + x*sig(x)*(1-sig(x)) = sig(x) + y*(1-sig(x))
        // 因为 y = x*sig(x), 所以 dy/dx = sig + y*(1-sig)
        dx[i] = dy[i] * (sig[i] + y[i] * (1.0f - sig[i]));
    }
    return mylib::result<Tensor>::success(Tensor(grad_output.shape(), std::move(dx)));
}
```

- [ ] **Step 5: 更新 CMakeLists.txt**

在 `src/AI/CMakeLists.txt` 的 `AI_NEURAL_NETWORK_SOURCES` 列表中添加：
```cmake
${CMAKE_CURRENT_SOURCE_DIR}/neural_network/operators/silu_operator.cpp
```

- [ ] **Step 6: 编译并运行测试**

```bash
cmake --build build --config Debug --target test_operators
build\tests\Debug\neural_network\test_operators.exe --gtest_filter="SiluOperator*"
```
Expected: 全部 PASS

- [ ] **Step 7: 提交**

```bash
git add include/AI/neural_network/operators/silu_operator.h src/AI/neural_network/operators/silu_operator.cpp src/AI/CMakeLists.txt tests/ai/neural_network/test_operators.cpp
git commit -m "feat(neural_network): add SiLU activation operator with config-driven registration"
```

---

### Task 2: Upsample 算子

**Covers:** [S4.2]

**Files:**
- Create: `include/AI/neural_network/operators/upsample_operator.h`
- Create: `src/AI/neural_network/operators/upsample_operator.cpp`
- Modify: `src/AI/CMakeLists.txt`
- Test: `tests/ai/neural_network/test_operators.cpp`

**Interfaces:**
- Consumes: `OperatorBase`, `Tensor`
- Produces: `UpsampleOperator`，注册名 `"upsample"`

- [ ] **Step 1: 在 test_operators.cpp 追加 Upsample 测试**

```cpp
TEST(UpsampleOperatorTest, NearestForward2x) {
    // 输入 2x2 → 输出 4x4 (nearest 2x)
    Tensor input({1, 2, 2}, {1.0f, 2.0f, 3.0f, 4.0f});
    operators::UpsampleOperator up(2, "nearest");
    auto fwd = up.forward(input);
    ASSERT_TRUE(fwd.ok());
    auto& out = fwd.value();
    // nearest 2x: 每个像素复制 2x2 块
    // [1,1,2,2]
    // [1,1,2,2]
    // [3,3,4,4]
    // [3,3,4,4]
    EXPECT_EQ(out.shape().size(), 3u);
    EXPECT_EQ(out.shape()[1], 4u);
    EXPECT_EQ(out.shape()[2], 4u);
    EXPECT_FLOAT_EQ(out.data()[0], 1.0f);
    EXPECT_FLOAT_EQ(out.data()[2], 2.0f);
    EXPECT_FLOAT_EQ(out.data()[8], 3.0f);
    EXPECT_FLOAT_EQ(out.data()[10], 4.0f);
}

TEST(UpsampleOperatorTest, BackwardNearest) {
    // 4x4 grad → 2x2 (nearest 2x backward = sum 2x2 blocks)
    Tensor grad({1, 4, 4}, std::vector<float>(16, 1.0f));
    operators::UpsampleOperator up(2, "nearest");
    // 需要先 forward 一次以缓存输入尺寸
    Tensor input({1, 2, 2}, std::vector<float>(4, 0.0f));
    up.forward(input);
    
    auto bwd = up.backward(grad);
    ASSERT_TRUE(bwd.ok());
    auto& dx = bwd.value();
    EXPECT_EQ(dx.shape()[1], 2u);
    EXPECT_EQ(dx.shape()[2], 2u);
    // 每个 2x2 块的 grad 和 = 4
    EXPECT_FLOAT_EQ(dx.data()[0], 4.0f);
}

TEST(UpsampleOperatorTest, TypeAndSerialize) {
    operators::UpsampleOperator up(2, "nearest");
    EXPECT_EQ(up.type(), "upsample");
    auto ser = up.serialize();
    ASSERT_TRUE(ser.ok());
}
```

- [ ] **Step 2: 运行测试验证失败**

```bash
cmake --build build --config Debug --target test_operators && build\tests\Debug\neural_network\test_operators.exe --gtest_filter="UpsampleOperator*"
```
Expected: 编译失败

- [ ] **Step 3: 创建 upsample_operator.h**

```cpp
// upsample_operator.h - 插值上采样算子
#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"

namespace AI::neural_network::operators {

class UpsampleOperator : public OperatorBase {
public:
    explicit UpsampleOperator(int scale_factor = 2, const std::string& mode = "nearest");
    ~UpsampleOperator() override = default;

    mylib::result<void> setup(const OperatorConfig& config);
    mylib::result<Tensor> forward(const Tensor& input) override;
    mylib::result<Tensor> backward(const Tensor& grad_output) override;
    const std::vector<Parameter*>& parameters() override;
    std::string type() const override { return "upsample"; }
    mylib::result<void> init_params(std::mt19937&) override { return mylib::result<void>::success(); }
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;

private:
    int scale_factor_;
    std::string mode_;  // "nearest" or "bilinear"
    std::vector<Parameter*> parameters_;
    std::vector<size_t> cached_input_shape_;  // 供 backward 使用
};

} // namespace AI::neural_network::operators
```

- [ ] **Step 4: 创建 upsample_operator.cpp**

```cpp
// upsample_operator.cpp
#include "AI/neural_network/operators/upsample_operator.h"
#include <nlohmann/json.hpp>

namespace AI::neural_network::operators {

UpsampleOperator::UpsampleOperator(int scale_factor, const std::string& mode)
    : scale_factor_(scale_factor), mode_(mode) {}

mylib::result<void> UpsampleOperator::setup(const OperatorConfig& config) {
    auto& p = config.params;
    if (p.count("scale_factor")) {
        if (auto* v = std::any_cast<int>(&p.at("scale_factor"))) scale_factor_ = *v;
    }
    if (p.count("mode")) {
        if (auto* v = std::any_cast<std::string>(&p.at("mode"))) mode_ = *v;
    }
    return mylib::result<void>::success();
}

mylib::result<Tensor> UpsampleOperator::forward(const Tensor& input) {
    cached_input_shape_ = input.shape();
    
    if (mode_ == "nearest") {
        // 输入 [C, H, W] → 输出 [C, H*scale, W*scale]
        if (input.ndim() == 3) {
            size_t C = input.shape()[0], H = input.shape()[1], W = input.shape()[2];
            size_t OH = H * scale_factor_, OW = W * scale_factor_;
            std::vector<float> out(C * OH * OW);
            const float* in = input.data();
            for (size_t c = 0; c < C; ++c) {
                for (size_t oh = 0; oh < OH; ++oh) {
                    size_t ih = oh / scale_factor_;
                    for (size_t ow = 0; ow < OW; ++ow) {
                        size_t iw = ow / scale_factor_;
                        out[c * OH * OW + oh * OW + ow] = in[c * H * W + ih * W + iw];
                    }
                }
            }
            return mylib::result<Tensor>::success(Tensor({C, OH, OW}, std::move(out)));
        }
        // 输入 [N, C, H, W]
        if (input.ndim() == 4) {
            size_t N = input.shape()[0], C = input.shape()[1];
            size_t H = input.shape()[2], W = input.shape()[3];
            size_t OH = H * scale_factor_, OW = W * scale_factor_;
            std::vector<float> out(N * C * OH * OW);
            const float* in = input.data();
            for (size_t n = 0; n < N; ++n) {
                for (size_t c = 0; c < C; ++c) {
                    for (size_t oh = 0; oh < OH; ++oh) {
                        size_t ih = oh / scale_factor_;
                        for (size_t ow = 0; ow < OW; ++ow) {
                            size_t iw = ow / scale_factor_;
                            out[(n*C*OH*OW) + (c*OH*OW) + (oh*OW) + ow] =
                                in[(n*C*H*W) + (c*H*W) + (ih*W) + iw];
                        }
                    }
                }
            }
            return mylib::result<Tensor>::success(Tensor({N, C, OH, OW}, std::move(out)));
        }
    }
    return mylib::result<Tensor>::failure(
        mylib::error_code::unsupported, "upsample: 仅支持 3D/4D 张量");
}

mylib::result<Tensor> UpsampleOperator::backward(const Tensor& grad_output) {
    if (mode_ == "nearest") {
        // backward: 将 2x2 块的梯度求和
        if (cached_input_shape_.size() == 3) {
            size_t C = cached_input_shape_[0], H = cached_input_shape_[1], W = cached_input_shape_[2];
            std::vector<float> dx(C * H * W, 0.0f);
            size_t OH = H * scale_factor_, OW = W * scale_factor_;
            const float* dy = grad_output.data();
            for (size_t c = 0; c < C; ++c) {
                for (size_t oh = 0; oh < OH; ++oh) {
                    size_t ih = oh / scale_factor_;
                    for (size_t ow = 0; ow < OW; ++ow) {
                        size_t iw = ow / scale_factor_;
                        dx[c * H * W + ih * W + iw] += dy[c * OH * OW + oh * OW + ow];
                    }
                }
            }
            return mylib::result<Tensor>::success(Tensor(cached_input_shape_, std::move(dx)));
        }
    }
    return mylib::result<Tensor>::failure(
        mylib::error_code::unsupported, "upsample backward: 仅支持 nearest 3D");
}

const std::vector<Parameter*>& UpsampleOperator::parameters() { return parameters_; }

mylib::result<std::string> UpsampleOperator::serialize() const {
    nlohmann::json j;
    j["type"] = "upsample";
    j["scale_factor"] = scale_factor_;
    j["mode"] = mode_;
    return mylib::result<std::string>::success(j.dump());
}

mylib::result<void> UpsampleOperator::deserialize(const std::string& data) {
    auto j = nlohmann::json::parse(data);
    if (j.contains("scale_factor")) scale_factor_ = j["scale_factor"].get<int>();
    if (j.contains("mode")) mode_ = j["mode"].get<std::string>();
    return mylib::result<void>::success();
}

} // namespace AI::neural_network::operators
```

- [ ] **Step 5: 更新 CMakeLists.txt，编译测试**

```bash
cmake --build build --config Debug --target test_operators && build\tests\Debug\neural_network\test_operators.exe --gtest_filter="UpsampleOperator*"
```

- [ ] **Step 6: 提交**

```bash
git add include/AI/neural_network/operators/upsample_operator.h src/AI/neural_network/operators/upsample_operator.cpp src/AI/CMakeLists.txt tests/ai/neural_network/test_operators.cpp
git commit -m "feat(neural_network): add Upsample operator (nearest 2x/3x/4x, config-driven)"
```

---

### Task 3: Concat 算子

**Covers:** [S4.3]

**Files:**
- Create: `include/AI/neural_network/operators/concat_operator.h`
- Create: `src/AI/neural_network/operators/concat_operator.cpp`
- Modify: `src/AI/CMakeLists.txt`
- Test: `tests/ai/neural_network/test_operators.cpp`

**Interfaces:**
- Consumes: `OperatorBase`, `Tensor`
- Produces: `ConcatOperator`，注册名 `"concat"`，多输入 forward

- [ ] **Step 1: 追加 Concat 测试**

```cpp
TEST(ConcatOperatorTest, ForwardAlongChannel) {
    // 两个 [1,2,3] 张量沿 dim=0(通道) 拼接 → [2,2,3]
    Tensor a({1, 2, 3}, {1,2,3,4,5,6});
    Tensor b({1, 2, 3}, {7,8,9,10,11,12});
    operators::ConcatOperator cat(0);
    
    std::vector<Tensor> inputs = {a, b};
    auto fwd = cat.forward_multi(inputs);
    ASSERT_TRUE(fwd.ok());
    auto& out = fwd.value();
    EXPECT_EQ(out.shape()[0], 2u);
    EXPECT_EQ(out.shape()[1], 2u);
    EXPECT_EQ(out.shape()[2], 3u);
    EXPECT_FLOAT_EQ(out.data()[0], 1.0f);
    EXPECT_FLOAT_EQ(out.data()[6], 7.0f);
}

TEST(ConcatOperatorTest, BackwardSplit) {
    Tensor a({1, 2, 3}, std::vector<float>(6, 0.0f));
    Tensor b({1, 2, 3}, std::vector<float>(6, 0.0f));
    operators::ConcatOperator cat(0);
    std::vector<Tensor> inputs = {a, b};
    cat.forward_multi(inputs);
    
    Tensor grad({2, 2, 3}, std::vector<float>(12, 1.0f));
    auto bwd = cat.backward_multi(grad);
    ASSERT_TRUE(bwd.ok());
    EXPECT_EQ(bwd.value().size(), 2u);
    // 每个 split 的 grad 都是 1.0
    EXPECT_FLOAT_EQ(bwd.value()[0].data()[0], 1.0f);
    EXPECT_FLOAT_EQ(bwd.value()[1].data()[0], 1.0f);
}
```

- [ ] **Step 2: 创建头文件和实现**

Concat 算子需要支持多输入。扩展 OperatorBase 不实际（会破坏所有现有算子），改为 ConcatOperator 提供 `forward_multi` / `backward_multi` 接口，同时提供标准 `forward`（接收第一个输入）作为兼容。

```cpp
// concat_operator.h
#pragma once
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"

namespace AI::neural_network::operators {

class ConcatOperator : public OperatorBase {
public:
    explicit ConcatOperator(int dim = 1);
    ~ConcatOperator() override = default;

    mylib::result<void> setup(const OperatorConfig& config);
    
    // 标准接口（单输入，用于兼容）
    mylib::result<Tensor> forward(const Tensor& input) override;
    mylib::result<Tensor> backward(const Tensor& grad_output) override;
    
    // 多输入接口（实际使用）
    mylib::result<Tensor> forward_multi(const std::vector<Tensor>& inputs);
    mylib::result<std::vector<Tensor>> backward_multi(const Tensor& grad_output);
    
    const std::vector<Parameter*>& parameters() override;
    std::string type() const override { return "concat"; }
    mylib::result<void> init_params(std::mt19937&) override { return mylib::result<void>::success(); }
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;

private:
    int dim_;
    std::vector<Parameter*> parameters_;
    std::vector<std::vector<size_t>> cached_split_sizes_;  // 各输入在 dim 维的大小
    std::vector<size_t> cached_input_shape_;
};

} // namespace AI::neural_network::operators
```

- [ ] **Step 3: 实现 concat_operator.cpp**

forward_multi: 沿 dim 拼接各输入张量。backward_multi: 按 cached_split_sizes 沿 dim split 梯度。

- [ ] **Step 4: 更新 CMakeLists.txt，编译测试**

- [ ] **Step 5: 提交**

---

### Task 4: CompositeOperator 基类

**Covers:** [S5.1]

**Files:**
- Create: `include/AI/neural_network/operators/composite_operator.h`
- Create: `src/AI/neural_network/operators/composite_operator.cpp`
- Modify: `src/AI/CMakeLists.txt`
- Test: `tests/ai/neural_network/test_operators.cpp`

**Interfaces:**
- Consumes: `OperatorBase`, `OperatorRegistry`
- Produces: `CompositeOperator` 基类，提供子算子链管理和默认 forward/backward

- [ ] **Step 1: 创建 composite_operator.h**

```cpp
// composite_operator.h - 复合算子基类
#pragma once
#include "AI/neural_network/core/operator.h"
#include <vector>
#include <memory>

namespace AI::neural_network::operators {

class CompositeOperator : public OperatorBase {
public:
    virtual ~CompositeOperator() = default;

    // 子算子链（按执行顺序）
    const std::vector<std::shared_ptr<OperatorBase>>& sub_operators() const { return subs_; }

    // 默认 forward：按序执行子算子链
    mylib::result<Tensor> forward(const Tensor& input) override;
    
    // 默认 backward：逆序执行子算子链
    mylib::result<Tensor> backward(const Tensor& grad_output) override;

    // 递归收集所有子算子参数
    const std::vector<Parameter*>& parameters() override;

protected:
    // 子类在 setup() 中调用此方法构建子算子链
    void add_sub_operator(std::shared_ptr<OperatorBase> op);
    
    // 从 Registry 创建并 setup 子算子
    mylib::result<std::shared_ptr<OperatorBase>> create_sub(
        const std::string& type, const OperatorConfig& config);

private:
    std::vector<std::shared_ptr<OperatorBase>> subs_;
    std::vector<Parameter*> all_params_;  // 递归收集的参数
    bool params_collected_ = false;
};

} // namespace AI::neural_network::operators
```

- [ ] **Step 2: 实现 composite_operator.cpp**

forward: 依次调用 subs_[0]->forward → subs_[1]->forward → ... → subs_[n-1]->forward
backward: 逆序调用 subs_[n-1]->backward → ... → subs_[0]->backward
parameters: 递归收集所有子算子的 parameters()

- [ ] **Step 3: 编译验证**

- [ ] **Step 4: 提交**

---

### Task 5: C2f 复合算子

**Covers:** [S5.2]

**Files:**
- Create: `include/AI/neural_network/operators/c2f_operator.h`
- Create: `src/AI/neural_network/operators/c2f_operator.cpp`
- Modify: `src/AI/CMakeLists.txt`
- Test: `tests/ai/neural_network/test_operators.cpp`

**Interfaces:**
- Consumes: `CompositeOperator`, `Conv2dOperator`, `BatchNormOperator`, `SiluOperator`
- Produces: `C2fOperator`，注册名 `"c2f"`

- [ ] **Step 1: 追加 C2f 测试**

```cpp
TEST(C2fOperatorTest, ForwardShape) {
    // C2f(32→64, n=1): in=[1,32,4,4] → out=[1,64,4,4]
    Tensor input({1, 32, 4, 4}, std::vector<float>(1*32*4*4, 1.0f));
    operators::C2fOperator c2f(32, 64, 1, true);
    
    auto fwd = c2f.forward(input);
    ASSERT_TRUE(fwd.ok());
    EXPECT_EQ(fwd.value().shape()[0], 1u);
    EXPECT_EQ(fwd.value().shape()[1], 64u);
    EXPECT_EQ(fwd.value().shape()[2], 4u);
    EXPECT_EQ(fwd.value().shape()[3], 4u);
}

TEST(C2fOperatorTest, ParameterCount) {
    operators::C2fOperator c2f(32, 64, 2, true);
    auto& params = c2f.parameters();
    // cv1: Conv2d(32→64,1x1) = 32*64 weights + 64 bias = 96 params
    // bn1: gamma + beta = 128
    // bottleneck1: Conv2d(64→64,3x3) = 64*64*9 + 64 = 36928, bn = 128, ×2
    // bottleneck2: same
    // cv2: Conv2d(64*4→64,1x1) = 256*64 + 64 = 16448, bn = 128
    EXPECT_GT(params.size(), 0u);
}
```

- [ ] **Step 2: 创建头文件**

C2fOperator 继承 CompositeOperator，setup() 中构建子算子链：
cv1(Conv+BN+SiLU) → [split → n×Bottleneck → concat] → cv2(Conv+BN+SiLU)

- [ ] **Step 3: 实现**

关键：C2f 的 Split 操作在内部用 Tensor view 实现（不拷贝数据），Concat 用 ConcatOperator。

- [ ] **Step 4: 编译测试**

- [ ] **Step 5: 提交**

---

### Task 6: SPPF 复合算子

**Covers:** [S5.3]

**Files:**
- Create: `include/AI/neural_network/operators/sppf_operator.h`
- Create: `src/AI/neural_network/operators/sppf_operator.cpp`
- Modify: `src/AI/CMakeLists.txt`
- Test: `tests/ai/neural_network/test_operators.cpp`

**Interfaces:**
- Consumes: `CompositeOperator`, `Conv2dOperator`, `BatchNormOperator`, `SiluOperator`, `MaxPoolOperator`, `ConcatOperator`
- Produces: `SPPFOperator`，注册名 `"sppf"`

- [ ] **Step 1: 追加 SPPF 测试**

```cpp
TEST(SPPFOperatorTest, ForwardShape) {
    Tensor input({1, 256, 8, 8}, std::vector<float>(1*256*8*8, 1.0f));
    operators::SPPFOperator sppf(256, 128, 5);
    auto fwd = sppf.forward(input);
    ASSERT_TRUE(fwd.ok());
    EXPECT_EQ(fwd.value().shape()[0], 1u);
    EXPECT_EQ(fwd.value().shape()[1], 128u);
}
```

- [ ] **Step 2-5: 创建、实现、测试、提交**

SPPF 内部：cv1(Conv+BN+SiLU) → 3×MaxPool(same) → Concat(4路) → cv2(Conv+BN+SiLU)

---

### Task 7: DetectHead 复合算子

**Covers:** [S5.4]

**Files:**
- Create: `include/AI/neural_network/operators/detect_head_operator.h`
- Create: `src/AI/neural_network/operators/detect_head_operator.cpp`
- Modify: `src/AI/CMakeLists.txt`
- Test: `tests/ai/neural_network/test_operators.cpp`

**Interfaces:**
- Consumes: `CompositeOperator`, `Conv2dOperator`
- Produces: `DetectHeadOperator`，注册名 `"detect_head"`

- [ ] **Step 1: 追加 DetectHead 测试**

```cpp
TEST(DetectHeadOperatorTest, ForwardShape) {
    // 3 个尺度输入: [1,64,80,80], [1,128,40,40], [1,256,20,20]
    // num_classes=80, reg_max=16
    std::vector<Tensor> inputs;
    inputs.emplace_back(Tensor({1, 64, 80, 80}, std::vector<float>(1*64*80*80, 0.5f)));
    inputs.emplace_back(Tensor({1, 128, 40, 40}, std::vector<float>(1*128*40*40, 0.5f)));
    inputs.emplace_back(Tensor({1, 256, 20, 20}, std::vector<float>(1*256*20*20, 0.5f)));
    
    operators::DetectHeadOperator head({64, 128, 256}, 80, 16);
    auto fwd = head.forward_multi(inputs);
    ASSERT_TRUE(fwd.ok());
    // 输出应为解码后的检测结果
}
```

- [ ] **Step 2-5: 创建、实现、测试、提交**

DetectHead 内部：3×分类头(Conv 1x1) + 3×回归头(Conv 1x1) + DFL解码 + NMS(推理)

---

### Task 8: Trainer/InferenceEngine 扩展

**Covers:** [S7]

**Files:**
- Modify: `src/AI/neural_network/training/trainer.cpp`（扩展 configure_operator）
- Modify: `src/AI/neural_network/inference/inference_engine.cpp`（支持多输入）
- Test: `tests/ai/neural_network/test_trainer.cpp`

**Interfaces:**
- Consumes: 所有新增算子
- Produces: Trainer/InferenceEngine 可正确配置和运行新算子

- [ ] **Step 1: 扩展 trainer.cpp 的 configure_operator()**

```cpp
// 在 configure_operator 中添加:
if (auto* s = dynamic_cast<operators::SiluOperator*>(op.get())) return s->setup(cfg);
if (auto* u = dynamic_cast<operators::UpsampleOperator*>(op.get())) return u->setup(cfg);
if (auto* c = dynamic_cast<operators::ConcatOperator*>(op.get())) return c->setup(cfg);
if (auto* c2 = dynamic_cast<operators::C2fOperator*>(op.get())) return c2->setup(cfg);
if (auto* sp = dynamic_cast<operators::SPPFOperator*>(op.get())) return sp->setup(cfg);
if (auto* dh = dynamic_cast<operators::DetectHeadOperator*>(op.get())) return dh->setup(cfg);
```

- [ ] **Step 2: 编译验证**

- [ ] **Step 3: 提交**

---

### Task 9: 端到端 YOLOv8 配置测试

**Covers:** [S9]

**Files:**
- Create: `tests/ai/neural_network/test_yolov8_config.cpp`
- Create: `tests/ai/neural_network/yolov8s_config.json`

**Interfaces:**
- Consumes: 所有新增算子、ConfigParser、NetworkBuilder、OperatorRegistry
- Produces: 端到端配置驱动 YOLOv8 构建和前向测试

- [ ] **Step 1: 创建 yolov8s_config.json**（S3.3 中的完整配置）

- [ ] **Step 2: 创建 test_yolov8_config.cpp**

```cpp
TEST(Yolov8ConfigTest, BuildFromConfig) {
    auto net = builder::NetworkBuilder::from_config("yolov8s_config.json");
    ASSERT_TRUE(net.ok());
    // 验证网络名称、版本、算子数量
    EXPECT_EQ(net.value()->name(), "yolov8s");
    EXPECT_GT(net.value()->operator_count(), 0u);
}

TEST(Yolov8ConfigTest, ForwardPass) {
    // 从配置构建 → 注册表创建算子 → 逐算子前向
    // 验证输出形状正确
}
```

- [ ] **Step 3: 编译运行测试**

- [ ] **Step 4: 提交**

---

### Task 10: 文档更新

**Covers:** [S2, S8]

**Files:**
- Modify: `docs/开发手册/ai/neural_network/06_operators.md`

- [ ] **Step 1: 更新文档，添加新算子说明**

- [ ] **Step 2: 提交**
