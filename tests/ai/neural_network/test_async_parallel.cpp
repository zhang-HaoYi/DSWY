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
// - [T3] 裸帧入口 submit_frame：letterbox 在执行侧（进入 predict 的是 [1,3,canvas,canvas]
//   而非像素原样形状）、与 submit(Tensor) 共用准入/交付/计数通道、丢弃与拒绝语义
// - [T4] 非保序出口 try_take_latest：慢帧不压住已完成快帧（T11）、队头停滞期释放准入槽
//   （T12）、连续跳号后保序出口仍正常推进不死等（T13）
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

#include <cstdio>
#include <cstdlib>
#include <iostream>

// ==============================================================================
// 挂死看门狗 + 相位标记（修复轮 P1）
// ==============================================================================
//
// 背景：审查轮实测本测试间歇性挂死（14 次执行 2 次挂死），且 stdout 块缓冲让
// 「冻结点」不可信。三件套处置：
//  ① main 关闭 stdout 缓冲 ⇒ 最后一行输出就是精确冻结点；
//  ② 90s 看门狗（仓内惯例：test_intraop_scheduler / test_intra_op_parallel /
//     test_parallel_inference 同款「超时即打印 + std::_Exit，绝不静默挂住 CI」），
//     把挂死转成「打印卡在哪 + 判失败」；
//  ③ 主线程在每个可能阻塞的等待点前登记相位，看门狗超时打印该相位。
// 被标记的等待点全部自带 ≤5s 内部超时（wait_entered / take_n / wait_take_result）
// ⇒ 90s 后相位仍停在某等待点上，说明已越过它、实际挂在未标记区段（如 stop()）。
// 相位只由主线程登记（池线程 predict 里的闸门等待不登记，避免覆盖主线程卡点）。
namespace {
std::mutex g_phase_m;
std::string g_phase = "main:startup";

void set_phase(const char* p) {
    std::lock_guard<std::mutex> lk(g_phase_m);
    g_phase = p;
}

std::string get_phase() {
    std::lock_guard<std::mutex> lk(g_phase_m);
    return g_phase;
}

// 有界看门狗：超时后打印卡点相位并以非零码退出（进程级，覆盖全量运行）
class run_watchdog {
public:
    explicit run_watchdog(std::chrono::milliseconds timeout, const char* label)
        : thread_([this, timeout, label]() {
              std::unique_lock<std::mutex> lock(mutex_);
              if (!cv_.wait_for(lock, timeout, [this]() { return done_; })) {
                  const std::string phase = get_phase();
                  std::printf("\n[WATCHDOG] 全量运行超过 %lld ms 未返回，判定挂死（FAIL）\n"
                              "[WATCHDOG] 卡点相位 = %s\n"
                              "[WATCHDOG] label = %s\n",
                              static_cast<long long>(timeout.count()), phase.c_str(), label);
                  std::fflush(stdout);
                  std::fflush(stderr);
                  std::_Exit(2);
              }
          }) {}

    ~run_watchdog() { disarm(); }

