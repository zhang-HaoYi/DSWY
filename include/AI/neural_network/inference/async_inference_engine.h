// async_inference_engine.h - 异步推理引擎（单 worker + 有界输入队列 + 运动补偿）
//
// 功能：
// - 接管已构建完成的 InferenceEngine（build_dag / load / set_device /
//   set_postprocess_config 均已在外部完成），专用工作线程串行执行 predict，
//   与调用方线程（采集 / 绘制显示）天然重叠。
// - 输入侧有界 FIFO（默认深度 2，队满丢最旧 DropOldest）：吸收推理耗时抖动，
//   避免单槽覆盖式「撞上忙帧就整帧跳过」的严重跳帧；吞吐硬不足时仍会丢帧
//   （推理吞吐 < 采集帧率的持续过载下无解，属预期语义）。
// - 结果侧单槽最新覆盖：显示端永远拿最新完成结果，中间结果不必逐张送达。
// - submit_frame：裸帧提交——主线程只交 BGR 像素指针，worker 内做 letterbox
//   再 predict（像素变换移出主线程热路径）；主线程用 compute_letterbox_meta
//   纯算术推导画布→原图映射供画框，无需持有 letterbox 结果。submit(Tensor)
//   与 submit_frame 可混用，形态随帧独立。
// - 运动补偿（Options::motion_compensation，默认开）：取结果侧按检测框速度
//   ×实测延迟（提交→取结果）线性外推框位置，抵消推理管线感知滞后；轨迹状态
//   机为独立组件 motion_compensator（本头文件内，可被测试直接驱动合成数据）。
//
// 设计约束：
// - 同一时刻仅 worker 线程触碰引擎本体（predict 串行独占）——TensorRouter
//   裸 map 无锁，双线程并发 predict 必互踩；本类即该约束的应用层封装。
//   例外：submit_frame 读画布须持 config_mutex_ 与 worker 应用热更新互斥
//   （防跨线程裸读数据竞争）；读完立即释放再取 input_mutex_，两锁永不嵌套。
// - GL 后端（T3 纯投递）：worker 不再切绑 GPU 上下文，predict 内的 GL 工作经
//   RHI 唯一执行线程投递执行，worker 只投递并等待 fence。Options::gl_make_current_on_worker
//   默认 false（保留该字段仅为兼容既有调用形态，当前实现置 true 亦不切绑）；
//   主线程等待点（try/wait_take_result）与每帧 submit 负责泵执行器，保证投递不被饿死。
//   worker 与执行线程分用不同帧槽，避开持槽锁等待死锁。DX12 无亲和约束，行为不变。
// - 引擎其余配置接口（build/load/set_device 等）须在构造前用完，运行期冻结；
//   后处理配置经 update_postprocess_config 帧间热更新（最多晚一帧生效）。
// - submit_frame 依赖 postprocess_config 的 input_h==input_w>0 作为 letterbox
//   画布边长——须在接管前 set_postprocess_config（或帧间热更新生效后）配置。
// - 运动补偿无随机数、无墙钟依赖：时间戳仅用 steady_clock 差值量测延迟，
//   轨迹更新与外推为纯确定性函数（给定相同 Detection 序列与时间戳输出可复现）。
//   仅处理 detections[0]（batch=1 语义；batch>1 时其余样本不补偿）。
// - 禁止拷贝/移动；析构自动 stop+join。

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/core/tensor.h"

