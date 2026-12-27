// examples/model/run/inference_v3_run.cpp
// V3 分支后半段：V3GpuPipe / V3CpuPipe 流水线、run_v3_demo 主流程与编译预算取值。

#include "run/inference_v3.h"

#include "app_config.h"
#include "run/run_common.h"
// [T5-C] v3 推理入口判定（ONNX 优先 + 受控回退）：判定唯一实现在该头/源对，
// 本文件只做装配（ONNX 主路径 / JSON 旧版兼容 / 回退 WARN）。
#include "run/v3_entry_decision.h"

#include <string>
#include <vector>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>
#include <any>
#ifdef _WIN32
#  include <process.h>
#else
#  include <unistd.h>
#endif

#include <nlohmann/json.hpp>

#include "message/print.hpp"
#include "UI/Terminal/control/interactive_menu.h"
#include "UI/Terminal/control/text_input.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/inference/async_inference_engine.h"
// [T7] V2 引擎与版本选型：异步在途层 AsyncParallelEngine + InferRev 枚举
#include "AI/neural_network/inference/async_parallel_engine.h"
#include "AI/neural_network/inference/infer_rev.h"
// [T1] 观测面：V2 引擎内部统计（ParallelInferenceEngine::stats）与 intraop 决策器快照
// （get_intraop_sched_stats）。两者都是库的公共头，只读不改；
// AsyncParallelEngine 不暴露内部引擎，故本文件在移交所有权前记下裸指针并静态转型。
#include "AI/neural_network/core/intraop_scheduler.h"
#include "AI/neural_network/inference/parallel_inference_engine.h"
// [T7] InferRev 工厂是库内部头（src/ 下；库的 include 路径只暴露 include/，
// 仓内消费方如 test_async_parallel 均以 target_include_directories 显式加 src）。
// 本 demo 的 CMakeLists.txt 只读不改 ⇒ 用相对路径引入，头内自含的 "AI/..." 引用
// 仍由既有 include/ 解析。rev 只经 create_inference_engine(InferRev) 传入引擎
// 初始化参数（方案 C2：不写 NetworkConfig、不写配置文件、无 CMake 宏、无环境变量开关）。
#include "../../../src/AI/neural_network/inference/inference_factory.h"
#include "AI/neural_network/inference/post_processor.h"
#include "AI/neural_network/models/model_manager.h"
#include "AI/neural_network/data/letterbox.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/compute_device.h"
#include "rhi/force_register_all.h"
#include "CV/camera/camera_base.h"
#include "CV/camera/realsense_camera.h"
#include "CV/camera/rgb_camera.h"
#include "CV/camera/stereo_camera.h"
// 实时截图流：统一入口走 hook 聚合库，六 scheme 经其覆盖工厂分派
#include "CV/capture/screenshot_hook/screenshot_hook.h"
#include "thread/pool.hpp"
#include "mylib/result.hpp"
#include "network/network.hpp"

// [T11] V3 引擎（demo V3 分支）：前端（ONNX 主路径 / JSON 旧版兼容）→ 编译 →
// 执行器 Session → 后处理（det-only 解码 / 多任务七步管线）。全部为库公共头，
// 只读消费，不修改 v3 库语义。
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/json/frontend_json.h"
#include "AI/neural_network/v3/frontend/json/task_config.h"
#include "AI/neural_network/v3/frontend/onnx/frontend_onnx.h"
#include "AI/neural_network/v3/frontend/weight_bind.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/run/executor.h"
// [日志降噪] v3 调试层：profile_layer.h 带入中立开关 MYLIB_V3_PROFILE
//（include/debug/debug_config.hpp，经 profile_switch.h），逐帧日志门 DEMO_TRACE 依赖它。
// demo 不声明层实例 ⇒ 调试层缺省不跑（开合语义见下方 DEMO_TRACE 定义处）。
#include "AI/neural_network/v3/run/profile_layer.h"
// [T12-A] 端到端分段计时：编译期开关 MYLIB_V3_E2E_PROFILE（缺省 0 ⇒ 本文件所有计时宏
// 展开为空，产物零符号零字符串）。只由探针 target run_yolov8_e2e 以 =1 编译。
#include "debug/e2e_profile.hpp"
// [D1-v2] V3 GPU 执行器（T10.3）：设备=DX12 时走它（逐节点路由 + 失败回退 CPU）；
// 设备=CPU 时仍走 run::Session（与 --v3 原行为逐位一致）。两者消费同一 ExecPlan。
#include "AI/neural_network/v3/run/gpu_executor.h"
#include "AI/neural_network/v3/run/processors/builtin_processors.h"
#include "AI/neural_network/v3/run/processors/decode.h"
#include "AI/neural_network/v3/run/processors/pipeline.h"
#include "AI/neural_network/v3/run/processors/postprocess_types.h"
#include "AI/neural_network/v3/run/processors/stream_state.h"
// [T6] 公共合并适配（唯一实现）+ pose 裁剪链声明：demo 与 tests 共用同一份
// 「原始输出 → RawPrediction」适配（3D 已解码 / 4D 空间 / det-only 三布局）。
#include "AI/neural_network/v3/run/raw_merge.h"
// JSON 旧版兼容入口的权重来源：v1 DAG + CheckpointIO（与 ONNX 前端权重包同构；
// test_frontend_onnx_parity.cpp 已取证两前端权重逐位一致）。
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"

using namespace AI::neural_network;
using namespace AI::neural_network::inference;
using namespace AI::neural_network::data;

// ==================== 逐帧日志门（v3 调试层实例门）====================
//
// [日志降噪] demo 是交付物，缺省不带调试层跑：V2 滚动性能行与 V3 逐帧/周期行
// 一律经 DEMO_TRACE 打印，两个条件同时满足才输出：
//   1) MYLIB_V3_PROFILE == 1（中立开关 include/debug/debug_config.hpp，随构型取值：
//      Release=0、Debug=1，经 profile_layer.h → profile_switch.h 带入本文件）；
//   2) v3 调试层实例已声明且存活（profile::layer::active() 非空）。demo 从不声明
//      层实例 ⇒ 两种构型都默认关；取证时在 main 所在 TU 加一行
//      MYLIB_V3_PROFILE_DECLARE_LAYER(g_v3_profile)——Debug 构型直接生效，Release
//      构型还需把 debug_profile.h 的主开关置 1。
// 关闭态整段不求值：实参不进 AST、格式串不进二进制（与 profile_layer.h 关闭态同形）。
// 被抑制的信息由退出期结尾总结覆盖：V2 全程性能汇总（print_run_summary）、
// V3 校验和汇总 / det-only 汇总 / multitask 汇总 / GPU 回退汇总。
// DEMO_TRACE_ON() 是同一开关的谓词形态，给「函数调用型」周期统计行用
//（v3_print_pipeline_stats 内部才是 LOG_INFO，不能整体套进 DEMO_TRACE）。
#if MYLIB_V3_PROFILE
#  define DEMO_TRACE(...)                                                     \
      do {                                                                    \
          if (::AI::neural_network::v3::profile::layer::active() != nullptr)  \
              LOG_INFO(__VA_ARGS__);                                          \
      } while (0)
#  define DEMO_TRACE_ON() \
      (::AI::neural_network::v3::profile::layer::active() != nullptr)
#else
#  define DEMO_TRACE(...) ((void)0)
#  define DEMO_TRACE_ON() (false)
#endif
namespace app {

class V3GpuPipe {
public:
    struct FrameIn {
        Tensor input;
        letterbox_meta meta;
        std::uint64_t seq = 0;
        int frame_index = 0;
    };

    struct FrameOut {
        bool ok = false;
        std::string error;
        v3run::GpuFrameReport report;   // 逐帧报告（路由/回退计数 + 输出张量）
        letterbox_meta meta{};
        std::uint64_t seq = 0;
        int frame_index = 0;
        double frame_ms = 0.0;
    };

    V3GpuPipe(v3run::GpuExecSession& session, std::size_t depth)
        : session_(session), depth_(depth) {
        worker_ = std::thread([this] { loop(); });
    }
    ~V3GpuPipe() { stop(); }

    V3GpuPipe(const V3GpuPipe&) = delete;
    V3GpuPipe& operator=(const V3GpuPipe&) = delete;

    /// 提交一帧（不阻塞）：在途满 ⇒ 丢最旧排队帧；无排队帧可丢（全在执行中）⇒ 丢最新。
    /// @return false = 本帧因背压被丢（计 submit_rejected）
    bool submit(FrameIn f) {
        std::lock_guard lk(m_);
        if (stopping_) return false;
        if (q_.size() + busy_ >= depth_) {
            if (q_.empty()) { ++rejected_; return false; }
            q_.pop_front();
            ++dropped_;
        }
        q_.push_back(std::move(f));
        ++submitted_;
        cv_.notify_one();
        return true;
    }

    /// 取一帧已完成结果（非阻塞；FIFO ⇒ 与 seq 同序交付）
    std::optional<FrameOut> try_take() {
        std::lock_guard lk(m_);
        if (out_.empty()) return std::nullopt;
        FrameOut f = std::move(out_.front());
        out_.pop_front();
        return f;
    }

    std::size_t inflight() const {
        std::lock_guard lk(m_);
        return q_.size() + busy_;
    }
    bool idle() const {
        std::lock_guard lk(m_);
        return q_.empty() && busy_ == 0 && out_.empty();
    }
    std::uint64_t submitted() const { std::lock_guard lk(m_); return submitted_; }
    std::uint64_t completed() const { std::lock_guard lk(m_); return completed_; }
    std::uint64_t dropped() const { std::lock_guard lk(m_); return dropped_; }
    std::uint64_t rejected() const { std::lock_guard lk(m_); return rejected_; }

    // 退出取舍：先停投递，再把 q_ 内已入队帧串行执行完再 join；ESC 退出最多多等 ≤depth-1 帧（本机 GPU ~0.42 s/帧，<1 s），换来不丢已完成帧的确定性
    void stop() {
        {
            std::lock_guard lk(m_);
            if (stopping_) return;
            stopping_ = true;
        }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
    }

private:
    void loop() {
        while (true) {
            FrameIn f;
            {
                std::unique_lock lk(m_);
                cv_.wait(lk, [this] { return stopping_ || !q_.empty(); });
                if (q_.empty()) return;   // stopping_ 且队列空 ⇒ 退出
                f = std::move(q_.front());
                q_.pop_front();
                ++busy_;
            }
            const auto t0 = std::chrono::steady_clock::now();
            auto rep_r = session_.run_frame({f.input});
            const double ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - t0).count();
            FrameOut out;
            out.seq = f.seq;
            out.meta = f.meta;
            out.frame_index = f.frame_index;
            out.frame_ms = ms;
            if (rep_r.ok()) {
                out.ok = true;
                out.report = std::move(rep_r).value();
            } else {
                out.ok = false;
                out.error = rep_r.message();
            }
            {
                std::lock_guard lk(m_);
                out_.push_back(std::move(out));
                --busy_;
                ++completed_;
            }
        }
    }

