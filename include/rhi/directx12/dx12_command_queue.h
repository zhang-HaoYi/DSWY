#pragma once

/**
 * @file dx12_command_queue.h
 * @brief DX12 三硬件队列提交封装（L2-A）
 *
 * 提供 `dx12_submitter`：封装 DIRECT/COMPUTE/COPY 三条硬件队列 + 独立 fence，
 * 作为 rhi::submitter 的 DX 硬实现，供 command_queue 抽象门面按后端注入。
 *
 * ## 三队列重叠（就繁原则：DX 直接实现）
 *
 * - DIRECT（graphics+compute）：渲染/主计算路径，兼容既有提交
 * - COMPUTE：纯计算，可与 graphics/copy 并行
 * - COPY：上传/读回专用（dx12_device::upload/download 已接入）
 *
 * ## 跨队列 fence 衔接
 *
 * 上传→计算→读回流水：COPY signal → COMPUTE wait → 计算 signal → COPY wait，
 * 由本类自持的 cross-queue fence 完成（不依赖 context 私有的 DIRECT/COMPUTE/COPY fence）。
 *
 * ## 与 dispatcher batch 的关系
 *
 * dispatcher（compute_shader）的批次是后端无关的 recorded_command 快照
 * （含 GL 立即模式 custom lambda），DX 无法直接翻译为 ID3D12CommandList，
 * 因此生产路径的 batch_queue_ 一律走软实现 gl_submitter（提交即消费、零回归）。
 * dx12_submitter 面向底层三队列提交与 fence 衔接（上传=COPY、读回=COPY、计算=COMPUTE），
 * 接口方法提供 DX 语义下的合理默认，供三队列专项测试与后续异步重叠使用。
 */

#include "../command_queue.h"
#include "dx12_context.h"
#include "dx12_command.h"
#include "../../message/print.hpp"
#include <d3d12.h>
#include <wrl/client.h>
#include <memory>
#include <atomic>

namespace rhi {
namespace directx12 {

    /**
     * @brief DX12 三硬件队列提交者（rhi::submitter 的 DX 硬实现）
     */
    class dx12_submitter : public rhi::submitter {
    public:
        explicit dx12_submitter(dx12_context* context)
            : m_context(context) {
            // 自持跨队列衔接 fence（COPY→COMPUTE→COPY 流水用），与 context 的直接/计算/拷贝 fence 独立
            m_device = context ? context->get_dx12_device() : nullptr;
            if (m_device) {
                HRESULT hr = m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence));
                if (FAILED(hr)) {
                    print(MES::_err, "<DX12_CommandQueue> 创建衔接 fence 失败");
                }
            }
            m_fence_event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
            print(MES::_log, "<DX12_CommandQueue> 创建三硬件队列提交者 (DX12)");
        }

        ~dx12_submitter() override {
            if (m_fence_event) {
                CloseHandle(m_fence_event);
            }
            print(MES::_log, "<DX12_CommandQueue> 销毁三硬件队列提交者 (DX12)");
        }

        // ===== 三队列访问 =====
        ID3D12CommandQueue* direct_queue() const { return m_context ? m_context->get_command_queue() : nullptr; }
        ID3D12CommandQueue* compute_queue() const { return m_context ? m_context->get_compute_command_queue() : nullptr; }
        ID3D12CommandQueue* copy_queue() const { return m_context ? m_context->get_copy_command_queue() : nullptr; }

        // ===== submitter 接口实现（DX 语义合理默认） =====
        // submit：DX 硬件队列无"登记后取回执行"语义，命令列表须预先录制并单独 ExecuteCommandLists。
        // 该方法仅登记提交计数并返回成功，实际 GPU 执行由调用方通过三队列原语/device 路径完成。
        bool submit(command_batch /*batch*/) override {
            total_submitted_++;
            return true;
        }

        bool submit_recorder(command_recorder& /*recorder*/, const std::string& /*label*/,
                             int /*priority*/) override {
            // recorded_command 快照为后端无关（含 GL custom lambda），DX 无法直接翻译；
            // 返回 false，提示应走软实现或使用三队列的预录制 command buffer 路径。
            return false;
        }

        std::optional<command_batch> try_dequeue() override { return std::nullopt; }
        std::optional<command_batch> wait_dequeue(std::chrono::milliseconds) override { return std::nullopt; }
        void clear() override {}
        size_t get_pending_count() const override { return 0; }

        queue_statistics get_statistics() const override {
            return { 0, total_submitted_.load(), 0, 0 };
        }

        void wait_all() override {
            if (m_context) m_context->wait_for_gpu();
        }

        void set_batch_submit_callback(std::function<void()> /*cb*/) override {
            // DX 硬队列无"批次提交推进缓冲池序号"的 CPU 软语义，忽略
        }