namespace AI::neural_network::inference {

// ==================== 运动补偿轨迹组件 ====================
//
// 独立于 AsyncInferenceEngine 的小型状态机（命名空间级类而非嵌套类）：
// 引擎侧仅持有一个实例并在取结果锁内调用；测试可直接构造本类、喂合成
// Detection 序列与显式时间戳驱动全部分支（匹配/未匹配/TTL/外推/钳制），
// 无需起 worker 线程。设计为值语义、无锁——并发安全由持有方（引擎的
// result_mutex_）保证。
class motion_compensator {
public:
    // 可调参数（全部默认值即生产取值，注释给出选取依据）
    struct config {
        // 匹配 IoU 阈值：贪心匹配只接受 IoU 超此值的 (det,track) 对。
        // 0.3 是常见多目标跟踪下限——再低易把邻近异物错配成同目标（速度被污染），
        // 再高会在快速运动/低帧率下脱跟（退化为每帧新建轨迹，EMA 永不收敛）。
        float match_iou_threshold = 0.3f;
        // 速度 EMA 新权重 α：vel = (1-α)·vel + α·raw_v。0.5 平衡「响应突变」
        // 与「抑制单帧检测抖动」——α 过大速度跟噪声抖，过小外推滞后。
        float velocity_ema_alpha = 0.5f;
        // 轨迹 TTL：连续 unmatched_age 超过此值即清除。2 ≈ 容忍两帧遮挡/漏检，
        // 第三帧仍无匹配说明目标已离开。
        int track_ttl = 2;
        // 延迟钳上限（秒）：结果槽可能被久置后才取走，latency 过大时
        // vel×latency 会把框甩到不合理位置——钳到 0.25s（约 4fps 极端滞后）。
        float max_latency_s = 0.25f;
        // 单轴位移上限系数：外推位移不超过该轴框边长的此比例。
        // 0.5×边长——目标一个框内最多「平移半个身位」，防方向突变（如检测跳变）
        // 配合残留速度把框甩出目标。
        float max_displacement_ratio = 0.5f;
        // dt 下限（秒）：两次匹配间隔小于此值时视为同一时刻，不更新速度
        //（raw_v=(det−box)/dt 在 dt→0 时爆炸）。
        float dt_epsilon_s = 1e-4f;
    };

    explicit motion_compensator(config cfg = {}) : cfg_(cfg) {}

    // 处理一帧成功结果的检测表：更新轨迹（匹配→EMA 速度）并返回外推后的框表。
    // @param dets       画布系归一化 ltrb 检测（本次 predict 原始输出，不改入参）
    // @param submit_tp  本帧入队时间戳（匹配轨迹用它算 dt=本次 submit−track.t_last）
    // @param latency_s  取结果侧实测延迟（秒，内部钳到 max_latency_s）
    // @return 外推后的框表（顺序与入参一致；class_id/confidence 沿用原始检测）
    // 语义：dets 非空=更新轨迹+外推返回；dets 空=清空全部轨迹并原样返回空
    //（成功空结果视为场景无目标，旧轨迹失去意义）。
    std::vector<Detection> process(const std::vector<Detection>& dets,
                                   std::chrono::steady_clock::time_point submit_tp,
                                   float latency_s);

    // 清空全部轨迹（成功空结果时由 process 内部调用；测试可直接调）
    void clear() { tracks_.clear(); }

    size_t track_count() const { return tracks_.size(); }
    const config& cfg() const { return cfg_; }

private:
    // 单条轨迹：最近一次匹配框 + 匹配时刻 + 2 分量速度（vx,vy，归一化单位/秒，
    // 平移模型：同一轴的 l/r 共用 vx、t/b 共用 vy）+ 连续未匹配计数
    struct track {
        float l = 0.f, t = 0.f, r = 0.f, b = 0.f;  // 归一化 ltrb
        std::chrono::steady_clock::time_point t_last{};
        float vx = 0.f, vy = 0.f;  // 速度（画布归一化单位/秒）；新建轨迹恒 0
        int unmatched_age = 0;     // 连续未匹配帧数；匹配成功清零
        int class_id = -1;         // 类别（匹配的 class 过滤条件）
    };

    config cfg_;
    std::vector<track> tracks_;
};

// 异步推理引擎
class AsyncInferenceEngine {
public:
    // 溢出策略（v1 仅 DropOldest；Block 预留）
    enum class overflow_policy {
        drop_oldest   ///< 队满丢最旧（默认；实时语义：保最新 N 帧）
        // block,     // 队满阻塞 submit（预留；相机层仍覆盖式，端到端不丢帧做不到）
    };

    struct Options {
        size_t input_queue_depth = 2;   ///< 输入队列深度（0 视为 1）；2 ≈ 吸收一帧抖动
        overflow_policy overflow = overflow_policy::drop_oldest;
        bool gl_make_current_on_worker = false;  ///< 兼容旧调用形态的保留开关；worker 纯投递，不再切绑（CPU 推理无影响）
        // 运动补偿：取结果侧按检测框速度×实测延迟线性外推，抵消感知滞后。
        // 关闭时取结果位级不变（零状态更新、零位移）。
        bool motion_compensation = true;
    };