    void disarm() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (done_) {
                if (thread_.joinable()) thread_.join();
                return;
            }
            done_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    bool done_ = false;
    std::thread thread_;
};

// 与 src/debug/test/test_runner.cpp 的 WildcardMatch 同形（该函数在匿名命名空间，
// 测试侧不可见）：用于 P2「--debug_filter 命中 0 条 ⇒ 非零退出」的自检。
bool wildcard_match(const std::string& pattern, const std::string& text) {
    std::size_t p = 0, t = 0;
    std::size_t star = std::string::npos, match = 0;
    while (t < text.size()) {
        if (p < pattern.size() && (pattern[p] == text[t] || pattern[p] == '?')) {
            ++p;
            ++t;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            match = t;
        } else if (star != std::string::npos) {
            p = star + 1;
            match = t + 1;
            t = match;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') ++p;
    return p == pattern.size();
}

bool filter_matches_any(const std::string& filter) {
    if (filter.empty()) return true;
    for (const auto& info : debug::test::test_registry::instance().get_tests()) {
        if (wildcard_match(filter, info.suite_name + "." + info.test_name)) return true;
    }
    return false;
}
}  // namespace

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
        set_phase("mock.open_gate");   // 相位登记（主线程调用）
        {
            std::lock_guard lock(gate_m_);
            gate_open_ = true;
        }
        gate_cv_.notify_all();
        set_phase("mock.open_gate.done");
    }
    // 等待累计进入 predict 的帧数达到 n（超时返回 false）
    bool wait_entered(int n, int timeout_ms) {
        set_phase("mock.wait_entered");   // 相位登记（主线程调用；自带超时）
        std::unique_lock lock(gate_m_);
        const bool ok = gate_cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                                          [this, n]() {
                                              return entered_.load(std::memory_order_relaxed) >= n;
                                          });
        set_phase(ok ? "mock.wait_entered.done" : "mock.wait_entered.TIMEOUT");
        return ok;
    }

    mylib::result<InferenceResult> predict(const Tensor& input) override {
        const int id = input.size() > 0 ? static_cast<int>(input.data()[0]) : -1;

        // [T3] 裸帧形态观测面：记录进入 predict 的输入**形状**。submit_frame 的契约是
        // 「执行侧 letterbox 后再 predict」，故形状必须是 [1,3,canvas,canvas]（canvas 取自
        // 被接管引擎的 postprocess_config），而不是像素张量的原样形状。
        {
            std::lock_guard lock(shape_m_);
            last_shape_ = input.shape();
            ++predict_calls_;
        }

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

    // [T3] 观测面：最近一次进入 predict 的输入形状（submit_frame 契约取证用）
    std::vector<size_t> last_shape() const {
        std::lock_guard lock(shape_m_);
        return last_shape_;
    }
    int predict_calls() const {
        std::lock_guard lock(shape_m_);
        return predict_calls_;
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

    // [T3] 最近一次进入 predict 的输入形状（shape_m_ 保护）
    mutable std::mutex shape_m_;
    std::vector<size_t> last_shape_;
    int predict_calls_ = 0;
};

// ==================== 工具 ====================

// 帧身份编码在单元素 Tensor 里（mock 用它决定延时/失败，结果 outputs 原样回传）
static Tensor make_frame_input(uint64_t frame_id) {
    return Tensor({1u}, {static_cast<float>(frame_id)});
}

// 确保池就绪（无参 init() = 本机硬件并发数；测试 1 会先以未初始化态跑，此处兜底幂等）
static bool ensure_pool() {
    set_phase("ensure_pool");   // 池 init() 自带 2s 启动屏障（thread_pool.cpp:687）
    auto& pool = runtime::get_pool();
    if (!pool.is_initialized()) {
        pool.init();
    }
    set_phase("ensure_pool.done");
    return pool.is_initialized();
}

// 取走 n 个结果（每步 5s 超时防死锁挂住 CI），返回实际取到的 frame_id 序列
static std::vector<uint64_t> take_n(AsyncParallelEngine& engine, size_t n,
                                    std::vector<InferenceResult>* results = nullptr) {
    std::vector<uint64_t> ids;
    for (size_t i = 0; i < n; ++i) {
        set_phase("take_n.wait_take_result");   // 每步 5s 超时，见下
        auto got = engine.wait_take_result(std::chrono::milliseconds(5000));
        DEBUG_EXPECT_TRUE(got.has_value());
        if (!got.has_value()) {
            // 挂死诊断：stdout 已关缓冲 ⇒ 这行会即时落盘，直接指出超时步
            std::printf("[DIAG] take_n timeout at i=%zu/%zu\n", i, n);
            break;
        }
        ids.push_back(got->frame_id);
        if (results) results->push_back(got->result);
    }
    set_phase("take_n.done");
    std::printf("[DIAG] take_n done ids=%zu/%zu\n", ids.size(), n);
    return ids;
}

class async_parallel_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 相位基线 = 当前用例名（看门狗据此报告「卡在哪个用例」）
        set_phase(("case:" + test_name_).c_str());
        ensure_built_in_registered();
    }
    void tear_down() override {
        set_phase(("case:" + test_name_ + ":tear_down").c_str());
    }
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
    set_phase("stop:T1.explicit");   // 引擎 stop() 是无界等待点（dispatcher join）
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
        set_phase("stop:T3.engine_max3");   // 作用域收尾即 engine.stop()
    }
    {
        AsyncParallelEngine engine(std::make_unique<mock_inference_engine>(false),
                                   AsyncParallelEngine::Options{5});
        DEBUG_EXPECT_EQ(engine.max_inflight(), static_cast<size_t>(5));
        DEBUG_EXPECT_EQ(engine.stats().max_inflight, static_cast<size_t>(5));
        set_phase("stop:T3.engine_max5");
    }
    {
        // 0 视为 1：上限为 0 会让所有提交都进不了队列
        AsyncParallelEngine engine(std::make_unique<mock_inference_engine>(false),
                                   AsyncParallelEngine::Options{0});
        DEBUG_EXPECT_EQ(engine.max_inflight(), static_cast<size_t>(1));
        set_phase("stop:T3.engine_max0");
    }
    {
        // 空引擎：有效操作空转，不崩
        AsyncParallelEngine engine(nullptr, AsyncParallelEngine::Options{});
        DEBUG_EXPECT_FALSE(engine.valid());
        DEBUG_EXPECT_EQ(engine.submit(make_frame_input(0), 0), static_cast<size_t>(0));
        DEBUG_EXPECT_EQ(engine.stats().accepted, static_cast<uint64_t>(0));
        set_phase("stop:T3.engine_null");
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
    set_phase("stop:T4.engine_dtor");   // 作用域收尾即 engine.stop()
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
    set_phase("stop:T5.engine_dtor");   // 作用域收尾即 engine.stop()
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
    std::printf("[DIAG] T6 pre try_take\n");
    DEBUG_EXPECT_FALSE(engine.try_take_result().has_value());
    std::printf("[DIAG] T6 pre stats\n");
    DEBUG_EXPECT_EQ(engine.stats().in_flight, static_cast<size_t>(0));
    set_phase("stop:T6.engine_dtor");   // 作用域收尾即 engine.stop()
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
    set_phase("stop:T7.engine_dtor");   // 作用域收尾即 engine.stop()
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

    set_phase("stop:T8.explicit");   // 引擎 stop() 是无界等待点（dispatcher join）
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
    set_phase("stop:T9.engine_dtor");   // 作用域收尾即 engine.stop()
}

