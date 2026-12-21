// dispatcher_slot_scope.h - compute_shader 帧槽 TLS 作用域（T5 引入，T8/S1-b 提升为公共头）
//
// 背景：`rhi::compute_shader_dispatcher` 用**线程局部**的 `t_frame_slot_` 决定「本次录制落到
// 哪个帧槽」（`include/rhi/compute_shader.h` 的 `current_slot()/set_current_slot()`）。池 worker
// 看不到调用线程的值 ⇒ 任何「把工作搬到池线程」的路径都必须在自己入口显式把本帧的帧槽
// 绑到当前线程，否则录制会落到 `k_legacy_slot`(0)，`is_batching()`/批尾账本也会读到别的帧
// 的状态。
//
// 历史（T5）：本结构原为 `parallel_inference_engine.cpp` 匿名命名空间里的局部件
// （帧驱动线程投池 inter-op 节点任务时用）。
// T8/S1-b：continuation 的算子内块任务同样跑在池线程上，需要同一套绑定语义 ⇒ 提升为
// 公共头，避免第二份实现漂移。**语义与 T5 版逐字一致**（slot<0 = 不切换，析构恒还原）。
//
// 放在 `compute/` 层而不是 `inference/`：它只依赖 `rhi/compute_shader.h`，而消费者
// 同时来自 inference（帧驱动）与 core（continuation 块任务）两层 ⇒ 放共同的下层，
// 避免 core 反向依赖 inference。

#pragma once

#include "rhi/compute_shader.h"

namespace AI::neural_network::compute {

// RAII：进入时把本线程的 compute_shader 帧槽切成 `slot`，析构时还原进入前的值。
// `slot < 0` ⇒ 不切换（只记录 prev），用于「无 GPU 帧槽的纯 CPU 路径」零开销复用。
struct dispatcher_slot_scope {
    int prev;
    explicit dispatcher_slot_scope(int slot)
        : prev(rhi::compute_shader_dispatcher::current_slot()) {
        if (slot >= 0) rhi::compute_shader_dispatcher::set_current_slot(slot);
    }
    ~dispatcher_slot_scope() { rhi::compute_shader_dispatcher::set_current_slot(prev); }
    dispatcher_slot_scope(const dispatcher_slot_scope&) = delete;
    dispatcher_slot_scope& operator=(const dispatcher_slot_scope&) = delete;
};

// T3：帧槽占用作用域（worker 与 GL 执行线程分槽）。
// 进入时 acquire 一个空闲帧槽并把当前线程 current_slot 绑到该槽，析构先还原 TLS
// 再 release 槽。用途：AI 推理 worker 在自己的槽上录制/投递，执行线程在自己的
// 槽上执行闭包；worker 持槽锁等待 fence 时不会与执行线程争用同一把槽锁（死锁）。
// 与 parallel_inference_engine.cpp 的 frame_gpu_scope 同模板（acquire+set /
// 还原+release），只裁掉 epoch/batch 两域——本类消费方不自行开批。
// 无 dispatcher 时整段 no-op（纯 CPU 路径零开销）。
struct frame_slot_scope {
    rhi::compute_shader_dispatcher* disp = nullptr;
    int prev = 0;
    int slot = -1;

    explicit frame_slot_scope(rhi::compute_shader_dispatcher* d) : disp(d) {
        if (!disp) return;
        prev = rhi::compute_shader_dispatcher::current_slot();
        slot = disp->acquire_frame_slot();
        rhi::compute_shader_dispatcher::set_current_slot(slot);
    }
    ~frame_slot_scope() {
        if (!disp) return;
        rhi::compute_shader_dispatcher::set_current_slot(prev);
        if (slot >= 0) disp->release_frame_slot(slot);
    }
    frame_slot_scope(const frame_slot_scope&) = delete;
    frame_slot_scope& operator=(const frame_slot_scope&) = delete;

    int value() const { return slot; }
};

} // namespace AI::neural_network::compute
