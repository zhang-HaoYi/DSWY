// ==============================================================================
// test_rhi_vk_buffer_pool.cpp — Vulkan 显存缓冲池 + 显存监视器测试（T4c 门禁）
//
// 覆盖（镜像 test_dx12_buffer_pool 用例语义，vk 侧按 release_storage 口径断言）：
//   1. acquire → release → retire → acquire 命中同一底层 buffer（复用计数）
//   2. release 后未 retire 前不得复用（延迟退役，提交序号门控）
//   3. 1KB/1MB 多尺寸各归各桶，跨尺寸不互借（2 幂分桶）
//   4. 显式 release 路径 + 统计口径守恒（stats 关键字）
//   5. 2 幂分桶共享（1500/2000 同落 2048 桶）
//   6. LRU 驻留预算（小预算下空闲超 cap 按 LRU 释放 VRAM，对象保留）
//   7. 溢出状态机纯函数（85/80 滞回 + 采样失败状态保持）
//   8. OOM 跨桶紧急驱逐 + 池纪元随物理驱逐递增
//   9. vk_vram_monitor 相对变化/自洽断言（分配 +N ⇒ used 恰 +N；used ≤ total）
//
// 运行环境：ctest 注册带 MYLIB_RHI_VK_VALIDATION=1。
// ==============================================================================

#include "debug/test.hpp"
#include "rhi/context.h"
#include "rhi/buffer_pool.h"
#include "rhi/vulkan/vk_backend.h"
#include "rhi/vulkan/vk_buffer_pool.h"
#include "rhi/vulkan/vk_context.h"
#include "rhi/vulkan/vk_device.h"
#include "rhi/vulkan/vk_resources.h"
#include "rhi/vulkan/vk_utils.h"
#include "rhi/vulkan/vk_vram_monitor.h"
#include "message/print.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace {

constexpr size_t KB = 1024;
constexpr size_t MB = 1024 * 1024;

using rhi::vulkan::vk_validation_error_count;
using rhi::vulkan::vk_validation_reset_counters;

void expect_validation_clean(const char* where) {
    const auto errs = vk_validation_error_count();
    DEBUG_EXPECT_EQ(errs, 0ull);
    if (errs != 0) {
        std::cout << "  [validation error @" << where << "] count=" << errs << "\n";
    }
}

class vk_buffer_pool_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        vk_validation_reset_counters();
        context_ = nullptr;
        device_.reset();
        pool_.reset();
        gpu_ready_ = false;

        try {
            context_ = rhi::context_factory::create(rhi::backend_type::vulkan);
        } catch (const std::exception& e) {
            std::cout << "  [SETUP-FAIL] create(vulkan): " << e.what() << "\n";
            return;
        }
        if (!context_ || !context_->initialize()) {
            print(MES::_war, "[vk_buffer_pool] Vulkan 上下文初始化失败，用例将 SKIP");
            if (context_) { context_->shutdown(); context_.reset(); }
            return;
        }
        device_ = context_->get_device();
        auto* vk_dev = dynamic_cast<rhi::vulkan::vk_device*>(device_.get());
        if (!vk_dev) return;
        pool_ = std::make_shared<rhi::vulkan::vk_buffer_pool>(vk_dev->get_core());
        pool_->reset();   // 测试隔离：清空遗留状态并复位统计
        gpu_ready_ = true;
    }

    void tear_down() override {
        // 先销毁池（回收池内 Vk 资源），再销毁设备/上下文（生命周期契约）
        pool_.reset();
        device_.reset();
        if (context_) {
            context_->shutdown();
            context_.reset();
        }
    }

    std::unique_ptr<rhi::context> context_;
    std::unique_ptr<rhi::device> device_;
    std::shared_ptr<rhi::vulkan::vk_buffer_pool> pool_;
    bool gpu_ready_ = false;
};

} // namespace

