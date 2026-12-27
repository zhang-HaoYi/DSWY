// examples/model/run/inference_v3_stage.cpp
// V3 分支前半段：选项装配、张量校验和、合成输入、权重包、det-only 解码、
// 多任务七步管线与结果构造（共享结构体在 inference_v3.h，流水线与主流程在
// inference_v3_run.cpp）。

#include "run/inference_v3.h"

#include "app_config.h"
#include "run/run_common.h"
#include "run/pose_spec_from_entries.h"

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

// ==================== V3 分支（D1-v3 · 真 demo：相机 + 实时显示 + 3 帧在途）====================
//
// 用户 2026-11-20 23:30/23:40 人工验收 + 2026-11-21 裁定的 D1-v3 整改（方案 §6 D1 节）：
//
// 1) V3 不另立模型/设备配置项：模型一律取配置面「3. 模型选择」的 app_cfg.model_name（目录名，
//    res/models/<名>）；入口（ONNX/JSON）由模型目录内是否存在 <名>_config.json 自动判定；
//    后处理形态（单任务/多任务）从编译后的 plan 自行推导；帧数不再可配（固定 3 帧在途）；
//    编译预算 = 运行期池核心线程数（v3_demo_thread_budget；同机同池配置下可复现）；不落盘任何候选。
// 2) 真 demo：走进真实相机 + imshow 实时显示，提交队列深度 3、队满丢最旧，
//    显示循环按相机帧率继续刷新，绝不等推理（核心验收点）。
//    · CPU 臂：run::Session{max_inflight=1, policy=DeliverPolicy::latest}（用户
//      2026-11-22 裁定 demo 改 latency 模式：1 帧在途才内联执行 ⇒ intraop 生效），
//      submit() 逐帧提交、显示循环里 try_take() 取最新完成帧；
//    · GPU 臂（DX12，用户 2026-11-21 裁定）：T10.3 只交付单帧 GPU 执行器
//      （gpu_output_cache_ 不可当帧数据）⇒ 保持流水线级 3 帧在途：队列 3、丢最旧、
//      工作线程串行执行 GpuExecSession::run_frame（执行 inflight=1），显示不阻塞。
//      每帧 GPU 槽/算子实例克隆超出 T10 范围，登记为后续项（方案 §10）。
//    · GPU 臂 compare_per_node=false：逐节点 CPU 参考对拍属测试职能，已迁到
//      tests/ai/neural_network/v3/test_v3_acceptance.cpp（--device dx12）；demo 只打印
//      gpu_nodes/cpu_nodes/回退计数/帧耗时。
// 3) 测试职能迁出（用户 2026-11-21 裁定）：T5 合成多任务 IR、nc=4 草种表七步后处理、
//    时序计数、结构化候选落盘、显式 --entry、--threads、--out、逐节点对拍全部迁到
//    tests 下的无人值守验收目标 test_v3_acceptance（probe 风格、不进 ctest、EXCLUDE_FROM_ALL）。
// 4) 相机不可用不静默：日志告警后回退确定性合成输入（或 --image 图片）继续跑
//    （无实时画面），并写明「本次无相机」；相机采集循环不因推理慢而阻塞。
//
// 边界：V1/V2 分支零改动；V3 只用库公共头（不改库）；demo 数字只作「本次运行实况」，
// 不参与三臂对拍、不作比值来源。

// 编译预算 = 运行期池核心线程数（用户 2026-11-21 裁定，口径变更；定义见文件末尾
// v3_demo_thread_budget）：既进 bitmap/plan_hash，也是单节点列块并行上限——derive_bitmap 里
// blocks = min(ceil(cost/kGrain), budget)（exec_plan.cpp:156-158），固定 4 会把 conv 压到 4 路；
// 可复现口径改为「同机同池配置下可复现」，台账 041c8bda42cf7007 限定为 tests --threads 4。
int v3_demo_thread_budget();

// struct V3DemoOptions 已上移 app_config.h（拆分整合时去重），此处不再重复定义。

uint64_t v3_tensor_checksum(const Tensor& t) {
    // FNV-1a over float bit patterns：仅用于「两次运行可复现」取证，不参与任何判定
    uint64_t h = 1469598103934665603ull;
    const float* p = t.data();
    for (std::size_t i = 0; i < t.size(); ++i) {
        uint32_t bits = 0;
        std::memcpy(&bits, p + i, sizeof(bits));
        h ^= static_cast<uint64_t>(bits);
        h *= 1099511628211ull;
    }
    return h;
}

// ── [T6] T1 确定性输入张量（.npy：little-endian float32 / C 序）──────────────
// 为什么需要：demo 的 letterbox 是最近邻 + int 截断（既有实现，逐位冻结），与
// ultralytics 的 cv2 INTER_LINEAR 不同 ⇒ 与 python 对拍必须吃 T1 保存的同一份
// letterbox 张量（数组字节 sha256=ff189172…）。本入口只用于取证，不做预处理。
bool v3_load_npy_f32(const std::string& path, std::vector<float>& data,
                            std::vector<std::int64_t>& shape) {
    std::ifstream f(v3_path_from_utf8(path), std::ios::binary);
    if (!f) return false;
    char magic[6] = {0};
    f.read(magic, 6);
    if (std::memcmp(magic, "\x93NUMPY", 6) != 0) return false;
    unsigned char ver[2];
    f.read(reinterpret_cast<char*>(ver), 2);
    std::uint32_t hlen = 0;
    if (ver[0] == 1) {
        unsigned char b[2];
        f.read(reinterpret_cast<char*>(b), 2);
        hlen = static_cast<std::uint32_t>(b[0] | (b[1] << 8));
    } else {
        unsigned char b[4];
        f.read(reinterpret_cast<char*>(b), 4);
        hlen = static_cast<std::uint32_t>(b[0]) |
               (static_cast<std::uint32_t>(b[1]) << 8) |
               (static_cast<std::uint32_t>(b[2]) << 16) |
               (static_cast<std::uint32_t>(b[3]) << 24);
    }
    std::string header(static_cast<std::size_t>(hlen), '\0');
    f.read(&header[0], static_cast<std::streamsize>(hlen));
    if (header.find("'<f4'") == std::string::npos) return false;
    const auto l1 = header.find('(');
    const auto l2 = header.find(')');
    if (l1 == std::string::npos || l2 == std::string::npos) return false;
    shape.clear();
    std::size_t i = l1 + 1;
    while (i < l2) {
        while (i < l2 && (header[i] == ' ' || header[i] == ',')) ++i;
        if (i >= l2) break;
        std::int64_t v = 0;
        while (i < l2 && header[i] >= '0' && header[i] <= '9') {
            v = v * 10 + (header[i] - '0');
            ++i;
        }
        shape.push_back(v);
    }
    std::size_t total = 1;
    for (auto d : shape) total *= static_cast<std::size_t>(d);
    data.resize(total);
    f.read(reinterpret_cast<char*>(data.data()),
           static_cast<std::streamsize>(total * sizeof(float)));
    return true;
}

Tensor v3_synthetic_input(std::size_t channels, std::size_t h, std::size_t w) {
    // 确定性合成输入：线性同余整数序列 + 量化到 [0,1]（不依赖 rand/时间/硬件）。
    Tensor t({1, channels, h, w});
    auto& v = t.values();
    uint32_t s = 0x9E3779B9u;
    for (auto& x : v) {
        s = s * 1664525u + 1013904223u;
        x = static_cast<float>((s >> 16) & 0x3FFu) / 1023.0f;
    }
    return t;
}

