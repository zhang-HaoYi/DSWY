// examples/model/run/inference_v1v2.cpp
// V1/V2 推理路径：DemoAsyncLayer 在途层统一适配、退出观测面（C12 要求完整保留）、
// 相机采集推理循环。

#include "run/inference_v1v2.h"

#include "app_config.h"
#include "run/run_common.h"
#include "run/visual_style.h"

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
// 配置回退：单 onnx 重建 NetworkConfig（库内公共入口，替代此前写在 demo 里的内联逻辑）
#include "AI/neural_network/versioning/onnx/onnx_network_config.h"
#include "AI/neural_network/versioning/onnx/ultralytics_recognizer.h"
#include "AI/neural_network/data/letterbox.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/compute_device.h"
#include "rhi/force_register_all.h"
#include "CV/camera/camera_base.h"
#include "CV/camera/realsense_camera.h"
#include "CV/camera/rgb_camera.h"
#include "CV/camera/stereo_camera.h"
// 实时截图流：统一入口走 hook 聚合库（六 scheme 覆盖工厂）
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

// [T11] V3 命名空间别名（只在本文件使用；不引入 using namespace，避免与 v1/v2
// 的 Detection/PostProcessConfig 等同名类型冲突）。
namespace v3c = AI::neural_network::v3::compile;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;
namespace v3ns = AI::neural_network::v3;
namespace v3run = AI::neural_network::v3::run;
namespace v3pp = AI::neural_network::v3::run::processors;
namespace v1rt = AI::neural_network::runtime;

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

// ==================== V1/V2 在途层统一适配（T7） ====================
//
// 为什么需要它：推理循环（采集 → 提交 → 取回 → 绘制）对两条在途语义是同构的，
// 把差异收敛在这个薄适配层里，循环体中 V1 的既有语句（submit_frame /
// try_take_result / stop / stats）得以逐字保留，V2 分支只出现在本类内部与
// 引擎构造处（diff 对缺省路径为纯增量）。
//
// 在途语义（读 async_inference_engine.h 与 async_parallel_engine.h 后的结论）：
// - V1 = AsyncInferenceEngine：单 worker 串行 predict、输入队列深度 2（队满丢最旧）、
//   结果单槽最新覆盖、取回侧带运动补偿（Options::motion_compensation）。
// - V2 = AsyncParallelEngine：缺省 3 帧在途、保序交付（按 seq 单调，乱序完成
//   不乱序交付）、满队列丢最旧；[T4] 取回侧改用其非保序取最新出口 try_take_latest
//   （只改「交付谁」，准入/派发/统计与保序通道本身零改动）。
//   [T3] 两侧同形：V2 也有 submit_frame(bgr,w,h,frame_id) 裸帧入口（返回被丢弃
//   帧数，语义同 V1），letterbox 同样在执行侧做（AsyncParallelEngine 的专用帧线程内、
//   predict 之前，与 V1 worker 内同一 letterbox_bgr_to_nchw，数值一致）。故本类提交路径
//   是两个引擎的相同调用，提交线程零像素变换；被丢弃的帧不再白做 4.9MB 级变换。
//   画布边长由引擎从 postprocess_config 推导（demo 移交前已写入 kInputSize）。
//   没有运动补偿 ⇒ 由 run_inference 启动日志明示不生效（不静默）。
//   取回侧一次排干、保留最新一帧，对齐 V1「单槽最新覆盖」的显示语义；
//   [T4] 排干走 try_take_latest（非保序取最新）：直接交付在途表中 seq 最大且已完成
//   的帧，前序慢帧不再压住显示端的感知延迟（保序出口 try_take_result 对库内其它调用方
//   语义完全不变，见 async_parallel_engine.h 的两出口说明与手册 §10）。
//
// 滚动性能统计口径：单帧「提交 → 取回」的墙钟耗时，含解码（库内 predict =
// 前向 + 解码，与 InferenceResult.elapsed_ms 的解码口径一致，也与本文件既有打印
// 的预测耗时口径一致）；V1 另含入队等待与 worker 内 letterbox，V2 另含入队等待与
// 执行侧（专用帧线程）letterbox——[T3] 后两者对称，即整条异步管线的感知延迟，
// 正是相机场景下横向对比 V1/V2 的指标。窗口打印：每 kPerfPrintFrames 帧或每
// kPerfPrintSeconds 秒（先到者）一行。
class DemoAsyncLayer {
public:
    // 字段名与 AsyncInferenceEngine::Stats 对齐（循环末尾既有打印逐字可用）；
    // V2 按语义映射：dropped（满队列丢最旧）→ dropped_input，dropped_output 同名
    struct Stats {
        uint64_t submitted = 0;
        uint64_t accepted = 0;
        uint64_t dropped_input = 0;
        uint64_t completed = 0;
        uint64_t dropped_output = 0;
    };

    // 循环体消费面（result 必有；frame_id 用于提交时间戳配对出单帧耗时）
    struct Result {
        InferenceResult result;
        uint64_t frame_id = 0;
    };

    /// [T1 修复轮 · M2/P1-1] demo 侧累计的在途帧数（Little 检查的 L）。
    /// 无样本时 samples=0、mean=0、peak=0（绝不臆造分母）。
    struct InflightSummary {
        uint64_t samples = 0;   ///< 采样次数（每轮「提交+取回」之后采样一次）
        double mean = 0.0;      ///< 平均在途帧数（L 的实测值）
        size_t peak = 0;        ///< 在途帧数峰值
    };

    // 按 rev 装配其中一条在途层（另一条不构造：空接管会打"引擎为空"告警且白起线程）
    DemoAsyncLayer(InferRev rev,
                   std::unique_ptr<InferenceEngine> v1,
                   std::unique_ptr<IInferenceEngine> v2,
                   AsyncInferenceEngine::Options v1_opts)
        : rev_(rev) {
        if (rev_ == InferRev::V2) {
            if (v2) {
                // [T1] 观测面：AsyncParallelEngine 不暴露内部引擎（只接管所有权），而
                // ParallelInferenceEngine::stats() 是「闸门是否咬住」的唯一量尺。故在移交
                // 所有权前记下裸指针，静态下转型即可（无需 RTTI，也不重构工厂）。
                //
                // [T1 修复轮 · P2-2] 依赖锚点（改工厂前必读）：
                //   本转型的正确性完全依赖 src/AI/neural_network/inference/inference_factory.cpp:31
                //   （create_inference_engine 的 case InferRev::V2 ⇒
                //    return std::make_unique<ParallelInferenceEngine>()），
                //   以及 :20 的返回类型 std::unique_ptr<IInferenceEngine>。
                //   ⇒ T2/T3（或任何后续任务）一旦改动该工厂的返回类型 / 给 V2 加包装层 /
                //     改 case V2 的具体类型，必须同步检查并修改本行；否则 static_cast
                //     在类型不符时是未定义行为，且不会给出任何编译期或运行期告警。
                //   （不引入 RTTI 动态转型：/GR 未开启，且属越界重构。）
                // 生命周期：v2_ 持有唯一所有权且在本层析构时才释放，退出打印在其之前。
                v2_engine_ = static_cast<ParallelInferenceEngine*>(v2.get());
                // V2：所有权移交 AsyncParallelEngine（在途上限用其缺省 Options.max_inflight=3）
                v2_ = std::make_unique<AsyncParallelEngine>(std::move(v2));
            } else {
                LOG_ERROR("DemoAsyncLayer: V2 引擎为空（上游 create_inference_engine 已判空），"
                          "在途层未装配");
            }
        } else {
            if (v1) {
                // V1（缺省）：与改前完全同一对象、同一选项（队列深度/运动补偿/GL 切绑）
                v1_ = std::make_unique<AsyncInferenceEngine>(std::move(v1), v1_opts);
            } else {
                LOG_ERROR("DemoAsyncLayer: V1 引擎为空，在途层未装配");
            }
        }
    }

    ~DemoAsyncLayer() = default;   // 两层析构各自 stop+join（与改前语义一致）

    DemoAsyncLayer(const DemoAsyncLayer&) = delete;
    DemoAsyncLayer& operator=(const DemoAsyncLayer&) = delete;

    /// 提交一帧裸 BGR（循环体改前原句的落点；V1/V2 共用同一签名）
    size_t submit_frame(const uint8_t* bgr, int width, int height) {
        if (!v1_ && !v2_) return 0;
        const uint64_t id = next_frame_id_++;
        const auto tp = std::chrono::steady_clock::now();
        {
            std::lock_guard lk(submit_m_);
            submit_tp_[id] = tp;
            // 上限保护：永不到达的帧（队满被丢/结果槽覆盖）不会无限累积
            while (submit_tp_.size() > kSubmitLogCap) submit_tp_.erase(submit_tp_.begin());
        }
        if (v2_) {
            // [T3] V2 补了与 V1 同形的裸帧入口 ⇒ 提交线程不再做 letterbox，
            // 只做像素入队（与 :710 的 V1 分支同一调用形态）；letterbox 移到
            // AsyncParallelEngine 的执行侧（专用帧线程内、predict 之前），故被
            // 「满队列丢最旧」丢弃的帧不再白做 4.9MB 级像素变换。
            // 画布边长口径不变：引擎内从 postprocess_config 推导，而 demo 在移交所有权
            // 前已 engine->set_postprocess_config(pcfg)（:1466），其中 pcfg.input_h/w
            // 由 fill_postprocess_from_config 写成 kInputSize（:245-246）⇒ 与循环内
            // compute_letterbox_meta(..., kInputSize) 仍是同一常量、单一事实源。
            return v2_->submit_frame(bgr, width, height, id);
        }
        return v1_->submit_frame(bgr, width, height, id);
    }

