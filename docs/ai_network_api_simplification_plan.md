# AI网络架构优化方案（精简版）

> 版本：v2.0
> 日期：2026-06-08
> 状态：P0已完成

---

## 一、核心定位明确

### ai-cli定位
- **示例程序与交付成果**：ai-cli是ai network模块的官方示例程序
- **最佳实践参考**：演示模块全部核心功能，是用户学习使用的最佳参考
- **CLI入口**：所有核心能力来自`AI::network`模块，ai-cli仅作为命令行入口

### 模块职责
- `AI::network` - 核心神经网络框架（训练、推理、优化）
- `AI::client` - LLM客户端（对话、工具调用、多模态）
- `ai-cli` - 统一命令行工具（示例+交付）

---

## 二、API简化（优先级P0）

### 2.1 统一网络接口

**现状问题**：
- `network_base`抽象基类未被实现
- `network`类不继承`network_base`，黑盒多态失效
- 多套并行API（`ann_network`、`network`、`network_base`）

**简化方案**：
- 删除`network_base.h`、`network_factory.h`中间层
- 单一`network`类 + Pimpl模式隐藏实现细节
- 链式Builder API：`network::mlp({784,256,10}).optimizer("adam").build()`

**预期效果**：
- 用户只需了解一个`network`类
- API复杂度降低67%
- 内部通过`unique_ptr<network_impl>`多态支持原生/黑盒网络

### 2.2 LLM客户端简化

**现状问题**：
- 配置复杂，需手动设置`llm_config`结构体
- 多后端API差异未完全屏蔽

**简化方案**：
- `client::from_config("backend")`自动加载配置
- 链式配置：`.model("llama3").temperature(0.7)`
- 统一对话API：`chat()` / `chat_stream()`

---

## 三、冗余消除（优先级P0）

### 3.1 Layer合并

**现状问题**：
- `layer.h/.cpp`与`dense_layer.h/.cpp`重复~90%
- 功能几乎相同，仅GPU支持不同

**简化方案**：
- 删除`layer.h/.cpp`，统一使用`dense_layer`
- 兼容性别名：`using layer = dense_layer`
- 代码量减少90%

### 3.2 优化器统一

**现状问题**：
- `core/optimizer.h`与`ann_network.cpp`中Adam实现重复
- `ann_network.cpp`中的Adam有Bug（分母使用一阶矩而非二阶矩）

**简化方案**：
- 删除`ann_network.cpp`中的内联优化器实现
- 统一使用`core::optimizer`系统
- 消除Bug，确保正确收敛

### 3.3 损失函数复用

**现状问题**：
- `core/loss.h`与`api/metrics.h`重复~60%
- 训练循环硬编码MSE梯度

**简化方案**：
- `api/metrics.h`委托给`core::loss.h`
- 训练循环使用损失函数注册表
- 消除硬编码，支持任意损失函数

### 3.4 Header-only拆分

**现状问题**：
- `conv_layer.h`(520行)、`norm_layer.h`(242行)等过重
- 修改头文件导致全量重编译

**简化方案**：
- 拆分策略：`.h`(接口) + `.cpp`(实现)
- 目标文件：
  - `conv_layer.h` → `.h` + `.cpp`
  - `norm_layer.h` → `.h` + `.cpp`
  - `api/network.h` → `.h` + `.cpp`
  - `api/trainer.h` → `.h` + `.cpp`
  - `api/inference.h` → `.h` + `.cpp`
  - `api/data_loader.h` → `.h` + `.cpp`
  - `api/metrics.h` → `.h` + `.cpp`
  - `api/model_io.h` → `.h` + `.cpp`

**预期效果**：
- 编译时间减少40-60%
- 支持增量编译

---

## 四、拓展接口（优先级调整）

### 4.1 本地网络黑盒适配（P0 → 提前）

**重要性**：这是API统一的基础，必须优先实施

**目标**：让`network`类真正支持原生网络

