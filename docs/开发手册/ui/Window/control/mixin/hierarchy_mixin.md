# hierarchy_mixin 开发手册

> 模块文件：`include/UI/Window/control/mixin/hierarchy_mixin.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：控件层级结构，提供子控件列表接口。
> 交叉链接：[README.md](../../README.md)、[../base.md](../base.md)

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

## 1. 模块定位

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [../base.md](../base.md) | 遍历与查找 | `for_each_child` / `find_child` 用本模块的 `children()` |
| [../model/container.md](../model/container.md) | 容器控件 | 重写 `children()` 返回真实子控件 |

设计要点：叶节点不持有子控件，`children()` 默认返回空列表；容器控件重写返回实际列表。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/mixin/hierarchy_mixin.h"
```

内部引入 `<vector>` 与 `control_base` 前向声明。链接目标：无独立编译单元。

## 3. 类型定义

template<typename Derived> class hierarchy_mixin，无数据成员。

## 4. API 参考

```cpp
virtual const std::vector<control_base*>& children() const;
virtual std::vector<control_base*>& children();
```

默认实现返回空列表。容器控件重写这两个版本，返回自身持有的子控件数组。

## 5. 行为详解

- 遍历与查找逻辑不在本 Mixin，在 [../base.md](../base.md) 的 `for_each_child` / `find_child`。
- 列表里允许空指针，`for_each_child` 会跳过 `nullptr`。

> ⚠️ `children()` 返回引用，调用方可以在遍历中增删导致迭代失效。增删子控件要放在遍历之外。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/mixin/hierarchy_mixin.h"

using namespace ui::control;

struct leaf : mixin::hierarchy_mixin<leaf> {};

int main() {
    leaf l;
    return l.children().empty() ? 0 : 1;
}
```

预期输出：程序返回 0。

> 示例未编译运行。

## 8. 常见问题

**叶节点控件需要继承它吗？** 不需要特意重写，但 `control_base` 已包含本 Mixin，`children()` 默认空列表，叶节点直接用基类实现即可。
