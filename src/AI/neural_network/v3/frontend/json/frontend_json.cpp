// frontend_json.cpp - JSON 前端实现：ConfigParser → NetworkConfig → IR → canonicalize
//
// 语义等价（与 v1 图构建一致，T2 检查点决策 14-16）由 lower_network_config 保证：
// - 端口序：input_index 升序、-1 按连接出现序稳定排后；端口名 input_00…
// - outputs[]：镜像 forward_dag —— 有 detect_head 只收其输出，否则取叶节点
// - 图输入 value：单源 "input"/多源 "input__<源节点>"
// - operator_fusion 布尔不进 IR（C11）；融合只由注册表规则决定
//
// 本文件额外做两件事（T3）：
// 1) 宽路径文件读取（中文路径可用）；
// 2) canonicalize_ir（节点 n00…/value v_nXX，两前端同 hash 的根）。

#include "AI/neural_network/v3/frontend/json/frontend_json.h"

#include <fstream>
#include <iterator>
#include <sstream>

#include "AI/neural_network/config/config_parser.h"
#include "AI/neural_network/v3/compile/lower.h"

namespace AI::neural_network::v3::frontend {

mylib::result<FrontendResult> lower_json_config(const NetworkConfig& cfg,
                                                FrontendDiagnostics* diag) {
    auto ir_r = compile::lower_network_config(cfg);
    if (!ir_r.ok()) {
        if (diag) diag->detail = ir_r.message();
        return mylib::result<FrontendResult>::failure(
            ir_r.error(), "V3C1019 JSON→IR 失败: " + ir_r.message());
    }
    FrontendResult out;
    out.ir = std::move(ir_r).value();
    auto cm = canonicalize_ir(out.ir);
    if (!cm.ok()) {
        if (diag) diag->detail = cm.message();
        return mylib::result<FrontendResult>::failure(cm.error(), cm.message());
    }
    out.naming = std::move(cm).value();
    if (diag) {
        diag->source_nodes = cfg.operators.size();
        diag->consumed_nodes = out.ir.nodes.size();
        diag->detail.clear();
    }
    return mylib::result<FrontendResult>::success(std::move(out));
}

mylib::result<FrontendResult> lower_json_text(const std::string& text,
                                              FrontendDiagnostics* diag) {
    auto cfg_r = ConfigParser::parse_json(text);
    if (!cfg_r.ok()) {
        if (diag) diag->detail = cfg_r.message();
        return mylib::result<FrontendResult>::failure(
            cfg_r.error(), "V3C1019 JSON 文本解析失败: " + cfg_r.message());
    }
    return lower_json_config(cfg_r.value(), diag);
}

mylib::result<FrontendResult> lower_json_file(const std::filesystem::path& path,
                                              FrontendDiagnostics* diag) {
    // std::ifstream 接受 std::filesystem::path ⇒ Windows 走宽字符 API（中文路径）
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        if (diag) diag->detail = "无法打开 JSON 配置: " + path.string();
        return mylib::result<FrontendResult>::failure(
            mylib::error_code::io_error,
            "V3C1019 无法打开 JSON 配置: " + path.string());
    }
    const std::string text((std::istreambuf_iterator<char>(f)),
                           std::istreambuf_iterator<char>());
    if (text.empty()) {
        if (diag) diag->detail = "JSON 配置为空: " + path.string();
        return mylib::result<FrontendResult>::failure(
            mylib::error_code::io_error,
            "V3C1019 JSON 配置为空: " + path.string());
    }
    return lower_json_text(text, diag);
}

}  // namespace AI::neural_network::v3::frontend
