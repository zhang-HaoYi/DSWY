// tests/test_typed_pool.cpp
#include "debug/test.hpp"
#include "runtime/memory/typed_pool.hpp"
#include "runtime/memory/memory_token.hpp"

// 测试对象
struct test_object {
    int value;
    test_object(int v) : value(v) {}
};

class typed_pool_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        token_ = std::make_unique<runtime::memory::MemoryToken>("test", 1024 * 1024);
    }
    void tear_down() override {
        token_.reset();
    }
    std::unique_ptr<runtime::memory::MemoryToken> token_;
};

// 测试：创建和销毁对象
DEBUG_TEST_F(typed_pool_fixture, create_and_destroy) {
    runtime::memory::TypedPool<test_object> pool(*token_, 4);
    auto* obj = pool.create(42);
    DEBUG_EXPECT_NE(obj, nullptr);
    DEBUG_EXPECT_EQ(obj->value, 42);
    pool.destroy(obj);
}

// 测试：创建多个对象
DEBUG_TEST_F(typed_pool_fixture, multiple_objects) {
    runtime::memory::TypedPool<test_object> pool(*token_, 4);
    for (int i = 0; i < 8; ++i) {
        auto* obj = pool.create(i);
        DEBUG_EXPECT_NE(obj, nullptr);
        DEBUG_EXPECT_EQ(obj->value, i);
    }
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
