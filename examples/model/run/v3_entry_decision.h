// examples/model/run/v3_entry_decision.h
// v3 推理入口判定（纯函数：只看模型目录里的文件是否存在，不做 lowering、不写任何文件）。
// T5-C 起口径为 ONNX 优先：ONNX 存在即主路径，<名>_config.json 仅作遗留回退。

#pragma once

#include <filesystem>
#include <string>

namespace app {

// v3 推理入口种类。优先级：onnx 优先，_config.json 仅作遗留回退。
enum class V3EntryKind {
    onnx,         // <名>.onnx 存在 ⇒ ONNX 主路径（即使同时存在 _config.json 也优先 ONNX）
    json_legacy,  // ONNX 不存在、<名>_config.json 存在 ⇒ JSON 旧版兼容路径（遗留）
    none,         // 两者都不存在 ⇒ 确定性失败（调用方须同时列出两个候选路径）
};

// 判定结果：种类 + 两条候选路径 + 存在性事实 + 判定理由（不含路径的固定文案）。
struct V3EntryDecision {
    V3EntryKind kind = V3EntryKind::none;
    bool onnx_present = false;
    bool legacy_cfg_present = false;
    std::filesystem::path onnx_candidate;        // 存在的 ONNX（都不存在时给无后缀候选）
    std::filesystem::path legacy_cfg_candidate;  // <目录>/<名>_config.json
    std::string reason;                          // 判定理由（调用方拼路径后打日志）
};

// 入口种类的日志键：onnx / json / none。
const char* v3_entry_kind_name(V3EntryKind kind);

// 判定唯一实现：全仓只有这一处决定「有 _config.json 也优先 ONNX」。
// ONNX 候选后缀顺序与 ModelManager::resolve_model_file 一致（_best > 无后缀 > _final）；
// 这里只做存在性判定，实际打开的文件路径仍由 ModelManager 解析。
V3EntryDecision decide_v3_entry(const std::filesystem::path& model_dir,
                                const std::string& model_name);

}   // namespace app
