#pragma once

/**
 * @file app_config.h
 * @brief 应用配置结构与公共辅助（训练/推理两套配置 + 重复定义去重合并）
 *
 * 原 examples/yolov8_demo 的 train_yolov8.cpp 与 run_yolov8.cpp 各自定义了
 * GpuBackendType 与 device_to_string，本文件合并为唯一一份；
 * TrainAppConfig / RunAppConfig / V3DemoOptions 三个配置结构、V3 文件级常量与
 * 资源扫描、转字符串辅助集中在此，供 ui、train、run 各模块共用。
 */

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "AI/neural_network/inference/infer_rev.h"
#include "CV/capture/screenshot/screenshot_scheme.h"
#include "mylib/result.hpp"

namespace app {

using AI::neural_network::inference::InferRev;
// 截图 scheme / 窗口句柄类型在本 demo 内沿用 CV 侧定义（唯一事实源），
// 不另造平行枚举；to_string / parse_scheme 也直接复用其实现。
using CV::capture::screenshot::capture_scheme;
using CV::capture::screenshot::window_handle;

// letterbox 画布边长（与训练侧 DatasetConfig.img_size=640 一致；原 run 侧
// 文件级常量 k_input_size，按命名规范改为 kInputSize 并上移公共头）
constexpr std::size_t kInputSize = 640;

// ==================== 枚举（两文件重复定义，此处合并） ====================

// GPU 后端类型（用于选择 GL 或 DX12）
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

// [D1-v2] 推理引擎（demo 层唯一选择面，与 V1/V2 同构的「配置参数 -> 推理引擎」）。
// 库头 enum class InferRev 仍只表达 V1/V2（不改库头）：选 V1/V2 时映射到
// RunAppConfig::infer_rev（只经 create_inference_engine(InferRev) 传给引擎），
// 选 V3 时走「前端 -> 编译 -> 执行器 -> 后处理」的 v3 链路（不是 InferRev 取值）。
enum class DemoEngine {
    V1,        // 库 V1：串行定锚（缺省）
    V2,        // 库 V2：并行流水线
    V3         // 库 v3：编译执行
};

// [T5-B] 训练引擎（demo 层唯一选择面，形制照推理界面的 DemoEngine）：
// - V1 = 库 v1 B 栈 DAGTrainer（冻结，仅作数据导出/功能基线）：产物保持三件套
//   _config.json + .onnx + class_name.txt，行为与输出逐字不改；
// - V3 = v3 训练后端（配置 -> IR -> train 计划 -> Trainer）：产物 ONNX-only
//   （<name>.onnx + class_name.txt，不写 _config.json）。
enum class DemoTrainEngine {
    V1,        // v1 DAGTrainer（冻结基线，缺省）
    V3         // v3 训练后端（ONNX-only）
};

// ==================== V3 文件级常量（原 run_yolov8.cpp，V3DemoOptions 依赖，上移） ====================

// GPU 流水线的队列深度（T10.3 只有单帧 GPU 执行器，3 帧在途靠 V3GpuPipe 队列承载）
constexpr int kDemoV3Inflight = 3;
// CPU 臂在途上限 = 1（用户 2026-11-22 裁定：demo 的 CPU 臂改 latency 模式）。
// 理由：执行器的内联执行只在 max_inflight==1（且 inline_policy=auto_single_frame，缺省）时
// 开启（executor.cpp:432-437）；3 帧在途时节点全走池任务派发、实测 nodes_inlined=0，
// sopts.inline_intraop 空转。单帧在途 + 内联 => 算子内 intraop 提示真正生效。
constexpr int kDemoV3CpuInflight = 1;
// 无相机（回退合成输入/图片）时跑的帧数 = 一个在途窗口，跑完回菜单
constexpr int kDemoV3FallbackFrames = 3;
// 台账基线：ONNX office + budget=4 + 合成输入的帧校验和（旧 demo 基线，十进制）。
// 打印格式不改；比较用本常量（十进制真值）。
constexpr std::uint64_t kDemoV3BaselineChecksum = 12695833469466058055ull;

// ==================== 应用配置结构 ====================

struct TrainAppConfig {
    // 基础参数
    std::string model_name = "yolov8n";  // 默认使用 yolov8n 预设
    std::string selected_preset_name;   // 用户显式选择的网络预设名（空=未选择过，回退按 model_name 匹配）
    std::string network_config_path;    // 网络结构配置文件路径（.json / .yaml）
    std::string dataset_path;           // 数据集路径
    std::string checkpoint_dir;         // 检查点目录（空=自动生成）
    std::string vis_dir;                // 可视化目录（空=自动生成）