// ------------------------------------------------------------------------------
// 用例1：acquire → release → retire → acquire 命中同一底层 buffer
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_buffer_pool_fixture, acquire_release_reuse) {
    DEBUG_ASSERT_TRUE(gpu_ready_); if (!gpu_ready_) return;

    const size_t base_created = pool_->created_count();
    const size_t base_reused = pool_->reused_count();

    auto a = pool_->acquire(MB);
    DEBUG_EXPECT_TRUE(!!a.buffer);
    if (!a.buffer) return;
    rhi::buffer* ra = a.buffer.get();
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 1u);

    a = {};   // 析构 → 删除器归还 → pending 延迟退役
    DEBUG_EXPECT_EQ(pool_->pending_count(), 1u);

    pool_->retire_until(pool_->current_submit_seq());
    DEBUG_EXPECT_EQ(pool_->pending_count(), 0u);
    DEBUG_EXPECT_EQ(pool_->free_count(), 1u);

    auto b = pool_->acquire(MB);
    DEBUG_EXPECT_TRUE(b.buffer.get() == ra);
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 1u);
    DEBUG_EXPECT_EQ(pool_->reused_count(), base_reused + 1u);
    b = {};

    expect_validation_clean("acquire_release_reuse");
}

// ------------------------------------------------------------------------------
// 用例2：release 后未 retire 前不得复用（延迟退役，序号门控）
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_buffer_pool_fixture, deferred_release_no_reuse_before_retire) {
    DEBUG_ASSERT_TRUE(gpu_ready_); if (!gpu_ready_) return;

    const size_t base_created = pool_->created_count();

    auto a = pool_->acquire(MB);
    if (!a.buffer) return;
    rhi::buffer* ra = a.buffer.get();

    const uint64_t seq_before = pool_->current_submit_seq();
    pool_->advance_submit_seq();
    a = {};

    // 未 retire：不得复用 ra，必须新建
    auto b = pool_->acquire(MB);
    DEBUG_EXPECT_TRUE(b.buffer.get() != ra);
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 2u);

    // 序号未到不确认
    pool_->retire_until(seq_before);
    DEBUG_EXPECT_EQ(pool_->pending_count(), 1u);

    // 序号确认后才允许复用
    pool_->retire_until(pool_->current_submit_seq());
    DEBUG_EXPECT_EQ(pool_->pending_count(), 0u);
    auto c = pool_->acquire(MB);
    DEBUG_EXPECT_TRUE(c.buffer.get() == ra);
    b = {};
    c = {};

    expect_validation_clean("deferred_retire");
}

// ------------------------------------------------------------------------------
// 用例3：1KB / 1MB 各归各桶，跨尺寸不互借
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_buffer_pool_fixture, multi_size_buckets) {
    DEBUG_ASSERT_TRUE(gpu_ready_); if (!gpu_ready_) return;

    const size_t base_created = pool_->created_count();

    auto a = pool_->acquire(KB);
    auto b = pool_->acquire(MB);
    if (!a.buffer || !b.buffer) return;
    rhi::buffer* ra = a.buffer.get();
    rhi::buffer* rb = b.buffer.get();
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 2u);

    a = {};
    b = {};
    pool_->retire_until(pool_->current_submit_seq());

    auto a2 = pool_->acquire(KB);
    auto b2 = pool_->acquire(MB);
    DEBUG_EXPECT_TRUE(a2.buffer.get() == ra);
    DEBUG_EXPECT_TRUE(b2.buffer.get() == rb);

    // 2KB 请求命中 2KB 桶（新建），不得复用 1KB/1MB 桶
    a2 = {};
    b2 = {};
    pool_->retire_until(pool_->current_submit_seq());
    auto d = pool_->acquire(2u * KB);
    DEBUG_EXPECT_TRUE(d.buffer.get() != ra);
    DEBUG_EXPECT_TRUE(d.buffer.get() != rb);
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 3u);
    d = {};

    expect_validation_clean("multi_size_buckets");
}

// ------------------------------------------------------------------------------
// 用例4：显式 release 路径 + 统计口径守恒
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_buffer_pool_fixture, explicit_release_and_stats) {
    DEBUG_ASSERT_TRUE(gpu_ready_); if (!gpu_ready_) return;

    const size_t base_created = pool_->created_count();
    const size_t base_reused = pool_->reused_count();
    const size_t base_bytes = pool_->total_bytes();

    auto a = pool_->acquire(MB);
    DEBUG_EXPECT_TRUE(!!a.buffer);
    if (!a.buffer) return;
    rhi::buffer* ra = a.buffer.get();
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 1u);

    // 显式 release（按值语义：必须 move 转移所有权）
    pool_->release(std::move(a));
    DEBUG_EXPECT_EQ(pool_->pending_count(), 1u);
    DEBUG_EXPECT_TRUE(!a.buffer);
    DEBUG_EXPECT_EQ(pool_->free_count(), 0u);   // 未 retire 不可复用

    pool_->retire_until(pool_->current_submit_seq());
    DEBUG_EXPECT_EQ(pool_->pending_count(), 0u);
    DEBUG_EXPECT_EQ(pool_->free_count(), 1u);
    DEBUG_EXPECT_EQ(pool_->total_bytes(), base_bytes + MB);

    auto b = pool_->acquire(MB);
    DEBUG_EXPECT_TRUE(b.buffer.get() == ra);
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 1u);
    DEBUG_EXPECT_EQ(pool_->reused_count(), base_reused + 1u);
    b = {};

    const std::string stats = pool_->stats_summary();
    DEBUG_EXPECT_TRUE(!stats.empty());
    DEBUG_EXPECT_TRUE(stats.find("created") != std::string::npos);
    DEBUG_EXPECT_TRUE(stats.find("reused") != std::string::npos);
    DEBUG_EXPECT_TRUE(stats.find("pending") != std::string::npos);
    DEBUG_EXPECT_TRUE(stats.find("free") != std::string::npos);
    DEBUG_EXPECT_TRUE(stats.find("evicted") != std::string::npos);

    expect_validation_clean("explicit_release_stats");
}

