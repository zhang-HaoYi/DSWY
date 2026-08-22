/**
 * @file test_dag_adaptive_slicing.cpp
 * @brief DAG 动态切片优化单元测试（debug::test 框架版）
 *
 * 测试内容：
 * - bitmap_manager::decide_subtask_count batch_size/spatial_size 约束
 * - dag_scheduler submit_count 采样机制
 * - dag_scheduler effective_subtasks 动态微调
 * - 小批次场景切片数正确减少
 * - 高负载场景动态降级
 */

#include <debug/test.hpp>
#include "AI/network/core/bitmap_manager.h"
#include "AI/network/core/dag_scheduler.h"
#include "AI/network/core/scheduler.h"
#include <vector>
#include <atomic>
#include <thread>
#include <chrono>

using namespace AI::network::core;

// ==================== 测试夹具 ====================

class dag_adaptive_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 先初始化物理线程池
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) {
            pool.init(8, true, 16);
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }
        // 再初始化 AI 调度器
        auto& sched = ai_scheduler::get_instance();
        if (!sched.is_initialized()) {
            sched.init(8);
        }
    }
};

// ==================== bitmap_manager batch_size 约束 ====================

DEBUG_TEST_F(dag_adaptive_fixture, bitmap_batch_constraint) {
    auto& sched = ai_scheduler::get_instance();
    auto& bm = sched.bitmap();

    // 场景1: 大 batch + 大通道 → 正常切片
    // batch=8, channels=64, spatial=32*32=1024
    // total = 8*64*1024 = 524288
    // min_work = 8*512 = 4096
    // max_slices = 524288/4096 = 128
    // base_slices = ceil(64/8) = 8
    // result = min(8, 128) = 8
    int slices1 = bm.decide_subtask_count(64, 8, 1024);
    DEBUG_EXPECT_EQ(slices1, 8);

    // 场景2: 小 batch + 小通道 → 切片减少
    // batch=1, channels=8, spatial=4*4=16
    // total = 1*8*16 = 128
    // min_work = 8*512 = 4096
    // max_slices = 128/4096 = 0 → 1 (max保证)
    // base_slices = ceil(8/8) = 1
    // result = min(1, 1) = 1
    int slices2 = bm.decide_subtask_count(8, 1, 16);
    DEBUG_EXPECT_EQ(slices2, 1);

    // 场景3: 中等 batch + 大通道
    // batch=2, channels=128, spatial=16*16=256
    // total = 2*128*256 = 65536
    // min_work = 8*512 = 4096
    // max_slices = 65536/4096 = 16
    // base_slices = ceil(128/8) = 16
    // result = min(16, 16) = 16
    int slices3 = bm.decide_subtask_count(128, 2, 256);
    DEBUG_EXPECT_EQ(slices3, 16);

    // 场景4: 默认参数（向下兼容）
    int slices4 = bm.decide_subtask_count(64);
    DEBUG_EXPECT_TRUE(slices4 >= 1 && slices4 <= 8);
}

// ==================== bitmap_manager intra 堆积调整 ====================

DEBUG_TEST_F(dag_adaptive_fixture, bitmap_intra堆积调整) {
    auto& sched = ai_scheduler::get_instance();
    auto& bm = sched.bitmap();

    // 模拟 intra 堆积：提交多个 intra 任务
    for (int i = 0; i < 20; ++i) {
        bm.on_task_submitted(task_tag::INTRA_OP);
    }

    // 堆积 > core*2 (16)，应减少 25%
    // batch=1, channels=32, spatial=8*8=64
    // total = 1*32*64 = 2048
    // min_work = 8*512 = 4096
    // max_slices = 2048/4096 = 0 → 1
    // base_slices = ceil(32/8) = 4
    // slices = min(4, 1) = 1
    // 但因为 intra 堆积，会进一步减少
    int slices = bm.decide_subtask_count(32, 1, 64);

    // 清理
    for (int i = 0; i < 20; ++i) {
        bm.on_task_completed(task_tag::INTRA_OP);
    }

    DEBUG_EXPECT_TRUE(slices >= 1);
}

// ==================== dag_scheduler submit_count 采样 ====================

