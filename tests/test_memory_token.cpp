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

// 测试：扩容预算增加可用量
DEBUG_TEST_F(memory_token_fixture, expand_budget_increases_available) {
    runtime::memory::MemoryToken token("test", 1024);
    DEBUG_EXPECT_EQ(token.available(), 1024u);
    bool ok = token.expand_budget(512);
    DEBUG_EXPECT_TRUE(ok);
    DEBUG_EXPECT_EQ(token.budget(), 1536u);
    DEBUG_EXPECT_EQ(token.available(), 1536u);
}

// 测试：子令牌扩容空间不够时，父令牌自动扩
DEBUG_TEST_F(memory_token_fixture, child_expand_cascades_to_parent) {
    runtime::memory::MemoryToken parent("parent", 1024);
    runtime::memory::MemoryToken child = parent.create_child("child", 256);
    // child.available() = 256，需要扩400，不够
    // parent.available() = 768，够
    bool ok = child.expand_budget(400);
    DEBUG_EXPECT_TRUE(ok);
    DEBUG_EXPECT_EQ(child.budget(), 656u);
    // parent 给了 child 400，parent.allocated_ = 256+400 = 656
    DEBUG_EXPECT_EQ(parent.available(), 368u);
}

// 测试：子令牌销毁后，父令牌预算恢复
DEBUG_TEST_F(memory_token_fixture, child_destroy_reclaims_budget) {
    runtime::memory::MemoryToken parent("parent", 1024);
    size_t parent_before = parent.available();
    {
        runtime::memory::MemoryToken child = parent.create_child("child", 512);
        DEBUG_EXPECT_EQ(parent.available(), parent_before - 512u);
    }
    // child 已销毁，预算应归还
    DEBUG_EXPECT_EQ(parent.available(), parent_before);
}

// 测试：子令牌有未释放的内存，析构时强制释放
DEBUG_TEST_F(memory_token_fixture, child_destroy_force_frees_memory) {
    runtime::memory::MemoryToken parent("parent", 1024);
    {
        runtime::memory::MemoryToken child = parent.create_child("child", 512);
        // 分配但不释放
        void* ptr = child.allocate(256);
        DEBUG_EXPECT_NE(ptr, nullptr);
        DEBUG_EXPECT_EQ(child.allocated(), 256u);
    }
    // child 析构：强制释放256字节，归还512字节budget
    DEBUG_EXPECT_EQ(parent.available(), 1024u);
}

// 测试：grandchild → child → parent 三级级联归还
DEBUG_TEST_F(memory_token_fixture, three_level_cascade_reclaim) {
    runtime::memory::MemoryToken grandparent("gp", 2048);
    {
        runtime::memory::MemoryToken parent = grandparent.create_child("p", 1024);
        {
            runtime::memory::MemoryToken child = parent.create_child("c", 512);
            // grandparent.available = 2048-1024 = 1024
            // parent.available = 1024-512 = 512
            DEBUG_EXPECT_EQ(grandparent.available(), 1024u);
            DEBUG_EXPECT_EQ(parent.available(), 512u);
        }
        // child 销毁，parent.available 恢复
        DEBUG_EXPECT_EQ(parent.available(), 1024u);
    }
    // parent 销毁，grandparent.available 恢复
    DEBUG_EXPECT_EQ(grandparent.available(), 2048u);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
