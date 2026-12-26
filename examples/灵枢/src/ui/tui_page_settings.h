/**
 * @file tui_page_settings.h
 * @brief T6 设置页：模型运行参数编辑（复用 T1 配置模块与 --set 校验口径）、
 *        llama 版本信息区（--search llama 数据静态展示）与全局项只读展示
 *
 * 参数编辑口径（方案 T6 质量门）：
 *   - 取值展示：模型侧 params.json 优先（0 也算有效值），params.json 未落盘时
 *     回退 config.json 历史值并带降级告警，再回退内置默认；
 *   - 写入：settings_apply_edit 与 --set 的模型侧分流逐段同源（键面判定 ->
 *     validate_config_value 形态校验 -> gguf 固定内参越界拦截 -> write_model_params），
 *     运行参数键必须带模型名（model= 口径）；
 *   - llama 版本信息区只做静态 releases 展示（数据源 --search llama，经后端
 *     /api/command search 走 search_cached，命中缓存 0 网络）；llama 编译与
 *     模型下载进度不归本页，见下载信息覆盖层（Ctrl+D）。
 *
 * 约束 C1：本模块不被 LINGSHU_BUILD_UI 包裹；
 * 约束 C7：只 include UI/Terminal 头与本例自有头（ui/lingshu_tui.h 等）；
 * 约束 C10：只依赖控制台 VT 输出与原始输入，JSON 只用 parser/json/json_value.h。
 */
#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "UI/Terminal/types.h"
#include "commands/runtime_params.h"

