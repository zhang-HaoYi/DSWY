#pragma once
// 预设装载器
// 负责把「人设 / 规则 / 示例」三份文本从磁盘读进内存，供上下文装配器使用。
//
// 部署约定（只读：不创建 config 预设目录、不写 res/）：
//   <exe 目录>/config/character setting.md   人设（文件名含空格，必需位）
//   <exe 目录>/config/rule.md                核心规则
//   <exe 目录>/config/example.md             示例（可选）
//
// 注意：本模块自身不建目录，但走兜底时会打一条 MES::_log，
// 日志系统首次写入会创建 <exe 目录>/log/ 并落日志文件（message 模块的既有行为）。
//
// 路径基准是 exe 所在目录，不是当前工作目录（CWD）。
//
// 缺失容忍：文件不存在或读取失败时对应字段为空串，不抛异常、不中断；
// 三个文件全部缺失时填入内置兜底文本，并置 used_builtin_fallback = true。

#include <filesystem>
#include <string>
#include <vector>

namespace AI::agent {

    /// 预设文件片段（空串表示该文件缺失）
    ///
    /// 装配上下文时的落位约定：character_setting 进「[助手人设]」段、
    /// rule 进「[核心规则]」段、example 进「【示例】」段。
    struct Preset {
        std::string character_setting;   ///< <exe>/config/character setting.md 全文（注意文件名含空格）
        std::string rule;                ///< <exe>/config/rule.md 全文
        std::string example;             ///< <exe>/config/example.md 全文（可选）
        std::filesystem::path source_dir;      ///< 实际使用的预设目录（原样保存，不做规范化）
        std::vector<std::filesystem::path> source_paths;  ///< 三个文件的完整路径，顺序固定（便于诊断）
        bool used_builtin_fallback = false;    ///< 是否三个文件全缺失、走了内置兜底
    };

    /// 默认预设目录：<exe 目录>/config（基于 exe，不是当前工作目录）
    std::filesystem::path default_preset_dir();

    /// 从指定目录装载；dir 为空时用 default_preset_dir()
    ///
    /// 不抛异常：读取失败按空串处理；三文件全缺失时启用内置兜底。
    /// dir 为相对路径时按调用方的当前工作目录解析，本函数不做规范化。
    Preset load_preset(const std::filesystem::path& dir = {});

    /// 热重载：按 source_dir 重新读取并替换内容
    ///
    /// 复用 source_dir，不重置回默认目录：装载时用的是哪个目录，重载就还是哪个目录。
    /// 唯一例外是 source_dir 为空（Preset 刚默认构造、从未装载过），
    /// 此时改由 default_preset_dir() 给出目标目录——它本身是绝对路径
    /// （基于 exe 位置拼接），因此这条兜底分支不会受 CWD 影响。
    /// 其余字段整体重建，因此兜底标志与 source_paths 也会随之刷新。
    void reload_preset(Preset& preset);

}