// 本地参照算子表（v1 DAG + CheckpointIO 权重）→ v3 WeightBundle（canonical 名）。
// 与 test_frontend_onnx_parity.cpp 的 bundle_from_dag 同构：JSON 前端只产 IR，
// 权重必须由旧 ONNX（库内融合格式）经 v1 装载后按 canonical 名配对回填。
v3f::WeightBundle v3_bundle_from_dag(const v1rt::DAGBuildResult& dag,
                                            const v3f::CanonicalMap& naming) {
    v3f::WeightBundle bundle;
    bundle.nodes.reserve(dag.operators.size());
    auto add_tensor = [](v3f::WeightTensor& w, const Tensor& t) {
        w.shape.assign(t.shape().begin(), t.shape().end());
        w.values.assign(t.values().begin(), t.values().end());
    };
    for (std::size_t i = 0; i < dag.operators.size(); ++i) {
        auto it = naming.source_node.find(dag.operator_names[i]);
        if (it == naming.source_node.end()) {
            LOG_WARN("[V3 json] 权重节点无 canonical 映射: {}", dag.operator_names[i]);
            continue;
        }
        v3f::NodeWeights nw;
        nw.node = it->second;
        for (auto* p : dag.operators[i]->parameters()) {
            v3f::WeightTensor w;
            add_tensor(w, p->value());
            nw.params.push_back(std::move(w));
        }
        std::vector<operators::BatchNormOperator*> bns;
        std::function<void(OperatorBase*)> collect = [&](OperatorBase* op) {
            if (!op) return;
            if (auto* bn = dynamic_cast<operators::BatchNormOperator*>(op)) {
                bns.push_back(bn);
                return;
            }
            if (auto* comp = dynamic_cast<operators::CompositeOperator*>(op)) {
                for (auto& sub : comp->sub_operators()) collect(sub.get());
            }
        };
        collect(dag.operators[i].get());
        for (auto* bn : bns) {
            v3f::WeightTensor m;
            m.shape = {bn->running_mean().size()};
            m.values.assign(bn->running_mean().begin(), bn->running_mean().end());
            nw.running_mean.push_back(std::move(m));
            v3f::WeightTensor v;
            v.shape = {bn->running_var().size()};
            v.values.assign(bn->running_var().begin(), bn->running_var().end());
            nw.running_var.push_back(std::move(v));
        }
        bundle.nodes.push_back(std::move(nw));
    }
    std::sort(bundle.nodes.begin(), bundle.nodes.end(),
              [](const v3f::NodeWeights& a, const v3f::NodeWeights& b) {
                  return a.node < b.node;
              });
    return bundle;
}

const v3ns::Value* v3_find_value(const v3ns::ExecPlan& plan,
                                        const std::string& name) {
    for (const auto& v : plan.values) {
        if (v.name == name) return &v;
    }
    return nullptr;
}

// ── Session::stats() 退出打印（C16 字段全量，含每节点块数 / 交付策略 / 在途帧）──
void v3_print_session_stats(const v3ns::ExecPlan& plan,
                                   const v3run::SessionStats& st) {
    LOG_INFO("[V3 stats] plan: nodes={} outputs={} inputs={} bitmap_thread_budget={} "
             "arena_bytes={}",
             plan.nodes.size(), plan.outputs.size(), plan.input_values.size(),
             plan.bitmap.thread_budget, plan.memory.arena_bytes);
    LOG_INFO("[V3 stats] Session::stats: plan_hash={} rule_set_version={} bitmap_version={}",
             st.plan_hash, st.rule_set_version, st.bitmap_version);
    LOG_INFO("[V3 stats] 交付策略: delivery_policy={} inline_policy={} inline_intraop={} "
             "max_inflight={} inflight_frames={}",
             st.delivery_policy, st.inline_policy,
             st.inline_intraop ? "true" : "false", st.max_inflight,
             st.inflight_frames);
    LOG_INFO("[V3 stats] 帧: submitted={} completed={} delivered={} dropped={} failed={}",
             st.frames_submitted, st.frames_completed, st.frames_delivered,
             st.frames_dropped, st.frames_failed);
    LOG_INFO("[V3 stats] 块: node_count={} blocks_dispatched={} blocks_completed={} "
             "inline_waits={} nodes_inlined={} block_kernel_nodes={} "
             "block_kernel_fallback_nodes={}",
             st.node_count, st.blocks_dispatched, st.blocks_completed, st.inline_waits,
             st.nodes_inlined, st.block_kernel_nodes, st.block_kernel_fallback_nodes);
    std::string blocks;
    for (const auto& nb : st.node_blocks) {
        blocks += nb.first;
        blocks += ":";
        blocks += std::to_string(nb.second);
        blocks += " ";
    }
    LOG_INFO("[V3 stats] 每节点块数({}): {}", st.node_blocks.size(), blocks);
    LOG_INFO("[V3 stats] plan_hash 与 plan.plan_hash() 一致: {}（stats 与 plan 内实际值同源）",
             (st.plan_hash == plan.plan_hash()) ? "是" : "否");
}

// ── RunAppConfig → V3DemoOptions（配置面 → v3 装配参数的唯一映射）──────────
// 模型取「3. 模型选择」的 model_name（目录名，空 ⇒ 日志说明后用缺省 yolov8n-office）；
// 设备/混合精度取第 6/7 项同一份字段；帧数固定 3 帧在途（菜单走相机实时直到 ESC：frames=0）；
// 入口/后处理形态/编译预算都不从配置面来（代码判定 / 池核心线程数）。
// 图像获取口三选一（相机/视频/实时截图流）：字段组合原样映射，判定统一走 input_source()；
// 截图流不新增专属后端，同一 cv::Mat 仍走既有 letterbox→Tensor→submit 链路。
V3DemoOptions v3_options_from_config(const RunAppConfig& c) {
    V3DemoOptions o;
    o.model = c.model_name;                // 空 ⇒ run_v3_demo 内说明并取缺省
    // 菜单缺省是真 demo（真实相机 + 实时显示）；显式选视频/截图流时按三源口径关闭相机标记
    const ModelInputSource src = input_source(c);
    o.use_camera = src == ModelInputSource::camera;
    o.camera_index = c.camera_index;
    o.camera_kind = c.camera_kind;
    o.frames = 0;                          // 0 = 相机实时直到 ESC（相机不可用 ⇒ 回退固定帧数）
    o.conf_threshold = c.conf_threshold;   // 与 V1/V2 共用「4. 置信度阈值」
    o.device = c.gpu_backend;              // CPU / RHI-OpenGL / RHI-DX12
    o.mixed_precision = c.mixed_precision; // fp16 = GpuExecOptions::fp16（仅 DX12 生效）
    o.video_path = c.video_path;           // 视频输入源载体（非空 ⇒ 走视频播放臂）
    o.screenshot_scheme = c.screenshot_scheme;
    o.screenshot_window_handle = c.screenshot_window_handle;
    o.screenshot_window_title = c.screenshot_window_title;
    o.screenshot_chosen = src == ModelInputSource::screenshot;
    return o;
}

