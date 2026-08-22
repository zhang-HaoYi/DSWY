// tests/test_memory_allocator.cpp
#include "debug/test.hpp"
#include "runtime/memory/memory_allocator.hpp"

class memory_allocator_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        runtime::memory::MemoryAllocator::init({ .total_budget = 1024 * 1024 });
    }
    void tear_down() override {
        runtime::memory::MemoryAllocator::shutdown();
    }
};

// 测试：创建令牌
DEBUG_TEST_F(memory_allocator_fixture, create_token) {
    auto token = runtime::memory::MemoryAllocator::create_token("test", 1024);
    DEBUG_EXPECT_STREQ(token.name(), "test");
    DEBUG_EXPECT_EQ(token.budget(), 1024u);
}

// 测试：全局分配
DEBUG_TEST_F(memory_allocator_fixture, global_allocate) {
    void* ptr = runtime::memory::MemoryAllocator::allocate(256);
    DEBUG_EXPECT_NE(ptr, nullptr);
    runtime::memory::MemoryAllocator::deallocate(ptr, 256);
}

// 测试：通过令牌分配
DEBUG_TEST_F(memory_allocator_fixture, token_allocation) {
    auto token = runtime::memory::MemoryAllocator::create_token("test", 1024);
    void* ptr = token.allocate(512);
    DEBUG_EXPECT_NE(ptr, nullptr);
    DEBUG_EXPECT_EQ(token.allocated(), 512u);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
