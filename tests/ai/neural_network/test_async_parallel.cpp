// test_async_parallel.cpp - 多帧在途异步推理引擎（AsyncParallelEngine）+ InferRev 工厂测试
//
// 覆盖内容（方案 C4 + T4a 第 1 子轮）：
// - 池复用：本类绝不 init 现有线程池（池未初始化时内联执行，不改变池状态）
// - 缺省 max_inflight == 3 且可配（含 0 归一为 1）
// - 在途上限生效：同时进入 predict 的帧数不超过 max_inflight（并发引擎下恰好达到上限）
// - 保序交付：乱序完成（慢帧 0 + 快帧 1/2）时交付序号仍单调、与提交序号一致
// - 满队列丢最旧：在途满时丢 pending 队首（最旧未开始帧），dropped 计数正确
// - 满队列且无可丢排队帧（在途帧已全部进入引擎）：丢本次提交，同样计入 dropped
// - 单帧失败不破坏后续帧次序、不死锁
// - 时间线回归：慢服务突发提交 3 帧时完成间隔≈service/N、无聚簇、无长空窗（错峰派发）
// - InferRev 工厂：缺省 V1、V2 = ParallelInferenceEngine（声明并发 + 非池驱动线程）
//
// 设计约束：全部用轻量假引擎（实现 IInferenceEngine，可控延时/闸门/失败），
// 不联真实网络、不碰 GPU、无相机；用例确定性来自闸门（可控并发时序）。

#include "debug/test.hpp"

#include "AI/neural_network/inference/async_parallel_engine.h"
#include "AI/neural_network/inference/i_inference_engine.h"
#include "AI/neural_network/inference/infer_rev.h"
#include "AI/neural_network/inference/inference_engine.h"      // V1 实现（工厂缺省产物）
#include "AI/neural_network/inference/inference_factory.h"     // 头文件在 src/（内部头）
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "runtime/thread_pool.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::inference;

// ==============================================================================
// 轻量假引擎：可控并发声明 / 可控延时 / 可控闸门 / 可控失败
// ==============================================================================
//
// 帧身份编码在输入 Tensor 的单个元素里（predict 只能拿到 Tensor），
// 结果 outputs 原样回传输入以便调用方核对「哪些帧被丢弃/交付」。
class mock_inference_engine : public IInferenceEngine {
public:
    explicit mock_inference_engine(bool concurrent_predict)
        : concurrent_predict_(concurrent_predict) {}

    // ── 契约里被 AsyncParallelEngine 消费的唯一能力声明 ──
    bool supports_concurrent_predict() const override { return concurrent_predict_; }

    // ── 测试观测面 ──
    int peak_concurrent() const { return peak_concurrent_.load(std::memory_order_relaxed); }
    int entered() const { return entered_.load(std::memory_order_relaxed); }

    void set_fail_id(int id) { fail_id_.store(id, std::memory_order_relaxed); }

    void set_delay_ms(int id, int ms) {
        std::lock_guard lock(delay_m_);
        delay_ms_[id] = ms;
    }

