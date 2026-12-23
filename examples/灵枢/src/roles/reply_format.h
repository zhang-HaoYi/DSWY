/**
 * @file reply_format.h
 * @brief 业务命令成功结果的人读排版（前端展示层，T9 用户裁定默认口径）
 *
 * 口径（方案 0.3 + T9 裁定 17:10）：业务命令默认输出人读排版（列表逐行、
 * 字段对齐）；排版模板固定、不含业务判断（约束 C1：只做展示映射，data 结构
 * 由后端定）；失败路径（stderr）保持现有明确文案，不经本模块。
 *
 * 解析 reply.data 用 parser::json::json_value（前端已允许 JSON 解析，
 * frontend_protocol 内 reply 解析先例）；data 缺字段/结构变化时显示占位不崩。
 *
 * 约束 C2：本头只产出字符串，输出（std::cout）由调用方完成，不引入 MES。
 * C10：只包含 parser/json/json_value.h，不与 json_parser.h 混包含。
 */
#pragma once

#include <string>
#include <vector>

#include "parser/json/json_value.h"

#include "roles/frontend_protocol.h"

namespace lingshu {

/**
 * @brief 按命令把 reply.data（JSON 文本）排成固定模板的人读文本
 *
 * 模板按命令分派：list 逐行列表 + 表头（模型名、类型/来源列）；show 字段对齐块；
 * set/install/llama/search 键值对齐、列表逐行。未知命令回退通用键值块。
 * data 非合法 JSON / 缺字段一律显示占位（缺省占位 -），绝不抛出。
 *
 * @param cmd 后端命令名（list|set|llama|search|install|show）
 * @param data_text reply.data 的 JSON 文本（成功路径）
 * @return 人读多行文本（不含结尾换行；调用方负责换行输出）
 */
std::string format_command_data(const std::string& cmd, const std::string& data_text);

/**
 * @brief 任务进度人读排版（T5，纯函数）
 *
 * 入参为 GET /api/task 的 data.tasks 中单条任务对象的 JSON 文本。llama 的编译与
 * clone/pull、模型下载共用 download 字段，阶段文案按协议 phase 字段做展示映射；
 * 字节换算复用 display_size；缺字段、非对象、非数字一律占位 -，绝不抛出。
 * @param task_json 单条任务对象的 JSON 文本
 * @return 人读多行文本（不含结尾换行，末尾带一个换行由调用方输出）
 */
std::string format_task_progress(const std::string& task_json);

/**
 * @brief 单次 GET /api/task 快照的人读排版（--task 用，纯函数）
 *
 * 输出快照头（generated_at、运行中模型数、任务数）、运行中模型段与任务列表段；
 * 任务列表逐条复用 format_task_progress(view.raw_json)，空列表显示「当前无任务」，
 * 缺字段占位 -，绝不抛出。
 * @param reply 已解析的 task_reply
 * @return 人读多行文本（不含结尾换行，由调用方输出）
 */
std::string format_task_snapshot(const task_reply& reply);

/**
 * @brief 字段对齐键值块（纯函数，单测覆盖）：键左对齐补空格到定宽，接冒号与值
 */
std::string format_key_value_lines(const std::vector<std::pair<std::string, std::string>>& kvs);

/**
 * @brief JSON 值的人读展示串（纯函数，单测覆盖）
 *
 * 字符串原样；数字整数化显示；布尔显示 true/false；null/缺省占位 -；
 * 数组显示逗号分隔；对象显示紧凑 JSON。
 */
std::string json_value_display(const parser::json::json_value& value);

} // namespace lingshu