// ==============================================================================
// T10（T3 新增）：裸帧入口 submit_frame —— letterbox 归属执行侧 + 与 submit 同通道
// ==============================================================================
//
// 本用例立起 T3 改动二的三条契约：
// ① **执行侧 letterbox**：submit_frame 只存像素，进入 predict 的输入必须是
//    [1,3,canvas,canvas]（canvas 取自被接管引擎的 postprocess_config.input_h），
//    而不是像素原样形状 ⇒ 证明像素变换发生在执行侧、predict 之前。
// ② **与 submit(Tensor) 同一准入/交付通道**：两者混投后交付 seq 仍严格单调、
//    frame_id 保序、丢帧计数口径一致（返回值 0/1 + Stats::dropped）。
// ③ **丢弃语义**：被丢弃的帧不产生结果、不让交付序列死等；画布口径非法/参数非法时
//    直接拒绝入队（返回 0）而非让每帧在执行侧失败。
//
// ⚠ 本用例的断言力边界（修复轮更正，别把结论说大）：
//   第 ③ 段里 `raw->predict_calls()` 不增加，证明的只是「**被丢的帧没有进入 predict**」，
//   **不是**「没白做 letterbox」——若实现把 letterbox 放在提交侧，`predict_calls` 同样
//   不增加。真正把「丢弃帧的像素变换成本」排掉的是**代码结构**：
//   `async_parallel_engine.cpp` 里「满载丢本次提交」的 `return 1` 早于 `raw_bgr.assign`
//   与任何像素变换，而 letterbox 本身在 `execute_frame_`（只有真正派发的帧才走到）。
//   断言守的是「没进 predict」这个可观测事实；成本规避由结构保证，不由断言证明。
DEBUG_TEST_F(async_parallel_fixture, submit_frame_letterbox_runs_on_execution_side) {
    DEBUG_EXPECT_TRUE(ensure_pool());

    // 假裸帧：64x48 的 BGR（像素内容无关，只为走通 letterbox 与形状契约）
    constexpr int kRawW = 64;
    constexpr int kRawH = 48;
    std::vector<uint8_t> bgr(static_cast<size_t>(kRawW) * kRawH * 3, 128);

    // ── ① 执行侧 letterbox：进入 predict 的形状 = 该引擎 postprocess_config 的方图 ──
    {
        auto mock = std::make_unique<mock_inference_engine>(false);
        mock_inference_engine* raw = mock.get();
        PostProcessConfig pcfg;
        pcfg.input_h = 96;   // 故意不用 640：证明画布边长来自引擎配置、不是写死的常量
        pcfg.input_w = 96;
        raw->set_postprocess_config(pcfg);

        AsyncParallelEngine engine(std::move(mock), AsyncParallelEngine::Options{2});
        DEBUG_EXPECT_EQ(engine.submit_frame(bgr.data(), kRawW, kRawH, 7),
                        static_cast<size_t>(0));

        auto got = engine.wait_take_result(std::chrono::milliseconds(5000));
        DEBUG_EXPECT_TRUE(got.has_value());
        if (got.has_value()) {
            DEBUG_EXPECT_EQ(got->frame_id, static_cast<uint64_t>(7));
            DEBUG_EXPECT_TRUE(got->result.ok);
            // 引擎收到的不是像素，而是 letterbox 之后的正方形画布张量
            const auto shape = raw->last_shape();
            DEBUG_EXPECT_EQ(shape.size(), static_cast<size_t>(4));
            if (shape.size() == 4) {
                DEBUG_EXPECT_EQ(shape[0], static_cast<size_t>(1));
                DEBUG_EXPECT_EQ(shape[1], static_cast<size_t>(3));
                DEBUG_EXPECT_EQ(shape[2], static_cast<size_t>(96));
                DEBUG_EXPECT_EQ(shape[3], static_cast<size_t>(96));
            }
            // 载荷形状已变换（非 1 元素）⇒ 不是「submit 的 Tensor 原样转发」路径
            DEBUG_EXPECT_EQ(got->result.outputs.size(), static_cast<size_t>(1));
        }
        DEBUG_EXPECT_EQ(raw->predict_calls(), 1);
        set_phase("stop:T10.block1.engine_dtor");
    }

    // ── ② 与 submit(Tensor) 混投：同一通道、保序交付、计数共用 ──
    {
        auto mock = std::make_unique<mock_inference_engine>(false);
        mock_inference_engine* raw = mock.get();
        PostProcessConfig pcfg;
        pcfg.input_h = 32;
        pcfg.input_w = 32;
        raw->set_postprocess_config(pcfg);

        AsyncParallelEngine engine(std::move(mock), AsyncParallelEngine::Options{4});
        // 交替投：裸帧 0、Tensor 1、裸帧 2、Tensor 3
        DEBUG_EXPECT_EQ(engine.submit_frame(bgr.data(), kRawW, kRawH, 0),
                        static_cast<size_t>(0));
        DEBUG_EXPECT_EQ(engine.submit(make_frame_input(1), 1), static_cast<size_t>(0));
        DEBUG_EXPECT_EQ(engine.submit_frame(bgr.data(), kRawW, kRawH, 2),
                        static_cast<size_t>(0));
        DEBUG_EXPECT_EQ(engine.submit(make_frame_input(3), 3), static_cast<size_t>(0));

        auto ids = take_n(engine, 4);
        DEBUG_EXPECT_EQ(ids.size(), static_cast<size_t>(4));
        for (size_t i = 0; i < ids.size(); ++i) {
            DEBUG_EXPECT_EQ(ids[i], static_cast<uint64_t>(i));  // 保序、两种载荷同序列
        }
        const auto st = engine.stats();
        DEBUG_EXPECT_EQ(st.submitted, static_cast<uint64_t>(4));   // 两入口共用提交计数
        DEBUG_EXPECT_EQ(st.accepted, static_cast<uint64_t>(4));
        DEBUG_EXPECT_EQ(st.completed, static_cast<uint64_t>(4));
        DEBUG_EXPECT_EQ(st.delivered, static_cast<uint64_t>(4));
        set_phase("stop:T10.block2.engine_dtor");
    }

    // ── ③ 丢弃语义 + 参数/口径拒绝 ──
    {
        // 画布口径非法（非方图）：拒绝入队、返回 0、不产帧
        auto mock = std::make_unique<mock_inference_engine>(false);
        PostProcessConfig bad;
        bad.input_h = 64;
        bad.input_w = 32;   // 非方图
        mock->set_postprocess_config(bad);
        AsyncParallelEngine engine(std::move(mock), AsyncParallelEngine::Options{2});
        DEBUG_EXPECT_EQ(engine.submit_frame(bgr.data(), kRawW, kRawH, 0),
                        static_cast<size_t>(0));
        DEBUG_EXPECT_EQ(engine.stats().accepted, static_cast<uint64_t>(0));
        DEBUG_EXPECT_FALSE(engine.try_take_result().has_value());

        // 参数非法（空指针 / 宽高 <=0）：同样拒绝，且不崩
        DEBUG_EXPECT_EQ(engine.submit_frame(nullptr, kRawW, kRawH, 1),
                        static_cast<size_t>(0));
        DEBUG_EXPECT_EQ(engine.submit_frame(bgr.data(), 0, kRawH, 2),
                        static_cast<size_t>(0));
        DEBUG_EXPECT_EQ(engine.submit_frame(bgr.data(), kRawW, -1, 3),
                        static_cast<size_t>(0));
        DEBUG_EXPECT_EQ(engine.stats().accepted, static_cast<uint64_t>(0));
        set_phase("stop:T10.block3.engine_dtor");
    }
    {
        // 满队列且无可丢排队帧（在途已全部进入引擎）：丢本次提交，返回 1
        // 用一个卡在 predict 里的闸门把在途帧钉住，pending_ 才会空。
        auto mock = std::make_unique<mock_inference_engine>(true);
        mock_inference_engine* raw = mock.get();
        PostProcessConfig pcfg;
        pcfg.input_h = 32;
        pcfg.input_w = 32;
        raw->set_postprocess_config(pcfg);
        raw->arm_gate();

        AsyncParallelEngine engine(std::move(mock), AsyncParallelEngine::Options{1});
        DEBUG_EXPECT_EQ(engine.submit_frame(bgr.data(), kRawW, kRawH, 0),
                        static_cast<size_t>(0));
        // 等它真的进入 predict（pending_ 清空），再投第二帧 ⇒ 走「丢本次提交」分支
        DEBUG_EXPECT_TRUE(raw->wait_entered(1, 5000));
        DEBUG_EXPECT_EQ(engine.submit_frame(bgr.data(), kRawW, kRawH, 1),
                        static_cast<size_t>(1));
        DEBUG_EXPECT_EQ(engine.stats().dropped, static_cast<uint64_t>(1));
        raw->open_gate();

        auto ids = take_n(engine, 1);   // 只有第 0 帧会有结果（第 1 帧被丢）
        DEBUG_EXPECT_EQ(ids.size(), static_cast<size_t>(1));
        if (ids.size() == 1) DEBUG_EXPECT_EQ(ids[0], static_cast<uint64_t>(0));
        // 断言：被丢的帧**没有进入 predict**（不是「没白做 letterbox」——前者可被本
        // 断言观测，后者由「准入早于像素拷贝 + letterbox 在执行侧」的代码结构保证）。
        DEBUG_EXPECT_EQ(raw->predict_calls(), 1);
        set_phase("stop:T10.block4.engine_dtor");
    }
}

