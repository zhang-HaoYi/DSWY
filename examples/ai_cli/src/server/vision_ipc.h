/**
 * @file vision_ipc.h
 * @brief ai-cli vision 子进程（tools/vision.exe）生命周期管理与 IPC 装配
 *
 * 与 training_ipc 对应：定位 tools/vision(.exe)，经 ProcessPipe 常驻拉起，
 * 通过 stdin 写入图像 base64、从 stdout 解析 [result] 协议行回填结构化结果。
 *
 * 差异点：vision 为常驻服务型工具——启动时加载模型，之后多次 detect 复用进程。
 *   - 模型切换（model_name 变化）→ 停旧拉新
 *   - 退出 → 向 stdin 写 "exit" 让子进程自行退出
 *   - 每次 detect 登记一个 task，stdout 往返的 [result]/[error] 行按其顺序落回该 task
 */

#pragma once

#include <string>

#include "src/common/common.h"

namespace app {

/// 定位 tools 目录下 vision 工具的可执行文件路径（<exe_dir>/tools/vision(.exe)）
std::filesystem::path get_vision_tool_path();

/// 工具是否可用（可执行文件是否存在）
bool vision_tool_available();

/// 启动/切换 vision 常驻进程（指定模型名与设备）
/// 返回 true 表示就绪；false 表示工具缺失/启动失败/配置无效
bool start_vision(const std::string& model_name,
                  const std::string& device,
                  double conf_threshold);

/// 停止 vision 常驻进程（向 stdin 发退出标志）
void stop_vision();

/// 提交一次检测：向工具 stdin 写入图像 base64，等待该帧结果返回。
/// 返回 task_id（成功）或 -1（失败，未运行/写失败/超时）。
/// result 出参：工具回传的结构化结果 JSON（含 detections/time_ms/image）。
/// raw_stdout 出参：该 task 期间工具 stdout 原始行。
/// error 出参：失败时描述。
int submit_vision_detect(const std::string& image_base64,
                         json& result,
                         std::vector<std::string>& raw_stdout,
                         std::string& error);

/// 当前已加载的模型名（未加载返回空串）
std::string vision_current_model();

/// 按 task_id 查询历史检测任务（result 与原始 stdout）。
/// 返回 true 表示任务存在；false 表示 task_id 不存在
bool get_vision_task(int task_id,
                     json& result,
                     std::vector<std::string>& raw_stdout);

}  // namespace app