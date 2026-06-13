# ID 唯一标识符模块

## 模块概述

ID 模块提供唯一标识符（UID）生成与管理功能。采用单例模式管理 UID 的分配与回收，支持通过 UUID 字符串创建对应的唯一数字 ID，并自动复用已释放的 ID 以优化资源利用。

### 主要功能

- **唯一 ID 生成**：为每个 UUID 字符串分配唯一的数字 ID
- **ID 复用**：自动复用已释放的 ID，优化资源利用
- **线程安全**：使用互斥锁保护多线程访问
- **单例管理**：全局唯一的管理器实例

---

## 核心类/函数

### 核心类

| 类名 | 说明 |
|------|------|
| `UID` | 用户接口类，封装唯一标识符的创建、获取与比较操作 |
| `uid_manager` | 单例模式的管理器，负责 UID 的分配、回收与生命周期管理 |

### 核心函数

| 函数 | 说明 |
|------|------|
| `getInstance()` | 获取 uid_manager 单例实例 |
| `generate()` | 生成新的 UID |
| `get_uid()` | 获取数字 ID |
| `get_uuid()` | 获取 UUID 字符串 |

---

## 文件结构

```
id/
└── uid.hpp    # 唯一 ID 生成器，包含 UID 类和 uid_manager 管理器
```

---

## 使用示例

### 基本用法

```cpp
#include "id/uid.hpp"
#include <iostream>

int main() {
    // 创建 UID 对象
    uid::UID uid1("player_001");
    uid::UID uid2("player_002");
    
    // 获取数字 ID
    std::cout << "UID1: " << uid1.get_uid() << std::endl;
    std::cout << "UID2: " << uid2.get_uid() << std::endl;
    
    // 获取 UUID 字符串
    std::cout << "UUID: " << uid1.get_uuid() << std::endl;
    
    // 转换为字符串
    std::cout << "String: " << uid1.to_string() << std::endl;
    
    return 0;
}
```

### 比较操作

```cpp
#include "id/uid.hpp"
#include <iostream>

int main() {
    uid::UID uid1("player_001");
    uid::UID uid2("player_001");
    uid::UID uid3("player_002");
    
    // 相等比较
    if (uid1 == uid2) {
        std::cout << "uid1 和 uid2 相同" << std::endl;
    }
    
    // 与字符串比较
    if (uid1 == "player_001") {
        std::cout << "匹配成功" << std::endl;
    }
    
    // 小于比较（用于排序）
    if (uid1 < uid3) {
        std::cout << "uid1 < uid3" << std::endl;
    }
    
    return 0;
}
```

### 动态生成

```cpp
#include "id/uid.hpp"
#include <iostream>

int main() {
    // 默认构造后可重新生成
    uid::UID uid3;
    uid3.generate();
    
    std::cout << "生成的 UID: " << uid3.to_string() << std::endl;
    
    // 重新设置 UUID
    uid3.set("new_object");
    std::cout << "新的 UUID: " << uid3.get_uuid() << std::endl;
    
    return 0;
}
```

---

## 依赖关系

### 内部依赖

```
id/uid.hpp
├── config.hpp        # 项目配置，MYLIB_API 宏定义
├── <string>          # 字符串支持
├── <cstdint>         # 整数类型定义
├── <set>             # 空闲 UID 集合
├── <unordered_map>   # UUID 到 UID 映射
├── <mutex>           # 线程安全
└── <ostream>         # 流输出支持
```

---

## 注意事项

1. **线程安全**：`uid_manager` 内部使用 `std::mutex` 保证多线程环境下的安全访问
2. **ID 复用**：UID 对象析构后，其数字 ID 会被回收并复用
3. **单例模式**：`uid_manager` 禁止拷贝和移动，只能通过 `getInstance()` 访问
4. **UUID 唯一性**：相同的 UUID 字符串会返回相同的数字 ID
