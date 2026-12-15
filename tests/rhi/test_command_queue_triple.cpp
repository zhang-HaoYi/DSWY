// test_command_queue_triple.cpp —— DX12 三硬件队列（DIRECT/COMPUTE/COPY）重叠专项测试（L2-A）
//
// 验证：
//   1. context 创建 DIRECT/COMPUTE/COPY 三条硬件队列，各配独立 fence
//   2. 上传/读回改走 COPY 队列（device->upload_buffer_to_gpu/download_buffer_from_gpu），数据正确
//   3. 三队列 fence 衔接：COPY signal → COMPUTE wait → 计算 signal → COPY wait（dx12_submitter），读回正确
//   4.（T1）dx12_submitter 真实实现：submit_recorder 真翻译 + 真提交到硬件队列、
//      try_dequeue/wait_dequeue 真出队（旧桩恒 false / 恒空 / 只计数）
//   5.（T1）三队列路由（draw→DIRECT、dispatch→COMPUTE、barrier/custom→默认队列可切 COPY）
//      与在飞登记语义：pending == 已提交未取回，排空后归零；队列满返回 false
//   6.（T1）dispatch 翻译的状态前置条件：未绑定计算 PSO 跳过并计数（D3D12 非法调用），
//      绑定真实 PSO 后真发射并执行
//
// DX12 无需窗口：直接创建上下文（GPU 选择失败自动回退 WARP），初始化失败则用例 SKIP 而非失败。

#include <debug/test.hpp>
#include "rhi/force_register_all.h"
#include "rhi/context.h"
#include "rhi/directx12/dx12_context.h"
#include "rhi/directx12/dx12_device.h"
#include "rhi/directx12/dx12_command_queue.h"
#include "rhi/directx12/dx12_staging_buffer.h"
#include "message/print.hpp"
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace {

constexpr size_t ELEM_COUNT = 256;
constexpr size_t BYTES = ELEM_COUNT * sizeof(float);

// 夹具：初始化 DX12 上下文（无窗口，三队列随之创建）
class dx12_triple_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        context_ = nullptr;
        gpu_ready_ = false;

        rhi::directx12::force_register();

        context_ = rhi::context_factory::create(rhi::backend_type::directx12);
        if (!context_) {
            print(MES::_war, "[command_queue_triple] DX12 上下文创建失败，用例将 SKIP");
            return;
        }
        if (!context_->initialize()) {
            context_.reset();
            print(MES::_war, "[command_queue_triple] DX12 上下文初始化失败（无可用设备），用例将 SKIP");
            return;
        }
        dx12_ctx_ = dynamic_cast<rhi::directx12::dx12_context*>(context_.get());
        if (!dx12_ctx_ || !dx12_ctx_->get_dx12_device()) {
            context_.reset();
            dx12_ctx_ = nullptr;
            print(MES::_war, "[command_queue_triple] 无法获取 DX12 设备，用例将 SKIP");
            return;
        }
        device_ = dx12_ctx_->get_device();
        if (!device_) {
            context_.reset();
            dx12_ctx_ = nullptr;
            print(MES::_war, "[command_queue_triple] 无法创建设备，用例将 SKIP");
            return;
        }
        gpu_ready_ = true;
    }

    void tear_down() override {
        // 先销毁设备/上下文依赖的资源，再销毁上下文（设备）
        device_.reset();
        context_.reset();
        dx12_ctx_ = nullptr;
    }

    std::shared_ptr<rhi::context> context_;
    rhi::directx12::dx12_context* dx12_ctx_ = nullptr;
    std::unique_ptr<rhi::device> device_;
    bool gpu_ready_ = false;
};

// 生成基准数据
std::vector<float> make_data() {
    std::vector<float> d(ELEM_COUNT);
    for (size_t i = 0; i < ELEM_COUNT; ++i) d[i] = static_cast<float>(i) * 0.5f;
    return d;
}

} // namespace