// ==================== [T4] 非保序出口 try_take_latest 的装置辅助 ====================

// 轮询直到谓词成立或超时（1ms 粒度；不用固定 sleep ⇒ 负载敏感的 flaky 更少）
template <class Pred>
bool poll_until(Pred pred, int timeout_ms) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

// 自某时刻起经过的毫秒（double：快帧可能只有几 ms，整型截断会把 0.9 记成 0）
static double ms_since(std::chrono::steady_clock::time_point tp) {
    return std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - tp).count();
}

// 「队头慢 + 后两快」的闸门装置：三帧全部进入 predict（错峰派发最迟 450/3*2 ≈ 300ms
// 内起跑）后由调用方 open_gate，使三帧的延时从同一时刻开始计 ⇒ 完成次序纯由延时决定。
// 返回 false ⇒ 5s 内没凑齐 3 帧（调用方须判失败，不得继续）
static bool enter_three_gated(AsyncParallelEngine& engine, mock_inference_engine* raw,
                              int slow_head_ms) {
    raw->arm_gate();
    raw->set_delay_ms(0, slow_head_ms);   // seq0 = 队头 = 慢帧；seq1/seq2 延时 0
    for (uint64_t id = 0; id < 3; ++id) {
        if (engine.submit(make_frame_input(id), id) != 0) return false;
    }
    return raw->wait_entered(3, 5000);
}