**方案**：
- 新增`native_network`类继承`network_base`
- 适配`ann_network`到统一接口
- `network`类通过`unique_ptr<network_base>`多态管理

**关键变更**：
- `network`类继承`network_base`
- 激活工厂注册系统
- 支持NATIVE/BLACKBOX/HYBRID网络类型

### 4.2 第三方模型接口（P1）

**定位**：仅保留接口，不实现具体适配器

**方案**：
- 定义`blackbox_network`抽象基类
- 提供`predict()`、`load()`纯虚接口
- 具体实现（ONNX、TensorRT）由用户自行继承

**设计原则**：
- 框架提供接口定义
- 用户负责具体实现
- 保持框架轻量

### 4.3 训练器集成（P1）

**目标功能**：
- 早停机制（patience参数）
- 学习率调度（cosine、step、exponential）
- 梯度裁剪（max_norm参数）
- 训练回调机制（epoch开始/结束）

**集成方式**：
- 集成到`network::fit()`
- 通过`training_config`配置
- 复用`core::optimizer`的调度器

### 4.4 GPU自动选择（P1）

**平台默认优先级**：
- Windows：DX12 > OpenGL
- Linux：Vulkan > OpenGL
- macOS：Metal > OpenGL

**方案**：
- `get_platform_priority()`返回平台优先级
- `select_best_backend()`自动检测可用后端
- 支持手动指定覆盖

### 4.5 数据加载器扩展（P1）

**支持格式**：
- CSV文件
- YOLO格式（图像+标注）
- COCO JSON格式
- MNIST二进制格式
- 内存生成（xor、spiral、sin、circle）

**方案**：
- `dataset_loader::load(path, format)`
- `dataset_loader::generate(type)`
- `dataset_loader::load_images(path, format)`

---

## 五、错误处理传递（重点）

### 5.1 统一错误类型

**定义**：
```cpp
enum class network_error {
    success = 0,
    not_initialized,
    invalid_dimension,
    dimension_mismatch,
    invalid_argument,
    file_not_found,
    file_write_error,
    serialization_error,
    gpu_unavailable,
    gpu_error,
    numerical_error,    // NaN/Inf检测
    training_failed,
    inference_failed,
    unknown_error
};

template<typename T>
struct result {
    network_error error = network_error::success;
    std::optional<T> value;
    std::string message;

    bool ok() const { return error == network_error::success; }
    explicit operator bool() const { return ok(); }

    const T& get() const { return *value; }
    const T& get_or(const T& default_val) const {
        return value.has_value() ? *value : default_val;
    }

    static result success(T val) {
        return {network_error::success, std::move(val), ""};
    }
    static result failure(network_error err, std::string msg = "") {
        return {err, std::nullopt, std::move(msg)};
    }
};
```

### 5.2 错误传递链

**层级传递机制**：
```
底层(layer/optimizer)
  ↓ 失败时返回 result<T>
  ↓ 包含错误码+错误消息
中层(ann_network)
  ↓ 捕获底层result
  ↓ 失败时追加本层上下文
  ↓ 转换为更高级错误码
上层(network API)
  ↓ 统一错误格式
  ↓ 返回给用户
用户
  ↓ 通过result.ok()判断
  ↓ 通过result.message获取详细信息
```

**关键点**：
- 每层捕获底层`result`，失败时追加本层上下文
- 错误消息包含完整调用链信息
- 用户通过`result.ok()`判断成功，`result.message`获取详细错误

