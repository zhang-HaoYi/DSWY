# ID 模块

## 概述

ID 模块提供唯一标识符（UID）生成与管理功能。该模块采用单例模式管理 UID 的分配与回收，支持通过 UUID 字符串创建对应的唯一数字 ID，并自动复用已释放的 ID 以优化资源利用。

## 文件结构

| 文件 | 说明 |
|------|------|
| `uid.hpp` | 唯一 ID 生成器，包含 `UID` 类和 `uid_manager` 管理器 |

## 核心组件

### UID 类

用户接口类，封装唯一标识符的创建、获取与比较操作。

### uid_manager 类

单例模式的管理器，负责 UID 的分配、回收与生命周期管理。

## 使用示例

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
    
    // 比较操作
    if (uid1 == "player_001") {
        std::cout << "匹配成功" << std::endl;
    }
    
    // 默认构造后可重新生成
    uid::UID uid3;
    uid3.generate();
    
    return 0;
}
```

## API 参考

### UID 类

| 方法 | 说明 |
|------|------|
| `UID(std::string uuid)` | 使用指定 UUID 构造 |
| `UID()` | 默认构造 |
| `generate()` | 生成新的 UID |
| `set(std::string uuid)` | 设置 UUID |
| `get_uid()` | 获取数字 ID |
| `get_uuid()` | 获取 UUID 字符串 |
| `to_string()` | 转换为字符串表示 |
| `operator==` | 相等比较 |
| `operator<` | 小于比较（用于排序） |
| `operator<<` | 流输出 |

## 依赖关系

```
id/uid.hpp
├── config.hpp        (项目配置，MYLIB_API 宏定义)
├── <string>          (字符串支持)
├── <cstdint>         (整数类型定义)
├── <set>             (空闲 UID 集合)
├── <unordered_map>   (UUID 到 UID 映射)
├── <mutex>           (线程安全)
└── <ostream>         (流输出支持)
```

## 线程安全

`uid_manager` 内部使用 `std::mutex` 保证多线程环境下的安全访问。
