/**
 * @file tui_page_library.h
 * @brief T6 模型库页：scan_installed_models 扫描列表、Model Information 详情
 *        与加载动作（走既有 forward / run 协议，不新造加载路径）
 *
 * 加载口径：加载经后端 v1 会话端点 POST /lingshu/v1/chat/completions 触发
 * V1Runtime::ensure_model（与 --run 同一条既有链路，jit 按需拉起 llama-server）；
 * 运行状态经既有 forward 协议 GET /api/task 的 running_models 口径回读。
 * 扫描直接复用 commands/model_inventory 的 scan_installed_models（两层口径）。
 *
 * 约束 C1：本模块不被 LINGSHU_BUILD_UI 包裹；
 * 约束 C7：只 include UI/Terminal 头与本例自有头；
 * 约束 C10：JSON 只用 parser/json/json_value.h。
 */
#pragma once

#include <map>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "UI/Terminal/types.h"
#include "commands/model_inventory.h"
#include "commands/runtime_params.h"
#include "roles/frontend_protocol.h"
#include "ui/lingshu_tui.h"

namespace lingshu {

/// 模型库页左右分栏布局（内区扣 1 行状态行后按 0.4 比例二分，含分隔条间隙）
struct TuiLibraryLayout {
    ui::terminal::rect upper_{};     ///< 上方主区（扣底部状态行）
    ui::terminal::rect list_{};      ///< 左列模型列表（标题行已扣，仅列表区）
    ui::terminal::rect detail_{};    ///< 右列 Model Information 详情区
};

/// 单模型详情标签页（对齐三张单模型设置图片：Info / Load / Inference）
enum class TuiModelDetailTab { info, load, inference };

/// 详情标签页标题表（Info / Load / Inference）
const std::vector<std::string>& library_detail_tabs();

/// 单模型详情 Load 页字段（对齐 单独模型设置-llama超参.png：Context and Offload / Advanced）
std::vector<std::pair<std::string, std::string>> library_load_tab_fields(
    const std::map<std::string, std::string>& params);

/// 单模型详情 Inference 页字段（对齐 单独模型设置-默认拉起超参.png：系统提示 / Reasoning / 采样）
std::vector<std::pair<std::string, std::string>> library_inference_tab_fields();

/// 加载指定模型（走既有 v1 会话端点；供模型库双击弹窗选项1/2复用）
void library_load_model(const TuiContext& ctx, const std::string& model);

/// 纯函数：按内区计算模型库页子矩形（绘制与鼠标命中共用）
TuiLibraryLayout tui_library_layout(const ui::terminal::rect& inner);

/**
 * @brief 扫描模型根目录产出行（复用 scan_installed_models 既有链路，纯只读）
 *
 * 目录不存在或不可读返回空表（与 scan_installed_models 同口径，不算错）。
 */
std::vector<InstalledModel> library_scan_rows(const std::string& models_dir_utf8);

/**
 * @brief 详情键值（Model Information 展示行，纯函数）
 *
 * 字段对齐单模型设置-模型信息.png（Model / File / Format / Quantization /
 * Arch / Capabilities / Domain / Size on disk），并保留灵枢原有字段
 * （模型 / 形态 / 目录 / 权重 gguf / ctx 训练上限 / 模型总层数 /
 * 固定内参来源 / params.json 落盘状态 / 运行状态）。
 *
 * @param model 扫描条目
 * @param fixed gguf 固定内参（未解析到时给缺省，行内按占位与说明展示）
 * @param params_file_exists 该模型 params.json 是否已落盘
 * @param running_state 运行状态展示文本（空串 = 未加载；回读失败时给回读失败文本以区分）
 */
std::vector<std::pair<std::string, std::string>> library_detail_fields(
    const InstalledModel& model, const ModelFixedParams& fixed, bool params_file_exists,
    const std::string& running_state);

/**
 * @brief 加载请求的 SSE 错误载荷判定（纯函数）
 *
 * 口径与 run_chat 的 classify_sse_payload 对齐：JSON 字符串、带 error 字段的
 * 对象、裸文本都算错误；空载荷、[DONE]、带 choices 的正常增量与无害对象不算。
 * @return 错误人读文本；非错误载荷返回空串
 */
std::string library_sse_error_text(const std::string& payload);

/**
 * @brief running_models 快照查指定模型的运行状态（纯函数）
 * @return 形如 "running :8081" 的状态文本；未加载返回空串
 */
std::string library_running_state(const std::vector<live_model_view>& running,
                                  const std::string& model);

/**
 * @brief 状态行拼装（纯函数）：把 forward 回读状态并入基础提示
 *
 * 口径：回读未开始（空串或初始占位 未回读（按 U 刷新））原样返回 base_status；
 * 回读中（fetching 为真）在 base_status 后并入 回读中...（base_status 为空时
 * 直接展示）；回读终态覆盖空 base_status 与请求提示 已请求回读运行状态
 * （请求时提示 -> 完成时被结果覆盖），其余更晚写入的动作提示（扫描 / 加载）
 * 保留，不被陈旧回读结果遮蔽。
 *
 * @param base_status 状态行基础提示（set_status 写入的最新动作文本，可为空）
 * @param running_status running_status_ 快照（初始占位 / 回读中 / 回读成功 / 回读失败）
 * @param fetching 回读是否在进行中（running_fetching_ 快照）
 * @return 状态行展示文本（空串 = 无提示，由调用方回落键位提示）
 */
std::string library_status_line(const std::string& base_status,
                                const std::string& running_status, bool fetching);

/**
 * @brief 详情栏运行状态（纯函数）：回读失败与真实未加载可区分
 *
 * 口径：running_status_ 以 回读失败 开头时直接返回该失败文本（详情栏显示
 * 回读失败: <error> 而非 未加载，后端不可达 / 401 一眼可辨）；其余状态按
 * running_models 快照查模型命中状态，未命中返回空串（详情栏显示 未加载）。
 *
 * @param running_status running_status_ 快照
 * @param running running_models 快照
 * @param model 目标模型名
 * @return 详情栏运行状态展示文本（空串 = 未加载）
 */
std::string library_running_display(const std::string& running_status,
                                    const std::vector<live_model_view>& running,
                                    const std::string& model);

} // namespace lingshu