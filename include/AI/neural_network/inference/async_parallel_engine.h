// async_parallel_engine.h - 多帧在途异步推理引擎（保序交付 / 满队列丢最旧）
//
// 功能：
// - 接管一个已配置完成的 IInferenceEngine（单引擎、单套算子、单份权重，均不复制），
//   在其外面做「多帧在途」的异步封装：外部只看到最多 max_inflight 帧在途。
// - **保序交付**：帧结果按发出序号（seq）单调交出——帧 N 的结果一定先于帧 N+1，
//   即使 N+1 先算完（并发引擎下）也不会插队。
// - **两个取结果出口（T4）**：`try_take_result` / `wait_take_result` 走**保序**通道
//   （语义自始至终不变）；`try_take_latest` 走**非保序取最新**通道——直接交付在途表中
//   seq 最大且已完成的帧，不等前序慢帧，被取走的 seq 记入 skipped_seq_ 由保序序列越过
//   （保证剩余帧不会因少量跳过而死等）。选择建议与语义差异见开发手册
//   docs/开发手册/ai/neural_network/inference/async_parallel_engine.md §10。
// - **满队列丢最旧**：在途帧数达到 max_inflight 时再提交，丢弃最旧的
//   「尚未进入引擎」的帧并计入 dropped；若在途帧已全部进入引擎（无法取消），
//   则丢弃本次提交，同样计入 dropped。
// - 统计：dropped / 在途帧数 / 在途峰值 / 同时进入 predict 的峰值 / 完成 / 失败 /
//   交付 / 已交付未取走被丢（dropped_output）。
//
// 与 AsyncInferenceEngine 的分工：
// - AsyncInferenceEngine：单 worker 串行 + 结果单槽最新覆盖（V1 实时显示语义）。
// - AsyncParallelEngine：多帧在途 + 保序交付（V2 并行引擎的异步外壳）。
//
// 线程与执行模型（重要）：
// - 复用进程内**既有** runtime::thread_pool：本类**绝不**调用 init()
//   （thread_pool::init 对已初始化单例直接抛异常；core_threads==0 会降级为 1）。
//   池在派发时刻未初始化时，本类退化为在派发线程内联执行（不 init 池）。
// - 派发线程（本类自有 std::thread）只做「取帧 + 投递」，不等结果。
// - **两种执行载体**（由引擎声明决定，见下）：
//   ① 池任务（缺省）：`IInferenceEngine::requires_dedicated_driver_thread()==false`
//      ⇒ 帧体投到全局线程池执行（V1/自定义引擎，行为与第 1 子轮完全一致）；
//   ② 专用帧线程：引擎声明需要非池驱动线程（V2 ParallelInferenceEngine）⇒ 每帧起一个
//      短命 std::thread 执行 predict，线程生命期由 live_driver_threads_ 跟踪（stop 等待归零）。
//      原因：V2 的帧内 inter-op 要在驱动线程上向全局池提交子任务并**阻塞等待**；若驱动
//      线程本身就是池任务，嵌套「提交+等待」会触发 in_pool_task 死锁防护（方案明令禁止）。
// - 引擎内并发上限 = max_inflight（引擎声明 supports_concurrent_predict()==true）
//   或 1（缺省 false，如 V1 InferenceEngine——其 TensorRouter 裸 map 无锁，并发
//   predict 会互踩）。是否真并行由引擎实现声明，本类只做上限约束与调度。
// - **错峰派发（staggered dispatch）**：只改「派发时机」，准入/交付/统计/接口全不动。
//   派发间隔下限 = 滚动估计的单帧服务时长 / max_inflight（service/N）——多槽同时空出
//   或首轮准入时按该间隔错峰起跑，避免慢服务下完成聚成「连发 + 长空窗」；槽空出自
//   补位（距上次派发已达间隔则完成即派，不人为制造延迟）。事件驱动（条件变量通知 +
//   定时等待），无 sleep 轮询、无新增线程。bootstrap 细节（估计未知时的首轮先验、
//   快服务不被先验拖慢的原因）见 async_parallel_engine.cpp 的 dispatcher_loop()。
// - GL 上下文线程亲和：池任务/专用帧线程都不固定，本类不支持 GL 后端（T6 口径下 GL 下
//   V2 显式退化为 V1）；DX12/CPU 无亲和约束。
//
// 设计约束：
// - 引擎配置（build_dag/load/set_device/set_postprocess_config/set_training）必须在
//   构造本类前完成，运行期冻结（本类只调 predict）。
// - 禁止拷贝/移动；析构自动 stop()（join 派发线程 + 等待在飞执行体收尾）。
// - 并行决策在引擎侧：本类只按引擎声明并发上限与执行载体；V2 的帧内 inter-op、
//   每算子守卫、intra-op 接线都在 ParallelInferenceEngine（第 2 子轮已落地）。

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <vector>