// ── V3 GPU 执行器（T10.3）逐帧报告：路由/回退/精度计数 ─────────────────────
// [日志降噪] 三行 INF 收进 DEMO_TRACE（逐帧泛洪源）；逐节点回退的 WARN 保留
//（异常面，不属 inf 泛洪）；函数返回本帧回退数，供退出期回退汇总累计。
// 设备自证（adapter/feature_level/fp16/compute_queue）由会话构造后一次性打印；
// 这里补「GPU 节点数 / 回退计数 / fp16 档」的运行期事实，回退节点逐条给确定性原因。
// 注意：demo 的 GpuExecOptions::compare_per_node = false（逐节点 CPU 参考对拍属测试
// 职能，已迁 tests/test_v3_acceptance 的 --device dx12）⇒ 本函数不再统计对拍行；帧耗时
// 由调用方计时打印。不得把 gpu_output_cache_ 当帧数据（gpu_backend.md §5）。
int v3_print_gpu_frame_report(int frame, bool fp16_on,
                                      const v3run::GpuExecSession& s,
                                      const v3run::GpuFrameReport& rep,
                                      double frame_ms) {
    const auto& st = rep.stats;
    const auto& dp = s.device_plan();
    DEMO_TRACE("[V3 GPU] frame={} 路由: node_count={} gpu_nodes={} cpu_nodes={} "
             "no_gpu_entry={} exception_fallback={} fail_fallback={} internal_cpu={} "
             "single_device_calls={} multi_device_calls={} weight_resident={} "
             "uploads={} downloads={} 帧耗时={:.2f}ms",
             frame, st.node_count, st.gpu_nodes, st.cpu_nodes, st.no_gpu_entry_nodes,
             st.gpu_exception_fallback_nodes, st.gpu_fail_fallback_nodes,
             st.gpu_internal_cpu_nodes, st.single_device_calls, st.multi_device_calls,
             st.weight_resident_nodes, st.uploads, st.downloads, frame_ms);
    DEMO_TRACE("[V3 GPU] frame={} 精度档: fp16={} fp16_nodes={} fp16_native={} "
             "fp16_unsupported(cbs)={} gpu_plan_fallback={}",
             frame, fp16_on ? 1 : 0, st.fp16_nodes, st.fp16_native_nodes,
             st.fp16_unsupported_nodes, st.gpu_plan_fallback);
    // 计划声明 dx12 但实际走 CPU 的节点 = 回退（逐条给原因；0 条即全部按计划执行）
    int fell_back = 0;
    for (std::size_t i = 0; i < rep.rows.size() && i < dp.routes.size(); ++i) {
        const auto& r = rep.rows[i];
        if (dp.routes[i].exec_backend != "dx12" || r.gpu) continue;
        ++fell_back;
        LOG_WARN("[V3 GPU] 回退节点 #{} {} ({}): {}", r.node, r.name, r.op_key,
                 r.fallback_reason);
    }
    DEMO_TRACE("[V3 GPU] frame={} 回退数={}（逐节点 CPU 对拍已迁 tests/test_v3_acceptance）",
               frame, fell_back);
    return fell_back;
}

// GPU 执行器退出统计（与 CPU 路径的 Session::stats() 并列的同一职责位置）
void v3_print_gpu_totals(const v3run::GpuExecSession& s) {
    const auto& dp = s.device_plan();
    LOG_INFO("[V3 GPU] 退出统计: 执行器=GpuExecSession（不改 T4 Session 语义/统计）；"
             "后端计划 available={} backend={} gpu_nodes={} cpu_nodes={} multi_nodes={}",
             dp.available ? 1 : 0, dp.backend, dp.gpu_nodes, dp.cpu_nodes,
             dp.multi_nodes);
    LOG_INFO("[V3 GPU] 设备: {}", dp.device_summary);
}

// ── v3 原始输出 → RawPrediction（T6：公共合并适配，唯一实现在库里）───────────
//
// 合并口径已上提到 include/AI/neural_network/v3/run/raw_merge.h（demo 与 tests
// 调用同一份实现，避免双实现漂移）：
//   - det 侧仍是未解码的 1D 原始拼接（每尺度 [cls(nc), reg(4*reg_max)]，按
//     block_order），由适配层做 8 行 DFL + ×stride + anchor 中心合成 + cls sigmoid；
//   - kpt 侧按「张量维数 + 计划里 pose_head 的 decode_folded」显式判定：
//       3D [N,3K,A] + decode_folded=true ⇒ 已解码（letterbox 像素、vis 已 sigmoid）
//                                          按 anchor 列直接取（真实 pose 路径，C7）；
//       4D [1,C,H,W]                    ⇒ 空间张量逐像素 gather（合成 IR 回归路径）；
//       其它维数 / 与 decode_folded 矛盾  ⇒ 确定性 failure（不猜布局）。
using V3MergedRaw = v3run::MergedRaw;


// ── det-only 后处理口径：只做第 1 步 NMS + decode，其余步骤 not_applicable ──
v3ns::HeadSpec v3_det_only_spec(std::int64_t nc) {
    v3ns::HeadSpec spec;
    spec.kind = "det";
    spec.num_classes = nc;
    spec.reg_max = 16;
    spec.class_species.assign(static_cast<std::size_t>(nc), -1);  // 全类别无关键点
    return spec;
}

// ── [T13-C] 一次运行内的 pose 相关运行状态（取代 T13-B 的无键 file-static 缓存）────

