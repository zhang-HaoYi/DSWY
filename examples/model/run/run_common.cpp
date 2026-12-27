// examples/model/run/run_common.cpp
// 推理侧公共辅助实现：相机类型转字符串、窗口标题/路径转码、模型扫描、检测元数据填充、
// 临时融合形态文件（RAII）、框内深度中位数、编码与路径助手。

#include "run/run_common.h"

#include "app_config.h"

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

// ==================== 临时融合形态文件辅助（原 run_yolov8.cpp 文件级） ====================

/// 当前进程号（仅用于临时路径唯一化，跨平台取法）
long long current_process_id() {
#ifdef _WIN32
    return static_cast<long long>(::_getpid());
#else
    return static_cast<long long>(::getpid());
#endif
}

/// 进程内单调计数器（同一毫秒内多次调用也不重名）
unsigned long long next_temp_seq() {
    static std::atomic<unsigned long long> seq{0};
    return seq.fetch_add(1, std::memory_order_relaxed);
}

/// 相机类型转字符串
std::string camera_kind_to_string(CameraKind kind) {
    switch (kind) {
        case CameraKind::Rgb: return "RGB";
        case CameraKind::Depth: return "深度相机";
        case CameraKind::Stereo: return "双目";
        default: return "Unknown";
    }
}

// ==================== 窗口标题/路径编码转换 ====================

/// UTF-8 字节 → 系统 ANSI 代码页（Windows，简中 = GBK）。
/// Windows 上一批窄接口按 CP_ACP 解释入参字节：OpenCV MSMF 视频后端打开文件
///（cap_msmf.cpp 用 MultiByteToWideChar(CP_ACP) 解路径）与 highgui 的
/// CreateWindowA（window_w32.cpp L1066，工程未定义 UNICODE）同理。本工程
/// /utf-8 编译，内部通道（TUI 输入、config JSON、argv 入口）统一 UTF-8，
/// 直传这些窄接口会按 ACP 解错字节（视频打开失败 / 标题乱码），故在边界前
/// 统一转码。非 Windows（原生 UTF-8）原样返回；转码失败时返回原串兜底不抛。
std::string path_utf8_to_acp(const std::string& utf8) {
#ifdef _WIN32
    if (utf8.empty()) return utf8;
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(),
                                   static_cast<int>(utf8.size()), nullptr, 0);
    if (wlen <= 0) return utf8;
    std::wstring wstr(static_cast<size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(),
                        static_cast<int>(utf8.size()), wstr.data(), wlen);
    int alen = WideCharToMultiByte(CP_ACP, 0, wstr.c_str(), wlen,
                                   nullptr, 0, nullptr, nullptr);
    if (alen <= 0) return utf8;
    std::string astr(static_cast<size_t>(alen), '\0');
    WideCharToMultiByte(CP_ACP, 0, wstr.c_str(), wlen,
                        astr.data(), alen, nullptr, nullptr);
    return astr;
#else
    return utf8;
#endif
}

/// highgui 窗口标题 UTF-8 → 系统 ANSI 代码页。
/// 转换机制同 path_utf8_to_acp（同一 UTF-8→ACP 单一实现）；注意同一窗口的
/// namedWindow/imshow/destroyWindow 必须使用同一转换结果，保证窗口身份键一致。
std::string win_title_to_ansi(const std::string& utf8) {
    return path_utf8_to_acp(utf8);
}

// ==================== 模型选择 ====================

/// 扫描可用模型（ModelManager::list_models，_best 优先）
std::vector<ModelManager::ModelInfo> scan_models() {
    ModelManager mgr;
    return mgr.list_models();
}

/// 列出模型目录下的模型名（去重后的目录名，按修改时间已在 list_models 内排序）
std::vector<std::string> scan_model_names() {
    std::vector<std::string> names;
    for (const auto& info : scan_models()) {
        if (std::find(names.begin(), names.end(), info.name) == names.end()) {
            names.push_back(info.name);
        }
    }
    return names;
}

