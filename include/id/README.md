# ID 唯一标识符模块

> 开发手册：[docs/开发手册/id/README.md](../../docs/开发手册/id/README.md)（分支总览）与 [docs/开发手册/id/uid.md](../../docs/开发手册/id/uid.md)（include/id/uid.hpp 分册）；本文件为头文件目录历史说明，以手册树为准。

## 模块概述

ID 模块提供唯一标识符（UID）生成与管理功能。采用单例模式管理 UID 的分配与回收，支持通过 UUID 字符串创建对应的唯一数字 ID，并自动复用已释放的 ID 以优化资源利用。

### 主要功能

- **唯一 ID 生成**：为每个 UUID 字符串分配唯一的数字 ID
- **ID 复用**：自动复用已释放的 ID，优化资源利用
- **线程安全**：使用互斥锁保护多线程访问
- **单例管理**：全局唯一的管理器实例
- **sk-32 安全随机 token**：CSPRNG 取熵生成 `sk-` 前缀、总长 35 的 token，附纯格式校验与恒定时间比较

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
| `generate_sk_token()` | 生成一个 sk-32 安全随机 token（CSPRNG，总长 35，大小写敏感） |
| `is_valid_sk_token()` | sk-32 token 纯格式校验（长度 35 + 前缀 `sk-` + 后 32 位即下标 3..34 均在 0x21-0x7E） |
| `sk_token_equal()` | 两个 token 的恒定时间比较（防时序侧信道） |

### 规格常量

| 常量（规范名） | 值 | 说明 |
|------|----|------|
| `kSkTokenPrintableLen` | 32 | `sk-` 之后的可打印随机体位数 |
| `kSkTokenTotalLen` | 35 | token 总长度（`sk-` 3 + 随机体 32） |

> 兼容别名：`sk_token_printable_len` 与 `sk_token_total_len` 为历史常量名，在头文件内等价转发到上述规范名，新代码一律使用 k 前缀规范名。

> **规格说明（父裁定 2026-11-24 定案）**：token 总长 **35**，布局为固定前缀 `sk-`
> （下标 0..2）+ 恰好 32 个 0x21-0x7E 随机字符（下标 3..34，CSPRNG 全区间均匀取样，
> 含大小写与特殊字符），大小写敏感。
> 历史歧义（一行备查）：原稿「总长 34」为算术笔误（3+32=35），初版曾按 34 落地为 31 位
> 随机体，父裁定后更正。**回退方式**：`src/id/uid.cpp` 有编译期断言
> `static_assert(kSkTokenPrintableLen + 3 == kSkTokenTotalLen)`，故回退到总长 34 必须
> **同时**把 `kSkTokenPrintableLen` 改为 31、`kSkTokenTotalLen` 改为 34（两者须始终满足
> 「随机体位数 + 3 = 总长」）；只改其中一个会**编译失败**（不是运行时行为变化）。
> 生成与校验的函数体逻辑确实零改动（`generate_sk_token` 按 `kSkTokenTotalLen` 补位、
> `is_valid_sk_token` 按同一常量判长度并从下标 3 起判字符集）。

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

### sk-32 安全随机 token

```cpp
#include "id/uid.hpp"
#include <iostream>

int main() {
    // 生成：CSPRNG 取熵，总长 35，"sk-" 开头，大小写敏感
    std::string token = uid::generate_sk_token();
    if (token.empty()) {
        std::cerr << "熵源不可用，生成失败" << std::endl;
        return 1;
    }
    std::cout << "token: " << token << std::endl;   // 注意：打印令牌本身会降低安全性

    // 纯格式校验：长度 35 + 前缀 "sk-" + 后 32 位（下标 3..34）均在 0x21-0x7E（不做台账比对）
    if (!uid::is_valid_sk_token(token)) {
        std::cerr << "格式非法" << std::endl;
        return 1;
    }
    // 大小写敏感："SK-" / "Sk-" 前缀均判非法，A 与 a 是不同字符

    // 恒定时间比较：验证提交上来的 token 是否与台账记录一致（防时序侧信道）
    std::string stored = token;
    if (uid::sk_token_equal(token, stored)) {
        std::cout << "匹配" << std::endl;
    }
    return 0;
}
```

