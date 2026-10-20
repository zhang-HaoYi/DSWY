#pragma once

// ==============================================================================
// engine/core/engine_loop.h —— 引擎主循环脚手架（游戏引擎基建 r4）
//
// 目标：引擎主循环的「更新任务」与「资源加载」统一走 runtime 基建——
// 计算进 runtime::thread_pool（单例），内存经 runtime::Runtime 引擎令牌记账。
//
// ── 生命周期 ─────────────────────────────────────────────────────────────
//   · start(config)：幂等。线程池未初始化才 init（已初始化 = 进程他方先拉起，
//     绝不重复 init——thread_pool::init 对已初始化单例直接抛异常）；确保
//     「engine」内存令牌存在（进程已建则直接复用，不重建、不覆盖预算）；
//     可选激活 r2 上下文宿主（config.activate_host，默认关，激活失败整体
//     start 失败并回滚已拉起的池态为「仅线程池就绪」——见实现注释）。
//   · stop()：幂等。只清本循环自己的状态：running 置假、本循环激活的宿主
//     对称去激活。**不 shut_down 线程池单例**——池为进程级共享、无引用
//     计数保护，代关会波及他方在途任务；即使池由本循环拉起也不关（进程
//     退出时 thread_pool 析构自动 shut_down）。加载令牌已移交调用方，
//     future 一次性，stop 不代收割（代收割会与调用方抢结果）。
//   · 与 Runtime::init 的关系【如实记录】：engineLoop 不调用 Runtime::init——
//     该入口非幂等（重入会 clear 整个令牌表、摧毁他方令牌），且 runtime
//     未提供 is_initialized 查询，无法安全判重；引擎令牌只经
//     Runtime::create_token 单独创建（不依赖 init 状态），进程级 Runtime
//     生命周期归宿主程序管理。
//
// ── 帧模型 ────────────────────────────────────────────────────────────────
//   · register_update 注册每帧更新回调（可多个）；update() = 一帧：全部回调
//     submit 进线程池（每回调一个 task_token）→ 帧末逐个 wait/get 收齐
//     （回调异常经 future 传播，计为本帧失败但不中断后续回调收割）。
//   · run(n) 连跑 n 帧；frame_index() 为已完成帧数（单调递增，stop 不复位）。
//
// ── 资源加载 ──────────────────────────────────────────────────────────────
//   · load_async(fn)：任意加载器进线程池，返回 task_token（结果由调用方
//     wait/get）。未 start / 池不可用返回 not_initialized 失败，不抛。
//   · load_asset_async(size, loader)：资源缓冲真实路径——调用线程先经
//     引擎令牌 engine_allocate 分配（预算不足即失败返回），工作线程内
//     loader 填充，产物 {data,size} 经 token 交还；调用方读毕
//     engine_deallocate 归还（令牌记账闭环）。
//
// ── 内存令牌 ──────────────────────────────────────────────────────────────
//   · token() 解析 Runtime 令牌表中的「engine」条目（非拥有；仅 start 后
//     存在）。engine_allocate/engine_deallocate 是引擎分配入口，委托
//     MemoryToken::allocate/deallocate（预算内、活跃分配跟踪、线程安全）。
//   · 令牌表写入只发生在 start()（串行阶段）；运行期仅并发只读查找。
//
// ── 对外 API 口径 ────────────────────────────────────────────────────────
//   · 操作类返回 mylib::result；谓词/查询返回裸值。类名 camelCase
//     （engineLoop），函数与变量 snake_case；中文注释密度参照 context_host.h。
// ==============================================================================

#include "../../mylib/result.hpp"
#include "runtime/memory/memory_token.hpp"
#include "runtime/task_token.hpp"
#include "runtime/thread_pool.hpp"   // load_async 模板内 submit 需完整定义

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <type_traits>
#include <utility>
#include <vector>

