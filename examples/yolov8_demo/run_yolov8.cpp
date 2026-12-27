/**
 * @file run_yolov8.cpp
 * @brief 交互式 YOLOv8 实时推理演示程序（中文界面）
 *
 * 从相机采集帧，经 letterbox 预处理后送入 DAG 推理引擎（权重来自训练导出的 ONNX，
 * 网络结构来自训练侧落盘的 <model_name>_config.json），解码检测框并绘制到原图。
 * 双目相机模式下额外对每个检测框区域内做视差中位数后处理，显示 d=<视差值>。
 *
 * 使用 interactive_menu 和 text_input 控件进行交互（界面风格与 train_yolov8 一致）。
 */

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
#include "../../src/AI/neural_network/inference/inference_factory.h"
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

// letterbox 画布边长（与训练侧 DatasetConfig.img_size=640 一致）
static constexpr size_t k_input_size = 640;

// GPU 后端类型（用于选择 GL 或 DX12，与 train_yolov8 同款）
enum class GpuBackendType {
    None,       // CPU
    OpenGL,     // RHI-OpenGL
    DirectX12   // RHI-DX12
};

// 相机类型
enum class CameraKind {
    Rgb,       // RGB 相机
    Depth,     // RealSense 深度相机（Intel RealSense，四路流，深度直出公制米）
    Stereo     // 双目相机（左目 + 公制深度图）
};

// [D1-v2] 推理引擎（demo 层唯一选择面，与 V1/V2 同构的「配置参数 → 推理引擎」）。
// 库头 `enum class InferRev` 仍只表达 V1/V2（不改库头）：选 V1/V2 时映射到
// `RunAppConfig::infer_rev`（只经 create_inference_engine(InferRev) 传给引擎），
// 选 V3 时走「前端 → 编译 → 执行器 → 后处理」的 v3 链路（不是 InferRev 取值）。
enum class DemoEngine {
    V1,        // 库 V1：串行定锚（缺省）
    V2,        // 库 V2：并行流水线
    V3         // 库 v3：编译执行（本文件 V3 分支）
};

/// 引擎名（菜单当前值 / 日志）
static const char* demo_engine_name(DemoEngine e) {
    switch (e) {
        case DemoEngine::V1: return "V1";
        case DemoEngine::V2: return "V2";
        case DemoEngine::V3: return "V3";
        default: return "Unknown";
    }
}

/// 引擎 → InferRev 映射（只有 V1/V2 取值；V3 不走库的 rev 工厂）
static InferRev demo_engine_to_infer_rev(DemoEngine e) {
    return e == DemoEngine::V2 ? InferRev::V2 : InferRev::V1;
}

// ==================== 应用配置结构 ====================

struct RunAppConfig {
    int camera_index = 0;                  // 相机设备索引
    CameraKind camera_kind = CameraKind::Rgb;  // 相机类型
    std::string model_name;                // 模型名称（= res/models/ 下子目录名）
    float conf_threshold = 0.25f;          // 置信度阈值（V1/V2/V3 共用）
    float iou_threshold = 0.45f;           // NMS IoU 阈值
    GpuBackendType gpu_backend = GpuBackendType::None;  // 计算设备（缺省 CPU，GPU 失败回退）
    bool mixed_precision = true;             // 混合精度（fp16 存储，demo 缺省开启；仅 GPU 路径生效）
    bool motion_compensation = true;         // 运动补偿（取结果侧按框速度×延迟外推，缺省开启）
    // [D1-v2] 引擎三选：demo 层唯一选择面。V1/V2 映射到 infer_rev（库头不动）；
    // V3 走 v3 链路，模型/入口/后处理形态/帧数/线程预算/输出目录**不再是配置项**
    // （D1-v3：模型取下面第 3 项 model_name，其余由代码/模型目录/plan 自行判定）。
    DemoEngine engine = DemoEngine::V1;
    // [T7] V1/V2 的推理版本载体：缺省 V1（串行定锚，行为与既有版本一致）。本字段只是
    // demo 层的选择载体，取值只经 create_inference_engine(InferRev) 作为引擎初始化参数
    // 传入（方案 C2：不写 NetworkConfig、不写配置文件、无 CMake 宏、无环境变量开关）。
    // engine 选 V1/V2 时二者保持同步映射（见 demo_engine_to_infer_rev）。
    InferRev infer_rev = InferRev::V1;
};

// ==================== 辅助工具函数 ====================

/// 设备枚举转字符串
static std::string device_to_string(GpuBackendType backend) {
    switch (backend) {
        case GpuBackendType::None: return "CPU";
        case GpuBackendType::OpenGL: return "RHI-OpenGL";
        case GpuBackendType::DirectX12: return "RHI-DX12";
        default: return "Unknown";
    }
}

/// 相机类型转字符串
static std::string camera_kind_to_string(CameraKind kind) {
    switch (kind) {
        case CameraKind::Rgb: return "RGB";
        case CameraKind::Depth: return "深度相机";
        case CameraKind::Stereo: return "双目";
        default: return "Unknown";
    }
}

// ==================== 窗口标题编码转换 ====================

/// highgui 窗口标题 UTF-8 → 系统 ANSI 代码页。
/// Windows 的 Win32 后端把标题直接传给 CreateWindowA（window_w32.cpp L1066，
/// 工程未定义 UNICODE），按 CP_ACP（简中 = GBK）解释；本工程 /utf-8 编译，
/// 字面量是 UTF-8，直接传中文标题会乱码，故传入 HighGUI 前转码。
/// 非 Windows（GTK 后端原生 UTF-8）原样返回。
/// 注意：同一窗口的 namedWindow/imshow/destroyWindow 必须使用同一转换结果。
static std::string win_title_to_ansi(const std::string& utf8) {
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

// ==================== 模型选择 ====================

/// 扫描可用模型（ModelManager::list_models，_best 优先）
static std::vector<ModelManager::ModelInfo> scan_models() {
    ModelManager mgr;
    return mgr.list_models();
}

/// 列出模型目录下的模型名（去重后的目录名，按修改时间已在 list_models 内排序）
static std::vector<std::string> scan_model_names() {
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
static void fill_postprocess_from_config(PostProcessConfig& pcfg,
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
    pcfg.input_h = k_input_size;
    pcfg.input_w = k_input_size;
    pcfg.batch_size = 1;
}

// 按 detect_head 的输入依赖顺序填充各尺度特征图尺寸（letterbox 画布 / stride 推导，
// 不依赖运行时 router）：对 640×640 输入，YOLOv8 三尺度 stride 8/16/32 对应
// 80/40/20。此推导依赖 detect_head 的 in_channels_list 尺度数 == 3（YOLOv8 标准），
// 其他结构请改用 InferenceEngine::detect + 运行时 fill_detect_config（库内路径）。
static void fill_feature_map_sizes(PostProcessConfig& pcfg,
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
            pcfg.feat_h_list.push_back(k_input_size / static_cast<size_t>(s));
            pcfg.feat_w_list.push_back(k_input_size / static_cast<size_t>(s));
        }
        break;
    }
}

// ==================== 临时融合形态文件（RAII） ====================

/// 当前进程号（仅用于临时路径唯一化，跨平台取法）
static long long current_process_id() {
#ifdef _WIN32
    return static_cast<long long>(::_getpid());
#else
    return static_cast<long long>(::getpid());
#endif
}

/// 进程内单调计数器（同一毫秒内多次调用也不重名）
static unsigned long long next_temp_seq() {
    static std::atomic<unsigned long long> seq{0};
    return seq.fetch_add(1, std::memory_order_relaxed);
}

/// 官方直出 ONNX 经 T3 识别器还原后，要落一份「库内融合形态」临时文件再复用
/// engine->load 的既有校验路径。这里一次处理三个隐患：
/// 1) **文件名唯一化**：pid + 系统时钟 + 进程内单调计数器，并放进独立临时子目录，
///    并发/重复运行不会互相覆盖；
/// 2) **RAII 清理**：析构时删除文件与子目录（正常/异常/早退路径统一走析构），
///    删除失败只告警不抛（不影响本次推理结论）；
/// 3) **`temp_directory_path` 的 error_code 必须检查**：取不到临时目录时给出明确
///    原因，绝不把空/无效路径交给 save_recognized_onnx。
class TempFusedOnnx {
public:
    TempFusedOnnx() = default;
    ~TempFusedOnnx() { cleanup(); }

    TempFusedOnnx(const TempFusedOnnx&) = delete;
    TempFusedOnnx& operator=(const TempFusedOnnx&) = delete;

    /// 创建唯一临时子目录并给出 <dir>/<model>_mylib_fused.onnx。
    /// @return false 表示临时目录不可用（err 写明原因），调用方走失败出口
    bool create(const std::string& model_name, std::string& out_path, std::string& err) {
        std::error_code tmp_ec;
        const auto tmp_root = std::filesystem::temp_directory_path(tmp_ec);
        if (tmp_ec) {
            err = "无法获取系统临时目录: " + tmp_ec.message();
            return false;
        }
        const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
        const std::string tag = "mylib_yolov8_fused_" + std::to_string(current_process_id())
            + "_" + std::to_string(stamp) + "_" + std::to_string(next_temp_seq());
        std::error_code dir_ec;
        const auto dir = tmp_root / tag;
        std::filesystem::create_directories(dir, dir_ec);
        if (dir_ec) {
            err = "无法创建临时子目录 " + dir.string() + ": " + dir_ec.message();
            return false;
        }
        dir_ = dir;
        path_ = dir / (model_name + "_mylib_fused.onnx");
        out_path = path_.string();
        return true;
    }

private:
    void cleanup() {
        if (dir_.empty() && path_.empty()) return;
        std::error_code file_ec;
        if (!path_.empty()) std::filesystem::remove(path_, file_ec);
        if (file_ec) {
            LOG_WARN("临时融合形态文件清理失败（不影响本次推理）: {}（{}）",
                     path_.string(), file_ec.message());
        }
        // 子目录是**本对象独占**的唯一路径（pid + 时钟 + 进程内单调计数），因此用
        // remove_all 兜底：写盘失败可能留下半成品/旁路临时文件，单纯 remove(空目录)
        // 会因目录非空而失败、把垃圾留在 %TEMP%。成功/失败/早退路径都由本析构统一收尾。
        std::error_code dir_ec;
        if (!dir_.empty()) std::filesystem::remove_all(dir_, dir_ec);
        if (dir_ec) {
            LOG_WARN("临时融合形态子目录清理失败（不影响本次推理）: {}（{}）",
                     dir_.string(), dir_ec.message());
        }
        path_.clear();
        dir_.clear();
    }

