// tests/runtime/test_runtime_integration.cpp
// Runtime 集成测试：验证 Runtime + Memory + Thread 协同工作
#include "debug/test.hpp"
#include "runtime/runtime.hpp"
#include "runtime/memory/buffer_pool.hpp"
#include "runtime/thread_pool.hpp"
#include <atomic>
#include <vector>

class runtime_integration_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        runtime::Runtime::init({
            .core_threads = 4,
            .memory_budget = 1024 * 1024,
            .tokens = {
                {"ai_network", 512 * 1024},
                {"thread_pool", 128 * 1024}
            }
        });

        // Runtime::init 不接线 RuntimeConfig::core_threads（方案 §3：死配置不接线），
        // 因此这里显式初始化线程池，供 concurrent_allocation 使用。
        auto& pool = runtime::thread_pool::get_instance();
        if (!pool.is_initialized()) {
            pool.init(4, true, 8);
        }
    }
    void tear_down() override {
        // 先关线程池（等待任务完成），再关 Runtime 的内存分配器
        runtime::thread_pool::get_instance().shut_down();
        runtime::Runtime::shutdown();
    }
};

// 测试：通过 Runtime 访问令牌
DEBUG_TEST_F(runtime_integration_fixture, token_access) {
    auto& ai_token = runtime::Runtime::token("ai_network");
    DEBUG_EXPECT_STREQ(ai_token.name(), "ai_network");
    DEBUG_EXPECT_EQ(ai_token.budget(), 512u * 1024);

    void* ptr = ai_token.allocate(1024);
    DEBUG_EXPECT_NE(ptr, nullptr);
    DEBUG_EXPECT_EQ(ai_token.allocated(), 1024u);
}

// 测试：并发分配
DEBUG_TEST_F(runtime_integration_fixture, concurrent_allocation) {
    auto& ai_token = runtime::Runtime::token("ai_network");
    std::atomic<int> success_count{0};

    auto& pool = runtime::thread_pool::get_instance();
    std::vector<runtime::task_token<void>> futures;

    for (int i = 0; i < 10; ++i) {
        futures.push_back(pool.submit([&ai_token, &success_count] {
            void* ptr = ai_token.allocate(256);
            if (ptr) {
                success_count++;
                ai_token.deallocate(ptr, 256);
            }
        }));
    }

    for (auto& f : futures) {
        f.wait();
    }

    DEBUG_EXPECT_EQ(success_count.load(), 10);
}

// 测试：BufferPool 与 Runtime 协同
DEBUG_TEST_F(runtime_integration_fixture, buffer_pool_with_runtime) {
    auto& ai_token = runtime::Runtime::token("ai_network");
    runtime::memory::BufferPool pool(ai_token, 256, 8);

    std::vector<void*> buffers;
    for (int i = 0; i < 8; ++i) {
        void* buf = pool.get_buffer();
        DEBUG_EXPECT_NE(buf, nullptr);
        buffers.push_back(buf);
    }

    for (void* buf : buffers) {
        pool.release_buffer(buf);
    }

    DEBUG_EXPECT_EQ(pool.available_blocks(), 8u);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    int result = debug::test::run_all_tests();
    runtime::thread_pool::get_instance().shut_down();
    return result;
}