// ------------------------------------------------------------------------------
// 用例5：2 幂分桶共享（1500/2000 同落 2048 桶）
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_buffer_pool_fixture, power_of_two_bucket_sharing) {
    DEBUG_ASSERT_TRUE(gpu_ready_); if (!gpu_ready_) return;

    const size_t base_created = pool_->created_count();
    const size_t base_reused = pool_->reused_count();

    auto a = pool_->acquire(1500);
    DEBUG_EXPECT_TRUE(!!a.buffer);
    if (!a.buffer) return;
    rhi::buffer* ra = a.buffer.get();
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 1u);
    DEBUG_EXPECT_EQ(ra->get_size(), 2048u);   // 实际大小 = 桶大小

    a = {};
    pool_->retire_until(pool_->current_submit_seq());
    DEBUG_EXPECT_EQ(pool_->free_count(), 1u);

    auto b = pool_->acquire(2000);            // 同 2048 桶
    DEBUG_EXPECT_TRUE(!!b.buffer);
    if (!b.buffer) return;
    DEBUG_EXPECT_TRUE(b.buffer.get() == ra);
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 1u);
    DEBUG_EXPECT_EQ(pool_->reused_count(), base_reused + 1u);
    DEBUG_EXPECT_TRUE(b.buffer->get_size() >= 2000u);
    b = {};

    expect_validation_clean("power_of_two");
}

// ------------------------------------------------------------------------------
// 用例6：LRU 驻留预算 —— 小预算下空闲超 cap 按 LRU 释放 VRAM（对象保留）
// 4×1MB 归还 retire 后：驻留（有 VRAM）≤2，且幸存者为最后归还的两个；
// free_count 仍为 4（vk 用 release_storage 卸载，非物理 delete）
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_buffer_pool_fixture, lru_resident_budget_release) {
    DEBUG_ASSERT_TRUE(gpu_ready_); if (!gpu_ready_) return;

    // 每桶驻留预算 1MB ⇒ 1MB 桶 cap = max(2, 1MB/1MB) = 2
    pool_->set_bucket_vram_budget(1u * MB);

    const size_t base_created = pool_->created_count();
    const size_t base_evicted = pool_->evicted_count();
    const uint64_t base_gen = pool_->generation();

    rhi::buffer* raws[4] = {};
    for (int i = 0; i < 4; ++i) {
        auto t = pool_->acquire(MB);
        DEBUG_EXPECT_TRUE(!!t.buffer);
        if (!t.buffer) return;
        raws[i] = t.buffer.get();
        t = {};
    }
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 4u);
    DEBUG_EXPECT_EQ(pool_->pending_count(), 4u);

    pool_->retire_until(pool_->current_submit_seq());
    DEBUG_EXPECT_EQ(pool_->pending_count(), 0u);
    DEBUG_EXPECT_EQ(pool_->free_count(), 4u);            // 对象全保留
    DEBUG_EXPECT_EQ(pool_->evicted_count(), base_evicted); // 无物理驱逐
    DEBUG_EXPECT_EQ(pool_->generation(), base_gen);       // 放行复用不推纪元

    // 驻留 ≤ cap(2)：超预算者已 release_storage
    const size_t resident = pool_->resident_free_count(1u * MB);
    DEBUG_EXPECT_LE(resident, 2u);
    DEBUG_EXPECT_GE(resident, 1u);

    // 幸存者 = 最后归还的两个（LRU：先回池的先卸载）
    rhi::vulkan::vk_buffer* vk_raws[4] = {
        dynamic_cast<rhi::vulkan::vk_buffer*>(raws[0]),
        dynamic_cast<rhi::vulkan::vk_buffer*>(raws[1]),
        dynamic_cast<rhi::vulkan::vk_buffer*>(raws[2]),
        dynamic_cast<rhi::vulkan::vk_buffer*>(raws[3])};
    int resident_oldest = -1, resident_newest = -1;
    for (int i = 0; i < 4; ++i) {
        DEBUG_ASSERT_TRUE(vk_raws[i] != nullptr);
        if (!vk_raws[i]) return;
        if (!vk_raws[i]->is_storage_released()) {
            if (resident_oldest < 0) resident_oldest = i;
            resident_newest = i;
        }
    }
    // 驻留者必须来自最后归还的两个（raws[2]/raws[3]）
    DEBUG_EXPECT_TRUE(resident_oldest >= 2);
    DEBUG_EXPECT_TRUE(resident_newest >= 2);

    // 已卸载者复用时 ensure 恢复驻留（数值一致性前提：可重建）
    auto reuse = pool_->acquire(MB);
    DEBUG_EXPECT_TRUE(!!reuse.buffer);
    if (reuse.buffer) {
        auto* vk_reuse = dynamic_cast<rhi::vulkan::vk_buffer*>(reuse.buffer.get());
        DEBUG_ASSERT_TRUE(vk_reuse != nullptr);
        if (vk_reuse) {
            // 非溢出模式复用：无论此前是否被 LRU 卸载，复用时必须已恢复驻留
            DEBUG_EXPECT_FALSE(vk_reuse->is_overflow());
            DEBUG_EXPECT_FALSE(vk_reuse->is_storage_released());
        }
        reuse = {};
    }
    pool_->retire_until(pool_->current_submit_seq());

    expect_validation_clean("lru_resident_budget");
}

