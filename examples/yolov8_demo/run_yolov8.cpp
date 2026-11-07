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
#include <map>
#include <memory>
#include <mutex>
#include <optional>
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

using namespace AI::neural_network;
using namespace AI::neural_network::inference;
using namespace AI::neural_network::data;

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
//   不乱序交付）、满队列丢最旧；**没有 submit_frame 裸帧入口**（只收 Tensor）⇒
//   本类在提交线程做 letterbox（与 V1 worker 内同一 letterbox_bgr_to_nchw，
//   数值一致）；**没有运动补偿** ⇒ 由 run_inference 启动日志明示不生效（不静默）。
//   取回侧一次排干、保留最新一帧，对齐 V1「单槽最新覆盖」的显示语义。
//
// 滚动性能统计口径：单帧「提交 → 取回」的墙钟耗时，**含解码**（库内 predict =
// 前向 + 解码，与 InferenceResult.elapsed_ms 的解码口径一致，也与本文件既有打印
// 的预测耗时口径一致）；V1 另含入队等待与 worker 内 letterbox，V2 另含入队等待与
// 提交线程 letterbox——即整条异步管线的感知延迟，正是相机场景下横向对比 V1/V2
// 的指标。窗口打印：每 kPerfPrintFrames 帧或每 kPerfPrintSeconds 秒（先到者）一行。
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

    // 按 rev 装配其中一条在途层（另一条不构造：空接管会打"引擎为空"告警且白起线程）
    DemoAsyncLayer(InferRev rev,
                   std::unique_ptr<InferenceEngine> v1,
                   std::unique_ptr<IInferenceEngine> v2,
                   AsyncInferenceEngine::Options v1_opts)
        : rev_(rev) {
        if (rev_ == InferRev::V2) {
            if (v2) {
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
            // V2 在途层只收 Tensor（无 submit_frame 裸帧入口）⇒ 提交线程做 letterbox。
            // 画布用 k_input_size：与循环内 compute_letterbox_meta、以及
            // fill_postprocess_from_config 写进 pcfg.input_h 的是同一常量（单一事实源）。
            data::letterbox_meta meta;
            auto lb = letterbox_bgr_to_nchw(bgr, width, height, k_input_size, meta);
            if (!lb.ok()) {
                if (!lb_warned_) {
                    LOG_WARN("V2 提交侧 letterbox 失败（本告警仅打一次）: {}", lb.message());
                    lb_warned_ = true;
                }
                return 0;
            }
            Tensor input({1u, 3u, k_input_size, k_input_size}, lb.value());
            return v2_->submit(std::move(input), id);
        }
        return v1_->submit_frame(bgr, width, height, id);
    }

    /// 取回一帧结果（循环体改前原句的落点）
    std::optional<Result> try_take_result() {
        if (v2_) {
            // V2 保序交付：一次排干全部可交付结果、保留最新一帧显示
            //（对齐 V1 单槽最新覆盖的显示语义：显示端永远拿最新完成结果）
            std::optional<Result> latest;
            while (true) {
                auto p = v2_->try_take_result();
                if (!p) break;
                latest = Result{std::move(p->result), p->frame_id};
            }
            if (latest) note_take_(*latest);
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

private:
    // 单帧「提交→取回」记账 + 滚动窗口打印（rev 标签 / 窗口帧数 / 平均与最新耗时 / 等效 FPS）
    void note_take_(const Result& r) {
        const auto now = std::chrono::steady_clock::now();
        double lat_ms = 0.0;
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
        win_sum_ms_ += lat_ms;
        win_last_ms_ = lat_ms;
        const double win_s =
            std::chrono::duration<double>(now - win_begin_).count();
        if (win_frames_ < kPerfPrintFrames && win_s < kPerfPrintSeconds) return;
        const double avg_ms =
            win_sum_ms_ / static_cast<double>(win_frames_);
        // 等效 FPS = 窗口取回帧数 / 窗口墙钟时长（取回端吞吐，含采集与排队间隙）
        const double fps = win_s > 0.0
            ? static_cast<double>(win_frames_) / win_s : 0.0;
        LOG_INFO("性能 [{}] 窗口 {} 帧 | 平均 {:.2f} ms | 最新 {:.2f} ms | 等效 {:.1f} FPS",
                 infer_rev_name(rev_), win_frames_, avg_ms, win_last_ms_, fps);
        win_frames_ = 0;
        win_sum_ms_ = 0.0;
        win_last_ms_ = 0.0;
        win_begin_ = now;
    }

    static constexpr size_t kPerfPrintFrames = 60;     // 每 60 帧滚动打印一次
    static constexpr double kPerfPrintSeconds = 1.0;   // 或每 1 秒（先到者）
    static constexpr size_t kSubmitLogCap = 1024;      // 提交时间戳日志上限

    InferRev rev_;
    std::unique_ptr<AsyncInferenceEngine> v1_;   // V1（缺省）在途层
    std::unique_ptr<AsyncParallelEngine> v2_;    // V2 在途层

    // 提交时间戳（frame_id → 提交时刻）。submit_frame/try_take_result 只在推理循环
    // 主线程调用（单线程访问），锁仅作防御性保护。
    mutable std::mutex submit_m_;
    std::map<uint64_t, std::chrono::steady_clock::time_point> submit_tp_;
    uint64_t next_frame_id_ = 0;
    bool lb_warned_ = false;

    // 滚动性能窗口
    size_t win_frames_ = 0;
    double win_sum_ms_ = 0.0;
    double win_last_ms_ = 0.0;
    std::chrono::steady_clock::time_point win_begin_{};
};

// ==================== 推理运行 ====================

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
    //     - V2：AsyncParallelEngine（缺省 3 帧在途、保序交付、满队列丢最旧；该层只收
    //       Tensor ⇒ 提交侧 letterbox、无运动补偿——见 DemoAsyncLayer 类注释）。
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
        LOG_INFO("V2 在途层: AsyncParallelEngine（max_inflight={}，保序交付，满队列丢最旧）",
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
                 "dropped={} completed={} failed={} delivered={} dropped_out={} "
                 "in_flight={} peak_in_flight={} peak_concurrent={}",
                 st2->submitted, st2->accepted, st2->dropped, st2->completed,
                 st2->failed, st2->delivered, st2->dropped_output,
                 st2->in_flight, st2->peak_in_flight, st2->peak_concurrent);
    }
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

int main() {
    // 初始化网络库（HTTP 下载需要）
    network::network_init net_init;

    // 初始化线程池（自适应硬件核心数；相机采集线程依赖）
    auto& pool = thread::get_pool();
    if (!pool.is_initialized()) {
        pool.init();  // 使用默认参数：core_threads = hardware_concurrency()
    }

    RunAppConfig app_cfg;
    main_menu(app_cfg);
    return 0;
}