    v3run::GpuExecSession& session_;
    const std::size_t depth_;              // 在途深度（=3）
    mutable std::mutex m_;
    std::condition_variable cv_;
    std::deque<FrameIn> q_;
    std::deque<FrameOut> out_;
    std::size_t busy_ = 0;                 // 正在执行（串行 ⇒ 0/1）
    bool stopping_ = false;
    std::uint64_t submitted_ = 0;
    std::uint64_t completed_ = 0;
    std::uint64_t dropped_ = 0;            // 队满丢最旧
    std::uint64_t rejected_ = 0;           // 全在执行中，丢最新
    std::thread worker_;
};

// ── CPU 臂异步泵（相机实时路径）：推理搬到 worker 线程，主线程只采集/显示 ─────────
// 用户 2026-11-22 裁定：「顺着 v1/v2 的异步调用来，相机实时刷新，与推理异步」。
//
// 为什么必须换线程：CPU 臂是 latency 模式（max_inflight=1 + inline_intraop=true），执行器把
// 「单块节点」内联到调用等待接口的线程上执行（executor.cpp take_common :685-694 先
// pop_inline_locked 再 execute_inline_job，且执行期间释放调度锁）⇒ 相机循环自己调
// submit/wait_take/try_take 时，内联节点全在相机线程上跑，采集与显示被推理整段阻塞，
// 帧率被钳到推理速度（本机实测 ~0.5–0.9 s/帧）。把会话调用整体挪到 worker 后，主线程
// 每轮只剩：取相机帧 → letterbox 入帧 → 投递最新帧（不阻塞）→ 非阻塞取结果 → 画。
//
// 与既有两条在途形态的对应（口径直接复用，不新造语义）：
//  · 投递侧 = V3GpuPipe「提交不阻塞、只保留最新、背压丢旧」；差别是执行在途由
//    Session(max_inflight=1) 承担，故这里只需「最新待执行帧」单槽：worker 执行期间
//    到达的多次投递只保留最后一张，被顶掉的计 dropped（= 丢最旧排队帧）。
//  · 取回侧 = V1 AsyncInferenceEngine 结果槽 / V2 try_take_latest 的「最新覆盖」：主线程
//    每轮取走最新完成结果；未被取走就被新结果覆盖的帧计 dropped_output
//    （与 AsyncInferenceEngine::Stats::dropped_output 同名同义）。
//  · worker 内的 wait_take(50 ms) 循环 = 原主循环里的有界等待，只是换了线程。
//  · 退出取舍 = V3GpuPipe 同款：不再接新帧，把正在执行的那一帧做完再 join（≤1 帧等待）。
class V3CpuPipe {
public:
    struct FrameIn {
        Tensor input;
        letterbox_meta meta{};
        int frame_index = 0;
    };

    struct FrameOut {
        v3run::Delivery delivery;
        letterbox_meta meta{};
        int frame_index = 0;
    };

    explicit V3CpuPipe(v3run::Session& session) : session_(session) {
        worker_ = std::thread([this] { loop(); });
    }
    ~V3CpuPipe() { stop(); }

    V3CpuPipe(const V3CpuPipe&) = delete;
    V3CpuPipe& operator=(const V3CpuPipe&) = delete;

    /// 投递「最新待推理帧」（不阻塞）：worker 尚未取走的旧待帧被顶掉并计 dropped
    void submit(FrameIn f) {
        std::lock_guard lk(m_);
        if (stopping_) return;
        if (pending_) ++dropped_;
        pending_ = std::move(f);
        cv_.notify_one();
    }

    /// 取最新完成结果（非阻塞；结果单槽 ⇒ 只给最新，旧结果被覆盖时计 dropped_output）
    std::optional<FrameOut> try_take_latest() {
        std::lock_guard lk(m_);
        if (!out_) return std::nullopt;
        FrameOut f = std::move(*out_);
        out_.reset();
        return f;
    }

    std::size_t inflight() const {   // 待执行 + 执行中（≤2；执行在途本身仍受 Session 限 1）
        std::lock_guard lk(m_);
        return (pending_ ? std::size_t{1} : std::size_t{0}) +
               (busy_ ? std::size_t{1} : std::size_t{0});
    }
    std::uint64_t submitted() const { std::lock_guard lk(m_); return submitted_; }
    std::uint64_t completed() const { std::lock_guard lk(m_); return completed_; }
    std::uint64_t dropped() const { std::lock_guard lk(m_); return dropped_; }
    std::uint64_t dropped_output() const {
        std::lock_guard lk(m_);
        return dropped_output_;
    }
    std::uint64_t submit_failed() const { std::lock_guard lk(m_); return submit_failed_; }

    /// 退出：丢弃未开始的待帧，把正在执行的那一帧做完再 join（≤1 帧等待）
    void stop() {
        {
            std::lock_guard lk(m_);
            if (stopping_) return;
            stopping_ = true;
            pending_.reset();
        }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
    }

private:
    void loop() {
        while (true) {
            FrameIn f;
            {
                std::unique_lock lk(m_);
                cv_.wait(lk, [this] { return stopping_ || pending_.has_value(); });
                if (!pending_) return;    // stopping_ 且无待执行帧 ⇒ 退出
                f = std::move(*pending_);
                pending_.reset();
                busy_ = true;
            }
            auto sub = session_.submit({f.input});
            if (!sub.ok()) {
                // 背压/错误：与 GPU 臂同口径，把失败当一帧交付（主线程记日志后继续）
                {
                    std::lock_guard lk(m_);
                    ++submit_failed_;
                }
                FrameOut fo;
                fo.delivery.ok = false;
                fo.delivery.error = sub.message();
                fo.meta = f.meta;
                fo.frame_index = f.frame_index;
                publish(std::move(fo));
            } else {
                {
                    std::lock_guard lk(m_);
                    ++submitted_;
                }
                // 有界等待到本帧交付：内联节点就是在这段 take_common 里由本 worker 执行
                while (true) {
                    if (auto d = session_.wait_take(std::chrono::milliseconds(50))) {
                        FrameOut fo;
                        fo.delivery = std::move(*d);
                        fo.meta = f.meta;
                        fo.frame_index = f.frame_index;
                        publish(std::move(fo));
                        break;
                    }
                    // 防御：等不到交付且在途已归零 ⇒ 本帧状态丢失（执行器内部回收）。
                    // 若不退出循环，worker 会永远等下去、stop() 的 join 也就永远不返回；
                    // 按失败帧交付，让显示端记一条告警后继续（不静默吞掉）。
                    if (session_.inflight() == 0) {
                        FrameOut fo;
                        fo.delivery.ok = false;
                        fo.delivery.error = "V3R1000 帧状态丢失（异步泵等不到交付且在途已归零）";
                        fo.meta = f.meta;
                        fo.frame_index = f.frame_index;
                        publish(std::move(fo));
                        break;
                    }
                }
            }
            {
                std::lock_guard lk(m_);
                busy_ = false;
            }
        }
    }

    void publish(FrameOut fo) {
        std::lock_guard lk(m_);
        if (out_) ++dropped_output_;   // 上一结果还没被显示取走 ⇒ 覆盖（V1 结果槽语义）
        out_ = std::move(fo);
        ++completed_;
    }

    v3run::Session& session_;
    mutable std::mutex m_;
    std::condition_variable cv_;
    std::optional<FrameIn> pending_;    // 最新待执行帧（只保留 1 张）
    std::optional<FrameOut> out_;       // 最新完成结果（单槽）
    bool busy_ = false;                 // worker 正在等本帧交付
    bool stopping_ = false;
    std::uint64_t submitted_ = 0;       // 真正进入 Session 的帧
    std::uint64_t completed_ = 0;       // 产出结果的帧（含失败帧）
    std::uint64_t dropped_ = 0;         // 待执行帧被最新帧顶掉（丢最旧）
    std::uint64_t dropped_output_ = 0;  // 完成结果未被取走就被覆盖
    std::uint64_t submit_failed_ = 0;   // Session::submit 返回错误（背压）
    std::thread worker_;
};