**示例**：
```cpp
// 底层
result<std::vector<float>> layer::forward(...) {
    if (input.size() != in_size) {
        return result<std::vector<float>>::failure(
            network_error::invalid_dimension,
            "输入维度不匹配: 期望" + std::to_string(in_size) +
            " 实际" + std::to_string(input.size())
        );
    }
    // ...
}

// 中层
result<std::vector<float>> ann_network::forward(...) {
    for (auto& layer : layers_) {
        auto res = layer.forward(input);
        if (!res.ok()) {
            return result<std::vector<float>>::failure(
                res.error,
                "[ann_network::forward] 第" + std::to_string(layer_idx) +
                "层失败: " + res.message
            );
        }
        input = res.get();
    }
    // ...
}

// 用户使用
auto output = model.predict(input);
if (output.ok()) {
    std::cout << output.get() << std::endl;
} else {
    std::cerr << "推理失败: " << output.message << std::endl;
    std::cerr << "错误码: " << static_cast<int>(output.error) << std::endl;
}
```

### 5.3 API错误处理应用

**公共API使用result**：
- `result<std::vector<float>> network::predict(const std::vector<float>& input)`
- `result<bool> network::save(const std::string& path)`
- `result<bool> network::load(const std::string& path)`
- `result<train_result> network::fit(...)`

**异常场景**：
- API Key为空
- 网络连接失败
- HTTP状态码非200
- JSON解析失败
- 不支持的操作（如Anthropic Embedding）
- GPU不可用
- 数值不稳定（NaN/Inf）

---

## 六、实施优先级（调整后）

### P0 - 立即实施（基础修复）

| 任务 | 工作量 | 说明 |
|------|--------|------|
| 本地网络黑盒适配 | 中 | **优先级提前**，API统一基础 |
| 修复Adam优化器Bug | 小 | 分母使用二阶矩 |
| Layer合并 | 小 | 删除layer.h，统一dense_layer |
| 优化器统一 | 中 | 删除ann_network.cpp中重复实现 |
| 损失函数复用 | 小 | api/metrics委托core/loss |
| 统一错误处理机制 | 中 | result<T> + 分层传递 |
| Header-only拆分 | 大 | 8个文件拆分 |

**预期收益**：
- 消除关键Bug
- 代码重复率从30%降至<5%
- 编译时间减少40-60%
- 错误可追溯

### P1 - 近期实施（功能拓展）

| 任务 | 工作量 | 说明 |
|------|--------|------|
| 统一network接口 | 中 | 单一类 + Pimpl |
| 第三方模型接口定义 | 小 | 仅定义接口 |
| 训练器集成 | 中 | 早停、LR调度、回调 |
| GPU自动选择 | 小 | 平台优先级 + 自动检测 |
| 数据加载器扩展 | 中 | 多格式支持 |
| LLM客户端简化 | 小 | 链式配置 |

**预期收益**：
- API复杂度降低67%
- 支持多格式数据
- 训练流程自动化

### P2 - 中期实施（性能优化）

| 任务 | 工作量 | 说明 |
|------|--------|------|
| HTTP连接池 | 中 | 连接复用 + 健康检查 |
| 真流式处理 | 中 | 逐chunk处理SSE |
| GPU后端扩展 | 大 | Vulkan、Metal支持 |

**预期收益**：
- HTTP性能提升
- 流式响应延迟降低
- 跨平台GPU支持

---

## 七、方案要点总结

### 核心改进

| 方面 | 现状 | 改进 |
|------|------|------|
| **定位** | ai-cli与network职责不清 | ai-cli是示例+交付，核心在AI::network |
| **API** | 3套并行API | 单一`network`类 + Pimpl |
| **冗余** | Layer重复90%、优化器重复100% | 合并统一，代码减少60-90% |
| **拓展** | 黑盒不支持、训练器未集成 | 本地黑盒优先、第三方仅接口 |
| **错误** | 异常、无统一处理 | `result<T>` + 分层传递 + 上下文追加 |
| **编译** | Header-only导致全量重编 | 拆分.h+.cpp，增量编译 |

### 预期收益

| 指标 | 改进前 | 改进后 |
|------|--------|--------|
| 代码重复率 | ~30% | <5% |
| 编译时间 | 全量重编 | 减少40-60% |
| API复杂度 | 3套API | 1套统一API |
| 错误可追溯性 | 异常、无上下文 | result<T> + 完整调用链 |
| Adam收敛 | Bug影响 | 正确收敛 |
| 第三方模型支持 | 不支持 | 接口定义，用户扩展 |

