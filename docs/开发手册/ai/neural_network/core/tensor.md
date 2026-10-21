# tensor

> 模块文件：声明 `include/AI/neural_network/core/tensor.h`（header-only，全部实现内联在头文件中，无对应 `.cpp`）
> 职责：神经网络通用张量 `Tensor`：维度管理、对齐数据存储、梯度字段、形状操作与基础数学运算。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[aligned_allocator.md](./aligned_allocator.md)、[layout.md](./layout.md)、[operator.md](./operator.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

`Tensor` 是算子、损失、优化器、训练器之间的唯一数据载体。设计上保持极简：没有惰性求值、没有自动微分，梯度由训练器和算子显式写入 `grad_`。

| 与相邻模块的关系 | 说明 |
|---|---|
| [aligned_allocator.md](./aligned_allocator.md) | 数据与梯度存放在 `core::aligned_vector<float>`，按运行时 CPU 能力动态对齐 |
| [layout.md](./layout.md) | 每个张量携带 `LayoutKind` 布局标记，默认 `image` |
| [operator.md](./operator.md) | 算子前向输入输出、反向梯度都是 `Tensor` |
| 优化器与损失 | `clip`/`sqrt_add_eps`/`reciprocal_safe` 供优化器，`sum`/`dot`/逐元素运算供损失 |

设计要点：

1. 数据是扁平 `float` 数组加 `shape_` 向量，没有 strides，任何排布语义由 `layout_` 承载。
2. 可失败操作全部返回 `mylib::result`，不抛异常。
3. 覆盖训练所需最小运算集：逐元素加乘、缩放、点积、求和、绝对值、剪裁、安全倒数、开方。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/core/tensor.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `<vector>` `<cstddef>` `<cstdint>` `<string>` `<numeric>` `<algorithm>` `<cmath>` | 标准库 | 存储、归约、逐元素运算 |
| `mylib/result.hpp` | 基础库 | `mylib::result` 返回值包装 |
| [aligned_allocator.md](./aligned_allocator.md) | 本分支模块 | `core::aligned_vector<float>` |
| [layout.md](./layout.md) | 本分支模块 | `LayoutKind` |

编译产物并入静态库目标 `mylib_ai_neural_network`。

## 3. 类型定义

`class Tensor`（命名空间 `AI::neural_network`）。内部字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `shape_` | `std::vector<size_t>` | 空 | 维度序列 |
| `data_` | `core::aligned_vector<float>` | 空 | 扁平数据，动态对齐 |
| `grad_` | `core::aligned_vector<float>` | 空 | 扁平梯度，动态对齐；空表示无梯度 |
| `layout_` | `LayoutKind` | `LayoutKind::image` | 布局标记，供 CPU 链路传播 |

## 4. API 参考

### 4.1 构造函数

```cpp
Tensor() = default;
explicit Tensor(const std::vector<size_t>& shape);
template <typename Alloc>
Tensor(const std::vector<size_t>& shape, const std::vector<float, Alloc>& data);
Tensor(const std::vector<size_t>& shape, std::initializer_list<float> data);
```

| 构造方式 | 数据初值 | 说明 |
|---|---|---|
| 默认 | 空 | 形状与数据均为空 |
| 仅 shape | 全 0 | 元数取 `compute_size(shape)` |
| shape + 容器 | 拷贝 `data` | 元数与 `compute_size(shape)` 不一致时 `resize(expected, 0.0f)` 补零或截断 |
| shape + 初始化列表 | 拷贝列表 | 同上，初始化列表无法从模板构造推导，故单列重载 |

### 4.2 维度访问

```cpp
const std::vector<size_t>& shape() const;
size_t ndim() const;
size_t size() const;
size_t dim(size_t index) const;
```

| 返回值 | 说明 |
|---|---|
| `shape()` | 维度序列引用 |
| `ndim()` | 维度个数，即 `shape().size()` |
| `size()` | 数据元素个数，即 `data_.size()` |
| `dim(index)` | `index < ndim()` 时返回该维大小，越界返回 `0` |

### 4.3 数据访问

```cpp
const float* data() const;
float* data();
const core::aligned_vector<float>& values() const;
core::aligned_vector<float>& values();
```

`data()` 返回裸指针（可写重载用于原地填充），`values()` 返回底层容器引用。

### 4.4 梯度接口

```cpp
bool has_grad() const;
void zero_grad();
mylib::result<void> set_grad(const Tensor& g);
template <typename Alloc> void set_grad(const std::vector<float, Alloc>& g);
const core::aligned_vector<float>& grad() const;
core::aligned_vector<float>& grad();
template <typename Alloc> void add_grad_inplace(const std::vector<float, Alloc>& dw);
```

#### `set_grad(const Tensor& g)`

| 参数 | 类型 | 说明 |
|---|---|---|
| `g` | `const Tensor&` | 梯度张量 |

处理流程（与实现一致）：

1. `g.shape() != shape()` 时返回失败，`mylib::error_code::invalid_argument`，消息 `set_grad: 梯度形状与张量不一致`。
2. 一致则 `grad_ = g.values()`，返回成功。

#### `set_grad(const std::vector<float, Alloc>& g)`

扁平重载，不返回结果。`grad_` 拷贝自 `g`，长度与 `data_.size()` 不一致时 `resize(data_.size(), 0.0f)` 补零或截断。

#### `add_grad_inplace(const std::vector<float, Alloc>& dw)`

原地累加梯度（bias 到累加，供多训练批/分块反向使用）。`grad_` 长度不足时先 `resize(data_.size(), 0.0f)`；随后按 `min(grad_.size(), dw.size())` 逐元素相加。

| 其他接口 | 说明 |
|---|---|
| `has_grad()` | `!grad_.empty()` |
| `zero_grad()` | `grad_.clear()` |
| `grad()` | 底层梯度容器引用（常量/可写重载） |

> ⚠️ 两个 `set_grad` 重载语义不同：`Tensor` 重载对形状不一致报错拒绝；扁平容器重载按元素个数补零或截断。头文件注释写在 `Tensor` 重载上方但描述的是扁平重载的行为，以本表为准。

### 4.5 形状操作

```cpp
mylib::result<void> reshape(const std::vector<size_t>& shape);
Tensor flatten() const;
Tensor unsqueeze(size_t dim) const;
Tensor squeeze(size_t dim) const;
static size_t compute_size(const std::vector<size_t>& shape);
```

#### `reshape`

处理流程（与实现一致）：`compute_size(shape) != data_.size()` 时返回失败，`mylib::error_code::invalid_argument`，消息 `reshape: 元数不一致`；一致则改写 `shape_`。

#### `flatten`

返回一维张量 `Tensor({data_.size()}, data_)`，形状为 `{n}`。

#### `unsqueeze(dim)`

在第 `dim` 维前插入大小为 1 的维度，不移动数据。`dim > ndim()` 时插入不发生（循环内 `i == dim` 不命中），返回同形状拷贝。

#### `squeeze(dim)`

`dim < ndim()` 且该维大小为 1 时移除该维；否则返回自身拷贝，不报错。

#### `compute_size`

| 参数 | 返回值 | 说明 |
|---|---|---|
| `shape` | 各维乘积 | `shape.empty()` 时返回 `0` |

### 4.6 数学运算

```cpp
mylib::result<Tensor> add(const Tensor& rhs) const;
mylib::result<Tensor> mul(const Tensor& rhs) const;
Tensor scale(float s) const;
mylib::result<void> add_inplace(const Tensor& rhs);
mylib::result<void> mul_inplace(const Tensor& rhs);
mylib::result<float> dot(const Tensor& rhs) const;
float sum() const;
Tensor abs() const;
Tensor clip(float lo, float hi) const;
Tensor reciprocal_safe(float eps = 1e-8f) const;
Tensor sqrt_add_eps(float eps = 1e-8f) const;
```

| API | 形状要求 | 失败条件与消息 | 运算语义 |
|---|---|---|---|
| `add` | 形状完全相同 | `invalid_argument`，`add: 形状不一致` | 逐元素 `a+b` |
| `mul` | 形状完全相同 | `invalid_argument`，`mul: 形状不一致` | 逐元素 `a*b` |
| `scale` | 无 | 不失败 | 逐元素 `a*s` |
| `add_inplace` | 形状完全相同（与 `add` 同条件，P1-B 收紧） | `invalid_argument`，`add_inplace: 形状不一致` | 原地 `a+=b`，逐元素与 `add` 同序累加 |
| `mul_inplace` | 见 §5.2 | `invalid_argument`，`mul_inplace: 形状不一致` | 原地 `a*=b` |
| `dot` | 元素个数相等 | `invalid_argument`，`dot: 长度不一致` | Σ `a_i*b_i`，返回 `float` |
| `sum` | 无 | 不失败 | 全元素求和（`std::accumulate` 初值 0） |
| `abs` | 无 | 不失败 | 逐元素绝对值 |
| `clip(lo, hi)` | 无 | 不失败 | 逐元素夹到 `[lo, hi]`（`fmax/fmin` 组合） |
| `reciprocal_safe(eps)` | 无 | 不失败 | 逐元素 `1/(x+eps)`，默认 `eps=1e-8f` |
| `sqrt_add_eps(eps)` | 无 | 不失败 | 逐元素 `sqrt(max(0, x)+eps)`，默认 `eps=1e-8f` |

### 4.7 布局访问

```cpp
LayoutKind layout() const;
void set_layout(LayoutKind lk);
```

| 返回值/参数 | 说明 |
|---|---|
| `layout()` | 当前布局，默认 `LayoutKind::image` |
| `set_layout(lk)` | 写入布局标记，不校验数据排布 |

## 5. 行为详解

### 5.1 错误码对照表

| 失败点 | 返回错误码 | 消息 |
|---|---|---|
| `set_grad(Tensor)` 形状不一致 | `mylib::error_code::invalid_argument` | `set_grad: 梯度形状与张量不一致` |
| `reshape` 元数不一致 | `mylib::error_code::invalid_argument` | `reshape: 元数不一致` |
| `add` / `mul` 形状不一致 | `mylib::error_code::invalid_argument` | `add: 形状不一致` / `mul: 形状不一致` |
| `add_inplace` 形状不一致（与 `add` 同条件） | `mylib::error_code::invalid_argument` | `add_inplace: 形状不一致` |
| `mul_inplace` 形状与元数均不一致 | `mylib::error_code::invalid_argument` | `mul_inplace: 形状不一致` |
| `dot` 长度不一致 | `mylib::error_code::invalid_argument` | `dot: 长度不一致` |

### 5.2 原地运算的形状判定

**P1-B（2026-10-20）修订**：`add_inplace` 的拒绝条件已收紧为与 `add` 完全一致（`形状不同` 即拒绝）——梯度合并点以「`add_inplace` 失败 ≡ `add` 失败」为位级正确前提，同元数异形状（如 `[2,3]` vs `[3,2]`）必须同样拒绝，失败时左值零变异。`mul_inplace` 仍保持旧条件 `形状不同 且 元数不同`：

| 本张量形状 | rhs 形状 | 元数 | `add_inplace`（P1-B 后） | `mul_inplace`（旧条件不变） |
|---|---|---|---|---|
| `[2,3]` | `[2,3]` | 6 / 6 | 正常逐元素 `+=` | 正常逐元素 `*=` |
| `[2,3]` | `[6]` | 6 / 6 | 拒绝，`invalid_argument` | 放行，按元数逐元素运算 |
| `[2,3]` | `[3,2]` | 6 / 6 | 拒绝，`invalid_argument`（旧守卫会放行的回归锚） | 放行，按元数逐元素运算 |
| `[2,3]` | `[2,4]` | 6 / 8 | 拒绝，`invalid_argument` | 拒绝，`invalid_argument` |

### 5.3 构造与 reshape 的元数规则

| 场景 | 行为 |
|---|---|
| shape + 数据容器元数不符 | 构造时 `resize(expected, 0.0f)`，多截少补，不报错 |
| `reshape` 元数不符 | 返回失败，不改形状 |
| `shape = {}` | `compute_size` 返回 0，标量（0 维）张量不受支持 |

### 5.4 并发与内存

数据与梯度在对象内连续存储，无内部锁。跨线程共享同一 `Tensor` 需调用方自行同步。`layout_` 只是标记，写入不触发排布重排。

## 6. 完整示例

```cpp
#include <iostream>
#include "AI/neural_network/core/tensor.h"

using AI::neural_network::Tensor;

int main() {
    // ① 构造 2x3 张量并填值
    Tensor a({2, 3}, {1, 2, 3, 4, 5, 6});
    Tensor b({2, 3});
    for (size_t i = 0; i < b.size(); ++i) b.data()[i] = 2.0f;

    // ② 逐元素乘法与求和
    auto c = a.mul(b);
    std::cout << c.value().sum() << "\n";          // (1+2+3+4+5+6)*2 = 42

    // ③ 梯度：形状一致赋值成功
    Tensor g({2, 3});
    auto r = a.set_grad(g);
    std::cout << (r.ok() ? "grad ok" : "grad fail") << "\n";

    // ④ 形状变换
    auto f = a.flatten();
    std::cout << f.ndim() << " " << f.size() << "\n";

    // ⑤ 不一致形状报错
    Tensor bad({3, 3});
    auto e = a.add(bad);
    std::cout << e.message() << "\n";
    return 0;
}
```

预期输出：

```text
42
grad ok
1 6
add: 形状不一致
```

> 示例未在本环境编译，属源码推导；`mylib::result` 的 `ok()`/`value()`/`message()` 以 `mylib/result.hpp` 为准。

## 7. 常见问题

**`set_grad` 传入形状不同的梯度会怎样？**
`Tensor` 重载直接拒绝并返回 `invalid_argument`；扁平容器重载按元素个数补零或截断。两者语义不同，见 §4.4。

**`unsqueeze` 传入比 `ndim()` 大的维度会报错吗**
不会。插入条件不命中，返回与原张量同形状的拷贝。要插入到末尾，传 `dim == ndim()`。

**`reciprocal_safe` 真的能避免除零吗**
它把除数变成 `x + eps`（默认 `1e-8f`），x 为 0 时结果约 `1e8`。这是数值防护，不是数学意义上的倒数，优化器里用于二阶矩更新的除数保护。

**为什么 `shape = {}` 时元素个数是 0？**
`compute_size` 对空形状显式返回 0，标量张量不受支持。单元素张量用 `{1}` 表示。
