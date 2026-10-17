// test_dx12_buffer_pool.cpp —— DX12 显存缓冲池（Buffer池 + 延迟退役）单元测试
//
// 验证 dx12_buffer_pool 要素（与 test_rhi_buffer_pool 用例语义一致）：
//   1. acquire → release → retire → acquire 命中同一底层 buffer（复用计数验证）
//   2. release 后未 retire 前 acquire 不得复用（延迟退役生效，提交序号门控）
//   3. 1KB/1MB/16MB 多尺寸请求各归各组，跨尺寸不互借
//   4. 显式 release 路径 + 统计口径守恒
// T7 立修新增（2 幂分桶 + LRU 驻留上限 + OOM 救援）：
//   5. power_of_two_bucket_sharing：1500/2000 字节同落 2048 桶复用
//   6. lru_evict_over_budget：小预算下空闲超驻留上限按 LRU 物理驱逐
//   7. oom_rescue_evicts_free：【跨桶】紧急驱逐（P0-1 修正：请求桶 free 空时
//      必须清到其他桶，改前只清同桶恒 {0,0} = no-op）+ 池纪元随驱逐递增（P1-1）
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

    // stats_summary() 非空且包含统计关键字（T7 起新增 evicted 字段）
    const std::string stats = pool_->stats_summary();
    DEBUG_EXPECT_TRUE(!stats.empty());
    DEBUG_EXPECT_TRUE(stats.find("created") != std::string::npos);
    DEBUG_EXPECT_TRUE(stats.find("reused") != std::string::npos);
    DEBUG_EXPECT_TRUE(stats.find("pending") != std::string::npos);
    DEBUG_EXPECT_TRUE(stats.find("free") != std::string::npos);
    DEBUG_EXPECT_TRUE(stats.find("evicted") != std::string::npos);
}

// 用例5（T7）：2 幂分桶共享 —— 1500 与 2000 字节同落 2048 桶，同桶复用
//   旧「精确尺寸分组（4 字节对齐）」下 1500→1500、2000→2000 两桶不互借；
//   2 幂分桶后两者桶键均为 2048 ⇒ release+retire 后第二次 acquire 复用同指针
DEBUG_TEST_F(dx12_buffer_pool_fixture, power_of_two_bucket_sharing) {
    if (!gpu_ready_) return;

    const size_t base_created = pool_->created_count();
    const size_t base_reused = pool_->reused_count();

    auto a = pool_->acquire(1500);
    DEBUG_EXPECT_TRUE(!!a.buffer);
    if (!a.buffer) return;
    rhi::buffer* ra = a.buffer.get();
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 1u);
    // 缓冲实际大小 = 桶大小（>= 请求的最小 2 幂）
    DEBUG_EXPECT_EQ(ra->get_size(), 2048u);

    a = {};
    pool_->retire_until(pool_->current_submit_seq());
    DEBUG_EXPECT_EQ(pool_->free_count(), 1u);

    // 2000 字节请求（与 1500 同为 2048 桶）→ 命中复用同一底层缓冲
    auto b = pool_->acquire(2000);
    DEBUG_EXPECT_TRUE(!!b.buffer);
    if (!b.buffer) return;
    DEBUG_EXPECT_EQ(b.buffer.get(), ra);
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 1u);
    DEBUG_EXPECT_EQ(pool_->reused_count(), base_reused + 1u);
    DEBUG_EXPECT_TRUE(b.buffer->get_size() >= 2000u);  // 复用缓冲不小于请求
    b = {};
}

// 用例6（T7）：LRU 驻留上限 —— 小预算（1MB/桶）下空闲超 cap(2) 时按 LRU 物理驱逐
//   连续创建+归还 4 个 1MB 缓冲，retire 后 free_count ≤ 2、evicted ≥ 2，
//   且幸存者为最后归还的两个（驱逐的是最久未用者，而非「刚回池的」反 LRU）
DEBUG_TEST_F(dx12_buffer_pool_fixture, lru_evict_over_budget) {
    if (!gpu_ready_) return;

    // 测试钩子：每桶驻留预算压到 1MB ⇒ 1MB 桶上限 max(2, 1MB/1MB) = 2
    pool_->set_bucket_vram_budget(1u * MB);

    const size_t base_created = pool_->created_count();
    const size_t base_evicted = pool_->evicted_count();
    const uint64_t base_gen = pool_->generation();  // P1-1 池纪元基线

    rhi::buffer* raws[4] = {};
    for (int i = 0; i < 4; ++i) {
        auto t = pool_->acquire(MB);
        DEBUG_EXPECT_TRUE(!!t.buffer);
        if (!t.buffer) return;
        raws[i] = t.buffer.get();
        t = {};  // 归还 → pending（retire_raw 刷新 LRU 时戳，序 = 归还顺序）
    }
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 4u);
    DEBUG_EXPECT_EQ(pool_->pending_count(), 4u);
    // 未驱逐前纪元不动（acquire/release/retire 放行复用不推进纪元）
    DEBUG_EXPECT_EQ(pool_->generation(), base_gen);

    pool_->retire_until(pool_->current_submit_seq());
    DEBUG_EXPECT_EQ(pool_->pending_count(), 0u);
    // 超预算驱逐：4 个空闲 1MB > cap(2) ⇒ 物理回收 2 个
    DEBUG_EXPECT_EQ(pool_->free_count(), 2u);
    DEBUG_EXPECT_EQ(pool_->evicted_count(), base_evicted + 2u);
    // P1-1：每次物理 delete 递增池纪元（2 次驱逐 ⇒ +2）
    DEBUG_EXPECT_EQ(pool_->generation(), base_gen + 2u);
    DEBUG_EXPECT_EQ(pool_->total_bytes(), 2u * MB);

    // 幸存者 = 最后归还的两个（LRU 语义）；前两个已被物理 delete
    auto x = pool_->acquire(MB);
    auto y = pool_->acquire(MB);
    DEBUG_EXPECT_TRUE(!!x.buffer && !!y.buffer);
    if (!x.buffer || !y.buffer) return;
    DEBUG_EXPECT_NE(x.buffer.get(), y.buffer.get());
    const bool x_ok = (x.buffer.get() == raws[2]) || (x.buffer.get() == raws[3]);
    const bool y_ok = (y.buffer.get() == raws[2]) || (y.buffer.get() == raws[3]);
    DEBUG_EXPECT_TRUE(x_ok);
    DEBUG_EXPECT_TRUE(y_ok);
    // 复用不新建
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 4u);
    x = {};
    y = {};
}

