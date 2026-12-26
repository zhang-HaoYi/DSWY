#pragma once

#include "../../config.hpp"

/// @file test_fixture.h
/// @brief 测试夹具基类与 DEBUG_TEST_F 宏

#include "test_case.h"

namespace debug::test {

/// @brief 测试夹具基类
/// 派生类可重写 set_up / tear_down，并在多个用例间共享状态
class DSWY_API test_fixture : public test_case {
public:
    ~test_fixture() override = default;
};

} // namespace debug::test

/// @brief 定义基于夹具的测试用例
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