bool run_v3_demo(const V3DemoOptions& opt) {
    LOG_INFO("[V3] ===== run_yolov8 demo 构建 V3（D1-v3：相机 + 实时显示 + 3 帧在途）"
             "· 本次运行实况 =====");
    LOG_INFO("[V3] 口径: 本次数字仅作「本次运行实况」，不参与三臂对拍、不作比值来源、"
             "不声称任何精度");
    LOG_INFO("[V3] 设备={} 混合精度={}（CPU=run::Session；DX12=run::GpuExecSession，"
             "失败逐节点回退 CPU）",
             device_to_string(opt.device),
             opt.mixed_precision ? "fp16 存储（仅 DX12 生效）" : "fp32");

    ensure_built_in_registered();   // v1 算子注册（JSON 兼容入口的 DAG/CheckpointIO 需要）

#if MYLIB_V3_E2E_PROFILE
    // [T12-A] 端到端计时 CSV 落盘位置：环境变量 MYLIB_V3_E2E_PROFILE_CSV（全路径）。
    // Windows 必须用 _wgetenv 取：std::getenv 返回的是 ANSI(GBK) 窄串，再按 UTF-8 转宽
    // 会把中文目录（工作区就在「文档」下）转坏 ⇒ _wfopen 失败、CSV 静默不落盘（实测踩过）。
    // 未设则落当前工作目录的 v3_e2e_profile.csv（recorder 惰性打开）。关闭态整段不编译。
    {
#ifdef _WIN32
        const wchar_t* csv_env_w = ::_wgetenv(L"MYLIB_V3_E2E_PROFILE_CSV");
        if (csv_env_w != nullptr && csv_env_w[0] != L'\0') {
            mylib::e2e_profile::recorder::instance().open_file(csv_env_w);
            LOG_INFO("[V3] [e2e] 分段计时 CSV: {}",
                     v3_path_to_utf8(std::filesystem::path(csv_env_w)));
        } else {
            LOG_INFO("[V3] [e2e] 分段计时 CSV: （未设 MYLIB_V3_E2E_PROFILE_CSV）"
                     "⇒ 当前工作目录 v3_e2e_profile.csv");
        }
#else
        const char* csv_env = std::getenv("MYLIB_V3_E2E_PROFILE_CSV");
        if (csv_env != nullptr && csv_env[0] != '\0') {
            mylib::e2e_profile::recorder::instance().open_file(csv_env);
            LOG_INFO("[V3] [e2e] 分段计时 CSV: {}", csv_env);
        } else {
            LOG_INFO("[V3] [e2e] 分段计时 CSV: （未设 MYLIB_V3_E2E_PROFILE_CSV）"
                     "⇒ 当前工作目录 v3_e2e_profile.csv");
        }
#endif
    }
#endif
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);       // v3 算子契约
    v3r::ensure_builtin_onnx_rules(reg);       // ONNX 展开规则（C6 契约闸门）
    // T9：CBS 融合规则（conv2d+batch_norm+silu → conv_bn_silu）。
    // 只在此生产装配点注册，不并入 ensure_builtin_registered（避免 v3→frontend
    // 反向库依赖，并保住纯 IR 测试的 plan_hash 基线）。
    v3r::ensure_builtin_fusion_rules(reg);
    v3pp::ensure_builtin_processors(reg);      // 七步后处理处理器（与 tests 验收同一注册表组合）

    ModelManager mgr;

    // ── 模型：配置面「3. 模型选择」的目录名（D1-v3：V3 不另立模型/设备配置项；
    //    输入源三选一为 V1/V2/V3 共用配置面，见上方 input_source 口径）──
    std::string model = opt.model;
    if (model.empty()) {
        model = "yolov8n-office";
        LOG_INFO("[V3] 模型未设置（「2. 配置参数 → 3. 模型选择」为空）⇒ 使用缺省模型 "
                 "{}（与 CLI 缺省一致）", model);
    }
    const std::filesystem::path model_dir = mgr.get_model_dir(model);
    if (!std::filesystem::exists(model_dir)) {
        LOG_ERROR("[V3] 模型目录不存在: {}（请在「2. 配置参数 → 3. 模型选择」里选一个 "
                  "res/models 下的模型）", v3_path_to_utf8(model_dir));
        return false;
    }

    // ── 入口判定（T5-C：ONNX 优先 + 受控回退；不再有「有 _config.json 就走 JSON」）──
    // 判定的唯一实现在 run/v3_entry_decision.h（含三种组合与两条回退条件的口径），
    // 本处只负责装配：ONNX 存在即主路径（即使 _config.json 同时存在）；_config.json 只在
    // ONNX 缺失时作旧版兼容入口，并在 ONNX lowering 失败时作受控回退（必须 LOG_WARN）。
    const V3EntryDecision entry = decide_v3_entry(model_dir, model);
    const std::string entry_kind = v3_entry_kind_name(entry.kind);
    LOG_INFO("[V3] 入口判定: {} —— 依据: {}；候选一(ONNX) {} 存在={}；"
             "候选二(旧版配置) {} 存在={}",
             entry_kind, entry.reason, v3_path_to_utf8(entry.onnx_candidate),
             entry.onnx_present ? "是" : "否",
             v3_path_to_utf8(entry.legacy_cfg_candidate),
             entry.legacy_cfg_present ? "是" : "否");
    if (entry.kind == V3EntryKind::none) {
        LOG_ERROR("[V3] 入口判定失败: {}", entry.reason);
        LOG_ERROR("[V3]   候选一(ONNX): {}", v3_path_to_utf8(entry.onnx_candidate));
        LOG_ERROR("[V3]   候选二(旧版配置): {}",
                  v3_path_to_utf8(entry.legacy_cfg_candidate));
        return false;
    }

    v3f::FrontendResult fr;
    std::string entry_note;
    std::string entry_label = entry_kind;   // 最终生效入口：onnx / json（回退后为 json）
    v3f::FrontendDiagnostics diag;
    bool entry_loaded = false;

    if (entry.kind == V3EntryKind::onnx) {
        auto file = mgr.resolve_model_file(model, "onnx");
        if (!file.ok()) {
            LOG_ERROR("[V3] 未找到模型 ONNX 权重: {}", file.message());
            return false;
        }
        auto r = v3f::lower_onnx_file(file.value(), &reg, &diag);
        if (r.ok()) {
            fr = std::move(r).value();
            entry_loaded = true;
            entry_label = "onnx";
            entry_note = "标准 ONNX 直接 lowering 到 IR（主路径，不落盘中间 ONNX）";
            LOG_INFO("[V3] 入口=onnx：{}；源图节点 {}、被规则消费 {}、未识别 {}；"
                     "IR nodes={} outputs={}",
                     v3_path_to_utf8(file.value()), diag.source_nodes, diag.consumed_nodes,
                     diag.unrecognized.size(), fr.ir.nodes.size(), fr.ir.outputs.size());
        } else {
            if (!entry.legacy_cfg_present) {
                // 无 _config.json ⇒ 禁止回退（不得静默）：ERROR 保留失败细节，按确定性失败收口。
                LOG_ERROR("[V3] ONNX lowering 失败: {}", r.message());
                for (const auto& u : diag.unrecognized) {
                    LOG_ERROR("[V3]   未识别节点: {} ({}) — {}", u.name, u.op_type, u.reason);
                }
                LOG_ERROR("[V3] 无可回退的 JSON 旧版配置（{} 不存在）⇒ 不回退，"
                          "本次按确定性失败处理",
                          v3_path_to_utf8(entry.legacy_cfg_candidate));
                return false;
            }
            // 旧模型（如 producer=mylib_neural_network 的自定义域旧图）每次启动都注定
            // lowering 失败并回退 JSON：这是预期路径，只打一行 WARN，把失败要点
            // （V3C1021 + 首个未识别节点）并入同一行，不再先刷 ERROR 噪音。
            const bool legacy_domain = r.message().find("自定义算子域") != std::string::npos;
            std::string unrecognized_first = "无";
            if (!diag.unrecognized.empty()) {
                unrecognized_first = diag.unrecognized.front().name + " (" +
                                     diag.unrecognized.front().op_type + ")";
            }
            LOG_WARN("[V3] 受控回退: {}（原因: {}）且 {} 存在 ⇒ 已按遗留路径回退 JSON 旧版"
                     "（旧版兼容，非主路径；ONNX 修复后应回到主路径）；未识别首项: {}",
                     legacy_domain ? "该模型 ONNX 为旧版自定义域，v3 前端不支持，属预期"
                                   : "ONNX lowering 失败",
                     r.message(), v3_path_to_utf8(entry.legacy_cfg_candidate),
                     unrecognized_first);
            for (size_t i = 1; i < diag.unrecognized.size(); ++i) {
                LOG_INFO("[V3]   其余未识别节点: {} ({}) — {}", diag.unrecognized[i].name,
                         diag.unrecognized[i].op_type, diag.unrecognized[i].reason);
            }
        }
    }

    if (!entry_loaded) {
        // JSON 旧版配置：模型目录内 <名>_config.json（入口判定已取证存在：遗留入口或回退）
        const std::filesystem::path legacy_cfg = entry.legacy_cfg_candidate;
        entry_label = "json";
        entry_note = (entry.kind == V3EntryKind::json_legacy)
                         ? "JSON+ONNX 旧版兼容（ONNX 缺失 ⇒ 遗留入口）"
                         : "JSON+ONNX 旧版兼容（ONNX lowering 失败 ⇒ 受控回退）";
        auto cfg_r = ConfigParser::parse_network(legacy_cfg.string());
        if (!cfg_r.ok()) {
            LOG_ERROR("[V3] JSON 旧版配置解析失败: {} ({})", v3_path_to_utf8(legacy_cfg),
                      cfg_r.message());
            return false;
        }
        const NetworkConfig& cfg = cfg_r.value();
        auto r = v3f::lower_json_file(legacy_cfg, &diag);
        if (!r.ok()) {
            LOG_ERROR("[V3] JSON 前端 lowering 失败: {}", r.message());
            return false;
        }
        fr = std::move(r).value();
        LOG_INFO("[V3] 入口=json（旧版兼容/遗留）：{}；operators={} connections={} "
                 "operator_fusion={}；IR nodes={} outputs={}",
                 v3_path_to_utf8(legacy_cfg), cfg.operators.size(),
                 cfg.connections.size(), cfg.operator_fusion ? "true" : "false",
                 fr.ir.nodes.size(), fr.ir.outputs.size());
        // 权重：v1 DAG（operator_fusion=false ⇒ 37 算子）+ CheckpointIO 装载旧 ONNX
        auto dag_r = v1rt::DAGBuilder::build(cfg);
        if (!dag_r.ok()) {
            LOG_ERROR("[V3] v1 DAG 构建失败（旧版权重装载路径）: {}", dag_r.message());
            return false;
        }
        auto onnx_file_r = mgr.resolve_model_file(model, "onnx");
        if (!onnx_file_r.ok()) {
            LOG_ERROR("[V3] 旧版 ONNX 权重缺失: {}", onnx_file_r.message());
            return false;
        }
        const std::filesystem::path onnx_file = onnx_file_r.value();
        if (!std::filesystem::exists(onnx_file)) {
            LOG_ERROR("[V3] 旧版 ONNX 权重缺失: {}（目录 {}）", model,
                      v3_path_to_utf8(model_dir));
            return false;
        }
        // CheckpointIO 只收窄字符串路径（既有实现按 ANSI 代码页解析；本仓路径含中文，
        // 沿用 .string() 的既有往返，勿改成 UTF-8 字符串）
        auto load_r = CheckpointIO::load_into(onnx_file.string(),
                                              dag_r.value()->operators);
        if (!load_r.ok()) {
            LOG_ERROR("[V3] CheckpointIO 装载旧 ONNX 失败: {}", load_r.message());
            return false;
        }
        fr.weights = v3_bundle_from_dag(*dag_r.value(), fr.naming);
        LOG_INFO("[V3] 旧版权重包: nodes={} tensors={} elems={}（canonical 名配对）",
                 fr.weights.nodes.size(), fr.weights.tensor_count(),
                 fr.weights.element_count());
    }

    // ── [T6] 可选任务/草种表配置：真实 pose 的类别-关键点绑定是配置事实（不在图上）──
    // 只在显式给 --task 时 attach；不给 ⇒ 行为与改动前逐字节一致（office det-only 零影响）。
    if (!opt.task_config.empty()) {
        const std::filesystem::path task_path = v3_path_from_utf8(opt.task_config);
        auto at = v3f::attach_task_config_file(fr.ir, task_path);
        if (!at.ok()) {
            LOG_ERROR("[V3] 任务/草种表配置 attach 失败（{}）: {}",
                      opt.task_config, at.message());
            return false;
        }
        LOG_INFO("[V3] 任务/草种表配置: {}（tasks={} species 由配置派生；"
                 "类别-关键点 slot 不进图）", opt.task_config, fr.ir.tasks.size());
    }

    // 编译（IR 唯一真源 → ExecPlan）。编译预算 = 运行期池核心线程数（用户 2026-11-21 裁定：
    // budget 同时是 bitmap 的 blocks 上限 = 单节点列块并行上限）；运行期并行度来自同一个池。
    const int v3_budget = v3_demo_thread_budget();
    v3c::CompileOptions copts;
    copts.thread_budget = v3_budget;
    auto plan_r = v3c::compile(fr.ir, reg, copts);
    if (!plan_r.ok()) {
        LOG_ERROR("[V3] 编译失败: {}", plan_r.message());
        return false;
    }
    v3ns::ExecPlan plan = std::move(plan_r).value();
    LOG_INFO("[V3] 编译成功: plan_hash={} ir_hash={} rule_set_version={} "
             "bitmap_version={} nodes={} outputs={}",
             plan.plan_hash(), plan.ir_hash, plan.rule_set_version,
             plan.bitmap_version, plan.nodes.size(), plan.outputs.size());
    {
        auto& pool = ::runtime::get_pool();
        const std::size_t main_n = pool.is_initialized() ? pool.core_threads() : 0;
        const std::size_t sub_n = pool.is_initialized() ? pool.max_threads() : 0;
        LOG_INFO("[V3] 编译预算: budget={}（= runtime 池核心线程数；bitmap 的 blocks 上限，"
                 "即单节点列块并行上限）；运行期线程来自同一池（core={} max={}）",
                 v3_budget, main_n, sub_n);
    }

    // 权重回填（ONNX/JSON 前端权重包 → plan 槽）
    if (fr.weights.nodes.empty()) {
        LOG_ERROR("[V3] 前端未产出权重包，无法回填");
        return false;
    }
    auto bind = v3f::bind_frontend_weights(plan, fr.weights, &reg);
    if (!bind.ok()) {
        LOG_ERROR("[V3] 权重回填失败: {}", bind.message());
        return false;
    }
    LOG_INFO("[V3] 权重回填: nodes_bound={} tensors={} elems={} bn_running={}",
             bind.value().nodes_bound, bind.value().tensors_copied,
             bind.value().elements_copied, bind.value().bn_running_sets);

    // ── 后处理形态推导（D1-v3：不再有「单任务/多任务」开关）──
    const V3PostShape shape = v3_derive_post_shape(plan, fr.ir);
    std::optional<v3ns::HeadSpec> kpt_spec;
    if (shape.multitask) {
        for (const auto& t : fr.ir.tasks) {
            if (t.kind != "kpt") continue;
            auto sp = v3ns::head_spec_from_params(t.head_spec);
            if (sp.ok()) kpt_spec = sp.value();
            break;
        }
    }
    // T13-B：IR 无 kpt 任务、但 plan 有 pose 事实（本模型 kpt_channels=9、kpt_shape=[3,3]、
    // head=n37）⇒ 运行时用事实构造通用 kpt head spec（不是草种表）。num_classes 必须取运行时
    // det 输出的权威 nc（merged.nc，启动期还拿不到），故这里只登记「将走多任务七步管线」。
    const bool pose_generic = !kpt_spec.has_value() && plan.pose_facts.present;
    const bool run_multitask = shape.multitask && (kpt_spec.has_value() || pose_generic);
    LOG_INFO("[V3] 后处理形态推导: 结论={} 依据={}", run_multitask ? "多任务七步管线"
                                                                  : "单任务 det-only",
             shape.basis);
    if (shape.multitask && !kpt_spec) {
        // T13-A：推导依据现在可能是 IR pose 事实（不是 task 表）——日志必须区分开，
        // 否则同一条 WARN 会被误读成「IR 连 pose 都看不出来」。
        if (plan.pose_facts.present) {
            LOG_INFO("[V3] 形态推导命中 IR pose 事实（kpt_channels={}、kpt_shape={}、head={}）："
                     "head spec 在运行时首次后处理定型（class 条目槽位元数据可信时按槽位"
                     "构造，否则回退通用 spec；nc 取自运行时 det 输出），按多任务七步管线执行",
                     plan.pose_facts.kpt_channels, v3_ints_text(plan.pose_facts.kpt_shape),
                     plan.pose_facts.head_node);
        } else {
            LOG_WARN("[V3] 推导出多任务但 IR 未给出可解析的 kpt head spec ⇒ 按单任务 det-only "
                     "执行（推导不出按单任务）");
        }
    }

    // ── [T13-C] 启动期 fail-fast（C-1 / MED-3 修复）─────────────────────────────
    // pose 事实自相矛盾（kpt_channels<=0、kpt_shape 不是 {K,3}、kpt_channels != 3*K）
    // 在启动期即可判定 ⇒ 一行 ERROR + 非零退出，绝不进入执行循环，也绝不留给逐帧
    // 后处理去重复打印同一行（旧实现在 take_outcome 里每帧刷一次 LOG_WARN）。
    // 可恢复的 det 子集兜底不在此列（见 C-2：它是运行期判定，不 fail-fast）。
    {
        const std::string pose_err = v3ns::pose_facts_consistency_error(plan.pose_facts);
        if (!pose_err.empty()) {
            LOG_ERROR("[V3] IR pose 事实自相矛盾（启动期 fail-fast，不进入执行循环）: {}",
                      pose_err);
            return false;
        }
    }

    // ── 执行器：设备/精度在这里生效（与 V1/V2 共用配置面的同一份字段）──────────
    // CPU（缺省）：run::Session（T4 并行执行器）—— max_inflight=1 + latest（latency 模式，
    //       用户 2026-11-22 裁定；1 帧在途 ⇒ 执行器内联单块节点 ⇒ intraop 提示生效）。
    // DX12：run::GpuExecSession（T10.3）—— 单帧 GPU 执行器，失败逐节点回退 CPU；
    //       3 帧在途由 V3GpuPipe 的队列承载（见下）。
    // fp16：GpuExecOptions::fp16（fp16 存储轨）。
    const bool ok_dx12 = (opt.device == GpuBackendType::DirectX12);
    std::unique_ptr<v3run::Session> session;              // CPU 路径（缺省）
    std::unique_ptr<v3run::GpuExecSession> gpu_session;   // DX12 路径
    if (ok_dx12) {
        rhi::force_register_all();
        v3run::GpuExecOptions gopts;
        // 逐节点 CPU 参考对拍属测试职能（已迁 tests/test_v3_acceptance 的 --device dx12）
        gopts.compare_per_node = false;
        gopts.fp16 = opt.mixed_precision;
        gopts.fp16_track = "A";          // fp32 算 + fp16 存（与 V1/V2 混合精度同义）
        gpu_session = std::make_unique<v3run::GpuExecSession>(plan, gopts);
        const auto& dp = gpu_session->device_plan();
        LOG_INFO("[V3 GPU] 设备自证: {}", gpu_session->device_summary());
        LOG_INFO("[V3 GPU] 后端计划: available={} backend={} gpu_nodes={} cpu_nodes={} "
                 "multi_nodes={}",
                 dp.available ? 1 : 0, dp.backend, dp.gpu_nodes, dp.cpu_nodes,
                 dp.multi_nodes);
        if (!gpu_session->available()) {
            LOG_WARN("[V3 GPU] 未进 GPU 计划 ⇒ 整计划按 CPU 执行（与全 CPU 逐字节一致）: {}",
                     gpu_session->error());
        }
        auto up = gpu_session->upload_weights();
        if (!up.ok()) {
            LOG_WARN("[V3 GPU] 权重驻留上传失败（算子内 ensure 会再试）: {}",
                     up.message());
        }
    } else {
        if (opt.device == GpuBackendType::OpenGL) {
            LOG_WARN("[V3] RHI-OpenGL 不在 V3 GPU 计划内（gpu_device_plan 只认 "
                     "directx12）⇒ 本次按 CPU 执行");
        }
        if (opt.device != GpuBackendType::None && opt.mixed_precision) {
            LOG_WARN("[V3] 混合精度 fp16 仅 DX12 GPU 路径生效，本次 CPU 执行 ⇒ no-op");
        }
        v3run::SessionOptions sopts;
        // latency 模式（用户 2026-11-22 裁定）：在途上限 1 ⇒ 执行器开启内联执行
        // （executor.cpp:432-437 只认 max_inflight==1），算子内 intraop 提示才真正生效。
        sopts.max_inflight = kDemoV3CpuInflight;               // 1 帧在途
        sopts.policy = v3run::DeliveryPolicy::latest;          // 取最新完成帧
        // 用户 2026-11-22 裁定：缺省保持 false（不翻全局），demo 显式开启；依据 T6
        // 位级门（160/320/640 两臂 bit_equal=YES、parallel_calls>0）与同窗 A/B（−30%）。
        // 注意：该开关只在 max_inflight==1（内联模式）下有效，故与上面的 latency 一起改。
        sopts.inline_intraop = true;
        session = std::make_unique<v3run::Session>(plan, sopts);
        if (!session->valid()) {
            LOG_ERROR("[V3] Session 构造失败: {}", session->error());
            return false;
        }
        LOG_INFO("[V3] CPU 臂: run::Session max_inflight={} policy=latest（latency 模式："
                 "单帧在途 ⇒ 内联执行 ⇒ intraop 生效）。相机实时：submit/wait_take 由"
                 "异步泵 worker 调用，主线程只采集/显示（见 V3CpuPipe）；无相机：逐帧同步"
                 "提交 + try_take 取最新完成帧）", kDemoV3CpuInflight);
    }

    // 输入形状：取计划图输入 value 的静态形状（缺省 640×640）
    std::vector<size_t> in_shape = {1, 3, 640, 640};
    if (!plan.input_values.empty()) {
        const v3ns::Value* vin = v3_find_value(plan, plan.input_values.front());
        if (vin && vin->shape.size() == 4 && vin->shape[1] > 0 &&
            vin->shape[2] > 0 && vin->shape[3] > 0) {
            in_shape = {vin->shape[0] > 0 ? static_cast<size_t>(vin->shape[0]) : 1,
                        static_cast<size_t>(vin->shape[1]),
                        static_cast<size_t>(vin->shape[2]),
                        static_cast<size_t>(vin->shape[3])};
        }
    }
    LOG_INFO("[V3] 输入张量: N={} C={} H={} W={}", in_shape[0], in_shape[1],
             in_shape[2], in_shape[3]);

    // 三源互斥：运行期统一经 validate_mutex 校验（与 UI/CLI 同口径）
    {
        const auto mutex = validate_mutex(opt);
        if (!mutex.ok()) {
            LOG_ERROR("[V3] 输入源互斥校验失败: {}", mutex.message());
            return false;
        }
    }
    // ── 输入源：视频（读到尾回卷循环）＞ 实时截图流（无需 open，仅校验句柄）
    //    ＞ 相机（每帧 letterbox）＞ --image（一次 letterbox 后复用）＞ 合成 ──
    std::unique_ptr<CV::CameraBase> camera;
    cv::VideoCapture video_cap;             // 视频输入源载体（与截图流/相机三选一打开）
    bool video_mode = false;
    bool screenshot_mode = false;
    double video_fps = 0.0;
    bool live_display = false;
    // 输入源统一经 input_source() 推导（与 UI/CLI 同口径）；use_camera=false 且无
    // 视频/截图标记 = 合成或 --image 输入（无实时显示臂），区别于菜单默认相机。
    const ModelInputSource source = input_source(opt);
    if (source == ModelInputSource::video) {
        // C13 视频输入源运行期落地：打开视频文件，相机不打开（互斥的运行期落地）。
        // 路径边界：内部通道统一 UTF-8，MSMF 后端按 CP_ACP 解窄路径 ⇒ 先转 ACP
        if (!video_cap.open(path_utf8_to_acp(opt.video_path))) {
            LOG_ERROR("[V3] 视频打开失败: {}", opt.video_path);
            return false;
        }
        video_mode = true;
        video_fps = video_cap.get(cv::CAP_PROP_FPS);
        live_display = true;                // 视频走实时显示臂（与相机实时同一条循环）
    } else if (source == ModelInputSource::screenshot) {
        // 实时截图流无需 open：只校验窗口句柄仍有效（目标窗口关闭后 IsWindow 失败）
        if (opt.screenshot_window_handle == nullptr ||
            !IsWindow(reinterpret_cast<HWND>(opt.screenshot_window_handle))) {
            LOG_ERROR("[V3] 截图流目标窗口句柄无效（窗口已关闭或未选择）: {}",
                      opt.screenshot_window_title);
            return false;
        }
        screenshot_mode = true;
        live_display = true;                // 与视频/相机同一条实时显示循环
    } else if (source == ModelInputSource::camera && opt.use_camera) {
        if (opt.camera_kind == CameraKind::Stereo) {
            auto stereo = std::make_unique<CV::StereoCamera>();
            if (stereo->init(opt.camera_index, CV::StereoCamera::stereo_layout::automatic,
                             cv::Size(640, 480), 30)) {
                camera = std::move(stereo);
                live_display = true;
            } else {
                LOG_WARN("[V3] 双目相机初始化失败: 索引 {}", opt.camera_index);
            }
        } else if (opt.camera_kind == CameraKind::Depth) {
            // 深度相机（RealSense）：索引口径来自 enumerate_realsense_devices，
            // 与 OpenCV 相机索引不是同一套编号
            auto realsense = std::make_unique<CV::RealSenseCamera>();
            const auto devices = CV::enumerate_realsense_devices();
            if (devices.empty()) {
                LOG_WARN("[V3] 未探测到 RealSense 设备（索引 {}）", opt.camera_index);
            } else {
                int realsense_index = opt.camera_index;
                if (realsense_index < 0 ||
                    realsense_index >= static_cast<int>(devices.size())) {
                    LOG_WARN("[V3] RealSense 设备索引 {} 越界（共 {} 台），改用索引 0",
                             opt.camera_index, devices.size());
                    realsense_index = 0;
                }
                if (realsense->init(realsense_index, 30)) {
                    LOG_INFO("[V3] RealSense 深度单位: 米（无效像素 0.0f），深度比例 {:.6f}",
                             realsense->depth_scale());
                    camera = std::move(realsense);
                    live_display = true;
                } else {
                    LOG_WARN("[V3] RealSense 相机初始化失败: 索引 {}（序列号 {}）",
                             realsense_index, devices[realsense_index]);
                }
            }
        } else {
            auto rgb = std::make_unique<CV::RgbCamera>();
            if (rgb->init(opt.camera_index, 30)) {
                camera = std::move(rgb);
                live_display = true;
            } else {
                LOG_WARN("[V3] RGB 相机初始化失败: 索引 {}", opt.camera_index);
            }
        }
        if (!live_display) {
            LOG_WARN("[V3] **本次无相机**（索引 {}，{}）：日志告警后回退{}继续跑"
                     "（无实时画面），共 {} 帧",
                     opt.camera_index, camera_kind_to_string(opt.camera_kind),
                     opt.image.empty() ? "确定性合成输入" : " --image 图片输入",
                     kDemoV3FallbackFrames);
        }
    }

    // 图片输入（UTF-8 路径 → 宽路径 → 字节流 → imdecode；不用窄 ifstream 打开中文路径）
    cv::Mat image_bgr;
    if (!live_display && !opt.image.empty()) {
        std::ifstream in(v3_path_from_utf8(opt.image), std::ios::binary);
        if (!in) {
            LOG_ERROR("[V3] 图片读取失败（无法打开）: {}", opt.image);
            return false;
        }
        const std::string bytes((std::istreambuf_iterator<char>(in)),
                                std::istreambuf_iterator<char>());
        image_bgr = cv::imdecode(
            std::vector<uchar>(bytes.begin(), bytes.end()), cv::IMREAD_COLOR);
        if (image_bgr.empty()) {
            LOG_ERROR("[V3] 图片解码失败: {}", opt.image);
            return false;
        }
    }

    // 固定来源（图片/合成）只构造一次；相机帧每帧 letterbox
    Tensor fixed_input;
    letterbox_meta fixed_meta{};
    if (live_display) {
        if (video_mode) {
            LOG_INFO("[V3] 输入源: 视频文件 {}（帧率 {:.2f}，循环回卷播放，实时显示，"
                     "ESC 退出）",
                     opt.video_path, video_fps > 0.0 ? video_fps : 25.0);
        } else if (screenshot_mode) {
            LOG_INFO("[V3] 输入源: 实时截图流（scheme={}，窗口={}）—— 实时显示，ESC 退出",
                     screenshot_scheme_name(opt.screenshot_scheme),
                     opt.screenshot_window_title);
        } else {
            LOG_INFO("[V3] 输入源: 真实相机（索引 {}，{}）—— 实时显示，ESC 退出",
                     opt.camera_index, camera_kind_to_string(opt.camera_kind));
        }
    } else if (!image_bgr.empty()) {
        // [T12-A] letterbox 段 = 预处理（BGR 缩放/贴边/归一化到 NCHW）。固定来源只做一次 ⇒
        // 记在 frame=0，避免把一次性预处理摊进逐帧均值。C9：#if 隔离，语句一字未改。
#if MYLIB_V3_E2E_PROFILE
        ::mylib::e2e_profile::scope_timer t_lb_fixed("letterbox", 0);
#endif
        auto px = letterbox_bgr_to_nchw(image_bgr.data, image_bgr.cols, image_bgr.rows,
                                        in_shape[2], fixed_meta);
#if MYLIB_V3_E2E_PROFILE
        t_lb_fixed.stop();
#endif
        if (!px.ok()) {
            LOG_ERROR("[V3] letterbox 失败: {}", px.message());
            return false;
        }
        fixed_input = Tensor(in_shape, px.value());
        LOG_INFO("[V3] 输入源: 真实图片 {} ({}x{}) letterbox 到 {}x{}"
                 "（scale={:.6f} pad=({:.2f},{:.2f})）",
                 opt.image, image_bgr.cols, image_bgr.rows, in_shape[3], in_shape[2],
                 fixed_meta.scale, fixed_meta.pad_x, fixed_meta.pad_y);
    } else {
        fixed_meta.scale = 1.0f;
        fixed_meta.pad_x = 0.0f;
        fixed_meta.pad_y = 0.0f;
        fixed_meta.orig_w = static_cast<int>(in_shape[3]);
        fixed_meta.orig_h = static_cast<int>(in_shape[2]);
        fixed_meta.canvas_size = static_cast<int>(in_shape[2]);
        fixed_input = v3_synthetic_input(in_shape[1], in_shape[2], in_shape[3]);
        LOG_INFO("[V3] 输入源: 确定性合成输入（整数线性同余，两次运行逐字节一致；无相机）");
    }

    // ── [T6] T1 确定性 letterbox 张量覆盖输入（对拍口径：与 python 吃同一份字节）──
    if (!opt.npy_input.empty()) {
        if (live_display || image_bgr.empty()) {
            LOG_ERROR("[V3] --npy-input 需要与 --image 一起用（几何 meta 取自真实图片的 "
                      "letterbox；npy 只替换输入张量）");
            return false;
        }
        std::vector<float> host;
        std::vector<std::int64_t> nshape;
        if (!v3_load_npy_f32(opt.npy_input, host, nshape)) {
            LOG_ERROR("[V3] --npy-input 读取失败（只支持 little-endian float32 .npy）: {}",
                      opt.npy_input);
            return false;
        }
        bool shape_ok = nshape.size() == 4 && nshape[0] == static_cast<std::int64_t>(in_shape[0]) &&
                        nshape[1] == static_cast<std::int64_t>(in_shape[1]) &&
                        nshape[2] == static_cast<std::int64_t>(in_shape[2]) &&
                        nshape[3] == static_cast<std::int64_t>(in_shape[3]);
        if (!shape_ok || host.size() != in_shape[0] * in_shape[1] * in_shape[2] * in_shape[3]) {
            LOG_ERROR("[V3] --npy-input 形状与计划输入不一致");
            return false;
        }
        fixed_input = Tensor(in_shape, host);
        // FNV-1a64（字节序与 python 侧同式）：与 T1 锚点 ff189172… 的数组字节同源证明
        std::uint64_t h = 1469598103934665603ull;
        const auto* bytes = reinterpret_cast<const unsigned char*>(host.data());
        for (std::size_t bi = 0; bi < host.size() * sizeof(float); ++bi) {
            h ^= bytes[bi];
            h *= 1099511628211ull;
        }
        LOG_INFO("[V3] 输入源（取证）: T1 letterbox npy {} shape=[{}x{}x{}x{}] "
                 "fnv1a64={:016x}（几何仍取 --image 的 letterbox meta）",
                 opt.npy_input, nshape[0], nshape[1], nshape[2], nshape[3], h);
    }

    // ── 类别条目（绘制标签 + 关键点槽位/保护标记；缺失回退 cls<id>）──
    // T3 起读 load_class_entries：旧纯类名文件仍解析为纯条目（无保护/无槽位/kpt_shape 空）；
    // 这里只用模型结构事实决定是否画 kp（V3FrameOutcome.has_keypoint_output + pose 事实），
    // class_name.txt 的 kpt_shape 仅作条目侧元数据，不作为模型有 kp 的充分条件。
    ClassEntries class_entries;
    if (auto cls = mgr.load_class_entries(model); cls.ok()) {
        class_entries = std::move(cls.value());
        int protected_n = 0;
        int slotted_n = 0;
        for (const auto& e : class_entries.entries) {
            if (e.protected_flag) ++protected_n;
            if (e.keypoint_slot >= 0) ++slotted_n;
        }
        LOG_INFO("[V3] 类别条目: {} 个（kpt_shape K={}，保护类={}，有槽位类={}）",
                 class_entries.entries.size(), class_entries.keypoint_count(),
                 protected_n, slotted_n);
    } else {
        LOG_WARN("[V3] 类别条目加载失败: {}（标签回退 cls<id>，颜色按运行时类别数派生）",
                 cls.message());
    }
    std::vector<std::string> class_names = class_entries.names();

    // ── 运行：CPU 臂在途 1 帧（latency）/ GPU 臂 3 帧、显示不阻塞 ───────────────
    v3pp::PerStreamStateStore store;   // 多任务时序计数（有状态第 6 步）
    V3PipelineCounters ctr;
    V3FrameOutcome last;               // 最近一次完成的检测框（绘制用）
    // T4：显示调色板按 class 条目数一次派生（条目为空/缺失时用运行时类别数兜底）；
    // 在首帧成功交付时定型，之后绘制循环只索引不重新派生（颜色序不随帧变化）。
    DisplayPalette palette;
    bool palette_ready = false;
    // [T13-C] 本次运行的 pose 状态：通用 spec 一次性构造（线程安全 + nc 一致性键）、
    // det 子集兜底提示门、中止标志。生命周期 = 本次运行（菜单连跑两次互不污染）。
    V3PoseRunState pose_state;
    std::string last_post_error;       // C4：同一后处理错误只打一行（绝不逐帧刷屏）
    const bool synthetic_input = !live_display && image_bgr.empty();
    const int total_frames = (opt.frames > 0) ? opt.frames : kDemoV3FallbackFrames;
    const int store_seq_len = live_display ? -1 : total_frames;
    // 本次走的臂的「在途」口径（CPU=latency 1，GPU=队列 3）——日志与实现同源
    const int inflight_hint = session ? kDemoV3CpuInflight : kDemoV3Inflight;
    const std::string win_name = win_title_to_ansi("YOLOv8 V3 实时推理 - " + model);
    if (live_display) {
        cv::namedWindow(win_name, cv::WINDOW_AUTOSIZE);
        LOG_INFO("[V3] 实时显示已启动（ESC 退出）：采集/显示由{}驱动，"
                 "在途={} 帧、显示不等推理（{}）",
                 video_mode ? "视频帧率节拍（读到尾回卷）"
                            : (screenshot_mode ? "截图流固定节拍（40ms）" : "相机帧率"),
                 inflight_hint,
                 session ? "CPU 臂：推理在 worker 线程，取帧循环不碰 Session"
                         : "GPU 臂：队列在途，执行在 worker");
    } else {
        LOG_INFO("[V3] 无实时画面（无相机/图片输入 ⇒ 合成或图片源）：仍走同一条 {} 帧在途"
                 "流水线，共 {} 帧", inflight_hint, total_frames);
    }

    // ── [日志降噪] 结尾总结累计量（逐帧行已收进 DEMO_TRACE；这里只记数不打印）──
    // 计数不受日志门影响：门关着也照常累计，保证退出汇总行永远完整。
    // 文件级静态口径/累计随进程存活，重复进入 V3 分支前先复位（菜单可连跑两次）。
    std::uint64_t ck_frames = 0;         // 已计算校验和的交付帧数
    std::uint64_t ck_base_checked = 0;   // 与台账基线比对过的帧数（仅合成 office 口径）
    std::uint64_t ck_base_match = 0;     // 与台账基线一致的帧数
    std::uint64_t ck_last = 0;           // 最近一帧校验和
    std::uint64_t det_frames_with = 0;   // 有检出的交付帧数
    std::uint64_t det_total = 0;         // 累计检出框数
    std::uint64_t gpu_fb_total = 0;      // GPU 臂累计回退节点次数
    g_det_only_scope = DetOnlyScope{};
    g_multitask_scope = MultitaskScope{};

    // 输出校验和（取证：两次运行应一致；合成输入时与台账基线比对）
    // [日志降噪] 校验和始终计算并累计（结尾校验和汇总行的数据源）；逐行打印收进
    // DEMO_TRACE，verbose 保留改前语义：实时模式前 3 帧、有限帧模式全帧。
    auto print_checksum = [&](std::uint64_t seq, const std::vector<Tensor>& outputs,
                              double frame_ms, bool verbose) {
        uint64_t checksum = 0;
        std::string shapes;
        for (const auto& t : outputs) {
            checksum ^= v3_tensor_checksum(t);
            shapes += "[";
            for (auto d : t.shape()) {
                shapes += std::to_string(d);
                shapes += "x";
            }
            shapes += "] ";
        }
        ++ck_frames;
        ck_last = checksum;
        const bool base_line =
            synthetic_input && entry_label == "onnx" && model == "yolov8n-office";
        if (base_line) {
            ++ck_base_checked;
            if (checksum == kDemoV3BaselineChecksum) ++ck_base_match;
        }
        if (!verbose) return;
        DEMO_TRACE("[V3] seq={} 执行成功: outputs={} shapes={} 校验和=0x{:016x} "
                   "帧耗时={:.2f}ms（两次运行应一致）",
                   seq, outputs.size(), shapes, checksum, frame_ms);
        if (base_line) {
            DEMO_TRACE("[V3] 帧校验和 vs 台账基线 0x{:016x}（ONNX office / tests --threads 4 口径 / "
                       "合成输入）: 一致={}",
                       kDemoV3BaselineChecksum,
                       (checksum == kDemoV3BaselineChecksum) ? "是" : "否");
        }
    };

    // 一帧交付 → 后处理 → 更新最近框表（绘制数据）
    auto take_outcome = [&](std::uint64_t seq, const std::vector<Tensor>& outputs,
                            const letterbox_meta& meta, double frame_ms,
                            int frame_index, bool verbose) {
        V3FrameOutcome out;
        out.seq = seq;
        out.frame_ms = frame_ms;
        // [T12-A] post_total 段 = v3_build_outcome 整段后处理（merge + 解码/裁剪链 + 标签），
        // 是「执行器 frame_ms 之外」的另一半；二者相加才接近端到端一帧。C9：#if 隔离。
#if MYLIB_V3_E2E_PROFILE
        ::mylib::e2e_profile::scope_timer t_post_total(
            "post_total", static_cast<std::uint64_t>(frame_index));
#endif
        if (!v3_build_outcome(plan, fr.ir, shape,
                              kpt_spec ? &*kpt_spec : nullptr, &pose_state, reg,
                              outputs, meta,
                              static_cast<std::int64_t>(in_shape[2]),
                              static_cast<std::int64_t>(in_shape[3]), class_names,
                              class_entries, opt.conf_threshold, frame_index, store_seq_len,
                              run_multitask ? &store : nullptr, verbose, out)) {
            if (out.fatal) {
                // [T13-C] 运行期不可恢复错误：ERROR 已在 build_outcome 里打过唯一一行
                // （C-1）；这里不再重复打印，只记「本次运行中止」并让各臂循环退出。
                pose_state.aborted.store(true, std::memory_order_relaxed);
            } else if (out.error != last_post_error) {
                // [T13-C] C4：同一错误在本进程只打一行（绝不逐帧重复）；错误变化才再打。
                last_post_error = out.error;
                LOG_WARN("[V3] seq={} 后处理失败: {}", seq, out.error);
            }
#if MYLIB_V3_E2E_PROFILE
            t_post_total.stop();
#endif
            return;
        }
#if MYLIB_V3_E2E_PROFILE
        t_post_total.stop();
#endif
        if (!palette_ready) {
            palette = make_display_palette(class_entries.entries.size(), out.class_count);
            palette_ready = true;
        }
        // [日志降噪] 检出计数（结尾 det-only/多任务汇总行的数据源；move 前记）
        det_total += out.boxes.size();
        if (!out.boxes.empty()) ++det_frames_with;
        last = std::move(out);
    };

    // ── 三源接线：统一取帧 / 显示缩放 / 播放节拍（三处取帧点共用）──
    // 取帧：视频模式读 VideoCapture（读到尾先回卷；MSMF 后端回卷不生效时重新
    // 打开视频文件实现真循环）；截图流模式经 hook 聚合库抓窗口帧；否则读相机
    auto fetch_frame = [&](cv::Mat& out) -> bool {
        if (screenshot_mode) {
            // 目标窗口生命周期守卫：窗口关闭后抓帧必然失败，按读帧失败口径返回
            // false（调用方 30ms 轮询 ESC 退出），不静默回退相机/视频。
            if (opt.screenshot_window_handle == nullptr ||
                !IsWindow(reinterpret_cast<HWND>(opt.screenshot_window_handle))) {
                return false;
            }
            namespace shot = CV::capture::screenshot_hook;
            const auto r = shot::grab_screenshot(
                opt.screenshot_scheme,
                CV::capture::screenshot::capture_scope::for_window(
                    opt.screenshot_window_handle));
            if (!r.ok() || r.value().empty()) return false;
            out = r.value();
            return true;
        }
        if (video_mode) {
            if (video_cap.read(out) && !out.empty()) return true;
            video_cap.set(cv::CAP_PROP_POS_FRAMES, 0);   // 回卷：读到尾从头再放
            if (video_cap.read(out) && !out.empty()) return true;
            // OpenCV MSMF 后端读到尾后 set(POS_FRAMES,0) 返回 1 但重读为空
            //（reread=0），回卷不生效 ⇒ 重新打开视频文件（路径同 open 边界的
            // ACP 转码）实现真循环；重开也失败才走调用方的读帧失败退出分支
            if (video_cap.open(path_utf8_to_acp(opt.video_path)) &&
                video_cap.read(out) && !out.empty()) {
                LOG_INFO("[V3] 视频回卷（重开文件）: {}", opt.video_path);
                return true;
            }
            return false;   // 回卷与重开均失败 ⇒ 调用方按读帧失败退出
        }
        return camera && camera->get_color_image(out) && !out.empty();
    };
    // 显示：视频/截图流帧等比缩放到 1280x720 以内（INTER_AREA 不畸形）后 imshow；
    // 检测框在原图坐标绘制、随帧整体缩放不移位。相机路径原尺寸显示（与改前一致）
    auto show_frame = [&](const cv::Mat& frame) {
        if ((video_mode || screenshot_mode) && frame.cols > 0 && frame.rows > 0) {
            const double fit =
                (std::min)(1.0, (std::min)(1280.0 / frame.cols, 720.0 / frame.rows));
            if (fit < 1.0) {
                cv::Mat scaled;
                cv::resize(frame, scaled, cv::Size(), fit, fit, cv::INTER_AREA);
                cv::imshow(win_name, scaled);
                return;
            }
        }
        cv::imshow(win_name, frame);
    };
    // 播放节拍：视频按自身帧率 waitKey（兼作 ESC 轮询与 cv 窗刷新，与 V1/V2 同一
    // 公式）；截图流无原生 fps，固定 40ms；相机维持原节奏 waitKey(1)
    const int key_delay = screenshot_mode
        ? 40
        : (video_mode
            ? (video_fps > 1.0 ? static_cast<int>(1000.0 / video_fps + 0.5) : 40)
            : 1);

    if (session) {
        // ── CPU 臂：相机实时 = 异步泵（worker 执行，主线程只采集/显示）；有限帧 = 逐帧同步 ──
        // deliver_one：两条分支共用的「一帧交付 → 校验和打印 → 更新最近框表」收口
        auto deliver_one = [&](const v3run::Delivery& d, letterbox_meta meta,
                               int frame_index) {
            ++ctr.delivered;
            ctr.frame_ms.push_back(d.frame_ms);
            if (!d.ok) {
                LOG_WARN("[V3] seq={} 帧执行失败: {}", d.seq, d.error);
                return;
            }
            const bool verbose = !live_display || ctr.delivered <= 3;
            print_checksum(d.seq, d.outputs, d.frame_ms, verbose);
            take_outcome(d.seq, d.outputs, meta, d.frame_ms, frame_index, verbose);
        };
        if (live_display) {
            // ===== 相机实时：推理在 worker 线程，主线程只取相机帧 / 画 / 非阻塞取结果 =====
            // 主线程整段不调用任何 Session 接口（submit 会派发、try_take/wait_take 会
            // 内联执行）⇒ 相机节奏与推理耗时彻底解耦；推理慢时丢「待推理帧」而非阻塞采集。
            V3CpuPipe pipe(*session);
            LOG_INFO("[V3] CPU 臂 异步泵已启动：主线程=采集/显示，worker=submit+wait_take"
                     "（内联节点在 worker 上执行）⇒ 相机刷新不再被推理阻塞");
            int frame_index = 0;
            while (true) {
                // [T13-C] C-1：运行期不可恢复错误已置中止标志 ⇒ 退出循环（不再逐帧重试）
                if (pose_state.aborted.load(std::memory_order_relaxed)) break;
                cv::Mat frame;                 // 本轮取帧（相机帧或视频帧；显示 + letterbox 用）
                if (!fetch_frame(frame)) {
                    if (video_mode) {
                        LOG_ERROR("[V3] 视频读帧失败（回卷后仍为空），退出: {}",
                                  opt.video_path);
                        break;
                    }
                    if (cv::waitKey(30) == 27) break;
                    continue;
                }
                // ① 投递最新待推理帧：只有 letterbox 像素变换（无推理、不阻塞）；
                //    worker 还在跑上一帧时，旧待帧被顶掉（pipe 内计 dropped = 丢最旧）
                V3CpuPipe::FrameIn fin;
                // [T12-A] letterbox 段（相机实时臂）：帧号用本帧即将提交的 frame_index。C9：#if 隔离。
#if MYLIB_V3_E2E_PROFILE
                ::mylib::e2e_profile::scope_timer t_lb_cpu_live(
                    "letterbox", static_cast<std::uint64_t>(frame_index));
#endif
                auto px = letterbox_bgr_to_nchw(frame.data, frame.cols, frame.rows,
                                                in_shape[2], fin.meta);
#if MYLIB_V3_E2E_PROFILE
                t_lb_cpu_live.stop();
#endif
                if (!px.ok()) {
                    LOG_WARN("[V3] letterbox 失败: {}", px.message());
                    continue;
                }
                fin.input = Tensor(in_shape, px.value());
                fin.frame_index = frame_index++;
                pipe.submit(std::move(fin));
                // ② 非阻塞取最新完成结果（结果单槽：只显示最新一帧，与 V1/V2 同口径）
                while (auto fo = pipe.try_take_latest()) {
                    deliver_one(fo->delivery, fo->meta, fo->frame_index);
                }
                // ③ 用当前相机帧 + 最近一次完成结果刷新：显示不等推理，画面永不冻结。
                //    局限（如实说明）：异步 ⇒ 框来自更早若干帧，最大滞后 ≈ 1 帧推理耗时。
                //    若显示层要「同帧叠加」，需 worker 把该帧原图一并回传（每帧多拷贝一张
                //    BGR），本 demo 不做，故此处只保证「画面实时、框可滞后一帧」。
                v3_draw_overlay(frame, last, class_entries, palette);
                show_frame(frame);
                ++ctr.display_loops;
                if (ctr.display_loops % 60 == 0) {
                    // 只读 pipe 自己的计数（不碰 Session 锁）：显示循环零推理依赖
                    ctr.submitted = pipe.submitted();
                    ctr.completed = pipe.completed();
                    ctr.dropped = pipe.dropped();
                    // [日志降噪] 周期统计行收进日志门；循环后的终态统计照打
                    if (DEMO_TRACE_ON())
                        v3_print_pipeline_stats("CPU 实时(异步泵)", kDemoV3CpuInflight, ctr);
                }
                if (cv::waitKey(key_delay) == 27) break;   // ESC 退出
            }
            // 先停泵（丢弃未开始的待帧、把正在跑的那帧做完再 join），再读计数 ⇒ 计数是终态
            pipe.stop();
            const std::uint64_t dropped_pending = pipe.dropped();
            const std::uint64_t dropped_out = pipe.dropped_output();
            const std::uint64_t submit_failed = pipe.submit_failed();
            const std::uint64_t executed = pipe.submitted();
            const std::uint64_t finished = pipe.completed();
            LOG_INFO("[V3 stats] CPU 实时异步泵: 相机帧(显示循环)={} 实际执行提交={} 完成={} "
                     "显示取走={} 待帧被顶掉(丢最旧)={} 结果覆盖丢弃={} 提交失败={}",
                     ctr.display_loops, executed, finished, ctr.delivered,
                     dropped_pending, dropped_out, submit_failed);
        } else {
            // ── 有限帧（--frames N / 图片 / 合成，无相机）：逐帧提交 + 全交付，行为不变 ──
            // 循环体内既有的 live_display 分支在此因此恒假：为让有限帧路径逐行为原样
            // 而保留（不做就地删改，便于与改前逐行对照；真实相机流量走上一分支）。
            std::map<std::uint64_t, letterbox_meta> pending_meta;
            int submitted_count = 0;
            int frame_index = 0;
            auto handle_delivery = [&](v3run::Delivery&& d) {
                letterbox_meta meta = fixed_meta;
                if (auto it = pending_meta.find(d.seq); it != pending_meta.end()) {
                    meta = it->second;
                    pending_meta.erase(it);
                }
                deliver_one(d, meta, static_cast<int>(d.seq) - 1);
            };
            while (true) {
                // [T13-C] C-1：运行期不可恢复错误 ⇒ 退出循环（本次运行随后非零退出）
                if (pose_state.aborted.load(std::memory_order_relaxed)) break;
                cv::Mat frame;                 // 本轮采集帧（相机/视频实时模式有效）
                bool have_frame = false;
                if (live_display) {
                    if (!fetch_frame(frame)) {
                        if (video_mode) {
                            LOG_ERROR("[V3] 视频读帧失败（回卷后仍为空），退出: {}",
                                      opt.video_path);
                            break;
                        }
                        if (cv::waitKey(30) == 27) break;
                        continue;
                    }
                    have_frame = true;
                }
                // latency 模式（在途上限 1）下：非实时路径先把在途帧取完再提交，否则每帧提交都
                // 撞背压（V3R1008）⇒ --frames N 实际只跑 1 帧；实时路径仍「绝不阻塞、丢最新」。
                const bool cpu_slot_free =
                    session->inflight() < static_cast<std::size_t>(kDemoV3CpuInflight);
                const bool do_submit =
                    live_display || (submitted_count < total_frames && cpu_slot_free);
                if (do_submit) {
                    Tensor input;
                    letterbox_meta meta = fixed_meta;
                    if (have_frame) {
                        // [T12-A] letterbox 段（CPU 有限帧臂）：frame_index 在 submit 后才 ++，
                        // 所以这里读到的就是本帧帧号。C9：#if 隔离，语句一字未改。
#if MYLIB_V3_E2E_PROFILE
                        ::mylib::e2e_profile::scope_timer t_lb_cpu_finite(
                            "letterbox", static_cast<std::uint64_t>(frame_index));
#endif
                        auto px = letterbox_bgr_to_nchw(frame.data, frame.cols, frame.rows,
                                                        in_shape[2], meta);
#if MYLIB_V3_E2E_PROFILE
                        t_lb_cpu_finite.stop();
#endif
                        if (!px.ok()) {
                            LOG_WARN("[V3] letterbox 失败: {}", px.message());
                            continue;
                        }
                        input = Tensor(in_shape, px.value());
                    } else {
                        input = fixed_input;
                    }
                    auto sub = session->submit({input});
                    ++frame_index;
                    if (sub.ok()) {
                        pending_meta[sub.value()] = meta;
                        ++ctr.submitted;
                        ++submitted_count;
                    } else {
                        ++ctr.submit_rejected;
                        // 背压：本帧放弃（等价丢最新），显示/采集继续，绝不阻塞
                        if (!live_display) ++submitted_count;
                        if (ctr.submit_rejected <= 3) {
                            LOG_WARN("[V3] 提交被拒（在途满且无可丢 ⇒ 等价丢最新，"
                                     "显示不阻塞）: {}", sub.message());
                        }
                    }
                } else if (session->inflight() > 0) {
                    // 已提交满额：有界等待一个完成帧（不空转、不阻塞显示）
                    if (auto d = session->wait_take(std::chrono::milliseconds(50))) {
                        handle_delivery(std::move(*d));
                    }
                    if (submitted_count >= total_frames && session->inflight() == 0) break;
                    continue;
                }

                while (auto d = session->try_take()) handle_delivery(std::move(*d));

                if (live_display) {
                    // 每轮都刷新：当前采集帧 + 最近一次完成的框（画面永不因等待推理而冻结）
                    v3_draw_overlay(frame, last, class_entries, palette);
                    show_frame(frame);
                    ++ctr.display_loops;
                    if (ctr.display_loops % 60 == 0) {
                        const auto live = session->stats();
                        ctr.completed = live.frames_completed;
                        ctr.dropped = live.frames_dropped;
                        // [日志降噪] 周期统计行收进日志门；循环后的终态统计照打
                        if (DEMO_TRACE_ON())
                            v3_print_pipeline_stats("CPU 实时", kDemoV3CpuInflight, ctr);
                    }
                    if (cv::waitKey(key_delay) == 27) break;   // ESC 退出
                } else if (submitted_count >= total_frames && session->inflight() == 0) {
                    break;
                }
            }
        }   // ← 有限帧（逐帧同步）分支结束；相机实时走上面的 V3CpuPipe 异步泵
        const auto ss = session->stats();
        ctr.submitted = ss.frames_submitted;
        ctr.completed = ss.frames_completed;
        ctr.delivered = ss.frames_delivered;
        ctr.dropped = ss.frames_dropped;
        LOG_INFO("[V3 stats] CPU 臂 交付策略: policy={} max_inflight={} failed={}",
                 ss.delivery_policy, ss.max_inflight, ss.frames_failed);
        v3_print_pipeline_stats("CPU", kDemoV3CpuInflight, ctr);
        if (!live_display && ctr.dropped > 0) {
            // latest 策略：完成序不等于提交序 ⇒ 固定帧数模式下更早完成的帧可能被丢弃。
            // 合成输入各帧逐字节相同 ⇒ 任一交付帧的校验和都等于帧 0 基线（台账可对照）。
            LOG_INFO("[V3] 注: latest 策略丢弃了 {} 帧（完成序≠提交序）；合成输入各帧逐字节"
                     "相同 ⇒ 交付帧校验和即帧 0 基线 0x{:016x}", ctr.dropped,
                     kDemoV3BaselineChecksum);
        }
        v3_print_session_stats(plan, ss);
    } else if (gpu_session) {
        // ── GPU 臂：队列在途=3（丢最旧）+ 工作线程串行执行（执行 inflight=1）──
        LOG_INFO("[V3] GPU 臂：队列在途={}，执行串行（inflight=1），显示不阻塞",
                 kDemoV3Inflight);
        V3GpuPipe pipe(*gpu_session, static_cast<std::size_t>(kDemoV3Inflight));
        int submitted_count = 0;
        int frame_index = 0;
        std::uint64_t next_seq = 1;
        while (true) {
            // [T13-C] C-1：运行期不可恢复错误 ⇒ 退出循环（本次运行随后非零退出）
            if (pose_state.aborted.load(std::memory_order_relaxed)) break;
            cv::Mat frame;
            bool have_frame = false;
            if (live_display) {
                if (!fetch_frame(frame)) {
                    if (video_mode) {
                        LOG_ERROR("[V3] 视频读帧失败（回卷后仍为空），退出: {}",
                                  opt.video_path);
                        break;
                    }
                    if (cv::waitKey(30) == 27) break;
                    continue;
                }
                have_frame = true;
            }
            const bool do_submit = live_display || (submitted_count < total_frames);
            if (do_submit) {
                V3GpuPipe::FrameIn fin;
                fin.meta = fixed_meta;
                if (have_frame) {
                    // [T12-A] letterbox 段（GPU 臂）：frame_index 在 fin.frame_index =
                    // frame_index++ 之前读，故与本帧一致。C9：#if 隔离，语句一字未改。
#if MYLIB_V3_E2E_PROFILE
                    ::mylib::e2e_profile::scope_timer t_lb_gpu(
                        "letterbox", static_cast<std::uint64_t>(frame_index));
#endif
                    auto px = letterbox_bgr_to_nchw(frame.data, frame.cols, frame.rows,
                                                    in_shape[2], fin.meta);
#if MYLIB_V3_E2E_PROFILE
                    t_lb_gpu.stop();
#endif
                    if (!px.ok()) {
                        LOG_WARN("[V3] letterbox 失败: {}", px.message());
                        continue;
                    }
                    fin.input = Tensor(in_shape, px.value());
                } else {
                    fin.input = fixed_input;
                }
                fin.seq = next_seq++;
                fin.frame_index = frame_index++;
                if (pipe.submit(std::move(fin))) {
                    ++ctr.submitted;
                    ++submitted_count;
                } else {
                    ++ctr.submit_rejected;
                    if (!live_display) ++submitted_count;
                    if (ctr.submit_rejected <= 3) {
                        LOG_WARN("[V3 GPU] 队列在途满且全在执行中 ⇒ 丢本帧（等价丢最新）");
                    }
                }
            }
            while (auto fo = pipe.try_take()) {
                ++ctr.delivered;
                ctr.frame_ms.push_back(fo->frame_ms);
                if (!fo->ok) {
                    LOG_WARN("[V3 GPU] seq={} 帧执行失败: {}", fo->seq, fo->error);
                    continue;
                }
                const bool verbose = !live_display || ctr.delivered <= 3;
                gpu_fb_total += static_cast<std::uint64_t>(
                    v3_print_gpu_frame_report(fo->frame_index, opt.mixed_precision,
                                              *gpu_session, fo->report, fo->frame_ms));
                print_checksum(fo->seq, fo->report.outputs, fo->frame_ms, verbose);
                take_outcome(fo->seq, fo->report.outputs, fo->meta, fo->frame_ms,
                             fo->frame_index, verbose);
            }
            if (live_display) {
                v3_draw_overlay(frame, last, class_entries, palette);
                show_frame(frame);
                ++ctr.display_loops;
                if (ctr.display_loops % 60 == 0) {
                    ctr.completed = pipe.completed();
                    ctr.dropped = pipe.dropped();
                    // [日志降噪] 周期统计行收进日志门；循环后的终态统计照打
                    if (DEMO_TRACE_ON())
                        v3_print_pipeline_stats("GPU 实时", kDemoV3Inflight, ctr);
                }
                if (cv::waitKey(key_delay) == 27) break;
            } else if (submitted_count >= total_frames && pipe.idle()) {
                break;
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        }
        pipe.stop();
        ctr.completed = pipe.completed();
        ctr.dropped = pipe.dropped();
        // rejected 由 pipe 计数（submit 返回 false 的每一次，与循环内联自增同源，取其一避免重复计）
        ctr.submit_rejected = pipe.rejected();
        LOG_INFO("[V3 stats] GPU 臂 队列: submitted={} completed={} dropped(丢最旧)={} "
                 "rejected(丢最新)={} 执行 inflight=1（GpuExecSession 单帧执行器）",
                 pipe.submitted(), pipe.completed(), pipe.dropped(), pipe.rejected());
        v3_print_pipeline_stats("GPU", kDemoV3Inflight, ctr);
        v3_print_gpu_totals(*gpu_session);
        // [日志降噪] 逐帧回退明细已收进 DEMO_TRACE；退出给累计值（0 也照打，自证无回退）
        LOG_INFO("[V3 GPU] 回退汇总: 累计回退节点 {} 次（逐帧明细随日志门开合）",
                 gpu_fb_total);
    }

    if (live_display) cv::destroyWindow(win_name);
    // ── [T13-C] C-1：运行期不可恢复错误 ⇒ 中止本次运行（非零退出）──────────────
    // 原因已在上游打过唯一一行 ERROR；这里只补一行「中止」说明，绝不重复原错误。
    if (pose_state.aborted.load(std::memory_order_relaxed)) {
        LOG_INFO("[V3] 本次运行已中止（运行期不可恢复错误；原因见上一条 ERROR）⇒ 退出码非零");
        MYLIB_E2E_CLOSE();
        return false;
    }
    // ── [日志降噪] 结尾总结：覆盖被 DEMO_TRACE 收起的逐帧信息 ──
    if (ck_frames > 0) {
        if (ck_base_checked > 0) {
            LOG_INFO("[V3] 校验和汇总: 样本={} 最近=0x{:016x} 与台账基线一致={}/{}"
                     "（ONNX office / 合成输入口径；逐帧校验和行随日志门开合）",
                     ck_frames, ck_last, ck_base_match, ck_base_checked);
        } else {
            LOG_INFO("[V3] 校验和汇总: 样本={} 最近=0x{:016x}"
                     "（本次口径不与台账基线比对；逐帧校验和行随日志门开合）",
                     ck_frames, ck_last);
        }
    }
    if (g_det_only_scope.valid) {
        LOG_INFO("[V3 det-only] 汇总: 交付帧={} 有检出帧={} 总检出={}（口径: nc={} "
                 "anchors={} 尺度数={} conf>{:.2f} iou>{:.2f} class_agnostic={}；"
                 "逐帧口径行与逐条候选随日志门开合）",
                 ctr.delivered, det_frames_with, det_total, g_det_only_scope.nc,
                 g_det_only_scope.anchors, g_det_only_scope.scales,
                 g_det_only_scope.conf, g_det_only_scope.iou,
                 g_det_only_scope.class_agnostic ? "true" : "false");
    }
    if (g_multitask_scope.frames > 0) {
        LOG_INFO("[V3 multitask] 汇总: 帧={} n_records 累计={} n_vetoed 累计={} "
                 "n_crop_records 累计={}（逐帧结构化候选行随日志门开合）",
                 g_multitask_scope.frames, g_multitask_scope.records,
                 g_multitask_scope.vetoed, g_multitask_scope.crop_records);
    }
    LOG_INFO("[V3] 入口口径: {}（{}）", run_multitask ? "multitask（plan 推导）" : entry_label,
             entry_note);
    LOG_INFO("[V3] ===== V3 分支运行结束（本次运行实况，不参与对拍） =====");
    // [T12-A] 计时收尾：刷盘 + 分段汇总打到 stderr（关闭态空展开；漏走此路径时
    // 由 recorder 的 atexit 兜底，已记录的原始行不会丢）。
    MYLIB_E2E_CLOSE();
    return true;
}