// [T13-C] 通用 pose spec 的一次性构造（调用方持 V3PoseRunState::m，并负责置
// spec_ready）。失败分两类（C-1/C-2 的分界就在这里）：
//   * 运行期不可恢复（nc 非法 ⇒ 后续任何帧都不可能构造）⇒ 一行 LOG_ERROR + spec_fatal，
//     由调用方中止本次运行（非零退出）；
//   * 其余构造失败（IR pose 事实与运行时输出对不上，属可恢复）⇒ 一行 LOG_WARN，交给
//     det 子集兜底（只解框、kpt 段结构性丢弃），绝不每帧重复、也不中止运行。
void v3_build_generic_pose_spec_once(const v3ns::ExecPlan& plan, std::int64_t nc,
                                            const AI::neural_network::ClassEntries& class_entries,
                                            V3PoseRunState& st) {
    st.spec_nc = nc;
    if (nc <= 0) {
        st.spec_fatal = true;
        st.spec_error = "运行时 det 输出 nc=" + std::to_string(nc) + " 非法（必须 > 0）";
        LOG_ERROR("[V3] 通用 pose spec 不可构造（运行期不可恢复 ⇒ 中止本次运行）: {}",
                  st.spec_error);
        return;
    }
    // T4：class_name.txt 已声明每类关键点槽位时，按显式 slot 物种构造 head spec
    // （槽位 s <-> 输出通道 [3s, 3s+3)，保护类 -> crop 物种、无槽位类 -> 无 kpt 通道），
    // 使裁剪链记录读到本类槽位而不是所有类都读通道 0；构造不成立（条目缺失/数量不符/
    // 派生通道与模型不一致）则回退既有通用 spec（保持无类条目模型的原行为）。
    // T4 修复：模型侧有 kp 输出（本函数由 IR pose 事实触发）但类条目没有可信槽位元数据时，
    // 绘制门禁会恒拒绝关键点；这里一次性 WARN 指出 class_name.txt 需要扩展格式/槽位元数据，
    // 不改变 fail-closed（仍回退通用 spec，不按不可信槽位盲画）。
    const bool entries_have_slots = pose_entries_have_slot_metadata(class_entries);
    if (!entries_have_slots && st.slot_metadata_notice.first()) {
        std::string why_meta;
        if (class_entries.entries.empty()) {
            why_meta = "类条目为空（class_name.txt 缺失或不可读）";
        } else if (!class_entries.has_keypoint_metadata()) {
            why_meta = "类条目无 #kpt_shape 元数据（疑似旧纯类名格式）";
        } else {
            why_meta = "没有任何非保护类声明 slot（旧纯类名或缺少槽位属性）";
        }
        LOG_WARN("[V3] 模型有 kp 输出（IR pose 事实 head={}），但 class_name.txt 缺少槽位"
                 "元数据（{}）⇒ 关键点不会绘制；请把 class_name.txt 改为扩展格式"
                 "（#mylib-class-entries v1、#kpt_shape=K,3、每个非保护类写 slot=N、"
                 "保护类写 protected）；本次运行只提示一次", plan.pose_facts.head_node,
                 why_meta);
    }
    if (!class_entries.entries.empty() && class_entries.has_keypoint_metadata()) {
        auto es = pose_head_spec_from_entries(nc, plan.pose_facts, class_entries);
        std::string why;
        bool usable = es.ok();
        if (!usable) {
            why = es.message();
        } else {
            const auto lay = v3ns::derive_head_layout(es.value());
            if (!lay.ok()) {
                usable = false;
                why = lay.message();
            } else if (lay.value().kpt_channels != plan.pose_facts.kpt_channels) {
                usable = false;
                why = "类条目槽位派生 kpt_channels=" +
                      std::to_string(lay.value().kpt_channels) +
                      " 与 IR pose 事实 kpt_channels=" +
                      std::to_string(plan.pose_facts.kpt_channels) + " 不一致";
            }
        }
        if (usable) {
            const std::string kshape_text =
                plan.pose_facts.kpt_shape.size() == 2
                    ? "[" + std::to_string(plan.pose_facts.kpt_shape[0]) + ", " +
                          std::to_string(plan.pose_facts.kpt_shape[1]) + "]"
                    : std::string("(空)");
            LOG_INFO("[V3] 通用 pose spec: spec 来源=类条目槽位（class_name.txt 的 "
                     "protected/slot 与 IR pose 事实，nc={}）、head={}、kpt_channels={}、"
                     "kpt_shape={} ⇒ 按多任务七步管线执行（保护类不产出 kp）",
                     nc, plan.pose_facts.head_node, plan.pose_facts.kpt_channels,
                     kshape_text);
            st.spec = es.value();
            st.spec_ok = true;
            return;
        }
        // 缺槽位元数据的情况已由上面的一次性 WARN 说明；其余构造失败（条目数/通道不符等）
        // 走既有回退 WARN（同一运行只提示一次）。
        if (entries_have_slots) {
            LOG_WARN("[V3] 类条目槽位 spec 不可用（{}），回退通用 spec（每类读全部通道，"
                     "槽位≠0 的类别点位可能不对；请检查 class_name.txt 的扩展格式槽位"
                     "元数据；本运行只提示一次）", why);
        }
    }
    const auto sp = v3ns::head_spec_from_pose(nc, plan.pose_facts.kpt_channels,
                                              plan.pose_facts.kpt_shape,
                                              plan.pose_facts.head_node);
    if (!sp.ok()) {
        st.spec_error = sp.message();
    } else {
        // 自检：通用 spec 派生出的 kpt 通道数必须与 IR pose 事实一致（口径崩了就停）。
        const auto lay = v3ns::derive_head_layout(sp.value());
        if (!lay.ok()) {
            st.spec_error = lay.message();
        } else if (lay.value().kpt_channels != plan.pose_facts.kpt_channels) {
            st.spec_error = "通用 pose spec 派生 kpt_channels=" +
                            std::to_string(lay.value().kpt_channels) +
                            " 与 IR pose 事实 kpt_channels=" +
                            std::to_string(plan.pose_facts.kpt_channels) + " 不一致";
        } else {
            // kpt_shape 文本一次性拼好（构造只发生一次，不在逐帧热路径；C5）。
            const std::string kshape_text =
                plan.pose_facts.kpt_shape.size() == 2
                    ? "[" + std::to_string(plan.pose_facts.kpt_shape[0]) + ", " +
                          std::to_string(plan.pose_facts.kpt_shape[1]) + "]"
                    : std::string("(空)");
            LOG_INFO("[V3] 通用 pose spec: spec 来源=通用（由 IR pose 事实构造，nc 取自运行时 "
                     "det 输出 merged.nc={}）、head={}、kpt_channels={}、kpt_shape={}、"
                     "每类关键点数={} ⇒ 按多任务七步管线执行",
                     nc, plan.pose_facts.head_node, plan.pose_facts.kpt_channels,
                     kshape_text, sp.value().species.front().keypoints);
            st.spec = sp.value();
            st.spec_ok = true;
            return;
        }
    }
    LOG_WARN("[V3] 通用 pose spec 构造失败（本次运行改走 det 子集兜底：只解框、kpt 段结构性"
             "丢弃；本运行只提示一次）: {}", st.spec_error);
}

DetOnlyScope g_det_only_scope;

MultitaskScope g_multitask_scope;