// ==================== 检测元数据手动填充 ====================

// fill_detect_config 不是必须的（见 post_processor.md §7）：元数据来源明确时手动填
// PostProcessConfig 效果一样。此处从 config.json 读出的 NetworkConfig（detect_head
// params）直接填充，不依赖运行时张量（InferenceEngine::predict 不做 fill_detect_config，
// 见 inference_engine.cpp L547-557 只按 post_config_ 解码）。
void fill_postprocess_from_config(PostProcessConfig& pcfg,
                                         const NetworkConfig& net_cfg) {
    for (const auto& op : net_cfg.operators) {
        if (op.type != "detect_head") continue;
        // num_classes（已由训练侧 resolve 为 int，此处再兜底解析一次）
        auto nc_it = op.params.find("num_classes");
        if (nc_it != op.params.end()) {
            if (auto* p = std::any_cast<int>(&nc_it->second)) pcfg.num_classes = *p;
            else if (auto* p = std::any_cast<double>(&nc_it->second)) pcfg.num_classes = static_cast<int>(*p);
            else if (auto* p = std::any_cast<std::string>(&nc_it->second)) {
                try { pcfg.num_classes = std::stoi(*p); } catch (...) {}
            }
        }
        // reg_max
        auto rm_it = op.params.find("reg_max");
        if (rm_it != op.params.end()) {
            if (auto* p = std::any_cast<int>(&rm_it->second)) pcfg.reg_max = *p;
            else if (auto* p = std::any_cast<double>(&rm_it->second)) pcfg.reg_max = static_cast<int>(*p);
        }
        // block_order
        auto bo_it = op.params.find("block_order");
        if (bo_it != op.params.end()) {
            if (auto* p = std::any_cast<std::string>(&bo_it->second)) pcfg.block_order = *p;
        }
        break;
    }
    // 输入图像空间尺寸（letterbox 画布边长）
    pcfg.input_h = kInputSize;
    pcfg.input_w = kInputSize;
    pcfg.batch_size = 1;
}

// 按 detect_head 的输入依赖顺序填充各尺度特征图尺寸（letterbox 画布 / stride 推导，
// 不依赖运行时 router）：对 640×640 输入，YOLOv8 三尺度 stride 8/16/32 对应
// 80/40/20。此推导依赖 detect_head 的 in_channels_list 尺度数 == 3（YOLOv8 标准），
// 其他结构请改用 InferenceEngine::detect + 运行时 fill_detect_config（库内路径）。
void fill_feature_map_sizes(PostProcessConfig& pcfg,
                                   const NetworkConfig& net_cfg) {
    for (const auto& op : net_cfg.operators) {
        if (op.type != "detect_head") continue;
        auto it = op.params.find("strides");
        std::vector<int> strides;
        if (it != op.params.end()) {
            if (auto* p = std::any_cast<std::vector<int>>(&it->second)) strides = *p;
        }
        if (strides.empty()) strides = {8, 16, 32};  // YOLOv8 默认三尺度 stride
        for (int s : strides) {
            if (s <= 0) continue;
            pcfg.feat_h_list.push_back(kInputSize / static_cast<size_t>(s));
            pcfg.feat_w_list.push_back(kInputSize / static_cast<size_t>(s));
        }
        break;
    }
}

// ==================== 框内深度中位数后处理 ====================

