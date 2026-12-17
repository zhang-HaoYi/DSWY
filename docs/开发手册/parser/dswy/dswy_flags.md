# dswy_flags 模块手册

> 模块文件：include/parser/dswy/dswy_flags.h（声明）+ src/parser/dswy/dswy_flags.cpp（实现）
> 职责：文件2 口径与 DSWY 口径的可见性 flag 机械翻转，双向无损（A4）。
> 交叉链接：[README.md](README.md)；数据结构见 [dswy_data.md](dswy_data.md)。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式](#2-引入方式)
3. [口径对照](#3-口径对照)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)

## 1. 模块定位

| 范围 | 说明 |
|---|---|
| 负责 | 1 与 2 的机械翻转、0 保持不变，覆盖结构化数据集与 JSON 树两种形态 |
| 不负责 | 协议读写、校验、保护框语义解释 |

## 2. 引入方式

```cpp
#include <parser/dswy/dswy_flags.h>
```

## 3. 口径对照

| v | 文件2 口径 | DSWY 口径 | 翻转结果 |
|---|---|---|---|
| 0 | 不存在 | 不存在 | 0，不变 |
| 1 | 准确 | 遮挡 | 1 变 2 |
| 2 | 遮挡 | 准确 | 2 变 1 |

翻转是自反操作：连续翻转两次恢复原值，满足协议 A4 逐值还原。

## 4. API 参考

### 4.1 flip_visibility_value

```cpp
int flip_visibility_value(int value);
```

翻转单个整数值。1 返回 2，2 返回 1，其余原样返回。

### 4.2 flip_visibility

```cpp
visibility flip_visibility(visibility v);
```

翻转 visibility 枚举值。

### 4.3 flip_dataset_flags

```cpp
void flip_dataset_flags(dataset& data);
```

就地翻转 dataset 内全部 annotations[].keypoints 的 v 三元组与 generic_keypoints[].v。

### 4.4 flip_json_flags

```cpp
void flip_json_flags(json::json_value& root);
```

就地翻转 JSON 树内 annotations[].keypoints 与 generic_keypoints[].v，未知字段不动。供转换器在 JSON 层直接使用。

## 5. 行为详解

| 场景 | 行为 |
|---|---|
| 所属关键点三元组 | 每 3 个数值中的第 3 个（下标 2、5、8）为 v，执行翻转 |
| 通识关键点 | generic_keypoints[].v 执行翻转 |
| 非 0、1、2 的值 | 原样保留，不做范围校验；范围校验由 V8 负责 |
| 未知字段 | flip_json_flags 不改动未知字段 |

## 6. 完整示例

```cpp
#include <parser/dswy/dswy_flags.h>
#include <iostream>

int main() {
    std::cout << parser::dswy::flip_visibility_value(1) << "\n";
    std::cout << parser::dswy::flip_visibility_value(2) << "\n";
    std::cout << parser::dswy::flip_visibility_value(0) << "\n";
}
```

预期输出：

```text
2
1
0
```