// det-only 解码：返回 NMS 后的检测框（原图像素），不落盘（D1-v3：demo 无结构化输出）。
// verbose=false（实时模式超过前 3 帧）只打一行摘要，不逐条打印候选（防日志洪泛）。
// [日志降噪] 逐帧行（口径/not_applicable/逐条候选）全部收进 DEMO_TRACE：缺省关闭。
std::vector<v3pp::Detection> v3_decode_det_only(
    const V3MergedRaw& merged, const std::vector<std::string>& class_names,
    const v3pp::PostprocessConfig& cfg, int frame_index, bool verbose,
    V3PoseRunState* pose) {
    // 类别名数量与 nc 不一致时（例如类别表缺失）回退为空表 ⇒ 绑定侧用 class_<id>
    std::vector<std::string> names = class_names;
    if (names.size() != static_cast<std::size_t>(merged.nc)) names.clear();
    auto head_r = v3pp::make_head_binding(v3_det_only_spec(merged.nc), names);
    if (!head_r.ok()) {
        LOG_ERROR("[V3 det-only] HeadBinding 构造失败: {}", head_r.message());
        return {};
    }
    // [T13-C] C-2 det 子集兜底：本分支的 head 由 v3_det_only_spec 派生 ⇒ kpt_channels
    // 结构性恒 0；若 raw 侧还带 kpt 段（kpt_channels > 0，例如通用 pose spec 不可用），
    // 结构条件成立 ⇒ 只解框：用 det_only_view 截出 det 段（kpt 段整体丢弃，不是阈值
    // 过滤）。首次一行 WARN，之后静默（C4）。不触发时零开销（不进这段）。
    V3MergedRaw det_view;
    const V3MergedRaw* raw_in = &merged;
    if (v3pp::needs_det_only_fallback(merged.raw, head_r.value())) {
        if (pose != nullptr && pose->det_subset_notice.first()) {
            LOG_WARN("[V3 det-only] det 子集兜底：本次只解框、关键点被结构性丢弃"
                     "（原始 nc={}、raw.kpt_channels={}、head.kpt_channels=0 ⇒ 用结构子集视图"
                     "解码 det 段，kpt 段整体丢弃而非阈值过滤；本运行只提示这一次）",
                     merged.nc, merged.raw.kpt_channels);
        }
        det_view.nc = merged.nc;
        det_view.reg_max = merged.reg_max;
        det_view.anchors = merged.anchors;
        det_view.block_order = merged.block_order;
        det_view.scale_hw = merged.scale_hw;
        det_view.kpt_layout = merged.kpt_layout;
        det_view.raw = v3pp::det_only_view(merged.raw);
        raw_in = &det_view;
    }
    auto check = v3pp::check_raw_prediction(raw_in->raw, head_r.value());
    if (!check.ok()) {
        LOG_ERROR("[V3 det-only] 原始预测检查失败: {}", check.message());
        return {};
    }
    // [T12-A] decode_nms 段 = decode_detections（内含 nms_per_class 按类 NMS + DFL 逆映射/
    // 类别打分）的 wall。它发生在执行器 submit→done 之外，原先无读数。C9：计时器只由
    // #if 隔离，关闭态下被包的语句本身一字未改（没有 lambda/变量重构）。
#if MYLIB_V3_E2E_PROFILE
    ::mylib::e2e_profile::scope_timer t_decode_nms("decode_nms",
                                                   static_cast<std::uint64_t>(frame_index));
#endif
    const auto dets = v3pp::decode_detections(raw_in->raw, head_r.value(), cfg.nms);
#if MYLIB_V3_E2E_PROFILE
    t_decode_nms.stop();
#endif
    if (!g_det_only_scope.valid) {   // [日志降噪] 逐帧不变口径记一次（退出汇总用）
        g_det_only_scope.valid = true;
        g_det_only_scope.nc = merged.nc;
        g_det_only_scope.anchors = merged.anchors;
        g_det_only_scope.scales = merged.scale_hw.size();
        g_det_only_scope.conf = cfg.nms.conf_threshold;
        g_det_only_scope.iou = cfg.nms.iou_threshold;
        g_det_only_scope.class_agnostic = cfg.nms.class_agnostic;
    }
    DEMO_TRACE("[V3 det-only] frame={} 口径=decode-only（仅第 1 步 NMS+DFL 解码） "
             "nc={} anchors={} 尺度数={} 候选数={}（conf>{:.2f}, iou>{:.2f}, "
             "class_agnostic={}）",
             frame_index, merged.nc, merged.anchors, merged.scale_hw.size(),
             dets.size(), cfg.nms.conf_threshold, cfg.nms.iou_threshold,
             cfg.nms.class_agnostic ? "true" : "false");
    if (!verbose) return dets;
    DEMO_TRACE("[V3 det-only] not_applicable: class_gather / box_gate / safety_zone / "
             "allowed_offset / temporal / risk_grading（office 是 80 类 COCO、无关键点、"
             "无作物/草种语义；COCO 类别不进入草种 slot，priority 无安全链路含义）");
    const std::size_t kShow = 20;
    for (std::size_t i = 0; i < dets.size() && i < kShow; ++i) {
        const auto& d = dets[i];
        const std::string name =
            (d.class_id >= 0 && static_cast<std::size_t>(d.class_id) < names.size())
                ? names[static_cast<std::size_t>(d.class_id)]
                : ("cls" + std::to_string(d.class_id));
        DEMO_TRACE("[V3 候选] frame={} #{} class_id={} class_name={} conf={:.6f} "
                   "bbox=[{:.3f},{:.3f},{:.3f},{:.3f}] veto_reason=not_applicable_det_only "
                   "priority=not_applicable anchor={}",
                   frame_index, i, d.class_id, name, d.class_conf,
                   d.bbox[0], d.bbox[1], d.bbox[2], d.bbox[3], d.anchor_index);
    }
    if (dets.size() > kShow) {
        DEMO_TRACE("[V3 det-only] 其余 {} 条候选未逐条打印（demo 不落盘；结构化落盘见 "
                 "tests/test_v3_acceptance 的 --out）", dets.size() - kShow);
    }
    return dets;
}

// ── 后处理形态自动推导（不另立单任务/多任务开关，由 plan 推导）──────────
// 判据（按优先级，逐条打印依据与结论；推导不出 ⇒ 按单任务）：
//   ① IR tasks[] 声明了 kpt 任务（多任务资产：task 配置带草种表/关键点任务）；
//   ② plan 暴露的 IR pose 事实（matcher 算出的 kpt_channels / kpt_shape 经 IR
//      pose_head 节点参数搬到 plan.pose_facts；det-only 图为 present=false）；
//   ③ 图输出 ≥ 2（det + 其它任务各自的输出）；
// 三者皆不满足 ⇒ 单任务 det-only（office 就是这一档：1 个输出、无 pose 事实）。
//
// ② 的判据历史（T13-A 修正）：旧判据是「plan 节点名子串含 kpt」，而 pose_head 的
// 计划节点名是 IR canonical 名（n36/n37），永远不含 "kpt" 字样 ⇒ 该判据恒不命中。
// 现在改为读 plan.pose_facts（事实来自 matcher，不是从名字猜）。

std::string v3_ints_text(const std::vector<std::int64_t>& v) {
    std::string s = "[";
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (i) s += ",";
        s += std::to_string(v[i]);
    }
    s += "]";
    return s;
}

V3PostShape v3_derive_post_shape(const v3ns::ExecPlan& plan, const v3ns::Ir& ir) {
    V3PostShape s;
    for (const auto& t : ir.tasks) {
        if (t.kind != "kpt") continue;
        s.multitask = true;
        s.basis = "IR tasks[] 声明了 kpt 任务 \"" + t.name + "\"（多任务资产）";
        return s;
    }
    if (plan.pose_facts.present) {
        s.multitask = true;
        s.basis = "命中 IR pose 事实（kpt_channels=" +
                  std::to_string(plan.pose_facts.kpt_channels) + "、kpt_shape=" +
                  v3_ints_text(plan.pose_facts.kpt_shape) + "、head=" +
                  plan.pose_facts.head_node + "）";
        return s;
    }
    if (plan.outputs.size() >= 2) {
        s.multitask = true;
        s.basis = "图输出 " + std::to_string(plan.outputs.size()) + " 个（≥2）";
        return s;
    }
    s.multitask = false;
    s.basis = "IR tasks[] 无 kpt 任务、plan 无 pose 事实、图输出 1 个 ⇒ 单任务 det-only";
    return s;
}