        // ===== 跨队列 fence 衔接（上传→计算→读回流水）=====
        /**
         * @brief 执行 上传(COPY) → 计算(COMPUTE) → 读回(COPY) 完整流水，带 fence 衔接：
         * COPY signal → COMPUTE wait（确保上传完成后再计算）→ 计算 signal → COPY wait
         * （确保计算完成后再读回）→ COPY signal → CPU 等待全部完成。
         * @param copy_upload_list   COPY 队列上传命令列表（可空：跳过上传阶段）
         * @param compute_list       COMPUTE 队列计算命令列表（可空：跳过计算阶段）
         * @param copy_readback_list COPY 队列读回命令列表（可空：跳过读回阶段）
         * @return true 成功；false 失败
         * @note 三队列各自独立 fence 保证硬件并行，跨队列通过自持 fence 做依赖衔接，
         *       既实现重叠（上传与读回可并行），又保证数据依赖顺序（先传后算再读）。
         */
        bool submit_transfer_compute_readback(ID3D12GraphicsCommandList* copy_upload_list,
                                              ID3D12GraphicsCommandList* compute_list,
                                              ID3D12GraphicsCommandList* copy_readback_list) {
            if (!m_context || !m_fence) {
                print(MES::_err, "<DX12_CommandQueue> 衔接提交：上下文或 fence 无效");
                return false;
            }
            if (!copy_upload_list && !compute_list && !copy_readback_list) {
                print(MES::_war, "<DX12_CommandQueue> 衔接提交：无任何命令列表");
                return true;
            }

            UINT64 fv = 1; // 自持衔接 fence 当前值

            // 阶段一：COPY 上传 → signal
            if (copy_upload_list) {
                ID3D12CommandList* lists[] = { copy_upload_list };
                copy_queue()->ExecuteCommandLists(1, lists);
                copy_queue()->Signal(m_fence.Get(), fv);
                // COMPUTE 等待上传完成
                compute_queue()->Wait(m_fence.Get(), fv);
                ++fv;
            }

            // 阶段二：COMPUTE 计算 → signal
            if (compute_list) {
                ID3D12CommandList* lists[] = { compute_list };
                compute_queue()->ExecuteCommandLists(1, lists);
                compute_queue()->Signal(m_fence.Get(), fv);
                // COPY 等待计算完成（读回），DIRECT/主路径如需也同步等待
                copy_queue()->Wait(m_fence.Get(), fv);
                ++fv;
            }

            // 阶段三：COPY 读回 → signal
            if (copy_readback_list) {
                ID3D12CommandList* lists[] = { copy_readback_list };
                copy_queue()->ExecuteCommandLists(1, lists);
                copy_queue()->Signal(m_fence.Get(), fv);
                ++fv;
            }

            // CPU 等待全部完成
            ResetEvent(m_fence_event);
            const UINT64 final_value = fv - 1;
            HRESULT hr = m_fence->SetEventOnCompletion(final_value, m_fence_event);
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_CommandQueue> 衔接提交：SetEventOnCompletion失败");
                return false;
            }
            DWORD ret = WaitForSingleObject(m_fence_event, 10000);
            if (ret != WAIT_OBJECT_0) {
                print(MES::_err, "<DX12_CommandQueue> 衔接提交：CPU 等待 fence 超时");
                return false;
            }
            return true;
        }

        // ===== 单队列简易提交（测试/直传用）=====
        /**
         * @brief 在指定硬件队列上提交单条命令列表并等到其完成
         * @param type  DIRECT/COMPUTE/COPY
         * @param list  命令列表
         * @return true 成功
         */
        bool execute_and_wait(command_queue_type type, ID3D12GraphicsCommandList* list) {
            ID3D12CommandQueue* queue = (type == command_queue_type::compute) ? compute_queue()
                                       : (type == command_queue_type::copy) ? copy_queue()
                                       : direct_queue();
            if (!queue || !list) return false;
            ID3D12CommandList* lists[] = { list };
            queue->ExecuteCommandLists(1, lists);
            if (type == command_queue_type::compute) return m_context->wait_for_compute_gpu(5000);
            if (type == command_queue_type::copy) return m_context->wait_for_copy_gpu(5000);
            return m_context->wait_for_gpu(5000);
        }

    private:
        dx12_context* m_context;
        ComPtr<ID3D12Device> m_device;
        ComPtr<ID3D12Fence> m_fence;         ///< 跨队列衔接 fence
        HANDLE m_fence_event = nullptr;
        std::atomic<uint64_t> total_submitted_{0};
    };

    // 便捷别名：三队列命令队列（command_queue 门面持有 dx12_submitter）
    using dx12_command_queue = command_queue;

} // namespace directx12
} // namespace rhi