// test_copy_isolate.cpp —— DX12 COPY vs DIRECT 上传/读回最小隔离实验（定位 DEVICE_REMOVED根因）
//
// 背景：L2-A 重构后 upload_buffer_to_gpu / download_buffer_from_gpu 改走三硬件队列中的 COPY 队列
// （dx12_command_pool(COPY) + create_command_buffer + ExecuteCommandLists(copy_queue) + wait_for_copy_gpu），
// 在真实 GPU 上触发 DXGI_ERROR_DEVICE_REMOVED；而 DIRECT/计算主链路正常。
//
// 本文件为【最小隔离实验】：一次只做一件事，绝不创建计算着色器派发器、不跑池化。
//
// 用法：
//   test_copy_isolate.exe copy     —— 走 device_->upload_buffer_to_gpu / download_buffer_from_gpu（新 COPY 队列路径）
//   test_copy_isolate.exe direct   —— 手工用 DIRECT 队列 + DIRECT 命令池 + staging upload/download（L2-A 之前写法）
//
// 若 copy 崩溃而 direct 正常 → 铁证 COPY 三队列路径代码回归；
// 若两者都崩 → 判环境/驱动 TDR。

#include <debug/test.hpp>
#include "rhi/force_register_all.h"
#include "rhi/context.h"
#include "rhi/directx12/dx12_context.h"
#include "rhi/directx12/dx12_device.h"
#include "rhi/directx12/dx12_command.h"
#include "rhi/directx12/dx12_staging_buffer.h"
#include "message/print.hpp"
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

constexpr size_t ELEM_COUNT = 256;
constexpr size_t BYTES = ELEM_COUNT * sizeof(float);

// 生成基准数据
std::vector<float> make_data() {
    std::vector<float> d(ELEM_COUNT);
    for (size_t i = 0; i < ELEM_COUNT; ++i) d[i] = static_cast<float>(i) * 0.5f;
    return d;
}