    // 闸门：arm 之后所有 predict 在闸门处等待，open 后放行（构造确定性的在途时序）
    void arm_gate() { gate_enabled_.store(true, std::memory_order_relaxed); }
    void open_gate() {
        {
            std::lock_guard lock(gate_m_);
            gate_open_ = true;
        }
        gate_cv_.notify_all();
    }
    // 等待累计进入 predict 的帧数达到 n（超时返回 false）
    bool wait_entered(int n, int timeout_ms) {
        std::unique_lock lock(gate_m_);
        return gate_cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                                 [this, n]() {
                                     return entered_.load(std::memory_order_relaxed) >= n;
                                 });
    }

    mylib::result<InferenceResult> predict(const Tensor& input) override {
        const int id = input.size() > 0 ? static_cast<int>(input.data()[0]) : -1;

        // 并发观测：进入 predict 即 +1，退出前 -1
        const int cur = concurrent_now_.fetch_add(1, std::memory_order_acq_rel) + 1;
        int peak = peak_concurrent_.load(std::memory_order_relaxed);
        while (cur > peak &&
               !peak_concurrent_.compare_exchange_weak(peak, cur,
                                                       std::memory_order_relaxed)) {
        }
        {
            // 在 gate_m_ 下增长 entered_：避免 wait_entered 的谓词检查与通知丢竞态
            std::lock_guard lock(gate_m_);
            entered_.fetch_add(1, std::memory_order_relaxed);
        }
        gate_cv_.notify_all();

        {
            std::unique_lock lock(gate_m_);
            gate_cv_.wait(lock, [this]() {
                return !gate_enabled_.load(std::memory_order_relaxed) || gate_open_;
            });
        }

        const int delay = delay_of(id);
        if (delay > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(delay));
        }

        concurrent_now_.fetch_sub(1, std::memory_order_acq_rel);

        InferenceResult r;
        if (id == fail_id_.load(std::memory_order_relaxed)) {
            r.ok = false;
            r.error = "mock 故意失败";
            return mylib::result<InferenceResult>::success(std::move(r));
        }
        r.outputs.push_back(input);
        r.elapsed_ms = 1.0f;
        r.ok = true;
        return mylib::result<InferenceResult>::success(std::move(r));
    }

    // ── 其余契约：本测试不驱动，返回确定性失败/空实现（保证接口可独立实现） ──
    mylib::result<Tensor> forward(const Tensor&) override {
        return mylib::result<Tensor>::failure(mylib::error_code::unsupported,
                                              "mock 不支持 forward");
    }
    mylib::result<std::vector<Tensor>> forward_batch(const std::vector<Tensor>&) override {
        return mylib::result<std::vector<Tensor>>::failure(
            mylib::error_code::unsupported, "mock 不支持 forward_batch");
    }
    mylib::result<void> build_dag(const NetworkConfig&) override {
        return mylib::result<void>::success();
    }
    mylib::result<std::vector<Tensor>> forward_dag(const std::vector<Tensor>&) override {
        return mylib::result<std::vector<Tensor>>::failure(
            mylib::error_code::unsupported, "mock 不支持 forward_dag");
    }
    mylib::result<InferenceResult> predict_batch(const std::vector<Tensor>&) override {
        return mylib::result<InferenceResult>::failure(
            mylib::error_code::unsupported, "mock 不支持 predict_batch");
    }
    mylib::result<std::vector<Detection>> detect(const std::vector<Tensor>&,
                                                 const NMSConfig&) override {
        return mylib::result<std::vector<Detection>>::failure(
            mylib::error_code::unsupported, "mock 不支持 detect");
    }
    mylib::result<PostResult> postprocess(const Tensor&) override {
        return mylib::result<PostResult>::failure(mylib::error_code::unsupported,
                                                  "mock 不支持 postprocess");
    }
    mylib::result<void> save(const std::string&) const override {
        return mylib::result<void>::failure(mylib::error_code::unsupported,
                                            "mock 不支持 save");
    }
    mylib::result<void> load(const std::string&) override {
        return mylib::result<void>::success();
    }
    void set_postprocess_config(const PostProcessConfig& config) override { post_config_ = config; }
    const PostProcessConfig& postprocess_config() const override { return post_config_; }
    void set_training(bool) override {}
    void set_device(compute::compute_device d) override { device_ = d; }
    compute::compute_device device() const override { return device_; }
    const std::vector<std::shared_ptr<OperatorBase>>& operators() const override {
        return ops_;
    }

private:
    int delay_of(int id) const {
        std::lock_guard lock(delay_m_);
        auto it = delay_ms_.find(id);
        return it == delay_ms_.end() ? 0 : it->second;
    }

    bool concurrent_predict_ = false;

    std::atomic<int> concurrent_now_{0};
    std::atomic<int> peak_concurrent_{0};
    std::atomic<int> entered_{0};
    std::atomic<int> fail_id_{-1};

    mutable std::mutex delay_m_;
    std::map<int, int> delay_ms_;

    std::mutex gate_m_;
    std::condition_variable gate_cv_;
    std::atomic<bool> gate_enabled_{false};
    bool gate_open_ = false;  // gate_m_ 保护

    PostProcessConfig post_config_;
    compute::compute_device device_ = compute::compute_device::CPU;
    std::vector<std::shared_ptr<OperatorBase>> ops_;
};

// ==================== 工具 ====================

// 帧身份编码在单元素 Tensor 里（mock 用它决定延时/失败，结果 outputs 原样回传）
static Tensor make_frame_input(uint64_t frame_id) {
    return Tensor({1u}, {static_cast<float>(frame_id)});
}