    std::filesystem::path dir_;   // 唯一子目录
    std::filesystem::path path_;  // 融合形态临时文件
};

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
static bool box_depth_median(const cv::Mat& depth,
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
static std::string demo_ansi_to_utf8(const char* s) {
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
static std::filesystem::path v3_path_from_utf8(const std::string& utf8) {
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
static std::string v3_path_to_utf8(const std::filesystem::path& p) {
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

// ==================== 参数配置菜单 ====================

static void config_menu(RunAppConfig& app_cfg) {
    while (true) {
        ui::interactive_menu menu;
        menu.set_title("推理参数配置");
        menu.set_subtitle("选择要修改的参数，ESC 返回主菜单");

        menu.add_item(ui::menu_item(1, "相机位置 (Camera Index)",
            "当前: " + std::to_string(app_cfg.camera_index)));
        menu.add_item(ui::menu_item(2, "相机类型 (Camera Type)",
            "当前: " + camera_kind_to_string(app_cfg.camera_kind)));
        menu.add_item(ui::menu_item(3, "模型选择 (Model)",
            app_cfg.model_name.empty() ? "当前: (未设置)" : "当前: " + app_cfg.model_name));
        menu.add_item(ui::menu_item(4, "置信度阈值 (Conf Threshold)",
            "当前: " + std::to_string(app_cfg.conf_threshold)));
        menu.add_item(ui::menu_item(5, "NMS IoU 阈值 (IoU Threshold)",
            "当前: " + std::to_string(app_cfg.iou_threshold)));
        menu.add_item(ui::menu_item(6, "计算设备 (Device)",
            "当前: " + device_to_string(app_cfg.gpu_backend)));
        menu.add_item(ui::menu_item(7, "混合精度 (Mixed Precision)",
            app_cfg.mixed_precision ? "当前: 开启 (fp16)" : "当前: 关闭"));
        menu.add_item(ui::menu_item(8, "运动补偿 (Motion Compensation)",
            app_cfg.motion_compensation ? "当前: 开启" : "当前: 关闭"));
        // [D1-v2] 引擎三选（demo 层唯一选择面；缺省 V1）。V1/V2 映射到 InferRev；
        // V3 走 v3 链路。D1-v3：V3 **不新增任何配置项**——模型取第 3 项、设备取第 6 项、
        // 混合精度取第 7 项；入口/后处理形态由模型目录与编译后的 plan 自行判定，
        // 帧数固定 3 帧在途、编译预算 = 运行期池核心线程数（见 v3_demo_thread_budget）、无落盘。
        menu.add_item(ui::menu_item(9, "推理引擎 (Engine)",
            std::string("当前: ") + demo_engine_name(app_cfg.engine) +
            (app_cfg.engine == DemoEngine::V1 ? " (缺省)" : "")));
        menu.add_item(ui::menu_item(0, "[返回主菜单]"));

        auto result = menu.run();
        if (result.action != ui::menu_action::selected) break;

        int choice = result.selected_id;
        if (choice == 0) break;

        if (choice == 1) {
            // 相机位置：先列出已探测到的相机索引，供选择；也可手动输入
            const auto& cams = CV::enumerate_cameras();
            ui::interactive_menu cam_menu;
            cam_menu.set_title("选择相机位置");
            if (cams.empty()) {
                cam_menu.add_item(ui::menu_item(-1, "未探测到相机", "可手动输入索引", false));
            } else {
                for (size_t i = 0; i < cams.size(); ++i) {
                    cam_menu.add_item(ui::menu_item(static_cast<int>(i + 1),
                        "相机索引 " + std::to_string(cams[i]),
                        cams[i] == app_cfg.camera_index ? "[已选]" : ""));
                }
            }
            cam_menu.add_item(ui::menu_item(-2, "手动输入索引"));
            cam_menu.add_item(ui::menu_item(0, "[返回]"));

            auto cam_result = cam_menu.run();
            if (cam_result.action == ui::menu_action::selected) {
                if (cam_result.selected_id > 0 &&
                    cam_result.selected_id <= static_cast<int>(cams.size())) {
                    app_cfg.camera_index = cams[cam_result.selected_id - 1];
                    LOG_INFO("已选择相机索引: {}", app_cfg.camera_index);
                } else if (cam_result.selected_id == -2) {
                    std::string val = ui::terminal::input_text("手动输入相机索引:",
                        std::to_string(app_cfg.camera_index));
                    if (!val.empty()) app_cfg.camera_index = std::stoi(val);
                }
            }
        }
        else if (choice == 2) {
            ui::interactive_menu kind_menu;
            kind_menu.set_title("选择相机类型");
            kind_menu.add_item(ui::menu_item(1, "RGB",
                app_cfg.camera_kind == CameraKind::Rgb ? "[已选]" : ""));
            kind_menu.add_item(ui::menu_item(2, "深度相机 (RealSense)",
                app_cfg.camera_kind == CameraKind::Depth
                    ? "[已选]" : "Intel RealSense，深度直出公制米"));
            kind_menu.add_item(ui::menu_item(3, "双目",
                app_cfg.camera_kind == CameraKind::Stereo ? "[已选]" : ""));
            kind_menu.add_item(ui::menu_item(0, "[返回]"));

            auto kind_result = kind_menu.run();
            if (kind_result.action == ui::menu_action::selected) {
                if (kind_result.selected_id == 1) app_cfg.camera_kind = CameraKind::Rgb;
                else if (kind_result.selected_id == 2) app_cfg.camera_kind = CameraKind::Depth;
                else if (kind_result.selected_id == 3) app_cfg.camera_kind = CameraKind::Stereo;
                LOG_INFO("相机类型: {}", camera_kind_to_string(app_cfg.camera_kind));
            }
        }
        else if (choice == 3) {
            auto names = scan_model_names();
            ui::interactive_menu model_menu;
            model_menu.set_title("选择模型");
            if (names.empty()) {
                model_menu.add_item(ui::menu_item(-1, "未找到可用模型",
                    "请先用 train_yolov8 训练模型", false));
            }
            for (size_t i = 0; i < names.size(); ++i) {
                model_menu.add_item(ui::menu_item(static_cast<int>(i + 1), names[i],
                    names[i] == app_cfg.model_name ? "[已选]" : ""));
            }
            model_menu.add_item(ui::menu_item(0, "[返回]"));

            auto model_result = model_menu.run();
            if (model_result.action == ui::menu_action::selected &&
                model_result.selected_id > 0 &&
                model_result.selected_id <= static_cast<int>(names.size())) {
                app_cfg.model_name = names[model_result.selected_id - 1];
                LOG_INFO("已选择模型: {}", app_cfg.model_name);
            }
        }
        else if (choice == 4) {
            std::string val = ui::terminal::input_text("输入置信度阈值 (0~1):",
                std::to_string(app_cfg.conf_threshold));
            if (!val.empty()) app_cfg.conf_threshold = std::stof(val);
        }
        else if (choice == 5) {
            std::string val = ui::terminal::input_text("输入 NMS IoU 阈值 (0~1):",
                std::to_string(app_cfg.iou_threshold));
            if (!val.empty()) app_cfg.iou_threshold = std::stof(val);
        }
        else if (choice == 6) {
            ui::interactive_menu dev_menu;
            dev_menu.set_title("选择计算设备 (Device)");
            dev_menu.set_subtitle("V1/V2 支持 CPU/GL/DX12；V3 的 GPU 路径只认 "
                                  "RHI-DX12（选 GL 时 V3 按 CPU 执行）");
            dev_menu.add_item(ui::menu_item(1, "CPU", "纯 CPU 推理 (SIMD GEMM)"));
            dev_menu.add_item(ui::menu_item(2, "RHI-OpenGL", "OpenGL GPU 加速推理"));
            dev_menu.add_item(ui::menu_item(3, "RHI-DX12", "DirectX 12 GPU 加速推理"));
            dev_menu.add_item(ui::menu_item(0, "[返回]"));

            auto dev_result = dev_menu.run();
            if (dev_result.action == ui::menu_action::selected) {
                if (dev_result.selected_id == 1) app_cfg.gpu_backend = GpuBackendType::None;
                else if (dev_result.selected_id == 2) app_cfg.gpu_backend = GpuBackendType::OpenGL;
                else if (dev_result.selected_id == 3) app_cfg.gpu_backend = GpuBackendType::DirectX12;
            }
        }
        else if (choice == 7) {
            // 混合精度开关（与 train_yolov8 同款子菜单）：fp16 存储，仅 GPU 路径生效
            ui::interactive_menu mp_menu;
            mp_menu.set_title("混合精度 (Mixed Precision)");
            mp_menu.set_subtitle("fp16 存储加速推理，权重与参数梯度保持 fp32；仅 GPU 路径生效");
            mp_menu.add_item(ui::menu_item(1, "开启",
                app_cfg.mixed_precision ? "当前: 开启 (fp16)" : ""));
            mp_menu.add_item(ui::menu_item(2, "关闭",
                app_cfg.mixed_precision ? "" : "当前: 关闭"));
            mp_menu.add_item(ui::menu_item(0, "[返回]"));

            auto mp_result = mp_menu.run();
            if (mp_result.action == ui::menu_action::selected) {
                if (mp_result.selected_id == 1) app_cfg.mixed_precision = true;
                else if (mp_result.selected_id == 2) app_cfg.mixed_precision = false;
                LOG_INFO("混合精度 (Mixed Precision): {}", app_cfg.mixed_precision ? "开启" : "关闭");
                if (app_cfg.mixed_precision && app_cfg.gpu_backend == GpuBackendType::None) {
                    LOG_WARN("当前计算设备为 CPU，混合精度将 no-op（库层仅 GPU 路径生效）");
                }
            }
        }
        else if (choice == 8) {
            // 运动补偿开关（与混合精度同款子菜单样式）：按最近检测框速度线性外推
            ui::interactive_menu mc_menu;
            mc_menu.set_title("运动补偿 (Motion Compensation)");
            mc_menu.set_subtitle("按最近检测框速度线性外推抵消推理延迟，默认开启");
            mc_menu.add_item(ui::menu_item(1, "开启",
                app_cfg.motion_compensation ? "当前: 开启" : ""));
            mc_menu.add_item(ui::menu_item(2, "关闭",
                app_cfg.motion_compensation ? "" : "当前: 关闭"));
            mc_menu.add_item(ui::menu_item(0, "[返回]"));

            auto mc_result = mc_menu.run();
            if (mc_result.action == ui::menu_action::selected) {
                if (mc_result.selected_id == 1) app_cfg.motion_compensation = true;
                else if (mc_result.selected_id == 2) app_cfg.motion_compensation = false;
                LOG_INFO("运动补偿 (Motion Compensation): {}",
                         app_cfg.motion_compensation ? "开启" : "关闭");
            }
        }
        else if (choice == 9) {
            // [D1-v2] 引擎三选（demo 层唯一选择面）。选 V1/V2 时同步映射到
            // infer_rev（库头 InferRev 仍只表达 V1/V2，不改库头）；选 V3 时不走
            // rev 工厂，由「开始推理」分发到 run_v3_demo。
            ui::interactive_menu eng_menu;
            eng_menu.set_title("选择推理引擎 (Engine)");
            eng_menu.set_subtitle("V1=串行定锚（缺省）；V2=并行流水线；"
                                  "V3=v3 编译执行（模型取第 3 项、设备/精度取第 6/7 项；"
                                  "3 帧在途 + 相机实时显示）");
            eng_menu.add_item(ui::menu_item(1, "V1 串行定锚",
                app_cfg.engine == DemoEngine::V1 ? "[已选]" : "缺省"));
            eng_menu.add_item(ui::menu_item(2, "V2 并行流水线",
                app_cfg.engine == DemoEngine::V2 ? "[已选]" : ""));
            eng_menu.add_item(ui::menu_item(3, "V3 编译执行",
                app_cfg.engine == DemoEngine::V3 ? "[已选]" : ""));
            eng_menu.add_item(ui::menu_item(0, "[返回]"));

            auto eng_result = eng_menu.run();
            if (eng_result.action == ui::menu_action::selected) {
                if (eng_result.selected_id == 1) app_cfg.engine = DemoEngine::V1;
                else if (eng_result.selected_id == 2) app_cfg.engine = DemoEngine::V2;
                else if (eng_result.selected_id == 3) app_cfg.engine = DemoEngine::V3;
                if (app_cfg.engine != DemoEngine::V3) {
                    app_cfg.infer_rev = demo_engine_to_infer_rev(app_cfg.engine);
                    LOG_INFO("推理引擎 (Engine): {}（映射 InferRev={}）",
                             demo_engine_name(app_cfg.engine),
                             infer_rev_name(app_cfg.infer_rev));
                } else {
                    LOG_INFO("推理引擎 (Engine): V3（v3 编译执行；设备/精度沿用第 6/7 项）");
                }
            }
        }
    }
}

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
// - V2 = AsyncParallelEngine：缺省 3 帧在途、**保序交付**（按 seq 单调，乱序完成
//   不乱序交付）、满队列丢最旧；[T4] 取回侧改用其**非保序取最新**出口 try_take_latest
//   （只改「交付谁」，准入/派发/统计与保序通道本身零改动）。
//   [T3] 两侧**同形**：V2 也有 `submit_frame(bgr,w,h,frame_id)` 裸帧入口（返回被丢弃
//   帧数，语义同 V1），letterbox 同样在**执行侧**做（AsyncParallelEngine 的专用帧线程内、
//   predict 之前，与 V1 worker 内同一 letterbox_bgr_to_nchw，数值一致）。故本类提交路径
//   是两个引擎的相同调用，提交线程零像素变换；被丢弃的帧不再白做 4.9MB 级变换。
//   画布边长由引擎从 postprocess_config 推导（demo 移交前已写入 k_input_size）。
//   **没有运动补偿** ⇒ 由 run_inference 启动日志明示不生效（不静默）。
//   取回侧一次排干、保留最新一帧，对齐 V1「单槽最新覆盖」的显示语义；
//   [T4] 排干走 **try_take_latest（非保序取最新）**：直接交付在途表中 seq 最大且已完成
//   的帧，前序慢帧不再压住显示端的感知延迟（保序出口 try_take_result 对库内其它调用方
//   语义完全不变，见 async_parallel_engine.h 的两出口说明与手册 §10）。
//
// 滚动性能统计口径：单帧「提交 → 取回」的墙钟耗时，**含解码**（库内 predict =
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
                // [T1] 观测面：AsyncParallelEngine **不暴露**内部引擎（只接管所有权），而
                // ParallelInferenceEngine::stats() 是「闸门是否咬住」的唯一量尺。故在移交
                // 所有权前记下裸指针，静态下转型即可（无需 RTTI，也不重构工厂）。
                //
                // [T1 修复轮 · P2-2] 依赖锚点（改工厂前必读）：
                //   本转型的正确性**完全依赖** src/AI/neural_network/inference/inference_factory.cpp:31
                //   （create_inference_engine 的 case InferRev::V2 ⇒
                //    return std::make_unique<ParallelInferenceEngine>()），
                //   以及 :20 的返回类型 std::unique_ptr<IInferenceEngine>。
                //   ⇒ T2/T3（或任何后续任务）一旦改动该工厂的返回类型 / 给 V2 加包装层 /
                //     改 case V2 的具体类型，**必须同步检查并修改本行**；否则 static_cast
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
            // [T3] V2 补了与 V1 同形的裸帧入口 ⇒ 提交线程**不再**做 letterbox，
            // 只做像素入队（与 :710 的 V1 分支同一调用形态）；letterbox 移到
            // AsyncParallelEngine 的执行侧（专用帧线程内、predict 之前），故被
            // 「满队列丢最旧」丢弃的帧不再白做 4.9MB 级像素变换。
            // 画布边长口径不变：引擎内从 postprocess_config 推导，而 demo 在移交所有权
            // 前已 engine->set_postprocess_config(pcfg)（:1466），其中 pcfg.input_h/w
            // 由 fill_postprocess_from_config 写成 k_input_size（:245-246）⇒ 与循环内
            // compute_letterbox_meta(..., k_input_size) 仍是同一常量、单一事实源。
            return v2_->submit_frame(bgr, width, height, id);
        }
        return v1_->submit_frame(bgr, width, height, id);
    }

    /// 取回一帧结果（循环体改前原句的落点）
    std::optional<Result> try_take_result() {
        if (v2_) {
            // [T4] V2 改走「取最新」出口：先排干保序通道已释放的结果，再反复取
            // 「seq 最大且已完成」的帧——**不再等前序慢帧**。demo 本就只显示最新一帧
            // （对齐 V1 单槽最新覆盖），保序队头的排队等待不该进入显示端的感知延迟：
            // 改前在途 3 时，一帧慢会把已完成的后帧一起压住 ⇒「最新一帧」的
            // submit→take 跳到慢帧量级（P1-2）。
            //
            // [T1] 计数口径不变：本函数取走的每一帧都各 note_take_ 一次 ⇒ 窗口帧数 =
            // 交付帧数；被「只显示最新一帧」跳过的中途帧同样计入吞吐分子。
            // 显示帧按 **seq 最大**判定（保序出口给的 seq 更小，不能用「最后一次取到的」）。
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
    /// 唯一缺口是**不含**刚进 delivery_、尚未被调用方取走的帧
    /// （async_parallel_engine.cpp:419-421 把完成帧移出 in_flight_ 再入队交付）——
    /// 而采样点固定在排干之后，该残差 ≤1，可不计。
    /// ⇒ V1 按「已进入 − 已离开」在 demo 侧自行推算；V2 直接读 in_flight。库层零改动。
    ///
    /// 口径（两臂各自用能精确表达的等价式，语义同为「系统内在途」）：
    ///   · V1：resident = accepted − taken_total_ − dropped_input − dropped_output
    ///       引擎无在途字段。V1 的 dropped_input 必然是**先 accepted 后**被队满丢最旧的帧
    ///       （async_inference_engine.cpp:272-283：先 pop_front 计 dropped，再 push 新帧
    ///       计 accepted）⇒ 必须减去，否则丢弃帧被永久算作在途（实测 submitted=119 /
    ///       dropped_in=104 时虚高可达 100 帧）。dropped_output 同理（结果槽被覆盖）。
    ///       展开即「输入队列长度 + 结果槽占用 + worker 正在 predict 的至多 1 帧」
    ///       （该帧已出队、未落结果槽：async_inference_engine.cpp:182-183 出队，:246 才计
    ///       completed ⇒ 若不补记，本式会少算 1 帧），与直觉一致。
    ///   · V2：resident = in_flight
    ///       [T1 二次修复轮] 旧式 in_flight + (completed − taken_total_ − dropped_output)
    ///       **结构性重复计数**，已删除。推导（对照 async_parallel_engine.cpp）：
    ///       ① release_locked_ :404-405 要求该 seq 恰为 next_deliver_seq_ 且 st==done，
    ///          否则 break ⇒ 前序慢帧挡住时，已完成帧以 st=done **留在 in_flight_ 里**；
    ///       ② in_flight_ 的语义本身已把这类帧算作在途（准入判据 :183 用的就是 in_flight_.size()）；
    ///       ③ 展开 completed = |delivery_| + delivered + dropped_output + |S|
    ///          （S = 卡在 in_flight_ 的 done 帧）⇒ 旧式 = |in_flight_| + |delivery_| + |S|，
    ///          S 被算两次。量化：3 帧在飞、seq0 慢、seq1/2 已完成卡住 ⇒ 采样 5、真实 3，
    ///          高估 67%；
    ///       ④ 且 demo 每轮都 while 排干（run_yolov8.cpp:737-748，采样点紧随其后
    ///          :1614）⇒ 旧式的 in_delivery 项实际测到的基本全是 S，该项几乎全是虚高量。
    ///       现有 stats 里**没有字段能排除 S**，做不到就别保留该项。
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
    //   ① 吞吐     = 交付帧数 / 取回墙钟秒。分子 = 本窗口**实际取走的帧数**（V2 排干
    //                时中途被「只显示最新一帧」丢掉的帧也各自计数，见 try_take_result），
    //                分母 = 首末取回时刻之差（跨 N−1 个取回间隔）⇒ 旧的 N/win_s 与
    //                只记「显示刷新次数」的系统性偏差同时消除。
    //   ② 单帧前向 = InferenceResult::elapsed_ms（引擎内 predict 计时，**不含**入队等待），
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
        // ① 吞吐：fps = (N−1) / (t_last − t_first)。win_begin_ 是本窗口**第一帧取回**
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
            // V1（缺省分支）：与改前**同一行、同一字段顺序、同一行数**；两处口径按 T1 修：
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
// **两个分支都进入本函数**（父会话裁定：T1 质量门「仅新增 exit 统计行」是对 V1 唯一
// 被显式授权的新增形态），但两个来源的归属必须分清，绝不用 0 冒充未测值：
//   · ParallelInferenceEngine::stats() 是 **V2 专有**：V1 路径根本不构造该引擎 ⇒
//     V1 只打一行明确的「未启用」，不存在帧级/节点级/守卫/退化的假 0 值。
//   · core::get_intraop_sched_stats() 是**核心层全局快照**，V1/V2 共用同一套算子与
//     同一个决策器 ⇒ 两分支都照实打印。V1 下 hint<=1（DAG 不声明 num_subtasks）触发
//     决策器零开销面（intraop_scheduler.cpp:891 的 `note_intraop_decision` 入口
//     `if (d.hint <= 1) return;`），decisions 通常为 0——那是**实测真值**，不是缺失，
//     注释里写明如何读它。
//
// 字段名与类型全部按库头文件真实结构打印（parallel_inference_engine.h:109-136、
// intraop_scheduler.h:253-330），不臆造字段：
//   · intraop_sched_stats **有** load_effective 聚合字段（T2 起补齐：
//     `load_effective_mean` / `load_effective_peak` / `load_effective_samples`，
//     intraop_scheduler.h:312-314），故照实打印结构体真实字段，**不再复算快照值**。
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

    // ── A3 归属辨清：拒绝原因 × 算子种类的矩阵（**仅 V2 分支新增**）──────────────
    // 为什么只在 V2 打印：V1 的 DAG 不声明 num_subtasks ⇒ V1 下这三行结构性恒 0
    // （hint<=1 在 `note_intraop_decision` 入口就返回，不进任何计数）。把它加进 V1
    // 分支只会多三行恒 0 的噪声，且违反「V1 输出保持原样」⇒ 故按 V2 分支收口。
    //
    // 读法（每一行都可自证无漏记）：
    //   · `decisions_by_kind` 行：Σ = decisions（按种类拆分决策次数，答「每帧 N 次由谁贡献」）；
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
    // ⚠ 读 load_mean 之前必读：它是**末 kWindowSize(8) 次决策的滑窗尾值，不是稳态均值**。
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
    // load_effective：T2 起结构体**已有**聚合字段（load_effective_mean / _peak /
    // _samples，intraop_scheduler.h:312-314），故照实打印，不再声明「不可得」。
    //   · 该字段来自**独立滑窗**（刻意不与 load 窗混用，见 intraop_scheduler.cpp 的
    //     sched_state::load_effective 注释）：只收「③ 负载段真的执行过」的决策，
    //     hint_off / grain / in_pool_task / env_off / pool_uninit 等早期拒绝档不入样，
    //     否则结构性 0 会把均值拉成无意义值。
    //   · ⚠ 与本行的 load_mean 同一性质：它也是**末 kWindowSize(8) 次此类决策的滑窗尾值**，
    //     不是稳态均值。T6 判 C6 时**不要**用它的均值，而要用下面的峰值与
    //     `peak_inflight_blocks ≤ 池线程数` 这条真判据。
    LOG_INFO("intraop load_effective: 均值={:.3f}（末 kWindowSize=8 次「执行过负载段」的决策"
             "滑窗尾值，非稳态）峰值={:.3f} 样本={}（独立滑窗，不收早期拒绝档）",
             st.load_effective_mean, st.load_effective_peak, st.load_effective_samples);
    // T2 超订防线的真判据：在飞块数峰值 vs 硬门 cap（池线程数 − 1）。
    //   与 peak_blocks 的区别：后者只是单次决策给出的块数（只能证明「被 hint 截断」），
    //   本行才是多帧叠加后的总在飞块数（决策前预留 + 执行期补差额共同维护）。
    //   C6 判据 = peak_inflight_blocks ≤ cap（= 池线程数 − 1，本机 31）；超了就是超订。
    //   ⚠ 不要用「≤ 池线程数(32)」当判据：决策器的硬门 cap 是 threads−1，峰值结构性
    //     ≤ 31 < 32 ⇒ 用 32 作分母这个指示器**永不报警**（bench 侧同类缺陷见 P1-2）。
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
        // ⚠ 本档（进程累计）在多档同进程运行时会被其它档污染；bench 侧已在 intraop 档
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

static void run_inference(RunAppConfig& app_cfg) {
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

    // 5. 加载类别名（非空显示标签；空表/越界显示 cls<id>）
    std::vector<std::string> class_names;
    auto cls_res = mgr.load_class_names(app_cfg.model_name);
    if (cls_res.ok()) {
        class_names = std::move(cls_res.value());
        LOG_INFO("类别名加载成功: {} 类", class_names.size());
    } else {
        LOG_WARN("类别名加载失败: {}（将回退显示 cls<id>）", cls_res.message());
    }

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

    // 7. 打开相机
    std::unique_ptr<CV::CameraBase> camera;
    // 深度来源：双目与 RealSense 都挂到这里，框内深度后处理只认这一个指针，
    // 不按相机类型分支（两种相机的深度都是 CV_32FC1 公制米，无效像素 0.0f）
    CV::CameraBase* depth_ptr = nullptr;
    if (app_cfg.camera_kind == CameraKind::Stereo) {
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
    LOG_INFO("推理循环启动（ESC 退出，异步流水线 queue_depth={}，最新框表模式）...",
             async_opts.input_queue_depth);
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
        if (!camera->get_color_image(frame) || frame.empty()) {
            if (cv::waitKey(30) == 27) break;
            continue;
        }

        // 裸帧提交：像素拷贝入队，letterbox 在 worker 内做（主线程零像素变换）
        (void)async_engine.submit_frame(frame.data, frame.cols, frame.rows);

        // 纯算术推导画布→原图映射供绘制（与 worker 内 letterbox 共享同一
        // compute_letterbox_meta 单一事实源，meta 位级一致）
        letterbox_meta meta = compute_letterbox_meta(frame.cols, frame.rows, k_input_size);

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

                cv::rectangle(frame, cv::Point(x1, y1), cv::Point(x2, y2),
                              cv::Scalar(0, 255, 0), 2);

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
                    cv::Point(x1 + ts.width, y1),
                    cv::Scalar(0, 255, 0), cv::FILLED);
                cv::putText(frame, label, cv::Point(x1, y1 - baseline - 2),
                            cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 0, 0), 1);
            }
        }
        cv::imshow(win_name, frame);

        // [T1 修复轮 · M2/P1-1] 每轮迭代采样一次在途帧数（提交与取回都做完之后）。
        // 用于退出块给出 Little 检查 L 的真实分母（两臂皆采，库层零改动）。
        async_engine.sample_inflight();

        if (cv::waitKey(1) == 27) break;   // ESC 退出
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
    // [T1 修复轮 · M2/P1-1] Little 定律检查的**真实分母**：平均在途帧数（L）。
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

// ==================== V3 分支（D1-v3 · 真 demo：相机 + 实时显示 + 3 帧在途）====================
//
// 用户 2026-11-20 23:30/23:40 人工验收 + 2026-11-21 裁定的 D1-v3 整改（方案 §6 D1 节）：
//
// 1) **V3 零新增配置项**：模型一律取配置面「3. 模型选择」的 `app_cfg.model_name`（目录名，
//    `res/models/<名>`）；入口（ONNX/JSON）由模型目录内是否存在 `<名>_config.json` **自动判定**；
//    后处理形态（单任务/多任务）从**编译后的 plan** 自行推导；帧数不再可配（固定 3 帧在途）；
//    编译预算 = 运行期池核心线程数（`v3_demo_thread_budget`；同机同池配置下可复现）；**不落盘**任何候选。
// 2) **真 demo**：走进真实相机 + imshow 实时显示，提交队列深度 3、队满丢最旧，
//    显示循环按相机帧率继续刷新，**绝不等推理**（核心验收点）。
//    · CPU 臂：`run::Session{max_inflight=1, policy=DeliverPolicy::latest}`（用户
//      2026-11-22 裁定 demo 改 **latency 模式**：1 帧在途才内联执行 ⇒ intraop 生效），
//      `submit()` 逐帧提交、显示循环里 `try_take()` 取最新完成帧；
//    · GPU 臂（DX12，用户 2026-11-21 裁定）：T10.3 只交付**单帧** GPU 执行器
//      （`gpu_output_cache_` 不可当帧数据）⇒ 保持**流水线级** 3 帧在途：队列 3、丢最旧、
//      工作线程**串行**执行 `GpuExecSession::run_frame`（执行 inflight=1），显示不阻塞。
//      每帧 GPU 槽/算子实例克隆超出 T10 范围，登记为后续项（方案 §10）。
//    · GPU 臂 `compare_per_node=false`：逐节点 CPU 参考对拍属**测试职能**，已迁到
//      `tests/ai/neural_network/v3/test_v3_acceptance.cpp`（`--device dx12`）；demo 只打印
//      `gpu_nodes/cpu_nodes/回退计数/帧耗时`。
// 3) **测试职能迁出**（用户 2026-11-21 裁定）：T5 合成多任务 IR、nc=4 草种表七步后处理、
//    时序计数、结构化候选落盘、显式 `--entry`、`--threads`、`--out`、逐节点对拍全部迁到
//    tests 下的无人值守验收目标 `test_v3_acceptance`（probe 风格、不进 ctest、EXCLUDE_FROM_ALL）。
// 4) **相机不可用不静默**：日志告警后回退确定性合成输入（或 `--image` 图片）继续跑
//    （无实时画面），并写明「本次无相机」；相机采集循环不因推理慢而阻塞。
//
// 边界：V1/V2 分支零改动；V3 只用库公共头（不改库）；demo 数字只作「本次运行实况」，
// 不参与三臂对拍、不作比值来源。

// 编译预算 = **运行期池核心线程数**（用户 2026-11-21 裁定，口径变更；定义见文件末尾
// v3_demo_thread_budget）：既进 bitmap/plan_hash，也**是单节点列块并行上限**——derive_bitmap 里
// blocks = min(ceil(cost/kGrain), budget)（exec_plan.cpp:156-158），固定 4 会把 conv 压到 4 路；
// 可复现口径改为「同机同池配置下可复现」，台账 041c8bda42cf7007 限定为 tests `--threads 4`。
static int v3_demo_thread_budget();
// GPU 流水线的队列深度（T10.3 只有单帧 GPU 执行器 ⇒ 3 帧在途靠 V3GpuPipe 队列承载）
static constexpr int kDemoV3Inflight = 3;
// CPU 臂在途上限 = 1（用户 2026-11-22 裁定：demo 的 CPU 臂改 **latency 模式**）。
// 理由：执行器的内联执行只在 max_inflight==1（且 inline_policy=auto_single_frame，缺省）时
// 开启（executor.cpp:432-437）⇒ 3 帧在途时节点全走池任务派发、实测 nodes_inlined=0，
// sopts.inline_intraop 空转。单帧在途 + 内联 ⇒ 算子内 intraop 提示真正生效。
static constexpr int kDemoV3CpuInflight = 1;
// 无相机（回退合成输入/图片）时跑的帧数 = 一个在途窗口，跑完回菜单
static constexpr int kDemoV3FallbackFrames = 3;
// 台账基线：ONNX office + budget=4 + 合成输入的帧校验和（旧 demo 基线，十进制）。
// ★ 日志里写作 `0x12695833469466058055` 是**历史格式**：message/fmt 的 `{:016x}` 不解析 x
//   类型符、按十进制输出（include/message/fmt/message_fmt.h:190-199 只走 to_string）。
//   为保持台账字符串可对照，打印格式不改；比较用本常量（十进制真值）。
static constexpr std::uint64_t kDemoV3BaselineChecksum = 12695833469466058055ull;  // T11-D c2f 融合后重定基线（旧值 9427604722699381522 作废）；T9 CBS 融合缺省开后重定（旧值 15335827622202720576 作废）

struct V3DemoOptions {
    // 模型：配置面「3. 模型选择」的目录名（res/models/<名>）；空 ⇒ 缺省 yolov8n-office
    std::string model = "yolov8n-office";
    // 真实图片输入（CLI `--image`）；空 ⇒ 相机（菜单）或确定性合成输入（CLI）
    std::string image;
    // 相机（菜单路径 = 真 demo）：打开真实摄像机 + imshow 实时显示，ESC 退出；
    // 相机不可用 ⇒ 告警 + 回退合成/图片输入（无实时画面），本次跑 kDemoV3FallbackFrames 帧
    bool use_camera = false;
    int camera_index = 0;
    CameraKind camera_kind = CameraKind::Rgb;
    // 总帧数上限：>0 = 跑满 N 帧后返回；<=0 = 相机实时直到 ESC（菜单缺省）
    int frames = kDemoV3FallbackFrames;
    double conf_threshold = 0.25;          // 与配置面「4. 置信度阈值」同一份值
    // 设备与混合精度：直接复用配置面第 6/7 项的同一份字段（V3 不另造开关）
    //   · None      ⇒ run::Session（库内并行执行器，CPU）
    //   · DirectX12 ⇒ run::GpuExecSession（V3 GPU 计划；失败逐节点回退 CPU）
    //   · OpenGL    ⇒ V3 GPU 计划只认 DX12 ⇒ 明确按 CPU 执行（不静默冒充 GPU）
    GpuBackendType device = GpuBackendType::None;
    bool mixed_precision = true;           // 混合精度：对应 GpuExecOptions::fp16（仅 DX12 生效）
    // [T6] 可选任务/草种表配置（UTF-8 JSON；CLI `--task <路径>`）。真实 pose 资产
    // 的类别-关键点绑定（保护作物/打击作物、slot 顺序）是**配置事实**，不在图上；
    // 空 ⇒ 不 attach（office det-only 路径与改动前逐字节一致）。
    std::string task_config;
    // [T6] 可选：T1 确定性 letterbox 张量（.npy [1,3,H,W]）。给了就用它当输入
    // （几何仍取 --image 的 letterbox meta），用于与 python 侧同输入对拍。
    std::string npy_input;
};

static uint64_t v3_tensor_checksum(const Tensor& t) {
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
static bool v3_load_npy_f32(const std::string& path, std::vector<float>& data,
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

static Tensor v3_synthetic_input(std::size_t channels, std::size_t h, std::size_t w) {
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
static v3f::WeightBundle v3_bundle_from_dag(const v1rt::DAGBuildResult& dag,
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

static const v3ns::Value* v3_find_value(const v3ns::ExecPlan& plan,
                                        const std::string& name) {
    for (const auto& v : plan.values) {
        if (v.name == name) return &v;
    }
    return nullptr;
}

// ── Session::stats() 退出打印（C16 字段全量，含每节点块数 / 交付策略 / 在途帧）──
static void v3_print_session_stats(const v3ns::ExecPlan& plan,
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
// D1-v3：V3 **不新增任何配置项**。模型取「3. 模型选择」的 model_name（目录名，空 ⇒ 日志说明
// 后用缺省 yolov8n-office）；设备/混合精度取第 6/7 项同一份字段；帧数固定 3 帧在途（菜单
// 走相机实时直到 ESC：frames=0）；入口/后处理形态/编译预算都不从配置面来（代码判定 / 池核心线程数）。
static V3DemoOptions v3_options_from_config(const RunAppConfig& c) {
    V3DemoOptions o;
    o.model = c.model_name;                // 空 ⇒ run_v3_demo 内说明并取缺省
    o.use_camera = true;                   // 菜单路径 = 真 demo：真实相机 + 实时显示
    o.camera_index = c.camera_index;
    o.camera_kind = c.camera_kind;
    o.frames = 0;                          // 0 = 相机实时直到 ESC（相机不可用 ⇒ 回退固定帧数）
    o.conf_threshold = c.conf_threshold;   // 与 V1/V2 共用「4. 置信度阈值」
    o.device = c.gpu_backend;              // CPU / RHI-OpenGL / RHI-DX12
    o.mixed_precision = c.mixed_precision; // fp16 = GpuExecOptions::fp16（仅 DX12 生效）
    return o;
}

// ── V3 GPU 执行器（T10.3）逐帧报告：路由/回退/精度计数 ─────────────────────
// [日志降噪] 三行 INF 收进 DEMO_TRACE（逐帧泛洪源）；逐节点回退的 WARN 保留
//（异常面，不属 inf 泛洪）；函数返回本帧回退数，供退出期回退汇总累计。
// 设备自证（adapter/feature_level/fp16/compute_queue）由会话构造后一次性打印；
// 这里补「GPU 节点数 / 回退计数 / fp16 档」的运行期事实，回退节点逐条给确定性原因。
// **注意**：demo 的 `GpuExecOptions::compare_per_node = false`（逐节点 CPU 参考对拍属测试
// 职能，已迁 tests/test_v3_acceptance 的 `--device dx12`）⇒ 本函数不再统计对拍行；帧耗时
// 由调用方计时打印。**不得**把 `gpu_output_cache_` 当帧数据（gpu_backend.md §5）。
static int v3_print_gpu_frame_report(int frame, bool fp16_on,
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
static void v3_print_gpu_totals(const v3run::GpuExecSession& s) {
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
//   - det 侧仍是**未解码**的 1D 原始拼接（每尺度 [cls(nc), reg(4*reg_max)]，按
//     block_order），由适配层做 8 行 DFL + ×stride + anchor 中心合成 + cls sigmoid；
//   - kpt 侧按「张量维数 + 计划里 pose_head 的 decode_folded」显式判定：
//       3D [N,3K,A] + decode_folded=true ⇒ 已解码（letterbox 像素、vis 已 sigmoid）
//                                          按 anchor 列直接取（真实 pose 路径，C7）；
//       4D [1,C,H,W]                    ⇒ 空间张量逐像素 gather（合成 IR 回归路径）；
//       其它维数 / 与 decode_folded 矛盾  ⇒ 确定性 failure（不猜布局）。
using V3MergedRaw = v3run::MergedRaw;


// ── det-only 后处理口径：只做第 1 步 NMS + decode，其余步骤 not_applicable ──
static v3ns::HeadSpec v3_det_only_spec(std::int64_t nc) {
    v3ns::HeadSpec spec;
    spec.kind = "det";
    spec.num_classes = nc;
    spec.reg_max = 16;
    spec.class_species.assign(static_cast<std::size_t>(nc), -1);  // 全类别无关键点
    return spec;
}

// ── [T13-C] 一次运行内的 pose 相关运行状态（取代 T13-B 的无键 file-static 缓存）────
// LOW-4 修复：旧实现用无键的 `static std::optional<HeadSpec>` + `static std::string`
// 缓存通用 pose spec——既非线程安全，又会在换了模型/改了 nc 时**静默复用**上一份 spec。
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

// [T13-C] 通用 pose spec 的**一次性**构造（调用方持 V3PoseRunState::m，并负责置
// spec_ready）。失败分两类（C-1/C-2 的分界就在这里）：
//   * 运行期不可恢复（nc 非法 ⇒ 后续任何帧都不可能构造）⇒ 一行 LOG_ERROR + spec_fatal，
//     由调用方中止本次运行（非零退出）；
//   * 其余构造失败（IR pose 事实与运行时输出对不上，属可恢复）⇒ 一行 LOG_WARN，交给
//     det 子集兜底（只解框、kpt 段结构性丢弃），绝不每帧重复、也不中止运行。
static void v3_build_generic_pose_spec_once(const v3ns::ExecPlan& plan, std::int64_t nc,
                                            V3PoseRunState& st) {
    st.spec_nc = nc;
    if (nc <= 0) {
        st.spec_fatal = true;
        st.spec_error = "运行时 det 输出 nc=" + std::to_string(nc) + " 非法（必须 > 0）";
        LOG_ERROR("[V3] 通用 pose spec 不可构造（运行期不可恢复 ⇒ 中止本次运行）: {}",
                  st.spec_error);
        return;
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
static DetOnlyScope g_det_only_scope;

// ── [日志降噪] multitask 逐帧结构化候选累计（退出汇总行引用）───────────────────
struct MultitaskScope {
    std::uint64_t frames = 0;
    std::uint64_t records = 0;
    std::uint64_t vetoed = 0;
    std::uint64_t crop_records = 0;
};
static MultitaskScope g_multitask_scope;

// det-only 解码：返回 NMS 后的检测框（原图像素），不落盘（D1-v3：demo 无结构化输出）。
// verbose=false（实时模式超过前 3 帧）只打一行摘要，不逐条打印候选（防日志洪泛）。
// [日志降噪] 逐帧行（口径/not_applicable/逐条候选）全部收进 DEMO_TRACE：缺省关闭。
static std::vector<v3pp::Detection> v3_decode_det_only(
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
    // 结构条件成立 ⇒ 只解框：用 det_only_view 截出 det 段（kpt 段整体丢弃，**不是阈值
    // 过滤**）。首次一行 WARN，之后静默（C4）。不触发时零开销（不进这段）。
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
    // #if 隔离，关闭态下**被包的语句本身一字未改**（没有 lambda/变量重构）。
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

// ── 后处理形态自动推导（V3 零新增配置项：不再有「单任务/多任务」开关）──────────
// 判据（按优先级，逐条打印依据与结论；推导不出 ⇒ 按单任务）：
//   ① IR `tasks[]` 声明了 `kpt` 任务（多任务资产：task 配置带草种表/关键点任务）；
//   ② plan 暴露的 IR pose 事实（matcher 算出的 kpt_channels / kpt_shape 经 IR
//      pose_head 节点参数搬到 plan.pose_facts；det-only 图为 present=false）；
//   ③ 图输出 ≥ 2（det + 其它任务各自的输出）；
// 三者皆不满足 ⇒ 单任务 det-only（office 就是这一档：1 个输出、无 pose 事实）。
//
// ② 的判据历史（T13-A 修正）：旧判据是「plan 节点名子串含 `kpt`」，而 pose_head 的
// 计划节点名是 IR canonical 名（n36/n37），永远不含 "kpt" 字样 ⇒ 该判据恒不命中。
// 现在改为读 plan.pose_facts（事实来自 matcher，不是从名字猜）。
struct V3PostShape {
    bool multitask = false;
    std::string basis;   // 推导依据（日志原文）
};

static std::string v3_ints_text(const std::vector<std::int64_t>& v) {
    std::string s = "[";
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (i) s += ",";
        s += std::to_string(v[i]);
    }
    s += "]";
    return s;
}

static V3PostShape v3_derive_post_shape(const v3ns::ExecPlan& plan, const v3ns::Ir& ir) {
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
//   ① 范围 = nms / class_gather / box_gate / temporal **4 步**；
//      safety_zone / allowed_offset / risk_grading 需要深度/标定信息（AI 模块与输入
//      图都没有），**不进** pose 链；库侧 ProcessorDesc 与实现保留，
//      builtin_processor_chain_spec() 的返回值不动（台账/rule_set_version 不变）。
//   ② 终态化由公共适配层（v3/run/raw_merge.h）做：vision_pass = 有关键点 && 无 veto；
//      **不写 priority**（不调 grade_priority）；d_to_asparagus / allowed_offset
//      保持 nullopt。
//   ③ 帧级 targets 与 vision_pass 是**同一集合** = 通过剩余 veto 的候选数。
// demo 侧只服务「真实多任务资产」：spec 由 IR task 的 head_spec 重建，不硬编码草种表。
static bool v3_run_multitask_derived(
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
    // ★ 裁剪链声明 = 调用点参数（不进注册表快照）：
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
    // ★ 终态化（没有第 7 步）：veto_reason / vision_pass 由公共适配层写；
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

    // [日志降噪] 累计照常（结尾汇总行数据源）；裁剪链口径与逐条候选**走 INFO**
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

static double v3_percentile(const std::vector<double>& samples, double q) {
    if (samples.empty()) return 0.0;
    std::vector<double> v = samples;
    std::sort(v.begin(), v.end());
    const double pos = q * static_cast<double>(v.size() - 1);
    const std::size_t lo = static_cast<std::size_t>(pos);
    const std::size_t hi = (lo + 1 < v.size()) ? lo + 1 : lo;
    const double frac = pos - static_cast<double>(lo);
    return v[lo] * (1.0 - frac) + v[hi] * frac;
}

static void v3_print_pipeline_stats(const char* arm, int inflight,
                                    const V3PipelineCounters& c) {
    LOG_INFO("[V3 stats] {} 在途={} submitted={} completed={} delivered={} dropped={} "
             "submit_rejected={} 显示循环={} 帧耗时 p50={:.2f}ms p95={:.2f}ms 样本={}",
             arm, inflight, c.submitted, c.completed, c.delivered, c.dropped,
             c.submit_rejected, c.display_loops, v3_percentile(c.frame_ms, 0.50),
             v3_percentile(c.frame_ms, 0.95), c.frame_ms.size());
}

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

static std::string v3_box_label(const std::vector<std::string>& class_names,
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
static bool v3_build_outcome(const v3ns::ExecPlan& plan, const v3ns::Ir& ir,
                             const V3PostShape& shape, const v3ns::HeadSpec* kpt_spec,
                             V3PoseRunState* pose,
                             v3ns::registry::Registry& reg,
                             const std::vector<Tensor>& outputs,
                             const letterbox_meta& meta, std::int64_t canvas_h,
                             std::int64_t canvas_w,
                             const std::vector<std::string>& class_names,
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
        // 输出序 = plan.outputs 声明序。布局判定**显式按维数**（不猜）：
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
                v3_build_generic_pose_spec_once(plan, merged.nc, *pose);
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
            out.boxes.push_back(r.bbox);
            out.labels.push_back(v3_box_label(class_names, r.class_id, r.class_conf));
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
            out.boxes.push_back(d.bbox);
            out.labels.push_back(v3_box_label(class_names, d.class_id, d.class_conf));
        }
    }
    out.ok = true;
    return true;
}

// ── 绘制：最近一次完成的检测框画在当前采集帧上（画面永远不冻结）──
static void v3_draw_overlay(cv::Mat& frame, const V3FrameOutcome& last) {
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
        cv::rectangle(frame, cv::Point(x1, y1), cv::Point(x2, y2),
                      cv::Scalar(0, 255, 0), 2);
        if (i >= last.labels.size()) continue;
        const std::string& label = last.labels[i];
        int baseline = 0;
        const cv::Size ts = cv::getTextSize(label, cv::FONT_HERSHEY_SIMPLEX, 0.5, 1,
                                            &baseline);
        cv::rectangle(frame, cv::Point(x1, y1 - ts.height - baseline - 4),
                      cv::Point(x1 + ts.width, y1), cv::Scalar(0, 255, 0),
                      cv::FILLED);
        cv::putText(frame, label, cv::Point(x1, y1 - baseline - 2),
                    cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 0, 0), 1);
    }
}

// ── GPU 臂流水线：队列在途=3、队满丢最旧、工作线程**串行**执行单帧 GPU 执行器 ──
// 为什么串行：T10.3 只交付单帧 GPU 执行器（`gpu_output_cache_` 每实例可变、不可当帧数据），
// 每帧 GPU 槽/算子实例克隆超出 T10 范围（方案 §10 后续项）⇒ **流水线级** 3 帧在途、
// 执行级 inflight=1。相机采集与显示不因此阻塞（采集/显示在主线程，执行在 worker）。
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
// 「单块节点」内联到**调用等待接口的线程**上执行（executor.cpp take_common :685-694 先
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
                // 有界等待到本帧交付：内联节点就是在这段 take_common 里由**本 worker** 执行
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

static bool run_v3_demo(const V3DemoOptions& opt) {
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

    // ── 模型：配置面「3. 模型选择」的目录名（D1-v3：V3 零新增配置项）──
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

    // ── 入口自动判定（D1-v3：不再有 ONNX/JSON 开关）──
    const std::filesystem::path legacy_cfg =
        model_dir / v3_path_from_utf8(model + "_config.json");
    const bool has_legacy_cfg = std::filesystem::exists(legacy_cfg);
    const std::string entry = has_legacy_cfg ? "json" : "onnx";
    LOG_INFO("[V3] 入口自动判定: {} —— 依据: 模型目录 {} 内{} {}"
             "（存在 ⇒ JSON 旧版兼容路径；不存在 ⇒ ONNX 主路径）",
             entry, v3_path_to_utf8(model_dir),
             has_legacy_cfg ? "存在" : "不存在", v3_path_to_utf8(legacy_cfg));

    v3f::FrontendResult fr;
    std::string entry_note;
    v3f::FrontendDiagnostics diag;

    if (entry == "onnx") {
        auto file = mgr.resolve_model_file(model, "onnx");
        if (!file.ok()) {
            LOG_ERROR("[V3] 未找到模型 ONNX 权重: {}", file.message());
            return false;
        }
        auto r = v3f::lower_onnx_file(file.value(), &reg, &diag);
        if (!r.ok()) {
            LOG_ERROR("[V3] ONNX lowering 失败: {}", r.message());
            for (const auto& u : diag.unrecognized) {
                LOG_ERROR("[V3]   未识别节点: {} ({}) — {}", u.name, u.op_type, u.reason);
            }
            return false;
        }
        fr = std::move(r).value();
        entry_note = "标准 ONNX 直接 lowering 到 IR（主路径，不落盘中间 ONNX）";
        LOG_INFO("[V3] 入口=onnx：{}；源图节点 {}、被规则消费 {}、未识别 {}；"
                 "IR nodes={} outputs={}",
                 v3_path_to_utf8(file.value()), diag.source_nodes, diag.consumed_nodes,
                 diag.unrecognized.size(), fr.ir.nodes.size(), fr.ir.outputs.size());
    } else {
        // JSON 旧版配置：模型目录内 <名>_config.json（入口判定已在上面取证存在）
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
        entry_note = "JSON+ONNX 旧版兼容（非主路径）";
        LOG_INFO("[V3] 入口=json（旧版兼容）：{}；operators={} connections={} "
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
        // 沿用 `.string()` 的既有往返，勿改成 UTF-8 字符串）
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

    // 编译（IR 唯一真源 → ExecPlan）。**编译预算 = 运行期池核心线程数**（用户 2026-11-21 裁定：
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
                     "spec 来源=通用（由 IR pose 事实构造，nc 取自运行时 det 输出），"
                     "按多任务七步管线执行",
                     plan.pose_facts.kpt_channels, v3_ints_text(plan.pose_facts.kpt_shape),
                     plan.pose_facts.head_node);
        } else {
            LOG_WARN("[V3] 推导出多任务但 IR 未给出可解析的 kpt head spec ⇒ 按单任务 det-only "
                     "执行（推导不出按单任务）");
        }
    }

    // ── [T13-C] 启动期 fail-fast（C-1 / MED-3 修复）─────────────────────────────
    // pose 事实自相矛盾（kpt_channels<=0、kpt_shape 不是 {K,3}、kpt_channels != 3*K）
    // 在**启动期**即可判定 ⇒ 一行 ERROR + 非零退出，绝不进入执行循环，也绝不留给逐帧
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
    // CPU（缺省）：run::Session（T4 并行执行器）—— **max_inflight=1 + latest**（latency 模式，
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
        // 逐节点 CPU 参考对拍属**测试职能**（已迁 tests/test_v3_acceptance 的 --device dx12）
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

    // ── 输入源：相机（每帧 letterbox）＞ --image（一次 letterbox 后复用）＞ 合成 ──
    std::unique_ptr<CV::CameraBase> camera;
    bool live_display = false;
    if (opt.use_camera) {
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
        LOG_INFO("[V3] 输入源: 真实相机（索引 {}，{}）—— 实时显示，ESC 退出",
                 opt.camera_index, camera_kind_to_string(opt.camera_kind));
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

    // ── 类别名（绘制标签；缺失/越界回退 cls<id>）──
    std::vector<std::string> class_names;
    if (auto cls = mgr.load_class_names(model); cls.ok()) {
        class_names = std::move(cls.value());
    }
    LOG_INFO("[V3] 类别名: {} 个", class_names.size());

    // ── 运行：CPU 臂在途 1 帧（latency）/ GPU 臂 3 帧、显示不阻塞 ───────────────
    v3pp::PerStreamStateStore store;   // 多任务时序计数（有状态第 6 步）
    V3PipelineCounters ctr;
    V3FrameOutcome last;               // 最近一次完成的检测框（绘制用）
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
        LOG_INFO("[V3] 实时显示已启动（ESC 退出）：采集/显示由相机帧率驱动，"
                 "在途={} 帧、显示不等推理（{}）", inflight_hint,
                 session ? "CPU 臂：推理在 worker 线程，相机循环不碰 Session"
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
            synthetic_input && entry == "onnx" && model == "yolov8n-office";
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
                              opt.conf_threshold, frame_index, store_seq_len,
                              run_multitask ? &store : nullptr, verbose, out)) {
            if (out.fatal) {
                // [T13-C] 运行期不可恢复错误：ERROR 已在 build_outcome 里打过**唯一**一行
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
        // [日志降噪] 检出计数（结尾 det-only/多任务汇总行的数据源；move 前记）
        det_total += out.boxes.size();
        if (!out.boxes.empty()) ++det_frames_with;
        last = std::move(out);
    };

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
            // 主线程整段**不调用**任何 Session 接口（submit 会派发、try_take/wait_take 会
            // 内联执行）⇒ 相机节奏与推理耗时彻底解耦；推理慢时丢「待推理帧」而非阻塞采集。
            V3CpuPipe pipe(*session);
            LOG_INFO("[V3] CPU 臂 异步泵已启动：主线程=采集/显示，worker=submit+wait_take"
                     "（内联节点在 worker 上执行）⇒ 相机刷新不再被推理阻塞");
            int frame_index = 0;
            while (true) {
                // [T13-C] C-1：运行期不可恢复错误已置中止标志 ⇒ 退出循环（不再逐帧重试）
                if (pose_state.aborted.load(std::memory_order_relaxed)) break;
                cv::Mat frame;                 // 本轮相机帧（显示 + letterbox 用）
                if (!camera->get_color_image(frame) || frame.empty()) {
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
                // ③ 用**当前相机帧** + 最近一次完成结果刷新：显示不等推理，画面永不冻结。
                //    局限（如实说明）：异步 ⇒ 框来自更早若干帧，最大滞后 ≈ 1 帧推理耗时。
                //    若显示层要「同帧叠加」，需 worker 把该帧原图一并回传（每帧多拷贝一张
                //    BGR），本 demo 不做，故此处只保证「画面实时、框可滞后一帧」。
                v3_draw_overlay(frame, last);
                cv::imshow(win_name, frame);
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
                if (cv::waitKey(1) == 27) break;   // ESC 退出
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
            // 循环体内既有的 live_display 分支在此因此恒假：**为让有限帧路径逐行为原样**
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
                cv::Mat frame;                 // 本轮采集帧（仅相机模式有效）
                bool have_frame = false;
                if (live_display) {
                    if (!camera->get_color_image(frame) || frame.empty()) {
                        if (cv::waitKey(30) == 27) break;
                        continue;
                    }
                    have_frame = true;
                }
                // latency 模式（在途上限 1）下：非实时路径先把在途帧取完再提交，否则每帧提交都
                // 撞背压（V3R1008）⇒ `--frames N` 实际只跑 1 帧；实时路径仍「绝不阻塞、丢最新」。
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
                    v3_draw_overlay(frame, last);
                    cv::imshow(win_name, frame);
                    ++ctr.display_loops;
                    if (ctr.display_loops % 60 == 0) {
                        const auto live = session->stats();
                        ctr.completed = live.frames_completed;
                        ctr.dropped = live.frames_dropped;
                        // [日志降噪] 周期统计行收进日志门；循环后的终态统计照打
                        if (DEMO_TRACE_ON())
                            v3_print_pipeline_stats("CPU 实时", kDemoV3CpuInflight, ctr);
                    }
                    if (cv::waitKey(1) == 27) break;   // ESC 退出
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
                if (!camera->get_color_image(frame) || frame.empty()) {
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
                v3_draw_overlay(frame, last);
                cv::imshow(win_name, frame);
                ++ctr.display_loops;
                if (ctr.display_loops % 60 == 0) {
                    ctr.completed = pipe.completed();
                    ctr.dropped = pipe.dropped();
                    // [日志降噪] 周期统计行收进日志门；循环后的终态统计照打
                    if (DEMO_TRACE_ON())
                        v3_print_pipeline_stats("GPU 实时", kDemoV3Inflight, ctr);
                }
                if (cv::waitKey(1) == 27) break;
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
    // 原因已在上游打过**唯一**一行 ERROR；这里只补一行「中止」说明，绝不重复原错误。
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
    LOG_INFO("[V3] 入口口径: {}（{}）", run_multitask ? "multitask（plan 推导）" : entry,
             entry_note);
    LOG_INFO("[V3] ===== V3 分支运行结束（本次运行实况，不参与对拍） =====");
    // [T12-A] 计时收尾：刷盘 + 分段汇总打到 stderr（关闭态空展开；漏走此路径时
    // 由 recorder 的 atexit 兜底，已记录的原始行不会丢）。
    MYLIB_E2E_CLOSE();
    return true;
}

// ==================== 主菜单 ====================

// [D1-v2] 「开始推理」按引擎分发：V1/V2 ⇒ run_inference（映射到 infer_rev）；
// V3 ⇒ run_v3_demo（RunAppConfig → V3DemoOptions，设备/精度一并传下去）。
// 主菜单回到 V1/V2 原形态（1 开始推理 / 2 配置参数 / 0 退出），引擎三选在配置项里。
static void start_inference(RunAppConfig& app_cfg) {
    if (app_cfg.engine == DemoEngine::V3) {
        LOG_INFO("[菜单] 开始推理：引擎=V3（v3 编译执行；设备={}，混合精度={}）",
                 device_to_string(app_cfg.gpu_backend),
                 app_cfg.mixed_precision ? "fp16" : "fp32");
        const V3DemoOptions opt = v3_options_from_config(app_cfg);
        (void)run_v3_demo(opt);
        return;
    }
    app_cfg.infer_rev = demo_engine_to_infer_rev(app_cfg.engine);
    run_inference(app_cfg);
}

static void main_menu(RunAppConfig& app_cfg) {
    while (true) {
        ui::interactive_menu menu;
        menu.set_title("YOLOv8 实时推理工具");
        menu.set_subtitle("选择操作");

        std::string status = std::string("引擎: ") + demo_engine_name(app_cfg.engine) +
                             " | 设备: " + device_to_string(app_cfg.gpu_backend) +
                             (app_cfg.mixed_precision ? " | 混合精度: fp16"
                                                      : " | 混合精度: fp32");
        if (app_cfg.engine == DemoEngine::V3) {
            status += " | V3 模型: " +
                      (app_cfg.model_name.empty() ? std::string("(缺省 yolov8n-office)")
                                                  : app_cfg.model_name) +
                      " | 在途: CPU 1 帧(latency) / GPU 3 帧（相机实时）";
        } else {
            status += " | 模型: " +
                      (app_cfg.model_name.empty() ? std::string("(未设置)")
                                                  : app_cfg.model_name);
        }
        status += " | 相机: " + std::to_string(app_cfg.camera_index) + " (" +
                  camera_kind_to_string(app_cfg.camera_kind) + ")";
        menu.add_item(ui::menu_item(1, "开始推理", status));
        menu.add_item(ui::menu_item(2, "配置参数", "修改推理参数"));
        menu.add_item(ui::menu_item(0, "退出"));

        auto result = menu.run();
        if (result.action != ui::menu_action::selected) break;

        switch (result.selected_id) {
            case 1: start_inference(app_cfg); break;
            case 2: config_menu(app_cfg); break;
            case 0: return;
        }
    }
}

// ==================== 主函数 ====================

// V3 无人值守入口的用法（D1-v3：CLI 只留「跑起来」所需；测试职能已迁 tests）
static void v3_print_usage() {
    LOG_INFO("用法: run_yolov8 [--v3] [--engine v1|v2|v3] [--model <名>] [--image <路径>]");
    LOG_INFO("                  [--frames N] [--conf X] [--help]");
    LOG_INFO("  --v3            进入 V3 引擎分支（CLI 不打开相机/窗口，用合成输入或 --image）");
    LOG_INFO("  --engine v1|v2|v3  选引擎分支：v3 = 同 --v3；v1/v2 = 不进 V3、退回交互菜单");
    LOG_INFO("  --model <名>    res/models/ 下模型目录名（缺省 yolov8n-office；不接受路径/文件名）");
    LOG_INFO("  --image <路径>  用真实图片输入（缺省确定性合成输入，两次运行逐字节一致）");
    LOG_INFO("  --frames N      总帧数（缺省 3；仍走同一条在途流水线——CPU 1 帧 latency / "
             "GPU 3 帧，不是串行整帧循环）");
    LOG_INFO("  --conf X        det-only 解码的 NMS 置信度门（缺省 0.25）");
    LOG_INFO("  --task <路径>   真实 pose 的任务/草种表配置（UTF-8 JSON）；不给 ⇒ 不 attach"
             "（det-only 路径与改动前一致）");
    LOG_INFO("  --npy-input <路径>  [取证] T1 确定性 letterbox 张量 .npy（与 --image 同几何；"
             "与 python 对拍用）");
    LOG_INFO("  --help          打印本用法");
    LOG_INFO("  入口判定: 模型目录内存在 <名>_config.json ⇒ JSON 旧版兼容；否则 ONNX 主路径"
             "（无 --entry 开关）");
    LOG_INFO("  编译预算: 运行期池核心线程数（budget 进 bitmap/plan_hash，且是单节点列块并行"
             "上限；同机同池配置下可复现；无 --threads）");
    LOG_INFO("  无落盘: demo 不写结构化候选 JSON（结构化落盘见 tests 的 test_v3_acceptance "
             "--out）");
    LOG_INFO("  无参数启动      交互菜单：1 开始推理 / 2 配置参数 / 0 退出；「配置参数 → 9 推理引擎」"
             "三选 V1/V2/V3");
    LOG_INFO("                  菜单选 V3 后用真实相机 + 实时显示（在途 CPU 1 / GPU 3 帧，ESC 退出）；"
             "模型取「3. 模型选择」，设备/精度取第 6/7 项");
}

// 解析 V3 无人值守参数的三态结果：ok = 继续执行；help = 只打印用法（退出码 0）；
// usage_error = 参数被明确拒绝（已删开关/非法取值/未知参数，退出码 2，与成功可区分）
enum class V3ArgParse { ok, help, usage_error };

static V3ArgParse parse_v3_args(int argc, char** argv, bool& v3_mode, V3DemoOptions& opt) {
    // 先按 ACP → UTF-8 归一（窄 argv 是 ANSI 代码页，不是 UTF-8；见上面的说明）
    std::vector<std::string> args;
    args.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i) args.push_back(demo_ansi_to_utf8(argv[i]));
    for (int i = 1; i < argc; ++i) {
        const std::string a = args[static_cast<std::size_t>(i)];
        auto need_value = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                LOG_ERROR("[V3] 参数 {} 缺少取值", name);
                return nullptr;
            }
            return args[static_cast<std::size_t>(++i)].c_str();
        };
        if (a == "--v3") {
            v3_mode = true;
        } else if (a == "--engine") {
            const char* v = need_value("--engine");
            if (!v) return V3ArgParse::usage_error;
            if (std::string(v) == "v3") v3_mode = true;
            else if (std::string(v) == "v1" || std::string(v) == "v2") v3_mode = false;
            else {
                LOG_ERROR("[V3] --engine 只支持 v1|v2|v3");
                return V3ArgParse::usage_error;
            }
        } else if (a == "--model") {
            const char* v = need_value("--model");
            if (!v) return V3ArgParse::usage_error;
            const std::string model_dir = v;
            // --model 只接受 res/models/ 下的**目录名**。路径输入（分隔符或 .onnx 后缀）
            // 会被当成目录名去拼，报错误导 ⇒ 明确拒绝并给替代入口。
            const bool has_sep = model_dir.find_first_of("/\\") != std::string::npos;
            const bool onnx_suffix =
                model_dir.size() > 5 &&
                model_dir.compare(model_dir.size() - 5, 5, ".onnx") == 0;
            if (has_sep || onnx_suffix) {
                LOG_ERROR("[V3] --model 只接受 res/models/ 下的模型目录名（如 "
                          "yolov8n-office），不能传路径/文件名：{}", model_dir);
                LOG_ERROR("[V3] 图片请用 --image <路径>；模型目录请放到 "
                          "examples/yolov8_demo/res/models/<目录名>/ 下，再用 --model "
                          "<目录名> 指定");
                return V3ArgParse::usage_error;
            }
            opt.model = v;
        } else if (a == "--image") {
            const char* v = need_value("--image");
            if (!v) return V3ArgParse::usage_error;
            opt.image = v;
        } else if (a == "--frames" || a == "--conf") {
            const char* v = need_value(a.c_str());
            if (!v) return V3ArgParse::usage_error;
            // 严格数值解析（修复轮）：整串必须被消费（无前导空白/尾随垃圾），再做区间校验；
            // 不合法 ⇒ usage_error（退出码 2），不再静默降级成 1 / 0.0 后当作成功跑完。
            if (v[0] != '\0' && v[0] != ' ' && v[0] != '\t' && v[0] != '\r' && v[0] != '\n') {
                char* end = nullptr;
                if (a == "--frames") {
                    const long n = std::strtol(v, &end, 10);
                    if (end == v + std::strlen(v) && n >= 1 && n <= 1000000) {
                        opt.frames = static_cast<int>(n);
                        continue;
                    }
                } else {
                    const double d = std::strtod(v, &end);
                    if (end == v + std::strlen(v) && d >= 0.0 && d <= 1.0) {
                        opt.conf_threshold = d;
                        continue;
                    }
                }
            }
            LOG_ERROR("[V3] --frames/--conf 取值非法: \"{}\"（frames 要求 1..1000000 整数；"
                      "conf 要求 0..1）", v);
            return V3ArgParse::usage_error;
        } else if (a == "--task") {
            // [T6] 真实 pose 的任务/草种表配置（UTF-8 JSON）：类别-关键点绑定是配置
            // 事实（保护作物/打击作物、slot 顺序），图上没有。缺省不给 ⇒ 不 attach。
            const char* v = need_value("--task");
            if (!v) return V3ArgParse::usage_error;
            opt.task_config = v;
        } else if (a == "--npy-input") {
            // [T6] T1 确定性 letterbox 张量（与 python 对拍用；几何仍取 --image）
            const char* v = need_value("--npy-input");
            if (!v) return V3ArgParse::usage_error;
            opt.npy_input = v;
        } else if (a == "--help" || a == "-h") {
            v3_print_usage();
            return V3ArgParse::help;
        } else if (a == "--entry" || a == "--threads" || a == "--out" || a == "--multitask") {
            // D1-v3 用户 2026-11-21 裁定：这三类职能迁到 tests/test_v3_acceptance；
            // demo CLI 不再接受，明确指向替代入口（不静默忽略，避免假通过）。
            LOG_ERROR("[V3] {} 已从 demo CLI 移除（D1-v3）：入口自动判定 / demo 编译预算取池核心"
                      "线程数（不接受 --threads）/ demo 无落盘 / 多任务由 plan 推导", a);
            LOG_ERROR("[V3] 需要显式入口/线程预算/结构化落盘/多任务合成用例，请用 "
                      "tests 目标 test_v3_acceptance（--entry/--threads/--out/--multitask）");
            return V3ArgParse::usage_error;
        } else {
            LOG_ERROR("[V3] 未知参数: {}（--help 查看用法）", a);
            return V3ArgParse::usage_error;
        }
    }
    return V3ArgParse::ok;
}

int main(int argc, char** argv) {
    // 初始化网络库（HTTP 下载需要）
    network::network_init net_init;

    // 初始化线程池（自适应硬件核心数；相机采集/推理依赖；V3 Session 也要求已初始化）
    auto& pool = thread::get_pool();
    if (!pool.is_initialized()) {
        pool.init();  // 使用默认参数：core_threads = hardware_concurrency()
    }

    if (argc > 1) {
        bool v3_mode = false;
        V3DemoOptions v3opts;
        switch (parse_v3_args(argc, argv, v3_mode, v3opts)) {
            case V3ArgParse::help: return 0;              // --help：用法已打印，退出码 0
            case V3ArgParse::usage_error: return 2;       // 已删开关/非法参数：与成功可区分
            case V3ArgParse::ok: break;
        }
        if (v3_mode) {
            return run_v3_demo(v3opts) ? 0 : 1;
        }
        // 非 --v3 参数（如仅 --engine v1）：退回原交互菜单
    }

    RunAppConfig app_cfg;
    main_menu(app_cfg);
    return 0;
}

// ── 编译预算取值（定义放在文件末尾：不改动上文任何行号，避免手册 file:line 锚点位移）──
// 用户 2026-11-21 裁定：budget 不只是 plan_hash 口径——`derive_bitmap()` 里
// `blocks = min(ceil(cost/kGrain), budget)`（src/AI/neural_network/v3/compile/exec_plan.cpp:156-158、
// clamp 1..64 见 :127-131），故 budget 同时是**单节点列块并行上限**；固定 4 把 conv 压到 4 路。
// 取值链：thread::get_pool().core_threads()（本机 init 缺省 = default_core_threads() = 32）
//        → std::thread::hardware_concurrency() → 4，再 clamp 到 1..64（与 clamp_budget 一致）。
static int v3_demo_thread_budget() {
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