    // 训练超参数
    int epochs = 100;
    int batch_size = 8;                 // 用户裁定：默认 n=8（n=10 为未做优化的档位）
    GpuBackendType gpu_backend = GpuBackendType::DirectX12;  // GPU 后端选择
    float learning_rate = 0.01f;
    float weight_decay = 0.0005f;
    std::string optimizer = "sgd";
    std::string lr_scheduler_type = "cosine";
    int warmup_epochs = 3;
    float warmup_lr = 0.001f;
    float final_lr = 0.0001f;
    int save_every = 0;
    int log_every = 1;  // 默认每轮输出日志
    int val_interval = 10;  // 默认每10轮验证一次
    bool test_on_finish = false;
    bool autocast = true;   // fp16 混合精度训练（demo 默认开启；库层 TrainConfig/TrainOptions 缺省仍为 false）
                            // 仅 GPU 路径生效，CPU 下 no-op——OFF 轨位级铁律由库层缺省保证
    // T13：动态 loss scaling（与 v1 TrainConfig 同字段、同默认；0=库侧默认 65536/2000）。
    // v3 消费；v1 的 train_common 映射保持原样（字段默认 0 时行为不变）。
    float loss_scale_init = 0.0f;
    int loss_scale_growth_interval = 0;

    // 可视化配置
    bool vis_enabled = true;   // 默认开启可视化
    bool loss_curve_enabled = true;
    bool confusion_matrix_enabled = true;
    bool pr_curve_enabled = true;
    bool f1_curve_enabled = true;
    // C11 探针图片禁令：关闭逐样本探针图（val_epoch_N_s<idx>.png）落盘，
    // 只保留 val_epoch_N.png 拼图与曲线（库侧开关默认仍为开启，既有测试不破）
    bool vis_per_sample_enabled = false;

    // 导出配置
    bool export_enabled = true;  // 默认启用导出
    bool export_onnx = true;
    bool export_json = false;
    bool export_yaml = false;

    // [T5-B] 训练引擎选择（缺省 V1 = 冻结基线，行为与改前逐字一致）。
    // 只影响「开始训练」的路由与产物形态，不改任何训练超参字段的语义。
    DemoTrainEngine train_engine = DemoTrainEngine::V1;
};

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
    // V3 走 v3 链路，模型/入口/后处理形态/帧数/线程预算/输出目录不再是配置项。
    DemoEngine engine = DemoEngine::V1;
    // [T7] V1/V2 的推理版本载体：缺省 V1（串行定锚，行为与既有版本一致）。本字段只是
    // demo 层的选择载体，取值只经 create_inference_engine(InferRev) 作为引擎初始化参数
    // 传入。engine 选 V1/V2 时二者保持同步映射（见 demo_engine_to_infer_rev）。
    InferRev infer_rev = InferRev::V1;
    // C13 视频输入模式：与相机双向互斥的第三种输入源（非空 = 播放该视频文件）
    std::string video_path;
    // C13 反向互斥提示：用户在配置菜单显式选择过相机后，视频项显示锁定提示
    //（与 video_path 的视频模式锁定互为反向；切换动作在视频子菜单内显式解除）
    bool camera_chosen = false;
    // 实时截图流输入源：与视频/相机三者互斥。scheme 六值（gdi/gdi_plus/bitblt/
    // dx12/opengl/vulkan）沿用库侧 capture_scheme；窗口句柄来自窗口枚举后的
    // WindowInfo.hwnd 或 CLI 标题查找结果，标题仅作回显/查找用。
    capture_scheme screenshot_scheme = capture_scheme::gdi;
    window_handle screenshot_window_handle = nullptr;
    std::string screenshot_window_title;
    // 显式选择过截图流的标记。缺省为相机路径（camera_chosen=false 且 video_path 空），
    // 输入源统一由 input_source() 从其三源标记推导；互斥动作由 select_input_source()
    // 统一设置三个标记，保证 UI/CLI/运行期三处同口径。
    bool screenshot_chosen = false;
};

// ==================== V3 演示选项 ====================

