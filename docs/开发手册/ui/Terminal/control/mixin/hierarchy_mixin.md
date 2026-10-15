# hierarchy_mixin 开发手册

> 模块文件：`include/UI/Terminal/control/mixin/hierarchy_mixin.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：控件层级 Mixin，声明 `children()` 子控件列表接口；叶节点默认空表，容器控件重写返回真实子表。
> 交叉链接：[../../README.md](../../README.md)、[mixin_entry.md](./mixin_entry.md)、[../widget.md](../widget.md)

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

| 模块 | 职责 | 与本模块的关系 |
|---|---|---|
| [../widget.md](../widget.md) | 控件基类与容器 | `terminal_panel` 等容器重写 `children()` |
| [property_mixin.md](./property_mixin.md) | 属性层 | 子控件属性由容器逐个访问 |

设计要点：

1. 子控件用 `std::shared_ptr` 持有，生命周期由父容器自管理，无 scene 所有权机制。
2. 叶节点不继承也能编译：默认实现返回静态空表。
3. `terminal_widget_ptr` 别名定义在 `ui::terminal` 命名空间，供各控件共用。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/control/mixin/hierarchy_mixin.h"
```

头文件内部无相对引入（只前置声明 `class terminal_widget`）。标准库依赖：`<vector>`、`<memory>`。链接目标：无独立编译单元。

## 3. 类型定义

| 名称 | 定义位置 | 说明 |
|---|---|---|
| `class terminal_widget` | 前置声明 | 完整类型在 [../widget.md](../widget.md) |
| `terminal_widget_ptr` | `ui::terminal` | `std::shared_ptr<terminal_widget>` 的别名 |

### 3.1 template<typename Derived> class hierarchy_mixin（受保护成员）

| 成员 | 类型 | 说明 |
|---|---|---|
| `derived()` | `Derived*` / `const Derived*` | CRTP 取派生类指针 |

## 4. API 参考

```cpp
virtual const std::vector<terminal_widget_ptr>& children() const;
virtual std::vector<terminal_widget_ptr>& children();
```

| 参数 | 说明 |
|---|---|
| 无 | — |

| 返回值 | 含义 |
|---|---|
| const 版本 | 子控件列表常引用；叶节点返回静态空表 |
| 非 const 版本 | 可写引用；叶节点返回函数内静态空表（与实现一致） |

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| 叶节点 `children()` | 返回共享的静态空表 | 函数内 `static` 局部变量 |
| 容器重写 `children()` | 返回容器持有的真实列表 | 派生类覆写 |
| 对叶节点 `children().push_back(...)` | 会写进那个共享静态表，影响所有叶节点 | 非 const 版本返回可写引用（与实现一致） |

> ⚠️ 除非控件重写了 `children()`，否则不要往 `children()` 的非 const 返回值里增删元素。基类的空表是跨实例共享的静态对象，写进去的内容对所有叶节点可见。容器控件必须重写两个 `children()` 返回自己的成员列表。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/control/mixin/hierarchy_mixin.h"
#include <iostream>

using namespace ui::terminal;

struct leaf : mixin::hierarchy_mixin<leaf> {};

struct container : mixin::hierarchy_mixin<container> {
    std::vector<terminal_widget_ptr> kids;
    const std::vector<terminal_widget_ptr>& children() const override { return kids; }
    std::vector<terminal_widget_ptr>& children() override { return kids; }
};

int main() {
    leaf a, b;
    std::cout << a.children().size() << b.children().size() << "\n";

    container c;
    std::cout << (c.children().empty()) << "\n";
    return 0;
}
```

预期输出：

```text
00
1
```

## 8. 常见问题

**为什么用 `shared_ptr`？** 终端侧没有 scene 的所有权机制，父容器用共享指针持有子控件即可自管理生命周期。树形父子关系的建立在容器的 `add_child` 一类接口完成。

**两个 `children()` 都要重写吗？** 是。只重写非 const 版本时，const 对象调用仍走基类返回静态空表，会丢子控件。成对重写并都指向同一个成员列表。
