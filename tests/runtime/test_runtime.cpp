// tests/test_runtime.cpp
#include "debug/test.hpp"
#include "runtime/runtime.hpp"

class runtime_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {
        runtime::Runtime::shutdown();
    }
};

// 测试：初始化和关闭
DEBUG_TEST_F(runtime_fixture, init_and_shutdown) {
    runtime::Runtime::init({
        .core_threads = 2,
        .memory_budget = 1024 * 1024
    });
    // 不崩溃即通过
}

// 测试：创建和访问令牌
DEBUG_TEST_F(runtime_fixture, create_token) {
    runtime::Runtime::init({
        .memory_budget = 1024 * 1024
    });
    runtime::Runtime::create_token("test", 512);
    auto& token = runtime::Runtime::token("test");
    DEBUG_EXPECT_STREQ(token.name(), "test");
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