#include "AI/neural_network/inference/i_inference_engine.h"
#include "AI/neural_network/core/tensor.h"

namespace AI::neural_network {
namespace inference {

// 多帧在途异步推理引擎
class AsyncParallelEngine {
public:
    // 选项
    struct Options {
        // 在途帧上限（同时「已接受、尚未交付」的最大帧数），缺省 3，可配；0 视为 1。
        // 它同时约束引擎内并发（引擎声明并发安全时）与队列满丢最旧的判定口径。
        size_t max_inflight = 3;
    };

    // 带帧身份与发出序号的推理结果
    struct AsyncResult {
        InferenceResult result;   ///< 原始推理结果（ok/error/detections 等）
        uint64_t frame_id = 0;    ///< submit 时传入的帧 id（原样带回，供调用方配对）
        uint64_t seq = 0;         ///< 引擎内部发出序号（单调递增；被丢弃的帧无结果）
        // ——以下为内部承载字段，调用方勿依赖其细节——
        std::chrono::steady_clock::time_point submit_tp{};  ///< 入队时刻
    };

    // 统计（任意线程可读；快照语义）
    struct Stats {
        uint64_t submitted = 0;       ///< submit 调用次数（含被拒绝/丢弃）
        uint64_t accepted = 0;        ///< 实际接受的帧数
        uint64_t dropped = 0;         ///< 满队列丢最旧 + 无法丢时丢本次的累计帧数
        uint64_t completed = 0;       ///< 引擎 predict 完成次数（含失败）
        uint64_t failed = 0;          ///< predict 结果 ok==false 次数
        uint64_t delivered = 0;       ///< 被 try/wait_take_result 或 try_take_latest 取走的帧数（两出口合计）
        uint64_t taken_latest = 0;    ///< [T4] 被 try_take_latest 取走的帧数（其 seq 在保序序列中被越过）
        uint64_t dropped_output = 0;  ///< 已交付但久未取走、投递队列满被丢最旧的帧数
        size_t in_flight = 0;         ///< 当前在途帧数（已接受、未交付）
        size_t peak_in_flight = 0;    ///< 在途帧数历史峰值（≤ max_inflight）
        size_t max_inflight = 0;      ///< 配置的在途上限
        size_t peak_concurrent = 0;   ///< 同时处于引擎 predict 内的峰值（≤ max_inflight）
        float last_elapsed_ms = 0.0f; ///< 最近一次 predict 的引擎耗时（worker 写）
    };

    // 接管已配置完成的引擎（所有权移交；空指针视为无效对象，所有操作安全空转）
    explicit AsyncParallelEngine(std::unique_ptr<IInferenceEngine> engine,
                                 Options opts = {});
    ~AsyncParallelEngine();

    AsyncParallelEngine(const AsyncParallelEngine&) = delete;
    AsyncParallelEngine& operator=(const AsyncParallelEngine&) = delete;
    AsyncParallelEngine(AsyncParallelEngine&&) = delete;
    AsyncParallelEngine& operator=(AsyncParallelEngine&&) = delete;

