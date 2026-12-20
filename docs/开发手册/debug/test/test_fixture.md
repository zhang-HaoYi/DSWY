# test_fixture 开发手册

> 模块文件：`include/debug/test/test_fixture.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：测试夹具基类 `test_fixture` 与基于夹具的用例宏 `DEBUG_TEST_F`。
> 交叉链接：[../README.md](../README.md)、[../test.md](../test.md)、[./test_case.md](./test_case.md)、[./test_assertions.md](./test_assertions.md)、[./test_runner.md](./test_runner.md)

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

`test_fixture` 是空的语义基类，把"这组用例共用一套准备清理逻辑"显式化；`DEBUG_TEST_F` 负责按夹具生成用例类并注册。分工：

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [./test_case.md](./test_case.md) | 用例基类与注册表 | `test_fixture` 继承 `test_case`，`DEBUG_TEST_F` 复用同一注册机制 |
| [./test_runner.md](./test_runner.md) | 执行与结果统计 | 用例对象的 `set_up`、`test_body`、`tear_down` 调用序列与普通用例一致 |

设计要点：

1. `test_fixture` 自身不加任何字段或逻辑，夹具行为全部由派生类的 `set_up`、`tear_down` 覆写提供。
2. `DEBUG_TEST_F` 生成的用例类直接继承夹具类，用例体是该类的 `test_body()`。
3. 注册时的套件名取夹具类名字符串，同一夹具的多个用例自然归入同名套件。

## 2. 引入方式与依赖

```cpp
#include <debug/test/test_fixture.h>
```

头文件内部相对引入：

```text
test_fixture.h
└── "test_case.h" → include/debug/test/test_case.h（基类 test_case）
```

标准库依赖：无新增。本头文件不引入 `test_assertions.h`，用例体里的断言宏要另外引入。链接目标 `mylib_debug_test`（注册表实现在 `src/debug/test/test_registry.cpp`）。

## 3. 类型定义

### 3.1 class test_fixture

| 成员 | 类型 | 说明 |
|---|---|---|
| 析构函数 | `~test_fixture() override = default` | 覆写虚析构 |
| 其余成员 | 继承 `test_case` | `set_up`、`tear_down` 默认空实现，`test_body` 仍为纯虚 |

## 4. API 参考

### 4.1 DEBUG_TEST_F 宏

```cpp
#define DEBUG_TEST_F(fixture, name)                                             \
    class fixture##_##name##_fixture_test : public fixture {                    \
    public:                                                                     \
        void test_body() override;                                              \
    };                                                                          \
    namespace {                                                                 \
        ::debug::test::test_case* debug_test_factory_##fixture##_##name() {         \
            return new fixture##_##name##_fixture_test();                       \
        }                                                                       \
        static bool g_test_reg_##fixture##_##name = []() {                      \
            ::debug::test::test_registry::instance().register_test(             \
                #fixture, #name, &debug_test_factory_##fixture##_##name);           \
            return true;                                                        \
        }();                                                                    \
    }                                                                           \
    void fixture##_##name##_fixture_test::test_body()
```

| 产物 | 命名 | 说明 |
|---|---|---|
| 用例类 | `fixture_name_fixture_test` | 继承 `fixture` 而非 `test_case`，多一层继承 |
| 工厂函数 | `debug_test_factory_fixture_name`（匿名命名空间） | 返回 `new fixture_name_fixture_test()` |
| 注册变量 | `g_test_reg_fixture_name` | 静态初始化时注册 |
| 注册的套件名 | `#fixture` 字符串 | 即夹具类名，不是用例类名 |
| 宏尾 | `void fixture_name_fixture_test::test_body()` | 宏后直接接用例体的 `{ ... }` |

参数：`fixture` 是已定义的夹具类名，`name` 是用例名，两者都必须是标识符。

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| 同一夹具写多个 `DEBUG_TEST_F` | 每个用例一个独立对象，各自走一遍 `set_up`、`test_body`、`tear_down` | 工厂每次 `new`，见 [./test_runner.md §4.2](./test_runner.md) |
| 用例体访问夹具的非静态成员 | 用例开始前是 `set_up` 之后的状态，用例结束即丢弃 | 每用例新实例 |
| 夹具覆写 `tear_down` | 失败与异常路径也会补调，实现上可能调两次 | [./test_runner.md §5.2](./test_runner.md) |
| 想跨用例保留数据 | 用类静态成员或外部资源，实例成员不跨用例 | 上一行的独立对象语义 |

> ⚠️ 头文件注释写夹具"可在多个用例间共享状态"，按实现共享的是 `set_up`、`tear_down` 的行为定义。用例之间是不同的 `fixture_name_fixture_test` 对象，实例字段互不可见；跨用例共享改用静态成员或外部资源（与实现一致）。

> ⚠️ 只引 `<debug/test/test_fixture.h>` 时 `DEBUG_EXPECT_EQ` 一类宏不可用（编译期报未声明），断言宏定义在 `test_assertions.h`。引入 `<debug/test.hpp>` 或补一行 `#include <debug/test/test_assertions.h>`。

> ⚠️ 夹具的 `tear_down` 要能重复调用。用例体抛出标准异常时运行器会补调 `tear_down`，如果第一次 `tear_down` 自己抛了异常，运行器还会再调一次，见 [./test_runner.md §5.2](./test_runner.md)。

## 6. 旧版兼容接口

无。

## 7. 完整示例

带夹具的两个用例（已编译核对）：

```cpp
#include <debug/test/test_fixture.h>
#include <debug/test/test_assertions.h>   // 断言宏不在夹具头里，需单独引入
#include <iostream>
#include <vector>

// ① 夹具：准备一个可复用的容器
class vector_fixture : public debug::test::test_fixture {
public:
    void set_up() override {
        data_ = {1, 2, 3};
    }
    void tear_down() override {
        data_.clear();
    }
    std::vector<int> data_;
};

// ② 用例一：验证 set_up 填充的数据
DEBUG_TEST_F(vector_fixture, has_three_items) {
    DEBUG_EXPECT_EQ(data_.size(), 3u);
}

// ③ 用例二：验证改动不影响下一个用例
DEBUG_TEST_F(vector_fixture, mutations_do_not_leak) {
    data_.push_back(4);
    DEBUG_EXPECT_EQ(data_.size(), 4u);
}
```

两个用例会分别新建对象并各跑一次 `set_up`，因此 `mutations_do_not_leak` 看到的仍是 `{1, 2, 3}` 加自己的改动。

## 8. 常见问题

**夹具成员为什么每个用例都是初始值？** 运行器为每次执行 `new` 一个用例对象，用完即删，见 §5。这是隔离性设计，不是 bug。

**`DEBUG_TEST` 和 `DEBUG_TEST_F` 能混用同一个名字吗？** 生成的类名后缀不同（`_test` 对 `_fixture_test`），工厂和注册变量的拼接仍以夹具名或套件名加用例名构成，注意别让两组拼接结果重名，规则见 [./test_case.md §4.2](./test_case.md)。