// ------------------------------------------------------------------------------
// 用例7：溢出状态机纯函数（85/80 滞回 + 采样失败状态保持）
// ------------------------------------------------------------------------------
DEBUG_TEST(vk_buffer_pool, overflow_state_machine_pure) {
    using P = rhi::vulkan::vk_buffer_pool;
    // 未激活：>=85 进入；<85 不进入
    DEBUG_EXPECT_FALSE(P::next_overflow_state(false, 0));
    DEBUG_EXPECT_FALSE(P::next_overflow_state(false, 84));
    DEBUG_EXPECT_TRUE(P::next_overflow_state(false, 85));
    DEBUG_EXPECT_TRUE(P::next_overflow_state(false, 100));
    // 激活中：<80 退出；>=80 滞回带内保持
    DEBUG_EXPECT_TRUE(P::next_overflow_state(true, 100));
    DEBUG_EXPECT_TRUE(P::next_overflow_state(true, 80));
    DEBUG_EXPECT_TRUE(P::next_overflow_state(true, 84));
    DEBUG_EXPECT_FALSE(P::next_overflow_state(true, 79));
    // 采样失败（-1）：状态保持（防失败脉冲借滞回自激振荡）
    DEBUG_EXPECT_TRUE(P::next_overflow_state(true, -1));
    DEBUG_EXPECT_FALSE(P::next_overflow_state(false, -1));
}