namespace engine::core {

/// 引擎内存令牌名（Runtime 令牌表键；kEngineTokenName）
inline constexpr const char* kEngineTokenName = "engine";

/// 每帧更新回调（入参 = 当前帧序号；异常由帧收齐阶段传播为帧失败）
using update_callback = std::function<void(uint64_t frame_index)>;

/// 资源缓冲产物（data 经引擎令牌分配；调用方读毕 engine_deallocate 归还）
struct engineAssetBuffer {
    void*  data = nullptr;
    size_t size = 0;
};

/// 引擎主循环启动配置（全部字段有默认值：engineLoopConfig{} 即默认启动）
struct engineLoopConfig {
    size_t core_threads = 0;     ///< 池核心线程数；0 = 硬件并发数（仅池未初始化时生效）
    bool    allow_expand = true;  ///< 是否允许临时线程扩展（同上，仅未初始化时生效）
    size_t max_threads = 0;       ///< 池最大线程数；0 = 自动（同上）
    size_t memory_budget = 64u * 1024u * 1024u;  ///< 引擎令牌预算；进程已有「engine」令牌时不重建
    bool    activate_host = false; ///< start 时激活 r2 上下文宿主（默认关，不强制）
};

// ==============================================================================
// engineLoop —— 引擎主循环脚手架（非拷贝；线程池/令牌为 runtime 进程级资源）
//
// 【重要】start/stop 须外部串行调用（同 contextHost activate 口径）：二者
// 自身无并发保护——host_activated_by_us_ 为普通 bool、判定与置位是
// check-then-act，start∥stop / start∥start 并发属数据竞争（不加锁，保持
// 轻量，串行责任在调用方）。可并发的只有查询（is_running/frame_index）与
// 受 update_mutex_ 保护的更新注册表；帧执行的线程安全由 runtime 线程池承担。
// ==============================================================================
class engineLoop {
public:
    engineLoop() = default;
    ~engineLoop();                                   ///< 兜底 stop（对称回收本循环激活的宿主）
    engineLoop(const engineLoop&) = delete;
    engineLoop& operator=(const engineLoop&) = delete;

    // ── 生命周期 ─────────────────────────────────────────────────────────

    /**
     * @brief 启动主循环（幂等；重复 start 为成功空操作，不改配置）
     * @param config 启动配置（默认配置直接 engineLoopConfig{}）
     * @return 成功 = 线程池就绪 + 引擎令牌就位（+ 可选宿主已激活）；
     *         失败 = 见 message()（典型：池 init 抛出 / 宿主被环境变量回滚）
     *
     * 线程池已初始化（进程他方拉起）时直接复用，绝不重复 init；
     * 引擎令牌已存在（进程已建）时直接复用，不覆盖既有预算。
     * 【重要】start 须外部串行调用（同 contextHost activate 口径）：本函数
     * 自身无并发保护（宿主认领/令牌创建均为 check-then-act），与 stop 或
     * 另一 start 并发调用属数据竞争，并发责任在调用方。
     * 【P1】activate_host 激活前先判 contextHost::is_active()：他方已激活
     * 则不认领（host_activated_by_us_ 不置位），stop 不动他方宿主。
     */
    mylib::result<void> start(const engineLoopConfig& config = engineLoopConfig{});

    /**
     * @brief 停止主循环（幂等）
     *
     * 只清本循环状态：running 置假；本循环经 activate_host 激活的宿主对称
     * 去激活。不 shut_down 线程池单例（进程级共享，无引用计数保护），
     * 不复位 frame_index，不代收割调用方持有的加载令牌。
     * 【重要】stop 须外部串行调用（同 contextHost activate 口径）：本函数
     * 自身无并发保护（running_/host_activated_by_us_ 的判读与置位是
     * check-then-act），与 start 或另一 stop 并发调用属数据竞争。
     * 【P1】仅 host_activated_by_us_ 为真（即宿主由本循环从未激活态拉起、
     * 认领在案）才去激活；他方激活的宿主一律不动。
     */
    mylib::result<void> stop();

    /// 主循环是否处于运行态
    bool is_running() const;

    // ── 帧循环 ───────────────────────────────────────────────────────────

    /**
     * @brief 注册每帧更新回调（可多次调用；stop 后保留注册表，restart 沿用）
     * @param cb 每帧回调（空回调返回 invalid_argument 失败）
     */
    mylib::result<void> register_update(update_callback cb);

    /// 清空已注册的更新回调
    void clear_updates();

    /// 已注册更新回调数量
    size_t update_count() const;