    // 提交一帧输入（移动语义）。任意线程可调用；不阻塞。
    // 在途已满时按「丢最旧」语义处理：优先丢弃最旧的排队帧，其次丢弃本次提交。
    // @param frame_id 调用方分配的帧身份，随结果原样带回，用于按 id 对齐本地配对队列
    // @return 本次因满队列被丢弃的帧数（0 或 1），供调用方同步丢弃配对的原始帧；
    //         引擎无效或已 stop 时输入不入队且返回 0（调用方应先判 valid() && running()）。
    size_t submit(Tensor input, uint64_t frame_id = 0);

    // 提交一帧**裸 BGR**（HWC uint8，长度 width*height*3）——与 AsyncInferenceEngine 同形。
    //
    // 与 submit(Tensor) 的关系（契约）：
    // - **同一准入/交付通道**：两者共用同一个在途表、同一个「满队列丢最旧」判定、同一套
    //   统计口径与同一条保序交付序列 ⇒ 混用不破坏 seq 单调，返回值语义完全相同
    //   （本次因满队列被丢弃的帧数 0/1）。唯一区别是入队载荷形态：本入口存**像素**，
    //   submit 存已做好的网络输入 Tensor。
    // - **letterbox 归属执行侧**：本入口只把像素**拷贝**入队（调用方可立即复用源缓冲），
    //   等比缩放 + 灰边 padding + HWC→NCHW + uint8→float 的像素变换全部在**执行侧**
    //   （execute_frame_，即池任务 / 专用帧线程）里、predict 之前完成。故「提交了但随后
    //   被丢弃」的帧**不承担**任何 4.9MB 级像素变换（只担一次 memcpy），这是本入口存在的
    //   全部理由。
    // - **画布边长口径**：取自被接管引擎的 postprocess_config()（要求方图且 >0，
    //   与 AsyncInferenceEngine::submit_frame 同源）。本类**不新增 Options 字段**：
    //   demo 在移交所有权之前已 `engine->set_postprocess_config(pcfg)` 且
    //   `pcfg.input_h = pcfg.input_w = k_input_size(640)`，故引擎内推导与 demo 的
    //   k_input_size 是同一常量、单一事实源；新增带缺省值的 Options 反而会多出一个
    //   可能与 demo 不一致的口径。取不到合法方图 ⇒ 一次性 `_war` 告警并拒绝入队（返回 0）。
    //   （线程安全：本类从不调用 set_postprocess_config，引擎配置在构造前冻结——见
    //   「设计约束」段，故此处读配置无并发写者。）
    // - **异常兜底**：letterbox 失败与 predict 异常都在执行侧转成 `ok==false` 结果
    //   （随保序交付交出），绝不向 worker 线程外抛异常。
    // @param bgr     HWC uint8 BGR 像素（行优先，长度 width*height*3）；nullptr ⇒ 拒绝入队
    // @param width   原图宽（像素，>0）
    // @param height  原图高（像素，>0）
    // @return 本次因满队列被丢弃的帧数（0 或 1）；参数非法/画布口径非法/引擎无效或
    //         已 stop ⇒ 不入队且返回 0（与 submit 一致；调用均已计入 Stats::submitted）。
    size_t submit_frame(const uint8_t* bgr, int width, int height, uint64_t frame_id = 0);

    // 取下一个**按序**结果；自上次 take 以来无可交付结果则 nullopt（非阻塞）。
    // 交付顺序严格按 seq 单调递增：并发完成导致的乱序完成不会乱序交付。
    std::optional<AsyncResult> try_take_result();

    // [T4] 取**最新**已完成的结果（**非保序**出口，非阻塞）：
    // 直接交付在途表 in_flight_ 中 **seq 最大且 st==done** 的帧，**不等前序慢帧**；
    // 在途表里没有已完成帧时退回保序通道（delivery_ 中已按序释放的结果，取最旧一份）。
    // 无可交付结果 ⇒ nullopt。
    //
    // 与 try_take_result 的语义差异（详见开发手册 async_parallel_engine.md §10）：
    // - **保序出口**：seq 单调、永不跳号；前序慢帧会把后序**已完成**帧一起压住
    //   （P1-2：在途 3 时「最新一帧」的感知延迟会跳到慢帧量级）。
    // - **本出口**：按「谁最新交谁」，被取走的 seq 记入 skipped_seq_，由保序序列越过
    //   （release_locked_ 与 dropped_seq_ 同一越序机制）⇒ 后续帧不会因这些跳过而死等，
    //   保序通道随后仍能正常推进；每次取最新都同步推进一次 release_locked_。
    // - **选择建议**：只关心最新一帧的显示端（demo V2）用本出口；需要逐帧完整、顺序
    //   可核对的下游（bench、录像回放、逐帧对拍）用保序出口。两者可混用：混用时
    //   同一帧只会被交出一次，统计 delivered/taken_latest 各记一次。
    std::optional<AsyncResult> try_take_latest();