struct V3DemoOptions {
    // 模型：配置面「3. 模型选择」的目录名（res/models/<名>）；空 => 缺省 yolov8n-office
    std::string model = "yolov8n-office";
    // 真实图片输入（CLI --image）；空 => 相机（菜单）或确定性合成输入（CLI）
    std::string image;
    // 相机（菜单路径 = 真 demo）：打开真实摄像机 + imshow 实时显示，ESC 退出；
    // 相机不可用 => 告警 + 回退合成/图片输入（无实时画面），本次跑 kDemoV3FallbackFrames 帧
    // 相机显式标记：V3DemoOptions 侧用 use_camera 表达（缺省 false 表示合成输入，
    // 菜单路径由 v3_options_from_config 按 input_source 结果显式置位）。
    bool use_camera = false;
    int camera_index = 0;
    CameraKind camera_kind = CameraKind::Rgb;
    // 总帧数上限：>0 = 跑满 N 帧后返回；<=0 = 相机实时直到 ESC（菜单缺省）
    int frames = kDemoV3FallbackFrames;
    double conf_threshold = 0.25;          // 与配置面「4. 置信度阈值」同一份值
    // 设备与混合精度：直接复用配置面第 6/7 项的同一份字段（V3 不另造开关）
    GpuBackendType device = GpuBackendType::None;
    bool mixed_precision = true;           // 混合精度：对应 GpuExecOptions::fp16（仅 DX12 生效）
    // [T6] 可选任务/草种表配置（UTF-8 JSON）。空 => 不 attach（det-only 路径不变）。
    std::string task_config;
    // [T6] 可选：T1 确定性 letterbox 张量（.npy [1,3,H,W]），与 python 侧对拍用。
    std::string npy_input;
    // C13 视频输入模式：与相机互斥的第三种输入源（非空 = 播放该视频文件）
    std::string video_path;
    // 实时截图流：与视频/相机三者互斥；由 v3_options_from_config 从 RunAppConfig
    // 映射而来，字段语义与 RunAppConfig 同名成员一致。
    capture_scheme screenshot_scheme = capture_scheme::gdi;
    window_handle screenshot_window_handle = nullptr;
    std::string screenshot_window_title;
    bool screenshot_chosen = false;
    // 相机侧字段 use_camera 见上：true = 打开真实相机 + 实时显示；视频/截图流
    // 模式由 v3_options_from_config 按 input_source 结果置 false（三源互斥）。
};

// ==================== 公共辅助声明 ====================

/// 设备枚举转字符串
std::string device_to_string(GpuBackendType backend);
/// 获取文件名（不含路径）
std::string basename_of(const std::string& path);
/// 获取可执行文件所在目录下的相对路径
std::string get_resource_path(const std::string& relative);
/// 扫描 res/datasets/ 下可用的数据集
std::vector<std::string> scan_datasets();
/// 扫描 res/ 下可用的网络结构配置文件
std::vector<std::string> scan_network_configs();
/// 扫描 res/models/ 下已有项目目录
std::vector<std::string> scan_projects();
/// 引擎名（菜单当前值 / 日志）
const char* demo_engine_name(DemoEngine e);
/// 引擎 -> InferRev 映射（只有 V1/V2 取值；V3 不走库的 rev 工厂）
InferRev demo_engine_to_infer_rev(DemoEngine e);
/// 训练引擎名（训练子菜单状态行 / 配置菜单当前值 / 日志）
const char* demo_train_engine_name(DemoTrainEngine e);

// ==================== 输入源互斥统一辅助 ====================

// 三源统一判定：视频 / 截图流 / 相机。UI 状态行与禁用项、CLI 校验、运行期
// 打开块三处共用此推导，不再各写各的（用户裁定：保留字段组合、不做单一枚举
// 替换配置结构，只在判定面收敛）。
enum class ModelInputSource {
    camera,
    video,
    screenshot,
};

/// 由 RunAppConfig 的字段组合推导当前输入源。
/// 优先级：显式截图 > 视频路径 > 相机（缺省都是相机）。
ModelInputSource input_source(const RunAppConfig& cfg);
/// 由 V3DemoOptions 的字段组合推导当前输入源（口径与 RunAppConfig 一致）。
ModelInputSource input_source(const V3DemoOptions& opt);
/// 多源并存校验：三者同时有任两项生效即返回 invalid_argument 且写明冲突组合。
mylib::result<void> validate_mutex(const RunAppConfig& cfg);
mylib::result<void> validate_mutex(const V3DemoOptions& opt);

/// 把配置结构切到指定输入源：清除另两源字段，设置本源生效标记。
/// 供 TUI 三个子菜单共用，保证 UI 动作与运行期判定同口径。
void select_input_source(RunAppConfig& cfg, ModelInputSource source);
/// 输入源名（状态行 / CLI 摘要 / 日志，三态）
const char* model_input_source_name(ModelInputSource source);
/// 截图 scheme 名（复用库侧 to_string，空指针安全）
const char* screenshot_scheme_name(capture_scheme scheme);
/// 由字符串解析截图 scheme（复用库侧 parse_scheme，未知返回 false）
bool parse_screenshot_scheme(const std::string& name, capture_scheme& out_scheme);

}  // namespace app