    /**
     * @brief 跑一帧：全部更新回调并行 submit 进线程池，帧末收齐
     * @return 成功 = 本帧全部回调完成；失败 = 未 start / 池不可用 / 回调异常
     *
     * 单个回调异常不中断其余回调收割（逐 token get），首个异常计为本帧失败。
     */
    mylib::result<void> update();

    /**
     * @brief 连跑 frame_count 帧
     * @return 成功 = 全部帧完成（值为完成帧数）；失败 = 首个失败帧的原因
     */
    mylib::result<uint64_t> run(size_t frame_count);

    /// 已完成帧数（单调递增；stop 不复位）
    uint64_t frame_index() const;

    // ── 资源加载（线程池）────────────────────────────────────────────────

    /**
     * @brief 任意加载器异步提交（走 runtime 线程池）
     * @param fn 无参可调用对象；返回值经 task_token 交还调用方
     * @return 成功 = token 已入队（调用方 wait/get 取结果）；
     *         失败 = 未 start / 线程池不可用（not_initialized）
     *
     * 不抛：submit 的初始化异常在此转为失败 result。
     */
    template<typename Fn>
    mylib::result<runtime::task_token<std::invoke_result_t<Fn>>>
    load_async(Fn&& fn) {
        using token_type = runtime::task_token<std::invoke_result_t<Fn>>;
        if (!is_running()) {
            return mylib::result<token_type>::failure(
                mylib::error_code::not_initialized, "engineLoop 未 start，拒绝加载任务");
        }
        auto& pool = runtime::thread_pool::get_instance();
        if (!pool.is_initialized()) {
            return mylib::result<token_type>::failure(
                mylib::error_code::not_initialized, "runtime 线程池不可用");
        }
        try {
            return mylib::result<token_type>::success(pool.submit(std::forward<Fn>(fn)));
        } catch (const std::exception& e) {
            return mylib::result<token_type>::failure(
                mylib::error_code::internal_error,
                std::string("加载任务提交失败: ") + e.what());
        }
    }

    /**
     * @brief 资源缓冲异步加载（引擎内存令牌真实分配路径）
     * @param size 缓冲字节数（0 返回 invalid_argument）
     * @param loader 工作线程内填充回调（可空 = 不填充）
     * @return 成功 = token 产物 {data,size}（调用方 engine_deallocate 归还）；
     *         失败 = 未 start / 令牌缺失 / 预算不足（分配返回 nullptr）
     *
     * 分配在调用线程先行（预算失败即时可见）；loader 抛异常时缓冲当场
     * 归还并以失败 result 返回（不留悬空活跃分配）。
     */
    mylib::result<runtime::task_token<engineAssetBuffer>>
    load_asset_async(size_t size, std::function<void(void* data, size_t size)> loader = {});

    // ── 引擎内存分配（令牌记账）──────────────────────────────────────────

    /**
     * @brief 引擎分配入口（委托「engine」令牌 allocate；预算内、线程安全）
     * @return 内存指针；失败（未 start / 预算不足 / size 0）返回 nullptr
     */
    void* engine_allocate(size_t size, size_t alignment = alignof(std::max_align_t));

    /// 引擎释放入口（size 必须与分配时一致——MemoryToken 按 size 归还预算）
    void engine_deallocate(void* ptr, size_t size);

    /**
     * @brief 解析引擎内存令牌（非拥有指针）
     * @return 「engine」令牌指针；未 start（令牌未创建）返回 nullptr
     *
     * 指针在 Runtime::shutdown/Runtime::init 后失效——宿主程序须保证
     * 引擎循环 stop 先于 Runtime 收尾（与 Runtime::token 同款引用口径）。
     */
    runtime::memory::MemoryToken* token();

private:
    std::atomic<bool> running_{ false };             ///< 运行态
    bool              host_activated_by_us_{ false }; ///< 宿主由本循环激活（stop 对称回收）
    std::atomic<uint64_t> frame_index_{ 0 };         ///< 已完成帧数（查询可跨线程）
    mutable std::mutex update_mutex_;                ///< 保护 updates_
    std::vector<update_callback> updates_;           ///< 每帧更新回调表
};

} // namespace engine::core
