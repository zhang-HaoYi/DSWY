# test_case 开发手册

> 模块文件：`include/debug/test/test_case.h`（声明）+ `src/debug/test/test_registry.cpp`（实现）
> 职责：测试用例基类、用例工厂与自动注册表，以及 `DEBUG_TEST` 定义宏。
> 交叉链接：[../README.md](../README.md)、[../test.md](../test.md)、[./test_fixture.md](./test_fixture.md)、[./test_assertions.md](./test_assertions.md)、[./test_runner.md](./test_runner.md)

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

本模块定义用例的形状（`test_case`）与登记机制（`test_registry`），`DEBUG_TEST` 把"写一个用例"压缩成一行宏加一个函数体。分工：

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [./test_fixture.md](./test_fixture.md) | 夹具基类与 `DEBUG_TEST_F` | `test_fixture` 直接继承 `test_case` |
| [./test_assertions.md](./test_assertions.md) | 用例内的断言 | 失败结果写进运行器持有的 `test_result` |
| [./test_runner.md](./test_runner.md) | 按注册表执行用例 | 遍历 `test_registry::get_tests()` 并创建实例 |

设计要点：

1. 注册表是进程级单例，工厂函数指针列表按注册先后排列，不做去重、不做排序。
2. 用例对象由工厂创建、由运行器持有并销毁，注册表本身不持有对象。
3. `suite_name_`、`test_name_` 是公有字段，运行器创建实例后回填，供用例体自省。

## 2. 引入方式与依赖

```cpp
#include <debug/test/test_case.h>
```

头文件内部相对引入：

```text
test_case.h
├── <memory>  → 保留引入（头文件当前未直接使用智能指针）
├── <string>  → std::string
└── <vector>  → std::vector<test_info>
```

实现文件 `src/debug/test/test_registry.cpp` 只引入 `<debug/test/test_case.h>`。链接目标 `mylib_debug_test`。

## 3. 类型定义

### 3.1 class test_case

| 成员 | 类型 | 默认行为 | 说明 |
|---|---|---|---|
| 析构函数 | `virtual ~test_case() = default` | | 虚析构，经基类指针删除安全 |
| `set_up()` | `virtual void` | 空 | 每个用例执行前调用，夹具在此准备状态 |
| `tear_down()` | `virtual void` | 空 | 每个用例执行后调用，含失败路径，见 [./test_runner.md §5.2](./test_runner.md) |
| `test_body()` | `virtual void` | 纯虚 | 用例主体，由 `DEBUG_TEST` 生成的派生类实现 |
| `suite_name_` | `std::string` | 空 | 测试套件名，运行器回填 |
| `test_name_` | `std::string` | 空 | 测试用例名，运行器回填 |

### 3.2 test_factory 与 test_info

```cpp
using test_factory = test_case* (*)();

struct test_info {
    std::string suite_name;
    std::string test_name;
    test_factory factory;
};
```

| 字段 | 类型 | 说明 |
|---|---|---|
| `suite_name` | `std::string` | 套件名，`DEBUG_TEST` 传入的首个参数字符串化 |
| `test_name` | `std::string` | 用例名，第二个参数字符串化 |
| `factory` | `test_factory` | 返回 `new` 出的用例指针，所有权归调用方 |

### 3.3 class test_registry

| 成员 | 可见性 | 说明 |
|---|---|---|
| `instance()` | 公有静态 | 返回单例引用 |
| `register_test(...)` | 公有 | 追加一条 `test_info` |
| `get_tests()` | 公有 | 返回全部已注册测试的常引用 |
| `test_registry()` | 私有 | 默认构造，禁止外部建实例 |
| `tests_` | 私有 | `std::vector<test_info>` |

## 4. API 参考

### 4.1 test_case 虚函数

```cpp
virtual void set_up();
virtual void tear_down();
virtual void test_body() = 0;
```

| API | 调用时机 | 覆写要求 |
|---|---|---|
| `set_up` | 每个用例体之前，与实现一致的调用序列见 [./test_runner.md §5.2](./test_runner.md) | 可选 |
| `tear_down` | 用例体之后，失败与异常路径也会补调 | 可选，应能重复调用 |
| `test_body` | `set_up` 之后 | 必须实现 |

### 4.2 DEBUG_TEST 宏