    // 带帧身份的推理结果：frame_id 与 submit/submit_frame 时传入的 id 一一对应，
    // 供调用方按 id 对齐本地配对队列（跳过被结果槽覆盖丢弃的帧，根治永久错配）。
    // 不改公共 InferenceResult（避免影响 InferenceEngine 直接使用方）。
    struct AsyncResult {
        InferenceResult result;   ///< 原始推理结果（ok/error/detections 等）
        uint64_t frame_id = 0;    ///< 对应 submit 时传入的帧 id
        // ——以下为引擎内部承载字段，调用方勿依赖其细节（可能随实现调整）——
        std::chrono::steady_clock::time_point submit_tp{};  ///< 入队时刻（运动补偿延迟量测用）
    };

    // 统计（原子计数，任意线程可读）
    struct Stats {
        uint64_t submitted = 0;        ///< submit/submit_frame 调用次数
        uint64_t accepted = 0;         ///< 实际入队帧数
        uint64_t dropped_input = 0;    ///< 队满被丢弃的输入帧数
        uint64_t completed = 0;        ///< worker 完成的 predict 次数（含失败）
        uint64_t dropped_output = 0;   ///< 结果槽被覆盖未取走的结果数
        uint64_t take_result = 0;      ///< try/wait_take_result 成功取走结果数
        uint64_t motion_compensated = 0;  ///< 取结果时送入运动补偿处理的成功结果数
                                          ///<（detections 非空即计，含零位移）
        float last_elapsed_ms = 0.0f;  ///< 最近一次 predict 引擎耗时（worker 写）
    };

    // 接管已配置完成的引擎（所有权移交；空指针视为无效对象，所有操作安全空转）
    explicit AsyncInferenceEngine(std::unique_ptr<InferenceEngine> engine,
                                  Options opts = {});
    ~AsyncInferenceEngine();

    AsyncInferenceEngine(const AsyncInferenceEngine&) = delete;
    AsyncInferenceEngine& operator=(const AsyncInferenceEngine&) = delete;
    AsyncInferenceEngine(AsyncInferenceEngine&&) = delete;
    AsyncInferenceEngine& operator=(AsyncInferenceEngine&&) = delete;

    // 提交一帧输入（移动语义）。队满按 overflow 策略处理（DropOldest 丢最旧）。
    // 任意线程可调用；不阻塞（DropOldest 下）。
    // frame_id：调用方分配的帧身份（自增计数即可），随结果原样带回，用于按 id
    // 对齐本地配对队列；缺省 0 仅兼容不需要身份对齐的旧调用形态。
    // 返回本次因队满被丢弃的帧数（0 或 ≥1），供调用方同步丢弃配对的原始帧。
    // 语义：引擎无效（空接管）或已 stop 时，输入**不入队**且返回 0——
    // 调用方应先判 valid() && running() 再决定是否压入本地配对帧，避免 pending
    // 无限累积（未入队的帧永不会有结果返回）。
    size_t submit(Tensor input, uint64_t frame_id = 0);

    // 提交一帧裸 BGR 像素（与 submit 同语义，像素变换移入 worker）：
    // - bgr 为 HWC 布局行优先指针，长度 width*height*3；本方法**拷贝**像素入队
    //   （调用方可立即复用/覆盖源缓冲），worker 弹出后做 letterbox 再 predict。
    // - letterbox 画布边长从接管引擎的 postprocess_config 推导（要求
    //   input_h==input_w 且 >0）；不满足则**不入队**返回 0 并打一次性告警
    //  （须先 set_postprocess_config 配置方图输入尺寸）。
    // - 与 submit 可混用：InputItem 形态随帧独立，worker 按形态分别处理。
    // - 统计计数（submitted/accepted/dropped_input）与 submit 复用同一组原子。
    size_t submit_frame(const uint8_t* bgr, int width, int height,
                        uint64_t frame_id = 0);

    // 取最新完成结果（含 frame_id）；自上次 take 以来无新结果则 nullopt（非阻塞）。
    // 结果槽为最新覆盖：中间结果被覆盖时其 frame_id 永不返回，调用方按 id
    // 跳过本地队列中 id 更小的配对帧即可。
    // Options::motion_compensation 开启时，在返回前对成功结果的检测表做
    // 速度×延迟外推（状态与延迟量测均为引擎内部，调用方无感）。
    std::optional<AsyncResult> try_take_result();

