// test_command_queue_triple.cpp —— DX12 三硬件队列（DIRECT/COMPUTE/COPY）重叠专项测试（L2-A）
//
// 验证：
//   1. context 创建 DIRECT/COMPUTE/COPY 三条硬件队列，各配独立 fence
//   2. 上传/读回改走 COPY 队列（device->upload_buffer_to_gpu/download_buffer_from_gpu），数据正确
//   3. 三队列 fence 衔接：COPY signal → COMPUTE wait → 计算 signal → COPY wait（dx12_submitter），读回正确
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
#include <cstdint>
#include <memory>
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

// 主函数：解析框架参数并运行全部用例
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    print(MES::_inf, "=== DX12 三硬件队列测试 ===");
    return debug::test::run_all_tests(config);
}