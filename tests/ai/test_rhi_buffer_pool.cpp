// test_rhi_buffer_pool.cpp —— RHI 显存缓冲池（Buffer池 + 延迟释放）单元测试
//
// 验证 gl_buffer_pool 三要素：
//   1. acquire → release → retire → acquire 命中同一底层 buffer（计数验证，代次递增）
//   2. release 后未 retire 前 acquire 不得复用（延迟退役生效，提交序号门控）
//   3. 1KB/1MB/16MB 多尺寸请求各归各桶，跨尺寸不互借
//
// 注：runtime 模块已有 tests/test_buffer_pool.cpp（内存池测试），
//     本文件命名 test_rhi_buffer_pool.cpp 以区分，注册为独立测试目标。

#include <debug/test.hpp>
#include "rhi/force_register_all.h"
#include "rhi/buffer_pool.h"
#include "rhi/opengl/gl_buffer_pool.h"
#include "AI/network/Compatible/compatible_gpu_backend.h"
#include "message/print.hpp"
#include <cstdint>

namespace {

constexpr size_t KB = 1024;
constexpr size_t MB = 1024 * 1024;

// 夹具：初始化 GL 上下文 + 经 gpu_device_manager 集成的缓冲池
class rhi_buffer_pool_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        AI::network::compatible::compatible_gpu_config cfg;
        cfg.preferred_backend = AI::network::gpu::gpu_backend_type::opengl;
        AI::network::compatible::compatible_gpu_manager::instance().initialize(cfg);

        auto pool_ptr = AI::network::compatible::compatible_gpu_manager::instance()
                            .get_backend().get_buffer_pool();
        pool_ = dynamic_cast<rhi::opengl::gl_buffer_pool*>(pool_ptr.get());
        gpu_ready_ = (pool_ != nullptr);
        if (!gpu_ready_) {
            print(MES::_war, "[rhi_buffer_pool] GPU 不可用或缓冲池未创建，用例将 SKIP");
            return;
        }
        // 测试隔离：清空上一用例遗留的空闲/pending 缓冲并复位统计
        pool_->reset();
    }

    rhi::opengl::gl_buffer_pool* pool_ = nullptr;
    bool gpu_ready_ = false;
};

} // namespace

// 用例1：acquire → release → retire → acquire 命中同一底层 buffer
DEBUG_TEST_F(rhi_buffer_pool_fixture, acquire_release_reuse) {
    if (!gpu_ready_) return;

    const size_t base_created = pool_->created_count();
    const size_t base_reused = pool_->reused_count();

    auto a = pool_->acquire(MB);
    DEBUG_EXPECT_TRUE(!!a.buffer);
    if (!a.buffer) return;
    rhi::buffer* ra = a.buffer.get();
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 1u);

    a = {};  // gpu_tensor 析构 → 自定义删除器归还池 → pending 延迟退役队列
    DEBUG_EXPECT_EQ(pool_->pending_count(), 1u);

    pool_->retire_until(pool_->current_submit_seq());
    DEBUG_EXPECT_EQ(pool_->pending_count(), 0u);
    DEBUG_EXPECT_EQ(pool_->free_count(), 1u);

    auto b = pool_->acquire(MB);
    DEBUG_EXPECT_EQ(b.buffer.get(), ra);  // 命中同一底层 buffer
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 1u);  // 计数验证：未新建
    DEBUG_EXPECT_EQ(pool_->reused_count(), base_reused + 1u);
    DEBUG_EXPECT_EQ(pool_->get_generation(ra), 2u);  // 代次 +1，防 GPU 未读完即复用
    b = {};
}

// 用例2：release 后未 retire 前 acquire 不得复用；提交序号未确认不退役
DEBUG_TEST_F(rhi_buffer_pool_fixture, deferred_release_no_reuse_before_retire) {
    if (!gpu_ready_) return;

    const size_t base_created = pool_->created_count();

    auto a = pool_->acquire(MB);
    rhi::buffer* ra = a.buffer.get();

    const uint64_t seq_before = pool_->current_submit_seq();
    pool_->advance_submit_seq();  // 当前提交序号 → seq_before + 1
    a = {};                       // release 标记 release_seq = seq_before+1 入 pending

    // 未 retire：acquire 不得复用 ra，必须新建
    auto b = pool_->acquire(MB);
    DEBUG_EXPECT_NE(b.buffer.get(), ra);
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 2u);

    // 序号未到不确认：retire_until(seq_before) < release_seq
    pool_->retire_until(seq_before);
    DEBUG_EXPECT_EQ(pool_->pending_count(), 1u);

    // 序号确认后才允许复用
    pool_->retire_until(pool_->current_submit_seq());
    DEBUG_EXPECT_EQ(pool_->pending_count(), 0u);
    auto c = pool_->acquire(MB);
    DEBUG_EXPECT_EQ(c.buffer.get(), ra);
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 2u);
    b = {};
    c = {};
}

// 用例3：1KB/1MB/16MB 各归各桶，跨尺寸不互借
DEBUG_TEST_F(rhi_buffer_pool_fixture, multi_size_buckets) {
    if (!gpu_ready_) return;

    const size_t base_created = pool_->created_count();

    auto a = pool_->acquire(KB);
    auto b = pool_->acquire(MB);
    auto c = pool_->acquire(16u * MB);
    rhi::buffer* ra = a.buffer.get();
    rhi::buffer* rb = b.buffer.get();
    rhi::buffer* rc = c.buffer.get();
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 3u);

    a = {};
    b = {};
    c = {};
    pool_->retire_until(pool_->current_submit_seq());

    // 同尺寸 re-acquire 各自命中原桶缓冲
    auto a2 = pool_->acquire(KB);
    auto b2 = pool_->acquire(MB);
    auto c2 = pool_->acquire(16u * MB);
    DEBUG_EXPECT_EQ(a2.buffer.get(), ra);
    DEBUG_EXPECT_EQ(b2.buffer.get(), rb);
    DEBUG_EXPECT_EQ(c2.buffer.get(), rc);
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 3u);

    // 跨尺寸不互借：2KB 请求命中 2KB 桶（新建），不得复用 1KB 桶缓冲
    a2 = {};
    b2 = {};
    c2 = {};
    pool_->retire_until(pool_->current_submit_seq());
    auto d = pool_->acquire(2u * KB);
    DEBUG_EXPECT_NE(d.buffer.get(), ra);
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 4u);
    d = {};
}

// 主函数：解析框架参数并运行全部用例
int main(int argc, char** argv) {
    int n = rhi::force_register_all();
    print(MES::_inf, "[rhi_buffer_pool] 已注册 {} 个 GPU 后端", n);

    auto config = debug::test::init(&argc, argv);
    print(MES::_inf, "=== RHI 显存缓冲池测试 ===");
    return debug::test::run_all_tests(config);
}