// ==============================================================================
// T11（T4 新增）：非保序出口 try_take_latest —— 慢帧不压住已完成的快帧
// ==============================================================================
//
// 场景：在途 3、队头 seq0 慢（kSlowMs）、seq1/seq2 快（0ms），闸门对齐起跑。
// 保序出口在 seq0 完成前**一个都交不出**（即使 seq1/seq2 已 completed）⇒ 这就是
// 方案 P1-2 的「压帧窗口」；最新出口在同一批已完成帧上立刻交出 seq2。
//
// 断言力边界：本用例证的是**交付时刻**差异（同一装置、两台引擎各跑一次），
// 不证吞吐（吞吐侧取证见 T12）。
DEBUG_TEST_F(async_parallel_fixture, latest_exit_not_blocked_by_slow_head) {
    DEBUG_EXPECT_TRUE(ensure_pool());
    constexpr int kSlowMs = 600;
    double done_ms = -1.0;            // 快帧完成时刻（相对 open_gate）
    double ordered_seq2_ms = -1.0;    // 保序出口交出 seq2 的时刻
    double latest_seq2_ms = -1.0;     // 取最新出口交出 seq2 的时刻

    // ── 引擎 A：只用保序出口（对照组）──
    {
        auto mock = std::make_unique<mock_inference_engine>(true);
        mock_inference_engine* raw = mock.get();
        AsyncParallelEngine engine(std::move(mock), AsyncParallelEngine::Options{3});
        DEBUG_EXPECT_TRUE(enter_three_gated(engine, raw, kSlowMs));
        const auto t_open = std::chrono::steady_clock::now();
        raw->open_gate();

        DEBUG_EXPECT_TRUE(poll_until([&]() { return engine.stats().completed >= 2; }, 3000));
        done_ms = ms_since(t_open);

        // ★ 压帧证据：已完成 ≥2 帧，保序出口 50ms 内仍一个都交不出
        DEBUG_EXPECT_FALSE(engine.wait_take_result(std::chrono::milliseconds(50)).has_value());

        for (int i = 0; i < 3; ++i) {
            auto got = engine.wait_take_result(std::chrono::milliseconds(5000));
            DEBUG_EXPECT_TRUE(got.has_value());
            if (!got) break;
            if (got->frame_id == 2) ordered_seq2_ms = ms_since(t_open);
        }
        DEBUG_EXPECT_GE(ordered_seq2_ms, 0.75 * kSlowMs);   // 被慢帧压到 ≈kSlowMs
        set_phase("stop:T11.engineA");
    }

    // ── 引擎 B：只用取最新出口（同一装置）──
    {
        auto mock = std::make_unique<mock_inference_engine>(true);
        mock_inference_engine* raw = mock.get();
        AsyncParallelEngine engine(std::move(mock), AsyncParallelEngine::Options{3});
        DEBUG_EXPECT_TRUE(enter_three_gated(engine, raw, kSlowMs));
        const auto t_open = std::chrono::steady_clock::now();
        raw->open_gate();

        DEBUG_EXPECT_TRUE(poll_until([&]() { return engine.stats().completed >= 2; }, 3000));
        const bool got2 = poll_until([&]() {
            auto p = engine.try_take_latest();
            if (!p) return false;
            if (p->frame_id == 2) {
                latest_seq2_ms = ms_since(t_open);
                return true;
            }
            return false;   // 先取到 seq1 也继续取（两帧都已完成）
        }, 3000);
        DEBUG_EXPECT_TRUE(got2);
        set_phase("stop:T11.engineB");
    }

    // 最新出口不被慢帧压住；两者之差即「压帧窗口」的实测量
    DEBUG_EXPECT_LT(latest_seq2_ms, 0.5 * kSlowMs);
    DEBUG_EXPECT_GT(ordered_seq2_ms - latest_seq2_ms, 0.25 * kSlowMs);
    std::printf("[DIAG] T4/T11 快帧完成 @ %.1f ms | 保序出口交出 seq2 @ %.1f ms | "
                "取最新出口交出 seq2 @ %.1f ms | 压帧窗口 = %.1f ms（慢帧 %d ms）\n",
                done_ms, ordered_seq2_ms, latest_seq2_ms,
                ordered_seq2_ms - latest_seq2_ms, kSlowMs);
}

