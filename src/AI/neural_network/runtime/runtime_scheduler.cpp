// runtime_scheduler.cpp - 运行时调度器实现
// 提供基于DAG的网络执行调度器实现

#include "AI/neural_network/runtime/runtime_scheduler.h"
#include "AI/neural_network/core/network.h"
#include "AI/neural_network/core/cpu_dispatch.h"
#include "AI/neural_network/core/gemm.h"
#include "thread/pool.hpp"

namespace AI::neural_network::runtime {

RuntimeScheduler::RuntimeScheduler() = default;

RuntimeScheduler::~RuntimeScheduler() = default;

void RuntimeScheduler::init(ExecutionMode mode, size_t core_threads) {
    mode_ = mode;

    if (core_threads == 0) {
        auto& pool = thread::get_pool();
        core_threads_ = pool.core_threads();
    } else {
        core_threads_ = core_threads;
    }

    // 初始化 CPU 能力检测（只执行一次，检测结果缓存到 CPUDispatch 单例）
    // 根据检测结果自动选择最佳 GEMM 实现（AVX-512 → AVX2 → AVX → SSE → NAIVE）
    core::CPUDispatch::instance().init();

    auto best_impl = core::CPUDispatch::instance().best_gemm_impl();
    print(MES::_inf, "<RuntimeScheduler> CPU GEMM实现: {}",
          core::gemm_impl_to_string(best_impl));

    initialized_ = true;
}

void RuntimeScheduler::build_dag(const Network& network) {
    // 构建DAG
    // TODO: 实际实现（根据network的算子图构建DAG节点）
}

void RuntimeScheduler::forward(Network& network, const Tensor& input) {
    if (!initialized_) {
        print(MES::_war, "<RuntimeScheduler> forward 调用失败：调度器未初始化");
        return;
    }

    // 执行前向传播
    // TODO: 实际实现（调度DAG节点执行前向传播）
}

void RuntimeScheduler::backward(Network& network, const Tensor& grad) {
    if (!initialized_) {
        print(MES::_war, "<RuntimeScheduler> backward 调用失败：调度器未初始化");
        return;
    }

    // 执行反向传播
    // TODO: 实际实现（调度DAG节点执行反向传播）
}

void RuntimeScheduler::wait() {
    if (!initialized_) {
        return;
    }

    // 等待所有提交的任务完成
    std::unique_lock<std::mutex> lock(wait_mutex_);
    wait_cv_.wait(lock, [this]() {
        return pending_tasks_.load(std::memory_order_acquire) <= 0;
    });
}

int RuntimeScheduler::add_node(std::shared_ptr<DAGNode> node) {
    int index = static_cast<int>(nodes_.size());
    nodes_.push_back(std::move(node));
    return index;
}

std::shared_ptr<DAGNode> RuntimeScheduler::node(int index) const {
    if (index < 0 || index >= static_cast<int>(nodes_.size())) {
        return nullptr;
    }
    return nodes_[index];
}

} // namespace AI::neural_network::runtime