```cpp
#define DEBUG_TEST(suite, name)                                                 \
    class suite##_##name##_test : public ::debug::test::test_case {             \
    public:                                                                     \
        void test_body() override;                                              \
    };                                                                          \
    namespace {                                                                 \
        ::debug::test::test_case* debug_test_factory_##suite##_##name() {           \
            return new suite##_##name##_test();                                 \
        }                                                                       \
        static bool g_test_reg_##suite##_##name = []() {                        \
            ::debug::test::test_registry::instance().register_test(             \
                #suite, #name, &debug_test_factory_##suite##_##name);               \
            return true;                                                        \
        }();                                                                    \
    }                                                                           \
    void suite##_##name##_test::test_body()
```

| 产物 | 命名 | 说明 |
|---|---|---|
| 用例类 | `suite_name_test` | 继承 `test_case`，声明 `test_body() override` |
| 工厂函数 | `debug_test_factory_suite_name`（匿名命名空间） | 返回 `new suite_name_test()` |
| 注册变量 | `g_test_reg_suite_name`（静态 `bool`） | 静态初始化时调用 `register_test` |
| 宏尾 | `void suite_name_test::test_body()` | 宏后直接接用例体的 `{ ... }` |

参数：`suite`、`name` 必须是标识符（宏内做 `##` 拼接与 `#` 字符串化），注册时记为字符串字面量。

### 4.3 test_registry

```cpp
static test_registry& instance();
void register_test(const std::string& suite, const std::string& name, test_factory factory);
const std::vector<test_info>& get_tests() const noexcept;
```

| API | 参数 | 返回 / 效果 |
|---|---|---|
| `instance` | 无 | 函数内静态对象，首次调用构造 |
| `register_test` | 套件名、用例名、工厂函数 | `tests_.push_back`，不去重不排序 |
| `get_tests` | 无 | `tests_` 的常引用 |

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| 同一套件名加用例名注册两次 | 两条都保留，运行器跑两遍 | `register_test` 只追加 |
| 跨编译单元的注册顺序 | 不保证，取决于各目标文件静态初始化顺序 | 注册发生在静态初始化阶段 |
| 工厂返回的对象 | 运行器用 `std::unique_ptr` 持有并释放 | [./test_runner.md §4.2](./test_runner.md) |
| `suite_name_`、`test_name_` 谁填 | 运行器创建实例后立即赋值 | 同上 |
| 用例实例复用 | 不复用，每跑一次 `new` 一个 | 工厂每次调用都 `new` |

> ⚠️ 两个 `DEBUG_TEST` 若拼接出的类名相同（例如同一文件里 `DEBUG_TEST(a, b_c)` 与 `DEBUG_TEST(a_b, c)` 都生成 `a_b_c_test`），编译期类名冲突。套件名与用例名的下划线组合要避开。

> ⚠️ 宏参数只接受标识符。`DEBUG_TEST(math, add<int>)` 这类写法在 `##` 拼接处编译失败。

> 💡 注册变量是静态对象。测试源文件若随静态库整体未被引用，链接器可能丢弃该目标文件，注册也就不会发生；把测试源文件直接编进测试可执行目标最稳妥。

## 6. 旧版兼容接口

无。

## 7. 完整示例

定义并手工检视注册表（已编译运行）：

```cpp
#include <debug/test/test_case.h>
#include <iostream>

// ① 定义用例，宏后直接接用例体
DEBUG_TEST(sample, works) {
    std::cout << "running " << suite_name_ << "." << test_name_ << "\n";
}

int main() {
    // ② 注册表已在 main 之前填好
    auto& reg = debug::test::test_registry::instance();
    std::cout << "count=" << reg.get_tests().size() << "\n";

    // ③ 手工创建并执行一个用例；名字回填平时由运行器做，手工执行需自己填
    for (const auto& info : reg.get_tests()) {
        debug::test::test_case* tc = info.factory();
        tc->suite_name_ = info.suite_name;
        tc->test_name_ = info.test_name;
        tc->set_up();
        tc->test_body();
        tc->tear_down();
        delete tc;
    }
    return 0;
}
```

预期输出：

```text
count=1
running sample.works
```

## 8. 常见问题

**运行器输出里的 `suite.test` 从哪来？** 是 `DEBUG_TEST` 两个参数字符串化后的拼接，格式为 `suite_name + "." + test_name`，见 [./test_runner.md §5.3](./test_runner.md)。

**能在运行期手动注册用例吗？** 能。构造 `test_info`（自备工厂函数）调 `test_registry::instance().register_test(...)`，`main` 里 `run_all_tests` 之前完成即可。

**`test_body` 抛异常算失败还是崩溃？** 标准异常被运行器记为失败并补 `tear_down`，细节见 [./test_runner.md §5.2](./test_runner.md)；Windows 下的 SEH 异常记为崩溃。
