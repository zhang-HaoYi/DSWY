/**
 * @file command_router.h
 * @brief /api/command 的后端命令路由（方案 0.1 #3-#8 的本地部分，T4 落地）
 *
 * 数据边界（方案 0.3）：入参 cmd + args，出参 code + data（JSON 文本）或 error。
 * 本轮实现：set / list / show（本地 + 魔搭详情 + llama 运行配置）/ search（魔搭搜索 +
 * 字面量 llama 走 GitHub releases）/ install（魔搭 0.4 三层策略下载 + 字面量 llama
 * clone 构建）/ llama（版本/路径/构建状态推断，T6）/ variants（量化变体清单，T10C）。
 * 前端转发（C1 门 5）属 T7。C10：本 TU 只包含 parser/json/json_value.h。
 */
#pragma once

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "task/task_registry.h"

namespace lingshu {

class ModelCache;  // 常驻侧模型清单缓存（model_cache.h）；route_command 可空指针接入

/// 命令执行结果
struct CommandResult {
    int code = 0;            ///< 0 成功；>=1 业务失败（透传给前端退出码）
    std::string data;        ///< 成功时的 JSON 文本（code == 0 有效）
    std::string error;       ///< 失败时的人读原因（code != 0 有效）
};

/**
 * @brief 执行一条业务命令
 * @param cmd list|set|llama|search|install|show|variants
 * @param args set 的 k=v 对 / show 的名称 / variants 的 repo_id /
 *             install 的模型名与可选量化变体路径
 * @param exe_dir exe 目录（config 与模型目录按它解析）
 * @param cache 常驻后端传入的模型清单缓存（T9：list 读缓存结果）；可为空，
 *              为空时（前端直连场景）退化为现扫现答
 * @param progress 可选进度回调（T2：任务线程写 TaskJob；默认空时既有调用方不变）
 */
CommandResult route_command(const std::string& cmd, const std::vector<std::string>& args,
                            const std::filesystem::path& exe_dir,
                            class ModelCache* cache = nullptr,
                            const task::TaskProgressFn& progress = {});

} // namespace lingshu