// 用例1：三硬件队列创建 + 各配独立 fence（无窗口初始化后即存在）
DEBUG_TEST_F(dx12_triple_fixture, three_queue_creation) {
    if (!gpu_ready_) return;

    DEBUG_EXPECT_TRUE(dx12_ctx_->get_command_queue() != nullptr);          // DIRECT
    DEBUG_EXPECT_TRUE(dx12_ctx_->get_compute_command_queue() != nullptr);  // COMPUTE
    DEBUG_EXPECT_TRUE(dx12_ctx_->get_copy_command_queue() != nullptr);     // COPY

    // 提交者封装三队列
    rhi::directx12::dx12_submitter sub(dx12_ctx_);
    DEBUG_EXPECT_TRUE(sub.direct_queue() != nullptr);
    DEBUG_EXPECT_TRUE(sub.compute_queue() != nullptr);
    DEBUG_EXPECT_TRUE(sub.copy_queue() != nullptr);

    // command_queue 抽象门面可按后端注入 dx12_submitter 后值持有使用
    rhi::command_queue q(std::make_unique<rhi::directx12::dx12_submitter>(dx12_ctx_));
    DEBUG_EXPECT_TRUE(q.get_submitter() != nullptr);
}

// 用例2：上传/读回改走 COPY 队列，数据正确（COPY 队列独立提交 + COPY 命令列表承载复制）
DEBUG_TEST_F(dx12_triple_fixture, upload_readback_via_copy_queue) {
    if (!gpu_ready_) return;

    auto staging = device_->create_staging_buffer(BYTES, rhi::buffer_type::storage,
                                                  rhi::staging_direction::bidirectional);
    DEBUG_EXPECT_TRUE(!!staging);
    if (!staging) return;

    const auto src = make_data();
    DEBUG_EXPECT_TRUE(device_->upload_buffer_to_gpu(staging.get(), src.data(), BYTES));

    std::vector<float> dst(ELEM_COUNT, -1.0f);
    DEBUG_EXPECT_TRUE(device_->download_buffer_from_gpu(staging.get(), dst.data(), BYTES));

    // 上传 → 读回路径一致（COPY 队列上传默认缓冲 → CPU 读回）
    for (size_t i = 0; i < ELEM_COUNT; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(dst[i], src[i], 1e-4f);
    }
}

// 用例3：三队列 fence 衔接（COPY signal → COMPUTE wait → 计算 signal → COPY wait）
// 通过 dx12_submitter::submit_transfer_compute_readback 完整执行上传→计算→读回流水。
DEBUG_TEST_F(dx12_triple_fixture, fence_handshake_upload_compute_readback) {
    if (!gpu_ready_) return;

    // 双向暂存缓冲：上传到其 GPU 默认缓冲，读回来自同一 GPU 缓冲
    auto staging = device_->create_staging_buffer(BYTES, rhi::buffer_type::storage,
                                                  rhi::staging_direction::bidirectional);
    DEBUG_EXPECT_TRUE(!!staging);
    if (!staging) return;
    auto* st = dynamic_cast<rhi::directx12::dx12_staging_buffer*>(staging.get());
    DEBUG_EXPECT_TRUE(st != nullptr);
    if (!st) return;

    const auto src = make_data();
    void* mapped = st->map();
    DEBUG_EXPECT_TRUE(mapped != nullptr);
    if (!mapped) return;
    std::memcpy(mapped, src.data(), BYTES);
    st->unmap();

    // COMPUTE 队列状态转换列表（COMPUTE 允许 TRANSITION，负责上传/读回前的状态切换）
    rhi::directx12::dx12_command_pool trans_pool(dx12_ctx_->get_dx12_device(), dx12_ctx_,
                                                 D3D12_COMMAND_LIST_TYPE_COMPUTE);
    auto trans_buf = trans_pool.create_command_buffer();
    auto* trans_cmd = dynamic_cast<rhi::directx12::dx12_command_buffer*>(trans_buf.get());
    trans_cmd->begin();
    st->transition_upload(trans_cmd->get_command_list());      // UA → COPY_DEST（供上传）
    trans_cmd->end();

    // COPY 队列：上传列表（无 TRANSITION，仅 CopyBufferRegion）
    rhi::directx12::dx12_command_pool copy_pool(dx12_ctx_->get_dx12_device(), dx12_ctx_,
                                                D3D12_COMMAND_LIST_TYPE_COPY);
    auto upload_buf = copy_pool.create_command_buffer();
    auto* upload_cmd = dynamic_cast<rhi::directx12::dx12_command_buffer*>(upload_buf.get());
    upload_cmd->begin();
    st->upload_to_gpu_copy_only(upload_cmd->get_command_list());
    upload_cmd->end();

    // COMPUTE 队列：上传后转读回状态（COPY_DEST → UA → COPY_SOURCE，供读回）
    auto trans2_buf = trans_pool.create_command_buffer();
    auto* trans2_cmd = dynamic_cast<rhi::directx12::dx12_command_buffer*>(trans2_buf.get());
    trans2_cmd->begin();
    st->transition_back_uav_from_copy_dest(trans2_cmd->get_command_list()); // COPY_DEST → UA
    st->transition_readback(trans2_cmd->get_command_list());                // UA → COPY_SOURCE
    trans2_cmd->end();

    // 提交 COMPUTE 预转换，确保 GPU buffer 上传前处于 COPY_DEST
    {
        ID3D12CommandList* t_lists[] = { trans_cmd->get_command_list() };
        dx12_ctx_->get_compute_command_queue()->ExecuteCommandLists(1, t_lists);
        if (!dx12_ctx_->wait_for_compute_gpu(5000)) { print(MES::_err, "[triple] 预转换失败"); return; }
    }

    // COPY 队列：读回列表（无 TRANSITION，仅 CopyBufferRegion）
    auto readback_buf = copy_pool.create_command_buffer();
    auto* readback_cmd = dynamic_cast<rhi::directx12::dx12_command_buffer*>(readback_buf.get());
    readback_cmd->begin();
    st->download_from_gpu_copy_only(readback_cmd->get_command_list());
    readback_cmd->end();

    // 三队列衔接提交：COPY 上传 → COMPUTE（转读回态）→ COPY 读回
    rhi::directx12::dx12_submitter sub(dx12_ctx_);
    bool ok = sub.submit_transfer_compute_readback(upload_cmd->get_command_list(),
                                                   trans2_cmd->get_command_list(),
                                                   readback_cmd->get_command_list());
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;

    // CPU 等待全部完成后读回校验
    std::vector<float> dst(ELEM_COUNT, -1.0f);
    DEBUG_EXPECT_TRUE(st->readback_data(dst.data(), BYTES, 0));
    for (size_t i = 0; i < ELEM_COUNT; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(dst[i], src[i], 1e-4f);
    }
}

