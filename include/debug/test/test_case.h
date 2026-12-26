#pragma once

#include "../../config.hpp"

/// @file test_case.h
/// @brief 测试用例基类与自动注册表

#include <memory>
#include <string>
#include <vector>

namespace debug::test {

/// @brief 测试用例基类
class DSWY_API test_case {
public:
    virtual ~test_case() = default;

    /// @brief 每个用例执行前的初始化（夹具复用）
    virtual void set_up() {}

    /// @brief 每个用例执行后的清理（夹具复用）
    virtual void tear_down() {}

    /// @brief 测试主体，由 DEBUG_TEST 宏生成的派生类实现
    virtual void test_body() = 0;

    std::string suite_name_;  ///< 测试套件名
    std::string test_name_;   ///< 测试用例名
};

/// @brief 测试用例工厂函数类型
using test_factory = test_case* (*)();

/// @brief 单个测试元数据
struct test_info {
    std::string suite_name;
    std::string test_name;
    test_factory factory;
};

/// @brief 测试注册表（单例）
class DSWY_API test_registry {
public:
    static test_registry& instance();

    /// @brief 注册一个测试用例
    void register_test(const std::string& suite, const std::string& name, test_factory factory);

    /// @brief 获取所有已注册测试
    const std::vector<test_info>& get_tests() const noexcept { return tests_; }

private:
    test_registry() = default;
    std::vector<test_info> tests_;
};

} // namespace debug::test

/// @brief 定义普通测试用例，自动注册到 test_registry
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