// ── pose 裁剪链后处理（推导得出多任务时走）：head spec 取自 IR task 声明 ──────
// 用户 2026-12-02 三项裁定（方案 §6 T6）：
//   ① 范围 = nms / class_gather / box_gate / temporal 4 步；
//      safety_zone / allowed_offset / risk_grading 需要深度/标定信息（AI 模块与输入
//      图都没有），不进 pose 链；库侧 ProcessorDesc 与实现保留，
//      builtin_processor_chain_spec() 的返回值不动（台账/rule_set_version 不变）。
//   ② 终态化由公共适配层（v3/run/raw_merge.h）做：vision_pass = 有关键点 && 无 veto；
//      不写 priority（不调 grade_priority）；d_to_asparagus / allowed_offset
//      保持 nullopt。
//   ③ 帧级 targets 与 vision_pass 是同一集合 = 通过剩余 veto 的候选数。
// demo 侧只服务「真实多任务资产」：spec 由 IR task 的 head_spec 重建，不硬编码草种表。
bool v3_run_multitask_derived(
    const v3ns::ExecPlan& plan, const V3MergedRaw& merged, v3ns::registry::Registry& reg,
    const v3ns::HeadSpec& spec, const std::vector<std::string>& class_names,
    int frame_index, const std::string& frame_id, int total_frames,
    v3pp::PerStreamStateStore& store, bool verbose,
    std::vector<v3pp::Record>* records_out) {
    (void)plan;
    (void)verbose;
    std::vector<std::string> names = class_names;
    if (names.size() != static_cast<std::size_t>(spec.num_classes)) names.clear();
    auto head_r = v3pp::make_head_binding(spec, names);
    if (!head_r.ok()) {
        LOG_ERROR("[V3 pose] HeadBinding 失败: {}", head_r.message());
        return false;
    }
    // 裁剪链声明 = 调用点参数（不进注册表快照）：
    auto chain_r = v3pp::resolve_processor_chain(
        v3run::pose_processor_chain_spec(), reg);
    if (!chain_r.ok()) {
        LOG_ERROR("[V3 pose] 裁剪链解析失败: {}", chain_r.message());
        return false;
    }
    if (store.stream_count() == 0) {
        auto cr = store.create("v3-demo", total_frames > 0 ? total_frames : -1);
        if (!cr.ok()) {
            LOG_ERROR("[V3 pose] stream 创建失败: {}", cr.message());
            return false;
        }
    }
    const auto cfg = v3pp::default_postprocess_config();
    v3pp::FrameMeta meta;
    meta.frame_id = frame_id;
    meta.frame_index = frame_index;
    meta.timestamp = static_cast<double>(frame_index) / 30.0;
    meta.imgsz = merged.scale_hw.empty()
        ? 0
        : static_cast<std::int64_t>(std::max(merged.scale_hw.front()[0],
                                             merged.scale_hw.front()[1]));
    // [T12-A] pose_crop 段 = 四步裁剪链（v3.pp.nms → class_gather → box_gate → temporal）
    // 的整段 wall；链内部各步属库内处理器，这里只包调用边界，不改链。C9：#if 隔离。
#if MYLIB_V3_E2E_PROFILE
    ::mylib::e2e_profile::scope_timer t_pose_crop("pose_crop",
                                                  static_cast<std::uint64_t>(frame_index));
#endif
    auto doc_r = v3pp::run_postprocess(merged.raw, meta, cfg, head_r.value(),
                                       chain_r.value(), &store, "v3-demo");
#if MYLIB_V3_E2E_PROFILE
    t_pose_crop.stop();
#endif
    if (!doc_r.ok()) {
        LOG_ERROR("[V3 pose] 裁剪链后处理失败: {}", doc_r.message());
        return false;
    }
    v3pp::FrameDocument& doc = doc_r.value();
    // 终态化（没有第 7 步）：veto_reason / vision_pass 由公共适配层写；
    //   priority 不写、d_to_asparagus / allowed_offset 保持 nullopt。
    auto fin = v3run::finalize_pose_records(doc.records);
    if (!fin.ok()) {
        LOG_ERROR("[V3 pose] 记录终态化失败: {}", fin.message());
        return false;
    }
    const auto counts = v3run::count_pose_records(doc.records);
    if (counts.n_targets != counts.n_vision_pass) {
        LOG_ERROR("[V3 pose] 计数口径破坏: targets={} != vision_pass={}",
                  counts.n_targets, counts.n_vision_pass);
        return false;
    }

    // 链上确实没有几何/定档三步（trace 是运行期事实，不是声明表）
    std::string trace;
    if (auto it = doc.diagnostics.find("pipeline.trace"); it != doc.diagnostics.end()) {
        trace = it->second;
    }
    for (const auto& excluded : v3run::pose_chain_excluded_processors()) {
        if (trace.find(excluded) != std::string::npos) {
            LOG_ERROR("[V3 pose] 裁剪链 trace 含被排除的处理器 {}: {}", excluded, trace);
            return false;
        }
    }
    // 字段口径自检：priority 未写（缺省 0）、两个毫米/偏移字段恒 nullopt。
    int frames_seen_max = 0;
    for (const auto& r : doc.records) {
        if (r.priority != 0) {
            LOG_ERROR("[V3 pose] record priority 被写（期望缺省 0）: {}", r.priority);
            return false;
        }
        if (r.d_to_asparagus.has_value() || r.allowed_offset.has_value()) {
            LOG_ERROR("[V3 pose] record 出现了 d_to_asparagus/allowed_offset（链上无第 4/5 步）");
            return false;
        }
        if (!r.is_target && (r.kp.has_value() || r.kp_slot.has_value())) {
            LOG_ERROR("[V3 pose] 作物类记录带了 kp/kp_slot（结构性应为空）");
            return false;
        }
        frames_seen_max = std::max(frames_seen_max, r.temporal_frames_seen);
    }
    // ── 解码契约自检（C7：decode_folded=true ⇒ 禁止再 dfl_decode / 再 sigmoid(vis)）──
    const auto dfl_guard =
        v3pp::check_decode_op(merged.raw, v3pp::DecodeOp::dfl_decode);
    const auto sig_guard =
        v3pp::check_decode_op(merged.raw, v3pp::DecodeOp::sigmoid_vis);
    if (dfl_guard.ok() || sig_guard.ok()) {
        LOG_ERROR("[V3 pose] 解码契约守卫失效（dfl_ok={} sigmoid_ok={}）",
                  dfl_guard.ok() ? 1 : 0, sig_guard.ok() ? 1 : 0);
        return false;
    }
    bool vis_checked = false;
    for (const auto& r : doc.records) {
        if (!r.is_target || !r.kp.has_value() || r.raw_index < 0) continue;
        auto vc = v3pp::check_vis_not_resigmoided(merged.raw, head_r.value(), r.class_id,
                                                  r.raw_index);
        if (!vc.ok()) {
            LOG_ERROR("[V3 pose] vis 不二次 sigmoid 自检失败: {}", vc.message());
            return false;
        }
        vis_checked = true;
        break;
    }
    LOG_INFO("[V3 pose] 解码契约自检: decode_folded={} dfl_guard_rejected=true "
             "sigmoid_guard_rejected=true vis_no_resigmoid={}",
             merged.raw.decode_folded ? "true" : "false",
             vis_checked ? "true" : "false");

    auto diag_or = [&doc](const char* key) -> std::string {
        auto it = doc.diagnostics.find(key);
        return it == doc.diagnostics.end() ? std::string("?") : it->second;
    };

    // [日志降噪] 累计照常（结尾汇总行数据源）；裁剪链口径与逐条候选走 INFO
    //（质量轮需从 demo 日志复核数字与对拍，不能只靠 DEMO_TRACE）。
    ++g_multitask_scope.frames;
    g_multitask_scope.records += static_cast<std::uint64_t>(counts.n_records);
    g_multitask_scope.vetoed += static_cast<std::uint64_t>(counts.n_vetoed_targets);
    g_multitask_scope.crop_records += static_cast<std::uint64_t>(counts.n_crop_records);
    LOG_INFO("[V3 pose] frame={} 裁剪链 trace={}（{} 步：nms/class_gather/box_gate/"
             "temporal；不含 safety_zone/allowed_offset/risk_grading）",
             frame_index, trace, chain_r.value().entries.size());
    LOG_INFO("[V3 pose] frame={} 帧级计数: records={} targets={} vision_pass={} "
             "crop_records={} vetoed_targets={} targets==vision_pass={}",
             frame_index, counts.n_records, counts.n_targets, counts.n_vision_pass,
             counts.n_crop_records, counts.n_vetoed_targets,
             counts.n_targets == counts.n_vision_pass ? "true" : "false");
    LOG_INFO("[V3 pose] frame={} temporal: frames_advanced={} observations={} "
             "single_frame_mode={} temporal_frames_seen(max)={}",
             frame_index, diag_or("step6_temporal_consistency.frames_advanced"),
             diag_or("step6_temporal_consistency.observations"),
             diag_or("step6_temporal_consistency.single_frame_mode"), frames_seen_max);

    const std::size_t kShow = 20;
    for (std::size_t i = 0; i < doc.records.size() && i < kShow; ++i) {
        const auto& r = doc.records[i];
        char kp_buf[96];
        if (r.kp.has_value()) {
            std::snprintf(kp_buf, sizeof(kp_buf), "%.9f,%.9f", (*r.kp)[0], (*r.kp)[1]);
        } else {
            std::snprintf(kp_buf, sizeof(kp_buf), "null");
        }
        char kpc_buf[64];
        if (r.kp_conf.has_value()) {
            std::snprintf(kpc_buf, sizeof(kpc_buf), "%.9f", *r.kp_conf);
        } else {
            std::snprintf(kpc_buf, sizeof(kpc_buf), "null");
        }
        LOG_INFO("[V3 pose-record] frame={} #{} class_id={} class_name={} conf={:.9f} "
                 "bbox=[{:.6f},{:.6f},{:.6f},{:.6f}] kp=[{}] kp_conf={} "
                 "veto_reasons=[{}] vision_pass={} priority={} d_to_asparagus=null "
                 "allowed_offset=null temporal_frames_seen={}",
                 frame_index, i, r.class_id, r.class_name, r.class_conf, r.bbox[0],
                 r.bbox[1], r.bbox[2], r.bbox[3], kp_buf, kpc_buf,
                 r.veto_reason_string(), r.vision_pass ? "true" : "false", r.priority,
                 r.temporal_frames_seen);
    }
    if (doc.records.size() > kShow) {
        LOG_INFO("[V3 pose] 其余 {} 条记录未逐条打印（上限 {}）", doc.records.size() - kShow,
                 kShow);
    }
    if (records_out) *records_out = doc.records;
    return true;
}