/// 检测框区域内深度中位数（保留 z > 0 的有效深度；无有效深度返回 false）
///
/// 单位口径：双目（StereoCamera 默认内参有效，默认就出米）与 RealSense 都输出
/// 公制米、无效像素都是 0.0f，故本函数是两者共用的单一路径，判据统一为 z > 0，
/// 不按相机类型分支。
///
/// 注意：本 demo 全程不调用 set_calibration，双目不会退回视差模式。若将来在此处
/// 把标定清零退回视差（单位变为像素、无效哨兵为 -1000.0f），本函数的判据与标签
/// 单位必须同步改回视差口径，不能直接复用。
bool box_depth_median(const cv::Mat& depth,
                             int x1, int y1, int x2, int y2,
                             float& median_out) {
    if (depth.empty() || depth.type() != CV_32FC1) return false;
    const int W = depth.cols, H = depth.rows;
    const int cx1 = std::max(0, std::min(x1, W - 1));
    const int cy1 = std::max(0, std::min(y1, H - 1));
    const int cx2 = std::max(0, std::min(x2, W - 1));
    const int cy2 = std::max(0, std::min(y2, H - 1));
    if (cx2 <= cx1 || cy2 <= cy1) return false;

    std::vector<float> vals;
    vals.reserve(static_cast<size_t>(cx2 - cx1) * static_cast<size_t>(cy2 - cy1));
    for (int y = cy1; y < cy2; ++y) {
        const float* row = depth.ptr<float>(y);
        for (int x = cx1; x < cx2; ++x) {
            float z = row[x];
            if (z > 0.0f) vals.push_back(z);   // 保留 z > 0 有效深度（米）
        }
    }
    if (vals.empty()) return false;

    // 中位数（抗噪：优于均值，避免个别极端深度值污染结果）
    size_t mid = vals.size() / 2;
    std::nth_element(vals.begin(), vals.begin() + mid, vals.end());
    median_out = vals[mid];
    if (vals.size() % 2 == 0 && mid > 0) {
        // 偶数个取中间两值平均（标准中位数定义）
        float upper = *std::max_element(vals.begin(), vals.begin() + mid);
        median_out = (vals[mid] + upper) / 2.0f;
    }
    return true;
}

// ==================== 编码/路径助手（菜单、CLI 与 V3 装配共用） ====================

// 进程命令行/菜单文本（窄字节）→ UTF-8。MSVC 的窄 argv 按 ANSI 代码页（简中 = GBK）
// 解码 CreateProcessW 的宽命令行，直接当 UTF-8 用会把「文档」等中文路径写坏
// （实测 --out 会创建 E:\�ĵ� 目录）。故先把每个 argv 按 ACP → 宽 → UTF-8。
std::string demo_ansi_to_utf8(const char* s) {
#ifdef _WIN32
    const int wlen = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
    if (wlen <= 1) return std::string(s);
    std::wstring w(static_cast<std::size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_ACP, 0, s, -1, w.data(), wlen);
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), wlen - 1,
                                      nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string(s);
    std::string u(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), wlen - 1, u.data(), n, nullptr,
                        nullptr);
    return u;
#else
    return std::string(s);
#endif
}

// UTF-8 字符串 → 宽路径。Windows 上 std::filesystem::path(std::string) 按 ANSI
// 代码页解释；本仓路径含中文（E:\文档\...），直接窄构造会在 create_directories 的
// 编码转换处失败/abort。故显式按 UTF-8 转宽。
std::filesystem::path v3_path_from_utf8(const std::string& utf8) {
#ifdef _WIN32
    if (utf8.empty()) return std::filesystem::path();
    const int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(),
                                         static_cast<int>(utf8.size()), nullptr, 0);
    if (wlen <= 0) return std::filesystem::path(utf8);
    std::wstring w(static_cast<std::size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()),
                        w.data(), wlen);
    return std::filesystem::path(w);
#else
    return std::filesystem::path(utf8);
#endif
}

// 宽路径 → UTF-8（仅用于日志；避免 path::string() 的 ANSI 转换异常）
std::string v3_path_to_utf8(const std::filesystem::path& p) {
#ifdef _WIN32
    const std::wstring& w = p.native();
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(),
                                      static_cast<int>(w.size()), nullptr, 0,
                                      nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()),
                        s.data(), n, nullptr, nullptr);
    return s;
#else
    return p.string();
#endif
}

} // namespace app
