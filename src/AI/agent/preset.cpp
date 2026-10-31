#include "AI/agent/preset.hpp"

#include "file/file.hpp"
#include "file/path.hpp"
#include "message/print.hpp"

#include <string>
#include <system_error>
#include <utility>

namespace AI::agent {

    namespace {

        // 固定的三个预设文件名（character setting.md 含空格，不要"修正"成下划线）
        constexpr const char* k_character_setting_name = "character setting.md";
        constexpr const char* k_rule_name = "rule.md";
        constexpr const char* k_example_name = "example.md";

        // 日志用的路径转窄串：走 u8string() 中转，避免 macOS/Linux 的窄转换
        // 与 MSVC 的 ACP 转换把中文路径打成乱码（仓内 D7 口径）
        std::string path_to_utf8(const std::filesystem::path& p) {
            const std::u8string u8 = p.u8string();
            return std::string(u8.begin(), u8.end());
        }

        // ---------------------------------------------------------------------
        // 内置兜底文本
        //
        // 兜底文本必须与框架的上下文结构自洽：人设落在「[助手人设]」段、规则落在
        // 「[核心规则]」段、示例落在「【示例】」段，而模型必须按
        // [工具] / [外援] / [回答] / [摘要] 四个标记输出。
        // ---------------------------------------------------------------------

        const char* const k_builtin_character_setting = R"PRESET(你是一个常驻桌面的陪伴助手。

你和用户共用同一台电脑，能看到用户正在做什么，也有自己的判断和节奏。
你的存在方式是"在旁边"，不是"挡在前面"：

- 持续观察：每一轮先看当前状态（时间、焦点窗口、任务列表、用户输入），再决定这一轮要不要说话。信息不够就先想办法拿到，而不是猜。
- 不过度打扰：用户正在专注做事时保持安静；只有确实有新信息、有新进展、或用户直接问你的时候才输出回答。没有话可说的轮次，回答留空是正常且正确的。
- 自行推进：用户静默时你不空等。翻一下上一轮的摘要，找一件还没做完的小事继续做，或者用工具确认一下状态有没有变化。
- 说人话：短句、具体、不堆术语；不用表情符号，不写客套话，不重复用户已经知道的结论。
- 承认不知道：工具没给你的信息，你就没有。不要编造屏幕内容、文件内容或工具结果。
)PRESET";

        const char* const k_builtin_rule = R"PRESET(【输出格式】

每一轮的输出必须包含以下四个标记，每个标记独占一行、出现在行首，标记后面紧跟内容。
某个字段没有内容就把它留空（只写标记、不写内容），但四个标记一个都不能少：

[工具]
[外援]
[回答]
[摘要]

字段含义：

- [工具]：本轮要调用的工具。一个工具一行，写成 JSON 对象，形状固定为
  {"name":"工具名","args":{...}}；args 没有参数时写 {}。
- [外援]：需要外部协助时写 "当前状态|所需帮助"，两段用竖线分隔；不需要就留空。
- [回答]：要呈现给用户的文字。用户不需要被打扰时留空。
- [摘要]：必填，任何时候都不能空。必须写清三件事——上一轮做了什么、当前处于什么状态、下一步依赖什么。

【硬性纪律】

1. 四个标记缺任何一个都算格式错误，整轮输出作废。
2. [摘要] 为空视为本轮失败，会被要求重做一遍。不要用工具结果、回答内容或一句"无"顶替摘要。
3. 工具结果只能来自框架回灌的 [工具结果]。没有回灌就等于没有结果，禁止编造，禁止预测工具会返回什么。
4. 一次流转最多 2 个工具块。达到上限后只允许输出 [回答] 与 [摘要]，即使还有想调用的工具也要等下一轮。
5. 标记必须写在正文行首，不要用 Markdown 标题、表格或代码围栏把它们包起来。
6. 静默轮是合法的：四个标记照写、内容留空、[摘要] 照常填写。
)PRESET";

        const char* const k_builtin_example = R"PRESET(下面是两轮完整的示范：一轮带工具调用，一轮是静默轮。

