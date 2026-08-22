// tests/test_buffer_pool.cpp
#include "debug/test.hpp"
#include "runtime/memory/buffer_pool.hpp"
#include "runtime/memory/memory_token.hpp"

class buffer_pool_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        token_ = std::make_unique<runtime::memory::MemoryToken>("test", 1024 * 1024);
    }
    void tear_down() override {
        token_.reset();
    }
    std::unique_ptr<runtime::memory::MemoryToken> token_;
};

// 测试：获取和释放缓冲区
DEBUG_TEST_F(buffer_pool_fixture, get_and_release_buffer) {
    runtime::memory::BufferPool pool(*token_, 256, 4);
    void* buf = pool.get_buffer();
    DEBUG_EXPECT_NE(buf, nullptr);
    pool.release_buffer(buf);
    DEBUG_EXPECT_EQ(pool.available_blocks(), 4u);
}

// 测试：预分配缓冲区
DEBUG_TEST_F(buffer_pool_fixture, preallocated_buffers) {
    runtime::memory::BufferPool pool(*token_, 256, 8);
    DEBUG_EXPECT_EQ(pool.total_blocks(), 8u);
    DEBUG_EXPECT_EQ(pool.available_blocks(), 8u);
}

// 测试：扩展池
DEBUG_TEST_F(buffer_pool_fixture, expand_pool) {
    runtime::memory::BufferPool pool(*token_, 256, 4);
    pool.expand(4);
    DEBUG_EXPECT_EQ(pool.total_blocks(), 8u);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
