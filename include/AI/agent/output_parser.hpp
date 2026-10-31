#pragma once
// 输出字段双协议解析器
// 把模型的原始回复切分成结构化输出：标记协议为主，整体 JSON 为封底。
//
// 设计要点：
//   1. parse_output 声明为 noexcept，实现里全路径捕获异常，任何异常都收敛成
//      ok=false 的失败结果，调用方按空输出继续轮转，不崩溃不抛异常。
//   2. 判定顺序写死在实现里：先按行扫描 [工具]/[外援]/[回答]/[摘要] 四个标记，
//      识别到任意一个即按标记协议产出；一个标记都没有才试整体 JSON
//      （须为 object 且至少含 tool/helper/answer/summary 之一）；两者皆不成立 ok=false。
//   3. 本头文件不出现任何 JSON 类型：参数以 JSON 文本（args_json）与调用方交接，
//      脚本工具侧 JSON 类型与 nlohmann 的互转只发生在 tool_bridge.cpp。
//   4. 本模块不打日志、不读写文件、不做截断：ok=false 时 raw 仍回存原文，由上层回灌。

#include <string>
#include <vector>

namespace AI::agent {

    /// 一次工具调用
    ///
    /// 顺序即 [工具] 段内的出现顺序，可为 0 条（空段、纯 JSON 垃圾段都落成 0 条）。
    struct ToolCall {
        std::string name;      ///< 工具名
        std::string args_json; ///< 参数文本。正常路径是 JSON 文本（无参数时为 "{}"，
                               ///< 含 "args" 键时为该值的紧凑 JSON）；
                               ///< [工具] 段走“名称 参数”文本兜底时可能是非 JSON 原文
                               ///< （如 `500`），调用方应先尝试按 JSON 解析
    };

    /// 模型单轮输出的解析结果
    ///
    /// 字段内容只裁掉首尾空白，内部换行与原文保留；
    /// 每个字段独立置空——summary 为空即本轮没有产出摘要，上层据此走摘要重试。
    struct AgentOutput {
        bool ok = false;                  ///< 是否识别出输出（标记协议命中或整体 JSON 被接受）；
                                           ///< false = 两套协议皆失败，调用方按空输出继续轮转
        std::vector<ToolCall> tool_calls; ///< [工具] 段或 JSON "tool" 键产出的调用列表
        std::string helper_request;       ///< [外援] 段或 JSON "helper" 键：'当前状态|所需帮助'
        std::string answer;               ///< [回答] 段或 JSON "answer" 键
        std::string summary;              ///< [摘要] 段或 JSON "summary" 键；ok=true 且本字段
                                          ///< 为空即“有输出但缺摘要”，上层据此走重试路径
        std::string raw;                  ///< 原始输入，逐字节回存（含 BOM 与首尾空白）
    };

    /// 解析模型原始输出（标记协议为主、整体 JSON 封底）
    ///
    /// noexcept：全路径捕获异常，任何异常都转成 ok=false 的结果，不向外抛；
    /// 不打日志、不做长度截断；同一输入两次解析结果一致。
    AgentOutput parse_output(const std::string& raw) noexcept;

}