double v3_percentile(const std::vector<double>& samples, double q) {
    if (samples.empty()) return 0.0;
    std::vector<double> v = samples;
    std::sort(v.begin(), v.end());
    const double pos = q * static_cast<double>(v.size() - 1);
    const std::size_t lo = static_cast<std::size_t>(pos);
    const std::size_t hi = (lo + 1 < v.size()) ? lo + 1 : lo;
    const double frac = pos - static_cast<double>(lo);
    return v[lo] * (1.0 - frac) + v[hi] * frac;
}

void v3_print_pipeline_stats(const char* arm, int inflight,
                                    const V3PipelineCounters& c) {
    LOG_INFO("[V3 stats] {} 在途={} submitted={} completed={} delivered={} dropped={} "
             "submit_rejected={} 显示循环={} 帧耗时 p50={:.2f}ms p95={:.2f}ms 样本={}",
             arm, inflight, c.submitted, c.completed, c.delivered, c.dropped,
             c.submit_rejected, c.display_loops, v3_percentile(c.frame_ms, 0.50),
             v3_percentile(c.frame_ms, 0.95), c.frame_ms.size());
}


std::string v3_box_label(const std::vector<std::string>& class_names,
                               std::int64_t class_id, double conf) {
    std::string label;
    if (class_id >= 0 && static_cast<std::size_t>(class_id) < class_names.size()) {
        label = class_names[static_cast<std::size_t>(class_id)];
    } else {
        label = "cls" + std::to_string(class_id);
    }
    char conf_buf[16];
    std::snprintf(conf_buf, sizeof(conf_buf), " %.2f", conf);
    label += conf_buf;
    return label;
}