// ------------------------------------------------------------------------------
// 用例8：OOM 跨桶紧急驱逐 + 池纪元随物理驱逐递增
//   构造：只建 2MB 桶 ×2；1MB 桶 free 恒空（真实 OOM 前提）；
//   救援请求 1MB ⇒ 必须跨桶清 2MB 桶（改前只清同桶恒 no-op 的对照）
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_buffer_pool_fixture, oom_rescue_evicts_cross_bucket) {
    DEBUG_ASSERT_TRUE(gpu_ready_); if (!gpu_ready_) return;

    const size_t base_created = pool_->created_count();
    const size_t base_evicted = pool_->evicted_count();
    const uint64_t base_gen = pool_->generation();

    auto a = pool_->acquire(2u * MB);
    auto b = pool_->acquire(2u * MB);
    DEBUG_EXPECT_TRUE(!!a.buffer && !!b.buffer);
    if (!a.buffer || !b.buffer) return;
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 2u);

    a = {};
    b = {};
    pool_->retire_until(pool_->current_submit_seq());
    DEBUG_EXPECT_EQ(pool_->free_count(), 2u);
    DEBUG_EXPECT_EQ(pool_->generation(), base_gen);

    // 跨桶救援（请求 1MB）：清到 2MB 桶，到目标即停
    const auto rescued = pool_->emergency_evict_bucket(MB);
    DEBUG_EXPECT_TRUE(rescued.first >= 1u);
    DEBUG_EXPECT_TRUE(rescued.second >= 1u * MB);
    DEBUG_EXPECT_EQ(rescued.first, 1u);              // 1 个 2MB 即达标
    DEBUG_EXPECT_EQ(rescued.second, 2u * MB);        // 整桶记账，1 个已 ≥ 目标即停
    DEBUG_EXPECT_EQ(pool_->free_count(), 1u);        // 第二个 2MB 留存
    DEBUG_EXPECT_EQ(pool_->evicted_count(), base_evicted + 1u);
    DEBUG_EXPECT_EQ(pool_->generation(), base_gen + 1u);  // 物理驱逐 ⇒ 纪元 +1

    // 驱逐后 1MB 请求：1MB 桶仍空 ⇒ 走新建
    auto c = pool_->acquire(MB);
    DEBUG_EXPECT_TRUE(!!c.buffer);
    if (!c.buffer) return;
    DEBUG_EXPECT_EQ(pool_->created_count(), base_created + 3u);
    c = {};

    expect_validation_clean("oom_rescue");
}

// ------------------------------------------------------------------------------
// 用例9：vk_vram_monitor 相对变化/自洽断言
//   本机硬件 heapUsage 报告存在固定缺陷（恒 100%，用户确认）⇒ 断言以
//   自分配跟踪的相对变化为准：分配 +N ⇒ used 恰 +N；释放 ⇒ 回落；used ≤ total
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_buffer_pool_fixture, vram_monitor_relative_consistency) {
    DEBUG_ASSERT_TRUE(gpu_ready_); if (!gpu_ready_) return;

    auto* vk_dev = dynamic_cast<rhi::vulkan::vk_device*>(device_.get());
    DEBUG_ASSERT_TRUE(vk_dev != nullptr);
    rhi::vulkan::vk_vram_monitor mon(vk_dev->get_core());

    DEBUG_EXPECT_TRUE(mon.available());

    size_t total = 0, used = 0;
    DEBUG_EXPECT_TRUE(mon.query_usage(total, used));
    DEBUG_EXPECT_GT(total, 0u);            // 真实预算/堆容量
    DEBUG_EXPECT_LE(used, total);          // clamp 自洽

    const size_t baseline_used = used;

    // 分配 32MB：used 恰好 +32MB（自分配跟踪的确定性断言）
    auto big = vk_dev->create_buffer(32u * MB, rhi::buffer_type::storage,
                                     rhi::buffer_usage::storage_buffer,
                                     rhi::memory_property::device_local);
    DEBUG_ASSERT_TRUE(big != nullptr);
    if (!big) return;
    size_t total2 = 0, used2 = 0;
    DEBUG_EXPECT_TRUE(mon.query_usage(total2, used2));
    DEBUG_EXPECT_EQ(total2, total);                       // total 静态（同设备）
    DEBUG_EXPECT_GE(used2, baseline_used + 32u * MB);     // ≥（对齐分配粒度/其它并存分配）
    DEBUG_EXPECT_LE(used2, total2);

    // 释放：used 回落
    big.reset();
    size_t total3 = 0, used3 = 0;
    DEBUG_EXPECT_TRUE(mon.query_usage(total3, used3));
    DEBUG_EXPECT_EQ(total3, total);
    DEBUG_EXPECT_LE(used3, used2);
    DEBUG_EXPECT_LE(used3, total3);

    // 硬件原始报告（诊断口径；本机已知恒 100% 缺陷——仅打印不作断言）
    size_t hw_budget = 0, hw_usage = 0;
    if (mon.hardware_report(hw_budget, hw_usage)) {
        std::cout << "  [INFO] hardware_report budget=" << (hw_budget >> 20)
                  << "MB heapUsage=" << (hw_usage >> 20)
                  << "MB（本机已知固定缺陷：不入 used 口径）\n";
    }

    expect_validation_clean("vram_monitor");
}

// ------------------------------------------------------------------------------
// 主函数
// ------------------------------------------------------------------------------
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    print(MES::_inf, "=== Vulkan 显存缓冲池/监视器测试（T4c）===");
    return debug::test::run_all_tests(config);
}