// 校验读回数据
bool verify(const std::vector<float>& dst, const std::vector<float>& src) {
    for (size_t i = 0; i < ELEM_COUNT; ++i) {
        if (std::abs(dst[i] - src[i]) > 1e-4f) {
            print(MES::_err, "[isolate] 数据校验失败 i={} dst={} src={}",
                  i, dst[i], src[i]);
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    // 模式：默认 copy；direct 走手工 DIRECT 队列对照
    std::string mode = (argc > 1) ? argv[1] : "copy";
    print(MES::_inf, "=== DX12 COPY 隔离实验: mode={} ===", mode);

    rhi::directx12::force_register();
    auto context = rhi::context_factory::create(rhi::backend_type::directx12);
    if (!context) {
        print(MES::_err, "[isolate] DX12 上下文创建失败");
        return 1;
    }
    if (!context->initialize()) {
        print(MES::_err, "[isolate] DX12 上下文初始化失败（可能无可用 GPU）");
        return 1;
    }
    auto* dx12_ctx = dynamic_cast<rhi::directx12::dx12_context*>(context.get());
    if (!dx12_ctx || !dx12_ctx->get_dx12_device()) {
        print(MES::_err, "[isolate] 无法获取 DX12 设备");
        return 1;
    }
    auto device = dx12_ctx->get_device();
    if (!device) {
        print(MES::_err, "[isolate] 无法创建设备");
        return 1;
    }

    print(MES::_inf, "[isolate] 已选择 GPU: {}", dx12_ctx->get_selected_gpu_name());

    // 双向暂存缓冲：GPU DEFAULT + UPLOAD + READBACK
    auto staging = device->create_staging_buffer(BYTES, rhi::buffer_type::storage,
                                                  rhi::staging_direction::bidirectional);
    if (!staging) {
        print(MES::_err, "[isolate] 创建暂存缓冲失败");
        return 1;
    }
    auto* st = dynamic_cast<rhi::directx12::dx12_staging_buffer*>(staging.get());
    if (!st) {
        print(MES::_err, "[isolate] staging dynamic_cast 失败");
        return 1;
    }

    const auto src = make_data();
    bool ok = false;

    if (mode == "copy_hand") {
        // ===== 手工 COPY 队列（同 DIRECT 结构，仅换 COPY 命令列表/队列/fence）=====
        // 用于区分：device 方法实现问题 vs COPY 队列基础问题
        void* mapped = st->map();
        if (!mapped) { print(MES::_err, "[isolate] map 失败"); return 1; }
        std::memcpy(mapped, src.data(), BYTES);
        st->unmap();

        rhi::directx12::dx12_command_pool pool(dx12_ctx->get_dx12_device(), dx12_ctx,
                                                D3D12_COMMAND_LIST_TYPE_COPY);
        auto up_buf = pool.create_command_buffer();
        auto* up_cmd = dynamic_cast<rhi::directx12::dx12_command_buffer*>(up_buf.get());
        up_cmd->begin();
        st->upload_to_gpu(up_cmd->get_command_list());
        up_cmd->end();
        ID3D12CommandList* up_lists[] = { up_cmd->get_command_list() };
        dx12_ctx->get_copy_command_queue()->ExecuteCommandLists(1, up_lists);
        if (!dx12_ctx->wait_for_copy_gpu(5000)) {
            print(MES::_err, "[isolate] COPY(手工) 上传等待超时/失败");
            return 1;
        }
        print(MES::_inf, "[isolate] COPY(手工) 上传成功");

        auto dn_buf = pool.create_command_buffer();
        auto* dn_cmd = dynamic_cast<rhi::directx12::dx12_command_buffer*>(dn_buf.get());
        dn_cmd->begin();
        st->download_from_gpu(dn_cmd->get_command_list());
        dn_cmd->end();
        ID3D12CommandList* dn_lists[] = { dn_cmd->get_command_list() };
        dx12_ctx->get_copy_command_queue()->ExecuteCommandLists(1, dn_lists);
        if (!dx12_ctx->wait_for_copy_gpu(5000)) {
            print(MES::_err, "[isolate] COPY(手工) 下载等待超时/失败");
            return 1;
        }

        std::vector<float> dst(ELEM_COUNT, -1.0f);
        ok = st->readback_data(dst.data(), BYTES, 0);
        print(MES::_inf, "[isolate] COPY(手工) 读回 readback_data={}", ok);
        ok = ok && verify(dst, src);
    } else if (mode == "direct") {
        // ===== DIRECT 队列手工作法（L2-A 之前写法）=====
        // 上传：map → memcpy → DIRECT上传列表（CopyBufferRegion）→ 提交DIRECT队列 → wait_for_gpu
        void* mapped = st->map();
        if (!mapped) { print(MES::_err, "[isolate] map 失败"); return 1; }
        std::memcpy(mapped, src.data(), BYTES);
        st->unmap();

        rhi::directx12::dx12_command_pool pool(dx12_ctx->get_dx12_device(), dx12_ctx,
                                                D3D12_COMMAND_LIST_TYPE_DIRECT);
        auto up_buf = pool.create_command_buffer();
        auto* up_cmd = dynamic_cast<rhi::directx12::dx12_command_buffer*>(up_buf.get());
        up_cmd->begin();
        st->upload_to_gpu(up_cmd->get_command_list());
        up_cmd->end();
        ID3D12CommandList* up_lists[] = { up_cmd->get_command_list() };
        dx12_ctx->get_command_queue()->ExecuteCommandLists(1, up_lists);
        if (!dx12_ctx->wait_for_gpu(5000)) {
            print(MES::_err, "[isolate] DIRECT 上传等待超时/失败");
            return 1;
        }
        print(MES::_inf, "[isolate] DIRECT 上传成功");

        // 读回：DIRECT下载列表（CopyBufferRegion）→ 提交DIRECT队列 → wait → readback
        auto dn_buf = pool.create_command_buffer();
        auto* dn_cmd = dynamic_cast<rhi::directx12::dx12_command_buffer*>(dn_buf.get());
        dn_cmd->begin();
        st->download_from_gpu(dn_cmd->get_command_list());
        dn_cmd->end();
        ID3D12CommandList* dn_lists[] = { dn_cmd->get_command_list() };
        dx12_ctx->get_command_queue()->ExecuteCommandLists(1, dn_lists);
        if (!dx12_ctx->wait_for_gpu(5000)) {
            print(MES::_err, "[isolate] DIRECT 下载等待超时/失败");
            return 1;
        }

        std::vector<float> dst(ELEM_COUNT, -1.0f);
        ok = st->readback_data(dst.data(), BYTES, 0);
        print(MES::_inf, "[isolate] DIRECT 读回 readback_data={}", ok);
        ok = ok && verify(dst, src);
    } else {
        // ===== COPY 队列路径（新 L2-A 三队列实现）=====
        // 带异常捕获 + 设备移除原因诊断
        try {
            ok = device->upload_buffer_to_gpu(staging.get(), src.data(), BYTES);
            print(MES::_inf, "[isolate] COPY 上传 upload_buffer_to_gpu={}", ok);
        } catch (const std::exception& e) {
            print(MES::_err, "[isolate] COPY 上传异常: {}", e.what());
            ok = false;
        }
        print(MES::_inf, "[isolate] COPY 上传后 GetDeviceRemovedReason=0x{:X}",
              static_cast<unsigned>(dx12_ctx->get_dx12_device()->GetDeviceRemovedReason()));

        std::vector<float> dst(ELEM_COUNT, -1.0f);
        bool dnl = false;
        try {
            dnl = device->download_buffer_from_gpu(staging.get(), dst.data(), BYTES);
        } catch (const std::exception& e) {
            print(MES::_err, "[isolate] COPY 下载异常: {}", e.what());
            dnl = false;
        }
        print(MES::_inf, "[isolate] COPY 读回 download_buffer_from_gpu={}", dnl);
        print(MES::_inf, "[isolate] COPY 下载后 GetDeviceRemovedReason=0x{:X}",
              static_cast<unsigned>(dx12_ctx->get_dx12_device()->GetDeviceRemovedReason()));
        ok = ok && dnl && verify(dst, src);
    }

    // 先释放资源再关闭上下文（避免析构顺序问题干扰判定）
    staging.reset();
    device.reset();
    context.reset();

    print(MES::_inf, "[isolate] 结果: mode={} ==> {}", mode, ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}