// ── 原始输出 → 绘制数据（合并 + det-only 解码 / 七步后处理）──
bool v3_build_outcome(const v3ns::ExecPlan& plan, const v3ns::Ir& ir,
                             const V3PostShape& shape, const v3ns::HeadSpec* kpt_spec,
                             V3PoseRunState* pose,
                             v3ns::registry::Registry& reg,
                             const std::vector<Tensor>& outputs,
                             const letterbox_meta& meta, std::int64_t canvas_h,
                             std::int64_t canvas_w,
                             const std::vector<std::string>& class_names,
                             const AI::neural_network::ClassEntries& class_entries,
                             double conf_threshold, int frame_index,
                             int total_frames, v3pp::PerStreamStateStore* store,
                             bool verbose, V3FrameOutcome& out) {
    if (outputs.empty()) {
        out.error = "没有输出张量";
        return false;
    }
    const Tensor* det = &outputs.front();
    const Tensor* kpt = nullptr;
    if (shape.multitask && outputs.size() >= 2) {
        // 输出序 = plan.outputs 声明序。布局判定显式按维数（不猜）：
        //   det = 2D 原始拼接 [1, rows*anchors]；kpt = 3D [N,3K,A] 已解码
        //   （真实 pose）或 4D [1,C,H,W] 空间张量（合成 IR 回归）。
        const bool first_is_kpt = outputs[0].shape().size() == 3 ||
                                  outputs[0].shape().size() == 4;
        det = first_is_kpt ? &outputs[1] : &outputs[0];
        kpt = first_is_kpt ? &outputs[0] : &outputs[1];
    }
    // [T12-A] merge_raw 段 = 原始输出拼接（det/pose 两条路径共有的固定成本）。C9：#if 隔离。
#if MYLIB_V3_E2E_PROFILE
    ::mylib::e2e_profile::scope_timer t_merge_raw("merge_raw",
                                                  static_cast<std::uint64_t>(frame_index));
#endif
    auto merged_r = v3run::merge_det_kpt(plan, *det, kpt, meta, canvas_h, canvas_w);
#if MYLIB_V3_E2E_PROFILE
    t_merge_raw.stop();
#endif
    if (!merged_r.ok()) {
        out.error = "原始输出合并失败: " + merged_r.message();
        return false;
    }
    const V3MergedRaw& merged = merged_r.value();
    out.meta = meta;
    out.class_count = static_cast<std::size_t>(merged.nc > 0 ? merged.nc : 0);
    out.has_keypoint_output = (kpt != nullptr);
    // [T13-B] 无 --task 的通用 kpt head spec：IR 无 kpt 任务、但 plan 有 pose 事实时，用
    // 事实 + 运行时 det 输出的权威 nc（merged.nc，此时才可知）构造通用 spec（不是草种表）。
    // [T13-C] LOW-4：原「无键 file-static 缓存」改为本次运行的状态对象（V3PoseRunState）：
    // 线程安全（快路径一次 atomic 读、构造走互斥量且只发生一次）、带 nc 一致性键、生命周期
    // 随本次运行结束（菜单连跑两次不串味）。构造量级仍是「首帧一次」，不是逐帧构造。
    const v3ns::HeadSpec* spec = kpt_spec;
    if (!spec && plan.pose_facts.present && pose != nullptr) {
        if (!pose->spec_ready.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lk(pose->m);
            if (!pose->spec_ready.load(std::memory_order_relaxed)) {
                v3_build_generic_pose_spec_once(plan, merged.nc, class_entries, *pose);
                pose->spec_ready.store(true, std::memory_order_release);
            }
        }
        // C-3 一致性校验：通用 spec 以首帧 merged.nc 为键；后续帧 nc 变了说明「同一运行里
        // 输出布局变了」⇒ 明确错误（绝不静默复用首帧 spec）。
        if (pose->spec_nc > 0 && merged.nc != pose->spec_nc) {
            out.error = "通用 pose spec 的一致性键失配：首帧 nc=" +
                        std::to_string(pose->spec_nc) +
                        " 当前帧 nc=" + std::to_string(merged.nc) + "（不静默复用）";
            out.fatal = true;   // 运行期不可恢复 ⇒ 中止本次运行（不逐帧重复）
            LOG_ERROR("[V3] 通用 pose spec 一致性校验失败: {}", out.error);
            return false;
        }
        if (pose->spec_fatal) {
            // 原因已在构造时打过唯一一行 ERROR；这里只透传「本次运行要中止」。
            out.error = pose->spec_error;
            out.fatal = true;
            return false;
        }
        if (pose->spec_ok) {
            spec = &pose->spec;
        }
        // 否则（C-2）：通用 spec 不可构造（可恢复）⇒ 不中止、不 fail-fast；本次运行只解框，
        // raw 的 kpt 段由 v3_decode_det_only 里的 det 子集视图结构性丢弃（WARN 只打一次）。
    }
    if (shape.multitask && spec && store) {
        std::vector<v3pp::Record> records;
        if (!v3_run_multitask_derived(plan, merged, reg, *spec, class_names,
                                      frame_index, "v3-f" + std::to_string(frame_index),
                                      total_frames, *store, verbose, &records)) {
            out.error = "pose 裁剪链后处理失败";
            return false;
        }
        for (const auto& r : records) {
            outcome_push_pose_record(out, r,
                                     v3_box_label(class_names, r.class_id, r.class_conf));
        }
    } else {
        v3pp::PostprocessConfig cfg = v3pp::default_postprocess_config();
        cfg.nms.conf_threshold = conf_threshold;   // 与「4. 置信度阈值」共用同一份值
        // [T12-A] det_decode 段 = det-only 解码整段（HeadBinding + 原始检查 + decode/NMS）。
        // 与外层 decode_nms 段是嵌套关系（后者只包 decode_detections）。C9：#if 隔离。
#if MYLIB_V3_E2E_PROFILE
        ::mylib::e2e_profile::scope_timer t_det_decode("det_decode",
                                                       static_cast<std::uint64_t>(frame_index));
#endif
        const auto dets = v3_decode_det_only(merged, class_names, cfg, frame_index,
                                             verbose, pose);
#if MYLIB_V3_E2E_PROFILE
        t_det_decode.stop();
#endif
        for (const auto& d : dets) {
            outcome_push_box(out, d.bbox,
                             v3_box_label(class_names, d.class_id, d.class_conf),
                             d.class_id, V3KeypointData{});
        }
    }
    out.ok = true;
    return true;
}

// ── 绘制：最近一次完成的检测框画在当前采集帧上（画面永远不冻结）──
// T4：框色/标签底色按 class 条目数派生的调色板取色（不再固定绿）；关键点只在
// 模型实际产出 kp + 条目非保护 + 条目槽位 >=0 且与模型输出槽位一致时绘制，点位用
// 该类同一颜色；无骨架数据（class_name.txt 无 skeleton）不伪造连线。
void v3_draw_overlay(cv::Mat& frame, const V3FrameOutcome& last,
                     const AI::neural_network::ClassEntries& class_entries,
                     const DisplayPalette& palette) {
    if (!last.ok || last.boxes.empty()) return;
    // 产出帧与当前帧分辨率可能不同（相机重连/双目切换）：按原图尺寸等比映射
    const double sx = (last.meta.orig_w > 0)
        ? static_cast<double>(frame.cols) / static_cast<double>(last.meta.orig_w) : 1.0;
    const double sy = (last.meta.orig_h > 0)
        ? static_cast<double>(frame.rows) / static_cast<double>(last.meta.orig_h) : 1.0;
    for (std::size_t i = 0; i < last.boxes.size(); ++i) {
        const auto& b = last.boxes[i];
        const int x1 = static_cast<int>(b[0] * sx);
        const int y1 = static_cast<int>(b[1] * sy);
        const int x2 = static_cast<int>(b[2] * sx);
        const int y2 = static_cast<int>(b[3] * sy);
        const std::int64_t class_id =
            (i < last.class_ids.size()) ? last.class_ids[i] : std::int64_t{-1};
        const ClassColor color = display_color_for(palette, class_id);
        const cv::Scalar bgr(color.b, color.g, color.r);
        cv::rectangle(frame, cv::Point(x1, y1), cv::Point(x2, y2), bgr, 2);

        // 关键点：位置已是原图像素（与 boxes 同系），按当前帧缩放映射
        if (last.has_keypoint_output && i < last.keypoints.size()) {
            const V3KeypointData& kp = last.keypoints[i];
            if (kp.valid && keypoint_visible(kp.vis) &&
                keypoint_draw_allowed(class_entries, class_id, last.has_keypoint_output,
                                      kp.slot)) {
                const int kx = static_cast<int>(std::lround(kp.x * sx));
                const int ky = static_cast<int>(std::lround(kp.y * sy));
                cv::circle(frame, cv::Point(kx, ky), 5, bgr, cv::FILLED);
                cv::circle(frame, cv::Point(kx, ky), 6, cv::Scalar(0, 0, 0), 1);
            }
        }

        if (i >= last.labels.size()) continue;
        const std::string& label = last.labels[i];
        int baseline = 0;
        const cv::Size ts = cv::getTextSize(label, cv::FONT_HERSHEY_SIMPLEX, 0.5, 1,
                                            &baseline);
        cv::rectangle(frame, cv::Point(x1, y1 - ts.height - baseline - 4),
                      cv::Point(x1 + ts.width, y1), bgr, cv::FILLED);
        cv::putText(frame, label, cv::Point(x1, y1 - baseline - 2),
                    cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 0, 0), 1);
    }
}

// ── GPU 臂流水线：队列在途=3、队满丢最旧、工作线程串行执行单帧 GPU 执行器 ──
// 为什么串行：T10.3 只交付单帧 GPU 执行器（gpu_output_cache_ 每实例可变、不可当帧数据），
// 每帧 GPU 槽/算子实例克隆超出 T10 范围（方案 §10 后续项）⇒ 流水线级 3 帧在途、
// 执行级 inflight=1。相机采集与显示不因此阻塞（采集/显示在主线程，执行在 worker）。

} // namespace app