namespace lingshu {

struct LingshuConfig;

/// 参数行取值来源（模型侧优先含 0 -> config.json 兜底 -> 内置默认）
enum class SettingsParamSource {
    model,     ///< 来自 config/model/<模型>/params.json（含 0 值）
    config,    ///< 来自 exe 旁 config.json 历史值（已降级为兜底）
    builtin    ///< 内置默认值
};

/// 设置页参数行（11 键面的一行）
struct SettingsParamRow {
    std::string key_;    ///< 参数键
    std::string value_;  ///< 展示值（字符串形态）
    SettingsParamSource source_ = SettingsParamSource::builtin;
    std::string note_;   ///< 降级告警等补充说明（可空）
};

/**
 * @brief 11 键展示顺序（纯函数返回的常量表）
 *
 * 9 个运行参数按模型参数分目录手册口径排列，其后追加 2 个资源预算键
 * （budget_config_keys），合计 11 键，与 is_model_param_key 的键面一致。
 */
const std::vector<std::string>& settings_param_key_order();

/// 设置界面导航项（靠齐设置1-3 左侧 Settings 侧栏：General…LM Link / System: Runtime, Hardware）
struct SettingsNavItem {
    std::string label_;      ///< 展示名
    std::string shortcut_;   ///< 快捷键提示（可空）
    bool header_ = false;    ///< 分组标题（不可选中，如 System）
};

/// 设置界面导航表（顺序即设置1-3 侧栏顺序；header_ 项不参与选中下标）
const std::vector<SettingsNavItem>& settings_nav_items();

/// 可选中导航项数（不含分组标题）
int settings_nav_selectable_count();

/// 导航选中下标对应的内容面板标题（General / Runtime / Hardware / …）
std::string settings_nav_title(int nav_index);

/// 设置页内部三栏中的后两栏布局：设置界面导航 | 具体设置内容（外层导航栏由五页框架提供）
struct TuiSettingsLayout {
    ui::terminal::rect nav_{};      ///< 设置界面导航面板（含边框）
    ui::terminal::rect content_{};  ///< 具体设置内容面板（含边框）
};

/// 纯函数：按设置页内区计算「设置界面导航 | 具体设置内容」二分（含 1 列分隔条）
TuiSettingsLayout tui_settings_layout(const ui::terminal::rect& inner);

/// 只读导航项的内容展示行（靠齐设置1-3 对应页面，无后端写入）
std::vector<std::string> settings_info_section_lines(int nav_index);

/// 参数分组定义（LM Studio 层级；键面与 settings_param_key_order 一致，不改写入口径）
struct SettingsParamGroupDef {
    std::string title_;               ///< 分组标题
    std::vector<std::string> keys_;   ///< 组内参数键（顺序同展示顺序）
};

/// 参数分组表：Context and Offload / Advanced / Guardrails / Resource Budget
const std::vector<SettingsParamGroupDef>& settings_param_groups();

/// 参数键中文展示标签（只影响展示，键名与 --set 口径不变）
std::string settings_param_label(const std::string& key);

/// 参数分区展示行类型
enum class SettingsDisplayKind { group_header, param, note };

/// 参数分区展示行（分组标题 / 参数字段 / 只读提示）
struct SettingsDisplayLine {
    SettingsDisplayKind kind_ = SettingsDisplayKind::note;  ///< 行类型
    int group_ = -1;        ///< 分组下标（group_header / param 有效）
    int row_ = -1;          ///< rows_ 下标（param 有效）
    std::string label_;     ///< 左对齐中文标签或分组标题
    std::string value_;     ///< 右对齐展示值（开关键为 ON / OFF）
    std::string note_;      ///< 来源标记（[config兜底] / [默认]）
    bool expanded_ = false; ///< 分组标题展开态；param 表示所属组是否展开（左侧强调条）
};

/// 默认折叠态：三组全展开（与 LM Studio 参数页一致）
std::vector<bool> settings_default_collapsed();

/// 展示值：0/1 开关键映射为 OFF / ON，其余按原值展示
std::string settings_display_value(const SettingsParamRow& row);

/// 由 11 行参数与折叠态拼装展示行（纯函数；折叠组不输出字段行）
std::vector<SettingsDisplayLine> settings_display_lines(
    const std::vector<SettingsParamRow>& rows, const std::vector<bool>& collapsed);

/// 参数分区列表可视高度（inner 扣模型行 / 标题行 / 值行 / 状态行）
int settings_param_visible_height(int inner_height);

/// 参数分区列表滚动上限（与 settings_max_scroll 口径一致）
int settings_param_max_scroll(int line_count, int inner_height);

/**
 * @brief 取值口径纯函数：模型侧优先（含 0），config.json 兜底，内置默认
 *
 * @param key 参数键（11 键面内）
 * @param params_file_exists 该模型 params.json 是否已落盘
 * @param model_params load_model_params 结果（文件缺失时即内置默认全集）
 * @param config_has_key config.json 是否含该键的历史值
 * @param config_value config.json 历史值（config_has_key 为真时有效）
 * @param source 输出取值来源
 * @param note config 兜底时输出降级告警文本，其余来源为空
 * @return 展示值
 */
std::string settings_resolve_param_value(const std::string& key, bool params_file_exists,
                                         const std::map<std::string, std::string>& model_params,
                                         bool config_has_key,
                                         const std::string& config_value,
                                         SettingsParamSource& source, std::string& note);

/**
 * @brief 读某模型 11 键展示行（只读；config.json 只作兜底展示，不回写）
 *
 * @param exe_dir exe 所在目录（参数目录与 config.json 的根）
 * @param model_name 模型名（空名或畸形名时无模型侧文件，参数仍按 config 兜底/内置默认
 *                   逐行标注来源）
 * @param warnings 读取期告警（params.json 解析告警），只追加不清理
 * @return 11 行，顺序同 settings_param_key_order
 */
std::vector<SettingsParamRow> settings_param_rows(const std::filesystem::path& exe_dir,
                                                  const std::string& model_name,
                                                  std::vector<std::string>& warnings);

/**
 * @brief --set 同源校验纯函数（形态 + gguf 固定内参越界），不落盘
 *
 * 先 validate_config_value（数值范围 / 开关 0-1 / kv_cache_type 非空串 /
 * 预算键口径），再 validate_runtime_params 按固定内参拦 context_length 与
 * gpu_layers 越界；缺上限键（fixed 为 0）时对应项跳过，与 --set 一致。
 *
 * @param key 参数键（须在 11 键面内，键面外直接报错）
 * @param value 新值（字符串形态）
 * @param fixed 每模型固定内参（gguf 元数据推导；未解析到时给缺省即跳过上限）
 * @param error 失败时写入人读原因（成功时清空）
 * @return true 通过
 */
bool settings_validate_edit(const std::string& key, const std::string& value,
                            const ModelFixedParams& fixed, std::string& error);

/**
 * @brief 编辑落盘（复用 T1 配置模块，校验链与 --set 模型侧分流一致）
 *
 * 顺序：模型名非空（model= 口径）-> 键面判定 is_model_param_key ->
 * settings_validate_edit（context_length / gpu_layers 先按 gguf 固定内参
 * 解析上限再拦越界，其余键固定内参取缺省即只过形态校验）-> write_model_params
 * （自动建目录 + 默认打底合并 + 原子写）。
 *
 * @param exe_dir exe 所在目录
 * @param model_name 目标模型名（空名报错，与 --set 缺 model= 同口径）
 * @param key 参数键
 * @param value 新值
 * @param error 失败时写入人读原因（成功时清空）
 * @return true 成功（params.json 已落盘）
 */
bool settings_apply_edit(const std::filesystem::path& exe_dir, const std::string& model_name,
                         const std::string& key, const std::string& value, std::string& error);

/// llama releases 展示行（--search llama 的 data.releases 元素）
struct LlamaReleaseRow {
    std::string tag_name_;      ///< 版本标签（如 b4831）
    std::string published_at_;  ///< 发布时间（ISO 8601，缺省占位 -）
    bool prerelease_ = false;   ///< 是否预发布
    long long asset_count_ = 0; ///< 附件数（缺省 0）
};

/**
 * @brief 解析 --search llama 的 data JSON 为展示行（纯函数，缺字段占位不抛）
 *
 * 输入为 /api/command search 的 reply.data 文本，形如
 * {"source":"github","repo":"ggml-org/llama.cpp","releases":[...]}；
 * releases 非数组或元素非对象时跳过该元素，整体解析失败返回空表。
 */
std::vector<LlamaReleaseRow> settings_parse_llama_releases(const std::string& data_json);

/// llama 分区卡片展示行（Runtime / Engines & Frameworks，靠齐 LM Studio 格式）
std::vector<std::string> settings_llama_card_lines(
    const std::vector<LlamaReleaseRow>& releases, const std::string& status);

/// 全局只读分区卡片展示行（General / Hardware / Guardrails）
std::vector<std::string> settings_global_card_lines(const LingshuConfig& cfg);

/**
 * @brief 非参数分区行块可视高度（纯函数）
 *
 * 行块高 = 内区（bounds 扣 2 行边框）- 标题行 - 状态行 = bounds_height - 4。
 * 仅 llama / 全局两个行块分区的滚动钳制用它；参数分区行块另有换算不受影响。
 *
 * @param bounds_height 内容面板高度（含边框）
 * @return 可视行数（至少 1 行，退化高度不为负）
 */
int settings_lines_visible_height(int bounds_height);

/**
 * @brief 行块滚动上限（纯函数）：scroll + 可视高不越行数（底部不留空行）
 *
 * @param line_count 行块总行数
 * @param visible_height 可视行数（settings_lines_visible_height 口径）
 * @return 最大 scroll（不为负；可视高退化按 1 行钳制）
 */
int settings_max_scroll(int line_count, int visible_height);

} // namespace lingshu