    // 阻塞等待下一个按序结果（timeout 唤醒时无结果返回 nullopt）。
    std::optional<AsyncResult> wait_take_result(std::chrono::milliseconds timeout);

    // 统计快照
    Stats stats() const;

    // 停止：不再接受新帧、丢弃全部排队帧；等待在飞池任务收尾。幂等；析构自动调用。
    void stop();

    // 派发线程是否仍在运行
    bool running() const { return running_.load(std::memory_order_acquire); }

    // 引擎是否有效（构造时接管非空）
    bool valid() const { return engine_ != nullptr; }

    // 配置的在途上限（0 已归一为 1）
    size_t max_inflight() const { return opts_.max_inflight; }

private:
    // 单帧在途状态
    struct frame_slot {
        enum class state {
            pending,    ///< 已接受，等待派发（可被「丢最旧」丢弃）
            executing,  ///< 已进入引擎 predict（不可取消）
            done,       ///< 已完成，等待前序帧交付（保序）
            dropped     ///< 已丢弃（不产生结果，交付序列越过它）
        };

        uint64_t seq = 0;          ///< 发出序号（单调）
        uint64_t frame_id = 0;     ///< 调用方帧身份
        Tensor input;              ///< 网络输入（派发后仍持有，供引擎读取）
        // T3：裸帧载荷（submit_frame 专用）。与 input 二选一：
        //   is_raw_frame==false ⇒ predict(slot->input)
        //   is_raw_frame==true  ⇒ 执行侧先 letterbox_bgr_to_nchw(raw_bgr,...) 再 predict
        // **只存像素、不存张量**：画布边长与像素变换全部推迟到执行侧，
        // 故被「满队列丢最旧」丢弃的裸帧不承担任何缩放/NCHW 变换成本。
        std::vector<uint8_t> raw_bgr;  ///< HWC uint8 BGR（长度 w*h*3）
        int raw_w = 0;                 ///< 原图宽
        int raw_h = 0;                 ///< 原图高
        bool is_raw_frame = false;     ///< true ⇒ 走裸帧形态（执行侧 letterbox）
        std::chrono::steady_clock::time_point submit_tp{};  ///< 入队时刻
        std::chrono::steady_clock::time_point dispatch_tp{};  ///< 派发时刻（服务估计的起点）
        state st = state::pending;
        InferenceResult result;    ///< 完成后的结果（st==done 有效）
    };

    // 派发线程主循环：取队首帧 → 投池（或内联执行）
    void dispatcher_loop();
    // 满队列丢最旧的准入判定（调用方须已持 mutex_）：submit 与 submit_frame 共用，
    // 保证两个入口的准入/丢弃/计数口径逐字一致。结果写 admit_granted_。
    size_t admit_locked_();
    // 池任务体：调用引擎 predict 并记录结果（**所有**退出路径都要收尾记账）；
    // T3 起兼任裸帧形态的 letterbox 执行侧（像素变换在此、predict 之前）
    void execute_frame_(const std::shared_ptr<frame_slot>& slot);
    // 按序释放已完成的帧（调用方须已持 mutex_）：推进 next_deliver_seq_，
    // 跳过 dropped 与 **[T4] 被 try_take_latest 取走的 skipped**，把 done 帧搬进 delivery_。
    void release_locked_();
    // 取结果共用逻辑（调用方须已持 mutex_）
    std::optional<AsyncResult> take_locked_();
    // 当前错峰派发的间隔下限（调用方须已持 mutex_）：
    // = 滚动估计的单帧服务时长 / max_inflight；估计未知时用 bootstrap 先验。
    std::chrono::milliseconds dispatch_interval_locked_() const;