// ==============================================================================
// T12（T4 新增 · 「值不值」取证）：队头停滞期，取最新出口释放准入槽
// ==============================================================================
//
// 保序出口在队头慢帧期间把**已完成**帧压在 in_flight_ 里占满 max_inflight
// ⇒ 突发新帧只能被丢；取最新出口把它们交出去 ⇒ 同一突发下新帧准入数更多。
// 这是「T4 对吞吐贡献 0.000×」口径的一处**例外取证**：只在停滞窗口内成立，
// 稳态（无慢帧）下两出口的吞吐等价。
DEBUG_TEST_F(async_parallel_fixture,
             latest_take_frees_admission_slots_during_head_stall) {
    DEBUG_EXPECT_TRUE(ensure_pool());
    constexpr int kSlowMs = 400;
    constexpr size_t kBurst = 3;
    uint64_t a_admit = 0;
    uint64_t b_admit = 0;

    auto burst_accept = [&](AsyncParallelEngine& e) {
        const uint64_t before = e.stats().accepted;
        for (uint64_t i = 0; i < kBurst; ++i) {
            e.submit(make_frame_input(100 + i), 100 + i);   // 返回值不重要：看 accepted 增量
        }
        return e.stats().accepted - before;
    };

    // ── 引擎 A：保序出口（队头停滞期突发）──
    {
        auto mock = std::make_unique<mock_inference_engine>(true);
        mock_inference_engine* raw = mock.get();
        AsyncParallelEngine engine(std::move(mock), AsyncParallelEngine::Options{3});
        DEBUG_EXPECT_TRUE(enter_three_gated(engine, raw, kSlowMs));
        raw->open_gate();
        DEBUG_EXPECT_TRUE(poll_until([&]() { return engine.stats().completed >= 2; }, 3000));
        // 队头仍在跑 + 两帧已完成被压住 ⇒ 在途恰好占满 3
        DEBUG_EXPECT_EQ(engine.stats().in_flight, static_cast<size_t>(3));
        a_admit = burst_accept(engine);
        set_phase("stop:T12.engineA");
    }

    // ── 引擎 B：取最新出口（同场景，先把被压住的两帧取走）──
    {
        auto mock = std::make_unique<mock_inference_engine>(true);
        mock_inference_engine* raw = mock.get();
        AsyncParallelEngine engine(std::move(mock), AsyncParallelEngine::Options{3});
        DEBUG_EXPECT_TRUE(enter_three_gated(engine, raw, kSlowMs));
        raw->open_gate();
        DEBUG_EXPECT_TRUE(poll_until([&]() { return engine.stats().completed >= 2; }, 3000));

        int taken = 0;
        DEBUG_EXPECT_TRUE(poll_until([&]() {
            if (taken < 2 && engine.try_take_latest()) ++taken;
            return taken >= 2;
        }, 3000));
        DEBUG_EXPECT_EQ(taken, 2);
        // 被压住的两帧已交出 ⇒ 在途只剩队头 1 帧，准入槽空出 2 个
        DEBUG_EXPECT_EQ(engine.stats().in_flight, static_cast<size_t>(1));
        b_admit = burst_accept(engine);
        set_phase("stop:T12.engineB");
    }

    DEBUG_EXPECT_GT(b_admit, a_admit);
    std::printf("[DIAG] T4/T12 队头停滞期（慢帧 %d ms）突发 %zu 帧：保序出口准入 %llu | "
                "取最新出口准入 %llu\n",
                kSlowMs, kBurst, static_cast<unsigned long long>(a_admit),
                static_cast<unsigned long long>(b_admit));
}

