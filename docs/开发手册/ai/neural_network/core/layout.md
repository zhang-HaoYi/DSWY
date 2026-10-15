# layout

> 模块文件：声明 `include/AI/neural_network/core/layout.h`（header-only，全部实现内联在头文件中，无对应 `.cpp`）
> 职责：定义算子布局枚举 `LayoutKind`，以及布局兼容性判断和错误信息生成。
> 交叉链接：[README.md](../README.md) ｜ 相邻模块：[operator.md](./operator.md)、[tensor.md](./tensor.md)

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

布局是算子的硬约束元信息。算子在注册时声明布局，DAG 构建和前向入口据此拒绝不兼容的连边或输入，避免张量在错误的维度排布上静默计算。

| 与相邻模块的关系 | 说明 |
|---|---|
| [operator.md](./operator.md) | `OperatorBase::layout()`、`accepted_input_layouts()`、`check_layout()` 使用本模块的枚举与名称函数 |
| [tensor.md](./tensor.md) | `Tensor::layout()` 携带单个张量的布局标记，是 `check_layout` 的输入 |
| 运行期校验 | 相邻节点布局一致性在首次前向时校验，不兼容返回 `mylib::result` 失败 |

设计要点：

1. `LayoutKind` 只有 `image`、`sequence` 两个取值，分别对应 `[B, C, H, W]` 与 `[B, T, C]` 排布。
2. 兼容性判定是同值比较，不做隐式转换。不同布局必须经布局转换算子桥接后才能连边。
3. 错误信息统一由 `layout_mismatch_error` 生成，消息内含双方节点名与布局名，便于定位配置错误。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/core/layout.h"
```

| 依赖项 | 类型 | 用途 |
|---|---|---|
| `<string>` | 标准库 | 错误信息拼接 |
| `<stdexcept>` | 标准库 | 头文件引入，本模块函数不抛异常 |
| `mylib_ai_neural_network` | 链接目标 | 随 `src/AI/neural_network/CMakeLists.txt` 构建的静态库，本模块无独立编译单元 |

## 3. 类型定义

### 3.1 `enum class LayoutKind`

| 枚举值 | 含义 | 张量排布 | 典型触发场景 |
|---|---|---|---|
| `LayoutKind::image` | CNN 图布局 | `[B, C, H, W]` | 卷积、池化、批归一化、检测头等视觉算子 |
| `LayoutKind::sequence` | 序列布局 | `[B, T, C]` | 注意力等序列算子 |

## 4. API 参考

### 4.1 `layout_name`

```cpp
inline const char* layout_name(LayoutKind kind);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `kind` | `LayoutKind` | 待查询布局 |

| 返回值 | 说明 |
|---|---|
| `"image"` / `"sequence"` | 与枚举一一对应 |
| `"unknown"` | 其他取值（防御分支，枚举当前只有两个取值） |

### 4.2 `layouts_compatible`

```cpp
inline bool layouts_compatible(LayoutKind a, LayoutKind b);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `a` | `LayoutKind` | 上游布局 |
| `b` | `LayoutKind` | 下游布局 |

| 返回值 | 说明 |
|---|---|
| `true` | 两布局相同，可直接连边 |
| `false` | 布局不同，须经布局转换算子桥接 |

### 4.3 `layout_mismatch_error`

```cpp
inline std::string layout_mismatch_error(
    const std::string& from_node, LayoutKind from_layout,
    const std::string& to_node, LayoutKind to_layout);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `from_node` | `const std::string&` | 上游节点名 |
| `from_layout` | `LayoutKind` | 上游节点输出布局 |
| `to_node` | `const std::string&` | 下游节点名 |
| `to_layout` | `LayoutKind` | 下游节点期望布局 |

| 返回值 | 说明 |
|---|---|
| `std::string` | 固定模板的中文错误信息，含节点名、双方布局名与处置建议 |

返回文本形如（单行）：

```text
布局不兼容: 节点 "backbone" 输出布局为 sequence，但节点 "conv1" 期望布局为 image。不同布局的算子不能直接连边，须通过布局转换算子桥接。
```

## 5. 行为详解

### 5.1 兼容性矩阵

| 上游 \ 下游 | `image` | `sequence` |
|---|---|---|
| `image` | 可直接连边 | 不兼容 |
| `sequence` | 不兼容 | 可直接连边 |

### 5.2 边界行为

| 场景 | 行为 |
|---|---|
| 枚举值超出 `image`/`sequence` | `layout_name` 返回 `"unknown"`，不抛异常 |
| 兼容性判断传入任意取值 | 按 `a == b` 比较，不依赖名称函数 |

## 6. 完整示例

```cpp
#include <iostream>
#include "AI/neural_network/core/layout.h"

using AI::neural_network::LayoutKind;

int main() {
    // ① 查询布局名
    std::cout << AI::neural_network::layout_name(LayoutKind::image) << "\n";

    // ② 判断两个算子能否直接连边
    bool ok = AI::neural_network::layouts_compatible(
        LayoutKind::sequence, LayoutKind::sequence);
    std::cout << (ok ? "compatible" : "mismatch") << "\n";

    // ③ 生成布局不兼容错误信息
    std::string err = AI::neural_network::layout_mismatch_error(
        "attn", LayoutKind::sequence, "conv1", LayoutKind::image);
    std::cout << err << "\n";
    return 0;
}
```

预期输出：

```text
image
compatible
布局不兼容: 节点 "attn" 输出布局为 sequence，但节点 "conv1" 期望布局为 image。不同布局的算子不能直接连边，须通过布局转换算子桥接。
```

## 7. 常见问题

**为什么两个算子的张量形状能对上，仍然报布局不兼容？**
布局是独立于形状的硬约束。形状 `[B, C, H, W]` 与 `[B, T, C]` 在元素数量上可能偶然相同，但内存排布语义不同，`layouts_compatible` 只比较布局枚举，不看形状。正确做法是插入布局转换算子（如 `layout_adaptor`，见 [../operators/layout_adaptor_operator.md](../operators/layout_adaptor_operator.md)）后再连边。

**`layout_name` 会不会返回空指针？**
不会。所有分支（含兜底分支）都返回字符串字面量。
