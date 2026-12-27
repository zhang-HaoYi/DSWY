#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file dx12_command_queue.h
 * @brief DX12 三硬件队列提交封装（L2-A；T1：dx12_submitter 由桩修成真实实现）
 *
 * 提供 dx12_submitter：封装 DIRECT/COMPUTE/COPY 三条硬件队列 + 独立 fence，
 * 作为 rhi::submitter 的 DX 硬实现，供 command_queue 抽象门面按后端注入。
 *
 * ## T1 真实实现语义（与 gl_submitter 的差异，逐条见 README「command_type 对照表」）
 *
 * - submit(batch)：真提交——把 batch 的 recorded_command 真翻译为
 *   ID3D12GraphicsCommandList 命令并 Close，随后在路由到的硬件队列上
 *   ExecuteCommandLists + Signal(自持衔接 fence, 单调值)。上下文/设备/fence
 *   缺失或队列已满时返回 false（真失败路径，不再「只计数恒真」）。
 * - pending 登记语义：DX12 硬件队列没有「登记后取回再执行」的 CPU 排队语义
 *   （批次在 submit 时已执行），故 pending 队列保存的是在飞批次
 *   （已提交、尚未被 fence 确认完成/尚未取回归档）。
 * - try_dequeue()：非阻塞取出第一个 fence 已确认完成的批次并归档
 *   （total_executed++）；队列空或全部在飞未完成 → nullopt。
 * - wait_dequeue(timeout)：阻塞至有已完成批次、或超时返回 nullopt。
 *   GPU 完成不产生 cv 通知 ⇒ 以 2ms 切片轮询 fence（提交方 notify 会立即唤醒）。
 * - wait_all()：等待自持 fence 上全部已登记 Signal 完成（GPU 侧），
 *   并回收已释放的命令分配器（zombie 回收）；不消费 pending 登记
 *   （与 gl 的「等消费者排空」不同，差异已写入 README）。
 * - clear()：丢弃 pending 登记；未确认完成的批次转入 zombie 延迟释放
 *   （其命令分配器仍被 GPU 使用，禁止立即回池复用），GPU 已提交工作不受影响。
 *
 * ## 队列路由（route_batch）
 *
 * - 批内含 draw / draw_indexed → DIRECT（graphics）
 * - 否则含 dispatch → COMPUTE
 * - 否则（barrier / custom / 空批）→ set_default_queue() 指定的默认队列
 *   （默认 DIRECT；可设为 COPY 承载纯 copy/barrier 批）
 *
 * ## command_type 翻译面（与 gl_submitter 已支持集合逐项对照）
 *
 * GL 侧可执行集合 = command_executor::execute_command 的 switch
 * （command_queue.h:808-836）：draw / draw_indexed / dispatch / resource_barrier /
 * custom，其余走 default 告警。本类覆盖同一 5 项集合（5/5），逐项 DX12 翻译
 * 实现位置与其余 10 项「不适用」理由见 include/rhi/directx12/README.md 的
 * 「command_type → DX12 对照表」（T5 vk 侧以该表为基准口径）。
 *
 * ## 跨队列 fence 衔接
 *
 * - 上传→计算→读回流水：submit_transfer_compute_readback（COPY signal →
 *   COMPUTE wait → 计算 signal → COPY wait），与 context 的三队列 fence 独立。
 * - 全部 Signal 经 m_signal_mutex 串行分配与发射：fence 值分配序 == Signal 发射序，
 *   因此「completed ≥ v」蕴含所有 ≤v 的 Signal 已发射 ⇒ 跨队列 Wait(v) 不会被
 *   其它队列的更高值 Signal 提前满足（否则会出现「等上传完成被无关信号放行」的数据竞争）。
 *
 * ## 与 dispatcher batch 的关系
 *
 * dispatcher（compute_shader）的批次是后端无关的 recorded_command 快照
 * （含 GL 立即模式 custom lambda），生产路径的 batch_queue_ 一律走软实现
 * gl_submitter（提交即消费、零回归）。dx12_submitter 面向三队列真提交与
 * fence 衔接（上传=COPY、读回=COPY、计算=COMPUTE），其 pending 是在飞登记，
 * 不接入 command_executor 的 CPU 二次执行路径（那会重复执行已上 GPU 的批次）。
 */