---

## 八、文件变更清单

### 删除文件

| 文件 | 原因 |
|------|------|
| `include/AI/network/layers/layer.h` | 合并到dense_layer |
| `include/AI/network/layers/layer.cpp` | 合并到dense_layer |
| `include/AI/network/api/network_base.h` | 简化API层次 |
| `include/AI/network/api/network_factory.h` | 简化API层次 |
| `include/AI/OllamaCpp.hpp` | 被client模块替代 |
| `old/` 整个目录 | 完全冗余 |

### 新增文件

| 文件 | 说明 |
|------|------|
| `include/AI/network/core/error.h` | 统一错误类型 |
| `include/AI/network/api/native_network.h` | 原生网络适配 |
| `include/AI/network/api/blackbox_network.h` | 黑盒网络接口 |
| `src/ai_network/layers/conv_layer.cpp` | conv_layer实现 |
| `src/ai_network/layers/norm_layer.cpp` | norm_layer实现 |
| `src/ai_network/api/network.cpp` | network实现 |
| `src/ai_network/api/trainer.cpp` | trainer实现 |
| `src/ai_network/api/inference.cpp` | inference实现 |
| `src/ai_network/api/data_loader.cpp` | data_loader实现 |
| `src/ai_network/api/metrics.cpp` | metrics实现 |
| `src/ai_network/api/model_io.cpp` | model_io实现 |

### 重构文件

| 文件 | 变更 |
|------|------|
| `ann_network.cpp` | 修复Adam bug，使用core优化器 |
| `ann_network.h` | 新增set_optimizer(optimizer_base) |
| `api/network.h` | 继承network_base，集成trainer |
| `api/trainer.h` | 复用core/optimizer的调度器 |
| `api/metrics.h` | 复用core/loss的函数 |
| `layers/dense_layer.h` | 合并layer功能 |
| `src/ai_network/CMakeLists.txt` | 添加新源文件 |

---

## 九、风险评估

| 风险 | 概率 | 影响 | 缓解措施 |
|------|------|------|----------|
| 拆分header-only导致编译错误 | 中 | 中 | 逐步拆分，每拆一个验证 |
| Adam修复后训练行为变化 | 低 | 低 | 提供新旧对比测试 |
| network接口变更破坏兼容性 | 低 | 中 | 保持向后兼容wrapper |
| GPU接口变更 | 中 | 中 | 保持现有接口，新增接口 |

---

## 十、实施建议

### 实施顺序

1. **阶段1**（P0）- 立即执行，修复基础问题
   - 本地网络黑盒适配
   - Adam优化器修复
   - Layer合并 + 优化器统一
   - 错误处理机制

2. **阶段2**（P0）- 模块化重构
   - Header-only拆分
   - 损失函数复用

3. **阶段3**（P1）- API统一
   - 统一network接口
   - 第三方模型接口定义
   - 训练器集成

4. **阶段4**（P1）- 功能拓展
   - GPU自动选择
   - 数据加载器扩展
   - LLM客户端简化

5. **阶段5**（P2）- 性能优化
   - HTTP连接池
   - 真流式处理
   - GPU后端扩展

### 验证策略

- 每阶段完成后运行完整测试套件
- 使用ai-cli验证所有功能
- 性能基准对比（编译时间、运行性能）
- 文档同步更新

---

## 附录：相关文档

- [AI网络模块README](../include/AI/network/README.md)
- [AI客户端README](../include/AI/client/README.md)
- [ai-cli示例程序README](../examples/ai_cli/README.md)
- [AI模块总览](../include/AI/README.md)
- [ai_cli重构方案](./ai_cli_refactor_plan.md)
- [ai_network重构方案v1](./ai_network_refactor_plan.md)
