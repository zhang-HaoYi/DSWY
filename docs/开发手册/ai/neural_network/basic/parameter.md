# parameter

> 模块文件：声明 `include/AI/neural_network/basic/parameter.h`（header-only，全部实现内联在头文件中，无对应 `.cpp`）
> 职责：可训练参数容器 `Parameter`，持有权重张量与累计梯度，供算子、优化器共享。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[../core/tensor.md](../core/tensor.md)、[../core/operator.md](../core/operator.md)、[../training/optimizer.md](../training/optimizer.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. API 参考](#3-api-参考)
- [4. 行为详解](#4-行为详解)
- [5. 完整示例](#5-完整示例)
- [6. 常见问题](#6-常见问题)

## 1. 模块定位

算子把权重存在 `Parameter` 里，反向传播累加梯度，优化器读取权重与梯度做更新。参数还带版本号，供 GPU 权重驻留缓存判断是否需要重传。

| 与相邻模块的关系 | 说明 |
|---|---|
| [../core/tensor.md](../core/tensor.md) | 权重与梯度都存放在内部 `Tensor`（`value_`）里 |
| [../core/operator.md](../core/operator.md) | `OperatorBase::parameters()` 返回 `Parameter*` 列表 |
| [../training/optimizer.md](../training/optimizer.md) | 更新走 `dec_inplace`，每次更新递增版本号 |
| [../gpu/gpu_operator.md](../gpu/gpu_operator.md) | GPU 权重缓存按 `version()` 判脏 |

设计要点：

1. 梯度不是独立数组，直接复用 `Tensor::grad_`，与权重同长。
2. `dec_inplace` 每次调用递增版本号；绕过它改权重时要显式 `touch()`。
3. 无参数校验失败通道，全部操作按元素个数取最小值或原地赋值。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/basic/parameter.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| [../core/tensor.md](../core/tensor.md) | 本分支模块 | `Tensor` 权重载体 |
| [../core/aligned_allocator.md](../core/aligned_allocator.md) | 本分支模块 | `core::aligned_vector` 梯度容器 |
| `mylib_ai_neural_network` | 链接目标 | `src/AI/neural_network/CMakeLists.txt` 中的静态库目标 |

## 3. API 参考

`class Parameter`（命名空间 `AI::neural_network`）。

### 3.1 构造与访问

```cpp
Parameter() = default;
explicit Parameter(Tensor value);
const Tensor& value() const;
Tensor& value();
const core::aligned_vector<float>& grad() const;
core::aligned_vector<float>& grad();
bool has_grad() const;
```

| API | 返回值 | 说明 |
|---|---|---|
| 默认构造 |  | 空权重，版本号 0 |
| `Parameter(value)` |  | 移入权重张量 |
| `value()` | `Tensor` 引用（常量/可写） | 权重数据 |
| `grad()` | `aligned_vector<float>` 引用 | 与 `value().grad()` 同一对象 |
| `has_grad()` | `bool` | 等价 `value().has_grad()`，即梯度容器非空 |

### 3.2 `add_grad_inplace`

```cpp
template <typename Alloc>
void add_grad_inplace(const std::vector<float, Alloc>& dw);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `dw` | `const std::vector<float, Alloc>&` | 本步梯度增量，任意标准/对齐容器 |

转调 `Tensor::add_grad_inplace`：梯度容器长度不足时先补零到权重长度，再按 `min(梯度长度, dw 长度)` 逐元素累加。无失败通道。

### 3.3 `zero_grad`

```cpp
void zero_grad();
```

实现是 `value_.grad().assign(value_.values().size(), 0.0f)`：把梯度填成与权重等长的全零，而不是清空容器。

### 3.4 `dec_inplace`

```cpp
template <typename Alloc>
void dec_inplace(const std::vector<float, Alloc>& delta);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `delta` | `const std::vector<float, Alloc>&` | 优化器计算出的更新量 |

处理流程（与实现一致）：

1. 对 `min(权重长度, delta 长度)` 个元素执行 `v[i] -= delta[i]`，多余部分不动。
2. `++version_`。

### 3.5 `version` 与 `touch`

```cpp
uint64_t version() const;
void touch();
```

| API | 说明 |
|---|---|
| `version()` | 权重版本号，初值 0 |
| `touch()` | 手动 `++version_`，用于绕过 `dec_inplace` 改权重后的置脏（如外部加载权重） |

## 4. 行为详解

| 场景 | 行为 |
|---|---|
| `zero_grad()` 之后 `has_grad()` | 返回 `true`（容器是全零而非空），判据是“是否累积过”而不是“是否有非零值” |
| `delta` 比权重短 | 只更新前缀，尾部权重不变，版本号仍递增 |
| `dw` 比梯度长 | 只累加前缀 |
| 权重为空 | 各操作按 0 个元素执行，`dec_inplace` 仍递增版本号 |

> ⚠️ 外部代码直接 `param.value().data()[i] = ...` 改权重不会动版本号，GPU 权重缓存会认为权重未变而不重传。改完必须 `param.touch()`。

## 5. 完整示例

```cpp
#include <iostream>
#include <vector>
#include "AI/neural_network/basic/parameter.h"

using namespace AI::neural_network;

int main() {
    // ① 构造权重 (1,2,3)
    Tensor w({3}, {1.0f, 2.0f, 3.0f});
    Parameter p(std::move(w));

    // ② 累积两步梯度
    p.add_grad_inplace(std::vector<float>{0.5f, 0.5f, 0.5f});
    p.add_grad_inplace(std::vector<float>{0.5f, 0.5f, 0.5f});
    std::cout << p.grad()[0] << "\n";          // 1.0

    // ③ 优化器式更新
    std::vector<float> delta{0.1f, 0.2f, 0.3f};
    p.dec_inplace(delta);
    std::cout << p.value().data()[0] << " " << p.version() << "\n";  // 0.9 1

    // ④ 外部改权重后置脏
    p.value().data()[1] = 10.0f;
    p.touch();
    std::cout << p.version() << "\n";          // 2
    return 0;
}
```

预期输出：

```text
1
0.9 1
2
```

> 示例未在本环境编译，属源码推导；`0.9` 的具体文本形式随 `operator<<` 精度可能打印为 `0.9`。

## 6. 常见问题

**`zero_grad` 为什么用 `assign` 而不是 `clear`？**
保证梯度容器与权重等长，后续 `add_grad_inplace` 直接原位累加。副作用是清零后 `has_grad()` 变成 `true`（[../core/tensor.md](../core/tensor.md) §4.4 的判据是容器非空）。

**版本号什么时候必须手动维护？**
只有绕过 `dec_inplace` 的写入（外部加载、调试覆写）需要 `touch()`。优化器路径不需要。
