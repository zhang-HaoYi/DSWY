// ==============================================================================
// engine/core/engine_loop.cpp —— 引擎主循环脚手架（游戏引擎基建 r4）
//
// 落地 include/engine/core/engine_loop.h 的设计：
//   · start：先激活宿主（可选，失败=整体未启动，不留半开状态）→ 线程池
//     未初始化才 init（进程已 init 则复用，绝不重复 init——init 对已初始化
//     单例抛异常）→ 确保「engine」令牌存在（进程已建则复用，不覆盖预算）；
//   · stop：只清本循环状态（running 置假 + 对称回收本循环激活的宿主），
//     不 shut_down 线程池单例（进程级共享、无引用计数保护）；
//   · update：全部更新回调并行 submit → 帧末逐 token get 收齐（单回调异常
//     不中断其余收割，首个异常计为本帧失败，成功才推进 frame_index）；
//   · 资源加载：load_async 直通线程池；load_asset_async 先经引擎令牌分配
//     （预算失败即时可见）再入池填充，loader 抛异常时缓冲当场归还。
//
// Runtime::init 关系【如实记录】：本文件不调用 Runtime::init——该入口非幂等
// （重入 clear 令牌表摧毁他方令牌）且无 is_initialized 查询可判重；引擎令牌
// 仅经 Runtime::create_token 单独创建，不依赖 init 状态。
// ==============================================================================

#include "engine/core/engine_loop.h"

#include "engine/core/context_host.h"
#include "runtime/runtime.hpp"

#include <exception>
#include <string>
#include <thread>

namespace engine::core {

// ==============================================================================
// 生命周期
// ==============================================================================

mylib::result<void> engineLoop::start(const engineLoopConfig& config) {
    if (running_) {
        return mylib::result<void>::success();   // 幂等：重复 start 为成功空操作，不改配置
    }

    // ── 1) 可选宿主激活（前置：失败则整体未启动，不留半开状态）─────────────
    if (config.activate_host) {
        // 【P1】认领前先判归属：宿主已被他方激活时，activate() 幂等成功也
        // 不归本循环所有——此时跳过激活且不置 host_activated_by_us_（不认领），
        // 保证 stop() 依头文件契约「他方激活的不动」不会去激活他方宿主；
        // 仅当本循环把宿主从「未激活」激活成功时才认领（对称回收责任随之成立）。
        if (!contextHost::is_active()) {
            auto r = contextHost::activate();
            if (!r.ok()) {
                return mylib::result<void>::failure(r.error(), r.message());
            }
            host_activated_by_us_ = true;
        }
    }

    // ── 2) 线程池：未初始化才 init（进程已 init 则复用，绝不重复 init）──────
    auto& pool = runtime::thread_pool::get_instance();
    if (!pool.is_initialized()) {
        try {
            // 0 = 硬件并发数（显式传 0 会被 init 降级为 1 线程，故在此归一）
            const size_t core = config.core_threads
                                    ? config.core_threads
                                    : std::thread::hardware_concurrency();
            pool.init(core, config.allow_expand, config.max_threads);
        } catch (const std::exception& e) {
            // 回滚本步之前的宿主激活，保持「未启动」语义一致
            if (host_activated_by_us_) {
                contextHost::deactivate();
                host_activated_by_us_ = false;
            }
            return mylib::result<void>::failure(
                mylib::error_code::internal_error,
                std::string("线程池初始化失败: ") + e.what());
        }
    }

    // ── 3) 引擎内存令牌：进程已建则复用（不覆盖既有预算），否则创建 ─────────
    auto& probe = runtime::Runtime::token(kEngineTokenName);
    if (std::string(probe.name()) != kEngineTokenName) {
        // Runtime::create_token 返回的是独立副本，登记于令牌表的才是查询目标
        (void)runtime::Runtime::create_token(kEngineTokenName, config.memory_budget);
    }

    running_ = true;
    return mylib::result<void>::success();
}

mylib::result<void> engineLoop::stop() {
    if (!running_) {
        return mylib::result<void>::success();   // 幂等
    }
    running_ = false;

    // 【P1】对称回收：仅本循环激活（认领在案）的宿主才去激活（他方激活的不动）
    if (host_activated_by_us_) {
        host_activated_by_us_ = false;
        auto r = contextHost::deactivate();
        if (!r.ok()) {
            return mylib::result<void>::failure(r.error(), r.message());
        }
    }
    // 不 shut_down 线程池单例（进程级共享、无引用计数保护，代关会波及他方
    // 在途任务；即使池由本循环拉起也不关——thread_pool 析构时自动收尾）。
    return mylib::result<void>::success();
}

bool engineLoop::is_running() const {
    return running_;
}

engineLoop::~engineLoop() {
    (void)stop();   // 兜底：对称回收本循环激活的宿主
}

// ==============================================================================
// 帧循环
// ==============================================================================

mylib::result<void> engineLoop::register_update(update_callback cb) {
    if (!cb) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument,
                                            "更新回调不能为空");
    }
    std::lock_guard<std::mutex> lock(update_mutex_);
    updates_.push_back(std::move(cb));
    return mylib::result<void>::success();
}

void engineLoop::clear_updates() {
    std::lock_guard<std::mutex> lock(update_mutex_);
    updates_.clear();
}

size_t engineLoop::update_count() const {
    std::lock_guard<std::mutex> lock(update_mutex_);
    return updates_.size();
}

uint64_t engineLoop::frame_index() const {
    return frame_index_;
}