// ==============================================================================
// T13（T4 新增 · 死锁门）：连续取最新之后，保序出口仍能正常推进
// ==============================================================================
//
// 取最新会**跳过**序号；若这些序号不被标记，release_locked_() 在该 seq 上
// find 不到 ⇒ break ⇒ 交付序列死等。本用例：慢帧期间连取 2 次最新（跳过 seq1/2），
// 再验保序出口越过它们交出 seq0，且后续新帧（seq3/seq4）仍按序交付、计数自洽。
DEBUG_TEST_F(async_parallel_fixture, latest_skips_keep_ordered_delivery_alive) {
    DEBUG_EXPECT_TRUE(ensure_pool());
    constexpr int kSlowMs = 600;

    auto mock = std::make_unique<mock_inference_engine>(true);
    mock_inference_engine* raw = mock.get();
    AsyncParallelEngine engine(std::move(mock), AsyncParallelEngine::Options{3});
    DEBUG_EXPECT_TRUE(enter_three_gated(engine, raw, kSlowMs));
    raw->open_gate();

    // 慢帧未完成期间连取 2 次最新（seq1、seq2 都已完成 ⇒ 必然取满 2 次）
    int taken = 0;
    DEBUG_EXPECT_TRUE(poll_until([&]() {
        if (taken < 2 && engine.try_take_latest()) ++taken;
        return taken >= 2;
    }, 3000));
    DEBUG_EXPECT_EQ(taken, 2);
    DEBUG_EXPECT_EQ(engine.stats().taken_latest, static_cast<uint64_t>(2));

    // 此刻队头尚未完成：保序出口**没有**凭空多出结果（跳过不产生结果）
    DEBUG_EXPECT_EQ(engine.stats().completed, static_cast<uint64_t>(2));
    DEBUG_EXPECT_EQ(engine.stats().in_flight, static_cast<size_t>(1));
    DEBUG_EXPECT_FALSE(engine.try_take_result().has_value());

    // ★ 死锁门：队头完成后，保序出口必须越过被跳过的 1、2 正常推进
    set_phase("T13.wait_head");
    auto first = engine.wait_take_result(std::chrono::milliseconds(5000));
    DEBUG_EXPECT_TRUE(first.has_value());
    if (first) DEBUG_EXPECT_EQ(first->frame_id, static_cast<uint64_t>(0));

    // 后续新帧（seq3、seq4）仍按序交付 ⇒ next_deliver_seq_ 已越过跳过点
    DEBUG_EXPECT_EQ(engine.submit(make_frame_input(3), 3), static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(engine.submit(make_frame_input(4), 4), static_cast<size_t>(0));
    auto n3 = engine.wait_take_result(std::chrono::milliseconds(5000));
    DEBUG_EXPECT_TRUE(n3.has_value());
    if (n3) DEBUG_EXPECT_EQ(n3->frame_id, static_cast<uint64_t>(3));
    auto n4 = engine.wait_take_result(std::chrono::milliseconds(5000));
    DEBUG_EXPECT_TRUE(n4.has_value());
    if (n4) DEBUG_EXPECT_EQ(n4->frame_id, static_cast<uint64_t>(4));

    // 计数自洽：5 帧各交付一次、在途清零、零丢弃、两个出口都取空
    const auto st = engine.stats();
    DEBUG_EXPECT_EQ(st.accepted, static_cast<uint64_t>(5));
    DEBUG_EXPECT_EQ(st.completed, static_cast<uint64_t>(5));
    DEBUG_EXPECT_EQ(st.delivered, static_cast<uint64_t>(5));
    DEBUG_EXPECT_EQ(st.taken_latest, static_cast<uint64_t>(2));
    DEBUG_EXPECT_EQ(st.dropped, static_cast<uint64_t>(0));
    DEBUG_EXPECT_EQ(st.in_flight, static_cast<size_t>(0));
    DEBUG_EXPECT_FALSE(engine.try_take_result().has_value());
    DEBUG_EXPECT_FALSE(engine.try_take_latest().has_value());
    std::printf("[DIAG] T4/T13 跳过 seq1/seq2 后保序出口正常推进：accepted=%llu "
                "completed=%llu delivered=%llu taken_latest=%llu\n",
                static_cast<unsigned long long>(st.accepted),
                static_cast<unsigned long long>(st.completed),
                static_cast<unsigned long long>(st.delivered),
                static_cast<unsigned long long>(st.taken_latest));
    set_phase("stop:T13.engine_dtor");
}

// main 入口（邻测惯例：init 后 ensure_built_in_registered）
//
// 修复轮 P2：原实现丢弃了 init() 的返回值 ⇒ --debug_filter 静默失效（框架按空
// 过滤器跑全量，调用方以为只跑了目标用例）。现按仓内惯例（test_parallel_inference
// / test_file / test_argparse 同款）把 config 透传给 run_all_tests，并额外自检
// 「过滤器命中 0 条」——run_all_tests 对 0 条返回 0，打错的过滤器会静默「全绿」，
// 故此处显式告警并返回非零。
int main(int argc, char** argv) {
    // 修复轮 P1：关掉 stdout 缓冲 ⇒ 挂死时最后一行输出即精确冻结点
    //（审查轮两次挂死的「冻结点」正是被块缓冲污染而不可信）。
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::cout << std::unitbuf;

    auto config = debug::test::init(&argc, argv);
    AI::neural_network::ensure_built_in_registered();

    // 90s 全量看门狗（仓内惯例超时）：挂死时打印卡点相位并 _Exit(2)，
    // 把「静默挂死」转成「可诊断的失败」。
    run_watchdog watchdog(std::chrono::milliseconds(90000), "test_async_parallel 全量运行");
    const int rc = debug::test::run_all_tests(config);
    watchdog.disarm();

    if (!filter_matches_any(config.filter)) {
        std::fprintf(stderr,
                     "[ERROR] --debug_filter=%s 未匹配任何用例（已注册 %zu 条），"
                     "过滤器无效：判为失败而非静默全绿\n",
                     config.filter.c_str(),
                     debug::test::test_registry::instance().get_tests().size());
        return 2;
    }
    return rc;
}
