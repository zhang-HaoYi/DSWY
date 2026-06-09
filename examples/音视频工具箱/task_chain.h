/**
 * @file task_chain.h
 * @brief 任务链 - 支持批量操作和任务编排
 */

#pragma once

#include <string>
#include <vector>
#include <memory>
#include <functional>

#include "task_manager.h"
#include "../../include/id/uid.hpp"
#include "../../include/message/print.hpp"

namespace av {

/**
 * @brief 任务链节点类型
 */
enum class ChainNodeType {
    DOWNLOAD,       ///< 下载
    CONVERT,        ///< 转换
    EXTRACT_AUDIO,  ///< 提取音频
    COMPRESS,       ///< 压缩
    TRIM,           ///< 裁剪
    SCALE,          ///< 缩放
    CUSTOM          ///< 自定义操作
};

/**
 * @brief 任务链节点
 */
struct ChainNode {
    ChainNodeType type;
    std::string name;
    
    // 输入输出
    std::string input;           // 可使用 ${prev} 引用上一个节点的输出
    std::string output;
    
    // 参数
    std::map<std::string, std::string> params;
    
    // 条件执行
    std::function<bool()> condition = nullptr;
    
    // 失败处理
    bool continue_on_failure = false;
};

/**
 * @brief 任务链执行结果
 */
struct ChainResult {
    bool success = false;
    std::string error_message;
    std::vector<std::string> outputs;  // 各节点的输出
    std::vector<bool> node_results;    // 各节点的执行结果
    double total_time = 0.0;
};

/**
 * @brief 任务链
 */
class TaskChain : public Task {
public:
    TaskChain(const std::string& name);
    ~TaskChain() = default;

    // 添加节点
    TaskChain& download(const std::string& url, const std::string& output = "");
    TaskChain& convert(const std::string& input, const std::string& output, 
                       const std::string& format = "");
    TaskChain& extract_audio(const std::string& input, const std::string& output,
                            const std::string& codec = "mp3");
    TaskChain& compress(const std::string& input, const std::string& output, int crf = 23);
    TaskChain& trim(const std::string& input, const std::string& output,
                   double start, double duration);
    TaskChain& scale(const std::string& input, const std::string& output,
                    int width, int height);
    TaskChain& custom(const std::string& name, std::function<bool()> operation);

    // 条件执行
    TaskChain& if_condition(std::function<bool()> condition);
    TaskChain& else_branch();

    // 并行执行
    TaskChain& parallel(const std::vector<ChainNode>& nodes);

    // 执行控制
    void start() override;
    void pause() override;
    void resume() override;

    // 获取结果
    ChainResult get_result() const { return result_; }
    const std::vector<ChainNode>& get_nodes() const { return nodes_; }

    // 设置变量
    void set_variable(const std::string& name, const std::string& value);
    std::string get_variable(const std::string& name) const;

private:
    std::string resolve_path(const std::string& path, const std::string& prev_output);
    bool execute_node(ChainNode& node, std::string& output);
    void update_chain_progress();

    std::vector<ChainNode> nodes_;
    std::map<std::string, std::string> variables_;
    ChainResult result_;
    size_t current_node_ = 0;
};

/**
 * @brief 任务链构建器
 */
class ChainBuilder {
public:
    ChainBuilder(const std::string& name);
    
    // 构建任务链
    TaskChain& chain() { return *chain_; }
    
    // 快捷方法
    ChainBuilder& download(const std::string& url, const std::string& output = "");
    ChainBuilder& convert(const std::string& input, const std::string& output);
    ChainBuilder& extract_audio(const std::string& input, const std::string& output);
    ChainBuilder& compress(const std::string& input, const std::string& output);
    
    // 完成构建并添加到任务管理器
    uid::UID build();

private:
    std::shared_ptr<TaskChain> chain_;
};

// 预定义任务链模板
namespace chains {

/**
 * @brief 下载视频并提取音频
 */
std::shared_ptr<TaskChain> download_and_extract_audio(
    const std::string& url,
    const std::string& audio_output,
    const std::string& audio_codec = "mp3"
);

/**
 * @brief 批量转换格式
 */
std::shared_ptr<TaskChain> batch_convert(
    const std::vector<std::string>& inputs,
    const std::string& output_format
);

/**
 * @brief 下载并压缩视频
 */
std::shared_ptr<TaskChain> download_and_compress(
    const std::string& url,
    const std::string& output,
    int crf = 28
);

} // namespace chains

} // namespace av