    /// 取回一帧结果（循环体改前原句的落点）
    std::optional<Result> try_take_result() {
        if (v2_) {
            // [T4] V2 改走「取最新」出口：先排干保序通道已释放的结果，再反复取
            // 「seq 最大且已完成」的帧——不再等前序慢帧。demo 本就只显示最新一帧
            // （对齐 V1 单槽最新覆盖），保序队头的排队等待不该进入显示端的感知延迟：
            // 改前在途 3 时，一帧慢会把已完成的后帧一起压住 ⇒「最新一帧」的
            // submit→take 跳到慢帧量级（P1-2）。
            //
            // [T1] 计数口径不变：本函数取走的每一帧都各 note_take_ 一次 ⇒ 窗口帧数 =
            // 交付帧数；被「只显示最新一帧」跳过的中途帧同样计入吞吐分子。
            // 显示帧按 seq 最大判定（保序出口给的 seq 更小，不能用「最后一次取到的」）。
            // 保序出口 try_take_result 本身零改动：bench 与既有调用方语义完全不变。
            std::optional<Result> latest;
            uint64_t latest_seq = 0;
            auto accept = [&](AsyncParallelEngine::AsyncResult&& p) {
                Result r{std::move(p.result), p.frame_id};
                const uint64_t seq = p.seq;
                note_take_(r);
                if (!latest || seq > latest_seq) {
                    latest_seq = seq;
                    latest = std::move(r);
                }
            };
            // ① 保序通道已按序释放的结果（顺序与改前逐字一致）
            while (true) {
                auto p = v2_->try_take_result();
                if (!p) break;
                accept(std::move(*p));
            }
            // ② [T4] 取最新：在途表里 seq 最大且已完成的帧，直到没有可直接交付的帧
            while (true) {
                auto p = v2_->try_take_latest();
                if (!p) break;
                accept(std::move(*p));
            }
            return latest;
        }
        if (!v1_) return std::nullopt;
        auto p = v1_->try_take_result();
        if (!p) return std::nullopt;
        Result r{std::move(p->result), p->frame_id};
        note_take_(r);
        return r;
    }

    /// 统计快照（字段名与改前的 AsyncInferenceEngine::Stats 对齐，既有退出打印逐字可用）
    Stats stats() const {
        if (v2_) {
            auto st = v2_->stats();
            return Stats{st.submitted, st.accepted, st.dropped,
                         st.completed, st.dropped_output};
        }
        if (!v1_) return Stats{};
        auto st = v1_->stats();
        return Stats{st.submitted, st.accepted, st.dropped_input,
                     st.completed, st.dropped_output};
    }

    /// [T1 修复轮 · M2/P1-1] 采样一次「瞬时在途帧数」。
    ///
    /// 为什么必须在 demo 侧做：V1 压根不提供任何在途聚合量
    /// （AsyncInferenceEngine::Stats，async_inference_engine.cpp:393-404 连在途字段都没有）；
    /// V2 的 Stats.in_flight（async_parallel_engine.h:105）虽是「已 accepted、未交付」的
    /// 瞬时值，但它已把 pending / 执行中 / 已完成待保序三类都算进去，正是 L 所需；
    /// 唯一缺口是不含刚进 delivery_、尚未被调用方取走的帧
    /// （async_parallel_engine.cpp:419-421 把完成帧移出 in_flight_ 再入队交付）——
    /// 而采样点固定在排干之后，该残差 ≤1，可不计。
    /// ⇒ V1 按「已进入 − 已离开」在 demo 侧自行推算；V2 直接读 in_flight。库层零改动。
    ///
    /// 口径（两臂各自用能精确表达的等价式，语义同为「系统内在途」）：
    ///   · V1：resident = accepted − taken_total_ − dropped_input − dropped_output
    ///       引擎无在途字段。V1 的 dropped_input 必然是先 accepted 后被队满丢最旧的帧
    ///       （async_inference_engine.cpp:272-283：先 pop_front 计 dropped，再 push 新帧
    ///       计 accepted）⇒ 必须减去，否则丢弃帧被永久算作在途（实测 submitted=119 /
    ///       dropped_in=104 时虚高可达 100 帧）。dropped_output 同理（结果槽被覆盖）。
    ///       展开即「输入队列长度 + 结果槽占用 + worker 正在 predict 的至多 1 帧」
    ///       （该帧已出队、未落结果槽：async_inference_engine.cpp:182-183 出队，:246 才计
    ///       completed ⇒ 若不补记，本式会少算 1 帧），与直觉一致。
    ///   · V2：resident = in_flight
    ///       [T1 二次修复轮] 旧式 in_flight + (completed − taken_total_ − dropped_output)
    ///       结构性重复计数，已删除。推导（对照 async_parallel_engine.cpp）：
    ///       ① release_locked_ :404-405 要求该 seq 恰为 next_deliver_seq_ 且 st==done，
    ///          否则 break ⇒ 前序慢帧挡住时，已完成帧以 st=done 留在 in_flight_ 里；
    ///       ② in_flight_ 的语义本身已把这类帧算作在途（准入判据 :183 用的就是 in_flight_.size()）；
    ///       ③ 展开 completed = |delivery_| + delivered + dropped_output + |S|
    ///          （S = 卡在 in_flight_ 的 done 帧）⇒ 旧式 = |in_flight_| + |delivery_| + |S|，
    ///          S 被算两次。量化：3 帧在飞、seq0 慢、seq1/2 已完成卡住 ⇒ 采样 5、真实 3，
    ///          高估 67%；
    ///       ④ 且 demo 每轮都 while 排干（run_yolov8.cpp:737-748，采样点紧随其后
    ///          :1614）⇒ 旧式的 in_delivery 项实际测到的基本全是 S，该项几乎全是虚高量。
    ///       现有 stats 里没有字段能排除 S，做不到就别保留该项。
    ///       口径注：采样固定在 try_take_result 排干之后（run_yolov8.cpp:737-748 → :1614），
    ///       delivery_ 残差 ≤1 可不计；in_flight_ 含 pending / 执行中 / 已完成待保序三类，
    ///       正是 Little 定律 L 所需。
    ///   · V1 的各分量是不同原子/锁域的独立读取，允许瞬时错位 ⇒ 结果钳到 0；
    ///     V2 只读一次 stats()（同一 mutex_ 下的单快照）⇒ 无跨域错位，直接用 in_flight。
    /// 采样点 = 推理循环每轮迭代一次（提交与取回都做完之后），故该均值是「按迭代次数」
    /// 的时间均值；相机帧率稳定时与按时间均值等价。
    void sample_inflight() {
        uint64_t resident = 0;
        if (v2_) {
            // [T1 二次修复轮] 只取 in_flight：它已含 pending / 执行中 / 已完成待保序三类
            // （async_parallel_engine.cpp:402-405 的保序 break 让 done 帧留在 in_flight_）。
            // 旧式的 (completed − taken_total_ − dropped_output) 把已完成卡住的帧再算一遍
            // ⇒ 结构性重复计数，已按审查结论删除（推导见上方口径说明）。现 Stats 无字段
            // 能排除这些帧，故不做该拆分。
            const auto st = v2_->stats();
            resident = static_cast<uint64_t>(st.in_flight);
        } else if (v1_) {
            const auto st = v1_->stats();
            const uint64_t gone = taken_total_ + st.dropped_input + st.dropped_output;
            resident = (st.accepted > gone) ? (st.accepted - gone) : 0;
        } else {
            return;   // 两条在途层都没装配：不采样，summary 保持 samples=0
        }
        ++inflight_samples_;
        inflight_sum_ += static_cast<double>(resident);
        if (resident > inflight_peak_) inflight_peak_ = resident;
    }

    /// [T1 修复轮 · M2/P1-1] 在途帧数汇总（退出打印用；未采样时 samples=0/mean=0/peak=0）
    InflightSummary inflight_summary() const {
        InflightSummary s;
        s.samples = inflight_samples_;
        s.mean = (inflight_samples_ > 0)
            ? inflight_sum_ / static_cast<double>(inflight_samples_) : 0.0;
        s.peak = inflight_peak_;
        return s;
    }

    /// [日志降噪] 退出期全程性能汇总（V2 退出块调用；V1 不调，输出保持原样）。
    /// 覆盖被 DEMO_TRACE 收起的滚动窗口三行：吞吐（同一 fps 公式
    /// (N-1)/(t_last-t_first)）、单帧前向与感知延迟的 mean/p50/p95（与窗口行同一记账、
    /// 同一真实配对样本口径）。N<2 或墙钟为 0 时 fps 给「样本不足」，空表分位给 0，
    /// 绝不产生 inf/NaN。
    void print_run_summary() const {
        const double wall_s = (run_taken_ > 0)
            ? std::chrono::duration<double>(run_last_ - run_begin_).count() : 0.0;
        const bool rate_ok = (run_taken_ >= 2) && (wall_s > 0.0);
        const double fps = rate_ok
            ? static_cast<double>(run_taken_ - 1) / wall_s : 0.0;
        char fps_buf[48];
        if (rate_ok) std::snprintf(fps_buf, sizeof(fps_buf), "%.1f 帧/s", fps);
        else         std::snprintf(fps_buf, sizeof(fps_buf), "%s", "样本不足（N<2）");
        LOG_INFO("性能汇总 [{}]: 交付 {} 帧 / 取回墙钟 {:.3f} s = {}"
                 "（fps=(N-1)/(t_last-t_first)） | 单帧前向: mean {:.2f} ms | p50 {:.2f} | "
                 "p95 {:.2f} | 样本 {} | 感知延迟: mean {:.2f} ms | p50 {:.2f} | p95 {:.2f} | "
                 "样本 {}",
                 infer_rev_name(rev_), run_taken_, wall_s, fps_buf,
                 mean_of(run_fwd_ms_), percentile(run_fwd_ms_, 0.50),
                 percentile(run_fwd_ms_, 0.95), run_fwd_ms_.size(),
                 mean_of(run_lat_ms_), percentile(run_lat_ms_, 0.50),
                 percentile(run_lat_ms_, 0.95), run_lat_ms_.size());
    }