// ── 编译预算取值（定义放在文件末尾：不改动上文任何行号，避免手册 file:line 锚点位移）──
// 用户 2026-11-21 裁定：budget 不只是 plan_hash 口径——derive_bitmap() 里
// blocks = min(ceil(cost/kGrain), budget)（src/AI/neural_network/v3/compile/exec_plan.cpp:156-158、
// clamp 1..64 见 :127-131），故 budget 同时是单节点列块并行上限；固定 4 把 conv 压到 4 路。
// 取值链：thread::get_pool().core_threads()（本机 init 缺省 = default_core_threads() = 32）
//        → std::thread::hardware_concurrency() → 4，再 clamp 到 1..64（与 clamp_budget 一致）。
int v3_demo_thread_budget() {
    int b = 0;
    auto& pool = ::runtime::get_pool();
    if (pool.is_initialized() && pool.core_threads() > 0) {
        b = static_cast<int>(pool.core_threads());
    }
    if (b <= 0) {
        const unsigned hc = std::thread::hardware_concurrency();
        if (hc > 0) b = static_cast<int>(hc);
    }
    if (b <= 0) b = 4;    // 兜底
    if (b < 1) b = 1;     // 与 compile 的 clamp_budget 同区间 1..64
    if (b > 64) b = 64;
    return b;
}

} // namespace app
