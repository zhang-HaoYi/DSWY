// selectors.h - 终端交互选择器（模型 / 推理参数 / 摄像头）
//
// 全部基于 ui::interactive_menu 实现弹出式全屏菜单，用户方向键/回车选择，
// 自动扫描发现选项，而非用户手动输入：
// - 模型选择：自动扫描 <exe_dir>/res/models/ 下的模型子目录
// - 推理参数：后端、置信度、IoU 阈值（预设档位）
// - 摄像头：   自动试开 0..N 发现可用相机编号

#pragma once

#include <string>
#include <vector>

#include "infer_config.h"

namespace yolov8_demo {

// ======================= 模型选择 =======================

// 扫描 res/models 下所有模型子目录，返回目录名列表（含完整路径的辅助信息）
// ignored 特殊目录（如 tools、数据集等非模型目录）由调用方过滤或扫描规则控制
std::vector<std::string> list_model_names(const std::string& models_dir);

// 弹出菜单选择模型。选中返回目录名，取消返回空串。
// 返回的目录名用于拼接完整模型路径。
std::string pick_model(const std::string& models_dir);

// 在模型目录内自动定位黑盒推理层可识别的主文件（.pt / .json / .onnx）
// 找不到返回空串。
std::string locate_model_file(const std::string& model_dir_abs);

// 完整模型路径（便于展示）
std::string model_abs_path(const std::string& models_dir, const std::string& name);

// ======================= 推理参数选择 =======================
// 弹出菜单选择推理后端，返回 device 字符串（auto/cpu/rhi-gl/rhi-dx）
std::string pick_device();

// 弹出菜单选择置信度阈值（预设档位），返回选中的值
float pick_conf_threshold();

// 弹出菜单选择 IoU 阈值（预设档位），返回选中的值
float pick_iou_threshold();

// ======================= 摄像头选择 =======================
// 自动试开 0..N 发现可用相机，弹出菜单选择，返回设备编号（-1 表示取消/无）
int pick_camera();

// ======================= 通用信息弹窗 =======================
// 以全屏菜单展示多行文本（避免 print 被菜单渲染清屏覆盖），
// 用户在框内按 Enter 或 Esc 关闭后返回。
void show_feedback(const std::string& title, const std::vector<std::string>& lines);

} // namespace yolov8_demo