    /// 停止在途层（幂等；循环退出与析构都会走）
    void stop() {
        if (v1_) v1_->stop();
        if (v2_) v2_->stop();
    }

    /// V2 在途上限（启动日志用；V1 返回 0）
    size_t max_inflight() const { return v2_ ? v2_->max_inflight() : 0; }

    /// V2 附加统计（仅 V2 有值；V1 返回 nullopt ⇒ 退出打印保持改前原样）
    std::optional<AsyncParallelEngine::Stats> v2_stats() const {
        if (!v2_) return std::nullopt;
        return v2_->stats();
    }

    /// [T1] V2 引擎裸指针（仅 V2 非空）。AsyncParallelEngine 不暴露被接管的引擎，
    /// 故构造时记下（所有权仍在 v2_ 手中，本指针只用于退出前读 stats()）。
    const ParallelInferenceEngine* v2_engine() const { return v2_engine_; }

private:
    /// 均值/分位（q ∈ [0,1]；空表返回 0.0，绝不产生 inf/NaN）
    static double percentile(const std::vector<double>& samples, double q) {
        if (samples.empty()) return 0.0;
        std::vector<double> v = samples;
        std::sort(v.begin(), v.end());
        const double pos = q * static_cast<double>(v.size() - 1);
        const size_t lo = static_cast<size_t>(pos);
        const size_t hi = (lo + 1 < v.size()) ? lo + 1 : lo;
        const double frac = pos - static_cast<double>(lo);
        return v[lo] * (1.0 - frac) + v[hi] * frac;
    }

    static double mean_of(const std::vector<double>& samples) {
        if (samples.empty()) return 0.0;
        double sum = 0.0;
        for (double x : samples) sum += x;
        return sum / static_cast<double>(samples.size());
    }

    // 单帧「提交→取回」记账 + 滚动窗口打印。
    //
    // [T1] 指标口径（三行分立，互不混用）：
    //   ① 吞吐     = 交付帧数 / 取回墙钟秒。分子 = 本窗口实际取走的帧数（V2 排干
    //                时中途被「只显示最新一帧」丢掉的帧也各自计数，见 try_take_result），
    //                分母 = 首末取回时刻之差（跨 N−1 个取回间隔）⇒ 旧的 N/win_s 与
    //                只记「显示刷新次数」的系统性偏差同时消除。
    //   ② 单帧前向 = InferenceResult::elapsed_ms（引擎内 predict 计时，不含入队等待），
    //                均值 + p50/p95。
    //   ③ 感知延迟 = submit→take 墙钟（含入队等待 + letterbox + 前向 + 解码），
    //                均值 + p50/p95。
    // 旧实现把「等效 FPS = 窗口帧数 / 窗口墙钟」与「平均提交→取回耗时」混在一行，
    // 且窗口只跨 N−1 个间隔 ⇒ 高估 N/(N−1)（3 帧窗口高估 50%），与 Little 定律矛盾。
    void note_take_(const Result& r) {
        const auto now = std::chrono::steady_clock::now();
        double lat_ms = -1.0;   // <0 = 没有配对到提交时间戳（不计入延迟样本）
        {
            std::lock_guard lk(submit_m_);
            auto it = submit_tp_.find(r.frame_id);
            if (it != submit_tp_.end()) {
                lat_ms = std::chrono::duration<double, std::milli>(now - it->second).count();
                submit_tp_.erase(it);
            }
        }
        if (win_frames_ == 0) win_begin_ = now;   // 窗口起点 = 本窗口第一帧取回
        ++win_frames_;
        ++taken_total_;                            // [T1修复轮 M2] 已离开流水线的取回累计
        // [日志降噪] 全程累计（窗口行收进 DEMO_TRACE 后，退出总结的数据源）
        if (run_taken_ == 0) run_begin_ = now;
        run_last_ = now;
        ++run_taken_;
        // 「最新」沿用改前语义：未配对到提交时间戳的帧按 0 计（V1 数值因此位级不变）
        win_last_ms_ = (lat_ms >= 0.0) ? lat_ms : 0.0;
        if (lat_ms >= 0.0) {
            win_sum_ms_ += lat_ms;             // 未配对帧贡献 0，与改前累加口径一致
            win_lat_ms_.push_back(lat_ms);     // 分位只用真实配对样本
            run_lat_ms_.push_back(lat_ms);     // [日志降噪] 全程感知延迟样本（同口径）
        }
        // 前向耗时：引擎 elapsed_ms（>0 才算有效样本；失败帧通常为 0，不污染分位）
        const double fwd_ms = static_cast<double>(r.result.elapsed_ms);
        if (std::isfinite(fwd_ms) && fwd_ms > 0.0) {
            win_fwd_ms_.push_back(fwd_ms);
            run_fwd_ms_.push_back(fwd_ms);   // [日志降噪] 全程前向样本（同口径）
        }

        const double win_s =
            std::chrono::duration<double>(now - win_begin_).count();
        if (win_frames_ < kPerfPrintFrames && win_s < kPerfPrintSeconds) return;

        const size_t lat_n = win_lat_ms_.size();
        // 改前口径：均值 = 窗口累加 / 窗口帧数（未配对帧贡献 0）。V1 行沿用它，
        // 保证除 fps 外每个数值位级不变。V2 三行另给「只用真实配对样本」的均值。
        const double avg_ms =
            win_sum_ms_ / static_cast<double>(win_frames_);
        const double avg_lat_ms = lat_n > 0
            ? win_sum_ms_ / static_cast<double>(lat_n) : 0.0;
        // ① 吞吐：fps = (N−1) / (t_last − t_first)。win_begin_ 是本窗口第一帧取回
        //    时刻，now 是最后一帧取回时刻 ⇒ win_s 正是「首末取回之间的 N−1 个间隔」，
        //    分子分母同源 ⇒ 旧的 N/win_s（多算了一个间隔）的 N/(N−1) 系统性高估消除。
        //    N<2 时没有「N−1 个间隔」（t_last==t_first，分母为 0）⇒ 不产生任何比率，
        //    明确标注「样本不足」，保证永远不会算出 inf/NaN。
        const bool rate_ok = (win_frames_ >= 2) && (win_s > 0.0);
        const double fps = rate_ok
            ? static_cast<double>(win_frames_ - 1) / win_s : 0.0;
        char fps_buf[32];
        if (rate_ok) std::snprintf(fps_buf, sizeof(fps_buf), "%.1f", fps);
        else         std::snprintf(fps_buf, sizeof(fps_buf), "%s", "样本不足");

        if (rev_ == InferRev::V2) {
            // 三行分立（V2 分支；V1 保持改前单行，不新增行）。
            // [日志降噪] V2 三行收进 DEMO_TRACE（每 60 帧/1 秒一组的滚动泛洪源）；
            // 全程数字由退出期 print_run_summary 一行总结覆盖。
            if (rate_ok) {
                DEMO_TRACE("性能 [{}] 窗口吞吐: 交付 {} 帧（延迟配对 {} 帧） / 取回墙钟 {:.3f} s "
                         "= {:.2f} 帧/s（fps=(N-1)/(t_last-t_first)）",
                         infer_rev_name(rev_), win_frames_, lat_n, win_s, fps);
            } else {
                DEMO_TRACE("性能 [{}] 窗口吞吐: 交付 {} 帧（延迟配对 {} 帧） / 取回墙钟 {:.3f} s "
                         "= 样本不足（N<2，无 N-1 个间隔可算）",
                         infer_rev_name(rev_), win_frames_, lat_n, win_s);
            }
            DEMO_TRACE("性能 [{}] 单帧前向: 均值 {:.2f} ms | p50 {:.2f} ms | p95 {:.2f} ms | "
                     "样本 {}（引擎 elapsed_ms，不含入队等待）",
                     infer_rev_name(rev_), mean_of(win_fwd_ms_),
                     percentile(win_fwd_ms_, 0.50), percentile(win_fwd_ms_, 0.95),
                     win_fwd_ms_.size());
            DEMO_TRACE("性能 [{}] 感知延迟: 均值 {:.2f} ms | p50 {:.2f} ms | p95 {:.2f} ms | "
                     "样本 {}（submit→take，含入队等待+letterbox+前向+解码）",
                     infer_rev_name(rev_), avg_lat_ms, percentile(win_lat_ms_, 0.50),
                     percentile(win_lat_ms_, 0.95), lat_n);
        } else {
            // V1（缺省分支）：与改前同一行、同一字段顺序、同一行数；两处口径按 T1 修：
            // fps 改用 (N−1)/(t_last−t_first)（上面的 fps_buf，正常窗口与旧值只差
            // N/(N−1) 这一项），N<2 时该字段显示「样本不足」而不是 inf/NaN。
            LOG_INFO("性能 [{}] 窗口 {} 帧 | 平均 {:.2f} ms | 最新 {:.2f} ms | 等效 {} FPS",
                     infer_rev_name(rev_), win_frames_, avg_ms, win_last_ms_, fps_buf);
        }
        win_frames_ = 0;
        win_sum_ms_ = 0.0;
        win_last_ms_ = 0.0;
        win_begin_ = now;
        win_lat_ms_.clear();
        win_fwd_ms_.clear();
    }