// 用例4（T1）：submitter 真实实现 —— submit_recorder 真翻译 + 真提交到硬件队列，
// try_dequeue/wait_dequeue 真出队（旧桩：submit 只计数、submit_recorder 恒 false、
// try_dequeue/wait_dequeue 恒空）。
DEBUG_TEST_F(dx12_triple_fixture, submitter_translates_and_executes) {
    if (!gpu_ready_) return;

    rhi::command_queue q(std::make_unique<rhi::directx12::dx12_submitter>(dx12_ctx_));
    auto* sub = dynamic_cast<rhi::directx12::dx12_submitter*>(q.get_submitter());
    DEBUG_EXPECT_TRUE(sub != nullptr);
    if (!sub) return;

    // 空队列：非阻塞/阻塞出队均无批次（不是「恒空」——提交后即可取回）
    DEBUG_EXPECT_TRUE(!q.try_dequeue());
    DEBUG_EXPECT_TRUE(!q.wait_dequeue(std::chrono::milliseconds(20)));
    DEBUG_EXPECT_EQ(q.get_pending_count(), size_t{0});

    int custom_hits = 0;
    rhi::command_recorder rec;
    rec.begin();
    rec.record_barrier();
    rec.record_custom("t1_custom_probe", [&custom_hits] { ++custom_hits; });
    rec.end();

    // ① submit_recorder 真翻译路径（旧桩恒 false ⇒ 此处必须为 true）
    DEBUG_EXPECT_TRUE(q.submit_recorder(rec, "t1_translate_batch"));

    // ② 真翻译证据：resource_barrier → DX12 ResourceBarrier；custom 回调立即执行
    DEBUG_EXPECT_EQ(sub->translated_count(rhi::command_type::resource_barrier), uint64_t{1});
    DEBUG_EXPECT_EQ(sub->translated_count(rhi::command_type::custom), uint64_t{1});
    DEBUG_EXPECT_EQ(custom_hits, 1);
    DEBUG_EXPECT_EQ(sub->submit_count_to(rhi::command_queue_type::graphics), uint64_t{1});

    // ③ 真提交证据：自持 fence 已 Signal 且 GPU 已消化（wait_all 等 fence 全值）
    q.wait_all();
    DEBUG_EXPECT_TRUE(sub->last_signal_value() > 0);
    DEBUG_EXPECT_TRUE(sub->completed_fence_value() >= sub->last_signal_value());

    // ④ 在飞登记可取回（旧桩 try_dequeue 恒空 ⇒ 此处必须取到批次）
    auto got = q.try_dequeue();
    DEBUG_EXPECT_TRUE(got.has_value());
    if (got) DEBUG_EXPECT_EQ(got->label, std::string("t1_translate_batch"));

    const auto st = q.get_statistics();
    DEBUG_EXPECT_EQ(st.total_submitted, uint64_t{1});
    DEBUG_EXPECT_EQ(st.total_executed, uint64_t{1});
    DEBUG_EXPECT_EQ(q.get_pending_count(), size_t{0});   // 排空后归零

    // ⑤ 批次提交回调（旧桩忽略 ⇒ 现在每成功提交一批调用一次）
    int cb_hits = 0;
    sub->set_batch_submit_callback([&cb_hits] { ++cb_hits; });
    rhi::command_recorder rec2;
    rec2.begin();
    rec2.record_barrier();
    rec2.end();
    DEBUG_EXPECT_TRUE(q.submit_recorder(rec2, "t1_cb_batch"));
    DEBUG_EXPECT_EQ(cb_hits, 1);
    q.wait_all();
    auto got2 = q.try_dequeue();
    DEBUG_EXPECT_TRUE(got2.has_value());
}

