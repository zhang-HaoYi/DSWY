// examples/model/run/v3_entry_decision.cpp
// v3 推理入口判定的唯一实现（优先级说明见 run/v3_entry_decision.h）。

#include "run/v3_entry_decision.h"

#include <system_error>

namespace app {

const char* v3_entry_kind_name(V3EntryKind kind) {
    switch (kind) {
        case V3EntryKind::onnx: return "onnx";
        case V3EntryKind::json_legacy: return "json";
        case V3EntryKind::none: return "none";
    }
    return "none";
}

V3EntryDecision decide_v3_entry(const std::filesystem::path& model_dir,
                                const std::string& model_name) {
    V3EntryDecision d;

    // 候选一：ONNX。后缀顺序与 ModelManager::resolve_model_file 一致。
    d.onnx_candidate = model_dir / (model_name + ".onnx");
    for (const char* suffix : {"_best", "", "_final"}) {
        const std::filesystem::path candidate = model_dir / (model_name + suffix + ".onnx");
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec)) {
            d.onnx_candidate = candidate;
            d.onnx_present = true;
            break;
        }
    }

    // 候选二：JSON 旧版配置（v1/v2 产物与旧模型的遗留入口）。
    d.legacy_cfg_candidate = model_dir / (model_name + "_config.json");
    std::error_code cfg_ec;
    d.legacy_cfg_present = std::filesystem::exists(d.legacy_cfg_candidate, cfg_ec);

    // 优先级：ONNX > _config.json > 确定性失败。ONNX 存在时 _config.json 只留作回退。
    if (d.onnx_present) {
        d.kind = V3EntryKind::onnx;
        d.reason = d.legacy_cfg_present
                       ? "ONNX 与 _config.json 同时存在 ⇒ 按 ONNX 优先（_config.json 仅在 ONNX "
                         "lowering 失败时作受控回退）"
                       : "ONNX 存在且无 _config.json ⇒ ONNX 主路径";
    } else if (d.legacy_cfg_present) {
        d.kind = V3EntryKind::json_legacy;
        d.reason = "ONNX 不存在、_config.json 存在 ⇒ JSON 旧版兼容路径（遗留）";
    } else {
        d.kind = V3EntryKind::none;
        d.reason = "ONNX 与 _config.json 都不存在 ⇒ 确定性失败";
    }
    return d;
}

}   // namespace app