    static constexpr size_t kPerfPrintFrames = 60;     // 每 60 帧滚动打印一次
    static constexpr double kPerfPrintSeconds = 1.0;   // 或每 1 秒（先到者）
    static constexpr size_t kSubmitLogCap = 1024;      // 提交时间戳日志上限

    InferRev rev_;
    std::unique_ptr<AsyncInferenceEngine> v1_;   // V1（缺省）在途层
    std::unique_ptr<AsyncParallelEngine> v2_;    // V2 在途层
    // [T1] 被 AsyncParallelEngine 接管的 V2 引擎（只读观测用；所有权在 v2_ 手里）
    const ParallelInferenceEngine* v2_engine_ = nullptr;

    // 提交时间戳（frame_id → 提交时刻）。submit_frame/try_take_result 只在推理循环
    // 主线程调用（单线程访问），锁仅作防御性保护。
    mutable std::mutex submit_m_;
    std::map<uint64_t, std::chrono::steady_clock::time_point> submit_tp_;
    uint64_t next_frame_id_ = 0;

    // 滚动性能窗口
    size_t win_frames_ = 0;
    double win_sum_ms_ = 0.0;
    double win_last_ms_ = 0.0;
    std::chrono::steady_clock::time_point win_begin_{};
    std::vector<double> win_lat_ms_;   // 本窗口 submit→take 样本（感知延迟分位）
    std::vector<double> win_fwd_ms_;   // 本窗口 elapsed_ms 样本（单帧前向分位）

    // [T1 修复轮 · M2/P1-1] 在途帧数累计（Little 检查的 L 分母）。
    // 累计量不随窗口清零——Little 关系是整段运行的关系，不是窗口关系。
    uint64_t taken_total_ = 0;        // 已取回（已离开流水线）的帧数累计
    uint64_t inflight_samples_ = 0;   // sample_inflight() 调用次数
    double inflight_sum_ = 0.0;       // 在途帧数累加（均值 = sum / samples）
    size_t inflight_peak_ = 0;        // 在途帧数峰值

    // [日志降噪] 全程性能累计（滚动窗口行已收进 DEMO_TRACE；退出期 print_run_summary
    // 用它给出全程总结——吞吐/前向/感知延迟，即被收起的窗口行信息的结尾覆盖）。
    // 与窗口累计相互独立：窗口每轮清零，全程不清零。
    std::vector<double> run_lat_ms_;   // 全程 submit→take 样本（真实配对才入表）
    std::vector<double> run_fwd_ms_;   // 全程 elapsed_ms 样本（>0 才入表）
    std::chrono::steady_clock::time_point run_begin_{};   // 首次取回时刻
    std::chrono::steady_clock::time_point run_last_{};    // 末次取回时刻
    uint64_t run_taken_ = 0;           // 全程取回帧数（与 taken_total_ 同步递增）
};

// ==================== 推理运行 ====================

// [T1] 退出前观测面（C5）：把「闸门是否咬住」的量尺完整打印出来。
//
// 两个分支都进入本函数（父会话裁定：T1 质量门「仅新增 exit 统计行」是对 V1 唯一
// 被显式授权的新增形态），但两个来源的归属必须分清，绝不用 0 冒充未测值：
//   · ParallelInferenceEngine::stats() 是 V2 专有：V1 路径根本不构造该引擎 ⇒
//     V1 只打一行明确的「未启用」，不存在帧级/节点级/守卫/退化的假 0 值。
//   · core::get_intraop_sched_stats() 是核心层全局快照，V1/V2 共用同一套算子与
//     同一个决策器 ⇒ 两分支都照实打印。V1 下 hint<=1（DAG 不声明 num_subtasks）触发
//     决策器零开销面（intraop_scheduler.cpp:891 的 note_intraop_decision 入口
//     if (d.hint <= 1) return;），decisions 通常为 0——那是实测真值，不是缺失，
//     注释里写明如何读它。
//
// 字段名与类型全部按库头文件真实结构打印（parallel_inference_engine.h:109-136、
// intraop_scheduler.h:253-330），不臆造字段：
//   · intraop_sched_stats 有 load_effective 聚合字段（T2 起补齐：
//     load_effective_mean / load_effective_peak / load_effective_samples，
//     intraop_scheduler.h:312-314），故照实打印结构体真实字段，不再复算快照值。
//     （T1 时的注释称「没有该字段、复算一份快照」——那句已随 T2 补字段而作废，
//     下面 :1181-1183 的实际打印与之一致：直接读 st.load_effective_*。）
static void print_exit_observability(const ParallelInferenceEngine* v2_engine,
                                     InferRev rev) {
    using namespace AI::neural_network::core;

    if (v2_engine) {
        const auto s = v2_engine->stats();
        LOG_INFO("V2 引擎退出统计（ParallelInferenceEngine::stats）: 帧级 frames={} failed={} "
                 "peak_concurrent_frames={} max_concurrent_frames={}",
                 s.frames, s.frames_failed, s.peak_concurrent_frames,
                 s.max_concurrent_frames);
        LOG_INFO("V2 引擎退出统计: 节点级 node_executions={} interop_node_tasks={} "
                 "inline_node_executions={} peak_nodes_in_flight={} gpu_handoffs={}",
                 s.node_executions, s.interop_node_tasks, s.inline_node_executions,
                 s.peak_nodes_in_flight, s.gpu_handoffs);
        LOG_INFO("V2 引擎退出统计（退化面）: guard_contentions={} interop_degraded_frames={} "
                 "intraop_degraded_nodes={} serial_frames={}",
                 s.guard_contentions, s.interop_degraded_frames,
                 s.intraop_degraded_nodes, s.serial_frames);
        LOG_INFO("V2 引擎退出统计（并行宽度）: intraop_subtasks={} max_inflight_hint={}",
                 s.intraop_subtasks, s.max_inflight_hint);
    } else {
        // V1：不打印任何 ParallelInferenceEngine 字段（该引擎未被构造，无实测值）。
        // 明确说不存在，避免读者把「缺行」误读成「全部为 0 的健康状态」。
        LOG_INFO("V2 引擎统计（ParallelInferenceEngine::stats）: 未启用"
                 "（本次走 {} 路径，未构造 ParallelInferenceEngine；"
                 "peak_concurrent_frames/guard_contentions/interop_degraded_frames/"
                 "intraop_degraded_nodes/serial_frames/intraop_subtasks 全部无实测值，"
                 "故不打印 0 冒充）", infer_rev_name(rev));
    }

    // ── 以下为核心层决策器快照：V1/V2 共用，两分支都照实打印 ──
    const auto st = get_intraop_sched_stats();
    LOG_INFO("intraop 决策器: decisions={} parallel_calls={} rejected_calls={} "
             "rejected_degraded={} peak_blocks={} peak_width_budget={}",
             st.decisions, st.parallel_calls, st.rejected_calls,
             st.rejected_degraded, st.peak_blocks, st.peak_width_budget);

    // reject_reason[] 全分布：逐原因单独一行（不只打总数），下标 = intraop_reject，
    // 名称取自库的 intraop_reject_name（intraop_scheduler.cpp:515-529）。
    constexpr size_t kRejectKinds = static_cast<size_t>(intraop_reject::kinds);
    for (size_t i = 0; i < kRejectKinds; ++i) {
        LOG_INFO("intraop reject_reason[{}] {} = {}", i,
                 intraop_reject_name(static_cast<intraop_reject>(i)),
                 st.reject_reason[i]);
    }

    // speedup_mean[] 按 op-kind 分别打印（下标 = intraop_op_kind：conv2d/pooling/concat）
    static const char* const kKindName[] = {"conv2d", "pooling", "concat"};
    constexpr size_t kKindKinds = static_cast<size_t>(intraop_op_kind::kinds);
    for (size_t i = 0; i < kKindKinds; ++i) {
        LOG_INFO("intraop speedup_mean[{}] {} = {:.3f}",
                 i, (i < (sizeof(kKindName) / sizeof(kKindName[0])) ? kKindName[i] : "?"),
                 st.speedup_mean[i]);
    }

    // ── A3 归属辨清：拒绝原因 × 算子种类的矩阵（仅 V2 分支新增）──────────────
    // 为什么只在 V2 打印：V1 的 DAG 不声明 num_subtasks ⇒ V1 下这三行结构性恒 0
    // （hint<=1 在 note_intraop_decision 入口就返回，不进任何计数）。把它加进 V1
    // 分支只会多三行恒 0 的噪声，且违反「V1 输出保持原样」⇒ 故按 V2 分支收口。
    //
    // 读法（每一行都可自证无漏记）：
    //   · decisions_by_kind 行：Σ = decisions（按种类拆分决策次数，答「每帧 N 次由谁贡献」）；
    //   · 矩阵行：Σ_k by_kind[r][k] == reject_reason[r]（同一处代码同一条件累加）。
    // 这两条恒等式是本轮归因裁决的数据基础，故打印时直接把行和与 reject_reason 并排，
    // 便于肉眼比对（右侧括号内为 reject_reason[r] 原值）。
    if (v2_engine) {
        std::string decide_split;
        for (size_t i = 0; i < kKindKinds; ++i) {
            if (!decide_split.empty()) decide_split += " ";
            decide_split += std::string(
                (i < (sizeof(kKindName) / sizeof(kKindName[0])) ? kKindName[i] : "?"));
            decide_split += "=" + std::to_string(st.decisions_by_kind[i]);
        }
        LOG_INFO("intraop 决策归属 by_kind: {}（各行和 = decisions={}）",
                 decide_split, st.decisions);
        for (size_t i = 0; i < kRejectKinds; ++i) {
            if (st.reject_reason[i] == 0) continue;
            uint64_t row_sum = 0;
            std::string cells;
            for (size_t k = 0; k < kKindKinds; ++k) {
                row_sum += st.reject_reason_by_kind[i][k];
                if (!cells.empty()) cells += " ";
                cells += std::string(
                    (k < (sizeof(kKindName) / sizeof(kKindName[0])) ? kKindName[k] : "?"));
                cells += "=" + std::to_string(st.reject_reason_by_kind[i][k]);
            }
            LOG_INFO("intraop reject_by_kind[{}] {}: {}（行和={}，reject_reason[{}]={}，"
                     "一致={}）",
                     i, intraop_reject_name(static_cast<intraop_reject>(i)), cells,
                     row_sum, i, st.reject_reason[i],
                     (row_sum == st.reject_reason[i]) ? "是" : "否（漏记！）");
        }
    }
    // 读 load_mean 之前必读：它是末 kWindowSize(8) 次决策的滑窗尾值，不是稳态均值。
    //   定长窗 kWindowSize=8（intraop_scheduler.cpp:44），每次决策 push 一条 load_instant
    //   样本（:437 经 note_locked），get_intraop_sched_stats 取该窗算术均值。
    //   即：它只描述「最近 8 次算子内决策时看到的在途负载」，且样本不足 8 条时是更短的均值。
    //   T2/T6 若把「load_effective 均值 ≥2」当作 C6 判据，必须使用逐次决策值的分布，
    //   不能拿这一行反推——否则会得出「预算没咬住」的反向结论。
    //   该口径已内联标注在本行（load_mean 后缀），避免只读行不读注释的误读。
    LOG_INFO("intraop 滑窗: speedup_samples={} unit_samples={} overhead_ns={:.1f} "
             "overhead_samples={} load_mean={:.3f}"
             "（末 kWindowSize=8 次决策的滑窗尾值，非稳态均值，intraop_scheduler.cpp:44/:437）"
             " load_instant={}（打印时刻 current_load() 快照） load_samples={}",
             st.speedup_samples, st.unit_samples, st.overhead_ns,
             st.overhead_samples, st.load_mean, st.load_instant, st.load_samples);
    // load_effective：T2 起结构体已有聚合字段（load_effective_mean / _peak /
    // _samples，intraop_scheduler.h:312-314），故照实打印，不再声明「不可得」。
    //   · 该字段来自独立滑窗（刻意不与 load 窗混用，见 intraop_scheduler.cpp 的
    //     sched_state::load_effective 注释）：只收「③ 负载段真的执行过」的决策，
    //     hint_off / grain / in_pool_task / env_off / pool_uninit 等早期拒绝档不入样，
    //     否则结构性 0 会把均值拉成无意义值。
    //   · 与本行的 load_mean 同一性质：它也是末 kWindowSize(8) 次此类决策的滑窗尾值，
    //     不是稳态均值。T6 判 C6 时不要用它的均值，而要用下面的峰值与
    //     peak_inflight_blocks ≤ 池线程数 这条真判据。
    LOG_INFO("intraop load_effective: 均值={:.3f}（末 kWindowSize=8 次「执行过负载段」的决策"
             "滑窗尾值，非稳态）峰值={:.3f} 样本={}（独立滑窗，不收早期拒绝档）",
             st.load_effective_mean, st.load_effective_peak, st.load_effective_samples);
    // T2 超订防线的真判据：在飞块数峰值 vs 硬门 cap（池线程数 − 1）。
    //   与 peak_blocks 的区别：后者只是单次决策给出的块数（只能证明「被 hint 截断」），
    //   本行才是多帧叠加后的总在飞块数（决策前预留 + 执行期补差额共同维护）。
    //   C6 判据 = peak_inflight_blocks ≤ cap（= 池线程数 − 1，本机 31）；超了就是超订。
    //   不要用「≤ 池线程数(32)」当判据：决策器的硬门 cap 是 threads−1，峰值结构性
    //     ≤ 31 < 32 ⇒ 用 32 作分母这个指示器永不报警（bench 侧同类缺陷见 P1-2）。
    {
        // [T11] 显式全局限定：本文件新增的 v3 前端依赖使
        // AI::neural_network::runtime 可见，配合既有 using namespace
        // AI::neural_network 后裸写 runtime:: 会 C2872 不明确。
        auto& pool = ::runtime::get_pool();
        const int pool_threads =
            pool.is_initialized() ? static_cast<int>(pool.core_threads()) : 0;
        const int cap_inflight = (pool_threads > 0) ? (pool_threads - 1) : 0;
        const bool oversubscribed =
            (cap_inflight > 0) && (st.peak_inflight_blocks > static_cast<uint64_t>(cap_inflight));
        LOG_INFO("intraop 在飞块数: 峰值={} 池线程数={} cap(硬门上限={}（池线程数−1）) 是否超订={}"
                 "（C6 判据：峰值 ≤ cap）",
                 st.peak_inflight_blocks, pool_threads, cap_inflight,
                 oversubscribed ? "是（超订！）" : "否");
        // 非结构性的真实并发证据：帧级并发峰值 × 单次决策块数峰值 = 无闸门时的乘性需求。
        // 小计（≤ 池线程数）说明真实负载未超订；这在 bench 侧同列打印（P1-2）。
        const unsigned long long demand =
            static_cast<unsigned long long>(st.peak_blocks) *
            static_cast<unsigned long long>(v2_engine ? v2_engine->stats().peak_concurrent_frames
                                                      : 0);
        LOG_INFO("intraop 真实并发需求: 帧级并发峰值×块数峰值={}（池线程数={}；仅 V2 有帧并发，"
                 ">池线程数才说明闸门挡住了真实超订）",
                 demand, pool_threads);
        // 按在途上下文分档的负载峰值：回答「负载是否真的随在途帧数上升」。
        // 0 档 = 无帧上下文（V1 worker / 打印线程）；1/2/3+ 档 = V2 在途帧数。
        // 本档（进程累计）在多档同进程运行时会被其它档污染；bench 侧已在 intraop 档
        //   开头 reset（P2-1），demo 是单次运行，不受影响。
        static const char* const kBucketName[4] = {
            "无帧上下文(V1/打印线程)", "在途1帧", "在途2帧", "在途3+帧"};
        for (size_t i = 0; i < 4; ++i) {
            LOG_INFO("intraop load 峰值[{} {}]: {:.3f}（样本={}）", i, kBucketName[i],
                     st.load_peak_by_inflight[i], st.load_samples_by_inflight[i]);
        }
    }
    LOG_INFO("intraop 最近一次决策: last_reject={} last_blocks={} last_work_units={} "
             "last_serial_ns={:.1f} last_save_ns={:.1f}",
             intraop_reject_name(st.last_reject), st.last_blocks, st.last_work_units,
             st.last_serial_ns, st.last_save_ns);
}

