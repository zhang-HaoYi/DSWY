// examples/model/ui/run_menu.cpp
// 推理子菜单（顶层「推理」进入）与推理参数配置菜单（11 项 + 返回；含相机/视频/
// 实时截图流三源配置）。0 项由「退出」改为「[返回]」（顶层新增）。

#include "ui/run_menu.h"

#include "app_config.h"
#include "pose_model_detect.h"
#include "run/run_common.h"
#include "run/start_inference.h"
#include "ui/ui_session.h"

#include <string>
#include <vector>
#include <cctype>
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
// 实时截图流：window_manager 枚举可见窗口（header-only），scheme 名/解析来自 app_config
#include "CV/capture/window_manager.h"
#include "CV/capture/screenshot/screenshot_scheme.h"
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

// 窗口标题可打印判定：GetWindowTextA 返回系统 ANSI 代码页标题，ASCII 字节按
// std::isprint 判定；非 ASCII 字节属于多字节字符（如中文标题），存在即视为
// 含可打印字符，否则中文窗口会被单字节 isprint 全部过滤掉。
static bool title_has_printable_char(const std::string& ansi_title) {
    for (unsigned char ch : ansi_title) {
        if (std::isprint(ch) || ch >= 0x80) return true;
    }
    return false;
}

static void run_submenu(RunAppConfig& app_cfg) {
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
        // 输入源指示：统一经 input_source() 推导三态（相机/视频/实时截图流）
        const ModelInputSource source = input_source(app_cfg);
        status += std::string(" | 输入: ") + model_input_source_name(source);
        if (source == ModelInputSource::video) {
            status += " " + basename_of(app_cfg.video_path);
        } else if (source == ModelInputSource::screenshot) {
            status += std::string(" ") + screenshot_scheme_name(app_cfg.screenshot_scheme) +
                      " (" + (app_cfg.screenshot_window_title.empty()
                                  ? std::string("未选窗口")
                                  : app_cfg.screenshot_window_title) + ")";
        }
        // T4/C2：v1/v2 引擎 + pose 模型 ⇒ 状态行提示不支持并禁用「开始推理」
        PoseFact pose_fact;
        bool pose_blocked = false;
        if (app_cfg.engine != DemoEngine::V3 && !app_cfg.model_name.empty()) {
            ModelManager pose_mgr;
            pose_fact = detect_model_pose(pose_mgr, app_cfg.model_name);
            pose_blocked = pose_fact.is_pose;
        }
        if (pose_blocked) {
            status += std::string(" | ") + kPoseV1RejectText + "（依据: " +
                      pose_fact.basis + "）";
        }
        menu.add_item(ui::menu_item(1, "开始推理", status, !pose_blocked));
        menu.add_item(ui::menu_item(2, "配置参数", "修改推理参数"));
        menu.add_item(ui::menu_item(0, "[返回]"));

        auto result = run_menu(menu);
        if (result.action != ui::menu_action::selected) break;

        switch (result.selected_id) {
            case 1: start_inference(app_cfg); break;
            case 2: run_config_menu(app_cfg); break;
            case 0: return;
        }
    }
}

// ==================== 参数配置菜单 ====================

