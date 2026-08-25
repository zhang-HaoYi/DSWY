/**
 * @file training_parser.h
 * @brief ai-cli 训练输出解析（表驱动）与训练状态
 *
 * 职责拆分（从 main.cpp 上移）：
 *   - TrainingState / g_training：进程安全训练状态库
 *   - 表驱动解析：为每个工具(tool)注册一张"行特征子串 → 事件令牌"的解析 map，
 *     主解析器查表路由到对应解析分支。
 *   - ProcessPipe 输出回调的入口：残尾跨块缓冲 + 原始行上报（回传给前端）。
 *
 * 设计说明：库（MES / AI/network）输出格式几乎不变，故工具解析表可视为静态；
 * 新增工具仅需在 ParserRegistry 中追加一张 ToolParser 表，无需改主解析逻辑。
 */

#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "src/common/common.h"

namespace app {

/// 线程安全的训练任务状态（供 POST /tools/train_models 与 GET /tools/train_models_log 访问）
struct TrainingState {
    std::mutex mtx;
    bool running = false;
    int task_id = 0;
    std::string model_name;
    std::vector<json> history;
    json current;
    json last_start;
    std::string config_path;             ///< 临时配置文件路径（训练结束后清理）
    std::vector<std::string> raw_lines;  ///< 工具进程原始输出行（按行累积，供实时日志透传）
};

/// 全局训练状态（定义于 training_parser.cpp，training_ipc / server_http 经 extern 访问）
extern TrainingState g_training;

// ==================== 表驱动解析（每个 tool 一张 map） ====================

/// 可解析的库内输出行令牌（结构化 [train][...] 事件单独处理，不入路由表）
enum class TraceToken {
    None,          ///< 无匹配（忽略或落入状态机行）
    NetBegin,      ///< 库内输出：网络结构块开始
    CfgBegin,      ///< 库内输出：开始训练块（config 子对象）
    EpochLine,     ///< 库内输出：Epoch x/y | batch | Loss ... | 耗时 | lr
    ValLine,       ///< 库内输出：已完成 x/y 轮 val_loss ...
    DatasetCache,  ///< 库内输出：数据集缓存命中
    CocoLoaded,    ///< 库内输出：COCO 加载完成
    SaveFormat,    ///< 库内输出：模型保存格式
    SchedulerInit, ///< 库内输出：调度器已初始化
};

/// 单条规则：命中库内正文的特征子串 → 事件令牌
struct TraceRule {
    const char* needle;
    TraceToken token;
};

// ==================== ParserRegistry ====================

/// 每一个工具的解析表（每个工具一张 map）
struct ToolParser {
    const char* tool_name;
    std::vector<TraceRule> rules;
};

/// 解析注册表：按工具名查询其解析 map
class ParserRegistry {
public:
    static const ParserRegistry& instance();

    /// 按工具名查表；未注册时返回首个工具表（兼容未显式指定工具的旧路径）
    const ToolParser* find(const char* tool) const;

private:
    ParserRegistry();
    std::vector<ToolParser> parsers_;
};

// ==================== 输出处理入口 ====================

/// 将当前工具名注入解析上下文（service 启动任务时设置，默认 train_models）
void set_active_tool(const std::string& tool);

/// 处理训练进程输出的一块字节（ProcessPipe 输出回调调用）：
///   - 原始行跨块残尾缓冲，按 '\n' 切分完整行
///   - 完整行存入 g_training.raw_lines（供前端原始日志透传）
///   - 逐行交给 handle_train_output_line 解析入状态库
void handle_train_output(const std::string& chunk);

/// 处理单行训练日志（结构化或库内输出），写入 g_training
void handle_train_output_line(const std::string& line);

/// 重置训练状态库到空闲态（提交新任务前调用）
void reset_training_state();

}  // namespace app