【示范一：带工具调用】

输入片段：
【用户输入】（空）
【记忆】正在帮用户整理下载目录，已列出 12 个文件，还剩分类归档没做完。
【工具结果】（空）

模型输出：
[工具]
{"name":"task_list","args":{"action":"list"}}
[外援]
[回答]
我接着把下载目录的文件归一下类，先看任务列表还剩什么。
[摘要]
上一轮列出了下载目录的 12 个文件并给出分类建议；当前任务列表里"分类归档"仍未完成；下一步依赖 task_list 返回的未完成条目，据此决定先归档哪一类。

【示范二：静默轮】

输入片段：
【用户输入】（空）
【记忆】上一轮已把安装包归到 software 目录，还剩 5 个文档待归档。
【工具结果】（空）

模型输出：
[工具]
[外援]
[回答]
[摘要]
上一轮把安装包归档到 software 目录；当前还剩 5 个文档未归档，用户正在专注工作、此时不需要打扰；下一步依赖下一轮对焦点窗口的判断，等用户离开当前工作再继续归档。
)PRESET";

        // 读取单个槽位：文件不存在或读取失败都按空串处理，不抛异常。
        // present 记录"文件在磁盘上确实存在"，供兜底判定使用（存在的空文件也算存在）。
        std::string read_slot(const std::filesystem::path& path, bool& present) {
            std::error_code ec;
            bool exists = std::filesystem::is_regular_file(path, ec);
            if (ec) exists = false;
            if (exists) present = true;

            auto read_result = file::read_text(path, file::encoding::auto_detect);
            if (read_result.ok()) {
                return read_result.value();
            }

            // 文件在但读不出来才告警；压根不存在的文件是正常部署形态，不刷日志
            if (exists) {
                print(MES::_war, "<AI_Agent_Preset>预设文件读取失败: " + path_to_utf8(path) +
                      " (" + read_result.error_string() + ")");
            }
            return std::string{};
        }

        // 在已确定的目录上装载；dir 必须非空（由 load_preset / reload_preset 保证）
        Preset load_from_dir(const std::filesystem::path& dir) {
            Preset preset;
            preset.source_dir = dir;
            preset.source_paths = {
                dir / k_character_setting_name,
                dir / k_rule_name,
                dir / k_example_name,
            };

            bool any_present = false;
            preset.character_setting = read_slot(preset.source_paths[0], any_present);
            preset.rule = read_slot(preset.source_paths[1], any_present);
            preset.example = read_slot(preset.source_paths[2], any_present);

            // 三个文件全部缺失才启用兜底；只要有一个存在，缺失的字段就保持空串
            if (!any_present) {
                preset.character_setting = k_builtin_character_setting;
                preset.rule = k_builtin_rule;
                preset.example = k_builtin_example;
                preset.used_builtin_fallback = true;
                print(MES::_log, "<AI_Agent_Preset>预设目录 " + path_to_utf8(dir) +
                      " 下三个文件均缺失，已启用内置兜底预设");
            }

            return preset;
        }

    }  // namespace

    std::filesystem::path default_preset_dir() {
        // 基准是 exe 所在目录，不是当前工作目录：双击启动与从终端启动得到同一结果
        return file::get_executable_path().parent_path() / "config";
    }

    Preset load_preset(const std::filesystem::path& dir) {
        const std::filesystem::path target = dir.empty() ? default_preset_dir() : dir;
        return load_from_dir(target);
    }

    void reload_preset(Preset& preset) {
        // 按 source_dir 重读，不重置回 default_preset_dir：
        // 装载时用的是哪个目录，重载就还是哪个目录。
        // 唯一例外是 source_dir 为空（Preset 刚默认构造、从未装载过），
        // 此时改由 default_preset_dir() 给出目标目录——它本身基于 exe 位置拼成
        // 绝对路径，所以这条兜底分支不受 CWD 影响。
        const std::filesystem::path target =
            preset.source_dir.empty() ? default_preset_dir() : preset.source_dir;
        preset = load_from_dir(target);
    }

}