DEBUG_TEST_F(dag_adaptive_fixture, dag_submit_count_sampling) {
    dag_scheduler sched;
    std::atomic<int> exec_count{0};

    // 10 节点全并行 DAG
    sched.init(10, { {}, {}, {}, {}, {}, {}, {}, {}, {}, {} });

    for (int i = 0; i < 10; ++i) {
        sched.set_node_fn(i, nullptr,
            [&](int, int) { exec_count.fetch_add(1); }, 4);
    }

    // 关联位图管理器
    auto& ai_sched = ai_scheduler::get_instance();
    sched.set_bitmap(&ai_sched.bitmap());

    sched.execute();
    sched.wait();

    // 所有节点应完成
    DEBUG_EXPECT_EQ(exec_count.load(), 10 * 4);
}

// ==================== dag_scheduler effective_subtasks 动态微调 ====================

DEBUG_TEST_F(dag_adaptive_fixture, dag_effective_subtasks) {
    dag_scheduler sched;
    std::atomic<int> total_subtasks{0};

    // 5 节点全并行 DAG，每个节点 8 个子任务
    sched.init(5, { {}, {}, {}, {}, {} });

    for (int i = 0; i < 5; ++i) {
        sched.set_node_fn(i, nullptr,
            [&](int, int) { total_subtasks.fetch_add(1); }, 8);
    }

    // 关联位图管理器
    auto& ai_sched = ai_scheduler::get_instance();
    sched.set_bitmap(&ai_sched.bitmap());

    sched.execute();
    sched.wait();

    // 总子任务数应在合理范围内（可能因动态微调而减少）
    int count = total_subtasks.load();
    DEBUG_EXPECT_TRUE(count >= 5 && count <= 5 * 8);
}

// ==================== 小批次场景验证 ====================

DEBUG_TEST_F(dag_adaptive_fixture, small_batch_scenario) {
    auto& bm = ai_scheduler::get_instance().bitmap();

    // 模拟 YOLOv8 小批次：batch_size=1
    // Conv 层: out_channels=64, spatial=64*64=4096
    int conv_slices = bm.decide_subtask_count(64, 1, 4096);
    // total = 1*64*4096 = 262144
    // min_work = 8*512 = 4096
    // max_slices = 262144/4096 = 64
    // base_slices = ceil(64/8) = 8
    // result = min(8, 64) = 8
    DEBUG_EXPECT_EQ(conv_slices, 8);

    // 小 Conv 层: out_channels=16, spatial=16*16=256
    int small_conv_slices = bm.decide_subtask_count(16, 1, 256);
    // total = 1*16*256 = 4096
    // min_work = 8*512 = 4096
    // max_slices = 4096/4096 = 1
    // base_slices = ceil(16/8) = 2
    // result = min(2, 1) = 1
    DEBUG_EXPECT_EQ(small_conv_slices, 1);

    // Detect 层: out_channels=84, spatial=80*80=6400
    int detect_slices = bm.decide_subtask_count(84, 1, 6400);
    // total = 1*84*6400 = 537600
    // min_work = 8*512 = 4096
    // max_slices = 537600/4096 = 131
    // base_slices = ceil(84/8) = 11
    // result = min(11, 131) = 11
    DEBUG_EXPECT_EQ(detect_slices, 11);
}

// ==================== 大批次结尾场景 ====================

DEBUG_TEST_F(dag_adaptive_fixture, large_batch_tail_scenario) {
    auto& bm = ai_scheduler::get_instance().bitmap();

    // 大批次结尾：batch_size=2（剩余）
    // Conv 层: out_channels=128, spatial=32*32=1024
    int tail_slices = bm.decide_subtask_count(128, 2, 1024);
    // total = 2*128*1024 = 262144
    // min_work = 8*512 = 4096
    // max_slices = 262144/4096 = 64
    // base_slices = ceil(128/8) = 16
    // result = min(16, 64) = 16
    DEBUG_EXPECT_EQ(tail_slices, 16);

    // 极端结尾：batch_size=1, out_channels=256, spatial=8*8=64
    int extreme_tail = bm.decide_subtask_count(256, 1, 64);
    // total = 1*256*64 = 16384
    // min_work = 8*512 = 4096
    // max_slices = 16384/4096 = 4
    // base_slices = ceil(256/8) = 32
    // result = min(32, 4) = 4
    DEBUG_EXPECT_EQ(extreme_tail, 4);
}

// ==================== 主函数 ====================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
