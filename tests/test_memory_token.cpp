// tests/test_memory_token.cpp
#include "debug/test.hpp"
#include "runtime/memory/memory_token.hpp"

class memory_token_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// 测试：使用名称和预算创建令牌
DEBUG_TEST_F(memory_token_fixture, create_with_name_and_budget) {
    runtime::memory::MemoryToken token("test", 1024);
    DEBUG_EXPECT_STREQ(token.name(), "test");
    DEBUG_EXPECT_EQ(token.budget(), 1024u);
    DEBUG_EXPECT_EQ(token.allocated(), 0u);
    DEBUG_EXPECT_EQ(token.available(), 1024u);
}

// 测试：分配内存后可用量减少
DEBUG_TEST_F(memory_token_fixture, allocate_reduces_available) {
    runtime::memory::MemoryToken token("test", 1024);
    void* ptr = token.allocate(256);
    DEBUG_EXPECT_NE(ptr, nullptr);
    DEBUG_EXPECT_EQ(token.allocated(), 256u);
    DEBUG_EXPECT_EQ(token.available(), 768u);
    token.deallocate(ptr, 256);
}

// 测试：超过预算时返回空指针
DEBUG_TEST_F(memory_token_fixture, allocate_exceeds_budget_returns_null) {
    runtime::memory::MemoryToken token("test", 100);
    void* ptr = token.allocate(200);
    DEBUG_EXPECT_TRUE(ptr == nullptr);
}

// 测试：子令牌与父令牌共享预算
DEBUG_TEST_F(memory_token_fixture, create_child_shares_budget) {
    runtime::memory::MemoryToken parent("parent", 1024);
    size_t parent_before = parent.available();
    runtime::memory::MemoryToken child = parent.create_child("child", 512);
    DEBUG_EXPECT_EQ(parent.available(), parent_before - 512u);
    DEBUG_EXPECT_EQ(child.budget(), 512u);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
