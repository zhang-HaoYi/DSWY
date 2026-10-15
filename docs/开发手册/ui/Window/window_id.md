# window_id 开发手册

> 模块文件：`include/UI/Window/window_id.h`（声明）+ `src/id/window_id.cpp`（实现，位于 id 分支源码目录）
> 职责：窗口标识类型，薄封装 `uid::UID`，提供数字 ID、UUID 名称、有效性检查、比较与哈希。
> 交叉链接：[README.md](README.md)、[window_manager.md](./window_manager.md)、[window_context.md](./window_context.md)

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
| [window_manager.md](./window_manager.md) | 多窗口生命周期与事件路由 | 以 `window_id` 为注册表键（`id.value()` 作 map 键） |
| [window_context.md](./window_context.md) | 单窗口全状态容器 | 构造时持有不可变的 `window_id` |
| [scene.md](./scene.md) | 场景与控件树 | `scene::bind_window(window_id)` 记录所属窗口 |

设计要点：

1. `window_id` 只做标识，不持有窗口资源；销毁 `window_id` 不影响窗口本身。
2. 底层 `uid::UID` 负责 ID 的生成与比较，`window_id` 只暴露取值、名称、有效性三类查询。
3. 无效 ID 有统一表示：默认构造的实例，`is_valid()` 返回 `false`。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/window_id.h"
```

头文件内部相对引入：

```text
window_id.h
├── id/uid.hpp → include/id/uid.hpp（uid::UID，ID 的引用计数实现）
├── <functional>
└── <string>
```

标准库依赖：`<functional>`、`<string>`。链接目标：实现在 `src/id/window_id.cpp`，随 id 模块编译；`mylib_ui_core` 通过公开依赖 `mylib_id` 获得这些符号。

## 3. 类型定义

### 3.1 class window_id

| 成员 | 类型 | 说明 |
|---|---|---|
| `m_uid` | `uid::UID`（private） | 底层 ID 对象，全部查询都转发给它 |

### 3.2 struct window_id_hash

| 成员 | 签名 | 说明 |
|---|---|---|
| `operator()` | `size_t operator()(const window_id& id) const` | 对 `id.value()` 做 `std::hash<long long>`，可直接作 `std::unordered_map` 的哈希器 |

## 4. API 参考

### 4.1 构造

```cpp
window_id();
explicit window_id(const std::string& name);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `name` | `const std::string&` | 传给 `uid::UID` 的名称，作为窗口标识的语义名 |

默认构造得到无效 ID；带名构造把 `name` 转交 `uid::UID(name)`（实现一致：`window_id::window_id(const std::string& name) : m_uid(name) {}`）。

### 4.2 取值查询

```cpp
long long value() const;
std::string name() const;
bool is_valid() const;
```

| 方法 | 返回 | 说明 |
|---|---|---|
| `value()` | `m_uid.get_uid()` | 数字 ID，[window_manager.md](./window_manager.md) 用它作注册表键 |
| `name()` | `m_uid.get_uuid()` | 名称（UUID 字符串），日志与调试用 |
| `is_valid()` | `m_uid.get_uuid() != "empty"` | 非"empty"即有效（与实现一致） |

### 4.3 比较与工厂

```cpp
bool operator==(const window_id& o) const;
bool operator!=(const window_id& o) const;
bool operator<(const window_id& o) const;
static window_id invalid();
```

| 方法 | 语义 |
|---|---|
| `operator==` / `operator!=` | 转发 `uid::UID` 的相等比较，`!=` 即 `!(a == b)` |
| `operator<` | 转发 `uid::UID` 的小于比较，可放入 `std::map` / `std::set` |
| `invalid()` | 返回默认构造的 `window_id()`，即无效 ID |

## 5. 行为详解

- 有效性判定只有一条路径：`is_valid()` 检查 UUID 字符串是否为 `"empty"`。默认构造与 `invalid()` 得到同一个无效表示。
- `name()` 返回的是 `uid::UID` 的 UUID 字符串。字符串的具体格式由 `uid::UID` 决定，本模块不解析、不改写。
- 比较语义全部落在 `uid::UID` 上，两个不同名构造的 ID 是否相等由 `uid::UID` 判定，本模块不参与。
- `window_id_hash` 以 `value()` 为哈希输入，`value()` 相同的两个 ID 哈希值相同。

> ⚠️ 不要用 `value() == 0` 判断无效。无效 ID 的数字值由 `uid::UID` 决定，唯一可靠判据是 `is_valid()`。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/window_id.h"
#include <iostream>
#include <unordered_map>

using namespace ui;

int main() {
    window_id named("main_window");
    window_id bad = window_id::invalid();

    std::cout << named.is_valid() << "\n";   // 1
    std::cout << bad.is_valid() << "\n";     // 0
    std::cout << (named != bad) << "\n";     // 1

    std::unordered_map<window_id, int, window_id_hash> m;
    m[named] = 42;
    std::cout << m.count(named) << "\n";     // 1
    return 0;
}
```

预期输出：

```text
1
0
1
1
```

> 示例未编译运行，输出按 `src/id/window_id.cpp` 的实现推导。`named.name()` 的具体字符串格式取决于 `uid::UID`，示例不打印该值。

## 8. 常见问题

**默认构造的 `window_id` 能当有效句柄用吗？** 不能。它与 `window_id::invalid()` 是同一个表示，`is_valid()` 为 `false`，交给 [window_manager.md](./window_manager.md) 查询会查不到窗口。`get_window()` 对它抛 `ui_error`，安全写法是先 `is_valid()` 再取窗口。

**`name()` 是构造时传入的字符串原样返回吗？** 不保证。`name()` 返回 `m_uid.get_uuid()`，语义是 UUID 字符串。需要稳定字符串做 key 时用 `value()`。