mylib::result<void> engineLoop::update() {
    if (!running_) {
        return mylib::result<void>::failure(mylib::error_code::not_initialized,
                                            "engineLoop 未 start");
    }

    // 快照后提交：提交/收割期间允许他方 register_update/clear_updates
    std::vector<update_callback> snapshot;
    {
        std::lock_guard<std::mutex> lock(update_mutex_);
        snapshot = updates_;
    }

    auto& pool = runtime::thread_pool::get_instance();
    if (!pool.is_initialized()) {
        return mylib::result<void>::failure(mylib::error_code::not_initialized,
                                            "runtime 线程池不可用");
    }

    const uint64_t frame = frame_index_;
    std::vector<runtime::task_token<void>> tokens;
    tokens.reserve(snapshot.size());
    try {
        // 每个回调一个任务并行入池（submit → task_token）
        for (auto& cb : snapshot) {
            tokens.push_back(pool.submit([cb, frame] { cb(frame); }));
        }
    } catch (const std::exception& e) {
        // 提交中途失败：已入队任务仍会执行，先收齐不留孤儿 token
        for (auto& t : tokens) {
            t.wait();
        }
        return mylib::result<void>::failure(
            mylib::error_code::internal_error,
            std::string("更新任务提交失败: ") + e.what());
    }

    // 帧末收齐：逐 token get（回调异常经 future 传播；收割完全部再判定）
    std::string first_error;
    for (auto& t : tokens) {
        try {
            t.get();
        } catch (const std::exception& e) {
            if (first_error.empty()) first_error = e.what();
        } catch (...) {
            if (first_error.empty()) first_error = "未知异常";
        }
    }
    if (!first_error.empty()) {
        return mylib::result<void>::failure(mylib::error_code::internal_error,
                                            "更新回调异常: " + first_error);
    }

    ++frame_index_;   // 全部回调成功才推进帧号
    return mylib::result<void>::success();
}

mylib::result<uint64_t> engineLoop::run(size_t frame_count) {
    uint64_t done = 0;
    for (size_t i = 0; i < frame_count; ++i) {
        auto r = update();
        if (!r.ok()) {
            return mylib::result<uint64_t>::failure(r.error(), r.message());
        }
        ++done;
    }
    return mylib::result<uint64_t>::success(done);
}

// ==============================================================================
// 资源加载（线程池）+ 内存（引擎令牌）
// ==============================================================================

mylib::result<runtime::task_token<engineAssetBuffer>>
engineLoop::load_asset_async(size_t size,
                             std::function<void(void*, size_t)> loader) {
    if (!running_) {
        return mylib::result<runtime::task_token<engineAssetBuffer>>::failure(
            mylib::error_code::not_initialized, "engineLoop 未 start，拒绝加载任务");
    }
    if (size == 0) {
        return mylib::result<runtime::task_token<engineAssetBuffer>>::failure(
            mylib::error_code::invalid_argument, "缓冲大小必须大于 0");
    }

    // 分配先行：预算不足即时可见（失败 result），不入池
    auto* tok = token();
    if (!tok) {
        return mylib::result<runtime::task_token<engineAssetBuffer>>::failure(
            mylib::error_code::not_initialized, "引擎内存令牌缺失（未 start？）");
    }
    void* data = tok->allocate(size);
    if (!data) {
        return mylib::result<runtime::task_token<engineAssetBuffer>>::failure(
            mylib::error_code::unavailable, "引擎内存令牌预算不足，分配失败");
    }

    auto& pool = runtime::thread_pool::get_instance();
    if (!pool.is_initialized()) {
        tok->deallocate(data, size);
        return mylib::result<runtime::task_token<engineAssetBuffer>>::failure(
            mylib::error_code::not_initialized, "runtime 线程池不可用");
    }

    try {
        // 捕获令牌裸指针而非 this：加载任务与 engineLoop 生命周期解耦
        // （令牌由 Runtime 令牌表持有，生命周期见 token() 口径注释）
        return mylib::result<runtime::task_token<engineAssetBuffer>>::success(
            pool.submit([tok, data, size, loader = std::move(loader)]() {
                try {
                    if (loader) {
                        loader(data, size);
                    }
                } catch (...) {
                    tok->deallocate(data, size);   // 归还缓冲，不留悬空活跃分配
                    throw;                         // 异常经 task_token::get() 传播
                }
                return engineAssetBuffer{data, size};
            }));
    } catch (const std::exception& e) {
        tok->deallocate(data, size);
        return mylib::result<runtime::task_token<engineAssetBuffer>>::failure(
            mylib::error_code::internal_error,
            std::string("加载任务提交失败: ") + e.what());
    }
}

void* engineLoop::engine_allocate(size_t size, size_t alignment) {
    auto* tok = token();
    if (!tok) {
        return nullptr;
    }
    return tok->allocate(size, alignment);
}

void engineLoop::engine_deallocate(void* ptr, size_t size) {
    auto* tok = token();
    if (!tok) {
        return;   // 令牌缺失（Runtime 已收尾）：MemoryToken 析构已兜底释放
    }
    tok->deallocate(ptr, size);
}

runtime::memory::MemoryToken* engineLoop::token() {
    // 实时解析（不缓存）：Runtime 收尾清表后安全退化为 nullptr，
    // 优于缓存裸指针悬空；运行期仅并发只读（表写入只发生在 start 串行阶段）
    auto& t = runtime::Runtime::token(kEngineTokenName);
    if (std::string(t.name()) != kEngineTokenName) {
        return nullptr;   // Runtime::token 未命中时返回静态空令牌（名 "empty"）
    }
    return &t;
}

} // namespace engine::core