// 用例7（T7 修复轮 P0-1）：OOM【跨桶】救援 —— obtain_raw 新建失败分支的可测部分。
//   真实 E_OUTOFMEMORY 无法确定性触发（依赖显存贴边），故直调 emergency_evict_bucket
//   验证跨桶语义。改前缺陷：进新建分支的前提就是请求桶 free 已空，旧实现只清同桶
//   ⇒ 真实 OOM 路径下驱逐恒 {0,0}、重试前未释放 1 字节（no-op）。本例构造：
//     · 1MB 请求桶 free 恒空（池每用例 reset，本例只分配过 2MB 桶）
//     · 2MB 桶留 2 个空闲 ⇒ 救援必须【跨桶】清到 2MB 桶
//     · 目标 = 请求桶大小 1MB：全局 LRU 释放 1 个（2MB）即达标 ⇒ 到目标即停
//   另验证 P1-1：物理驱逐递增池纪元（描述符缓存假命中防线的驱动源）。
DEBUG_TEST_F(dx12_buffer_pool_fixture, oom_rescue_evicts_free) {
    if (!gpu_ready_) return;

    const size_t base_created = pool_->created_count();
    const size_t base_evicted = pool_->evicted_count();
    const uint64_t base_gen = pool_->generation();

    // 只建 2MB 桶缓冲（×2）；1MB 桶从未出现 ⇒ free 中无请求桶条目（真实 OOM 前提）
    auto a = pool_->acquire(2u * MB);
    auto b = pool_->acquire(2u * MB);
    DEBUG_EXPECT_TRUE(!!a.buffer && !!b.buffer);
    if (!a.buffer || !b.buffer) return;
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 2u);

    a = {};
    b = {};
    pool_->retire_until(pool_->current_submit_seq());
    DEBUG_EXPECT_EQ(pool_->free_count(), 2u);
    DEBUG_EXPECT_EQ(pool_->generation(), base_gen);  // 放行复用不推进纪元

    // 紧急驱逐（请求 1MB）：跨桶清 2MB 桶——改前此处返回 {0,0}（no-op）
    const auto rescued = pool_->emergency_evict_bucket(MB);
    DEBUG_EXPECT_TRUE(rescued.first >= 1u);                  // 跨桶清到了别的桶
    DEBUG_EXPECT_TRUE(rescued.second >= 1u * MB);            // 累计释放 ≥ 请求桶大小
    DEBUG_EXPECT_EQ(rescued.first, 1u);                      // 1 个 2MB 已达标，到目标即停
    DEBUG_EXPECT_EQ(rescued.second, 2u * MB);
    DEBUG_EXPECT_EQ(pool_->free_count(), 1u);                // 第二个 2MB 留存
    DEBUG_EXPECT_EQ(pool_->evicted_count(), base_evicted + 1u);
    DEBUG_EXPECT_EQ(pool_->total_bytes(), 2u * MB);
    DEBUG_EXPECT_EQ(pool_->generation(), base_gen + 1u);     // P1-1：驱逐 ⇒ 纪元 +1

    // 驱逐后 1MB 请求：1MB 桶仍空（free 只剩 2MB 桶，跨尺寸不互借）⇒ 走新建
    auto c = pool_->acquire(MB);
    DEBUG_EXPECT_TRUE(!!c.buffer);
    if (!c.buffer) return;
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 3u);
    c = {};
}

// 主函数：解析框架参数并运行全部用例
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    print(MES::_inf, "=== DX12 显存缓冲池测试 ===");
    return debug::test::run_all_tests(config);
}