// 用例5（T1）：三队列路由 + 在飞登记/出队/容量/清空 语义
DEBUG_TEST_F(dx12_triple_fixture, queue_routing_and_pending_semantics) {
    if (!gpu_ready_) return;

    rhi::directx12::dx12_submitter sub(dx12_ctx_);

    // ① 默认队列 = DIRECT：barrier 批路由到 graphics 队列
    rhi::command_recorder rec;
    rec.begin();
    rec.record_barrier();
    rec.end();
    DEBUG_EXPECT_TRUE(sub.submit_recorder(rec, "route_default"));
    DEBUG_EXPECT_EQ(sub.submit_count_to(rhi::command_queue_type::graphics), uint64_t{1});

    // ② 默认队列切到 COPY：barrier 批路由到 copy 队列（COPY 列表只发 0 条屏障，合法）
    sub.set_default_queue(rhi::command_queue_type::copy);
    DEBUG_EXPECT_TRUE(sub.default_queue() == rhi::command_queue_type::copy);
    rhi::command_recorder rec2;
    rec2.begin();
    rec2.record_barrier();
    rec2.end();
    DEBUG_EXPECT_TRUE(sub.submit_recorder(rec2, "route_copy"));
    DEBUG_EXPECT_EQ(sub.submit_count_to(rhi::command_queue_type::copy), uint64_t{1});
    DEBUG_EXPECT_EQ(sub.submit_count_to(rhi::command_queue_type::graphics), uint64_t{1});

    // ③ 在飞登记：未取回前 pending == 已提交数（DX 侧 pending = 在飞登记，非待执行 CPU 工作）
    const auto st_before = sub.get_statistics();
    DEBUG_EXPECT_EQ(st_before.pending_count, size_t{2});
    DEBUG_EXPECT_EQ(st_before.total_submitted, uint64_t{2});

    // ④ 阻塞出队（fence 完成后返回）×2，排空后 pending == 0、total_executed == 2
    auto b1 = sub.wait_dequeue(std::chrono::milliseconds(5000));
    DEBUG_EXPECT_TRUE(b1.has_value());
    auto b2 = sub.wait_dequeue(std::chrono::milliseconds(5000));
    DEBUG_EXPECT_TRUE(b2.has_value());
    DEBUG_EXPECT_EQ(sub.get_pending_count(), size_t{0});
    const auto st_after = sub.get_statistics();
    DEBUG_EXPECT_EQ(st_after.total_executed, uint64_t{2});

    // ⑤ 容量：队列已满返回 false（真失败路径，非「只计数恒真」）
    // 注：变量名避开 `small`——Windows SDK rpcndr.h 有 `#define small char`
    rhi::directx12::dx12_submitter capped(dx12_ctx_, 2);
    rhi::command_recorder r1;
    r1.begin();
    r1.record_barrier();
    r1.end();
    rhi::command_recorder r2;
    r2.begin();
    r2.record_barrier();
    r2.end();
    rhi::command_recorder r3;
    r3.begin();
    r3.record_barrier();
    r3.end();
    DEBUG_EXPECT_TRUE(capped.submit_recorder(r1, "cap1"));
    DEBUG_EXPECT_TRUE(capped.submit_recorder(r2, "cap2"));
    DEBUG_EXPECT_FALSE(capped.submit_recorder(r3, "cap3"));   // 已满 ⇒ 拒绝
    DEBUG_EXPECT_EQ(capped.get_pending_count(), size_t{2});

    // ⑥ clear() 丢弃登记，之后可继续提交；再排空归零
    capped.clear();
    DEBUG_EXPECT_EQ(capped.get_pending_count(), size_t{0});
    DEBUG_EXPECT_TRUE(capped.submit_recorder(r3, "cap_after_clear"));
    capped.wait_all();
    auto drained = capped.wait_dequeue(std::chrono::milliseconds(5000));
    DEBUG_EXPECT_TRUE(drained.has_value());
    DEBUG_EXPECT_EQ(capped.get_pending_count(), size_t{0});
}