#include "../command_queue.h"
#include "dx12_context.h"
#include "dx12_command.h"
#include "../../message/print.hpp"
// R3：本头的逐 dispatch / 逐 submit 热路径日志改走 RHI_TRACE（方案 §6 R3）。
// 包含序规则（硬性）：本头【自己直接无条件】包含宏层头 rhi_debug_config.h ——
// 不得依赖任何重头间接带入（statistics.h 一类根本不包含 debug_macros.h）。
// 关闭态该宏层头不拉 print.hpp，且所有 RHI_TRACE 展开为 ((void)0)。
#include "rhi/debug/rhi_debug_config.h"
#include <d3d12.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace directx12 {

    /**
     * @brief DX12 三硬件队列提交者（rhi::submitter 的 DX 硬实现，T1 真实化）
     *
     * 线程安全：submit / dequeue / 统计读取均加锁；custom 回调与 GPU 调用
     * （录制、ExecuteCommandLists、Signal）在不持 m_mutex 的情况下执行，
     * 避免回调内再次 submit 造成死锁。
     */
    class dx12_submitter : public rhi::submitter {
    public:
        /// command_type 枚举项数（command_queue.h 的 command_type，值 0..14 连续）
        static constexpr size_t k_command_type_count = 15;
        /// 默认在飞批次容量（与 gl_submitter 默认 64 一致）
        static constexpr size_t k_default_max_pending = 64;

        explicit dx12_submitter(dx12_context* context, size_t max_pending = k_default_max_pending)
            : m_context(context), m_max_pending(max_pending) {
            // 自持跨队列衔接 fence（上传→计算→读回流水 + submit 完成确认），与 context 的三队列 fence 独立
            m_device = context ? context->get_dx12_device() : nullptr;
            if (m_device) {
                HRESULT hr = m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence));
                if (FAILED(hr)) {
                    RHI_TRACE(info, "<DX12_CommandQueue> 创建衔接 fence 失败");
                    m_fence.Reset();
                }
            }
            m_fence_event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
            RHI_TRACE(info, "<DX12_CommandQueue> 创建三硬件队列提交者 (DX12), 在飞容量=" +
                  std::to_string(max_pending));
        }

        ~dx12_submitter() override {
            // 析构前等 GPU 消化完已 Signal 的批次（有界），再释放登记的命令缓冲
            // （命令分配器回池必须晚于 GPU 使用完毕）
            wait_for_own_fence(10000);
            {
                std::lock_guard<std::mutex> lk(m_mutex);
                m_pending.clear();
                m_zombies.clear();
            }
            if (m_fence_event) {
                CloseHandle(m_fence_event);
                m_fence_event = nullptr;
            }
            RHI_TRACE(info, "<DX12_CommandQueue> 销毁三硬件队列提交者 (DX12)");
        }

        // ===== 三队列访问 =====
        ID3D12CommandQueue* direct_queue() const { return m_context ? m_context->get_command_queue() : nullptr; }
        ID3D12CommandQueue* compute_queue() const { return m_context ? m_context->get_compute_command_queue() : nullptr; }
        ID3D12CommandQueue* copy_queue() const { return m_context ? m_context->get_copy_command_queue() : nullptr; }

        // ===== 队列路由与状态预绑定（T1 新增，非 submitter 纯虚面）=====
        /// 设置默认目标队列（仅作用于「既无 draw 也无 dispatch」的批次；默认 graphics=DIRECT）
        void set_default_queue(rhi::command_queue_type type) {
            std::lock_guard<std::mutex> lk(m_mutex);
            m_default_queue = type;
        }
        rhi::command_queue_type default_queue() const {
            std::lock_guard<std::mutex> lk(m_mutex);
            return m_default_queue;
        }

        /**
         * @brief 预绑定图形管线状态（供 draw/draw_indexed 翻译时使用）
         *
         * recorded_command 不携带 PSO/顶点缓冲载荷，而 D3D12 规定「无 PSO 的
         * DrawInstanced」为非法调用（调试层报错、驱动侧可能设备移除）。调用方在
         * submit 前经本接口提供状态，录制时由 submiter 先 SetPipelineState /
         * SetGraphicsRootSignature / IASetPrimitiveTopology 再翻译绘制命令。
         * 未绑定时绘制/调度命令跳过并计入 skipped（每类型告警一次）——
         * D3D12 规定无 PSO 的 Draw/Dispatch 为非法调用（调试层报错、驱动侧可能
         * 设备移除），不能把无状态的调用原样发射到硬件队列（README 对照表逐项说明）。
         */
        void bind_graphics_state_for_translation(dx12_graphics_pipeline* pipeline,
                                                 dx12_pipeline_layout* layout) {
            std::lock_guard<std::mutex> lk(m_mutex);
            m_gfx_pipeline = pipeline;
            m_gfx_layout = layout;
        }

        /// 预绑定计算管线状态（供 dispatch 翻译时使用；语义同上）
        void bind_compute_state_for_translation(dx12_compute_pipeline* pipeline,
                                                dx12_pipeline_layout* layout) {
            std::lock_guard<std::mutex> lk(m_mutex);
            m_cmp_pipeline = pipeline;
            m_cmp_layout = layout;
        }

        // ===== submitter 接口实现（T1：真实提交 / 真翻译 / 真出队）=====

        /**
         * @brief 提交命令批次：真翻译 + 真提交到对应硬件队列
         * @param batch 命令批次
         * @return true 提交并已 ExecuteCommandLists+Signal；false 上下文无效/队列已满/录制失败
         */
        bool submit(rhi::command_batch batch) override {
            rhi::command_queue_type target = rhi::command_queue_type::graphics;
            // ① 短锁：真失败路径（上下文/设备/fence 缺失）+ 容量 + 路由 + 批次登记号
            {
                std::lock_guard<std::mutex> lk(m_mutex);
                if (!m_context || !m_device || !m_fence) {
                    RHI_TRACE(info, "<DX12_CommandQueue> submit: 上下文/设备/衔接 fence 无效，批次被拒绝: " +
                          batch.label);
                    return false;
                }
                if (m_pending.size() + m_reserving >= m_max_pending) {
                    RHI_TRACE(info, "<DX12_CommandQueue> 队列已满，丢弃批次: " + batch.label);
                    return false;
                }
                target = route_batch_locked(batch);
                batch.batch_id = m_next_batch_id++;
                batch.submit_time = std::chrono::steady_clock::now();
                ++m_reserving;   // 占位：录制/提交期间不计入容量，完成后落账
            }

            // ② 录制：真翻译为 ID3D12GraphicsCommandList（custom 回调在此立即执行，不持锁）
            std::unique_ptr<rhi::command_buffer> recorded;
            try {
                recorded = record_batch(batch, target);
            } catch (const std::exception& e) {
                RHI_TRACE(info, std::string("<DX12_CommandQueue> 批次录制失败: ") + e.what() +
                      " (批次: " + batch.label + ")");
                std::lock_guard<std::mutex> lk(m_mutex);
                --m_reserving;
                return false;
            }
            if (!recorded) {
                std::lock_guard<std::mutex> lk(m_mutex);
                --m_reserving;
                return false;
            }

            auto* dx12cb = dynamic_cast<dx12_command_buffer*>(recorded.get());
            if (!dx12cb) {
                RHI_TRACE(info, "<DX12_CommandQueue> 批次录制结果非 DX12 命令缓冲: " + batch.label);
                std::lock_guard<std::mutex> lk(m_mutex);
                --m_reserving;
                return false;
            }

            // ③ 执行：路由队列 ExecuteCommandLists（D3D12 队列线程安全）
            ID3D12CommandQueue* queue = queue_of(target);
            if (!queue) {
                RHI_TRACE(info, "<DX12_CommandQueue> submit: 目标硬件队列无效: " + batch.label);
                std::lock_guard<std::mutex> lk(m_mutex);
                --m_reserving;
                return false;
            }
            ID3D12CommandList* lists[] = { dx12cb->get_command_list() };
            queue->ExecuteCommandLists(1, lists);

            // ④ Signal：值分配与发射在 m_signal_mutex 内串行（值序 == 发射序）
            const UINT64 fv = signal_on(queue);
            if (fv == 0) {
                RHI_TRACE(info, "<DX12_CommandQueue> submit: Signal 失败（批次已 Execute）: " + batch.label);
                // 命令列表可能已被 GPU 取用：转 zombie 延迟释放，禁止分配器立即回池复用
                std::lock_guard<std::mutex> lk(m_mutex);
                --m_reserving;
                in_flight zombie;
                zombie.batch = std::move(batch);
                zombie.fence_value = 0;                 // 0 = 永不完成，由析构有界等待后释放
                zombie.queue = target;
                zombie.cmd = std::move(recorded);
                m_zombies.push_back(std::move(zombie));
                return false;
            }

            // ⑤ 登记为在飞批次（fence 已确认后可经 dequeue 取回归档）
            std::function<void()> cb;
            {
                std::lock_guard<std::mutex> lk(m_mutex);
                in_flight entry;
                entry.batch = std::move(batch);
                entry.fence_value = fv;
                entry.queue = target;
                entry.cmd = std::move(recorded);
                m_pending.push_back(std::move(entry));
                --m_reserving;
                ++m_submit_to[queue_index(target)];
                ++m_total_submitted;
                cb = m_batch_submit_cb;
            }
            m_cv.notify_all();
            if (cb) cb();   // 批处理联动回调（缓冲池提交序号），锁外执行
            return true;
        }

        /**
         * @brief 便捷方法：提交录制器中的命令为一批次（真翻译路径）
         * @return submit() 的返回值（不再恒 false）
         */
        bool submit_recorder(rhi::command_recorder& recorder, const std::string& label = "",
                             int priority = 0) override {
            rhi::command_batch batch;
            batch.commands = recorder.extract_commands();
            {
                std::lock_guard<std::mutex> lk(m_mutex);
                batch.label = label.empty() ? ("dx12_batch_" + std::to_string(m_next_batch_id)) : label;
            }
            batch.priority = priority;
            return submit(std::move(batch));
        }

        /// 非阻塞取出第一个 fence 已确认完成的批次（空/全部未完成 → nullopt）
        std::optional<rhi::command_batch> try_dequeue() override {
            std::lock_guard<std::mutex> lk(m_mutex);
            reap_zombies_locked();
            auto it = first_completed_locked();
            if (it == m_pending.end()) return std::nullopt;
            rhi::command_batch batch = std::move(it->batch);
            m_pending.erase(it);
            ++m_total_executed;
            return batch;
        }

        /**
         * @brief 阻塞等待并取出第一个已完成批次
         * @param timeout 超时（默认 100ms）；超时且无已完成批次 → nullopt
         * @note GPU 完成不会唤醒 cv ⇒ 以 2ms 切片轮询 fence；submit 会 notify 立即唤醒
         */
        std::optional<rhi::command_batch> wait_dequeue(std::chrono::milliseconds timeout) override {
            const auto deadline = std::chrono::steady_clock::now() + timeout;
            std::unique_lock<std::mutex> lock(m_mutex);
            for (;;) {
                reap_zombies_locked();
                auto it = first_completed_locked();
                if (it != m_pending.end()) {
                    rhi::command_batch batch = std::move(it->batch);
                    m_pending.erase(it);
                    ++m_total_executed;
                    return batch;
                }
                const auto now = std::chrono::steady_clock::now();
                if (now >= deadline) return std::nullopt;
                m_cv.wait_until(lock, std::min(deadline, now + std::chrono::milliseconds(2)));
            }
        }

        /**
         * @brief 丢弃全部 pending 登记
         * @note GPU 已提交的工作继续执行；未确认完成的批次转 zombie（分配器延迟回池），
         *       已完成的批次直接释放（其分配器可安全回池复用）。
         */
        void clear() override {
            std::lock_guard<std::mutex> lk(m_mutex);
            for (auto& entry : m_pending) {
                if (is_completed_locked(entry.fence_value)) continue;   // 已完成：直接释放
                entry.fence_value = 0;                                  // 未完成：永不完成，转 zombie
                m_zombies.push_back(std::move(entry));
            }
            m_pending.clear();
            m_cv.notify_all();
        }

        /// 在飞批次数（已提交、未取回归档；含已 fence 完成但未 dequeue 的登记）
        size_t get_pending_count() const override {
            std::lock_guard<std::mutex> lk(m_mutex);
            return m_pending.size();
        }

        queue_statistics get_statistics() const override {
            std::lock_guard<std::mutex> lk(m_mutex);
            return {
                m_pending.size(),
                m_total_submitted.load(),
                m_total_executed.load(),
                m_next_batch_id
            };
        }

        /**
         * @brief 等待所有已提交批次的 GPU 工作完成（自持 fence 全值）
         * @note 与 gl 差异：DX 侧批次在 submit 时已执行，本方法只等 GPU 完成
         *       （并回收 zombie 分配器），不消费 pending 登记——登记由
         *       try_dequeue/wait_dequeue/clear 归档。
         */
        void wait_all() override {
            UINT64 target = 0;
            {
                std::lock_guard<std::mutex> sl(m_signal_mutex);
                target = m_signaled_value;
            }
            if (m_fence && target > 0 && m_fence->GetCompletedValue() < target) {
                HANDLE ev = m_fence_event ? m_fence_event : current_fence_wait_event();
                ResetEvent(ev);
                HRESULT hr = m_fence->SetEventOnCompletion(target, ev);
                if (SUCCEEDED(hr)) {
                    WaitForSingleObject(ev, 10000);
                } else {
                    RHI_TRACE(info, "<DX12_CommandQueue> wait_all: SetEventOnCompletion 失败");
                }
            }
            std::lock_guard<std::mutex> lk(m_mutex);
            reap_zombies_locked();
            m_cv.notify_all();
        }

        /// 批次提交回调（Task 10 缓冲池联动）：每成功提交一批调用一次（锁外执行）
        void set_batch_submit_callback(std::function<void()> cb) override {
            std::lock_guard<std::mutex> lk(m_mutex);
            m_batch_submit_cb = std::move(cb);
        }

        // ===== T1 观测面（测试/诊断；command_type 对照表的可断言证据）=====
        /// 某 command_type 被真翻译为 DX12 命令（或 custom 回调被调用）的次数
        uint64_t translated_count(rhi::command_type type) const {
            std::lock_guard<std::mutex> lk(m_mutex);
            return m_translated[type_index(type)];
        }
        /// 某 command_type 因「recorded_command 无载荷 / 无回调」被跳过的次数
        uint64_t skipped_count(rhi::command_type type) const {
            std::lock_guard<std::mutex> lk(m_mutex);
            return m_skipped[type_index(type)];
        }
        /// 提交到指定硬件队列的批次数（graphics/compute/copy 三路分别计数）
        uint64_t submit_count_to(rhi::command_queue_type type) const {
            std::lock_guard<std::mutex> lk(m_mutex);
            return m_submit_to[queue_index(type)];
        }
        /// 最近一次已 Signal 的自持 fence 值（0 = 尚无）
        UINT64 last_signal_value() const {
            std::lock_guard<std::mutex> sl(m_signal_mutex);
            return m_signaled_value;
        }
        /// 自持 fence 当前完成值（≥ last_signal_value() 即 GPU 已消化全部已提交批次）
        UINT64 completed_fence_value() const { return m_fence ? m_fence->GetCompletedValue() : 0; }

        // ===== 跨队列 fence 衔接（上传→计算→读回流水）=====
        /**
         * @brief 执行 上传(COPY) → 计算(COMPUTE) → 读回(COPY) 完整流水，带 fence 衔接：
         * COPY signal → COMPUTE wait（确保上传完成后再计算）→ 计算 signal → COPY wait
         * （确保计算完成后再读回）→ COPY signal → CPU 等待全部完成。
         * @param copy_upload_list   COPY 队列上传命令列表（可空：跳过上传阶段）
         * @param compute_list       COMPUTE 队列计算命令列表（可空：跳过计算阶段）
         * @param copy_readback_list COPY 队列读回命令列表（可空：跳过读回阶段）
         * @return true 成功；false 失败
         * @note T1：fence 值改由自持单调计数器（m_signal_mutex 串行分配+发射），
         *       与 submit() 共用同一 fence 单调序，可安全混用。
         */
        bool submit_transfer_compute_readback(ID3D12GraphicsCommandList* copy_upload_list,
                                              ID3D12GraphicsCommandList* compute_list,
                                              ID3D12GraphicsCommandList* copy_readback_list) {
            if (!m_context || !m_fence) {
                RHI_TRACE(info, "<DX12_CommandQueue> 衔接提交：上下文或 fence 无效");
                return false;
            }
            if (!copy_upload_list && !compute_list && !copy_readback_list) {
                RHI_TRACE(info, "<DX12_CommandQueue> 衔接提交：无任何命令列表");
                return true;
            }

            UINT64 last_value = 0;   // 本流水最后一次 Signal 的 fence 值

            // 阶段一：COPY 上传 → signal → COMPUTE 等待上传完成
            if (copy_upload_list) {
                ID3D12CommandList* lists[] = { copy_upload_list };
                copy_queue()->ExecuteCommandLists(1, lists);
                last_value = signal_on(copy_queue());
                if (last_value == 0) return false;
                compute_queue()->Wait(m_fence.Get(), last_value);
            }

            // 阶段二：COMPUTE 计算 → signal → COPY 等待计算完成（读回）
            if (compute_list) {
                ID3D12CommandList* lists[] = { compute_list };
                compute_queue()->ExecuteCommandLists(1, lists);
                last_value = signal_on(compute_queue());
                if (last_value == 0) return false;
                copy_queue()->Wait(m_fence.Get(), last_value);
            }

            // 阶段三：COPY 读回 → signal
            if (copy_readback_list) {
                ID3D12CommandList* lists[] = { copy_readback_list };
                copy_queue()->ExecuteCommandLists(1, lists);
                last_value = signal_on(copy_queue());
                if (last_value == 0) return false;
            }

            // CPU 等待本流水最后一次 Signal 完成
            ResetEvent(m_fence_event);
            HRESULT hr = m_fence->SetEventOnCompletion(last_value, m_fence_event);
            if (FAILED(hr)) {
                RHI_TRACE(info, "<DX12_CommandQueue> 衔接提交：SetEventOnCompletion失败");
                return false;
            }
            DWORD ret = WaitForSingleObject(m_fence_event, 10000);
            if (ret != WAIT_OBJECT_0) {
                RHI_TRACE(info, "<DX12_CommandQueue> 衔接提交：CPU 等待 fence 超时");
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
        bool execute_and_wait(rhi::command_queue_type type, ID3D12GraphicsCommandList* list) {
            ID3D12CommandQueue* queue = (type == rhi::command_queue_type::compute) ? compute_queue()
                                       : (type == rhi::command_queue_type::copy) ? copy_queue()
                                       : direct_queue();
            if (!queue || !list) return false;
            ID3D12CommandList* lists[] = { list };
            queue->ExecuteCommandLists(1, lists);
            if (type == rhi::command_queue_type::compute) return m_context->wait_for_compute_gpu(5000);
            if (type == rhi::command_queue_type::copy) return m_context->wait_for_copy_gpu(5000);
            return m_context->wait_for_gpu(5000);
        }

    private:
        /// 在飞批次登记：批次 + 完成 fence 值 + 目标队列 + 命令缓冲（分配器随其释放回池）
        struct in_flight {
            rhi::command_batch batch;
            UINT64 fence_value = 0;
            rhi::command_queue_type queue = rhi::command_queue_type::graphics;
            std::unique_ptr<rhi::command_buffer> cmd;
        };

        static constexpr size_t type_index(rhi::command_type type) {
            const size_t i = static_cast<size_t>(type);
            return i < k_command_type_count ? i : 0;
        }
        static constexpr size_t queue_index(rhi::command_queue_type type) {
            switch (type) {
                case rhi::command_queue_type::compute: return 1;
                case rhi::command_queue_type::copy:    return 2;
                default:                               return 0;
            }
        }
        static D3D12_COMMAND_LIST_TYPE list_type_of(rhi::command_queue_type type) {
            switch (type) {
                case rhi::command_queue_type::compute: return D3D12_COMMAND_LIST_TYPE_COMPUTE;
                case rhi::command_queue_type::copy:    return D3D12_COMMAND_LIST_TYPE_COPY;
                default:                               return D3D12_COMMAND_LIST_TYPE_DIRECT;
            }
        }

        ID3D12CommandQueue* queue_of(rhi::command_queue_type type) const {
            switch (type) {
                case rhi::command_queue_type::compute: return compute_queue();
                case rhi::command_queue_type::copy:    return copy_queue();
                default:                               return direct_queue();
            }
        }

        /// 批内容路由（调用方须持 m_mutex）
        rhi::command_queue_type route_batch_locked(const rhi::command_batch& batch) const {
            bool has_draw = false;
            bool has_dispatch = false;
            for (const auto& cmd : batch.commands) {
                if (cmd.type == rhi::command_type::draw ||
                    cmd.type == rhi::command_type::draw_indexed) {
                    has_draw = true;
                } else if (cmd.type == rhi::command_type::dispatch) {
                    has_dispatch = true;
                }
            }
            if (has_draw) return rhi::command_queue_type::graphics;
            if (has_dispatch) return rhi::command_queue_type::compute;
            return m_default_queue;
        }

        /**
         * @brief 录制一批命令：recorded_command → DX12 命令列表（真翻译）
         * @return 关闭后的命令缓冲；池/设备不可用时返回 nullptr（可能抛 rhi_error，由调用方捕获）
         * @note 本函数不持 m_mutex：custom 回调与 DX12 录制调用可能重入 submit
         */
        std::unique_ptr<rhi::command_buffer> record_batch(const rhi::command_batch& batch,
                                                          rhi::command_queue_type target) {
            if (!m_device || !m_context) return nullptr;
            dx12_command_pool* pool = nullptr;
            dx12_graphics_pipeline* gfx_pipeline = nullptr;
            dx12_pipeline_layout* gfx_layout = nullptr;
            dx12_compute_pipeline* cmp_pipeline = nullptr;
            dx12_pipeline_layout* cmp_layout = nullptr;
            {
                std::lock_guard<std::mutex> lk(m_mutex);
                const size_t idx = queue_index(target);
                if (!m_pools[idx]) {
                    m_pools[idx] = std::make_unique<dx12_command_pool>(m_device.Get(), m_context,
                                                                      list_type_of(target));
                }
                pool = m_pools[idx].get();
                gfx_pipeline = m_gfx_pipeline;
                gfx_layout = m_gfx_layout;
                cmp_pipeline = m_cmp_pipeline;
                cmp_layout = m_cmp_layout;
            }
            if (!pool) return nullptr;

            std::unique_ptr<rhi::command_buffer> cb = pool->create_command_buffer();
            auto* dx12cb = dynamic_cast<dx12_command_buffer*>(cb.get());
            if (!dx12cb) return nullptr;

            dx12cb->begin();
            // 预绑定状态：仅当本批确实含 draw/dispatch 且调用方已提供状态时绑定
            bool needs_gfx = false;
            bool needs_cmp = false;
            for (const auto& cmd : batch.commands) {
                if (cmd.type == rhi::command_type::draw ||
                    cmd.type == rhi::command_type::draw_indexed) {
                    needs_gfx = true;
                } else if (cmd.type == rhi::command_type::dispatch) {
                    needs_cmp = true;
                }
            }
            if (needs_gfx && gfx_pipeline) {
                dx12cb->bind_graphics_pipeline(gfx_pipeline, gfx_layout);
            } else if (needs_cmp && cmp_pipeline) {
                dx12cb->bind_compute_pipeline(cmp_pipeline, cmp_layout);
            }
            for (const auto& cmd : batch.commands) {
                translate_command(cmd, dx12cb, gfx_pipeline != nullptr, cmp_pipeline != nullptr);
            }
            dx12cb->end();
            return cb;
        }

        /**
         * @brief 单条 recorded_command → DX12 命令（对照表逐项，含不适用项告警）
         *
         * 可执行集合与 gl 侧 command_executor::execute_command 完全一致
         * （draw / draw_indexed / dispatch / resource_barrier / custom）；
         * 其余 10 项 recorded_command 无载荷且 command_recorder 无生产入口，
         * GL 侧同样走 default 告警不执行 —— 本处按 skipped 计数并告警（对照表逐项说明）。
         * draw/draw_indexed/dispatch 另有前置条件：调用方须经 bind_*_state_for_translation
         * 预绑定 PSO（无 PSO 的 Draw/Dispatch 是 D3D12 非法调用），未绑定则跳过并计数。
         * @param gfx_bound 图形管线状态已预绑定（draw/draw_indexed 可发射）
         * @param cmp_bound 计算管线状态已预绑定（dispatch 可发射）
         */
        void translate_command(const rhi::recorded_command& cmd, dx12_command_buffer* cb,
                               bool gfx_bound, bool cmp_bound) {
            const size_t idx = type_index(cmd.type);
            switch (cmd.type) {
                case rhi::command_type::draw:
                case rhi::command_type::draw_indexed: {
                    if (!gfx_bound) {
                        bump(m_skipped[idx]);
                        warn_unbound_once(idx, cmd);
                        break;
                    }
                    if (cmd.type == rhi::command_type::draw) {
                        cb->draw(cmd.vertex_count, cmd.instance_count);
                    } else {
                        cb->draw_indexed(cmd.index_count, cmd.instance_count);
                    }
                    bump(m_translated[idx]);
                    break;
                }
                case rhi::command_type::dispatch:
                    if (!cmp_bound) {
                        bump(m_skipped[idx]);
                        warn_unbound_once(idx, cmd);
                        break;
                    }
                    cb->dispatch(cmd.group_x, cmd.group_y, cmd.group_z);
                    bump(m_translated[idx]);
                    break;
                case rhi::command_type::resource_barrier:
                    cb->resource_barrier();
                    bump(m_translated[idx]);
                    break;
                case rhi::command_type::custom:
                    if (cmd.custom_executor) {
                        cmd.custom_executor();   // GL 同款立即执行语义（锁外）
                        bump(m_translated[idx]);
                    } else {
                        bump(m_skipped[idx]);    // 空回调 = 空操作（与 GL 一致，不告警）
                    }
                    break;
                default:
                    bump(m_skipped[idx]);
                    warn_unsupported_once(idx, cmd);
                    break;
            }
        }

        void bump(uint64_t& counter) {
            std::lock_guard<std::mutex> lk(m_mutex);
            ++counter;
        }

        /// 不可翻译项每类型只告警一次（避免逐条刷屏；GL 侧逐条告警，此处收敛）
        void warn_unsupported_once(size_t idx, const rhi::recorded_command& cmd) {
            std::lock_guard<std::mutex> lk(m_mutex);
            if (m_warned_unsupported[idx]) return;
            m_warned_unsupported[idx] = true;
#ifndef NDEBUG
            RHI_TRACE(info, "<DX12_CommandQueue> command_type 无 recorded_command 载荷，跳过翻译: " + cmd.name);
#else
            (void)cmd;   // Release 不保留调试名
            RHI_TRACE(info, "<DX12_CommandQueue> command_type 无 recorded_command 载荷，跳过翻译: type=" +
                  std::to_string(static_cast<int>(cmd.type)));
#endif
        }

        /// 无状态的 draw/dispatch 每类型只告警一次（D3D12 非法调用 ⇒ 跳过，见对照表）
        void warn_unbound_once(size_t idx, const rhi::recorded_command& cmd) {
            std::lock_guard<std::mutex> lk(m_mutex);
            if (m_warned_unbound[idx]) return;
            m_warned_unbound[idx] = true;
#ifndef NDEBUG
            RHI_TRACE(info, "<DX12_CommandQueue> 未绑定管线状态，D3D12 非法 Draw/Dispatch 已跳过: " + cmd.name);
#else
            (void)cmd;   // Release 不保留调试名
            RHI_TRACE(info, "<DX12_CommandQueue> 未绑定管线状态，D3D12 非法 Draw/Dispatch 已跳过: type=" +
                  std::to_string(static_cast<int>(cmd.type)));
#endif
        }

        /// 分配 fence 值并在指定队列上 Signal（值分配 + 发射在同一临界区 ⇒ 值序 == 发射序）
        UINT64 signal_on(ID3D12CommandQueue* queue) {
            if (!queue || !m_fence) return 0;
            std::lock_guard<std::mutex> sl(m_signal_mutex);
            const UINT64 value = ++m_fence_value;
            HRESULT hr = queue->Signal(m_fence.Get(), value);
            if (FAILED(hr)) {
                RHI_TRACE(info, "<DX12_CommandQueue> Signal 失败, HR=" +
                      std::to_string(static_cast<unsigned long>(hr)));
                return 0;
            }
            m_signaled_value = value;
            return value;
        }

        bool is_completed_locked(UINT64 value) const {
            return value > 0 && m_fence && m_fence->GetCompletedValue() >= value;
        }

        std::deque<in_flight>::iterator first_completed_locked() {
            for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
                if (is_completed_locked(it->fence_value)) return it;
            }
            return m_pending.end();
        }

        /// 回收已 fence 完成的 zombie（其命令分配器此刻才可安全回池复用）
        void reap_zombies_locked() {
            while (!m_zombies.empty() && is_completed_locked(m_zombies.front().fence_value)) {
                m_zombies.pop_front();
            }
        }

        /// 析构前等待自持 fence 消化全部已 Signal 值（有界）
        void wait_for_own_fence(DWORD timeout_ms) {
            if (!m_fence) return;
            UINT64 target = 0;
            {
                std::lock_guard<std::mutex> sl(m_signal_mutex);
                target = m_signaled_value;
            }
            if (target == 0 || m_fence->GetCompletedValue() >= target) return;
            HANDLE ev = m_fence_event ? m_fence_event : current_fence_wait_event();
            ResetEvent(ev);
            if (SUCCEEDED(m_fence->SetEventOnCompletion(target, ev))) {
                WaitForSingleObject(ev, timeout_ms);
            }
        }

        dx12_context* m_context;
        ComPtr<ID3D12Device> m_device;
        ComPtr<ID3D12Fence> m_fence;         ///< 自持衔接 fence（submit 完成确认 + 跨队列衔接）
        HANDLE m_fence_event = nullptr;

        // --- 在飞登记（m_mutex 保护）---
        mutable std::mutex m_mutex;
        std::condition_variable m_cv;
        std::deque<in_flight> m_pending;     ///< 在飞批次（已提交、待 fence 确认/待取回归档）
        std::deque<in_flight> m_zombies;     ///< 已丢弃但 GPU 仍在用的登记（延迟释放）
        size_t m_max_pending;
        size_t m_reserving = 0;              ///< 录制/提交中的占位数（容量检查用）
        uint64_t m_next_batch_id = 1;
        std::atomic<uint64_t> m_total_submitted{0};
        std::atomic<uint64_t> m_total_executed{0};
        std::function<void()> m_batch_submit_cb;

        // --- 翻译/路由观测面（m_mutex 保护）---
        std::array<uint64_t, k_command_type_count> m_translated{};
        std::array<uint64_t, k_command_type_count> m_skipped{};
        std::array<bool, k_command_type_count> m_warned_unsupported{};
        std::array<bool, k_command_type_count> m_warned_unbound{};
        std::array<uint64_t, 3> m_submit_to{};   // graphics / compute / copy
        rhi::command_queue_type m_default_queue = rhi::command_queue_type::graphics;
        dx12_graphics_pipeline* m_gfx_pipeline = nullptr;
        dx12_pipeline_layout* m_gfx_layout = nullptr;
        dx12_compute_pipeline* m_cmp_pipeline = nullptr;
        dx12_pipeline_layout* m_cmp_layout = nullptr;
        std::array<std::unique_ptr<dx12_command_pool>, 3> m_pools;  // 每队列类型一个命令池

        // --- fence 值（m_signal_mutex 保护：值序 == Signal 发射序）---
        mutable std::mutex m_signal_mutex;
        UINT64 m_fence_value = 0;            ///< 分配计数（从 1 起）
        UINT64 m_signaled_value = 0;         ///< 已成功 Signal 的最大值
    };

    // 便捷别名：三队列命令队列（command_queue 门面持有 dx12_submitter）
    using dx12_command_queue = command_queue;

} // namespace directx12
} // namespace rhi
