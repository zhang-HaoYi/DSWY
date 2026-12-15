// examples/model/run/inference_v3.h
// V3 分支跨单元接口：命名空间别名、共享结构体（原 run_yolov8.cpp 文件级结构，
// 拆分后上移）、共享全局口径与函数声明。inference_v3_stage.cpp 与
// inference_v3_run.cpp 经本头共享这些实体。

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "AI/neural_network/data/letterbox.h"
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
#include "AI/neural_network/v3/run/profile_layer.h"
#include "AI/neural_network/v3/run/gpu_executor.h"
#include "AI/neural_network/v3/run/processors/builtin_processors.h"
#include "AI/neural_network/v3/run/processors/decode.h"
#include "AI/neural_network/v3/run/processors/pipeline.h"
#include "AI/neural_network/v3/run/processors/postprocess_types.h"
#include "AI/neural_network/v3/run/processors/stream_state.h"
#include "AI/neural_network/v3/run/raw_merge.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "CV/camera/camera_base.h"

// V3DemoOptions / RunAppConfig（配置结构在 app_config.h，本头签名直接引用）
#include "app_config.h"

// V3 命名空间别名（原 run_yolov8.cpp 文件级；不引入 using namespace，避免与 v1/v2
// 的 Detection/PostProcessConfig 等同名类型冲突）。本头与各 V3 TU 二选一声明，
// 引用本头的 TU 不再重复声明（见各 TU 的包含顺序）。
namespace v3c = AI::neural_network::v3::compile;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;
namespace v3ns = AI::neural_network::v3;
namespace v3run = AI::neural_network::v3::run;
namespace v3pp = AI::neural_network::v3::run::processors;
namespace v1rt = AI::neural_network::runtime;

// 本头签名中用到的库类型窄引入（与各 TU 的 using namespace 同一实体，无冲突）
using AI::neural_network::Tensor;
using AI::neural_network::data::letterbox_meta;