---

## 依赖关系

### 内部依赖

```
id/uid.hpp
├── config.hpp        # 项目配置，DSWY_API 宏定义
├── <string>          # 字符串支持
├── <cstdint>         # 整数类型定义
├── <cstddef>         # std::size_t（token 规格常量）
├── <set>             # 空闲 UID 集合
├── <unordered_map>   # UUID 到 UID 映射
├── <mutex>           # 线程安全
└── <ostream>         # 流输出支持
```

### 实现侧（uid.cpp）

```
src/id/uid.cpp
├── message/print.hpp  # 日志输出（生成失败等告警）
├── <random>           # std::random_device 兜底熵源
├── <windows.h> <bcrypt.h>   # 仅 Windows：BCryptGenRandom（首选熵源）
│                             # 以 #pragma comment(lib, "bcrypt.lib") 引入链接依赖，无需改 CMake
```

---

## 构建与测试

| 项 | 说明 |
|---|---|
| 构建目标 | dswy_id |
| 统合入口 | cmake/DSWYDebugConfig.cmake；C++ 侧条件变量见 include/debug/debug_config.hpp |
| 导出宏兼容 | DSWY_ID_COMPILE_DEFS（别名 MYLIB_ID_COMPILE_DEFS）统一登记 DSWY_EXPORTS（规范名）与 MYLIB_EXPORTS（兼容）；include/config.hpp 以 DSWY_API 为规范导出宏（兼容别名 MYLIB_API），静态构建优先 |
| 测试目标 | test_id（tests/id/CMakeLists.txt 以 dswy_add_simple_test(test_id id debug_test) 注册，源文件 tests/id/test_id.cpp），使用 debug::test 框架；既是 id 模块唯一单测目标，也是模块级总编译目标，输出 build/tests/<配置>/id/test_id.exe |
| 测试覆盖 | UID 创建与递增、引用计数、UID 复用、自动生成与设置、比较与赋值、多线程安全、流输出、sk-32 token 格式与恒定时间比较，共 9 个用例 |

---

## 注意事项

1. **线程安全**：`uid_manager` 内部使用 `std::mutex` 保证多线程环境下的安全访问
2. **ID 复用**：UID 对象析构后，其数字 ID 会被回收并复用
3. **单例模式**：`uid_manager` 禁止拷贝和移动，只能通过 `getInstance()` 访问
4. **UUID 唯一性**：相同的 UUID 字符串会返回相同的数字 ID
5. **token 熵源**：Windows 首选 `BCryptGenRandom`（内核 CSPRNG），失败或非 Windows 平台降级
   `std::random_device`（标准不保证 CSPRNG，仅作兜底，已在实现注释注明取舍）；两者均失败时
   `generate_sk_token()` 返回空串并打印告警
6. **token 唯一性**：随机体取值空间 94^32 ≈ 10^63，同进程重复概率可忽略，库内不去重；
   需要绝对唯一时由业务层登记台账比对
7. **大小写敏感**：token 全程不做大小写归一化，`A` 与 `a` 是不同字符；`is_valid_sk_token()`
   与 `sk_token_equal()` 均按字节精确匹配
8. **恒定时间比较**：校验提交 token 请统一用 `sk_token_equal()`，不要用 `operator==` 直比，
   以免通过响应时间差逐字节探测出台账中的令牌
9. **规格定案（34→35）**：总长 35 = `sk-` + 恰好 32 位随机体，父裁定 2026-11-24（原稿
   「总长 34」为算术笔误 3+32=35）。**回退须同时改两个常量**：`kSkTokenPrintableLen`
   与 `kSkTokenTotalLen` 必须始终满足「随机体位数 + 3 = 总长」（`src/id/uid.cpp` 有
   `static_assert` 守卫，单改一个直接编译失败）；生成/校验逻辑本身零改动。
   历史名 `sk_token_printable_len` / `sk_token_total_len` 仅为兼容别名。
   历史歧义见上文「规格说明」与 `uid.hpp` 注释
