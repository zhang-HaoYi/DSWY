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
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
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
#include "AI/neural_network/v3/run/processors/builtin_processors.h"
#include "AI/neural_network/v3/run/processors/decode.h"
#include "AI/neural_network/v3/run/processors/pipeline.h"
#include "AI/neural_network/v3/run/processors/postprocess_types.h"
#include "AI/neural_network/v3/run/processors/stream_state.h"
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
    Depth,     // 深度相机（库无 RGB-D 实现，菜单中禁用）
    Stereo     // 双目相机（左目 + 视差图）
};

// ==================== 应用配置结构 ====================

struct RunAppConfig {
    int camera_index = 0;                  // 相机设备索引
    CameraKind camera_kind = CameraKind::Rgb;  // 相机类型
    std::string model_name;                // 模型名称（= res/models/ 下子目录名）
    float conf_threshold = 0.25f;          // 置信度阈值
    float iou_threshold = 0.45f;           // NMS IoU 阈值
    GpuBackendType gpu_backend = GpuBackendType::None;  // 计算设备（缺省 CPU，GPU 失败回退）
    bool mixed_precision = true;             // 混合精度（fp16 存储，demo 缺省开启；仅 GPU 路径生效）
    bool motion_compensation = true;         // 运动补偿（取结果侧按框速度×延迟外推，缺省开启）
    // [T7] 推理引擎版本：缺省 V1（串行定锚，行为与既有版本一致）。本字段只是 demo 层的
    // 选择载体，取值只经 create_inference_engine(InferRev) 作为引擎初始化参数传入
    // （方案 C2：不写 NetworkConfig、不写配置文件、无 CMake 宏、无环境变量开关）。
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

// ==================== 双目视差中位数后处理 ====================

/// 检测框区域内视差中位数（滤除 <=0 无效视差；无有效视差返回 false）
static bool box_disparity_median(const cv::Mat& disparity,
                                 int x1, int y1, int x2, int y2,
                                 float& median_out) {
    if (disparity.empty() || disparity.type() != CV_32FC1) return false;
    const int W = disparity.cols, H = disparity.rows;
    const int cx1 = std::max(0, std::min(x1, W - 1));
    const int cy1 = std::max(0, std::min(y1, H - 1));
    const int cx2 = std::max(0, std::min(x2, W - 1));
    const int cy2 = std::max(0, std::min(y2, H - 1));
    if (cx2 <= cx1 || cy2 <= cy1) return false;

    std::vector<float> vals;
    vals.reserve(static_cast<size_t>(cx2 - cx1) * static_cast<size_t>(cy2 - cy1));
    for (int y = cy1; y < cy2; ++y) {
        const float* row = disparity.ptr<float>(y);
        for (int x = cx1; x < cx2; ++x) {
            float d = row[x];
            if (d > 0.0f) vals.push_back(d);   // 滤除 <=0 无效视差
        }
    }
    if (vals.empty()) return false;

    // 中位数（抗噪：优于均值，避免个别极端视差值污染结果）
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
        // [T7] 引擎选择入口（demo 层唯一选择面；缺省 V1）
        menu.add_item(ui::menu_item(9, "推理引擎 (InferRev)",
            std::string("当前: ") + infer_rev_name(app_cfg.infer_rev) +
            (app_cfg.infer_rev == InferRev::V1 ? " (缺省)" : "")));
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
            kind_menu.add_item(ui::menu_item(2, "深度相机",
                "库无 RGB-D 实现，暂不可用", false));
            kind_menu.add_item(ui::menu_item(3, "双目",
                app_cfg.camera_kind == CameraKind::Stereo ? "[已选]" : ""));
            kind_menu.add_item(ui::menu_item(0, "[返回]"));

            auto kind_result = kind_menu.run();
            if (kind_result.action == ui::menu_action::selected) {
                if (kind_result.selected_id == 1) app_cfg.camera_kind = CameraKind::Rgb;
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
            // [T7] 推理引擎选择：这是 rev 的唯一选择入口（菜单），选定值随后只经
            // create_inference_engine(InferRev) 作为引擎初始化参数传入（方案 C2）。
            ui::interactive_menu rev_menu;
            rev_menu.set_title("选择推理引擎 (InferRev)");
            rev_menu.set_subtitle("V1=串行定锚（缺省，行为与既有版本一致）；"
                                  "V2=并行流水线（多帧在途，相机场景对比用）");
            rev_menu.add_item(ui::menu_item(1, "V1 串行定锚",
                app_cfg.infer_rev == InferRev::V1 ? "[已选]" : "缺省"));
            rev_menu.add_item(ui::menu_item(2, "V2 并行流水线",
                app_cfg.infer_rev == InferRev::V2 ? "[已选]" : ""));
            rev_menu.add_item(ui::menu_item(0, "[返回]"));

            auto rev_result = rev_menu.run();
            if (rev_result.action == ui::menu_action::selected) {
                if (rev_result.selected_id == 1) app_cfg.infer_rev = InferRev::V1;
                else if (rev_result.selected_id == 2) app_cfg.infer_rev = InferRev::V2;
                LOG_INFO("推理引擎 (InferRev): {}", infer_rev_name(app_cfg.infer_rev));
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
            // 只做像素入队（与 :678 的 V1 分支同一调用形态）；letterbox 移到
            // AsyncParallelEngine 的执行侧（专用帧线程内、predict 之前），故被
            // 「满队列丢最旧」丢弃的帧不再白做 4.9MB 级像素变换。
            // 画布边长口径不变：引擎内从 postprocess_config 推导，而 demo 在移交所有权
            // 前已 engine->set_postprocess_config(pcfg)（:1390），其中 pcfg.input_h/w
            // 由 fill_postprocess_from_config 写成 k_input_size（:213-214）⇒ 与循环内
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
    ///       ④ 且 demo 每轮都 while 排干（run_yolov8.cpp:705-716，采样点紧随其后
    ///          :1538）⇒ 旧式的 in_delivery 项实际测到的基本全是 S，该项几乎全是虚高量。
    ///       现有 stats 里**没有字段能排除 S**，做不到就别保留该项。
    ///       口径注：采样固定在 try_take_result 排干之后（run_yolov8.cpp:705-716 → :1538），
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
        // 「最新」沿用改前语义：未配对到提交时间戳的帧按 0 计（V1 数值因此位级不变）
        win_last_ms_ = (lat_ms >= 0.0) ? lat_ms : 0.0;
        if (lat_ms >= 0.0) {
            win_sum_ms_ += lat_ms;             // 未配对帧贡献 0，与改前累加口径一致
            win_lat_ms_.push_back(lat_ms);     // 分位只用真实配对样本
        }
        // 前向耗时：引擎 elapsed_ms（>0 才算有效样本；失败帧通常为 0，不污染分位）
        const double fwd_ms = static_cast<double>(r.result.elapsed_ms);
        if (std::isfinite(fwd_ms) && fwd_ms > 0.0) win_fwd_ms_.push_back(fwd_ms);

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
            // 三行分立（V2 分支；V1 保持改前单行，不新增行）
            if (rate_ok) {
                LOG_INFO("性能 [{}] 窗口吞吐: 交付 {} 帧（延迟配对 {} 帧） / 取回墙钟 {:.3f} s "
                         "= {:.2f} 帧/s（fps=(N-1)/(t_last-t_first)）",
                         infer_rev_name(rev_), win_frames_, lat_n, win_s, fps);
            } else {
                LOG_INFO("性能 [{}] 窗口吞吐: 交付 {} 帧（延迟配对 {} 帧） / 取回墙钟 {:.3f} s "
                         "= 样本不足（N<2，无 N-1 个间隔可算）",
                         infer_rev_name(rev_), win_frames_, lat_n, win_s);
            }
            LOG_INFO("性能 [{}] 单帧前向: 均值 {:.2f} ms | p50 {:.2f} ms | p95 {:.2f} ms | "
                     "样本 {}（引擎 elapsed_ms，不含入队等待）",
                     infer_rev_name(rev_), mean_of(win_fwd_ms_),
                     percentile(win_fwd_ms_, 0.50), percentile(win_fwd_ms_, 0.95),
                     win_fwd_ms_.size());
            LOG_INFO("性能 [{}] 感知延迟: 均值 {:.2f} ms | p50 {:.2f} ms | p95 {:.2f} ms | "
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
//     下面 :1114-1116 的实际打印与之一致：直接读 st.load_effective_*。）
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
    CV::StereoCamera* stereo_ptr = nullptr;
    if (app_cfg.camera_kind == CameraKind::Stereo) {
        auto stereo = std::make_unique<CV::StereoCamera>();
        if (!stereo->init(app_cfg.camera_index, CV::StereoCamera::stereo_layout::automatic,
                          cv::Size(640, 480), 30)) {
            LOG_ERROR("双目相机初始化失败: 索引 {}", app_cfg.camera_index);
            return;
        }
        stereo_ptr = stereo.get();
        camera = std::move(stereo);
    } else {
        // Depth 类型已在菜单中禁用（库无 RGB-D 实现），此处兜底按 RGB 处理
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
            // 双目：取视差图做框内中位数后处理
            cv::Mat disparity;
            const bool use_disparity =
                (stereo_ptr != nullptr) && stereo_ptr->get_depth_image(disparity);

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

                // 双目：框内视差中位数（滤除 <=0 无效视差后取中位数，抗噪）
                if (use_disparity) {
                    float median_disp = 0.0f;
                    if (box_disparity_median(disparity, x1, y1, x2, y2, median_disp)) {
                        char disp_buf[32];
                        std::snprintf(disp_buf, sizeof(disp_buf), " d=%.1f", median_disp);
                        label += disp_buf;   // 视差单位；公制换算需焦距/基线标定（库未实现）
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
    // [T1] 退出观测面：V2 = ParallelInferenceEngine::stats() + intraop 决策器快照；
    // V1 = 明确说明 V2 引擎未构造（不打印假 0）+ intraop 决策器快照（核心层共用，照实打）。
    print_exit_observability(async_engine.v2_engine(), app_cfg.infer_rev);
}

// ==================== V3 分支（T11 · demo 构建 V3） ====================
//
// 目的与边界（方案 §6 T11 + §7 用户裁定）：
// - **单 ONNX 是唯一主路径**：`--v3 --entry onnx` 走 frontend::lower_onnx_file
//   （标准 ONNX 直接 lowering 到 IR，不落盘中间 ONNX）→ compile → 
//   bind_frontend_weights → run::Session 执行 → 后处理；
// - **JSON 仅旧版本兼容**：`--v3 --entry json` 走 frontend::lower_json_file
//   （旧资产 yolov8n-office-old 的 JSON+ONNX，37 operators / 42 connections /
//   operator_fusion=false），权重由 v1 DAGBuilder + CheckpointIO 装载后转成 v3
//   WeightBundle（按 canonical 名配对），再走同一条编译/执行链；
// - **V1/V2 分支保持可用**：不传 `--v3` 时仍进入原交互菜单（V1/V2 零改动）；
// - **多任务 nc=4 仍为发布形态**：`--v3 --multitask` 用内置 T5 合成 IR
//   （det + kpt 双任务，共享 backbone）+ 真实 nc=4 草种表跑通编译/执行/七步后处理，
//   打印结构化候选（含 veto_reason/priority）；没有真实多任务权重，结果只作
//   「本次运行实况」，不声称精度；
// - **det-only 口径**：office（80 类 COCO、无关键点、无作物/草种语义）只做
//   第 1 步 NMS + DFL 解码；第 2–7 步显式 `not_applicable`（不把 COCO 类别塞进
//   草种 slot），口径见 docs/开发手册/ai/neural_network/v3/demo.md §5；
// - demo 数字只作「本次运行实况」，不参与三臂对拍、不作比值来源。
//
// 无人值守：合成输入（确定性伪随机，可两次运行逐字节复现）或 `--image` 真实图片；
// 不打开相机/窗口，不引入相机/GUI 之外的新依赖（OpenCV 来自既有 mylib_CV）。

struct V3DemoOptions {
    std::string model = "yolov8n-office";  // res/models/ 下子目录名
    std::string entry = "onnx";            // onnx（主路径）| json（旧版兼容）
    std::string image;                     // 空 = 合成输入
    int frames = 1;                        // 单进程连续帧数
    int thread_budget = 4;                 // 固定预算 ⇒ plan_hash/bitmap_version 可复现
    double conf_threshold = 0.25;          // det-only 解码的 NMS 置信度门
    std::string out_dir;                   // 非空 ⇒ 落盘结构化候选 JSON
    bool multitask = false;                // T5 合成 IR + nc=4 草种表七步管线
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

// --out 的 UTF-8 字符串 → 宽路径。Windows 上 std::filesystem::path(std::string)
// 按 ANSI 代码页解释；本仓路径含中文（E:\文档\...），直接窄构造会在
// create_directories 的编码转换处失败/abort。故显式按 UTF-8 转宽。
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

// 进程命令行 → UTF-8。MSVC 的窄 argv 按 ANSI 代码页（简中 = GBK）解码
// CreateProcessW 的宽命令行，直接当 UTF-8 用会把「文档」等中文路径写坏
// （实测 --out 会创建 E:\�ĵ� 目录）。故先把每个 argv 按 ACP → 宽 → UTF-8。
static std::string v3_ansi_arg_to_utf8(const char* s) {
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

static bool v3_write_text(const std::filesystem::path& dir, const std::string& name,
                          const std::string& text) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        LOG_WARN("[V3] 无法创建输出目录 {}: {}", v3_path_to_utf8(dir), ec.message());
        return false;
    }
    const auto file_path = dir / v3_path_from_utf8(name);
    std::ofstream f(file_path, std::ios::binary);
    if (!f) {
        LOG_WARN("[V3] 无法写入 {}", v3_path_to_utf8(file_path));
        return false;
    }
    f << text;
    return true;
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

// ── 时序计数（T6 §9.5/§9.8：demo 适配层从 PerStreamStateStore 只读消费）──
static void v3_print_temporal_stats(v3pp::PerStreamStateStore& store) {
    auto tc = store.total_counters();
    if (!tc.ok()) {
        LOG_WARN("[V3 stats] temporal_total 读取失败: {}", tc.message());
        return;
    }
    const auto& c = tc.value();
    LOG_INFO("[V3 stats] temporal_total: frames_advanced={} observations={} "
             "tracks_created={} tracks_matched={} tracks_evicted={} "
             "tracks_cleared_on_discontinuity={} tracks_active={} max_tracks_active={} "
             "temporal_unstable={} exempted_single_frame={} out_of_order_frames={} "
             "dropped_frames={} drop_events={} enter_conflicts={} resets={} "
             "streams_created={} streams_destroyed={}",
             c.frames_advanced, c.observations, c.tracks_created, c.tracks_matched,
             c.tracks_evicted, c.tracks_cleared_on_discontinuity, c.tracks_active,
             c.max_tracks_active, c.temporal_unstable, c.exempted_single_frame,
             c.out_of_order_frames, c.dropped_frames, c.drop_events, c.enter_conflicts,
             c.resets, c.streams_created, c.streams_destroyed);
    for (const auto& id : store.stream_ids()) {
        auto sc = store.stream_counters(id);
        auto sn = store.snapshot(id);
        if (!sc.ok() || !sn.ok()) continue;
        LOG_INFO("[V3 stats] temporal_stream[{}]: sequence_length={} last_frame_index={} "
                 "single_frame_mode={} tracks_active={} tracks={} | "
                 "frames_advanced={} observations={} tracks_created={} tracks_matched={} "
                 "tracks_evicted={} temporal_unstable={} exempted_single_frame={}",
                 id, sn.value().sequence_length, sn.value().last_frame_index,
                 sn.value().single_frame_mode ? "true" : "false",
                 sc.value().tracks_active, sn.value().tracks.size(),
                 sc.value().frames_advanced, sc.value().observations,
                 sc.value().tracks_created, sc.value().tracks_matched,
                 sc.value().tracks_evicted, sc.value().temporal_unstable,
                 sc.value().exempted_single_frame);
    }
}

// ── v3 原始输出 → RawPrediction（T6 移交项的 demo 适配层）───────────────
//
// 为什么需要本层：detect_head 算子的 forward 返回**未解码**的原始拼接
// （每尺度 [cls(nc) 块, reg(4*reg_max) 块]，按 block_order，缺省 cls_first；
// v1 的 decode 在 PostProcessor 里做，v3 的 RawPrediction 则要求行布局
// 0:4 = 已解码 box（letterbox 像素）、4:4+nc = 各类 sigmoid 概率、之后为 kpt 段）。
// 故 demo 必须把 det 原始拼接（+ 多任务 kpt 张量）合并/解码成 RawPrediction：
// - 尺度序 / 每尺度空间数来自计划内 detect_head 的输入 value 形状（C4 执行同源）；
// - DFL 解码复用库内 DetectHeadOperator::dfl_decode（与 v1 解码同一实现）；
// - kpt 合并口径：本 demo 的多任务合成 IR 三分支同为 16×16、kpt 分支也是
//   16×16 空间张量 ⇒ anchor a 的空间位置按 (scale, row, col) 取 kpt 通道值；
//   真实多任务资产（单 ONNX 的 [1,K,3,anchors] 形态）接入时需按导出布局复核，
//   已在 demo.md §6「残余」登记。
struct V3MergedRaw {
    v3pp::RawPrediction raw;
    std::int64_t nc = 0;
    std::int64_t reg_max = 0;
    std::int64_t anchors = 0;
    std::string block_order;
    std::vector<std::vector<std::int64_t>> scale_hw;
};

static std::optional<V3MergedRaw> v3_merge_det_kpt(
    const v3ns::ExecPlan& plan, const Tensor& det, const Tensor* kpt,
    const letterbox_meta& meta, std::int64_t canvas_h, std::int64_t canvas_w,
    std::string& err) {
    const v3ns::PlanNode* det_node = nullptr;
    for (const auto& n : plan.nodes) {
        if (n.op_key == "detect_head") {
            det_node = &n;
            break;
        }
    }
    if (!det_node) {
        err = "计划中没有 detect_head 节点";
        return std::nullopt;
    }
    auto param_i64 = [&](const char* key, std::int64_t def) -> std::int64_t {
        auto it = det_node->params.find(key);
        if (it == det_node->params.end()) return def;
        if (auto* p = std::get_if<std::int64_t>(&it->second)) return *p;
        if (auto* p = std::get_if<double>(&it->second)) {
            return static_cast<std::int64_t>(*p);
        }
        return def;
    };
    V3MergedRaw out;
    out.nc = param_i64("num_classes", 0);
    out.reg_max = param_i64("reg_max", 16);
    if (auto it = det_node->params.find("block_order");
        it != det_node->params.end()) {
        if (auto* s = std::get_if<std::string>(&it->second)) out.block_order = *s;
    }
    if (out.block_order.empty()) out.block_order = "cls_first";  // 算子缺省
    if (out.nc <= 0 || out.reg_max <= 0) {
        err = "detect_head 的 num_classes/reg_max 非法";
        return std::nullopt;
    }

    // 每尺度 H/W：优先取 detect_head 的输入 value 形状（合成 IR 为 16×16 同构分支）；
    // 真实 ONNX/JSON 前端的中间 value 不携带形状 ⇒ 退回 detect_head 算子的缺省
    // strides {8,16,32}（v1 DetectHeadOperator/strides_ 缺省），由画布边长推导。
    std::vector<std::pair<std::int64_t, std::int64_t>> hw;
    bool all_shaped = true;
    for (const auto& [port, vname] : det_node->inputs) {
        (void)port;
        const v3ns::Value* v = v3_find_value(plan, vname);
        if (v && v->shape.size() == 4 && v->shape[2] > 0 && v->shape[3] > 0) {
            hw.emplace_back(v->shape[2], v->shape[3]);
        } else {
            all_shaped = false;
            break;
        }
    }
    if (!all_shaped) {
        hw.clear();
        if (det_node->inputs.size() == 3 && canvas_h > 0 && canvas_w > 0) {
            constexpr std::int64_t kStrides[3] = {8, 16, 32};
            for (int s = 0; s < 3; ++s) {
                const std::int64_t h = canvas_h / kStrides[s];
                const std::int64_t w = canvas_w / kStrides[s];
                if (h <= 0 || w <= 0) {
                    err = "画布 " + std::to_string(canvas_h) + "x" +
                          std::to_string(canvas_w) + " 对三尺度 strides 8/16/32 过小";
                    return std::nullopt;
                }
                hw.emplace_back(h, w);
            }
            LOG_INFO("[V3] detect_head 输入形状未进 IR ⇒ 按缺省 strides 8/16/32 与画布 "
                     "{}x{} 推导三尺度 H/W: {}x{} / {}x{} / {}x{}",
                     canvas_h, canvas_w, hw[0].first, hw[0].second, hw[1].first,
                     hw[1].second, hw[2].first, hw[2].second);
        } else {
            err = "detect_head 输入 value 无形状，且无法按三尺度 strides 推导";
            return std::nullopt;
        }
    }
    if (hw.empty()) {
        err = "detect_head 没有输入";
        return std::nullopt;
    }

    std::size_t total = 0;
    std::size_t anchors = 0;
    for (const auto& [h, w] : hw) {
        total += static_cast<std::size_t>(out.nc + 4 * out.reg_max) *
                 static_cast<std::size_t>(h * w);
        anchors += static_cast<std::size_t>(h * w);
    }
    if (det.size() != total) {
        err = "detect_head 输出元素数 " + std::to_string(det.size()) +
              " 与分尺度布局累加 " + std::to_string(total) + " 不符";
        return std::nullopt;
    }

    std::int64_t kpt_h = 0, kpt_w = 0;
    std::int64_t kpt_channels = 0;
    if (kpt) {
        if (kpt->shape().size() != 4) {
            err = "kpt 分支输出不是 4D 张量";
            return std::nullopt;
        }
        kpt_channels = static_cast<std::int64_t>(kpt->shape()[1]);
        kpt_h = static_cast<std::int64_t>(kpt->shape()[2]);
        kpt_w = static_cast<std::int64_t>(kpt->shape()[3]);
        if (kpt_channels <= 0 || kpt_h <= 0 || kpt_w <= 0) {
            err = "kpt 分支输出形状非法";
            return std::nullopt;
        }
    }

    out.anchors = static_cast<std::int64_t>(anchors);
    v3pp::RawPrediction& raw = out.raw;
    raw.nc = out.nc;
    raw.kpt_channels = kpt_channels;
    raw.anchors = out.anchors;
    raw.values.assign(static_cast<std::size_t>(raw.rows() * raw.anchors), 0.0);
    raw.letterbox_ratio = static_cast<double>(meta.scale);
    raw.letterbox_pad = {static_cast<double>(meta.pad_x),
                         static_cast<double>(meta.pad_y)};
    raw.image_hw = {std::max<std::int64_t>(1, meta.orig_h),
                    std::max<std::int64_t>(1, meta.orig_w)};
    if (raw.image_hw[0] <= 1 || raw.image_hw[1] <= 1) {
        raw.image_hw = {std::max<std::int64_t>(1, canvas_h),
                        std::max<std::int64_t>(1, canvas_w)};
    }
    auto set = [&](std::int64_t row, std::int64_t anchor, double v) {
        raw.values[static_cast<std::size_t>(row * raw.anchors + anchor)] = v;
    };

    const bool reg_first = (out.block_order == "reg_first");
    std::size_t flat = 0;
    std::int64_t anchor_base = 0;
    for (const auto& [h, w] : hw) {
        const std::size_t sp = static_cast<std::size_t>(h * w);
        const double stride_x = static_cast<double>(canvas_w) /
                                static_cast<double>(w);
        const double stride_y = static_cast<double>(canvas_h) /
                                static_cast<double>(h);
        const std::size_t cls_base = flat;
        const std::size_t reg_base = flat + static_cast<std::size_t>(out.nc) * sp;
        if (reg_first) {
            // block_order=reg_first：reg 块在前、cls 块在后
            flat += static_cast<std::size_t>(4 * out.reg_max) * sp;
        }
        const std::size_t reg_off = reg_first ? cls_base : reg_base;
        const std::size_t cls_off =
            reg_first ? (cls_base + static_cast<std::size_t>(4 * out.reg_max) * sp)
                      : cls_base;
        const float* det_p = det.data();
        for (std::size_t j = 0; j < sp; ++j) {
            const std::int64_t a = anchor_base + static_cast<std::int64_t>(j);
            const std::size_t row = j / static_cast<std::size_t>(w);
            const std::size_t col = j % static_cast<std::size_t>(w);
            const double acx = (static_cast<double>(col) + 0.5) * stride_x;
            const double acy = (static_cast<double>(row) + 0.5) * stride_y;
            core::aligned_vector<float> dist(
                static_cast<std::size_t>(4 * out.reg_max));
            for (int64_t c = 0; c < 4; ++c) {
                for (int64_t b = 0; b < out.reg_max; ++b) {
                    const std::size_t ch =
                        static_cast<std::size_t>(c * out.reg_max + b);
                    dist[static_cast<std::size_t>(c * out.reg_max + b)] =
                        det_p[reg_off + ch * sp + j];
                }
            }
            const auto bbox = operators::DetectHeadOperator::dfl_decode(
                dist, static_cast<int>(out.reg_max));
            // DFL 输出是格单位；乘 stride 后与 anchor 中心合成绝对像素 ltrb
            const double l = acx - static_cast<double>(bbox[0]) * stride_x;
            const double t = acy - static_cast<double>(bbox[1]) * stride_y;
            const double r = acx + static_cast<double>(bbox[2]) * stride_x;
            const double b = acy + static_cast<double>(bbox[3]) * stride_y;
            set(0, a, 0.5 * (l + r));   // cx（letterbox 像素）
            set(1, a, 0.5 * (t + b));   // cy
            set(2, a, std::max(0.0, r - l));  // w
            set(3, a, std::max(0.0, b - t));  // h
            for (int64_t c = 0; c < out.nc; ++c) {
                const double logit =
                    static_cast<double>(det_p[cls_off + static_cast<std::size_t>(c) * sp + j]);
                set(4 + c, a, 1.0 / (1.0 + std::exp(-logit)));
            }
            if (kpt) {
                // demo 合成 IR：三分支同为 canvas_h/H 网格，kpt 分支同空间尺寸；
                // 若形状不同则按最近网格比例映射（真实资产接入时按导出布局复核）
                std::int64_t kr = static_cast<std::int64_t>(row);
                std::int64_t kc = static_cast<std::int64_t>(col);
                if (kpt_h != h || kpt_w != w) {
                    kr = std::min<std::int64_t>(kpt_h - 1,
                        static_cast<std::int64_t>((static_cast<double>(row) + 0.5) *
                                                  static_cast<double>(kpt_h) /
                                                  static_cast<double>(h)));
                    kc = std::min<std::int64_t>(kpt_w - 1,
                        static_cast<std::int64_t>((static_cast<double>(col) + 0.5) *
                                                  static_cast<double>(kpt_w) /
                                                  static_cast<double>(w)));
                }
                const float* kp = kpt->data();
                const std::size_t spk =
                    static_cast<std::size_t>(kpt_h * kpt_w);
                const std::size_t pos = static_cast<std::size_t>(kr * kpt_w + kc);
                for (std::int64_t ch = 0; ch < kpt_channels; ++ch) {
                    set(4 + out.nc + ch, a,
                        static_cast<double>(
                            kp[static_cast<std::size_t>(ch) * spk + pos]));
                }
            }
        }
        flat += static_cast<std::size_t>(out.nc + 4 * out.reg_max) * sp;
        anchor_base += static_cast<std::int64_t>(sp);
        out.scale_hw.push_back({h, w});
    }
    return out;
}

// ── det-only 后处理口径：只做第 1 步 NMS + decode，其余步骤 not_applicable ──
static v3ns::HeadSpec v3_det_only_spec(std::int64_t nc) {
    v3ns::HeadSpec spec;
    spec.kind = "det";
    spec.num_classes = nc;
    spec.reg_max = 16;
    spec.class_species.assign(static_cast<std::size_t>(nc), -1);  // 全类别无关键点
    return spec;
}

static void v3_print_det_only_candidates(const V3MergedRaw& merged,
                                         const std::vector<std::string>& class_names,
                                         const v3pp::PostprocessConfig& cfg,
                                         int frame_index,
                                         const std::string& out_dir) {
    // 类别名数量与 nc 不一致时（例如类别表缺失）回退为空表 ⇒ 绑定侧用 class_<id>
    std::vector<std::string> names = class_names;
    if (names.size() != static_cast<std::size_t>(merged.nc)) names.clear();
    auto head_r = v3pp::make_head_binding(v3_det_only_spec(merged.nc), names);
    if (!head_r.ok()) {
        LOG_ERROR("[V3 det-only] HeadBinding 构造失败: {}", head_r.message());
        return;
    }
    auto check = v3pp::check_raw_prediction(merged.raw, head_r.value());
    if (!check.ok()) {
        LOG_ERROR("[V3 det-only] 原始预测检查失败: {}", check.message());
        return;
    }
    const auto dets = v3pp::decode_detections(merged.raw, head_r.value(), cfg.nms);
    LOG_INFO("[V3 det-only] frame={} 口径=decode-only（仅第 1 步 NMS+DFL 解码） "
             "nc={} anchors={} 尺度数={} 候选数={}（conf>{:.2f}, iou>{:.2f}, "
             "class_agnostic={}）",
             frame_index, merged.nc, merged.anchors, merged.scale_hw.size(),
             dets.size(), cfg.nms.conf_threshold, cfg.nms.iou_threshold,
             cfg.nms.class_agnostic ? "true" : "false");
    LOG_INFO("[V3 det-only] not_applicable: class_gather / box_gate / safety_zone / "
             "allowed_offset / temporal / risk_grading（office 是 80 类 COCO、无关键点、"
             "无作物/草种语义；COCO 类别不进入草种 slot，priority 无安全链路含义）");
    const std::size_t kShow = 20;
    for (std::size_t i = 0; i < dets.size() && i < kShow; ++i) {
        const auto& d = dets[i];
        const std::string name =
            (d.class_id >= 0 && static_cast<std::size_t>(d.class_id) < names.size())
                ? names[static_cast<std::size_t>(d.class_id)]
                : ("cls" + std::to_string(d.class_id));
        LOG_INFO("[V3 候选] frame={} #{} class_id={} class_name={} conf={:.6f} "
                 "bbox=[{:.3f},{:.3f},{:.3f},{:.3f}] veto_reason=not_applicable_det_only "
                 "priority=not_applicable anchor={}",
                 frame_index, i, d.class_id, name, d.class_conf,
                 d.bbox[0], d.bbox[1], d.bbox[2], d.bbox[3], d.anchor_index);
    }
    if (dets.size() > kShow) {
        LOG_INFO("[V3 det-only] 其余 {} 条候选未逐条打印（全量可经 --out 落盘）",
                 dets.size() - kShow);
    }
    if (!out_dir.empty()) {
        // 手工拼 JSON：本路径只含 ASCII 字段/数值（类别名做最小转义），不依赖
        // nlohmann 的异常路径；字段与 §5 口径一一对应（priority 显式 null）。
        auto esc = [](const std::string& s) {
            std::string out;
            out.reserve(s.size());
            for (char c : s) {
                if (c == '"' || c == '\\') out.push_back('\\');
                out.push_back(c);
            }
            return out;
        };
        std::ostringstream js;
        js << "{\n  \"frame_index\": " << frame_index << ",\n";
        js << "  \"det_only\": true,\n";
        js << "  \"veto_reason\": \"not_applicable_det_only\",\n";
        js << "  \"priority\": null,\n";
        js << "  \"not_applicable_steps\": [\"class_gather\", \"box_gate\", "
              "\"safety_zone\", \"allowed_offset\", \"temporal\", \"risk_grading\"],\n";
        js << "  \"nms\": {\"conf_threshold\": " << cfg.nms.conf_threshold
           << ", \"iou_threshold\": " << cfg.nms.iou_threshold
           << ", \"max_det\": " << cfg.nms.max_det
           << ", \"class_agnostic\": " << (cfg.nms.class_agnostic ? "true" : "false")
           << "},\n";
        js << "  \"candidates\": [";
        for (std::size_t i = 0; i < dets.size(); ++i) {
            const auto& d = dets[i];
            const std::string name =
                (d.class_id >= 0 && static_cast<std::size_t>(d.class_id) < names.size())
                    ? names[static_cast<std::size_t>(d.class_id)]
                    : ("cls" + std::to_string(d.class_id));
            if (i > 0) js << ",";
            js << "\n    {\"class_id\": " << d.class_id
               << ", \"class_name\": \"" << esc(name) << "\""
               << ", \"conf\": " << d.class_conf
               << ", \"bbox\": [" << d.bbox[0] << ", " << d.bbox[1] << ", "
               << d.bbox[2] << ", " << d.bbox[3] << "]"
               << ", \"anchor_index\": " << d.anchor_index
               << ", \"veto_reason\": \"not_applicable_det_only\""
               << ", \"priority\": null}";
        }
        js << "\n  ]\n}\n";
        const std::string file =
            "frame_" + std::to_string(frame_index) + "_det_only_candidates.json";
        if (v3_write_text(v3_path_from_utf8(out_dir), file, js.str())) {
            LOG_INFO("[V3 det-only] 结构化候选已落盘: {}/{}", out_dir, file);
        }
    }
}

// ── 多任务 nc=4：内置 T5 合成 IR（det + kpt 双任务共享 backbone）──
static v3ns::Ir v3_make_multitask_ir() {
    v3ns::Ir ir;
    ir.name = "t11-demo-multitask";
    v3ns::Value in;
    in.name = "input";
    in.kind = v3ns::ValueKind::input;
    in.dtype = v3ns::DType::f32;
    in.layout = v3ns::Layout::nchw;
    ir.values.push_back(in);

    auto add_node = [&](const std::string& name, const std::string& op,
                        const std::vector<std::pair<std::string, std::string>>& ins,
                        const std::string& out, const v3ns::Params& params) {
        v3ns::Node n;
        n.name = name;
        n.op_key = op;
        n.version = 1;
        for (const auto& [port, v] : ins) n.inputs[port] = v;
        n.outputs["output_00"] = out;
        n.params = params;
        ir.nodes.push_back(std::move(n));
        v3ns::Value v;
        v.name = out;
        v.kind = v3ns::ValueKind::activation;
        v.dtype = v3ns::DType::f32;
        v.layout = v3ns::Layout::nchw;
        v.producer = name;
        ir.values.push_back(std::move(v));
    };

    v3ns::Params stem{{"in_channels", std::int64_t{3}},
                      {"out_channels", std::int64_t{8}},
                      {"kernel_size", std::int64_t{3}},
                      {"stride", std::int64_t{1}},
                      {"padding", std::int64_t{1}}};
    add_node("stem", "conv2d", {{"input_00", "input"}}, "v_stem", stem);
    v3ns::Params branch = stem;
    branch["in_channels"] = std::int64_t{8};
    add_node("p3", "conv2d", {{"input_00", "v_stem"}}, "v_p3", branch);
    add_node("p4", "conv2d", {{"input_00", "v_stem"}}, "v_p4", branch);
    add_node("p5", "conv2d", {{"input_00", "v_stem"}}, "v_p5", branch);
    v3ns::Params det;
    det["in_channels_list"] = std::vector<std::int64_t>{8, 8, 8};
    det["num_classes"] = std::int64_t{4};
    det["reg_max"] = std::int64_t{16};
    det["branch_depth"] = std::int64_t{1};
    add_node("head_det", "detect_head",
             {{"input_00", "v_p3"}, {"input_01", "v_p4"}, {"input_02", "v_p5"}},
             "v_head_det", det);
    // kpt 分支：1×1 conv，out_channels 由草种表派生（4 类真实 schema ⇒ 9 通道）
    v3ns::Params kpt{{"in_channels", std::int64_t{8}},
                     {"out_channels", std::int64_t{9}},
                     {"kernel_size", std::int64_t{1}},
                     {"stride", std::int64_t{1}},
                     {"padding", std::int64_t{0}}};
    add_node("head_kpt", "conv2d", {{"input_00", "v_stem"}}, "v_head_kpt", kpt);
    ir.outputs = {"v_head_det", "v_head_kpt"};
    // 静态形状：Session 的内存计划与 demo 的分尺度解码都依赖 shape（执行期不做形状推导）。
    // v_head_det 是 detect_head 的**未解码** flat 输出：每 anchor (nc + 4*reg_max)
    // 个值 × 3 尺度 × 256 位置 = 68 × 768 = 52224。
    auto set_shape = [&](const std::string& name, std::vector<std::int64_t> shape) {
        for (auto& v : ir.values) {
            if (v.name == name) v.shape = std::move(shape);
        }
    };
    set_shape("input", {1, 3, 16, 16});
    set_shape("v_stem", {1, 8, 16, 16});
    set_shape("v_p3", {1, 8, 16, 16});
    set_shape("v_p4", {1, 8, 16, 16});
    set_shape("v_p5", {1, 8, 16, 16});
    set_shape("v_head_det", {1, 52224});
    set_shape("v_head_kpt", {1, 9, 16, 16});
    ir.rebuild_connectivity();
    return ir;
}

// 4 类真 schema（数据集格式要求.md）：0 asparagus 作物只框无点；1/2/3 草各 1 点。
static const char* v3_multitask_task_json() {
    return R"({
  "species": [
    {"name": "asparagus", "keypoints": 0, "crop": true},
    {"name": "grass_a",   "keypoints": 1, "crop": false},
    {"name": "grass_b",   "keypoints": 1, "crop": false},
    {"name": "grass_c",   "keypoints": 1, "crop": false}
  ],
  "class_species": [0, 1, 2, 3],
  "tasks": [
    {"name": "det", "kind": "det", "outputs": ["v_head_det"],
     "head": {"branch_node": "head_det", "num_classes": 4, "reg_max": 16,
              "branch_depth": 1, "strides": [8,16,32], "embed_dim": 0}},
    {"name": "kpt", "kind": "kpt", "outputs": ["v_head_kpt"],
     "head": {"branch_node": "head_kpt", "num_classes": 4, "reg_max": 16,
              "embed_dim": 0}}
  ]
})";
}

static void v3_fill_synthetic_weights(v3ns::ExecPlan& plan) {
    // 确定性合成权重（无真实多任务资产）：与 test_multitask_head_spec.cpp 同式
    std::size_t idx = 0;
    for (auto& op : plan.operators) {
        for (auto& p : op->parameters()) {
            auto& vals = p->value().values();
            for (std::size_t i = 0; i < vals.size(); ++i) {
                vals[i] = 0.001f * static_cast<float>((idx + i) % 97) - 0.04f;
            }
            ++idx;
        }
    }
}

// 多任务七步管线：结构化候选（含 veto_reason/priority）+ 时序计数
static bool v3_run_multitask_postprocess(
    const v3ns::ExecPlan& plan, const V3MergedRaw& merged,
    v3ns::registry::Registry& reg, const V3DemoOptions& opt,
    const std::vector<std::string>& class_names, int frame_index,
    const std::string& frame_id, v3pp::PerStreamStateStore& store) {
    auto spec = v3ns::HeadSpec{};
    spec.kind = "kpt";
    spec.branch_node = "head_kpt";
    spec.num_classes = 4;
    spec.reg_max = 16;
    spec.species = {{"asparagus", 0, true},
                    {"grass_a", 1, false},
                    {"grass_b", 1, false},
                    {"grass_c", 1, false}};
    spec.class_species = {0, 1, 2, 3};
    std::vector<std::string> names = class_names;
    if (names.size() != 4) {
        names = {"asparagus", "grass_a", "grass_b", "grass_c"};
    }
    auto head_r = v3pp::make_head_binding(spec, names);
    if (!head_r.ok()) {
        LOG_ERROR("[V3 multitask] HeadBinding 失败: {}", head_r.message());
        return false;
    }
    auto chain_r = v3pp::resolve_processor_chain(
        v3pp::builtin_processor_chain_spec(), reg);
    if (!chain_r.ok()) {
        LOG_ERROR("[V3 multitask] 处理器链解析失败: {}", chain_r.message());
        return false;
    }
    if (store.stream_count() == 0) {
        auto cr = store.create("t11-demo", opt.frames);
        if (!cr.ok()) {
            LOG_ERROR("[V3 multitask] stream 创建失败: {}", cr.message());
            return false;
        }
    }
    const auto cfg = v3pp::default_postprocess_config();
    v3pp::FrameMeta meta;
    meta.frame_id = frame_id;
    meta.frame_index = frame_index;
    meta.timestamp = static_cast<double>(frame_index) / 30.0;
    meta.imgsz = merged.scale_hw.empty()
        ? 16
        : static_cast<std::int64_t>(std::max(merged.scale_hw.front()[0],
                                             merged.scale_hw.front()[1]));
    (void)plan;
    auto doc_r = v3pp::run_postprocess(merged.raw, meta, cfg, head_r.value(),
                                       chain_r.value(), &store, "t11-demo");
    if (!doc_r.ok()) {
        LOG_ERROR("[V3 multitask] 七步后处理失败: {}", doc_r.message());
        return false;
    }
    const v3pp::FrameDocument& doc = doc_r.value();
    const auto counts = v3pp::count_records(doc.records);
    LOG_INFO("[V3 multitask] frame={} 结构化候选: n_records={} n_targets={} "
             "n_vision_pass={} n_vetoed={} n_crop_records={}",
             frame_index, counts.n_records, counts.n_targets, counts.n_vision_pass,
             counts.n_vetoed, counts.n_crop_records);
    const std::size_t kShow = 20;
    for (std::size_t i = 0; i < doc.records.size() && i < kShow; ++i) {
        const auto& r = doc.records[i];
        LOG_INFO("[V3 候选] frame={} #{} class_id={} class_name={} conf={:.6f} "
                 "priority={} vision_pass={} veto_reason={} veto_reasons={} "
                 "kp_slot={} temporal_frames_seen={} risk_flag={}",
                 frame_index, i, r.class_id, r.class_name, r.class_conf, r.priority,
                 r.vision_pass ? "true" : "false",
                 r.veto_reason ? v3pp::render_veto_reason(
                                     *r.veto_reason, r.overlap_crop_class_id)
                               : "none",
                 r.veto_reason_string(), r.kp_slot ? *r.kp_slot : -1,
                 r.temporal_frames_seen, r.risk_flag ? *r.risk_flag : "none");
    }
    if (doc.records.size() > kShow) {
        LOG_INFO("[V3 multitask] 其余 {} 条候选未逐条打印（全量经 --out 落盘）",
                 doc.records.size() - kShow);
    }
    if (!opt.out_dir.empty()) {
        auto json_r = v3pp::frame_document_to_json(doc);
        if (json_r.ok()) {
            const std::string name =
                "frame_" + std::to_string(frame_index) + "_candidates.json";
            if (v3_write_text(v3_path_from_utf8(opt.out_dir), name, json_r.value())) {
                LOG_INFO("[V3 multitask] 结构化候选已落盘: {}/{}", opt.out_dir, name);
            }
        } else {
            LOG_WARN("[V3 multitask] 候选 JSON 序列化失败: {}", json_r.message());
        }
    }
    return true;
}

static bool run_v3_demo(const V3DemoOptions& opt) {
    LOG_INFO("[V3] ===== run_yolov8 demo 构建 V3（T11）· 本次运行实况 =====");
    LOG_INFO("[V3] 本次数字仅作「本次运行实况」：不参与三臂对拍、不作比值来源；"
             "不声称任何精度（合成输入/合成权重无精度含义）");
    LOG_INFO("[V3] 模型={} 入口={} 输入={} 帧数={} thread_budget={} multitask={}",
             opt.model, opt.entry,
             opt.image.empty() ? "合成输入（确定性）" : opt.image,
             opt.frames, opt.thread_budget, opt.multitask ? "true" : "false");

    ensure_built_in_registered();   // v1 算子注册（JSON 兼容入口的 DAG/CheckpointIO 需要）
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);       // v3 算子契约
    v3r::ensure_builtin_onnx_rules(reg);       // ONNX 展开规则（C6 契约闸门）
    v3pp::ensure_builtin_processors(reg);      // 七步后处理处理器

    ModelManager mgr;
    v3f::FrontendResult fr;
    std::string entry_note;
    v3f::FrontendDiagnostics diag;

    if (opt.multitask) {
        // T5 合成 IR：没有真实多任务资产，不假装真实精度
        v3ns::Ir ir = v3_make_multitask_ir();
        auto at = v3f::attach_task_config(ir, v3_multitask_task_json());
        if (!at.ok()) {
            LOG_ERROR("[V3] 多任务合成 IR 的草种表/head spec 注入失败: {}", at.message());
            return false;
        }
        fr.ir = std::move(ir);
        entry_note = "内置 T5 合成 IR（det+kpt 双任务；无真实权重）";
        LOG_INFO("[V3] 入口=multitask 合成 IR: nodes={} outputs={} tasks={}",
                 fr.ir.nodes.size(), fr.ir.outputs.size(), fr.ir.tasks.size());
    } else if (opt.entry == "onnx") {
        auto file = mgr.resolve_model_file(opt.model, "onnx");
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
                 file.value().string(), diag.source_nodes, diag.consumed_nodes,
                 diag.unrecognized.size(), fr.ir.nodes.size(), fr.ir.outputs.size());
    } else if (opt.entry == "json") {
        const std::string cfg_path =
            mgr.get_model_dir(opt.model).string() + "/" + opt.model + "_config.json";
        auto cfg_r = ConfigParser::parse_network(cfg_path);
        if (!cfg_r.ok()) {
            LOG_ERROR("[V3] JSON 旧版配置解析失败: {} ({})", cfg_path, cfg_r.message());
            return false;
        }
        const NetworkConfig& cfg = cfg_r.value();
        auto r = v3f::lower_json_file(cfg_path, &diag);
        if (!r.ok()) {
            LOG_ERROR("[V3] JSON 前端 lowering 失败: {}", r.message());
            return false;
        }
        fr = std::move(r).value();
        entry_note = "JSON+ONNX 旧版兼容（非主路径）";
        LOG_INFO("[V3] 入口=json（旧版兼容）：{}；operators={} connections={} "
                 "operator_fusion={}；IR nodes={} outputs={}",
                 cfg_path, cfg.operators.size(), cfg.connections.size(),
                 cfg.operator_fusion ? "true" : "false",
                 fr.ir.nodes.size(), fr.ir.outputs.size());
        // 权重：v1 DAG（operator_fusion=false ⇒ 37 算子）+ CheckpointIO 装载旧 ONNX
        auto dag_r = v1rt::DAGBuilder::build(cfg);
        if (!dag_r.ok()) {
            LOG_ERROR("[V3] v1 DAG 构建失败（旧版权重装载路径）: {}", dag_r.message());
            return false;
        }
        auto onnx_file = mgr.resolve_model_file(opt.model, "onnx");
        if (!onnx_file.ok()) {
            LOG_ERROR("[V3] 旧版 ONNX 权重缺失: {}", onnx_file.message());
            return false;
        }
        auto load_r = CheckpointIO::load_into(onnx_file.value().string(),
                                              dag_r.value()->operators);
        if (!load_r.ok()) {
            LOG_ERROR("[V3] CheckpointIO 装载旧 ONNX 失败: {}", load_r.message());
            return false;
        }
        fr.weights = v3_bundle_from_dag(*dag_r.value(), fr.naming);
        LOG_INFO("[V3] 旧版权重包: nodes={} tensors={} elems={}（canonical 名配对）",
                 fr.weights.nodes.size(), fr.weights.tensor_count(),
                 fr.weights.element_count());
    } else {
        LOG_ERROR("[V3] 未知入口 --entry {}（支持 onnx | json）", opt.entry);
        return false;
    }

    // 编译（IR 唯一真源 → ExecPlan；固定线程预算 ⇒ bitmap_version/plan_hash 可复现）
    v3c::CompileOptions copts;
    copts.thread_budget = opt.thread_budget;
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

    // 权重回填（ONNX 前端权重包；多任务走合成权重）
    if (opt.multitask) {
        v3_fill_synthetic_weights(plan);
        LOG_INFO("[V3] 合成权重已回填（确定性公式；无真实多任务资产）");
    } else {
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
    }

    // 执行器（缺省在途 1 帧；交付策略 ordered；内联策略 auto_single_frame）
    v3run::SessionOptions sopts;
    sopts.max_inflight = 1;
    sopts.policy = v3run::DeliveryPolicy::ordered;
    v3run::Session session(plan, sopts);
    if (!session.valid()) {
        LOG_ERROR("[V3] Session 构造失败: {}", session.error());
        return false;
    }

    // 输入形状：取计划图输入 value 的静态形状；多任务合成 IR 无形状 ⇒ 16×16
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
    if (opt.multitask && in_shape[2] == 640) {
        in_shape = {1, 3, 16, 16};  // 合成 IR 固定 16×16 网格
    }
    LOG_INFO("[V3] 输入张量: N={} C={} H={} W={}", in_shape[0], in_shape[1],
             in_shape[2], in_shape[3]);

    letterbox_meta meta;
    meta.scale = 1.0f;
    meta.pad_x = 0.0f;
    meta.pad_y = 0.0f;
    meta.orig_w = static_cast<int>(in_shape[3]);
    meta.orig_h = static_cast<int>(in_shape[2]);
    meta.canvas_size = static_cast<int>(in_shape[2]);
    Tensor input;
    if (!opt.image.empty()) {
        cv::Mat bgr = cv::imread(opt.image, cv::IMREAD_COLOR);
        if (bgr.empty()) {
            LOG_ERROR("[V3] 图片读取失败: {}", opt.image);
            return false;
        }
        auto px = letterbox_bgr_to_nchw(bgr.data, bgr.cols, bgr.rows,
                                        in_shape[2], meta);
        if (!px.ok()) {
            LOG_ERROR("[V3] letterbox 失败: {}", px.message());
            return false;
        }
        input = Tensor(in_shape, px.value());
        LOG_INFO("[V3] 真实图片输入: {} ({}x{}) letterbox 到 {}x{}（scale={:.6f} "
                 "pad=({:.2f},{:.2f})）",
                 opt.image, bgr.cols, bgr.rows, in_shape[3], in_shape[2],
                 meta.scale, meta.pad_x, meta.pad_y);
    } else {
        input = v3_synthetic_input(in_shape[1], in_shape[2], in_shape[3]);
        LOG_INFO("[V3] 合成输入: 确定性线性同余序列（两次运行逐字节一致）");
    }

    const std::vector<std::string> class_names = [&]() {
        std::vector<std::string> names;
        auto cls = mgr.load_class_names(opt.model);
        if (cls.ok()) names = std::move(cls.value());
        return names;
    }();
    LOG_INFO("[V3] 类别名: {} 个", class_names.size());

    v3pp::PerStreamStateStore store;   // 多任务时序计数（有状态第 6 步）
    bool ok_all = true;
    for (int f = 0; f < opt.frames && ok_all; ++f) {
        auto out_r = session.run_frame({input});
        if (!out_r.ok()) {
            LOG_ERROR("[V3] 第 {} 帧执行失败: {}", f, out_r.message());
            return false;
        }
        const auto& tensors = out_r.value();
        if (tensors.empty()) {
            LOG_ERROR("[V3] 第 {} 帧没有输出张量", f);
            return false;
        }
        uint64_t checksum = 0;
        std::string shapes;
        for (const auto& t : tensors) {
            checksum ^= v3_tensor_checksum(t);
            shapes += "[";
            for (auto d : t.shape()) {
                shapes += std::to_string(d);
                shapes += "x";
            }
            shapes += "] ";
        }
        LOG_INFO("[V3] frame={} 执行成功: outputs={} shapes={} 校验和=0x{:016x} "
                 "（两次运行应一致）",
                 f, tensors.size(), shapes, checksum);

        // 找 det / kpt 输出：多任务按 IR 输出声明序（v_head_det, v_head_kpt）；
        // 单任务仅 det。
        const Tensor* det = &tensors.front();
        const Tensor* kpt = nullptr;
        if (opt.multitask) {
            if (tensors.size() < 2) {
                LOG_ERROR("[V3] 多任务计划应有两个输出，实得 {}", tensors.size());
                return false;
            }
            // 输出序 = plan.outputs 声明序；det 是 1D 原始拼接、kpt 是 4D 空间张量，
            // 据此自证并区分（不依赖顺序假设）
            det = (tensors[0].shape().size() == 4) ? &tensors[1] : &tensors[0];
            kpt = (det == &tensors[0]) ? &tensors[1] : &tensors[0];
        }
        std::string merge_err;
        auto merged = v3_merge_det_kpt(plan, *det, kpt, meta,
                                       static_cast<std::int64_t>(in_shape[2]),
                                       static_cast<std::int64_t>(in_shape[3]),
                                       merge_err);
        if (!merged) {
            LOG_ERROR("[V3] 原始输出合并失败: {}", merge_err);
            return false;
        }
        LOG_INFO("[V3] 合并: nc={} reg_max={} anchors={} block_order={} 尺度={} "
                 "（det 原始块 → RawPrediction 已解码行 + kpt 通道）",
                 merged->nc, merged->reg_max, merged->anchors,
                 merged->block_order, merged->scale_hw.size());

        if (opt.multitask) {
            ok_all = v3_run_multitask_postprocess(
                plan, *merged, reg, opt, class_names, f,
                "t11-f" + std::to_string(f), store);
        } else {
            v3pp::PostprocessConfig cfg2 = v3pp::default_postprocess_config();
            cfg2.nms.conf_threshold = opt.conf_threshold;
            v3_print_det_only_candidates(*merged, class_names, cfg2, f, opt.out_dir);
        }
    }
    if (!ok_all) return false;

    if (opt.multitask) {
        v3_print_temporal_stats(store);
    }
    v3_print_session_stats(plan, session.stats());
    LOG_INFO("[V3] 入口口径: {}（{}）", opt.multitask ? "multitask" : opt.entry,
             entry_note);
    LOG_INFO("[V3] ===== V3 分支运行结束（本次运行实况，不参与对拍） =====");
    return true;
}

// ==================== 主菜单 ====================

static void main_menu(RunAppConfig& app_cfg) {
    while (true) {
        ui::interactive_menu menu;
        menu.set_title("YOLOv8 实时推理工具");
        menu.set_subtitle("选择操作");

        std::string status = "模型: " +
            (app_cfg.model_name.empty() ? std::string("(未设置)") : app_cfg.model_name);
        status += " | 相机: " + std::to_string(app_cfg.camera_index) +
                  " (" + camera_kind_to_string(app_cfg.camera_kind) + ")";
        menu.add_item(ui::menu_item(1, "开始推理", status));
        menu.add_item(ui::menu_item(2, "配置参数", "修改推理参数"));
        menu.add_item(ui::menu_item(0, "退出"));

        auto result = menu.run();
        if (result.action != ui::menu_action::selected) break;

        switch (result.selected_id) {
            case 1: run_inference(app_cfg); break;
            case 2: config_menu(app_cfg); break;
            case 0: return;
        }
    }
}

// ==================== 主函数 ====================

// [T11] V3 无人值守入口的用法（不打开相机/GUI；合成输入或 --image 真实图片）
static void v3_print_usage() {
    LOG_INFO("用法: run_yolov8 [--v3] [--entry onnx|json] [--model <名>] [--image <路径>]");
    LOG_INFO("                  [--frames N] [--threads N] [--conf X] [--out <目录>] [--multitask]");
    LOG_INFO("  --v3            进入 V3 引擎分支（缺省无参数 ⇒ 原交互菜单，V1/V2 可用）");
    LOG_INFO("  --engine v1|v2|v3  选引擎分支：v3 = 同 --v3；v1/v2 = 不进 V3、退回原交互菜单");
    LOG_INFO("  --entry onnx    标准 ONNX 直接 lowering 到 IR（主路径，缺省）");
    LOG_INFO("  --entry json    JSON+ONNX 旧版兼容入口（非主路径，yolov8n-office-old）");
    LOG_INFO("  --model <名>    res/models/ 下模型目录名（缺省 yolov8n-office）");
    LOG_INFO("  --image <路径>  用真实图片输入（缺省确定性合成输入）");
    LOG_INFO("  --frames N      连续执行帧数（缺省 1；多任务时序计数按帧累计）");
    LOG_INFO("  --threads N     编译线程预算（缺省 4，固定值保证 plan_hash 可复现）");
    LOG_INFO("  --conf X        det-only 解码的 NMS 置信度门（缺省 0.25）");
    LOG_INFO("  --out <目录>    结构化候选 JSON 落盘目录（缺省不落盘）");
    LOG_INFO("  --multitask     多任务 nc=4 合成 IR（T5 内置用例）+ 七步后处理");
}

// 解析 V3 无人值守参数；返回 false 表示参数要求打印用法并退出
static bool parse_v3_args(int argc, char** argv, bool& v3_mode, V3DemoOptions& opt) {
    // 先按 ACP → UTF-8 归一（窄 argv 是 ANSI 代码页，不是 UTF-8；见上面的说明）
    std::vector<std::string> args;
    args.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i) args.push_back(v3_ansi_arg_to_utf8(argv[i]));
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
        } else if (a == "--multitask") {
            v3_mode = true;
            opt.multitask = true;
        } else if (a == "--engine") {
            const char* v = need_value("--engine");
            if (!v) return false;
            if (std::string(v) == "v3") v3_mode = true;
            else if (std::string(v) == "v1" || std::string(v) == "v2") v3_mode = false;
            else {
                LOG_ERROR("[V3] --engine 只支持 v1|v2|v3");
                return false;
            }
        } else if (a == "--entry") {
            const char* v = need_value("--entry");
            if (!v) return false;
            opt.entry = v;
            if (opt.entry != "onnx" && opt.entry != "json") {
                LOG_ERROR("[V3] --entry 只支持 onnx|json");
                return false;
            }
        } else if (a == "--model") {
            const char* v = need_value("--model");
            if (!v) return false;
            const std::string model_dir = v;
            // T11 残留③：--model 只接受 res/models/ 下的**目录名**。路径输入（分隔符或
            // .onnx 后缀）在旧版会被当成目录名去拼，报错误导 ⇒ 这里明确拒绝并给替代入口。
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
                return false;
            }
            opt.model = v;
        } else if (a == "--image") {
            const char* v = need_value("--image");
            if (!v) return false;
            opt.image = v;
        } else if (a == "--frames") {
            const char* v = need_value("--frames");
            if (!v) return false;
            opt.frames = std::max(1, std::atoi(v));
        } else if (a == "--threads") {
            const char* v = need_value("--threads");
            if (!v) return false;
            opt.thread_budget = std::max(1, std::atoi(v));
        } else if (a == "--conf") {
            const char* v = need_value("--conf");
            if (!v) return false;
            opt.conf_threshold = std::atof(v);
        } else if (a == "--out") {
            const char* v = need_value("--out");
            if (!v) return false;
            opt.out_dir = v;
        } else if (a == "--help" || a == "-h") {
            v3_print_usage();
            return false;
        } else {
            LOG_WARN("[V3] 忽略未知参数: {}（--help 查看用法）", a);
        }
    }
    return true;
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
        if (!parse_v3_args(argc, argv, v3_mode, v3opts)) {
            return 0;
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