namespace app {

// ===== 共享结构体（原文件级定义，拆分后上移） =====

// LOW-4 修复：旧实现用无键的 static std::optional<HeadSpec> + static std::string
// 缓存通用 pose spec——既非线程安全，又会在换了模型/改了 nc 时静默复用上一份 spec。
// 现在：
//   * 生命周期 = 一次 run_v3_demo（不再随进程存活，菜单连跑两次互不污染）；
//   * 构造走互斥量、只发生一次；其它线程只在 spec_ready（acquire）后读，逐帧只有
//     一次 atomic 读 —— 不引入逐帧锁、逐帧构造或逐帧字符串分配（C5）；
//   * 一致性键 = 构造时用的运行时 merged.nc：后续帧 nc 不同 ⇒ 明确错误（不静默复用）。
// det_subset_notice：C-2 det 子集兜底的提示门（同一运行只提示一次，C4）。
struct V3PoseRunState {
    std::mutex m;                         // 通用 spec 构造的一次性锁（只在未就绪时进）
    std::atomic<bool> spec_ready{false};  // 构造已定案（成功或失败）
    std::atomic<bool> aborted{false};     // 运行期不可恢复错误 ⇒ 中止本次运行
    // spec_ready == true 之后只读（写发生在锁内、release-store 之前）：
    bool spec_ok = false;
    bool spec_fatal = false;              // 构造失败且不可恢复（nc 非法）
    std::int64_t spec_nc = 0;             // 一致性键：构造时的运行时 merged.nc
    std::string spec_error;
    v3ns::HeadSpec spec;
    v3pp::OnceNotice det_subset_notice;   // C-2：兜底 WARN 只打一次
};

// ── [日志降噪] det-only 逐帧不变口径（首帧记一次，退出汇总行引用）──────────────
// 逐帧口径行已收进 DEMO_TRACE；nc/anchors/尺度数/阈值逐帧相同，记一次即可让
// 结尾总结完整覆盖被抑制的信息。单线程口径：交付都发生在显示循环线程。
struct DetOnlyScope {
    bool valid = false;
    std::int64_t nc = 0;
    std::int64_t anchors = 0;
    std::size_t scales = 0;
    double conf = 0.0;
    double iou = 0.0;
    bool class_agnostic = false;
};
extern DetOnlyScope g_det_only_scope;

// ── [日志降噪] multitask 逐帧结构化候选累计（退出汇总行引用）───────────────────
struct MultitaskScope {
    std::uint64_t frames = 0;
    std::uint64_t records = 0;
    std::uint64_t vetoed = 0;
    std::uint64_t crop_records = 0;
};
extern MultitaskScope g_multitask_scope;

struct V3PostShape {
    bool multitask = false;
    std::string basis;   // 推导依据（日志原文）
};

// ── 在途统计（证明显示未被推理阻塞：显示循环次数 vs 在途深度 vs 帧耗时）──────
struct V3PipelineCounters {
    std::uint64_t submitted = 0;        // 提交成功
    std::uint64_t submit_rejected = 0;  // 在途满且无可丢（等价丢最新，不阻塞）
    std::uint64_t completed = 0;        // 执行完成
    std::uint64_t delivered = 0;        // 被显示循环取走
    std::uint64_t dropped = 0;          // 执行器丢弃 / 被更新帧覆盖
    std::uint64_t display_loops = 0;    // 显示循环次数（相机帧驱动）
    std::vector<double> frame_ms;       // 每帧耗时样本
};

// ── 一帧的绘制数据（框已由 letterbox meta 反算回该帧原图像素）──
struct V3FrameOutcome {
    bool ok = false;
    std::string error;
    // [T13-C] true = 该错误运行期不可恢复（C-1：已打过一行 ERROR）⇒ 交付线程据此中止
    // 本次运行（非零退出），而不是每帧继续刷同一条 WARN。
    bool fatal = false;
    letterbox_meta meta{};                        // 产出帧的 letterbox 反算参数
    std::vector<std::array<double, 4>> boxes;     // 原图像素 x1,y1,x2,y2
    std::vector<std::string> labels;              // 与 boxes 对齐（类名 + 置信度）
    std::uint64_t seq = 0;
    double frame_ms = 0.0;
};

// ===== 跨单元函数声明 =====

int v3_demo_thread_budget();

uint64_t v3_tensor_checksum(const Tensor& t);

bool v3_load_npy_f32(const std::string& path, std::vector<float>& data,
                            std::vector<std::int64_t>& shape);

Tensor v3_synthetic_input(std::size_t channels, std::size_t h, std::size_t w);

v3f::WeightBundle v3_bundle_from_dag(const v1rt::DAGBuildResult& dag,
                                            const v3f::CanonicalMap& naming);

const v3ns::Value* v3_find_value(const v3ns::ExecPlan& plan,
                                        const std::string& name);

void v3_print_session_stats(const v3ns::ExecPlan& plan,
                                   const v3run::SessionStats& st);

V3DemoOptions v3_options_from_config(const RunAppConfig& c);

int v3_print_gpu_frame_report(int frame, bool fp16_on,
                                      const v3run::GpuExecSession& s,
                                      const v3run::GpuFrameReport& rep,
                                      double frame_ms);

void v3_print_gpu_totals(const v3run::GpuExecSession& s);

std::string v3_ints_text(const std::vector<std::int64_t>& v);

V3PostShape v3_derive_post_shape(const v3ns::ExecPlan& plan, const v3ns::Ir& ir);

void v3_print_pipeline_stats(const char* arm, int inflight,
                                    const V3PipelineCounters& c);

bool v3_build_outcome(const v3ns::ExecPlan& plan, const v3ns::Ir& ir,
                             const V3PostShape& shape, const v3ns::HeadSpec* kpt_spec,
                             V3PoseRunState* pose,
                             v3ns::registry::Registry& reg,
                             const std::vector<Tensor>& outputs,
                             const letterbox_meta& meta, std::int64_t canvas_h,
                             std::int64_t canvas_w,
                             const std::vector<std::string>& class_names,
                             double conf_threshold, int frame_index,
                             int total_frames, v3pp::PerStreamStateStore* store,
                             bool verbose, V3FrameOutcome& out);

void v3_draw_overlay(cv::Mat& frame, const V3FrameOutcome& last);

bool run_v3_demo(const V3DemoOptions& opt);

} // namespace app