    // 阻塞等待新结果（timeout 唤醒时无结果返回 nullopt）。运动补偿语义同 try_take。
    std::optional<AsyncResult> wait_take_result(std::chrono::milliseconds timeout);

    // 帧间热更新后处理配置（置信度/NMS 阈值等）。加锁写 pending，
    // worker 每帧 predict 前快照应用——除 submit_frame 在 config_mutex_ 内
    // 只读 postprocess_config 画布字段（见类头例外段）外，引擎方法仅 worker 调用。
    void update_postprocess_config(const PostProcessConfig& config);

    // 统计快照（last_elapsed_ms 为 relaxed 读，允许轻微陈旧）
    Stats stats() const;

    // 停止 worker（幂等）；析构自动调用。停止前已入队的帧不再消费。
    void stop();

    // worker 是否仍在运行
    bool running() const { return running_.load(std::memory_order_acquire); }

    // 引擎是否有效（构造时接管非空）
    bool valid() const { return engine_ != nullptr; }

private:
    void worker_loop();

    // 提交时间戳（submit/submit_frame 入队时记录，随 InputItem→AsyncResult 带回，
    // 供取结果侧量测 latency_s=take_now−submit_tp 做运动补偿）
    using steady_clock = std::chrono::steady_clock;

    // 输入队列元素：张量与裸帧为互斥的两种输入形态（一帧恰好携带其一），
    // 张量的帧身份（frame_id）与入队时间戳（submit_tp）两种形态共用
    struct InputItem {
        Tensor input;                  ///< Tensor 形态：已完成 letterbox 的网络输入
        std::vector<uint8_t> raw_bgr;  ///< 裸帧形态：HWC BGR 像素拷贝（与 input 互斥）
        int raw_w = 0;                 ///< 裸帧宽（仅裸帧形态有效）
        int raw_h = 0;                 ///< 裸帧高（仅裸帧形态有效）
        bool is_raw_frame = false;     ///< true=裸帧形态（worker 先 letterbox）
        uint64_t frame_id = 0;
        steady_clock::time_point submit_tp{};  ///< 入队时刻（延迟量测）
    };

    // 取结果共用逻辑（try/wait 两函数共享，防重复实现）：调用方须已持 result_mutex_。
    // 返回槽内结果（已 move），或 nullopt（无新结果）；内部在需要时做运动补偿。
    std::optional<AsyncResult> take_result_locked_();

    std::unique_ptr<InferenceEngine> engine_;  ///< predict/热更新仅 worker 触碰
    ///<（stop/join 后析构）；例外：submit_frame 在 config_mutex_ 内只读
    ///< postprocess_config 画布字段
    Options opts_;

    // 输入队列（mutex 保护；worker 弹出，调用方 push）
    mutable std::mutex input_mutex_;
    std::condition_variable input_cv_;
    std::deque<InputItem> input_queue_;
    bool canvas_guard_warned_ = false;  ///< submit_frame 画布不合法告警去重（input_mutex_ 下读写）

    // 结果槽（mutex 保护；worker 写覆盖，调用方 take；带 frame_id）
    mutable std::mutex result_mutex_;
    std::condition_variable result_cv_;
    std::optional<AsyncResult> result_slot_;
    bool has_new_result_ = false;  ///< 自上次 take 以来是否有未取新结果

    // 运动补偿轨迹状态（仅在 result_mutex_ 保护下由取结果路径读写，与结果槽同锁）
    motion_compensator motion_;

    // 后处理配置热更新（pending 由调用方写，worker 帧前应用）
    mutable std::mutex config_mutex_;
    std::optional<PostProcessConfig> pending_config_;

    std::atomic<bool> stop_{false};
    std::atomic<bool> running_{false};
    std::thread worker_;

    // 统计原子
    std::atomic<uint64_t> stat_submitted_{0};
    std::atomic<uint64_t> stat_accepted_{0};
    std::atomic<uint64_t> stat_dropped_input_{0};
    std::atomic<uint64_t> stat_completed_{0};
    std::atomic<uint64_t> stat_dropped_output_{0};
    std::atomic<uint64_t> stat_take_result_{0};
    std::atomic<uint64_t> stat_motion_compensated_{0};
    std::atomic<float> stat_last_elapsed_ms_{0.0f};
};

} // namespace AI::neural_network::inference