    std::unique_ptr<IInferenceEngine> engine_;  ///< 单引擎（不复制权重/算子）
    Options opts_;
    size_t concurrency_limit_ = 1;  ///< 引擎内并发上限（引擎声明并发安全时 = max_inflight）
    // 是否用「专用帧线程」执行 predict（引擎声明 requires_dedicated_driver_thread）
    bool dedicated_driver_ = false;

    // 专用帧线程生命期跟踪（stop/析构必须等它们全部退出，线程体持有 this）
    std::mutex thread_reg_m_;
    std::condition_variable thread_exit_cv_;
    size_t live_driver_threads_ = 0;

    mutable std::mutex mutex_;      ///< 保护下列全部状态与计数
    std::condition_variable dispatch_cv_;  ///< 派发条件（有新帧可派发 / 有槽位空出 / stop）
    std::condition_variable result_cv_;    ///< 结果就绪（有序交付队列非空 / stop）
    std::condition_variable drain_cv_;     ///< 在飞池任务收尾（stop 等待用）

    std::deque<std::shared_ptr<frame_slot>> pending_;            ///< 待派发 FIFO（队首=最旧）
    std::map<uint64_t, std::shared_ptr<frame_slot>> in_flight_;  ///< seq → 在途帧（含 pending）
    std::set<uint64_t> dropped_seq_;     ///< 已丢弃但交付序列尚未越过的 seq
    // [T4] 已被 try_take_latest 取走、但交付序列尚未越过的 seq（“已放弃”标记）。
    // 作用与 dropped_seq_ 同型：release_locked_ 越过它们，否则保序通道会在该序号上
    // find 不到 ⇒ break ⇒ 后续帧死等。只增不减的风险面见手册 §10.4。
    std::set<uint64_t> skipped_seq_;
    std::deque<AsyncResult> delivery_;   ///< 已按序释放、等待取走的结果
    uint64_t next_seq_ = 0;              ///< 下一个发出序号
    uint64_t next_deliver_seq_ = 0;      ///< 下一个应交出的序号
    size_t executing_ = 0;               ///< 当前在引擎 predict 内的帧数
    // admit_locked_() 的输出：true ⇒ 本次提交可入队；false ⇒ 已丢弃本次提交。
    // 只作为「返回值 + 出参」的单次传递（锁内写、锁内读），不是跨调用的状态。
    bool admit_granted_ = true;
    // 画布口径非法时的一次性告警闸（防每帧刷屏，语义同 AsyncInferenceEngine）
    bool canvas_guard_warned_ = false;

    // —— 错峰派发状态（只影响派发时机；准入/交付/统计不读它们）——
    // 上次派发时刻：默认 epoch ⇒ 与任何真实时刻的差恒大于间隔 ⇒ 首帧立即派发。
    std::chrono::steady_clock::time_point last_dispatch_tp_{};
    // 滚动估计的单帧服务时长(ms)；<0 表示尚无首帧完成、估计未知（用 bootstrap 先验）。
    float service_est_ms_ = -1.f;

    // 统计（全部在 mutex_ 下读写，stats() 加锁快照）
    uint64_t stat_submitted_ = 0;
    uint64_t stat_accepted_ = 0;
    uint64_t stat_dropped_ = 0;
    uint64_t stat_completed_ = 0;
    uint64_t stat_failed_ = 0;
    uint64_t stat_delivered_ = 0;
    uint64_t stat_taken_latest_ = 0;   ///< [T4] 经 try_take_latest 取走的帧数
    uint64_t stat_dropped_output_ = 0;
    size_t stat_peak_in_flight_ = 0;
    size_t stat_peak_concurrent_ = 0;
    float stat_last_elapsed_ms_ = 0.0f;

    std::atomic<bool> stop_{false};
    std::atomic<bool> running_{false};
    std::thread dispatcher_;
};

} // namespace inference
} // namespace AI::neural_network