// 确保池就绪（无参 init() = 本机硬件并发数；测试 1 会先以未初始化态跑，此处兜底幂等）
static bool ensure_pool() {
    auto& pool = runtime::get_pool();
    if (!pool.is_initialized()) {
        pool.init();
    }
    return pool.is_initialized();
}

// 取走 n 个结果（每步 5s 超时防死锁挂住 CI），返回实际取到的 frame_id 序列
static std::vector<uint64_t> take_n(AsyncParallelEngine& engine, size_t n,
                                    std::vector<InferenceResult>* results = nullptr) {
    std::vector<uint64_t> ids;
    for (size_t i = 0; i < n; ++i) {
        auto got = engine.wait_take_result(std::chrono::milliseconds(5000));
        DEBUG_EXPECT_TRUE(got.has_value());
        if (!got.has_value()) break;
        ids.push_back(got->frame_id);
        if (results) results->push_back(got->result);
    }
    return ids;
}

class async_parallel_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_built_in_registered(); }
    void tear_down() override {}
};

// ==============================================================================
// T1：池复用——本类绝不 init 现有线程池（须保持为首个注册用例）
// ==============================================================================

DEBUG_TEST_F(async_parallel_fixture, pool_is_reused_never_initialized) {
    auto& pool = runtime::get_pool();
    const bool was_uninit = !pool.is_initialized();

    auto mock = std::make_unique<mock_inference_engine>(false);
    AsyncParallelEngine engine(std::move(mock), AsyncParallelEngine::Options{2});
    DEBUG_EXPECT_TRUE(engine.valid());
    DEBUG_EXPECT_TRUE(engine.running());

    // 池未初始化时派发线程内联执行：结果照常交付
    DEBUG_EXPECT_EQ(engine.submit(make_frame_input(0), 0), static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(engine.submit(make_frame_input(1), 1), static_cast<size_t>(0));
    auto ids = take_n(engine, 2);
    DEBUG_EXPECT_EQ(ids.size(), static_cast<size_t>(2));
    if (ids.size() == 2) {
        DEBUG_EXPECT_EQ(ids[0], static_cast<uint64_t>(0));
        DEBUG_EXPECT_EQ(ids[1], static_cast<uint64_t>(1));
    }

    // 关键断言：本类不改变池的初始化状态（不得二次 init）
    if (was_uninit) {
        DEBUG_EXPECT_FALSE(pool.is_initialized());
    } else {
        DEBUG_EXPECT_TRUE(pool.is_initialized());
    }
    engine.stop();
    DEBUG_EXPECT_FALSE(engine.running());
}

// ==============================================================================
// T2：InferRev 工厂——缺省 V1；V2 转正为 ParallelInferenceEngine（不静默退化）
// ==============================================================================

DEBUG_TEST_F(async_parallel_fixture, infer_rev_factory_default_v1_and_v2_available) {
    // 缺省参数必须是 V1
    auto by_default = create_inference_engine();
    DEBUG_EXPECT_TRUE(by_default != nullptr);
    if (by_default) {
        DEBUG_EXPECT_TRUE(by_default->device() == compute::compute_device::CPU);
        // V1 串行定锚：不声明并发 predict 能力
        DEBUG_EXPECT_FALSE(by_default->supports_concurrent_predict());
    }

    auto v1 = create_inference_engine(InferRev::V1);
    DEBUG_EXPECT_TRUE(v1 != nullptr);
    DEBUG_EXPECT_TRUE(is_inference_rev_available(InferRev::V1));
    DEBUG_EXPECT_STREQ(infer_rev_name(InferRev::V1), "V1");
    DEBUG_EXPECT_STREQ(infer_rev_name(InferRev::V2), "V2");

    // V2 已转正（T4a 第 2 子轮）：非空 ParallelInferenceEngine，且声明两项能力
    auto v2 = create_inference_engine(InferRev::V2);
    DEBUG_EXPECT_TRUE(v2 != nullptr);
    DEBUG_EXPECT_TRUE(is_inference_rev_available(InferRev::V2));
    if (v2) {
        DEBUG_EXPECT_TRUE(v2->supports_concurrent_predict());
        DEBUG_EXPECT_TRUE(v2->requires_dedicated_driver_thread());
        DEBUG_EXPECT_TRUE(v2->device() == compute::compute_device::CPU);
    }

    // 未知 rev（99）：必须返回 nullptr，绝不静默退化成某个实现（质量轮未能验证项）
    DEBUG_EXPECT_TRUE(create_inference_engine(static_cast<InferRev>(99)) == nullptr);

    // InferenceEngine 确实是 IInferenceEngine（基类挂接可用，接口指针可承载 V1）
    std::unique_ptr<IInferenceEngine> as_iface = std::make_unique<InferenceEngine>();
    DEBUG_EXPECT_TRUE(as_iface != nullptr);
}

// ==============================================================================
// T3：缺省 max_inflight == 3，可配（0 归一为 1）
// ==============================================================================

DEBUG_TEST_F(async_parallel_fixture, default_max_inflight_and_configurable) {
    {
        AsyncParallelEngine engine(std::make_unique<mock_inference_engine>(false),
                                   AsyncParallelEngine::Options{});
        DEBUG_EXPECT_EQ(engine.max_inflight(), static_cast<size_t>(3));
        DEBUG_EXPECT_EQ(engine.stats().max_inflight, static_cast<size_t>(3));
    }
    {
        AsyncParallelEngine engine(std::make_unique<mock_inference_engine>(false),
                                   AsyncParallelEngine::Options{5});
        DEBUG_EXPECT_EQ(engine.max_inflight(), static_cast<size_t>(5));
        DEBUG_EXPECT_EQ(engine.stats().max_inflight, static_cast<size_t>(5));
    }
    {
        // 0 视为 1：上限为 0 会让所有提交都进不了队列
        AsyncParallelEngine engine(std::make_unique<mock_inference_engine>(false),
                                   AsyncParallelEngine::Options{0});
        DEBUG_EXPECT_EQ(engine.max_inflight(), static_cast<size_t>(1));
    }
    {
        // 空引擎：有效操作空转，不崩
        AsyncParallelEngine engine(nullptr, AsyncParallelEngine::Options{});
        DEBUG_EXPECT_FALSE(engine.valid());
        DEBUG_EXPECT_EQ(engine.submit(make_frame_input(0), 0), static_cast<size_t>(0));
        DEBUG_EXPECT_EQ(engine.stats().accepted, static_cast<uint64_t>(0));
    }
}

// ==============================================================================
// T4：在途上限生效——同时进入 predict 的帧数不超过 max_inflight
// ==============================================================================

DEBUG_TEST_F(async_parallel_fixture, max_inflight_upper_bound_enforced) {
    DEBUG_EXPECT_TRUE(ensure_pool());

    auto mock = std::make_unique<mock_inference_engine>(true);  // 声明并发安全
    mock_inference_engine* raw = mock.get();
    raw->arm_gate();  // 先让在途帧全部停在 predict 内，固定时序
    AsyncParallelEngine engine(std::move(mock), AsyncParallelEngine::Options{3});

    for (uint64_t id = 0; id < 3; ++id) {
        DEBUG_EXPECT_EQ(engine.submit(make_frame_input(id), id), static_cast<size_t>(0));
    }
    // 三帧同时进入引擎：并发峰值恰为 3（上限），不多不少
    DEBUG_EXPECT_TRUE(raw->wait_entered(3, 5000));
    DEBUG_EXPECT_EQ(raw->peak_concurrent(), 3);
    auto st = engine.stats();
    DEBUG_EXPECT_LE(st.peak_concurrent, static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(st.in_flight, static_cast<size_t>(3));
    DEBUG_EXPECT_LE(st.peak_in_flight, static_cast<size_t>(3));

    // 在途已满且三帧都已进入引擎（无排队帧可丢）⇒ 丢本次提交
    DEBUG_EXPECT_EQ(engine.submit(make_frame_input(3), 3), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(engine.submit(make_frame_input(4), 4), static_cast<size_t>(1));
    st = engine.stats();
    DEBUG_EXPECT_EQ(st.dropped, static_cast<uint64_t>(2));
    DEBUG_EXPECT_EQ(st.accepted, static_cast<uint64_t>(3));
    DEBUG_EXPECT_EQ(st.in_flight, static_cast<size_t>(3));

    raw->open_gate();
    auto ids = take_n(engine, 3);
    DEBUG_EXPECT_EQ(ids.size(), static_cast<size_t>(3));
    if (ids.size() == 3) {
        DEBUG_EXPECT_EQ(ids[0], static_cast<uint64_t>(0));
        DEBUG_EXPECT_EQ(ids[1], static_cast<uint64_t>(1));
        DEBUG_EXPECT_EQ(ids[2], static_cast<uint64_t>(2));
    }
    DEBUG_EXPECT_FALSE(engine.try_take_result().has_value());
    DEBUG_EXPECT_EQ(engine.stats().in_flight, static_cast<size_t>(0));
}

// ==============================================================================
// T5：保序交付——乱序完成也必须按提交序号交出
// ==============================================================================

DEBUG_TEST_F(async_parallel_fixture, ordered_delivery_under_out_of_order_completion) {
    DEBUG_EXPECT_TRUE(ensure_pool());

    auto mock = std::make_unique<mock_inference_engine>(true);
    mock_inference_engine* raw = mock.get();
    // 帧 0 最慢（最后完成），帧 1/2 先完成 ⇒ 完成顺序 1/2/0，交付顺序必须 0/1/2
    raw->set_delay_ms(0, 120);
    raw->set_delay_ms(1, 10);
    raw->set_delay_ms(2, 20);
    AsyncParallelEngine engine(std::move(mock), AsyncParallelEngine::Options{3});

    for (uint64_t id = 0; id < 3; ++id) {
        DEBUG_EXPECT_EQ(engine.submit(make_frame_input(id), id), static_cast<size_t>(0));
    }

    auto ids = take_n(engine, 3);
    DEBUG_EXPECT_EQ(ids.size(), static_cast<size_t>(3));
    if (ids.size() == 3) {
        DEBUG_EXPECT_EQ(ids[0], static_cast<uint64_t>(0));
        DEBUG_EXPECT_EQ(ids[1], static_cast<uint64_t>(1));
        DEBUG_EXPECT_EQ(ids[2], static_cast<uint64_t>(2));
    }
    // 完成计数到位、无丢帧、无投递溢出
    auto st = engine.stats();
    DEBUG_EXPECT_EQ(st.dropped, static_cast<uint64_t>(0));
    DEBUG_EXPECT_EQ(st.completed, static_cast<uint64_t>(3));
    DEBUG_EXPECT_EQ(st.delivered, static_cast<uint64_t>(3));
    DEBUG_EXPECT_EQ(st.dropped_output, static_cast<uint64_t>(0));
}

// ==============================================================================
// T6：满队列丢最旧——丢 pending 队首（最旧的未开始帧），dropped 计数正确
// ==============================================================================

DEBUG_TEST_F(async_parallel_fixture, full_queue_drops_oldest_pending) {
    DEBUG_EXPECT_TRUE(ensure_pool());

    // 用「串行声明」的假引擎：并发上限 1 ⇒ 帧 0 执行中、帧 1/2 稳定停在 pending
    auto mock = std::make_unique<mock_inference_engine>(false);
    mock_inference_engine* raw = mock.get();
    raw->arm_gate();
    AsyncParallelEngine engine(std::move(mock), AsyncParallelEngine::Options{3});

    DEBUG_EXPECT_EQ(engine.submit(make_frame_input(0), 0), static_cast<size_t>(0));
    // 等帧 0 真正进入 predict（此时它占住唯一执行槽，帧 1/2 只能排队）
    DEBUG_EXPECT_TRUE(raw->wait_entered(1, 5000));
    DEBUG_EXPECT_EQ(engine.submit(make_frame_input(1), 1), static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(engine.submit(make_frame_input(2), 2), static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(engine.stats().in_flight, static_cast<size_t>(3));

    // 在途满：丢最旧的排队帧（帧 1），接受帧 3
    DEBUG_EXPECT_EQ(engine.submit(make_frame_input(3), 3), static_cast<size_t>(1));
    // 再满：丢最旧的排队帧（帧 2），接受帧 4
    DEBUG_EXPECT_EQ(engine.submit(make_frame_input(4), 4), static_cast<size_t>(1));

    auto st = engine.stats();
    DEBUG_EXPECT_EQ(st.dropped, static_cast<uint64_t>(2));
    DEBUG_EXPECT_EQ(st.accepted, static_cast<uint64_t>(5));
    DEBUG_EXPECT_EQ(st.in_flight, static_cast<size_t>(3));  // 帧 0/3/4

    raw->open_gate();
    auto ids = take_n(engine, 3);
    DEBUG_EXPECT_EQ(ids.size(), static_cast<size_t>(3));
    // 被丢的是帧 1、帧 2；交付序列跳过它们后仍单调：0 → 3 → 4
    if (ids.size() == 3) {
        DEBUG_EXPECT_EQ(ids[0], static_cast<uint64_t>(0));
        DEBUG_EXPECT_EQ(ids[1], static_cast<uint64_t>(3));
        DEBUG_EXPECT_EQ(ids[2], static_cast<uint64_t>(4));
    }
    DEBUG_EXPECT_FALSE(engine.try_take_result().has_value());
    DEBUG_EXPECT_EQ(engine.stats().in_flight, static_cast<size_t>(0));
}

// ==============================================================================
// T7：单帧失败不影响后续帧次序，也不死锁
// ==============================================================================

DEBUG_TEST_F(async_parallel_fixture, single_frame_failure_keeps_order) {
    DEBUG_EXPECT_TRUE(ensure_pool());

    auto mock = std::make_unique<mock_inference_engine>(true);
    mock_inference_engine* raw = mock.get();
    raw->set_fail_id(1);  // 帧 1 故意失败
    raw->set_delay_ms(1, 40);
    AsyncParallelEngine engine(std::move(mock), AsyncParallelEngine::Options{3});

    for (uint64_t id = 0; id < 3; ++id) {
        DEBUG_EXPECT_EQ(engine.submit(make_frame_input(id), id), static_cast<size_t>(0));
    }

    std::vector<InferenceResult> results;
    auto ids = take_n(engine, 3, &results);
    DEBUG_EXPECT_EQ(ids.size(), static_cast<size_t>(3));
    if (ids.size() == 3) {
        DEBUG_EXPECT_EQ(ids[0], static_cast<uint64_t>(0));
        DEBUG_EXPECT_EQ(ids[1], static_cast<uint64_t>(1));
        DEBUG_EXPECT_EQ(ids[2], static_cast<uint64_t>(2));
    }
    DEBUG_EXPECT_EQ(results.size(), static_cast<size_t>(3));
    if (results.size() == 3) {
        DEBUG_EXPECT_TRUE(results[0].ok);
        DEBUG_EXPECT_FALSE(results[1].ok);  // 失败结果照常按序交付
        DEBUG_EXPECT_TRUE(results[2].ok);   // 后续帧不受影响
    }
    auto st = engine.stats();
    DEBUG_EXPECT_EQ(st.failed, static_cast<uint64_t>(1));
    DEBUG_EXPECT_EQ(st.completed, static_cast<uint64_t>(3));
    DEBUG_EXPECT_EQ(st.delivered, static_cast<uint64_t>(3));
}

// ==============================================================================
// T8：stop 之后不再接受新帧，取结果不阻塞
// ==============================================================================

DEBUG_TEST_F(async_parallel_fixture, submit_after_stop_is_refused) {
    auto mock = std::make_unique<mock_inference_engine>(false);
    AsyncParallelEngine engine(std::move(mock), AsyncParallelEngine::Options{2});
    DEBUG_EXPECT_EQ(engine.submit(make_frame_input(0), 0), static_cast<size_t>(0));
    auto first = take_n(engine, 1);  // 先把在途帧取空，stop 后无残留结果
    DEBUG_EXPECT_EQ(first.size(), static_cast<size_t>(1));

    engine.stop();
    DEBUG_EXPECT_FALSE(engine.running());
    const uint64_t accepted_before = engine.stats().accepted;
    // stop 后不入队、返回 0（调用方应先判 running()）
    DEBUG_EXPECT_EQ(engine.submit(make_frame_input(1), 1), static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(engine.stats().accepted, accepted_before);
    DEBUG_EXPECT_FALSE(engine.try_take_result().has_value());
}

// ==============================================================================
// T9：时间线回归——慢服务下错峰派发：完成间隔≈service/N、无聚簇、无长空窗
// ==============================================================================
//
// 诊断轮结构性盲区：T3–T8 只验计数与顺序，不验补位时机与完成间隔（载体曾是
// 「3 执行槽、0 排队缓冲」的令牌环：首轮准入把三车道相位钉死 ⇒ 完成聚成连发 +
// 长空窗）。本用例突发提交 3 帧（最坏首轮准入），mock 单帧服务固定 450ms
// （≈V2 实测服务时长），断言每对相邻交付的间隔落在 [service/(2N), 2*service/N]：
// - 下界（≈75ms）拦「三帧同起跑、完成聚成连发」（基线间隔≈0ms，必挂）；
// - 上界（≈300ms）拦「bootstrap 过度保守：等首帧完成才放行 2/3 号帧」——那种方案
//   首个间隔会≈service（450ms），同样不合格；
// 阈值由机制（service/N 错峰 + 允许一倍裕度）推导，不写死易碎常数。
DEBUG_TEST_F(async_parallel_fixture, staggered_dispatch_spreads_completion_timeline) {
    DEBUG_EXPECT_TRUE(ensure_pool());

    constexpr int kServiceMs = 450;  // 单帧服务（对齐 V2 实测与诊断轮基线负载）
    constexpr size_t kN = 3;         // 缺省 max_inflight
    auto mock = std::make_unique<mock_inference_engine>(true);  // 并发安全
    mock_inference_engine* raw = mock.get();
    raw->set_delay_ms(0, kServiceMs);
    raw->set_delay_ms(1, kServiceMs);
    raw->set_delay_ms(2, kServiceMs);
    AsyncParallelEngine engine(std::move(mock), AsyncParallelEngine::Options{3});

    // 突发提交 3 帧：全部挤进同一首轮准入窗口（不等结果，模拟相机突发）
    for (uint64_t id = 0; id < 3; ++id) {
        DEBUG_EXPECT_EQ(engine.submit(make_frame_input(id), id), static_cast<size_t>(0));
    }

    // 逐帧按序取回并记录交付时刻（在途层保序 ⇒ 交付时刻≈完成时刻，5s 超时防挂）
    std::vector<uint64_t> ids;
    std::vector<int64_t> gaps_ms;
    std::chrono::steady_clock::time_point prev{};
    for (size_t i = 0; i < 3; ++i) {
        auto got = engine.wait_take_result(std::chrono::milliseconds(5000));
        DEBUG_EXPECT_TRUE(got.has_value());
        if (!got.has_value()) break;
        const auto tp = std::chrono::steady_clock::now();
        if (i > 0) {
            gaps_ms.push_back(
                std::chrono::duration_cast<std::chrono::milliseconds>(tp - prev).count());
        }
        prev = tp;
        ids.push_back(got->frame_id);
    }

    // 保序交付：0 → 1 → 2（错峰不改变准入与交付语义）
    DEBUG_EXPECT_EQ(ids.size(), static_cast<size_t>(3));
    if (ids.size() == 3) {
        DEBUG_EXPECT_EQ(ids[0], static_cast<uint64_t>(0));
        DEBUG_EXPECT_EQ(ids[1], static_cast<uint64_t>(1));
        DEBUG_EXPECT_EQ(ids[2], static_cast<uint64_t>(2));
    }

    // 时间线断言：相邻交付间隔≈service/N，既不聚簇也不留长空窗
    DEBUG_EXPECT_EQ(gaps_ms.size(), static_cast<size_t>(2));
    const int64_t per_slot = static_cast<int64_t>(kServiceMs) / static_cast<int64_t>(kN);
    for (size_t i = 0; i < gaps_ms.size(); ++i) {
        DEBUG_EXPECT_GE(gaps_ms[i], per_slot / 2);   // 无聚簇（基线≈0 必挂）
        DEBUG_EXPECT_LE(gaps_ms[i], per_slot * 2);   // 无长空窗（等首帧完成≈450 必挂）
    }

    // 计数不回归：零丢弃、三帧完成、并发峰值不超上限
    auto st = engine.stats();
    DEBUG_EXPECT_EQ(st.dropped, static_cast<uint64_t>(0));
    DEBUG_EXPECT_EQ(st.completed, static_cast<uint64_t>(3));
    DEBUG_EXPECT_EQ(st.delivered, static_cast<uint64_t>(3));
    DEBUG_EXPECT_LE(st.peak_concurrent, kN);
    DEBUG_EXPECT_EQ(raw->peak_concurrent(), 3);  // 三帧确曾同时在途（错峰不拆并行度）
}

// main 入口（邻测惯例：init 后 ensure_built_in_registered）
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}