void run_config_menu(RunAppConfig& app_cfg) {
    while (true) {
        ui::interactive_menu menu;
        menu.set_title("推理参数配置");
        menu.set_subtitle("选择要修改的参数，ESC 返回主菜单");

        // 三源互斥：相机两项仅在当前输入源为相机时可用（视频/截图流锁定）
        const ModelInputSource current_source = input_source(app_cfg);
        const bool camera_locked = current_source != ModelInputSource::camera;
        const char* lock_reason = current_source == ModelInputSource::screenshot
            ? " [已锁定：已选实时截图流]"
            : " [已锁定：已选视频源]";
        menu.add_item(ui::menu_item(1, "相机位置 (Camera Index)",
            "当前: " + std::to_string(app_cfg.camera_index) +
                (camera_locked ? lock_reason : ""), !camera_locked));
        menu.add_item(ui::menu_item(2, "相机类型 (Camera Type)",
            "当前: " + camera_kind_to_string(app_cfg.camera_kind) +
                (camera_locked ? lock_reason : ""), !camera_locked));
        // T4/C2：当前模型为 pose 且引擎为 v1/v2 时，模型项状态行显示不支持
        PoseFact pose_fact;
        bool pose_blocked = false;
        if (app_cfg.engine != DemoEngine::V3 && !app_cfg.model_name.empty()) {
            ModelManager pose_mgr;
            pose_fact = detect_model_pose(pose_mgr, app_cfg.model_name);
            pose_blocked = pose_fact.is_pose;
        }
        std::string model_desc = app_cfg.model_name.empty()
            ? std::string("当前: (未设置)")
            : "当前: " + app_cfg.model_name;
        if (pose_blocked) {
            model_desc += std::string(" | ") + kPoseV1RejectText;
        }
        menu.add_item(ui::menu_item(3, "模型选择 (Model)", model_desc));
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
        // V3 走 v3 链路。D1-v3：V3 不另立模型/设备配置项——模型取第 3 项、设备取
        // 第 6 项、混合精度取第 7 项；图像获取口（相机/视频/实时截图流）为
        // V1/V2/V3 共用配置面。入口/后处理形态由模型目录与编译后的 plan 自行判定，
        // 帧数固定 3 帧在途、编译预算 = 运行期池核心线程数（见 v3_demo_thread_budget）、无落盘。
        menu.add_item(ui::menu_item(9, "推理引擎 (Engine)",
            std::string("当前: ") + demo_engine_name(app_cfg.engine) +
            (app_cfg.engine == DemoEngine::V1 ? " (缺省)" : "")));
        // C13 视频输入源（与相机双向互斥的第三种输入源）：
        // 视频模式 → 本项显示视频路径、相机两项锁定；显式选过相机 → 本项显示
        // 锁定提示（解除与切换动作在本项子菜单内，避免死锁）
        std::string video_desc;
        if (current_source == ModelInputSource::screenshot) {
            video_desc = "[已锁定：已选实时截图流]（三源互斥，子菜单内可切换）";
        } else if (!app_cfg.video_path.empty()) {
            video_desc = "当前: " + basename_of(app_cfg.video_path) + "（视频模式，相机已锁定）";
        } else if (app_cfg.camera_chosen) {
            video_desc = "[已锁定：已选相机]（与相机互斥，子菜单内可切换）";
        } else {
            video_desc = "当前: 未设置（与相机互斥）";
        }
        menu.add_item(ui::menu_item(10, "视频源 (Video Source)", video_desc));
        std::string shot_desc;
        if (current_source == ModelInputSource::screenshot) {
            shot_desc = std::string("当前: ") + screenshot_scheme_name(app_cfg.screenshot_scheme) +
                        " / " + (app_cfg.screenshot_window_title.empty()
                                     ? std::string("未选窗口")
                                     : app_cfg.screenshot_window_title);
        } else if (current_source == ModelInputSource::video) {
            shot_desc = "[已锁定：已选视频源]（三源互斥，子菜单内可切换）";
        } else {
            shot_desc = "[已锁定：已选相机]（三源互斥，子菜单内可切换）";
        }
        menu.add_item(ui::menu_item(11, "实时截图流 (Screenshot Stream)", shot_desc));
        menu.add_item(ui::menu_item(0, "[返回主菜单]"));

        auto result = run_menu(menu);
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

            auto cam_result = run_menu(cam_menu);
            if (cam_result.action == ui::menu_action::selected) {
                if (cam_result.selected_id > 0 &&
                    cam_result.selected_id <= static_cast<int>(cams.size())) {
                    app_cfg.camera_index = cams[cam_result.selected_id - 1];
                    LOG_INFO("已选择相机索引: {}", app_cfg.camera_index);
                } else if (cam_result.selected_id == -2) {
                    std::string val = ::app::input_text("手动输入相机索引:",
                        std::to_string(app_cfg.camera_index));
                    if (!val.empty()) app_cfg.camera_index = std::stoi(val);
                }
                if (cam_result.selected_id != 0 &&
                    cam_result.action == ui::menu_action::selected) {
                    // 统一互斥动作：显式选相机，清视频/截图字段
                    select_input_source(app_cfg, ModelInputSource::camera);
                    LOG_INFO("已选择相机输入（三源互斥）：视频源与实时截图流已锁定");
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

            auto kind_result = run_menu(kind_menu);
            if (kind_result.action == ui::menu_action::selected) {
                if (kind_result.selected_id == 1) app_cfg.camera_kind = CameraKind::Rgb;
                else if (kind_result.selected_id == 2) app_cfg.camera_kind = CameraKind::Depth;
                else if (kind_result.selected_id == 3) app_cfg.camera_kind = CameraKind::Stereo;
                LOG_INFO("相机类型: {}", camera_kind_to_string(app_cfg.camera_kind));
                // 统一互斥动作：选择相机类型同样视为显式选择相机
                select_input_source(app_cfg, ModelInputSource::camera);
                LOG_INFO("已选择相机输入（三源互斥）：视频源与实时截图流已锁定");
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

            auto model_result = run_menu(model_menu);
            if (model_result.action == ui::menu_action::selected &&
                model_result.selected_id > 0 &&
                model_result.selected_id <= static_cast<int>(names.size())) {
                app_cfg.model_name = names[model_result.selected_id - 1];
                LOG_INFO("已选择模型: {}", app_cfg.model_name);
                if (app_cfg.engine != DemoEngine::V3) {
                    ModelManager pose_mgr;
                    const PoseFact chosen = detect_model_pose(pose_mgr, app_cfg.model_name);
                    if (chosen.is_pose) {
                        LOG_WARN("{}：所选模型为 pose（依据: {}）；请把推理引擎切换为 V3",
                                 kPoseV1RejectText, chosen.basis);
                    }
                }
            }
        }
        else if (choice == 4) {
            std::string val = ::app::input_text("输入置信度阈值 (0~1):",
                std::to_string(app_cfg.conf_threshold));
            if (!val.empty()) app_cfg.conf_threshold = std::stof(val);
        }
        else if (choice == 5) {
            std::string val = ::app::input_text("输入 NMS IoU 阈值 (0~1):",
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

            auto dev_result = run_menu(dev_menu);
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

            auto mp_result = run_menu(mp_menu);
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

            auto mc_result = run_menu(mc_menu);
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

            auto eng_result = run_menu(eng_menu);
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
        else if (choice == 10) {
            // C13 视频输入源子菜单：与相机双向互斥的切换面。
            // 视频模式：重新选视频 / 改用相机（清除视频源并锁定视频项）；
            // 相机锁定态：显式切换到视频模式（解除相机锁定）；未选择态：直接选视频。
            ui::interactive_menu vid_menu;
            vid_menu.set_title("视频源 (Video Source)");
            vid_menu.set_subtitle("与相机互斥：选视频锁相机，选相机锁视频");
            if (!app_cfg.video_path.empty()) {
                vid_menu.add_item(ui::menu_item(1, "重新选择视频文件",
                    "当前: " + basename_of(app_cfg.video_path)));
                vid_menu.add_item(ui::menu_item(2, "改用相机（清除视频源）",
                    "解除视频模式，相机两项恢复可选（视频项转为锁定提示）"));
            } else if (app_cfg.camera_chosen) {
                vid_menu.add_item(ui::menu_item(1, "切换到视频模式并选择文件（解除相机锁定）",
                    "选择视频后相机两项将被锁定"));
            } else {
                vid_menu.add_item(ui::menu_item(1, "选择视频文件",
                    "输入视频路径（选择后相机两项将被锁定）"));
            }
            vid_menu.add_item(ui::menu_item(0, "[返回]"));

            auto vid_result = run_menu(vid_menu);
            if (vid_result.action == ui::menu_action::selected) {
                if (vid_result.selected_id == 1) {
                    std::string p = ::app::input_text("输入视频文件路径:", app_cfg.video_path);
                    if (!p.empty()) {
                        select_input_source(app_cfg, ModelInputSource::video);
                        app_cfg.video_path = p;
                        LOG_INFO("已选择视频源: {}（三源互斥：相机与截图流已锁定）", basename_of(p));
                    }
                } else if (vid_result.selected_id == 2) {
                    select_input_source(app_cfg, ModelInputSource::camera);
                    LOG_INFO("已改用相机输入（三源互斥）：视频源与截图流已清除");
                }
            }
        }
        else if (choice == 11) {
            // 实时截图流二级配置界面：截图函数（六 scheme 三级子菜单）+ 目标窗口
            //（枚举可见窗口 + isprint 过滤三级子菜单）；推理后端在上级共用。
            while (true) {
                ui::interactive_menu shot_menu;
                shot_menu.set_title("实时截图流配置");
                shot_menu.set_subtitle("与相机/视频三选一；同一画面走现有推理引擎");
                shot_menu.add_item(ui::menu_item(1, "截图函数 (Capture Scheme)",
                    "当前: " + std::string(screenshot_scheme_name(app_cfg.screenshot_scheme))));
                shot_menu.add_item(ui::menu_item(2, "目标窗口 (Target Window)",
                    app_cfg.screenshot_window_title.empty()
                        ? std::string("当前: 未选择")
                        : std::string("当前: ") + app_cfg.screenshot_window_title));
                shot_menu.add_item(ui::menu_item(0, "[返回配置界面]"));

                auto shot_result = run_menu(shot_menu);
                if (shot_result.action != ui::menu_action::selected ||
                    shot_result.selected_id == 0) break;

                if (shot_result.selected_id == 1) {
                    // 三级：六 scheme 子菜单，选完返回二级
                    ui::interactive_menu scheme_menu;
                    scheme_menu.set_title("选择截图函数 (Capture Scheme)");
                    const capture_scheme schemes[] = {
                        capture_scheme::gdi, capture_scheme::gdi_plus,
                        capture_scheme::bitblt, capture_scheme::dx12,
                        capture_scheme::opengl, capture_scheme::vulkan
                    };
                    for (size_t i = 0; i < 6; ++i) {
                        scheme_menu.add_item(ui::menu_item(static_cast<int>(i + 1),
                            screenshot_scheme_name(schemes[i]),
                            schemes[i] == app_cfg.screenshot_scheme ? "[已选]" : ""));
                    }
                    scheme_menu.add_item(ui::menu_item(0, "[返回]"));
                    auto scheme_result = run_menu(scheme_menu);
                    if (scheme_result.action == ui::menu_action::selected &&
                        scheme_result.selected_id >= 1 &&
                        scheme_result.selected_id <= 6) {
                        app_cfg.screenshot_scheme = schemes[scheme_result.selected_id - 1];
                        LOG_INFO("截图函数: {}", screenshot_scheme_name(app_cfg.screenshot_scheme));
                    }
                } else if (shot_result.selected_id == 2) {
                    // 三级：可见窗口列表，标题含可打印字符才显示；选中直接用 hwnd
                    //（不按标题回查，避免同名窗口歧义）
                    ui::interactive_menu win_menu;
                    win_menu.set_title("选择目标窗口 (Target Window)");
                    const auto windows = CV::capture::WindowManager::enum_visible_windows();
                    std::vector<size_t> printable;
                    for (size_t i = 0; i < windows.size(); ++i) {
                        if (title_has_printable_char(windows[i].title)) printable.push_back(i);
                    }
                    for (size_t i = 0; i < printable.size(); ++i) {
                        const auto& info = windows[printable[i]];
                        // 标题按 ACP(ANSI) -> UTF-8 转入 UI 与日志，避免控制台乱码
                        const std::string title_utf8 = demo_ansi_to_utf8(info.title.c_str());
                        win_menu.add_item(ui::menu_item(static_cast<int>(i + 1), title_utf8,
                            info.hwnd == app_cfg.screenshot_window_handle ? "[已选]" : ""));
                    }
                    if (printable.empty()) {
                        win_menu.add_item(ui::menu_item(-1, "未发现可打印标题的可见窗口",
                            "请先打开一个带标题的窗口", false));
                    }
                    win_menu.add_item(ui::menu_item(0, "[返回]"));
                    auto win_result = run_menu(win_menu);
                    if (win_result.action == ui::menu_action::selected &&
                        win_result.selected_id >= 1 &&
                        win_result.selected_id <= static_cast<int>(printable.size())) {
                        const auto& picked = windows[printable[win_result.selected_id - 1]];
                        // 选中窗口即显式选择截图流：统一互斥动作清相机/视频字段；
                        // 标题按 ACP(ANSI) -> UTF-8 保存，与 UI/CLI 口径一致
                        const std::string picked_title = demo_ansi_to_utf8(picked.title.c_str());
                        select_input_source(app_cfg, ModelInputSource::screenshot);
                        app_cfg.screenshot_window_handle = picked.hwnd;
                        app_cfg.screenshot_window_title = picked_title;
                        LOG_INFO("已选择截图流目标窗口: {}（三源互斥：相机与视频已锁定）",
                                 picked_title);
                    }
                }
            }
        }
    }
}

void run_run_menu(RunAppConfig& app_cfg) {
    run_submenu(app_cfg);
}

} // namespace app