void run_inference(RunAppConfig& app_cfg) {
    if (app_cfg.model_name.empty()) {
        LOG_ERROR("未设置模型！请在参数配置中选择模型。");
        return;
    }

    // [T7] 启动即打印所选推理版本（明确 V1/V2 字样；选择来自「配置参数→推理引擎」菜单，缺省 V1）
    LOG_INFO("推理版本 (InferRev): {}（{}）", infer_rev_name(app_cfg.infer_rev),
             app_cfg.infer_rev == InferRev::V2
                 ? "V2 并行流水线（ParallelInferenceEngine + AsyncParallelEngine 在途层）"
                 : "V1 串行定锚（缺省，InferenceEngine + AsyncInferenceEngine 在途层）");
    // [T7] V2 × OpenGL：库侧口径为不支持（RHI-GL 上下文线程亲和；工厂层 GL→V1 退化
    // 接线 T6 未实施）⇒ 显式拒绝启动，不静默降级为 V1、也不带病运行
    if (app_cfg.infer_rev == InferRev::V2 &&
        app_cfg.gpu_backend == GpuBackendType::OpenGL) {
        LOG_ERROR("V2 引擎不支持 RHI-OpenGL 后端（上下文线程亲和；GL→V1 退化接线未实施）："
                  "请在参数配置中改选 CPU / RHI-DX12，或改用 V1 引擎");
        return;
    }

    // 注册内置算子/解码器（必须在解析配置之前）
    ensure_built_in_registered();

    // 官方直出 ONNX 的融合形态临时文件（RAII：本函数任何出口都会清理；未用到时是空对象）
    TempFusedOnnx fused_tmp;

    ModelManager mgr;

    // 1. 读取 <name>_config.json（训练侧落盘的 resolved NetworkConfig）；
    //    缺失时回退：从 ONNX 内嵌 metadata 键 mylib_config 经 ConfigParser::parse_json
    //    重建（A 方案加载回退）；两者皆无才报错（旧 onnx 零破坏——回退只在缺 json 时走）
    const std::string cfg_path = mgr.get_model_dir(app_cfg.model_name).string()
        + "/" + app_cfg.model_name + "_config.json";
    NetworkConfig net_config;
    bool have_config = false;
    // 非空 ⇒ 本次跑的是"官方直出 ONNX"，权重用 T3 识别器还原后落盘的库内融合形态文件
    //（官方图没有 op_{i}_param_{p} initializer，不能直接 engine->load 官方文件）
    std::string recognized_fused;
    if (std::filesystem::exists(cfg_path)) {
        auto cfg_result = ConfigParser::parse_network(cfg_path);
        if (!cfg_result.ok()) {
            LOG_ERROR("解析网络配置失败: {} ({})", cfg_path, cfg_result.message());
            return;
        }
        net_config = cfg_result.value();
        have_config = true;
        // operator_fusion 已由 ConfigParser 的 json_to_config 分支直接解析
        // （训练侧序列化恒写出该键，缺省 true 保持旧配置兼容），无需再手工覆盖：
        // 保证 build_dag 融合行为与训练构建 DAG 时一致，算子数与 ONNX 导出对齐
        LOG_INFO("网络配置已读取: {} (operator_fusion={})", cfg_path,
                 net_config.operator_fusion ? "true" : "false");
    }

    // ONNX 权重路径（resolve_model_file: _best > 无后缀 > _final）——
    // 配置缺失的回退路径需先拿到 onnx 才能读 metadata，故提前解析；此处只查不报错
    auto model_file = mgr.resolve_model_file(app_cfg.model_name, "onnx");

    if (!have_config) {
        LOG_WARN("该模型无结构配置文件，尝试从 ONNX 内嵌 mylib_config 重建: {}", cfg_path);
        if (!model_file.ok()) {
            LOG_ERROR("该模型无结构配置，且未找到 ONNX 权重可供回退: {}（{}）",
                      cfg_path, model_file.message());
            return;
        }
        // 库内公共入口（versioning/onnx/onnx_network_config.h）：读盘 → metadata
        // mylib_config → ConfigParser::parse_json。重建逻辑已下沉，demo 不再内联实现。
        auto rebuilt = versioning::onnx::load_network_config_from_onnx(
            model_file.value().string());
        if (rebuilt.ok()) {
            net_config = std::move(rebuilt.value());
            have_config = true;
            LOG_INFO("已从 ONNX 内嵌 mylib_config 重建网络配置 (operator_fusion={})",
                     net_config.operator_fusion ? "true" : "false");
        } else {
            LOG_ERROR("从 ONNX 重建网络配置失败: {}", rebuilt.message());
        }
        if (!have_config) {
            // 官方直出（ultralytics）模型：既无外部 _config.json，也无内嵌 mylib_config。
            // 走 T3 识别器（versioning/onnx/ultralytics_recognizer）把标准算子图还原成
            // 内部融合 DAG + 权重；官方图没有库内 initializer 命名，故把识别结果落成
            // 「库内融合形态」临时文件，再复用 engine->load 的既有校验路径。
            LOG_WARN("该模型不是库内导出（无 mylib_config），尝试用 T3 识别器还原官方标准图: {}",
                     model_file.value().string());
            versioning::onnx::recognizer_report rec_report;
            auto rec = versioning::onnx::load_ultralytics_onnx(
                model_file.value().string(), &rec_report);
            if (rec.ok()) {
                net_config = rec.value().config;
                std::string fused_path;
                std::string tmp_err;
                // 临时目录不可用时明确报错并走失败出口：不把空/无效路径交给写盘
                if (!fused_tmp.create(app_cfg.model_name, fused_path, tmp_err)) {
                    LOG_ERROR("T3 识别结果的库内融合形态无处落盘: {}", tmp_err);
                    return;
                }
                auto save_res = versioning::onnx::save_recognized_onnx(
                    rec.value(), fused_path);
                if (save_res.ok()) {
                    have_config = true;
                    recognized_fused = fused_path;
                    LOG_INFO("T3 识别成功：内部算子 {} 个、{} 类、reg_max={}、branch_depth={}；"
                             "库内融合形态已写出 {}",
                             rec.value().config.operators.size(),
                             rec.value().detect.num_classes, rec.value().detect.reg_max,
                             rec.value().detect.branch_depth, recognized_fused);
                } else {
                    LOG_ERROR("T3 识别结果的库内融合形态写出失败: {}", save_res.message());
                    have_config = false;
                }
            } else {
                LOG_ERROR("T3 识别器无法还原该 ONNX（状态={}）: {}", 
                          versioning::onnx::recognizer_status_name(rec_report.status),
                          rec.message());
                for (const auto& u : rec_report.unrecognized) {
                    LOG_ERROR("  未识别节点: {} ({}) — {}", u.name, u.op_type, u.reason);
                }
            }
        }
        if (!have_config) {
            LOG_ERROR("该模型无结构配置，无法还原算子拓扑：既无 {}，ONNX 也无可用 "
                      "mylib_config，且 T3 识别器不支持该图；请重新训练导出或改用支持的"
                      "yolov8 检测 ONNX", cfg_path);
            return;
        }
    }

    // 2. 构建推理引擎（unique_ptr：配置完成后移交 AsyncInferenceEngine）
    //    [T7] rev 只经引擎初始化参数传入（方案 C2）：V1（缺省）=改前原句直接构造
    //    InferenceEngine（串行定锚，行为不变）；V2 = 显式 create_inference_engine
    //    (InferRev::V2) ⇒ ParallelInferenceEngine。不写 NetworkConfig、不写配置文件、
    //    无 CMake 宏、无环境变量开关；未知取值 → 明确报错退出（对齐工厂既有语义，
    //    工厂本身对未知 rev 也打错误并返回空，不静默降级）。
    std::unique_ptr<InferenceEngine> engine_v1;   // V1 实体（V1 在途层要具体类型）
    std::unique_ptr<IInferenceEngine> engine_v2;  // V2 实体（工厂产物）
    IInferenceEngine* engine = nullptr;           // 共同操作面（build_dag/load/set_* 与改前同签名）
    switch (app_cfg.infer_rev) {
        case InferRev::V1:
            engine_v1 = std::make_unique<InferenceEngine>();   // 改前原句（仅变量改名）
            engine = engine_v1.get();
            break;
        case InferRev::V2:
            engine_v2 = create_inference_engine(InferRev::V2);  // 显式 V2（工厂缺省才是 V1）
            if (!engine_v2) {
                LOG_ERROR("创建 V2 推理引擎失败：create_inference_engine(InferRev::V2) "
                          "返回空（工厂对未知/不可用 rev 打错误并返回空，不静默降级）");
                return;
            }
            engine = engine_v2.get();
            LOG_INFO("V2 推理引擎构造成功：ParallelInferenceEngine"
                     "（supports_concurrent_predict=true，requires_dedicated_driver_thread=true）");
            break;
        default:
            LOG_ERROR("未知推理版本 rev={}（仅支持 V1/V2），拒绝启动（不静默降级）",
                      static_cast<int>(app_cfg.infer_rev));
            return;
    }
    auto build_res = engine->build_dag(net_config);
    if (!build_res.ok()) {
        LOG_ERROR("构建 DAG 推理引擎失败: {}", build_res.message());
        return;
    }

    // 3. 加载权重（resolve_model_file: _best > 无后缀 > _final）
    //    官方直出模型由 T3 识别器还原并落成库内融合形态（recognized_fused）后再加载
    if (!model_file.ok()) {
        LOG_ERROR("未找到模型权重文件: {}", model_file.message());
        return;
    }
    const std::string weights_path =
        recognized_fused.empty() ? model_file.value().string() : recognized_fused;
    auto load_res = engine->load(weights_path);
    if (!load_res.ok()) {
        LOG_ERROR("加载模型权重失败: {} ({})", weights_path, load_res.message());
        return;
    }
    LOG_INFO("模型加载成功: {} (权重: {})", app_cfg.model_name, weights_path);

    // 4. 推理态 + 计算设备（GPU 初始化失败回退 CPU）
    engine->set_training(false);
    if (app_cfg.gpu_backend != GpuBackendType::None) {
        rhi::backend_type backend = (app_cfg.gpu_backend == GpuBackendType::DirectX12)
            ? rhi::backend_type::directx12
            : rhi::backend_type::opengl;
        auto& ctx = compute::compute_context::instance();
        if (!ctx.available()) {
            rhi::force_register_all();
            if (!ctx.initialize(backend)) {
                LOG_WARN("GPU 后端初始化失败: {}，回退到 CPU", ctx.last_error());
                app_cfg.gpu_backend = GpuBackendType::None;
            } else {
                LOG_INFO("GPU 后端初始化成功: {}", device_to_string(app_cfg.gpu_backend));
            }
        }
    }
    engine->set_device(app_cfg.gpu_backend == GpuBackendType::None
        ? compute::compute_device::CPU : compute::compute_device::RHI);

    // 4.5 混合精度（fp16 存储）：RAII scope 包住整个推理会话（含异步 worker 预测，
    //     单例标志跨线程可见）；CPU 设备 no-op（库层仅 GPU 路径消费 active_dtype）。
    const bool mp_on = app_cfg.mixed_precision
        && app_cfg.gpu_backend != GpuBackendType::None;
    if (app_cfg.mixed_precision && !mp_on) {
        LOG_WARN("当前计算设备为 CPU，混合精度 no-op（库层仅 GPU 路径生效）");
    }
    compute::precision_scope mp_scope(mp_on);
    LOG_INFO("推理混合精度: {}", mp_on ? "开启 (fp16 存储)" : "关闭 (fp32)");

    // 5. 加载类别条目（T3：类名 + 保护标记/槽位/kpt_shape；旧纯类名文件仍解析为纯条目）
    // 标签只在 class_id 落在条目范围时用类名，越界回退 cls<id>（与旧显示语义一致）。
    ClassEntries class_entries;
    auto cls_res = mgr.load_class_entries(app_cfg.model_name);
    if (cls_res.ok()) {
        class_entries = std::move(cls_res.value());
        LOG_INFO("类别条目加载成功: {} 类", class_entries.entries.size());
    } else {
        LOG_WARN("类别条目加载失败: {}（将回退显示 cls<id>）", cls_res.message());
    }
    const std::vector<std::string> class_names = class_entries.names();

    // 6. 后处理配置（手动填充，不依赖运行时 router，见 fill_postprocess_from_config 注释）
    PostProcessConfig pcfg;
    pcfg.decoder = "yolov8_decode";
    pcfg.conf_threshold = app_cfg.conf_threshold;
    pcfg.iou_threshold = app_cfg.iou_threshold;
    pcfg.max_detections = 300;
    fill_postprocess_from_config(pcfg, net_config);
    fill_feature_map_sizes(pcfg, net_config);
    if (pcfg.num_classes <= 0 || pcfg.feat_h_list.empty()) {
        LOG_ERROR("detect_head 元数据不完整（num_classes={} feat_scales={}），"
                  "无法配置检测解码器", pcfg.num_classes, pcfg.feat_h_list.size());
        return;
    }
    // 6.1 显示调色板：按类条目数一次派生（条目为空/缺失时用 detect_head 类别数兜底）；
    // 框色与标签底色共用同一颜色，类 id 越界由 class_color_at 兜底（不再固定绿）。
    const DisplayPalette palette = make_display_palette(
        class_entries.entries.size(),
        pcfg.num_classes > 0 ? static_cast<std::size_t>(pcfg.num_classes) : std::size_t{0});
    engine->set_postprocess_config(pcfg);

    // 6.5 异步推理引擎：单 worker 串行 predict + 有界输入队列（深度 2，
    //     队满丢最旧），采集/绘制与推理重叠（letterbox 移入 worker）；
    //     引擎所有权移交
    //    [T7] 两条在途语义由 DemoAsyncLayer 承载（循环体调用面与改前逐字相同）：
    //     - V1（缺省）：内部仍构造 AsyncInferenceEngine（上列选项原样生效，路径不变）；
    //     - V2：AsyncParallelEngine（缺省 3 帧在途、保序交付、满队列丢最旧；[T3] 起
    //       同样有裸帧入口 submit_frame，letterbox 在执行侧做 ⇒ 与 V1 同形；无运动补偿
    //       ——见 DemoAsyncLayer 类注释）。
    AsyncInferenceEngine::Options async_opts;
    async_opts.input_queue_depth = 2;
    async_opts.motion_compensation = app_cfg.motion_compensation;
    DemoAsyncLayer async_engine(app_cfg.infer_rev, std::move(engine_v1),
                                std::move(engine_v2), async_opts);

    // 7. 打开输入源：三源互斥统一经 validate_mutex 校验，再按 input_source 分派
    //（视频 > 截图流 > 相机），与 UI/CLI 同口径
    {
        const auto mutex = validate_mutex(app_cfg);
        if (!mutex.ok()) {
            LOG_ERROR("输入源互斥校验失败: {}", mutex.message());
            return;
        }
    }
    std::unique_ptr<CV::CameraBase> camera;
    // 深度来源：双目与 RealSense 都挂到这里，框内深度后处理只认这一个指针，
    // 不按相机类型分支（两种相机的深度都是 CV_32FC1 公制米，无效像素 0.0f）
    CV::CameraBase* depth_ptr = nullptr;
    cv::VideoCapture video_cap;
    const ModelInputSource source = input_source(app_cfg);
    const bool video_mode = source == ModelInputSource::video;
    const bool screenshot_mode = source == ModelInputSource::screenshot;
    double video_fps = 0.0;
    if (video_mode) {
        // C13 视频输入源：打开视频文件循环播放，相机不打开（互斥的运行期落地）。
        // 路径边界：内部通道统一 UTF-8，MSMF 后端按 CP_ACP 解窄路径 ⇒ 先转 ACP
        if (!video_cap.open(path_utf8_to_acp(app_cfg.video_path))) {
            LOG_ERROR("视频打开失败: {}", app_cfg.video_path);
            return;
        }
        video_fps = video_cap.get(cv::CAP_PROP_FPS);
        LOG_INFO("视频输入源: {}（帧率 {:.2f}，循环播放，ESC 退出）",
                 app_cfg.video_path, video_fps > 0.0 ? video_fps : 25.0);
    } else if (screenshot_mode) {
        if (app_cfg.screenshot_window_handle == nullptr ||
            !IsWindow(reinterpret_cast<HWND>(app_cfg.screenshot_window_handle))) {
            LOG_ERROR("截图流目标窗口句柄无效（窗口已关闭或未选择）: {}",
                      app_cfg.screenshot_window_title);
            return;
        }
        LOG_INFO("实时截图流输入源: scheme={} 窗口={}（ESC 退出）",
                 screenshot_scheme_name(app_cfg.screenshot_scheme),
                 app_cfg.screenshot_window_title);
    } else if (app_cfg.camera_kind == CameraKind::Stereo) {
        auto stereo = std::make_unique<CV::StereoCamera>();
        if (!stereo->init(app_cfg.camera_index, CV::StereoCamera::stereo_layout::automatic,
                          cv::Size(640, 480), 30)) {
            LOG_ERROR("双目相机初始化失败: 索引 {}", app_cfg.camera_index);
            return;
        }
        depth_ptr = stereo.get();
        camera = std::move(stereo);
    } else if (app_cfg.camera_kind == CameraKind::Depth) {
        auto realsense = std::make_unique<CV::RealSenseCamera>();
        // 索引口径来自 enumerate_realsense_devices（枚举顺序），不是 OpenCV 的
        // 相机索引；相机位置配置项在这里被当作枚举序号解释。
        const auto devices = CV::enumerate_realsense_devices();
        if (devices.empty()) {
            LOG_ERROR("未探测到 RealSense 设备（索引 {}），请检查 USB 连接与驱动",
                      app_cfg.camera_index);
            return;
        }
        int realsense_index = app_cfg.camera_index;
        if (realsense_index < 0 || realsense_index >= static_cast<int>(devices.size())) {
            LOG_WARN("RealSense 设备索引 {} 越界（共 {} 台），改用索引 0",
                     app_cfg.camera_index, devices.size());
            realsense_index = 0;
        }
        LOG_INFO("RealSense 设备: 共 {} 台，使用索引 {}（序列号 {}）",
                 devices.size(), realsense_index, devices[realsense_index]);
        if (!realsense->init(realsense_index, 30)) {
            LOG_ERROR("RealSense 相机初始化失败: 索引 {}（序列号 {}）",
                      realsense_index, devices[realsense_index]);
            return;
        }
        LOG_INFO("RealSense 深度单位: 米（无效像素 0.0f），深度比例 {:.6f}",
                 realsense->depth_scale());
        depth_ptr = realsense.get();
        camera = std::move(realsense);
    } else {
        auto rgb = std::make_unique<CV::RgbCamera>();
        if (!rgb->init(app_cfg.camera_index, 30)) {
            LOG_ERROR("RGB 相机初始化失败: 索引 {}", app_cfg.camera_index);
            return;
        }
        camera = std::move(rgb);
    }

    // 8. 推理循环（异步流水线 · 最新框表模式 · 裸帧提交 + 运动补偿）：
    //    主线程 采集 → submit_frame（裸 BGR 像素拷贝入队，letterbox 在 worker 内
    //    完成，主线程零像素变换）→ 取最新结果覆盖 last_detections；
    //    worker 串行 letterbox+predict（独占引擎）→ 结果槽（单槽最新覆盖）。
    //    绘制：每迭代在当前帧上画 last_detections（固定分辨率下 letterbox meta
    //    纯算术推导每帧相同，归一化框可直接用当前 meta 映射）——不做帧配对。
    //    运动补偿（可选，默认开）：取结果侧按检测框速度×实测延迟线性外推框位置，
    //    抵消推理管线感知滞后；开关关时位级同旧行为。
    //    语义：成功空结果立刻清框（诚实）；失败结果保留上一份框表；
    //    画面永不阻塞、不冻结（框最多滞后一个推理周期）。
    // 窗口标题含中文：highgui 走 CreateWindowA（ANSI 代码页），传入前统一转码防乱码；
    // namedWindow/imshow/destroyWindow 共用此同一字符串，保证窗口身份键一致
    const std::string win_name =
        win_title_to_ansi("YOLOv8 实时推理 - " + app_cfg.model_name);
    LOG_INFO("推理循环启动（ESC 退出，异步流水线 queue_depth={}，最新框表模式，输入源={}）...",
             async_opts.input_queue_depth, model_input_source_name(source));
    LOG_INFO("运动补偿: {}", app_cfg.motion_compensation ? "开启" : "关闭");
    // [T7] V2 在途层与运动补偿生效面的启动自证（V1 分支不打，改前输出不变）
    if (app_cfg.infer_rev == InferRev::V2) {
        LOG_INFO("V2 在途层: AsyncParallelEngine（max_inflight={}，保序交付+取最新出口，"
                 "满队列丢最旧）",
                 async_engine.max_inflight());
        if (app_cfg.motion_compensation) {
            LOG_WARN("V2 在途层未提供运动补偿（仅 V1/AsyncInferenceEngine 提供），本次运行不生效");
        }
    }
    cv::namedWindow(win_name, cv::WINDOW_AUTOSIZE);
    std::vector<Detection> last_detections;  // 最近一次成功解码的框表（0~1 画布系）
    std::string last_pred_error;             // 失败结果去重日志（防每帧刷屏）
    while (true) {
        cv::Mat frame;
        if (screenshot_mode) {
            // 实时截图流：经 hook 聚合库按 scheme 抓目标窗口帧，失败按读帧失败口径
            //（允许 ESC 退出，不 break 的分支与相机一致）。目标窗口关闭后
            // IsWindow 失败，抓帧必然失败，同样 30ms 轮询 ESC 不静默换源。
            if (app_cfg.screenshot_window_handle == nullptr ||
                !IsWindow(reinterpret_cast<HWND>(app_cfg.screenshot_window_handle))) {
                if (cv::waitKey(30) == 27) break;
                continue;
            }
            namespace shot = CV::capture::screenshot_hook;
            const auto r = shot::grab_screenshot(
                app_cfg.screenshot_scheme,
                CV::capture::screenshot::capture_scope::for_window(
                    app_cfg.screenshot_window_handle));
            if (!r.ok() || r.value().empty()) {
                if (cv::waitKey(30) == 27) break;
                continue;
            }
            frame = r.value();
        } else if (video_mode) {
            // 视频帧：读到尾先回卷，MSMF 后端回卷不生效时重新打开视频文件
            //（路径同 open 边界的 ACP 转码）实现真循环，cv 窗口持续实时刷新
            if (!video_cap.read(frame) || frame.empty()) {
                video_cap.set(cv::CAP_PROP_POS_FRAMES, 0);
                if (!video_cap.read(frame) || frame.empty()) {
                    if (video_cap.open(path_utf8_to_acp(app_cfg.video_path)) &&
                        video_cap.read(frame) && !frame.empty()) {
                        LOG_INFO("视频回卷（重开文件）: {}", app_cfg.video_path);
                    } else {
                        LOG_ERROR("视频读帧失败（回卷后仍为空），退出: {}", app_cfg.video_path);
                        break;
                    }
                }
            }
        } else if (!camera->get_color_image(frame) || frame.empty()) {
            if (cv::waitKey(30) == 27) break;
            continue;
        }

        // 裸帧提交：像素拷贝入队，letterbox 在 worker 内做（主线程零像素变换）
        (void)async_engine.submit_frame(frame.data, frame.cols, frame.rows);

        // 纯算术推导画布→原图映射供绘制（与 worker 内 letterbox 共享同一
        // compute_letterbox_meta 单一事实源，meta 位级一致）
        letterbox_meta meta = compute_letterbox_meta(frame.cols, frame.rows, kInputSize);

        // 取最新完成结果（非阻塞）：成功覆盖框表（空结果=清框）；失败保留旧框
        auto pred = async_engine.try_take_result();
        if (pred) {
            if (!pred->result.ok) {
                if (pred->result.error != last_pred_error) {
                    LOG_WARN("推理失败: {}", pred->result.error);
                    last_pred_error = pred->result.error;
                }
            } else {
                last_detections = pred->result.detections.empty()
                    ? std::vector<Detection>{}
                    : std::move(pred->result.detections[0]);
                last_pred_error.clear();
            }
        }

        // 每迭代在当前帧上绘制最新框表并显示（画面永不因等待推理而冻结）
        if (!last_detections.empty()) {
            // 深度来源（双目 / RealSense 共用）：取公制深度图做框内中位数后处理
            cv::Mat depth;
            const bool use_depth =
                (depth_ptr != nullptr) && depth_ptr->get_depth_image(depth);

            for (const auto& det : last_detections) {
                // 画布系归一化 ltrb → 原图像素框（固定分辨率下 meta 每帧相同）
                int x1, y1, x2, y2;
                map_box_back(meta, det.l, det.t, det.r, det.b, x1, y1, x2, y2);

                // T4：框色按类别取色（类条目数派生的调色板；不再固定绿）
                const ClassColor color = display_color_for(palette, det.class_id);
                const cv::Scalar bgr(color.b, color.g, color.r);
                cv::rectangle(frame, cv::Point(x1, y1), cv::Point(x2, y2), bgr, 2);

                // 标签：类别名或 cls<id> + 置信度
                std::string label;
                if (det.class_id >= 0 &&
                    det.class_id < static_cast<int>(class_names.size())) {
                    label = class_names[det.class_id];
                } else {
                    label = "cls" + std::to_string(det.class_id);
                }
                char conf_buf[16];
                std::snprintf(conf_buf, sizeof(conf_buf), " %.2f", det.confidence);
                label += conf_buf;

                // 框内深度中位数（保留 z > 0 有效深度后取中位数，抗噪）
                if (use_depth) {
                    float median_depth = 0.0f;
                    if (box_depth_median(depth, x1, y1, x2, y2, median_depth)) {
                        char depth_buf[32];
                        std::snprintf(depth_buf, sizeof(depth_buf), " z=%.2fm", median_depth);
                        label += depth_buf;   // 公制米：双目（默认内参有效）与 RealSense 同口径
                    }
                }

                int baseline = 0;
                cv::Size ts = cv::getTextSize(label, cv::FONT_HERSHEY_SIMPLEX, 0.5, 1, &baseline);
                cv::rectangle(frame,
                    cv::Point(x1, y1 - ts.height - baseline - 4),
                    cv::Point(x1 + ts.width, y1), bgr, cv::FILLED);
                cv::putText(frame, label, cv::Point(x1, y1 - baseline - 2),
                            cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 0, 0), 1);
            }
        }
        // 视频/截图流帧按比例缩放显示（保持宽高比不畸形；检测框按原图坐标绘制，
        // 随帧整体缩放不移位），相机路径保持原尺寸显示（与改前一致）
        const cv::Mat* display_frame = &frame;
        cv::Mat scaled_frame;
        if (video_mode || screenshot_mode) {
            const double fit = (std::min)(1.0, (std::min)(1280.0 / frame.cols, 720.0 / frame.rows));
            if (fit < 1.0) {
                cv::resize(frame, scaled_frame, cv::Size(), fit, fit, cv::INTER_AREA);
                display_frame = &scaled_frame;
            }
        }
        cv::imshow(win_name, *display_frame);

        // [T1 修复轮 · M2/P1-1] 每轮迭代采样一次在途帧数（提交与取回都做完之后）。
        // 用于退出块给出 Little 检查 L 的真实分母（两臂皆采，库层零改动）。
        async_engine.sample_inflight();

        // 视频按自身帧率节拍播放（兼作 ESC 轮询与 cv 窗口刷新）；截图流固定 40ms；
        // 相机维持原节奏
        const int key_delay = screenshot_mode
            ? 40
            : (video_mode
                ? (video_fps > 1.0 ? static_cast<int>(1000.0 / video_fps + 0.5) : 40)
                : 1);
        if (cv::waitKey(key_delay) == 27) break;   // ESC 退出
    }
    async_engine.stop();
    cv::destroyWindow(win_name);
    {
        auto st = async_engine.stats();
        LOG_INFO("推理循环已退出（submitted={} accepted={} dropped_in={} "
                 "completed={} dropped_out={}）",
                 st.submitted, st.accepted, st.dropped_input,
                 st.completed, st.dropped_output);
    }
    // [T7] V2 附加统计（AsyncParallelEngine 专有字段；V1 退出打印保持改前原样）
    if (auto st2 = async_engine.v2_stats()) {
        LOG_INFO("V2 在途层退出统计（AsyncParallelEngine）: submitted={} accepted={} "
                 "dropped={} completed={} failed={} delivered={} taken_latest={} "
                 "dropped_out={} in_flight={} peak_in_flight={} peak_concurrent={}",
                 st2->submitted, st2->accepted, st2->dropped, st2->completed,
                 st2->failed, st2->delivered, st2->taken_latest, st2->dropped_output,
                 st2->in_flight, st2->peak_in_flight, st2->peak_concurrent);
    }
    // [T1 修复轮 · M2/P1-1] Little 定律检查的真实分母：平均在途帧数（L）。
    // 改前两臂都只打 peak_in_flight 峰值，没有平均值 ⇒「L=λW 误差 ≤10%」缺分母、
    // 客观不可评估。本行属退出统计块（两分支共有），不新增任何 V1 窗口行。
    {
        const auto inf = async_engine.inflight_summary();
        LOG_INFO("在途帧数（Little 检查的 L，demo 侧累计）: 平均 {:.2f} 帧 | 峰值 {} 帧 | "
                 "采样 {} 次（每轮迭代一次，提交与取回之后）",
                 inf.mean, inf.peak, inf.samples);
        if (app_cfg.infer_rev != InferRev::V2) {
            // V1 的 L 必须显式标注污染源，否则读者会拿它当干净分母去核 L=λW。
            // （用 LOG_INFO 而非 WARN：这是口径声明，不是运行时故障，不该虚增告警面。）
            LOG_INFO("⚠ 在途帧数注（V1）: 该值受丢帧影响——AsyncInferenceEngine 无在途字段"
                     "（async_inference_engine.cpp:393-404），本行按「accepted − 已取回 − "
                     "dropped_in − dropped_out」推算；V1 丢帧率高时（如 submitted=119 / "
                     "dropped_in=104），λ 只反映**存活帧**的交付率，本 L 也只反映存活帧的"
                     "在途数，二者同属「存活帧」总体，不等价于「全部提交帧」的在途数。");
        }
        LOG_INFO("⚠ Little 检查口径注: 窗口平均 ms 仅覆盖存活帧（丢弃帧无驻留样本），"
                 "故 L=λW 对本行严格不成立（它成立的是「存活帧」子总体，不是全部提交帧）；"
                 "供参考的 L 见上行平均在途。丢弃帧既不进延迟样本、也不计交付帧数，"
                 "λ 与 W 因此同属存活帧总体，与上行 L 可同源比对。");
    }
    // [日志降噪] V2 滚动窗口三行已收进 DEMO_TRACE ⇒ 退出补一行全程性能总结
    //（吞吐/前向/感知延迟，与窗口行同一记账、同一公式）。V1 不调：其窗口行未收起。
    if (app_cfg.infer_rev == InferRev::V2) async_engine.print_run_summary();
    // [T1] 退出观测面：V2 = ParallelInferenceEngine::stats() + intraop 决策器快照；
    // V1 = 明确说明 V2 引擎未构造（不打印假 0）+ intraop 决策器快照（核心层共用，照实打）。
    print_exit_observability(async_engine.v2_engine(), app_cfg.infer_rev);
}

} // namespace app
