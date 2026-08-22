// tests/test_arena.cpp
#include "debug/test.hpp"
#include "runtime/memory/arena.hpp"
#include "runtime/memory/memory_token.hpp"

class arena_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        token_ = std::make_unique<runtime::memory::MemoryToken>("test", 1024 * 1024);
    }
    void tear_down() override {
        token_.reset();
    }
    std::unique_ptr<runtime::memory::MemoryToken> token_;
};

// 测试：分配和重置
DEBUG_TEST_F(arena_fixture, allocate_and_reset) {
    runtime::memory::Arena arena(*token_, 1024);
    void* a = arena.allocate(256);
    void* b = arena.allocate(256);
    DEBUG_EXPECT_NE(a, nullptr);
    DEBUG_EXPECT_NE(b, nullptr);
    DEBUG_EXPECT_GT(arena.used(), 0u);
    arena.reset();
    DEBUG_EXPECT_EQ(arena.used(), 0u);
}

// 测试：多次分配
DEBUG_TEST_F(arena_fixture, multiple_allocations) {
    runtime::memory::Arena arena(*token_, 1024);
    for (int i = 0; i < 10; ++i) {
        void* ptr = arena.allocate(64);
        DEBUG_EXPECT_NE(ptr, nullptr);
    }
    DEBUG_EXPECT_GT(arena.used(), 0u);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