// 用例6（T1）：dispatch 翻译的状态前置条件 —— 未绑定计算 PSO 跳过并计数；
// 绑定真实计算管线后真发射并执行（无 PSO 的 Dispatch 是 D3D12 非法调用，
// 原样发射会触发调试层错误/设备移除，故按 README 对照表的前置条件处理）。
DEBUG_TEST_F(dx12_triple_fixture, dispatch_translation_state_guard) {
    if (!gpu_ready_) return;

    rhi::command_queue q(std::make_unique<rhi::directx12::dx12_submitter>(dx12_ctx_));
    auto* sub = dynamic_cast<rhi::directx12::dx12_submitter*>(q.get_submitter());
    DEBUG_EXPECT_TRUE(sub != nullptr);
    if (!sub) return;

    // ① 未绑定状态：dispatch 被跳过并计数（不发射无 PSO 调用），但仍按内容路由到 COMPUTE
    rhi::command_recorder rec;
    rec.begin();
    rec.record_dispatch(1, 1, 1);
    rec.end();
    DEBUG_EXPECT_TRUE(q.submit_recorder(rec, "dispatch_unbound"));
    DEBUG_EXPECT_EQ(sub->translated_count(rhi::command_type::dispatch), uint64_t{0});
    DEBUG_EXPECT_EQ(sub->skipped_count(rhi::command_type::dispatch), uint64_t{1});
    DEBUG_EXPECT_EQ(sub->submit_count_to(rhi::command_queue_type::compute), uint64_t{1});
    q.wait_all();
    DEBUG_EXPECT_TRUE(sub->completed_fence_value() >= sub->last_signal_value());
    auto b0 = q.try_dequeue();
    DEBUG_EXPECT_TRUE(b0.has_value());

    // ② 绑定真实计算状态后：dispatch 真翻译并执行（管线创建失败则 SKIP 本子项）
    auto cs_shader = device_->create_shader(
        "[numthreads(1,1,1)]\nvoid main() { }\n", "main");
    auto cs_layout = device_->create_pipeline_layout();
    if (!cs_shader || !cs_layout) {
        print(MES::_war, "[command_queue_triple] 无资源计算着色器/布局创建失败，② 子项 SKIP");
        return;
    }
    auto cs_pipeline = device_->create_compute_pipeline(cs_shader.get(), cs_layout.get());
    auto* dx12_cs = dynamic_cast<rhi::directx12::dx12_compute_pipeline*>(cs_pipeline.get());
    auto* dx12_layout = dynamic_cast<rhi::directx12::dx12_pipeline_layout*>(cs_layout.get());
    if (!cs_pipeline || !dx12_cs || !dx12_layout) {
        print(MES::_war, "[command_queue_triple] 计算管线创建失败（DX12 需 cs_5_0 可编译源），② 子项 SKIP");
        return;
    }

    sub->bind_compute_state_for_translation(dx12_cs, dx12_layout);
    rhi::command_recorder rec2;
    rec2.begin();
    rec2.record_dispatch(1, 1, 1);
    rec2.end();
    DEBUG_EXPECT_TRUE(q.submit_recorder(rec2, "dispatch_bound"));
    DEBUG_EXPECT_EQ(sub->translated_count(rhi::command_type::dispatch), uint64_t{1});
    DEBUG_EXPECT_EQ(sub->skipped_count(rhi::command_type::dispatch), uint64_t{1});   // ① 的计数不变

    q.wait_all();
    DEBUG_EXPECT_TRUE(sub->completed_fence_value() >= sub->last_signal_value());
    auto b1 = q.try_dequeue();
    DEBUG_EXPECT_TRUE(b1.has_value());
    DEBUG_EXPECT_EQ(q.get_pending_count(), size_t{0});

    // 管线状态在断言完成前保持存活（绑定的是裸指针）
    sub->bind_compute_state_for_translation(nullptr, nullptr);
}

// 主函数：解析框架参数并运行全部用例
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    print(MES::_inf, "=== DX12 三硬件队列测试 ===");
    return debug::test::run_all_tests(config);
}