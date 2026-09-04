// test_dx12_buffer_pool.cpp —— DX12 显存缓冲池（Buffer池 + 延迟退役）单元测试
//
// 验证 dx12_buffer_pool 三要素（与 test_rhi_buffer_pool 用例语义一致）：
//   1. acquire → release → retire → acquire 命中同一底层 buffer（复用计数验证）
//   2. release 后未 retire 前 acquire 不得复用（延迟退役生效，提交序号门控）
//   3. 1KB/1MB/16MB 多尺寸请求各归各组，跨尺寸不互借
//
// DX12 无需窗口：直接创建上下文（GPU 选择失败自动回退 WARP），
// 初始化失败则用例 SKIP 而非失败（参照 test_rhi_buffer_pool 的 gpu_ready_ 模式）。

#include <debug/test.hpp>
#include "rhi/force_register_all.h"
#include "rhi/context.h"
#include "rhi/buffer_pool.h"
#include "rhi/directx12/dx12_context.h"
#include "rhi/directx12/dx12_staging_buffer.h"
#include "message/print.hpp"
#include <cstdint>
#include <memory>

namespace {

constexpr size_t KB = 1024;
constexpr size_t MB = 1024 * 1024;

// 夹具：初始化 DX12 上下文（无窗口）+ 显存缓冲池
class dx12_buffer_pool_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        context_ = nullptr;
        pool_ = nullptr;
        gpu_ready_ = false;

        rhi::directx12::force_register();

        context_ = rhi::context_factory::create(rhi::backend_type::directx12);
        if (!context_) {
            print(MES::_war, "[dx12_buffer_pool] DX12 上下文创建失败，用例将 SKIP");
            return;
        }
        if (!context_->initialize()) {
            context_.reset();
            print(MES::_war, "[dx12_buffer_pool] DX12 上下文初始化失败（无可用设备），用例将 SKIP");
            return;
        }
        auto* dx12_ctx = dynamic_cast<rhi::directx12::dx12_context*>(context_.get());
        if (!dx12_ctx || !dx12_ctx->get_dx12_device()) {
            context_.reset();
            print(MES::_war, "[dx12_buffer_pool] 无法获取 DX12 设备，用例将 SKIP");
            return;
        }
        pool_ = std::make_shared<rhi::directx12::dx12_buffer_pool>(dx12_ctx->get_dx12_device());
        // 测试隔离：清空上一用例遗留的空闲/pending 缓冲并复位统计
        pool_->reset();
        gpu_ready_ = true;
    }

    void tear_down() override {
        // 先销毁池（回收池内 COM 资源），再销毁上下文（设备）
        pool_.reset();
        context_.reset();
    }

    std::shared_ptr<rhi::context> context_;
    std::shared_ptr<rhi::directx12::dx12_buffer_pool> pool_;
    bool gpu_ready_ = false;
};

} // namespace

// 用例1：acquire → release → retire → acquire 命中同一底层 buffer
DEBUG_TEST_F(dx12_buffer_pool_fixture, acquire_release_reuse) {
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
    b = {};
}

// 用例2：release 后未 retire 前 acquire 不得复用；提交序号未确认不退役
DEBUG_TEST_F(dx12_buffer_pool_fixture, deferred_release_no_reuse_before_retire) {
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

// 用例3：1KB/1MB/16MB 各归各组，跨尺寸不互借
DEBUG_TEST_F(dx12_buffer_pool_fixture, multi_size_buckets) {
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

    // 同尺寸 re-acquire 各自命中原组缓冲
    auto a2 = pool_->acquire(KB);
    auto b2 = pool_->acquire(MB);
    auto c2 = pool_->acquire(16u * MB);
    DEBUG_EXPECT_EQ(a2.buffer.get(), ra);
    DEBUG_EXPECT_EQ(b2.buffer.get(), rb);
    DEBUG_EXPECT_EQ(c2.buffer.get(), rc);
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 3u);

    // 跨尺寸不互借：2KB 请求命中 2KB 组（新建），不得复用 1KB 组缓冲
    a2 = {};
    b2 = {};
    c2 = {};
    pool_->retire_until(pool_->current_submit_seq());
    auto d = pool_->acquire(2u * KB);
    DEBUG_EXPECT_NE(d.buffer.get(), ra);
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 4u);
    d = {};
}

// 用例4：显式 release 路径 + 统计口径守恒
//   - 显式调用 pool_->release(t)（而非仅靠 gpu_tensor 析构）→ 入 pending 延迟退役队列
//   - retire 后统计守恒：free_count / total_bytes / created_count / reused_count 符合预期
//   - stats_summary() 非空且包含 created/reused/pending/free 关键字
DEBUG_TEST_F(dx12_buffer_pool_fixture, explicit_release_and_stats) {
    if (!gpu_ready_) return;

    const size_t base_created = pool_->created_count();
    const size_t base_reused = pool_->reused_count();
    const size_t base_bytes = pool_->total_bytes();

    // acquire 1 块 → created +1
    auto a = pool_->acquire(MB);
    DEBUG_EXPECT_TRUE(!!a.buffer);
    if (!a.buffer) return;
    rhi::buffer* ra = a.buffer.get();
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 1u);

    // 显式 release（非仅靠析构）→ 缓冲入 pending 延迟退役队列。
    // 注意：release 按值传参，必须 std::move 转移所有权（拷贝传参会保留 a 自身
    // 引用，缓冲不会真正回池——语义与 test_gl_command_batch 的 release 用法一致）
    pool_->release(std::move(a));
    DEBUG_EXPECT_EQ(pool_->pending_count(), 1u);
    DEBUG_EXPECT_TRUE(!a.buffer);          // 移动后句柄已空
    DEBUG_EXPECT_EQ(pool_->free_count(), 0u);  // 未 retire 前不可复用

    // retire 后：缓冲退回空闲表，统计守恒
    pool_->retire_until(pool_->current_submit_seq());
    DEBUG_EXPECT_EQ(pool_->pending_count(), 0u);
    DEBUG_EXPECT_EQ(pool_->free_count(), 1u);
    DEBUG_EXPECT_EQ(pool_->total_bytes(), base_bytes + MB);  // 1MB 缓冲仍在池内

    // 同尺寸 re-acquire → 命中复用：reused +1、created 不变
    auto b = pool_->acquire(MB);
    DEBUG_EXPECT_EQ(b.buffer.get(), ra);
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 1u);
    DEBUG_EXPECT_EQ(pool_->reused_count(), base_reused + 1u);
    b = {};

    // stats_summary() 非空且包含统计关键字
    const std::string stats = pool_->stats_summary();
    DEBUG_EXPECT_TRUE(!stats.empty());
    DEBUG_EXPECT_TRUE(stats.find("created") != std::string::npos);
    DEBUG_EXPECT_TRUE(stats.find("reused") != std::string::npos);
    DEBUG_EXPECT_TRUE(stats.find("pending") != std::string::npos);
    DEBUG_EXPECT_TRUE(stats.find("free") != std::string::npos);
}

// 主函数：解析框架参数并运行全部用例
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    print(MES::_inf, "=== DX12 显存缓冲池测试 ===");
    return debug::test::run_all_tests(config);
}
